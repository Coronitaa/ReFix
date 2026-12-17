#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "overlay/achievements.h"
#include "overlay/cloud_account.h"
#include "overlay/overlay_app.h"
#include "overlay/overlay_i18n.h"
#include "overlay/profile_store.h"
#include "overlay/profile_sync.h"
#include "overlay/save_swap.h"
#include "mods/mod_host.h"
#include "unreal_steam_emu.h"
#include "refix_wine.h"

namespace fs = std::filesystem;

namespace {
int g_achFlushCount = 0;
int g_achReloadCount = 0;
int g_unitySaveCount = 0;
int g_unityRestoreCount = 0;
int g_reloadProfilesCount = 0;
bool g_trapAchFlushStaleOverwrite = false;
std::wstring g_activeProfileForHooks;
} // namespace

void ReFixLog(const char*, ...) {}

namespace UnrealSteamEmu {
uint32_t GetAppID() { return 480; }
} // namespace UnrealSteamEmu

namespace refix::mods {
std::vector<uint32_t> GameAppIds() {
    return { 480u };
}
} // namespace refix::mods

namespace refix::overlay {
namespace i18n {
Lang Current() { return Lang::En; }
void Set(Lang) {}
} // namespace i18n

namespace ach {
void Flush() {
    ++g_achFlushCount;
    if (g_trapAchFlushStaleOverwrite && !g_activeProfileForHooks.empty()) {
        fs::path statsPath = fs::path(profiles::ProfileDir(g_activeProfileForHooks)) / "Stats" / "480" / "stats.ini";
        std::error_code ec;
        fs::create_directories(statsPath.parent_path(), ec);
        std::ofstream f(statsPath, std::ios::binary | std::ios::trunc);
        f << "[Achievements]\nSTALE_IN_MEMORY_TRAP=1\n";
    }
}
void ReloadFromDisk() { ++g_achReloadCount; }
} // namespace ach

namespace saves {
ScopedBypass::ScopedBypass() = default;
ScopedBypass::~ScopedBypass() = default;

std::vector<Location> DetectLocations() {
    return { Location{ L"TestGameSave", L"", {} } };
}

std::vector<Location> OwnedBy(const std::wstring&) { return {}; }

std::wstring StashOf(const std::wstring& profileId, const std::wstring& label) {
    return profiles::ProfileDir(profileId) + L"\\Saves\\" + label;
}

void UnityPrefSave() {
    ++g_unitySaveCount;
    if (g_activeProfileForHooks.empty()) return;
    std::wstring regDir = profiles::ProfileDir(g_activeProfileForHooks) + L"\\Saves\\Unity_Registry_TestGame";
    std::error_code ec;
    fs::create_directories(fs::path(regDir), ec);
    std::ofstream f(fs::path(regDir) / "playerprefs.rfxreg", std::ios::binary | std::ios::trunc);
    f << "last_level=4\n";
}

void SyncUnityRegistryAfterPull(const std::wstring&) {
    ++g_unityRestoreCount;
}
} // namespace saves

namespace cloud {
const char* Label(Provider p) {
    return p == Provider::Google ? "Google Drive" : "OneDrive";
}
const wchar_t* Choice(Provider p) {
    return p == Provider::Google ? L"gdrive:" : L"onedrive:";
}
bool FromChoice(const std::wstring&, Provider&) { return false; }
bool Available(Provider) { return false; }
bool Connected(Provider) { return false; }
void SignInAsync(Provider) {}
bool SigningIn() { return false; }
bool SigningIn(Provider) { return false; }
void CancelSignIn() {}
Msg LastError() { return { nullptr, nullptr }; }
void Disconnect(Provider) {}
Account AccountOf(Provider) { return {}; }
std::unique_ptr<sync::ISyncTarget> MakeTarget(Provider) { return nullptr; }
} // namespace cloud

App& App::Get() {
    alignas(App) static unsigned char s_storage[sizeof(App)]{};
    return *reinterpret_cast<App*>(s_storage);
}

void App::Post(std::function<void()> fn) {
    if (fn) fn();
}

void App::ReloadProfiles() {
    ++g_reloadProfilesCount;
}

void App::RestartWithProfile(const std::wstring& id, bool) {
    g_activeProfileForHooks = id;
}
} // namespace refix::overlay

using namespace refix::overlay;

static void SetAppDataOverride(const std::wstring& dir) {
    if (dir.empty()) {
        SetEnvironmentVariableW(L"REFIX_APPDATA_OVERRIDE", nullptr);
    } else {
        fs::create_directories(fs::path(dir));
        SetEnvironmentVariableW(L"REFIX_APPDATA_OVERRIDE", dir.c_str());
    }
}

static void WriteText(const fs::path& p, const std::string& content) {
    fs::create_directories(p.parent_path());
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    assert(f.is_open());
    f.write(content.data(), static_cast<std::streamsize>(content.size()));
    f.close();
}

static std::string ReadText(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f.is_open()) return {};
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

static void WaitSyncIdle(int line = 0) {
    for (int i = 0; i < 400; ++i) {
        auto st = sync::Get();
        if (st.state == sync::State::Synced || st.state == sync::State::Failed || st.state == sync::State::Off) {
            return;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
    }
    auto last = sync::Get();
    std::fprintf(stderr, "WaitSyncIdle timeout at line %d: state=%d activity=%d checking=%d err='%s'\n",
                 line, (int)last.state, (int)last.activity, last.checkingCloud ? 1 : 0, last.error.c_str());
    std::fflush(stdout);
    assert(false && "sync::SyncNow timed out");
}
#define WAIT_SYNC_IDLE() WaitSyncIdle(__LINE__)

static void WaitCompareReady() {
    for (int i = 0; i < 400; ++i) {
        auto rep = sync::GetCompareReport();
        if (rep.active && !rep.loading) return;
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
    }
    assert(false && "CompareReport timed out");
}

static void PushSyncNow(const Profile& prof, int line = __LINE__) {
    g_activeProfileForHooks = prof.id;
    sync::Begin(prof);
    sync::SyncNow();
    WaitSyncIdle(line);
}

static Profile MakeProfile(const std::wstring& id, const std::wstring& name, uint64_t steamId,
                           uint64_t playtimeSeconds = 120, const std::wstring& gameName = L"TestGame") {
    Profile p;
    p.id = id;
    p.name = name;
    p.steamId = steamId;
    p.stockAvatar = 2;
    p.customAvatar = true;
    p.playtimeSeconds = playtimeSeconds;
    p.originGame = gameName;
    p.games.push_back({ profiles::GameKey(), gameName, playtimeSeconds });
    assert(profiles::Save(p));
    return p;
}

static void PopulateRichProfileData(const Profile& p, const std::string& achIni,
                                    const std::string& saveData, const std::string& roamingData,
                                    const std::string& cloudData, const std::string& invData,
                                    const std::string& avatarBytes) {
    fs::path pdir(profiles::ProfileDir(p.id));
    WriteText(pdir / "avatar.png", avatarBytes);
    WriteText(pdir / "Stats" / "480" / "stats.ini", achIni);
    WriteText(pdir / "Cloud" / "480" / "settings.cfg", cloudData);
    WriteText(pdir / "Inventory" / "480" / "items.json", invData);
    WriteText(pdir / "Data" / "Roaming" / "TestStudio" / "slot1.dat", roamingData);
    WriteText(pdir / "Data" / "LocalLow" / "TestStudio" / "TestGame" / "extra.bin", "EXTRA_" + roamingData);
    WriteText(pdir / "Saves" / "TestGameSave" / "slot0.sav", saveData);
}

static void TestSteamProfileTombstones(const std::wstring& appData) {
    SetAppDataOverride(appData);
    const SteamSession session{76561198068243130ULL, L"Test Steam account", {}};
    std::vector<Profile> all;
    assert(!profiles::IsSteamProfileDeleted(session.steamId));
    const auto initial = profiles::EnsureSteamProfile(session, all);
    assert(initial && initial->importedFromSteam && all.size() == 1);
    assert(profiles::Remove(initial->id));
    all = profiles::LoadAll();
    assert(all.empty() && profiles::IsSteamProfileDeleted(session.steamId));

    const std::wstring syncIni = profiles::RootDir() + L"\\sync.ini";
    const std::wstring key = L"steam_" + std::to_wstring(session.steamId);
    const std::wstring fileKey = key + L".rfxp";
    assert(GetPrivateProfileIntW(L"Deleted", key.c_str(), 0, syncIni.c_str()) == 1);
    assert(GetPrivateProfileIntW(L"Deleted", fileKey.c_str(), 0, syncIni.c_str()) == 1);
    assert(!profiles::EnsureSteamProfile(session, all));
    assert(WritePrivateProfileStringW(L"Deleted", key.c_str(), nullptr, syncIni.c_str()));
    assert(!profiles::EnsureSteamProfile(session, all) && all.empty());
    assert(WritePrivateProfileStringW(L"Deleted", key.c_str(), L"1", syncIni.c_str()));

    // The editor saves an explicitly imported account before clearing its Steam tombstones.
    Profile imported = profiles::MakeNew(session.name, all);
    imported.steamId = session.steamId;
    imported.importedFromSteam = true;
    assert(profiles::Save(imported));
    all = profiles::LoadAll();
    auto existing = profiles::EnsureSteamProfile(session, all);
    assert(existing && existing->id == imported.id && all.size() == 1);
    assert(profiles::IsSteamProfileDeleted(session.steamId));
    profiles::ClearSteamProfileDeleted(session.steamId);
    assert(!profiles::IsSteamProfileDeleted(session.steamId));
    assert(GetPrivateProfileIntW(L"Deleted", initial->id.c_str(), 0, syncIni.c_str()) == 1);
    assert(GetPrivateProfileIntW(L"Deleted", (L"local_" + initial->id + L".rfxp").c_str(), 0, syncIni.c_str()) == 1);
    all = profiles::LoadAll();
    const auto restored = profiles::EnsureSteamProfile(session, all);
    assert(restored && restored->id == imported.id && all.size() == 1);
    std::printf("[PASS] Steam tombstones block automatic recreation and clear after explicit import\n");
}

#if !REFIX_STEAM_LINK
static void TestWineSteamSessionIgnoresRegistry() {
    if (!ReFixIsWine()) return;

    const std::wstring testKey = L"Software\\ReFixSteamSessionTest_" + std::to_wstring(GetCurrentProcessId());
    HKEY fakeUser = nullptr;
    assert(RegCreateKeyExW(HKEY_CURRENT_USER, testKey.c_str(), 0, nullptr, REG_OPTION_VOLATILE,
                           KEY_ALL_ACCESS, nullptr, &fakeUser, nullptr) == ERROR_SUCCESS);
    HKEY activeProcess = nullptr;
    assert(RegCreateKeyExW(fakeUser, L"Software\\Valve\\Steam\\ActiveProcess", 0, nullptr,
                           REG_OPTION_VOLATILE, KEY_ALL_ACCESS, nullptr, &activeProcess, nullptr) == ERROR_SUCCESS);
    const DWORD account = 1998553357;
    const DWORD pid = GetCurrentProcessId();
    assert(RegSetValueExW(activeProcess, L"ActiveUser", 0, REG_DWORD, (const BYTE*)&account, sizeof(account)) == ERROR_SUCCESS);
    assert(RegSetValueExW(activeProcess, L"pid", 0, REG_DWORD, (const BYTE*)&pid, sizeof(pid)) == ERROR_SUCCESS);
    RegCloseKey(activeProcess);

    assert(RegOverridePredefKey(HKEY_CURRENT_USER, fakeUser) == ERROR_SUCCESS);
    DWORD readAccount = 0, size = sizeof(readAccount);
    assert(RegGetValueW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam\\ActiveProcess", L"ActiveUser",
                        RRF_RT_REG_DWORD, nullptr, &readAccount, &size) == ERROR_SUCCESS && readAccount == account);
    std::wstring error;
    const auto session = profiles::ReadSteamSession(error);
    assert(RegOverridePredefKey(HKEY_CURRENT_USER, nullptr) == ERROR_SUCCESS);
    RegCloseKey(fakeUser);
    assert(RegDeleteTreeW(HKEY_CURRENT_USER, testKey.c_str()) == ERROR_SUCCESS);
    assert(!session && !error.empty());
    std::printf("[PASS] Wine Steam session ignores a prefix ActiveUser with a live PID\n");
}
#endif

int main() {
    fs::path root = fs::temp_directory_path() / ("refix_cloud_sync_test_" + std::to_string(GetCurrentProcessId()));
    std::error_code ec;
    fs::remove_all(root, ec);

#if !REFIX_STEAM_LINK
    TestWineSteamSessionIgnoresRegistry();
#endif
    TestSteamProfileTombstones((root / "Steam_Tombstones_AppData").wstring());

    const std::wstring pcAAppData = (root / "PC_A_AppData").wstring();
    const std::wstring pcBAppData = (root / "PC_B_AppData").wstring();
    const std::wstring cloudDir   = (root / "SharedCloud").wstring();
    fs::create_directories(cloudDir);

    // -------------------------------------------------------------------------
    // 1. Per-profile isolation & persistence on PC A
    // -------------------------------------------------------------------------
    SetAppDataOverride(pcAAppData);
    Profile alice = MakeProfile(L"a1b2c3d4", L"Alice", 76561198000001001ULL, 3600);
    Profile bob   = MakeProfile(L"b2c3d4e5", L"Bob",   76561198000002002ULL, 900);

    PopulateRichProfileData(
        alice,
        "[Achievements]\nFIRST_BOSS=1\nSECRET_ENDING=1\n[Stats]\nkills=42\n",
        "ALICE_SAVE_CH3",
        "ALICE_ROAMING_V1",
        "ALICE_CLOUD_CFG",
        "ALICE_INV_SWORD",
        "PNG_ALICE_AVATAR");

    PopulateRichProfileData(
        bob,
        "[Achievements]\nTUTORIAL=1\n",
        "BOB_SAVE_CH1",
        "BOB_ROAMING_V1",
        "BOB_CLOUD_CFG",
        "BOB_INV_SHIELD",
        "PNG_BOB_AVATAR");

    const int flushBefore = g_achFlushCount;
    const int unityBefore = g_unitySaveCount;
    sync::SetSyncLocalProfiles(true);
    sync::SetFolder(cloudDir, false);
    PushSyncNow(alice);
    PushSyncNow(bob);

    assert(g_achFlushCount >= flushBefore + 2);
    assert(g_unitySaveCount >= unityBefore + 2);
    assert(fs::exists(fs::path(cloudDir) / L"local_a1b2c3d4.rfxp"));
    assert(fs::exists(fs::path(cloudDir) / L"local_b2c3d4e5.rfxp"));
    std::printf("[PASS] 1. Per-profile isolation & push (stats.ini, Data/, Saves/, Cloud/, Inventory/, avatar, PlayerPrefs)\n");

    // -------------------------------------------------------------------------
    // 2. Zero overwrite nagging when synced OR when local is ahead of unchanged cloud
    // -------------------------------------------------------------------------
    g_activeProfileForHooks = alice.id;
    sync::Begin(alice);

    // Case 2a: Identical local & cloud -> zero conflicts
    sync::CheckCloudForProfilesSync();
    assert(!sync::HasConflict());
    assert(!sync::HasCloudImportModal());

    // Case 2b: Local advances (unlock achievement + update save + update Data/) while cloud stays at remote baseline.
    // Checking or Begin() MUST NOT raise an overwrite conflict prompt when cloud has not diverged!
    fs::path aliceDirA(profiles::ProfileDir(alice.id));
    WriteText(aliceDirA / "Stats" / "480" / "stats.ini",
              "[Achievements]\nFIRST_BOSS=1\nSECRET_ENDING=1\nTRUE_FINAL=1\n[Stats]\nkills=99\n");
    WriteText(aliceDirA / "Saves" / "TestGameSave" / "slot0.sav", "ALICE_SAVE_CH4_AHEAD");
    WriteText(aliceDirA / "Data" / "Roaming" / "TestStudio" / "slot2.dat", "ALICE_NEW_SLOT2");

    sync::CheckCloudForProfilesSync();
    assert(!sync::HasConflict() && "Local ahead of unchanged cloud must NOT nag to overwrite!");
    sync::Begin(alice);
    assert(!sync::HasConflict() && "Begin() must not overwrite newer/unsynced local when cloud has not changed!");
    assert(ReadText(aliceDirA / "Saves" / "TestGameSave" / "slot0.sav") == "ALICE_SAVE_CH4_AHEAD");

    // Push Alice's advancement cleanly to cloud.
    PushSyncNow(alice);
    assert(sync::Get().state == sync::State::Synced);
    sync::Shutdown();
    std::printf("[PASS] 2. Zero cloud overwrite nagging when up-to-date or local ahead\n");

    // -------------------------------------------------------------------------
    // 3. Full cross-PC continuity: PC_B imports Alice from cloud, verifies everything,
    //    advances game + unlocks achievement + removes obsolete Data file, pushes back to PC_A
    // -------------------------------------------------------------------------
    SetAppDataOverride(pcBAppData);
    g_activeProfileForHooks.clear();
    sync::SetSyncLocalProfiles(true);
    sync::SetFolder(cloudDir, false);
    sync::CheckCloudForProfilesSync();
    assert(sync::HasCloudImportModal());

    auto& cloudItems = sync::GetCloudImportItems();
    assert(cloudItems.size() == 2);
    int aliceIdx = -1;
    for (int i = 0; i < (int)cloudItems.size(); ++i) {
        cloudItems[i].selected = false;
        if (cloudItems[i].originalProfileId == alice.id) {
            aliceIdx = i;
            cloudItems[i].selected = true;
            cloudItems[i].action = sync::CloudImportAction::ImportNew;
        }
    }
    assert(aliceIdx >= 0);
    assert(cloudItems[aliceIdx].totalAchievements == 3);
    assert(cloudItems[aliceIdx].totalSaves >= 1);
    assert(cloudItems[aliceIdx].otherDataCount >= 2);
    assert(cloudItems[aliceIdx].playtimeSeconds == 3600);
    assert(cloudItems[aliceIdx].currentGamePlaytimeSeconds == 3600);

    // Import Alice onto PC_B preserving her ID and SteamID!
    sync::ConfirmCloudImport(cloudItems);
    WAIT_SYNC_IDLE();
    assert(!sync::HasCloudImportModal());

    auto pcBProfiles = profiles::LoadAll();
    Profile aliceB;
    bool foundAliceB = false;
    for (const auto& pr : pcBProfiles) {
        if (pr.id == alice.id) {
            aliceB = pr;
            foundAliceB = true;
        }
    }
    assert(foundAliceB && "PC_B must preserve Alice's original profile ID so both PCs share local_a1b2c3d4.rfxp");
    assert(aliceB.steamId == alice.steamId);
    assert(aliceB.playtimeSeconds == 3600);
    assert(profiles::PlaytimeForGame(aliceB, profiles::GameKey()) == 3600);

    fs::path aliceDirB(profiles::ProfileDir(aliceB.id));
    assert(ReadText(aliceDirB / "Saves" / "TestGameSave" / "slot0.sav") == "ALICE_SAVE_CH4_AHEAD");
    assert(ReadText(aliceDirB / "Stats" / "480" / "stats.ini").find("TRUE_FINAL=1") != std::string::npos);
    assert(ReadText(aliceDirB / "Data" / "Roaming" / "TestStudio" / "slot2.dat") == "ALICE_NEW_SLOT2");
    assert(ReadText(aliceDirB / "Cloud" / "480" / "settings.cfg") == "ALICE_CLOUD_CFG");
    assert(ReadText(aliceDirB / "Inventory" / "480" / "items.json") == "ALICE_INV_SWORD");
    assert(ReadText(aliceDirB / "avatar.png") == "PNG_ALICE_AVATAR");
    assert(ReadText(aliceDirB / "Saves" / "Unity_Registry_TestGame" / "playerprefs.rfxreg") == "last_level=4\n");

    // PC_B plays further: unlocks achievement 4, updates save, removes obsolete slot1.dat
    WriteText(aliceDirB / "Stats" / "480" / "stats.ini",
              "[Achievements]\nFIRST_BOSS=1\nSECRET_ENDING=1\nTRUE_FINAL=1\nPLATINUM=1\n[Stats]\nkills=150\n");
    WriteText(aliceDirB / "Saves" / "TestGameSave" / "slot0.sav", "ALICE_SAVE_CH5_PCB");
    fs::remove(aliceDirB / "Data" / "Roaming" / "TestStudio" / "slot1.dat", ec);
    aliceB.playtimeSeconds = 5400;
    assert(profiles::Save(aliceB));
    PushSyncNow(aliceB);
    sync::Shutdown();

    // Switch back to PC_A: Begin(alice) brings PC_B's newer cloud saves seamlessly without conflict!
    SetAppDataOverride(pcAAppData);
    sync::SetSyncLocalProfiles(true);
    sync::SetFolder(cloudDir, false);
    const int unityRestoreBefore = g_unityRestoreCount;
    sync::Begin(alice);
    assert(!sync::HasConflict());
    assert(g_unityRestoreCount > unityRestoreBefore);

    assert(ReadText(aliceDirA / "Saves" / "TestGameSave" / "slot0.sav") == "ALICE_SAVE_CH5_PCB");
    assert(ReadText(aliceDirA / "Stats" / "480" / "stats.ini").find("PLATINUM=1") != std::string::npos);
    assert(!fs::exists(aliceDirA / "Data" / "Roaming" / "TestStudio" / "slot1.dat") &&
           "Obsolete Data/ files removed on PC_B must also be cleaned on PC_A after pull");
    auto reloadedA = profiles::LoadAll();
    bool foundPlaytime = false;
    for (const auto& pr : reloadedA) {
        if (pr.id == alice.id && pr.playtimeSeconds == 5400) foundPlaytime = true;
    }
    assert(foundPlaytime && "Playtime must continue seamlessly across PCs");
    sync::Shutdown();
    std::printf("[PASS] 3. Cross-PC PC_A <-> Cloud <-> PC_B continuity (IDs, saves, achievements, Data deletion, playtime)\n");

    // -------------------------------------------------------------------------
    // 4. Local vs Cloud comparison API & all 3 conflict resolutions
    // -------------------------------------------------------------------------
    // PC_B updates cloud to diverge from PC_A while PC_A has unsynced local changes.
    SetAppDataOverride(pcBAppData);
    WriteText(aliceDirB / "Saves" / "TestGameSave" / "slot0.sav", "ALICE_CLOUD_BRANCH");
    WriteText(aliceDirB / "Data" / "Roaming" / "TestStudio" / "cloud_only.dat", "CLOUD_ONLY");
    sync::SetSyncLocalProfiles(true);
    sync::SetFolder(cloudDir, false);
    PushSyncNow(aliceB);
    sync::Shutdown();

    // PC_A also modifies local so BOTH sides diverged since PC_A's LastHash!
    SetAppDataOverride(pcAAppData);
    alice.playtimeSeconds = 5400;
    WriteText(aliceDirA / "Saves" / "TestGameSave" / "slot0.sav", "ALICE_LOCAL_BRANCH");
    WriteText(aliceDirA / "Data" / "Roaming" / "TestStudio" / "local_only.dat", "LOCAL_ONLY");
    sync::SetSyncLocalProfiles(true);
    sync::SetFolder(cloudDir, false);

    // 4a. CompareProfileNow gives exact counts and paths
    sync::CompareReport rep;
    assert(sync::CompareProfileNow(alice, rep));
    assert(rep.cloudExists);
    assert(!rep.diff.identical);
    assert(rep.diff.filesModified > 0);
    assert(rep.diff.filesOnlyLocal > 0);
    assert(rep.diff.filesOnlyCloud > 0);
    assert(!rep.diff.changedPaths.empty());
    assert(rep.local.totalFiles > 0 && rep.cloud.totalFiles > 0);
    assert(rep.local.totalAchievements == 4 && rep.cloud.totalAchievements == 4);

    // 4b. CheckCloudForProfilesSync detects real two-sided conflict on Begin/Check
    sync::Begin(alice);
    assert(sync::HasConflict());
    sync::ConflictInfo ci = sync::GetConflict();
    assert(!ci.diff.identical);
    assert(ci.cloudSummary.totalFiles > 0 && ci.localSummary.totalFiles > 0);

    // Test KeepBoth resolution -> creates a "(Cloud)" backup profile while keeping local untouched
    sync::StartCompareActiveProfile();
    WaitCompareReady();
    assert(sync::HasCompareModal());
    sync::ApplyCompareKeepBoth();
    assert(!sync::HasCompareModal());
    assert(!sync::HasConflict());
    assert(ReadText(aliceDirA / "Saves" / "TestGameSave" / "slot0.sav") == "ALICE_LOCAL_BRANCH");
    auto afterKeepBoth = profiles::LoadAll();
    bool hasCloudCopyProfile = false;
    for (const auto& pr : afterKeepBoth) {
        if (pr.id != alice.id && pr.id != bob.id && pr.name.find(L"(Cloud)") != std::wstring::npos) {
            hasCloudCopyProfile = true;
            assert(ReadText(fs::path(profiles::ProfileDir(pr.id)) / "Saves" / "TestGameSave" / "slot0.sav") == "ALICE_CLOUD_BRANCH");
        }
    }
    assert(hasCloudCopyProfile);

    // Test UseLocal resolution -> overwrites cloud with ALICE_LOCAL_BRANCH and removes cloud_only.dat
    sync::StartCompareActiveProfile();
    WaitCompareReady();
    assert(sync::HasCompareModal());
    sync::ApplyCompareUseLocal();
    WAIT_SYNC_IDLE();
    assert(!sync::HasCompareModal());
    sync::CompareReport repAfterLocal;
    assert(sync::CompareProfileNow(alice, repAfterLocal));
    assert(repAfterLocal.diff.identical);
    sync::Shutdown();

    // Now write a remote change from PC_B and test UseCloud resolution on PC_A
    SetAppDataOverride(pcBAppData);
    WriteText(aliceDirB / "Saves" / "TestGameSave" / "slot0.sav", "ALICE_FINAL_CLOUD_WIN");
    sync::SetSyncLocalProfiles(true);
    sync::SetFolder(cloudDir, false);
    PushSyncNow(aliceB);
    sync::Shutdown();

    SetAppDataOverride(pcAAppData);
    WriteText(aliceDirA / "Data" / "Roaming" / "TestStudio" / "local_before_usecloud.dat", "UNSYNCED_LOCAL_DIVERGE");
    sync::SetSyncLocalProfiles(true);
    sync::SetFolder(cloudDir, false);
    sync::Begin(alice);
    sync::StartCompareActiveProfile();
    WaitCompareReady();
    assert(sync::HasCompareModal());
    assert(!sync::GetCompareReport().diff.identical);
    const int reloadBeforeUseCloud = g_achReloadCount;
    sync::ApplyCompareUseCloud();
    WAIT_SYNC_IDLE();
    assert(!sync::HasCompareModal());
    assert(!sync::HasConflict());
    assert(g_achReloadCount > reloadBeforeUseCloud);
    assert(ReadText(aliceDirA / "Saves" / "TestGameSave" / "slot0.sav") == "ALICE_FINAL_CLOUD_WIN");
    assert(!fs::exists(aliceDirA / "Data" / "Roaming" / "TestStudio" / "local_before_usecloud.dat"));
    sync::Shutdown();
    std::printf("[PASS] 4. Local vs Cloud comparison metrics + KeepBoth / UseLocal / UseCloud conflict resolution\n");

    // -------------------------------------------------------------------------
    // 5. Provider switching + ConfirmCloudImport(UseLocal / UseCloud) no re-prompt
    // -------------------------------------------------------------------------
    const std::wstring cloudDirB = (root / "CloudProviderB").wstring();
    const std::wstring scratchAppData = (root / "Scratch_AppData").wstring();
    fs::create_directories(cloudDirB);

    // Seed CloudProviderB with older copies of Alice and Bob
    SetAppDataOverride(scratchAppData);
    Profile aliceOldB = MakeProfile(alice.id, L"Alice", alice.steamId, 1800);
    PopulateRichProfileData(
        aliceOldB,
        "[Achievements]\nFIRST_BOSS=1\n[Stats]\nkills=5\n",
        "ALICE_OLDER_IN_B",
        "ALICE_ROAMING_B_OLD",
        "ALICE_CLOUD_CFG",
        "ALICE_INV_SWORD",
        "PNG_ALICE_AVATAR");
    Profile bobOldB = MakeProfile(bob.id, L"Bob", bob.steamId, 300);
    PopulateRichProfileData(
        bobOldB,
        "[Achievements]\nTUTORIAL=1\n",
        "BOB_OLDER_IN_B",
        "BOB_ROAMING_B_OLD",
        "BOB_CLOUD_CFG",
        "BOB_INV_SHIELD",
        "PNG_BOB_AVATAR");
    sync::SetSyncLocalProfiles(true);
    sync::SetFolder(cloudDirB, false);
    PushSyncNow(aliceOldB);
    PushSyncNow(bobOldB);
    sync::Shutdown();

    // Back on PC_A: switch to CloudProviderB, choose UseLocal for both, apply, switch B -> A -> B, must not re-prompt
    SetAppDataOverride(pcAAppData);
    sync::SetSyncLocalProfiles(true);
    sync::SetFolder(cloudDirB, false);
    sync::CheckCloudForProfilesSync();
    assert(sync::HasCloudImportModal());
    {
        auto& batchItems = sync::GetCloudImportItems();
        assert(batchItems.size() == 2);
        for (auto& it : batchItems) {
            it.selected = true;
            it.action = sync::CloudImportAction::UseLocal;
        }
        g_activeProfileForHooks = alice.id;
        sync::Begin(alice);
        sync::ConfirmCloudImport(batchItems);
        WAIT_SYNC_IDLE();
        assert(!sync::HasCloudImportModal());
    }
    sync::SetFolder(cloudDir, false);
    sync::SetFolder(cloudDirB, false);
    sync::CheckCloudForProfilesSync();
    assert(!sync::HasCloudImportModal() && "Switching back to provider B after UseLocal overwrite must NOT re-prompt!");
    sync::Shutdown();

    // 5b. ConfirmCloudImport(UseCloud) on active profile with stray root file & in-memory ach::Flush trap
    // Advance alice in CloudProviderB via scratchAppData so cloud differs from local
    SetAppDataOverride(scratchAppData);
    WriteText(fs::path(profiles::ProfileDir(alice.id)) / "Saves" / "TestGameSave" / "slot0.sav", "ALICE_PROVIDER_B_WIN");
    WriteText(fs::path(profiles::ProfileDir(alice.id)) / "Stats" / "480" / "stats.ini",
              "[Achievements]\nCLOUD_B_WON=1\n[Stats]\nkills=777\n");
    sync::SetSyncLocalProfiles(true);
    sync::SetFolder(cloudDirB, false);
    PushSyncNow(aliceOldB);
    sync::Shutdown();

    SetAppDataOverride(pcAAppData);
    g_activeProfileForHooks = alice.id;
    sync::SetSyncLocalProfiles(true);
    sync::SetFolder(cloudDir, false);
    sync::Begin(alice);
    WriteText(aliceDirA / "stray_extra.dat", "SHOULD_BE_REMOVED");
    sync::SetFolder(cloudDirB, false);
    sync::CheckCloudForProfilesSync();
    assert(sync::HasCloudImportModal());
    {
        auto& batchItems = sync::GetCloudImportItems();
        for (auto& it : batchItems) {
            if (it.originalProfileId == alice.id) {
                it.selected = true;
                it.action = sync::CloudImportAction::UseCloud;
            } else {
                it.selected = false;
            }
        }
        g_trapAchFlushStaleOverwrite = true;
        const int reloadsBefore = g_achReloadCount;
        sync::ConfirmCloudImport(batchItems);
        g_trapAchFlushStaleOverwrite = false;
        WAIT_SYNC_IDLE();
        assert(g_achReloadCount > reloadsBefore);
        assert(!sync::HasCloudImportModal());
    }
    assert(ReadText(aliceDirA / "Saves" / "TestGameSave" / "slot0.sav") == "ALICE_PROVIDER_B_WIN");
    assert(ReadText(aliceDirA / "Stats" / "480" / "stats.ini").find("CLOUD_B_WON=1") != std::string::npos);
    assert(ReadText(aliceDirA / "Stats" / "480" / "stats.ini").find("STALE_IN_MEMORY_TRAP") == std::string::npos);
    assert(!fs::exists(aliceDirA / "stray_extra.dat") && "UseCloud must clean non-volatile stray files in ProfileDir");

    sync::CheckCloudForProfilesSync();
    assert(!sync::HasCloudImportModal() && "Re-checking provider B after UseCloud overwrite must NOT re-prompt!");
    sync::Shutdown();
    std::printf("[PASS] 5. ConfirmCloudImport UseLocal/UseCloud persistence across provider switches & active profile safety\n");

    SetAppDataOverride(L"");
    fs::remove_all(root, ec);
    std::printf("[PASS] test_cloud_sync (all assertions passed)\n");
    return 0;
}
