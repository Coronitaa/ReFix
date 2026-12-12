// Blind physical test for Unreal Engine OSS Steam, invite deferral, SteamSockets, Radmin/P2P, and Messages channel >255.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#define STEAM_WIN32 1
#define STEAM_API_NODLL 1
#include "include/steam/steam_api.h"
#include "include/steam/isteamclient.h"
#include "include/steam/isteamuser.h"
#include "include/steam/isteammatchmaking.h"
#include "include/steam/isteamnetworking.h"
#include "include/steam/isteamnetworkingsockets.h"
#include "include/steam/isteamnetworkingmessages.h"
#include "include/steam/isteamnetworkingutils.h"

static constexpr uint64_t kHostSteamId = 76561198073914322ULL;
static constexpr uint64_t kClientSteamId = 76561198169867519ULL;

template <typename Fn>
static Fn RequireProc(HMODULE mod, const char* name) {
    FARPROC p = GetProcAddress(mod, name);
    if (!p) {
        printf("[FAIL] Missing export: %s\n", name);
        assert(false && "Missing export");
    }
    return reinterpret_cast<Fn>(p);
}

struct SteamApi {
    HMODULE mod = nullptr;
    bool (*IsSteamRunning)() = nullptr;
    bool (*Init)() = nullptr;
    void (*Shutdown)() = nullptr;
    void (*RunCallbacks)() = nullptr;
    void (*RegisterCallback)(CCallbackBase*, int) = nullptr;
    void (*UnregisterCallback)(CCallbackBase*) = nullptr;
    ISteamClient* (*SteamClient)() = nullptr;
    HSteamUser (*GetHSteamUser)() = nullptr;
    HSteamPipe (*GetHSteamPipe)() = nullptr;
    bool (*GetQuickConnectionStatus)(void*, HSteamNetConnection, SteamNetworkingQuickConnectionStatus*) = nullptr;
};

static SteamApi LoadSteamApi(const std::string& dllPath) {
    SteamApi api;
    api.mod = LoadLibraryA(dllPath.c_str());
    assert(api.mod != nullptr);
    api.IsSteamRunning = RequireProc<decltype(api.IsSteamRunning)>(api.mod, "SteamAPI_IsSteamRunning");
    api.Init = RequireProc<decltype(api.Init)>(api.mod, "SteamAPI_Init");
    api.Shutdown = RequireProc<decltype(api.Shutdown)>(api.mod, "SteamAPI_Shutdown");
    api.RunCallbacks = RequireProc<decltype(api.RunCallbacks)>(api.mod, "SteamAPI_RunCallbacks");
    api.RegisterCallback = RequireProc<decltype(api.RegisterCallback)>(api.mod, "SteamAPI_RegisterCallback");
    api.UnregisterCallback = RequireProc<decltype(api.UnregisterCallback)>(api.mod, "SteamAPI_UnregisterCallback");
    api.SteamClient = RequireProc<decltype(api.SteamClient)>(api.mod, "SteamClient");
    api.GetHSteamUser = RequireProc<decltype(api.GetHSteamUser)>(api.mod, "SteamAPI_GetHSteamUser");
    api.GetHSteamPipe = RequireProc<decltype(api.GetHSteamPipe)>(api.mod, "SteamAPI_GetHSteamPipe");
    api.GetQuickConnectionStatus = RequireProc<decltype(api.GetQuickConnectionStatus)>(
        api.mod, "SteamAPI_ISteamNetworkingSockets_GetQuickConnectionStatus");
    return api;
}

template <typename T>
class SimpleCallback : public CCallbackBase {
public:
    std::vector<T> events;
    void (*regFn)(CCallbackBase*, int) = nullptr;
    void (*unregFn)(CCallbackBase*) = nullptr;

    SimpleCallback(void (*reg)(CCallbackBase*, int), void (*unreg)(CCallbackBase*))
        : regFn(reg), unregFn(unreg) {
        if (regFn) regFn(this, T::k_iCallback);
    }
    ~SimpleCallback() {
        if (unregFn) unregFn(this);
    }
    void Run(void* pvParam) override {
        if (pvParam) events.push_back(*reinterpret_cast<const T*>(pvParam));
    }
    void Run(void* pvParam, bool, SteamAPICall_t) override { Run(pvParam); }
    int GetCallbackSizeBytes() override { return sizeof(T); }
};

static std::vector<SteamNetConnectionStatusChangedCallback_t> g_statusLog;
static void S_CALLTYPE OnConnStatusChanged(SteamNetConnectionStatusChangedCallback_t* info) {
    if (info) g_statusLog.push_back(*info);
}

static std::string CreateInstanceDir(const char* dllSrc, const char* tag, const char* name, uint64_t steamId) {
    char tempRoot[MAX_PATH] = {};
    GetTempPathA(MAX_PATH, tempRoot);
    char dir[MAX_PATH] = {};
    sprintf_s(dir, "%srefix_ue_%s_%lu", tempRoot, tag, GetCurrentProcessId());
    CreateDirectoryA(dir, nullptr);

    std::string iniPath = std::string(dir) + "\\ReFix.ini";
    FILE* f = nullptr;
    fopen_s(&f, iniPath.c_str(), "w");
    assert(f != nullptr);
    fprintf(f,
        "[Game]\n"
        "EngineType = Unreal\n"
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

    std::string dstDll = std::string(dir) + "\\steam_api64.dll";
    BOOL copied = CopyFileA(dllSrc, dstDll.c_str(), FALSE);
    assert(copied == TRUE);
    return dir;
}

static void CleanupDir(const std::string& dir) {
    DeleteFileA((dir + "\\steam_api64.dll").c_str());
    DeleteFileA((dir + "\\ReFix.ini").c_str());
    RemoveDirectoryA(dir.c_str());
}

static int RunHostProcess(const char* dllPath, const char* readyEvName, const char* openListenEvName, const char* doneEvName) {
    SetEnvironmentVariableA("REFIX_USER_INSTANCE", "1");
    SetEnvironmentVariableA("SteamAppId", "2870790");
    SetEnvironmentVariableA("SteamGameId", "2870790");

    SteamApi api = LoadSteamApi(dllPath);
    assert(api.Init() == true);

    ISteamClient* client = api.SteamClient();
    HSteamPipe pipe = api.GetHSteamPipe();
    HSteamUser user = api.GetHSteamUser();
    auto* steamUser = client->GetISteamUser(user, pipe, "SteamUser023");
    auto* mm = client->GetISteamMatchmaking(user, pipe, "SteamMatchMaking009");
    auto* sockets = static_cast<ISteamNetworkingSockets*>(
        client->GetISteamGenericInterface(user, pipe, "SteamNetworkingSockets012"));
    auto* msgs = static_cast<ISteamNetworkingMessages*>(
        client->GetISteamGenericInterface(user, pipe, "SteamNetworkingMessages002"));
    auto* net = client->GetISteamNetworking(user, pipe, "SteamNetworking006");
    assert(steamUser && mm && sockets && msgs && net);

    const uint64_t myHostSid = steamUser->GetSteamID().ConvertToUint64();
    {
    SimpleCallback<LobbyCreated_t> onCreated(api.RegisterCallback, api.UnregisterCallback);
    mm->CreateLobby(k_ELobbyTypePrivate, 4);
    for (int i = 0; i < 100 && onCreated.events.empty(); ++i) {
        api.RunCallbacks();
        Sleep(10);
    }
    assert(!onCreated.events.empty() && onCreated.events[0].m_eResult == k_EResultOK);
    CSteamID lobbyId(onCreated.events[0].m_ulSteamIDLobby);

    assert(mm->SetLobbyType(lobbyId, k_ELobbyTypePublic) == true);
    assert(mm->SetLobbyData(lobbyId, "OWNINGID", std::to_string(myHostSid).c_str()));
    assert(mm->SetLobbyData(lobbyId, "OWNINGNAME", "HostRaccoon"));
    assert(mm->SetLobbyData(lobbyId, "P2PADDR", std::to_string(myHostSid).c_str()));
    assert(mm->SetLobbyData(lobbyId, "P2PPORT", "7777"));
    assert(mm->SetLobbyData(lobbyId, "SESSIONFLAGS", "173"));
    assert(mm->SetLobbyData(lobbyId, "NUMOPENPUBLICCONNECTIONS", "3"));
    assert(mm->SetLobbyData(lobbyId, "MAPNAME_s", "Sewer"));

    HANDLE hReady = OpenEventA(EVENT_MODIFY_STATE, FALSE, readyEvName);
    HANDLE hOpenListen = OpenEventA(SYNCHRONIZE, FALSE, openListenEvName);
    HANDLE hDone = OpenEventA(SYNCHRONIZE, FALSE, doneEvName);
    assert(hReady && hOpenListen && hDone);
    SetEvent(hReady);

    SimpleCallback<SteamNetConnectionStatusChangedCallback_t> onSock(api.RegisterCallback, api.UnregisterCallback);
    bool listenOpened = false;
    HSteamListenSocket hListen = k_HSteamListenSocket_Invalid;
    HSteamNetConnection hConn = k_HSteamNetConnection_Invalid;
    bool gotRfxsMsg = false;
    bool gotMsg4711 = false;
    bool gotRefx250 = false;

    const ULONGLONG hostStartTick = GetTickCount64();
    while (WaitForSingleObject(hDone, 0) != WAIT_OBJECT_0 && (GetTickCount64() - hostStartTick) < 30000ULL) {
        api.RunCallbacks();

        if (!listenOpened && WaitForSingleObject(hOpenListen, 0) == WAIT_OBJECT_0) {
            listenOpened = true;
            SteamNetworkingConfigValue_t opt;
            opt.SetPtr(k_ESteamNetworkingConfig_Callback_ConnectionStatusChanged, (void*)&OnConnStatusChanged);
            hListen = sockets->CreateListenSocketP2P(77, 1, &opt);
            assert(hListen != k_HSteamListenSocket_Invalid);
        }

        for (const auto& cb : onSock.events) {
            if (cb.m_info.m_hListenSocket == hListen && cb.m_info.m_eState == k_ESteamNetworkingConnectionState_Connecting) {
                hConn = cb.m_hConn;
                sockets->AcceptConnection(hConn);
            }
        }
        onSock.events.clear();

        if (hConn != k_HSteamNetConnection_Invalid) {
            SteamNetworkingMessage_t* outMsgs[4] = {};
            int n = sockets->ReceiveMessagesOnConnection(hConn, outMsgs, 4);
            for (int i = 0; i < n; ++i) {
                if (outMsgs[i]->m_cbSize == 14 && memcmp(outMsgs[i]->m_pData, "HELLO_UE5_RFXS", 14) == 0) {
                    gotRfxsMsg = true;
                    sockets->SendMessageToConnection(hConn, "ACK_UE5_RFXS", 12, k_nSteamNetworkingSend_Reliable, nullptr);
                }
                outMsgs[i]->Release();
            }
        }

        SteamNetworkingMessage_t* chMsgs[4] = {};
        int nm = msgs->ReceiveMessagesOnChannel(4711, chMsgs, 4);
        for (int i = 0; i < nm; ++i) {
            if (chMsgs[i]->m_cbSize == 10 && memcmp(chMsgs[i]->m_pData, "CH4711_MSG", 10) == 0) {
                gotMsg4711 = true;
                msgs->SendMessageToUser(chMsgs[i]->m_identityPeer, "HOST_OK_4711", 12, k_nSteamNetworkingSend_Reliable, 4711);
            }
            chMsgs[i]->Release();
        }

        uint32 pktSize = 0;
        while (net->IsP2PPacketAvailable(&pktSize, 250)) {
            std::vector<uint8_t> buf(pktSize);
            uint32 readBytes = 0;
            CSteamID sender;
            if (net->ReadP2PPacket(buf.data(), pktSize, &readBytes, &sender, 250)) {
                if (readBytes == 12 && *(const uint32_t*)buf.data() == 0x58464552u) {
                    gotRefx250 = true;
                    net->AcceptP2PSessionWithUser(sender);
                    net->SendP2PPacket(sender, buf.data(), readBytes, k_EP2PSendReliable, 250);
                }
            }
        }

        Sleep(10);
    }

    assert(gotRfxsMsg && gotMsg4711 && gotRefx250);
    CloseHandle(hReady);
    CloseHandle(hOpenListen);
    CloseHandle(hDone);
    }
    api.Shutdown();
    FreeLibrary(api.mod);
    return 0;
}

int main(int argc, char** argv) {
    if (argc >= 6 && strcmp(argv[1], "--host") == 0) {
        return RunHostProcess(argv[2], argv[3], argv[4], argv[5]);
    }

    const char* dllSrc = (argc > 1 && argv[1] && argv[1][0]) ? argv[1] : "build\\steam_api64.dll";
    std::string hostDir = CreateInstanceDir(dllSrc, "host", "HostRaccoon", kHostSteamId);
    std::string clientDir = CreateInstanceDir(dllSrc, "client", "ClientRaccoon", kClientSteamId);

    char evReadyName[64], evOpenName[64], evDoneName[64];
    DWORD pid = GetCurrentProcessId();
    sprintf_s(evReadyName, "Local\\ReFixUeReady_%lu", pid);
    sprintf_s(evOpenName, "Local\\ReFixUeOpen_%lu", pid);
    sprintf_s(evDoneName, "Local\\ReFixUeDone_%lu", pid);

    HANDLE hReady = CreateEventA(nullptr, TRUE, FALSE, evReadyName);
    HANDLE hOpen = CreateEventA(nullptr, TRUE, FALSE, evOpenName);
    HANDLE hDone = CreateEventA(nullptr, TRUE, FALSE, evDoneName);
    assert(hReady && hOpen && hDone);

    char selfExe[MAX_PATH] = {};
    GetModuleFileNameA(nullptr, selfExe, MAX_PATH);
    std::string hostDll = hostDir + "\\steam_api64.dll";
    std::string cmd = std::string("\"") + selfExe + "\" --host \"" + hostDll + "\" " + evReadyName + " " + evOpenName + " " + evDoneName;

    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi = {};
    BOOL ok = CreateProcessA(nullptr, &cmd[0], nullptr, nullptr, FALSE, 0, nullptr, hostDir.c_str(), &si, &pi);
    assert(ok == TRUE);

    SetEnvironmentVariableA("REFIX_USER_INSTANCE", "2");
    SetEnvironmentVariableA("SteamAppId", "2870790");
    SetEnvironmentVariableA("SteamGameId", "2870790");

    SteamApi api = LoadSteamApi(clientDir + "\\steam_api64.dll");
    assert(api.IsSteamRunning() == true);
    assert(api.Init() == true);

    ISteamClient* client = api.SteamClient();
    HSteamPipe pipe = api.GetHSteamPipe();
    HSteamUser user = api.GetHSteamUser();
    auto* mm = client->GetISteamMatchmaking(user, pipe, "SteamMatchMaking009");
    auto* sockets = static_cast<ISteamNetworkingSockets*>(
        client->GetISteamGenericInterface(user, pipe, "SteamNetworkingSockets012"));
    auto* msgs = static_cast<ISteamNetworkingMessages*>(
        client->GetISteamGenericInterface(user, pipe, "SteamNetworkingMessages002"));
    auto* net = client->GetISteamNetworking(user, pipe, "SteamNetworking006");
    auto* netUtils = static_cast<ISteamNetworkingUtils*>(
        client->GetISteamGenericInterface(user, pipe, "SteamNetworkingUtils004"));
    assert(mm && sockets && msgs && net && netUtils);

    // 1. Instant LAN relay readiness (no 1500ms wait)
    SteamRelayNetworkStatus_t relay = {};
    assert(netUtils->GetRelayNetworkStatus(&relay) == k_ESteamNetworkingAvailability_Current);
    assert(relay.m_bPingMeasurementInProgress == 0);

    // 2. Unknown lobby must not report g_localSteamID owner or immediate m_bSuccess=1
    CSteamID unknownLobby(0x01860000ABCDEF01ULL);
    assert(mm->GetLobbyOwner(unknownLobby).ConvertToUint64() == 0);
    assert(mm->GetNumLobbyMembers(unknownLobby) == 0);

    {
    SimpleCallback<LobbyDataUpdate_t> onLobbyData(api.RegisterCallback, api.UnregisterCallback);
    assert(mm->RequestLobbyData(unknownLobby) == true);
    for (int i = 0; i < 6; ++i) {
        api.RunCallbacks();
        Sleep(20);
    }
    for (const auto& ev : onLobbyData.events) {
        assert(ev.m_ulSteamIDLobby != unknownLobby.ConvertToUint64() && "Unknown RequestLobbyData fired too early");
    }
    for (int i = 0; i < 100; ++i) {
        api.RunCallbacks();
        bool sawFail = false;
        for (const auto& ev : onLobbyData.events) {
            if (ev.m_ulSteamIDLobby == unknownLobby.ConvertToUint64()) {
                assert(ev.m_bSuccess == 0);
                sawFail = true;
            }
        }
        if (sawFail) break;
        Sleep(25);
    }
    bool sawUnknownTimeout = false;
    for (const auto& ev : onLobbyData.events) {
        if (ev.m_ulSteamIDLobby == unknownLobby.ConvertToUint64() && ev.m_bSuccess == 0) sawUnknownTimeout = true;
    }
    assert(sawUnknownTimeout);
    onLobbyData.events.clear();

    // 3. Discover Host UE lobby and verify zero untyped "id"/"member"/"__*" keys in LobbyDataView
    assert(WaitForSingleObject(hReady, 5000) == WAIT_OBJECT_0);
    SimpleCallback<LobbyMatchList_t> onMatchList(api.RegisterCallback, api.UnregisterCallback);
    CSteamID hostLobby;
    for (int attempt = 0; attempt < 15 && !hostLobby.IsValid(); ++attempt) {
        onMatchList.events.clear();
        mm->RequestLobbyList();
        for (int i = 0; i < 60 && onMatchList.events.empty(); ++i) {
            api.RunCallbacks();
            Sleep(20);
        }
        if (!onMatchList.events.empty() && onMatchList.events[0].m_nLobbiesMatching > 0) {
            hostLobby = mm->GetLobbyByIndex(0);
        }
    }
    assert(hostLobby.IsValid());

    const int dataCount = mm->GetLobbyDataCount(hostLobby);
    assert(dataCount >= 7);
    bool sawMapName = false;
    for (int i = 0; i < dataCount; ++i) {
        char k[256] = {}, v[256] = {};
        assert(mm->GetLobbyDataByIndex(hostLobby, i, k, sizeof(k), v, sizeof(v)));
        assert(strcmp(k, "id") != 0 && strcmp(k, "member") != 0);
        assert(strncmp(k, "__", 2) != 0);
        if (strcmp(k, "MAPNAME_s") == 0 && strcmp(v, "Sewer") == 0) sawMapName = true;
    }
    assert(sawMapName);
    assert(strlen(mm->GetLobbyData(hostLobby, "id")) > 0);
    assert(strcmp(mm->GetLobbyData(hostLobby, "member"), "1") == 0);

    assert(mm->RequestLobbyData(hostLobby) == true);
    bool sawHostData = false;
    for (int i = 0; i < 30 && !sawHostData; ++i) {
        api.RunCallbacks();
        for (const auto& ev : onLobbyData.events) {
            if (ev.m_ulSteamIDLobby == hostLobby.ConvertToUint64() && ev.m_bSuccess == 1) sawHostData = true;
        }
        Sleep(10);
    }
    assert(sawHostData);

    // 4. ConnectP2P before host listens -> RfxsHandshakeReject/delay -> PumpRfxsConnections retries & connects
    const uint64_t hostSid = mm->GetLobbyOwner(hostLobby).ConvertToUint64();
    assert(hostSid != 0);
    g_statusLog.clear();
    SteamNetworkingConfigValue_t connOpt;
    connOpt.SetPtr(k_ESteamNetworkingConfig_Callback_ConnectionStatusChanged, (void*)&OnConnStatusChanged);
    SteamNetworkingIdentity hostIdent;
    hostIdent.SetSteamID64(hostSid);

    HSteamNetConnection hConn = sockets->ConnectP2P(hostIdent, 77, 1, &connOpt);
    assert(hConn != k_HSteamNetConnection_Invalid);
    assert(g_statusLog.empty() && "ConnectP2P must return handle before status callback fires");

    api.RunCallbacks();
    assert(!g_statusLog.empty() && g_statusLog.back().m_hConn == hConn &&
           g_statusLog.back().m_info.m_eState == k_ESteamNetworkingConnectionState_Connecting);

    // Let initial handshake go out before host opens listen socket so PumpRfxsConnections() retry is exercised.
    Sleep(250);
    api.RunCallbacks();
    SetEvent(hOpen);

    bool connected = false;
    for (int i = 0; i < 150 && !connected; ++i) {
        api.RunCallbacks();
        for (const auto& s : g_statusLog) {
            if (s.m_hConn == hConn && s.m_info.m_eState == k_ESteamNetworkingConnectionState_Connected) {
                connected = true;
                break;
            }
        }
        Sleep(20);
    }
    assert(connected);

    SteamNetworkingQuickConnectionStatus qstat = {};
    assert(api.GetQuickConnectionStatus(sockets, hConn, &qstat) == true);
    assert(qstat.m_eState == k_ESteamNetworkingConnectionState_Connected);

    assert(sockets->SendMessageToConnection(hConn, "HELLO_UE5_RFXS", 14, k_nSteamNetworkingSend_Reliable, nullptr) == k_EResultOK);
    bool gotEcho = false;
    for (int i = 0; i < 100 && !gotEcho; ++i) {
        api.RunCallbacks();
        SteamNetworkingMessage_t* inMsgs[4] = {};
        int n = sockets->ReceiveMessagesOnConnection(hConn, inMsgs, 4);
        for (int j = 0; j < n; ++j) {
            if (inMsgs[j]->m_cbSize == 12 && memcmp(inMsgs[j]->m_pData, "ACK_UE5_RFXS", 12) == 0) gotEcho = true;
            inMsgs[j]->Release();
        }
        Sleep(10);
    }
    assert(gotEcho);

    // 5. CreateListenSocketIP / ConnectByIPAddress + GetListenSocketAddress
    SteamNetworkingIPAddr listenIp;
    listenIp.SetIPv4(0x7F000001u, 27777);
    HSteamListenSocket hListenIp = sockets->CreateListenSocketIP(listenIp, 0, nullptr);
    assert(hListenIp != k_HSteamListenSocket_Invalid);
    SteamNetworkingIPAddr boundIp;
    assert(sockets->GetListenSocketAddress(hListenIp, &boundIp) == true && boundIp.m_port == 27777);

    HSteamNetConnection hIpConn = sockets->ConnectByIPAddress(listenIp, 1, &connOpt);
    assert(hIpConn != k_HSteamNetConnection_Invalid);
    SteamNetworkingQuickConnectionStatus ipQStat = {};
    assert(api.GetQuickConnectionStatus(sockets, hIpConn, &ipQStat) == true &&
           ipQStat.m_eState == k_ESteamNetworkingConnectionState_Connecting);
    sockets->CloseConnection(hIpConn, 0, "done", false);
    sockets->CloseListenSocket(hListenIp);

    // 6. ISteamNetworkingMessages channel 4711 (>255) & 'REFX' on channel 250
    assert(msgs->SendMessageToUser(hostIdent, "CH4711_MSG", 10, k_nSteamNetworkingSend_Reliable, 4711) == k_EResultOK);
    uint8_t refxPkt[12] = {};
    *(uint32_t*)refxPkt = 0x58464552u; // 'REFX'
    memcpy(refxPkt + 4, "GAME_250", 8);
    assert(net->SendP2PPacket(CSteamID(hostSid), refxPkt, sizeof(refxPkt), k_EP2PSendReliable, 250) == true);

    bool got4711Echo = false;
    bool gotRefxEcho = false;
    for (int i = 0; i < 120 && (!got4711Echo || !gotRefxEcho); ++i) {
        api.RunCallbacks();
        SteamNetworkingMessage_t* mOut[4] = {};
        int nm = msgs->ReceiveMessagesOnChannel(4711, mOut, 4);
        for (int j = 0; j < nm; ++j) {
            if (mOut[j]->m_nChannel == 4711 && mOut[j]->m_cbSize == 12 &&
                memcmp(mOut[j]->m_pData, "HOST_OK_4711", 12) == 0) {
                got4711Echo = true;
            }
            mOut[j]->Release();
        }
        uint32 sz = 0;
        while (net->IsP2PPacketAvailable(&sz, 250)) {
            std::vector<uint8_t> b(sz);
            uint32 rb = 0;
            CSteamID s;
            if (net->ReadP2PPacket(b.data(), sz, &rb, &s, 250)) {
                if (rb == 12 && memcmp(b.data(), refxPkt, 12) == 0) gotRefxEcho = true;
            }
        }
        Sleep(10);
    }
    if (!got4711Echo || !gotRefxEcho) {
        printf("[DBG] got4711Echo=%d gotRefxEcho=%d\n", got4711Echo ? 1 : 0, gotRefxEcho ? 1 : 0);
        fflush(stdout);
    }
    assert(got4711Echo && gotRefxEcho);
    }

    SetEvent(hDone);
    WaitForSingleObject(pi.hProcess, 5000);
    DWORD hostExit = 1;
    GetExitCodeProcess(pi.hProcess, &hostExit);
    assert(hostExit == 0);

    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    CloseHandle(hReady);
    CloseHandle(hOpen);
    CloseHandle(hDone);

    api.Shutdown();
    FreeLibrary(api.mod);
    CleanupDir(hostDir);
    CleanupDir(clientDir);

    printf("[PASS] test_ue_lobby_and_rfxs: all UE lobby, RequestLobbyData deferral, PumpRfxsConnections, SteamSockets IP/P2P, ch 4711 & REFX ch 250 checks passed.\n");
    return 0;
}
