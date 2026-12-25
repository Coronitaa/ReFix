// =============================================================================
// ReFix - Re:Goldberg for Unreal Engine (Standalone Steam Emulation Layer)
// =============================================================================
// Provides complete, ABI-compatible Steamworks SDK emulation for Unreal Engine
// games without requiring Steam.exe or original steam_api64_valve.dll.
//
// Covers:
// - Callbacks & CallResults Engine (RunCallbacks, RegisterCallback, etc.)
// - Full ISteamClient, ISteamUser, ISteamFriends, ISteamUtils
// - ISteamMatchmaking & LAN UDP Lobby Discovery (UDP port 47584)
// - ISteamNetworking & ISteamNetworkingSockets / SteamSockets NetDriver
// - ISteamUserStats, ISteamApps, ISteamRemoteStorage, ISteamUGC
// - ISteamGameServer & ISteamGameServerStats (Dedicated / Listen servers)
// - RedpointEOS Steam credential authentication ticket provider
// =============================================================================

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <wincrypt.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <cstdint>
#include <cstdio>
#include <string>
#include <unordered_map>
#include <vector>
#include <map>
#include <set>
#include <unordered_set>
#include <queue>
#include <mutex>
#include <chrono>
#include <thread>
#include <atomic>
#include <algorithm>
#include <sstream>
#include <fstream>
#include <ctime>

#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "iphlpapi.lib")
#pragma comment(lib, "advapi32.lib")

#define STEAM_WIN32 1
#define STEAM_API_NODLL 1
#include "include/steam/steam_api.h"
#include "include/steam/isteamfriends017.h"
#include "include/steam/isteamuser021.h"
#include "include/steam/isteamclient021.h"
#include "include/steam/isteamgameserver012.h"
#include "include/steam/isteamnetworkingsockets.h"
#include "include/steam/isteamnetworkingutils.h"
#include "include/steam/isteamnetworkingmessages.h"
#include "include/steam/isteamapplist.h"
#include "include/steam/isteammusic.h"
#include "include/steam/isteammusicremote.h"
#include "include/steam/isteamhtmlsurface.h"
#include "include/steam/isteamvideo.h"
#include "include/steam/isteamparentalsettings.h"
#include "upnp_firewall.h"
#include "include/steam/isteamremoteplay.h"
#include "include/steam/isteamgamecoordinator.h"
#include "steam_gc_emu.h"
#include "include/steam/isteamunifiedmessages.h"

#include "unreal_steam_emu.h"
#include "gc/gc_relay.h"
#include "mods/mod_host.h"
#include "unreal_detect.h"
#include "network/network_mode.h"
#include "network/fault_injector.h"
#include "network/message_tracker.h"
#include "lan_core/refix_lan_firewall.h"
#include "lan_core/refix_lan_core.h"
#include "steam_lobby_mapping.h"
#include "steam_p2p_hook.h"
#include "include/steam/isteamapps.h"
#include "include/steam/isteamuser.h"
#include "overlay/refix_overlay.h"
#include "overlay/overlay_settings.h"
#include "overlay/achievements.h"
#include "overlay/presence_net.h"
#if REFIX_STEAM_LINK
#include "steam_link/steam_link.h"
#endif
#include "refix_mono.h"
#include "generated/steam_emu_latest.h"

extern "C" void ReFix_SetLastRemoteClientSteamID(uint64_t steamID);

class CCallbackMgr {
public:
    static void Register(CCallbackBase* pCallback, int iCallback) {
        if (!pCallback) return;
        pCallback->m_nCallbackFlags |= CCallbackBase::k_ECallbackFlagsRegistered;
        pCallback->m_iCallback = iCallback;
    }
    static void Unregister(CCallbackBase* pCallback) {
        if (!pCallback) return;
        pCallback->m_nCallbackFlags &= ~CCallbackBase::k_ECallbackFlagsRegistered;
    }
    static bool IsGameServer(CCallbackBase* pCallback) {
        if (!pCallback) return false;
        return (pCallback->m_nCallbackFlags & CCallbackBase::k_ECallbackFlagsGameServer) != 0;
    }
    static void RunCallback(CCallbackBase* pCallback, void* pData) {
        if (!pCallback || !pData) return;
        pCallback->Run(pData);
    }
    static void RunCallResult(CCallbackBase* pCallback, void* pData, bool bFailed, uint64_t hCall) {
        if (!pCallback || !pData) return;
        pCallback->Run(pData, bFailed, hCall);
    }
};

extern void ReFixLog(const char* fmt, ...);

namespace UnrealSteamEmu {

    // =========================================================================
    // CONFIGURATION & IDENTITY
    // =========================================================================
    static bool g_bInitialized = false;
    static bool g_bGameServerInitialized = false;
    static std::recursive_mutex g_emuMutex;
    static std::atomic<bool> g_shuttingDown{ false };
    // Set once the running Initialize() ends. It can sit in the profile picker for as long as the player takes.
    static HANDLE g_initDone = CreateEventW(nullptr, TRUE, TRUE, nullptr);
    static DWORD g_initThread = 0;
    static std::atomic<int> g_detachedWorkers{ 0 };
    struct WorkerScope {
        WorkerScope() { g_detachedWorkers.fetch_add(1, std::memory_order_acq_rel); }
        ~WorkerScope() { g_detachedWorkers.fetch_sub(1, std::memory_order_acq_rel); }
    };

    static std::atomic<uint64_t> g_blockedEgressCount{ 0 };
    uint64_t GetBlockedEgressCount() { return g_blockedEgressCount.load(); }
    void ResetBlockedEgressCount() { g_blockedEgressCount.store(0); }

    static std::atomic<uint64_t> s_unrealSteamEmuCallCount{ 0 };
    uint64_t GetCallCount() { return s_unrealSteamEmuCallCount.load(std::memory_order_relaxed); }
    void ResetCallCount() { s_unrealSteamEmuCallCount.store(0, std::memory_order_relaxed); }
    inline void RecordCall() { s_unrealSteamEmuCallCount.fetch_add(1, std::memory_order_relaxed); }

    static uint64_t g_localSteamID = 0;
    static std::string g_personaName = "Player";
    static std::string g_basePersonaName = "Player";
    static bool g_autoIdentity = true;
    static uint32_t g_appID = 0; // resolved by LoadConfig (falls back to 480)
    static bool g_genuineAuthTicket = true; // [Steam] GenuineAuthTicket in ReFix.ini
    static std::string g_language = "english";
    static std::string g_activeIniPath = "";

    static std::string DetectSystemSteamLanguage() {
        LANGID langId = GetUserDefaultUILanguage();
        WORD pri = PRIMARYLANGID(langId);
        WORD sub = SUBLANGID(langId);
        if (pri == LANG_SPANISH) return "spanish";
        if (pri == LANG_PORTUGUESE) return (sub == SUBLANG_PORTUGUESE_BRAZILIAN) ? "brazilian" : "portuguese";
        if (pri == LANG_FRENCH) return "french";
        if (pri == LANG_GERMAN) return "german";
        if (pri == LANG_ITALIAN) return "italian";
        if (pri == LANG_RUSSIAN) return "russian";
        if (pri == LANG_JAPANESE) return "japanese";
        if (pri == LANG_KOREAN) return "koreana";
        if (pri == LANG_CHINESE) return (sub == SUBLANG_CHINESE_SIMPLIFIED) ? "schinese" : "tchinese";
        if (pri == LANG_POLISH) return "polish";
        if (pri == LANG_TURKISH) return "turkish";
        return "english";
    }
    static uint16_t g_listenPort = 47584;
    static std::string g_customBroadcasts = "";
    static bool g_bypassLicenseCheck = true;
    static std::set<uint32_t> g_unlockedDLCs;

    static std::atomic<uint64_t> g_nextAPICall{ 100000ULL };
    static std::atomic<uint32_t> g_nextAuthTicket{ 1 };
    static std::atomic<uint64_t> g_activeLobbyID{ 0 };
    static std::atomic<uint64_t> g_broadcastNetPacketCount{ 0 };
    static std::atomic<uint64_t> g_legacySendToCount{ 0 };
    static std::atomic<uint64_t> g_legacyRecvFromCount{ 0 };
    static std::atomic<bool> g_legacySocketInitialized{ false };

    enum class TransportMode {
        Uninitialized = 0,
        Canonical = 1,
        LegacyFallback = 2,
        Failed = 3
    };
    static std::atomic<TransportMode> g_transportMode{ TransportMode::Uninitialized };

    static inline bool IsLegacyFallbackActive() {
        return g_transportMode.load() == TransportMode::LegacyFallback;
    }

    static int32_t g_hSteamPipe = 1;
    static int32_t g_hSteamUser = 1;
    static int32_t g_hGameServerPipe = 2;
    static int32_t g_hGameServerUser = 2;

    static SOCKET g_udpSocket = INVALID_SOCKET;

    static HANDLE g_hSlotMutex = NULL;
    static HANDLE g_hPersonaNameMutex = NULL;
    static HANDLE g_hSteamIdMutex = NULL;
    static int g_instanceSlot = 0;

    // Slots are per game executable: the AppID can still change after the slot is taken (Source games
    // write steam_appid.txt on first launch), and two instances keyed by different AppIDs both got slot 0.
    static std::string InstanceSlotKey() {
        char exePath[MAX_PATH] = { 0 };
        GetModuleFileNameA(NULL, exePath, MAX_PATH);
        const char* base = strrchr(exePath, '\\');
        std::string key = base ? base + 1 : exePath;
        for (char& c : key) {
            c = (char)tolower((unsigned char)c);
            if (!isalnum((unsigned char)c)) c = '_';
        }
        return key;
    }

    static int AcquireInstanceSlot(uint32_t appId) {
        (void)appId;
        if (g_hSlotMutex != NULL) {
            return g_instanceSlot;
        }

        const std::string slotKey = InstanceSlotKey();
        for (int slot = 0; slot < 16; ++slot) {
            std::string mutexName = "Local\\ReFix_InstanceSlot_" + slotKey + "_" + std::to_string(slot);
            HANDLE hMutex = CreateMutexA(NULL, TRUE, mutexName.c_str());
            if (hMutex != NULL) {
                if (GetLastError() == ERROR_ALREADY_EXISTS) {
                    CloseHandle(hMutex);
                    continue;
                }
                g_hSlotMutex = hMutex;
                g_instanceSlot = slot;
                return slot;
            }
        }
        g_instanceSlot = 0;
        return 0;
    }

    int GetInstanceSlot() {
        if (g_hSlotMutex == NULL) {
            AcquireInstanceSlot(g_appID);
        }
        return g_instanceSlot;
    }

    // Helper: generate stable deterministic SteamID (aligned with deploy_helper.ps1 MachineGuid MD5)
    static uint64_t GenerateDeterministicSteamID() {
        char guidBuf[128] = { 0 };
        HKEY hKey = NULL;
        if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, "SOFTWARE\\Microsoft\\Cryptography", 0, KEY_READ | KEY_WOW64_64KEY, &hKey) == ERROR_SUCCESS) {
            DWORD dwSize = sizeof(guidBuf);
            DWORD dwType = REG_SZ;
            RegQueryValueExA(hKey, "MachineGuid", NULL, &dwType, (LPBYTE)guidBuf, &dwSize);
            RegCloseKey(hKey);
        }

        std::string rawString;
        if (guidBuf[0]) {
            rawString = guidBuf;
        } else {
            char compName[MAX_COMPUTERNAME_LENGTH + 1] = { 0 };
            DWORD cSize = sizeof(compName);
            GetComputerNameA(compName, &cSize);

            char userName[256] = { 0 };
            DWORD uSize = sizeof(userName);
            GetUserNameA(userName, &uSize);

            rawString = std::string(compName) + "_" + std::string(userName);
        }

        uint32_t accountId = 0;
        HCRYPTPROV hProv = 0;
        if (CryptAcquireContextA(&hProv, NULL, NULL, PROV_RSA_FULL, CRYPT_VERIFYCONTEXT)) {
            HCRYPTHASH hHash = 0;
            if (CryptCreateHash(hProv, CALG_MD5, 0, 0, &hHash)) {
                CryptHashData(hHash, (const BYTE*)rawString.data(), (DWORD)rawString.size(), 0);
                BYTE hashBytes[16] = { 0 };
                DWORD hashLen = sizeof(hashBytes);
                if (CryptGetHashParam(hHash, HP_HASHVAL, hashBytes, &hashLen, 0)) {
                    memcpy(&accountId, hashBytes, sizeof(uint32_t));
                }
                CryptDestroyHash(hHash);
            }
            CryptReleaseContext(hProv, 0);
        }

        if (accountId == 0) {
            uint32_t hash = 5381;
            for (char c : rawString) {
                hash = ((hash << 5) + hash) + (uint8_t)c;
            }
            accountId = hash;
        }

        accountId = (accountId & 0x1FFFFFFF) + 100000000;
        uint64_t basePrefix = 76561197960265728ULL; // 0x0110000100000000ULL
        return basePrefix + (uint64_t)accountId;
    }

    static uint64_t TryGetSteamClientActiveSteamID() {
        HKEY hKey = NULL;
        if (RegOpenKeyExA(HKEY_CURRENT_USER, "Software\\Valve\\Steam\\ActiveProcess", 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
            DWORD dwAccountID = 0;
            DWORD dwSize = sizeof(dwAccountID);
            DWORD dwType = REG_DWORD;
            LONG res = RegQueryValueExA(hKey, "ActiveUser", NULL, &dwType, (LPBYTE)&dwAccountID, &dwSize);
            RegCloseKey(hKey);
            if (res == ERROR_SUCCESS && dwAccountID != 0) {
                return 0x0110000100000000ULL | (uint64_t)dwAccountID;
            }
        }
        if (RegOpenKeyExA(HKEY_CURRENT_USER, "Software\\Valve\\Steam\\Users", 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
            char subKeyName[256] = { 0 };
            DWORD nameLen = sizeof(subKeyName);
            if (RegEnumKeyExA(hKey, 0, subKeyName, &nameLen, NULL, NULL, NULL, NULL) == ERROR_SUCCESS) {
                RegCloseKey(hKey);
                uint64_t accId = _strtoui64(subKeyName, nullptr, 10);
                if (accId != 0) {
                    return 0x0110000100000000ULL | accId;
                }
            } else {
                RegCloseKey(hKey);
            }
        }
        return 0;
    }

    static std::string TryGetSteamClientPersonaName() {
        HKEY hKey = NULL;
        if (RegOpenKeyExA(HKEY_CURRENT_USER, "Software\\Valve\\Steam", 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
            char nameBuf[256] = { 0 };
            DWORD dwSize = sizeof(nameBuf);
            DWORD dwType = REG_SZ;
            LONG res = RegQueryValueExA(hKey, "LastGameNameUsed", NULL, &dwType, (LPBYTE)nameBuf, &dwSize);
            RegCloseKey(hKey);
            if (res == ERROR_SUCCESS && nameBuf[0] != '\0') {
                return std::string(nameBuf);
            }
        }
        return "";
    }

    static void SyncTicketToEnvironment(const uint8_t* data, size_t size, uint32_t handle) {
        if (!data || size == 0) return;
        static const char hexChars[] = "0123456789abcdef";
        std::string hexStr;
        hexStr.reserve(size * 2);
        for (size_t i = 0; i < size; ++i) {
            hexStr.push_back(hexChars[(data[i] >> 4) & 0x0F]);
            hexStr.push_back(hexChars[data[i] & 0x0F]);
        }
        SetEnvironmentVariableA("REFIX_STEAM_AUTH_TICKET", hexStr.c_str());
        SetEnvironmentVariableA("REFIX_STEAM_AUTH_HANDLE", std::to_string(handle).c_str());
    }

    static bool ShouldUseLegacyFallback() {
        char buf[16] = {0};
        if (GetEnvironmentVariableA("REFIX_DISABLE_LEGACY_FALLBACKS", buf, sizeof(buf)) > 0) {
            return !(buf[0] == '1' || buf[0] == 't' || buf[0] == 'T' || buf[0] == 'y' || buf[0] == 'Y');
        }
        return true;
    }

    static constexpr size_t kPersonaNameCapacity = 256;

    static void LoadConfig() {
        ReFixOverlay::WaitForRestartParent();
        char exePath[MAX_PATH];
        GetModuleFileNameA(NULL, exePath, MAX_PATH);
        std::string exeDir(exePath);
        size_t lastSlash = exeDir.find_last_of("\\/");
        if (lastSlash != std::string::npos) exeDir = exeDir.substr(0, lastSlash + 1);

        char dllPathBuf[MAX_PATH] = {0};
        HMODULE hThisMod = NULL;
        GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCSTR)&UnrealSteamEmu::Initialize, &hThisMod);
        GetModuleFileNameA(hThisMod, dllPathBuf, MAX_PATH);
        std::string dllDir(dllPathBuf);
        size_t dSlash = dllDir.find_last_of("\\/");
        dllDir = (dSlash != std::string::npos) ? dllDir.substr(0, dSlash + 1) : exeDir;

        std::vector<std::string> iniCandidates = {
            exeDir + "ReFix.ini",
            dllDir + "ReFix.ini",
            exeDir + "..\\ReFix.ini",
            exeDir + "..\\..\\ReFix.ini",
            exeDir + "..\\..\\..\\ReFix.ini",
            exeDir + "..\\..\\..\\..\\ReFix.ini",
            ".\\ReFix.ini"
        };
        std::string iniPath = exeDir + "ReFix.ini";
        for (const auto& cand : iniCandidates) {
            if (GetFileAttributesA(cand.c_str()) != INVALID_FILE_ATTRIBUTES) {
                iniPath = cand;
                break;
            }
        }

        std::vector<std::string> nameFiles = {
            exeDir + "steam_settings\\force_account_name.txt",
            exeDir + "..\\steam_settings\\force_account_name.txt",
            exeDir + "..\\..\\steam_settings\\force_account_name.txt",
            exeDir + "..\\..\\..\\steam_settings\\force_account_name.txt"
        };
        std::string goldbergName = "";
        for (const auto& nf : nameFiles) {
            std::ifstream file(nf);
            if (file.is_open()) {
                std::string line;
                if (std::getline(file, line)) {
                    while (!line.empty() && (line.back() == '\r' || line.back() == '\n' || line.back() == ' ')) line.pop_back();
                    while (!line.empty() && line.front() == ' ') line.erase(line.begin());
                    if (!line.empty()) {
                        goldbergName = line;
                        break;
                    }
                }
            }
        }

        std::vector<std::string> sidFiles = {
            exeDir + "steam_settings\\force_steamid.txt",
            exeDir + "steam_settings\\user_steam_id.txt",
            exeDir + "..\\steam_settings\\force_steamid.txt",
            exeDir + "..\\steam_settings\\user_steam_id.txt",
            exeDir + "..\\..\\steam_settings\\force_steamid.txt",
            exeDir + "..\\..\\steam_settings\\user_steam_id.txt",
            exeDir + "..\\..\\..\\steam_settings\\force_steamid.txt",
            exeDir + "..\\..\\..\\steam_settings\\user_steam_id.txt"
        };
        uint64_t goldbergSteamId = 0;
        std::string goldbergSteamIdFile = "";
        for (const auto& sf : sidFiles) {
            std::ifstream file(sf);
            if (file.is_open()) {
                std::string line;
                if (std::getline(file, line)) {
                    uint64_t sid = _strtoui64(line.c_str(), nullptr, 10);
                    if (sid != 0) {
                        goldbergSteamId = sid;
                        goldbergSteamIdFile = sf;
                        break;
                    }
                }
            }
        }

        // 1. Resolve AppID first so multi-instance slot mutex can be keyed by AppID
        std::string appIdSource = "unknown";
        if (g_appID != 0 && g_appID != 480) {
            appIdSource = "adopted:" + std::to_string(g_appID);
        } else {
            char bufApp[64];
            GetPrivateProfileStringA("Unreal.Steam", "AppId", "", bufApp, sizeof(bufApp), iniPath.c_str());
            if (bufApp[0] && atoi(bufApp) != 0) {
                g_appID = (uint32_t)atoi(bufApp);
                appIdSource = "ini:[Unreal.Steam] AppId";
            } else {
                std::vector<std::string> appidTxtPaths = {
                    exeDir + "steam_appid.txt",
                    dllDir + "steam_appid.txt",
                    ".\\steam_appid.txt"
                };
                for (const auto& tp : appidTxtPaths) {
                    std::ifstream af(tp);
                    if (af.is_open()) {
                        std::string line;
                        if (std::getline(af, line)) {
                            uint32_t a = (uint32_t)atoi(line.c_str());
                            if (a != 0 && a != 480) {
                                g_appID = a;
                                appIdSource = "file:" + tp;
                                break;
                            }
                        }
                    }
                }
                if (g_appID == 0) {
                    GetPrivateProfileStringA("Steam", "RealAppId", "0", bufApp, sizeof(bufApp), iniPath.c_str());
                    if (bufApp[0] && strcmp(bufApp, "0") != 0 && strcmp(bufApp, "480") != 0) {
                        g_appID = (uint32_t)atoi(bufApp);
                        appIdSource = "ini:[Steam] RealAppId";
                    } else {
                        GetPrivateProfileStringA("Steam", "MaskAppId", "0", bufApp, sizeof(bufApp), iniPath.c_str());
                        if (bufApp[0] && strcmp(bufApp, "0") != 0 && strcmp(bufApp, "480") != 0) {
                            g_appID = (uint32_t)atoi(bufApp);
                            appIdSource = "ini:[Steam] MaskAppId";
                        }
                    }
                }
            }
        }
        if (g_appID == 0) {
            std::string appidTxtPath = exeDir + "steam_appid.txt";
            std::ifstream af(appidTxtPath);
            if (af.is_open()) {
                std::string line;
                if (std::getline(af, line)) {
                    uint32_t a = (uint32_t)atoi(line.c_str());
                    if (a != 0) {
                        g_appID = a;
                        appIdSource = "file:" + appidTxtPath;
                    }
                }
            }
        }
        if (g_appID == 0) {
            char envAppId[32] = { 0 };
            if (GetEnvironmentVariableA("SteamAppId", envAppId, sizeof(envAppId)) > 0 && envAppId[0]) {
                g_appID = (uint32_t)atoi(envAppId);
                if (g_appID != 0) appIdSource = "env:SteamAppId";
            } else if (GetEnvironmentVariableA("SteamGameId", envAppId, sizeof(envAppId)) > 0 && envAppId[0]) {
                g_appID = (uint32_t)atoi(envAppId);
                if (g_appID != 0) appIdSource = "env:SteamGameId";
            }
        }
        if (g_appID == 0) {
            g_appID = 480;
            appIdSource = "fallback:default(480)";
        }

        // 2. Multi-instance slot allocation (supports up to 16 concurrent instances per machine)
        int slot = AcquireInstanceSlot(g_appID);

        char bufGenuine[16] = { 0 };
        GetPrivateProfileStringA("Steam", "GenuineAuthTicket", "", bufGenuine, sizeof(bufGenuine), iniPath.c_str());
        g_genuineAuthTicket = !(_stricmp(bufGenuine, "false") == 0 || _stricmp(bufGenuine, "no") == 0 ||
                                _stricmp(bufGenuine, "off") == 0 || strcmp(bufGenuine, "0") == 0);

        // 3. Read SteamID configuration flags
        char bufAutoGen[16] = { 0 };
        GetPrivateProfileStringA("User", "AutoGenerateSteamId", "", bufAutoGen, sizeof(bufAutoGen), iniPath.c_str());
        if (!bufAutoGen[0]) {
            GetPrivateProfileStringA("Unreal.Steam", "AutoGenerateSteamId", "", bufAutoGen, sizeof(bufAutoGen), iniPath.c_str());
        }
        bool bAutoGenExplicitTrue = (_stricmp(bufAutoGen, "true") == 0 || strcmp(bufAutoGen, "1") == 0);

        char bufUseSteamClient[16] = { 0 };
        GetPrivateProfileStringA("User", "UseSteamClientSteamId", "", bufUseSteamClient, sizeof(bufUseSteamClient), iniPath.c_str());
        if (!bufUseSteamClient[0]) {
            GetPrivateProfileStringA("User", "UseSteamClient", "", bufUseSteamClient, sizeof(bufUseSteamClient), iniPath.c_str());
        }
        if (!bufUseSteamClient[0]) {
            GetPrivateProfileStringA("Unreal.Steam", "UseSteamClientSteamId", "", bufUseSteamClient, sizeof(bufUseSteamClient), iniPath.c_str());
        }
        bool bUseSteamClient = (_stricmp(bufUseSteamClient, "true") == 0 || strcmp(bufUseSteamClient, "1") == 0);

        char bufId[64] = { 0 };
        GetPrivateProfileStringA("User", "SteamId", "", bufId, sizeof(bufId), iniPath.c_str());
        if (!bufId[0]) {
            GetPrivateProfileStringA("Unreal.Steam", "SteamId", "", bufId, sizeof(bufId), iniPath.c_str());
        }

        if (_stricmp(bufId, "steam") == 0 || _stricmp(bufId, "client") == 0) {
            bUseSteamClient = true;
        } else if (_stricmp(bufId, "auto") == 0) {
            bAutoGenExplicitTrue = true;
        }

        // IdentityMode=auto (default): the SteamID belongs to this PC, not to the game folder. A patched
        // game copied to another PC as-is must not share the SteamID stored in ReFix.ini/steam_settings,
        // or both players would see each other as themselves. IdentityMode=fixed honours stored IDs.
        char bufIdentityMode[16] = { 0 };
        GetPrivateProfileStringA("User", "IdentityMode", "", bufIdentityMode, sizeof(bufIdentityMode), iniPath.c_str());
        bool bAutoIdentity;
        if (_stricmp(bufIdentityMode, "fixed") == 0) {
            bAutoIdentity = false;
        } else if (_stricmp(bufIdentityMode, "auto") == 0) {
            bAutoIdentity = true;
        } else {
            bAutoIdentity = !(_stricmp(bufAutoGen, "false") == 0 || strcmp(bufAutoGen, "0") == 0);
        }
        g_autoIdentity = bAutoIdentity;

        // 4. Resolve Persona Name
        std::string nameSource = "fallback:Player";
        char buf[256] = { 0 };
        // Priority 1: [User] Name
        GetPrivateProfileStringA("User", "Name", "", buf, sizeof(buf), iniPath.c_str());
        if (buf[0] != '\0') nameSource = "ini:[User] Name";
        // Priority 2: [Unreal.Steam] PersonaName
        if (buf[0] == '\0') {
            GetPrivateProfileStringA("Unreal.Steam", "PersonaName", "", buf, sizeof(buf), iniPath.c_str());
            if (buf[0] != '\0') nameSource = "ini:[Unreal.Steam] PersonaName";
        }
        // Priority 3: [User] PersonaName
        if (buf[0] == '\0') {
            GetPrivateProfileStringA("User", "PersonaName", "", buf, sizeof(buf), iniPath.c_str());
            if (buf[0] != '\0') nameSource = "ini:[User] PersonaName";
        }
        // Priority 4: [User] Username
        if (buf[0] == '\0') {
            GetPrivateProfileStringA("User", "Username", "", buf, sizeof(buf), iniPath.c_str());
            if (buf[0] != '\0') nameSource = "ini:[User] Username";
        }
        // Priority 5: Goldberg steam_settings/force_account_name.txt
        if (buf[0] == '\0' && !goldbergName.empty()) {
            strncpy_s(buf, sizeof(buf), goldbergName.c_str(), _TRUNCATE);
            nameSource = "file:steam_settings/force_account_name.txt";
        }
        // Priority 6: Steam client if requested
        if (buf[0] == '\0' && bUseSteamClient) {
            std::string scName = TryGetSteamClientPersonaName();
            if (!scName.empty()) {
                strncpy_s(buf, sizeof(buf), scName.c_str(), _TRUNCATE);
                nameSource = "steam_client:HKCU\\Software\\Valve\\Steam\\LastGameNameUsed";
            }
        }
        // Priority 7: Environment variables
        if (buf[0] == '\0') {
            char envName[128] = { 0 };
            if (GetEnvironmentVariableA("REFIX_STEAM_PERSONA_NAME", envName, sizeof(envName)) > 0 && envName[0]) {
                strncpy_s(buf, sizeof(buf), envName, _TRUNCATE);
                nameSource = "env:REFIX_STEAM_PERSONA_NAME";
            } else if (GetEnvironmentVariableA("REFIX_USER_NAME", envName, sizeof(envName)) > 0 && envName[0]) {
                strncpy_s(buf, sizeof(buf), envName, _TRUNCATE);
                nameSource = "env:REFIX_USER_NAME";
            } else if (GetEnvironmentVariableA("REFIX_USERNAME", envName, sizeof(envName)) > 0 && envName[0]) {
                strncpy_s(buf, sizeof(buf), envName, _TRUNCATE);
                nameSource = "env:REFIX_USERNAME";
            } else if (GetEnvironmentVariableA("SteamPersonaName", envName, sizeof(envName)) > 0 && envName[0]) {
                strncpy_s(buf, sizeof(buf), envName, _TRUNCATE);
                nameSource = "env:SteamPersonaName";
            }
        }
        if (buf[0] != '\0') {
            g_personaName = buf;
        } else {
            char osUser[256] = { 0 };
            DWORD osUserLen = sizeof(osUser);
            if (GetUserNameA(osUser, &osUserLen) && osUser[0]) {
                g_personaName = osUser;
                nameSource = "os:GetUserName";
            } else {
                g_personaName = "Player";
                nameSource = "fallback:Player";
            }
        }

        g_basePersonaName = g_personaName;
        // The overlay can rename the player while the game runs (Overlay_SetPersonaName). Reserved capacity
        // keeps the buffer GetPersonaName() hands out at the same address across renames.
        g_personaName.reserve(kPersonaNameCapacity);

        // 5. Resolve SteamID (explicit numeric configuration has strict precedence over auto-gen)
        std::string sidSource = "unknown";
        char envSid[64] = { 0 };
        if (GetEnvironmentVariableA("REFIX_STEAM_ID", envSid, sizeof(envSid)) > 0 && envSid[0]) {
        } else if (GetEnvironmentVariableA("REFIX_STEAMID", envSid, sizeof(envSid)) > 0 && envSid[0]) {
        } else if (GetEnvironmentVariableA("SteamID", envSid, sizeof(envSid)) > 0 && envSid[0]) {
        } else if (GetEnvironmentVariableA("SteamId", envSid, sizeof(envSid)) > 0 && envSid[0]) {
        }

        if (envSid[0]) {
            if (_stricmp(envSid, "auto") == 0) {
                g_localSteamID = GenerateDeterministicSteamID();
                sidSource = "env:auto->GenerateDeterministicSteamID";
            } else if (_stricmp(envSid, "steam") == 0 || _stricmp(envSid, "client") == 0) {
                uint64_t scId = TryGetSteamClientActiveSteamID();
                if (scId != 0) {
                    g_localSteamID = scId;
                    sidSource = "env:steam->SteamClientRegistry";
                } else {
                    g_localSteamID = GenerateDeterministicSteamID();
                    sidSource = "env:steam->fallback:GenerateDeterministicSteamID";
                }
            } else {
                g_localSteamID = _strtoui64(envSid, nullptr, 10);
                if (g_localSteamID != 0) sidSource = "env:numeric";
            }
        }

        // ReFix LAN profile (IdentityMode=auto): resolve when no SteamID was forced via environment,
        // or whenever REFIX_PROFILE_ID explicitly requests a profile (e.g. profile switch restart).
        char envProfileId[64] = { 0 };
        bool hasExplicitProfile = (GetEnvironmentVariableA("REFIX_PROFILE_ID", envProfileId, sizeof(envProfileId)) > 0 && envProfileId[0] != '\0');
        bool profileIdentity = false;
        if (bAutoIdentity && (!envSid[0] || hasExplicitProfile)) {
            ReFixOverlay::Identity profile;
            if (ReFixOverlay::ResolveIdentity(g_appID, iniPath, profile) && profile.steamId != 0) {
                profileIdentity = true;
                g_localSteamID = profile.steamId;
                sidSource = "profile";
                if (!profile.name.empty()) {
                    g_personaName = profile.name;
                    g_basePersonaName = profile.name;
                    nameSource = "profile";
                }
            }
        }

        if (g_localSteamID == 0 && bAutoIdentity) {
            g_localSteamID = GenerateDeterministicSteamID();
            sidSource = "IdentityMode=auto->GenerateDeterministicSteamID(MachineGuid)";
        }

        if (g_localSteamID == 0) {
            // Explicit numeric ID in INI takes precedence before auto-gen
            if (bufId[0] && _stricmp(bufId, "auto") != 0 && _stricmp(bufId, "steam") != 0 && _stricmp(bufId, "client") != 0) {
                uint64_t explicitId = _strtoui64(bufId, nullptr, 10);
                if (explicitId != 0) {
                    g_localSteamID = explicitId;
                    sidSource = "ini:SteamId";
                }
            }
        }

        if (g_localSteamID == 0 && goldbergSteamId != 0) {
            g_localSteamID = goldbergSteamId;
            sidSource = "file:" + goldbergSteamIdFile;
        }

        if (g_localSteamID == 0) {
            if (bUseSteamClient) {
                uint64_t scId = TryGetSteamClientActiveSteamID();
                if (scId != 0) {
                    g_localSteamID = scId;
                    sidSource = "steam_client:HKCU\\Software\\Valve\\Steam";
                }
            }
        }

        if (g_localSteamID == 0) {
            g_localSteamID = GenerateDeterministicSteamID();
            sidSource = bAutoGenExplicitTrue ? "ini:AutoGenerateSteamId=true->GenerateDeterministicSteamID" : "default:GenerateDeterministicSteamID";
        }

        // Apply slot offset to SteamID if multi-instance slot > 0 (strictly guaranteed across all sources)
        if (slot > 0 && !profileIdentity) {
            g_localSteamID += slot;
            sidSource += "+slot" + std::to_string(slot);
        }

        // Guarantee strictly unique SteamID across all local concurrent instances
        if (g_hSteamIdMutex != NULL) {
            CloseHandle(g_hSteamIdMutex);
            g_hSteamIdMutex = NULL;
        }
        while (true) {
            char mName[128];
            snprintf(mName, sizeof(mName), "Local\\ReFix_SteamID_%llu", (unsigned long long)g_localSteamID);
            g_hSteamIdMutex = CreateMutexA(NULL, FALSE, mName);
            if (g_hSteamIdMutex && GetLastError() != ERROR_ALREADY_EXISTS) {
                break;
            }
            if (g_hSteamIdMutex) {
                CloseHandle(g_hSteamIdMutex);
                g_hSteamIdMutex = NULL;
            }
            g_localSteamID++;
            sidSource += "+unique_offset";
        }

        char envNoLegacy[16] = { 0 };
        bool noLegacySet = (GetEnvironmentVariableA("REFIX_DISABLE_LEGACY_FALLBACKS", envNoLegacy, sizeof(envNoLegacy)) > 0);
        bool legacyFallbackActive = ShouldUseLegacyFallback();

        ReFixLog("[ConfigDiag] ExePath: '%s'", exePath);
        ReFixLog("[ConfigDiag] Selected IniPath: '%s'", iniPath.c_str());
        ReFixLog("[ConfigDiag] Multi-Instance Slot: %d", slot);
        ReFixLog("[ConfigDiag] IdentityMode: %s", bAutoIdentity ? "auto" : "fixed");
        ReFixLog("[ConfigDiag] SteamID Source: '%s' -> %llu", sidSource.c_str(), g_localSteamID);
        ReFixLog("[ConfigDiag] AppID Source: '%s' -> %u", appIdSource.c_str(), g_appID);
        ReFixLog("[ConfigDiag] Persona Name Source: '%s' -> '%s'", nameSource.c_str(), g_personaName.c_str());
        ReFixLog("[ConfigDiag] REFIX_DISABLE_LEGACY_FALLBACKS: %s (Value='%s', LegacyFallbackActive=%s)",
            noLegacySet ? "SET" : "NOT SET",
            noLegacySet ? envNoLegacy : "",
            legacyFallbackActive ? "TRUE" : "FALSE");

        g_language.reserve(32);
        g_activeIniPath = iniPath;
        char bufLang[64] = {};
        GetPrivateProfileStringA("Unreal.Steam", "Language", "", bufLang, sizeof(bufLang), iniPath.c_str());
        if (bufLang[0] == '\0') {
            GetPrivateProfileStringA("Steam", "Language", "", bufLang, sizeof(bufLang), iniPath.c_str());
        }
        if (bufLang[0] != '\0') {
            g_language = bufLang;
        } else {
            g_language = DetectSystemSteamLanguage();
        }
        SetEnvironmentVariableA("SteamLanguage", g_language.c_str());

        // Check force_listen_port.txt in steam_settings if present
        std::vector<std::string> portFiles = {
            exeDir + "steam_settings\\force_listen_port.txt",
            exeDir + "..\\steam_settings\\force_listen_port.txt",
            exeDir + "..\\..\\steam_settings\\force_listen_port.txt",
            exeDir + "..\\..\\..\\steam_settings\\force_listen_port.txt"
        };
        for (const auto& pf : portFiles) {
            std::ifstream file(pf);
            if (file.is_open()) {
                std::string line;
                if (std::getline(file, line)) {
                    int p = atoi(line.c_str());
                    if (p > 0 && p <= 65535) {
                        g_listenPort = (uint16_t)p;
                        break;
                    }
                }
            }
        }

        if (g_listenPort == 0) {
            g_listenPort = (uint16_t)GetPrivateProfileIntA("Unreal.Networking", "ListenPort", 47584, iniPath.c_str());
            if (g_listenPort == 0) g_listenPort = 47584;
        }

        char envPort[32] = { 0 };
        if (GetEnvironmentVariableA("REFIX_LISTEN_PORT", envPort, sizeof(envPort)) > 0) {
            int p = atoi(envPort);
            if (p > 0 && p <= 65535) g_listenPort = (uint16_t)p;
        }

        if (slot > 0) {
            g_listenPort = (uint16_t)(g_listenPort + slot);
            ReFixLog("[ConfigDiag] Multi-instance listen port adjusted to %u for slot %d", g_listenPort, slot);
        }

        GetPrivateProfileStringA("Network", "CustomBroadcasts", "", buf, sizeof(buf), iniPath.c_str());
        if (!buf[0]) {
            GetPrivateProfileStringA("Unreal.Networking", "CustomBroadcasts", "", buf, sizeof(buf), iniPath.c_str());
        }
        g_customBroadcasts = buf;

        if (g_customBroadcasts.empty()) {
            std::vector<std::string> cbFiles = {
                exeDir + "steam_settings\\custom_broadcasts.txt",
                exeDir + "..\\steam_settings\\custom_broadcasts.txt",
                exeDir + "..\\..\\steam_settings\\custom_broadcasts.txt"
            };
            for (const auto& cbf : cbFiles) {
                FILE* f = fopen(cbf.c_str(), "r");
                if (f) {
                    char lineBuf[256];
                    while (fgets(lineBuf, sizeof(lineBuf), f)) {
                        std::string l(lineBuf);
                        while (!l.empty() && (l.back() == '\r' || l.back() == '\n' || l.back() == ' ')) l.pop_back();
                        if (!l.empty()) {
                            if (!g_customBroadcasts.empty()) g_customBroadcasts += ",";
                            g_customBroadcasts += l;
                        }
                    }
                    fclose(f);
                    break;
                }
            }
        }

        // LanCore::Initialize hands these targets to the LAN transport on the discovery port; setting them here
        // too (on the game port) overwrote that and sent discovery beacons where nobody listens.

        char bufBypass[16];
        GetPrivateProfileStringA("Unreal.Steam", "BypassLicenseCheck", "true", bufBypass, sizeof(bufBypass), iniPath.c_str());
        g_bypassLicenseCheck = (_stricmp(bufBypass, "true") == 0 || strcmp(bufBypass, "1") == 0);

        char bufDLC[512] = { 0 };
        GetPrivateProfileStringA("Unreal.Steam", "UnlockDLCs", "", bufDLC, sizeof(bufDLC), iniPath.c_str());
        if (bufDLC[0]) {
            char* nextToken = nullptr;
            char* tok = strtok_s(bufDLC, ",; ", &nextToken);
            while (tok) {
                uint32_t dlcId = (uint32_t)atoi(tok);
                if (dlcId > 0) g_unlockedDLCs.insert(dlcId);
                tok = strtok_s(nullptr, ",; ", &nextToken);
            }
        }

        // Export identity environment variables for EOSSDK and all subsystems
        SetEnvironmentVariableA("REFIX_STEAM_PERSONA_NAME", g_personaName.c_str());
        SetEnvironmentVariableA("REFIX_USER_NAME", g_personaName.c_str());
        SetEnvironmentVariableA("REFIX_USERNAME", g_personaName.c_str());
        SetEnvironmentVariableA("SteamPersonaName", g_personaName.c_str());

        char sidStr[32];
        sprintf_s(sidStr, "%llu", g_localSteamID);
        SetEnvironmentVariableA("REFIX_STEAM_ID", sidStr);
        SetEnvironmentVariableA("REFIX_STEAMID", sidStr);
        SetEnvironmentVariableA("SteamID", sidStr);
        SetEnvironmentVariableA("SteamId", sidStr);

        // Apply Steam AppID environment variables
        char appIdStr[32];
        sprintf_s(appIdStr, "%u", g_appID);
        SetEnvironmentVariableA("SteamAppId", appIdStr);
        SetEnvironmentVariableA("SteamGameId", appIdStr);
        SetEnvironmentVariableA("STEAM_COMPAT_APP_ID", appIdStr);
    }

    // =========================================================================
    // CALLBACKS & CALLRESULTS ENGINE
    // =========================================================================
    struct QueuedCallbackItem {
        int iCallback;
        std::vector<uint8_t> data;
        std::chrono::steady_clock::time_point triggerTime;
        bool isGameServer;
        bool manualQueued = false; // already handed to the SteamAPI_ManualDispatch queue
        bool fnDispatched = false;
    };

    struct QueuedCallResultItem {
        uint64_t hAPICall;
        int iCallback;
        std::vector<uint8_t> data;
        bool completed;
        bool failed;
        bool listenerDispatched = false;
        std::chrono::steady_clock::time_point triggerTime;
    };

    static std::multimap<int, CCallbackBase*> g_clientCallbacks;
    static std::multimap<int, CCallbackBase*> g_serverCallbacks;
    static std::map<uint64_t, CCallbackBase*> g_callResultListeners;

    static std::vector<QueuedCallbackItem> g_callbackQueue;
    static std::vector<QueuedCallbackItem> g_manualCallbackQueue;
    static std::vector<QueuedCallbackItem> g_manualServerCallbackQueue;
    static std::map<uint64_t, QueuedCallResultItem> g_callResultMap;
    static bool g_bManualDispatchUsed = false;

    // Until the game uses manual dispatch nothing drains these queues: keep only the newest entries.
    static void PushManualCallbackTo(std::vector<QueuedCallbackItem>& q, const QueuedCallbackItem& item, bool atFront = false) {
        constexpr size_t kIdleManualQueueCap = 256;
        if (!g_bManualDispatchUsed && q.size() >= kIdleManualQueueCap) {
            q.erase(q.begin());
        }
        if (atFront) {
            q.insert(q.begin(), item);
        } else {
            q.push_back(item);
        }
    }

    static void PushManualCallback(const QueuedCallbackItem& item, bool atFront = false) {
        PushManualCallbackTo(g_manualCallbackQueue, item, atFront);
    }

    void RegisterCallback(CCallbackBase* pCallback, int iCallback) {
        if (!pCallback) return;
        std::lock_guard<std::recursive_mutex> lock(g_emuMutex);

        CCallbackMgr::Register(pCallback, iCallback);

        if (CCallbackMgr::IsGameServer(pCallback)) {
            g_serverCallbacks.insert({ iCallback, pCallback });
        } else {
            g_clientCallbacks.insert({ iCallback, pCallback });
        }
        ReFixLog("[UnrealSteam] RegisterCallback: iCallback=%d, pCallback=%p (isServer=%d)",
                 iCallback, pCallback, CCallbackMgr::IsGameServer(pCallback));
    }

    void UnregisterCallback(CCallbackBase* pCallback) {
        if (!pCallback) return;
        std::lock_guard<std::recursive_mutex> lock(g_emuMutex);

        CCallbackMgr::Unregister(pCallback);

        for (auto it = g_clientCallbacks.begin(); it != g_clientCallbacks.end(); ) {
            if (it->second == pCallback) it = g_clientCallbacks.erase(it);
            else ++it;
        }
        for (auto it = g_serverCallbacks.begin(); it != g_serverCallbacks.end(); ) {
            if (it->second == pCallback) it = g_serverCallbacks.erase(it);
            else ++it;
        }
    }

    void RegisterCallResult(CCallbackBase* pCallback, uint64_t hAPICall) {
        if (!pCallback || hAPICall == 0) return;
        std::lock_guard<std::recursive_mutex> lock(g_emuMutex);

        g_callResultListeners[hAPICall] = pCallback;
        ReFixLog("[UnrealSteam] RegisterCallResult: hAPICall=%llu, pCallback=%p", hAPICall, pCallback);
    }

    bool HasClientCallback(int iCallback) {
        std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
        // ManualDispatch callers poll callbacks directly without RegisterCallback.
        return g_bManualDispatchUsed || g_clientCallbacks.find(iCallback) != g_clientCallbacks.end();
    }

    void UnregisterCallResult(CCallbackBase* pCallback, uint64_t hAPICall) {
        if (!pCallback || hAPICall == 0) return;
        std::lock_guard<std::recursive_mutex> lock(g_emuMutex);

        auto it = g_callResultListeners.find(hAPICall);
        if (it != g_callResultListeners.end() && it->second == pCallback) {
            g_callResultListeners.erase(it);
        }
    }

    uint64_t PostCallResult(int iCallback, const void* pData, size_t dataSize, double delaySeconds) {
        std::lock_guard<std::recursive_mutex> lock(g_emuMutex);

        uint64_t hAPICall = ++g_nextAPICall;
        QueuedCallResultItem item;
        item.hAPICall = hAPICall;
        item.iCallback = iCallback;
        if (pData && dataSize > 0) {
            item.data.assign((const uint8_t*)pData, (const uint8_t*)pData + dataSize);
        }
        item.completed = false;
        item.failed = false;
        item.triggerTime = std::chrono::steady_clock::now() + std::chrono::milliseconds((int)(delaySeconds * 1000.0));

        g_callResultMap[hAPICall] = item;
        ReFixLog("[UnrealSteam] PostCallResult: hAPICall=%llu, iCallback=%d, size=%zu, delay=%.3fs",
                 hAPICall, iCallback, dataSize, delaySeconds);
        return hAPICall;
    }

    void PostCallback(int iCallback, const void* pData, size_t dataSize, double delaySeconds) {
        std::lock_guard<std::recursive_mutex> lock(g_emuMutex);

        // Deduplicate pending LobbyDataUpdate_t per queue independently:
        // SteamAPI_RunCallbacks() games never drain g_manualCallbackQueue, so a stale
        // unpopped manual entry must never suppress delivery to g_callbackQueue.
        bool updatedManual = false;
        bool updatedCallback = false;
        if (iCallback == LobbyDataUpdate_t::k_iCallback && pData && dataSize >= sizeof(LobbyDataUpdate_t)) {
            const auto* ldu = reinterpret_cast<const LobbyDataUpdate_t*>(pData);
            auto updateExistingLdu = [&](std::vector<QueuedCallbackItem>& qVec) -> bool {
                for (auto& q : qVec) {
                    if (q.iCallback == LobbyDataUpdate_t::k_iCallback && q.data.size() >= sizeof(LobbyDataUpdate_t)) {
                        auto* existing = reinterpret_cast<LobbyDataUpdate_t*>(q.data.data());
                        if (existing->m_ulSteamIDLobby == ldu->m_ulSteamIDLobby &&
                            existing->m_ulSteamIDMember == ldu->m_ulSteamIDMember) {
                            *existing = *ldu;
                            return true;
                        }
                    }
                }
                return false;
            };
            if (delaySeconds <= 0.0) {
                updatedManual = updateExistingLdu(g_manualCallbackQueue);
            }
            updatedCallback = updateExistingLdu(g_callbackQueue);
            if (updatedManual && updatedCallback) return;
        }

        QueuedCallbackItem item;
        item.iCallback = iCallback;
        if (pData && dataSize > 0) {
            item.data.assign((const uint8_t*)pData, (const uint8_t*)pData + dataSize);
        }
        item.triggerTime = std::chrono::steady_clock::now() + std::chrono::milliseconds((int)(delaySeconds * 1000.0));
        item.isGameServer = false;
        if (delaySeconds <= 0.0) {
            item.manualQueued = true;
            if (!updatedManual) {
                PushManualCallback(item);
            }
        }

        if (!updatedCallback) {
            g_callbackQueue.push_back(item);

            // Cross-pipe dispatch for callbacks relevant to both client and game server (1202: P2PSessionRequest, 201: GSClientApprove, 143: GSClientDeny)
            if (g_bGameServerInitialized && (iCallback == 1202 || iCallback == 201 || iCallback == 143)) {
                QueuedCallbackItem sItem = item;
                sItem.isGameServer = true;
                if (delaySeconds <= 0.0) {
                    PushManualCallbackTo(g_manualServerCallbackQueue, sItem);
                }
                g_callbackQueue.push_back(sItem);
            }
        }
    }

    void PostGameServerCallback(int iCallback, const void* pData, size_t dataSize, double delaySeconds) {
        std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
        QueuedCallbackItem item;
        item.iCallback = iCallback;
        if (pData && dataSize > 0) item.data.assign((const uint8_t*)pData, (const uint8_t*)pData + dataSize);
        item.triggerTime = std::chrono::steady_clock::now() + std::chrono::milliseconds((int)(delaySeconds * 1000.0));
        item.isGameServer = true;
        if (delaySeconds <= 0.0) {
            item.manualQueued = true;
            PushManualCallbackTo(g_manualServerCallbackQueue, item);
        }
        g_callbackQueue.push_back(item);

        // Cross-pipe dispatch to client pipe
        if (iCallback == 1202 || iCallback == 201 || iCallback == 143) {
            QueuedCallbackItem cItem = item;
            cItem.isGameServer = false;
            if (delaySeconds <= 0.0) {
                PushManualCallback(cItem);
            }
            g_callbackQueue.push_back(cItem);
        }
    }

    static void DrainPendingSearches(bool forceAll = false);

    bool IsAPICallCompleted(uint64_t hAPICall, bool* pbFailed) {
        DrainPendingSearches(false);
        std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
        auto it = g_callResultMap.find(hAPICall);
        if (it == g_callResultMap.end()) return false;
        if (pbFailed) *pbFailed = it->second.failed;
        return it->second.completed;
    }

    bool GetAPICallResult(uint64_t hAPICall, void* pCallback, int cubCallback, int iCallbackExpected, bool* pbFailed) {
        std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
        auto it = g_callResultMap.find(hAPICall);
        if (it == g_callResultMap.end()) return false;
        if (!it->second.completed) return false;
        if (pbFailed) *pbFailed = it->second.failed;

        if (pCallback && cubCallback > 0) {
            size_t copyLen = (std::min)((size_t)cubCallback, it->second.data.size());
            memcpy(pCallback, it->second.data.data(), copyLen);
        }
        return true;
    }

    int GetAPICallFailureReason(uint64_t hAPICall) {
        std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
        auto it = g_callResultMap.find(hAPICall);
        if (it == g_callResultMap.end()) return 2; // k_ESteamAPICallFailureInvalidHandle
        if (!it->second.completed) return -1;     // k_ESteamAPICallFailureNone
        if (it->second.failed) return 1;          // k_ESteamAPICallFailureNetworkFailure
        return -1;                                // k_ESteamAPICallFailureNone
    }

    // =========================================================================
    // LAN NETWORKING & LOBBIES
    // =========================================================================
    struct LobbyInfo {
        uint64_t id;
        uint64_t owner;
        ELobbyType type;
        int maxMembers;
        bool joinable;
        bool isInvitePlaceholder = false;
        bool isEosShadow = false;
        std::vector<uint64_t> members;
        std::map<std::string, std::string> data;
        std::map<uint64_t, std::map<std::string, std::string>> memberData;
        uint32_t gameServerIP;
        uint16_t gameServerPort;
        uint64_t gameServerSteamID;
        std::chrono::steady_clock::time_point lastSeen;
    };

    static std::map<uint64_t, LobbyInfo> g_lobbies;

    static bool HasEosShadowMarker(const std::map<std::string, std::string>& attrs) {
        return attrs.find("refix_eos_parts") != attrs.end() ||
               attrs.find("refix_eos_id") != attrs.end() ||
               attrs.find("refix_eos_0") != attrs.end();
    }

    static bool IsEosShadowLobbyLocked(uint64_t lobbyId) {
        if (lobbyId == 0) return false;
        auto it = g_lobbies.find(lobbyId);
        if (it != g_lobbies.end()) {
            if (it->second.isEosShadow || HasEosShadowMarker(it->second.data)) {
                return true;
            }
        }
        const std::string coreId = refix::steam::SteamLobbyRegistry::Get().GetCoreLobbyId(lobbyId);
        if (!coreId.empty()) {
            auto rec = refix::lan::ILanCore::Get().Lobby().GetLobby(coreId);
            if (rec && (rec->attributes.find("refix_eos_parts") != rec->attributes.end() ||
                        rec->attributes.find("refix_eos_id") != rec->attributes.end() ||
                        rec->attributes.find("refix_eos_0") != rec->attributes.end())) {
                return true;
            }
        }
        return false;
    }

    static bool IsEosShadowLobby(uint64_t lobbyId) {
        if (lobbyId == 0) return false;
        std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
        return IsEosShadowLobbyLocked(lobbyId);
    }

    static uint64_t FindPreferredLobbyLocked(uint64_t excludeLobbyId = 0) {
        uint64_t shadowFallback = 0;
        for (const auto& kv : g_lobbies) {
            if (kv.first == 0 || kv.first == excludeLobbyId || kv.second.isInvitePlaceholder) continue;
            const bool isLocalMember =
                kv.second.owner == g_localSteamID ||
                std::find(kv.second.members.begin(), kv.second.members.end(), g_localSteamID) != kv.second.members.end();
            if (!isLocalMember) continue;
            if (!IsEosShadowLobbyLocked(kv.first)) {
                return kv.first;
            }
            if (shadowFallback == 0) shadowFallback = kv.first;
        }
        return shadowFallback;
    }

    static uint64_t GetPreferredActiveLobbyID() {
        std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
        const uint64_t cur = g_activeLobbyID.load();
        if (cur != 0 && !IsEosShadowLobbyLocked(cur)) {
            return cur;
        }
        const uint64_t preferred = FindPreferredLobbyLocked();
        return preferred != 0 ? preferred : cur;
    }

    static void SetActiveLobbyPreferringNative(uint64_t candidateLobbyId) {
        if (candidateLobbyId == 0) return;
        std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
        const uint64_t cur = g_activeLobbyID.load();
        if (cur != 0 && cur != candidateLobbyId && !IsEosShadowLobbyLocked(cur) && IsEosShadowLobbyLocked(candidateLobbyId)) {
            return;
        }
        g_activeLobbyID.store(candidateLobbyId);
    }

    static void ClearActiveLobbyAndFallback(uint64_t leftLobbyId) {
        std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
        if (g_activeLobbyID.load() == leftLobbyId) {
            g_activeLobbyID.store(FindPreferredLobbyLocked(leftLobbyId));
        }
    }

    // Centralized 1:1 bidirectional lobby mapping is managed by refix::steam::SteamLobbyRegistry

    struct PendingJoin {
        std::vector<SteamAPICall_t> callHandles;
        uint64_t steamLobbyId = 0;
        std::string coreLobbyId;
        std::chrono::steady_clock::time_point requestTime;
    };
    static std::unordered_map<std::string, PendingJoin> g_pendingJoins;

    struct PendingLobbyDataRequest {
        uint64_t lobbyId = 0;
        std::chrono::steady_clock::time_point startTime;
        std::chrono::steady_clock::time_point lastQueryTime;
    };
    static std::vector<PendingLobbyDataRequest> g_pendingLobbyDataRequests;

    struct PendingSearch {
        SteamAPICall_t callHandle = 0;
        std::chrono::steady_clock::time_point startTime;
        refix::lan::MatchmakingCriteria criteria;
    };
    static std::vector<PendingSearch> g_pendingSearches;
    static refix::lan::MatchmakingCriteria g_pendingSearchCriteria;
    static std::vector<uint64_t> g_lastMatchmakingResults;

#if REFIX_STEAM_LINK
    static refix::steamlink::OfficialLobbySearchQuery g_pendingOfficialQuery;

    struct PendingOfficialCall {
        enum class Kind { Search, Create, Join };
        Kind kind = Kind::Search;
        SteamAPICall_t hCall = 0;
        bool failed = false;
        std::vector<refix::steamlink::OfficialLobbySnapshot> snaps;
        int32_t createResult = 2;
        uint64_t lobbyId = 0;
        uint32_t chatPerms = 0;
        bool locked = false;
        uint32_t enterResp = 2;
    };
    static std::vector<PendingOfficialCall> g_pendingOfficialCalls;

    static void ApplyOfficialLobbySnapshotLocked(const refix::steamlink::OfficialLobbySnapshot& snap) {
        LobbyInfo& lob = g_lobbies[snap.lobbyId];
        lob.id = snap.lobbyId;
        lob.owner = snap.owner;
        lob.maxMembers = snap.maxMembers;
        lob.joinable = true;
        lob.members = snap.members;
        lob.data.clear();
        for (const auto& [k, v] : snap.data) lob.data[k] = v;
        if (snap.hasGameServer) {
            lob.gameServerIP = snap.gsIp;
            lob.gameServerPort = snap.gsPort;
            lob.gameServerSteamID = snap.gsSteamId;
        }
        lob.lastSeen = std::chrono::steady_clock::now();
    }

    static void EnsureOfficialLobbyCallbacks() {
        static std::atomic<bool> s_registered{ false };
        if (s_registered.exchange(true)) return;
        refix::steamlink::SetOfficialLobbyCallbacks(
            [](const refix::steamlink::OfficialLobbySnapshot& snap) {
                std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
                ApplyOfficialLobbySnapshotLocked(snap);
            },
            [](uint64_t lobbyId, uint64_t memberId, bool success) {
                LobbyDataUpdate_t ldu = {};
                ldu.m_ulSteamIDLobby = lobbyId;
                ldu.m_ulSteamIDMember = memberId;
                ldu.m_bSuccess = success ? 1 : 0;
                PostCallback(LobbyDataUpdate_t::k_iCallback, &ldu, sizeof(ldu));
            },
            [](uint64_t lobbyId, uint64_t userChanged, uint64_t makingChange, uint32_t stateChange) {
                LobbyChatUpdate_t cu = {};
                cu.m_ulSteamIDLobby = lobbyId;
                cu.m_ulSteamIDUserChanged = userChanged;
                cu.m_ulSteamIDMakingChange = makingChange;
                cu.m_rgfChatMemberStateChange = stateChange;
                PostCallback(LobbyChatUpdate_t::k_iCallback, &cu, sizeof(cu));
            });
    }
#endif

    static uint32_t ComputeLobbyAccountId(const std::string& coreLobbyId) {
        return refix::steam::ComputeLobbyAccountId(coreLobbyId);
    }

    static uint64_t ComputeLobbySteamID(const std::string& coreLobbyId) {
        return refix::steam::ComputeLobbySteamID(coreLobbyId);
    }

    static std::string GetCoreLobbyId(uint64_t steamLobbyId) {
        return refix::steam::SteamLobbyRegistry::Get().GetCoreLobbyId(steamLobbyId);
    }

    uint64_t EnsureSteamLobbyID(const std::string& coreLobbyId, uint64_t fallbackId) {
        uint64_t steamLobbyId = refix::steam::SteamLobbyRegistry::Get().EnsureSteamLobbyID(coreLobbyId, fallbackId);
        if (steamLobbyId == 0 && !coreLobbyId.empty()) {
            ReFixLog("[UnrealSteam] LOBBY COLLISION REJECTED: coreId='%s' on fallbackId=%llu",
                     coreLobbyId.c_str(), fallbackId);
        }
        return steamLobbyId;
    }

    void ResetResidualLobbyState(uint64_t lobbyId) {
        std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
        if (g_activeLobbyID.load() == lobbyId) {
            g_activeLobbyID.store(0);
        }
        auto it = g_lobbies.find(lobbyId);
        if (it != g_lobbies.end()) {
            auto& members = it->second.members;
            members.erase(std::remove(members.begin(), members.end(), g_localSteamID), members.end());
        }
        std::string coreId = GetCoreLobbyId(lobbyId);
        if (!coreId.empty()) {
            g_pendingJoins.erase(coreId);
        }
        ReFixLog("[UnrealSteam] ResetResidualLobbyState for lobby %llu (coreId='%s')", lobbyId, coreId.c_str());
    }

    // --- Lobby chat ----------------------------------------------------------------------------------
    // Source matchmaking (Left 4 Dead, Garry's Mod) negotiates a join over lobby chat messages; with
    // SendLobbyChatMsg a no-op the joiner waited ~5 s, gave up and opened a lobby of its own.
    // Messages travel on a reserved LanCore channel to every member, and back to the sender as Steam does.
    static constexpr uint8_t kLobbyChatChannel = 249;
    static constexpr uint32_t kLobbyChatMagic = 0x4D434C52; // "RLCM"

    struct LobbyChatEntry {
        uint64_t sender;
        uint8_t type;
        std::vector<uint8_t> data;
    };
    static std::map<uint64_t, std::vector<LobbyChatEntry>> g_lobbyChat;

    static void DeliverLobbyChat(uint64_t lobbyId, uint64_t sender, uint8_t type, const uint8_t* data, size_t len) {
        LobbyChatMsg_t msg = {};
        {
            std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
            auto& log = g_lobbyChat[lobbyId];
            log.push_back({ sender, type, std::vector<uint8_t>(data, data + len) });
            msg.m_iChatID = (uint32)(log.size() - 1);
        }
        msg.m_ulSteamIDLobby = lobbyId;
        msg.m_ulSteamIDUser = sender;
        msg.m_eChatEntryType = type;
        PostCallback(LobbyChatMsg_t::k_iCallback, &msg, sizeof(msg));
    }

    static bool SendLobbyChat(uint64_t lobbyId, const void* data, int len) {
        if (!data || len <= 0) return false;
        // Wire packet: [magic 4B][lobbyId 8B][senderSteamId 8B][type 1B][data...]
        std::vector<uint8_t> wire(sizeof(uint32_t) + sizeof(uint64_t) + sizeof(uint64_t) + 1 + (size_t)len);
        memcpy(wire.data(), &kLobbyChatMagic, sizeof(uint32_t));
        memcpy(wire.data() + 4, &lobbyId, sizeof(uint64_t));
        memcpy(wire.data() + 12, &g_localSteamID, sizeof(uint64_t));
        wire[20] = (uint8_t)k_EChatEntryTypeChatMsg;
        memcpy(wire.data() + 21, data, (size_t)len);

        auto& core = refix::lan::ILanCore::Get();
        const std::string coreLobbyId = GetCoreLobbyId(lobbyId);
        std::optional<refix::lan::LobbyRecord> rec;
        if (!coreLobbyId.empty()) rec = core.Lobby().GetLobby(coreLobbyId);
        int sent = 0;
        if (rec) {
            const auto self = core.Identity().GetLocalPeerId();
            if (rec->ownerPeerId != self) {
                auto ownerPeer = core.Peers().FindByPeerId(rec->ownerPeerId);
                refix::lan::LanEndpoint ep = (ownerPeer && ownerPeer->endpoint.IsValid()) ? ownerPeer->endpoint : rec->hostEndpoint;
                if (ep.IsValid() &&
                    core.Transport().SendReliable(rec->ownerPeerId, ep, kLobbyChatChannel, wire.data(), wire.size()))
                    ++sent;
            }
            for (const auto& m : rec->members) {
                if (m.peerId == self || m.peerId == rec->ownerPeerId) continue;
                auto peer = core.Peers().FindByPeerId(m.peerId);
                refix::lan::LanEndpoint ep = (peer && peer->endpoint.IsValid()) ? peer->endpoint : m.endpoint;
                if (ep.IsValid() &&
                    core.Transport().SendReliable(m.peerId, ep, kLobbyChatChannel, wire.data(), wire.size()))
                    ++sent;
            }
        }
        DeliverLobbyChat(lobbyId, g_localSteamID, (uint8_t)k_EChatEntryTypeChatMsg, (const uint8_t*)data, (size_t)len);
        ReFixLog("[UnrealSteam] SendLobbyChatMsg: lobby %llu, %d bytes -> %d member(s)", lobbyId, len, sent);
        return true;
    }

    // Returns true when the packet was a lobby chat message (consumed).
    static bool ReceiveLobbyChat(uint64_t sender, uint8_t channel, const std::vector<uint8_t>& payload) {
        if (channel != kLobbyChatChannel || payload.size() < 13) return false;
        uint32_t magic = 0;
        memcpy(&magic, payload.data(), sizeof(magic));
        if (magic != kLobbyChatMagic) return false;
        uint64_t lobbyId = 0;
        memcpy(&lobbyId, payload.data() + 4, sizeof(lobbyId));

        uint64_t senderSteamId = sender;
        uint8_t entryType = 0;
        const uint8_t* msgData = nullptr;
        size_t msgLen = 0;

        if (payload.size() >= 21) {
            uint64_t embeddedSender = 0;
            memcpy(&embeddedSender, payload.data() + 12, sizeof(embeddedSender));
            if (embeddedSender != 0) {
                senderSteamId = embeddedSender;
            }
            entryType = payload[20];
            msgData = payload.data() + 21;
            msgLen = payload.size() - 21;
        } else {
            entryType = payload[12];
            msgData = payload.data() + 13;
            msgLen = payload.size() - 13;
        }

        if (senderSteamId == 0) {
            ReFixLog("[UnrealSteam] ReceiveLobbyChat: senderSteamId unknown, skipping message for lobby %llu", lobbyId);
            return true;
        }

        DeliverLobbyChat(lobbyId, senderSteamId, entryType, msgData, msgLen);
        return true;
    }

    static void CompleteCallResult(uint64_t hAPICall, int iCallback, const void* pData, size_t dataSize, bool bFailed) {
        CCallbackBase* pListener = nullptr;
        std::vector<uint8_t> listenerData;
        {
            std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
            QueuedCallResultItem item;
            item.hAPICall = hAPICall;
            item.iCallback = iCallback;
            if (pData && dataSize > 0) {
                item.data.assign((const uint8_t*)pData, (const uint8_t*)pData + dataSize);
            }
            item.completed = true;
            item.failed = bFailed;
            item.triggerTime = std::chrono::steady_clock::now();

            auto itListener = g_callResultListeners.find(hAPICall);
            if (itListener != g_callResultListeners.end() && itListener->second) {
                pListener = itListener->second;
                listenerData = item.data;
                item.listenerDispatched = true;
                g_callResultListeners.erase(itListener);
            }
            g_callResultMap[hAPICall] = item;

            // Trigger SteamAPICallCompleted_t (callback 703)
            SteamAPICallCompleted_t cc = {};
            cc.m_hAsyncCall = hAPICall;
            cc.m_iCallback = iCallback;
            cc.m_cubParam = (uint32_t)item.data.size();

            // Enqueue into g_manualCallbackQueue for manual dispatch callers (deduplicated)
            bool alreadyInManualQueue = false;
            for (const auto& q : g_manualCallbackQueue) {
                if (q.iCallback == SteamAPICallCompleted_t::k_iCallback && q.data.size() >= sizeof(SteamAPICallCompleted_t)) {
                    const auto* existing = (const SteamAPICallCompleted_t*)q.data.data();
                    if (existing->m_hAsyncCall == cc.m_hAsyncCall) {
                        alreadyInManualQueue = true;
                        break;
                    }
                }
            }
            if (!alreadyInManualQueue) {
                QueuedCallbackItem manualItem;
                manualItem.iCallback = SteamAPICallCompleted_t::k_iCallback;
                manualItem.data.assign((const uint8_t*)&cc, (const uint8_t*)&cc + sizeof(cc));
                manualItem.triggerTime = std::chrono::steady_clock::now();
                manualItem.isGameServer = false;
                PushManualCallback(manualItem, true);
            }

            // Dispatch directly to standard registered callback listeners
            auto range = g_clientCallbacks.equal_range(SteamAPICallCompleted_t::k_iCallback);
            for (auto it = range.first; it != range.second; ++it) {
                if (it->second) it->second->Run(&cc);
            }
        }

        if (pListener) {
            pListener->Run(listenerData.data(), bFailed, hAPICall);
        }
    }

    static void DrainPendingSearches(bool forceAll) {
#if REFIX_STEAM_LINK
        {
            std::vector<PendingOfficialCall> officialReady;
            {
                std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
                officialReady.swap(g_pendingOfficialCalls);
            }
            for (const auto& oc : officialReady) {
                if (oc.kind == PendingOfficialCall::Kind::Search) {
                    std::vector<uint64_t> ids;
                    {
                        std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
                        for (const auto& snap : oc.snaps) {
                            ApplyOfficialLobbySnapshotLocked(snap);
                            ids.push_back(snap.lobbyId);
                        }
                        g_lastMatchmakingResults = ids;
                    }
                    LobbyMatchList_t resp = {};
                    resp.m_nLobbiesMatching = (uint32_t)ids.size();
                    PostCallback(LobbyMatchList_t::k_iCallback, &resp, sizeof(resp));
                    CompleteCallResult(oc.hCall, LobbyMatchList_t::k_iCallback, &resp, sizeof(resp), oc.failed);
                    for (uint64_t sId : ids) {
                        LobbyDataUpdate_t ldu = {};
                        ldu.m_ulSteamIDLobby = sId;
                        ldu.m_ulSteamIDMember = sId;
                        ldu.m_bSuccess = 1;
                        PostCallback(LobbyDataUpdate_t::k_iCallback, &ldu, sizeof(ldu));
                    }
                    ReFixLog("[UnrealSteam] Official lobby search hCall=%llu completed: %zu lobby(ies)", oc.hCall, ids.size());
                } else if (oc.kind == PendingOfficialCall::Kind::Create) {
                    {
                        std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
                        for (const auto& snap : oc.snaps) ApplyOfficialLobbySnapshotLocked(snap);
                    }
                    if (oc.createResult == k_EResultOK && oc.lobbyId != 0) SetActiveLobbyPreferringNative(oc.lobbyId);
                    LobbyCreated_t crResp = {};
                    crResp.m_eResult = (EResult)oc.createResult;
                    crResp.m_ulSteamIDLobby = oc.lobbyId;
                    CompleteCallResult(oc.hCall, LobbyCreated_t::k_iCallback, &crResp, sizeof(crResp), oc.failed);
                    PostCallback(LobbyCreated_t::k_iCallback, &crResp, sizeof(crResp));
                    if (oc.createResult == k_EResultOK && oc.lobbyId != 0) {
                        LobbyEnter_t cbResp = {};
                        cbResp.m_ulSteamIDLobby = oc.lobbyId;
                        cbResp.m_rgfChatPermissions = 0xFFFFFFFF;
                        cbResp.m_bLocked = false;
                        cbResp.m_EChatRoomEnterResponse = k_EChatRoomEnterResponseSuccess;
                        PostCallback(LobbyEnter_t::k_iCallback, &cbResp, sizeof(cbResp));

                        LobbyChatUpdate_t cu = {};
                        cu.m_ulSteamIDLobby = oc.lobbyId;
                        cu.m_ulSteamIDUserChanged = g_localSteamID;
                        cu.m_ulSteamIDMakingChange = g_localSteamID;
                        cu.m_rgfChatMemberStateChange = 0x0001;
                        PostCallback(LobbyChatUpdate_t::k_iCallback, &cu, sizeof(cu));
                    }
                    ReFixLog("[UnrealSteam] Official CreateLobby hCall=%llu: result=%d lobby=%llu", oc.hCall, oc.createResult, oc.lobbyId);
                } else if (oc.kind == PendingOfficialCall::Kind::Join) {
                    {
                        std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
                        for (const auto& snap : oc.snaps) ApplyOfficialLobbySnapshotLocked(snap);
                    }
                    if (oc.enterResp == k_EChatRoomEnterResponseSuccess && oc.lobbyId != 0) SetActiveLobbyPreferringNative(oc.lobbyId);
                    LobbyEnter_t resp = {};
                    resp.m_ulSteamIDLobby = oc.lobbyId;
                    resp.m_rgfChatPermissions = oc.chatPerms;
                    resp.m_bLocked = oc.locked;
                    resp.m_EChatRoomEnterResponse = oc.enterResp;
                    CompleteCallResult(oc.hCall, LobbyEnter_t::k_iCallback, &resp, sizeof(resp), oc.failed);
                    PostCallback(LobbyEnter_t::k_iCallback, &resp, sizeof(resp));
                    ReFixLog("[UnrealSteam] Official JoinLobby hCall=%llu: lobby=%llu resp=%u", oc.hCall, oc.lobbyId, oc.enterResp);
                }
            }
        }
#endif
        auto now = std::chrono::steady_clock::now();
        std::vector<PendingSearch> readySearches;
        {
            std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
            for (auto it = g_pendingSearches.begin(); it != g_pendingSearches.end(); ) {
                if (forceAll || std::chrono::duration_cast<std::chrono::milliseconds>(now - it->startTime).count() >= 400) {
                    readySearches.push_back(*it);
                    it = g_pendingSearches.erase(it);
                } else {
                    ++it;
                }
            }
        }

        for (const auto& ps : readySearches) {
            auto matches = refix::lan::ILanCore::Get().Matchmaking().SearchLobbies(ps.criteria);
            std::vector<uint64_t> matchingLobbyIDs;
            {
                std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
                for (const auto& rec : matches) {
                    uint64_t sId = EnsureSteamLobbyID(rec.lobbyId);
                    if (sId == 0) continue;
                    LobbyInfo& lob = g_lobbies[sId];
                    lob.id = sId;
                    lob.maxMembers = (rec.maxMembers > 0 ? rec.maxMembers : 8);
                    lob.joinable = rec.joinable;
                    lob.isInvitePlaceholder = false;
                    lob.lastSeen = now;
                    for (const auto& [k, v] : rec.attributes) {
                        if (k.rfind("__", 0) != 0) lob.data[k] = v.asString;
                    }
                    matchingLobbyIDs.push_back(sId);
                }
                g_lastMatchmakingResults = matchingLobbyIDs;
            }

            LobbyMatchList_t resp = {};
            resp.m_nLobbiesMatching = (uint32_t)matchingLobbyIDs.size();
            PostCallback(LobbyMatchList_t::k_iCallback, &resp, sizeof(resp));
            CompleteCallResult(ps.callHandle, LobbyMatchList_t::k_iCallback, &resp, sizeof(resp), false);
            ReFixLog("[UnrealSteam] Matchmaking search hCall=%llu completed: found %zu matching lobby(ies)", ps.callHandle, matchingLobbyIDs.size());

            for (uint64_t sId : matchingLobbyIDs) {
                LobbyDataUpdate_t ldu = {};
                ldu.m_ulSteamIDLobby = sId;
                ldu.m_ulSteamIDMember = sId;
                ldu.m_bSuccess = 1;
                PostCallback(LobbyDataUpdate_t::k_iCallback, &ldu, sizeof(ldu));
            }
        }
    }

    static std::optional<refix::lan::LobbyRecord> FindLanCoreLobbyBySteamId(uint64_t steamLobbyId) {
        std::string coreLobbyId = GetCoreLobbyId(steamLobbyId);
        if (!coreLobbyId.empty()) {
            auto rec = refix::lan::ILanCore::Get().Lobby().GetLobby(coreLobbyId);
            if (rec) return rec;
        }
        for (const auto& lobRec : refix::lan::ILanCore::Get().Lobby().GetAllKnownLobbies()) {
            if (ComputeLobbySteamID(lobRec.lobbyId) == steamLobbyId ||
                refix::steam::SteamLobbyRegistry::Get().GetSteamLobbyId(lobRec.lobbyId) == steamLobbyId) {
                return lobRec;
            }
        }
        return std::nullopt;
    }

    static void ApplyLanCoreLobbyRecord(uint64_t steamLobbyId, const refix::lan::LobbyRecord& rec) {
        EnsureSteamLobbyID(rec.lobbyId, steamLobbyId);
        uint64_t ownerSteamId = 0;
        if (rec.ownerPeerId == refix::lan::ILanCore::Get().Identity().GetLocalPeerId()) {
            ownerSteamId = g_localSteamID;
        } else {
            auto pInfo = refix::lan::ILanCore::Get().Peers().FindByPeerId(rec.ownerPeerId);
            if (pInfo && pInfo->externalId.numericId != 0) {
                ownerSteamId = pInfo->externalId.numericId;
            }
            if (ownerSteamId == 0) {
                auto itOwnerAttr = rec.attributes.find("__steam_owner");
                if (itOwnerAttr != rec.attributes.end() && !itOwnerAttr->second.asString.empty()) {
                    ownerSteamId = _strtoui64(itOwnerAttr->second.asString.c_str(), nullptr, 10);
                }
            }
        }

        std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
        LobbyInfo& lob = g_lobbies[steamLobbyId];
        lob.id = steamLobbyId;
        lob.maxMembers = rec.maxMembers;
        lob.joinable = rec.joinable;
        lob.isInvitePlaceholder = false;
        lob.lastSeen = std::chrono::steady_clock::now();
        for (const auto& [k, v] : rec.attributes) {
            if (k.rfind("__", 0) != 0) lob.data[k] = v.asString;
        }
        if (ownerSteamId != 0) {
            lob.owner = ownerSteamId;
            if (std::find(lob.members.begin(), lob.members.end(), ownerSteamId) == lob.members.end()) {
                lob.members.push_back(ownerSteamId);
            }
        }
    }

    static void DrainPendingLobbyDataRequests(bool forceFailAll = false) {
        std::vector<PendingLobbyDataRequest> active;
        {
            std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
            if (g_pendingLobbyDataRequests.empty()) return;
            active.swap(g_pendingLobbyDataRequests);
        }

        auto now = std::chrono::steady_clock::now();
        std::vector<PendingLobbyDataRequest> keep;
        bool needQuery = false;

        for (auto& req : active) {
            auto rec = FindLanCoreLobbyBySteamId(req.lobbyId);
            if (rec) {
                ApplyLanCoreLobbyRecord(req.lobbyId, *rec);
                LobbyDataUpdate_t resp = {};
                resp.m_ulSteamIDLobby = req.lobbyId;
                resp.m_ulSteamIDMember = req.lobbyId;
                resp.m_bSuccess = 1;
                PostCallback(LobbyDataUpdate_t::k_iCallback, &resp, sizeof(resp));
                continue;
            }

            bool readyLegacy = false;
            {
                std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
                auto it = g_lobbies.find(req.lobbyId);
                if (it != g_lobbies.end() && !it->second.isInvitePlaceholder) {
                    readyLegacy = true;
                }
            }
            if (readyLegacy) {
                LobbyDataUpdate_t resp = {};
                resp.m_ulSteamIDLobby = req.lobbyId;
                resp.m_ulSteamIDMember = req.lobbyId;
                resp.m_bSuccess = 1;
                PostCallback(LobbyDataUpdate_t::k_iCallback, &resp, sizeof(resp));
                continue;
            }

            auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(now - req.startTime).count();
            if (forceFailAll || elapsedMs >= 1500) {
                LobbyDataUpdate_t resp = {};
                resp.m_ulSteamIDLobby = req.lobbyId;
                resp.m_ulSteamIDMember = req.lobbyId;
                resp.m_bSuccess = 0;
                PostCallback(LobbyDataUpdate_t::k_iCallback, &resp, sizeof(resp));
                ReFixLog("[UnrealSteam] RequestLobbyData: Timed out waiting for lobby %llu attributes", req.lobbyId);
                continue;
            }

            if (std::chrono::duration_cast<std::chrono::milliseconds>(now - req.lastQueryTime).count() >= 350) {
                req.lastQueryTime = now;
                needQuery = true;
            }
            keep.push_back(req);
        }

        if (needQuery && g_transportMode.load() == TransportMode::Canonical) {
            refix::lan::ILanCore::Get().Matchmaking().RefreshLobbyList();
            refix::lan::ILanCore::Get().Discovery().BroadcastQuery();
        }

        if (!keep.empty()) {
            std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
            g_pendingLobbyDataRequests.insert(g_pendingLobbyDataRequests.end(), keep.begin(), keep.end());
        }
    }

    struct DiscoveredPeer {
        uint64_t steamID;
        std::string personaName;
        uint32_t ip;
        uint16_t port;
        std::chrono::steady_clock::time_point lastSeen;
    };
    static std::map<uint64_t, DiscoveredPeer> g_peers;

    // Incoming P2P packet queue
    struct P2PPacket {
        uint64_t senderID;
        int channel;
        std::vector<uint8_t> data;
    };
    static std::map<int, std::queue<P2PPacket>> g_p2pIncoming;

    #pragma pack(push, 1)
    struct NetPacketHeader {
        uint32_t magic;      // 0x52464958 'RFIX'
        uint8_t  msgType;    // 1: Ping, 2: LobbyAnnounce, 3: LobbyQuery, 4: LobbyJoin, 5: P2P, 6: SocketsPayload, 7: SocketsHandshake, 8: SocketsHandshakeACK, 9: SocketsDataACK
        uint64_t senderID;
        uint32_t appID;
        uint32_t payloadLen;
    };
    
    struct SocketsHandshake {
        uint32_t protocolVersion; // 1
        uint32_t sessionId;       // random or lobby based
        uint32_t connectionNonce; // unique per connection attempt
        uint32_t capabilities;
        uint64_t remotePeerId;
    };

    struct SocketsHandshakeAck {
        uint32_t protocolVersion; // 1
        uint32_t sessionId;
        uint32_t connectionNonce;
    };

    struct SocketsAckPacket {
        uint32_t sessionId;
        uint64_t ackSequence;     // highest contiguous sequence received
    };
    
    struct SocketsPayloadHeader {
        int64_t messageNumber; // Application message number
        uint64_t sequence;     // Wire sequence number
        uint64_t ack;          // Wire ACK number
        uint16_t flags;        // k_nSteamNetworkingSend_Reliable etc.
        uint16_t channel;
    };

    // --- RFXS Wire Protocol for ISteamNetworkingSockets (Channel 250) ---
    static constexpr uint32_t k_nRfxsMagic = 0x52465853; // 'RFXS'

    struct RfxsHandshake {
        uint32_t magic;           // 4 bytes: 0x52465853
        uint8_t  type;            // 1 byte:  0x01
        uint32_t protocolVersion; // 4 bytes: 1
        uint32_t sessionId;       // 4 bytes
        uint32_t clientNonce;     // 4 bytes
        int32_t  virtualPort;     // 4 bytes
        uint64_t clientSteamId;   // 8 bytes
        uint32_t flags;           // 4 bytes
    };
    static_assert(sizeof(RfxsHandshake) == 33, "RfxsHandshake must be 33 bytes");

    struct RfxsHandshakeAck {
        uint32_t magic;           // 4 bytes: 0x52465853
        uint8_t  type;            // 1 byte:  0x02
        uint32_t protocolVersion; // 4 bytes: 1
        uint32_t sessionId;       // 4 bytes
        uint32_t clientNonce;     // 4 bytes
        uint32_t hostNonce;       // 4 bytes
        uint32_t flags;           // 4 bytes
    };
    static_assert(sizeof(RfxsHandshakeAck) == 25, "RfxsHandshakeAck must be 25 bytes");

    struct RfxsConnectAccept {
        uint32_t magic;           // 4 bytes: 0x52465853
        uint8_t  type;            // 1 byte:  0x03
        uint32_t protocolVersion; // 4 bytes: 1
        uint32_t sessionId;       // 4 bytes
        uint32_t clientNonce;     // 4 bytes
        uint32_t hostNonce;       // 4 bytes
        uint32_t flags;           // 4 bytes
    };
    static_assert(sizeof(RfxsConnectAccept) == 25, "RfxsConnectAccept must be 25 bytes");

    struct RfxsHandshakeReject {
        uint32_t magic;           // 4 bytes: 0x52465853
        uint8_t  type;            // 1 byte:  0x04
        uint32_t sessionId;       // 4 bytes
        uint32_t reasonCode;      // 4 bytes
        uint32_t clientNonce;     // 4 bytes
    };
    static_assert(sizeof(RfxsHandshakeReject) == 17, "RfxsHandshakeReject must be 17 bytes");

    struct RfxsDisconnect {
        uint32_t magic;           // 4 bytes: 0x52465853
        uint8_t  type;            // 1 byte:  0x05
        uint32_t sessionId;       // 4 bytes
        uint32_t clientNonce;     // 4 bytes
        uint32_t hostNonce;       // 4 bytes
        int32_t  reason;          // 4 bytes
        uint32_t flags;           // 4 bytes
    };
    static_assert(sizeof(RfxsDisconnect) == 25, "RfxsDisconnect must be 25 bytes");

    struct RfxsSinglePayloadHeader {
        uint32_t magic;           // 4 bytes: 0x52465853
        uint8_t  type;            // 1 byte:  0x06
        uint32_t sessionId;       // 4 bytes
        uint32_t clientNonce;     // 4 bytes
        uint32_t hostNonce;       // 4 bytes
        int64_t  messageNumber;   // 8 bytes
        uint32_t nSendFlags;      // 4 bytes
        uint32_t payloadLen;      // 4 bytes
        uint16_t virtualPort;     // 2 bytes
        uint16_t idxLane;         // 2 bytes
    };
    static_assert(sizeof(RfxsSinglePayloadHeader) == 37, "RfxsSinglePayloadHeader must be 37 bytes");

    struct RfxsUnreliableFragmentHeader {
        uint32_t magic;              // 4 bytes: 0x52465853
        uint8_t  type;               // 1 byte:  0x07
        uint32_t clientNonce;        // 4 bytes
        uint32_t hostNonce;          // 4 bytes
        int64_t  messageNumber;      // 8 bytes
        uint32_t nSendFlags;         // 4 bytes
        uint32_t totalMessageLen;    // 4 bytes
        uint16_t fragmentIndex;      // 2 bytes
        uint16_t fragmentCount;      // 2 bytes
        uint32_t fragmentOffset;     // 4 bytes
        uint16_t fragmentPayloadLen; // 2 bytes
    };
    static_assert(sizeof(RfxsUnreliableFragmentHeader) == 39, "RfxsUnreliableFragmentHeader must be 39 bytes");
    #pragma pack(pop)

    static void InitSockets() {
        if (!ShouldUseLegacyFallback()) {
            ReFixLog("[UnrealSteam] InitSockets: Skipped legacy UDP socket (REFIX_DISABLE_LEGACY_FALLBACKS active)");
            return;
        }
        if (g_udpSocket != INVALID_SOCKET) return;

        WSADATA wsa;
        WSAStartup(MAKEWORD(2, 2), &wsa);

        g_udpSocket = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (g_udpSocket != INVALID_SOCKET) {
            SteamP2PHook::RegisterInternalSocket((uintptr_t)g_udpSocket);
            g_legacySocketInitialized.store(true);
            BOOL bOpt = TRUE;
            setsockopt(g_udpSocket, SOL_SOCKET, SO_REUSEADDR, (const char*)&bOpt, sizeof(bOpt));
            setsockopt(g_udpSocket, SOL_SOCKET, SO_BROADCAST, (const char*)&bOpt, sizeof(bOpt));

            u_long mode = 1;
            ioctlsocket(g_udpSocket, FIONBIO, &mode);

            sockaddr_in addr = {};
            addr.sin_family = AF_INET;
            addr.sin_addr.s_addr = INADDR_ANY;
            addr.sin_port = htons(g_listenPort);

            if (bind(g_udpSocket, (sockaddr*)&addr, sizeof(addr)) == SOCKET_ERROR) {
                int err = WSAGetLastError();
                ReFixLog("[UnrealSteam] Warning: Failed to bind legacy UDP socket to port %u (WSAError=%d), attempting ephemeral fallback", g_listenPort, err);
                addr.sin_port = 0;
                if (bind(g_udpSocket, (sockaddr*)&addr, sizeof(addr)) == SOCKET_ERROR) {
                    ReFixLog("[UnrealSteam] Error: Could not bind legacy UDP socket to port %u or ephemeral (WSAError=%d)", g_listenPort, WSAGetLastError());
                } else {
                    sockaddr_in boundAddr = {};
                    int boundLen = sizeof(boundAddr);
                    if (getsockname(g_udpSocket, (sockaddr*)&boundAddr, &boundLen) == 0) {
                        g_listenPort = ntohs(boundAddr.sin_port);
                        ReFixLog("[UnrealSteam] Bound legacy UDP socket to ephemeral port %u (fallback from collision, handle=%p)", g_listenPort, (void*)g_udpSocket);
                    }
                }
            } else {
                sockaddr_in boundAddr = {};
                int boundLen = sizeof(boundAddr);
                if (getsockname(g_udpSocket, (sockaddr*)&boundAddr, &boundLen) == 0) {
                    g_listenPort = ntohs(boundAddr.sin_port);
                }
                ReFixLog("[UnrealSteam] Bound legacy UDP socket to port %u for LAN discovery & P2P (handle=%p)", g_listenPort, (void*)g_udpSocket);
            }

        } else {
            ReFixLog("[UnrealSteam] Error: socket(AF_INET, SOCK_DGRAM) failed for legacy UDP socket (WSAError=%d)", WSAGetLastError());
        }
    }


    static bool IsAllowedLanAddress(const sockaddr* addr) {
        if (!addr) return false;
        if (addr->sa_family == AF_INET) {
            const sockaddr_in* sin = reinterpret_cast<const sockaddr_in*>(addr);
            uint32_t ip = ntohl(sin->sin_addr.s_addr);
            return refix::lan::LanFirewall::Get().IsAllowedIpv4(ip);
        } else if (addr->sa_family == AF_INET6) {
            // BLOCKER 8: AF_INET6 audit - The ReFix LAN transport currently uses AF_INET sockets exclusively.
            // IPv6 transport is UNVERIFIED / unsupported at Phase 3.6. Disallowed to prevent false claims.
            return false;
        }
        return false;
    }

    static void BroadcastNetPacket(uint8_t msgType, const void* payload, size_t payloadLen) {
        if (!IsLegacyFallbackActive()) return;
        g_broadcastNetPacketCount.fetch_add(1);
        if (g_udpSocket == INVALID_SOCKET) return;

        std::vector<uint8_t> buf(sizeof(NetPacketHeader) + payloadLen);
        NetPacketHeader* hdr = (NetPacketHeader*)buf.data();
        hdr->magic = 0x52464958;
        hdr->msgType = msgType;
        hdr->senderID = g_localSteamID;
        hdr->appID = g_appID;
        hdr->payloadLen = (uint32_t)payloadLen;

        if (payload && payloadLen > 0) {
            memcpy(buf.data() + sizeof(NetPacketHeader), payload, payloadLen);
        }

        std::vector<std::string> destinations = { "255.255.255.255", "127.0.0.1" };
        if (!g_customBroadcasts.empty()) {
            size_t start = 0;
            while (start < g_customBroadcasts.size()) {
                size_t end = g_customBroadcasts.find_first_of(",;\r\n", start);
                if (end == std::string::npos) end = g_customBroadcasts.size();
                std::string token = g_customBroadcasts.substr(start, end - start);
                start = end + 1;
                size_t first = token.find_first_not_of(" \t");
                if (first == std::string::npos) continue;
                size_t last = token.find_last_not_of(" \t");
                token = token.substr(first, (last - first + 1));
                if (!token.empty()) {
                    size_t colon = token.find(':');
                    if (colon != std::string::npos) token = token.substr(0, colon);
                    destinations.push_back(token);
                }
            }
        }

        std::vector<uint16_t> broadcastPorts;
        for (uint16_t p = 47584; p <= 47599; ++p) {
            broadcastPorts.push_back(p);
        }
        if (g_listenPort < 47584 || g_listenPort > 47599) {
            broadcastPorts.push_back(g_listenPort);
        }


        for (const auto& dstIP : destinations) {
            for (uint16_t port : broadcastPorts) {
                sockaddr_in dest = {};
                dest.sin_family = AF_INET;
                dest.sin_port = htons(port);
                inet_pton(AF_INET, dstIP.c_str(), &dest.sin_addr);

                if (!IsAllowedLanAddress((const sockaddr*)&dest)) {
                    ReFixLog("[InternetZero] BLOCKED broadcast egress attempt to disallowed IP %s:%u",
                             dstIP.c_str(), port);
                    g_blockedEgressCount.fetch_add(1);
                    continue;
                }

                g_legacySendToCount.fetch_add(1);
                sendto(g_udpSocket, (const char*)buf.data(), (int)buf.size(), 0, (sockaddr*)&dest, sizeof(dest));
            }
        }
    }

    static void SendLanPacket(CSteamID remoteID, uint8_t msgType, const void* payload, size_t payloadLen, ReFix::PacketDirection dir = ReFix::PacketDirection::ANY) {
        sockaddr_in dest = {};
        bool hasEndpoint = false;
        {
            std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
            auto it = g_peers.find(remoteID.ConvertToUint64());
            if (it != g_peers.end() && it->second.ip != 0 && it->second.port != 0) {
                dest.sin_family = AF_INET;
                dest.sin_port = htons(it->second.port);
                dest.sin_addr.s_addr = htonl(it->second.ip);
                hasEndpoint = true;
            }
        }

        // BLOQUEANTE 1: Discovery y Handshake separados.
        // Never broadcast msgType 6, 7, 8, 9!
        if (!hasEndpoint) {
            ReFixLog("[SendLanPacket] Peer %llu endpoint not yet resolved; refusing to broadcast msgType=%d",
                     remoteID.ConvertToUint64(), msgType);
            return;
        }

        // BLOQUEANTE 11 & 13: Internet-zero enforcement at sendto site
        if (!IsAllowedLanAddress((const sockaddr*)&dest)) {
            char ipStr[INET_ADDRSTRLEN] = { 0 };
            inet_ntop(AF_INET, &dest.sin_addr, ipStr, sizeof(ipStr));
            ReFixLog("[InternetZero] BLOCKED egress attempt to disallowed endpoint %s:%u (msgType=%d)",
                     ipStr, ntohs(dest.sin_port), msgType);
            g_blockedEgressCount.fetch_add(1);
            return;
        }

        if (!IsLegacyFallbackActive() || g_udpSocket == INVALID_SOCKET) {
            return;
        }

        NetPacketHeader hdr;
        hdr.magic = 0x52464958;
        hdr.msgType = msgType;
        hdr.senderID = g_localSteamID;
        hdr.appID = g_appID;
        hdr.payloadLen = (uint32_t)payloadLen;

        std::vector<uint8_t> netBuf(sizeof(hdr) + payloadLen);
        memcpy(netBuf.data(), &hdr, sizeof(hdr));
        if (payloadLen > 0) memcpy(netBuf.data() + sizeof(hdr), payload, payloadLen);

        ReFix::PacketClass pClass = ReFix::PacketClass::OTHER;
        switch (msgType) {
            case 6: pClass = ReFix::PacketClass::DATA; break;
            case 7: pClass = ReFix::PacketClass::HANDSHAKE; break;
            case 8: pClass = ReFix::PacketClass::HANDSHAKE_ACK; break;
            case 9: pClass = ReFix::PacketClass::DATA_ACK; break;
            default: pClass = ReFix::PacketClass::OTHER; break;
        }

        auto sendFn = [dest, msgType, remoteID](const uint8_t* sendData, size_t sendLen) {
            g_legacySendToCount.fetch_add(1);
            int ret = sendto(g_udpSocket, (const char*)sendData, (int)sendLen, 0, (const sockaddr*)&dest, sizeof(dest));
            if (ret != SOCKET_ERROR) {
                ReFixLog("[SendLanPacket] Sent unicast msgType=%d to=%llu len=%zu",
                         msgType, remoteID.ConvertToUint64(), sendLen);
            }
        };

        // BLOQUEANTE 4: Fault injection real y direccionable
        ReFix::FaultInjector::Get().ProcessSend(pClass, dir, netBuf.data(), netBuf.size(), sendFn);
    }

    // --- SteamNetworkingSockets Connection Management ---
    enum class ReFixConnSubstate {
        None,
        Connecting_WaitingDiscovery,
        Connecting_HandshakeSent,
        Connecting_PendingAccept,
        Connected,
        Closed
    };

    struct ReliablePacketOut {
        uint64_t sequence;
        std::vector<uint8_t> data;
        std::chrono::steady_clock::time_point lastSendTime;
        int retries;
    };

    struct ConnectingQueuedMsg {
        int64_t messageNumber;
        int flags;
        uint16_t idxLane{ 0 };
        std::vector<uint8_t> data;
    };

    struct UnreliableReassemblyContext {
        int64_t messageNumber{ 0 };
        uint32_t totalLen{ 0 };
        uint16_t fragmentCount{ 0 };
        uint16_t fragmentsReceived{ 0 };
        uint16_t idxLane{ 0 };
        std::chrono::steady_clock::time_point startTime;
        std::vector<uint8_t> buffer;
        std::vector<bool> receivedMap;
    };

    struct ReFixConnection {
        HSteamNetConnection handle;
        HSteamListenSocket m_hListenSocket{ k_HSteamListenSocket_Invalid };
        uint32_t sessionId;
        uint32_t connectionNonce;
        uint32_t clientNonce{ 0 };
        uint32_t hostNonce{ 0 };
        int32_t virtualPort{ 0 };
        CSteamID remoteSteamID;
        SteamNetworkingIPAddr remoteAddr{};
        bool hasRemoteAddr{ false };
        ESteamNetworkingConnectionState state;
        ReFixConnSubstate substate;
        int64 userData;
        char name[128];
        int64 messageCountOut;
        std::queue<SteamNetworkingMessage_t*> incomingMessages;
        HSteamNetPollGroup pollGroup;
        bool isInitiator{ false };

        // Connecting outbound queue (max 128 msgs, 256 KB)
        std::vector<ConnectingQueuedMsg> connectingQueue;
        size_t connectingQueueBytes{ 0 };

        // Unreliable fragmentation reassembly contexts (max 4 per conn, 500ms timeout)
        std::map<int64_t, UnreliableReassemblyContext> unreliableContexts;

        // Handshake retry timer & count
        std::chrono::steady_clock::time_point connectionStartTime;
        std::chrono::steady_clock::time_point lastHandshakeSendTime;
        int handshakeRetries;

        // Reliable state (decoupled from unreliable!)
        uint64_t nextReliableSequenceOut;
        uint64_t highestReliableAckReceived;
        uint64_t nextReliableSequenceExpected;
        std::vector<ReliablePacketOut> unackedOutbound;
        std::map<uint64_t, SteamNetworkingMessage_t*> outOfOrderInbound;

        // Real-Time measured metrics
        int64_t pingMs;
    };

    static std::mutex g_socketsMutex;
    static std::map<HSteamNetConnection, ReFixConnection> g_connections;
    static HSteamNetConnection g_nextConnectionHandle = 1000;
    static std::map<uint32_t, HSteamNetConnection> g_sessionToConnection;
    static std::map<HSteamListenSocket, int> g_listenSockets;
    static std::map<HSteamListenSocket, SteamNetworkingIPAddr> g_listenSocketAddrs;
    static std::unordered_map<HSteamListenSocket, FnSteamNetConnectionStatusChanged> g_listenSocketCallbacks;
    static std::unordered_map<HSteamNetConnection, FnSteamNetConnectionStatusChanged> g_connCallbacks;
    static HSteamListenSocket g_nextListenSocketHandle = 500;
    static size_t g_reassemblyBytesTracked = 0;

    static uint32_t GenerateUniqueSessionId() {
        static std::atomic<uint32_t> s_sessionSeq{ 1 };
        uint32_t seq = s_sessionSeq.fetch_add(1);
        uint32_t entropy = (uint32_t)(std::chrono::high_resolution_clock::now().time_since_epoch().count() & 0xFFFFFFFF);
        uint32_t sId = (entropy & 0xFFFF0000) | (seq & 0x0000FFFF);
        if (sId == 0) sId = 1;
        return sId;
    }

    static uint32_t GenerateConnectionNonce() {
        static std::atomic<uint32_t> s_nonceSeq{ 10000 };
        uint32_t seq = s_nonceSeq.fetch_add(1);
        uint32_t entropy = (uint32_t)(std::chrono::high_resolution_clock::now().time_since_epoch().count() & 0xFFFFFFFF);
        return entropy ^ (seq * 2654435761u);
    }

    static void ReleaseReFixMessage(SteamNetworkingMessage_t* pMsg) {
        if (pMsg) {
            if (pMsg->m_pfnFreeData) {
                pMsg->m_pfnFreeData(pMsg);
            }
            ReFix::MessageTracker::Get().TrackRelease(pMsg);
            free(pMsg);
        }
    }

    static SteamNetworkingMessage_t* AllocateReFixMessage(uint32_t cbSize) {
        SteamNetworkingMessage_t* msg = (SteamNetworkingMessage_t*)malloc(sizeof(SteamNetworkingMessage_t) + cbSize);
        if (!msg) return nullptr;
        memset(msg, 0, sizeof(SteamNetworkingMessage_t));
        if (cbSize > 0) {
            msg->m_pData = (void*)(msg + 1);
            msg->m_cbSize = (int)cbSize;
        }
        msg->m_pfnFreeData = [](SteamNetworkingMessage_t* pMsg) {};
        msg->m_pfnRelease = ReleaseReFixMessage;
        ReFix::MessageTracker::Get().TrackAlloc(msg, sizeof(SteamNetworkingMessage_t) + cbSize, "AllocateReFixMessage");
        return msg;
    }

    struct ConnectionSnapshot {
        HSteamNetConnection handle;
        HSteamListenSocket hListenSocket{ k_HSteamListenSocket_Invalid };
        CSteamID remoteSteamID;
        SteamNetworkingIPAddr remoteAddr{};
        bool hasRemoteAddr{ false };
        int64 userData;
        char name[128];
        ESteamNetworkingConnectionState oldState;
        ESteamNetworkingConnectionState newState;
        int endReason;
        char debugMsg[128];
    };

    static FnSteamNetConnectionStatusChanged g_pfnConnectionStatusChanged = nullptr;

    struct ResolvedPeerTarget {
        refix::lan::PeerId peerId = {};
        refix::lan::LanEndpoint endpoint;
        uint64_t actualUserSteamId = 0;
        bool found = false;
    };
    static ResolvedPeerTarget ResolvePeerTargetFromSteamId(uint64_t targetSteamID);

    static FnSteamNetConnectionStatusChanged ResolveStatusCallbackFor(const SteamNetConnectionStatusChangedCallback_t* pCb) {
        if (!pCb) return nullptr;
        std::lock_guard<std::mutex> lock(g_socketsMutex);
        auto itConn = g_connCallbacks.find(pCb->m_hConn);
        if (itConn != g_connCallbacks.end() && itConn->second) return itConn->second;
        if (pCb->m_info.m_hListenSocket != k_HSteamListenSocket_Invalid) {
            auto itListen = g_listenSocketCallbacks.find(pCb->m_info.m_hListenSocket);
            if (itListen != g_listenSocketCallbacks.end() && itListen->second) return itListen->second;
        }
        return g_pfnConnectionStatusChanged;
    }

    static void ApplyConnectionOptions(ESteamNetworkingConfigScope defaultScope, intptr_t scopeObj, int nOptions, const SteamNetworkingConfigValue_t* pOptions) {
        if (nOptions <= 0 || !pOptions) return;
        std::lock_guard<std::mutex> lock(g_socketsMutex);
        for (int i = 0; i < nOptions; ++i) {
            if (pOptions[i].m_eValue != k_ESteamNetworkingConfig_Callback_ConnectionStatusChanged) continue;
            auto pfn = reinterpret_cast<FnSteamNetConnectionStatusChanged>(pOptions[i].m_val.m_ptr);
            if (defaultScope == k_ESteamNetworkingConfig_ListenSocket && scopeObj != 0) {
                g_listenSocketCallbacks[(HSteamListenSocket)scopeObj] = pfn;
            } else if (defaultScope == k_ESteamNetworkingConfig_Connection && scopeObj != 0) {
                g_connCallbacks[(HSteamNetConnection)scopeObj] = pfn;
            } else {
                g_pfnConnectionStatusChanged = pfn;
            }
        }
    }

    void NotifyConnectionStatusChanged(SteamNetConnectionStatusChangedCallback_t* pCb) {
        if (!pCb) return;
        FnSteamNetConnectionStatusChanged pfn = ResolveStatusCallbackFor(pCb);
        if (pfn) {
            pfn(pCb);
        }
    }

    static void EnqueueSocketCallbackFromSnapshot(const ConnectionSnapshot& snap) {
        ReFixLog("[Sockets] conn %u with %llu: state %d -> %d (listen=%u)", snap.handle,
                 snap.remoteSteamID.ConvertToUint64(), (int)snap.oldState, (int)snap.newState, snap.hListenSocket);
        SteamNetConnectionStatusChangedCallback_t cb;
        memset(&cb, 0, sizeof(cb));
        cb.m_hConn = snap.handle;
        cb.m_eOldState = snap.oldState;
        cb.m_info.m_hListenSocket = snap.hListenSocket;
        cb.m_info.m_eState = snap.newState;
        if (snap.remoteSteamID.IsValid() && snap.remoteSteamID.ConvertToUint64() != 0) {
            cb.m_info.m_identityRemote.SetSteamID64(snap.remoteSteamID.ConvertToUint64());
        } else if (snap.hasRemoteAddr) {
            cb.m_info.m_identityRemote.SetIPAddr(snap.remoteAddr);
        }
        if (snap.hasRemoteAddr) {
            cb.m_info.m_addrRemote = snap.remoteAddr;
        } else {
            uint64_t sid = snap.remoteSteamID.ConvertToUint64();
            auto target = sid ? ResolvePeerTargetFromSteamId(sid) : ResolvedPeerTarget{};
            if (target.found && target.endpoint.IsValid()) {
                cb.m_info.m_addrRemote.SetIPv4(target.endpoint.ipv4, target.endpoint.port ? target.endpoint.port : g_listenPort);
            } else {
                cb.m_info.m_addrRemote.SetIPv4(0x7F000001, g_listenPort);
            }
        }
        cb.m_info.m_nUserData = snap.userData;
        cb.m_info.m_eEndReason = snap.endReason;
        strncpy_s(cb.m_info.m_szEndDebug, sizeof(cb.m_info.m_szEndDebug), snap.debugMsg, _TRUNCATE);
        snprintf(cb.m_info.m_szConnectionDescription, sizeof(cb.m_info.m_szConnectionDescription), "steamid:%llu", (unsigned long long)snap.remoteSteamID.ConvertToUint64());

        // Deliver via RunCallbacks() so ConnectP2P/ConnectByIPAddress returns its handle before callbacks fire.
        std::vector<uint8_t> cbData((uint8_t*)&cb, (uint8_t*)&cb + sizeof(cb));
        std::lock_guard<std::recursive_mutex> cbLock(g_emuMutex);
        g_callbackQueue.push_back({ SteamNetConnectionStatusChangedCallback_t::k_iCallback, cbData, std::chrono::steady_clock::now(), false });
    }

    static HSteamNetConnection CreateReFixConnection(CSteamID remoteID, ESteamNetworkingConnectionState initialState, uint32_t sessionId = 0, uint32_t connectionNonce = 0) {
        std::lock_guard<std::mutex> lock(g_socketsMutex);

        // 1. Allocate unique handle (generate -> verify unused)
        HSteamNetConnection handle = g_nextConnectionHandle++;
        while (handle == k_HSteamNetConnection_Invalid || g_connections.find(handle) != g_connections.end()) {
            handle = g_nextConnectionHandle++;
        }

        // 2. Allocate unique sessionId (generate -> verify unused)
        if (sessionId == 0) {
            do {
                sessionId = GenerateUniqueSessionId();
            } while (sessionId == 0 || g_sessionToConnection.find(sessionId) != g_sessionToConnection.end());
        }

        // 3. Allocate unique connectionNonce (generate -> verify unused)
        if (connectionNonce == 0) {
            bool inUse = true;
            while (inUse) {
                connectionNonce = GenerateConnectionNonce();
                if (connectionNonce == 0) continue;
                inUse = false;
                for (const auto& pair : g_connections) {
                    if (pair.second.clientNonce == connectionNonce || pair.second.hostNonce == connectionNonce) {
                        inUse = true;
                        break;
                    }
                }
            }
        }

        ReFixConnection conn;
        conn.handle = handle;
        conn.m_hListenSocket = k_HSteamListenSocket_Invalid;
        conn.sessionId = sessionId;
        conn.connectionNonce = connectionNonce;
        conn.clientNonce = connectionNonce;
        conn.hostNonce = 0;
        conn.virtualPort = 0;
        conn.remoteSteamID = remoteID;
        conn.state = initialState;
        conn.substate = (initialState == k_ESteamNetworkingConnectionState_Connecting) ? ReFixConnSubstate::Connecting_WaitingDiscovery : ReFixConnSubstate::Connected;
        conn.userData = 0;
        memset(conn.name, 0, sizeof(conn.name));
        conn.messageCountOut = 0;
        conn.pollGroup = 0;
        conn.isInitiator = true;
        conn.connectingQueueBytes = 0;
        conn.connectionStartTime = std::chrono::steady_clock::now();
        conn.lastHandshakeSendTime = conn.connectionStartTime;
        conn.handshakeRetries = 0;
        conn.nextReliableSequenceOut = 1;
        conn.highestReliableAckReceived = 0;
        conn.nextReliableSequenceExpected = 1;
        conn.pingMs = -1;

        g_connections[handle] = std::move(conn);
        g_sessionToConnection[sessionId] = handle;
        return handle;
    }

    static ResolvedPeerTarget FinalizeResolvedTarget(ResolvedPeerTarget res) {
        if (res.found && res.endpoint.IsValid()) {
            auto& core = refix::lan::ILanCore::Get();
            uint32_t localIp = core.Transport().GetLocalDataEndpoint().ipv4;
            if (localIp != 0 && res.endpoint.ipv4 == localIp) {
                res.endpoint.ipv4 = 0x7F000001;
            }
        }
        return res;
    }

    static ResolvedPeerTarget ResolvePeerTargetFromSteamId(uint64_t targetSteamID) {
        ResolvedPeerTarget res;
        if (targetSteamID == 0) return res;

        auto& core = refix::lan::ILanCore::Get();

        // 1. Direct lookup by SteamID in LanCore Peers
        auto peerIdOpt = core.Peers().FindBySteamId(targetSteamID);
        if (peerIdOpt.has_value()) {
            res.peerId = *peerIdOpt;
            auto pInfo = core.Peers().FindByPeerId(res.peerId);
            if (pInfo.has_value() && pInfo->endpoint.IsValid()) {
                res.endpoint = pInfo->endpoint;
                res.actualUserSteamId = (pInfo->externalId.numericId != 0) ? pInfo->externalId.numericId : targetSteamID;
                res.found = true;
                return FinalizeResolvedTarget(res);
            }
        }

        // 2. Check if targetSteamID is a synthetic GameServer SteamID
        // gsSteamId = 0x0110000100000000ULL | ((userSteamId & 0xFFFFFFFF) ^ 0x0000000012345678ULL)
        uint32_t expectedUserLow = (uint32_t)((targetSteamID & 0xFFFFFFFFULL) ^ 0x0000000012345678ULL);
        auto allPeers = core.Peers().GetAllPeers();
        for (const auto& peer : allPeers) {
            uint64_t sid = peer.externalId.numericId;
            if (sid != 0 && (uint32_t)(sid & 0xFFFFFFFFULL) == expectedUserLow) {
                if (peer.endpoint.IsValid()) {
                    res.peerId = peer.peerId;
                    res.endpoint = peer.endpoint;
                    res.actualUserSteamId = sid;
                    res.found = true;
                    return FinalizeResolvedTarget(res);
                }
            }
        }

        // 3. Search active lobbies (e.g. 7 Days to Die sets "SteamID" = <gsSteamId>, or __steam_owner / OWNINGID)
        std::string targetSidStr = std::to_string(targetSteamID);
        auto allLobbies = core.Lobby().GetAllKnownLobbies();
        for (const auto& lob : allLobbies) {
            bool match = false;
            auto itSid = lob.attributes.find("SteamID");
            if (itSid != lob.attributes.end() && itSid->second.asString == targetSidStr) {
                match = true;
            }
            if (!match) {
                auto itGid = lob.attributes.find("GameServerSteamID");
                if (itGid != lob.attributes.end() && itGid->second.asString == targetSidStr) {
                    match = true;
                }
            }
            if (!match) {
                auto itOwner = lob.attributes.find("__steam_owner");
                if (itOwner != lob.attributes.end() && !itOwner->second.asString.empty()) {
                    try { if (std::stoull(itOwner->second.asString) == targetSteamID) match = true; } catch (...) {}
                }
            }
            if (!match) {
                auto itOwner2 = lob.attributes.find("OWNINGID");
                if (itOwner2 != lob.attributes.end() && !itOwner2->second.asString.empty()) {
                    try { if (std::stoull(itOwner2->second.asString) == targetSteamID) match = true; } catch (...) {}
                }
            }
            if (!match) {
                auto itHost = lob.attributes.find("HostAddress");
                if (itHost != lob.attributes.end() && !itHost->second.asString.empty()) {
                    try { if (std::stoull(itHost->second.asString) == targetSteamID) match = true; } catch (...) {}
                }
            }
            if (match) {
                res.peerId = lob.ownerPeerId;
                if (lob.hostEndpoint.IsValid()) {
                    res.endpoint = lob.hostEndpoint;
                } else {
                    auto pInfo = core.Peers().FindByPeerId(lob.ownerPeerId);
                    if (pInfo.has_value() && pInfo->endpoint.IsValid()) {
                        res.endpoint = pInfo->endpoint;
                    }
                }
                auto pInfo = core.Peers().FindByPeerId(lob.ownerPeerId);
                if (pInfo.has_value() && pInfo->externalId.numericId != 0) {
                    res.actualUserSteamId = pInfo->externalId.numericId;
                } else {
                    res.actualUserSteamId = targetSteamID;
                }
                if (res.endpoint.IsValid()) {
                    res.found = true;
                    return FinalizeResolvedTarget(res);
                }
            }
        }

        // 4. Check g_lobbies fallback map
        {
            std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
            for (const auto& [lId, lob] : g_lobbies) {
                bool match = false;
                auto itSid = lob.data.find("SteamID");
                if (itSid != lob.data.end() && itSid->second == targetSidStr) match = true;
                if (!match) {
                    auto itGid = lob.data.find("GameServerSteamID");
                    if (itGid != lob.data.end() && itGid->second == targetSidStr) match = true;
                }
                if (!match) {
                    auto itHost = lob.data.find("HostAddress");
                    if (itHost != lob.data.end() && itHost->second == targetSidStr) match = true;
                }
                if (!match && lob.owner == targetSteamID) match = true;
                if (match && lob.owner != 0) {
                    auto pId = core.Peers().FindBySteamId(lob.owner);
                    if (pId.has_value()) {
                        auto pInfo = core.Peers().FindByPeerId(*pId);
                        if (pInfo.has_value() && pInfo->endpoint.IsValid()) {
                            res.peerId = *pId;
                            res.endpoint = pInfo->endpoint;
                            res.actualUserSteamId = lob.owner;
                            res.found = true;
                            return FinalizeResolvedTarget(res);
                        }
                    }
                }
            }
        }

        // 5. Fallback: legacy g_peers map
        {
            std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
            auto it = g_peers.find(targetSteamID);
            if (it != g_peers.end() && it->second.ip != 0 && it->second.port != 0) {
                res.endpoint.ipv4 = it->second.ip;
                res.endpoint.port = it->second.port;
                res.peerId.low = targetSteamID;
                res.actualUserSteamId = targetSteamID;
                res.found = true;
                return FinalizeResolvedTarget(res);
            }
        }

        return FinalizeResolvedTarget(res);
    }

    static std::set<uint64_t> g_acceptedP2PSessions;
    static std::set<uint64_t> g_dispatchedP2PRequests;
    static std::set<uint64_t> g_closedP2PSessions;
    static std::set<uint64_t> g_acceptedMsgSessions;
    static std::set<uint64_t> g_dispatchedMsgRequests;
    static std::set<uint64_t> g_closedMsgSessions;
    static std::mutex g_p2pSessionsMutex;

    static void MaybeDispatchP2PSessionRequest(uint64_t senderSteamId) {
        if (senderSteamId == 0) return;
        bool needP2PDispatch = false;
        bool needMsgDispatch = false;
        {
            std::lock_guard<std::mutex> lock(g_p2pSessionsMutex);
            g_closedP2PSessions.erase(senderSteamId);
            if (g_acceptedP2PSessions.find(senderSteamId) == g_acceptedP2PSessions.end() &&
                g_dispatchedP2PRequests.find(senderSteamId) == g_dispatchedP2PRequests.end()) {
                g_dispatchedP2PRequests.insert(senderSteamId);
                needP2PDispatch = true;
            }
            g_closedMsgSessions.erase(senderSteamId);
            if (g_acceptedMsgSessions.find(senderSteamId) == g_acceptedMsgSessions.end() &&
                g_dispatchedMsgRequests.find(senderSteamId) == g_dispatchedMsgRequests.end()) {
                g_dispatchedMsgRequests.insert(senderSteamId);
                needMsgDispatch = true;
            }
        }
        if (needP2PDispatch) {
            P2PSessionRequest_t req = {};
            req.m_steamIDRemote = CSteamID(senderSteamId);
            PostCallback(P2PSessionRequest_t::k_iCallback, &req, sizeof(req), 0.0);
            PostGameServerCallback(P2PSessionRequest_t::k_iCallback, &req, sizeof(req), 0.0);
            ReFixLog("[UnrealSteam] Dispatched P2PSessionRequest_t (1202) for peer %llu", (unsigned long long)senderSteamId);
        }
        if (needMsgDispatch) {
            SteamNetworkingMessagesSessionRequest_t msgReq = {};
            msgReq.m_identityRemote.SetSteamID64(senderSteamId);
            PostCallback(SteamNetworkingMessagesSessionRequest_t::k_iCallback, &msgReq, sizeof(msgReq), 0.0);
            ReFixLog("[UnrealSteam] Dispatched SteamNetworkingMessagesSessionRequest_t (1251) for peer %llu", (unsigned long long)senderSteamId);
        }
    }

    static bool SendRfxsPacket(CSteamID remoteSteamID, const void* pData, size_t nLen, bool isReliable) {
        uint8_t pktType = (pData && nLen >= 5) ? ((const uint8_t*)pData)[4] : 0;
        if (g_transportMode.load() == TransportMode::Canonical) {
            auto& core = refix::lan::ILanCore::Get();
            auto target = ResolvePeerTargetFromSteamId(remoteSteamID.ConvertToUint64());
            if (!target.found || !target.endpoint.IsValid()) {
                ReFixLog("[Sockets] SendRfxsPacket(type 0x%02X, to %llu): target NOT FOUND, broadcasting query", pktType, remoteSteamID.ConvertToUint64());
                core.Discovery().BroadcastQuery();
                return false;
            }

            if (isReliable) {
                refix::lan::LanSendResult res = core.Transport().SendReliableDetailed(target.peerId, target.endpoint, 250, pData, nLen);
                if (res != refix::lan::LanSendResult::Success) {
                    ReFixLog("[Sockets] SendRfxsPacket(type 0x%02X, to %llu at %s): SendReliableDetailed failed with error %d", pktType, remoteSteamID.ConvertToUint64(), target.endpoint.ToString().c_str(), (int)res);
                } else {
                    ReFixLog("[Sockets] SendRfxsPacket(type 0x%02X, to %llu at %s, len %zu): Success (reliable)", pktType, remoteSteamID.ConvertToUint64(), target.endpoint.ToString().c_str(), nLen);
                }
                return (res == refix::lan::LanSendResult::Success);
            } else {
                refix::lan::LanSendResult res = core.Transport().SendUnreliableDetailed(target.endpoint, 250, pData, nLen);
                return (res == refix::lan::LanSendResult::Success);
            }
        } else if (IsLegacyFallbackActive()) {
            SendLanPacket(remoteSteamID, isReliable ? 6 : 7, pData, nLen);
            return true;
        }
        return false;
    }

    static bool SendRfxsMessagePayload(CSteamID remoteID, uint32_t sessionId, uint32_t clientNonce, uint32_t hostNonce,
                                      const void* pData, uint32 cbData, int nSendFlags, int64_t msgNumber, uint16_t idxLane) {
        const bool isReliable = ((nSendFlags & k_nSteamNetworkingSend_Reliable) != 0) || ((nSendFlags & 2) != 0);
        if (isReliable || cbData <= (1150 - sizeof(RfxsSinglePayloadHeader))) {
            std::vector<uint8_t> packetBuf(sizeof(RfxsSinglePayloadHeader) + cbData);
            auto* hdr = (RfxsSinglePayloadHeader*)packetBuf.data();
            hdr->magic = k_nRfxsMagic;
            hdr->type = 0x06;
            hdr->sessionId = sessionId;
            hdr->clientNonce = clientNonce;
            hdr->hostNonce = hostNonce;
            hdr->messageNumber = msgNumber;
            hdr->nSendFlags = (uint32_t)nSendFlags;
            hdr->payloadLen = cbData;
            hdr->virtualPort = 0;
            hdr->idxLane = idxLane;
            if (cbData > 0 && pData) {
                memcpy(packetBuf.data() + sizeof(RfxsSinglePayloadHeader), pData, cbData);
            }
            return SendRfxsPacket(remoteID, packetBuf.data(), packetBuf.size(), isReliable);
        }

        constexpr size_t kMaxFragmentPayload = 1150 - sizeof(RfxsUnreliableFragmentHeader);
        const uint16_t fragCount = (uint16_t)((cbData + kMaxFragmentPayload - 1) / kMaxFragmentPayload);
        const uint8_t* pSrc = (const uint8_t*)pData;

        for (uint16_t idx = 0; idx < fragCount; ++idx) {
            const uint32_t offset = idx * (uint32_t)kMaxFragmentPayload;
            const uint16_t fragLen = (uint16_t)(std::min)((size_t)kMaxFragmentPayload, (size_t)(cbData - offset));

            std::vector<uint8_t> fragBuf(sizeof(RfxsUnreliableFragmentHeader) + fragLen);
            auto* fhdr = (RfxsUnreliableFragmentHeader*)fragBuf.data();
            fhdr->magic = k_nRfxsMagic;
            fhdr->type = 0x07;
            fhdr->clientNonce = clientNonce;
            fhdr->hostNonce = hostNonce;
            fhdr->messageNumber = msgNumber;
            // Preserve caller lane in the high 16 bits without altering the 39-byte wire header.
            fhdr->nSendFlags = ((uint32_t)nSendFlags & 0xFFFFu) | ((uint32_t)idxLane << 16);
            fhdr->totalMessageLen = cbData;
            fhdr->fragmentIndex = idx;
            fhdr->fragmentCount = fragCount;
            fhdr->fragmentOffset = offset;
            fhdr->fragmentPayloadLen = fragLen;
            if (fragLen > 0 && pSrc) {
                memcpy(fragBuf.data() + sizeof(RfxsUnreliableFragmentHeader), pSrc + offset, fragLen);
            }
            SendRfxsPacket(remoteID, fragBuf.data(), fragBuf.size(), false);
        }
        return true;
    }

    static void SendMessageInternal(HSteamNetConnection hConn, CSteamID remoteID, const void* pData, uint32 cbData, int nSendFlags, int64_t msgNumber, uint16_t idxLane = 0) {
        uint32_t sessionId = 0;
        uint32_t clientNonce = 0;
        uint32_t hostNonce = 0;
        {
            std::lock_guard<std::mutex> lock(g_socketsMutex);
            auto it = g_connections.find(hConn);
            if (it != g_connections.end()) {
                sessionId = it->second.sessionId;
                clientNonce = it->second.clientNonce;
                hostNonce = it->second.hostNonce;
            }
        }
        SendRfxsMessagePayload(remoteID, sessionId, clientNonce, hostNonce, pData, cbData, nSendFlags, msgNumber, idxLane);
    }

    static void ProcessRfxsPacket(uint64_t senderSteamId, const uint8_t* payload, size_t payloadLen) {
        if (!payload || payloadLen < 5) return;
        uint32_t magic = *(const uint32_t*)payload;
        if (magic != k_nRfxsMagic) return;
        uint8_t msgType = payload[4];
        ReFixLog("[Sockets] ProcessRfxsPacket: type 0x%02X from senderSteamId %llu (len %zu)", msgType, senderSteamId, payloadLen);

        switch (msgType) {
            case 0x01: { // Handshake
                if (payloadLen < sizeof(RfxsHandshake)) return;
                const RfxsHandshake* hs = (const RfxsHandshake*)payload;
                if (hs->protocolVersion != 1) return;
                ReFixLog("[Sockets] ProcessRfxsPacket Handshake: clientSteamId=%llu, sessId=%u, clientNonce=%u, vPort=%d", hs->clientSteamId, hs->sessionId, hs->clientNonce, hs->virtualPort);

                HSteamListenSocket matchingListen = k_HSteamListenSocket_Invalid;
                {
                    std::lock_guard<std::mutex> lock(g_socketsMutex);
                    for (const auto& pair : g_listenSockets) {
                        if (pair.second == hs->virtualPort) {
                            matchingListen = pair.first;
                            break;
                        }
                    }
                }

                if (matchingListen == k_HSteamListenSocket_Invalid) {
                    RfxsHandshakeReject rej = {};
                    rej.magic = k_nRfxsMagic;
                    rej.type = 0x04;
                    rej.sessionId = hs->sessionId;
                    rej.reasonCode = k_EResultNoConnection;
                    rej.clientNonce = hs->clientNonce;
                    SendRfxsPacket(CSteamID(hs->clientSteamId), &rej, sizeof(rej), true);
                    return;
                }

                bool alreadyExists = false;
                bool alreadyConnected = false;
                RfxsConnectAccept reAccept = {};
                {
                    std::lock_guard<std::mutex> lock(g_socketsMutex);
                    for (auto& pair : g_connections) {
                        if (!pair.second.isInitiator &&
                            pair.second.clientNonce == hs->clientNonce &&
                            pair.second.remoteSteamID.ConvertToUint64() == hs->clientSteamId) {
                            alreadyExists = true;
                            if (pair.second.state == k_ESteamNetworkingConnectionState_Connected) {
                                alreadyConnected = true;
                                reAccept.magic = k_nRfxsMagic;
                                reAccept.type = 0x03;
                                reAccept.protocolVersion = 1;
                                reAccept.sessionId = pair.second.sessionId;
                                reAccept.clientNonce = pair.second.clientNonce;
                                reAccept.hostNonce = pair.second.hostNonce;
                                reAccept.flags = 0;
                            }
                            break;
                        }
                    }
                }
                if (alreadyExists) {
                    if (alreadyConnected) {
                        SendRfxsPacket(CSteamID(hs->clientSteamId), &reAccept, sizeof(reAccept), true);
                    }
                    return;
                }

                // Create incoming connection on host in Connecting state
                uint32_t hostNonce = GenerateConnectionNonce();
                HSteamNetConnection hConn = CreateReFixConnection(CSteamID(hs->clientSteamId), k_ESteamNetworkingConnectionState_Connecting, hs->sessionId, hostNonce);
                ConnectionSnapshot snap = {};
                {
                    std::lock_guard<std::mutex> lock(g_socketsMutex);
                    auto& conn = g_connections[hConn];
                    conn.isInitiator = false;
                    conn.clientNonce = hs->clientNonce;
                    conn.hostNonce = hostNonce;
                    conn.virtualPort = hs->virtualPort;
                    conn.m_hListenSocket = matchingListen;
                    // Incoming connections await local AcceptConnection() and must never transmit outbound 0x01 handshakes.
                    conn.substate = ReFixConnSubstate::Connecting_PendingAccept;

                    snap.handle = hConn;
                    snap.hListenSocket = matchingListen;
                    snap.remoteSteamID = conn.remoteSteamID;
                    snap.oldState = k_ESteamNetworkingConnectionState_None;
                    snap.newState = k_ESteamNetworkingConnectionState_Connecting;
                }
                EnqueueSocketCallbackFromSnapshot(snap);
                break;
            }

            case 0x03: { // ConnectAccept
                if (payloadLen < sizeof(RfxsConnectAccept)) return;
                const RfxsConnectAccept* acc = (const RfxsConnectAccept*)payload;
                if (acc->protocolVersion != 1) return;
                ReFixLog("[Sockets] ProcessRfxsPacket ConnectAccept: sessId=%u, clientNonce=%u, hostNonce=%u", acc->sessionId, acc->clientNonce, acc->hostNonce);

                HSteamNetConnection hClientConn = k_HSteamNetConnection_Invalid;
                ConnectionSnapshot snap = {};
                std::vector<ConnectingQueuedMsg> msgsToFlush;
                CSteamID remoteID;

                {
                    std::lock_guard<std::mutex> lock(g_socketsMutex);
                    for (auto& pair : g_connections) {
                        if (pair.second.isInitiator &&
                            pair.second.clientNonce == acc->clientNonce &&
                            pair.second.sessionId == acc->sessionId) {
                            if (pair.second.state == k_ESteamNetworkingConnectionState_Connecting) {
                                hClientConn = pair.first;
                                pair.second.hostNonce = acc->hostNonce;
                                pair.second.state = k_ESteamNetworkingConnectionState_Connected;
                                pair.second.substate = ReFixConnSubstate::Connected;

                                snap.handle = hClientConn;
                                snap.hListenSocket = k_HSteamListenSocket_Invalid;
                                snap.remoteSteamID = pair.second.remoteSteamID;
                                snap.userData = pair.second.userData;
                                strncpy_s(snap.name, sizeof(snap.name), pair.second.name, _TRUNCATE);
                                snap.oldState = k_ESteamNetworkingConnectionState_Connecting;
                                snap.newState = k_ESteamNetworkingConnectionState_Connected;

                                msgsToFlush = std::move(pair.second.connectingQueue);
                                pair.second.connectingQueue.clear();
                                pair.second.connectingQueueBytes = 0;
                                remoteID = pair.second.remoteSteamID;
                            }
                            break;
                        }
                    }
                }

                if (hClientConn != k_HSteamNetConnection_Invalid) {
                    ReFixLog("[Sockets] ConnectAccept: Transitioning conn %u to Connected (snap remote %llu)", hClientConn, snap.remoteSteamID.ConvertToUint64());
                    EnqueueSocketCallbackFromSnapshot(snap);
                    for (const auto& qMsg : msgsToFlush) {
                        SendMessageInternal(hClientConn, remoteID, qMsg.data.data(), (uint32_t)qMsg.data.size(), qMsg.flags, qMsg.messageNumber, qMsg.idxLane);
                    }
                } else {
                    ReFixLog("[Sockets] ConnectAccept: NO MATCHING CONNECTION FOUND! sessId=%u, clientNonce=%u", acc->sessionId, acc->clientNonce);
                }
                break;
            }

            case 0x04: { // HandshakeReject
                if (payloadLen < sizeof(RfxsHandshakeReject)) return;
                const RfxsHandshakeReject* rej = (const RfxsHandshakeReject*)payload;

                ConnectionSnapshot snap = {};
                bool found = false;
                auto now = std::chrono::steady_clock::now();
                {
                    std::lock_guard<std::mutex> lock(g_socketsMutex);
                    for (auto& pair : g_connections) {
                        if (pair.second.isInitiator && pair.second.clientNonce == rej->clientNonce) {
                            // Allow a short grace window for host listen-socket startup races; PumpRfxsConnections retries.
                            if (std::chrono::duration_cast<std::chrono::milliseconds>(now - pair.second.connectionStartTime).count() < 1500) {
                                break;
                            }
                            snap.handle = pair.first;
                            snap.hListenSocket = k_HSteamListenSocket_Invalid;
                            snap.remoteSteamID = pair.second.remoteSteamID;
                            snap.remoteAddr = pair.second.remoteAddr;
                            snap.hasRemoteAddr = pair.second.hasRemoteAddr;
                            snap.userData = pair.second.userData;
                            snap.oldState = pair.second.state;
                            snap.newState = k_ESteamNetworkingConnectionState_ProblemDetectedLocally;
                            snap.endReason = rej->reasonCode;
                            pair.second.state = k_ESteamNetworkingConnectionState_ProblemDetectedLocally;
                            pair.second.substate = ReFixConnSubstate::Closed;
                            found = true;
                            break;
                        }
                    }
                }
                if (found) {
                    EnqueueSocketCallbackFromSnapshot(snap);
                }
                break;
            }

            case 0x05: { // Disconnect
                if (payloadLen < sizeof(RfxsDisconnect)) return;
                const RfxsDisconnect* disc = (const RfxsDisconnect*)payload;

                ConnectionSnapshot snap = {};
                bool found = false;
                {
                    std::lock_guard<std::mutex> lock(g_socketsMutex);
                    for (auto& pair : g_connections) {
                        if ((pair.second.remoteSteamID.ConvertToUint64() == senderSteamId || senderSteamId == 0) &&
                            (pair.second.sessionId == disc->sessionId ||
                             (pair.second.clientNonce == disc->clientNonce && pair.second.hostNonce == disc->hostNonce))) {
                            if (pair.second.state != k_ESteamNetworkingConnectionState_ClosedByPeer &&
                                pair.second.state != k_ESteamNetworkingConnectionState_None) {
                                snap.handle = pair.first;
                                snap.hListenSocket = pair.second.m_hListenSocket;
                                snap.remoteSteamID = pair.second.remoteSteamID;
                                snap.userData = pair.second.userData;
                                snap.oldState = pair.second.state;
                                snap.newState = k_ESteamNetworkingConnectionState_ClosedByPeer;
                                snap.endReason = disc->reason;
                                pair.second.state = k_ESteamNetworkingConnectionState_ClosedByPeer;
                                pair.second.substate = ReFixConnSubstate::Closed;
                                found = true;
                            }
                            break;
                        }
                    }
                }
                if (found) {
                    EnqueueSocketCallbackFromSnapshot(snap);
                }
                break;
            }

            case 0x06: { // SinglePayload
                if (payloadLen < sizeof(RfxsSinglePayloadHeader)) return;
                const RfxsSinglePayloadHeader* hdr = (const RfxsSinglePayloadHeader*)payload;
                if (payloadLen < sizeof(RfxsSinglePayloadHeader) + hdr->payloadLen) return;

                const uint8_t* msgData = payload + sizeof(RfxsSinglePayloadHeader);

                std::lock_guard<std::mutex> lock(g_socketsMutex);
                ReFixConnection* pConn = nullptr;
                for (auto& pair : g_connections) {
                    if ((pair.second.remoteSteamID.ConvertToUint64() == senderSteamId || senderSteamId == 0) &&
                        (pair.second.sessionId == hdr->sessionId ||
                         (pair.second.clientNonce == hdr->clientNonce && pair.second.hostNonce == hdr->hostNonce))) {
                        pConn = &pair.second;
                        break;
                    }
                }
                if (!pConn || pConn->state != k_ESteamNetworkingConnectionState_Connected) {
                    return;
                }

                SteamNetworkingMessage_t* msg = AllocateReFixMessage(hdr->payloadLen);
                if (!msg) return;

                if (hdr->payloadLen > 0) {
                    memcpy(msg->m_pData, msgData, hdr->payloadLen);
                }
                msg->m_conn = pConn->handle;
                msg->m_identityPeer.SetSteamID64(pConn->remoteSteamID.ConvertToUint64());
                msg->m_nConnUserData = pConn->userData;
                msg->m_usecTimeReceived = (SteamNetworkingMicroseconds)std::chrono::duration_cast<std::chrono::microseconds>(
                    std::chrono::steady_clock::now().time_since_epoch()).count();
                msg->m_nMessageNumber = hdr->messageNumber;
                msg->m_nFlags = ((hdr->nSendFlags & k_nSteamNetworkingSend_Reliable) != 0 || (hdr->nSendFlags & 2) != 0) ? k_nSteamNetworkingSend_Reliable : 0;
                msg->m_idxLane = hdr->idxLane;
                msg->m_nChannel = 0;

                pConn->incomingMessages.push(msg);
                break;
            }

            case 0x07: { // UnreliableFragment
                if (payloadLen < sizeof(RfxsUnreliableFragmentHeader)) return;
                const RfxsUnreliableFragmentHeader* fhdr = (const RfxsUnreliableFragmentHeader*)payload;
                if (payloadLen < sizeof(RfxsUnreliableFragmentHeader) + fhdr->fragmentPayloadLen) return;
                if (fhdr->fragmentIndex >= fhdr->fragmentCount) return;
                if (fhdr->fragmentOffset + fhdr->fragmentPayloadLen > fhdr->totalMessageLen) return;
                if (fhdr->totalMessageLen > 262107) return;

                const uint8_t* fragData = payload + sizeof(RfxsUnreliableFragmentHeader);

                std::lock_guard<std::mutex> lock(g_socketsMutex);
                ReFixConnection* pConn = nullptr;
                for (auto& pair : g_connections) {
                    if ((pair.second.remoteSteamID.ConvertToUint64() == senderSteamId || senderSteamId == 0) &&
                        ((pair.second.clientNonce == fhdr->clientNonce && pair.second.hostNonce == fhdr->hostNonce) ||
                         pair.second.remoteSteamID.ConvertToUint64() == senderSteamId)) {
                        pConn = &pair.second;
                        break;
                    }
                }
                if (!pConn || pConn->state != k_ESteamNetworkingConnectionState_Connected) {
                    return;
                }

                auto now = std::chrono::steady_clock::now();
                for (auto it = pConn->unreliableContexts.begin(); it != pConn->unreliableContexts.end(); ) {
                    if (std::chrono::duration_cast<std::chrono::milliseconds>(now - it->second.startTime).count() > 500) {
                        g_reassemblyBytesTracked -= it->second.buffer.size();
                        it = pConn->unreliableContexts.erase(it);
                    } else {
                        ++it;
                    }
                }

                auto ctxIt = pConn->unreliableContexts.find(fhdr->messageNumber);
                if (ctxIt == pConn->unreliableContexts.end()) {
                    if (pConn->unreliableContexts.size() >= 4 ||
                        g_reassemblyBytesTracked + fhdr->totalMessageLen > 2 * 1024 * 1024) {
                        return; // Drop fragment: limit exceeded
                    }
                    UnreliableReassemblyContext ctx;
                    ctx.messageNumber = fhdr->messageNumber;
                    ctx.totalLen = fhdr->totalMessageLen;
                    ctx.fragmentCount = fhdr->fragmentCount;
                    ctx.fragmentsReceived = 0;
                    ctx.idxLane = (uint16_t)(fhdr->nSendFlags >> 16);
                    ctx.startTime = now;
                    ctx.buffer.resize(fhdr->totalMessageLen, 0);
                    ctx.receivedMap.resize(fhdr->fragmentCount, false);

                    g_reassemblyBytesTracked += fhdr->totalMessageLen;
                    ctxIt = pConn->unreliableContexts.emplace(fhdr->messageNumber, std::move(ctx)).first;
                }

                auto& ctx = ctxIt->second;
                if (ctx.totalLen != fhdr->totalMessageLen || ctx.fragmentCount != fhdr->fragmentCount) {
                    return;
                }

                if (!ctx.receivedMap[fhdr->fragmentIndex]) {
                    ctx.receivedMap[fhdr->fragmentIndex] = true;
                    ctx.fragmentsReceived++;
                    memcpy(ctx.buffer.data() + fhdr->fragmentOffset, fragData, fhdr->fragmentPayloadLen);

                    if (ctx.fragmentsReceived == ctx.fragmentCount) {
                        SteamNetworkingMessage_t* msg = AllocateReFixMessage(ctx.totalLen);
                        if (msg) {
                            if (ctx.totalLen > 0) {
                                memcpy(msg->m_pData, ctx.buffer.data(), ctx.totalLen);
                            }
                            msg->m_conn = pConn->handle;
                            msg->m_identityPeer.SetSteamID64(pConn->remoteSteamID.ConvertToUint64());
                            msg->m_nConnUserData = pConn->userData;
                            msg->m_usecTimeReceived = (SteamNetworkingMicroseconds)std::chrono::duration_cast<std::chrono::microseconds>(
                                std::chrono::steady_clock::now().time_since_epoch()).count();
                            msg->m_nMessageNumber = ctx.messageNumber;
                            msg->m_nFlags = 0;
                            msg->m_idxLane = ctx.idxLane;
                            msg->m_nChannel = 0;

                            pConn->incomingMessages.push(msg);
                        }
                        g_reassemblyBytesTracked -= ctx.buffer.size();
                        pConn->unreliableContexts.erase(ctxIt);
                    }
                }
                break;
            }

            default:
                break;
        }
    }

    static void PollNetwork() {
        if (!IsLegacyFallbackActive()) return;
        if (g_udpSocket == INVALID_SOCKET) return;

        char recvBuf[65536];
        sockaddr_in fromAddr = {};
        int fromLen;

        while (true) {
            fromLen = sizeof(fromAddr);
            int ret = recvfrom(g_udpSocket, recvBuf, sizeof(recvBuf), 0, (sockaddr*)&fromAddr, &fromLen);
            if (ret <= 0) break;
            g_legacyRecvFromCount.fetch_add(1);

            // Filter out canonical LAN transport wire packets (which share port 47584 with SO_REUSEADDR)
            // Any packet with REFIX_WIRE_MAGIC and matching payload length is canonical and MUST bypass legacy decoder.
            if (ret >= (int)sizeof(refix::lan::WireHeader)) {
                const auto* wireHdr = reinterpret_cast<const refix::lan::WireHeader*>(recvBuf);
                if (wireHdr->magic == refix::lan::REFIX_WIRE_MAGIC &&
                    wireHdr->version == refix::lan::REFIX_WIRE_VERSION &&
                    ret == (int)(sizeof(refix::lan::WireHeader) + wireHdr->payloadLen)) {
                    continue; // Handled by canonical LAN transport, bypass legacy decoder
                }
            }

            if (ret >= (int)sizeof(NetPacketHeader)) {
                NetPacketHeader* hdr = (NetPacketHeader*)recvBuf;
                if (hdr->magic == 0x52464958) {
                    if (hdr->senderID == g_localSteamID) continue; // Ignore own echoes

                    uint8_t* payload = (uint8_t*)recvBuf + sizeof(NetPacketHeader);
                    size_t pLen = ret - sizeof(NetPacketHeader);

                    ReFixLog("[PollNetwork] Received msgType=%d from=%llu payloadLen=%zu", hdr->msgType, hdr->senderID, pLen);

                    uint32_t senderIp = ntohl(fromAddr.sin_addr.s_addr);
                    uint16_t senderPort = ntohs(fromAddr.sin_port);

                    // BLOCKER 12: Discovery Source Policy
                    // 1. DISCOVERY (msgType 1 [Ping/Beacon] or 2 [Lobby Announcement])
                    //    can establish or update peer endpoints.
                    if (hdr->msgType == 1 || hdr->msgType == 2) {
                        LobbyDataUpdate_t dataUpd = {};
                        bool hasUpdates = false;
                        {
                            std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
                        DiscoveredPeer& peer = g_peers[hdr->senderID];
                        peer.steamID = hdr->senderID;
                        peer.ip = senderIp;
                        peer.port = senderPort;
                        peer.lastSeen = std::chrono::steady_clock::now();

                        if (hdr->msgType == 1 && pLen > 0) { // Ping with persona name
                            peer.personaName.assign((char*)payload, pLen);
                            // Notify game that LAN friend is online with persona name
                            PersonaStateChange_t change = {};
                            change.m_ulSteamID = hdr->senderID;
                            change.m_nChangeFlags = k_EPersonaChangeName | k_EPersonaChangeStatus | k_EPersonaChangeRelationshipChanged;
                            PostCallback(PersonaStateChange_t::k_iCallback, &change, sizeof(change));
                        } else if (hdr->msgType == 2 && pLen > 0) { // Lobby Announcement
                            std::string meta((char*)payload, pLen);
                            std::stringstream ss(meta);
                            std::string firstLine;
                            if (std::getline(ss, firstLine)) {
                                std::stringstream fss(firstLine);
                                uint64_t lID = 0, lOwner = 0;
                                int lMax = 4;
                                std::string ownerName;
                                fss >> lID >> lOwner >> lMax;
                                if (fss >> ownerName && !ownerName.empty()) {
                                    peer.personaName = ownerName;
                                }
                                if (lID != 0) {
                                    LobbyInfo& lob = g_lobbies[lID];
                                    lob.id = lID;
                                    lob.owner = lOwner;
                                    lob.maxMembers = lMax;
                                    lob.lastSeen = std::chrono::steady_clock::now();
                                    if (std::find(lob.members.begin(), lob.members.end(), lOwner) == lob.members.end()) {
                                        lob.members.push_back(lOwner);
                                    }
                                    std::string line;
                                    while (std::getline(ss, line)) {
                                        size_t eqPos = line.find('=');
                                        if (eqPos != std::string::npos && eqPos > 0) {
                                            std::string k = line.substr(0, eqPos);
                                            std::string v = line.substr(eqPos + 1);
                                            lob.data[k] = v;
                                            hasUpdates = true;
                                        }
                                    }
                                    if (hasUpdates) {
                                        dataUpd.m_ulSteamIDLobby = lID;
                                        dataUpd.m_ulSteamIDMember = lID;
                                        dataUpd.m_bSuccess = 1;
                                    }
                                }
                            }
                        }
                        }
                        if (hasUpdates) {
                            PostCallback(LobbyDataUpdate_t::k_iCallback, &dataUpd, sizeof(dataUpd));
                        }
                    } else if (hdr->msgType == 7 || hdr->msgType == 8) {
                        // 2. HANDSHAKE (7=Handshake, 8=Handshake ACK)
                        //    Only allowed if peer/endpoint is coherent.
                        //    Do NOT allow a packet to silently change the endpoint of an already discovered peer!
                        bool endpointCoherent = true;
                        {
                            std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
                            auto it = g_peers.find(hdr->senderID);
                            if (it != g_peers.end()) {
                                if (it->second.ip != senderIp || it->second.port != senderPort) {
                                    ReFixLog("[PollNetwork] INCOHERENT handshake endpoint from steamID=%llu! Known=%u:%u, Received=%u:%u. Dropping packet.",
                                             hdr->senderID, it->second.ip, it->second.port, senderIp, senderPort);
                                    endpointCoherent = false;
                                } else {
                                    it->second.lastSeen = std::chrono::steady_clock::now();
                                }
                            } else {
                                // First-time establishment via handshake
                                DiscoveredPeer& peer = g_peers[hdr->senderID];
                                peer.steamID = hdr->senderID;
                                peer.ip = senderIp;
                                peer.port = senderPort;
                                peer.lastSeen = std::chrono::steady_clock::now();
                            }
                        }
                        if (!endpointCoherent) {
                            continue; // Drop incoherent handshake packet!
                        }
                    } else if (hdr->msgType == 6 || hdr->msgType == 9 || hdr->msgType == 5) {
                        // 3. DATA / ACK (6=Sockets Payload, 9=Sockets ACK, 5=P2P)
                        //    MUST NOT turn into discovery by themselves.
                        //    If peer already discovered, verify matching endpoint; if mismatched, reject!
                        bool endpointValid = true;
                        {
                            std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
                            auto it = g_peers.find(hdr->senderID);
                            if (it != g_peers.end()) {
                                if (it->second.ip != senderIp || it->second.port != senderPort) {
                                    ReFixLog("[PollNetwork] DATA/ACK rejected: mismatched endpoint for steamID=%llu! Known=%u:%u, Received=%u:%u.",
                                             hdr->senderID, it->second.ip, it->second.port, senderIp, senderPort);
                                    endpointValid = false;
                                } else {
                                    it->second.lastSeen = std::chrono::steady_clock::now();
                                }
                            }
                        }
                        if (!endpointValid) {
                            continue; // Drop data packet from mismatched endpoint!
                        }
                        if (hdr->msgType == 5 && pLen >= 4) { // P2P packet
                            int channel = *(int*)payload;
                            P2PPacket pkt;
                            pkt.senderID = hdr->senderID;
                            pkt.channel = channel;
                            pkt.data.assign(payload + 4, payload + pLen);
                            MaybeDispatchP2PSessionRequest(hdr->senderID);
                            std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
                            g_p2pIncoming[channel].push(pkt);
                        }
                    }

                    if (hdr->msgType == 1 && pLen > 0) {
                        if (pLen < 4 || memcmp(payload, "ACK_", 4) != 0) {
                            std::string reply = "ACK_" + g_personaName;
                            sockaddr_in replyDest = {};
                            replyDest.sin_family = AF_INET;
                            replyDest.sin_port = fromAddr.sin_port;
                            replyDest.sin_addr = fromAddr.sin_addr;

                            if (IsAllowedLanAddress((const sockaddr*)&replyDest)) {
                                std::vector<uint8_t> rBuf(sizeof(NetPacketHeader) + reply.size());
                                NetPacketHeader* rHdr = (NetPacketHeader*)rBuf.data();
                                rHdr->magic = 0x52464958;
                                rHdr->msgType = 1;
                                rHdr->senderID = g_localSteamID;
                                rHdr->appID = g_appID;
                                rHdr->payloadLen = (uint32_t)reply.size();
                                memcpy(rBuf.data() + sizeof(NetPacketHeader), reply.data(), reply.size());
                                g_legacySendToCount.fetch_add(1);
                                sendto(g_udpSocket, (const char*)rBuf.data(), (int)rBuf.size(), 0, (sockaddr*)&replyDest, sizeof(replyDest));
                            }
                        }
                    } else if (hdr->msgType == 3) { // Lobby Query (FIND-06)
                        uint64_t actLobby = GetPreferredActiveLobbyID();
                        if (actLobby != 0) {
                            std::string meta;
                            {
                                std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
                                auto it = g_lobbies.find(actLobby);
                                if (it != g_lobbies.end() && it->second.owner == g_localSteamID) {
                                    std::stringstream ss;
                                    ss << it->second.id << " " << it->second.owner << " " << it->second.maxMembers << " " << g_personaName;
                                    for (const auto& kv : it->second.data) {
                                        ss << "\n" << kv.first << "=" << kv.second;
                                    }
                                    meta = ss.str();
                                }
                            }
                            if (!meta.empty()) {
                                sockaddr_in replyDest = {};
                                replyDest.sin_family = AF_INET;
                                replyDest.sin_port = fromAddr.sin_port;
                                replyDest.sin_addr = fromAddr.sin_addr;
                                if (IsAllowedLanAddress((const sockaddr*)&replyDest)) {
                                    std::vector<uint8_t> rBuf(sizeof(NetPacketHeader) + meta.size());
                                    NetPacketHeader* rHdr = (NetPacketHeader*)rBuf.data();
                                    rHdr->magic = 0x52464958;
                                    rHdr->msgType = 2; // LobbyAnnounce response
                                    rHdr->senderID = g_localSteamID;
                                    rHdr->appID = g_appID;
                                    rHdr->payloadLen = (uint32_t)meta.size();
                                    memcpy(rBuf.data() + sizeof(NetPacketHeader), meta.data(), meta.size());
                                    g_legacySendToCount.fetch_add(1);
                                    sendto(g_udpSocket, (const char*)rBuf.data(), (int)rBuf.size(), 0, (sockaddr*)&replyDest, sizeof(replyDest));
                                }
                            }
                        }
                    } else if (hdr->msgType == 7 && pLen >= sizeof(SocketsHandshake)) { // Sockets Handshake
                        SocketsHandshake* hs = (SocketsHandshake*)payload;
                        if (hs->protocolVersion == 1) {
                            CSteamID remoteID(hdr->senderID);
                            uint32_t sessionId = hs->sessionId;
                            uint32_t nonce = hs->connectionNonce;
                            bool isNew = false;
                            HSteamNetConnection hNotify = 0;
                            ConnectionSnapshot snap = {};

                            {
                                std::lock_guard<std::mutex> lock(g_socketsMutex);
                                auto it = g_sessionToConnection.find(sessionId);
                                if (it == g_sessionToConnection.end()) {
                                    hNotify = g_nextConnectionHandle++;
                                    while (hNotify == k_HSteamNetConnection_Invalid || g_connections.find(hNotify) != g_connections.end()) {
                                        hNotify = g_nextConnectionHandle++;
                                    }
                                    ReFixConnection conn;
                                    conn.handle = hNotify;
                                    conn.sessionId = sessionId;
                                    conn.connectionNonce = nonce;
                                    conn.remoteSteamID = remoteID;
                                    conn.state = k_ESteamNetworkingConnectionState_Connecting;
                                    conn.substate = ReFixConnSubstate::Connected;
                                    conn.userData = 0;
                                    memset(conn.name, 0, sizeof(conn.name));
                                    conn.messageCountOut = 0;
                                    conn.pollGroup = 0;
                                    conn.isInitiator = false;
                                    conn.connectionStartTime = std::chrono::steady_clock::now();
                                    conn.lastHandshakeSendTime = conn.connectionStartTime;
                                    conn.handshakeRetries = 0;
                                    conn.nextReliableSequenceOut = 1;
                                    conn.highestReliableAckReceived = 0;
                                    conn.nextReliableSequenceExpected = 1;
                                    conn.pingMs = -1;

                                    g_connections[hNotify] = conn;
                                    g_sessionToConnection[sessionId] = hNotify;
                                    isNew = true;

                                    snap.handle = hNotify;
                                    snap.remoteSteamID = remoteID;
                                    snap.oldState = k_ESteamNetworkingConnectionState_None;
                                    snap.newState = k_ESteamNetworkingConnectionState_Connecting;
                                }
                            }

                            if (isNew) {
                                EnqueueSocketCallbackFromSnapshot(snap);
                            }

                            // Always send Handshake ACK back UNICAST (HOST_TO_CLIENT)
                            SocketsHandshakeAck ack = { 1, sessionId, nonce };
                            SendLanPacket(remoteID, 8, &ack, sizeof(ack), ReFix::PacketDirection::HOST_TO_CLIENT);
                        }
                    } else if (hdr->msgType == 8 && pLen >= sizeof(SocketsHandshakeAck)) { // Sockets Handshake ACK
                        SocketsHandshakeAck* ack = (SocketsHandshakeAck*)payload;
                        uint32_t sessionId = ack->sessionId;
                        uint32_t nonce = ack->connectionNonce;
                        CSteamID remoteID(hdr->senderID);
                        bool stateChanged = false;
                        ConnectionSnapshot snap = {};

                        {
                            std::lock_guard<std::mutex> lock(g_socketsMutex);
                            auto it = g_sessionToConnection.find(sessionId);
                            if (it != g_sessionToConnection.end()) {
                                ReFixConnection& conn = g_connections[it->second];
                                // BLOQUEANTE 2 & 8: Validate remote SteamID64, sessionId, and connectionNonce!
                                if (conn.remoteSteamID == remoteID && conn.connectionNonce == nonce) {
                                    if (conn.state == k_ESteamNetworkingConnectionState_Connecting) {
                                        snap.handle = conn.handle;
                                        snap.remoteSteamID = conn.remoteSteamID;
                                        snap.userData = conn.userData;
                                        strncpy_s(snap.name, sizeof(snap.name), conn.name, _TRUNCATE);
                                        snap.oldState = conn.state;
                                        snap.newState = k_ESteamNetworkingConnectionState_Connected;

                                        conn.state = k_ESteamNetworkingConnectionState_Connected;
                                        conn.substate = ReFixConnSubstate::Connected;
                                        stateChanged = true;

                                        // Measured Initial Handshake RTT: round-trip duration from client handshake transmission to handshake ACK reception
                                        auto now = std::chrono::steady_clock::now();
                                        conn.pingMs = std::chrono::duration_cast<std::chrono::milliseconds>(now - conn.lastHandshakeSendTime).count();
                                    }
                                } else {
                                    ReFixLog("[PollNetwork] REJECTED handshake ACK: nonce or remoteID mismatch!");
                                }
                            }
                        }

                        if (stateChanged) {
                            EnqueueSocketCallbackFromSnapshot(snap);
                        }
                    } else if (hdr->msgType == 9 && pLen >= sizeof(SocketsAckPacket)) { // Sockets Data ACK
                        SocketsAckPacket* ackPkt = (SocketsAckPacket*)payload;
                        std::lock_guard<std::mutex> lock(g_socketsMutex);
                        auto it = g_sessionToConnection.find(ackPkt->sessionId);
                        if (it != g_sessionToConnection.end()) {
                            ReFixConnection& conn = g_connections[it->second];
                            if (conn.remoteSteamID == CSteamID(hdr->senderID)) {
                                if (ackPkt->ackSequence > conn.highestReliableAckReceived) {
                                    conn.highestReliableAckReceived = ackPkt->ackSequence;
                                    auto now = std::chrono::steady_clock::now();
                                    for (const auto& rOut : conn.unackedOutbound) {
                                        if (rOut.sequence <= ackPkt->ackSequence) {
                                            int64_t rtt = std::chrono::duration_cast<std::chrono::milliseconds>(now - rOut.lastSendTime).count();
                                            if (rtt >= 0) conn.pingMs = rtt;
                                        }
                                    }
                                    conn.unackedOutbound.erase(
                                        std::remove_if(conn.unackedOutbound.begin(), conn.unackedOutbound.end(),
                                            [&](const ReliablePacketOut& rOut) { return rOut.sequence <= ackPkt->ackSequence; }),
                                        conn.unackedOutbound.end());
                                }
                            }
                        }
                    } else if (hdr->msgType == 6 && pLen >= (sizeof(uint32_t) + sizeof(SocketsPayloadHeader))) { // Sockets Payload
                        uint32_t sessionId = *(uint32_t*)payload;
                        SocketsPayloadHeader head = *(SocketsPayloadHeader*)(payload + sizeof(uint32_t));
                        uint32_t payloadDataLen = pLen - sizeof(uint32_t) - sizeof(SocketsPayloadHeader);
                        const uint8_t* payloadData = payload + sizeof(uint32_t) + sizeof(SocketsPayloadHeader);

                        CSteamID remoteID(hdr->senderID);
                        bool sendAck = false;
                        uint64_t ackSeqToSend = 0;
                        bool connIsInitiator = false;

                        {
                            std::lock_guard<std::mutex> sockLock(g_socketsMutex);
                            auto it = g_sessionToConnection.find(sessionId);
                            if (it != g_sessionToConnection.end() && g_connections[it->second].state == k_ESteamNetworkingConnectionState_Connected) {
                                ReFixConnection& conn = g_connections[it->second];
                                connIsInitiator = conn.isInitiator;
                                if (conn.remoteSteamID == remoteID) {
                                    // 1. Process piggybacked ACK
                                    if (head.ack > conn.highestReliableAckReceived) {
                                        conn.highestReliableAckReceived = head.ack;
                                        conn.unackedOutbound.erase(
                                            std::remove_if(conn.unackedOutbound.begin(), conn.unackedOutbound.end(),
                                                [&](const ReliablePacketOut& rOut) { return rOut.sequence <= head.ack; }),
                                            conn.unackedOutbound.end());
                                    }

                                    bool isReliable = (head.flags & k_nSteamNetworkingSend_Reliable) != 0;

                                    if (isReliable) {
                                        sendAck = true;
                                        if (head.sequence < conn.nextReliableSequenceExpected) {
                                            // Duplicate reliable: re-ACK with current expected - 1
                                            ackSeqToSend = conn.nextReliableSequenceExpected > 0 ? (conn.nextReliableSequenceExpected - 1) : 0;
                                        } else if (head.sequence > conn.nextReliableSequenceExpected) {
                                            // Out of order: buffer it
                                            if (conn.outOfOrderInbound.find(head.sequence) == conn.outOfOrderInbound.end()) {
                                                SteamNetworkingMessage_t* msg = (SteamNetworkingMessage_t*)malloc(sizeof(SteamNetworkingMessage_t) + payloadDataLen);
                                                memset(msg, 0, sizeof(SteamNetworkingMessage_t));
                                                msg->m_pData = (void*)(msg + 1);
                                                memcpy(msg->m_pData, payloadData, payloadDataLen);
                                                msg->m_cbSize = payloadDataLen;
                                                msg->m_conn = it->second;
                                                msg->m_identityPeer.SetSteamID64(hdr->senderID);
                                                msg->m_pfnFreeData = nullptr;
                                                msg->m_pfnRelease = ReleaseReFixMessage;
                                                msg->m_nChannel = head.channel;
                                                msg->m_nFlags = head.flags;
                                                msg->m_nMessageNumber = head.messageNumber;

                                                ReFix::MessageTracker::Get().TrackAlloc(msg, sizeof(SteamNetworkingMessage_t) + payloadDataLen, "OutOfOrderInbound");
                                                conn.outOfOrderInbound[head.sequence] = msg;
                                            }
                                            ackSeqToSend = conn.nextReliableSequenceExpected > 0 ? (conn.nextReliableSequenceExpected - 1) : 0;
                                        } else {
                                            // In order reliable packet!
                                            SteamNetworkingMessage_t* msg = (SteamNetworkingMessage_t*)malloc(sizeof(SteamNetworkingMessage_t) + payloadDataLen);
                                            memset(msg, 0, sizeof(SteamNetworkingMessage_t));
                                            msg->m_pData = (void*)(msg + 1);
                                            memcpy(msg->m_pData, payloadData, payloadDataLen);
                                            msg->m_cbSize = payloadDataLen;
                                            msg->m_conn = it->second;
                                            msg->m_identityPeer.SetSteamID64(hdr->senderID);
                                            msg->m_pfnFreeData = nullptr;
                                            msg->m_pfnRelease = ReleaseReFixMessage;
                                            msg->m_nChannel = head.channel;
                                            msg->m_nFlags = head.flags;
                                            msg->m_nMessageNumber = head.messageNumber;

                                            ReFix::MessageTracker::Get().TrackAlloc(msg, sizeof(SteamNetworkingMessage_t) + payloadDataLen, "InOrderReliable");
                                            conn.incomingMessages.push(msg);

                                            conn.nextReliableSequenceExpected++;

                                            // Drain any buffered contiguous out of order packets
                                            while (conn.outOfOrderInbound.find(conn.nextReliableSequenceExpected) != conn.outOfOrderInbound.end()) {
                                                conn.incomingMessages.push(conn.outOfOrderInbound[conn.nextReliableSequenceExpected]);
                                                conn.outOfOrderInbound.erase(conn.nextReliableSequenceExpected);
                                                conn.nextReliableSequenceExpected++;
                                            }
                                            ackSeqToSend = conn.nextReliableSequenceExpected - 1;
                                        }
                                    } else {
                                        // Unreliable packet! Deliver immediately, do not touch reliable sequence!
                                        SteamNetworkingMessage_t* msg = (SteamNetworkingMessage_t*)malloc(sizeof(SteamNetworkingMessage_t) + payloadDataLen);
                                        memset(msg, 0, sizeof(SteamNetworkingMessage_t));
                                        msg->m_pData = (void*)(msg + 1);
                                        memcpy(msg->m_pData, payloadData, payloadDataLen);
                                        msg->m_cbSize = payloadDataLen;
                                        msg->m_conn = it->second;
                                        msg->m_identityPeer.SetSteamID64(hdr->senderID);
                                        msg->m_pfnFreeData = nullptr;
                                        msg->m_pfnRelease = ReleaseReFixMessage;
                                        msg->m_nChannel = head.channel;
                                        msg->m_nFlags = head.flags;
                                        msg->m_nMessageNumber = head.messageNumber;

                                        ReFix::MessageTracker::Get().TrackAlloc(msg, sizeof(SteamNetworkingMessage_t) + payloadDataLen, "UnreliableMessage");
                                        conn.incomingMessages.push(msg);
                                    }
                                }
                            }
                        }

                        if (sendAck) {
                            SocketsAckPacket ackPkt = { sessionId, ackSeqToSend };
                            ReFix::PacketDirection ackDir = connIsInitiator ? ReFix::PacketDirection::CLIENT_TO_HOST : ReFix::PacketDirection::HOST_TO_CLIENT;
                            SendLanPacket(remoteID, 9, &ackPkt, sizeof(ackPkt), ackDir);
                        }
                    }
                }
            }
        }
    }

    // Decoupled from PollNetwork() so Canonical LanCore mode also drives Rfxs handshake retries and timeouts.
    static void PumpRfxsConnections() {
        static std::atomic<int64_t> s_lastPumpMs{ 0 };
        const int64_t nowMs = static_cast<int64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
        const int64_t prevMs = s_lastPumpMs.load(std::memory_order_relaxed);
        if (nowMs - prevMs < 15) return;
        s_lastPumpMs.store(nowMs, std::memory_order_relaxed);

        struct PendingSend {
            CSteamID remoteSteamID;
            uint8_t msgType;
            std::vector<uint8_t> payload;
            ReFix::PacketDirection dir;
        };
        struct PendingRfxsHandshake {
            CSteamID remoteSteamID;
            RfxsHandshake hs;
        };
        std::vector<PendingSend> toSend;
        std::vector<PendingRfxsHandshake> rfxsToSend;
        std::vector<ConnectionSnapshot> timeoutsToNotify;
        bool needDiscoveryBroadcast = false;
        std::string discoveryBroadcastPayload;

        // Snapshot known resolved peer IDs under g_emuMutex FIRST (Strict lock hierarchy: zero nesting!)
        std::vector<uint64_t> resolvedPeersList;
        {
            std::lock_guard<std::recursive_mutex> emuLock(g_emuMutex);
            for (const auto& kv : g_peers) {
                if (kv.second.ip != 0 && kv.second.port != 0) {
                    resolvedPeersList.push_back(kv.first);
                }
            }
        }
        if (g_transportMode.load() == TransportMode::Canonical) {
            for (const auto& peer : refix::lan::ILanCore::Get().Peers().GetAllPeers()) {
                if (peer.externalId.numericId != 0 && peer.endpoint.IsValid()) {
                    resolvedPeersList.push_back(peer.externalId.numericId);
                }
            }
        }

        const bool legacyActive = IsLegacyFallbackActive();
        {
            auto now = std::chrono::steady_clock::now();
            std::lock_guard<std::mutex> lock(g_socketsMutex);
            for (auto& pair : g_connections) {
                ReFixConnection& conn = pair.second;
                if (conn.state == k_ESteamNetworkingConnectionState_Connecting) {
                    if (conn.substate == ReFixConnSubstate::Connecting_WaitingDiscovery) {
                        uint64_t targetPeer = conn.remoteSteamID.ConvertToUint64();
                        bool peerResolved = false;
                        for (uint64_t pId : resolvedPeersList) {
                            if (pId == targetPeer) {
                                peerResolved = true;
                                break;
                            }
                        }
                        if (!peerResolved && targetPeer != 0) {
                            peerResolved = ResolvePeerTargetFromSteamId(targetPeer).found;
                        }

                        if (peerResolved) {
                            conn.substate = ReFixConnSubstate::Connecting_HandshakeSent;
                            conn.lastHandshakeSendTime = now;
                            conn.handshakeRetries = 0;

                            if (legacyActive) {
                                SocketsHandshake hs;
                                hs.protocolVersion = 1;
                                hs.sessionId = conn.sessionId;
                                hs.connectionNonce = conn.connectionNonce;
                                hs.capabilities = 0;
                                hs.remotePeerId = conn.remoteSteamID.ConvertToUint64();

                                std::vector<uint8_t> hsData((uint8_t*)&hs, (uint8_t*)&hs + sizeof(hs));
                                toSend.push_back({ conn.remoteSteamID, 7, std::move(hsData), ReFix::PacketDirection::CLIENT_TO_HOST });
                            } else {
                                RfxsHandshake hs = {};
                                hs.magic = k_nRfxsMagic;
                                hs.type = 0x01;
                                hs.protocolVersion = 1;
                                hs.sessionId = conn.sessionId;
                                hs.clientNonce = conn.clientNonce;
                                hs.virtualPort = conn.virtualPort;
                                hs.clientSteamId = g_localSteamID;
                                hs.flags = 0;
                                rfxsToSend.push_back({ conn.remoteSteamID, hs });
                            }
                        } else {
                            if (std::chrono::duration_cast<std::chrono::milliseconds>(now - conn.lastHandshakeSendTime).count() > 100) {
                                conn.lastHandshakeSendTime = now;
                                needDiscoveryBroadcast = true;
                                discoveryBroadcastPayload = g_personaName;
                            }
                        }
                    } else if (conn.substate == ReFixConnSubstate::Connecting_HandshakeSent) {
                        int64_t elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - conn.connectionStartTime).count();
                        if (elapsed > 5000) {
                            conn.state = k_ESteamNetworkingConnectionState_ProblemDetectedLocally;
                            conn.substate = ReFixConnSubstate::Closed;
                            ConnectionSnapshot snap = {};
                            snap.handle = conn.handle;
                            snap.remoteSteamID = conn.remoteSteamID;
                            snap.remoteAddr = conn.remoteAddr;
                            snap.hasRemoteAddr = conn.hasRemoteAddr;
                            snap.userData = conn.userData;
                            snap.oldState = k_ESteamNetworkingConnectionState_Connecting;
                            snap.newState = k_ESteamNetworkingConnectionState_ProblemDetectedLocally;
                            snap.endReason = k_ESteamNetConnectionEnd_Misc_Timeout;
                            strcpy_s(snap.debugMsg, "Handshake timeout");
                            timeoutsToNotify.push_back(snap);
                        } else if (std::chrono::duration_cast<std::chrono::milliseconds>(now - conn.lastHandshakeSendTime).count() > 150) {
                            conn.lastHandshakeSendTime = now;
                            conn.handshakeRetries++;

                            RfxsHandshake hs = {};
                            hs.magic = k_nRfxsMagic;
                            hs.type = 0x01;
                            hs.protocolVersion = 1;
                            hs.sessionId = conn.sessionId;
                            hs.clientNonce = conn.clientNonce;
                            hs.virtualPort = conn.virtualPort;
                            hs.clientSteamId = g_localSteamID;
                            hs.flags = 0;
                            rfxsToSend.push_back({ conn.remoteSteamID, hs });
                        }
                    }
                } else if (conn.state == k_ESteamNetworkingConnectionState_Connected) {
                    bool connTimedOut = false;
                    for (auto& rOut : conn.unackedOutbound) {
                        if (rOut.retries > 20) {
                            connTimedOut = true;
                            break;
                        }
                    }
                    if (connTimedOut) {
                        conn.state = k_ESteamNetworkingConnectionState_ProblemDetectedLocally;
                        conn.substate = ReFixConnSubstate::Closed;
                        ConnectionSnapshot snap = {};
                        snap.handle = conn.handle;
                        snap.remoteSteamID = conn.remoteSteamID;
                        snap.remoteAddr = conn.remoteAddr;
                        snap.hasRemoteAddr = conn.hasRemoteAddr;
                        snap.userData = conn.userData;
                        snap.oldState = k_ESteamNetworkingConnectionState_Connected;
                        snap.newState = k_ESteamNetworkingConnectionState_ProblemDetectedLocally;
                        snap.endReason = k_ESteamNetConnectionEnd_Misc_Timeout;
                        strcpy_s(snap.debugMsg, "Reliable retransmission timeout");
                        timeoutsToNotify.push_back(snap);
                    } else {
                        for (auto& rOut : conn.unackedOutbound) {
                            if (std::chrono::duration_cast<std::chrono::milliseconds>(now - rOut.lastSendTime).count() > 100) {
                                SocketsPayloadHeader head = {};
                                head.flags = k_nSteamNetworkingSend_Reliable;
                                head.messageNumber = 0;
                                head.sequence = rOut.sequence;
                                head.ack = conn.nextReliableSequenceExpected > 0 ? (conn.nextReliableSequenceExpected - 1) : 0;

                                std::vector<uint8_t> payload(sizeof(uint32_t) + sizeof(SocketsPayloadHeader) + rOut.data.size());
                                uint8_t* ptr = payload.data();
                                *(uint32_t*)ptr = conn.sessionId; ptr += sizeof(uint32_t);
                                memcpy(ptr, &head, sizeof(SocketsPayloadHeader)); ptr += sizeof(SocketsPayloadHeader);
                                memcpy(ptr, rOut.data.data(), rOut.data.size());

                                ReFix::PacketDirection dir = conn.isInitiator ? ReFix::PacketDirection::CLIENT_TO_HOST : ReFix::PacketDirection::HOST_TO_CLIENT;
                                toSend.push_back({ conn.remoteSteamID, 6, std::move(payload), dir });

                                rOut.lastSendTime = now;
                                rOut.retries++;
                            }
                        }
                    }
                }
            }
        }

        // Discovery broadcast OUTSIDE of any lock (No I/O under lock!)
        if (needDiscoveryBroadcast) {
            if (legacyActive) {
                BroadcastNetPacket(1, discoveryBroadcastPayload.c_str(), discoveryBroadcastPayload.size());
            } else if (g_transportMode.load() == TransportMode::Canonical) {
                refix::lan::ILanCore::Get().Discovery().BroadcastQuery();
            }
        }

        // Notify timeouts outside lock
        for (const auto& snap : timeoutsToNotify) {
            EnqueueSocketCallbackFromSnapshot(snap);
        }

        // Send Rfxs handshakes outside lock
        for (const auto& item : rfxsToSend) {
            SendRfxsPacket(item.remoteSteamID, &item.hs, sizeof(item.hs), true);
        }

        // Send all legacy retransmitted packets outside of g_socketsMutex lock with exact direction
        for (const auto& item : toSend) {
            SendLanPacket(item.remoteSteamID, item.msgType, item.payload.data(), item.payload.size(), item.dir);
        }
    }

    // LanCore only dispatches events and heartbeats from Tick(). Some engines (Source: Garry's Mod's second
    // instance, CS 1.6) call SteamAPI_RunCallbacks rarely or never, which left PeerDiscovered events queued
    // forever. TickLanCore() stamps the game's own ticks; the idle pump below ticks only when the game does not.
    static std::atomic<int64_t> g_lastLanTickMs{ 0 };
    static std::atomic<bool> g_lanPumpStarted{ false };
    static std::atomic<bool> g_lanPumpStop{ false };
    static int64_t NowMs() {
        return static_cast<int64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
    }
    static void TickLanCore() {
        g_lastLanTickMs.store(NowMs());
        refix::lan::ILanCore::Get().Tick();
    }
    static void StartLanPump() {
        if (g_lanPumpStarted.exchange(true)) return;
        g_lanPumpStop.store(false);
        std::thread([]() {
            WorkerScope ws;
            constexpr int64_t kGameIdleMs = 200;
            while (!g_lanPumpStop.load() && !g_shuttingDown.load(std::memory_order_acquire)) {
                Sleep(50);
                if (g_lanPumpStop.load() || g_shuttingDown.load(std::memory_order_acquire) ||
                    g_transportMode.load() != TransportMode::Canonical) continue;
                if (NowMs() - g_lastLanTickMs.load() < kGameIdleMs) continue;
                refix::lan::ILanCore::Get().Tick();
            }
        }).detach();
    }

    void RunCallbacks() {
        RecordCall();
        if (!g_bInitialized) return;

        TickLanCore();
        PollNetwork();
        PumpRfxsConnections();

        auto now = std::chrono::steady_clock::now();

        // 0a. Process pending async matchmaking searches and deferred invite lobby data requests
        DrainPendingSearches(false);
        DrainPendingLobbyDataRequests(false);

        // 0b. Process pending join timeouts (> 5000ms)
        {
            std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
            for (auto it = g_pendingJoins.begin(); it != g_pendingJoins.end(); ) {
                if (std::chrono::duration_cast<std::chrono::milliseconds>(now - it->second.requestTime).count() > 5000) {
                    auto callHandles = it->second.callHandles;
                    uint64_t sId = it->second.steamLobbyId;
                    it = g_pendingJoins.erase(it);

                    LobbyEnter_t resp = {};
                    resp.m_ulSteamIDLobby = sId;
                    resp.m_rgfChatPermissions = 0xFFFFFFFF;
                    resp.m_bLocked = false;
                    resp.m_EChatRoomEnterResponse = k_EChatRoomEnterResponseError;

                    PostCallback(LobbyEnter_t::k_iCallback, &resp, sizeof(resp));
                    for (uint64_t callHandle : callHandles) {
                        if (callHandle != 0) {
                            auto itCR = g_callResultMap.find(callHandle);
                            if (itCR != g_callResultMap.end()) {
                                itCR->second.failed = true;
                                itCR->second.completed = false;
                                itCR->second.triggerTime = now;
                                itCR->second.data.assign((const uint8_t*)&resp, (const uint8_t*)&resp + sizeof(resp));
                            }
                        }
                    }
                    ReFixLog("[UnrealSteam] JoinLobby timed out for lobby %llu", sId);
                } else {
                    ++it;
                }
            }
        }

        struct CallResultDispatch {
            CCallbackBase* pListener;
            std::vector<uint8_t> data;
            bool failed;
            uint64_t hAPICall;
        };
        std::vector<CallResultDispatch> crToDispatch;

        struct CallbackCompletedDispatch {
            CCallbackBase* pCallback;
            SteamAPICallCompleted_t cc;
        };
        std::vector<CallbackCompletedDispatch> ccToDispatch;

        struct CallbackDispatch {
            CCallbackBase* pCallback;
            std::vector<uint8_t> data;
        };
        std::vector<CallbackDispatch> cbToDispatch;
        std::vector<SteamNetConnectionStatusChangedCallback_t> statusFnToDispatch;

        {
            std::lock_guard<std::recursive_mutex> lock(g_emuMutex);

            // 1. Process CallResults
            for (auto& pair : g_callResultMap) {
                auto& cr = pair.second;
                if (!cr.completed && now >= cr.triggerTime) {
                    cr.completed = true;

                    auto itListener = g_callResultListeners.find(cr.hAPICall);
                    if (itListener != g_callResultListeners.end() && itListener->second) {
                        cr.listenerDispatched = true;
                        crToDispatch.push_back({ itListener->second, cr.data, cr.failed, cr.hAPICall });
                    }

                    // Trigger SteamAPICallCompleted_t (callback 703)
                    SteamAPICallCompleted_t cc = {};
                    cc.m_hAsyncCall = cr.hAPICall;
                    cc.m_iCallback = cr.iCallback;
                    cc.m_cubParam = (uint32_t)cr.data.size();

                    auto range = g_clientCallbacks.equal_range(SteamAPICallCompleted_t::k_iCallback);
                    for (auto it = range.first; it != range.second; ++it) {
                        if (it->second) ccToDispatch.push_back({ it->second, cc });
                    }

                    // Enqueue into g_manualCallbackQueue for manual dispatch callers (FIND-03, deduplicated)
                    bool alreadyInManualQueue = false;
                    for (const auto& q : g_manualCallbackQueue) {
                        if (q.iCallback == SteamAPICallCompleted_t::k_iCallback && q.data.size() >= sizeof(SteamAPICallCompleted_t)) {
                            const auto* existing = (const SteamAPICallCompleted_t*)q.data.data();
                            if (existing->m_hAsyncCall == cc.m_hAsyncCall) {
                                alreadyInManualQueue = true;
                                break;
                            }
                        }
                    }
                    if (!alreadyInManualQueue) {
                        QueuedCallbackItem manualItem;
                        manualItem.iCallback = SteamAPICallCompleted_t::k_iCallback;
                        manualItem.data.assign((const uint8_t*)&cc, (const uint8_t*)&cc + sizeof(cc));
                        manualItem.triggerTime = now;
                        manualItem.isGameServer = false;
                        PushManualCallback(manualItem, true);
                    }
                } else if (cr.completed && !cr.listenerDispatched) {
                    auto itListener = g_callResultListeners.find(cr.hAPICall);
                    if (itListener != g_callResultListeners.end() && itListener->second) {
                        cr.listenerDispatched = true;
                        crToDispatch.push_back({ itListener->second, cr.data, cr.failed, cr.hAPICall });
                    }
                }
            }

            // Prune old completed CallResults older than 30s to prevent unbounded memory growth (FIND-04)
            for (auto it = g_callResultMap.begin(); it != g_callResultMap.end(); ) {
                if (it->second.completed && now >= (it->second.triggerTime + std::chrono::seconds(30))) {
                    it = g_callResultMap.erase(it);
                } else {
                    ++it;
                }
            }

            // 2. Process generic Callbacks (strictly after CallResults to preserve lifecycle ordering)
            // A callback nobody listens to yet waits briefly: games register for it in the call result
            // handler of the request that produced it (Left 4 Dead registers LobbyEnter_t inside its
            // LobbyCreated_t handler), so dropping it in the same pass left lobby creation hanging.
            constexpr auto kUnheardCallbackGrace = std::chrono::milliseconds(1500);
            for (auto it = g_callbackQueue.begin(); it != g_callbackQueue.end(); ) {
                if (it->isGameServer && now >= it->triggerTime) {
                    auto range = g_serverCallbacks.equal_range(it->iCallback);
                    for (auto cbIt = range.first; cbIt != range.second; ++cbIt) {
                        if (cbIt->second) cbToDispatch.push_back({ cbIt->second, it->data });
                    }
                    if (!it->manualQueued) {
                        it->manualQueued = true;
                        PushManualCallbackTo(g_manualServerCallbackQueue, *it);
                    }
                    it = g_callbackQueue.erase(it);
                } else if (!it->isGameServer && now >= it->triggerTime) {
                    bool handledByStatusFn = false;
                    if (it->iCallback == SteamNetConnectionStatusChangedCallback_t::k_iCallback &&
                        !it->fnDispatched && it->data.size() >= sizeof(SteamNetConnectionStatusChangedCallback_t)) {
                        it->fnDispatched = true;
                        SteamNetConnectionStatusChangedCallback_t cbCopy = {};
                        memcpy(&cbCopy, it->data.data(), sizeof(cbCopy));
                        if (ResolveStatusCallbackFor(&cbCopy) != nullptr) {
                            statusFnToDispatch.push_back(cbCopy);
                            handledByStatusFn = true;
                        }
                    }

                    if (g_clientCallbacks.count(it->iCallback) == 0 && !handledByStatusFn &&
                        now < it->triggerTime + kUnheardCallbackGrace) {
                        if (!it->manualQueued) {
                            it->manualQueued = true;
                            PushManualCallback(*it);
                        }
                        ++it;
                        continue;
                    }

                    auto range = g_clientCallbacks.equal_range(it->iCallback);
                    for (auto cbIt = range.first; cbIt != range.second; ++cbIt) {
                        if (cbIt->second) cbToDispatch.push_back({ cbIt->second, it->data });
                    }
                    if (!it->manualQueued) PushManualCallback(*it);
                    it = g_callbackQueue.erase(it);
                } else {
                    ++it;
                }
            }
        }

        // Execute all dispatches with g_emuMutex RELEASED to eliminate lock inversion
        for (auto& item : crToDispatch) {
            ReFixLog("[UnrealSteam] Delivering call result hAPICall=%llu (%zu bytes, failed=%d) to %p",
                     item.hAPICall, item.data.size(), (int)item.failed, item.pListener);
            item.pListener->Run(item.data.data(), item.failed, item.hAPICall);
        }
        for (auto& item : ccToDispatch) {
            item.pCallback->Run(&item.cc);
        }
        for (auto& cb : statusFnToDispatch) {
            NotifyConnectionStatusChanged(&cb);
        }
        for (auto& item : cbToDispatch) {
            item.pCallback->Run(item.data.data());
        }

        // For listen servers (client + server in the same process), drain server callbacks
        // so server.dll receives GCMessageAvailable_t and establishes its GC session.
        if (!g_serverCallbacks.empty() || g_bGameServerInitialized) {
            GameServer_RunCallbacks();
        }
    }

    void GameServer_RunCallbacks() {
        if (!g_bInitialized) return;

        TickLanCore();
        PollNetwork();
        auto now = std::chrono::steady_clock::now();

        struct ServerCallbackDispatch {
            CCallbackBase* pCallback;
            std::vector<uint8_t> data;
        };
        std::vector<ServerCallbackDispatch> serverCbToDispatch;

        {
            std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
            for (auto it = g_callbackQueue.begin(); it != g_callbackQueue.end(); ) {
                if (it->isGameServer && now >= it->triggerTime) {
                    auto range = g_serverCallbacks.equal_range(it->iCallback);
                    for (auto cbIt = range.first; cbIt != range.second; ++cbIt) {
                        if (cbIt->second) serverCbToDispatch.push_back({ cbIt->second, it->data });
                    }
                    if (!it->manualQueued) {
                        it->manualQueued = true;
                        PushManualCallbackTo(g_manualServerCallbackQueue, *it);
                    }
                    it = g_callbackQueue.erase(it);
                } else {
                    ++it;
                }
            }
        }

        for (auto& item : serverCbToDispatch) {
            item.pCallback->Run(item.data.data());
        }
    }

    void ManualDispatch_Init() {
        ReFixLog("[UnrealSteamEmu] ManualDispatch_Init called");
        std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
        g_bManualDispatchUsed = true;
        g_manualCallbackQueue.clear();
        g_manualServerCallbackQueue.clear();
    }

    void ManualDispatch_RunFrame(int32_t hSteamPipe) {
        if (hSteamPipe == g_hGameServerPipe) {
            GameServer_RunCallbacks();
        } else {
            RunCallbacks();
        }
    }

    bool ManualDispatch_GetNextCallback(int32_t hSteamPipe, void* pCallbackMsg) {
        std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
        g_bManualDispatchUsed = true;
        if (!pCallbackMsg) return false;

        auto* q = (hSteamPipe == g_hGameServerPipe) ? &g_manualServerCallbackQueue : &g_manualCallbackQueue;
        if (q->empty()) return false;

        CallbackMsg_t* msg = (CallbackMsg_t*)pCallbackMsg;
        auto& item = q->front();
        msg->m_hSteamUser = (hSteamPipe == g_hGameServerPipe) ? g_hGameServerUser : g_hSteamUser;
        msg->m_iCallback = item.iCallback;
        msg->m_pubParam = item.data.data();
        msg->m_cubParam = (int)item.data.size();
        ReFixLog("[UnrealSteam] ManualDispatch_GetNextCallback (pipe=%d, isServer=%d): Delivering callback %d (size=%zu, queueRemaining=%zu)",
                 hSteamPipe, (hSteamPipe == g_hGameServerPipe) ? 1 : 0, item.iCallback, item.data.size(), q->size());
        return true;
    }

    void ManualDispatch_FreeLastCallback(int32_t hSteamPipe) {
        std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
        auto* q = (hSteamPipe == g_hGameServerPipe) ? &g_manualServerCallbackQueue : &g_manualCallbackQueue;
        if (!q->empty()) {
            q->erase(q->begin());
        }
    }

    bool ManualDispatch_GetAPICallResult(int32_t hSteamPipe, uint64_t hSteamAPICall, void *pCallback, int cubCallback, int iCallbackExpected, bool *pbFailed) {
        {
            std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
            g_bManualDispatchUsed = true;
        }
        bool res = GetAPICallResult(hSteamAPICall, pCallback, cubCallback, iCallbackExpected, pbFailed);
        ReFixLog("[UnrealSteam] ManualDispatch_GetAPICallResult: hCall=%llu, iExpected=%d -> res=%d, bFailed=%d",
                 hSteamAPICall, iCallbackExpected, res ? 1 : 0, (pbFailed && *pbFailed) ? 1 : 0);
        return res;
    }

    // =========================================================================
    // STEAM INTERFACE IMPLEMENTATIONS (ABI & VTABLE COMPATIBLE)
    // =========================================================================

    // FromSoftware's Dantelion engine (Dark Souls III, Sekiro, Elden Ring, Armored Core VI, ...) only plays online through
    // FromSoftware's login servers, which LAN cannot reach. While Steam reports a signed-in user these games show the
    // online user agreement and then fail the server login; signed out, they start in their own offline mode.
    static bool GameHasServerOnlyMultiplayer() {
        // Check Dantelion Seamless Co-op mods (Nightreign / Elden Ring) before gating Steam login.
        static const char* kSeamlessDlls[] = { "nrsc.dll", "nrsc64.dll", "ersc.dll", "ersc64.dll" };
        for (const char* dll : kSeamlessDlls) {
            if (GetModuleHandleA(dll) != nullptr) return false;
        }
        char exePathBuf[MAX_PATH] = { 0 };
        GetModuleFileNameA(nullptr, exePathBuf, MAX_PATH);
        std::string exeDirStr(exePathBuf);
        size_t sl = exeDirStr.find_last_of("\\/");
        if (sl != std::string::npos) exeDirStr.resize(sl + 1);
        else exeDirStr.clear();
        for (const char* dll : kSeamlessDlls) {
            if (GetFileAttributesA((exeDirStr + dll).c_str()) != INVALID_FILE_ATTRIBUTES ||
                GetFileAttributesA((exeDirStr + "SeamlessCoop\\" + dll).c_str()) != INVALID_FILE_ATTRIBUTES) {
                return false;
            }
        }

        static const bool s_serverOnly = [] {
            char exePath[MAX_PATH] = { 0 };
            GetModuleFileNameA(nullptr, exePath, MAX_PATH);
            FILE* f = nullptr;
            if (fopen_s(&f, exePath, "rb") != 0 || !f) return false;
            static const char kMarker[] = "Dantelion";
            constexpr size_t kMarkerLen = sizeof(kMarker) - 1;
            std::vector<char> chunk(4 * 1024 * 1024 + kMarkerLen);
            size_t carried = 0;
            bool found = false;
            for (size_t n; !found && (n = fread(chunk.data() + carried, 1, chunk.size() - carried, f)) > 0;) {
                const size_t len = carried + n;
                found = std::search(chunk.begin(), chunk.begin() + len, kMarker, kMarker + kMarkerLen) != chunk.begin() + len;
                carried = (std::min)(len, kMarkerLen - 1);
                memmove(chunk.data(), chunk.data() + len - carried, carried);
            }
            fclose(f);
            if (found) ReFixLog("[UnrealSteam] FromSoftware Dantelion engine detected: reporting Steam as signed out (game starts offline)");
            return found;
        }();
        return s_serverOnly;
    }

    // --- ISteamUser ---
    class CSteamUserEmu : public ISteamUser {
    public:
        virtual HSteamUser GetHSteamUser() override { return g_hSteamUser; }
        virtual bool BLoggedOn() override { return !GameHasServerOnlyMultiplayer(); }
        virtual CSteamID GetSteamID() override {
            static std::atomic<bool> s_logged{ false };
            if (!s_logged.exchange(true)) {
                ReFixLog("[UnrealSteam] ISteamUser::GetSteamID() returning SteamID64=%llu", g_localSteamID);
            }
            return CSteamID(g_localSteamID);
        }

        virtual int InitiateGameConnection(void *pAuthBlob, int cbMaxAuthBlob, CSteamID steamIDGameServer, uint32 unIPServer, uint16 usPortServer, bool bSecure) override {
            if (pAuthBlob && cbMaxAuthBlob >= 152) {
                uint32_t* p = (uint32_t*)pAuthBlob;
                p[0] = 1; // version
                *(uint64_t*)(p + 1) = g_localSteamID;
                p[3] = g_appID;
                p[4] = unIPServer;
                memset((uint8_t*)pAuthBlob + 20, 0xAA, 132);
                return 152;
            }
            return 0;
        }

        virtual void TerminateGameConnection(uint32 unIPServer, uint16 usPortServer) override {}
        virtual void TrackAppUsageEvent(CGameID gameID, int eAppUsageEvent, const char *pchExtraInfo = "") override {}

        virtual bool GetUserDataFolder(char *pchBuffer, int cubBuffer) override {
            if (!pchBuffer || cubBuffer <= 0) return false;
            // Active ReFix LAN profile: its Steam Cloud folder, as an 8.3 path so ANSI games can open it.
            const std::wstring cloud = ReFixOverlay::CloudFolder(g_appID);
            if (!cloud.empty()) {
                wchar_t shortPath[MAX_PATH] = { 0 };
                const DWORD n = GetShortPathNameW(cloud.c_str(), shortPath, MAX_PATH);
                char ansi[MAX_PATH] = { 0 };
                BOOL lossy = FALSE;
                if (n > 0 && n < MAX_PATH &&
                    WideCharToMultiByte(CP_ACP, 0, shortPath, -1, ansi, MAX_PATH, NULL, &lossy) > 0 && !lossy &&
                    (int)strlen(ansi) < cubBuffer) {
                    strcpy_s(pchBuffer, cubBuffer, ansi);
                    return true;
                }
            }
            strcpy_s(pchBuffer, cubBuffer, "saves");
            return true;
        }

        virtual void StartVoiceRecording() override {}
        virtual void StopVoiceRecording() override {}
        virtual EVoiceResult GetAvailableVoice(uint32 *pcbCompressed, uint32 *pcbUncompressed_Deprecated = 0, uint32 nUncompressedVoiceDesiredSampleRate_Deprecated = 0) override {
            if (pcbCompressed) *pcbCompressed = 0;
            return k_EVoiceResultNotRecording;
        }
        virtual EVoiceResult GetVoice(bool bWantCompressed, void *pDestBuffer, uint32 cbDestBufferSize, uint32 *nBytesWritten, bool bWantUncompressed_Deprecated = false, void *pUncompressedDestBuffer_Deprecated = 0, uint32 cbUncompressedDestBufferSize_Deprecated = 0, uint32 *nUncompressBytesWritten_Deprecated = 0, uint32 nUncompressedVoiceDesiredSampleRate_Deprecated = 0) override {
            if (nBytesWritten) *nBytesWritten = 0;
            return k_EVoiceResultNotRecording;
        }
        virtual EVoiceResult DecompressVoice(const void *pCompressed, uint32 cbCompressed, void *pDestBuffer, uint32 cbDestBufferSize, uint32 *nBytesWritten, uint32 nDesiredSampleRate) override {
            if (nBytesWritten) *nBytesWritten = 0;
            return k_EVoiceResultOK;
        }
        virtual uint32 GetVoiceOptimalSampleRate() override { return 48000; }

        std::mutex m_realTicketMu;
        std::unordered_map<HAuthTicket, uint32_t> m_realTicketHandles;

        // A backend that validates the ticket against Steam (Firebase, PlayFab official,
        // custom web auth) rejects the emulated ticket. In Mixed mode with a real Steam
        // session, ask SteamLink for a genuine ticket under the game's AppID first; the
        // emulated ticket stays the fallback for LAN-only play. EOS keeps the emulated
        // ticket unless official servers are on, matching the emulated EOS backend.
        bool WantGenuineTicket(const char* identity, bool webApi) {
#if REFIX_STEAM_LINK
            if (refix::overlay::settings::IsOfficialServersActive()) return true;
            if (!g_genuineAuthTicket) return false;
            if (identity && _stricmp(identity, "epiconlineservices") == 0) return false;
            const auto state = refix::steamlink::SteamState();
            // WebAPI tickets go to a validating backend, so they may wait for the link
            // to finish starting; session/encrypted tickets only ride an online link.
            return state == refix::steamlink::State::Online ||
                   (webApi && state == refix::steamlink::State::Starting);
#else
            (void)identity;
            (void)webApi;
            return false;
#endif
        }

        virtual HAuthTicket GetAuthSessionTicket(void *pTicket, int cbMaxTicket, uint32 *pcbTicket, const SteamNetworkingIdentity *pSteamNetworkingIdentity) override {
#if REFIX_STEAM_LINK
            if (refix::overlay::settings::IsOfficialServersActive()) {
                std::vector<uint8_t> realTicket;
                uint32_t hostHandle = 0;
                if (refix::steamlink::RequestRealAuthTicketForApp(g_appID, false, nullptr, realTicket, hostHandle) &&
                    pTicket && cbMaxTicket >= (int)realTicket.size()) {
                    memcpy(pTicket, realTicket.data(), realTicket.size());
                    if (pcbTicket) *pcbTicket = (uint32)realTicket.size();
                    HAuthTicket hTicket = ++g_nextAuthTicket;
                    {
                        std::lock_guard<std::mutex> lock(m_realTicketMu);
                        m_realTicketHandles[hTicket] = hostHandle;
                    }
                    SyncTicketToEnvironment((const uint8_t*)pTicket, realTicket.size(), hTicket);
                    GetAuthSessionTicketResponse_t resp = {};
                    resp.m_hAuthTicket = hTicket;
                    resp.m_eResult = k_EResultOK;
                    PostCallback(GetAuthSessionTicketResponse_t::k_iCallback, &resp, sizeof(resp), 0.0);
                    ReFixLog("[UnrealSteam] GetAuthSessionTicket: Forwarded genuine Steam ticket %u (len=%zu)",
                             hTicket, realTicket.size());
                    return hTicket;
                }
            }
#endif
            uint32_t ticketLen = 152;
            if (pTicket && cbMaxTicket >= (int)ticketLen) {
                uint64_t steam_id = g_localSteamID;
                uint64_t token = 0xA5A5A5A5A5A5A5A5ULL ^ steam_id;
                uint32_t date = (uint32_t)::time(NULL);
                uint32_t gc_len = 20;

                uint8_t* p = (uint8_t*)pTicket;
                memset(p, 0, ticketLen);
                memcpy(p + 0, &gc_len, 4);
                memcpy(p + 4, &token, 8);
                memcpy(p + 12, &steam_id, 8);
                memcpy(p + 20, &date, 4);
                uint32_t app = g_appID;
                memcpy(p + 24, &app, 4);
                uint32_t ip = 0x0100007F; // 127.0.0.1
                memcpy(p + 28, &ip, 4);
                memcpy(p + 32, &ip, 4);
                for (size_t i = 36; i < ticketLen; i++) {
                    p[i] = (uint8_t)((token >> ((i % 8) * 8)) ^ (steam_id >> ((i % 8) * 8)) ^ (uint8_t)i);
                }
                if (pcbTicket) *pcbTicket = ticketLen;

                HAuthTicket hTicket = ++g_nextAuthTicket;
                SyncTicketToEnvironment(p, ticketLen, hTicket);

                GetAuthSessionTicketResponse_t resp = {};
                resp.m_hAuthTicket = hTicket;
                resp.m_eResult = k_EResultOK;
                PostCallback(GetAuthSessionTicketResponse_t::k_iCallback, &resp, sizeof(resp), 0.0);

                ReFixLog("[UnrealSteam] GetAuthSessionTicket: Generated ticket %u for SteamID %llu (len=%u)",
                         hTicket, g_localSteamID, ticketLen);
                return hTicket;
            }
            if (pcbTicket) *pcbTicket = 0;
            return 0;
        }

        virtual EBeginAuthSessionResult BeginAuthSession(const void *pAuthTicket, int cbAuthTicket, CSteamID steamID) override {
            ValidateAuthTicketResponse_t resp = {};
            resp.m_SteamID = steamID;
            resp.m_eAuthSessionResponse = k_EAuthSessionResponseOK;
            resp.m_OwnerSteamID = steamID;
            PostCallback(ValidateAuthTicketResponse_t::k_iCallback, &resp, sizeof(resp), 0.0);

            uint64_t sid = steamID.ConvertToUint64();
            if (sid != 0 && sid != g_localSteamID) {
                ReFix_SetLastRemoteClientSteamID(sid);
            }

            ReFixLog("[UnrealSteam] BeginAuthSession: Accepted session for SteamID %llu", sid);
            if (refix::mods::GameFeatureRequested("csgo.gc")) {
                refix::gc::OnGameServerClientAuth(sid, 1);
            }
            return k_EBeginAuthSessionResultOK;
        }

        virtual void EndAuthSession(CSteamID steamID) override {}
        virtual void CancelAuthTicket(HAuthTicket hAuthTicket) override {
#if REFIX_STEAM_LINK
            uint32_t hostHandle = 0;
            {
                std::lock_guard<std::mutex> lock(m_realTicketMu);
                auto it = m_realTicketHandles.find(hAuthTicket);
                if (it != m_realTicketHandles.end()) {
                    hostHandle = it->second;
                    m_realTicketHandles.erase(it);
                }
            }
            if (hostHandle) refix::steamlink::CancelRealAuthTicket(hostHandle);
#else
            (void)hAuthTicket;
#endif
        }

        virtual EUserHasLicenseForAppResult UserHasLicenseForApp(CSteamID steamID, AppId_t appID) override {
            return k_EUserHasLicenseResultHasLicense;
        }
        virtual SteamAPICall_t GetDurationControl() override { return 0; }
        virtual bool BSetDurationControlOnlineState(EDurationControlOnlineState eNewState) override { return true; }

        virtual bool BIsBehindNAT() override { return false; }
        virtual void AdvertiseGame(CSteamID steamIDGameServer, uint32 unIPServer, uint16 usPortServer) override {}

        std::mutex m_realEncryptedMu;
        std::vector<uint8_t> m_realEncryptedTicket;

        virtual SteamAPICall_t RequestEncryptedAppTicket(void *pDataToInclude, int cbDataToInclude) override {
#if REFIX_STEAM_LINK
            if (WantGenuineTicket(nullptr, false)) {
                std::vector<uint8_t> reqData;
                if (pDataToInclude && cbDataToInclude > 0) {
                    const size_t n = (std::min)((size_t)cbDataToInclude, (size_t)4096);
                    reqData.assign((const uint8_t*)pDataToInclude, (const uint8_t*)pDataToInclude + n);
                }
                {
                    std::lock_guard<std::mutex> lock(m_realEncryptedMu);
                    m_realEncryptedTicket.clear();
                }
                uint64_t hCall = 0;
                {
                    std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
                    hCall = ++g_nextAPICall;
                    QueuedCallResultItem item;
                    item.hAPICall = hCall;
                    item.iCallback = EncryptedAppTicketResponse_t::k_iCallback;
                    item.completed = false;
                    item.failed = false;
                    item.triggerTime = std::chrono::steady_clock::now() + std::chrono::seconds(10);
                    g_callResultMap[hCall] = item;
                }
                std::thread([this, hCall, reqData = std::move(reqData)]() {
                    WorkerScope ws;
                    if (g_shuttingDown.load(std::memory_order_acquire)) return;
                    std::vector<uint8_t> ticket;
                    int32_t eResult = 2;
                    const bool ok = refix::steamlink::RequestRealEncryptedAppTicketForApp(
                        g_appID, reqData.empty() ? nullptr : reqData.data(), (int)reqData.size(), ticket, eResult);
                    if (g_shuttingDown.load(std::memory_order_acquire)) return;
                    if (ok && !ticket.empty()) {
                        std::lock_guard<std::mutex> lock(m_realEncryptedMu);
                        m_realEncryptedTicket = std::move(ticket);
                    }
                    EncryptedAppTicketResponse_t resp = {};
                    // Outside official servers a genuine failure falls back to the
                    // emulated ticket instead of failing the game's request.
                    const bool official = refix::overlay::settings::IsOfficialServersActive();
                    resp.m_eResult = (ok || !official) ? k_EResultOK
                                                       : (EResult)(eResult ? eResult : k_EResultFail);
                    std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
                    if (g_shuttingDown.load(std::memory_order_acquire)) return;
                    auto it = g_callResultMap.find(hCall);
                    if (it != g_callResultMap.end()) {
                        it->second.data.assign((const uint8_t*)&resp, (const uint8_t*)&resp + sizeof(resp));
                        it->second.failed = false;
                        it->second.triggerTime = std::chrono::steady_clock::now();
                    }
                }).detach();
                ReFixLog("[UnrealSteam] RequestEncryptedAppTicket (Official): Scheduled async hCall=%llu", hCall);
                return hCall;
            }
#endif
            {
                std::lock_guard<std::mutex> lock(m_realEncryptedMu);
                m_realEncryptedTicket.clear();  // emulated answer: never serve a stale genuine ticket
            }
            EncryptedAppTicketResponse_t resp = {};
            resp.m_eResult = k_EResultOK;
            return PostCallResult(EncryptedAppTicketResponse_t::k_iCallback, &resp, sizeof(resp));
        }

        virtual bool GetEncryptedAppTicket(void *pTicket, int cbMaxTicket, uint32 *pcbTicket) override {
#if REFIX_STEAM_LINK
            {
                std::lock_guard<std::mutex> lock(m_realEncryptedMu);
                if (!m_realEncryptedTicket.empty() ||
                    refix::overlay::settings::IsOfficialServersActive()) {
                if (m_realEncryptedTicket.empty()) {
                    if (pcbTicket) *pcbTicket = 0;
                    return false;
                }
                const uint32 need = (uint32)m_realEncryptedTicket.size();
                if (!pTicket || cbMaxTicket == 0) {
                    if (pcbTicket) *pcbTicket = need;
                    return false;
                }
                if (cbMaxTicket < (int)need) {
                    if (pcbTicket) *pcbTicket = need;
                    return false;
                }
                memcpy(pTicket, m_realEncryptedTicket.data(), need);
                if (pcbTicket) *pcbTicket = need;
                return true;
                }
            }
#endif
            const uint32 kTicketSize = 128;
            if (!pTicket || cbMaxTicket == 0) {
                if (pcbTicket) *pcbTicket = kTicketSize;
                return true;
            }
            if (cbMaxTicket < (int)kTicketSize) {
                if (pcbTicket) *pcbTicket = kTicketSize;
                return false;
            }
            memset(pTicket, 0xEE, kTicketSize);
            if (pcbTicket) *pcbTicket = kTicketSize;
            return true;
        }

        virtual int GetGameBadgeLevel(int nSeries, bool bFoil) override { return 1; }
        virtual int GetPlayerSteamLevel() override { return 10; }

        virtual SteamAPICall_t RequestStoreAuthURL(const char *pchRedirectURL) override {
            return 0;
        }

        virtual bool BIsPhoneVerified() override { return true; }
        virtual bool BIsTwoFactorEnabled() override { return true; }
        virtual bool BIsPhoneIdentifying() override { return false; }
        virtual bool BIsPhoneRequiringVerification() override { return false; }

        virtual SteamAPICall_t GetMarketEligibility() override { return 0; }

        virtual HAuthTicket GetAuthTicketForWebApi(const char *pchIdentity) override {
#if REFIX_STEAM_LINK
            if (WantGenuineTicket(pchIdentity, true)) {
                std::vector<uint8_t> realTicket;
                uint32_t hostHandle = 0;
                const bool gotGenuine = refix::steamlink::RequestRealAuthTicketForApp(
                    g_appID, true, pchIdentity, realTicket, hostHandle);
                if (gotGenuine && realTicket.size() > (size_t)GetTicketForWebApiResponse_t::k_nCubTicketMaxLength) {
                    refix::steamlink::CancelRealAuthTicket(hostHandle);
                } else if (gotGenuine) {
                    HAuthTicket hTicket = ++g_nextAuthTicket;
                    {
                        std::lock_guard<std::mutex> lock(m_realTicketMu);
                        m_realTicketHandles[hTicket] = hostHandle;
                    }
                    SyncTicketToEnvironment(realTicket.data(), realTicket.size(), hTicket);
                    GetTicketForWebApiResponse_t resp = {};
                    resp.m_hAuthTicket = hTicket;
                    resp.m_eResult = k_EResultOK;
                    resp.m_cubTicket = (int)realTicket.size();
                    memcpy(resp.m_rgubTicket, realTicket.data(), resp.m_cubTicket);
                    PostCallback(GetTicketForWebApiResponse_t::k_iCallback, &resp, sizeof(resp), 0.0);
                    ReFixLog("[UnrealSteam] GetAuthTicketForWebApi: Forwarded genuine Steam WebAPI ticket %u for '%s' (len=%zu)",
                             hTicket, pchIdentity ? pchIdentity : "null", realTicket.size());
                    return hTicket;
                }
                ReFixLog("[UnrealSteam] GetAuthTicketForWebApi: no genuine ticket for '%s' "
                         "(Steam offline, no license, or mask unavailable); emulated ticket will "
                         "be rejected by backends that validate against Steam",
                         pchIdentity ? pchIdentity : "null");
            }
#endif
            HAuthTicket hTicket = ++g_nextAuthTicket;
            ReFixLog("[UnrealSteam] GetAuthTicketForWebApi: Generating ticket %u for identity '%s'",
                     hTicket, pchIdentity ? pchIdentity : "null");

            uint64_t steam_id = g_localSteamID;
            uint64_t token = 0xA5A5A5A5A5A5A5A5ULL ^ steam_id;
            uint32_t date = (uint32_t)::time(NULL);
            uint32_t gc_len = 20;

            std::vector<uint8_t> ticketData(152, 0);
            memcpy(ticketData.data() + 0, &gc_len, 4);
            memcpy(ticketData.data() + 4, &token, 8);
            memcpy(ticketData.data() + 12, &steam_id, 8);
            memcpy(ticketData.data() + 20, &date, 4);
            uint32_t app = g_appID;
            memcpy(ticketData.data() + 24, &app, 4);
            uint32_t ip = 0x0100007F; // 127.0.0.1
            memcpy(ticketData.data() + 28, &ip, 4);
            memcpy(ticketData.data() + 32, &ip, 4);
            if (pchIdentity) {
                strncpy_s((char*)(ticketData.data() + 36), ticketData.size() - 36, pchIdentity, _TRUNCATE);
            }
            for (size_t i = 80; i < ticketData.size(); i++) {
                ticketData[i] = (uint8_t)((token >> ((i % 8) * 8)) ^ (steam_id >> ((i % 8) * 8)) ^ (uint8_t)i);
            }

            SyncTicketToEnvironment(ticketData.data(), ticketData.size(), hTicket);

            GetTicketForWebApiResponse_t resp = {};
            resp.m_hAuthTicket = hTicket;
            resp.m_eResult = k_EResultOK;
            resp.m_cubTicket = (int)ticketData.size();
            memcpy(resp.m_rgubTicket, ticketData.data(), resp.m_cubTicket);

            // Post to callback queue for next frame / manual dispatch
            PostCallback(GetTicketForWebApiResponse_t::k_iCallback, &resp, sizeof(resp), 0.0);

            return hTicket;
        }
    };
    static CSteamUserEmu g_steamUserInstance;

    // --- ISteamUser021 ABI Wrapper (Fixes Slot 14 Shift for Unreal Engine 4.25-4.27) ---
    class CSteamUser021Emu : public ISteamUser021 {
    public:
        virtual HSteamUser GetHSteamUser() override { return g_steamUserInstance.GetHSteamUser(); }
        virtual bool BLoggedOn() override { return g_steamUserInstance.BLoggedOn(); }
        virtual CSteamID GetSteamID() override { return g_steamUserInstance.GetSteamID(); }
        virtual int InitiateGameConnection(void *pAuthBlob, int cbMaxAuthBlob, CSteamID steamIDGameServer, uint32 unIPServer, uint16 usPortServer, bool bSecure) override {
            return g_steamUserInstance.InitiateGameConnection(pAuthBlob, cbMaxAuthBlob, steamIDGameServer, unIPServer, usPortServer, bSecure);
        }
        virtual void TerminateGameConnection(uint32 unIPServer, uint16 usPortServer) override {
            g_steamUserInstance.TerminateGameConnection(unIPServer, usPortServer);
        }
        virtual void TrackAppUsageEvent(CGameID gameID, int eAppUsageEvent, const char *pchExtraInfo = "") override {
            g_steamUserInstance.TrackAppUsageEvent(gameID, eAppUsageEvent, pchExtraInfo);
        }
        virtual bool GetUserDataFolder(char *pchBuffer, int cubBuffer) override {
            return g_steamUserInstance.GetUserDataFolder(pchBuffer, cubBuffer);
        }
        virtual void StartVoiceRecording() override { g_steamUserInstance.StartVoiceRecording(); }
        virtual void StopVoiceRecording() override { g_steamUserInstance.StopVoiceRecording(); }
        virtual EVoiceResult GetAvailableVoice(uint32 *pcbCompressed, uint32 *pcbUncompressed_Deprecated = 0, uint32 nUncompressedVoiceDesiredSampleRate_Deprecated = 0) override {
            return g_steamUserInstance.GetAvailableVoice(pcbCompressed, pcbUncompressed_Deprecated, nUncompressedVoiceDesiredSampleRate_Deprecated);
        }
        virtual EVoiceResult GetVoice(bool bWantCompressed, void *pDestBuffer, uint32 cbDestBufferSize, uint32 *nBytesWritten, bool bWantUncompressed_Deprecated = false, void *pUncompressedDestBuffer_Deprecated = 0, uint32 cbUncompressedDestBufferSize_Deprecated = 0, uint32 *nUncompressBytesWritten_Deprecated = 0, uint32 nUncompressedVoiceDesiredSampleRate_Deprecated = 0) override {
            return g_steamUserInstance.GetVoice(bWantCompressed, pDestBuffer, cbDestBufferSize, nBytesWritten, bWantUncompressed_Deprecated, pUncompressedDestBuffer_Deprecated, cbUncompressedDestBufferSize_Deprecated, nUncompressBytesWritten_Deprecated, nUncompressedVoiceDesiredSampleRate_Deprecated);
        }
        virtual EVoiceResult DecompressVoice(const void *pCompressed, uint32 cbCompressed, void *pDestBuffer, uint32 cbDestBufferSize, uint32 *nBytesWritten, uint32 nDesiredSampleRate) override {
            return g_steamUserInstance.DecompressVoice(pCompressed, cbCompressed, pDestBuffer, cbDestBufferSize, nBytesWritten, nDesiredSampleRate);
        }
        virtual uint32 GetVoiceOptimalSampleRate() override { return g_steamUserInstance.GetVoiceOptimalSampleRate(); }

        // Slot 13 in ISteamUser021 (3 parameters)
        virtual HAuthTicket GetAuthSessionTicket(void *pTicket, int cbMaxTicket, uint32 *pcbTicket) override {
            return g_steamUserInstance.GetAuthSessionTicket(pTicket, cbMaxTicket, pcbTicket, nullptr);
        }

        // Slot 14 in ISteamUser021: BeginAuthSession!
        virtual EBeginAuthSessionResult BeginAuthSession(const void *pAuthTicket, int cbAuthTicket, CSteamID steamID) override {
            ValidateAuthTicketResponse_t resp = {};
            resp.m_SteamID = steamID;
            resp.m_eAuthSessionResponse = k_EAuthSessionResponseOK;
            resp.m_OwnerSteamID = steamID;
            PostGameServerCallback(ValidateAuthTicketResponse_t::k_iCallback, &resp, sizeof(resp), 0.0);
            PostCallback(ValidateAuthTicketResponse_t::k_iCallback, &resp, sizeof(resp), 0.0);

            uint64_t sid = steamID.ConvertToUint64();
            if (sid != 0 && sid != g_localSteamID) {
                ReFix_SetLastRemoteClientSteamID(sid);
            }

            ReFixLog("[UnrealSteam] GameServer BeginAuthSession: Accepted session for SteamID %llu", sid);
            return k_EBeginAuthSessionResultOK;
        }

        // Slot 15 in ISteamUser021: EndAuthSession!
        virtual void EndAuthSession(CSteamID steamID) override {
            g_steamUserInstance.EndAuthSession(steamID);
        }

        // Slot 16 in ISteamUser021: CancelAuthTicket!
        virtual void CancelAuthTicket(HAuthTicket hAuthTicket) override {
            g_steamUserInstance.CancelAuthTicket(hAuthTicket);
        }

        virtual EUserHasLicenseForAppResult UserHasLicenseForApp(CSteamID steamID, AppId_t appID) override {
            return g_steamUserInstance.UserHasLicenseForApp(steamID, appID);
        }
        virtual bool BIsBehindNAT() override { return g_steamUserInstance.BIsBehindNAT(); }
        virtual void AdvertiseGame(CSteamID steamIDGameServer, uint32 unIPServer, uint16 usPortServer) override {
            g_steamUserInstance.AdvertiseGame(steamIDGameServer, unIPServer, usPortServer);
        }
        virtual SteamAPICall_t RequestEncryptedAppTicket(void *pDataToInclude, int cbDataToInclude) override {
            return g_steamUserInstance.RequestEncryptedAppTicket(pDataToInclude, cbDataToInclude);
        }
        virtual bool GetEncryptedAppTicket(void *pTicket, int cbMaxTicket, uint32 *pcbTicket) override {
            return g_steamUserInstance.GetEncryptedAppTicket(pTicket, cbMaxTicket, pcbTicket);
        }
        virtual int GetGameBadgeLevel(int nSeries, bool bFoil) override { return g_steamUserInstance.GetGameBadgeLevel(nSeries, bFoil); }
        virtual int GetPlayerSteamLevel() override { return g_steamUserInstance.GetPlayerSteamLevel(); }
        virtual SteamAPICall_t RequestStoreAuthURL(const char *pchRedirectURL) override { return g_steamUserInstance.RequestStoreAuthURL(pchRedirectURL); }
        virtual bool BIsPhoneVerified() override { return g_steamUserInstance.BIsPhoneVerified(); }
        virtual bool BIsTwoFactorEnabled() override { return g_steamUserInstance.BIsTwoFactorEnabled(); }
        virtual bool BIsPhoneIdentifying() override { return g_steamUserInstance.BIsPhoneIdentifying(); }
        virtual bool BIsPhoneRequiringVerification() override { return g_steamUserInstance.BIsPhoneRequiringVerification(); }
        virtual SteamAPICall_t GetMarketEligibility() override { return g_steamUserInstance.GetMarketEligibility(); }
        virtual SteamAPICall_t GetDurationControl() override { return g_steamUserInstance.GetDurationControl(); }
        virtual bool BSetDurationControlOnlineState(EDurationControlOnlineState eNewState) override { return g_steamUserInstance.BSetDurationControlOnlineState(eNewState); }
    };
    static CSteamUser021Emu g_steamUser021Instance;

    // --- ISteamFriends ---
    class CSteamFriendsEmu : public ISteamFriends017 {
    private:
        std::map<std::string, std::string> m_richPresence;
        std::map<uint64_t, std::map<std::string, std::string>> m_peerRichPresence;
        std::mutex m_richPresenceMu;
    public:
        virtual const char *GetPersonaName() override {
            return g_personaName.c_str();
        }

        // Shared by SetPersonaName and the overlay's profile editor.
        static void ApplyPersonaName(const char *pchPersonaName) {
            if (pchPersonaName && pchPersonaName[0] != '\0') {
                g_personaName = pchPersonaName;
                g_basePersonaName = pchPersonaName;
                SetEnvironmentVariableA("REFIX_STEAM_PERSONA_NAME", g_personaName.c_str());
                SetEnvironmentVariableA("REFIX_USER_NAME", g_personaName.c_str());
                SetEnvironmentVariableA("REFIX_USERNAME", g_personaName.c_str());
                SetEnvironmentVariableA("SteamPersonaName", g_personaName.c_str());
                if (g_transportMode.load() == TransportMode::Canonical) {
                    refix::lan::ILanCore::Get().Identity().SetDisplayName(g_personaName);
                    refix::lan::ILanCore::Get().Discovery().AnnouncePresence();
                }
            }
        }

        virtual SteamAPICall_t SetPersonaName(const char *pchPersonaName) override {
            ApplyPersonaName(pchPersonaName);
            SetPersonaNameResponse_t resp = {};
            resp.m_bSuccess = true;
            resp.m_bLocalSuccess = true;
            resp.m_result = k_EResultOK;
            return PostCallResult(SetPersonaNameResponse_t::k_iCallback, &resp, sizeof(resp));
        }

        virtual EPersonaState GetPersonaState() override {
            return k_EPersonaStateOnline;
        }

        // Every LAN peer is an immediate friend and nothing else: queries for blocked/ignored/requesting
        // users get no one (Lethal Company refused to join a host it found in GetFriendCount(Blocked)).
        // k_EFriendFlagAll is 0xFFFF, so "flags & All" is true for any flag: test the Immediate bit, which All also
        // carries. GetFriendCount(Blocked) counted every LAN peer, and Dumb Ways to Build refused them all (SD-104).
        static bool CountsLanPeers(int iFriendFlags) {
            return (iFriendFlags & k_EFriendFlagImmediate) != 0;
        }

        static std::vector<uint64_t> GetCurrentFriendList() {
            std::set<uint64_t> uniqueSids;
            if (g_transportMode.load() == TransportMode::Canonical) {
                auto peers = refix::lan::ILanCore::Get().Peers().GetAllPeers();
                for (const auto& p : peers) {
                    uint64_t sid = p.externalId.numericId;
                    if (sid != 0 && sid != g_localSteamID) {
                        uniqueSids.insert(sid);
                    }
                }
            }
            std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
            for (const auto& kv : g_peers) {
                if (kv.first != 0 && kv.first != g_localSteamID) {
                    uniqueSids.insert(kv.first);
                }
            }
            return std::vector<uint64_t>(uniqueSids.begin(), uniqueSids.end());
        }

        virtual int GetFriendCount(int iFriendFlags) override {
            if (!CountsLanPeers(iFriendFlags)) return 0;
            return (int)GetCurrentFriendList().size();
        }

        virtual CSteamID GetFriendByIndex(int iFriend, int iFriendFlags) override {
            if (!CountsLanPeers(iFriendFlags)) return CSteamID();
            auto list = GetCurrentFriendList();
            if (iFriend >= 0 && iFriend < (int)list.size()) {
                return CSteamID(list[iFriend]);
            }
            return CSteamID();
        }

        virtual EFriendRelationship GetFriendRelationship(CSteamID steamIDFriend) override {
            return k_EFriendRelationshipFriend;
        }

        virtual EPersonaState GetFriendPersonaState(CSteamID steamIDFriend) override {
            return k_EPersonaStateOnline;
        }

        virtual const char *GetFriendPersonaName(CSteamID steamIDFriend) override {
            uint64_t targetSid = steamIDFriend.ConvertToUint64();
            if (targetSid == g_localSteamID) {
                return g_personaName.c_str();
            }

            // 1. Check ILanCore Peers
            if (g_transportMode.load() == TransportMode::Canonical) {
                auto pidOpt = refix::lan::ILanCore::Get().Peers().FindBySteamId(targetSid);
                if (pidOpt.has_value()) {
                    auto pInfo = refix::lan::ILanCore::Get().Peers().FindByPeerId(*pidOpt);
                    if (pInfo.has_value() && !pInfo->displayName.empty()) {
                        thread_local char nameBuf[128];
                        strncpy_s(nameBuf, sizeof(nameBuf), pInfo->displayName.c_str(), _TRUNCATE);
                        return nameBuf;
                    }
                }

                // 2. Check active lobbies in ILanCore
                auto allLobbies = refix::lan::ILanCore::Get().Lobby().GetAllKnownLobbies();
                for (const auto& lob : allLobbies) {
                    uint64_t ownerSid = 0;
                    auto itO = lob.attributes.find("__steam_owner");
                    if (itO != lob.attributes.end() && !itO->second.asString.empty()) {
                        try { ownerSid = std::stoull(itO->second.asString); } catch (...) {}
                    }
                    if (ownerSid == 0) {
                        auto itO2 = lob.attributes.find("OWNINGID");
                        if (itO2 != lob.attributes.end() && !itO2->second.asString.empty()) {
                            try { ownerSid = std::stoull(itO2->second.asString); } catch (...) {}
                        }
                    }
                    if (ownerSid == targetSid) {
                        for (const auto& mem : lob.members) {
                            if ((mem.isOwner || mem.peerId == lob.ownerPeerId) && !mem.displayName.empty()) {
                                thread_local char nameBuf[128];
                                strncpy_s(nameBuf, sizeof(nameBuf), mem.displayName.c_str(), _TRUNCATE);
                                return nameBuf;
                            }
                        }
                    }
                    for (const auto& mem : lob.members) {
                        auto pInfo = refix::lan::ILanCore::Get().Peers().FindByPeerId(mem.peerId);
                        if (pInfo && pInfo->externalId.numericId == targetSid) {
                            if (!mem.displayName.empty()) {
                                thread_local char nameBuf[128];
                                strncpy_s(nameBuf, sizeof(nameBuf), mem.displayName.c_str(), _TRUNCATE);
                                return nameBuf;
                            }
                        }
                    }
                }
            }

            std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
            // 3. Check legacy peers
            auto it = g_peers.find(targetSid);
            if (it != g_peers.end() && !it->second.personaName.empty()) {
                thread_local char nameBuf[128];
                strncpy_s(nameBuf, sizeof(nameBuf), it->second.personaName.c_str(), _TRUNCATE);
                return nameBuf;
            }

            // 4. Check g_lobbies memberData
            for (const auto& kv : g_lobbies) {
                auto mIt = kv.second.memberData.find(targetSid);
                if (mIt != kv.second.memberData.end()) {
                    auto nIt = mIt->second.find("name");
                    if (nIt != mIt->second.end() && !nIt->second.empty()) {
                        thread_local char nameBuf[128];
                        strncpy_s(nameBuf, sizeof(nameBuf), nIt->second.c_str(), _TRUNCATE);
                        return nameBuf;
                    }
                }
            }

            return "Player";
        }

        virtual bool GetFriendGamePlayed(CSteamID steamIDFriend, FriendGameInfo_t *pFriendGameInfo) override {
            if (!pFriendGameInfo) return false;
            uint64_t friendSid = steamIDFriend.ConvertToUint64();
            uint32_t peerIp = 0;
            uint16_t peerPort = 27015;
            uint64_t friendLobbyId = 0;
            bool foundPeer = false;
            uint32_t overlayIpToReg = 0;
            uint16_t overlayPortToReg = 0;

            {
                std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
                auto it = g_peers.find(friendSid);
                if (it != g_peers.end()) {
                    peerIp = it->second.ip;
                    peerPort = it->second.port != 0 ? it->second.port : 27015;
                    foundPeer = true;
                } else if (g_transportMode.load() == TransportMode::Canonical) {
                    auto pid = refix::lan::ILanCore::Get().Peers().FindBySteamId(friendSid);
                    if (pid) {
                        auto pinfo = refix::lan::ILanCore::Get().Peers().FindByPeerId(*pid);
                        if (pinfo) {
                            peerIp = pinfo->endpoint.ipv4;
                            peerPort = pinfo->endpoint.port != 0 ? pinfo->endpoint.port : 27015;
                            foundPeer = true;
                        }
                    }
                }
            }

            // Fall back to overlay presence when LanCore peer discovery has not populated yet.
            for (const auto& rp : ::refix::overlay::net::Players()) {
                if (rp.steamId == friendSid) {
                    if (friendLobbyId == 0 && rp.lobbyId != 0) friendLobbyId = rp.lobbyId;
                    if (!foundPeer && (rp.ip != 0 || rp.lobbyId != 0)) {
                        peerIp = rp.ip;
                        peerPort = rp.port != 0 ? rp.port : 27015;
                        foundPeer = true;
                        overlayIpToReg = rp.ip;
                        overlayPortToReg = rp.port;
                    }
                    break;
                }
            }
            if (overlayIpToReg != 0) {
                SteamP2PHook::RegisterOverlayEndpoint(friendSid, overlayIpToReg, overlayPortToReg);
            }

            if (foundPeer) {
                pFriendGameInfo->m_gameID = CGameID(g_appID);
                pFriendGameInfo->m_unGameIP = peerIp;
                pFriendGameInfo->m_usGamePort = peerPort;
                pFriendGameInfo->m_usQueryPort = peerPort;

                if (friendLobbyId == 0 || IsEosShadowLobby(friendLobbyId)) {
                    uint64_t shadowFallback = friendLobbyId;
                    uint64_t nativeLobby = 0;
                    auto allLobbies = refix::lan::ILanCore::Get().Lobby().GetAllKnownLobbies();
                    for (const auto& l : allLobbies) {
                        auto pInfo = refix::lan::ILanCore::Get().Peers().FindByPeerId(l.ownerPeerId);
                        bool isMember = (pInfo && pInfo->externalId.numericId == friendSid);
                        if (!isMember) {
                            for (const auto& m : l.members) {
                                auto mInfo = refix::lan::ILanCore::Get().Peers().FindByPeerId(m.peerId);
                                if (mInfo && mInfo->externalId.numericId == friendSid) {
                                    isMember = true;
                                    break;
                                }
                            }
                        }
                        if (isMember) {
                            uint64_t sId = EnsureSteamLobbyID(l.lobbyId);
                            if (sId == 0) sId = refix::steam::ComputeLobbySteamID(l.lobbyId);
                            const bool isShadow =
                                l.attributes.find("refix_eos_parts") != l.attributes.end() ||
                                l.attributes.find("refix_eos_id") != l.attributes.end() ||
                                l.attributes.find("refix_eos_0") != l.attributes.end();
                            if (!isShadow) {
                                nativeLobby = sId;
                                break;
                            }
                            if (shadowFallback == 0) shadowFallback = sId;
                        }
                    }
                    friendLobbyId = (nativeLobby != 0) ? nativeLobby : shadowFallback;
                }
                if (friendLobbyId == 0 && friendSid == g_localSteamID) {
                    friendLobbyId = GetPreferredActiveLobbyID();
                }

                pFriendGameInfo->m_steamIDLobby = CSteamID(friendLobbyId);
                return true;
            }
            return false;
        }

        virtual const char *GetFriendPersonaNameHistory(CSteamID steamIDFriend, int iPersonaName) override { return ""; }
        virtual int GetFriendSteamLevel(CSteamID steamIDFriend) override { return 40; }
        virtual const char *GetPlayerNickname(CSteamID steamIDPlayer) override { return nullptr; }

        virtual int GetFriendsGroupCount() override { return 0; }
        virtual FriendsGroupID_t GetFriendsGroupIDByIndex(int iFG) override { return 0; }
        virtual const char *GetFriendsGroupName(FriendsGroupID_t friendsGroupID) override { return ""; }
        virtual int GetFriendsGroupMembersCount(FriendsGroupID_t friendsGroupID) override { return 0; }
        virtual void GetFriendsGroupMembersList(FriendsGroupID_t friendsGroupID, CSteamID *pOutSteamIDMembers, int nMembersCount) override {}

        virtual bool HasFriend(CSteamID steamIDFriend, int iFriendFlags) override { return CountsLanPeers(iFriendFlags); }
        virtual int GetClanCount() override { return 0; }
        virtual CSteamID GetClanByIndex(int iClan) override { return CSteamID(); }
        virtual const char *GetClanName(CSteamID steamIDClan) override { return ""; }
        virtual const char *GetClanTag(CSteamID steamIDClan) override { return ""; }
        virtual bool GetClanActivityCounts(CSteamID steamIDClan, int *pnOnline, int *pnInGame, int *pnChatting) override { return false; }
        virtual SteamAPICall_t DownloadClanActivityCounts(CSteamID *psteamIDClans, int cClansToRequest) override { return 0; }

        virtual int GetFriendCountFromSource(CSteamID steamIDSource) override { return 0; }
        virtual CSteamID GetFriendFromSourceByIndex(CSteamID steamIDSource, int iFriend) override { return CSteamID(); }
        virtual bool IsUserInSource(CSteamID steamIDUser, CSteamID steamIDSource) override { return false; }

        virtual void SetInGameVoiceSpeaking(CSteamID steamIDUser, bool bSpeaking) override {}
        virtual void ActivateGameOverlay(const char *pchDialog) override {
            ReFixOverlay::ActivateOverlay(pchDialog);  // game-specific dialogs go to that game's mod panels
        }
        virtual void ActivateGameOverlayToUser(const char *pchDialog, CSteamID steamID) override {
            ReFixOverlay::ActivateOverlayToUser(pchDialog, steamID.ConvertToUint64());
        }
        virtual void ActivateGameOverlayToWebPage(const char *pchURL, EActivateGameOverlayToWebPageMode eMode = k_EActivateGameOverlayToWebPageMode_Default) override {
            ReFixLog("[UnrealSteam] ActivateGameOverlayToWebPage('%s')", pchURL ? pchURL : "");
            // The CS:GO play menu's "Host match" button passes its settings as refix://host/<url-encoded JSON>
            // (GC host config). refix://server and refix://mode are the CS:GO overlay module's (overlay/csgo/).
            static const char kHostPrefix[] = "refix://host/";
            if (pchURL && strncmp(pchURL, kHostPrefix, sizeof(kHostPrefix) - 1) == 0) {
                std::string json;
                for (const char* p = pchURL + sizeof(kHostPrefix) - 1; *p; ++p) {
                    if (*p == '%' && isxdigit((unsigned char)p[1]) && isxdigit((unsigned char)p[2])) {
                        char hex[3] = { p[1], p[2], 0 };
                        json += (char)strtol(hex, nullptr, 16);
                        p += 2;
                    } else {
                        json += *p;
                    }
                }
                ReFixGC::SetHostConfigJson(json);
                ReFixGC::RequestHostOnNextStart();
                return;
            }
            ReFixOverlay::ActivateWebPage(pchURL);
        }
        virtual void ActivateGameOverlayToStore(AppId_t nAppID, EOverlayToStoreFlag eFlag) override {
            ReFixLog("[UnrealSteam] ActivateGameOverlayToStore: nAppID=%u", (uint32_t)nAppID);
            ReFixOverlay::PromptPurchase((uint32_t)nAppID, 0, "", "", false);
        }
        virtual void SetPlayedWith(CSteamID steamIDUserPlayedWith) override {}
        virtual void ActivateGameOverlayInviteDialog(CSteamID steamIDLobby) override {
            ReFixOverlay::ActivateInviteDialog(steamIDLobby.ConvertToUint64(), nullptr);
        }

        virtual int GetSmallFriendAvatar(CSteamID steamIDFriend) override {
            return ReFixOverlay::GetAvatarHandle(steamIDFriend.ConvertToUint64(), 32);
        }
        virtual int GetMediumFriendAvatar(CSteamID steamIDFriend) override {
            return ReFixOverlay::GetAvatarHandle(steamIDFriend.ConvertToUint64(), 64);
        }
        virtual int GetLargeFriendAvatar(CSteamID steamIDFriend) override {
            return ReFixOverlay::GetAvatarHandle(steamIDFriend.ConvertToUint64(), 184);
        }

        virtual bool RequestUserInformation(CSteamID steamIDUser, bool bRequireNameOnly) override { return false; }
        virtual SteamAPICall_t RequestClanOfficerList(CSteamID steamIDClan) override { return 0; }
        virtual CSteamID GetClanOwner(CSteamID steamIDClan) override { return CSteamID(); }
        virtual int GetClanOfficerCount(CSteamID steamIDClan) override { return 0; }
        virtual CSteamID GetClanOfficerByIndex(CSteamID steamIDClan, int iOfficer) override { return CSteamID(); }

        virtual uint32 GetUserRestrictions() override { return 0; }

        static constexpr uint8_t kRichPresenceChannel = 247;
        static constexpr uint32_t kRichPresenceMagic = 0x50535052; // "RPSP"
        enum class RichPresenceOp : uint8_t {
            SetKey = 1,
            ClearAll = 2,
            FullSync = 3,
            RequestSync = 4
        };

        void BroadcastPresenceSetKey(const std::string& key, const std::string& val) {
            if (g_transportMode.load() != TransportMode::Canonical) return;
            auto& core = refix::lan::ILanCore::Get();
            uint16_t kLen = (uint16_t)key.size();
            uint16_t vLen = (uint16_t)val.size();
            std::vector<uint8_t> wire(4 + 1 + 2 + kLen + 2 + vLen);
            uint8_t* p = wire.data();
            memcpy(p, &kRichPresenceMagic, 4); p += 4;
            *p++ = (uint8_t)RichPresenceOp::SetKey;
            memcpy(p, &kLen, 2); p += 2;
            if (kLen) { memcpy(p, key.data(), kLen); p += kLen; }
            memcpy(p, &vLen, 2); p += 2;
            if (vLen) { memcpy(p, val.data(), vLen); p += vLen; }

            const auto self = core.Identity().GetLocalPeerId();
            for (const auto& peer : core.Peers().GetAllPeers()) {
                if (peer.peerId == self) continue;
                if (peer.endpoint.IsValid()) {
                    core.Transport().SendReliable(peer.peerId, peer.endpoint, kRichPresenceChannel, wire.data(), wire.size());
                }
            }
        }

        void BroadcastPresenceClear() {
            if (g_transportMode.load() != TransportMode::Canonical) return;
            auto& core = refix::lan::ILanCore::Get();
            std::vector<uint8_t> wire(5);
            memcpy(wire.data(), &kRichPresenceMagic, 4);
            wire[4] = (uint8_t)RichPresenceOp::ClearAll;

            const auto self = core.Identity().GetLocalPeerId();
            for (const auto& peer : core.Peers().GetAllPeers()) {
                if (peer.peerId == self) continue;
                if (peer.endpoint.IsValid()) {
                    core.Transport().SendReliable(peer.peerId, peer.endpoint, kRichPresenceChannel, wire.data(), wire.size());
                }
            }
        }

        void SendPresenceFullSync(const refix::lan::PeerId& targetPeerId, const refix::lan::LanEndpoint& targetEndpoint) {
            if (g_transportMode.load() != TransportMode::Canonical || !targetEndpoint.IsValid()) return;
            auto& core = refix::lan::ILanCore::Get();
            std::lock_guard<std::mutex> lock(m_richPresenceMu);
            std::vector<uint8_t> wire;
            wire.resize(4 + 1 + 2);
            memcpy(wire.data(), &kRichPresenceMagic, 4);
            wire[4] = (uint8_t)RichPresenceOp::FullSync;
            uint16_t count = (uint16_t)m_richPresence.size();
            memcpy(wire.data() + 5, &count, 2);

            for (const auto& kv : m_richPresence) {
                uint16_t kLen = (uint16_t)kv.first.size();
                uint16_t vLen = (uint16_t)kv.second.size();
                size_t offset = wire.size();
                wire.resize(offset + 2 + kLen + 2 + vLen);
                uint8_t* p = wire.data() + offset;
                memcpy(p, &kLen, 2); p += 2;
                if (kLen) { memcpy(p, kv.first.data(), kLen); p += kLen; }
                memcpy(p, &vLen, 2); p += 2;
                if (vLen) { memcpy(p, kv.second.data(), vLen); p += vLen; }
            }
            core.Transport().SendReliable(targetPeerId, targetEndpoint, kRichPresenceChannel, wire.data(), wire.size());
        }

        void SendPresenceRequestSync(const refix::lan::PeerId& targetPeerId, const refix::lan::LanEndpoint& targetEndpoint) {
            if (g_transportMode.load() != TransportMode::Canonical || !targetEndpoint.IsValid()) return;
            auto& core = refix::lan::ILanCore::Get();
            std::vector<uint8_t> wire(5);
            memcpy(wire.data(), &kRichPresenceMagic, 4);
            wire[4] = (uint8_t)RichPresenceOp::RequestSync;
            core.Transport().SendReliable(targetPeerId, targetEndpoint, kRichPresenceChannel, wire.data(), wire.size());
        }

        void SendPresenceRequestSyncBySteamId(uint64_t targetSteamId) {
            if (g_transportMode.load() != TransportMode::Canonical) return;
            auto& core = refix::lan::ILanCore::Get();
            auto pidOpt = core.Peers().FindBySteamId(targetSteamId);
            if (!pidOpt) return;
            auto pInfo = core.Peers().FindByPeerId(*pidOpt);
            if (!pInfo || !pInfo->endpoint.IsValid()) return;
            SendPresenceRequestSync(*pidOpt, pInfo->endpoint);
        }

        void HandleReceiveRichPresence(uint64_t senderSteamId, const uint8_t* data, size_t len) {
            if (!data || len < 5 || senderSteamId == 0 || senderSteamId == g_localSteamID) return;
            uint32_t magic = 0;
            memcpy(&magic, data, 4);
            if (magic != kRichPresenceMagic) return;
            uint8_t op = data[4];
            const uint8_t* p = data + 5;
            size_t remaining = len - 5;

            if (op == (uint8_t)RichPresenceOp::SetKey) {
                if (remaining < 4) return;
                uint16_t kLen = 0;
                memcpy(&kLen, p, 2); p += 2; remaining -= 2;
                if (remaining < kLen) return;
                std::string key((const char*)p, kLen); p += kLen; remaining -= kLen;
                if (remaining < 2) return;
                uint16_t vLen = 0;
                memcpy(&vLen, p, 2); p += 2; remaining -= 2;
                if (remaining < vLen) return;
                std::string val((const char*)p, vLen);

                {
                    std::lock_guard<std::mutex> lock(m_richPresenceMu);
                    if (!val.empty()) {
                        m_peerRichPresence[senderSteamId][key] = val;
                    } else {
                        m_peerRichPresence[senderSteamId].erase(key);
                    }
                }
                ReFixLog("[UnrealSteam] Peer %llu RichPresence: '%s' = '%s'", senderSteamId, key.c_str(), val.c_str());

                FriendRichPresenceUpdate_t update = {};
                update.m_steamIDFriend = CSteamID(senderSteamId);
                update.m_nAppID = g_appID;
                PostCallback(FriendRichPresenceUpdate_t::k_iCallback, &update, sizeof(update));
            } else if (op == (uint8_t)RichPresenceOp::ClearAll) {
                {
                    std::lock_guard<std::mutex> lock(m_richPresenceMu);
                    m_peerRichPresence[senderSteamId].clear();
                }
                ReFixLog("[UnrealSteam] Peer %llu RichPresence: CLEARED", senderSteamId);

                FriendRichPresenceUpdate_t update = {};
                update.m_steamIDFriend = CSteamID(senderSteamId);
                update.m_nAppID = g_appID;
                PostCallback(FriendRichPresenceUpdate_t::k_iCallback, &update, sizeof(update));
            } else if (op == (uint8_t)RichPresenceOp::FullSync) {
                if (remaining < 2) return;
                uint16_t count = 0;
                memcpy(&count, p, 2); p += 2; remaining -= 2;
                std::map<std::string, std::string> peerMap;
                for (uint16_t i = 0; i < count; i++) {
                    if (remaining < 2) break;
                    uint16_t kLen = 0;
                    memcpy(&kLen, p, 2); p += 2; remaining -= 2;
                    if (remaining < kLen) break;
                    std::string key((const char*)p, kLen); p += kLen; remaining -= kLen;
                    if (remaining < 2) break;
                    uint16_t vLen = 0;
                    memcpy(&vLen, p, 2); p += 2; remaining -= 2;
                    if (remaining < vLen) break;
                    std::string val((const char*)p, vLen); p += vLen; remaining -= vLen;
                    peerMap[key] = val;
                }
                {
                    std::lock_guard<std::mutex> lock(m_richPresenceMu);
                    m_peerRichPresence[senderSteamId] = std::move(peerMap);
                }
                ReFixLog("[UnrealSteam] Peer %llu RichPresence FullSync (%u entries)", senderSteamId, count);

                FriendRichPresenceUpdate_t update = {};
                update.m_steamIDFriend = CSteamID(senderSteamId);
                update.m_nAppID = g_appID;
                PostCallback(FriendRichPresenceUpdate_t::k_iCallback, &update, sizeof(update));
            } else if (op == (uint8_t)RichPresenceOp::RequestSync) {
                auto& core = refix::lan::ILanCore::Get();
                auto pidOpt = core.Peers().FindBySteamId(senderSteamId);
                if (pidOpt) {
                    auto pInfo = core.Peers().FindByPeerId(*pidOpt);
                    if (pInfo && pInfo->endpoint.IsValid()) {
                        SendPresenceFullSync(*pidOpt, pInfo->endpoint);
                    }
                }
            }
        }

        virtual bool SetRichPresence(const char *pchKey, const char *pchValue) override {
            if (!pchKey || pchKey[0] == '\0') return false;
            std::string key = pchKey;
            std::string val = (pchValue ? pchValue : "");
            {
                std::lock_guard<std::mutex> lock(m_richPresenceMu);
                if (!val.empty()) {
                    m_richPresence[key] = val;
                } else {
                    m_richPresence.erase(key);
                }
            }
            ReFixLog("[UnrealSteam] SetRichPresence: '%s' = '%s'", key.c_str(), val.c_str());

            BroadcastPresenceSetKey(key, val);

            FriendRichPresenceUpdate_t update = {};
            update.m_steamIDFriend = CSteamID(g_localSteamID);
            update.m_nAppID = g_appID;
            PostCallback(FriendRichPresenceUpdate_t::k_iCallback, &update, sizeof(update));
            return true;
        }

        virtual void ClearRichPresence() override {
            std::map<std::string, std::string> kept; // ReFix's own "refix:" keys survive the game clearing its presence
            {
                std::lock_guard<std::mutex> lock(m_richPresenceMu);
                for (const auto& kv : m_richPresence)
                    if (kv.first.rfind("refix:", 0) == 0) kept.insert(kv);
                m_richPresence = kept;
            }
            ReFixLog("[UnrealSteam] ClearRichPresence called");

            BroadcastPresenceClear();
            for (const auto& kv : kept) BroadcastPresenceSetKey(kv.first, kv.second);

            FriendRichPresenceUpdate_t update = {};
            update.m_steamIDFriend = CSteamID(g_localSteamID);
            update.m_nAppID = g_appID;
            PostCallback(FriendRichPresenceUpdate_t::k_iCallback, &update, sizeof(update));
        }

        // Peers whose rich presence has pchKey set, with its value.
        std::vector<std::pair<uint64_t, std::string>> PeersWithPresence(const char *pchKey) {
            std::vector<std::pair<uint64_t, std::string>> out;
            std::lock_guard<std::mutex> lock(m_richPresenceMu);
            for (const auto& peer : m_peerRichPresence) {
                auto it = peer.second.find(pchKey);
                if (it != peer.second.end() && !it->second.empty()) out.emplace_back(peer.first, it->second);
            }
            return out;
        }

        // Copy of a local rich presence value, safe from other threads (the overlay).
        std::string LocalRichPresence(const char *pchKey) {
            std::lock_guard<std::mutex> lock(m_richPresenceMu);
            auto it = m_richPresence.find(pchKey ? pchKey : "");
            return it != m_richPresence.end() ? it->second : std::string();
        }

        virtual const char *GetFriendRichPresence(CSteamID steamIDFriend, const char *pchKey) override {
            if (!pchKey) return "";
            uint64_t sid = steamIDFriend.ConvertToUint64();
            std::lock_guard<std::mutex> lock(m_richPresenceMu);
            if (sid == g_localSteamID) {
                auto it = m_richPresence.find(pchKey);
                if (it != m_richPresence.end()) {
                    thread_local static std::string s_val;
                    s_val = it->second;
                    return s_val.c_str();
                }
            } else {
                auto pIt = m_peerRichPresence.find(sid);
                if (pIt != m_peerRichPresence.end()) {
                    auto kIt = pIt->second.find(pchKey);
                    if (kIt != pIt->second.end()) {
                        thread_local static std::string s_val;
                        s_val = kIt->second;
                        return s_val.c_str();
                    }
                }
            }
            return "";
        }

        virtual int GetFriendRichPresenceKeyCount(CSteamID steamIDFriend) override {
            uint64_t sid = steamIDFriend.ConvertToUint64();
            std::lock_guard<std::mutex> lock(m_richPresenceMu);
            if (sid == g_localSteamID) {
                return (int)m_richPresence.size();
            } else {
                auto pIt = m_peerRichPresence.find(sid);
                if (pIt != m_peerRichPresence.end()) return (int)pIt->second.size();
            }
            return 0;
        }

        virtual const char *GetFriendRichPresenceKeyByIndex(CSteamID steamIDFriend, int iKey) override {
            uint64_t sid = steamIDFriend.ConvertToUint64();
            std::lock_guard<std::mutex> lock(m_richPresenceMu);
            if (sid == g_localSteamID) {
                if (iKey >= 0 && iKey < (int)m_richPresence.size()) {
                    auto it = m_richPresence.begin();
                    std::advance(it, iKey);
                    thread_local static std::string s_key;
                    s_key = it->first;
                    return s_key.c_str();
                }
            } else {
                auto pIt = m_peerRichPresence.find(sid);
                if (pIt != m_peerRichPresence.end() && iKey >= 0 && iKey < (int)pIt->second.size()) {
                    auto it = pIt->second.begin();
                    std::advance(it, iKey);
                    thread_local static std::string s_key;
                    s_key = it->first;
                    return s_key.c_str();
                }
            }
            return "";
        }

        virtual void RequestFriendRichPresence(CSteamID steamIDFriend) override {
            uint64_t sid = steamIDFriend.ConvertToUint64();
            if (sid == 0 || sid == g_localSteamID) return;
            SendPresenceRequestSyncBySteamId(sid);
        }

        std::vector<std::pair<uint64_t, std::string>> GetAllFriendsWithRichPresence(const char* pchKey) {
            std::vector<std::pair<uint64_t, std::string>> results;
            if (!pchKey || pchKey[0] == '\0') return results;
            std::lock_guard<std::mutex> lock(m_richPresenceMu);
            for (const auto& peerPair : m_peerRichPresence) {
                if (peerPair.first == g_localSteamID) continue;
                auto it = peerPair.second.find(pchKey);
                if (it != peerPair.second.end() && !it->second.empty()) {
                    results.emplace_back(peerPair.first, it->second);
                }
            }
            return results;
        }

        virtual bool InviteUserToGame(CSteamID steamIDFriend, const char *pchConnectString) override {
            ReFixLog("[UnrealSteam] InviteUserToGame: steamID=%llu, connect='%s'", steamIDFriend.ConvertToUint64(), pchConnectString ? pchConnectString : "");
            ReFixOverlay::InviteUser(steamIDFriend.ConvertToUint64(), 0, pchConnectString);
            return true;
        }

        virtual int GetCoplayFriendCount() override { return 0; }
        virtual CSteamID GetCoplayFriend(int iCoplayFriend) override { return CSteamID(); }
        virtual AppId_t GetFriendCoplayGame(CSteamID steamIDFriend) override { return 0; }
        virtual int GetFriendCoplayTime(CSteamID steamIDFriend) override { return 0; }

        virtual SteamAPICall_t JoinClanChatRoom(CSteamID steamIDClan) override { return 0; }
        virtual bool LeaveClanChatRoom(CSteamID steamIDClan) override { return false; }
        virtual int GetClanChatMemberCount(CSteamID steamIDClan) override { return 0; }
        virtual CSteamID GetChatMemberByIndex(CSteamID steamIDClan, int iUser) override { return CSteamID(); }
        virtual bool SendClanChatMessage(CSteamID steamIDClanChat, const char *pchText) override { return false; }
        virtual int GetClanChatMessage(CSteamID steamIDClanChat, int iMessage, void *prgchText, int cchTextMax, EChatEntryType *peChatEntryType, CSteamID *psteamidChatter) override { return 0; }
        virtual bool IsClanChatAdmin(CSteamID steamIDClanChat, CSteamID steamIDUser) override { return false; }

        virtual bool IsClanChatWindowOpenInSteam(CSteamID steamIDClanChat) override { return false; }
        virtual bool OpenClanChatWindowInSteam(CSteamID steamIDClanChat) override { return false; }
        virtual bool CloseClanChatWindowInSteam(CSteamID steamIDClanChat) override { return false; }

        virtual bool SetListenForFriendsMessages(bool bIntercept) override { return true; }
        virtual bool ReplyToFriendMessage(CSteamID steamIDFriend, const char *pchMsgToSend) override { return false; }
        virtual int GetFriendMessage(CSteamID steamIDFriend, int iMessageID, void *pvData, int cubData, EChatEntryType *peChatEntryType) override { return 0; }

        virtual SteamAPICall_t GetFollowerCount(CSteamID steamID) override { return 0; }
        virtual SteamAPICall_t IsFollowing(CSteamID steamID) override { return 0; }
        virtual SteamAPICall_t EnumerateFollowingList(uint32 unStartIndex) override { return 0; }

        virtual bool IsClanPublic(CSteamID steamIDClan) override { return false; }
        virtual bool IsClanOfficialGameGroup(CSteamID steamIDClan) override { return false; }
        virtual int GetNumChatsWithUnreadPriorityMessages() override { return 0; }
        virtual void ActivateGameOverlayRemotePlayTogetherInviteDialog(CSteamID steamIDLobby) override {
            ReFixOverlay::ActivateInviteDialog(steamIDLobby.ConvertToUint64(), nullptr);
        }
        virtual bool RegisterProtocolInOverlayBrowser(const char *pchProtocol) override { return false; }
        virtual void ActivateGameOverlayInviteDialogConnectString(const char *pchConnectString) override {
            ReFixOverlay::ActivateInviteDialog(0, pchConnectString);
        }
        virtual SteamAPICall_t RequestEquippedProfileItems(CSteamID steamID) override { return 0; }
        virtual bool BHasEquippedProfileItem(CSteamID steamID, ECommunityProfileItemType itemType) override { return false; }
        virtual const char *GetProfileItemPropertyString(CSteamID steamID, ECommunityProfileItemType itemType, ECommunityProfileItemProperty prop) override { return ""; }
        virtual uint32 GetProfileItemPropertyUint(CSteamID steamID, ECommunityProfileItemType itemType, ECommunityProfileItemProperty prop) override { return 0; }
    };
    static CSteamFriendsEmu g_steamFriendsInstance;

    // A listen server started here: publish "refix:server" = "ip:port" so LAN players can find and join it.
    static void PublishLocalServer(uint16_t port) {
        uint16_t effectivePort = SteamP2PHook::GetRemappedPort(port);
        if (!effectivePort) effectivePort = port;
        uint32_t ip = refix::lan::ResolveLocalIpv4();
        char addr[32];
        snprintf(addr, sizeof(addr), "%u.%u.%u.%u:%u", (ip >> 24) & 0xFF, (ip >> 16) & 0xFF, (ip >> 8) & 0xFF, ip & 0xFF,
                 effectivePort ? effectivePort : 27015);
        g_steamFriendsInstance.SetRichPresence("refix:server", addr);
    }

    std::vector<std::pair<uint64_t, std::string>> PeersWithPresence(const char* key) {
        return g_steamFriendsInstance.PeersWithPresence(key);
    }

    void SetLocalPresence(const char* key, const char* value) {
        g_steamFriendsInstance.SetRichPresence(key, value);
    }

    std::string GetLocalPresence(const char* key) {
        return g_steamFriendsInstance.LocalRichPresence(key);
    }

    // --- ISteamFriends018 (ABI without SetPersonaName in vtable slot 1) ---
    class CSteamFriends018Emu : public ISteamFriends {
    public:
        virtual const char *GetPersonaName() override { return g_steamFriendsInstance.GetPersonaName(); }
        virtual EPersonaState GetPersonaState() override { return g_steamFriendsInstance.GetPersonaState(); }
        virtual int GetFriendCount(int iFriendFlags) override { return g_steamFriendsInstance.GetFriendCount(iFriendFlags); }
        virtual CSteamID GetFriendByIndex(int iFriend, int iFriendFlags) override { return g_steamFriendsInstance.GetFriendByIndex(iFriend, iFriendFlags); }
        virtual EFriendRelationship GetFriendRelationship(CSteamID steamIDFriend) override { return g_steamFriendsInstance.GetFriendRelationship(steamIDFriend); }
        virtual EPersonaState GetFriendPersonaState(CSteamID steamIDFriend) override { return g_steamFriendsInstance.GetFriendPersonaState(steamIDFriend); }
        virtual const char *GetFriendPersonaName(CSteamID steamIDFriend) override { return g_steamFriendsInstance.GetFriendPersonaName(steamIDFriend); }
        virtual bool GetFriendGamePlayed(CSteamID steamIDFriend, FriendGameInfo_t *pFriendGameInfo) override { return g_steamFriendsInstance.GetFriendGamePlayed(steamIDFriend, pFriendGameInfo); }
        virtual const char *GetFriendPersonaNameHistory(CSteamID steamIDFriend, int iPersonaName) override { return g_steamFriendsInstance.GetFriendPersonaNameHistory(steamIDFriend, iPersonaName); }
        virtual int GetFriendSteamLevel(CSteamID steamIDFriend) override { return g_steamFriendsInstance.GetFriendSteamLevel(steamIDFriend); }
        virtual const char *GetPlayerNickname(CSteamID steamIDPlayer) override { return g_steamFriendsInstance.GetPlayerNickname(steamIDPlayer); }
        virtual int GetFriendsGroupCount() override { return g_steamFriendsInstance.GetFriendsGroupCount(); }
        virtual FriendsGroupID_t GetFriendsGroupIDByIndex(int iFG) override { return g_steamFriendsInstance.GetFriendsGroupIDByIndex(iFG); }
        virtual const char *GetFriendsGroupName(FriendsGroupID_t friendsGroupID) override { return g_steamFriendsInstance.GetFriendsGroupName(friendsGroupID); }
        virtual int GetFriendsGroupMembersCount(FriendsGroupID_t friendsGroupID) override { return g_steamFriendsInstance.GetFriendsGroupMembersCount(friendsGroupID); }
        virtual void GetFriendsGroupMembersList(FriendsGroupID_t friendsGroupID, CSteamID *pOutSteamIDMembers, int nMembersCount) override { g_steamFriendsInstance.GetFriendsGroupMembersList(friendsGroupID, pOutSteamIDMembers, nMembersCount); }
        virtual bool HasFriend(CSteamID steamIDFriend, int iFriendFlags) override { return g_steamFriendsInstance.HasFriend(steamIDFriend, iFriendFlags); }
        virtual int GetClanCount() override { return g_steamFriendsInstance.GetClanCount(); }
        virtual CSteamID GetClanByIndex(int iClan) override { return g_steamFriendsInstance.GetClanByIndex(iClan); }
        virtual const char *GetClanName(CSteamID steamIDClan) override { return g_steamFriendsInstance.GetClanName(steamIDClan); }
        virtual const char *GetClanTag(CSteamID steamIDClan) override { return g_steamFriendsInstance.GetClanTag(steamIDClan); }
        virtual bool GetClanActivityCounts(CSteamID steamIDClan, int *pnOnline, int *pnInGame, int *pnChatting) override { return g_steamFriendsInstance.GetClanActivityCounts(steamIDClan, pnOnline, pnInGame, pnChatting); }
        virtual SteamAPICall_t DownloadClanActivityCounts(CSteamID *psteamIDClans, int cClansToRequest) override { return g_steamFriendsInstance.DownloadClanActivityCounts(psteamIDClans, cClansToRequest); }
        virtual int GetFriendCountFromSource(CSteamID steamIDSource) override { return g_steamFriendsInstance.GetFriendCountFromSource(steamIDSource); }
        virtual CSteamID GetFriendFromSourceByIndex(CSteamID steamIDSource, int iFriend) override { return g_steamFriendsInstance.GetFriendFromSourceByIndex(steamIDSource, iFriend); }
        virtual bool IsUserInSource(CSteamID steamIDUser, CSteamID steamIDSource) override { return g_steamFriendsInstance.IsUserInSource(steamIDUser, steamIDSource); }
        virtual void SetInGameVoiceSpeaking(CSteamID steamIDUser, bool bSpeaking) override { g_steamFriendsInstance.SetInGameVoiceSpeaking(steamIDUser, bSpeaking); }
        virtual void ActivateGameOverlay(const char *pchDialog) override { g_steamFriendsInstance.ActivateGameOverlay(pchDialog); }
        virtual void ActivateGameOverlayToUser(const char *pchDialog, CSteamID steamID) override { g_steamFriendsInstance.ActivateGameOverlayToUser(pchDialog, steamID); }
        virtual void ActivateGameOverlayToWebPage(const char *pchURL, EActivateGameOverlayToWebPageMode eMode = k_EActivateGameOverlayToWebPageMode_Default) override { g_steamFriendsInstance.ActivateGameOverlayToWebPage(pchURL, eMode); }
        virtual void ActivateGameOverlayToStore(AppId_t nAppID, EOverlayToStoreFlag eFlag) override { g_steamFriendsInstance.ActivateGameOverlayToStore(nAppID, eFlag); }
        virtual void SetPlayedWith(CSteamID steamIDUserPlayedWith) override { g_steamFriendsInstance.SetPlayedWith(steamIDUserPlayedWith); }
        virtual void ActivateGameOverlayInviteDialog(CSteamID steamIDLobby) override { g_steamFriendsInstance.ActivateGameOverlayInviteDialog(steamIDLobby); }
        virtual int GetSmallFriendAvatar(CSteamID steamIDFriend) override { return g_steamFriendsInstance.GetSmallFriendAvatar(steamIDFriend); }
        virtual int GetMediumFriendAvatar(CSteamID steamIDFriend) override { return g_steamFriendsInstance.GetMediumFriendAvatar(steamIDFriend); }
        virtual int GetLargeFriendAvatar(CSteamID steamIDFriend) override { return g_steamFriendsInstance.GetLargeFriendAvatar(steamIDFriend); }
        virtual bool RequestUserInformation(CSteamID steamIDUser, bool bRequireNameOnly) override { return g_steamFriendsInstance.RequestUserInformation(steamIDUser, bRequireNameOnly); }
        virtual SteamAPICall_t RequestClanOfficerList(CSteamID steamIDClan) override { return g_steamFriendsInstance.RequestClanOfficerList(steamIDClan); }
        virtual CSteamID GetClanOwner(CSteamID steamIDClan) override { return g_steamFriendsInstance.GetClanOwner(steamIDClan); }
        virtual int GetClanOfficerCount(CSteamID steamIDClan) override { return g_steamFriendsInstance.GetClanOfficerCount(steamIDClan); }
        virtual CSteamID GetClanOfficerByIndex(CSteamID steamIDClan, int iOfficer) override { return g_steamFriendsInstance.GetClanOfficerByIndex(steamIDClan, iOfficer); }
        virtual bool SetRichPresence(const char *pchKey, const char *pchValue) override { return g_steamFriendsInstance.SetRichPresence(pchKey, pchValue); }
        virtual void ClearRichPresence() override { g_steamFriendsInstance.ClearRichPresence(); }
        virtual const char *GetFriendRichPresence(CSteamID steamIDFriend, const char *pchKey) override { return g_steamFriendsInstance.GetFriendRichPresence(steamIDFriend, pchKey); }
        virtual int GetFriendRichPresenceKeyCount(CSteamID steamIDFriend) override { return g_steamFriendsInstance.GetFriendRichPresenceKeyCount(steamIDFriend); }
        virtual const char *GetFriendRichPresenceKeyByIndex(CSteamID steamIDFriend, int iKey) override { return g_steamFriendsInstance.GetFriendRichPresenceKeyByIndex(steamIDFriend, iKey); }
        virtual void RequestFriendRichPresence(CSteamID steamIDFriend) override { g_steamFriendsInstance.RequestFriendRichPresence(steamIDFriend); }
        virtual bool InviteUserToGame(CSteamID steamIDFriend, const char *pchConnectString) override { return g_steamFriendsInstance.InviteUserToGame(steamIDFriend, pchConnectString); }
        virtual int GetCoplayFriendCount() override { return g_steamFriendsInstance.GetCoplayFriendCount(); }
        virtual CSteamID GetCoplayFriend(int iCoplayFriend) override { return g_steamFriendsInstance.GetCoplayFriend(iCoplayFriend); }
        virtual AppId_t GetFriendCoplayGame(CSteamID steamIDFriend) override { return g_steamFriendsInstance.GetFriendCoplayGame(steamIDFriend); }
        virtual int GetFriendCoplayTime(CSteamID steamIDFriend) override { return g_steamFriendsInstance.GetFriendCoplayTime(steamIDFriend); }
        virtual SteamAPICall_t JoinClanChatRoom(CSteamID steamIDClan) override { return g_steamFriendsInstance.JoinClanChatRoom(steamIDClan); }
        virtual bool LeaveClanChatRoom(CSteamID steamIDClan) override { return g_steamFriendsInstance.LeaveClanChatRoom(steamIDClan); }
        virtual int GetClanChatMemberCount(CSteamID steamIDClan) override { return g_steamFriendsInstance.GetClanChatMemberCount(steamIDClan); }
        virtual CSteamID GetChatMemberByIndex(CSteamID steamIDClan, int iUser) override { return g_steamFriendsInstance.GetChatMemberByIndex(steamIDClan, iUser); }
        virtual bool SendClanChatMessage(CSteamID steamIDClanChat, const char *pchText) override { return g_steamFriendsInstance.SendClanChatMessage(steamIDClanChat, pchText); }
        virtual int GetClanChatMessage(CSteamID steamIDClanChat, int iMessage, void *prgchText, int cchTextMax, EChatEntryType *peChatEntryType, CSteamID *psteamidChatter) override { return g_steamFriendsInstance.GetClanChatMessage(steamIDClanChat, iMessage, prgchText, cchTextMax, peChatEntryType, psteamidChatter); }
        virtual bool IsClanChatAdmin(CSteamID steamIDClanChat, CSteamID steamIDUser) override { return g_steamFriendsInstance.IsClanChatAdmin(steamIDClanChat, steamIDUser); }
        virtual bool IsClanChatWindowOpenInSteam(CSteamID steamIDClanChat) override { return g_steamFriendsInstance.IsClanChatWindowOpenInSteam(steamIDClanChat); }
        virtual bool OpenClanChatWindowInSteam(CSteamID steamIDClanChat) override { return g_steamFriendsInstance.OpenClanChatWindowInSteam(steamIDClanChat); }
        virtual bool CloseClanChatWindowInSteam(CSteamID steamIDClanChat) override { return g_steamFriendsInstance.CloseClanChatWindowInSteam(steamIDClanChat); }
        virtual bool SetListenForFriendsMessages(bool bIntercept) override { return g_steamFriendsInstance.SetListenForFriendsMessages(bIntercept); }
        virtual bool ReplyToFriendMessage(CSteamID steamIDFriend, const char *pchMsgToSend) override { return g_steamFriendsInstance.ReplyToFriendMessage(steamIDFriend, pchMsgToSend); }
        virtual int GetFriendMessage(CSteamID steamIDFriend, int iMessageID, void *pvData, int cubData, EChatEntryType *peChatEntryType) override { return g_steamFriendsInstance.GetFriendMessage(steamIDFriend, iMessageID, pvData, cubData, peChatEntryType); }
        virtual SteamAPICall_t GetFollowerCount(CSteamID steamID) override { return g_steamFriendsInstance.GetFollowerCount(steamID); }
        virtual SteamAPICall_t IsFollowing(CSteamID steamID) override { return g_steamFriendsInstance.IsFollowing(steamID); }
        virtual SteamAPICall_t EnumerateFollowingList(uint32 unStartIndex) override { return g_steamFriendsInstance.EnumerateFollowingList(unStartIndex); }
        virtual bool IsClanPublic(CSteamID steamIDClan) override { return g_steamFriendsInstance.IsClanPublic(steamIDClan); }
        virtual bool IsClanOfficialGameGroup(CSteamID steamIDClan) override { return g_steamFriendsInstance.IsClanOfficialGameGroup(steamIDClan); }
        virtual int GetNumChatsWithUnreadPriorityMessages() override { return g_steamFriendsInstance.GetNumChatsWithUnreadPriorityMessages(); }
        virtual void ActivateGameOverlayRemotePlayTogetherInviteDialog(CSteamID steamIDLobby) override { g_steamFriendsInstance.ActivateGameOverlayRemotePlayTogetherInviteDialog(steamIDLobby); }
        virtual bool RegisterProtocolInOverlayBrowser(const char *pchProtocol) override { return g_steamFriendsInstance.RegisterProtocolInOverlayBrowser(pchProtocol); }
        virtual void ActivateGameOverlayInviteDialogConnectString(const char *pchConnectString) override { g_steamFriendsInstance.ActivateGameOverlayInviteDialogConnectString(pchConnectString); }
        virtual SteamAPICall_t RequestEquippedProfileItems(CSteamID steamID) override { return g_steamFriendsInstance.RequestEquippedProfileItems(steamID); }
        virtual bool BHasEquippedProfileItem(CSteamID steamID, ECommunityProfileItemType itemType) override { return g_steamFriendsInstance.BHasEquippedProfileItem(steamID, itemType); }
        virtual const char *GetProfileItemPropertyString(CSteamID steamID, ECommunityProfileItemType itemType, ECommunityProfileItemProperty prop) override { return g_steamFriendsInstance.GetProfileItemPropertyString(steamID, itemType, prop); }
        virtual uint32 GetProfileItemPropertyUint(CSteamID steamID, ECommunityProfileItemType itemType, ECommunityProfileItemProperty prop) override { return g_steamFriendsInstance.GetProfileItemPropertyUint(steamID, itemType, prop); }
    };
    static CSteamFriends018Emu g_steamFriends018Instance;

    // --- ISteamUtils ---
    class CSteamUtilsEmu : public ISteamUtils {
    public:
        virtual uint32 GetSecondsSinceAppActive() override { return 60; }
        virtual uint32 GetSecondsSinceComputerActive() override { return 3600; }
        virtual EUniverse GetConnectedUniverse() override { return k_EUniversePublic; }
        virtual uint32 GetServerRealTime() override { return (uint32)::time(NULL); }
        virtual const char *GetIPCountry() override { return "US"; }
        virtual bool GetImageSize(int iImage, uint32 *pnWidth, uint32 *pnHeight) override {
            return ReFixOverlay::GetImageSize(iImage, pnWidth, pnHeight);
        }
        virtual bool GetImageRGBA(int iImage, uint8 *pubDest, int nDestBufferSize) override {
            return ReFixOverlay::GetImageRGBA(iImage, pubDest, nDestBufferSize);
        }
        virtual bool GetCSERIPPort(uint32 *unIP, uint16 *usPort) override { return false; }
        virtual uint8 GetCurrentBatteryPower() override { return 255; }
        virtual uint32 GetAppID() override {
            static std::atomic<bool> s_logged{ false };
            if (!s_logged.exchange(true)) {
                ReFixLog("[UnrealSteam] ISteamUtils::GetAppID() returning AppID=%u", g_appID);
            }
            return g_appID;
        }
        virtual void SetOverlayNotificationPosition(ENotificationPosition eNotificationPosition) override {}

        virtual bool IsAPICallCompleted(SteamAPICall_t hSteamAPICall, bool *pbFailed) override {
            return UnrealSteamEmu::IsAPICallCompleted(hSteamAPICall, pbFailed);
        }
        virtual ESteamAPICallFailure GetAPICallFailureReason(SteamAPICall_t hSteamAPICall) override {
            return (ESteamAPICallFailure)UnrealSteamEmu::GetAPICallFailureReason(hSteamAPICall);
        }
        virtual bool GetAPICallResult(SteamAPICall_t hSteamAPICall, void *pCallback, int cubCallback, int iCallbackExpected, bool *pbFailed) override {
            return UnrealSteamEmu::GetAPICallResult(hSteamAPICall, pCallback, cubCallback, iCallbackExpected, pbFailed);
        }

        virtual void RunFrame() override {
            UnrealSteamEmu::DrainPendingSearches(false);
        }
        virtual uint32 GetIPCCallCount() override { return 0; }
        virtual void SetWarningMessageHook(SteamAPIWarningMessageHook_t pFunction) override {}
        virtual bool IsOverlayEnabled() override { return ReFixOverlay::IsEnabled(); }
        virtual bool BOverlayNeedsPresent() override { return false; }
        // Source engines (Garry's Mod) check their own binaries at startup and spin on IsAPICallCompleted
        // without pumping callbacks: a 0 handle hung the main thread forever. Complete it immediately.
        virtual SteamAPICall_t CheckFileSignature(const char *szFileName) override {
            uint64_t hCall = ++g_nextAPICall;
            CheckFileSignature_t result = {};
            result.m_eCheckFileSignature = k_ECheckFileSignatureValidSignature;
            CompleteCallResult(hCall, CheckFileSignature_t::k_iCallback, &result, sizeof(result), false);
            ReFixLog("[UnrealSteam] CheckFileSignature('%s') -> valid (call %llu)", szFileName ? szFileName : "", hCall);
            return hCall;
        }
        virtual bool ShowGamepadTextInput(EGamepadTextInputMode eInputMode, EGamepadTextInputLineMode eLineInputMode, const char *pchDescription, uint32 unCharMax, const char *pchExistingText) override { return false; }
        virtual uint32 GetEnteredGamepadTextLength() override { return 0; }
        virtual bool GetEnteredGamepadTextInput(char *pchText, uint32 cchText) override { return false; }
        virtual const char *GetSteamUILanguage() override { return g_language.c_str(); }
        virtual bool IsSteamRunningInVR() override { return false; }
        virtual void SetOverlayNotificationInset(int nHorizontalInset, int nVerticalInset) override {}
        virtual bool IsSteamInBigPictureMode() override { return false; }
        virtual void StartVRDashboard() override {}
        virtual bool IsVRHeadsetStreamingEnabled() override { return false; }
        virtual void SetVRHeadsetStreamingEnabled(bool bEnabled) override {}
        virtual bool IsSteamChinaLauncher() override { return false; }
        virtual bool InitFilterText(uint32 unFilterOptions = 0) override { return true; }
        virtual int FilterText(ETextFilteringContext eContext, CSteamID sourceSteamID, const char *pchInputMessage, char *pchOutFilteredText, uint32 nByteSizeOutFilteredText) override {
            if (pchInputMessage && pchOutFilteredText && nByteSizeOutFilteredText > 0) {
                strcpy_s(pchOutFilteredText, nByteSizeOutFilteredText, pchInputMessage);
                return (int)strlen(pchOutFilteredText);
            }
            return 0;
        }
        virtual ESteamIPv6ConnectivityState GetIPv6ConnectivityState(ESteamIPv6ConnectivityProtocol eProtocol) override {
            return k_ESteamIPv6ConnectivityState_Good;
        }
        virtual bool IsSteamRunningOnSteamDeck() override { return false; }
        virtual bool ShowFloatingGamepadTextInput(EFloatingGamepadTextInputMode eKeyboardMode, int nTextFieldXPosition, int nTextFieldYPosition, int nTextFieldWidth, int nTextFieldHeight) override { return false; }
        virtual void SetGameLauncherMode(bool bLauncherMode) override {}
        virtual bool DismissFloatingGamepadTextInput() override { return false; }
        virtual bool DismissGamepadTextInput() override { return true; }
    };
    static CSteamUtilsEmu g_steamUtilsInstance;

    static refix::lan::ComparisonOp ConvertSteamComparison(ELobbyComparison cmp) {
        switch (cmp) {
            case k_ELobbyComparisonEqualToOrLessThan: return refix::lan::ComparisonOp::LessThanOrEqual;
            case k_ELobbyComparisonLessThan: return refix::lan::ComparisonOp::LessThan;
            case k_ELobbyComparisonEqual: return refix::lan::ComparisonOp::Equal;
            case k_ELobbyComparisonGreaterThan: return refix::lan::ComparisonOp::GreaterThan;
            case k_ELobbyComparisonEqualToOrGreaterThan: return refix::lan::ComparisonOp::GreaterThanOrEqual;
            case k_ELobbyComparisonNotEqual: return refix::lan::ComparisonOp::NotEqual;
            default: return refix::lan::ComparisonOp::Equal;
        }
    }

    // --- ISteamMatchmaking ---
    class CSteamMatchmakingEmu : public ISteamMatchmaking {
    public:
        virtual int GetFavoriteGameCount() override { return 0; }
        virtual bool GetFavoriteGame(int iGame, AppId_t *pnAppID, uint32 *pnIP, uint16 *pnConnPort, uint16 *pnQueryPort, uint32 *punFlags, uint32 *pRTime32LastPlayedOnServer) override { return false; }
        virtual int AddFavoriteGame(AppId_t nAppID, uint32 nIP, uint16 nConnPort, uint16 nQueryPort, uint32 unFlags, uint32 rTime32LastPlayedOnServer) override { return 0; }
        virtual bool RemoveFavoriteGame(AppId_t nAppID, uint32 nIP, uint16 nConnPort, uint16 nQueryPort, uint32 unFlags) override { return false; }

        virtual SteamAPICall_t RequestLobbyList() override {
#if REFIX_STEAM_LINK
            if (refix::overlay::settings::IsOfficialServersActive()) {
                EnsureOfficialLobbyCallbacks();
                uint64_t hCall = 0;
                refix::steamlink::OfficialLobbySearchQuery q;
                {
                    std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
                    hCall = ++g_nextAPICall;
                    QueuedCallResultItem item;
                    item.hAPICall = hCall;
                    item.iCallback = LobbyMatchList_t::k_iCallback;
                    item.completed = false;
                    item.failed = false;
                    item.triggerTime = std::chrono::steady_clock::now() + std::chrono::seconds(10);
                    g_callResultMap[hCall] = item;
                    q = g_pendingOfficialQuery;
                    g_pendingOfficialQuery = refix::steamlink::OfficialLobbySearchQuery{};
                    g_pendingSearchCriteria = refix::lan::MatchmakingCriteria{};
                }
                std::thread([hCall, q = std::move(q)]() {
                    WorkerScope ws;
                    if (g_shuttingDown.load(std::memory_order_acquire)) return;
                    PendingOfficialCall done;
                    done.kind = PendingOfficialCall::Kind::Search;
                    done.hCall = hCall;
                    done.failed = !refix::steamlink::OfficialSearchLobbies(q, done.snaps);
                    if (g_shuttingDown.load(std::memory_order_acquire)) return;
                    std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
                    if (!g_shuttingDown.load(std::memory_order_acquire))
                        g_pendingOfficialCalls.push_back(std::move(done));
                }).detach();
                ReFixLog("[UnrealSteam] Official RequestLobbyList: Scheduled async search hCall=%llu", hCall);
                return hCall;
            }
#endif
            if (g_transportMode.load() == TransportMode::Canonical) {
                refix::lan::ILanCore::Get().Matchmaking().RefreshLobbyList();
                refix::lan::ILanCore::Get().Discovery().BroadcastQuery();
            }
            if (IsLegacyFallbackActive()) {
                BroadcastNetPacket(3, nullptr, 0); // Query lobbies on LAN (legacy fallback)
            }

            std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
            uint64_t hCall = ++g_nextAPICall;
            QueuedCallResultItem item;
            item.hAPICall = hCall;
            item.iCallback = LobbyMatchList_t::k_iCallback;
            item.completed = false;
            item.failed = false;
            item.triggerTime = std::chrono::steady_clock::now() + std::chrono::seconds(10);
            g_callResultMap[hCall] = item;

            PendingSearch ps;
            ps.callHandle = hCall;
            ps.startTime = std::chrono::steady_clock::now();
            ps.criteria = g_pendingSearchCriteria;
            g_pendingSearches.push_back(ps);
            g_pendingSearchCriteria = refix::lan::MatchmakingCriteria(); // Reset criteria

            ReFixLog("[UnrealSteam] RequestLobbyList: Scheduled async search hCall=%llu (filters=%zu)",
                     hCall, ps.criteria.filters.size());
            return hCall;
        }

        virtual void AddRequestLobbyListStringFilter(const char *pchKeyToMatch, const char *pchValueToMatch, ELobbyComparison eComparisonType) override {
            if (!pchKeyToMatch) return;
            std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
#if REFIX_STEAM_LINK
            g_pendingOfficialQuery.stringFilters.push_back({ pchKeyToMatch, pchValueToMatch ? pchValueToMatch : "", (int)eComparisonType });
#endif
            refix::lan::SearchFilter f;
            f.key = pchKeyToMatch;
            f.value = refix::lan::AttributeValue(pchValueToMatch ? pchValueToMatch : "");
            f.op = ConvertSteamComparison(eComparisonType);
            g_pendingSearchCriteria.filters.push_back(f);
        }

        virtual void AddRequestLobbyListNumericalFilter(const char *pchKeyToMatch, int nValueToMatch, ELobbyComparison eComparisonType) override {
            if (!pchKeyToMatch) return;
            std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
#if REFIX_STEAM_LINK
            g_pendingOfficialQuery.numFilters.push_back({ pchKeyToMatch, nValueToMatch, (int)eComparisonType });
#endif
            refix::lan::SearchFilter f;
            f.key = pchKeyToMatch;
            f.value = refix::lan::AttributeValue((int64_t)nValueToMatch);
            f.op = ConvertSteamComparison(eComparisonType);
            g_pendingSearchCriteria.filters.push_back(f);
        }

        virtual void AddRequestLobbyListNearValueFilter(const char *pchKeyToMatch, int nValueToBeCloseTo) override {
#if REFIX_STEAM_LINK
            if (pchKeyToMatch) {
                std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
                g_pendingOfficialQuery.nearFilters.push_back({ pchKeyToMatch, nValueToBeCloseTo });
            }
            if (refix::overlay::settings::IsOfficialServersActive()) return;
#endif
            ReFixLog("[UnrealSteam] AddRequestLobbyListNearValueFilter: Not supported in offline LAN");
        }

        virtual void AddRequestLobbyListFilterSlotsAvailable(int nSlotsAvailable) override {
            std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
#if REFIX_STEAM_LINK
            g_pendingOfficialQuery.slotsAvailable = (nSlotsAvailable > 0) ? (uint32_t)nSlotsAvailable : 1;
#endif
            g_pendingSearchCriteria.minAvailableSlots = (nSlotsAvailable > 0) ? (uint32_t)nSlotsAvailable : 1;
        }

        virtual void AddRequestLobbyListDistanceFilter(ELobbyDistanceFilter eLobbyDistanceFilter) override {
#if REFIX_STEAM_LINK
            {
                std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
                g_pendingOfficialQuery.distanceFilter = (int32_t)eLobbyDistanceFilter;
            }
            if (refix::overlay::settings::IsOfficialServersActive()) return;
#endif
            ReFixLog("[UnrealSteam] AddRequestLobbyListDistanceFilter: Not applicable in offline LAN");
        }

        virtual void AddRequestLobbyListResultCountFilter(int cMaxResults) override {
            std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
#if REFIX_STEAM_LINK
            g_pendingOfficialQuery.maxResults = (cMaxResults > 0) ? (uint32_t)cMaxResults : 50;
#endif
            g_pendingSearchCriteria.maxResults = (cMaxResults > 0) ? (uint32_t)cMaxResults : 50;
        }

        virtual void AddRequestLobbyListCompatibleMembersFilter(CSteamID steamIDLobby) override {
#if REFIX_STEAM_LINK
            {
                std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
                g_pendingOfficialQuery.compatibleLobby = steamIDLobby.ConvertToUint64();
            }
            if (refix::overlay::settings::IsOfficialServersActive()) return;
#endif
            ReFixLog("[UnrealSteam] AddRequestLobbyListCompatibleMembersFilter: Not supported in offline LAN");
        }

        virtual SteamAPICall_t CreateLobby(ELobbyType eLobbyType, int cMaxMembers) override {
#if REFIX_STEAM_LINK
            if (refix::overlay::settings::IsOfficialServersActive()) {
                EnsureOfficialLobbyCallbacks();
                uint64_t hCall = 0;
                {
                    std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
                    hCall = ++g_nextAPICall;
                    QueuedCallResultItem item;
                    item.hAPICall = hCall;
                    item.iCallback = LobbyCreated_t::k_iCallback;
                    item.completed = false;
                    item.failed = false;
                    item.triggerTime = std::chrono::steady_clock::now() + std::chrono::seconds(10);
                    g_callResultMap[hCall] = item;
                }
                std::thread([hCall, eLobbyType, cMaxMembers]() {
                    WorkerScope ws;
                    if (g_shuttingDown.load(std::memory_order_acquire)) return;
                    PendingOfficialCall done;
                    done.kind = PendingOfficialCall::Kind::Create;
                    done.hCall = hCall;
                    refix::steamlink::OfficialLobbySnapshot snap;
                    done.failed = !refix::steamlink::OfficialCreateLobby((int)eLobbyType, cMaxMembers, done.createResult, done.lobbyId, snap);
                    if (snap.lobbyId) done.snaps.push_back(std::move(snap));
                    if (g_shuttingDown.load(std::memory_order_acquire)) return;
                    std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
                    if (!g_shuttingDown.load(std::memory_order_acquire))
                        g_pendingOfficialCalls.push_back(std::move(done));
                }).detach();
                ReFixLog("[UnrealSteam] Official CreateLobby: Scheduled async hCall=%llu (type=%d max=%d)", hCall, (int)eLobbyType, cMaxMembers);
                return hCall;
            }
#endif
            uint32_t initialSlots = (cMaxMembers > 1) ? (uint32_t)cMaxMembers : 10;
            std::string coreLobbyId = refix::lan::ILanCore::Get().Lobby().CreateLobby(
                initialSlots, refix::lan::LobbyPermissionLevel::PublicAdvertised);
            if (coreLobbyId.empty()) {
                LobbyCreated_t crResp = {};
                crResp.m_eResult = k_EResultFail;
                crResp.m_ulSteamIDLobby = 0;
                SteamAPICall_t hCall = PostCallResult(LobbyCreated_t::k_iCallback, &crResp, sizeof(crResp));
                std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
                auto it = g_callResultMap.find(hCall);
                if (it != g_callResultMap.end()) {
                    it->second.failed = true;
                }
                return hCall;
            }

            refix::lan::ILanCore::Get().Lobby().SetLobbyData(coreLobbyId, "__steam_owner", refix::lan::AttributeValue(std::to_string(g_localSteamID)));

            uint64_t lID = EnsureSteamLobbyID(coreLobbyId);
            if (lID == 0) {
                // Collision or registration failure: rollback in LAN Core so we don't leave an orphaned lobby
                refix::lan::ILanCore::Get().Lobby().DestroyLobby(coreLobbyId);
                ReFixLog("[UnrealSteam] CreateLobby: Rejected registration of lobby '%s' (collision or invalid ID)", coreLobbyId.c_str());

                LobbyCreated_t crResp = {};
                crResp.m_eResult = k_EResultFail;
                crResp.m_ulSteamIDLobby = 0;
                SteamAPICall_t hCall = PostCallResult(LobbyCreated_t::k_iCallback, &crResp, sizeof(crResp));
                std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
                auto it = g_callResultMap.find(hCall);
                if (it != g_callResultMap.end()) {
                    it->second.failed = true;
                }
                return hCall;
            }

            {
                std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
                LobbyInfo& lob = g_lobbies[lID];
                lob.id = lID;
                lob.owner = g_localSteamID;
                lob.type = eLobbyType;
                lob.maxMembers = cMaxMembers;
                lob.joinable = true;
                lob.members.push_back(g_localSteamID);
                lob.lastSeen = std::chrono::steady_clock::now();
            }
            SetActiveLobbyPreferringNative(lID);

            // Pre-populate canonical network attributes in LAN Core and local cache
            auto localEp = refix::lan::ILanCore::Get().Transport().GetLocalDataEndpoint();
            std::string localEpStr = localEp.ToString();
            std::string localIpStr = (localEp.ipv4 != 0) ? localEpStr : "127.0.0.1";
            size_t colonPos = localIpStr.find(':');
            if (colonPos != std::string::npos) localIpStr = localIpStr.substr(0, colonPos);

            // Host address bookkeeping travels as "__" attributes: games only ever see the keys they set themselves,
            // as on Steam. Unreal's OnlineSubsystemSteam rejected every LAN lobby that carried extra untyped keys
            // (HostAddress, SERVER_IP...), so GRAIN ROT's public server list stayed empty.
            refix::lan::ILanCore::Get().Lobby().SetLobbyData(coreLobbyId, "__server_ip", refix::lan::AttributeValue(localIpStr));
            refix::lan::ILanCore::Get().Lobby().SetJoinable(coreLobbyId, true);
            if (g_bGameServerInitialized) {
                uint64_t gsSteamId = GameServer_GetSteamID();
                if (gsSteamId != 0) {
                    refix::lan::ILanCore::Get().Lobby().SetLobbyData(coreLobbyId, "__refix_gs_steamid", refix::lan::AttributeValue(std::to_string(gsSteamId)));
                }
            }

            // Announce on LAN (legacy compatibility)
            if (IsLegacyFallbackActive()) {
                std::stringstream ss;
                ss << lID << " " << g_localSteamID << " " << cMaxMembers << " " << g_personaName;
                std::string meta = ss.str();
                BroadcastNetPacket(2, meta.c_str(), meta.size());
            }

            // Post CallResult and Callback (both Callback<LobbyCreated_t> and CallResult<LobbyCreated_t> are notified)
            LobbyCreated_t crResp = {};
            crResp.m_eResult = k_EResultOK;
            crResp.m_ulSteamIDLobby = lID;
            SteamAPICall_t hCall = PostCallResult(LobbyCreated_t::k_iCallback, &crResp, sizeof(crResp), 0.0);
            PostCallback(LobbyCreated_t::k_iCallback, &crResp, sizeof(crResp));

            LobbyEnter_t cbResp = {};
            cbResp.m_ulSteamIDLobby = lID;
            cbResp.m_rgfChatPermissions = 0xFFFFFFFF;
            cbResp.m_bLocked = false;
            cbResp.m_EChatRoomEnterResponse = k_EChatRoomEnterResponseSuccess;
            PostCallback(LobbyEnter_t::k_iCallback, &cbResp, sizeof(cbResp));

            LobbyChatUpdate_t cu = {};
            cu.m_ulSteamIDLobby = lID;
            cu.m_ulSteamIDUserChanged = g_localSteamID;
            cu.m_ulSteamIDMakingChange = g_localSteamID;
            cu.m_rgfChatMemberStateChange = 0x0001; // k_EChatMemberStateChangeEntered
            PostCallback(LobbyChatUpdate_t::k_iCallback, &cu, sizeof(cu));

            ReFixLog("[UnrealSteam] CreateLobby: Created Lobby %llu (coreId='%s', max=%d, owner=%llu, hCall=%llu)",
                     lID, coreLobbyId.c_str(), cMaxMembers, g_localSteamID, hCall);
            return hCall;
        }

        virtual SteamAPICall_t JoinLobby(CSteamID steamIDLobby) override {
            uint64_t lID = steamIDLobby.ConvertToUint64();
#if REFIX_STEAM_LINK
            if (refix::overlay::settings::IsOfficialServersActive()) {
                EnsureOfficialLobbyCallbacks();
                uint64_t hCall = 0;
                {
                    std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
                    hCall = ++g_nextAPICall;
                    QueuedCallResultItem item;
                    item.hAPICall = hCall;
                    item.iCallback = LobbyEnter_t::k_iCallback;
                    item.completed = false;
                    item.failed = false;
                    item.triggerTime = std::chrono::steady_clock::now() + std::chrono::seconds(10);
                    g_callResultMap[hCall] = item;
                }
                std::thread([hCall, lID]() {
                    WorkerScope ws;
                    if (g_shuttingDown.load(std::memory_order_acquire)) return;
                    PendingOfficialCall done;
                    done.kind = PendingOfficialCall::Kind::Join;
                    done.hCall = hCall;
                    done.lobbyId = lID;
                    refix::steamlink::OfficialLobbySnapshot snap;
                    done.failed = !refix::steamlink::OfficialJoinLobby(lID, done.chatPerms, done.locked, done.enterResp, snap);
                    if (snap.lobbyId) done.snaps.push_back(std::move(snap));
                    if (g_shuttingDown.load(std::memory_order_acquire)) return;
                    std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
                    if (!g_shuttingDown.load(std::memory_order_acquire))
                        g_pendingOfficialCalls.push_back(std::move(done));
                }).detach();
                ReFixLog("[UnrealSteam] Official JoinLobby: Scheduled async hCall=%llu lobby=%llu", hCall, lID);
                return hCall;
            }
#endif

            // 1. If already in or hosting this lobby, immediately schedule entry CallResult
            // (PostCallResult defers delivery to RunCallbacks so SteamAPI_RegisterCallResult runs first).
            if (g_activeLobbyID.load() == lID && lID != 0) {
                LobbyEnter_t resp = {};
                resp.m_ulSteamIDLobby = lID;
                resp.m_rgfChatPermissions = 0xFFFFFFFF;
                resp.m_bLocked = false;
                resp.m_EChatRoomEnterResponse = k_EChatRoomEnterResponseSuccess;
                uint64_t hCall = PostCallResult(LobbyEnter_t::k_iCallback, &resp, sizeof(resp), 0.0);
                PostCallback(LobbyEnter_t::k_iCallback, &resp, sizeof(resp));
                return hCall;
            }

            bool isLocalHost = false;
            {
                std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
                auto it = g_lobbies.find(lID);
                if (it != g_lobbies.end() && it->second.owner == g_localSteamID) {
                    isLocalHost = true;
                }
            }

            if (isLocalHost) {
                SetActiveLobbyPreferringNative(lID);
                LobbyEnter_t resp = {};
                resp.m_ulSteamIDLobby = lID;
                resp.m_rgfChatPermissions = 0xFFFFFFFF;
                resp.m_bLocked = false;
                resp.m_EChatRoomEnterResponse = k_EChatRoomEnterResponseSuccess;
                uint64_t hCall = PostCallResult(LobbyEnter_t::k_iCallback, &resp, sizeof(resp), 0.0);
                PostCallback(LobbyEnter_t::k_iCallback, &resp, sizeof(resp));
                return hCall;
            }

            std::string coreLobbyId = GetCoreLobbyId(lID);
            if (coreLobbyId.empty()) {
                refix::lan::ILanCore::Get().Matchmaking().RefreshLobbyList();
                // Brief poll (up to 300ms) for UDP announcement to resolve
                for (int attempt = 0; attempt < 15; ++attempt) {
                    auto allLobbies = refix::lan::ILanCore::Get().Lobby().GetAllKnownLobbies();
                    for (const auto& l : allLobbies) {
                        if (refix::steam::ComputeLobbySteamID(l.lobbyId) == lID ||
                            refix::steam::SteamLobbyRegistry::Get().GetSteamLobbyId(l.lobbyId) == lID) {
                            coreLobbyId = l.lobbyId;
                            refix::steam::SteamLobbyRegistry::Get().EnsureSteamLobbyID(coreLobbyId, lID);
                            break;
                        }
                    }
                    if (!coreLobbyId.empty()) break;
                    if (attempt == 14 && !allLobbies.empty()) {
                        coreLobbyId = allLobbies[0].lobbyId;
                        refix::steam::SteamLobbyRegistry::Get().EnsureSteamLobbyID(coreLobbyId, lID);
                        break;
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(20));
                }
            }

            uint64_t hCall = 0;
            bool needSendReq = false;
            {
                std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
                hCall = ++g_nextAPICall;
                QueuedCallResultItem item;
                item.hAPICall = hCall;
                item.iCallback = LobbyEnter_t::k_iCallback;
                item.completed = false;
                item.failed = false;
                item.triggerTime = std::chrono::steady_clock::now() + std::chrono::seconds(10);
                g_callResultMap[hCall] = item;

                if (!coreLobbyId.empty()) {
                    auto itPJ = g_pendingJoins.find(coreLobbyId);
                    if (itPJ != g_pendingJoins.end()) {
                        itPJ->second.callHandles.push_back(hCall);
                        ReFixLog("[UnrealSteam] JoinLobby: Coalesced join request for lobby %llu (coreId='%s', hCall=%llu)",
                                 lID, coreLobbyId.c_str(), hCall);
                        return hCall;
                    }
                    PendingJoin pj;
                    pj.callHandles.push_back(hCall);
                    pj.steamLobbyId = lID;
                    pj.coreLobbyId = coreLobbyId;
                    pj.requestTime = std::chrono::steady_clock::now();
                    g_pendingJoins[coreLobbyId] = pj;
                    needSendReq = true;
                }
            }

            bool sentReq = false;
            if (needSendReq && !coreLobbyId.empty()) {
                sentReq = refix::lan::ILanCore::Get().Lobby().RequestJoin(coreLobbyId);
            }

            if (!sentReq) {
                std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
                if (!coreLobbyId.empty()) g_pendingJoins.erase(coreLobbyId);
                LobbyEnter_t resp = {};
                resp.m_ulSteamIDLobby = lID;
                resp.m_EChatRoomEnterResponse = k_EChatRoomEnterResponseDoesntExist;
                auto& cr = g_callResultMap[hCall];
                cr.hAPICall = hCall;
                cr.iCallback = LobbyEnter_t::k_iCallback;
                cr.data.assign((const uint8_t*)&resp, (const uint8_t*)&resp + sizeof(resp));
                cr.completed = false;
                cr.failed = true;
                cr.listenerDispatched = false;
                cr.triggerTime = std::chrono::steady_clock::now();
                PostCallback(LobbyEnter_t::k_iCallback, &resp, sizeof(resp));
                ReFixLog("[UnrealSteam] JoinLobby: Failed to initiate join for lobby %llu (not found in Core)", lID);
                return hCall;
            }

            ReFixLog("[UnrealSteam] JoinLobby: Requested join for lobby %llu (coreId='%s', hCall=%llu)",
                     lID, coreLobbyId.c_str(), hCall);
            return hCall;
        }

        virtual void LeaveLobby(CSteamID steamIDLobby) override {
            uint64_t lID = steamIDLobby.ConvertToUint64();
#if REFIX_STEAM_LINK
            if (refix::overlay::settings::IsOfficialServersActive()) {
                refix::steamlink::OfficialLeaveLobby(lID);
                {
                    std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
                    auto it = g_lobbies.find(lID);
                    if (it != g_lobbies.end()) {
                        auto mIt = std::find(it->second.members.begin(), it->second.members.end(), g_localSteamID);
                        if (mIt != it->second.members.end()) it->second.members.erase(mIt);
                    }
                }
                ClearActiveLobbyAndFallback(lID);
                return;
            }
#endif
            std::string coreLobbyId = GetCoreLobbyId(lID);
            if (!coreLobbyId.empty()) {
                refix::lan::ILanCore::Get().Lobby().LeaveLobby(coreLobbyId);
            }
            {
                std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
                auto it = g_lobbies.find(lID);
                if (it != g_lobbies.end()) {
                    auto mIt = std::find(it->second.members.begin(), it->second.members.end(), g_localSteamID);
                    if (mIt != it->second.members.end()) it->second.members.erase(mIt);
                    if (it->second.members.empty()) {
                        g_lobbies.erase(it);
                    }
                }
            }
            ClearActiveLobbyAndFallback(lID);
            ReFixLog("[UnrealSteam] LeaveLobby: Left Lobby %llu", lID);
        }

        virtual bool InviteUserToLobby(CSteamID steamIDLobby, CSteamID steamIDInvitee) override {
            ReFixOverlay::InviteUser(steamIDInvitee.ConvertToUint64(), steamIDLobby.ConvertToUint64(), nullptr);
            return true;
        }

        virtual int GetNumLobbyMembers(CSteamID steamIDLobby) override {
            uint64_t lID = steamIDLobby.ConvertToUint64();
#if REFIX_STEAM_LINK
            if (refix::overlay::settings::IsOfficialServersActive()) {
                std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
                auto it = g_lobbies.find(lID);
                return (it != g_lobbies.end()) ? (int)it->second.members.size() : 0;
            }
#endif
            std::string coreLobbyId = GetCoreLobbyId(lID);
            if (!coreLobbyId.empty()) {
                auto rec = refix::lan::ILanCore::Get().Lobby().GetLobby(coreLobbyId);
                if (rec) {
                    return (int)rec->members.size();
                }
            }
            std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
            auto it = g_lobbies.find(lID);
            if (it != g_lobbies.end() && !it->second.isInvitePlaceholder) return (int)it->second.members.size();
            return 0;
        }

        virtual CSteamID GetLobbyMemberByIndex(CSteamID steamIDLobby, int iMember) override {
            uint64_t lID = steamIDLobby.ConvertToUint64();
#if REFIX_STEAM_LINK
            if (refix::overlay::settings::IsOfficialServersActive()) {
                std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
                auto it = g_lobbies.find(lID);
                if (it != g_lobbies.end() && iMember >= 0 && iMember < (int)it->second.members.size()) {
                    return CSteamID(it->second.members[iMember]);
                }
                return CSteamID((uint64)0);
            }
#endif
            std::string coreLobbyId = GetCoreLobbyId(lID);
            if (!coreLobbyId.empty()) {
                auto rec = refix::lan::ILanCore::Get().Lobby().GetLobby(coreLobbyId);
                if (rec && iMember >= 0 && iMember < (int)rec->members.size()) {
                    const auto& m = rec->members[iMember];
                    if (m.peerId == refix::lan::ILanCore::Get().Identity().GetLocalPeerId()) {
                        return CSteamID(g_localSteamID);
                    }
                    auto pInfo = refix::lan::ILanCore::Get().Peers().FindByPeerId(m.peerId);
                    if (pInfo && pInfo->externalId.numericId != 0) {
                        return CSteamID(pInfo->externalId.numericId);
                    }
                    if (m.isOwner || m.peerId == rec->ownerPeerId) {
                        CSteamID ownerId = GetLobbyOwner(steamIDLobby);
                        if (ownerId.IsValid() && ownerId.ConvertToUint64() != 0) return ownerId;
                        auto oIt = rec->attributes.find("__steam_owner");
                        if (oIt != rec->attributes.end() && !oIt->second.asString.empty()) {
                            try { return CSteamID(std::stoull(oIt->second.asString)); } catch (...) {}
                        }
                        auto oIt2 = rec->attributes.find("OWNINGID");
                        if (oIt2 != rec->attributes.end() && !oIt2->second.asString.empty()) {
                            try { return CSteamID(std::stoull(oIt2->second.asString)); } catch (...) {}
                        }
                        auto oIt3 = rec->attributes.find("HostAddress");
                        if (oIt3 != rec->attributes.end() && !oIt3->second.asString.empty()) {
                            try { return CSteamID(std::stoull(oIt3->second.asString)); } catch (...) {}
                        }
                    }
                    // P1.a: If a peer has no externalId.numericId, member does not exist for Steam yet until known.
                    // Forbid returning peerId.low as SteamID.
                    return CSteamID();
                }
            }
            std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
            auto it = g_lobbies.find(lID);
            if (it != g_lobbies.end() && !it->second.isInvitePlaceholder && iMember >= 0 && iMember < (int)it->second.members.size()) {
                uint64_t raw = it->second.members[iMember];
                if ((raw >> 32) == 0) return CSteamID(static_cast<uint32_t>(raw & 0xFFFFFFFF), k_EUniversePublic, k_EAccountTypeIndividual);
                return CSteamID(raw);
            }
            return CSteamID();
        }

        virtual const char *GetLobbyData(CSteamID steamIDLobby, const char *pchKey) override {
            if (!pchKey) return "";
            const char* value = GetLobbyDataExact(steamIDLobby, pchKey);
            if (TraceLobbyReads())
                ReFixLog("[LobbyRead] GetLobbyData(%llu, '%s') -> '%s'", steamIDLobby.ConvertToUint64(), pchKey, value);
            return value;
        }

        const char *GetLobbyDataExact(CSteamID steamIDLobby, const char *pchKey) {
            if (!pchKey) return "";
            const uint64_t lID = steamIDLobby.ConvertToUint64();
            const auto view = LobbyDataView(lID);
            auto returnCached = [](const std::string& s) -> const char* {
                thread_local char bufs[8][4096];
                thread_local int idx = 0;
                char* buf = bufs[idx];
                idx = (idx + 1) & 7;
                strncpy_s(buf, 4096, s.c_str(), _TRUNCATE);
                return buf;
            };
            for (const auto& [k, v] : view) {
                if (_stricmp(k.c_str(), pchKey) == 0) {
                    return returnCached(v);
                }
            }
            // Serve "id"/"member" fallbacks only to explicit GetLobbyData() callers so LobbyDataView/GetLobbyDataByIndex
            // stays clean for Unreal OnlineSubsystemSteam (which rejects extra untyped keys).
            if (_stricmp(pchKey, "id") == 0) {
                uint64_t targetId = GetLobbyOwner(steamIDLobby).ConvertToUint64();
                if (targetId == 0) targetId = lID;
                if (targetId != 0) return returnCached(std::to_string(targetId));
            } else if (_stricmp(pchKey, "member") == 0) {
                return returnCached("1");
            }
            return "";
        }

        virtual bool SetLobbyData(CSteamID steamIDLobby, const char *pchKey, const char *pchValue) override {
            if (!pchKey) return false;
            uint64_t lID = steamIDLobby.ConvertToUint64();
#if REFIX_STEAM_LINK
            if (refix::overlay::settings::IsOfficialServersActive()) {
                refix::steamlink::OfficialSetLobbyData(lID, pchKey, pchValue);
                {
                    std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
                    LobbyInfo& lob = g_lobbies[lID];
                    lob.id = lID;
                    if (pchValue) lob.data[pchKey] = pchValue;
                    else lob.data.erase(pchKey);
                }
                LobbyDataUpdate_t resp = {};
                resp.m_ulSteamIDLobby = lID;
                resp.m_ulSteamIDMember = lID;
                resp.m_bSuccess = 1;
                PostCallback(LobbyDataUpdate_t::k_iCallback, &resp, sizeof(resp));
                return true;
            }
#endif

            std::string actualValue = pchValue ? pchValue : "";
            if (pchValue && (_stricmp(pchKey, "Port") == 0 || _stricmp(pchKey, "GamePort") == 0 || _stricmp(pchKey, "ServerPort") == 0)) {
                uint16_t origPort = (uint16_t)atoi(pchValue);
                if (origPort != 0) {
                    uint16_t remapped = SteamP2PHook::GetRemappedPort(origPort);
                    if (remapped != 0 && remapped != origPort) {
                        actualValue = std::to_string(remapped);
                        pchValue = actualValue.c_str();
                    }
                }
            }
            if (pchValue && _stricmp(pchKey, "SteamID") == 0) {
                uint64_t gsId = _strtoui64(pchValue, nullptr, 10);
                if (gsId != 0 && gsId != g_localSteamID) {
                    SteamP2PHook::RegisterPeerAlias(gsId, g_localSteamID);
                }
            }

            std::string coreLobbyId = GetCoreLobbyId(lID);
            if (!coreLobbyId.empty()) {
                if (pchValue) {
                    refix::lan::ILanCore::Get().Lobby().SetLobbyData(coreLobbyId, pchKey, refix::lan::AttributeValue(std::string(pchValue)));
                } else {
                    refix::lan::ILanCore::Get().Lobby().DeleteLobbyData(coreLobbyId, pchKey);
                }
            }
            SyncLobbyEndpoints(lID);

            {
                std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
                LobbyInfo& lob = g_lobbies[lID];
                lob.id = lID;
                lob.isInvitePlaceholder = false;
                if (pchValue) lob.data[pchKey] = pchValue;
                else lob.data.erase(pchKey);
                if (HasEosShadowMarker(lob.data)) {
                    lob.isEosShadow = true;
                    if (g_activeLobbyID.load() == lID) {
                        const uint64_t nativeLobby = FindPreferredLobbyLocked(lID);
                        if (nativeLobby != 0 && !IsEosShadowLobbyLocked(nativeLobby)) {
                            g_activeLobbyID.store(nativeLobby);
                        }
                    }
                }
            }

            LobbyDataUpdate_t resp = {};
            resp.m_ulSteamIDLobby = lID;
            resp.m_ulSteamIDMember = lID;
            resp.m_bSuccess = 1;
            PostCallback(LobbyDataUpdate_t::k_iCallback, &resp, sizeof(resp));

            // Sync metadata to LAN if host (FIND-07)
            if (IsLegacyFallbackActive()) {
                std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
                auto it = g_lobbies.find(lID);
                if (it != g_lobbies.end() && it->second.owner == g_localSteamID) {
                    std::stringstream ss;
                    ss << lID << " " << it->second.owner << " " << it->second.maxMembers << " " << g_personaName;
                    for (const auto& kv : it->second.data) {
                        ss << "\n" << kv.first << "=" << kv.second;
                    }
                    std::string meta = ss.str();
                    BroadcastNetPacket(2, meta.c_str(), meta.size());
                }
            }

            ReFixLog("[UnrealSteam] SetLobbyData: Lobby %llu, '%s' = '%s'", lID, pchKey, pchValue ? pchValue : "");
            return true;
        }

        // REFIX_LOG_VERBOSE=1 traces what a lobby browser reads, to see why it hides a lobby it was given.
        static bool TraceLobbyReads() {
            static const bool on = []() {
                char v[8] = {};
                return GetEnvironmentVariableA("REFIX_LOG_VERBOSE", v, sizeof(v)) > 0 && v[0] == '1';
            }();
            return on;
        }

        // Discovers GameServer SteamID, sets up alias and WAN endpoint once per lobby update.
        static void SyncLobbyEndpoints(uint64_t lID) {
            std::string coreLobbyId = GetCoreLobbyId(lID);
            uint64_t ownerSteamId = 0;
            std::optional<refix::lan::LobbyRecord> recOpt;
            if (!coreLobbyId.empty()) {
                recOpt = refix::lan::ILanCore::Get().Lobby().GetLobby(coreLobbyId);
                if (recOpt) {
                    auto pInfo = refix::lan::ILanCore::Get().Peers().FindByPeerId(recOpt->ownerPeerId);
                    if (pInfo && pInfo->externalId.numericId != 0) {
                        ownerSteamId = pInfo->externalId.numericId;
                    }
                }
            }

            std::map<std::string, std::string> lobbyData;
            {
                std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
                auto it = g_lobbies.find(lID);
                if (it != g_lobbies.end()) {
                    if (ownerSteamId == 0) ownerSteamId = it->second.owner;
                    lobbyData = it->second.data;
                }
            }

            if (ownerSteamId != 0 && ownerSteamId != g_localSteamID) {
                // 1. Discover GameServer SteamID and bind strictly UNIDIRECTIONAL alias (GameServerID -> OwnerUserID)
                for (const auto& [k, v] : lobbyData) {
                    if (_stricmp(k.c_str(), "SteamID") == 0 || _stricmp(k.c_str(), "GameServerSteamID") == 0) {
                        uint64_t gsId = _strtoui64(v.c_str(), nullptr, 10);
                        if (gsId != 0 && gsId != ownerSteamId) {
                            SteamP2PHook::RegisterPeerAlias(gsId, ownerSteamId);
                        }
                    }
                }
                if (recOpt) {
                    auto itGs = recOpt->attributes.find("__refix_gs_steamid");
                    if (itGs != recOpt->attributes.end()) {
                        uint64_t gsId = _strtoui64(itGs->second.asString.c_str(), nullptr, 10);
                        if (gsId != 0 && gsId != ownerSteamId) {
                            SteamP2PHook::RegisterPeerAlias(gsId, ownerSteamId);
                        }
                    }
                    for (const auto& [k, v] : recOpt->attributes) {
                        if (_stricmp(k.c_str(), "SteamID") == 0 || _stricmp(k.c_str(), "GameServerSteamID") == 0) {
                            uint64_t gsId = _strtoui64(v.asString.c_str(), nullptr, 10);
                            if (gsId != 0 && gsId != ownerSteamId) {
                                SteamP2PHook::RegisterPeerAlias(gsId, ownerSteamId);
                            }
                        }
                    }
                }

                // 2. Discover WAN IP and register
                for (const auto& [k, v] : lobbyData) {
                    if (_stricmp(k.c_str(), "IP") == 0 || _stricmp(k.c_str(), "ServerIP") == 0 ||
                        _stricmp(k.c_str(), "ConnectIP") == 0 || _stricmp(k.c_str(), "HostIP") == 0) {
                        if (!v.empty()) {
                            SteamP2PHook::RegisterWanEndpoint(ownerSteamId, v.c_str(), 0);
                        }
                    }
                }
                if (recOpt) {
                    for (const auto& [k, v] : recOpt->attributes) {
                        if (_stricmp(k.c_str(), "IP") == 0 || _stricmp(k.c_str(), "ServerIP") == 0 ||
                            _stricmp(k.c_str(), "ConnectIP") == 0 || _stricmp(k.c_str(), "HostIP") == 0) {
                            if (!v.asString.empty()) {
                                SteamP2PHook::RegisterWanEndpoint(ownerSteamId, v.asString.c_str(), 0);
                            }
                        }
                    }
                }
            }
        }

        // All data of a lobby, local or found on the LAN. Source's lobby browser (Left 4 Dead) reads
        // search results by index; with only the local table a remote lobby had no data and was hidden.
        static std::map<std::string, std::string> LobbyDataView(uint64_t lID) {
            std::map<std::string, std::string> view;
#if REFIX_STEAM_LINK
            if (refix::overlay::settings::IsOfficialServersActive()) {
                std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
                auto it = g_lobbies.find(lID);
                if (it != g_lobbies.end()) view = it->second.data;
                return view;
            }
#endif
            std::string coreLobbyId = GetCoreLobbyId(lID);
            uint64_t ownerSteamId = 0;
            std::optional<refix::lan::LobbyRecord> recOpt;
            if (!coreLobbyId.empty()) {
                recOpt = refix::lan::ILanCore::Get().Lobby().GetLobby(coreLobbyId);
                if (recOpt) {
                    for (const auto& [k, v] : recOpt->attributes) {
                        if (k.rfind("__", 0) != 0) view[k] = v.asString; // "__" keys are ReFix bookkeeping
                    }
                    auto pInfo = refix::lan::ILanCore::Get().Peers().FindByPeerId(recOpt->ownerPeerId);
                    if (pInfo && pInfo->externalId.numericId != 0) {
                        ownerSteamId = pInfo->externalId.numericId;
                    }
                }
            }

            {
                std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
                auto it = g_lobbies.find(lID);
                if (it != g_lobbies.end()) {
                    if (ownerSteamId == 0) ownerSteamId = it->second.owner;
                    for (const auto& [k, v] : it->second.data) {
                        if (k.rfind("__", 0) != 0) view[k] = v;
                    }
                }
            }

            // Post-merge unified generic rewriting for view
            if (ownerSteamId != 0 && ownerSteamId != g_localSteamID) {
                // Determine target IP: loopback (same machine) vs LAN vs P2P
                bool isSameMachine = SteamP2PHook::IsLocalMachine(ownerSteamId);
                std::string endpointIp;
                if (recOpt) {
                    if (recOpt->hostEndpoint.IsValid()) endpointIp = recOpt->hostEndpoint.ToIpString();
                    auto pInfo = refix::lan::ILanCore::Get().Peers().FindByPeerId(recOpt->ownerPeerId);
                    if (endpointIp.empty() && pInfo.has_value() && pInfo->endpoint.IsValid()) {
                        endpointIp = pInfo->endpoint.ToIpString();
                    }
                    if (recOpt->hostEndpoint.ipv4 == 0x7F000001) isSameMachine = true;
                    if (pInfo.has_value()) {
                        if (pInfo->endpoint.ipv4 == 0x7F000001 ||
                            pInfo->machineId == refix::lan::ILanCore::Get().Identity().GetMachineId() ||
                            (refix::lan::ILanCore::Get().Transport().GetLocalDataEndpoint().ipv4 != 0 &&
                             pInfo->endpoint.ipv4 == refix::lan::ILanCore::Get().Transport().GetLocalDataEndpoint().ipv4)) {
                            isSameMachine = true;
                        }
                    }
                }
                if (isSameMachine) {
                    endpointIp = "127.0.0.1";
                }

                // Rewrite IP and Port in view
                for (auto& [k, v] : view) {
                    if (_stricmp(k.c_str(), "IP") == 0 || _stricmp(k.c_str(), "ServerIP") == 0 ||
                        _stricmp(k.c_str(), "ConnectIP") == 0 || _stricmp(k.c_str(), "HostIP") == 0) {
                        if (!endpointIp.empty()) {
                            v = endpointIp;
                        }
                    } else if (_stricmp(k.c_str(), "Port") == 0 || _stricmp(k.c_str(), "GamePort") == 0 ||
                               _stricmp(k.c_str(), "ServerPort") == 0) {
                        uint16_t origPort = (uint16_t)atoi(v.c_str());
                        if (origPort != 0) {
                            uint16_t remapped = SteamP2PHook::GetRemappedPort(origPort);
                            if (remapped != 0 && remapped != origPort) {
                                v = std::to_string(remapped);
                            }
                        }
                    }
                }
            }
            return view;
        }

        virtual int GetLobbyDataCount(CSteamID steamIDLobby) override {
            uint64_t lID = steamIDLobby.ConvertToUint64();
            SyncLobbyEndpoints(lID);
            const int count = (int)LobbyDataView(lID).size();
            if (TraceLobbyReads()) ReFixLog("[LobbyRead] GetLobbyDataCount(%llu) -> %d", lID, count);
            return count;
        }

        virtual bool GetLobbyDataByIndex(CSteamID steamIDLobby, int iLobbyData, char *pchKey, int cchKeyBufferSize, char *pchValue, int cchValueBufferSize) override {
            const auto view = LobbyDataView(steamIDLobby.ConvertToUint64());
            if (iLobbyData < 0 || iLobbyData >= (int)view.size()) return false;
            auto dIt = view.begin();
            std::advance(dIt, iLobbyData);
            if (pchKey && cchKeyBufferSize > 0) strncpy_s(pchKey, cchKeyBufferSize, dIt->first.c_str(), _TRUNCATE);
            if (pchValue && cchValueBufferSize > 0) strncpy_s(pchValue, cchValueBufferSize, dIt->second.c_str(), _TRUNCATE);
            if (TraceLobbyReads())
                ReFixLog("[LobbyRead] GetLobbyDataByIndex(%llu, %d) -> '%s' = '%s'", steamIDLobby.ConvertToUint64(), iLobbyData,
                         dIt->first.c_str(), dIt->second.c_str());
            return true;
        }

        virtual bool DeleteLobbyData(CSteamID steamIDLobby, const char *pchKey) override {
            return SetLobbyData(steamIDLobby, pchKey, nullptr);
        }

        virtual const char *GetLobbyMemberData(CSteamID steamIDLobby, CSteamID steamIDUser, const char *pchKey) override {
            if (!pchKey) return "";
            std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
            auto it = g_lobbies.find(steamIDLobby.ConvertToUint64());
            if (it != g_lobbies.end()) {
                auto uIt = it->second.memberData.find(steamIDUser.ConvertToUint64());
                if (uIt != it->second.memberData.end()) {
                    auto dIt = uIt->second.find(pchKey);
                    if (dIt != uIt->second.end()) {
                        thread_local char buf[16384];
                        std::string val = dIt->second;
                        if (steamIDUser.ConvertToUint64() != g_localSteamID) {
                            if (_stricmp(pchKey, "IP") == 0 || _stricmp(pchKey, "ServerIP") == 0 ||
                                _stricmp(pchKey, "ConnectIP") == 0 || _stricmp(pchKey, "HostIP") == 0) {
                                if (!val.empty()) SteamP2PHook::RegisterWanEndpoint(steamIDUser.ConvertToUint64(), val.c_str(), 0);
                                if (SteamP2PHook::IsLocalMachine(steamIDUser.ConvertToUint64())) {
                                    val = "127.0.0.1";
                                }
                            } else if (_stricmp(pchKey, "Port") == 0 || _stricmp(pchKey, "GamePort") == 0 ||
                                       _stricmp(pchKey, "ServerPort") == 0) {
                                uint16_t origPort = (uint16_t)atoi(val.c_str());
                                if (origPort != 0) {
                                    uint16_t remapped = SteamP2PHook::GetRemappedPort(origPort);
                                    if (remapped != 0 && remapped != origPort) {
                                        val = std::to_string(remapped);
                                    }
                                }
                            }
                        }
                        strncpy_s(buf, sizeof(buf), val.c_str(), _TRUNCATE);
                        return buf;
                    }
                }
            }
            return "";
        }

        virtual void SetLobbyMemberData(CSteamID steamIDLobby, const char *pchKey, const char *pchValue) override {
            if (!pchKey) return;
            uint64_t lID = steamIDLobby.ConvertToUint64();
            {
                std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
                LobbyInfo& lob = g_lobbies[lID];
                if (pchValue) lob.memberData[g_localSteamID][pchKey] = pchValue;
                else lob.memberData[g_localSteamID].erase(pchKey);
            }
            LobbyDataUpdate_t resp = {};
            resp.m_ulSteamIDLobby = lID;
            resp.m_ulSteamIDMember = g_localSteamID;
            resp.m_bSuccess = 1;
            PostCallback(LobbyDataUpdate_t::k_iCallback, &resp, sizeof(resp));
        }

        virtual bool SendLobbyChatMsg(CSteamID steamIDLobby, const void *pvMsgBody, int cubMsgBody) override {
            return SendLobbyChat(steamIDLobby.ConvertToUint64(), pvMsgBody, cubMsgBody);
        }

        virtual int GetLobbyChatEntry(CSteamID steamIDLobby, int iChatID, CSteamID *pSteamIDUser, void *pvData, int cubData, EChatEntryType *peChatEntryType) override {
            std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
            auto it = g_lobbyChat.find(steamIDLobby.ConvertToUint64());
            if (it == g_lobbyChat.end() || iChatID < 0 || iChatID >= (int)it->second.size()) return 0;
            const auto& e = it->second[iChatID];
            if (pSteamIDUser) *pSteamIDUser = CSteamID(e.sender);
            if (peChatEntryType) *peChatEntryType = (EChatEntryType)e.type;
            const int n = (std::min)(cubData, (int)e.data.size());
            if (pvData && n > 0) memcpy(pvData, e.data.data(), (size_t)n);
            return n;
        }

        virtual bool RequestLobbyData(CSteamID steamIDLobby) override {
            uint64_t lID = steamIDLobby.ConvertToUint64();
            if (lID == 0) return false;
#if REFIX_STEAM_LINK
            if (refix::overlay::settings::IsOfficialServersActive()) {
                refix::steamlink::OfficialRequestLobbyData(lID);
                return true;
            }
#endif

            auto rec = FindLanCoreLobbyBySteamId(lID);
            if (rec) {
                ApplyLanCoreLobbyRecord(lID, *rec);
                LobbyDataUpdate_t resp = {};
                resp.m_ulSteamIDLobby = lID;
                resp.m_ulSteamIDMember = lID;
                resp.m_bSuccess = 1;
                PostCallback(LobbyDataUpdate_t::k_iCallback, &resp, sizeof(resp));
                return true;
            }

            bool hasRealLocalData = false;
            {
                std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
                auto it = g_lobbies.find(lID);
                // Ignore PreseedInviteLobby placeholders so UE does not read empty keys as a completed lookup.
                hasRealLocalData = (it != g_lobbies.end() && !it->second.isInvitePlaceholder);
            }
            if (hasRealLocalData) {
                LobbyDataUpdate_t resp = {};
                resp.m_ulSteamIDLobby = lID;
                resp.m_ulSteamIDMember = lID;
                resp.m_bSuccess = 1;
                PostCallback(LobbyDataUpdate_t::k_iCallback, &resp, sizeof(resp));
                return true;
            }

            if (g_transportMode.load() == TransportMode::Canonical) {
                refix::lan::ILanCore::Get().Matchmaking().RefreshLobbyList();
                refix::lan::ILanCore::Get().Discovery().BroadcastQuery();
            } else if (IsLegacyFallbackActive()) {
                BroadcastNetPacket(3, nullptr, 0);
            }

            {
                std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
                bool alreadyQueued = false;
                for (const auto& req : g_pendingLobbyDataRequests) {
                    if (req.lobbyId == lID) {
                        alreadyQueued = true;
                        break;
                    }
                }
                if (!alreadyQueued) {
                    auto now = std::chrono::steady_clock::now();
                    g_pendingLobbyDataRequests.push_back({ lID, now, now });
                }
            }
            return true;
        }

        virtual void SetLobbyGameServer(CSteamID steamIDLobby, uint32 unGameServerIP, uint16 unGameServerPort, CSteamID steamIDGameServer) override {
            uint64_t lID = steamIDLobby.ConvertToUint64();
            {
                std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
                LobbyInfo& lob = g_lobbies[lID];
                lob.gameServerIP = unGameServerIP;
                lob.gameServerPort = unGameServerPort;
                lob.gameServerSteamID = steamIDGameServer.ConvertToUint64();
            }
#if REFIX_STEAM_LINK
            if (refix::overlay::settings::IsOfficialServersActive()) {
                refix::steamlink::OfficialSetLobbyGameServer(lID, unGameServerIP, unGameServerPort, steamIDGameServer.ConvertToUint64());
                return;
            }
#endif
            // Members on other machines read it through GetLobbyGameServer: Valheim lists a lobby only
            // when it names its game server, so a local-only copy hid every LAN world.
            std::string coreLobbyId = GetCoreLobbyId(lID);
            if (!coreLobbyId.empty()) {
                auto& lobbies = refix::lan::ILanCore::Get().Lobby();
                lobbies.SetLobbyData(coreLobbyId, "__gs_ip", refix::lan::AttributeValue(std::to_string(unGameServerIP)));
                lobbies.SetLobbyData(coreLobbyId, "__gs_port", refix::lan::AttributeValue(std::to_string(unGameServerPort)));
                lobbies.SetLobbyData(coreLobbyId, "__gs_id", refix::lan::AttributeValue(std::to_string(steamIDGameServer.ConvertToUint64())));
            }

            LobbyGameCreated_t lgc = {};
            lgc.m_ulSteamIDLobby = lID;
            lgc.m_ulSteamIDGameServer = steamIDGameServer.ConvertToUint64();
            lgc.m_unIP = unGameServerIP;
            lgc.m_usPort = unGameServerPort;
            PostCallback(LobbyGameCreated_t::k_iCallback, &lgc, sizeof(lgc));
        }

        virtual bool GetLobbyGameServer(CSteamID steamIDLobby, uint32 *punGameServerIP, uint16 *punGameServerPort, CSteamID *psteamIDGameServer) override {
            {
                std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
                auto it = g_lobbies.find(steamIDLobby.ConvertToUint64());
                // A P2P host registers only its SteamID (IP and port 0), which is still a game server.
                if (it != g_lobbies.end() && (it->second.gameServerIP != 0 || it->second.gameServerPort != 0 || it->second.gameServerSteamID != 0)) {
                    if (punGameServerIP) *punGameServerIP = it->second.gameServerIP;
                    if (punGameServerPort) *punGameServerPort = it->second.gameServerPort;
                    if (psteamIDGameServer) *psteamIDGameServer = CSteamID(it->second.gameServerSteamID);
                    return true;
                }
            }
#if REFIX_STEAM_LINK
            if (refix::overlay::settings::IsOfficialServersActive()) return false;
#endif
            std::string coreLobbyId = GetCoreLobbyId(steamIDLobby.ConvertToUint64());
            if (coreLobbyId.empty()) return false;
            auto rec = refix::lan::ILanCore::Get().Lobby().GetLobby(coreLobbyId);
            if (!rec) return false;
            auto attr = [&](const char* key) -> uint64_t {
                auto a = rec->attributes.find(key);
                return a == rec->attributes.end() ? 0 : _strtoui64(a->second.asString.c_str(), nullptr, 10);
            };
            const uint64_t gsId = attr("__gs_id");
            const uint64_t gsPort = attr("__gs_port");
            if (gsId == 0 && gsPort == 0) return false;
            if (punGameServerIP) *punGameServerIP = (uint32)attr("__gs_ip");
            if (punGameServerPort) *punGameServerPort = (uint16)gsPort;
            if (psteamIDGameServer) *psteamIDGameServer = CSteamID(gsId);
            if (TraceLobbyReads()) ReFixLog("[LobbyRead] GetLobbyGameServer(%llu) -> id=%llu port=%llu", steamIDLobby.ConvertToUint64(), gsId, gsPort);
            return true;
        }

        virtual bool SetLobbyMemberLimit(CSteamID steamIDLobby, int cMaxMembers) override {
            uint64_t lID = steamIDLobby.ConvertToUint64();
#if REFIX_STEAM_LINK
            if (refix::overlay::settings::IsOfficialServersActive()) {
                {
                    std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
                    g_lobbies[lID].maxMembers = cMaxMembers;
                }
                refix::steamlink::OfficialSetLobbyMemberLimit(lID, cMaxMembers);
                return true;
            }
#endif
            int effectiveLimit = (cMaxMembers >= 10) ? cMaxMembers : 10;
            {
                std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
                g_lobbies[lID].maxMembers = effectiveLimit;
            }
            std::string coreId = GetCoreLobbyId(lID);
            if (!coreId.empty()) {
                refix::lan::ILanCore::Get().Lobby().SetMaxMembers(coreId, (uint32_t)effectiveLimit);
            }
            ReFixLog("[UnrealSteam] SetLobbyMemberLimit: Lobby %llu (coreId='%s') maxMembers set to %d (requested %d)",
                     lID, coreId.c_str(), effectiveLimit, cMaxMembers);
            return true;
        }

        virtual int GetLobbyMemberLimit(CSteamID steamIDLobby) override {
            int limit = 0;
            {
                std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
                auto it = g_lobbies.find(steamIDLobby.ConvertToUint64());
                if (it != g_lobbies.end()) limit = it->second.maxMembers;
            }
            if (limit <= 0) {
                std::string coreId = GetCoreLobbyId(steamIDLobby.ConvertToUint64());
                if (!coreId.empty()) {
                    auto rec = refix::lan::ILanCore::Get().Lobby().GetLobby(coreId);
                    if (rec && rec->maxMembers > 0) limit = (int)rec->maxMembers;
                }
            }
            if (limit <= 0) limit = 8;
            if (TraceLobbyReads()) ReFixLog("[LobbyRead] GetLobbyMemberLimit(%llu) -> %d", steamIDLobby.ConvertToUint64(), limit);
            return limit;
        }

        virtual bool SetLobbyType(CSteamID steamIDLobby, ELobbyType eLobbyType) override {
            const uint64_t lID = steamIDLobby.ConvertToUint64();
            {
                std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
                g_lobbies[lID].type = eLobbyType;
            }
#if REFIX_STEAM_LINK
            if (refix::overlay::settings::IsOfficialServersActive()) {
                refix::steamlink::OfficialSetLobbyType(lID, (int)eLobbyType);
                return true;
            }
#endif
            std::string coreLobbyId = GetCoreLobbyId(lID);
            if (!coreLobbyId.empty()) {
                refix::lan::LobbyPermissionLevel perm = refix::lan::LobbyPermissionLevel::PublicAdvertised;
                if (eLobbyType == k_ELobbyTypePrivate) perm = refix::lan::LobbyPermissionLevel::InviteOnly;
                else if (eLobbyType == k_ELobbyTypeFriendsOnly) perm = refix::lan::LobbyPermissionLevel::FriendsOnly;
                refix::lan::ILanCore::Get().Lobby().SetPermission(coreLobbyId, perm);
            }
            return true;
        }

        virtual bool SetLobbyJoinable(CSteamID steamIDLobby, bool bLobbyJoinable) override {
            uint64_t lID = steamIDLobby.ConvertToUint64();
            g_lobbies[lID].joinable = bLobbyJoinable;
#if REFIX_STEAM_LINK
            if (refix::overlay::settings::IsOfficialServersActive()) {
                refix::steamlink::OfficialSetLobbyJoinable(lID, bLobbyJoinable);
                return true;
            }
#endif
            std::string coreLobbyId = GetCoreLobbyId(lID);
            if (!coreLobbyId.empty()) {
                refix::lan::ILanCore::Get().Lobby().SetJoinable(coreLobbyId, bLobbyJoinable);
            }
            return true;
        }

        virtual CSteamID GetLobbyOwner(CSteamID steamIDLobby) override {
            uint64_t lID = steamIDLobby.ConvertToUint64();
#if REFIX_STEAM_LINK
            if (refix::overlay::settings::IsOfficialServersActive()) {
                std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
                auto it = g_lobbies.find(lID);
                if (it != g_lobbies.end() && it->second.owner != 0) return CSteamID(it->second.owner);
                return CSteamID((uint64)0);
            }
#endif
            std::string coreLobbyId = GetCoreLobbyId(lID);
            if (!coreLobbyId.empty()) {
                auto rec = refix::lan::ILanCore::Get().Lobby().GetLobby(coreLobbyId);
                if (rec) {
                    if (rec->ownerPeerId == refix::lan::ILanCore::Get().Identity().GetLocalPeerId()) {
                        return CSteamID(g_localSteamID);
                    }
                    auto pInfo = refix::lan::ILanCore::Get().Peers().FindByPeerId(rec->ownerPeerId);
                    if (pInfo && pInfo->externalId.numericId != 0) {
                        return CSteamID(pInfo->externalId.numericId);
                    }
                    auto itOwnerAttr = rec->attributes.find("__steam_owner");
                    if (itOwnerAttr != rec->attributes.end() && !itOwnerAttr->second.asString.empty()) {
                        uint64_t sId = _strtoui64(itOwnerAttr->second.asString.c_str(), nullptr, 10);
                        if (sId != 0) return CSteamID(sId);
                    }
                    auto itHostAddr = rec->attributes.find("HostAddress");
                    if (itHostAddr != rec->attributes.end() && !itHostAddr->second.asString.empty()) {
                        uint64_t sId = _strtoui64(itHostAddr->second.asString.c_str(), nullptr, 10);
                        if (sId != 0) return CSteamID(sId);
                    }
                    if (rec->ownerPeerId.low != 0) {
                        return CSteamID(static_cast<uint32_t>(rec->ownerPeerId.low & 0xFFFFFFFF), k_EUniversePublic, k_EAccountTypeIndividual);
                    }
                }
            }
            std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
            auto it = g_lobbies.find(lID);
            if (it != g_lobbies.end() && it->second.owner != 0) {
                uint64_t raw = it->second.owner;
                if ((raw >> 32) == 0) return CSteamID(static_cast<uint32_t>(raw & 0xFFFFFFFF), k_EUniversePublic, k_EAccountTypeIndividual);
                return CSteamID(raw);
            }
            return CSteamID();
        }

        virtual bool SetLobbyOwner(CSteamID steamIDLobby, CSteamID steamIDNewOwner) override {
            g_lobbies[steamIDLobby.ConvertToUint64()].owner = steamIDNewOwner.ConvertToUint64();
#if REFIX_STEAM_LINK
            if (refix::overlay::settings::IsOfficialServersActive()) {
                refix::steamlink::OfficialSetLobbyOwner(steamIDLobby.ConvertToUint64(), steamIDNewOwner.ConvertToUint64());
            }
#endif
            return true;
        }

        virtual CSteamID GetLobbyByIndex(int iLobby) override {
            std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
            if (!g_lastMatchmakingResults.empty()) {
                if (iLobby >= 0 && iLobby < (int)g_lastMatchmakingResults.size()) {
                    if (TraceLobbyReads()) ReFixLog("[LobbyRead] GetLobbyByIndex(%d) -> %llu", iLobby, g_lastMatchmakingResults[iLobby]);
                    return CSteamID(g_lastMatchmakingResults[iLobby]);
                }
                return CSteamID((uint64)0);
            }
#if REFIX_STEAM_LINK
            if (refix::overlay::settings::IsOfficialServersActive()) return CSteamID((uint64)0);
#endif
            int idx = 0;
            for (const auto& pair : g_lobbies) {
                if (idx == iLobby) return CSteamID(pair.first);
                idx++;
            }
            return CSteamID((uint64)0);
        }
        virtual bool SetLinkedLobby(CSteamID steamIDLobby, CSteamID steamIDLobbyDependent) override { return true; }
    };
    static CSteamMatchmakingEmu g_steamMatchmakingInstance;

    // --- ISteamMatchmakingServers ---
    class CSteamMatchmakingServersEmu : public ISteamMatchmakingServers {
    private:
        struct ServerQuery {
            HServerListRequest handle = 0;
            AppId_t appId = 0;
            ISteamMatchmakingServerListResponse* response = nullptr;
            std::vector<gameserveritem_t> servers;
        };
        std::map<HServerListRequest, ServerQuery> m_queries;
        std::recursive_mutex m_queryMutex;
        uint64_t m_nextHandle = 100;

        HServerListRequest StartServerListQuery(AppId_t iApp, ISteamMatchmakingServerListResponse* pResponse) {
            std::lock_guard<std::recursive_mutex> lock(m_queryMutex);
            HServerListRequest hReq = (HServerListRequest)(++m_nextHandle);
            ServerQuery q;
            q.handle = hReq;
            q.appId = iApp ? iApp : g_appID;
            q.response = pResponse;

            // 1. Collect from ILanCore known lobbies
            try {
                auto lobbies = refix::lan::ILanCore::Get().Lobby().GetAllKnownLobbies();
                for (const auto& lob : lobbies) {
                    gameserveritem_t s;
                    s.m_nAppID = q.appId;
                    s.m_NetAdr.Init(0x7F000001, 27016, 27015);
                    std::string sName = lob.lobbyId;
                    auto itOwner = lob.attributes.find("__steam_owner");
                    if (itOwner != lob.attributes.end() && !itOwner->second.asString.empty()) {
                        uint64_t ownerId = strtoull(itOwner->second.asString.c_str(), nullptr, 10);
                        if (ownerId) s.m_steamID = CSteamID(ownerId);
                    }
                    auto itName = lob.attributes.find("name");
                    if (itName != lob.attributes.end() && !itName->second.asString.empty()) {
                        sName = itName->second.asString;
                    }
                    s.SetName(sName.c_str());
                    s.m_nPlayers = (int)lob.members.size();
                    s.m_nMaxPlayers = (int)lob.maxMembers;
                    s.m_nPing = 15;
                    s.m_bHadSuccessfulResponse = true;
                    s.m_bDoNotRefresh = false;
                    q.servers.push_back(s);
                }
            } catch (...) {}

            // 2. Collect from friends rich presence (Party Animals / generic LAN rooms)
            int friendCount = g_steamFriendsInstance.GetFriendCount(k_EFriendFlagImmediate);
            for (int i = 0; i < friendCount; i++) {
                CSteamID fid = g_steamFriendsInstance.GetFriendByIndex(i, k_EFriendFlagImmediate);
                const char* val = g_steamFriendsInstance.GetFriendRichPresence(fid, "refix_pa_room");
                if (val && *val) {
                    bool found = false;
                    for (const auto& existing : q.servers) {
                        if (existing.m_steamID == fid) { found = true; break; }
                    }
                    if (!found) {
                        gameserveritem_t s;
                        s.m_nAppID = q.appId;
                        s.m_NetAdr.Init(0x7F000001, 27016, 27015);
                        s.m_steamID = fid;
                        s.SetName(val);
                        s.m_nPlayers = 1;
                        s.m_nMaxPlayers = 8;
                        s.m_nPing = 20;
                        s.m_bHadSuccessfulResponse = true;
                        s.m_bDoNotRefresh = false;
                        q.servers.push_back(s);
                    }
                }
            }

            m_queries[hReq] = q;

            if (pResponse) {
                std::thread([this, hReq, pResponse]() {
                    WorkerScope ws;
                    std::this_thread::sleep_for(std::chrono::milliseconds(50));
                    if (g_shuttingDown.load(std::memory_order_acquire)) return;
                    std::lock_guard<std::recursive_mutex> lock(m_queryMutex);
                    auto it = m_queries.find(hReq);
                    if (it == m_queries.end() || it->second.response != pResponse) return;
                    for (size_t i = 0; i < it->second.servers.size(); i++) {
                        pResponse->ServerResponded(hReq, (int)i);
                    }
                    pResponse->RefreshComplete(hReq, it->second.servers.empty() ?
                        EMatchMakingServerResponse::eNoServersListedOnMasterServer :
                        EMatchMakingServerResponse::eServerResponded);
                }).detach();
            }

            ReFixLog("[UnrealSteam] MatchmakingServers query %p completed: %zu server(s) reported", (void*)hReq, q.servers.size());
            return hReq;
        }

    public:
        virtual HServerListRequest RequestInternetServerList(AppId_t iApp, MatchMakingKeyValuePair_t **ppchFilters, uint32 nFilters, ISteamMatchmakingServerListResponse *pRequestServersResponse) override {
            return StartServerListQuery(iApp, pRequestServersResponse);
        }
        virtual HServerListRequest RequestLANServerList(AppId_t iApp, ISteamMatchmakingServerListResponse *pRequestServersResponse) override {
            return StartServerListQuery(iApp, pRequestServersResponse);
        }
        virtual HServerListRequest RequestFriendsServerList(AppId_t iApp, MatchMakingKeyValuePair_t **ppchFilters, uint32 nFilters, ISteamMatchmakingServerListResponse *pRequestServersResponse) override {
            return StartServerListQuery(iApp, pRequestServersResponse);
        }
        virtual HServerListRequest RequestFavoritesServerList(AppId_t iApp, MatchMakingKeyValuePair_t **ppchFilters, uint32 nFilters, ISteamMatchmakingServerListResponse *pRequestServersResponse) override {
            return StartServerListQuery(iApp, pRequestServersResponse);
        }
        virtual HServerListRequest RequestHistoryServerList(AppId_t iApp, MatchMakingKeyValuePair_t **ppchFilters, uint32 nFilters, ISteamMatchmakingServerListResponse *pRequestServersResponse) override {
            return StartServerListQuery(iApp, pRequestServersResponse);
        }
        virtual HServerListRequest RequestSpectatorServerList(AppId_t iApp, MatchMakingKeyValuePair_t **ppchFilters, uint32 nFilters, ISteamMatchmakingServerListResponse *pRequestServersResponse) override {
            return StartServerListQuery(iApp, pRequestServersResponse);
        }
        virtual void ReleaseRequest(HServerListRequest hServerListRequest) override {
            std::lock_guard<std::recursive_mutex> lock(m_queryMutex);
            m_queries.erase(hServerListRequest);
        }
        virtual gameserveritem_t *GetServerDetails(HServerListRequest hRequest, int iServer) override {
            std::lock_guard<std::recursive_mutex> lock(m_queryMutex);
            auto it = m_queries.find(hRequest);
            if (it != m_queries.end() && iServer >= 0 && iServer < (int)it->second.servers.size()) {
                return &it->second.servers[iServer];
            }
            return nullptr;
        }
        virtual void CancelQuery(HServerListRequest hRequest) override {
            ReleaseRequest(hRequest);
        }
        virtual void RefreshQuery(HServerListRequest hRequest) override {}
        virtual bool IsRefreshing(HServerListRequest hRequest) override { return false; }
        virtual int GetServerCount(HServerListRequest hRequest) override {
            std::lock_guard<std::recursive_mutex> lock(m_queryMutex);
            auto it = m_queries.find(hRequest);
            return (it != m_queries.end()) ? (int)it->second.servers.size() : 0;
        }
        virtual void RefreshServer(HServerListRequest hRequest, int iServer) override {}
        virtual HServerQuery PingServer(uint32 unIP, uint16 usPort, ISteamMatchmakingPingResponse *pRequestServersResponse) override { return 1; }
        virtual HServerQuery PlayerDetails(uint32 unIP, uint16 usPort, ISteamMatchmakingPlayersResponse *pRequestServersResponse) override { return 1; }
        virtual HServerQuery ServerRules(uint32 unIP, uint16 usPort, ISteamMatchmakingRulesResponse *pRequestServersResponse) override { return 1; }
        virtual void CancelServerQuery(HServerQuery hServerQuery) override {}
    };
    static CSteamMatchmakingServersEmu g_steamMatchmakingServersInstance;

    // --- ISteamUserStats ---
    class CSteamUserStatsEmu : public ISteamUserStats {
    private:
        // REFIX_LOG_VERBOSE=1: which stats/achievement calls a game makes (and so what it waits for).
        static void TraceStats(const char* method, const char* name) {
            static const bool on = []() {
                char v[8] = {};
                return GetEnvironmentVariableA("REFIX_LOG_VERBOSE", v, sizeof(v)) > 0 && v[0] == '1';
            }();
            if (on) ReFixLog("[UserStats] %s(%s)", method, name ? name : "");
        }
        // Stats and achievements live in overlay/achievements.cpp (stats.ini of the profile's StatsFolder), with
        // the Steam schema (names, descriptions, rarity) the overlay also shows.
        // Strings handed to the game must outlive the call: interned here, never freed.
        std::mutex m_strMu;
        std::set<std::string> m_strings;
        const char* Intern(const std::string& v) {
            std::lock_guard<std::mutex> lock(m_strMu);
            return m_strings.insert(v).first->c_str();
        }
        void PostStored(const char* pchName, uint32 cur, uint32 max) {
            UserAchievementStored_t resp = {};
            resp.m_nGameID = g_appID;
            resp.m_bGroupAchievement = false;
            strcpy_s(resp.m_rgchAchievementName, sizeof(resp.m_rgchAchievementName), pchName);
            resp.m_nCurProgress = cur;
            resp.m_nMaxProgress = max;
            PostCallback(UserAchievementStored_t::k_iCallback, &resp, sizeof(resp));
        }

    public:
        CSteamUserStatsEmu() = default;
        ~CSteamUserStatsEmu() {
            using FnRtlShutdown = BOOLEAN(NTAPI*)();
            static FnRtlShutdown pShutdown = reinterpret_cast<FnRtlShutdown>(
                GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlDllShutdownInProgress"));
            if (pShutdown && pShutdown()) return;
            Flush();
        }

        void Flush() { refix::overlay::ach::Flush(); }

        bool RequestCurrentStats() { TraceStats("RequestCurrentStats", nullptr);
            UserStatsReceived_t resp = {};
            resp.m_nGameID = g_appID;
            resp.m_eResult = k_EResultOK;
            resp.m_steamIDUser = CSteamID(g_localSteamID);
            PostCallback(UserStatsReceived_t::k_iCallback, &resp, sizeof(resp));
            PostCallResult(UserStatsReceived_t::k_iCallback, &resp, sizeof(resp));
            return true;
        }

        virtual bool GetStat(const char *pchName, int32 *pData) override { TraceStats("GetStat", pchName);
            return refix::overlay::ach::GetStat(pchName, (int32_t*)pData);
        }
        virtual bool GetStat(const char *pchName, float *pData) override { TraceStats("GetStat", pchName);
            return refix::overlay::ach::GetStat(pchName, pData);
        }
        virtual bool SetStat(const char *pchName, int32 nData) override { TraceStats("SetStat", pchName);
            return refix::overlay::ach::SetStat(pchName, (int32_t)nData);
        }
        virtual bool SetStat(const char *pchName, float fData) override { TraceStats("SetStat", pchName);
            return refix::overlay::ach::SetStat(pchName, fData);
        }

        virtual bool UpdateAvgRateStat(const char *pchName, float flCountThisSession, double dSessionLength) override { TraceStats("UpdateAvgRateStat", pchName); return true; }

        virtual bool GetAchievement(const char *pchName, bool *pbAchieved) override { TraceStats("GetAchievement", pchName);
            return refix::overlay::ach::GetAchievement(pchName, pbAchieved, nullptr);
        }

        virtual bool SetAchievement(const char *pchName) override { TraceStats("SetAchievement", pchName);
            if (!pchName) return false;
            if (refix::overlay::ach::SetAchievement(pchName)) ReFixLog("[UnrealSteam] SetAchievement: Unlocked '%s'", pchName);
            PostStored(pchName, 0, 0);
            return true;
        }

        virtual bool ClearAchievement(const char *pchName) override { TraceStats("ClearAchievement", pchName);
            return refix::overlay::ach::ClearAchievement(pchName);
        }

        virtual bool GetAchievementAndUnlockTime(const char *pchName, bool *pbAchieved, uint32 *punUnlockTime) override { TraceStats("GetAchievementAndUnlockTime", pchName);
            uint32_t t = 0;
            if (!refix::overlay::ach::GetAchievement(pchName, pbAchieved, &t)) return false;
            if (punUnlockTime) *punUnlockTime = t;
            return true;
        }

        virtual bool StoreStats() override { TraceStats("StoreStats", nullptr);
            refix::overlay::ach::Store();
            UserStatsStored_t resp = {};
            resp.m_nGameID = g_appID;
            resp.m_eResult = k_EResultOK;
            PostCallback(UserStatsStored_t::k_iCallback, &resp, sizeof(resp));
            PostCallResult(UserStatsStored_t::k_iCallback, &resp, sizeof(resp));
            return true;
        }

        virtual int GetAchievementIcon(const char *pchName) override { TraceStats("GetAchievementIcon", pchName); return 0; }
        virtual const char *GetAchievementDisplayAttribute(const char *pchName, const char *pchKey) override { TraceStats("GetAchievementDisplayAttribute", pchName);
            return Intern(refix::overlay::ach::Attribute(pchName, pchKey, g_language.c_str()));
        }
        virtual bool IndicateAchievementProgress(const char *pchName, uint32 nCurProgress, uint32 nMaxProgress) override { TraceStats("IndicateAchievementProgress", pchName);
            if (!refix::overlay::ach::IndicateProgress(pchName, nCurProgress, nMaxProgress)) return false;
            PostStored(pchName, nCurProgress, nMaxProgress);
            return true;
        }
        virtual uint32 GetNumAchievements() override { TraceStats("GetNumAchievements", nullptr); return refix::overlay::ach::Count(); }
        virtual const char *GetAchievementName(uint32 iAchievement) override { TraceStats("GetAchievementName", nullptr);
            return Intern(refix::overlay::ach::NameAt(iAchievement));
        }

        virtual SteamAPICall_t RequestUserStats(CSteamID steamIDUser) override { TraceStats("RequestUserStats", nullptr);
            UserStatsReceived_t resp = {};
            resp.m_nGameID = g_appID;
            resp.m_eResult = k_EResultOK;
            resp.m_steamIDUser = steamIDUser;
            PostCallback(UserStatsReceived_t::k_iCallback, &resp, sizeof(resp));
            return PostCallResult(UserStatsReceived_t::k_iCallback, &resp, sizeof(resp));
        }

        virtual bool GetUserStat(CSteamID steamIDUser, const char *pchName, int32 *pData) override { TraceStats("GetUserStat", pchName); return GetStat(pchName, pData); }
        virtual bool GetUserStat(CSteamID steamIDUser, const char *pchName, float *pData) override { TraceStats("GetUserStat", pchName); return GetStat(pchName, pData); }
        virtual bool GetUserAchievement(CSteamID steamIDUser, const char *pchName, bool *pbAchieved) override { TraceStats("GetUserAchievement", pchName); return GetAchievement(pchName, pbAchieved); }
        virtual bool GetUserAchievementAndUnlockTime(CSteamID steamIDUser, const char *pchName, bool *pbAchieved, uint32 *punUnlockTime) override { TraceStats("GetUserAchievementAndUnlockTime", pchName);
            return GetAchievementAndUnlockTime(pchName, pbAchieved, punUnlockTime);
        }
        virtual bool ResetAllStats(bool bAchievementsToo) override { TraceStats("ResetAllStats", nullptr);
            refix::overlay::ach::ResetAll(bAchievementsToo);
            return true;
        }

        virtual SteamAPICall_t FindOrCreateLeaderboard(const char *pchLeaderboardName, ELeaderboardSortMethod eLeaderboardSortMethod, ELeaderboardDisplayType eLeaderboardDisplayType) override { TraceStats("FindOrCreateLeaderboard", nullptr); return 0; }
        virtual SteamAPICall_t FindLeaderboard(const char *pchLeaderboardName) override { TraceStats("FindLeaderboard", nullptr); return 0; }
        virtual const char *GetLeaderboardName(SteamLeaderboard_t hSteamLeaderboard) override { TraceStats("GetLeaderboardName", nullptr); return ""; }
        virtual int GetLeaderboardEntryCount(SteamLeaderboard_t hSteamLeaderboard) override { TraceStats("GetLeaderboardEntryCount", nullptr); return 0; }
        virtual ELeaderboardSortMethod GetLeaderboardSortMethod(SteamLeaderboard_t hSteamLeaderboard) override { TraceStats("GetLeaderboardSortMethod", nullptr); return k_ELeaderboardSortMethodNone; }
        virtual ELeaderboardDisplayType GetLeaderboardDisplayType(SteamLeaderboard_t hSteamLeaderboard) override { TraceStats("GetLeaderboardDisplayType", nullptr); return k_ELeaderboardDisplayTypeNone; }
        virtual SteamAPICall_t DownloadLeaderboardEntries(SteamLeaderboard_t hSteamLeaderboard, ELeaderboardDataRequest eLeaderboardDataRequest, int nRangeStart, int nRangeEnd) override { TraceStats("DownloadLeaderboardEntries", nullptr); return 0; }
        virtual SteamAPICall_t DownloadLeaderboardEntriesForUsers(SteamLeaderboard_t hSteamLeaderboard, CSteamID *prgUsers, int cUsers) override { TraceStats("DownloadLeaderboardEntriesForUsers", nullptr); return 0; }
        virtual bool GetDownloadedLeaderboardEntry(SteamLeaderboardEntries_t hSteamLeaderboardEntries, int index, LeaderboardEntry_t *pLeaderboardEntry, int32 *pDetails, int cDetailsMax) override { TraceStats("GetDownloadedLeaderboardEntry", nullptr); return false; }
        virtual SteamAPICall_t UploadLeaderboardScore(SteamLeaderboard_t hSteamLeaderboard, ELeaderboardUploadScoreMethod eLeaderboardUploadScoreMethod, int32 nScore, const int32 *pScoreDetails, int cScoreDetailsCount) override { TraceStats("UploadLeaderboardScore", nullptr); return 0; }
        virtual SteamAPICall_t AttachLeaderboardUGC(SteamLeaderboard_t hSteamLeaderboard, UGCHandle_t hUGC) override { TraceStats("AttachLeaderboardUGC", nullptr); return 0; }
        virtual SteamAPICall_t GetNumberOfCurrentPlayers() override { TraceStats("GetNumberOfCurrentPlayers", nullptr);
            NumberOfCurrentPlayers_t resp = {};
            resp.m_bSuccess = 1;
            resp.m_cPlayers = 1;
            return PostCallResult(NumberOfCurrentPlayers_t::k_iCallback, &resp, sizeof(resp));
        }
        virtual SteamAPICall_t RequestGlobalAchievementPercentages() override { TraceStats("RequestGlobalAchievementPercentages", nullptr); return 0; }
        virtual int GetMostAchievedAchievementInfo(char *pchName, uint32 unNameBufLen, float *pflPercent, bool *pbAchieved) override { TraceStats("GetMostAchievedAchievementInfo", nullptr); return -1; }
        virtual int GetNextMostAchievedAchievementInfo(int iIterator, char *pchName, uint32 unNameBufLen, float *pflPercent, bool *pbAchieved) override { TraceStats("GetNextMostAchievedAchievementInfo", nullptr); return -1; }
        virtual bool GetAchievementAchievedPercent(const char *pchName, float *pflPercent) override { TraceStats("GetAchievementAchievedPercent", pchName); return refix::overlay::ach::Percent(pchName, pflPercent); }
        virtual SteamAPICall_t RequestGlobalStats(int nHistoryDays) override { TraceStats("RequestGlobalStats", nullptr); return 0; }
        virtual bool GetGlobalStat(const char *pchStatName, int64 *pData) override { TraceStats("GetGlobalStat", nullptr); return false; }
        virtual bool GetGlobalStat(const char *pchStatName, double *pData) override { TraceStats("GetGlobalStat", nullptr); return false; }
        virtual int32 GetGlobalStatHistory(const char *pchStatName, int64 *pData, uint32 cubData) override { TraceStats("GetGlobalStatHistory", nullptr); return 0; }
        virtual int32 GetGlobalStatHistory(const char *pchStatName, double *pData, uint32 cubData) override { TraceStats("GetGlobalStatHistory", nullptr); return 0; }
        virtual bool GetAchievementProgressLimits(const char *pchName, int32 *pnMinProgress, int32 *pnMaxProgress) override { TraceStats("GetAchievementProgressLimits", pchName); return refix::overlay::ach::ProgressLimits(pchName, (int32_t*)pnMinProgress, (int32_t*)pnMaxProgress); }
        virtual bool GetAchievementProgressLimits(const char *pchName, float *pfMinProgress, float *pfMaxProgress) override { TraceStats("GetAchievementProgressLimits", pchName);
            int32_t lo = 0, hi = 0;
            if (!refix::overlay::ach::ProgressLimits(pchName, &lo, &hi)) return false;
            if (pfMinProgress) *pfMinProgress = (float)lo;
            if (pfMaxProgress) *pfMaxProgress = (float)hi;
            return true;
        }
    };
    static CSteamUserStatsEmu g_steamUserStatsInstance;
    void FlushUserStats() {
        g_steamUserStatsInstance.Flush();
    }
    bool RequestCurrentStats() {
        return g_steamUserStatsInstance.RequestCurrentStats();
    }

    // --- ISteamApps ---
    class CSteamAppsEmu : public ISteamApps {
    public:
        virtual bool BIsSubscribed() override { return true; }
        virtual bool BIsLowViolence() override { return false; }
        virtual bool BIsCybercafe() override { return false; }
        virtual bool BIsVACBanned() override { return false; }
        virtual const char *GetCurrentGameLanguage() override { return g_language.c_str(); }
        virtual const char *GetAvailableGameLanguages() override {
            return "english,spanish,latam,brazilian,portuguese,french,german,italian,russian,japanese,koreana,schinese,tchinese,polish,turkish";
        }
        virtual bool BIsSubscribedApp(AppId_t appID) override { return true; }
        virtual bool BIsDlcInstalled(AppId_t appID) override {
            if (appID == 948680) {
                static int s_hasNsfw = -1;
                if (s_hasNsfw == -1) {
                    char path[MAX_PATH];
                    GetModuleFileNameA(NULL, path, MAX_PATH);
                    char* slash = strrchr(path, '\\');
                    if (slash) *slash = '\0';
                    strcat_s(path, sizeof(path), "\\CrushCrush_Data\\StreamingAssets\\Windows\\cassie\\cassie_nsfw_bdfb642e7c9baee4aa5eee02b2b18c88");
                    s_hasNsfw = (GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES) ? 1 : 0;
                    ReFixLog("[UnrealSteam] NSFW DLC asset check: installed=%d", s_hasNsfw);
                }
                if (!s_hasNsfw) return false;
            }
            if (g_bypassLicenseCheck) return true;
            return (g_unlockedDLCs.find(appID) != g_unlockedDLCs.end());
        }
        virtual uint32 GetEarliestPurchaseUnixTime(AppId_t nAppID) override { return 1; }
        virtual bool BIsSubscribedFromFreeWeekend() override { return false; }
        virtual int GetDLCCount() override { return (int)g_unlockedDLCs.size(); }
        virtual bool BGetDLCDataByIndex(int iDLC, AppId_t *pAppID, bool *pbAvailable, char *pchName, int cchNameBufferSize) override {
            if (iDLC >= 0 && iDLC < (int)g_unlockedDLCs.size()) {
                auto it = g_unlockedDLCs.begin();
                std::advance(it, iDLC);
                if (pAppID) *pAppID = *it;
                if (pbAvailable) *pbAvailable = true;
                if (pchName && cchNameBufferSize > 0) sprintf_s(pchName, cchNameBufferSize, "DLC %u", *it);
                return true;
            }
            return false;
        }
        virtual void InstallDLC(AppId_t nAppID) override {}
        virtual void UninstallDLC(AppId_t nAppID) override {}
        virtual void RequestAppProofOfPurchaseKey(AppId_t nAppID) override {}
        virtual bool GetCurrentBetaName(char *pchName, int cchNameBufferSize) override { return false; }
        virtual bool MarkContentCorrupt(bool bMissingFilesOnly) override { return false; }
        virtual uint32 GetInstalledDepots(AppId_t appID, DepotId_t *pvecDepots, uint32 cMaxDepots) override {
            if (pvecDepots && cMaxDepots > 0) { pvecDepots[0] = appID + 1; return 1; }
            return 0;
        }
        virtual uint32 GetAppInstallDir(AppId_t appID, char *pchFolder, uint32 cchFolderBufferSize) override {
            char exePath[MAX_PATH] = { 0 };
            GetModuleFileNameA(NULL, exePath, MAX_PATH);
            std::string path(exePath);
            size_t pos = path.find_last_of("\\/");
            if (pos != std::string::npos) path = path.substr(0, pos);
            if (pchFolder && cchFolderBufferSize > 0) {
                strcpy_s(pchFolder, cchFolderBufferSize, path.c_str());
                return (uint32)strlen(pchFolder);
            }
            return 0;
        }
        virtual bool BIsAppInstalled(AppId_t appID) override { return true; }
        virtual CSteamID GetAppOwner() override { return CSteamID(g_localSteamID); }
        virtual const char *GetLaunchQueryParam(const char *pchKey) override { return ""; }
        virtual bool GetDlcDownloadProgress(AppId_t nAppID, uint64 *punBytesDownloaded, uint64 *punBytesTotal) override {
            if (punBytesDownloaded) *punBytesDownloaded = 1000;
            if (punBytesTotal) *punBytesTotal = 1000;
            return true;
        }
        virtual int GetAppBuildId() override { return 1000; }
        virtual void RequestAllProofOfPurchaseKeys() override {}
        virtual SteamAPICall_t GetFileDetails(const char *pszFileName) override {
            FileDetailsResult_t resp = {};
            resp.m_eResult = k_EResultOK;
            resp.m_ulFileSize = 1024;
            return PostCallResult(FileDetailsResult_t::k_iCallback, &resp, sizeof(resp));
        }
        virtual int GetLaunchCommandLine(char *pszCommandLine, int cubCommandLine) override {
            const char* cmd = GetCommandLineA();
            if (pszCommandLine && cubCommandLine > 0 && cmd) {
                strcpy_s(pszCommandLine, cubCommandLine, cmd);
                return (int)strlen(pszCommandLine);
            }
            return 0;
        }
        virtual bool BIsSubscribedFromFamilySharing() override { return false; }
        virtual bool BIsTimedTrial(uint32 *punSecondsAllowed, uint32 *punSecondsPlayed) override { return false; }
        virtual bool SetDlcContext(AppId_t nAppID) override { return true; }
        virtual int GetNumBetas(int *pnAvailable, int *pnPrivate) override { if (pnAvailable) *pnAvailable = 0; if (pnPrivate) *pnPrivate = 0; return 0; }
        virtual bool GetBetaInfo(int iBetaIndex, uint32 *punFlags, uint32 *punBuildID, char *pchBetaName, int cchBetaName, char *pchDescription, int cchDescription, uint32 *punInstalledDate) override { return false; }
        virtual bool SetActiveBeta(const char *pchBetaName) override { return true; }
    };
    static CSteamAppsEmu g_steamAppsInstance;

    // --- ISteamNetworking ---
    class CSteamNetworkingEmu : public ISteamNetworking {
    public:
        virtual bool SendP2PPacket(CSteamID steamIDRemote, const void *pubData, uint32 cubData, EP2PSend eP2PSendType, int nChannel = 0) override {
            if (cubData > 0 && !pubData) return false;

            {
                std::lock_guard<std::mutex> lock(g_p2pSessionsMutex);
                g_closedP2PSessions.erase(steamIDRemote.ConvertToUint64());
            }

            // Route through ReFix Universal LAN Core if remote peer is registered
            auto target = ResolvePeerTargetFromSteamId(steamIDRemote.ConvertToUint64());
            if (target.found && target.endpoint.IsValid()) {
                printf("[P2P_ROUTE_LANCORE] Remote=%llu (ResolvedActual=%llu) EP=%s Chan=%d Bytes=%u\n",
                       (unsigned long long)steamIDRemote.ConvertToUint64(),
                       (unsigned long long)target.actualUserSteamId,
                       target.endpoint.ToString().c_str(), (int)nChannel, (unsigned int)cubData);
                fflush(stdout);
                bool reliable = (eP2PSendType == k_EP2PSendReliable || eP2PSendType == k_EP2PSendReliableWithBuffering);
                if (reliable) {
                    return refix::lan::ILanCore::Get().Transport().SendReliable(target.peerId, target.endpoint, (uint8_t)nChannel, pubData, cubData);
                } else {
                    return refix::lan::ILanCore::Get().Transport().SendUnreliable(target.endpoint, (uint8_t)nChannel, pubData, cubData);
                }
            } else {
                printf("[P2P_ROUTE_FALLBACK] Remote=%llu Chan=%d Bytes=%u\n",
                       (unsigned long long)steamIDRemote.ConvertToUint64(), (int)nChannel, (unsigned int)cubData);
                fflush(stdout);
            }

            if (!IsLegacyFallbackActive()) {
                return false;
            }

            // Fallback path: legacy SendLanPacket / BroadcastNetPacket
            std::vector<uint8_t> payload(4 + cubData);
            *(int*)payload.data() = nChannel;
            if (cubData > 0 && pubData) memcpy(payload.data() + 4, pubData, cubData);

            bool hasEndpoint = false;
            {
                std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
                auto it = g_peers.find(steamIDRemote.ConvertToUint64());
                if (it != g_peers.end() && it->second.ip != 0 && it->second.port != 0) {
                    hasEndpoint = true;
                }
            }

            if (hasEndpoint) {
                SendLanPacket(steamIDRemote, 5, payload.data(), payload.size());
            } else {
                BroadcastNetPacket(5, payload.data(), payload.size());
            }
            return true;
        }

        virtual bool IsP2PPacketAvailable(uint32 *pcubMsgSize, int nChannel = 0) override {
            std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
            auto it = g_p2pIncoming.find(nChannel);
            if (it != g_p2pIncoming.end() && !it->second.empty()) {
                if (pcubMsgSize) *pcubMsgSize = (uint32)it->second.front().data.size();
                return true;
            }
            if (pcubMsgSize) *pcubMsgSize = 0;
            return false;
        }

        virtual bool ReadP2PPacket(void *pubDest, uint32 cubDest, uint32 *pcubMsgSize, CSteamID *psteamIDRemote, int nChannel = 0) override {
            std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
            auto it = g_p2pIncoming.find(nChannel);
            if (it != g_p2pIncoming.end() && !it->second.empty()) {
                auto pkt = it->second.front();
                it->second.pop();

                size_t copyLen = (std::min)((size_t)cubDest, pkt.data.size());
                if (pubDest && copyLen > 0) memcpy(pubDest, pkt.data.data(), copyLen);
                if (pcubMsgSize) *pcubMsgSize = (uint32)pkt.data.size();
                if (psteamIDRemote) *psteamIDRemote = CSteamID(pkt.senderID);
                return true;
            }
            return false;
        }

        virtual bool AcceptP2PSessionWithUser(CSteamID steamIDRemote) override {
            std::lock_guard<std::mutex> lock(g_p2pSessionsMutex);
            uint64_t sid = steamIDRemote.ConvertToUint64();
            g_closedP2PSessions.erase(sid);
            g_acceptedP2PSessions.insert(sid);
            return true;
        }
        virtual bool CloseP2PSessionWithUser(CSteamID steamIDRemote) override {
            std::lock_guard<std::mutex> lock(g_p2pSessionsMutex);
            uint64_t sid = steamIDRemote.ConvertToUint64();
            g_acceptedP2PSessions.erase(sid);
            g_closedP2PSessions.insert(sid);
            return true;
        }
        virtual bool CloseP2PChannelWithUser(CSteamID steamIDRemote, int nChannel) override { return true; }

        virtual bool GetP2PSessionState(CSteamID steamIDRemote, P2PSessionState_t *pConnectionState) override {
            if (!pConnectionState) return false;
            uint64_t sid = steamIDRemote.ConvertToUint64();
            if (sid == 0) return false;

            pConnectionState->m_bConnectionActive = 0;
            pConnectionState->m_bConnecting = 0;
            pConnectionState->m_eP2PSessionError = 0;
            pConnectionState->m_bUsingRelay = 0;
            pConnectionState->m_nBytesQueuedForSend = 0;
            pConnectionState->m_nPacketsQueuedForSend = 0;
            pConnectionState->m_nRemoteIP = 0;
            pConnectionState->m_nRemotePort = 0;

            bool isClosed = false;
            bool isAccepted = false;
            {
                std::lock_guard<std::mutex> lock(g_p2pSessionsMutex);
                if (g_closedP2PSessions.find(sid) != g_closedP2PSessions.end()) {
                    isClosed = true;
                }
                if (g_acceptedP2PSessions.find(sid) != g_acceptedP2PSessions.end()) {
                    isAccepted = true;
                }
            }

            if (isClosed) {
                return false;
            }

            auto target = ResolvePeerTargetFromSteamId(sid);
            if (target.found && target.endpoint.IsValid()) {
                pConnectionState->m_bConnectionActive = 1;
                pConnectionState->m_bConnecting = 0;
                pConnectionState->m_nRemoteIP = htonl(target.endpoint.ipv4);
                pConnectionState->m_nRemotePort = htons(target.endpoint.port);
                return true;
            }
            {
                std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
                auto it = g_peers.find(sid);
                if (it != g_peers.end()) {
                    pConnectionState->m_bConnectionActive = 1;
                    pConnectionState->m_bConnecting = 0;
                    pConnectionState->m_nRemoteIP = htonl(it->second.ip);
                    pConnectionState->m_nRemotePort = htons(it->second.port);
                    return true;
                }
            }

            if (isAccepted) {
                pConnectionState->m_bConnectionActive = 1;
                pConnectionState->m_bConnecting = 0;
                return true;
            }

            // Session has been initiated by either party, keep connecting flag active so caller
            // doesn't close the session before handshake finishes.
            pConnectionState->m_bConnecting = 1;
            return true;
        }

        virtual bool AllowP2PPacketRelay(bool bAllow) override { return true; }

        virtual SNetListenSocket_t CreateListenSocket(int nVirtualP2PPort, SteamIPAddress_t nIP, uint16 nPort, bool bAllowUseOfPacketRelay) override { return 1; }
        virtual SNetSocket_t CreateP2PConnectionSocket(CSteamID steamIDTarget, int nVirtualPort, int nTimeoutSec, bool bAllowUseOfPacketRelay) override { return 1; }
        virtual SNetSocket_t CreateConnectionSocket(SteamIPAddress_t nIP, uint16 nPort, int nTimeoutSec) override { return 1; }
        virtual bool DestroySocket(SNetSocket_t hSocket, bool bNotifyRemoteEnd) override { return true; }
        virtual bool DestroyListenSocket(SNetListenSocket_t hSocket, bool bNotifyRemoteEnd) override { return true; }
        virtual bool SendDataOnSocket(SNetSocket_t hSocket, void *pubData, uint32 cubData, bool bReliable) override { return true; }
        virtual bool IsDataAvailableOnSocket(SNetSocket_t hSocket, uint32 *pcubMsgSize) override { return false; }
        virtual bool RetrieveDataFromSocket(SNetSocket_t hSocket, void *pubDest, uint32 cubDest, uint32 *pcubMsgSize) override { return false; }
        virtual bool IsDataAvailable(SNetListenSocket_t hListenSocket, uint32 *pcubMsgSize, SNetSocket_t *phSocket) override { return false; }
        virtual bool RetrieveData(SNetListenSocket_t hListenSocket, void *pubDest, uint32 cubDest, uint32 *pcubMsgSize, SNetSocket_t *phSocket) override { return false; }
        virtual bool GetSocketInfo(SNetSocket_t hSocket, CSteamID *pSteamIDRemote, int *peSocketStatus, SteamIPAddress_t *punIPRemote, uint16 *pusPortRemote) override { return false; }
        virtual bool GetListenSocketInfo(SNetListenSocket_t hListenSocket, SteamIPAddress_t *pnIP, uint16 *pnPort) override { return false; }
        virtual ESNetSocketConnectionType GetSocketConnectionType(SNetSocket_t hSocket) override { return k_ESNetSocketConnectionTypeNotConnected; }
        virtual int GetMaxPacketSize(SNetSocket_t hSocket) override { return 1400; }
    };
    static CSteamNetworkingEmu g_steamNetworkingInstance;



    // --- ISteamNetworkingSockets (SteamSockets NetDriver) ---
    class CSteamNetworkingSocketsEmu : public ISteamNetworkingSockets {
    public:
        // 1. CreateListenSocketIP
        virtual HSteamListenSocket CreateListenSocketIP(const SteamNetworkingIPAddr &localAddress, int nOptions, const SteamNetworkingConfigValue_t *pOptions) override {
            HSteamListenSocket hSocket = k_HSteamListenSocket_Invalid;
            {
                std::lock_guard<std::mutex> lock(g_socketsMutex);
                hSocket = g_nextListenSocketHandle++;
                while (hSocket == k_HSteamListenSocket_Invalid || g_listenSockets.find(hSocket) != g_listenSockets.end()) {
                    hSocket = g_nextListenSocketHandle++;
                }
                g_listenSockets[hSocket] = (int)localAddress.m_port;
                g_listenSocketAddrs[hSocket] = localAddress;
            }
            ApplyConnectionOptions(k_ESteamNetworkingConfig_ListenSocket, (intptr_t)hSocket, nOptions, pOptions);
            return hSocket;
        }

        // 2. ConnectByIPAddress
        virtual HSteamNetConnection ConnectByIPAddress(const SteamNetworkingIPAddr &address, int nOptions, const SteamNetworkingConfigValue_t *pOptions) override {
            const uint32_t targetIp = address.GetIPv4();
            const uint16_t targetPort = address.m_port ? address.m_port : g_listenPort;
            CSteamID remoteID;

            if (targetIp != 0 && g_transportMode.load() == TransportMode::Canonical) {
                for (const auto& peer : refix::lan::ILanCore::Get().Peers().GetAllPeers()) {
                    if (peer.endpoint.ipv4 == targetIp && peer.externalId.numericId != 0) {
                        remoteID = CSteamID(peer.externalId.numericId);
                        break;
                    }
                }
            }
            if (!remoteID.IsValid() && targetIp != 0) {
                std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
                for (const auto& kv : g_peers) {
                    if (kv.second.ip == targetIp) {
                        remoteID = CSteamID(kv.first);
                        break;
                    }
                }
            }

            uint32_t sessionId = GenerateUniqueSessionId();
            uint32_t clientNonce = GenerateConnectionNonce();
            HSteamNetConnection handle = CreateReFixConnection(remoteID, k_ESteamNetworkingConnectionState_Connecting, sessionId, clientNonce);
            {
                std::lock_guard<std::mutex> lock(g_socketsMutex);
                auto& conn = g_connections[handle];
                conn.isInitiator = true;
                conn.virtualPort = (int32_t)targetPort;
                conn.clientNonce = clientNonce;
                conn.hostNonce = 0;
                conn.remoteAddr = address;
                conn.hasRemoteAddr = true;
                conn.substate = remoteID.IsValid() ? ReFixConnSubstate::Connecting_HandshakeSent : ReFixConnSubstate::Connecting_WaitingDiscovery;
            }
            ApplyConnectionOptions(k_ESteamNetworkingConfig_Connection, (intptr_t)handle, nOptions, pOptions);

            ConnectionSnapshot snap = {};
            snap.handle = handle;
            snap.hListenSocket = k_HSteamListenSocket_Invalid;
            snap.remoteSteamID = remoteID;
            snap.remoteAddr = address;
            snap.hasRemoteAddr = true;
            snap.oldState = k_ESteamNetworkingConnectionState_None;
            snap.newState = k_ESteamNetworkingConnectionState_Connecting;
            EnqueueSocketCallbackFromSnapshot(snap);

            if (remoteID.IsValid()) {
                RfxsHandshake hs = {};
                hs.magic = k_nRfxsMagic;
                hs.type = 0x01;
                hs.protocolVersion = 1;
                hs.sessionId = sessionId;
                hs.clientNonce = clientNonce;
                hs.virtualPort = (int32_t)targetPort;
                hs.clientSteamId = g_localSteamID;
                hs.flags = 0;
                SendRfxsPacket(remoteID, &hs, sizeof(hs), true /* reliable */);
            }
            return handle;
        }

        // 3. CreateListenSocketP2P
        virtual HSteamListenSocket CreateListenSocketP2P(int nLocalVirtualPort, int nOptions, const SteamNetworkingConfigValue_t *pOptions) override {
            HSteamListenSocket hSocket = k_HSteamListenSocket_Invalid;
            {
                std::lock_guard<std::mutex> lock(g_socketsMutex);
                hSocket = g_nextListenSocketHandle++;
                while (hSocket == k_HSteamListenSocket_Invalid || g_listenSockets.find(hSocket) != g_listenSockets.end()) {
                    hSocket = g_nextListenSocketHandle++;
                }
                g_listenSockets[hSocket] = nLocalVirtualPort;
            }
            ApplyConnectionOptions(k_ESteamNetworkingConfig_ListenSocket, (intptr_t)hSocket, nOptions, pOptions);
            return hSocket;
        }

        // 4. ConnectP2P
        virtual HSteamNetConnection ConnectP2P(const SteamNetworkingIdentity &identityRemote, int nRemoteVirtualPort, int nOptions, const SteamNetworkingConfigValue_t *pOptions) override {
            if (identityRemote.m_eType != k_ESteamNetworkingIdentityType_SteamID) {
                ReFixLog("[UnrealSteam] ConnectP2P rejected: identity type %d is not a SteamID", (int)identityRemote.m_eType);
                return k_HSteamNetConnection_Invalid;
            }
            CSteamID remoteID(identityRemote.GetSteamID64());
            if (!remoteID.IsValid() ||
                remoteID.GetEUniverse() != k_EUniversePublic ||
                remoteID.GetEAccountType() != k_EAccountTypeIndividual ||
                remoteID.GetAccountID() == 0 ||
                remoteID.GetUnAccountInstance() != k_unSteamUserDefaultInstance) {
                ReFixLog("[UnrealSteam] ConnectP2P rejected: %llu is not an individual SteamID", remoteID.ConvertToUint64());
                return k_HSteamNetConnection_Invalid;
            }
            ReFixLog("[UnrealSteam] ConnectP2P -> %llu (virtual port %d)", remoteID.ConvertToUint64(), nRemoteVirtualPort);

            uint32_t sessionId = GenerateUniqueSessionId();
            uint32_t clientNonce = GenerateConnectionNonce();

            HSteamNetConnection handle = CreateReFixConnection(remoteID, k_ESteamNetworkingConnectionState_Connecting, sessionId, clientNonce);
            {
                std::lock_guard<std::mutex> lock(g_socketsMutex);
                auto& conn = g_connections[handle];
                conn.isInitiator = true;
                conn.virtualPort = nRemoteVirtualPort;
                conn.clientNonce = clientNonce;
                conn.hostNonce = 0;
                conn.substate = ReFixConnSubstate::Connecting_HandshakeSent;
            }
            ApplyConnectionOptions(k_ESteamNetworkingConfig_Connection, (intptr_t)handle, nOptions, pOptions);

            ConnectionSnapshot snap = {};
            snap.handle = handle;
            snap.hListenSocket = k_HSteamListenSocket_Invalid;
            snap.remoteSteamID = remoteID;
            snap.oldState = k_ESteamNetworkingConnectionState_None;
            snap.newState = k_ESteamNetworkingConnectionState_Connecting;
            EnqueueSocketCallbackFromSnapshot(snap);

            RfxsHandshake hs = {};
            hs.magic = k_nRfxsMagic;
            hs.type = 0x01;
            hs.protocolVersion = 1;
            hs.sessionId = sessionId;
            hs.clientNonce = clientNonce;
            hs.virtualPort = nRemoteVirtualPort;
            hs.clientSteamId = g_localSteamID;
            hs.flags = 0;
            SendRfxsPacket(remoteID, &hs, sizeof(hs), true /* reliable */);

            return handle;
        }

        // 5. AcceptConnection
        virtual EResult AcceptConnection(HSteamNetConnection hConn) override { 
            bool doEnqueue = false;
            ConnectionSnapshot snap = {};
            CSteamID remoteID;
            RfxsConnectAccept acc = {};

            {
                std::lock_guard<std::mutex> lock(g_socketsMutex);
                auto it = g_connections.find(hConn);
                if (it == g_connections.end()) {
                    return k_EResultInvalidParam;
                }
                if (it->second.state != k_ESteamNetworkingConnectionState_Connecting) {
                    return k_EResultInvalidState;
                }

                snap.handle = it->second.handle;
                snap.hListenSocket = it->second.m_hListenSocket;
                snap.remoteSteamID = it->second.remoteSteamID;
                snap.userData = it->second.userData;
                strncpy_s(snap.name, sizeof(snap.name), it->second.name, _TRUNCATE);
                snap.oldState = it->second.state;
                snap.newState = k_ESteamNetworkingConnectionState_Connected;

                it->second.state = k_ESteamNetworkingConnectionState_Connected;
                it->second.substate = ReFixConnSubstate::Connected;
                doEnqueue = true;

                remoteID = it->second.remoteSteamID;
                acc.magic = k_nRfxsMagic;
                acc.type = 0x03;
                acc.protocolVersion = 1;
                acc.sessionId = it->second.sessionId;
                acc.clientNonce = it->second.clientNonce;
                acc.hostNonce = it->second.hostNonce;
                acc.flags = 0;
            }

            if (doEnqueue) {
                EnqueueSocketCallbackFromSnapshot(snap);
                SendRfxsPacket(remoteID, &acc, sizeof(acc), true /* reliable */);
            }
            return k_EResultOK;
        }

        // 6. CloseConnection
        virtual bool CloseConnection(HSteamNetConnection hPeer, int nReason, const char *pszDebug, bool bEnableLinger) override {
            ReFixLog("[Sockets] CloseConnection(conn %u, reason %d, '%s')", hPeer, nReason, pszDebug ? pszDebug : "");
            bool doEnqueue = false;
            ConnectionSnapshot snap = {};
            CSteamID remoteID;
            RfxsDisconnect disc = {};
            bool sendDisc = false;

            {
                std::lock_guard<std::mutex> lock(g_socketsMutex);
                auto it = g_connections.find(hPeer);
                if (it == g_connections.end()) {
                    return false;
                }

                snap.handle = it->second.handle;
                snap.hListenSocket = it->second.m_hListenSocket;
                snap.remoteSteamID = it->second.remoteSteamID;
                snap.userData = it->second.userData;
                strncpy_s(snap.name, sizeof(snap.name), it->second.name, _TRUNCATE);
                snap.oldState = it->second.state;
                snap.newState = k_ESteamNetworkingConnectionState_None;
                snap.endReason = nReason;
                if (pszDebug) strncpy_s(snap.debugMsg, sizeof(snap.debugMsg), pszDebug, _TRUNCATE);

                if (it->second.state == k_ESteamNetworkingConnectionState_Connected ||
                    it->second.state == k_ESteamNetworkingConnectionState_Connecting) {
                    disc.magic = k_nRfxsMagic;
                    disc.type = 0x05;
                    disc.sessionId = it->second.sessionId;
                    disc.clientNonce = it->second.clientNonce;
                    disc.hostNonce = it->second.hostNonce;
                    disc.reason = nReason;
                    disc.flags = 0;
                    remoteID = it->second.remoteSteamID;
                    sendDisc = true;
                }

                it->second.state = k_ESteamNetworkingConnectionState_None;
                it->second.substate = ReFixConnSubstate::Closed;
                doEnqueue = true;
                
                // Cleanup incoming messages using Release()
                while (!it->second.incomingMessages.empty()) {
                    auto* msg = it->second.incomingMessages.front();
                    if (msg) msg->Release();
                    it->second.incomingMessages.pop();
                }
                for (auto& oooPair : it->second.outOfOrderInbound) {
                    if (oooPair.second) oooPair.second->Release();
                }
                it->second.outOfOrderInbound.clear();
                it->second.connectingQueue.clear();
                it->second.connectingQueueBytes = 0;

                g_sessionToConnection.erase(it->second.sessionId);
                g_connections.erase(it);
            }

            if (sendDisc) {
                SendRfxsPacket(remoteID, &disc, sizeof(disc), true /* reliable */);
            }
            if (doEnqueue) {
                EnqueueSocketCallbackFromSnapshot(snap);
            }
            return true;
        }

        // 7. CloseListenSocket
        virtual bool CloseListenSocket(HSteamListenSocket hSocket) override {
            std::lock_guard<std::mutex> lock(g_socketsMutex);
            auto it = g_listenSockets.find(hSocket);
            if (it != g_listenSockets.end()) {
                g_listenSockets.erase(it);
                g_listenSocketAddrs.erase(hSocket);
                return true;
            }
            return false;
        }

        // 8. SetConnectionUserData
        virtual bool SetConnectionUserData(HSteamNetConnection hPeer, int64 nUserData) override { 
            std::lock_guard<std::mutex> lock(g_socketsMutex);
            if (g_connections.find(hPeer) != g_connections.end()) {
                g_connections[hPeer].userData = nUserData;
                return true;
            }
            return false;
        }

        // 9. GetConnectionUserData
        virtual int64 GetConnectionUserData(HSteamNetConnection hPeer) override { 
            std::lock_guard<std::mutex> lock(g_socketsMutex);
            if (g_connections.find(hPeer) != g_connections.end()) {
                return g_connections[hPeer].userData;
            }
            return 0;
        }

        // 10. SetConnectionName
        virtual void SetConnectionName(HSteamNetConnection hPeer, const char *pszName) override {
            std::lock_guard<std::mutex> lock(g_socketsMutex);
            if (g_connections.find(hPeer) != g_connections.end() && pszName) {
                strncpy_s(g_connections[hPeer].name, sizeof(g_connections[hPeer].name), pszName, _TRUNCATE);
            }
        }

        // 11. GetConnectionName
        virtual bool GetConnectionName(HSteamNetConnection hPeer, char *pszName, int nMaxLen) override {
            std::lock_guard<std::mutex> lock(g_socketsMutex);
            if (g_connections.find(hPeer) != g_connections.end() && pszName && nMaxLen > 0) {
                strncpy_s(pszName, nMaxLen, g_connections[hPeer].name, _TRUNCATE);
                return true;
            }
            return false;
        }

        // 12. SendMessageToConnection
        EResult SendMessageToConnectionWithLane(HSteamNetConnection hConn, const void *pData, uint32 cbData, int nSendFlags, uint16_t idxLane, int64 *pOutMessageNumber) {
            if (!pData && cbData > 0) return k_EResultInvalidParam;

            // Maximum message payload size
            if (cbData > 262107) {
                return k_EResultInvalidParam;
            }

            CSteamID remoteID;
            uint32_t sessionId = 0;
            uint32_t clientNonce = 0;
            uint32_t hostNonce = 0;
            int64_t msgNumber = 0;

            {
                std::lock_guard<std::mutex> lock(g_socketsMutex);
                auto it = g_connections.find(hConn);
                if (it == g_connections.end()) return k_EResultInvalidParam;

                if (it->second.state == k_ESteamNetworkingConnectionState_Connecting) {
                    if ((nSendFlags & k_nSteamNetworkingSend_NoDelay) && !(nSendFlags & k_nSteamNetworkingSend_Reliable) && !(nSendFlags & 2)) {
                        return k_EResultIgnored;
                    }
                    if (it->second.connectingQueue.size() >= 128 ||
                        it->second.connectingQueueBytes + cbData > 256 * 1024) {
                        return k_EResultLimitExceeded;
                    }
                    msgNumber = ++(it->second.messageCountOut);
                    ConnectingQueuedMsg qm;
                    qm.messageNumber = msgNumber;
                    qm.flags = nSendFlags;
                    qm.idxLane = idxLane;
                    if (cbData > 0 && pData) {
                        qm.data.assign((const uint8_t*)pData, (const uint8_t*)pData + cbData);
                    }
                    it->second.connectingQueue.push_back(std::move(qm));
                    it->second.connectingQueueBytes += cbData;
                    if (pOutMessageNumber) *pOutMessageNumber = msgNumber;
                    return k_EResultOK;
                }

                if (it->second.state != k_ESteamNetworkingConnectionState_Connected) {
                    return k_EResultNoConnection;
                }

                remoteID = it->second.remoteSteamID;
                sessionId = it->second.sessionId;
                clientNonce = it->second.clientNonce;
                hostNonce = it->second.hostNonce;
                msgNumber = ++(it->second.messageCountOut);
            }

            if (pOutMessageNumber) *pOutMessageNumber = msgNumber;

            bool sent = SendRfxsMessagePayload(remoteID, sessionId, clientNonce, hostNonce, pData, cbData, nSendFlags, msgNumber, idxLane);
            return sent ? k_EResultOK : k_EResultIgnored;
        }

        virtual EResult SendMessageToConnection(HSteamNetConnection hConn, const void *pData, uint32 cbData, int nSendFlags, int64 *pOutMessageNumber) override {
            return SendMessageToConnectionWithLane(hConn, pData, cbData, nSendFlags, 0, pOutMessageNumber);
        }

        // 13. SendMessages
        virtual void SendMessages(int nMessages, SteamNetworkingMessage_t *const *pMessages, int64 *pOutMessageNumberOrResult) override {
            if (nMessages <= 0 || !pMessages) return;

            // 1. Process and send all messages first
            for (int i = 0; i < nMessages; i++) {
                SteamNetworkingMessage_t* pMsg = pMessages[i];
                if (!pMsg) {
                    if (pOutMessageNumberOrResult) pOutMessageNumberOrResult[i] = -k_EResultInvalidParam;
                    continue;
                }

                HSteamNetConnection conn = pMsg->m_conn;
                const void* pData = pMsg->m_pData;
                uint32 cbSize = (uint32)pMsg->m_cbSize;
                int nFlags = pMsg->m_nFlags;
                uint16_t idxLane = (uint16_t)pMsg->m_idxLane;

                int64 num = 0;
                EResult res = SendMessageToConnectionWithLane(conn, pData, cbSize, nFlags, idxLane, &num);
                if (pOutMessageNumberOrResult) {
                    pOutMessageNumberOrResult[i] = (res == k_EResultOK) ? num : -res;
                }
            }

            // 2. Release unique message pointers exactly once
            std::unordered_set<SteamNetworkingMessage_t*> releasedSet;
            for (int i = 0; i < nMessages; i++) {
                SteamNetworkingMessage_t* pMsg = pMessages[i];
                if (pMsg && releasedSet.find(pMsg) == releasedSet.end()) {
                    releasedSet.insert(pMsg);
                    pMsg->Release();
                }
            }
        }

        // 14. FlushMessagesOnConnection
        virtual EResult FlushMessagesOnConnection(HSteamNetConnection hConn) override { return k_EResultOK; }
        
        // 15. ReceiveMessagesOnConnection
        virtual int ReceiveMessagesOnConnection(HSteamNetConnection hConn, SteamNetworkingMessage_t **ppOutMessages, int nMaxMessages) override { 
            if (!ppOutMessages || nMaxMessages <= 0) return 0;
            std::lock_guard<std::mutex> lock(g_socketsMutex);
            auto it = g_connections.find(hConn);
            if (it == g_connections.end()) {
                return -1;
            }
            if (it->second.state == k_ESteamNetworkingConnectionState_None ||
                it->second.state == k_ESteamNetworkingConnectionState_Dead) {
                return -1;
            }
            if (it->second.state != k_ESteamNetworkingConnectionState_Connected &&
                it->second.state != k_ESteamNetworkingConnectionState_ClosedByPeer &&
                it->second.state != k_ESteamNetworkingConnectionState_ProblemDetectedLocally) {
                return 0;
            }
            
            int count = 0;
            while (count < nMaxMessages && !it->second.incomingMessages.empty()) {
                ppOutMessages[count] = it->second.incomingMessages.front();
                it->second.incomingMessages.pop();
                count++;
            }
            return count;
        }
        
        // 16. GetConnectionInfo
        virtual bool GetConnectionInfo(HSteamNetConnection hConn, SteamNetConnectionInfo_t *pInfo) override {
            if (!pInfo) return false;
            bool found = false;
            bool hasAddr = false;
            SteamNetworkingIPAddr savedAddr{};
            uint64_t remoteSid = 0;
            {
                std::lock_guard<std::mutex> lock(g_socketsMutex);
                auto it = g_connections.find(hConn);
                if (it != g_connections.end()) {
                    memset(pInfo, 0, sizeof(SteamNetConnectionInfo_t));
                    pInfo->m_eState = it->second.state;
                    remoteSid = it->second.remoteSteamID.ConvertToUint64();
                    if (remoteSid != 0) {
                        pInfo->m_identityRemote.SetSteamID64(remoteSid);
                    } else if (it->second.hasRemoteAddr) {
                        pInfo->m_identityRemote.SetIPAddr(it->second.remoteAddr);
                    }
                    pInfo->m_nUserData = it->second.userData;
                    pInfo->m_hListenSocket = it->second.m_hListenSocket;
                    hasAddr = it->second.hasRemoteAddr;
                    savedAddr = it->second.remoteAddr;
                    found = true;
                }
            }
            if (!found) return false;
            if (hasAddr) {
                pInfo->m_addrRemote = savedAddr;
            } else {
                auto target = remoteSid ? ResolvePeerTargetFromSteamId(remoteSid) : ResolvedPeerTarget{};
                if (target.found && target.endpoint.IsValid()) {
                    pInfo->m_addrRemote.SetIPv4(target.endpoint.ipv4, target.endpoint.port ? target.endpoint.port : g_listenPort);
                } else {
                    pInfo->m_addrRemote.SetIPv4(0x7F000001, g_listenPort);
                }
            }
            return true;
        }

        // 17. GetConnectionRealTimeStatus
        virtual EResult GetConnectionRealTimeStatus(HSteamNetConnection hConn, SteamNetConnectionRealTimeStatus_t *pStatus, int nLanes, SteamNetConnectionRealTimeLaneStatus_t *pLanes) override {
            if (!pStatus) return k_EResultInvalidParam;
            std::lock_guard<std::mutex> lock(g_socketsMutex);
            auto it = g_connections.find(hConn);
            if (it == g_connections.end()) return k_EResultInvalidParam;

            memset(pStatus, 0, sizeof(SteamNetConnectionRealTimeStatus_t));
            pStatus->m_eState = it->second.state;
            pStatus->m_nPing = (int)it->second.pingMs;

            int unackedBytes = 0;
            for (const auto& rOut : it->second.unackedOutbound) {
                unackedBytes += (int)rOut.data.size();
            }
            pStatus->m_cbPendingReliable = unackedBytes;
            pStatus->m_cbPendingUnreliable = 0;
            pStatus->m_cbSentUnackedReliable = unackedBytes;

            if (pLanes && nLanes > 0) {
                memset(pLanes, 0, sizeof(SteamNetConnectionRealTimeLaneStatus_t) * nLanes);
                pLanes[0].m_cbPendingReliable = unackedBytes;
                pLanes[0].m_cbSentUnackedReliable = unackedBytes;
            }
            return k_EResultOK;
        }

        // 18. GetDetailedConnectionStatus
        virtual int GetDetailedConnectionStatus(HSteamNetConnection hConn, char *pszBuf, int cbBuf) override { return 0; }

        // 19. GetListenSocketAddress
        virtual bool GetListenSocketAddress(HSteamListenSocket hSocket, SteamNetworkingIPAddr *address) override {
            if (!address) return false;
            address->Clear();
            {
                std::lock_guard<std::mutex> lock(g_socketsMutex);
                auto itAddr = g_listenSocketAddrs.find(hSocket);
                if (itAddr != g_listenSocketAddrs.end() && !itAddr->second.IsIPv6AllZeros()) {
                    *address = itAddr->second;
                    return true;
                }
                auto itPort = g_listenSockets.find(hSocket);
                uint16_t port = (itPort != g_listenSockets.end() && itPort->second > 0) ? (uint16_t)itPort->second : g_listenPort;
                uint32_t localIp = 0;
                if (g_transportMode.load() == TransportMode::Canonical) {
                    localIp = refix::lan::ILanCore::Get().Transport().GetLocalDataEndpoint().ipv4;
                }
                address->SetIPv4(localIp != 0 ? localIp : 0x7F000001u, port);
                return itPort != g_listenSockets.end();
            }
        }

        // 20. CreateSocketPair
        virtual bool CreateSocketPair(HSteamNetConnection *pOutConnection1, HSteamNetConnection *pOutConnection2, bool bUseNetworkLoopback, const SteamNetworkingIdentity *pIdentity1, const SteamNetworkingIdentity *pIdentity2) override {
            if (pOutConnection1) *pOutConnection1 = 1;
            if (pOutConnection2) *pOutConnection2 = 2;
            return true;
        }

        // 21. ConfigureConnectionLanes
        virtual EResult ConfigureConnectionLanes(HSteamNetConnection hConn, int nNumLanes, const int *pLanePriorities, const uint16 *pLaneWeights) override {
            return k_EResultOK;
        }

        // 22. GetIdentity
        virtual bool GetIdentity(SteamNetworkingIdentity *pIdentity) override {
            if (pIdentity) { pIdentity->SetSteamID64(g_localSteamID); return true; }
            return false;
        }

        // 23. InitAuthentication
        virtual ESteamNetworkingAvailability InitAuthentication() override { return k_ESteamNetworkingAvailability_Current; }

        // 24. GetAuthenticationStatus
        virtual ESteamNetworkingAvailability GetAuthenticationStatus(SteamNetAuthenticationStatus_t *pDetails) override {
            if (pDetails) {
                memset(pDetails, 0, sizeof(SteamNetAuthenticationStatus_t));
                pDetails->m_eAvail = k_ESteamNetworkingAvailability_Current;
            }
            return k_ESteamNetworkingAvailability_Current;
        }

        // 25. CreatePollGroup
        virtual HSteamNetPollGroup CreatePollGroup() override { return 1; }

        // 26. DestroyPollGroup
        virtual bool DestroyPollGroup(HSteamNetPollGroup hPollGroup) override { return true; }

        // 27. SetConnectionPollGroup
        virtual bool SetConnectionPollGroup(HSteamNetConnection hConn, HSteamNetPollGroup hPollGroup) override { 
            std::lock_guard<std::mutex> lock(g_socketsMutex);
            if (g_connections.find(hConn) != g_connections.end()) {
                g_connections[hConn].pollGroup = hPollGroup;
                return true;
            }
            return false;
        }

        // 28. ReceiveMessagesOnPollGroup
        virtual int ReceiveMessagesOnPollGroup(HSteamNetPollGroup hPollGroup, SteamNetworkingMessage_t **ppOutMessages, int nMaxMessages) override { 
            std::lock_guard<std::mutex> lock(g_socketsMutex);
            int count = 0;
            for (auto& pair : g_connections) {
                if (pair.second.pollGroup == hPollGroup && pair.second.state == k_ESteamNetworkingConnectionState_Connected) {
                    while (count < nMaxMessages && !pair.second.incomingMessages.empty()) {
                        ppOutMessages[count] = pair.second.incomingMessages.front();
                        pair.second.incomingMessages.pop();
                        count++;
                    }
                }
                if (count >= nMaxMessages) break;
            }
            return count;
        }

        // 29. ReceivedRelayAuthTicket
        virtual bool ReceivedRelayAuthTicket(const void *pvTicket, int cbTicket, SteamDatagramRelayAuthTicket *pOutParsedTicket) override { return false; }

        // 30. FindRelayAuthTicketForServer
        virtual int FindRelayAuthTicketForServer(const SteamNetworkingIdentity &identityGameServer, int nRemoteVirtualPort, SteamDatagramRelayAuthTicket *pOutParsedTicket) override { return 0; }

        // 31. ConnectToHostedDedicatedServer
        virtual HSteamNetConnection ConnectToHostedDedicatedServer(const SteamNetworkingIdentity &identityTarget, int nRemoteVirtualPort, int nOptions, const SteamNetworkingConfigValue_t *pOptions) override {
            return k_HSteamNetConnection_Invalid;
        }

        // 32. GetHostedDedicatedServerPort
        virtual uint16 GetHostedDedicatedServerPort() override { return 0; }

        // 33. GetHostedDedicatedServerPOPID
        virtual SteamNetworkingPOPID GetHostedDedicatedServerPOPID() override { return 0; }

        // 34. GetHostedDedicatedServerAddress
        virtual EResult GetHostedDedicatedServerAddress(SteamDatagramHostedAddress *pRouting) override { return k_EResultFail; }

        // 35. CreateHostedDedicatedServerListenSocket
        virtual HSteamListenSocket CreateHostedDedicatedServerListenSocket(int nLocalVirtualPort, int nOptions, const SteamNetworkingConfigValue_t *pOptions) override { return k_HSteamListenSocket_Invalid; }

        // 36. GetGameCoordinatorServerLogin
        virtual EResult GetGameCoordinatorServerLogin(SteamDatagramGameCoordinatorServerLogin *pLoginInfo, int *pcbSignedBlob, void *pBlob) override { return k_EResultFail; }

        // 37. ConnectP2PCustomSignaling
        virtual HSteamNetConnection ConnectP2PCustomSignaling(ISteamNetworkingConnectionSignaling *pSignaling, const SteamNetworkingIdentity *pPeerIdentity, int nRemoteVirtualPort, int nOptions, const SteamNetworkingConfigValue_t *pOptions) override {
            return k_HSteamNetConnection_Invalid;
        }

        // 38. ReceivedP2PCustomSignal
        virtual bool ReceivedP2PCustomSignal(const void *pMsg, int cbMsg, ISteamNetworkingSignalingRecvContext *pContext) override { return false; }

        // 39. GetCertificateRequest
        virtual bool GetCertificateRequest(int *pcbBlob, void *pBlob, SteamNetworkingErrMsg &errMsg) override {
            if (pcbBlob) *pcbBlob = 0;
            return false;
        }

        // 40. SetCertificate
        virtual bool SetCertificate(const void *pCertificate, int cbCertificate, SteamNetworkingErrMsg &errMsg) override { return false; }

        // 41. ResetIdentity
        virtual void ResetIdentity(const SteamNetworkingIdentity *pIdentity) override {}

        // 42. RunCallbacks
        virtual void RunCallbacks() override { UnrealSteamEmu::RunCallbacks(); }

        // 43. BeginAsyncRequestFakeIP
        virtual bool BeginAsyncRequestFakeIP(int nNumPorts) override { return false; }

        // 44. GetFakeIP
        virtual void GetFakeIP(int idxFirstPort, SteamNetworkingFakeIPResult_t *pInfo) override {
            if (pInfo) {
                memset(pInfo, 0, sizeof(*pInfo));
                pInfo->m_eResult = k_EResultFail;
            }
        }

        // 45. CreateListenSocketP2PFakeIP
        virtual HSteamListenSocket CreateListenSocketP2PFakeIP(int idxFakePort, int nOptions, const SteamNetworkingConfigValue_t *pOptions) override { return k_HSteamListenSocket_Invalid; }

        // 46. GetRemoteFakeIPForConnection
        virtual EResult GetRemoteFakeIPForConnection(HSteamNetConnection hConn, SteamNetworkingIPAddr *pOutAddr) override {
            return k_EResultFail;
        }

        // 47. CreateFakeUDPPort
        virtual ISteamNetworkingFakeUDPPort *CreateFakeUDPPort(int idxFakeServerPort) override { return nullptr; }
    };
    static CSteamNetworkingSocketsEmu g_steamNetworkingSocketsInstance;
    // Valve-internal interface the game's own steamnetworkingsockets.dll asks for (CS:GO 2018 asks 001 and 002).
    // Its name contains "SteamNetworkingSockets", so it used to get the ISteamNetworkingSockets object and crash.
    // Two classes because x86 thiscall is callee-cleanup: GetNetworkConfigJSON gained an argument in 003.
    class CSteamNetworkingSocketsSerialized002Emu : public ISteamNetworkingSocketsSerialized002 {
    public:
        void SendP2PRendezvous(CSteamID, uint32, const void*, uint32) override {}
        void SendP2PConnectionFailure(CSteamID, uint32, uint32, const char*) override {}
        SteamAPICall_t GetCertAsync() override { return k_uAPICallInvalid; }
        int GetNetworkConfigJSON(void*, uint32) override { return 0; }
        void CacheRelayTicket(const void*, uint32) override {}
        uint32 GetCachedRelayTicketCount() override { return 0; }
        int GetCachedRelayTicket(uint32, void*, uint32) override { return 0; }
        void PostConnectionStateMsg(const void*, uint32) override {}
    };
    static CSteamNetworkingSocketsSerialized002Emu g_steamNetworkingSocketsSerialized002Instance;
    class CSteamNetworkingSocketsSerialized005Emu : public ISteamNetworkingSocketsSerialized005 {
    public:
        void SendP2PRendezvous(CSteamID, uint32, const void*, uint32) override {}
        void SendP2PConnectionFailure(CSteamID, uint32, uint32, const char*) override {}
        SteamAPICall_t GetCertAsync() override { return k_uAPICallInvalid; }
        int GetNetworkConfigJSON(void*, uint32, const char*) override { return 0; }
        void CacheRelayTicket(const void*, uint32) override {}
        uint32 GetCachedRelayTicketCount() override { return 0; }
        int GetCachedRelayTicket(uint32, void*, uint32) override { return 0; }
        void PostConnectionStateMsg(const void*, uint32) override {}
        bool GetSTUNServer(int, char*, unsigned int) override { return false; }
        bool BAllowDirectConnectToPeer(SteamNetworkingIdentity const&) override { return false; }
        int BeginAsyncRequestFakeIP(int) override { return 0; }
    };
    static CSteamNetworkingSocketsSerialized005Emu g_steamNetworkingSocketsSerialized005Instance;
    // --- ISteamNetworkingUtils ---
    class CSteamNetworkingUtilsEmu : public ISteamNetworkingUtils {
    public:
        virtual SteamNetworkingMessage_t *AllocateMessage(int cbAllocateBuffer) override {
            SteamNetworkingMessage_t *msg = (SteamNetworkingMessage_t*)malloc(sizeof(SteamNetworkingMessage_t) + (cbAllocateBuffer > 0 ? cbAllocateBuffer : 0));
            if (!msg) return nullptr;
            memset(msg, 0, sizeof(SteamNetworkingMessage_t));
            if (cbAllocateBuffer > 0) {
                msg->m_pData = (void*)(msg + 1);
                msg->m_cbSize = cbAllocateBuffer;
            }
            msg->m_pfnFreeData = [](SteamNetworkingMessage_t *pMsg) { /* embedded */ };
            msg->m_pfnRelease = ReleaseReFixMessage;
            ReFix::MessageTracker::Get().TrackAlloc(msg, sizeof(SteamNetworkingMessage_t) + (cbAllocateBuffer > 0 ? cbAllocateBuffer : 0), "UtilsAllocateMessage");
            return msg;
        }
        virtual ESteamNetworkingAvailability GetRelayNetworkStatus(SteamRelayNetworkStatus_t *pDetails) override {
            ESteamNetworkingAvailability avail = k_ESteamNetworkingAvailability_Current;
            if (ReFix::NetworkModeManager::IsOnline()) {
                static DWORD s_startTick = GetTickCount();
                DWORD elapsed = GetTickCount() - s_startTick;
                avail = (elapsed >= 1500) ? k_ESteamNetworkingAvailability_Current : k_ESteamNetworkingAvailability_Waiting;
            }
            if (pDetails) {
                memset(pDetails, 0, sizeof(SteamRelayNetworkStatus_t));
                pDetails->m_eAvail = avail;
                pDetails->m_bPingMeasurementInProgress = (avail != k_ESteamNetworkingAvailability_Current) ? 1 : 0;
                pDetails->m_eAvailNetworkConfig = avail;
                pDetails->m_eAvailAnyRelay = avail;
                strncpy_s(pDetails->m_debugMsg, sizeof(pDetails->m_debugMsg), (avail == k_ESteamNetworkingAvailability_Current) ? "OK (ReFix LAN)" : "Waiting (ReFix LAN)", _TRUNCATE);
            }
            return avail;
        }
        virtual float GetLocalPingLocation(SteamNetworkPingLocation_t &result) override {
            memset(&result, 0, sizeof(result));
            return 0.0f;
        }
        virtual int EstimatePingTimeBetweenTwoLocations(const SteamNetworkPingLocation_t &location1, const SteamNetworkPingLocation_t &location2) override {
            return -1;
        }
        virtual int EstimatePingTimeFromLocalHost(const SteamNetworkPingLocation_t &remoteLocation) override {
            return -1;
        }
        virtual void ConvertPingLocationToString(const SteamNetworkPingLocation_t &location, char *pszBuf, int cchBufSize) override {
            if (pszBuf && cchBufSize > 0) pszBuf[0] = '\0';
        }
        virtual bool ParsePingLocationString(const char *pszString, SteamNetworkPingLocation_t &result) override {
            memset(&result, 0, sizeof(result));
            return true;
        }
        virtual bool CheckPingDataUpToDate(float flMaxAgeSeconds) override { return true; }
        virtual int GetPingToDataCenter(SteamNetworkingPOPID popID, SteamNetworkingPOPID *pViaRelayPoP) override {
            if (pViaRelayPoP) *pViaRelayPoP = 0;
            return -1;
        }
        virtual int GetDirectPingToPOP(SteamNetworkingPOPID popID) override { return -1; }
        virtual int GetPOPCount() override { return 0; }
        virtual int GetPOPList(SteamNetworkingPOPID *list, int nListSz) override { return 0; }
        virtual SteamNetworkingMicroseconds GetLocalTimestamp() override {
            return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
        }
        virtual void SetDebugOutputFunction(ESteamNetworkingSocketsDebugOutputType eDetailLevel, FSteamNetworkingSocketsDebugOutput pfnFunc) override {}
        virtual ESteamNetworkingFakeIPType GetIPv4FakeIPType(uint32 nIPv4) override { return k_ESteamNetworkingFakeIPType_NotFake; }
        virtual EResult GetRealIdentityForFakeIP(const SteamNetworkingIPAddr &fakeIP, SteamNetworkingIdentity *pOutRealIdentity) override {
            return k_EResultNoMatch;
        }
        virtual bool SetConfigValue(ESteamNetworkingConfigValue eValue, ESteamNetworkingConfigScope eScopeType, intptr_t scopeObj, ESteamNetworkingConfigDataType eDataType, const void *pArg) override {
            if (eValue == k_ESteamNetworkingConfig_Callback_ConnectionStatusChanged) {
                FnSteamNetConnectionStatusChanged pfn = nullptr;
                if (pArg) {
                    if (eDataType == k_ESteamNetworkingConfig_Ptr) {
                        pfn = *(FnSteamNetConnectionStatusChanged*)pArg;
                    } else {
                        pfn = (FnSteamNetConnectionStatusChanged)pArg;
                    }
                }
                {
                    std::lock_guard<std::mutex> lock(g_socketsMutex);
                    if (eScopeType == k_ESteamNetworkingConfig_ListenSocket && scopeObj != 0) {
                        g_listenSocketCallbacks[(HSteamListenSocket)scopeObj] = pfn;
                    } else if (eScopeType == k_ESteamNetworkingConfig_Connection && scopeObj != 0) {
                        g_connCallbacks[(HSteamNetConnection)scopeObj] = pfn;
                    } else {
                        g_pfnConnectionStatusChanged = pfn;
                    }
                }
                ReFixLog("[UnrealSteam] SetConfigValue: Registered ConnectionStatusChanged callback: %p (scope=%d obj=%lld)",
                         (void*)pfn, (int)eScopeType, (long long)scopeObj);
                return true;
            }
            return true;
        }
        virtual ESteamNetworkingGetConfigValueResult GetConfigValue(ESteamNetworkingConfigValue eValue, ESteamNetworkingConfigScope eScopeType, intptr_t scopeObj, ESteamNetworkingConfigDataType *pOutDataType, void *pResult, size_t *cbResult) override {
            return k_ESteamNetworkingGetConfigValue_OK;
        }
        virtual const char *GetConfigValueInfo(ESteamNetworkingConfigValue eValue, ESteamNetworkingConfigDataType *pOutDataType, ESteamNetworkingConfigScope *pOutScope) override {
            return "refix_val";
        }
        virtual ESteamNetworkingConfigValue IterateGenericEditableConfigValues(ESteamNetworkingConfigValue eCurrent, bool bEnumerateDevVars) override {
            return k_ESteamNetworkingConfig_Invalid;
        }
        virtual void SteamNetworkingIPAddr_ToString(const SteamNetworkingIPAddr &addr, char *buf, size_t cbBuf, bool bWithPort) override {
            if (!buf || cbBuf == 0) return;
            char ipStr[INET6_ADDRSTRLEN] = { 0 };
            if (addr.IsIPv4()) {
                uint32_t ip = addr.GetIPv4();
                sockaddr_in sa = {};
                sa.sin_family = AF_INET;
                sa.sin_addr.s_addr = htonl(ip);
                inet_ntop(AF_INET, &sa.sin_addr, ipStr, sizeof(ipStr));
            } else {
                sockaddr_in6 sa6 = {};
                sa6.sin6_family = AF_INET6;
                memcpy(&sa6.sin6_addr, addr.m_ipv6, 16);
                inet_ntop(AF_INET6, &sa6.sin6_addr, ipStr, sizeof(ipStr));
            }
            if (bWithPort) {
                snprintf(buf, cbBuf, "%s:%u", ipStr, addr.m_port);
            } else {
                snprintf(buf, cbBuf, "%s", ipStr);
            }
        }
        virtual bool SteamNetworkingIPAddr_ParseString(SteamNetworkingIPAddr *pAddr, const char *pszStr) override {
            if (!pAddr || !pszStr) return false;
            pAddr->Clear();
            std::string s(pszStr);
            std::string ipPart = s;
            uint16_t port = 0;

            size_t colon = s.rfind(':');
            if (colon != std::string::npos) {
                size_t rbracket = s.rfind(']');
                if (rbracket != std::string::npos && colon > rbracket) {
                    ipPart = s.substr(1, rbracket - 1);
                    port = (uint16_t)std::strtoul(s.c_str() + colon + 1, nullptr, 10);
                } else if (s.find(':') == colon) {
                    ipPart = s.substr(0, colon);
                    port = (uint16_t)std::strtoul(s.c_str() + colon + 1, nullptr, 10);
                }
            }

            IN_ADDR in4;
            if (inet_pton(AF_INET, ipPart.c_str(), &in4) == 1) {
                pAddr->SetIPv4(ntohl(in4.s_addr), port);
                return true;
            }

            IN6_ADDR in6;
            if (inet_pton(AF_INET6, ipPart.c_str(), &in6) == 1) {
                pAddr->SetIPv6((const uint8_t*)&in6, port);
                return true;
            }

            return false;
        }
        virtual ESteamNetworkingFakeIPType SteamNetworkingIPAddr_GetFakeIPType(const SteamNetworkingIPAddr &addr) override {
            return k_ESteamNetworkingFakeIPType_NotFake;
        }
        virtual void SteamNetworkingIdentity_ToString(const SteamNetworkingIdentity &identity, char *buf, size_t cbBuf) override {
            if (buf && cbBuf > 0) snprintf(buf, cbBuf, "steamid:%llu", (unsigned long long)identity.GetSteamID64());
        }
        virtual bool SteamNetworkingIdentity_ParseString(SteamNetworkingIdentity *pIdentity, const char *pszStr) override {
            if (!pIdentity || !pszStr) return false;
            pIdentity->Clear();
            if (strncmp(pszStr, "steamid:", 8) == 0) {
                uint64_t sid = _strtoui64(pszStr + 8, nullptr, 10);
                pIdentity->SetSteamID64(sid);
                return true;
            }
            uint64_t sid = _strtoui64(pszStr, nullptr, 10);
            if (sid != 0) {
                pIdentity->SetSteamID64(sid);
                return true;
            }
            return false;
        }
    };
    static CSteamNetworkingUtilsEmu g_steamNetworkingUtilsInstance;

    // Channels 244..251 are reserved by ReFix subsystems (PlayFab/Photon/Presence/LobbyChat/Rfxs/P2P).
    static constexpr uint8_t kSteamMessagesChannel = 245;
    static constexpr uint32_t kSteamMessagesMagic = 0x4D584652; // 'RFXM'

    // --- ISteamNetworkingMessages ---
    class CSteamNetworkingMessagesEmu : public ISteamNetworkingMessages {
    public:
        virtual EResult SendMessageToUser(const SteamNetworkingIdentity &identityRemote, const void *pubData, uint32 cubData, int nSendFlags, int nRemoteChannel) override {
            if (!pubData || cubData == 0) return k_EResultOK;

            // Packet format for type 5 (P2P): [int32 channel][message payload]
            std::vector<uint8_t> payload(sizeof(int32_t) + cubData);
            *(int32_t*)payload.data() = nRemoteChannel;
            memcpy(payload.data() + sizeof(int32_t), pubData, cubData);

            uint64_t targetSteamID = identityRemote.GetSteamID64();
            if (targetSteamID != 0) {
                auto target = ResolvePeerTargetFromSteamId(targetSteamID);
                if (target.found && target.endpoint.IsValid()) {
                    bool reliable = ((nSendFlags & k_nSteamNetworkingSend_Reliable) != 0) || ((nSendFlags & 2) != 0);
                    bool ok = false;
                    // LanCore wire channel is uint8_t; wrap out-of-range or reserved channels with 32-bit 'RFXM' header.
                    if (nRemoteChannel < 0 || nRemoteChannel > 243) {
                        std::vector<uint8_t> framed(sizeof(uint32_t) + sizeof(int32_t) + cubData);
                        *(uint32_t*)framed.data() = kSteamMessagesMagic;
                        *(int32_t*)(framed.data() + 4) = nRemoteChannel;
                        memcpy(framed.data() + 8, pubData, cubData);
                        if (reliable) {
                            ok = refix::lan::ILanCore::Get().Transport().SendReliable(target.peerId, target.endpoint, kSteamMessagesChannel, framed.data(), framed.size());
                        } else {
                            ok = refix::lan::ILanCore::Get().Transport().SendUnreliable(target.endpoint, kSteamMessagesChannel, framed.data(), framed.size());
                        }
                    } else if (reliable) {
                        ok = refix::lan::ILanCore::Get().Transport().SendReliable(target.peerId, target.endpoint, (uint8_t)nRemoteChannel, pubData, cubData);
                    } else {
                        ok = refix::lan::ILanCore::Get().Transport().SendUnreliable(target.endpoint, (uint8_t)nRemoteChannel, pubData, cubData);
                    }
                    if (ok) return k_EResultOK;
                }
            }

            if (!IsLegacyFallbackActive()) {
                return k_EResultNoConnection;
            }

            sockaddr_in dest = {};
            bool hasPeer = false;
            if (targetSteamID != 0) {
                std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
                auto it = g_peers.find(targetSteamID);
                if (it != g_peers.end() && it->second.ip != 0 && it->second.port != 0) {
                    dest.sin_family = AF_INET;
                    dest.sin_port = htons(it->second.port);
                    dest.sin_addr.s_addr = htonl(it->second.ip);
                    hasPeer = true;
                }
            }

            if (hasPeer && g_udpSocket != INVALID_SOCKET) {
                if (!IsAllowedLanAddress((const sockaddr*)&dest)) {
                    g_blockedEgressCount.fetch_add(1);
                    return k_EResultAccessDenied;
                }

                std::vector<uint8_t> netBuf(sizeof(NetPacketHeader) + payload.size());
                NetPacketHeader* hdr = (NetPacketHeader*)netBuf.data();
                hdr->magic = 0x52464958;
                hdr->msgType = 5; // P2P
                hdr->senderID = g_localSteamID;
                hdr->appID = g_appID;
                hdr->payloadLen = (uint32_t)payload.size();
                memcpy(netBuf.data() + sizeof(NetPacketHeader), payload.data(), payload.size());

                g_legacySendToCount.fetch_add(1);
                sendto(g_udpSocket, (const char*)netBuf.data(), (int)netBuf.size(), 0, (sockaddr*)&dest, sizeof(dest));
            } else {
                BroadcastNetPacket(5, payload.data(), payload.size());
            }

            return k_EResultOK;
        }

        virtual int ReceiveMessagesOnChannel(int nLocalChannel, SteamNetworkingMessage_t **ppOutMessages, int nMaxMessages) override {
            if (!ppOutMessages || nMaxMessages <= 0) return 0;
            std::lock_guard<std::recursive_mutex> lock(g_emuMutex);

            auto it = g_p2pIncoming.find(nLocalChannel);
            if (it == g_p2pIncoming.end() || it->second.empty()) return 0;

            int count = 0;
            while (!it->second.empty() && count < nMaxMessages) {
                P2PPacket pkt = std::move(it->second.front());
                it->second.pop();

                SteamNetworkingMessage_t* msg = g_steamNetworkingUtilsInstance.AllocateMessage((int)pkt.data.size());
                if (msg) {
                    if (!pkt.data.empty() && msg->m_pData) {
                        memcpy(msg->m_pData, pkt.data.data(), pkt.data.size());
                    }
                    msg->m_identityPeer.SetSteamID64(pkt.senderID);
                    msg->m_nChannel = nLocalChannel;
                    msg->m_nFlags = k_nSteamNetworkingSend_Reliable;
                    msg->m_usecTimeReceived = std::chrono::duration_cast<std::chrono::microseconds>(
                        std::chrono::steady_clock::now().time_since_epoch()).count();
                    ppOutMessages[count++] = msg;
                }
            }
            return count;
        }

        virtual bool AcceptSessionWithUser(const SteamNetworkingIdentity &identityRemote) override {
            uint64_t sid = identityRemote.GetSteamID64();
            if (sid != 0) {
                std::lock_guard<std::mutex> lock(g_p2pSessionsMutex);
                g_acceptedMsgSessions.insert(sid);
                g_dispatchedMsgRequests.erase(sid);
                g_closedMsgSessions.erase(sid);
            }
            return true;
        }

        virtual bool CloseSessionWithUser(const SteamNetworkingIdentity &identityRemote) override {
            uint64_t sid = identityRemote.GetSteamID64();
            if (sid != 0) {
                std::lock_guard<std::mutex> lock(g_p2pSessionsMutex);
                g_acceptedMsgSessions.erase(sid);
                g_dispatchedMsgRequests.erase(sid);
                g_closedMsgSessions.insert(sid);
            }
            return true;
        }

        virtual bool CloseChannelWithUser(const SteamNetworkingIdentity &identityRemote, int nLocalChannel) override {
            std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
            g_p2pIncoming.erase(nLocalChannel);
            return true;
        }

        virtual ESteamNetworkingConnectionState GetSessionConnectionInfo(const SteamNetworkingIdentity &identityRemote, SteamNetConnectionInfo_t *pConnectionInfo, SteamNetConnectionRealTimeStatus_t *pQuickStatus) override {
            if (pConnectionInfo) {
                memset(pConnectionInfo, 0, sizeof(SteamNetConnectionInfo_t));
                pConnectionInfo->m_identityRemote = identityRemote;
                pConnectionInfo->m_eState = k_ESteamNetworkingConnectionState_Connected;
            }
            if (pQuickStatus) {
                memset(pQuickStatus, 0, sizeof(SteamNetConnectionRealTimeStatus_t));
                pQuickStatus->m_eState = k_ESteamNetworkingConnectionState_Connected;
                pQuickStatus->m_nPing = 5;
            }
            return k_ESteamNetworkingConnectionState_Connected;
        }
    };
    static CSteamNetworkingMessagesEmu g_steamNetworkingMessagesInstance;

    // --- ISteamRemoteStorage ---
    class CSteamRemoteStorageEmu : public ISteamRemoteStorage {
        struct WriteStream { std::string file; std::vector<uint8_t> data; };
        std::map<UGCFileWriteStreamHandle_t, WriteStream> m_writeStreams;
        std::map<SteamAPICall_t, std::vector<uint8_t>> m_asyncReads;
        UGCFileWriteStreamHandle_t m_nextStream = 0;

        // Path of a cloud file: the active ReFix LAN profile's Cloud\<AppID> folder (UTF-8 names, wide paths),
        // or the relative saves/ folder as before profiles (ANSI names).
        static std::wstring Widen(const std::string& text, UINT codePage) {
            if (text.empty()) return std::wstring();
            int n = MultiByteToWideChar(codePage, 0, text.data(), (int)text.size(), NULL, 0);
            std::wstring out((size_t)(n > 0 ? n : 0), L'\0');
            if (n > 0) MultiByteToWideChar(codePage, 0, text.data(), (int)text.size(), &out[0], n);
            return out;
        }
        static std::wstring SavePath(const char* pchFile) {
            const std::wstring root = ReFixOverlay::CloudFolder(g_appID);
            if (root.empty()) return Widen(std::string("saves/") + pchFile, CP_ACP);
            std::wstring rel = Widen(pchFile, CP_UTF8);
            std::replace(rel.begin(), rel.end(), L'/', L'\\');
            while (!rel.empty() && rel[0] == L'\\') rel.erase(0, 1);
            return root + L"\\" + rel;
        }
        // Also creates the sub-folders cloud file names may contain ("characters/x.fch").
        static std::wstring SavePathForWrite(const char* pchFile) {
            std::wstring path = SavePath(pchFile);
            for (size_t i = 0; i < path.size(); ++i) {
                if (path[i] == L'/' || path[i] == L'\\') CreateDirectoryW(path.substr(0, i).c_str(), NULL);
            }
            return path;
        }

    public:
        virtual bool FileWrite(const char *pchFile, const void *pvData, int32 cubData) override {
            if (!pchFile || (!pvData && cubData > 0) || cubData < 0) return false;
            std::wstring path = SavePathForWrite(pchFile);
            std::ofstream f(path, std::ios::binary);
            if (f.is_open()) {
                f.write((const char*)pvData, cubData);
                return true;
            }
            return false;
        }
        virtual int32 FileRead(const char *pchFile, void *pvData, int32 cubDataToRead) override {
            if (!pchFile || !pvData) return 0;
            std::wstring path = SavePath(pchFile);
            std::ifstream f(path, std::ios::binary);
            if (f.is_open()) {
                f.read((char*)pvData, cubDataToRead);
                return (int32)f.gcount();
            }
            return 0;
        }
        virtual SteamAPICall_t FileWriteAsync(const char *pchFile, const void *pvData, uint32 cubData) override {
            FileWrite(pchFile, pvData, (int32)cubData);
            RemoteStorageFileWriteAsyncComplete_t resp = {};
            resp.m_eResult = k_EResultOK;
            return PostCallResult(RemoteStorageFileWriteAsyncComplete_t::k_iCallback, &resp, sizeof(resp));
        }
        virtual SteamAPICall_t FileReadAsync(const char *pchFile, uint32 nOffset, uint32 cubToRead) override {
            std::vector<uint8_t> data;
            RemoteStorageFileReadAsyncComplete_t resp = {};
            resp.m_eResult = k_EResultFileNotFound;
            resp.m_nOffset = nOffset;
            if (pchFile) {
                std::ifstream f(SavePath(pchFile), std::ios::binary);
                if (f.is_open()) {
                    f.seekg(0, std::ios::end);
                    std::streamoff size = f.tellg();
                    if (size >= 0 && (std::streamoff)nOffset <= size) {
                        data.resize((size_t)std::min<std::streamoff>(cubToRead, size - nOffset));
                        f.seekg(nOffset);
                        if (!data.empty()) f.read((char*)data.data(), (std::streamsize)data.size());
                        data.resize((size_t)f.gcount() > 0 ? (size_t)f.gcount() : 0);
                        resp.m_eResult = k_EResultOK;
                    } else {
                        resp.m_eResult = k_EResultInvalidParam;
                    }
                }
            }
            resp.m_cubRead = (uint32)data.size();
            // The result carries its own call handle, which is only known once posted.
            std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
            SteamAPICall_t call = PostCallResult(RemoteStorageFileReadAsyncComplete_t::k_iCallback, &resp, sizeof(resp));
            auto posted = g_callResultMap.find(call);
            if (posted != g_callResultMap.end() && posted->second.data.size() >= sizeof(resp)) {
                resp.m_hFileReadAsync = call;
                memcpy(posted->second.data.data(), &resp, sizeof(resp));
            }
            if (resp.m_eResult == k_EResultOK) m_asyncReads[call] = std::move(data);
            return call;
        }
        virtual bool FileReadAsyncComplete(SteamAPICall_t hReadCall, void *pvBuffer, uint32 cubToRead) override {
            std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
            auto it = m_asyncReads.find(hReadCall);
            if (it == m_asyncReads.end() || !pvBuffer) return false;
            bool ok = cubToRead >= it->second.size();
            if (ok && !it->second.empty()) memcpy(pvBuffer, it->second.data(), it->second.size());
            m_asyncReads.erase(it);
            return ok;
        }
        virtual bool FileForget(const char *pchFile) override { return true; }
        virtual bool FileDelete(const char *pchFile) override {
            if (pchFile) {
                DeleteFileW(SavePath(pchFile).c_str());
                return true;
            }
            return false;
        }
        virtual SteamAPICall_t FileShare(const char *pchFile) override { return 0; }
        virtual bool SetSyncPlatforms(const char *pchFile, ERemoteStoragePlatform eRemoteStoragePlatform) override { return true; }

        // Streams are buffered and written on Close, so a cancelled stream leaves the old file intact.
        virtual UGCFileWriteStreamHandle_t FileWriteStreamOpen(const char *pchFile) override {
            if (!pchFile || !*pchFile) return k_UGCFileStreamHandleInvalid;
            std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
            UGCFileWriteStreamHandle_t h = ++m_nextStream;
            m_writeStreams[h] = WriteStream{ pchFile, {} };
            return h;
        }
        virtual bool FileWriteStreamWriteChunk(UGCFileWriteStreamHandle_t writeHandle, const void *pvData, int32 cubData) override {
            if (cubData < 0 || (!pvData && cubData > 0)) return false;
            std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
            auto it = m_writeStreams.find(writeHandle);
            if (it == m_writeStreams.end()) return false;
            const uint8_t* bytes = static_cast<const uint8_t*>(pvData);
            it->second.data.insert(it->second.data.end(), bytes, bytes + cubData);
            return true;
        }
        virtual bool FileWriteStreamClose(UGCFileWriteStreamHandle_t writeHandle) override {
            WriteStream stream;
            {
                std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
                auto it = m_writeStreams.find(writeHandle);
                if (it == m_writeStreams.end()) return false;
                stream = std::move(it->second);
                m_writeStreams.erase(it);
            }
            return FileWrite(stream.file.c_str(), stream.data.data(), (int32)stream.data.size());
        }
        virtual bool FileWriteStreamCancel(UGCFileWriteStreamHandle_t writeHandle) override {
            std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
            return m_writeStreams.erase(writeHandle) > 0;
        }

        virtual bool FileExists(const char *pchFile) override {
            if (!pchFile) return false;
            return (GetFileAttributesW(SavePath(pchFile).c_str()) != INVALID_FILE_ATTRIBUTES);
        }
        virtual bool FilePersisted(const char *pchFile) override { return FileExists(pchFile); }
        virtual int32 GetFileSize(const char *pchFile) override {
            if (!pchFile) return 0;
            WIN32_FILE_ATTRIBUTE_DATA fad;
            if (GetFileAttributesExW(SavePath(pchFile).c_str(), GetFileExInfoStandard, &fad)) {
                return (int32)fad.nFileSizeLow;
            }
            return 0;
        }
        virtual int64 GetFileTimestamp(const char *pchFile) override { return ::time(NULL); }
        virtual ERemoteStoragePlatform GetSyncPlatforms(const char *pchFile) override { return k_ERemoteStoragePlatformAll; }
        struct CloudFileEntry {
            std::string name;
            int32 size = 0;
        };
        std::vector<CloudFileEntry> m_cloudFiles;

        static std::string Narrow(const std::wstring& text, UINT codePage) {
            if (text.empty()) return std::string();
            int n = WideCharToMultiByte(codePage, 0, text.data(), (int)text.size(), NULL, 0, NULL, NULL);
            std::string out((size_t)(n > 0 ? n : 0), '\0');
            if (n > 0) WideCharToMultiByte(codePage, 0, text.data(), (int)text.size(), &out[0], n, NULL, NULL);
            return out;
        }
        static void ScanCloudDir(const std::wstring& base, const std::wstring& prefix, UINT codePage, std::vector<CloudFileEntry>& out) {
            WIN32_FIND_DATAW fd = {};
            HANDLE hFind = FindFirstFileW((base + L"\\*").c_str(), &fd);
            if (hFind == INVALID_HANDLE_VALUE) return;
            do {
                if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
                const std::wstring rel = prefix.empty() ? std::wstring(fd.cFileName) : (prefix + L"/" + fd.cFileName);
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                    ScanCloudDir(base + L"\\" + fd.cFileName, rel, codePage, out);
                } else {
                    CloudFileEntry e;
                    e.name = Narrow(rel, codePage);
                    e.size = (int32)fd.nFileSizeLow;
                    out.push_back(std::move(e));
                }
            } while (FindNextFileW(hFind, &fd));
            FindClose(hFind);
        }
        void RefreshCloudIndex() {
            m_cloudFiles.clear();
            const std::wstring cloudRoot = ReFixOverlay::CloudFolder(g_appID);
            const bool hasOverlayCloud = !cloudRoot.empty();
            const std::wstring base = hasOverlayCloud ? cloudRoot : L"saves";
            ScanCloudDir(base, L"", hasOverlayCloud ? CP_UTF8 : CP_ACP, m_cloudFiles);
            std::sort(m_cloudFiles.begin(), m_cloudFiles.end(), [](const CloudFileEntry& a, const CloudFileEntry& b) {
                return a.name < b.name;
            });
        }
        virtual int32 GetFileCount() override {
            std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
            RefreshCloudIndex();
            return (int32)m_cloudFiles.size();
        }
        virtual const char *GetFileNameAndSize(int iFile, int32 *pnFileSizeInBytes) override {
            std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
            if (m_cloudFiles.empty()) RefreshCloudIndex();
            if (iFile < 0 || (size_t)iFile >= m_cloudFiles.size()) {
                if (pnFileSizeInBytes) *pnFileSizeInBytes = 0;
                return "";
            }
            if (pnFileSizeInBytes) *pnFileSizeInBytes = m_cloudFiles[(size_t)iFile].size;
            return m_cloudFiles[(size_t)iFile].name.c_str();
        }
        virtual bool GetQuota(uint64 *pnTotalBytes, uint64 *puAvailableBytes) override {
            if (pnTotalBytes) *pnTotalBytes = 107374182400ULL; // 100 GB
            if (puAvailableBytes) *puAvailableBytes = 107374182400ULL;
            return true;
        }
        virtual bool IsCloudEnabledForAccount() override { return true; }
        virtual bool IsCloudEnabledForApp() override { return true; }
        virtual void SetCloudEnabledForApp(bool bEnabled) override {}

        virtual SteamAPICall_t UGCDownload(UGCHandle_t hContent, uint32 unPriority) override { return 0; }
        virtual bool GetUGCDownloadProgress(UGCHandle_t hContent, int32 *pnBytesDownloaded, int32 *pnBytesExpected) override { return false; }
        virtual bool GetUGCDetails(UGCHandle_t hContent, AppId_t *pnAppID, char **ppchName, int32 *pnFileSizeInBytes, CSteamID *pSteamIDOwner) override { return false; }
        virtual int32 UGCRead(UGCHandle_t hContent, void *pvData, int32 cubDataToRead, uint32 cOffset, EUGCReadAction eAction) override { return 0; }
        virtual int32 GetCachedUGCCount() override { return 0; }
        virtual UGCHandle_t GetCachedUGCHandle(int32 iCachedContent) override { return 0; }

        virtual SteamAPICall_t PublishWorkshopFile(const char *pchFile, const char *pchPreviewFile, AppId_t nConsumerAppId, const char *pchTitle, const char *pchDescription, ERemoteStoragePublishedFileVisibility eVisibility, SteamParamStringArray_t *pTags, EWorkshopFileType eWorkshopFileType) override { return 0; }
        virtual PublishedFileUpdateHandle_t CreatePublishedFileUpdateRequest(PublishedFileId_t unPublishedFileId) override { return 1; }
        virtual bool UpdatePublishedFileFile(PublishedFileUpdateHandle_t updateHandle, const char *pchFile) override { return true; }
        virtual bool UpdatePublishedFilePreviewFile(PublishedFileUpdateHandle_t updateHandle, const char *pchPreviewFile) override { return true; }
        virtual bool UpdatePublishedFileTitle(PublishedFileUpdateHandle_t updateHandle, const char *pchTitle) override { return true; }
        virtual bool UpdatePublishedFileDescription(PublishedFileUpdateHandle_t updateHandle, const char *pchDescription) override { return true; }
        virtual bool UpdatePublishedFileVisibility(PublishedFileUpdateHandle_t updateHandle, ERemoteStoragePublishedFileVisibility eVisibility) override { return true; }
        virtual bool UpdatePublishedFileTags(PublishedFileUpdateHandle_t updateHandle, SteamParamStringArray_t *pTags) override { return true; }
        virtual SteamAPICall_t CommitPublishedFileUpdate(PublishedFileUpdateHandle_t updateHandle) override { return 0; }
        virtual SteamAPICall_t GetPublishedFileDetails(PublishedFileId_t unPublishedFileId, uint32 unMaxSecondsOld) override { return 0; }
        virtual SteamAPICall_t DeletePublishedFile(PublishedFileId_t unPublishedFileId) override { return 0; }
        virtual SteamAPICall_t EnumerateUserPublishedFiles(uint32 unStartIndex) override { return 0; }
        virtual SteamAPICall_t SubscribePublishedFile(PublishedFileId_t unPublishedFileId) override { return 0; }
        virtual SteamAPICall_t EnumerateUserSubscribedFiles(uint32 unStartIndex) override { return 0; }
        virtual SteamAPICall_t UnsubscribePublishedFile(PublishedFileId_t unPublishedFileId) override { return 0; }
        virtual bool UpdatePublishedFileSetChangeDescription(PublishedFileUpdateHandle_t updateHandle, const char *pchChangeDescription) override { return true; }
        virtual SteamAPICall_t GetPublishedItemVoteDetails(PublishedFileId_t unPublishedFileId) override { return 0; }
        virtual SteamAPICall_t UpdateUserPublishedItemVote(PublishedFileId_t unPublishedFileId, bool bVoteUp) override { return 0; }
        virtual SteamAPICall_t GetUserPublishedItemVoteDetails(PublishedFileId_t unPublishedFileId) override { return 0; }
        virtual SteamAPICall_t EnumerateUserSharedWorkshopFiles(CSteamID steamId, uint32 unStartIndex, SteamParamStringArray_t *pRequiredTags, SteamParamStringArray_t *pExcludedTags) override { return 0; }
        virtual SteamAPICall_t PublishVideo(EWorkshopVideoProvider eVideoProvider, const char *pchVideoAccount, const char *pchVideoIdentifier, const char *pchPreviewFile, AppId_t nConsumerAppId, const char *pchTitle, const char *pchDescription, ERemoteStoragePublishedFileVisibility eVisibility, SteamParamStringArray_t *pTags) override { return 0; }
        virtual SteamAPICall_t SetUserPublishedFileAction(PublishedFileId_t unPublishedFileId, EWorkshopFileAction eAction) override { return 0; }
        virtual SteamAPICall_t EnumeratePublishedFilesByUserAction(EWorkshopFileAction eAction, uint32 unStartIndex) override { return 0; }
        virtual SteamAPICall_t EnumeratePublishedWorkshopFiles(EWorkshopEnumerationType eEnumerationType, uint32 unStartIndex, uint32 unCount, uint32 unDays, SteamParamStringArray_t *pTags, SteamParamStringArray_t *pUserTags) override { return 0; }

        virtual SteamAPICall_t UGCDownloadToLocation(UGCHandle_t hContent, const char *pchLocation, uint32 unPriority) override { return 0; }

        virtual int32 GetLocalFileChangeCount() override { return 0; }
        virtual const char *GetLocalFileChange(int iFile, ERemoteStorageLocalFileChange *pEChangeType, ERemoteStorageFilePathType *pEFilePathType) override { return ""; }
        virtual bool BeginFileWriteBatch() override { return true; }
        virtual bool EndFileWriteBatch() override { return true; }
    };
    static CSteamRemoteStorageEmu g_steamRemoteStorageInstance;

    // --- ISteamUGC (Generic Workshop & Local Content Provider) ---
    struct LocalUGCItem {
        PublishedFileId_t id = 0;
        std::string title;
        std::string description;
        std::string folder;
        std::string previewFile;
        uint64_t fileSize = 0;
        uint32_t timestamp = 0;
    };

    class CSteamUGCEmu : public ISteamUGC {
    private:
        std::mutex m_ugcMutex;
        std::map<PublishedFileId_t, LocalUGCItem> m_items;
        std::map<UGCQueryHandle_t, std::vector<PublishedFileId_t>> m_queries;
        UGCQueryHandle_t m_nextQuery = 1;
        bool m_scanned = false;

        void EnsureScanned() {
            std::lock_guard<std::mutex> lock(m_ugcMutex);
            if (m_scanned) return;
            m_scanned = true;

            wchar_t exePath[MAX_PATH] = {};
            GetModuleFileNameW(nullptr, exePath, MAX_PATH);
            std::wstring baseDir = exePath;
            size_t slash = baseDir.find_last_of(L"\\/");
            if (slash != std::wstring::npos) baseDir = baseDir.substr(0, slash);

            std::vector<std::wstring> scanPaths = {
                baseDir + L"\\maps\\workshop",
                baseDir + L"\\workshop\\content\\" + std::to_wstring(g_appID),
                baseDir + L"\\..\\workshop\\content\\" + std::to_wstring(g_appID)
            };

            for (const auto& sp : scanPaths) {
                WIN32_FIND_DATAW fd;
                HANDLE hFind = FindFirstFileW((sp + L"\\*").c_str(), &fd);
                if (hFind == INVALID_HANDLE_VALUE) continue;
                do {
                    if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
                    if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
                    PublishedFileId_t fileId = _wcstoui64(fd.cFileName, nullptr, 10);
                    if (fileId == 0) continue;

                    LocalUGCItem item;
                    item.id = fileId;
                    std::wstring itemDir = sp + L"\\" + fd.cFileName;
                    char utf8Dir[MAX_PATH * 2] = {};
                    WideCharToMultiByte(CP_UTF8, 0, itemDir.c_str(), -1, utf8Dir, sizeof(utf8Dir), nullptr, nullptr);
                    item.folder = utf8Dir;

                    // Search for .bsp or file inside
                    WIN32_FIND_DATAW fInner;
                    HANDLE hInner = FindFirstFileW((itemDir + L"\\*").c_str(), &fInner);
                    if (hInner != INVALID_HANDLE_VALUE) {
                        do {
                            std::wstring fn = fInner.cFileName;
                            if (fn.size() > 4 && fn.substr(fn.size() - 4) == L".bsp") {
                                char utf8Title[MAX_PATH] = {}; WideCharToMultiByte(CP_UTF8, 0, fn.substr(0, fn.size() - 4).c_str(), -1, utf8Title, sizeof(utf8Title), nullptr, nullptr); item.title = utf8Title;
                                item.fileSize = ((uint64_t)fInner.nFileSizeHigh << 32) | fInner.nFileSizeLow;
                                item.timestamp = fInner.ftLastWriteTime.dwLowDateTime;
                            } else if (fn.find(L"thumb") != std::wstring::npos && fn.find(L".jpg") != std::wstring::npos) {
                                std::wstring pvw = itemDir + L"\\" + fn;
                                char utf8Pvw[MAX_PATH * 2] = {};
                                WideCharToMultiByte(CP_UTF8, 0, pvw.c_str(), -1, utf8Pvw, sizeof(utf8Pvw), nullptr, nullptr);
                                item.previewFile = utf8Pvw;
                            }
                        } while (FindNextFileW(hInner, &fInner));
                        FindClose(hInner);
                    }
                    if (item.title.empty()) {
                        char idBuf[64];
                        sprintf_s(idBuf, "%llu", (unsigned long long)fileId);
                        item.title = std::string("Workshop Item ") + idBuf;
                    }
                    item.description = item.title;
                    m_items[fileId] = item;
                } while (FindNextFileW(hFind, &fd));
                FindClose(hFind);
            }

            if (!m_items.empty()) {
                std::vector<std::wstring> subFiles = {
                    baseDir + L"\\subscribed_file_ids.txt"
                };
                for (const auto& sf : subFiles) {
                    std::ofstream ofs(sf, std::ios::binary | std::ios::trunc);
                    if (ofs.is_open()) {
                        for (const auto& [id, itm] : m_items) {
                            ofs << id << "\n";
                        }
                    }
                }
            }
            ReFixLog("[UnrealSteam] CSteamUGCEmu: Scanned %zu local workshop items", m_items.size());
        }

    public:
        virtual UGCQueryHandle_t CreateQueryUserUGCRequest(AccountID_t unAccountID, EUserUGCList eListType, EUGCMatchingUGCType eMatchingUGCType, EUserUGCListSortOrder eSortOrder, AppId_t nCreatorAppID, AppId_t nConsumerAppID, uint32 unPage) override {
            EnsureScanned();
            std::lock_guard<std::mutex> lock(m_ugcMutex);
            UGCQueryHandle_t h = ++m_nextQuery;
            auto& q = m_queries[h];
            for (const auto& [id, itm] : m_items) q.push_back(id);
            return h;
        }
        virtual UGCQueryHandle_t CreateQueryAllUGCRequest(EUGCQuery eQueryType, EUGCMatchingUGCType eMatchingeMatchingUGCTypeFileType, AppId_t nCreatorAppID, AppId_t nConsumerAppID, uint32 unPage) override {
            EnsureScanned();
            std::lock_guard<std::mutex> lock(m_ugcMutex);
            UGCQueryHandle_t h = ++m_nextQuery;
            auto& q = m_queries[h];
            for (const auto& [id, itm] : m_items) q.push_back(id);
            return h;
        }
        virtual UGCQueryHandle_t CreateQueryAllUGCRequest(EUGCQuery eQueryType, EUGCMatchingUGCType eMatchingeMatchingUGCTypeFileType, AppId_t nCreatorAppID, AppId_t nConsumerAppID, const char *pchCursor) override {
            EnsureScanned();
            std::lock_guard<std::mutex> lock(m_ugcMutex);
            UGCQueryHandle_t h = ++m_nextQuery;
            auto& q = m_queries[h];
            for (const auto& [id, itm] : m_items) q.push_back(id);
            return h;
        }
        virtual UGCQueryHandle_t CreateQueryUGCDetailsRequest(PublishedFileId_t *pvecPublishedFileID, uint32 unNumPublishedFileIDs) override {
            EnsureScanned();
            std::lock_guard<std::mutex> lock(m_ugcMutex);
            UGCQueryHandle_t h = ++m_nextQuery;
            auto& q = m_queries[h];
            if (pvecPublishedFileID) {
                for (uint32 i = 0; i < unNumPublishedFileIDs; ++i) q.push_back(pvecPublishedFileID[i]);
            }
            return h;
        }
        virtual SteamAPICall_t SendQueryUGCRequest(UGCQueryHandle_t handle) override {
            EnsureScanned();
            SteamUGCQueryCompleted_t resp = {};
            resp.m_handle = handle;
            resp.m_eResult = k_EResultOK;
            {
                std::lock_guard<std::mutex> lock(m_ugcMutex);
                auto it = m_queries.find(handle);
                if (it != m_queries.end()) {
                    resp.m_unNumResultsReturned = (uint32)it->second.size();
                    resp.m_unTotalMatchingResults = resp.m_unNumResultsReturned;
                }
            }
            return PostCallResult(SteamUGCQueryCompleted_t::k_iCallback, &resp, sizeof(resp));
        }
        virtual bool GetQueryUGCResult(UGCQueryHandle_t handle, uint32 index, SteamUGCDetails_t *pDetails) override {
            if (!pDetails) return false;
            EnsureScanned();
            std::lock_guard<std::mutex> lock(m_ugcMutex);
            auto itQ = m_queries.find(handle);
            if (itQ == m_queries.end() || index >= itQ->second.size()) return false;
            PublishedFileId_t fileId = itQ->second[index];
            auto itItem = m_items.find(fileId);
            if (itItem == m_items.end()) return false;

            const auto& itm = itItem->second;
            memset(pDetails, 0, sizeof(*pDetails));
            pDetails->m_nPublishedFileId = itm.id;
            pDetails->m_eResult = k_EResultOK;
            pDetails->m_eFileType = k_EWorkshopFileTypeCommunity;
            pDetails->m_nCreatorAppID = g_appID;
            pDetails->m_nConsumerAppID = g_appID;
            strncpy_s(pDetails->m_rgchTitle, itm.title.c_str(), _TRUNCATE);
            strncpy_s(pDetails->m_rgchDescription, itm.description.c_str(), _TRUNCATE);
            pDetails->m_ulSteamIDOwner = g_localSteamID;
            pDetails->m_rtimeCreated = itm.timestamp;
            pDetails->m_rtimeUpdated = itm.timestamp;
            pDetails->m_eVisibility = k_ERemoteStoragePublishedFileVisibilityPublic;
            pDetails->m_bAcceptedForUse = true;
            strncpy_s(pDetails->m_rgchTags, "map", _TRUNCATE);
            pDetails->m_nFileSize = (int32)std::min<uint64_t>(itm.fileSize, 0x7FFFFFFF);
            pDetails->m_unVotesUp = 100;
            pDetails->m_flScore = 5.0f;
            return true;
        }
        virtual uint32 GetQueryUGCNumTags(UGCQueryHandle_t handle, uint32 index) override { return 0; }
        virtual bool GetQueryUGCTag(UGCQueryHandle_t handle, uint32 index, uint32 indexTag, char* pchValue, uint32 cchValueSize) override { return false; }
        virtual bool GetQueryUGCTagDisplayName(UGCQueryHandle_t handle, uint32 index, uint32 indexTag, char* pchValue, uint32 cchValueSize) override { return false; }
        virtual bool GetQueryUGCPreviewURL(UGCQueryHandle_t handle, uint32 index, char *pchURL, uint32 cchURLSize) override {
            if (!pchURL || cchURLSize == 0) return false;
            EnsureScanned();
            std::lock_guard<std::mutex> lock(m_ugcMutex);
            auto itQ = m_queries.find(handle);
            if (itQ == m_queries.end() || index >= itQ->second.size()) return false;
            auto itItem = m_items.find(itQ->second[index]);
            if (itItem == m_items.end() || itItem->second.previewFile.empty()) return false;
            strncpy_s(pchURL, cchURLSize, itItem->second.previewFile.c_str(), _TRUNCATE);
            return true;
        }
        virtual bool GetQueryUGCMetadata(UGCQueryHandle_t handle, uint32 index, char *pchMetadata, uint32 cchMetadatasize) override { return false; }
        virtual bool GetQueryUGCChildren(UGCQueryHandle_t handle, uint32 index, PublishedFileId_t* pvecPublishedFileID, uint32 cMaxEntries) override { return false; }
        virtual bool GetQueryUGCStatistic(UGCQueryHandle_t handle, uint32 index, EItemStatistic eStatType, uint64 *pStatValue) override { return false; }
        virtual uint32 GetQueryUGCNumAdditionalPreviews(UGCQueryHandle_t handle, uint32 index) override { return 0; }
        virtual bool GetQueryUGCAdditionalPreview(UGCQueryHandle_t handle, uint32 index, uint32 previewIndex, char *pchURLOrVideoID, uint32 cchURLSize, char *pchOriginalFileName, uint32 cchOriginalFileNameSize, EItemPreviewType *pPreviewType) override { return false; }
        virtual uint32 GetQueryUGCNumKeyValueTags(UGCQueryHandle_t handle, uint32 index) override { return 0; }
        virtual bool GetQueryUGCKeyValueTag(UGCQueryHandle_t handle, uint32 index, uint32 keyValueTagIndex, char *pchKey, uint32 cchKeySize, char *pchValue, uint32 cchValueSize) override { return false; }
        virtual bool GetQueryUGCKeyValueTag(UGCQueryHandle_t handle, uint32 index, const char *pchKey, char *pchValue, uint32 cchValueSize) override { return false; }
        virtual uint32 GetNumSupportedGameVersions(UGCQueryHandle_t handle, uint32 index) override { return 0; }
        virtual bool GetSupportedGameVersionData(UGCQueryHandle_t handle, uint32 index, uint32 versionIndex, char *pchGameBranchMin, char *pchGameBranchMax, uint32 cchGameBranchSize) override { return false; }
        virtual uint32 GetQueryUGCContentDescriptors(UGCQueryHandle_t handle, uint32 index, EUGCContentDescriptorID *pvecDescriptors, uint32 cMaxEntries) override { return 0; }
        virtual bool ReleaseQueryUGCRequest(UGCQueryHandle_t handle) override { return true; }
        virtual bool AddRequiredTag(UGCQueryHandle_t handle, const char *pTagName) override { return true; }
        virtual bool AddRequiredTagGroup(UGCQueryHandle_t handle, const SteamParamStringArray_t *pTagGroups) override { return true; }
        virtual bool AddExcludedTag(UGCQueryHandle_t handle, const char *pTagName) override { return true; }
        virtual bool SetReturnOnlyIDs(UGCQueryHandle_t handle, bool bReturnOnlyIDs) override { return true; }
        virtual bool SetReturnKeyValueTags(UGCQueryHandle_t handle, bool bReturnKeyValueTags) override { return true; }
        virtual bool SetReturnLongDescription(UGCQueryHandle_t handle, bool bReturnLongDescription) override { return true; }
        virtual bool SetReturnMetadata(UGCQueryHandle_t handle, bool bReturnMetadata) override { return true; }
        virtual bool SetReturnChildren(UGCQueryHandle_t handle, bool bReturnChildren) override { return true; }
        virtual bool SetReturnAdditionalPreviews(UGCQueryHandle_t handle, bool bReturnAdditionalPreviews) override { return true; }
        virtual bool SetReturnTotalOnly(UGCQueryHandle_t handle, bool bReturnTotalOnly) override { return true; }
        virtual bool SetReturnPlaytimeStats(UGCQueryHandle_t handle, uint32 unDays) override { return true; }
        virtual bool SetLanguage(UGCQueryHandle_t handle, const char *pchLanguage) override { return true; }
        virtual bool SetAllowCachedResponse(UGCQueryHandle_t handle, uint32 unMaxAgeSeconds) override { return true; }
        virtual bool SetAdminQuery(UGCUpdateHandle_t handle, bool bAdminQuery) override { return true; }
        virtual bool SetCloudFileNameFilter(UGCQueryHandle_t handle, const char *pMatchCloudFileName) override { return true; }
        virtual bool SetMatchAnyTag(UGCQueryHandle_t handle, bool bMatchAnyTag) override { return true; }
        virtual bool SetSearchText(UGCQueryHandle_t handle, const char *pSearchText) override { return true; }
        virtual bool SetRankedByTrendDays(UGCQueryHandle_t handle, uint32 unDays) override { return true; }
        virtual bool SetTimeCreatedDateRange(UGCQueryHandle_t handle, RTime32 rtStart, RTime32 rtEnd) override { return true; }
        virtual bool SetTimeUpdatedDateRange(UGCQueryHandle_t handle, RTime32 rtStart, RTime32 rtEnd) override { return true; }
        virtual bool AddRequiredKeyValueTag(UGCQueryHandle_t handle, const char *pKey, const char *pValue) override { return true; }
        virtual SteamAPICall_t RequestUGCDetails(PublishedFileId_t nPublishedFileID, uint32 unMaxAgeSeconds) override { return 0; }
        virtual SteamAPICall_t CreateItem(AppId_t nConsumerAppId, EWorkshopFileType eFileType) override { return 0; }
        virtual UGCUpdateHandle_t StartItemUpdate(AppId_t nConsumerAppId, PublishedFileId_t nPublishedFileId) override { return 1; }
        virtual bool SetItemTitle(UGCUpdateHandle_t handle, const char *pchTitle) override { return true; }
        virtual bool SetItemDescription(UGCUpdateHandle_t handle, const char *pchDescription) override { return true; }
        virtual bool SetItemUpdateLanguage(UGCUpdateHandle_t handle, const char *pchLanguage) override { return true; }
        virtual bool SetItemMetadata(UGCUpdateHandle_t handle, const char *pchMetaData) override { return true; }
        virtual bool SetItemVisibility(UGCUpdateHandle_t handle, ERemoteStoragePublishedFileVisibility eVisibility) override { return true; }
        virtual bool SetItemTags(UGCUpdateHandle_t updateHandle, const SteamParamStringArray_t *pTags, bool bAllowAdminTags = false) override { return true; }
        virtual bool SetItemContent(UGCUpdateHandle_t handle, const char *pszContentFolder) override { return true; }
        virtual bool SetItemPreview(UGCUpdateHandle_t handle, const char *pszPreviewFile) override { return true; }
        virtual bool SetAllowLegacyUpload(UGCUpdateHandle_t handle, bool bAllowLegacyUpload) override { return true; }
        virtual bool RemoveAllItemKeyValueTags(UGCUpdateHandle_t handle) override { return true; }
        virtual bool RemoveItemKeyValueTags(UGCUpdateHandle_t handle, const char *pchKey) override { return true; }
        virtual bool AddItemKeyValueTag(UGCUpdateHandle_t handle, const char *pchKey, const char *pchValue) override { return true; }
        virtual bool AddItemPreviewFile(UGCUpdateHandle_t handle, const char *pszPreviewFile, EItemPreviewType type) override { return true; }
        virtual bool AddItemPreviewVideo(UGCUpdateHandle_t handle, const char *pszVideoID) override { return true; }
        virtual bool UpdateItemPreviewFile(UGCUpdateHandle_t handle, uint32 index, const char *pszPreviewFile) override { return true; }
        virtual bool UpdateItemPreviewVideo(UGCUpdateHandle_t handle, uint32 index, const char *pszVideoID) override { return true; }
        virtual bool RemoveItemPreview(UGCUpdateHandle_t handle, uint32 index) override { return true; }
        virtual bool AddContentDescriptor(UGCUpdateHandle_t handle, EUGCContentDescriptorID descid) override { return true; }
        virtual bool RemoveContentDescriptor(UGCUpdateHandle_t handle, EUGCContentDescriptorID descid) override { return true; }
        virtual bool SetRequiredGameVersions(UGCUpdateHandle_t handle, const char *pszGameBranchMin, const char *pszGameBranchMax) override { return true; }
        virtual SteamAPICall_t SubmitItemUpdate(UGCUpdateHandle_t handle, const char *pchChangeNote) override { return 0; }
        virtual EItemUpdateStatus GetItemUpdateProgress(UGCUpdateHandle_t handle, uint64 *punBytesProcessed, uint64 *punBytesTotal) override {
            return k_EItemUpdateStatusInvalid;
        }
        virtual SteamAPICall_t SetUserItemVote(PublishedFileId_t nPublishedFileId, bool bVoteUp) override { return 0; }
        virtual SteamAPICall_t GetUserItemVote(PublishedFileId_t nPublishedFileId) override { return 0; }
        virtual SteamAPICall_t AddItemToFavorites(AppId_t nAppId, PublishedFileId_t nPublishedFileId) override { return 0; }
        virtual SteamAPICall_t RemoveItemFromFavorites(AppId_t nAppId, PublishedFileId_t nPublishedFileId) override { return 0; }
        virtual SteamAPICall_t SubscribeItem(PublishedFileId_t nPublishedFileId) override { return 0; }
        virtual SteamAPICall_t UnsubscribeItem(PublishedFileId_t nPublishedFileId) override { return 0; }
        virtual uint32 GetNumSubscribedItems(bool bIncludeLocallyDisabled = false) override {
            EnsureScanned();
            std::lock_guard<std::mutex> lock(m_ugcMutex);
            return (uint32)m_items.size();
        }
        virtual uint32 GetSubscribedItems(PublishedFileId_t *pvecPublishedFileID, uint32 cMaxEntries, bool bIncludeLocallyDisabled = false) override {
            EnsureScanned();
            std::lock_guard<std::mutex> lock(m_ugcMutex);
            uint32 copied = 0;
            for (const auto& [id, itm] : m_items) {
                if (copied >= cMaxEntries) break;
                if (pvecPublishedFileID) pvecPublishedFileID[copied] = id;
                copied++;
            }
            return copied;
        }
        virtual uint32 GetItemState(PublishedFileId_t nPublishedFileId) override {
            EnsureScanned();
            std::lock_guard<std::mutex> lock(m_ugcMutex);
            if (m_items.find(nPublishedFileId) != m_items.end()) {
                return 1 | 4; // k_EItemStateSubscribed | k_EItemStateInstalled
            }
            return k_EItemStateNone;
        }
        virtual bool GetItemInstallInfo(PublishedFileId_t nPublishedFileId, uint64 *punSizeOnDisk, char *pchFolder, uint32 cchFolderBufferSize, uint32 *punTimeStamp) override {
            EnsureScanned();
            std::lock_guard<std::mutex> lock(m_ugcMutex);
            auto it = m_items.find(nPublishedFileId);
            if (it == m_items.end()) return false;
            if (punSizeOnDisk) *punSizeOnDisk = it->second.fileSize;
            if (punTimeStamp) *punTimeStamp = it->second.timestamp;
            if (pchFolder && cchFolderBufferSize > 0) {
                strncpy_s(pchFolder, cchFolderBufferSize, it->second.folder.c_str(), _TRUNCATE);
            }
            return true;
        }
        virtual bool GetItemDownloadInfo(PublishedFileId_t nPublishedFileId, uint64 *punBytesDownloaded, uint64 *punBytesTotal) override { return false; }
        virtual bool DownloadItem(PublishedFileId_t nPublishedFileId, bool bHighPriority) override { return false; }
        virtual bool BInitWorkshopForGameServer(DepotId_t unWorkshopDepotID, const char *pszFolder) override { return true; }
        virtual void SuspendDownloads(bool bSuspend) override {}
        virtual SteamAPICall_t StartPlaytimeTracking(PublishedFileId_t *pvecPublishedFileID, uint32 unNumPublishedFileIDs) override { return 0; }
        virtual SteamAPICall_t StopPlaytimeTracking(PublishedFileId_t *pvecPublishedFileID, uint32 unNumPublishedFileIDs) override { return 0; }
        virtual SteamAPICall_t StopPlaytimeTrackingForAllItems() override { return 0; }
        virtual SteamAPICall_t AddDependency(PublishedFileId_t nParentPublishedFileID, PublishedFileId_t nChildPublishedFileId) override { return 0; }
        virtual SteamAPICall_t RemoveDependency(PublishedFileId_t nParentPublishedFileID, PublishedFileId_t nChildPublishedFileId) override { return 0; }
        virtual SteamAPICall_t AddAppDependency(PublishedFileId_t nPublishedFileID, AppId_t nAppID) override { return 0; }
        virtual SteamAPICall_t RemoveAppDependency(PublishedFileId_t nPublishedFileID, AppId_t nAppID) override { return 0; }
        virtual SteamAPICall_t GetAppDependencies(PublishedFileId_t nPublishedFileID) override { return 0; }
        virtual SteamAPICall_t DeleteItem(PublishedFileId_t nPublishedFileID) override { return 0; }
        virtual bool ShowWorkshopEULA() override { return false; }
        virtual SteamAPICall_t GetWorkshopEULAStatus() override { return 0; }
        virtual uint32 GetUserContentDescriptorPreferences(EUGCContentDescriptorID *pvecDescriptors, uint32 cMaxEntries) override { return 0; }
        virtual bool SetItemsDisabledLocally(PublishedFileId_t *pvecPublishedFileIDs, uint32 unNumPublishedFileIDs, bool bDisabledLocally) override { return true; }
        virtual bool SetSubscriptionsLoadOrder(PublishedFileId_t *pvecPublishedFileIDs, uint32 unNumPublishedFileIDs) override { return true; }
        virtual bool MarkDownloadedItemAsUnused(PublishedFileId_t nPublishedFileID) override { return true; }
        virtual uint32 GetNumDownloadedItems() override { return 0; }
        virtual uint32 GetDownloadedItems(PublishedFileId_t *pvecPublishedFileIDs, uint32 cMaxEntries) override { return 0; }
    };
    static CSteamUGCEmu g_steamUGCInstance;

    // --- ISteamGameServer ---
    class CSteamGameServerEmu : public ISteamGameServer {
    public:
        virtual bool InitGameServer(uint32 unIP, uint16 usGamePort, uint16 usQueryPort, uint32 unFlags, AppId_t nGameAppId, const char *pchVersion) override {
            ReFixLog("[UnrealSteam] InitGameServer: port=%u, queryPort=%u, appID=%u", usGamePort, usQueryPort, nGameAppId);
            g_bGameServerInitialized = true;
            uint16_t effectivePort = SteamP2PHook::GetRemappedPort(usGamePort);
            if (!effectivePort) effectivePort = usGamePort;
            uint64_t gsSteamId = this->GetSteamID().ConvertToUint64();
            SteamP2PHook::RegisterPeerAlias(gsSteamId, g_localSteamID);
            SteamP2PHook::RegisterGameServerPort(g_localSteamID, effectivePort);
            SteamP2PHook::RegisterGameServerPort(gsSteamId, effectivePort);
            PublishLocalServer(effectivePort);
            return true;
        }
        virtual void SetProduct(const char *pszProduct) override {}
        virtual void SetGameDescription(const char *pszGameDescription) override {}
        virtual void SetModDir(const char *pszModDir) override {}
        virtual void SetDedicatedServer(bool bDedicated) override {}
        virtual void LogOn(const char *pszToken) override {
            SteamServersConnected_t resp = {};
            QueuedCallbackItem item;
            item.iCallback = SteamServersConnected_t::k_iCallback;
            item.data.assign((const uint8_t*)&resp, (const uint8_t*)&resp + sizeof(resp));
            item.isGameServer = true;
            item.triggerTime = std::chrono::steady_clock::now();
            g_callbackQueue.push_back(item);

            // There is no VAC on LAN: a server claiming VAC-secure makes Source refuse clients started with
            // -insecure (or any client not validated by Steam), so the policy reports an insecure server.
            GSPolicyResponse_t pol = {};
            pol.m_bSecure = 0;
            QueuedCallbackItem itemPol;
            itemPol.iCallback = GSPolicyResponse_t::k_iCallback;
            itemPol.data.assign((const uint8_t*)&pol, (const uint8_t*)&pol + sizeof(pol));
            itemPol.isGameServer = true;
            itemPol.triggerTime = std::chrono::steady_clock::now();
            g_callbackQueue.push_back(itemPol);
        }
        virtual void LogOnAnonymous() override { LogOn(nullptr); }
        virtual void LogOff() override {}
        virtual bool BLoggedOn() override { return true; }
        virtual bool BSecure() override { return false; }
        virtual CSteamID GetSteamID() override {
            return CSteamID(0x0110000100000000ULL | (uint64_t)((g_localSteamID & 0xFFFFFFFF) ^ 0x0000000012345678ULL));
        }
        virtual bool WasRestartRequested() override { return false; }
        virtual void SetMaxPlayerCount(int cPlayersMax) override {}
        virtual void SetBotPlayerCount(int cBotplayers) override {}
        virtual void SetServerName(const char *pszServerName) override {}
        virtual void SetMapName(const char *pszMapName) override {}
        virtual void SetPasswordProtected(bool bPasswordProtected) override {}
        virtual void SetSpectatorPort(uint16 unSpectatorPort) override {}
        virtual void SetSpectatorServerName(const char *pszSpectatorServerName) override {}
        virtual void ClearAllKeyValues() override {}
        virtual void SetKeyValue(const char *pKey, const char *pValue) override {}
        virtual void SetGameTags(const char *m_szGameTags) override {}
        virtual void SetGameData(const char *m_szGameData) override {}
        virtual void SetRegion(const char *pszRegion) override {}

        virtual bool SendUserConnectAndAuthenticate(uint32 unIPClient, const void *pvAuthBlob, uint32 cubAuthBlobSize, CSteamID *pSteamIDUser) override {
            CSteamID clientID(g_localSteamID ^ 0x01);
            if (pSteamIDUser) *pSteamIDUser = clientID;

            GSClientApprove_t resp = {};
            resp.m_SteamID = clientID;
            resp.m_OwnerSteamID = clientID;

            PostGameServerCallback(GSClientApprove_t::k_iCallback, &resp, sizeof(resp), 0.0);

            uint64_t sid = clientID.ConvertToUint64();
            if (sid != 0 && sid != g_localSteamID) {
                ReFix_SetLastRemoteClientSteamID(sid);
            }

            ReFixLog("[UnrealSteam] SendUserConnectAndAuthenticate: Approved client %llu", sid);
            if (refix::mods::GameFeatureRequested("csgo.gc")) {
                refix::gc::OnGameServerClientAuth(sid, 1);
            }
            return true;
        }

        virtual CSteamID CreateUnauthenticatedUserConnection() override {
            return CSteamID(g_localSteamID ^ 0x02);
        }
        virtual void SendUserDisconnect(CSteamID steamIDUser) override {}
        virtual bool BUpdateUserData(CSteamID steamIDUser, const char *pchPlayerName, uint32 uScore) override { return true; }

        virtual HAuthTicket GetAuthSessionTicket(void *pTicket, int cbMaxTicket, uint32 *pcbTicket, const SteamNetworkingIdentity *pSnid) override {
            return g_steamUserInstance.GetAuthSessionTicket(pTicket, cbMaxTicket, pcbTicket, pSnid);
        }
        virtual EBeginAuthSessionResult BeginAuthSession(const void *pAuthTicket, int cbAuthTicket, CSteamID steamID) override {
            return g_steamUserInstance.BeginAuthSession(pAuthTicket, cbAuthTicket, steamID);
        }
        virtual void EndAuthSession(CSteamID steamID) override {}
        virtual void CancelAuthTicket(HAuthTicket hAuthTicket) override { g_steamUserInstance.CancelAuthTicket(hAuthTicket); }
        virtual EUserHasLicenseForAppResult UserHasLicenseForApp(CSteamID steamID, AppId_t appID) override {
            return k_EUserHasLicenseResultHasLicense;
        }
        virtual bool RequestUserGroupStatus(CSteamID steamIDUser, CSteamID steamIDGroup) override { return true; }
        virtual void GetGameplayStats() override {}
        virtual SteamAPICall_t GetServerReputation() override { return 0; }
        virtual SteamIPAddress_t GetPublicIP() override {
            SteamIPAddress_t ip = {};
            ip.m_eType = k_ESteamIPTypeIPv4;
            std::string localIP = ReFixNet::GetLocalIP();
            if (!localIP.empty()) {
                unsigned int a = 0, b = 0, c = 0, d = 0;
                if (sscanf(localIP.c_str(), "%u.%u.%u.%u", &a, &b, &c, &d) == 4) {
                    ip.m_unIPv4 = (a << 24) | (b << 16) | (c << 8) | d;
                    return ip;
                }
            }
            ip.m_unIPv4 = 0x7F000001;
            return ip;
        }
        virtual bool HandleIncomingPacket(const void *pData, int cbData, uint32 srcIP, uint16 srcPort) override { return true; }
        virtual int GetNextOutgoingPacket(void *pOut, int cbMaxOut, uint32 *pNetAdr, uint16 *pPort) override { return 0; }
        virtual void SetAdvertiseServerActive(bool bActive) override {}
        virtual SteamAPICall_t AssociateWithClan(CSteamID steamIDClan) override { return 0; }
        virtual SteamAPICall_t ComputeNewPlayerCompatibility(CSteamID steamIDNewPlayer) override { return 0; }
        virtual void SetMasterServerHeartbeatInterval_DEPRECATED(int iHeartbeatInterval) override {}
        virtual void ForceMasterServerHeartbeat_DEPRECATED() override {}
    };
    static CSteamGameServerEmu g_steamGameServerInstance;

    // --- ISteamGameServer012 ABI Wrapper (Slot 24 = SendUserConnectAndAuthenticate) ---
    class CSteamGameServer012Emu : public ISteamGameServer012 {
    public:
        virtual bool InitGameServer(uint32 unIP, uint16 usGamePort, uint16 usQueryPort, uint32 unFlags, AppId_t nGameAppId, const char *pchVersion) override {
            return g_steamGameServerInstance.InitGameServer(unIP, usGamePort, usQueryPort, unFlags, nGameAppId, pchVersion);
        }
        virtual void SetProduct(const char *pszProduct) override { g_steamGameServerInstance.SetProduct(pszProduct); }
        virtual void SetGameDescription(const char *pszGameDescription) override { g_steamGameServerInstance.SetGameDescription(pszGameDescription); }
        virtual void SetModDir(const char *pszModDir) override { g_steamGameServerInstance.SetModDir(pszModDir); }
        virtual void SetDedicatedServer(bool bDedicated) override { g_steamGameServerInstance.SetDedicatedServer(bDedicated); }
        virtual void LogOn(const char *pszToken) override { g_steamGameServerInstance.LogOn(pszToken); }
        virtual void LogOnAnonymous() override { g_steamGameServerInstance.LogOnAnonymous(); }
        virtual void LogOff() override { g_steamGameServerInstance.LogOff(); }
        virtual bool BLoggedOn() override { return g_steamGameServerInstance.BLoggedOn(); }
        virtual bool BSecure() override { return g_steamGameServerInstance.BSecure(); }
        virtual CSteamID GetSteamID() override { return g_steamGameServerInstance.GetSteamID(); }
        virtual bool WasRestartRequested() override { return g_steamGameServerInstance.WasRestartRequested(); }
        virtual void SetMaxPlayerCount(int cPlayersMax) override { g_steamGameServerInstance.SetMaxPlayerCount(cPlayersMax); }
        virtual void SetBotPlayerCount(int cBotplayers) override { g_steamGameServerInstance.SetBotPlayerCount(cBotplayers); }
        virtual void SetServerName(const char *pszServerName) override { g_steamGameServerInstance.SetServerName(pszServerName); }
        virtual void SetMapName(const char *pszMapName) override { g_steamGameServerInstance.SetMapName(pszMapName); }
        virtual void SetPasswordProtected(bool bPasswordProtected) override { g_steamGameServerInstance.SetPasswordProtected(bPasswordProtected); }
        virtual void SetSpectatorPort(uint16 unSpectatorPort) override { g_steamGameServerInstance.SetSpectatorPort(unSpectatorPort); }
        virtual void SetSpectatorServerName(const char *pszSpectatorServerName) override { g_steamGameServerInstance.SetSpectatorServerName(pszSpectatorServerName); }
        virtual void ClearAllKeyValues() override { g_steamGameServerInstance.ClearAllKeyValues(); }
        virtual void SetKeyValue(const char *pKey, const char *pValue) override { g_steamGameServerInstance.SetKeyValue(pKey, pValue); }
        virtual void SetGameTags(const char *m_szGameTags) override { g_steamGameServerInstance.SetGameTags(m_szGameTags); }
        virtual void SetGameData(const char *m_szGameData) override { g_steamGameServerInstance.SetGameData(m_szGameData); }
        virtual void SetRegion(const char *pszRegion) override { g_steamGameServerInstance.SetRegion(pszRegion); }

        // Slot 24 in ISteamGameServer012!
        virtual bool SendUserConnectAndAuthenticate(uint32 unIPClient, const void *pvAuthBlob, uint32 cubAuthBlobSize, CSteamID *pSteamIDUser) override {
            return g_steamGameServerInstance.SendUserConnectAndAuthenticate(unIPClient, pvAuthBlob, cubAuthBlobSize, pSteamIDUser);
        }
        virtual CSteamID CreateUnauthenticatedUserConnection() override {
            return g_steamGameServerInstance.CreateUnauthenticatedUserConnection();
        }
        virtual void SendUserDisconnect(CSteamID steamIDUser) override {
            g_steamGameServerInstance.SendUserDisconnect(steamIDUser);
        }
        virtual bool BUpdateUserData(CSteamID steamIDUser, const char *pchPlayerName, uint32 uScore) override {
            return g_steamGameServerInstance.BUpdateUserData(steamIDUser, pchPlayerName, uScore);
        }

        virtual HAuthTicket GetAuthSessionTicket(void *pTicket, int cbMaxTicket, uint32 *pcbTicket) override {
            return g_steamGameServerInstance.GetAuthSessionTicket(pTicket, cbMaxTicket, pcbTicket, nullptr);
        }
        virtual EBeginAuthSessionResult BeginAuthSession(const void *pAuthTicket, int cbAuthTicket, CSteamID steamID) override {
            return g_steamGameServerInstance.BeginAuthSession(pAuthTicket, cbAuthTicket, steamID);
        }
        virtual void EndAuthSession(CSteamID steamID) override {
            g_steamGameServerInstance.EndAuthSession(steamID);
        }
        virtual void CancelAuthTicket(HAuthTicket hAuthTicket) override {
            g_steamGameServerInstance.CancelAuthTicket(hAuthTicket);
        }
        virtual EUserHasLicenseForAppResult UserHasLicenseForApp(CSteamID steamID, AppId_t appID) override {
            return g_steamGameServerInstance.UserHasLicenseForApp(steamID, appID);
        }
        virtual bool RequestUserGroupStatus(CSteamID steamIDUser, CSteamID steamIDGroup) override {
            return g_steamGameServerInstance.RequestUserGroupStatus(steamIDUser, steamIDGroup);
        }
        virtual void GetGameplayStats() override { g_steamGameServerInstance.GetGameplayStats(); }
        virtual SteamAPICall_t GetServerReputation() override { return g_steamGameServerInstance.GetServerReputation(); }
        virtual uint32 GetPublicIP_old() override { return 0x7F000001; }
        virtual bool HandleIncomingPacket(const void *pData, int cbData, uint32 srcIP, uint16 srcPort) override {
            return g_steamGameServerInstance.HandleIncomingPacket(pData, cbData, srcIP, srcPort);
        }
        virtual int GetNextOutgoingPacket(void *pOut, int cbMaxOut, uint32 *pNetAdr, uint16 *pPort) override {
            return g_steamGameServerInstance.GetNextOutgoingPacket(pOut, cbMaxOut, pNetAdr, pPort);
        }
        virtual void EnableHeartbeats(bool bActive) override { g_steamGameServerInstance.SetAdvertiseServerActive(bActive); }
        virtual void SetHeartbeatInterval(int iHeartbeatInterval) override {}
        virtual void ForceHeartbeat() override {}
        virtual SteamAPICall_t AssociateWithClan(CSteamID steamIDClan) override { return g_steamGameServerInstance.AssociateWithClan(steamIDClan); }
        virtual SteamAPICall_t ComputeNewPlayerCompatibility(CSteamID steamIDNewPlayer) override { return g_steamGameServerInstance.ComputeNewPlayerCompatibility(steamIDNewPlayer); }
    };
    static CSteamGameServer012Emu g_steamGameServer012Instance;

    // --- ISteamGameServerStats ---
    class CSteamGameServerStatsEmu : public ISteamGameServerStats {
    public:
        virtual SteamAPICall_t RequestUserStats(CSteamID steamIDUser) override {
            GSStatsReceived_t resp = {};
            resp.m_eResult = k_EResultOK;
            resp.m_steamIDUser = steamIDUser;
            return PostCallResult(GSStatsReceived_t::k_iCallback, &resp, sizeof(resp));
        }
        virtual bool GetUserStat(CSteamID steamIDUser, const char *pchName, int32 *pData) override {
            if (pData) *pData = 0; return true;
        }
        virtual bool GetUserStat(CSteamID steamIDUser, const char *pchName, float *pData) override {
            if (pData) *pData = 0.0f; return true;
        }
        virtual bool GetUserAchievement(CSteamID steamIDUser, const char *pchName, bool *pbAchieved) override {
            if (pbAchieved) *pbAchieved = false; return true;
        }
        virtual bool SetUserStat(CSteamID steamIDUser, const char *pchName, int32 nData) override { return true; }
        virtual bool SetUserStat(CSteamID steamIDUser, const char *pchName, float fData) override { return true; }
        virtual bool UpdateUserAvgRateStat(CSteamID steamIDUser, const char *pchName, float flCountThisSession, double dSessionLength) override { return true; }
        virtual bool SetUserAchievement(CSteamID steamIDUser, const char *pchName) override { return true; }
        virtual bool ClearUserAchievement(CSteamID steamIDUser, const char *pchName) override { return true; }
        virtual SteamAPICall_t StoreUserStats(CSteamID steamIDUser) override {
            GSStatsStored_t resp = {};
            resp.m_eResult = k_EResultOK;
            resp.m_steamIDUser = steamIDUser;
            return PostCallResult(GSStatsStored_t::k_iCallback, &resp, sizeof(resp));
        }
    };
    static CSteamGameServerStatsEmu g_steamGameServerStatsInstance;

    // --- ISteamHTTP ---
    class CSteamHTTPEmu : public ISteamHTTP {
    public:
        virtual HTTPRequestHandle CreateHTTPRequest(EHTTPMethod eHTTPRequestMethod, const char *pchAbsoluteURL) override { return 1; }
        virtual bool SetHTTPRequestContextValue(HTTPRequestHandle hRequest, uint64 ulContextValue) override { return true; }
        virtual bool SetHTTPRequestNetworkActivityTimeout(HTTPRequestHandle hRequest, uint32 unTimeoutSeconds) override { return true; }
        virtual bool SetHTTPRequestHeaderValue(HTTPRequestHandle hRequest, const char *pchHeaderName, const char *pchHeaderValue) override { return true; }
        virtual bool SetHTTPRequestGetOrPostParameter(HTTPRequestHandle hRequest, const char *pchParamName, const char *pchParamValue) override { return true; }
        virtual bool SendHTTPRequest(HTTPRequestHandle hRequest, SteamAPICall_t *pCallHandle) override {
            HTTPRequestCompleted_t resp = {};
            resp.m_hRequest = hRequest;
            resp.m_eStatusCode = k_EHTTPStatusCode200OK;
            resp.m_bRequestSuccessful = true;
            resp.m_unBodySize = 0;
            SteamAPICall_t call = PostCallResult(HTTPRequestCompleted_t::k_iCallback, &resp, sizeof(resp));
            if (pCallHandle) *pCallHandle = call;
            return true;
        }
        virtual bool SendHTTPRequestAndStreamResponse(HTTPRequestHandle hRequest, SteamAPICall_t *pCallHandle) override {
            return SendHTTPRequest(hRequest, pCallHandle);
        }
        virtual bool DeferHTTPRequest(HTTPRequestHandle hRequest) override { return true; }
        virtual bool PrioritizeHTTPRequest(HTTPRequestHandle hRequest) override { return true; }
        virtual bool GetHTTPResponseHeaderSize(HTTPRequestHandle hRequest, const char *pchHeaderName, uint32 *unResponseHeaderSize) override { return false; }
        virtual bool GetHTTPResponseHeaderValue(HTTPRequestHandle hRequest, const char *pchHeaderName, uint8 *pHeaderValueBuffer, uint32 unBufferSize) override { return false; }
        virtual bool GetHTTPResponseBodySize(HTTPRequestHandle hRequest, uint32 *unBodySize) override { if (unBodySize) *unBodySize = 0; return true; }
        virtual bool GetHTTPResponseBodyData(HTTPRequestHandle hRequest, uint8 *pBodyDataBuffer, uint32 unBufferSize) override { return true; }
        virtual bool GetHTTPStreamingResponseBodyData(HTTPRequestHandle hRequest, uint32 cOffset, uint8 *pBodyDataBuffer, uint32 unBufferSize) override { return true; }
        virtual bool ReleaseHTTPRequest(HTTPRequestHandle hRequest) override { return true; }
        virtual bool GetHTTPDownloadProgressPct(HTTPRequestHandle hRequest, float *pflPercentOut) override { if (pflPercentOut) *pflPercentOut = 1.0f; return true; }
        virtual bool SetHTTPRequestRawPostBody(HTTPRequestHandle hRequest, const char *pchContentType, uint8 *pubBody, uint32 unBodyLen) override { return true; }
        virtual HTTPCookieContainerHandle CreateCookieContainer(bool bAllowResponsesToModify) override { return 1; }
        virtual bool ReleaseCookieContainer(HTTPCookieContainerHandle hCookieContainer) override { return true; }
        virtual bool SetCookie(HTTPCookieContainerHandle hCookieContainer, const char *pchHost, const char *pchUrl, const char *pchCookie) override { return true; }
        virtual bool SetHTTPRequestCookieContainer(HTTPRequestHandle hRequest, HTTPCookieContainerHandle hCookieContainer) override { return true; }
        virtual bool SetHTTPRequestUserAgentInfo(HTTPRequestHandle hRequest, const char *pchUserAgentInfo) override { return true; }
        virtual bool SetHTTPRequestRequiresVerifiedCertificate(HTTPRequestHandle hRequest, bool bRequireVerifiedCertificate) override { return true; }
        virtual bool SetHTTPRequestAbsoluteTimeoutMS(HTTPRequestHandle hRequest, uint32 unTimeoutMilliseconds) override { return true; }
        virtual bool GetHTTPRequestWasTimedOut(HTTPRequestHandle hRequest, bool *pbWasTimedOut) override { if (pbWasTimedOut) *pbWasTimedOut = false; return true; }
    };
    static CSteamHTTPEmu g_steamHTTPInstance;

    // --- ISteamInput / ISteamController ---
    class CSteamInputEmu : public ISteamInput {
    public:
        virtual bool Init(bool bExplicitlyCallRunFrame) override { return true; }
        virtual bool Shutdown() override { return true; }
        virtual bool SetInputActionManifestFilePath(const char *pchInputActionManifestAbsolutePath) override { return true; }
        virtual void RunFrame(bool bReservedValue = true) override {}
        virtual bool BWaitForData(bool bWaitForever, uint32 unTimeout) override { return true; }
        virtual bool BNewDataAvailable() override { return false; }
        virtual int GetConnectedControllers(InputHandle_t *handlesOut) override { return 0; }
        virtual void EnableDeviceCallbacks() override {}
        virtual void EnableActionEventCallbacks(SteamInputActionEventCallbackPointer pCallback) override {}
        virtual InputActionSetHandle_t GetActionSetHandle(const char *pszActionSetName) override { return 1; }
        virtual void ActivateActionSet(InputHandle_t inputHandle, InputActionSetHandle_t actionSetHandle) override {}
        virtual InputActionSetHandle_t GetCurrentActionSet(InputHandle_t inputHandle) override { return 1; }
        virtual void ActivateActionSetLayer(InputHandle_t inputHandle, InputActionSetHandle_t actionSetLayerHandle) override {}
        virtual void DeactivateActionSetLayer(InputHandle_t inputHandle, InputActionSetHandle_t actionSetLayerHandle) override {}
        virtual void DeactivateAllActionSetLayers(InputHandle_t inputHandle) override {}
        virtual int GetActiveActionSetLayers(InputHandle_t inputHandle, InputActionSetHandle_t *handlesOut) override { return 0; }
        virtual InputDigitalActionHandle_t GetDigitalActionHandle(const char *pszActionName) override { return 1; }
        virtual InputDigitalActionData_t GetDigitalActionData(InputHandle_t inputHandle, InputDigitalActionHandle_t digitalActionHandle) override {
            InputDigitalActionData_t d = {}; return d;
        }
        virtual int GetDigitalActionOrigins(InputHandle_t inputHandle, InputActionSetHandle_t actionSetHandle, InputDigitalActionHandle_t digitalActionHandle, EInputActionOrigin *originsOut) override { return 0; }
        virtual InputAnalogActionHandle_t GetAnalogActionHandle(const char *pszActionName) override { return 1; }
        virtual InputAnalogActionData_t GetAnalogActionData(InputHandle_t inputHandle, InputAnalogActionHandle_t analogActionHandle) override {
            InputAnalogActionData_t d = {}; return d;
        }
        virtual int GetAnalogActionOrigins(InputHandle_t inputHandle, InputActionSetHandle_t actionSetHandle, InputAnalogActionHandle_t analogActionHandle, EInputActionOrigin *originsOut) override { return 0; }
        virtual const char *GetGlyphPNGForActionOrigin(EInputActionOrigin eOrigin, ESteamInputGlyphSize eSize, uint32 unFlags) override { return ""; }
        virtual const char *GetGlyphSVGForActionOrigin(EInputActionOrigin eOrigin, uint32 unFlags) override { return ""; }
        virtual const char *GetStringForActionOrigin(EInputActionOrigin eOrigin) override { return ""; }
        virtual const char *GetStringForAnalogActionName(InputAnalogActionHandle_t eActionHandle) override { return ""; }
        virtual void StopAnalogActionMomentum(InputHandle_t inputHandle, InputAnalogActionHandle_t eAction) override {}
        virtual InputMotionData_t GetMotionData(InputHandle_t inputHandle) override { InputMotionData_t m = {}; return m; }
        virtual void TriggerVibration(InputHandle_t inputHandle, unsigned short usLeftSpeed, unsigned short usRightSpeed) override {}
        virtual void TriggerVibrationExtended(InputHandle_t inputHandle, unsigned short usLeftSpeed, unsigned short usRightSpeed, unsigned short usLeftTriggerSpeed, unsigned short usRightTriggerSpeed) override {}
        virtual void TriggerSimpleHapticEvent(InputHandle_t inputHandle, EControllerHapticLocation eHapticLocation, uint8 nIntensity, char nGainDB, uint8 nOtherIntensity, char nOtherGainDB) override {}
        virtual void SetLEDColor(InputHandle_t inputHandle, uint8 nColorR, uint8 nColorG, uint8 nColorB, unsigned int nFlags) override {}
        virtual void Legacy_TriggerHapticPulse(InputHandle_t inputHandle, ESteamControllerPad eTargetPad, unsigned short usDurationMicroSec) override {}
        virtual void Legacy_TriggerRepeatedHapticPulse(InputHandle_t inputHandle, ESteamControllerPad eTargetPad, unsigned short usDurationMicroSec, unsigned short usOffMicroSec, unsigned short unRepeat, unsigned int nFlags) override {}
        virtual bool ShowBindingPanel(InputHandle_t inputHandle) override { return true; }
        virtual ESteamInputType GetInputTypeForHandle(InputHandle_t inputHandle) override { return k_ESteamInputType_XBox360Controller; }
        virtual InputHandle_t GetControllerForGamepadIndex(int nIndex) override { return (InputHandle_t)1; }
        virtual int GetGamepadIndexForController(InputHandle_t ulinputHandle) override { return 0; }
        virtual const char *GetStringForDigitalActionName(InputDigitalActionHandle_t eActionHandle) override { return ""; }
        virtual const char *GetStringForXboxOrigin(EXboxOrigin eXboxOrigin) override { return ""; }
        virtual const char *GetGlyphForXboxOrigin(EXboxOrigin eXboxOrigin) override { return ""; }
        virtual EInputActionOrigin GetActionOriginFromXboxOrigin(InputHandle_t inputHandle, EXboxOrigin eXboxOrigin) override { return k_EInputActionOrigin_None; }
        virtual EInputActionOrigin TranslateActionOrigin(ESteamInputType eDestinationInputType, EInputActionOrigin eSourceOrigin) override { return eSourceOrigin; }
        virtual bool GetDeviceBindingRevision(InputHandle_t inputHandle, int *pMajor, int *pMinor) override {
            if (pMajor) *pMajor = 1; if (pMinor) *pMinor = 0; return true;
        }
        virtual uint32 GetRemotePlaySessionID(InputHandle_t inputHandle) override { return 0; }
        virtual uint16 GetSessionInputConfigurationSettings() override { return 0; }
        virtual const char *GetGlyphForActionOrigin_Legacy(EInputActionOrigin eOrigin) override { return ""; }
        virtual void SetDualSenseTriggerEffect(InputHandle_t inputHandle, const ScePadTriggerEffectParam *pParam) override {}
    };
    static CSteamInputEmu g_steamInputInstance;

    // ISteamController (pre-ISteamInput SDKs, e.g. CS:GO's SteamController003): no Steam controllers on LAN.
    // Kept separate from ISteamInput: the two vtables differ, so serving one for the other crashes old games.
    class CSteamControllerEmu : public ISteamController {
    public:
        virtual bool Init() override { return true; }
        virtual bool Shutdown() override { return true; }
        virtual void RunFrame() override { }
        virtual int GetConnectedControllers(ControllerHandle_t * a0) override { return {}; }
        virtual ControllerActionSetHandle_t GetActionSetHandle(const char * a0) override { return {}; }
        virtual void ActivateActionSet(ControllerHandle_t a0, ControllerActionSetHandle_t a1) override { }
        virtual ControllerActionSetHandle_t GetCurrentActionSet(ControllerHandle_t a0) override { return {}; }
        virtual void ActivateActionSetLayer(ControllerHandle_t a0, ControllerActionSetHandle_t a1) override { }
        virtual void DeactivateActionSetLayer(ControllerHandle_t a0, ControllerActionSetHandle_t a1) override { }
        virtual void DeactivateAllActionSetLayers(ControllerHandle_t a0) override { }
        virtual int GetActiveActionSetLayers(ControllerHandle_t a0, ControllerActionSetHandle_t * a1) override { return {}; }
        virtual ControllerDigitalActionHandle_t GetDigitalActionHandle(const char * a0) override { return {}; }
        virtual ControllerDigitalActionData_t GetDigitalActionData(ControllerHandle_t a0, ControllerDigitalActionHandle_t a1) override { return {}; }
        virtual int GetDigitalActionOrigins(ControllerHandle_t a0, ControllerActionSetHandle_t a1, ControllerDigitalActionHandle_t a2, EControllerActionOrigin * a3) override { return {}; }
        virtual ControllerAnalogActionHandle_t GetAnalogActionHandle(const char * a0) override { return {}; }
        virtual ControllerAnalogActionData_t GetAnalogActionData(ControllerHandle_t a0, ControllerAnalogActionHandle_t a1) override { return {}; }
        virtual int GetAnalogActionOrigins(ControllerHandle_t a0, ControllerActionSetHandle_t a1, ControllerAnalogActionHandle_t a2, EControllerActionOrigin * a3) override { return {}; }
        virtual const char * GetGlyphForActionOrigin(EControllerActionOrigin a0) override { return ""; }
        virtual const char * GetStringForActionOrigin(EControllerActionOrigin a0) override { return ""; }
        virtual void StopAnalogActionMomentum(ControllerHandle_t a0, ControllerAnalogActionHandle_t a1) override { }
        virtual ControllerMotionData_t GetMotionData(ControllerHandle_t a0) override { return {}; }
        virtual void TriggerHapticPulse(ControllerHandle_t a0, ESteamControllerPad a1, unsigned short a2) override { }
        virtual void TriggerRepeatedHapticPulse(ControllerHandle_t a0, ESteamControllerPad a1, unsigned short a2, unsigned short a3, unsigned short a4, unsigned int a5) override { }
        virtual void TriggerVibration(ControllerHandle_t a0, unsigned short a1, unsigned short a2) override { }
        virtual void SetLEDColor(ControllerHandle_t a0, uint8 a1, uint8 a2, uint8 a3, unsigned int a4) override { }
        virtual bool ShowBindingPanel(ControllerHandle_t a0) override { return {}; }
        virtual ESteamInputType GetInputTypeForHandle(ControllerHandle_t a0) override { return {}; }
        virtual ControllerHandle_t GetControllerForGamepadIndex(int a0) override { return {}; }
        virtual int GetGamepadIndexForController(ControllerHandle_t a0) override { return {}; }
        virtual const char * GetStringForXboxOrigin(EXboxOrigin a0) override { return ""; }
        virtual const char * GetGlyphForXboxOrigin(EXboxOrigin a0) override { return ""; }
        virtual EControllerActionOrigin GetActionOriginFromXboxOrigin_(ControllerHandle_t a0, EXboxOrigin a1) override { return {}; }
        virtual EControllerActionOrigin TranslateActionOrigin(ESteamInputType a0, EControllerActionOrigin a1) override { return {}; }
        virtual bool GetControllerBindingRevision(ControllerHandle_t a0, int * a1, int * a2) override { return {}; }
    };
    static CSteamControllerEmu g_steamControllerInstance;

    // --- ISteamInventory ---
    class CSteamInventoryEmu : public ISteamInventory {
    public:
        virtual EResult GetResultStatus(SteamInventoryResult_t resultHandle) override { return k_EResultOK; }
        virtual bool GetResultItems(SteamInventoryResult_t resultHandle, SteamItemDetails_t *pOutItemsArray, uint32 *punOutItemsArraySize) override {
            if (punOutItemsArraySize) *punOutItemsArraySize = 0; return true;
        }
        virtual bool GetResultItemProperty(SteamInventoryResult_t resultHandle, uint32 unItemIndex, const char *pchPropertyName, char *pchValueBuffer, uint32 *punValueBufferSizeOut) override { return false; }
        virtual uint32 GetResultTimestamp(SteamInventoryResult_t resultHandle) override { return (uint32)::time(NULL); }
        virtual bool CheckResultSteamID(SteamInventoryResult_t resultHandle, CSteamID steamIDExpected) override { return true; }
        virtual void DestroyResult(SteamInventoryResult_t resultHandle) override {}
        virtual bool GetAllItems(SteamInventoryResult_t *pResultHandle) override {
            if (pResultHandle) *pResultHandle = 1;
            SteamInventoryFullUpdate_t resp = {};
            resp.m_handle = 1;
            PostCallback(SteamInventoryFullUpdate_t::k_iCallback, &resp, sizeof(resp));
            return true;
        }
        virtual bool GetItemsByID(SteamInventoryResult_t *pResultHandle, const SteamItemInstanceID_t *pInstanceIDs, uint32 unCountInstanceIDs) override {
            if (pResultHandle) *pResultHandle = 1; return true;
        }
        virtual bool SerializeResult(SteamInventoryResult_t resultHandle, void *pOutBuffer, uint32 *punOutBufferSize) override { return false; }
        virtual bool DeserializeResult(SteamInventoryResult_t *pOutResultHandle, const void *pBuffer, uint32 unBufferSize, bool bRESERVED_MUST_BE_FALSE = false) override { return false; }
        virtual bool GenerateItems(SteamInventoryResult_t *pResultHandle, const SteamItemDef_t *pArrayItemDefs, const uint32 *punArrayQuantity, uint32 unArrayLength) override { return false; }
        virtual bool GrantPromoItems(SteamInventoryResult_t *pResultHandle) override { return false; }
        virtual bool AddPromoItem(SteamInventoryResult_t *pResultHandle, SteamItemDef_t itemDef) override { return false; }
        virtual bool AddPromoItems(SteamInventoryResult_t *pResultHandle, const SteamItemDef_t *pArrayItemDefs, uint32 unArrayLength) override { return false; }
        virtual bool ConsumeItem(SteamInventoryResult_t *pResultHandle, SteamItemInstanceID_t itemConsume, uint32 unQuantity) override { return false; }
        virtual bool ExchangeItems(SteamInventoryResult_t *pResultHandle, const SteamItemDef_t *pArrayGenerate, const uint32 *punArrayGenerateQuantity, uint32 unArrayGenerateLength, const SteamItemInstanceID_t *pArrayDestroy, const uint32 *punArrayDestroyQuantity, uint32 unArrayDestroyLength) override { return false; }
        virtual bool TransferItemQuantity(SteamInventoryResult_t *pResultHandle, SteamItemInstanceID_t itemIdSource, uint32 unQuantity, SteamItemInstanceID_t itemIdDest) override { return false; }
        virtual void SendItemDropHeartbeat() override {}
        virtual bool TriggerItemDrop(SteamInventoryResult_t *pResultHandle, SteamItemDef_t dropListDefinition) override { return false; }
        virtual bool TradeItems(SteamInventoryResult_t *pResultHandle, CSteamID steamIDPartner, const SteamItemInstanceID_t *pArrayGive, const uint32 *pArrayGiveQuantity, uint32 nArrayGiveLength, const SteamItemInstanceID_t *pArrayGet, const uint32 *pArrayGetQuantity, uint32 nArrayGetLength) override { return false; }
        virtual bool LoadItemDefinitions() override { return true; }
        virtual bool GetItemDefinitionIDs(SteamItemDef_t *pItemDefIDs, uint32 *punItemDefIDsArraySize) override {
            if (punItemDefIDsArraySize) *punItemDefIDsArraySize = 0; return true;
        }
        virtual bool GetItemDefinitionProperty(SteamItemDef_t iDefinition, const char *pchPropertyName, char *pchValueBuffer, uint32 *punValueBufferSizeOut) override { return false; }
        virtual SteamAPICall_t RequestEligiblePromoItemDefinitionsIDs(CSteamID steamID) override { return 0; }
        virtual bool GetEligiblePromoItemDefinitionIDs(CSteamID steamID, SteamItemDef_t *pItemDefIDs, uint32 *punItemDefIDsArraySize) override { return false; }
        virtual SteamAPICall_t StartPurchase(const SteamItemDef_t *pArrayItemDefs, const uint32 *punArrayQuantity, uint32 unArrayLength) override { return 0; }
        virtual SteamAPICall_t RequestPrices() override { return 0; }
        virtual uint32 GetNumItemsWithPrices() override { return 0; }
        virtual bool GetItemsWithPrices(SteamItemDef_t *pArrayItemDefs, uint64 *pCurrentPrices, uint64 *pBasePrices, uint32 unArrayLength) override { return false; }
        virtual bool GetItemPrice(SteamItemDef_t iDefinition, uint64 *pCurrentPrice, uint64 *pBasePrice) override { return false; }
        virtual SteamInventoryUpdateHandle_t StartUpdateProperties() override { return 1; }
        virtual bool SetProperty(SteamInventoryUpdateHandle_t handle, SteamItemInstanceID_t nItemID, const char *pchPropertyName, const char *pchPropertyValue) override { return true; }
        virtual bool SetProperty(SteamInventoryUpdateHandle_t handle, SteamItemInstanceID_t nItemID, const char *pchPropertyName, bool bValue) override { return true; }
        virtual bool SetProperty(SteamInventoryUpdateHandle_t handle, SteamItemInstanceID_t nItemID, const char *pchPropertyName, int64 nValue) override { return true; }
        virtual bool SetProperty(SteamInventoryUpdateHandle_t handle, SteamItemInstanceID_t nItemID, const char *pchPropertyName, float flValue) override { return true; }
        virtual bool RemoveProperty(SteamInventoryUpdateHandle_t handle, SteamItemInstanceID_t nItemID, const char *pchPropertyName) override { return true; }
        virtual bool SubmitUpdateProperties(SteamInventoryUpdateHandle_t handle, SteamInventoryResult_t *pResultHandle) override {
            if (pResultHandle) *pResultHandle = 1; return true;
        }
        virtual bool InspectItem(SteamInventoryResult_t *pResultHandle, const char *pchItemToken) override { return false; }
    };
    static CSteamInventoryEmu g_steamInventoryInstance;

    // --- ISteamScreenshots ---
    class CSteamScreenshotsEmu : public ISteamScreenshots {
    public:
        virtual ScreenshotHandle WriteScreenshot(void *pubRGB, uint32 cubRGB, int nWidth, int nHeight) override { return 1; }
        virtual ScreenshotHandle AddScreenshotToLibrary(const char *pchFilename, const char *pchThumbnailFilename, int nWidth, int nHeight) override { return 1; }
        virtual void TriggerScreenshot() override {}
        virtual void HookScreenshots(bool bHook) override {}
        virtual bool SetLocation(ScreenshotHandle hScreenshot, const char *pchLocation) override { return true; }
        virtual bool TagUser(ScreenshotHandle hScreenshot, CSteamID steamID) override { return true; }
        virtual bool TagPublishedFile(ScreenshotHandle hScreenshot, PublishedFileId_t unPublishedFileId) override { return true; }
        virtual bool IsScreenshotsHooked() override { return false; }
        virtual ScreenshotHandle AddVRScreenshotToLibrary(EVRScreenshotType eType, const char *pchFilename, const char *pchVRFilename) override { return 1; }
    };
    static CSteamScreenshotsEmu g_steamScreenshotsInstance;

    // --- ISteamTimeline ---
    class CSteamTimelineEmu : public ISteamTimeline {
    public:
        virtual void SetTimelineTooltip(const char *pchDescription, float flTimeDelta) override {}
        virtual void ClearTimelineTooltip(float flTimeDelta) override {}
        virtual void SetTimelineGameMode(ETimelineGameMode eMode) override {}

        virtual TimelineEventHandle_t AddInstantaneousTimelineEvent(const char *pchTitle, const char *pchDescription, const char *pchIcon, uint32 unIconPriority, float flStartOffsetSeconds = 0.f, ETimelineEventClipPriority ePossibleClip = k_ETimelineEventClipPriority_None) override { return 1; }
        virtual TimelineEventHandle_t AddRangeTimelineEvent(const char *pchTitle, const char *pchDescription, const char *pchIcon, uint32 unIconPriority, float flStartOffsetSeconds = 0.f, float flDuration = 0.f, ETimelineEventClipPriority ePossibleClip = k_ETimelineEventClipPriority_None) override { return 1; }
        virtual TimelineEventHandle_t StartRangeTimelineEvent(const char *pchTitle, const char *pchDescription, const char *pchIcon, uint32 unPriority, float flStartOffsetSeconds, ETimelineEventClipPriority ePossibleClip) override { return 1; }
        virtual void UpdateRangeTimelineEvent(TimelineEventHandle_t ulEvent, const char *pchTitle, const char *pchDescription, const char *pchIcon, uint32 unPriority, ETimelineEventClipPriority ePossibleClip) override {}
        virtual void EndRangeTimelineEvent(TimelineEventHandle_t ulEvent, float flEndOffsetSeconds) override {}
        virtual void RemoveTimelineEvent(TimelineEventHandle_t ulEvent) override {}
        virtual SteamAPICall_t DoesEventRecordingExist(TimelineEventHandle_t ulEvent) override { return 0; }

        virtual void StartGamePhase() override {}
        virtual void EndGamePhase() override {}
        virtual void SetGamePhaseID(const char *pchPhaseID) override {}
        virtual SteamAPICall_t DoesGamePhaseRecordingExist(const char *pchPhaseID) override { return 0; }
        virtual void AddGamePhaseTag(const char *pchTagName, const char *pchTagIcon, const char *pchTagGroup, uint32 unPriority) override {}
        virtual void SetGamePhaseAttribute(const char *pchAttributeGroup, const char *pchAttributeValue, uint32 unPriority) override {}
        virtual void OpenOverlayToGamePhase(const char *pchPhaseID) override {}
        virtual void OpenOverlayToTimelineEvent(const TimelineEventHandle_t ulEvent) override {}
    };
    static CSteamTimelineEmu g_steamTimelineInstance;

    // --- ISteamGameSearch ---
    class CSteamGameSearchEmu : public ISteamGameSearch {
    public:
        virtual EGameSearchErrorCode_t AddGameSearchParams(const char *pchKeyToFind, const char *pchValuesToFind) override { return k_EGameSearchErrorCode_OK; }
        virtual EGameSearchErrorCode_t SearchForGameWithLobby(CSteamID steamIDLobby, int nPlayerMin, int nPlayerMax) override { return k_EGameSearchErrorCode_Failed_No_Search_In_Progress; }
        virtual EGameSearchErrorCode_t SearchForGameSolo(int nPlayerMin, int nPlayerMax) override { return k_EGameSearchErrorCode_Failed_No_Search_In_Progress; }
        virtual EGameSearchErrorCode_t AcceptGame() override { return k_EGameSearchErrorCode_OK; }
        virtual EGameSearchErrorCode_t DeclineGame() override { return k_EGameSearchErrorCode_OK; }
        virtual EGameSearchErrorCode_t RetrieveConnectionDetails(CSteamID steamIDHost, char *pchConnectionDetails, int cubConnectionDetails) override {
            if (pchConnectionDetails && cubConnectionDetails > 0) pchConnectionDetails[0] = '\0';
            return k_EGameSearchErrorCode_OK;
        }
        virtual EGameSearchErrorCode_t EndGameSearch() override { return k_EGameSearchErrorCode_OK; }
        virtual EGameSearchErrorCode_t SetGameHostParams(const char *pchKey, const char *pchValue) override { return k_EGameSearchErrorCode_OK; }
        virtual EGameSearchErrorCode_t SetConnectionDetails(const char *pchConnectionDetails, int cubConnectionDetails) override { return k_EGameSearchErrorCode_OK; }
        virtual EGameSearchErrorCode_t RequestPlayersForGame(int nPlayerMin, int nPlayerMax, int nMaxTeamSize) override { return k_EGameSearchErrorCode_OK; }
        virtual EGameSearchErrorCode_t HostConfirmGameStart(uint64 ullUniqueGameID) override { return k_EGameSearchErrorCode_OK; }
        virtual EGameSearchErrorCode_t CancelRequestPlayersForGame() override { return k_EGameSearchErrorCode_OK; }
        virtual EGameSearchErrorCode_t SubmitPlayerResult(uint64 ullUniqueGameID, CSteamID steamIDPlayer, EPlayerResult_t EPlayerResult) override { return k_EGameSearchErrorCode_OK; }
        virtual EGameSearchErrorCode_t EndGame(uint64 ullUniqueGameID) override { return k_EGameSearchErrorCode_OK; }
    };
    static CSteamGameSearchEmu g_steamGameSearchInstance;

    // --- ISteamAppList ---
    class CSteamAppListEmu : public ISteamAppList {
    public:
        virtual uint32 GetNumInstalledApps() override { return 1; }
        virtual uint32 GetInstalledApps(AppId_t *pvecAppID, uint32 unMaxAppIDs) override {
            if (pvecAppID && unMaxAppIDs > 0) {
                pvecAppID[0] = g_appID;
                return 1;
            }
            return 0;
        }
        virtual int GetAppName(AppId_t nAppID, char *pchName, int cchNameMax) override {
            if (pchName && cchNameMax > 0) {
                strncpy_s(pchName, cchNameMax, "Game", _TRUNCATE);
                return (int)strlen(pchName);
            }
            return -1;
        }
        virtual int GetAppInstallDir(AppId_t nAppID, char *pchDirectory, int cchNameMax) override {
            if (pchDirectory && cchNameMax > 0) {
                strncpy_s(pchDirectory, cchNameMax, ".", _TRUNCATE);
                return (int)strlen(pchDirectory);
            }
            return -1;
        }
        virtual int GetAppBuildId(AppId_t nAppID) override { return 1; }
    };
    static CSteamAppListEmu g_steamAppListInstance;

    // --- ISteamMusic ---
    class CSteamMusicEmu : public ISteamMusic {
    public:
        virtual bool BIsEnabled() override { return false; }
        virtual bool BIsPlaying() override { return false; }
        virtual AudioPlayback_Status GetPlaybackStatus() override { return AudioPlayback_Idle; }
        virtual void Play() override {}
        virtual void Pause() override {}
        virtual void PlayPrevious() override {}
        virtual void PlayNext() override {}
        virtual void SetVolume(float flVolume) override {}
        virtual float GetVolume() override { return 1.0f; }
    };
    static CSteamMusicEmu g_steamMusicInstance;

    // --- ISteamMusicRemote ---
    class CSteamMusicRemoteEmu : public ISteamMusicRemote {
    public:
        virtual bool RegisterSteamMusicRemote(const char *pchName) override { return true; }
        virtual bool DeregisterSteamMusicRemote() override { return true; }
        virtual bool BIsCurrentMusicRemote() override { return false; }
        virtual bool BActivationSuccess(bool bValue) override { return true; }
        virtual bool SetDisplayName(const char *pchDisplayName) override { return true; }
        virtual bool SetPNGIcon_64x64(void *pvBuffer, uint32 cbBufferLength) override { return true; }
        virtual bool EnablePlayPrevious(bool bValue) override { return true; }
        virtual bool EnablePlayNext(bool bValue) override { return true; }
        virtual bool EnableShuffled(bool bValue) override { return true; }
        virtual bool EnableLooped(bool bValue) override { return true; }
        virtual bool EnableQueue(bool bValue) override { return true; }
        virtual bool EnablePlaylists(bool bValue) override { return true; }
        virtual bool UpdatePlaybackStatus(AudioPlayback_Status nStatus) override { return true; }
        virtual bool UpdateShuffled(bool bValue) override { return true; }
        virtual bool UpdateLooped(bool bValue) override { return true; }
        virtual bool UpdateVolume(float flValue) override { return true; }
        virtual bool CurrentEntryWillChange() override { return true; }
        virtual bool CurrentEntryIsAvailable(bool bAvailable) override { return true; }
        virtual bool UpdateCurrentEntryText(const char *pchText) override { return true; }
        virtual bool UpdateCurrentEntryElapsedSeconds(int nValue) override { return true; }
        virtual bool UpdateCurrentEntryCoverArt(void *pvBuffer, uint32 cbBufferLength) override { return true; }
        virtual bool CurrentEntryDidChange() override { return true; }
        virtual bool QueueWillChange() override { return true; }
        virtual bool ResetQueueEntries() override { return true; }
        virtual bool SetQueueEntry(int nID, int nPosition, const char *pchEntryText) override { return true; }
        virtual bool SetCurrentQueueEntry(int nID) override { return true; }
        virtual bool QueueDidChange() override { return true; }
        virtual bool PlaylistWillChange() override { return true; }
        virtual bool ResetPlaylistEntries() override { return true; }
        virtual bool SetPlaylistEntry(int nID, int nPosition, const char *pchEntryText) override { return true; }
        virtual bool SetCurrentPlaylistEntry(int nID) override { return true; }
        virtual bool PlaylistDidChange() override { return true; }
    };
    static CSteamMusicRemoteEmu g_steamMusicRemoteInstance;

    // --- ISteamHTMLSurface ---
    class CSteamHTMLSurfaceEmu : public ISteamHTMLSurface {
    public:
        virtual ~CSteamHTMLSurfaceEmu() {}
        virtual bool Init() override { return true; }
        virtual bool Shutdown() override { return true; }
        virtual SteamAPICall_t CreateBrowser(const char *pchUserAgent, const char *pchUserCSS) override { return 0; }
        virtual void RemoveBrowser(HHTMLBrowser unBrowserHandle) override {}
        virtual void LoadURL(HHTMLBrowser unBrowserHandle, const char *pchURL, const char *pchPostData) override {}
        virtual void SetSize(HHTMLBrowser unBrowserHandle, uint32 unWidth, uint32 unHeight) override {}
        virtual void StopLoad(HHTMLBrowser unBrowserHandle) override {}
        virtual void Reload(HHTMLBrowser unBrowserHandle) override {}
        virtual void GoBack(HHTMLBrowser unBrowserHandle) override {}
        virtual void GoForward(HHTMLBrowser unBrowserHandle) override {}
        virtual void AddHeader(HHTMLBrowser unBrowserHandle, const char *pchKey, const char *pchValue) override {}
        virtual void ExecuteJavascript(HHTMLBrowser unBrowserHandle, const char *pchScript) override {}
        virtual void MouseUp(HHTMLBrowser unBrowserHandle, EHTMLMouseButton eMouseButton) override {}
        virtual void MouseDown(HHTMLBrowser unBrowserHandle, EHTMLMouseButton eMouseButton) override {}
        virtual void MouseDoubleClick(HHTMLBrowser unBrowserHandle, EHTMLMouseButton eMouseButton) override {}
        virtual void MouseMove(HHTMLBrowser unBrowserHandle, int x, int y) override {}
        virtual void MouseWheel(HHTMLBrowser unBrowserHandle, int32 nDelta) override {}
        virtual void KeyDown(HHTMLBrowser unBrowserHandle, uint32 nNativeKeyCode, EHTMLKeyModifiers eHTMLKeyModifiers, bool bIsSystemKey = false) override {}
        virtual void KeyUp(HHTMLBrowser unBrowserHandle, uint32 nNativeKeyCode, EHTMLKeyModifiers eHTMLKeyModifiers) override {}
        virtual void KeyChar(HHTMLBrowser unBrowserHandle, uint32 cUnicodeChar, EHTMLKeyModifiers eHTMLKeyModifiers) override {}
        virtual void SetHorizontalScroll(HHTMLBrowser unBrowserHandle, uint32 nAbsolutePixelScroll) override {}
        virtual void SetVerticalScroll(HHTMLBrowser unBrowserHandle, uint32 nAbsolutePixelScroll) override {}
        virtual void SetKeyFocus(HHTMLBrowser unBrowserHandle, bool bHasKeyFocus) override {}
        virtual void ViewSource(HHTMLBrowser unBrowserHandle) override {}
        virtual void CopyToClipboard(HHTMLBrowser unBrowserHandle) override {}
        virtual void PasteFromClipboard(HHTMLBrowser unBrowserHandle) override {}
        virtual void Find(HHTMLBrowser unBrowserHandle, const char *pchSearchStr, bool bCurrentlyInFind, bool bReverse) override {}
        virtual void StopFind(HHTMLBrowser unBrowserHandle) override {}
        virtual void GetLinkAtPosition(HHTMLBrowser unBrowserHandle, int x, int y) override {}
        virtual void SetCookie(const char *pchHostname, const char *pchKey, const char *pchValue, const char *pchPath = "/", RTime32 nExpires = 0, bool bSecure = false, bool bHTTPOnly = false) override {}
        virtual void SetPageScaleFactor(HHTMLBrowser unBrowserHandle, float flZoom, int nPointX, int nPointY) override {}
        virtual void SetBackgroundMode(HHTMLBrowser unBrowserHandle, bool bBackgroundMode) override {}
        virtual void SetDPIScalingFactor(HHTMLBrowser unBrowserHandle, float flDPIScaling) override {}
        virtual void OpenDeveloperTools(HHTMLBrowser unBrowserHandle) override {}
        virtual void AllowStartRequest(HHTMLBrowser unBrowserHandle, bool bAllowed) override {}
        virtual void JSDialogResponse(HHTMLBrowser unBrowserHandle, bool bResult) override {}
        virtual void FileLoadDialogResponse(HHTMLBrowser unBrowserHandle, const char **pchSelectedFiles) override {}
    };
    static CSteamHTMLSurfaceEmu g_steamHTMLSurfaceInstance;

    // --- ISteamVideo ---
    class CSteamVideoEmu : public ISteamVideo {
    public:
        virtual void GetVideoURL(AppId_t unVideoAppID) override {}
        virtual bool IsBroadcasting(int *pnNumViewers) override { if (pnNumViewers) *pnNumViewers = 0; return false; }
        virtual void GetOPFSettings(AppId_t unVideoAppID) override {}
        virtual bool GetOPFStringForApp(AppId_t unVideoAppID, char *pchBuffer, int32 *pnBufferSize) override {
            if (pnBufferSize) *pnBufferSize = 0;
            return false;
        }
    };
    static CSteamVideoEmu g_steamVideoInstance;


    // --- ISteamUnifiedMessages (pre-1.42 SDKs) ---
    // Steam service RPCs; Source's CSteamAPIContext refuses to start when this interface is missing. Nothing on
    // LAN can answer a service method, so every send fails cleanly.
    class CSteamUnifiedMessagesEmu : public ISteamUnifiedMessages {
    public:
        virtual ClientUnifiedMessageHandle SendMethod(const char *, const void *, uint32, uint64) override { return k_InvalidUnifiedMessageHandle; }
        virtual bool GetMethodResponseInfo(ClientUnifiedMessageHandle, uint32 *punResponseSize, EResult *peResult) override {
            if (punResponseSize) *punResponseSize = 0;
            if (peResult) *peResult = k_EResultFail;
            return false;
        }
        virtual bool GetMethodResponseData(ClientUnifiedMessageHandle, void *, uint32, bool) override { return false; }
        virtual bool ReleaseMethod(ClientUnifiedMessageHandle) override { return false; }
        virtual bool SendNotification(const char *, const void *, uint32) override { return false; }
    };
    static CSteamUnifiedMessagesEmu g_steamUnifiedMessagesInstance;

    // --- ISteamGameStats001 (Source 1 / CS:GO SteamAPIContext requirement) ---
    class CSteamGameStatsEmu : public ISteamGameStats {
    public:
        virtual SteamAPICall_t GetNewSession(int8 nAccountType, uint64 ulAccountID, int32 nAppID, RTime32 rtTimeStarted) override { return 0; }
        virtual SteamAPICall_t EndSession(uint64 ulSessionID, RTime32 rtTimeEnded, int nReasonCode) override { return 0; }
        virtual EResult AddSessionAttributeInt(uint64 ulSessionID, const char* pstrName, int32 nData) override { return k_EResultOK; }
        virtual EResult AddSessionAttributeString(uint64 ulSessionID, const char* pstrName, const char *pstrData) override { return k_EResultOK; }
        virtual EResult AddSessionAttributeFloat(uint64 ulSessionID, const char* pstrName, float fData) override { return k_EResultOK; }

        virtual EResult AddNewRow(uint64 *pulRowID, uint64 ulSessionID, const char *pstrTableName) override { if (pulRowID) *pulRowID = 1; return k_EResultOK; }
        virtual EResult CommitRow(uint64 ulRowID) override { return k_EResultOK; }
        virtual EResult CommitOutstandingRows(uint64 ulSessionID) override { return k_EResultOK; }
        virtual EResult AddRowAttributeInt(uint64 ulRowID, const char *pstrName, int32 nData) override { return k_EResultOK; }
        virtual EResult AddRowAtributeString(uint64 ulRowID, const char *pstrName, const char *pstrData) override { return k_EResultOK; }
        virtual EResult AddRowAttributeFloat(uint64 ulRowID, const char *pstrName, float fData) override { return k_EResultOK; }

        virtual EResult AddSessionAttributeInt64(uint64 ulSessionID, const char *pstrName, int64 llData) override { return k_EResultOK; }
        virtual EResult AddRowAttributeInt64(uint64 ulRowID, const char *pstrName, int64 llData) override { return k_EResultOK; }
    };
    static CSteamGameStatsEmu g_steamGameStatsInstance;


    // --- ISteamParentalSettings ---
    class CSteamParentalSettingsEmu : public ISteamParentalSettings {
    public:
        virtual bool BIsParentalLockEnabled() override { return false; }
        virtual bool BIsParentalLockLocked() override { return false; }
        virtual bool BIsAppBlocked(AppId_t nAppID) override { return false; }
        virtual bool BIsAppInBlockList(AppId_t nAppID) override { return false; }
        virtual bool BIsFeatureBlocked(EParentalFeature eFeature) override { return false; }
        virtual bool BIsFeatureInBlockList(EParentalFeature eFeature) override { return false; }
    };
    static CSteamParentalSettingsEmu g_steamParentalSettingsInstance;

    // --- ISteamParties ---
    class CSteamPartiesEmu : public ISteamParties {
    public:
        virtual uint32 GetNumActiveBeacons() override { return 0; }
        virtual PartyBeaconID_t GetBeaconByIndex(uint32 unIndex) override { return 0; }
        virtual bool GetBeaconDetails(PartyBeaconID_t ulBeaconID, CSteamID *pSteamIDBeaconOwner, SteamPartyBeaconLocation_t *pLocation, char *pchMetadata, int cchMetadata) override { return false; }
        virtual SteamAPICall_t JoinParty(PartyBeaconID_t ulBeaconID) override { return 0; }
        virtual bool GetNumAvailableBeaconLocations(uint32 *puNumLocations) override { if (puNumLocations) *puNumLocations = 0; return true; }
        virtual bool GetAvailableBeaconLocations(SteamPartyBeaconLocation_t *pLocationList, uint32 uMaxNumLocations) override { return true; }
        virtual SteamAPICall_t CreateBeacon(uint32 unOpenSlots, SteamPartyBeaconLocation_t *pBeaconLocation, const char *pchConnectString, const char *pchMetadata) override { return 0; }
        virtual void OnReservationCompleted(PartyBeaconID_t ulBeacon, CSteamID steamIDUser) override {}
        virtual void CancelReservation(PartyBeaconID_t ulBeacon, CSteamID steamIDUser) override {}
        virtual SteamAPICall_t ChangeNumOpenSlots(PartyBeaconID_t ulBeacon, uint32 unOpenSlots) override { return 0; }
        virtual bool DestroyBeacon(PartyBeaconID_t ulBeacon) override { return true; }
        virtual bool GetBeaconLocationData(SteamPartyBeaconLocation_t BeaconLocation, ESteamPartyBeaconLocationData eData, char *pchDataStringOut, int cchDataStringOut) override {
            if (pchDataStringOut && cchDataStringOut > 0) pchDataStringOut[0] = '\0';
            return false;
        }
    };
    static CSteamPartiesEmu g_steamPartiesInstance;

    // --- ISteamRemotePlay ---
    class CSteamRemotePlayEmu : public ISteamRemotePlay {
    public:
        virtual uint32 GetSessionCount() override { return 0; }
        virtual RemotePlaySessionID_t GetSessionID(int iSessionIndex) override { return 0; }
        virtual bool BSessionRemotePlayTogether(RemotePlaySessionID_t unSessionID) override { return false; }
        virtual CSteamID GetSessionSteamID(RemotePlaySessionID_t unSessionID) override { return CSteamID(); }
        virtual uint32 GetSessionGuestID(RemotePlaySessionID_t unSessionID) override { return 0; }
        virtual const char *GetSessionClientName(RemotePlaySessionID_t unSessionID) override { return ""; }
        virtual ESteamDeviceFormFactor GetSessionClientFormFactor(RemotePlaySessionID_t unSessionID) override { return k_ESteamDeviceFormFactorUnknown; }
        virtual bool BGetSessionClientResolution(RemotePlaySessionID_t unSessionID, int *pnResolutionX, int *pnResolutionY) override {
            if (pnResolutionX) *pnResolutionX = 0;
            if (pnResolutionY) *pnResolutionY = 0;
            return false;
        }
        virtual bool BSendRemotePlayTogetherInvite(CSteamID steamIDFriend) override { return false; }
        virtual bool ShowRemotePlayTogetherUI() override { return false; }
        virtual bool BEnableRemotePlayTogetherDirectInput() override { return false; }
        virtual void DisableRemotePlayTogetherDirectInput() override {}
        virtual uint32 GetInput(RemotePlayInput_t *pInput, uint32 unMaxEvents) override { return 0; }
        virtual void SetMouseVisibility(RemotePlaySessionID_t unSessionID, bool bVisible) override {}
        virtual void SetMousePosition(RemotePlaySessionID_t unSessionID, float flNormalizedX, float flNormalizedY) override {}
        virtual RemotePlayCursorID_t CreateMouseCursor(int nWidth, int nHeight, int nHotX, int nHotY, const void *pBGRA, int nPitch = 0) override { return 0; }
        virtual void SetMouseCursor(RemotePlaySessionID_t unSessionID, RemotePlayCursorID_t unCursorID) override {}
        virtual int GetSmallSessionAvatar(RemotePlaySessionID_t unSessionID) override { return -1; }
        virtual int GetMediumSessionAvatar(RemotePlaySessionID_t unSessionID) override { return -1; }
        virtual int GetLargeSessionAvatar(RemotePlaySessionID_t unSessionID) override { return -1; }
    };
    static CSteamRemotePlayEmu g_steamRemotePlayInstance;

    // --- ISteamClient ---
    class CSteamClientEmu : public ISteamClient {
    public:
        virtual HSteamPipe CreateSteamPipe() override { return g_hSteamPipe; }
        virtual bool BReleaseSteamPipe(HSteamPipe hSteamPipe) override { return true; }
        virtual HSteamUser ConnectToGlobalUser(HSteamPipe hSteamPipe) override { return g_hSteamUser; }
        virtual HSteamUser CreateLocalUser(HSteamPipe *phSteamPipe, EAccountType eAccountType) override {
            if (phSteamPipe) *phSteamPipe = g_hSteamPipe;
            return g_hSteamUser;
        }
        virtual void ReleaseUser(HSteamPipe hSteamPipe, HSteamUser hUser) override {}

        virtual ISteamUser *GetISteamUser(HSteamUser hSteamUser, HSteamPipe hSteamPipe, const char *pchVersion) override { if (void* rfv_ = ReFixVersionedInterface(pchVersion)) return static_cast<ISteamUser *>(rfv_);
            if (pchVersion && (strstr(pchVersion, "SteamUser023") || strstr(pchVersion, "SteamUser022") ||
                strstr(pchVersion, "STEAMUSER023") || strstr(pchVersion, "STEAMUSER022"))) {
                return (ISteamUser*)&g_steamUserInstance;
            }
            if (pchVersion && (strstr(pchVersion, "SteamUser021") || strstr(pchVersion, "SteamUser020") ||
                strstr(pchVersion, "SteamUser019") || strstr(pchVersion, "SteamUser018") ||
                strstr(pchVersion, "SteamUser017") || strstr(pchVersion, "SteamUser016") ||
                strstr(pchVersion, "SteamUser015") || strstr(pchVersion, "SteamUser014") ||
                strstr(pchVersion, "SteamUser013") || strstr(pchVersion, "SteamUser012") ||
                strstr(pchVersion, "SteamUser011") || strstr(pchVersion, "SteamUser010") ||
                strstr(pchVersion, "SteamUser009") || strstr(pchVersion, "SteamUser008"))) {
                return (ISteamUser*)&g_steamUser021Instance;
            }
            return &g_steamUserInstance;
        }
        virtual ISteamGameServer *GetISteamGameServer(HSteamUser hSteamUser, HSteamPipe hSteamPipe, const char *pchVersion) override { if (void* rfv_ = ReFixVersionedInterface(pchVersion)) return static_cast<ISteamGameServer *>(rfv_);
            if (pchVersion && (strstr(pchVersion, "SteamGameServer012") || strstr(pchVersion, "SteamGameServer011") ||
                strstr(pchVersion, "SteamGameServer010") || strstr(pchVersion, "SteamGameServer009") ||
                strstr(pchVersion, "SteamGameServer008"))) {
                return (ISteamGameServer*)&g_steamGameServer012Instance;
            }
            return &g_steamGameServerInstance;
        }
        virtual void SetLocalIPBinding(const SteamIPAddress_t &unIP, uint16 usPort) override {}
        virtual ISteamFriends *GetISteamFriends(HSteamUser hSteamUser, HSteamPipe hSteamPipe, const char *pchVersion) override { if (void* rfv_ = ReFixVersionedInterface(pchVersion)) return static_cast<ISteamFriends *>(rfv_);
            if (pchVersion && (strstr(pchVersion, "018") || strstr(pchVersion, "019") || strstr(pchVersion, "020") || strstr(pchVersion, "021"))) {
                return (ISteamFriends*)&g_steamFriends018Instance;
            }
            return reinterpret_cast<ISteamFriends*>(&g_steamFriendsInstance);
        }
        virtual ISteamUtils *GetISteamUtils(HSteamPipe hSteamPipe, const char *pchVersion) override { if (void* rfv_ = ReFixVersionedInterface(pchVersion)) return static_cast<ISteamUtils *>(rfv_);
            return &g_steamUtilsInstance;
        }
        virtual ISteamMatchmaking *GetISteamMatchmaking(HSteamUser hSteamUser, HSteamPipe hSteamPipe, const char *pchVersion) override { if (void* rfv_ = ReFixVersionedInterface(pchVersion)) return static_cast<ISteamMatchmaking *>(rfv_);
            return &g_steamMatchmakingInstance;
        }
        virtual ISteamMatchmakingServers *GetISteamMatchmakingServers(HSteamUser hSteamUser, HSteamPipe hSteamPipe, const char *pchVersion) override { if (void* rfv_ = ReFixVersionedInterface(pchVersion)) return static_cast<ISteamMatchmakingServers *>(rfv_);
            return &g_steamMatchmakingServersInstance;
        }
        virtual void *GetISteamGenericInterface(HSteamUser hSteamUser, HSteamPipe hSteamPipe, const char *pchVersion) override { if (void* rfv_ = ReFixVersionedInterface(pchVersion)) return static_cast<void *>(rfv_);
            return GetGenericInterfaceForUser(hSteamUser, pchVersion);
        }
        virtual ISteamUserStats *GetISteamUserStats(HSteamUser hSteamUser, HSteamPipe hSteamPipe, const char *pchVersion) override { if (void* rfv_ = ReFixVersionedInterface(pchVersion)) return static_cast<ISteamUserStats *>(rfv_);
            return &g_steamUserStatsInstance;
        }
        virtual ISteamGameServerStats *GetISteamGameServerStats(HSteamUser hSteamuser, HSteamPipe hSteamPipe, const char *pchVersion) override { if (void* rfv_ = ReFixVersionedInterface(pchVersion)) return static_cast<ISteamGameServerStats *>(rfv_);
            return &g_steamGameServerStatsInstance;
        }
        virtual ISteamApps *GetISteamApps(HSteamUser hSteamUser, HSteamPipe hSteamPipe, const char *pchVersion) override { if (void* rfv_ = ReFixVersionedInterface(pchVersion)) return static_cast<ISteamApps *>(rfv_);
            return &g_steamAppsInstance;
        }
        virtual ISteamNetworking *GetISteamNetworking(HSteamUser hSteamUser, HSteamPipe hSteamPipe, const char *pchVersion) override { if (void* rfv_ = ReFixVersionedInterface(pchVersion)) return static_cast<ISteamNetworking *>(rfv_);
            return &g_steamNetworkingInstance;
        }
        virtual ISteamRemoteStorage *GetISteamRemoteStorage(HSteamUser hSteamuser, HSteamPipe hSteamPipe, const char *pchVersion) override { if (void* rfv_ = ReFixVersionedInterface(pchVersion)) return static_cast<ISteamRemoteStorage *>(rfv_);
            return &g_steamRemoteStorageInstance;
        }
        virtual ISteamScreenshots *GetISteamScreenshots(HSteamUser hSteamuser, HSteamPipe hSteamPipe, const char *pchVersion) override { if (void* rfv_ = ReFixVersionedInterface(pchVersion)) return static_cast<ISteamScreenshots *>(rfv_);
            return &g_steamScreenshotsInstance;
        }
        virtual void RunFrame() override {}
        virtual uint32 GetIPCCallCount() override { return 0; }
        virtual void SetWarningMessageHook(SteamAPIWarningMessageHook_t pFunction) override {}
        virtual bool BShutdownIfAllPipesClosed() override { return true; }
        virtual ISteamHTTP *GetISteamHTTP(HSteamUser hSteamuser, HSteamPipe hSteamPipe, const char *pchVersion) override { if (void* rfv_ = ReFixVersionedInterface(pchVersion)) return static_cast<ISteamHTTP *>(rfv_);
            return &g_steamHTTPInstance;
        }
        virtual ISteamController *GetISteamController(HSteamUser hSteamUser, HSteamPipe hSteamPipe, const char *pchVersion) override { if (void* rfv_ = ReFixVersionedInterface(pchVersion)) return static_cast<ISteamController *>(rfv_);
            return &g_steamControllerInstance;
        }
        virtual ISteamUGC *GetISteamUGC(HSteamUser hSteamUser, HSteamPipe hSteamPipe, const char *pchVersion) override { if (void* rfv_ = ReFixVersionedInterface(pchVersion)) return static_cast<ISteamUGC *>(rfv_);
            return &g_steamUGCInstance;
        }
        virtual ISteamMusic *GetISteamMusic(HSteamUser hSteamuser, HSteamPipe hSteamPipe, const char *pchVersion) override { if (void* rfv_ = ReFixVersionedInterface(pchVersion)) return static_cast<ISteamMusic *>(rfv_); return &g_steamMusicInstance; }
        virtual ISteamHTMLSurface *GetISteamHTMLSurface(HSteamUser hSteamuser, HSteamPipe hSteamPipe, const char *pchVersion) override { if (void* rfv_ = ReFixVersionedInterface(pchVersion)) return static_cast<ISteamHTMLSurface *>(rfv_); return &g_steamHTMLSurfaceInstance; }
        virtual void DEPRECATED_Set_SteamAPI_CPostAPIResultInProcess(void (*)()) override {}
        virtual void DEPRECATED_Remove_SteamAPI_CPostAPIResultInProcess(void (*)()) override {}
        virtual void Set_SteamAPI_CCheckCallbackRegisteredInProcess(SteamAPI_CheckCallbackRegistered_t func) override {}
        virtual ISteamInventory *GetISteamInventory(HSteamUser hSteamuser, HSteamPipe hSteamPipe, const char *pchVersion) override { if (void* rfv_ = ReFixVersionedInterface(pchVersion)) return static_cast<ISteamInventory *>(rfv_);
            return &g_steamInventoryInstance;
        }
        virtual ISteamVideo *GetISteamVideo(HSteamUser hSteamuser, HSteamPipe hSteamPipe, const char *pchVersion) override { if (void* rfv_ = ReFixVersionedInterface(pchVersion)) return static_cast<ISteamVideo *>(rfv_); return &g_steamVideoInstance; }
        virtual ISteamParentalSettings *GetISteamParentalSettings(HSteamUser hSteamuser, HSteamPipe hSteamPipe, const char *pchVersion) override { if (void* rfv_ = ReFixVersionedInterface(pchVersion)) return static_cast<ISteamParentalSettings *>(rfv_); return &g_steamParentalSettingsInstance; }
        virtual ISteamInput *GetISteamInput(HSteamUser hSteamUser, HSteamPipe hSteamPipe, const char *pchVersion) override { if (void* rfv_ = ReFixVersionedInterface(pchVersion)) return static_cast<ISteamInput *>(rfv_);
            return &g_steamInputInstance;
        }
        virtual ISteamParties *GetISteamParties(HSteamUser hSteamUser, HSteamPipe hSteamPipe, const char *pchVersion) override { if (void* rfv_ = ReFixVersionedInterface(pchVersion)) return static_cast<ISteamParties *>(rfv_); return &g_steamPartiesInstance; }
        virtual ISteamRemotePlay *GetISteamRemotePlay(HSteamUser hSteamUser, HSteamPipe hSteamPipe, const char *pchVersion) override { if (void* rfv_ = ReFixVersionedInterface(pchVersion)) return static_cast<ISteamRemotePlay *>(rfv_); return &g_steamRemotePlayInstance; }
        virtual void DestroyAllInterfaces() override {}
    };
    static CSteamClientEmu g_steamClientInstance;

    // --- ISteamClient021 ---
    class CSteamClient021Emu : public ISteamClient021 {
    public:
        virtual HSteamPipe CreateSteamPipe() override { return g_hSteamPipe; }
        virtual bool BReleaseSteamPipe(HSteamPipe hSteamPipe) override { return true; }
        virtual HSteamUser ConnectToGlobalUser(HSteamPipe hSteamPipe) override { return g_hSteamUser; }
        virtual HSteamUser CreateLocalUser(HSteamPipe *phSteamPipe, EAccountType eAccountType) override {
            if (phSteamPipe) *phSteamPipe = g_hSteamPipe;
            return g_hSteamUser;
        }
        virtual void ReleaseUser(HSteamPipe hSteamPipe, HSteamUser hUser) override {}

        virtual ISteamUser *GetISteamUser(HSteamUser hSteamUser, HSteamPipe hSteamPipe, const char *pchVersion) override { if (void* rfv_ = ReFixVersionedInterface(pchVersion)) return static_cast<ISteamUser *>(rfv_);
            if (pchVersion && (strstr(pchVersion, "SteamUser023") || strstr(pchVersion, "SteamUser022") ||
                strstr(pchVersion, "STEAMUSER023") || strstr(pchVersion, "STEAMUSER022"))) {
                return (ISteamUser*)&g_steamUserInstance;
            }
            if (pchVersion && (strstr(pchVersion, "SteamUser021") || strstr(pchVersion, "SteamUser020") ||
                strstr(pchVersion, "SteamUser019") || strstr(pchVersion, "SteamUser018") ||
                strstr(pchVersion, "SteamUser017") || strstr(pchVersion, "SteamUser016") ||
                strstr(pchVersion, "SteamUser015") || strstr(pchVersion, "SteamUser014") ||
                strstr(pchVersion, "SteamUser013") || strstr(pchVersion, "SteamUser012") ||
                strstr(pchVersion, "SteamUser011") || strstr(pchVersion, "SteamUser010") ||
                strstr(pchVersion, "SteamUser009") || strstr(pchVersion, "SteamUser008"))) {
                return (ISteamUser*)&g_steamUser021Instance;
            }
            return &g_steamUserInstance;
        }
        virtual ISteamGameServer *GetISteamGameServer(HSteamUser hSteamUser, HSteamPipe hSteamPipe, const char *pchVersion) override { if (void* rfv_ = ReFixVersionedInterface(pchVersion)) return static_cast<ISteamGameServer *>(rfv_);
            if (pchVersion && (strstr(pchVersion, "SteamGameServer012") || strstr(pchVersion, "SteamGameServer011") ||
                strstr(pchVersion, "SteamGameServer010") || strstr(pchVersion, "SteamGameServer009") ||
                strstr(pchVersion, "SteamGameServer008"))) {
                return (ISteamGameServer*)&g_steamGameServer012Instance;
            }
            return &g_steamGameServerInstance;
        }
        virtual void SetLocalIPBinding(const SteamIPAddress_t &unIP, uint16 usPort) override {}
        virtual ISteamFriends *GetISteamFriends(HSteamUser hSteamUser, HSteamPipe hSteamPipe, const char *pchVersion) override { if (void* rfv_ = ReFixVersionedInterface(pchVersion)) return static_cast<ISteamFriends *>(rfv_);
            if (pchVersion && (strstr(pchVersion, "018") || strstr(pchVersion, "019") || strstr(pchVersion, "020") || strstr(pchVersion, "021"))) {
                return (ISteamFriends*)&g_steamFriends018Instance;
            }
            return reinterpret_cast<ISteamFriends*>(&g_steamFriendsInstance);
        }
        virtual ISteamUtils *GetISteamUtils(HSteamPipe hSteamPipe, const char *pchVersion) override { if (void* rfv_ = ReFixVersionedInterface(pchVersion)) return static_cast<ISteamUtils *>(rfv_);
            return &g_steamUtilsInstance;
        }
        virtual ISteamMatchmaking *GetISteamMatchmaking(HSteamUser hSteamUser, HSteamPipe hSteamPipe, const char *pchVersion) override { if (void* rfv_ = ReFixVersionedInterface(pchVersion)) return static_cast<ISteamMatchmaking *>(rfv_);
            return &g_steamMatchmakingInstance;
        }
        virtual ISteamMatchmakingServers *GetISteamMatchmakingServers(HSteamUser hSteamUser, HSteamPipe hSteamPipe, const char *pchVersion) override { if (void* rfv_ = ReFixVersionedInterface(pchVersion)) return static_cast<ISteamMatchmakingServers *>(rfv_);
            return &g_steamMatchmakingServersInstance;
        }
        virtual void *GetISteamGenericInterface(HSteamUser hSteamUser, HSteamPipe hSteamPipe, const char *pchVersion) override { if (void* rfv_ = ReFixVersionedInterface(pchVersion)) return static_cast<void *>(rfv_);
            return GetGenericInterfaceForUser(hSteamUser, pchVersion);
        }
        virtual ISteamUserStats *GetISteamUserStats(HSteamUser hSteamUser, HSteamPipe hSteamPipe, const char *pchVersion) override { if (void* rfv_ = ReFixVersionedInterface(pchVersion)) return static_cast<ISteamUserStats *>(rfv_);
            return &g_steamUserStatsInstance;
        }
        virtual ISteamGameServerStats *GetISteamGameServerStats(HSteamUser hSteamuser, HSteamPipe hSteamPipe, const char *pchVersion) override { if (void* rfv_ = ReFixVersionedInterface(pchVersion)) return static_cast<ISteamGameServerStats *>(rfv_);
            return &g_steamGameServerStatsInstance;
        }
        virtual ISteamApps *GetISteamApps(HSteamUser hSteamUser, HSteamPipe hSteamPipe, const char *pchVersion) override { if (void* rfv_ = ReFixVersionedInterface(pchVersion)) return static_cast<ISteamApps *>(rfv_);
            return &g_steamAppsInstance;
        }
        virtual ISteamNetworking *GetISteamNetworking(HSteamUser hSteamUser, HSteamPipe hSteamPipe, const char *pchVersion) override { if (void* rfv_ = ReFixVersionedInterface(pchVersion)) return static_cast<ISteamNetworking *>(rfv_);
            return &g_steamNetworkingInstance;
        }
        virtual ISteamRemoteStorage *GetISteamRemoteStorage(HSteamUser hSteamuser, HSteamPipe hSteamPipe, const char *pchVersion) override { if (void* rfv_ = ReFixVersionedInterface(pchVersion)) return static_cast<ISteamRemoteStorage *>(rfv_);
            return &g_steamRemoteStorageInstance;
        }
        virtual ISteamScreenshots *GetISteamScreenshots(HSteamUser hSteamuser, HSteamPipe hSteamPipe, const char *pchVersion) override { if (void* rfv_ = ReFixVersionedInterface(pchVersion)) return static_cast<ISteamScreenshots *>(rfv_);
            return &g_steamScreenshotsInstance;
        }
        virtual ISteamGameSearch *GetISteamGameSearch(HSteamUser hSteamuser, HSteamPipe hSteamPipe, const char *pchVersion) override { if (void* rfv_ = ReFixVersionedInterface(pchVersion)) return static_cast<ISteamGameSearch *>(rfv_);
            return &g_steamGameSearchInstance;
        }
        virtual void RunFrame() override {}
        virtual uint32 GetIPCCallCount() override { return 0; }
        virtual void SetWarningMessageHook(SteamAPIWarningMessageHook_t pFunction) override {}
        virtual bool BShutdownIfAllPipesClosed() override { return true; }
        virtual ISteamHTTP *GetISteamHTTP(HSteamUser hSteamuser, HSteamPipe hSteamPipe, const char *pchVersion) override { if (void* rfv_ = ReFixVersionedInterface(pchVersion)) return static_cast<ISteamHTTP *>(rfv_);
            return &g_steamHTTPInstance;
        }
        virtual ISteamController *GetISteamController(HSteamUser hSteamUser, HSteamPipe hSteamPipe, const char *pchVersion) override { if (void* rfv_ = ReFixVersionedInterface(pchVersion)) return static_cast<ISteamController *>(rfv_);
            return &g_steamControllerInstance;
        }
        virtual ISteamUGC *GetISteamUGC(HSteamUser hSteamUser, HSteamPipe hSteamPipe, const char *pchVersion) override { if (void* rfv_ = ReFixVersionedInterface(pchVersion)) return static_cast<ISteamUGC *>(rfv_);
            return &g_steamUGCInstance;
        }
        virtual ISteamMusic *GetISteamMusic(HSteamUser hSteamuser, HSteamPipe hSteamPipe, const char *pchVersion) override { if (void* rfv_ = ReFixVersionedInterface(pchVersion)) return static_cast<ISteamMusic *>(rfv_); return &g_steamMusicInstance; }
        virtual ISteamMusicRemote *GetISteamMusicRemote(HSteamUser hSteamuser, HSteamPipe hSteamPipe, const char *pchVersion) override { if (void* rfv_ = ReFixVersionedInterface(pchVersion)) return static_cast<ISteamMusicRemote *>(rfv_); return &g_steamMusicRemoteInstance; }
        virtual ISteamHTMLSurface *GetISteamHTMLSurface(HSteamUser hSteamuser, HSteamPipe hSteamPipe, const char *pchVersion) override { if (void* rfv_ = ReFixVersionedInterface(pchVersion)) return static_cast<ISteamHTMLSurface *>(rfv_); return &g_steamHTMLSurfaceInstance; }
        virtual void DEPRECATED_Set_SteamAPI_CPostAPIResultInProcess(void (*)()) override {}
        virtual void DEPRECATED_Remove_SteamAPI_CPostAPIResultInProcess(void (*)()) override {}
        virtual void Set_SteamAPI_CCheckCallbackRegisteredInProcess(SteamAPI_CheckCallbackRegistered_t func) override {}
        virtual ISteamInventory *GetISteamInventory(HSteamUser hSteamuser, HSteamPipe hSteamPipe, const char *pchVersion) override { if (void* rfv_ = ReFixVersionedInterface(pchVersion)) return static_cast<ISteamInventory *>(rfv_);
            return &g_steamInventoryInstance;
        }
        virtual ISteamVideo *GetISteamVideo(HSteamUser hSteamuser, HSteamPipe hSteamPipe, const char *pchVersion) override { if (void* rfv_ = ReFixVersionedInterface(pchVersion)) return static_cast<ISteamVideo *>(rfv_); return &g_steamVideoInstance; }
        virtual ISteamParentalSettings *GetISteamParentalSettings(HSteamUser hSteamuser, HSteamPipe hSteamPipe, const char *pchVersion) override { if (void* rfv_ = ReFixVersionedInterface(pchVersion)) return static_cast<ISteamParentalSettings *>(rfv_); return &g_steamParentalSettingsInstance; }
        virtual ISteamInput *GetISteamInput(HSteamUser hSteamUser, HSteamPipe hSteamPipe, const char *pchVersion) override { if (void* rfv_ = ReFixVersionedInterface(pchVersion)) return static_cast<ISteamInput *>(rfv_);
            return &g_steamInputInstance;
        }
        virtual ISteamParties *GetISteamParties(HSteamUser hSteamUser, HSteamPipe hSteamPipe, const char *pchVersion) override { if (void* rfv_ = ReFixVersionedInterface(pchVersion)) return static_cast<ISteamParties *>(rfv_); return &g_steamPartiesInstance; }
        virtual ISteamRemotePlay *GetISteamRemotePlay(HSteamUser hSteamUser, HSteamPipe hSteamPipe, const char *pchVersion) override { if (void* rfv_ = ReFixVersionedInterface(pchVersion)) return static_cast<ISteamRemotePlay *>(rfv_); return &g_steamRemotePlayInstance; }
        virtual void DestroyAllInterfaces() override {}
    };
    static CSteamClient021Emu g_steamClient021Instance;

    // =========================================================================
    // INTERFACE RESOLUTION & PUBLIC ACCESSORS
    // =========================================================================
    void* GetGenericInterface(const char* pchVersion) {
        RecordCall();
        if (!pchVersion) return nullptr;
        if (void* rfv_ = ReFixVersionedInterface(pchVersion)) return rfv_;

        ReFixLog("[UnrealSteam] Resolving Interface Version: '%s'", pchVersion);

        if (strstr(pchVersion, "SteamClient021") || strstr(pchVersion, "STEAMCLIENT021"))
            return &g_steamClient021Instance;
        if (strstr(pchVersion, "SteamClient") || strstr(pchVersion, "STEAMCLIENT"))
            return &g_steamClientInstance;
        // Before the ISteamUser checks: "STEAMUSER" is a prefix of "STEAMUSERSTATS_INTERFACE_VERSION0xx", and
        // Garry's Mod got the ISteamUser object for its user stats (crash in GetUserDataFolder).
        if (strstr(pchVersion, "STEAMUSERSTATS") || strstr(pchVersion, "SteamUserStats"))
            return &g_steamUserStatsInstance;
        if (strstr(pchVersion, "SteamUser023") || strstr(pchVersion, "STEAMUSER023") ||
            strstr(pchVersion, "SteamUser022") || strstr(pchVersion, "STEAMUSER022"))
            return (ISteamUser*)&g_steamUserInstance;
        if (strstr(pchVersion, "SteamUser021") || strstr(pchVersion, "SteamUser020") ||
            strstr(pchVersion, "SteamUser019") || strstr(pchVersion, "SteamUser018") ||
            strstr(pchVersion, "SteamUser017") || strstr(pchVersion, "SteamUser016") ||
            strstr(pchVersion, "SteamUser015") || strstr(pchVersion, "SteamUser014") ||
            strstr(pchVersion, "SteamUser013") || strstr(pchVersion, "SteamUser012") ||
            strstr(pchVersion, "SteamUser011") || strstr(pchVersion, "SteamUser010") ||
            strstr(pchVersion, "SteamUser009") || strstr(pchVersion, "SteamUser008"))
            return &g_steamUser021Instance;
        if (strstr(pchVersion, "SteamUser0") || strstr(pchVersion, "STEAMUSER"))
            return &g_steamUserInstance;
        if (strstr(pchVersion, "SteamFriends") || strstr(pchVersion, "STEAMFRIENDS")) {
            if (strstr(pchVersion, "018") || strstr(pchVersion, "019") || strstr(pchVersion, "020") || strstr(pchVersion, "021")) {
                return (ISteamFriends*)&g_steamFriends018Instance;
            }
            return &g_steamFriendsInstance;
        }
        if (strstr(pchVersion, "SteamUtils") || strstr(pchVersion, "STEAMUTILS"))
            return &g_steamUtilsInstance;
        if (strstr(pchVersion, "SteamMatchMakingServers") || strstr(pchVersion, "STEAMMATCHMAKINGSERVERS") || strstr(pchVersion, "SteamMatchmakingServers"))
            return &g_steamMatchmakingServersInstance;
        if (strstr(pchVersion, "SteamMatchMaking") || strstr(pchVersion, "STEAMMATCHMAKING") || strstr(pchVersion, "SteamMatchmaking"))
            return &g_steamMatchmakingInstance;
        if (strstr(pchVersion, "STEAMAPPS") || strstr(pchVersion, "SteamApps"))
            return &g_steamAppsInstance;
        // 001's layout is unknown; CS:GO 2018's steamnetworkingsockets.dll accepts NULL and then asks for 002.
        if (strstr(pchVersion, "SteamNetworkingSocketsSerialized001")) return nullptr;
        if (strstr(pchVersion, "SteamNetworkingSocketsSerialized002"))
            return &g_steamNetworkingSocketsSerialized002Instance;
        if (strstr(pchVersion, "SteamNetworkingSocketsSerialized"))
            return &g_steamNetworkingSocketsSerialized005Instance;
        if (strstr(pchVersion, "SteamNetworkingSockets") || strstr(pchVersion, "STEAMNETWORKINGSOCKETS"))
            return &g_steamNetworkingSocketsInstance;
        if (strstr(pchVersion, "SteamNetworkingUtils") || strstr(pchVersion, "STEAMNETWORKINGUTILS"))
            return &g_steamNetworkingUtilsInstance;
        if (strstr(pchVersion, "SteamNetworkingMessages") || strstr(pchVersion, "STEAMNETWORKINGMESSAGES"))
            return &g_steamNetworkingMessagesInstance;
        if (strstr(pchVersion, "SteamNetworking") || strstr(pchVersion, "STEAMNETWORKING"))
            return &g_steamNetworkingInstance;
        if (strstr(pchVersion, "STEAMREMOTESTORAGE") || strstr(pchVersion, "SteamRemoteStorage"))
            return &g_steamRemoteStorageInstance;
        if (strstr(pchVersion, "STEAMUGC") || strstr(pchVersion, "SteamUGC"))
            return &g_steamUGCInstance;
        if (strstr(pchVersion, "SteamGameServerStats") || strstr(pchVersion, "STEAMGAMESERVERSTATS"))
            return &g_steamGameServerStatsInstance;
        if (strstr(pchVersion, "SteamGameServer012") || strstr(pchVersion, "SteamGameServer011") ||
            strstr(pchVersion, "SteamGameServer010") || strstr(pchVersion, "SteamGameServer009") ||
            strstr(pchVersion, "SteamGameServer008"))
            return &g_steamGameServer012Instance;
        if (strstr(pchVersion, "SteamGameServer") || strstr(pchVersion, "STEAMGAMESERVER"))
            return &g_steamGameServerInstance;
        if (strstr(pchVersion, "STEAMHTTP") || strstr(pchVersion, "SteamHTTP"))
            return &g_steamHTTPInstance;
        if (strstr(pchVersion, "SteamController") || strstr(pchVersion, "STEAMCONTROLLER"))
            return &g_steamControllerInstance;
        if (strstr(pchVersion, "SteamInput") || strstr(pchVersion, "STEAMINPUT"))
            return &g_steamInputInstance;
        if (strstr(pchVersion, "STEAMINVENTORY") || strstr(pchVersion, "SteamInventory"))
            return &g_steamInventoryInstance;
        if (strstr(pchVersion, "STEAMSCREENSHOTS") || strstr(pchVersion, "SteamScreenshots"))
            return &g_steamScreenshotsInstance;
        if (strstr(pchVersion, "STEAMTIMELINE") || strstr(pchVersion, "SteamTimeline"))
            return &g_steamTimelineInstance;
        if (strstr(pchVersion, "SteamMatchGameSearch") || strstr(pchVersion, "SteamGameSearch") || strstr(pchVersion, "STEAMGAMESEARCH"))
            return &g_steamGameSearchInstance;
        if (strstr(pchVersion, "STEAMAPPLIST") || strstr(pchVersion, "SteamAppList"))
            return &g_steamAppListInstance;
        if (strstr(pchVersion, "STEAMMUSICREMOTE") || strstr(pchVersion, "SteamMusicRemote"))
            return &g_steamMusicRemoteInstance;
        if (strstr(pchVersion, "STEAMMUSIC") || strstr(pchVersion, "SteamMusic"))
            return &g_steamMusicInstance;
        if (strstr(pchVersion, "STEAMHTMLSURFACE") || strstr(pchVersion, "SteamHTMLSurface"))
            return &g_steamHTMLSurfaceInstance;
        if (strstr(pchVersion, "STEAMVIDEO") || strstr(pchVersion, "SteamVideo"))
            return &g_steamVideoInstance;
        if (strstr(pchVersion, "STEAMPARENTALSETTINGS") || strstr(pchVersion, "SteamParentalSettings"))
            return &g_steamParentalSettingsInstance;
        if (strstr(pchVersion, "SteamParties") || strstr(pchVersion, "STEAMPARTIES"))
            return &g_steamPartiesInstance;
        if (strstr(pchVersion, "STEAMREMOTEPLAY") || strstr(pchVersion, "SteamRemotePlay"))
            return &g_steamRemotePlayInstance;
        if (strstr(pchVersion, "SteamGameCoordinator") || strstr(pchVersion, "STEAMGAMECOORDINATOR"))
            return ReFixGC::Get(false);
        if (strstr(pchVersion, "STEAMUNIFIEDMESSAGES") || strstr(pchVersion, "SteamUnifiedMessages"))
            return &g_steamUnifiedMessagesInstance;
        if (strstr(pchVersion, "SteamGameStats") || strstr(pchVersion, "STEAMGAMESTATS"))
            return &g_steamGameStatsInstance;

        ReFixLog("[UnrealSteam] Warning: Unrecognized interface '%s'", pchVersion);
        return nullptr;
    }

    // The game-server pipe gets its own coordinator: a listen server and its client share the process but must
    // not consume each other's GC messages.
    void* GetGenericInterfaceForUser(int32_t hUser, const char* pchVersion) {
        if (hUser == g_hGameServerUser && pchVersion &&
            (strstr(pchVersion, "SteamGameCoordinator") || strstr(pchVersion, "STEAMGAMECOORDINATOR")))
            return ReFixGC::Get(true);
        return GetGenericInterface(pchVersion);
    }

    void* FindOrCreateUserInterface(int32_t hUser, const char* pszVersion) {
        return GetGenericInterface(pszVersion);
    }

    void* FindOrCreateGameServerInterface(int32_t hUser, const char* pszVersion) {
        if (pszVersion && (strstr(pszVersion, "SteamGameCoordinator") || strstr(pszVersion, "STEAMGAMECOORDINATOR")))
            return ReFixGC::Get(true);
        return GetGenericInterface(pszVersion);
    }

    void* CreateInterface(const char* ver) {
        return GetGenericInterface(ver);
    }

    struct ContextInitData {
        void (*pFn)(void* pCtx);
        uintptr_t counter;
        void* ctx;
    };
    static std::atomic<uintptr_t> g_contextCounter{ 1 };

    void* ContextInit(void* pContextInitData) {
        if (!pContextInitData) return nullptr;
        static std::mutex ctxLock;
        std::lock_guard<std::mutex> lock(ctxLock);

        auto data = reinterpret_cast<ContextInitData*>(pContextInitData);
        void* localCtx = &data->ctx;
        if (data->counter != g_contextCounter.load()) {
            if (data->pFn) data->pFn(localCtx);
            data->counter = g_contextCounter.load();
        }
        return localCtx;
    }

    int32_t GetHSteamPipe() { return g_hSteamPipe; }
    int32_t GetHSteamUser() { return g_hSteamUser; }
    int32_t GameServer_GetHSteamPipe() { return g_hGameServerPipe; }
    int32_t GameServer_GetHSteamUser() { return g_hGameServerUser; }

    uint64_t GetLocalSteamID() { return g_localSteamID; }
    uint64_t GetActiveLobbyID() { return g_activeLobbyID.load(); }

    // The real AppID can arrive after init (steam_appid.txt written by the game, RestartAppIfNecessary).
    // Every instance must end up in the same discovery scope, so move LanCore to the new scope.
    void AdoptAppId(uint32_t appId) {
        if (appId == 0 || appId == 480 || appId == g_appID) return;
        uint32_t previous = g_appID;
        g_appID = appId;
        char appIdStr[16];
        sprintf_s(appIdStr, "%u", appId);
        SetEnvironmentVariableA("SteamAppId", appIdStr);
        SetEnvironmentVariableA("SteamGameId", appIdStr);
        if (g_transportMode.load() == TransportMode::Canonical) {
            refix::lan::ILanCore::Get().SetAppScope("Steam_" + std::to_string(appId));
            refix::lan::ILanCore::Get().Discovery().AnnouncePresence();
            if (refix::mods::GameFeatureRequested("csgo.gc")) {
                refix::gc::InitializeGCRelay();
            }
        }
#if REFIX_STEAM_LINK
        refix::steamlink::SetLocalGame(appId);
#endif
        ReFixOverlay::SetAppId(appId);
        ReFixLog("[UnrealSteam] Adopted AppID %u (was %u): LAN discovery scope updated", appId, previous);
    }
    const char* GetPersonaName() { return g_personaName.c_str(); }

    // ---- ReFix LAN overlay bridge (refix_overlay.h); called from the overlay thread ----
    static OverlayLobbyInfo g_externalLobbyState;
    static std::mutex g_externalLobbyMutex;

    void SetExternalLobbyState(uint64_t lobbyId, uint32_t members, uint32_t maxMembers, bool joinable) {
        std::lock_guard<std::mutex> lock(g_externalLobbyMutex);
        g_externalLobbyState.lobbyId = lobbyId;
        g_externalLobbyState.members = members;
        g_externalLobbyState.maxMembers = maxMembers;
        g_externalLobbyState.joinable = joinable;
    }

    OverlayLobbyInfo Overlay_LocalLobby() {
        OverlayLobbyInfo info;
        info.lobbyId = GetPreferredActiveLobbyID();
        if (!info.lobbyId) {
            std::lock_guard<std::mutex> lock(g_externalLobbyMutex);
            if (g_externalLobbyState.lobbyId != 0) return g_externalLobbyState;
            return info;
        }
        const CSteamID lobby(info.lobbyId);
        info.members = (uint32_t)(std::max)(1, g_steamMatchmakingInstance.GetNumLobbyMembers(lobby));
        bool joinable = true;
        ELobbyType type = k_ELobbyTypePublic;
        int maxMembers = 0;
        {
            std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
            auto it = g_lobbies.find(info.lobbyId);
            if (it != g_lobbies.end()) {
                joinable = it->second.joinable;
                type = it->second.type;
                maxMembers = it->second.maxMembers;
            }
        }
        info.maxMembers = maxMembers > 0 ? (uint32_t)maxMembers : 0;
        info.joinable = joinable && type != k_ELobbyTypePrivate && type != k_ELobbyTypeInvisible &&
                        (info.maxMembers == 0 || info.members < info.maxMembers);
        return info;
    }

    std::string Overlay_ConnectString() {
        std::string c = g_steamFriendsInstance.LocalRichPresence("connect");
        if (!c.empty()) return c;
        std::string photon = g_steamFriendsInstance.LocalRichPresence("refix_photon_room");
        if (!photon.empty()) return "refix_photon:" + photon;
        static const char* kRoomKeys[] = { "room", "room_code", "code", "lobby_code", "join_code" };
        for (const char* key : kRoomKeys) {
            std::string val = g_steamFriendsInstance.LocalRichPresence(key);
            if (!val.empty()) return "refix_room:" + val;
        }
        return {};
    }

    void Overlay_SetPersonaName(const std::string& name) {
        if (name.empty() || name.size() >= kPersonaNameCapacity) return;   // keeps GetPersonaName()'s buffer in place
        CSteamFriendsEmu::ApplyPersonaName(name.c_str());
        PersonaStateChange_t change = {};
        change.m_ulSteamID = g_localSteamID;
        change.m_nChangeFlags = k_EPersonaChangeName;
        PostCallback(PersonaStateChange_t::k_iCallback, &change, sizeof(change));
        ReFixLog("[UnrealSteam] Persona name changed by the overlay: '%s'", name.c_str());
    }

    void PreseedInviteLobby(uint64_t lobbyId, uint64_t senderSteamId, const std::string& connect) {
        if (lobbyId == 0) return;
        std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
        bool existed = (g_lobbies.find(lobbyId) != g_lobbies.end());
        LobbyInfo& lob = g_lobbies[lobbyId];
        lob.id = lobbyId;
        if (!existed) lob.isInvitePlaceholder = true;
        if (lob.owner == 0) lob.owner = senderSteamId;
        lob.joinable = true;
        if (lob.maxMembers == 0) lob.maxMembers = 16;
        if (!connect.empty() && lob.data.find("connect") == lob.data.end()) {
            lob.data["connect"] = connect;
        }
        if (senderSteamId != 0) {
            if (std::find(lob.members.begin(), lob.members.end(), senderSteamId) == lob.members.end()) {
                lob.members.push_back(senderSteamId);
            }
        }
        auto allLobs = refix::lan::ILanCore::Get().Lobby().GetAllKnownLobbies();
        for (const auto& r : allLobs) {
            uint64_t sId = refix::steam::ComputeLobbySteamID(r.lobbyId);
            if (sId == lobbyId || refix::steam::SteamLobbyRegistry::Get().GetSteamLobbyId(r.lobbyId) == lobbyId) {
                refix::steam::SteamLobbyRegistry::Get().EnsureSteamLobbyID(r.lobbyId, lobbyId);
                lob.maxMembers = r.maxMembers;
                lob.joinable = r.joinable;
                lob.isInvitePlaceholder = false;
                for (const auto& [k, v] : r.attributes) {
                    if (k.rfind("__", 0) != 0) lob.data[k] = v.asString;
                }
                break;
            }
        }
    }
    std::string GetSyntheticEosBridgeLobbyId(uint64_t lobbyId) {
        if (lobbyId == 0) return {};
        {
            std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
            auto it = g_lobbies.find(lobbyId);
            if (it != g_lobbies.end()) {
                auto itId = it->second.data.find("refix_eos_id");
                if (itId != it->second.data.end() && !itId->second.empty()) return itId->second;
                if (it->second.data.find("refix_eos_parts") != it->second.data.end()) return "__eos_bridge__";
            }
        }
        auto rec = FindLanCoreLobbyBySteamId(lobbyId);
        if (rec) {
            auto itId = rec->attributes.find("refix_eos_id");
            if (itId != rec->attributes.end() && !itId->second.asString.empty()) return itId->second.asString;
            if (rec->attributes.find("refix_eos_parts") != rec->attributes.end()) return "__eos_bridge__";
        }
        return {};
    }

    const char* GetFriendPersonaName(uint64_t steamIDFriend) {
        return g_steamFriendsInstance.GetFriendPersonaName(CSteamID(steamIDFriend));
    }
    uint32_t GetAppID() { return g_appID; }
    const char* GetGameLanguage() { return g_language.c_str(); }
    void SetGameLanguage(const char* lang) {
        if (!lang || !*lang) return;
        g_language = lang;
        SetEnvironmentVariableA("SteamLanguage", lang);
        if (!g_activeIniPath.empty()) {
            WritePrivateProfileStringA("Unreal.Steam", "Language", lang, g_activeIniPath.c_str());
            WritePrivateProfileStringA("Steam", "Language", lang, g_activeIniPath.c_str());
        }
        char exePath[MAX_PATH] = {};
        GetModuleFileNameA(NULL, exePath, MAX_PATH);
        std::string exeDir(exePath);
        const size_t slash = exeDir.find_last_of("\\/");
        if (slash != std::string::npos) exeDir.resize(slash + 1);
        std::vector<std::string> settingsDirs;
        if (!g_activeIniPath.empty()) {
            std::string iniDir = g_activeIniPath;
            const size_t iSlash = iniDir.find_last_of("\\/");
            if (iSlash != std::string::npos) {
                iniDir.resize(iSlash + 1);
                settingsDirs.push_back(iniDir + "steam_settings\\");
            }
        }
        HMODULE hSelf = nullptr;
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               (LPCSTR)&SetGameLanguage, &hSelf) && hSelf) {
            char dllPath[MAX_PATH] = {};
            GetModuleFileNameA(hSelf, dllPath, MAX_PATH);
            std::string dllDir(dllPath);
            const size_t dSlash = dllDir.find_last_of("\\/");
            if (dSlash != std::string::npos) {
                dllDir.resize(dSlash + 1);
                settingsDirs.push_back(dllDir + "steam_settings\\");
            }
        }
        std::string up = exeDir;
        for (int i = 0; i < 4; ++i, up += "..\\") {
            settingsDirs.push_back(up + "steam_settings\\");
        }
        for (const std::string& dir : settingsDirs) {
            const std::string lf = dir + "force_language.txt";
            if (GetFileAttributesA(lf.c_str()) != INVALID_FILE_ATTRIBUTES) {
                std::ofstream out(lf, std::ios::binary | std::ios::trunc);
                if (out) out.write(lang, (std::streamsize)strlen(lang));
            }
            const std::string cfg = dir + "configs.user.ini";
            if (GetFileAttributesA(cfg.c_str()) != INVALID_FILE_ATTRIBUTES) {
                WritePrivateProfileStringA("user::general", "language", lang, cfg.c_str());
            }
        }
    }

    // Latest-version interface accessors for generated versioned adapters
    ISteamClient* LatestClient() { return static_cast<ISteamClient*>(&g_steamClientInstance); }
    ISteamUser* LatestUser() { return static_cast<ISteamUser*>(&g_steamUserInstance); }
    ISteamGameServer* LatestGameServer() { return static_cast<ISteamGameServer*>(&g_steamGameServerInstance); }
    ISteamFriends* LatestFriends() { return static_cast<ISteamFriends*>(&g_steamFriends018Instance); }
    ISteamUtils* LatestUtils() { return static_cast<ISteamUtils*>(&g_steamUtilsInstance); }
    ISteamMatchmaking* LatestMatchmaking() { return static_cast<ISteamMatchmaking*>(&g_steamMatchmakingInstance); }
    ISteamNetworking* LatestNetworking() { return static_cast<ISteamNetworking*>(&g_steamNetworkingInstance); }
    ISteamUserStats* LatestUserStats() { return static_cast<ISteamUserStats*>(&g_steamUserStatsInstance); }
    ISteamApps* LatestApps() { return static_cast<ISteamApps*>(&g_steamAppsInstance); }
    ISteamRemoteStorage* LatestRemoteStorage() { return static_cast<ISteamRemoteStorage*>(&g_steamRemoteStorageInstance); }
    ISteamUGC* LatestUGC() { return static_cast<ISteamUGC*>(&g_steamUGCInstance); }
    ISteamHTTP* LatestHTTP() { return static_cast<ISteamHTTP*>(&g_steamHTTPInstance); }
    ISteamScreenshots* LatestScreenshots() { return static_cast<ISteamScreenshots*>(&g_steamScreenshotsInstance); }
    ISteamController* LatestController() { return static_cast<ISteamController*>(&g_steamControllerInstance); }
    ISteamInput* LatestInput() { return static_cast<ISteamInput*>(&g_steamInputInstance); }

    // Latest-version object by SDK class name, for the generated flat dispatcher.
    // static_cast keeps each entry compile-checked against the SDK class it serves.
    void* LatestByClassName(const char* className) {
        static const std::unordered_map<std::string, void*> s_latest = {
            { "ISteamClient", static_cast<ISteamClient*>(&g_steamClientInstance) },
            { "ISteamUser", static_cast<ISteamUser*>(&g_steamUserInstance) },
            { "ISteamFriends", static_cast<ISteamFriends*>(&g_steamFriends018Instance) },
            { "ISteamUtils", static_cast<ISteamUtils*>(&g_steamUtilsInstance) },
            { "ISteamMatchmaking", static_cast<ISteamMatchmaking*>(&g_steamMatchmakingInstance) },
            { "ISteamMatchmakingServers", static_cast<ISteamMatchmakingServers*>(&g_steamMatchmakingServersInstance) },
            { "ISteamUserStats", static_cast<ISteamUserStats*>(&g_steamUserStatsInstance) },
            { "ISteamApps", static_cast<ISteamApps*>(&g_steamAppsInstance) },
            { "ISteamNetworking", static_cast<ISteamNetworking*>(&g_steamNetworkingInstance) },
            { "ISteamNetworkingSockets", static_cast<ISteamNetworkingSockets*>(&g_steamNetworkingSocketsInstance) },
            { "ISteamNetworkingUtils", static_cast<ISteamNetworkingUtils*>(&g_steamNetworkingUtilsInstance) },
            { "ISteamNetworkingMessages", static_cast<ISteamNetworkingMessages*>(&g_steamNetworkingMessagesInstance) },
            { "ISteamRemoteStorage", static_cast<ISteamRemoteStorage*>(&g_steamRemoteStorageInstance) },
            { "ISteamUGC", static_cast<ISteamUGC*>(&g_steamUGCInstance) },
            { "ISteamGameServer", static_cast<ISteamGameServer*>(&g_steamGameServerInstance) },
            { "ISteamGameServerStats", static_cast<ISteamGameServerStats*>(&g_steamGameServerStatsInstance) },
            { "ISteamHTTP", static_cast<ISteamHTTP*>(&g_steamHTTPInstance) },
            { "ISteamInput", static_cast<ISteamInput*>(&g_steamInputInstance) },
            { "ISteamInventory", static_cast<ISteamInventory*>(&g_steamInventoryInstance) },
            { "ISteamScreenshots", static_cast<ISteamScreenshots*>(&g_steamScreenshotsInstance) },
            { "ISteamTimeline", static_cast<ISteamTimeline*>(&g_steamTimelineInstance) },
            { "ISteamGameSearch", static_cast<ISteamGameSearch*>(&g_steamGameSearchInstance) },
            { "ISteamAppList", static_cast<ISteamAppList*>(&g_steamAppListInstance) },
            { "ISteamMusic", static_cast<ISteamMusic*>(&g_steamMusicInstance) },
            { "ISteamMusicRemote", static_cast<ISteamMusicRemote*>(&g_steamMusicRemoteInstance) },
            { "ISteamHTMLSurface", static_cast<ISteamHTMLSurface*>(&g_steamHTMLSurfaceInstance) },
            { "ISteamVideo", static_cast<ISteamVideo*>(&g_steamVideoInstance) },
            { "ISteamParentalSettings", static_cast<ISteamParentalSettings*>(&g_steamParentalSettingsInstance) },
            { "ISteamParties", static_cast<ISteamParties*>(&g_steamPartiesInstance) },
            { "ISteamRemotePlay", static_cast<ISteamRemotePlay*>(&g_steamRemotePlayInstance) },
        };
        if (!className) return nullptr;
        auto it = s_latest.find(className);
        return it == s_latest.end() ? nullptr : it->second;
    }

    void* GetSteamClient() { return &g_steamClientInstance; }
    void* GetSteamUser() { return &g_steamUser021Instance; }
    void* GetSteamFriends() { return &g_steamFriendsInstance; }
    void* GetSteamUtils() { return &g_steamUtilsInstance; }
    void* GetSteamMatchmaking() { return &g_steamMatchmakingInstance; }
    void* GetSteamMatchmakingServers() { return &g_steamMatchmakingServersInstance; }
    void* GetSteamUserStats() { return &g_steamUserStatsInstance; }
    void* GetSteamApps() { return &g_steamAppsInstance; }
    void* GetSteamNetworking() { return &g_steamNetworkingInstance; }
    void* GetSteamNetworkingSockets() { RecordCall(); return &g_steamNetworkingSocketsInstance; }
    void* GetSteamNetworkingUtils() { RecordCall(); return &g_steamNetworkingUtilsInstance; }
    void* GetSteamNetworkingMessages() { RecordCall(); return &g_steamNetworkingMessagesInstance; }
    void* GetSteamRemoteStorage() { return &g_steamRemoteStorageInstance; }
    void* GetSteamUGC() { return &g_steamUGCInstance; }
    void* GetSteamGameServer() { return &g_steamGameServer012Instance; }
    void* GetSteamGameServerStats() { return &g_steamGameServerStatsInstance; }
    void* GetSteamGameServerNetworking() { return &g_steamNetworkingInstance; }
    void* GetSteamHTTP() { return &g_steamHTTPInstance; }
    void* GetSteamInput() { return &g_steamInputInstance; }
    void* GetSteamInventory() { return &g_steamInventoryInstance; }
    void* GetSteamScreenshots() { return &g_steamScreenshotsInstance; }
    void* GetSteamTimeline() { return &g_steamTimelineInstance; }
    void* GetSteamGameSearch() { return &g_steamGameSearchInstance; }
    void* GetSteamAppList() { return &g_steamAppListInstance; }
    void* GetSteamMusic() { return &g_steamMusicInstance; }
    void* GetSteamMusicRemote() { return &g_steamMusicRemoteInstance; }
    void* GetSteamHTMLSurface() { return &g_steamHTMLSurfaceInstance; }
    void* GetSteamVideo() { return &g_steamVideoInstance; }
    void* GetSteamParentalSettings() { return &g_steamParentalSettingsInstance; }
    void* GetSteamParties() { return &g_steamPartiesInstance; }
    void* GetSteamRemotePlay() { return &g_steamRemotePlayInstance; }

    void NotifyEOSLobby(uint64_t lobbyID) {
        if (lobbyID != 0) {
            g_activeLobbyID.store(lobbyID);
            LobbyInfo lob = {};
            lob.id = lobbyID;
            lob.owner = g_localSteamID;
            lob.maxMembers = 4;
            lob.joinable = true;
            lob.members.push_back(g_localSteamID);
            lob.lastSeen = std::chrono::steady_clock::now();
            g_lobbies[lobbyID] = lob;

            ReFixLog("[UnrealSteam] Synchronized active Lobby ID from EOS: %llu", lobbyID);
        }
    }

    void UnlockDLC(uint32_t dlcId) {
        if (dlcId == 0) return;
        {
            std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
            g_unlockedDLCs.insert(dlcId);
        }
        ReFixLog("[UnrealSteam] DLC %u unlocked locally", dlcId);
        DlcInstalled_t dlc = {};
        dlc.m_nAppID = dlcId;
        PostCallback(DlcInstalled_t::k_iCallback, &dlc, sizeof(dlc));
    }

    bool IsDLCUnlocked(uint32_t dlcId) {
        if (g_bypassLicenseCheck) return true;
        std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
        return g_unlockedDLCs.find(dlcId) != g_unlockedDLCs.end();
    }

    void AuthorizeMicroTxn(uint32_t appId, uint64_t orderId, bool bAuthorized) {
        MicroTxnAuthorizationResponse_t resp = {};
        resp.m_unAppID = appId ? appId : g_appID;
        resp.m_ulOrderID = orderId;
        resp.m_bAuthorized = bAuthorized ? 1 : 0;
        ReFixLog("[UnrealSteam] MicroTxn auth: appId=%u, orderId=%llu, authorized=%d", resp.m_unAppID, (unsigned long long)orderId, (int)resp.m_bAuthorized);
        PostCallback(MicroTxnAuthorizationResponse_t::k_iCallback, &resp, sizeof(resp));
    }

    bool SetRichPresence(const char* pchKey, const char* pchValue) {
        return g_steamFriendsInstance.SetRichPresence(pchKey, pchValue);
    }
    void ClearRichPresence() {
        g_steamFriendsInstance.ClearRichPresence();
    }
    const char* GetFriendRichPresence(uint64_t steamIDFriend, const char* pchKey) {
        return g_steamFriendsInstance.GetFriendRichPresence(CSteamID(steamIDFriend), pchKey);
    }
    int GetFriendRichPresenceKeyCount(uint64_t steamIDFriend) {
        return g_steamFriendsInstance.GetFriendRichPresenceKeyCount(CSteamID(steamIDFriend));
    }
    const char* GetFriendRichPresenceKeyByIndex(uint64_t steamIDFriend, int iKey) {
        return g_steamFriendsInstance.GetFriendRichPresenceKeyByIndex(CSteamID(steamIDFriend), iKey);
    }
    std::vector<std::pair<uint64_t, std::string>> GetAllFriendsWithRichPresence(const char* pchKey) {
        return g_steamFriendsInstance.GetAllFriendsWithRichPresence(pchKey);
    }

    uint64_t Matchmaking_CreateLobby(int eLobbyType, int cMaxMembers) {
        return g_steamMatchmakingInstance.CreateLobby((ELobbyType)eLobbyType, cMaxMembers);
    }
    uint64_t Matchmaking_JoinLobby(uint64_t steamIDLobby) {
        return g_steamMatchmakingInstance.JoinLobby(CSteamID(steamIDLobby));
    }
    void Matchmaking_LeaveLobby(uint64_t steamIDLobby) {
        g_steamMatchmakingInstance.LeaveLobby(CSteamID(steamIDLobby));
    }
    bool Matchmaking_SetLobbyData(uint64_t steamIDLobby, const char* pchKey, const char* pchValue) {
        return g_steamMatchmakingInstance.SetLobbyData(CSteamID(steamIDLobby), pchKey, pchValue);
    }
    const char* Matchmaking_GetLobbyData(uint64_t steamIDLobby, const char* pchKey) {
        return g_steamMatchmakingInstance.GetLobbyData(CSteamID(steamIDLobby), pchKey);
    }
    int Matchmaking_GetLobbyDataCount(uint64_t steamIDLobby) {
        return g_steamMatchmakingInstance.GetLobbyDataCount(CSteamID(steamIDLobby));
    }
    bool Matchmaking_GetLobbyDataByIndex(uint64_t steamIDLobby, int iLobbyData, char* pchKey, int cchKeyBufferSize, char* pchValue, int cchValueBufferSize) {
        return g_steamMatchmakingInstance.GetLobbyDataByIndex(CSteamID(steamIDLobby), iLobbyData, pchKey, cchKeyBufferSize, pchValue, cchValueBufferSize);
    }
    uint64_t Matchmaking_RequestLobbyList() {
        return g_steamMatchmakingInstance.RequestLobbyList();
    }
    void Matchmaking_AddRequestLobbyListStringFilter(const char* pchKeyToMatch, const char* pchValueToMatch, int eComparisonType) {
        g_steamMatchmakingInstance.AddRequestLobbyListStringFilter(pchKeyToMatch, pchValueToMatch, (ELobbyComparison)eComparisonType);
    }
    void Matchmaking_AddRequestLobbyListNumericalFilter(const char* pchKeyToMatch, int nValueToMatch, int eComparisonType) {
        g_steamMatchmakingInstance.AddRequestLobbyListNumericalFilter(pchKeyToMatch, nValueToMatch, (ELobbyComparison)eComparisonType);
    }
    void Matchmaking_AddRequestLobbyListNearValueFilter(const char* pchKeyToMatch, int nValueToBeCloseTo) {
        g_steamMatchmakingInstance.AddRequestLobbyListNearValueFilter(pchKeyToMatch, nValueToBeCloseTo);
    }
    void Matchmaking_AddRequestLobbyListFilterSlotsAvailable(int nSlotsAvailable) {
        g_steamMatchmakingInstance.AddRequestLobbyListFilterSlotsAvailable(nSlotsAvailable);
    }
    void Matchmaking_AddRequestLobbyListDistanceFilter(int eLobbyDistanceFilter) {
        g_steamMatchmakingInstance.AddRequestLobbyListDistanceFilter((ELobbyDistanceFilter)eLobbyDistanceFilter);
    }
    void Matchmaking_AddRequestLobbyListResultCountFilter(int cMaxResults) {
        g_steamMatchmakingInstance.AddRequestLobbyListResultCountFilter(cMaxResults);
    }
    void Matchmaking_AddRequestLobbyListCompatibleMembersFilter(uint64_t steamIDLobby) {
        g_steamMatchmakingInstance.AddRequestLobbyListCompatibleMembersFilter(CSteamID(steamIDLobby));
    }
    uint64_t Matchmaking_GetLobbyByIndex(int iLobby) {
        return g_steamMatchmakingInstance.GetLobbyByIndex(iLobby).ConvertToUint64();
    }
    int Matchmaking_GetNumLobbyMembers(uint64_t steamIDLobby) {
        return g_steamMatchmakingInstance.GetNumLobbyMembers(CSteamID(steamIDLobby));
    }
    uint64_t Matchmaking_GetLobbyMemberByIndex(uint64_t steamIDLobby, int iMember) {
        return g_steamMatchmakingInstance.GetLobbyMemberByIndex(CSteamID(steamIDLobby), iMember).ConvertToUint64();
    }
    uint64_t Matchmaking_GetLobbyOwner(uint64_t steamIDLobby) {
        return g_steamMatchmakingInstance.GetLobbyOwner(CSteamID(steamIDLobby)).ConvertToUint64();
    }
    bool Matchmaking_SetLobbyOwner(uint64_t steamIDLobby, uint64_t steamIDNewOwner) {
        return g_steamMatchmakingInstance.SetLobbyOwner(CSteamID(steamIDLobby), CSteamID(steamIDNewOwner));
    }
    bool Matchmaking_SetLobbyJoinable(uint64_t steamIDLobby, bool bLobbyJoinable) {
        return g_steamMatchmakingInstance.SetLobbyJoinable(CSteamID(steamIDLobby), bLobbyJoinable);
    }
    const char* Matchmaking_GetLobbyMemberData(uint64_t steamIDLobby, uint64_t steamIDUser, const char* pchKey) {
        return g_steamMatchmakingInstance.GetLobbyMemberData(CSteamID(steamIDLobby), CSteamID(steamIDUser), pchKey);
    }
    void Matchmaking_SetLobbyMemberData(uint64_t steamIDLobby, const char* pchKey, const char* pchValue) {
        g_steamMatchmakingInstance.SetLobbyMemberData(CSteamID(steamIDLobby), pchKey, pchValue);
    }
    bool Matchmaking_InviteUserToLobby(uint64_t steamIDLobby, uint64_t steamIDInvitee) {
        return g_steamMatchmakingInstance.InviteUserToLobby(CSteamID(steamIDLobby), CSteamID(steamIDInvitee));
    }
    bool Matchmaking_SetLobbyMemberLimit(uint64_t steamIDLobby, int cMaxMembers) {
        return g_steamMatchmakingInstance.SetLobbyMemberLimit(CSteamID(steamIDLobby), cMaxMembers);
    }
    int Matchmaking_GetLobbyMemberLimit(uint64_t steamIDLobby) {
        return g_steamMatchmakingInstance.GetLobbyMemberLimit(CSteamID(steamIDLobby));
    }
    bool Matchmaking_SetLobbyType(uint64_t steamIDLobby, int eLobbyType) {
        return g_steamMatchmakingInstance.SetLobbyType(CSteamID(steamIDLobby), (ELobbyType)eLobbyType);
    }
    bool Matchmaking_SetLinkedLobby(uint64_t steamIDLobby, uint64_t steamIDLobbyDependent) {
        return g_steamMatchmakingInstance.SetLinkedLobby(CSteamID(steamIDLobby), CSteamID(steamIDLobbyDependent));
    }
    bool Matchmaking_DeleteLobbyData(uint64_t steamIDLobby, const char* pchKey) {
        return g_steamMatchmakingInstance.DeleteLobbyData(CSteamID(steamIDLobby), pchKey);
    }
    bool Matchmaking_SendLobbyChatMsg(uint64_t steamIDLobby, const void* pvMsgBody, int cubMsgBody) {
        return g_steamMatchmakingInstance.SendLobbyChatMsg(CSteamID(steamIDLobby), pvMsgBody, cubMsgBody);
    }
    int Matchmaking_GetLobbyChatEntry(uint64_t steamIDLobby, int iChatID, uint64_t* pSteamIDUser, void* pvData, int cubData, int* peChatEntryType) {
        CSteamID user;
        int res = g_steamMatchmakingInstance.GetLobbyChatEntry(CSteamID(steamIDLobby), iChatID, &user, pvData, cubData, (EChatEntryType*)peChatEntryType);
        if (pSteamIDUser) *pSteamIDUser = user.ConvertToUint64();
        return res;
    }
    bool Matchmaking_RequestLobbyData(uint64_t steamIDLobby) {
        return g_steamMatchmakingInstance.RequestLobbyData(CSteamID(steamIDLobby));
    }
    void Matchmaking_SetLobbyGameServer(uint64_t steamIDLobby, uint32_t unGameServerIP, uint16_t unGameServerPort, uint64_t steamIDGameServer) {
        g_steamMatchmakingInstance.SetLobbyGameServer(CSteamID(steamIDLobby), unGameServerIP, unGameServerPort, CSteamID(steamIDGameServer));
    }
    bool Matchmaking_GetLobbyGameServer(uint64_t steamIDLobby, uint32_t* punGameServerIP, uint16_t* punGameServerPort, uint64_t* psteamIDGameServer) {
        CSteamID gs;
        bool res = g_steamMatchmakingInstance.GetLobbyGameServer(CSteamID(steamIDLobby), punGameServerIP, punGameServerPort, &gs);
        if (psteamIDGameServer) *psteamIDGameServer = gs.ConvertToUint64();
        return res;
    }
    int Matchmaking_GetFavoriteGameCount() {
        return g_steamMatchmakingInstance.GetFavoriteGameCount();
    }
    bool Matchmaking_GetFavoriteGame(int iGame, uint32_t* pnAppID, uint32_t* pnIP, uint16_t* pnConnPort, uint16_t* pnQueryPort, uint32_t* punFlags, uint32_t* pRTime32LastPlayedOnServer) {
        return g_steamMatchmakingInstance.GetFavoriteGame(iGame, (AppId_t*)pnAppID, (uint32*)pnIP, (uint16*)pnConnPort, (uint16*)pnQueryPort, (uint32*)punFlags, (uint32*)pRTime32LastPlayedOnServer);
    }
    int Matchmaking_AddFavoriteGame(uint32_t nAppID, uint32_t nIP, uint16_t nConnPort, uint16_t nQueryPort, uint32_t unFlags, uint32_t rTime32) {
        return g_steamMatchmakingInstance.AddFavoriteGame(nAppID, nIP, nConnPort, nQueryPort, unFlags, rTime32);
    }
    bool Matchmaking_RemoveFavoriteGame(uint32_t nAppID, uint32_t nIP, uint16_t nConnPort, uint16_t nQueryPort, uint32_t unFlags) {
        return g_steamMatchmakingInstance.RemoveFavoriteGame(nAppID, nIP, nConnPort, nQueryPort, unFlags);
    }

    bool Networking_SendP2PPacket(uint64_t steamIDRemote, const void* pubData, uint32_t cubData, int eP2PSendType, int nChannel) {
        return g_steamNetworkingInstance.SendP2PPacket(CSteamID(steamIDRemote), pubData, cubData, (EP2PSend)eP2PSendType, nChannel);
    }
    bool Networking_IsP2PPacketAvailable(uint32_t* pcubMsgSize, int nChannel) {
        return g_steamNetworkingInstance.IsP2PPacketAvailable(pcubMsgSize, nChannel);
    }
    bool Networking_ReadP2PPacket(void* pubDest, uint32_t cubDest, uint32_t* pcubMsgSize, uint64_t* psteamIDRemote, int nChannel) {
        CSteamID remote;
        bool ok = g_steamNetworkingInstance.ReadP2PPacket(pubDest, cubDest, pcubMsgSize, &remote, nChannel);
        if (ok && psteamIDRemote) *psteamIDRemote = remote.ConvertToUint64();
        return ok;
    }
    bool Networking_AcceptP2PSessionWithUser(uint64_t steamIDRemote) {
        return g_steamNetworkingInstance.AcceptP2PSessionWithUser(CSteamID(steamIDRemote));
    }
    bool Networking_CloseP2PSessionWithUser(uint64_t steamIDRemote) {
        return g_steamNetworkingInstance.CloseP2PSessionWithUser(CSteamID(steamIDRemote));
    }


    static void PatchEngineSecurityChecks() {
        std::thread([]() {
            bool enginePatched = false;
            bool clientPatched = false;

            for (int attempt = 0; attempt < 120; ++attempt) {
                std::this_thread::sleep_for(std::chrono::milliseconds(500));

                if (!enginePatched) {
                    HMODULE hEngine = GetModuleHandleW(L"engine.dll");
                    if (hEngine) {
                        uint8_t* base = (uint8_t*)hEngine;
                        PIMAGE_DOS_HEADER dos = (PIMAGE_DOS_HEADER)hEngine;
                        if (dos->e_magic == IMAGE_DOS_SIGNATURE) {
                            PIMAGE_NT_HEADERS nt = (PIMAGE_NT_HEADERS)(base + dos->e_lfanew);
                            if (nt->Signature == IMAGE_NT_SIGNATURE) {
                                size_t size = nt->OptionalHeader.SizeOfImage;
                                for (size_t i = 0; i + 32 < size; ++i) {
                                    if (base[i] == 0x56 && base[i+1] == 0x8b && base[i+7] == 0xff && base[i+8] == 0xd6 && base[i+9] == 0x68) {
                                        const char* pArg = *(const char**)(base + i + 10);
                                        if (pArg && !IsBadReadPtr(pArg, 9) && strcmp(pArg, "-insecure") == 0) {
                                            DWORD oldProt;
                                            if (VirtualProtect(base + i, 8, PAGE_EXECUTE_READWRITE, &oldProt)) {
                                                base[i] = 0xB0;     // mov al, 1
                                                base[i + 1] = 0x01;
                                                base[i + 2] = 0xC3; // ret
                                                VirtualProtect(base + i, 8, oldProt, &oldProt);
                                                ReFixLog("[SourceEngine] Successfully patched IsClientSecure at %p", base + i);
                                            }
                                            for (size_t k = i; k < i + 120 && k + 5 < size; ++k) {
                                                if (base[k] == 0xA0) {
                                                    uint8_t* pFlag = *(uint8_t**)(base + k + 1);
                                                    if (pFlag && VirtualProtect(pFlag, 1, PAGE_EXECUTE_READWRITE, &oldProt)) {
                                                        *pFlag = 1;
                                                        VirtualProtect(pFlag, 1, oldProt, &oldProt);
                                                        ReFixLog("[SourceEngine] Initialized bSecure flag at %p to 1", pFlag);
                                                    }
                                                    break;
                                                }
                                            }
                                            enginePatched = true;
                                            break;
                                        }
                                    }
                                }
                            }
                        }
                    }
                }

                if (enginePatched) break;
            }
        }).detach();
    }

    // Holds a second caller until the first one finishes, still pumping its window messages (it may own the
    // game window). WM_QUIT is put back for the game.
    static void WaitForInitialize() {
        bool quit = false;
        int quitCode = 0;
        while (MsgWaitForMultipleObjectsEx(1, &g_initDone, INFINITE, quit ? 0 : QS_ALLINPUT,
                                           quit ? 0 : MWMO_INPUTAVAILABLE) == WAIT_OBJECT_0 + 1) {
            MSG msg;
            while (!quit && PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                if (msg.message == WM_QUIT) {
                    quit = true;
                    quitCode = (int)msg.wParam;
                } else {
                    TranslateMessage(&msg);
                    DispatchMessageW(&msg);
                }
            }
        }
        if (quit) PostQuitMessage(quitCode);
    }

    bool Initialize() {
        g_shuttingDown.store(false, std::memory_order_release);
        bool owner = false;
        {
            std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
            if (!g_bInitialized) {
                g_bInitialized = owner = true;
                g_initThread = GetCurrentThreadId();
                ResetEvent(g_initDone);
                g_manualCallbackQueue.clear();
                g_manualServerCallbackQueue.clear();
            }
        }
        if (!owner) {
            // The owner itself gets here when its message pump re-enters the game: it must not wait on itself.
            if (g_initThread != GetCurrentThreadId()) WaitForInitialize();
            return g_bInitialized;
        }
        struct SignalDone { ~SignalDone() { SetEvent(g_initDone); } } signalDone;

        LoadConfig();

        // Register LanTransport socket lifecycle hook with SteamP2PHook
        refix::lan::LanTransport::SetGlobalSocketLifecycleCallback([](uintptr_t s, bool isCreated) {
            if (isCreated) {
                SteamP2PHook::RegisterInternalSocket(s);
            } else {
                SteamP2PHook::UnregisterInternalSocket(s);
            }
        });

        // H-01: Explicit Transport Ownership Decision
        // Primary transport is always the canonical ReFix Universal LAN Core.
        // Legacy UDP transport is ONLY initialized as a fallback if canonical fails
        // AND legacy fallback is permitted by policy (REFIX_DISABLE_LEGACY_FALLBACKS).
        bool forceCanonicalFail = false;
        char envForceFail[16] = {0};
        if (GetEnvironmentVariableA("REFIX_FORCE_CANONICAL_FAILURE", envForceFail, sizeof(envForceFail)) > 0) {
            forceCanonicalFail = (envForceFail[0] == '1' || envForceFail[0] == 't' || envForceFail[0] == 'T');
        }

        refix::lan::ILanCore& core = refix::lan::ILanCore::Get();
        bool canonicalOk = false;
        if (!forceCanonicalFail) {
            canonicalOk = core.Initialize("Steam_" + std::to_string(g_appID), g_listenPort);
        } else {
            ReFixLog("[UnrealSteam] Simulated canonical LanCore initialization failure (REFIX_FORCE_CANONICAL_FAILURE active)");
        }

        if (canonicalOk) {
            g_transportMode.store(TransportMode::Canonical);
            auto ep = core.Transport().GetLocalDataEndpoint();
            ReFixLog("[UnrealSteam] Universal LAN Core initialized. Mode=Canonical. DataEndpoint=%u.%u.%u.%u:%u, DiscoveryPort=%u",
                (ep.ipv4 >> 24) & 0xFF, (ep.ipv4 >> 16) & 0xFF, (ep.ipv4 >> 8) & 0xFF, ep.ipv4 & 0xFF,
                ep.port, core.Transport().GetDiscoveryPort());
            core.Identity().SetDisplayName(g_personaName);
            if (refix::mods::GameFeatureRequested("csgo.gc")) {
                refix::gc::InitializeGCRelay();
            }

        // Bind local SteamID
        refix::lan::PeerId localPeer = core.Identity().GetLocalPeerId();
        refix::lan::ExternalId ext;
        ext.platform = refix::lan::ExternalPlatform::Steam;
        ext.numericId = g_localSteamID;
        ext.stringId = std::to_string(g_localSteamID);

        refix::lan::PeerInfo selfInfo;
        selfInfo.peerId = localPeer;
        selfInfo.displayName = g_personaName;
        selfInfo.endpoint = core.Transport().GetLocalDataEndpoint();
        selfInfo.externalId = ext;
        selfInfo.state = refix::lan::PeerTransportState::Connected;
        core.Peers().RegisterOrUpdatePeer(selfInfo);
        core.Peers().BindExternalId(localPeer, ext);
        core.Discovery().AnnouncePresence();

        // Subscribe to LanCore events
        core.Callbacks().Subscribe(refix::lan::LanEvent::Type::PeerDiscovered, [](const refix::lan::LanEvent& ev) {
            auto pInfo = refix::lan::ILanCore::Get().Peers().FindByPeerId(ev.peerId);
            if (pInfo && pInfo->externalId.platform == refix::lan::ExternalPlatform::Steam && pInfo->externalId.numericId != 0) {
                uint64_t sid = pInfo->externalId.numericId;
                if (sid == g_localSteamID) {
                    if (ev.peerId != refix::lan::ILanCore::Get().Identity().GetLocalPeerId()) {
                        static std::atomic<bool> s_warned{ false };
                        if (!s_warned.exchange(true)) {
                            ReFixLog("[UnrealSteam] IDENTITY COLLISION: peer %s at %s uses our SteamID %llu (IdentityMode=%s). "
                                     "Set [User] IdentityMode=auto or give each PC its own SteamId.",
                                     pInfo->displayName.c_str(), pInfo->endpoint.ToString().c_str(), sid,
                                     g_autoIdentity ? "auto" : "fixed");
                        }
                    }
                    return;
                }
                std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
                DiscoveredPeer& dp = g_peers[sid];
                dp.steamID = sid;
                dp.personaName = pInfo->displayName;
                dp.ip = pInfo->endpoint.ipv4;
                dp.port = pInfo->endpoint.port;
                dp.lastSeen = std::chrono::steady_clock::now();
                SteamP2PHook::RegisterPeer(sid, pInfo->endpoint.ipv4, pInfo->endpoint.port);
                ReFixLog("[UnrealSteam] LanCore PeerDiscovered: steamID=%llu (%s) at %s",
                         sid, pInfo->displayName.c_str(), pInfo->endpoint.ToString().c_str());

                g_steamFriendsInstance.SendPresenceRequestSync(ev.peerId, pInfo->endpoint);
                g_steamFriendsInstance.SendPresenceFullSync(ev.peerId, pInfo->endpoint);

                PersonaStateChange_t change = {};
                change.m_ulSteamID = sid;
                change.m_nChangeFlags = k_EPersonaChangeName | k_EPersonaChangeStatus | k_EPersonaChangeRelationshipChanged;
                PostCallback(PersonaStateChange_t::k_iCallback, &change, sizeof(change));

                // Check for persona name collision across LAN
                if (_stricmp(pInfo->displayName.c_str(), g_personaName.c_str()) == 0 && g_localSteamID > sid) {
                    int suffix = 2;
                    while (true) {
                        std::string cand = g_basePersonaName + "_" + std::to_string(suffix);
                        bool taken = false;
                        for (const auto& peerPair : g_peers) {
                            if (_stricmp(peerPair.second.personaName.c_str(), cand.c_str()) == 0) {
                                taken = true;
                                break;
                            }
                        }
                        if (!taken) {
                            auto allPeers = refix::lan::ILanCore::Get().Peers().GetAllPeers();
                            for (const auto& p : allPeers) {
                                if (_stricmp(p.displayName.c_str(), cand.c_str()) == 0) {
                                    taken = true;
                                    break;
                                }
                            }
                        }
                        if (!taken) {
                            g_personaName = cand;
                            break;
                        }
                        suffix++;
                    }
                    refix::lan::ILanCore::Get().Identity().SetDisplayName(g_personaName);
                    SetEnvironmentVariableA("REFIX_STEAM_PERSONA_NAME", g_personaName.c_str());
                    SetEnvironmentVariableA("REFIX_USER_NAME", g_personaName.c_str());
                    SetEnvironmentVariableA("REFIX_USERNAME", g_personaName.c_str());
                    SetEnvironmentVariableA("SteamPersonaName", g_personaName.c_str());
                    refix::lan::ILanCore::Get().Discovery().AnnouncePresence();
                    ReFixLog("[UnrealSteam] Resolved LAN persona name collision with peer %llu: renamed local player to '%s'", sid, g_personaName.c_str());
                }
            }
        });

        // The transport is already receiving: peers discovered between Initialize() and the Subscribe()
        // above were dispatched to nobody (typical for the 2nd instance, whose peers are already
        // beaconing). Replay them so the adapter learns about every peer that exists right now.
        for (const auto& known : core.Peers().GetAllPeers()) {
            if (known.peerId == localPeer) continue;
            refix::lan::LanEvent replay;
            replay.type = refix::lan::LanEvent::Type::PeerDiscovered;
            replay.peerId = known.peerId;
            core.Callbacks().PostEvent(replay);
        }

        core.Callbacks().Subscribe(refix::lan::LanEvent::Type::LobbyCreated, [](const refix::lan::LanEvent& ev) {
            uint64_t steamLobbyId = EnsureSteamLobbyID(ev.lobbyId);
            if (steamLobbyId == 0) {
                ReFixLog("[UnrealSteam] LanCore LobbyCreated: Ignored rejected/collided coreId='%s'", ev.lobbyId.c_str());
                return;
            }
            ReFixLog("[UnrealSteam] LanCore LobbyCreated: coreId='%s' -> steamID=%llu", ev.lobbyId.c_str(), steamLobbyId);

            auto rec = refix::lan::ILanCore::Get().Lobby().GetLobby(ev.lobbyId);
            if (rec) {
                std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
                LobbyInfo& lob = g_lobbies[steamLobbyId];
                lob.id = steamLobbyId;
                lob.maxMembers = rec->maxMembers;
                lob.joinable = rec->joinable;
                lob.lastSeen = std::chrono::steady_clock::now();
                for (const auto& [k, v] : rec->attributes) {
                    lob.data[k] = v.asString;
                }
            }
            LobbyDataUpdate_t resp = {};
            resp.m_ulSteamIDLobby = steamLobbyId;
            resp.m_ulSteamIDMember = steamLobbyId;
            resp.m_bSuccess = 1;
            PostCallback(LobbyDataUpdate_t::k_iCallback, &resp, sizeof(resp));
        });

        core.Callbacks().Subscribe(refix::lan::LanEvent::Type::LobbyDestroyed, [](const refix::lan::LanEvent& ev) {
            std::string coreId = ev.lobbyId;
            uint64_t sId = refix::steam::SteamLobbyRegistry::Get().GetSteamLobbyId(coreId);
            refix::steam::SteamLobbyRegistry::Get().UnregisterLobby(coreId);
            if (sId != 0) {
                std::lock_guard<std::recursive_mutex> elock(g_emuMutex);
                g_lobbies.erase(sId);
                if (g_activeLobbyID.load() == sId) {
                    g_activeLobbyID.store(FindPreferredLobbyLocked(sId));
                }
                ReFixLog("[UnrealSteam] LanCore LobbyDestroyed: Unregistered mapping for coreId='%s', steamID=%llu",
                         coreId.c_str(), sId);
            }
        });

        core.Callbacks().Subscribe(refix::lan::LanEvent::Type::LobbyUpdated, [](const refix::lan::LanEvent& ev) {
            auto rec = refix::lan::ILanCore::Get().Lobby().GetLobby(ev.lobbyId);
            if (!rec) return;

            uint64_t steamLobbyId = EnsureSteamLobbyID(ev.lobbyId);
            if (steamLobbyId == 0) return;
            {
                std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
                LobbyInfo& lob = g_lobbies[steamLobbyId];
                lob.id = steamLobbyId;
                lob.maxMembers = rec->maxMembers;
                lob.joinable = rec->joinable;
                lob.isInvitePlaceholder = false;
                lob.lastSeen = std::chrono::steady_clock::now();

                uint64_t ownerSteamId = 0;
                auto itOwnerAttr = rec->attributes.find("__steam_owner");
                if (itOwnerAttr != rec->attributes.end() && !itOwnerAttr->second.asString.empty()) {
                    ownerSteamId = _strtoui64(itOwnerAttr->second.asString.c_str(), nullptr, 10);
                }

                auto ownerInfo = refix::lan::ILanCore::Get().Peers().FindByPeerId(rec->ownerPeerId);
                if (ownerInfo && ownerInfo->externalId.numericId != 0) {
                    lob.owner = ownerInfo->externalId.numericId;
                } else if (ownerSteamId != 0) {
                    lob.owner = ownerSteamId;
                    refix::lan::PeerInfo hInfo;
                    hInfo.peerId = rec->ownerPeerId;
                    hInfo.machineId = rec->ownerPeerId.high;
                    hInfo.endpoint = rec->hostEndpoint;
                    hInfo.externalId.platform = refix::lan::ExternalPlatform::Steam;
                    hInfo.externalId.numericId = ownerSteamId;
                    hInfo.externalId.stringId = std::to_string(ownerSteamId);
                    hInfo.state = refix::lan::PeerTransportState::Discovered;
                    refix::lan::ILanCore::Get().Peers().RegisterOrUpdatePeer(hInfo);
                }

                lob.members.clear();
                for (const auto& m : rec->members) {
                    auto mInfo = refix::lan::ILanCore::Get().Peers().FindByPeerId(m.peerId);
                    if (mInfo && mInfo->externalId.numericId != 0) {
                        lob.members.push_back(mInfo->externalId.numericId);
                    }
                }

                for (const auto& [k, v] : rec->attributes) {
                    if (k.rfind("__", 0) != 0) lob.data[k] = v.asString;
                }

                g_pendingLobbyDataRequests.erase(
                    std::remove_if(g_pendingLobbyDataRequests.begin(), g_pendingLobbyDataRequests.end(),
                                   [steamLobbyId](const PendingLobbyDataRequest& req) { return req.lobbyId == steamLobbyId; }),
                    g_pendingLobbyDataRequests.end());
            }

            LobbyDataUpdate_t dataUpd = {};
            dataUpd.m_ulSteamIDLobby = steamLobbyId;
            dataUpd.m_ulSteamIDMember = steamLobbyId;
            dataUpd.m_bSuccess = 1;
            PostCallback(LobbyDataUpdate_t::k_iCallback, &dataUpd, sizeof(dataUpd));
        });

                core.Callbacks().Subscribe(refix::lan::LanEvent::Type::LobbyUpdated, [](const refix::lan::LanEvent& ev) {
            uint64_t steamLobbyId = EnsureSteamLobbyID(ev.lobbyId);
            if (steamLobbyId == 0) return;

            auto rec = refix::lan::ILanCore::Get().Lobby().GetLobby(ev.lobbyId);
            if (!rec) return;

            CSteamMatchmakingEmu::SyncLobbyEndpoints(steamLobbyId);

            uint32_t prevGsIp = 0;
            uint16_t prevGsPort = 0;
            uint64_t prevGsId = 0;
            {
                std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
                auto it = g_lobbies.find(steamLobbyId);
                if (it != g_lobbies.end()) {
                    prevGsIp = it->second.gameServerIP;
                    prevGsPort = it->second.gameServerPort;
                    prevGsId = it->second.gameServerSteamID;
                    it->second.isInvitePlaceholder = false;
                    for (const auto& [k, v] : rec->attributes) {
                        if (k.rfind("__", 0) != 0) it->second.data[k] = v.asString;
                    }
                    auto itIp = rec->attributes.find("__gs_ip");
                    if (itIp != rec->attributes.end() && !itIp->second.asString.empty()) {
                        it->second.gameServerIP = (uint32_t)_strtoui64(itIp->second.asString.c_str(), nullptr, 10);
                    }
                    auto itPort = rec->attributes.find("__gs_port");
                    if (itPort != rec->attributes.end() && !itPort->second.asString.empty()) {
                        it->second.gameServerPort = (uint16_t)std::strtoul(itPort->second.asString.c_str(), nullptr, 10);
                    }
                    auto itId = rec->attributes.find("__gs_id");
                    if (itId != rec->attributes.end() && !itId->second.asString.empty()) {
                        it->second.gameServerSteamID = _strtoui64(itId->second.asString.c_str(), nullptr, 10);
                    }
                }
            }

            LobbyDataUpdate_t dataUpd = {};
            dataUpd.m_ulSteamIDLobby = steamLobbyId;
            dataUpd.m_ulSteamIDMember = steamLobbyId;
            dataUpd.m_bSuccess = 1;
            PostCallback(LobbyDataUpdate_t::k_iCallback, &dataUpd, sizeof(dataUpd));

            // Check if game server endpoint changed or was announced
            {
                std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
                auto it = g_lobbies.find(steamLobbyId);
                if (it != g_lobbies.end() && (it->second.gameServerPort != 0 || it->second.gameServerSteamID != 0)) {
                    if (it->second.gameServerIP != prevGsIp || it->second.gameServerPort != prevGsPort || it->second.gameServerSteamID != prevGsId) {
                        LobbyGameCreated_t lgc = {};
                        lgc.m_ulSteamIDLobby = steamLobbyId;
                        lgc.m_ulSteamIDGameServer = it->second.gameServerSteamID;
                        lgc.m_unIP = it->second.gameServerIP;
                        lgc.m_usPort = it->second.gameServerPort;
                        PostCallback(LobbyGameCreated_t::k_iCallback, &lgc, sizeof(lgc));
                        ReFixLog("[UnrealSteam] LanCore LobbyUpdated: GameServer connected! IP=%u port=%u serverSteamID=%llu",
                                 lgc.m_unIP, lgc.m_usPort, lgc.m_ulSteamIDGameServer);
                    }
                }
            }
        });

        core.Callbacks().Subscribe(refix::lan::LanEvent::Type::MemberJoined, [](const refix::lan::LanEvent& ev) {
            uint64_t steamLobbyId = EnsureSteamLobbyID(ev.lobbyId);
            if (steamLobbyId == 0) return;

            uint64_t memberSteamId = 0;
            auto mInfo = refix::lan::ILanCore::Get().Peers().FindByPeerId(ev.peerId);
            if (mInfo && mInfo->externalId.numericId != 0) {
                memberSteamId = mInfo->externalId.numericId;
            }

            if (memberSteamId != 0) {
                {
                    std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
                    auto& members = g_lobbies[steamLobbyId].members;
                    if (std::find(members.begin(), members.end(), memberSteamId) == members.end()) {
                        members.push_back(memberSteamId);
                    }
                }

                LobbyChatUpdate_t cu = {};
                cu.m_ulSteamIDLobby = steamLobbyId;
                cu.m_ulSteamIDUserChanged = memberSteamId;
                cu.m_ulSteamIDMakingChange = memberSteamId;
                cu.m_rgfChatMemberStateChange = 0x0001; // k_EChatMemberStateChangeEntered
                PostCallback(LobbyChatUpdate_t::k_iCallback, &cu, sizeof(cu));

                LobbyDataUpdate_t memUpd = {};
                memUpd.m_ulSteamIDLobby = steamLobbyId;
                memUpd.m_ulSteamIDMember = memberSteamId;
                memUpd.m_bSuccess = 1;
                PostCallback(LobbyDataUpdate_t::k_iCallback, &memUpd, sizeof(memUpd));
            }
        });

        core.Callbacks().Subscribe(refix::lan::LanEvent::Type::MemberLeft, [](const refix::lan::LanEvent& ev) {
            uint64_t steamLobbyId = EnsureSteamLobbyID(ev.lobbyId);
            if (steamLobbyId == 0) return;

            auto& core = refix::lan::ILanCore::Get();
            uint64_t memberSteamId = 0;
            auto mInfo = core.Peers().FindByPeerId(ev.peerId);
            if (mInfo && mInfo->externalId.numericId != 0) {
                memberSteamId = mInfo->externalId.numericId;
            }

            if (memberSteamId != 0) {
                // Two instances sharing the same Steam tunnel account share memberSteamId across different PeerIds.
                // Keep memberSteamId in lob.members and suppress MemberLeft if the local user or another remaining
                // peer in rec->members still carries that SteamID so leaving B does not tear down A's room.
                bool stillPresent = (ev.peerId != core.Identity().GetLocalPeerId() && memberSteamId == g_localSteamID);
                if (!stillPresent) {
                    if (auto rec = core.Lobby().GetLobby(ev.lobbyId)) {
                        for (const auto& m : rec->members) {
                            if (m.peerId == ev.peerId) continue;
                            auto otherInfo = core.Peers().FindByPeerId(m.peerId);
                            if (otherInfo && otherInfo->externalId.numericId == memberSteamId) {
                                stillPresent = true;
                                break;
                            }
                        }
                    }
                }
                if (stillPresent) return;

                {
                    std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
                    auto it = g_lobbies.find(steamLobbyId);
                    if (it != g_lobbies.end()) {
                        auto& members = it->second.members;
                        members.erase(std::remove(members.begin(), members.end(), memberSteamId), members.end());
                    }
                }

                LobbyChatUpdate_t cu = {};
                cu.m_ulSteamIDLobby = steamLobbyId;
                cu.m_ulSteamIDUserChanged = memberSteamId;
                cu.m_ulSteamIDMakingChange = memberSteamId;
                cu.m_rgfChatMemberStateChange = (ev.leaveReason == refix::lan::MemberLeaveReason::Kicked) ? 0x0008 : 0x0002;
                PostCallback(LobbyChatUpdate_t::k_iCallback, &cu, sizeof(cu));
            }
        });

        core.Callbacks().Subscribe(refix::lan::LanEvent::Type::LobbyJoinResult, [](const refix::lan::LanEvent& ev) {
            uint64_t steamLobbyId = EnsureSteamLobbyID(ev.lobbyId);
            std::vector<SteamAPICall_t> callHandles;
            {
                std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
                auto it = g_pendingJoins.find(ev.lobbyId);
                if (it != g_pendingJoins.end()) {
                    callHandles = it->second.callHandles;
                    g_pendingJoins.erase(it);
                }
            }

            if (ev.success && steamLobbyId == 0) {
                refix::lan::ILanCore::Get().Lobby().LeaveLobby(ev.lobbyId);
                ReFixLog("[UnrealSteam] LanCore LobbyJoinResult: Collision rejected for joined lobby coreId='%s'", ev.lobbyId.c_str());

                LobbyEnter_t resp = {};
                resp.m_ulSteamIDLobby = 0;
                resp.m_rgfChatPermissions = 0;
                resp.m_bLocked = false;
                resp.m_EChatRoomEnterResponse = k_EChatRoomEnterResponseError;
                for (uint64_t ch : callHandles) {
                    if (ch != 0) CompleteCallResult(ch, LobbyEnter_t::k_iCallback, &resp, sizeof(resp), true);
                }
                PostCallback(LobbyEnter_t::k_iCallback, &resp, sizeof(resp));
                return;
            }

            LobbyEnter_t resp = {};
            resp.m_ulSteamIDLobby = steamLobbyId;
            resp.m_rgfChatPermissions = 0xFFFFFFFF;
            resp.m_bLocked = false;

            if (ev.success) {
                resp.m_EChatRoomEnterResponse = k_EChatRoomEnterResponseSuccess;
                SetActiveLobbyPreferringNative(steamLobbyId);
                {
                    std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
                    LobbyInfo& lob = g_lobbies[steamLobbyId];
                    lob.id = steamLobbyId;

                    auto rec = refix::lan::ILanCore::Get().Lobby().GetLobby(ev.lobbyId);
                    if (rec) {
                        lob.maxMembers = rec->maxMembers;
                        lob.joinable = rec->joinable;
                        lob.isInvitePlaceholder = false;
                        lob.lastSeen = std::chrono::steady_clock::now();

                        uint64_t ownerSteamId = 0;
                        auto itOwnerAttr = rec->attributes.find("__steam_owner");
                        if (itOwnerAttr != rec->attributes.end() && !itOwnerAttr->second.asString.empty()) {
                            ownerSteamId = _strtoui64(itOwnerAttr->second.asString.c_str(), nullptr, 10);
                        }

                        auto ownerInfo = refix::lan::ILanCore::Get().Peers().FindByPeerId(rec->ownerPeerId);
                        if (ownerInfo && ownerInfo->externalId.numericId != 0) {
                            lob.owner = ownerInfo->externalId.numericId;
                        } else if (ownerSteamId != 0) {
                            lob.owner = ownerSteamId;
                        }

                        lob.members.clear();
                        for (const auto& m : rec->members) {
                            auto mInfo = refix::lan::ILanCore::Get().Peers().FindByPeerId(m.peerId);
                            if (mInfo && mInfo->externalId.numericId != 0) {
                                if (std::find(lob.members.begin(), lob.members.end(), mInfo->externalId.numericId) == lob.members.end()) {
                                    lob.members.push_back(mInfo->externalId.numericId);
                                }
                            }
                        }

                        for (const auto& [k, v] : rec->attributes) {
                            if (k.rfind("__", 0) != 0) lob.data[k] = v.asString;
                        }
                    }

                    if (std::find(lob.members.begin(), lob.members.end(), g_localSteamID) == lob.members.end()) {
                        lob.members.push_back(g_localSteamID);
                    }
                }
                CSteamMatchmakingEmu::SyncLobbyEndpoints(steamLobbyId);
                for (uint64_t ch : callHandles) {
                    if (ch != 0) CompleteCallResult(ch, LobbyEnter_t::k_iCallback, &resp, sizeof(resp), false);
                }
                PostCallback(LobbyEnter_t::k_iCallback, &resp, sizeof(resp));

                LobbyDataUpdate_t dataUpd = {};
                dataUpd.m_ulSteamIDLobby = steamLobbyId;
                dataUpd.m_ulSteamIDMember = steamLobbyId;
                dataUpd.m_bSuccess = 1;
                PostCallback(LobbyDataUpdate_t::k_iCallback, &dataUpd, sizeof(dataUpd));

                // Also post LobbyDataUpdate_t for each member in the lobby so UI refreshes player cards
                std::vector<uint64_t> currentMembers;
                {
                    std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
                    auto it = g_lobbies.find(steamLobbyId);
                    if (it != g_lobbies.end()) {
                        currentMembers = it->second.members;
                    }
                }
                for (uint64_t memSid : currentMembers) {
                    LobbyDataUpdate_t memUpd = {};
                    memUpd.m_ulSteamIDLobby = steamLobbyId;
                    memUpd.m_ulSteamIDMember = memSid;
                    memUpd.m_bSuccess = 1;
                    PostCallback(LobbyDataUpdate_t::k_iCallback, &memUpd, sizeof(memUpd));
                }
                ReFixLog("[UnrealSteam] LanCore LobbyJoinResult: Successfully joined lobby %llu (coreId='%s')",
                         steamLobbyId, ev.lobbyId.c_str());
            } else {
                if (ev.joinResponseCode == 1) {
                    resp.m_EChatRoomEnterResponse = k_EChatRoomEnterResponseFull;
                } else if (ev.joinResponseCode == 2) {
                    resp.m_EChatRoomEnterResponse = k_EChatRoomEnterResponseNotAllowed;
                } else {
                    resp.m_EChatRoomEnterResponse = k_EChatRoomEnterResponseDoesntExist;
                }
                for (uint64_t ch : callHandles) {
                    if (ch != 0) CompleteCallResult(ch, LobbyEnter_t::k_iCallback, &resp, sizeof(resp), true);
                }
                PostCallback(LobbyEnter_t::k_iCallback, &resp, sizeof(resp));
                ReFixLog("[UnrealSteam] LanCore LobbyJoinResult: Join REJECTED for lobby %llu (coreId='%s', code=%u)",
                         steamLobbyId, ev.lobbyId.c_str(), ev.joinResponseCode);
            }
        });

        core.Callbacks().Subscribe(refix::lan::LanEvent::Type::DataPacketReceived, [](const refix::lan::LanEvent& ev) {
            uint64_t senderSteamId = 0;
            auto pInfo = refix::lan::ILanCore::Get().Peers().FindByPeerId(ev.peerId);
            if (pInfo && pInfo->externalId.numericId != 0) {
                senderSteamId = pInfo->externalId.numericId;
            }

            // Require k_nRfxsMagic so 'REFX' SteamP2PHook traffic on channel 250 is not swallowed.
            if (ev.payload.size() >= 4 && *(const uint32_t*)ev.payload.data() == k_nRfxsMagic) {
                if (ev.payload.size() >= sizeof(RfxsHandshake) && ev.payload[4] == 0x01) {
                    const RfxsHandshake* hs = (const RfxsHandshake*)ev.payload.data();
                    if (hs->clientSteamId != 0) {
                        senderSteamId = hs->clientSteamId;
                        auto peerRec = refix::lan::ILanCore::Get().Peers().FindByPeerId(ev.peerId);
                        refix::lan::PeerInfo pInfoRecord;
                        if (peerRec) {
                            pInfoRecord = *peerRec;
                        } else {
                            pInfoRecord.peerId = ev.peerId;
                            pInfoRecord.machineId = ev.peerId.high;
                            pInfoRecord.state = refix::lan::PeerTransportState::Connected;
                        }
                        pInfoRecord.externalId.platform = refix::lan::ExternalPlatform::Steam;
                        pInfoRecord.externalId.numericId = hs->clientSteamId;
                        pInfoRecord.externalId.stringId = std::to_string(hs->clientSteamId);
                        refix::lan::ILanCore::Get().Peers().RegisterOrUpdatePeer(pInfoRecord);
                        refix::lan::ILanCore::Get().Peers().BindExternalId(ev.peerId, pInfoRecord.externalId);

                        std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
                        DiscoveredPeer& dp = g_peers[hs->clientSteamId];
                        dp.steamID = hs->clientSteamId;
                        dp.personaName = pInfoRecord.displayName.empty() ? "ReFix Peer" : pInfoRecord.displayName;
                        dp.ip = pInfoRecord.endpoint.ipv4;
                        dp.port = pInfoRecord.endpoint.port;
                        dp.lastSeen = std::chrono::steady_clock::now();
                    }
                }
                ProcessRfxsPacket(senderSteamId, ev.payload.data(), ev.payload.size());
                return;
            }
            if (ev.payload.size() >= 4 && *(const uint32_t*)ev.payload.data() == refix::gc::kGCRelayMagicValue) {
                refix::gc::HandleRelayPacket(ev.peerId, ev.payload.data(), ev.payload.size());
                return;
            }
            if (ev.channel == CSteamFriendsEmu::kRichPresenceChannel || (ev.payload.size() >= 4 && *(const uint32_t*)ev.payload.data() == CSteamFriendsEmu::kRichPresenceMagic)) {
                g_steamFriendsInstance.HandleReceiveRichPresence(senderSteamId, ev.payload.data(), ev.payload.size());
                return;
            }
            if (ReceiveLobbyChat(senderSteamId, ev.channel, ev.payload)) return;

            int actualChannel = ev.channel;
            P2PPacket pkt;
            pkt.senderID = senderSteamId;
            if (ev.channel == kSteamMessagesChannel && ev.payload.size() >= 8 &&
                *(const uint32_t*)ev.payload.data() == kSteamMessagesMagic) {
                actualChannel = *(const int32_t*)(ev.payload.data() + 4);
                pkt.data.assign(ev.payload.begin() + 8, ev.payload.end());
            } else {
                pkt.data = ev.payload;
            }
            pkt.channel = actualChannel;

            MaybeDispatchP2PSessionRequest(senderSteamId);

            std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
            g_p2pIncoming[actualChannel].push(pkt);
            ReFixLog("[UnrealSteam] LanCore DataPacketReceived: channel=%d sender=%llu bytes=%zu",
                     actualChannel, senderSteamId, pkt.data.size());
        });
        } else {
            ReFixLog("[UnrealSteam] Error: Canonical LanCore::Initialize failed for port %u.", g_listenPort);
            if (ShouldUseLegacyFallback()) {
                ReFixLog("[UnrealSteam] Transport Ownership: Canonical failed; engaging legacy UDP fallback as permitted by policy.");
                InitSockets();
                if (g_udpSocket != INVALID_SOCKET) {
                    g_transportMode.store(TransportMode::LegacyFallback);
                    ReFixLog("[UnrealSteam] Mode=LegacyFallback active on port %u (handle=%p).", g_listenPort, (void*)g_udpSocket);
                } else {
                    g_transportMode.store(TransportMode::Failed);
                    ReFixLog("[UnrealSteam] Fatal: Legacy UDP socket fallback initialization failed.");
                    std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
                    g_bInitialized = false;
                    return false;
                }
            } else {
                g_transportMode.store(TransportMode::Failed);
                ReFixLog("[UnrealSteam] Fatal: Canonical LAN Core initialization failed and legacy fallback is disabled (REFIX_DISABLE_LEGACY_FALLBACKS).");
                std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
                g_bInitialized = false;
                return false;
            }
        }

        if (g_transportMode.load() == TransportMode::Canonical) StartLanPump();
        g_contextCounter.fetch_add(1);
        PatchEngineSecurityChecks();

        // Queue SteamServersConnected_t and PersonaStateChange_t on startup
        SteamServersConnected_t conn = {};
        PostCallback(SteamServersConnected_t::k_iCallback, &conn, sizeof(conn), 0.01);

        PersonaStateChange_t localChange = {};
        localChange.m_ulSteamID = g_localSteamID;
        localChange.m_nChangeFlags = k_EPersonaChangeName | k_EPersonaChangeStatus;
        PostCallback(PersonaStateChange_t::k_iCallback, &localChange, sizeof(localChange), 0.05);

        // Since SDK 1.61 Steam delivers the local user's stats by itself after init (RequestCurrentStats is gone),
        // and Unreal 5.x waits for this UserStatsReceived_t before it treats stats/achievements as ready
        // (GRAIN ROT's "new game" did nothing without it). Delayed so listeners registered after init get it.
        UserStatsReceived_t stats = {};
        stats.m_nGameID = g_appID;
        stats.m_eResult = k_EResultOK;
        stats.m_steamIDUser = CSteamID(g_localSteamID);
        PostCallback(UserStatsReceived_t::k_iCallback, &stats, sizeof(stats), 1.0);

        // Broadcast NetPacket Ping with our persona name so LAN peers discover us immediately (legacy only)
        if (IsLegacyFallbackActive()) {
            BroadcastNetPacket(1, g_personaName.c_str(), g_personaName.size());
        }

        ReFixLog("=================================================================");
        ReFixLog("  Re:Goldberg for Unreal Engine Initialized Successfully");
        ReFixLog("  Persona Name: '%s' | SteamID64: %llu | AppID: %u", g_personaName.c_str(), g_localSteamID, g_appID);
        ReFixLog("  Transport Mode: %s", g_transportMode.load() == TransportMode::Canonical ? "Canonical (ILanCore)" : "Legacy UDP Fallback");
        ReFixLog("  UDP Listen Port: %u | Language: '%s'", g_listenPort, g_language.c_str());
        ReFixLog("=================================================================");

        ReFixMono_Init();

        return true;
    }

    void Shutdown() {
        g_shuttingDown.store(true, std::memory_order_release);
        g_steamUserStatsInstance.Flush();
        g_lanPumpStop.store(true);
        g_lanPumpStarted.store(false);
        for (int i = 0; i < 50 && g_detachedWorkers.load(std::memory_order_acquire) > 0; ++i) {
            Sleep(10);
        }
        if (g_transportMode.load() == TransportMode::Canonical) {
            refix::lan::ILanCore::Get().Shutdown();
        }

        std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
        if (!g_bInitialized) return;

        if (g_udpSocket != INVALID_SOCKET) {
            SteamP2PHook::UnregisterInternalSocket((uintptr_t)g_udpSocket);
            closesocket(g_udpSocket);
            g_udpSocket = INVALID_SOCKET;
        }
        g_legacySocketInitialized.store(false);
        g_transportMode.store(TransportMode::Uninitialized);

        g_clientCallbacks.clear();
        g_serverCallbacks.clear();
        g_callResultListeners.clear();
        g_callbackQueue.clear();
        g_manualCallbackQueue.clear();
        g_manualServerCallbackQueue.clear();
        g_bManualDispatchUsed = false;
        g_callResultMap.clear();
        g_lobbies.clear();
        g_pendingLobbyDataRequests.clear();
        g_peers.clear();

        {
            std::lock_guard<std::mutex> sLock(g_socketsMutex);
            for (auto& pair : g_connections) {
                while (!pair.second.incomingMessages.empty()) {
                    auto* msg = pair.second.incomingMessages.front();
                    if (msg) msg->Release();
                    pair.second.incomingMessages.pop();
                }
                for (auto& ooo : pair.second.outOfOrderInbound) {
                    if (ooo.second) ooo.second->Release();
                }
                pair.second.outOfOrderInbound.clear();
            }
            g_connections.clear();
            g_sessionToConnection.clear();
            g_listenSockets.clear();
            g_listenSocketAddrs.clear();
            g_listenSocketCallbacks.clear();
            g_connCallbacks.clear();
            g_pfnConnectionStatusChanged = nullptr;
            g_reassemblyBytesTracked = 0;
        }

        if (g_hSlotMutex != NULL) {
            CloseHandle(g_hSlotMutex);
            g_hSlotMutex = NULL;
        }
        if (g_hPersonaNameMutex != NULL) {
            CloseHandle(g_hPersonaNameMutex);
            g_hPersonaNameMutex = NULL;
        }
        if (g_hSteamIdMutex != NULL) {
            CloseHandle(g_hSteamIdMutex);
            g_hSteamIdMutex = NULL;
        }

        g_bInitialized = false;
        ReFixLog("[UnrealSteam] Shutdown complete.");
    }

    bool InitFlat(char* pOutErrMsg) {
        bool ok = Initialize();
        if (!ok && pOutErrMsg) {
            strncpy_s(pOutErrMsg, 1024, "ReFix UnrealSteamEmu::Initialize failed", _TRUNCATE);
        }
        return ok;
    }

    int InitInternal(const char* pszInternalCheckInterfaceVersions, char* pOutErrMsg) {
        ReFixLog("[UnrealSteam] InitInternal called with versions: '%s'", pszInternalCheckInterfaceVersions ? pszInternalCheckInterfaceVersions : "null");
        bool ok = Initialize();
        if (!ok) {
            if (pOutErrMsg) strncpy_s(pOutErrMsg, 1024, "ReFix UnrealSteamEmu::Initialize failed", _TRUNCATE);
            return 1; // k_ESteamAPIInitResult_Failed
        }
        return 0; // k_ESteamAPIInitResult_OK
    }

    bool GameServer_Init(uint32_t unIP, uint16_t usGamePort, uint16_t usQueryPort, int eServerMode, const char* pchVersionString) {
        ReFixLog("[UnrealSteam] GameServer_Init: IP=%u, GamePort=%u, QueryPort=%u, Mode=%d, Ver=%s",
                 unIP, usGamePort, usQueryPort, eServerMode, pchVersionString ? pchVersionString : "null");
        bool ok = Initialize();
        g_bGameServerInitialized = true;
        uint16_t effectivePort = SteamP2PHook::GetRemappedPort(usGamePort);
        if (!effectivePort) effectivePort = usGamePort;
        uint64_t gsSteamId = g_steamGameServerInstance.GetSteamID().ConvertToUint64();
        SteamP2PHook::RegisterPeerAlias(gsSteamId, g_localSteamID);
        SteamP2PHook::RegisterGameServerPort(g_localSteamID, effectivePort);
        SteamP2PHook::RegisterGameServerPort(gsSteamId, effectivePort);
        PublishLocalServer(effectivePort);
        return ok;
    }

    bool GameServer_InitSafe() {
        return Initialize();
    }

    uint64_t GameServer_GetSteamID() {
        return g_steamGameServerInstance.GetSteamID().ConvertToUint64();
    }

    uint32_t GetAuthSessionTicket(void* pTicket, int cbMaxTicket, uint32_t* pcbTicket, const void* pSteamNetworkingIdentity) {
        return g_steamUserInstance.GetAuthSessionTicket(pTicket, cbMaxTicket, pcbTicket, (const SteamNetworkingIdentity*)pSteamNetworkingIdentity);
    }

    uint32_t GetAuthTicketForWebApi(const char* pchIdentity) {
        return g_steamUserInstance.GetAuthTicketForWebApi(pchIdentity);
    }

    bool RemoteStorage_FileWrite(const char* pchFile, const void* pvData, int32_t cubData) {
        return g_steamRemoteStorageInstance.FileWrite(pchFile, pvData, cubData);
    }

    int32_t RemoteStorage_FileRead(const char* pchFile, void* pvData, int32_t cubDataToRead) {
        return g_steamRemoteStorageInstance.FileRead(pchFile, pvData, cubDataToRead);
    }

    bool RemoteStorage_FileExists(const char* pchFile) {
        return g_steamRemoteStorageInstance.FileExists(pchFile);
    }

    int32_t RemoteStorage_GetFileSize(const char* pchFile) {
        return g_steamRemoteStorageInstance.GetFileSize(pchFile);
    }

    bool RemoteStorage_FileDelete(const char* pchFile) {
        return g_steamRemoteStorageInstance.FileDelete(pchFile);
    }

    bool IsInitialized() {
        return g_bInitialized;
    }

    void SimulatePeerEndpoint(uint64_t steamID, const char* ipStr, uint16_t port) {
        std::lock_guard<std::recursive_mutex> lock(g_emuMutex);
        DiscoveredPeer& peer = g_peers[steamID];
        peer.steamID = steamID;
        inet_pton(AF_INET, ipStr, &peer.ip);
        peer.ip = ntohl(peer.ip);
        peer.port = port;
        peer.lastSeen = std::chrono::steady_clock::now();
    }

    void SendTestLanPacket(uint64_t remoteID, uint8_t msgType, const void* payload, size_t payloadLen, int dir) {
        SendLanPacket(CSteamID(remoteID), msgType, payload, payloadLen, (ReFix::PacketDirection)dir);
    }
}

#if defined(REFIX_BUILD_TESTS)
extern "C" __declspec(dllexport) uint64_t ReFix_Test_EnsureSteamLobbyID(const char* coreLobbyId, uint64_t fallbackId) {
    return UnrealSteamEmu::EnsureSteamLobbyID(coreLobbyId ? coreLobbyId : "", fallbackId);
}

extern "C" __declspec(dllexport) void ReFix_Test_ResetLobbyMappings() {
    refix::steam::SteamLobbyRegistry::Get().Clear();
}

extern "C" __declspec(dllexport) size_t ReFix_Test_GetLobbyMappingCount() {
    return refix::steam::SteamLobbyRegistry::Get().Size();
}

extern "C" __declspec(dllexport) bool ReFix_Test_HasLobby(uint64_t steamLobbyId) {
    std::lock_guard<std::recursive_mutex> lock(UnrealSteamEmu::g_emuMutex);
    return UnrealSteamEmu::g_lobbies.find(steamLobbyId) != UnrealSteamEmu::g_lobbies.end();
}

extern "C" __declspec(dllexport) uint64_t ReFix_Test_GetActiveLobbyID() {
    return UnrealSteamEmu::g_activeLobbyID.load();
}

extern "C" __declspec(dllexport) uint64_t ReFix_Test_GetBroadcastNetPacketCount() {
    return UnrealSteamEmu::g_broadcastNetPacketCount.load();
}

extern "C" __declspec(dllexport) void ReFix_Test_ResetBroadcastNetPacketCount() {
    UnrealSteamEmu::g_broadcastNetPacketCount.store(0);
}

extern "C" __declspec(dllexport) uint64_t ReFix_Test_GetLegacySendToCount() {
    return UnrealSteamEmu::g_legacySendToCount.load();
}

extern "C" __declspec(dllexport) uint64_t ReFix_Test_GetLegacyRecvFromCount() {
    return UnrealSteamEmu::g_legacyRecvFromCount.load();
}

extern "C" __declspec(dllexport) bool ReFix_Test_IsLegacySocketInitialized() {
    return UnrealSteamEmu::g_legacySocketInitialized.load();
}

extern "C" __declspec(dllexport) void ReFix_Test_ResetLegacyCounters() {
    UnrealSteamEmu::g_legacySendToCount.store(0);
    UnrealSteamEmu::g_legacyRecvFromCount.store(0);
    UnrealSteamEmu::g_broadcastNetPacketCount.store(0);
}

extern "C" __declspec(dllexport) int ReFix_Test_GetTransportMode() {
    return static_cast<int>(UnrealSteamEmu::g_transportMode.load());
}

extern "C" __declspec(dllexport) uint16_t ReFix_Test_GetEffectiveDiscoveryPort() {
    if (UnrealSteamEmu::g_transportMode.load() == UnrealSteamEmu::TransportMode::Canonical) {
        return refix::lan::ILanCore::Get().Transport().GetDiscoveryPort();
    } else if (UnrealSteamEmu::g_transportMode.load() == UnrealSteamEmu::TransportMode::LegacyFallback) {
        return UnrealSteamEmu::g_listenPort;
    }
    return 0;
}
#endif

void* ReFixLatestInterface(const char* className) {
    return UnrealSteamEmu::LatestByClassName(className);
}
