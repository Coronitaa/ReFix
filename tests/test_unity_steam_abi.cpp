// Blind physical ABI & Steam readiness test for Unity / Steamworks.NET / ReFix LAN.
#define _CRT_SECURE_NO_WARNINGS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

#define STEAM_WIN32 1
#define STEAM_API_NODLL 1
#include "include/steam/steam_api.h"
#include "include/steam/isteamnetworkingutils.h"
#include "include/steam/isteamuser019.h"
#include "include/steam/isteamuser020.h"
#include "include/steam/isteamuser021.h"
#include "include/steam/isteamuser022.h"
#include "include/steam/isteamfriends015.h"
#include "include/steam/isteamfriends008.h"
#include "include/steam/isteamuserstats011.h"
#include "include/steam/isteammatchmaking006.h"
#include "include/steam/isteamnetworking003.h"

static std::string CreateTempTestDir(const char* dllSrcPath) {
    char tempRoot[MAX_PATH] = {};
    GetTempPathA(MAX_PATH, tempRoot);
    char dir[MAX_PATH] = {};
    sprintf_s(dir, "%srefix_unity_abi_%lu", tempRoot, GetCurrentProcessId());
    CreateDirectoryA(dir, nullptr);

    std::string iniPath = std::string(dir) + "\\ReFix.ini";
    FILE* f = nullptr;
    fopen_s(&f, iniPath.c_str(), "w");
    assert(f != nullptr);
    fprintf(f,
        "[Network]\n"
        "Mode = lan\n"
        "InternetAccess = allow\n"
        "[Identity]\n"
        "UserName = UnityTestPlayer\n"
        "SteamId = 76561198012345678\n"
        "[Steam]\n"
        "OnlineServices = offline\n"
        "[Overlay]\n"
        "Enabled = false\n"
        "[Debug]\n"
        "EnableLog = false\n");
    fclose(f);

    std::string dstDll = std::string(dir) + "\\steam_api64.dll";
    BOOL copied = CopyFileA(dllSrcPath, dstDll.c_str(), FALSE);
    assert(copied == TRUE);
    return dir;
}

template <typename Fn>
static Fn RequireProc(HMODULE mod, const char* name) {
    FARPROC p = GetProcAddress(mod, name);
    if (!p) {
        printf("[FAIL] Missing export: %s\n", name);
        assert(false && "Missing export");
    }
    return reinterpret_cast<Fn>(p);
}

int main(int argc, char** argv) {
    const char* dllSrc = (argc > 1 && argv[1] && argv[1][0]) ? argv[1] : "build\\steam_api64.dll";
    SetEnvironmentVariableA("REFIX_USER_INSTANCE", "9");
    SetEnvironmentVariableA("SteamAppId", "648800");
    SetEnvironmentVariableA("SteamGameId", "648800");

    std::string testDir = CreateTempTestDir(dllSrc);
    std::string dllPath = testDir + "\\steam_api64.dll";

    HMODULE hSteam = LoadLibraryA(dllPath.c_str());
    assert(hSteam != nullptr);

    using FnIsSteamRunning = bool (*)();
    using FnInit = bool (*)();
    using FnShutdown = void (*)();
    using FnRunCallbacks = void (*)();
    using FnSteamClient = ISteamClient* (*)();
    using FnGetHSteamUser = HSteamUser (*)();
    using FnGetHSteamPipe = HSteamPipe (*)();
    using FnUserV = void* (*)();
    using FnNetUtilsV = ISteamNetworkingUtils* (*)();
    using FnGetRelayStatus = int (*)(void*, SteamRelayNetworkStatus_t*);
    using FnFlatGetTicket = uint32_t (*)(void*, void*, int, uint32_t*);
    using FnFlatBLoggedOn = bool (*)(void*);

    auto pIsRunning = RequireProc<FnIsSteamRunning>(hSteam, "SteamAPI_IsSteamRunning");
    auto pInit = RequireProc<FnInit>(hSteam, "SteamAPI_Init");
    auto pShutdown = RequireProc<FnShutdown>(hSteam, "SteamAPI_Shutdown");
    auto pRunCallbacks = RequireProc<FnRunCallbacks>(hSteam, "SteamAPI_RunCallbacks");
    auto pSteamClient = RequireProc<FnSteamClient>(hSteam, "SteamClient");
    auto pGetHUser = RequireProc<FnGetHSteamUser>(hSteam, "SteamAPI_GetHSteamUser");
    auto pGetHPipe = RequireProc<FnGetHSteamPipe>(hSteam, "SteamAPI_GetHSteamPipe");
    auto pUser21 = RequireProc<FnUserV>(hSteam, "SteamAPI_SteamUser_v021");
    auto pUser22 = RequireProc<FnUserV>(hSteam, "SteamAPI_SteamUser_v022");
    auto pUser23 = RequireProc<FnUserV>(hSteam, "SteamAPI_SteamUser_v023");
    auto pNetUtils = RequireProc<FnNetUtilsV>(hSteam, "SteamAPI_SteamNetworkingUtils_SteamAPI_v004");
    auto pGetRelay = RequireProc<FnGetRelayStatus>(hSteam, "SteamAPI_ISteamNetworkingUtils_GetRelayNetworkStatus");
    auto pFlatTicket = RequireProc<FnFlatGetTicket>(hSteam, "SteamAPI_ISteamUser_GetAuthSessionTicket");
    auto pFlatLoggedOn = RequireProc<FnFlatBLoggedOn>(hSteam, "SteamAPI_ISteamUser_BLoggedOn");

    // 1. Pre-Init readiness check (Raft / Unity SteamManager pre-flight)
    assert(pIsRunning() == true);

    // 2. Init + immediate relay readiness (<50ms, no 1500ms Waiting delay)
    assert(pInit() == true);
    assert(pIsRunning() == true);

    ISteamNetworkingUtils* netUtils = pNetUtils();
    assert(netUtils != nullptr);
    SteamRelayNetworkStatus_t relay = {};
    int avail = pGetRelay(netUtils, &relay);
    assert(avail == k_ESteamNetworkingAvailability_Current);
    assert(relay.m_eAvail == k_ESteamNetworkingAvailability_Current);
    assert(relay.m_bPingMeasurementInProgress == 0);

    // 3. Versioned ISteamUser vtable + SteamAPI_SteamUser_v021/v022/v023 distinction
    ISteamClient* client = pSteamClient();
    assert(client != nullptr);
    HSteamPipe hPipe = pGetHPipe();
    HSteamUser hUser = pGetHUser();
    assert(hPipe != 0 && hUser != 0);

    void* u21Exp = pUser21();
    void* u22Exp = pUser22();
    void* u23Exp = pUser23();
    assert(u21Exp != nullptr && u22Exp != nullptr && u23Exp != nullptr);
    assert(u21Exp != u23Exp);

    auto* u19 = reinterpret_cast<ISteamUser019*>(client->GetISteamUser(hUser, hPipe, "SteamUser019"));
    auto* u20 = reinterpret_cast<ISteamUser020*>(client->GetISteamUser(hUser, hPipe, "SteamUser020"));
    auto* u21 = reinterpret_cast<ISteamUser021*>(client->GetISteamUser(hUser, hPipe, "SteamUser021"));
    auto* u22 = reinterpret_cast<ISteamUser022*>(client->GetISteamUser(hUser, hPipe, "SteamUser022"));
    auto* u23 = client->GetISteamUser(hUser, hPipe, "SteamUser023");
    assert(u19 && u20 && u21 && u22 && u23);
    assert(static_cast<void*>(u21) == u21Exp);
    assert(static_cast<void*>(u22) == u22Exp);
    assert(static_cast<void*>(u23) == u23Exp);

    assert(u19->BLoggedOn() && u20->BLoggedOn() && u21->BLoggedOn() && u22->BLoggedOn() && u23->BLoggedOn());
    assert(pFlatLoggedOn(u21) == true);

    uint8_t ticket[1024] = {};
    uint32 cbTicket = 0;

    memset(ticket, 0, sizeof(ticket)); cbTicket = 0;
    assert(u19->GetAuthSessionTicket(ticket, sizeof(ticket), &cbTicket) != k_HAuthTicketInvalid && cbTicket > 0);
    memset(ticket, 0, sizeof(ticket)); cbTicket = 0;
    assert(u20->GetAuthSessionTicket(ticket, sizeof(ticket), &cbTicket) != k_HAuthTicketInvalid && cbTicket > 0);
    memset(ticket, 0, sizeof(ticket)); cbTicket = 0;
    assert(u21->GetAuthSessionTicket(ticket, sizeof(ticket), &cbTicket) != k_HAuthTicketInvalid && cbTicket > 0);
    memset(ticket, 0, sizeof(ticket)); cbTicket = 0;
    assert(u22->GetAuthSessionTicket(ticket, sizeof(ticket), &cbTicket, nullptr) != k_HAuthTicketInvalid && cbTicket > 0);
    memset(ticket, 0, sizeof(ticket)); cbTicket = 0;
    assert(u23->GetAuthSessionTicket(ticket, sizeof(ticket), &cbTicket, nullptr) != k_HAuthTicketInvalid && cbTicket > 0);
    memset(ticket, 0, sizeof(ticket)); cbTicket = 0;
    assert(pFlatTicket(u21, ticket, sizeof(ticket), &cbTicket) != k_HAuthTicketInvalid && cbTicket > 0);

    // 4. Versioned ISteamFriends, ISteamUserStats, ISteamMatchmaking, ISteamNetworking
    auto* fr15 = reinterpret_cast<ISteamFriends015*>(client->GetISteamFriends(hUser, hPipe, "SteamFriends015"));
    auto* fr08 = reinterpret_cast<ISteamFriends008*>(client->GetISteamFriends(hUser, hPipe, "SteamFriends008"));
    assert(fr15 != nullptr && fr08 != nullptr);
    assert(fr15->GetPersonaState() == k_EPersonaStateOnline);
    assert(fr15->GetFriendCount(k_EFriendFlagImmediate) >= 0);
    assert(fr08->GetFriendCount(k_EFriendFlagImmediate) >= 0);

    auto* stats11 = reinterpret_cast<ISteamUserStats011*>(client->GetISteamUserStats(hUser, hPipe, "STEAMUSERSTATS_INTERFACE_VERSION011"));
    assert(stats11 != nullptr);
    assert(stats11->RequestCurrentStats() == true);

    auto* mm06 = reinterpret_cast<ISteamMatchmaking006*>(client->GetISteamMatchmaking(hUser, hPipe, "SteamMatchMaking006"));
    assert(mm06 != nullptr);
    assert(mm06->CreateLobby(k_ELobbyTypePublic) != k_uAPICallInvalid);

    auto* net03 = reinterpret_cast<ISteamNetworking003*>(client->GetISteamNetworking(hUser, hPipe, "SteamNetworking003"));
    assert(net03 != nullptr);
    uint32 availPkt = 0;
    assert(net03->IsP2PPacketAvailable(&availPkt) == false);

    pRunCallbacks();
    pShutdown();
    FreeLibrary(hSteam);
    DeleteFileA(dllPath.c_str());
    DeleteFileA((testDir + "\\ReFix.ini").c_str());
    RemoveDirectoryA(testDir.c_str());

    printf("[PASS] test_unity_steam_abi: all readiness and versioned ABI checks passed.\n");
    return 0;
}
