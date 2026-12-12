// Targeted blind physical verification for Issue #50 live fixes:
//   1. GodotSteam / Dirt Town: ManualDispatch + ReceiveMessagesOnConnection returning 0 while Connecting
//   2. Dumpster Gang: ShellExecuteW("steam://joinlobby/...") interception -> GameLobbyJoinRequested_t (333)
//   3. Dumpster Gang / Big Walk: EOSSDK exported Presence + ByInviteId/ByUiEventId APIs
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <winsock2.h>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#define STEAM_WIN32 1
#define STEAM_API_NODLL 1
#include "include/steam/steam_api.h"
#include "include/steam/isteamfriends.h"
#include "include/steam/isteamnetworkingsockets.h"
#include "include/steam/isteamnetworkingutils.h"

#include "eossdk/sdk/eos_sdk.h"
#include "eossdk/sdk/eos_presence.h"
#include "eossdk/sdk/eos_lobby.h"
#include "eossdk/sdk/eos_sessions.h"

namespace {

constexpr uint64_t kHostSteamId   = 76561198226419036ULL;
constexpr uint64_t kClientSteamId = 76561198362393833ULL;

template <typename Fn>
Fn Req(HMODULE mod, const char* name) {
    FARPROC p = GetProcAddress(mod, name);
    if (!p) {
        std::printf("[FAIL] Missing export: %s\n", name);
        assert(false && "Missing export");
    }
    return reinterpret_cast<Fn>(p);
}

std::string MakeInstanceDir(const char* steamDllSrc, const char* eosDllSrc, const char* tag, const char* name, uint64_t steamId) {
    char tempRoot[MAX_PATH] = {};
    GetTempPathA(MAX_PATH, tempRoot);
    char dir[MAX_PATH] = {};
    sprintf_s(dir, "%srefix_i50_%s_%lu", tempRoot, tag, GetCurrentProcessId());
    CreateDirectoryA(dir, nullptr);

    std::string iniPath = std::string(dir) + "\\ReFix.ini";
    FILE* f = nullptr;
    fopen_s(&f, iniPath.c_str(), "w");
    assert(f != nullptr);
    fprintf(f,
        "[Game]\n"
        "EngineType = Godot\n"
        "[Network]\n"
        "Mode = lan\n"
        "CustomBroadcasts = 127.0.0.1\n"
        "InternetAccess = allow\n"
        "[Online]\n"
        "Mode = goldberg\n"
        "[User]\n"
        "IdentityMode = fixed\n"
        "UserName = %s\n"
        "SteamId = %llu\n"
        "[Overlay]\n"
        "Enabled = false\n"
        "[Debug]\n"
        "EnableLog = false\n",
        name, (unsigned long long)steamId);
    fclose(f);

    assert(CopyFileA(steamDllSrc, (std::string(dir) + "\\steam_api64.dll").c_str(), FALSE) == TRUE);
    if (eosDllSrc) {
        assert(CopyFileA(eosDllSrc, (std::string(dir) + "\\EOSSDK-Win64-Shipping.dll").c_str(), FALSE) == TRUE);
    }
    return dir;
}

void CleanupDir(const std::string& dir) {
    DeleteFileA((dir + "\\steam_api64.dll").c_str());
    DeleteFileA((dir + "\\EOSSDK-Win64-Shipping.dll").c_str());
    DeleteFileA((dir + "\\ReFix.ini").c_str());
    DeleteFileA((dir + "\\ReFix.log").c_str());
    DeleteFileA((dir + "\\steam_appid.txt").c_str());
    DeleteFileA((dir + "\\host_app.exe").c_str());
    DeleteFileA((dir + "\\client_app.exe").c_str());
    RemoveDirectoryA(dir.c_str());
}

struct ManualCallbackMsg {
    HSteamUser m_hSteamUser;
    int m_iCallback;
    uint8_t* m_pubParam;
    int m_cubParam;
};

static std::vector<SteamNetConnectionStatusChangedCallback_t> g_statusEvents;
static void S_CALLTYPE OnStatusChanged(SteamNetConnectionStatusChangedCallback_t* info) {
    if (info) g_statusEvents.push_back(*info);
}

int RunGodotHost(const char* steamDllPath, const char* readyEvName, const char* doneEvName) {
    SetEnvironmentVariableA("REFIX_USER_INSTANCE", "1");
    SetEnvironmentVariableA("SteamAppId", "480");
    SetEnvironmentVariableA("SteamGameId", "480");

    HMODULE mod = LoadLibraryA(steamDllPath);
    assert(mod != nullptr);

    auto pInit = Req<bool(*)()>(mod, "SteamAPI_Init");
    auto pShutdown = Req<void(*)()>(mod, "SteamAPI_Shutdown");
    auto pGetPipe = Req<HSteamPipe(*)()>(mod, "SteamAPI_GetHSteamPipe");
    auto pMdInit = Req<void(*)()>(mod, "SteamAPI_ManualDispatch_Init");
    auto pMdRunFrame = Req<void(*)(HSteamPipe)>(mod, "SteamAPI_ManualDispatch_RunFrame");
    auto pMdNext = Req<bool(*)(HSteamPipe, void*)>(mod, "SteamAPI_ManualDispatch_GetNextCallback");
    auto pMdFree = Req<void(*)(HSteamPipe)>(mod, "SteamAPI_ManualDispatch_FreeLastCallback");
    auto pSocketsAccessor = Req<ISteamNetworkingSockets*(*)()>(mod, "SteamAPI_SteamNetworkingSockets_SteamAPI_v012");
    auto pUtilsAccessor = Req<ISteamNetworkingUtils*(*)()>(mod, "SteamAPI_SteamNetworkingUtils_SteamAPI_v004");
    auto pSetGlobalCb = Req<bool(*)(void*, FnSteamNetConnectionStatusChanged)>(
        mod, "SteamAPI_ISteamNetworkingUtils_SetGlobalCallback_SteamNetConnectionStatusChanged");
    auto pCreateListen = Req<HSteamListenSocket(*)(void*, int, int, const SteamNetworkingConfigValue_t*)>(
        mod, "SteamAPI_ISteamNetworkingSockets_CreateListenSocketP2P");
    auto pAccept = Req<EResult(*)(void*, HSteamNetConnection)>(mod, "SteamAPI_ISteamNetworkingSockets_AcceptConnection");
    auto pRecv = Req<int(*)(void*, HSteamNetConnection, SteamNetworkingMessage_t**, int)>(
        mod, "SteamAPI_ISteamNetworkingSockets_ReceiveMessagesOnConnection");
    auto pSend = Req<EResult(*)(void*, HSteamNetConnection, const void*, uint32_t, int, int64_t*)>(
        mod, "SteamAPI_ISteamNetworkingSockets_SendMessageToConnection");
    auto pClose = Req<bool(*)(void*, HSteamNetConnection, int, const char*, bool)>(
        mod, "SteamAPI_ISteamNetworkingSockets_CloseConnection");

    assert(pInit() == true);
    pMdInit();
    HSteamPipe pipe = pGetPipe();
    ISteamNetworkingSockets* socks = pSocketsAccessor();
    ISteamNetworkingUtils* utils = pUtilsAccessor();
    assert(socks && utils);
    assert(pSetGlobalCb(utils, &OnStatusChanged) == true);

    HSteamListenSocket listen = pCreateListen(socks, 0, 0, nullptr);
    assert(listen != k_HSteamListenSocket_Invalid);

    HANDLE hReady = OpenEventA(EVENT_MODIFY_STATE, FALSE, readyEvName);
    HANDLE hDone = OpenEventA(SYNCHRONIZE, FALSE, doneEvName);
    assert(hReady && hDone);
    SetEvent(hReady);

    HSteamNetConnection acceptedConn = k_HSteamNetConnection_Invalid;
    bool gotClientPayload = false;
    bool sentAck = false;
    const DWORD deadline = GetTickCount() + 12000;
    while (GetTickCount() < deadline) {
        pMdRunFrame(pipe);
        ManualCallbackMsg msg{};
        while (pMdNext(pipe, &msg)) {
            pMdFree(pipe);
        }
        for (const auto& ev : g_statusEvents) {
            if (ev.m_info.m_hListenSocket == listen &&
                ev.m_info.m_eState == k_ESteamNetworkingConnectionState_Connecting &&
                acceptedConn == k_HSteamNetConnection_Invalid) {
                acceptedConn = ev.m_hConn;
                assert(pAccept(socks, acceptedConn) == k_EResultOK);
            }
        }
        if (acceptedConn != k_HSteamNetConnection_Invalid) {
            SteamNetworkingMessage_t* outMsgs[8] = {};
            int n = pRecv(socks, acceptedConn, outMsgs, 8);
            assert(n >= 0);
            for (int i = 0; i < n; i++) {
                std::string payload((const char*)outMsgs[i]->m_pData, outMsgs[i]->m_cbSize);
                outMsgs[i]->Release();
                if (payload == "dirt_town_ping") {
                    gotClientPayload = true;
                    const char ack[] = "dirt_town_pong";
                    int64_t msgNum = 0;
                    assert(pSend(socks, acceptedConn, ack, (uint32_t)sizeof(ack) - 1, k_nSteamNetworkingSend_Reliable, &msgNum) == k_EResultOK);
                    sentAck = true;
                }
            }
        }
        if (gotClientPayload && sentAck && WaitForSingleObject(hDone, 0) == WAIT_OBJECT_0) {
            break;
        }
        Sleep(10);
    }

    if (acceptedConn == k_HSteamNetConnection_Invalid || !gotClientPayload || !sentAck) {
        std::printf("[HOST DEBUG] acceptedConn=%u gotPayload=%d sentAck=%d statusEvents=%zu\n",
                    (unsigned)acceptedConn, (int)gotClientPayload, (int)sentAck, g_statusEvents.size());
        return 2;
    }
    assert(acceptedConn != k_HSteamNetConnection_Invalid);
    assert(gotClientPayload && sentAck);
    pClose(socks, acceptedConn, 0, "done", false);
    CloseHandle(hReady);
    CloseHandle(hDone);
    pShutdown();
    return 0;
}

template <typename T>
class TestCallback : public CCallbackBase {
public:
    std::vector<T> events;
    void (*regFn)(CCallbackBase*, int) = nullptr;
    void (*unregFn)(CCallbackBase*) = nullptr;
    TestCallback(void (*r)(CCallbackBase*, int), void (*u)(CCallbackBase*)) : regFn(r), unregFn(u) {
        regFn(this, T::k_iCallback);
    }
    ~TestCallback() { unregFn(this); }
    void Run(void* pvParam) override { if (pvParam) events.push_back(*reinterpret_cast<const T*>(pvParam)); }
    void Run(void* pvParam, bool, SteamAPICall_t) override { Run(pvParam); }
    int GetCallbackSizeBytes() override { return sizeof(T); }
};

void TestClientAndEos(const char* steamDllSrc, const char* eosDllSrc, const char* selfExe) {
    char evReadyName[64], evDoneName[64];
    sprintf_s(evReadyName, "Local\\RefixI50Ready_%lu", GetCurrentProcessId());
    sprintf_s(evDoneName, "Local\\RefixI50Done_%lu", GetCurrentProcessId());
    HANDLE hReady = CreateEventA(nullptr, TRUE, FALSE, evReadyName);
    HANDLE hDone = CreateEventA(nullptr, TRUE, FALSE, evDoneName);
    assert(hReady && hDone);

    std::string hostDir = MakeInstanceDir(steamDllSrc, nullptr, "host", "Yoryi", kHostSteamId);
    std::string clientDir = MakeInstanceDir(steamDllSrc, eosDllSrc, "client", "Coronita", kClientSteamId);
    std::string hostExe = hostDir + "\\host_app.exe";
    assert(CopyFileA(selfExe, hostExe.c_str(), FALSE) == TRUE);

    char cmd[1024];
    sprintf_s(cmd, "\"%s\" --host \"%s\" %s %s",
              hostExe.c_str(), (hostDir + "\\steam_api64.dll").c_str(), evReadyName, evDoneName);
    STARTUPINFOA si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    assert(CreateProcessA(nullptr, cmd, nullptr, nullptr, FALSE, 0, nullptr, hostDir.c_str(), &si, &pi) == TRUE);

    assert(WaitForSingleObject(hReady, 10000) == WAIT_OBJECT_0);

    SetEnvironmentVariableA("REFIX_USER_INSTANCE", "2");
    SetEnvironmentVariableA("SteamAppId", "480");
    SetEnvironmentVariableA("SteamGameId", "480");

    HMODULE steamMod = LoadLibraryA((clientDir + "\\steam_api64.dll").c_str());
    assert(steamMod != nullptr);

    auto pInit = Req<bool(*)()>(steamMod, "SteamAPI_Init");
    auto pShutdown = Req<void(*)()>(steamMod, "SteamAPI_Shutdown");
    auto pRunCallbacks = Req<void(*)()>(steamMod, "SteamAPI_RunCallbacks");
    auto pReg = Req<void(*)(CCallbackBase*, int)>(steamMod, "SteamAPI_RegisterCallback");
    auto pUnreg = Req<void(*)(CCallbackBase*)>(steamMod, "SteamAPI_UnregisterCallback");
    auto pGetPipe = Req<HSteamPipe(*)()>(steamMod, "SteamAPI_GetHSteamPipe");
    auto pMdInit = Req<void(*)()>(steamMod, "SteamAPI_ManualDispatch_Init");
    auto pMdRunFrame = Req<void(*)(HSteamPipe)>(steamMod, "SteamAPI_ManualDispatch_RunFrame");
    auto pMdNext = Req<bool(*)(HSteamPipe, void*)>(steamMod, "SteamAPI_ManualDispatch_GetNextCallback");
    auto pMdFree = Req<void(*)(HSteamPipe)>(steamMod, "SteamAPI_ManualDispatch_FreeLastCallback");
    auto pSocketsAccessor = Req<ISteamNetworkingSockets*(*)()>(steamMod, "SteamAPI_SteamNetworkingSockets_SteamAPI_v012");
    auto pUtilsAccessor = Req<ISteamNetworkingUtils*(*)()>(steamMod, "SteamAPI_SteamNetworkingUtils_SteamAPI_v004");
    auto pSetGlobalCb = Req<bool(*)(void*, FnSteamNetConnectionStatusChanged)>(
        steamMod, "SteamAPI_ISteamNetworkingUtils_SetGlobalCallback_SteamNetConnectionStatusChanged");
    auto pConnectP2P = Req<HSteamNetConnection(*)(void*, const SteamNetworkingIdentity*, int, int, const SteamNetworkingConfigValue_t*)>(
        steamMod, "SteamAPI_ISteamNetworkingSockets_ConnectP2P");
    auto pCfgLanes = Req<EResult(*)(void*, HSteamNetConnection, int, const int*, const uint16_t*)>(
        steamMod, "SteamAPI_ISteamNetworkingSockets_ConfigureConnectionLanes");
    auto pRecv = Req<int(*)(void*, HSteamNetConnection, SteamNetworkingMessage_t**, int)>(
        steamMod, "SteamAPI_ISteamNetworkingSockets_ReceiveMessagesOnConnection");
    auto pRtStatus = Req<EResult(*)(void*, HSteamNetConnection, SteamNetConnectionRealTimeStatus_t*, int, SteamNetConnectionRealTimeLaneStatus_t*)>(
        steamMod, "SteamAPI_ISteamNetworkingSockets_GetConnectionRealTimeStatus");
    auto pSend = Req<EResult(*)(void*, HSteamNetConnection, const void*, uint32_t, int, int64_t*)>(
        steamMod, "SteamAPI_ISteamNetworkingSockets_SendMessageToConnection");
    auto pClose = Req<bool(*)(void*, HSteamNetConnection, int, const char*, bool)>(
        steamMod, "SteamAPI_ISteamNetworkingSockets_CloseConnection");

    assert(pInit() == true);
    pMdInit();
    HSteamPipe pipe = pGetPipe();
    ISteamNetworkingSockets* socks = pSocketsAccessor();
    ISteamNetworkingUtils* utils = pUtilsAccessor();
    assert(socks && utils);
    assert(pSetGlobalCb(utils, &OnStatusChanged) == true);

    // 1. Verify Dirt Town / GodotSteam path:
    //    ReceiveMessagesOnConnection must return 0 (never -1) while Connecting!
    SteamNetworkingIdentity hostIdent{};
    hostIdent.SetSteamID64(kHostSteamId);
    HSteamNetConnection conn = pConnectP2P(socks, &hostIdent, 0, 0, nullptr);
    assert(conn != k_HSteamNetConnection_Invalid);
    const int prios[3] = { 1, 1, 1 };
    const uint16_t weights[3] = { 1, 1, 1 };
    assert(pCfgLanes(socks, conn, 3, prios, weights) == k_EResultOK);

    SteamNetConnectionRealTimeStatus_t rt{};
    SteamNetConnectionRealTimeLaneStatus_t lanes[3]{};
    assert(pRtStatus(socks, conn, &rt, 3, lanes) == k_EResultOK);
    assert(rt.m_eState == k_ESteamNetworkingConnectionState_Connecting);

    SteamNetworkingMessage_t* msgPtrs[32] = {};
    int preConnectRecv = pRecv(socks, conn, msgPtrs, 32);
    assert(preConnectRecv == 0);

    bool connected = false;
    bool sentPing = false;
    bool gotPong = false;
    const DWORD deadline = GetTickCount() + 12000;
    while (GetTickCount() < deadline) {
        pMdRunFrame(pipe);
        ManualCallbackMsg msg{};
        while (pMdNext(pipe, &msg)) {
            pMdFree(pipe);
        }
        assert(pRtStatus(socks, conn, &rt, 3, lanes) == k_EResultOK);
        if (rt.m_eState == k_ESteamNetworkingConnectionState_Connected) {
            connected = true;
            if (!sentPing) {
                const char ping[] = "dirt_town_ping";
                int64_t msgNum = 0;
                assert(pSend(socks, conn, ping, (uint32_t)sizeof(ping) - 1, k_nSteamNetworkingSend_Reliable, &msgNum) == k_EResultOK);
                sentPing = true;
            }
        }
        int n = pRecv(socks, conn, msgPtrs, 32);
        assert(n >= 0);
        for (int i = 0; i < n; i++) {
            std::string body((const char*)msgPtrs[i]->m_pData, msgPtrs[i]->m_cbSize);
            msgPtrs[i]->Release();
            if (body == "dirt_town_pong") gotPong = true;
        }
        if (connected && gotPong) break;
        Sleep(10);
    }
    if (!connected || !gotPong) {
        std::printf("[CLIENT DEBUG] connected=%d gotPong=%d rtState=%d statusEvents=%zu hostDir=%s clientDir=%s\n",
                    (int)connected, (int)gotPong, (int)rt.m_eState, g_statusEvents.size(), hostDir.c_str(), clientDir.c_str());
        SetEvent(hDone);
        WaitForSingleObject(pi.hProcess, 3000);
        auto dumpLog = [](const char* label, const std::string& p) {
            std::printf("=== %s (%s) ===\n", label, p.c_str());
            FILE* lf = nullptr;
            fopen_s(&lf, p.c_str(), "r");
            if (!lf) { std::printf("(missing)\n"); return; }
            char buf[512];
            while (fgets(buf, sizeof(buf), lf)) std::printf("%s", buf);
            fclose(lf);
        };
        dumpLog("HOST LOG", hostDir + "\\ReFix.log");
        dumpLog("CLIENT LOG", clientDir + "\\ReFix.log");
    }
    assert(connected && gotPong);
    SetEvent(hDone);
    pClose(socks, conn, 0, "done", false);
    assert(WaitForSingleObject(pi.hProcess, 8000) == WAIT_OBJECT_0);
    DWORD hostExit = 1;
    GetExitCodeProcess(pi.hProcess, &hostExit);
    assert(hostExit == 0);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);

    // 2. Verify Dumpster Gang ShellExecuteW("steam://joinlobby/...") interception
    {
        TestCallback<GameLobbyJoinRequested_t> joinCb(pReg, pUnreg);
        HINSTANCE shRet = ShellExecuteW(nullptr, L"open",
            L"steam://joinlobby/2870790/109775244556677889/76561198226419036",
            nullptr, nullptr, SW_SHOWNORMAL);
        assert((intptr_t)shRet > 32);
        pRunCallbacks();
        assert(!joinCb.events.empty());
        assert(joinCb.events[0].m_steamIDLobby.ConvertToUint64() == 109775244556677889ULL);
        assert(joinCb.events[0].m_steamIDFriend.ConvertToUint64() == 76561198226419036ULL);
    }

    // 3. Verify EOSSDK exported Presence & ByInviteId/ByUiEventId bindings
    {
        HMODULE eosMod = LoadLibraryA((clientDir + "\\EOSSDK-Win64-Shipping.dll").c_str());
        assert(eosMod != nullptr);
        auto fnInit = Req<EOS_EResult(EOS_CALL*)(const EOS_InitializeOptions*)>(eosMod, "EOS_Initialize");
        auto fnPlatformCreate = Req<EOS_HPlatform(EOS_CALL*)(const EOS_Platform_Options*)>(eosMod, "EOS_Platform_Create");
        auto fnTick = Req<void(EOS_CALL*)(EOS_HPlatform)>(eosMod, "EOS_Platform_Tick");
        auto fnGetPresence = Req<EOS_HPresence(EOS_CALL*)(EOS_HPlatform)>(eosMod, "EOS_Platform_GetPresenceInterface");
        auto fnGetLobby = Req<EOS_HLobby(EOS_CALL*)(EOS_HPlatform)>(eosMod, "EOS_Platform_GetLobbyInterface");
        auto fnGetSessions = Req<EOS_HSessions(EOS_CALL*)(EOS_HPlatform)>(eosMod, "EOS_Platform_GetSessionsInterface");
        auto fnGetConnect = Req<EOS_HConnect(EOS_CALL*)(EOS_HPlatform)>(eosMod, "EOS_Platform_GetConnectInterface");
        auto fnLogin = Req<void(EOS_CALL*)(EOS_HConnect, const EOS_Connect_LoginOptions*, void*, const EOS_Connect_OnLoginCallback)>(eosMod, "EOS_Connect_Login");
        auto fnGetAuth = Req<EOS_HAuth(EOS_CALL*)(EOS_HPlatform)>(eosMod, "EOS_Platform_GetAuthInterface");
        auto fnAuthLogin = Req<void(EOS_CALL*)(EOS_HAuth, const EOS_Auth_LoginOptions*, void*, const EOS_Auth_OnLoginCallback)>(eosMod, "EOS_Auth_Login");
        auto fnCreateMod = Req<EOS_EResult(EOS_CALL*)(EOS_HPresence, const EOS_Presence_CreatePresenceModificationOptions*, EOS_HPresenceModification*)>(eosMod, "EOS_Presence_CreatePresenceModification");
        auto fnSetStatus = Req<EOS_EResult(EOS_CALL*)(EOS_HPresenceModification, const EOS_PresenceModification_SetStatusOptions*)>(eosMod, "EOS_PresenceModification_SetStatus");
        auto fnSetRich = Req<EOS_EResult(EOS_CALL*)(EOS_HPresenceModification, const EOS_PresenceModification_SetRawRichTextOptions*)>(eosMod, "EOS_PresenceModification_SetRawRichText");
        auto fnSetJoin = Req<EOS_EResult(EOS_CALL*)(EOS_HPresenceModification, const EOS_PresenceModification_SetJoinInfoOptions*)>(eosMod, "EOS_PresenceModification_SetJoinInfo");
        auto fnSetPres = Req<void(EOS_CALL*)(EOS_HPresence, const EOS_Presence_SetPresenceOptions*, void*, const EOS_Presence_SetPresenceCompleteCallback)>(eosMod, "EOS_Presence_SetPresence");
        auto fnModRel = Req<void(EOS_CALL*)(EOS_HPresenceModification)>(eosMod, "EOS_PresenceModification_Release");
        auto fnQueryPres = Req<void(EOS_CALL*)(EOS_HPresence, const EOS_Presence_QueryPresenceOptions*, void*, const EOS_Presence_OnQueryPresenceCompleteCallback)>(eosMod, "EOS_Presence_QueryPresence");
        auto fnHasPres = Req<EOS_Bool(EOS_CALL*)(EOS_HPresence, const EOS_Presence_HasPresenceOptions*)>(eosMod, "EOS_Presence_HasPresence");
        auto fnCopyPres = Req<EOS_EResult(EOS_CALL*)(EOS_HPresence, const EOS_Presence_CopyPresenceOptions*, EOS_Presence_Info**)>(eosMod, "EOS_Presence_CopyPresence");
        auto fnGetJoinInfo = Req<EOS_EResult(EOS_CALL*)(EOS_HPresence, const EOS_Presence_GetJoinInfoOptions*, char*, int32_t*)>(eosMod, "EOS_Presence_GetJoinInfo");
        auto fnPresRel = Req<void(EOS_CALL*)(EOS_Presence_Info*)>(eosMod, "EOS_Presence_Info_Release");
        auto fnByInvite = Req<EOS_EResult(EOS_CALL*)(EOS_HLobby, const EOS_Lobby_CopyLobbyDetailsHandleByInviteIdOptions*, EOS_HLobbyDetails*)>(eosMod, "EOS_Lobby_CopyLobbyDetailsHandleByInviteId");
        auto fnByUi = Req<EOS_EResult(EOS_CALL*)(EOS_HLobby, const EOS_Lobby_CopyLobbyDetailsHandleByUiEventIdOptions*, EOS_HLobbyDetails*)>(eosMod, "EOS_Lobby_CopyLobbyDetailsHandleByUiEventId");
        auto fnSessByUi = Req<EOS_EResult(EOS_CALL*)(EOS_HSessions, const EOS_Sessions_CopySessionHandleByUiEventIdOptions*, EOS_HSessionDetails*)>(eosMod, "EOS_Sessions_CopySessionHandleByUiEventId");

        EOS_InitializeOptions io{};
        io.ApiVersion = EOS_INITIALIZE_API_LATEST;
        io.ProductName = "Issue50Test";
        io.ProductVersion = "1.0";
        assert(fnInit(&io) == EOS_EResult::EOS_Success);

        EOS_Platform_Options po{};
        po.ApiVersion = EOS_PLATFORM_OPTIONS_API_LATEST;
        po.ProductId = "prod_issue50";
        po.SandboxId = "sb_issue50";
        po.DeploymentId = "dep_issue50";
        po.ClientCredentials.ClientId = "cli";
        po.ClientCredentials.ClientSecret = "sec";
        EOS_HPlatform plat = fnPlatformCreate(&po);
        assert(plat != nullptr);

        EOS_HPresence hPres = fnGetPresence(plat);
        EOS_HLobby hLobby = fnGetLobby(plat);
        EOS_HSessions hSess = fnGetSessions(plat);
        EOS_HConnect hConn = fnGetConnect(plat);
        EOS_HAuth hAuth = fnGetAuth(plat);
        assert(hPres && hLobby && hSess && hConn && hAuth);

        static EOS_ProductUserId localPuid = nullptr;
        static EOS_EpicAccountId localEaid = nullptr;
        EOS_Connect_Credentials creds{};
        creds.ApiVersion = EOS_CONNECT_CREDENTIALS_API_LATEST;
        creds.Type = EOS_EExternalCredentialType::EOS_ECT_DEVICEID_ACCESS_TOKEN;
        creds.Token = "devtok";
        EOS_Connect_UserLoginInfo uli{ EOS_CONNECT_USERLOGININFO_API_LATEST, "Coronita", 0 };
        EOS_Connect_LoginOptions clo{ EOS_CONNECT_LOGIN_API_LATEST, &creds, &uli };
        fnLogin(hConn, &clo, nullptr, [](const EOS_Connect_LoginCallbackInfo* d) {
            if (d && d->ResultCode == EOS_EResult::EOS_Success) localPuid = d->LocalUserId;
        });

        EOS_Auth_Credentials ac{};
        ac.ApiVersion = EOS_AUTH_CREDENTIALS_API_LATEST;
        ac.Type = EOS_ELoginCredentialType::EOS_LCT_Developer;
        EOS_Auth_LoginOptions alo{};
        alo.ApiVersion = EOS_AUTH_LOGIN_API_LATEST;
        alo.Credentials = &ac;
        alo.ScopeFlags = EOS_EAuthScopeFlags::EOS_AS_BasicProfile;
        alo.LoginFlags = 0;
        fnAuthLogin(hAuth, &alo, nullptr, [](const EOS_Auth_LoginCallbackInfo* d) {
            if (d && d->ResultCode == EOS_EResult::EOS_Success) localEaid = d->LocalUserId;
        });

        for (int i = 0; i < 20 && (!localPuid || !localEaid); i++) {
            fnTick(plat);
            Sleep(5);
        }
        assert(localPuid && localEaid);

        EOS_HPresenceModification hMod = nullptr;
        EOS_Presence_CreatePresenceModificationOptions cmo{ EOS_PRESENCE_CREATEPRESENCEMODIFICATION_API_LATEST, localEaid };
        assert(fnCreateMod(hPres, &cmo, &hMod) == EOS_EResult::EOS_Success && hMod != nullptr);
        EOS_PresenceModification_SetStatusOptions sso{ EOS_PRESENCEMODIFICATION_SETSTATUS_API_LATEST, EOS_Presence_EStatus::EOS_PS_Online };
        EOS_PresenceModification_SetRawRichTextOptions sro{ EOS_PRESENCEMODIFICATION_SETRAWRICHTEXT_API_LATEST, "LobbyReady" };
        EOS_PresenceModification_SetJoinInfoOptions sjo{ EOS_PRESENCEMODIFICATION_SETJOININFO_API_LATEST, "rfxjoin123" };
        assert(fnSetStatus(hMod, &sso) == EOS_EResult::EOS_Success);
        assert(fnSetRich(hMod, &sro) == EOS_EResult::EOS_Success);
        assert(fnSetJoin(hMod, &sjo) == EOS_EResult::EOS_Success);

        static bool setDone = false;
        EOS_Presence_SetPresenceOptions spo{ EOS_PRESENCE_SETPRESENCE_API_LATEST, localEaid, hMod };
        fnSetPres(hPres, &spo, nullptr, [](const EOS_Presence_SetPresenceCallbackInfo* d) {
            if (d && d->ResultCode == EOS_EResult::EOS_Success) setDone = true;
        });
        fnModRel(hMod);

        static bool queryDone = false;
        EOS_Presence_QueryPresenceOptions qpo{ EOS_PRESENCE_QUERYPRESENCE_API_LATEST, localEaid, localEaid };
        fnQueryPres(hPres, &qpo, nullptr, [](const EOS_Presence_QueryPresenceCallbackInfo* d) {
            if (d && d->ResultCode == EOS_EResult::EOS_Success) queryDone = true;
        });
        for (int i = 0; i < 30 && (!setDone || !queryDone); i++) {
            fnTick(plat);
            Sleep(5);
        }
        assert(setDone && queryDone);

        EOS_Presence_HasPresenceOptions hpo{ EOS_PRESENCE_HASPRESENCE_API_LATEST, localEaid, localEaid };
        assert(fnHasPres(hPres, &hpo) == EOS_TRUE);
        EOS_Presence_CopyPresenceOptions cpo{ EOS_PRESENCE_COPYPRESENCE_API_LATEST, localEaid, localEaid };
        EOS_Presence_Info* pInfo = nullptr;
        assert(fnCopyPres(hPres, &cpo, &pInfo) == EOS_EResult::EOS_Success && pInfo != nullptr);
        assert(pInfo->Status == EOS_Presence_EStatus::EOS_PS_Online);
        assert(pInfo->RichText && std::string(pInfo->RichText) == "LobbyReady");
        fnPresRel(pInfo);

        char joinBuf[64] = {};
        int32_t joinLen = sizeof(joinBuf);
        EOS_Presence_GetJoinInfoOptions gjo{ EOS_PRESENCE_GETJOININFO_API_LATEST, localEaid, localEaid };
        assert(fnGetJoinInfo(hPres, &gjo, joinBuf, &joinLen) == EOS_EResult::EOS_Success);
        assert(std::string(joinBuf) == "rfxjoin123");

        EOS_HLobbyDetails det = nullptr;
        EOS_Lobby_CopyLobbyDetailsHandleByInviteIdOptions bio{ EOS_LOBBY_COPYLOBBYDETAILSHANDLEBYINVITEID_API_LATEST, "missing_inv" };
        assert(fnByInvite(hLobby, &bio, &det) == EOS_EResult::EOS_NotFound && det == nullptr);
        EOS_Lobby_CopyLobbyDetailsHandleByUiEventIdOptions buo{ EOS_LOBBY_COPYLOBBYDETAILSHANDLEBYUIEVENTID_API_LATEST, 999999ULL };
        assert(fnByUi(hLobby, &buo, &det) == EOS_EResult::EOS_NotFound && det == nullptr);
        EOS_HSessionDetails sdet = nullptr;
        EOS_Sessions_CopySessionHandleByUiEventIdOptions suo{ EOS_SESSIONS_COPYSESSIONHANDLEBYUIEVENTID_API_LATEST, 999999ULL };
        assert(fnSessByUi(hSess, &suo, &sdet) == EOS_EResult::EOS_NotFound && sdet == nullptr);
    }

    pShutdown();
    CloseHandle(hReady);
    CloseHandle(hDone);
    CleanupDir(hostDir);
    CleanupDir(clientDir);
}

} // namespace

int main(int argc, char** argv) {
    if (argc >= 5 && std::string(argv[1]) == "--host") {
        return RunGodotHost(argv[2], argv[3], argv[4]);
    }
    if (argc >= 4 && std::string(argv[1]) == "--client") {
        TestClientAndEos(argv[2], argv[3], argv[0]);
        std::printf("[PASS] test_issue50_live_fixes (RFXS ManualDispatch + Connecting Receive, ShellExecute URI, EOSSDK Presence & Invites)\n");
        return 0;
    }
    const char* steamDll = (argc >= 2) ? argv[1] : "build\\steam_api64.dll";
    const char* eosDll   = (argc >= 3) ? argv[2] : "build\\EOSSDK-Win64-Shipping.dll";
    char tempRoot[MAX_PATH] = {};
    GetTempPathA(MAX_PATH, tempRoot);
    char clientDir[MAX_PATH] = {};
    sprintf_s(clientDir, "%srefix_i50_runner_%lu", tempRoot, GetCurrentProcessId());
    CreateDirectoryA(clientDir, nullptr);
    std::string runnerExe = std::string(clientDir) + "\\client_app.exe";
    assert(CopyFileA(argv[0], runnerExe.c_str(), FALSE) == TRUE);
    char steamAbs[MAX_PATH] = {}, eosAbs[MAX_PATH] = {};
    GetFullPathNameA(steamDll, MAX_PATH, steamAbs, nullptr);
    GetFullPathNameA(eosDll, MAX_PATH, eosAbs, nullptr);
    char cmd[1024];
    sprintf_s(cmd, "\"%s\" --client \"%s\" \"%s\"", runnerExe.c_str(), steamAbs, eosAbs);
    STARTUPINFOA si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    assert(CreateProcessA(nullptr, cmd, nullptr, nullptr, FALSE, 0, nullptr, clientDir, &si, &pi) == TRUE);
    WaitForSingleObject(pi.hProcess, 45000);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    DeleteFileA(runnerExe.c_str());
    RemoveDirectoryA(clientDir);
    return (int)code;
}
