// Minimal mock genuine EOS SDK DLL for tests/test_refix_online_and_eos_tunnel.cpp.
// Intentionally does NOT export "ReFix", so refix::pe::IsGenuineEosSdkA accepts it.
// Strictly enforces EOS_P2P_MAX_PACKET_SIZE (1170) in EOS_P2P_SendPacket and echoes
// packets back to the sender so refix_eoshost64.exe fragmentation/reassembly can be
// exercised end-to-end over localhost without real Epic credentials.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "../src/eossdk/sdk/eos_sdk.h"
#include "../src/eossdk/sdk/eos_connect.h"
#include "../src/eossdk/sdk/eos_lobby.h"
#include "../src/eossdk/sdk/eos_p2p.h"

#include <cstdio>
#include <cstring>
#include <deque>
#include <string>
#include <vector>

namespace {

struct QueuedPacket {
    std::vector<uint8_t> data;
    uint8_t channel = 0;
};

struct PendingCb {
    int kind = 0; // 1=createDevId, 2=login, 3=searchFind, 4=createLobby, 5=joinLobby
    void* clientData = nullptr;
    EOS_Connect_OnCreateDeviceIdCallback onCreateDevId = nullptr;
    EOS_Connect_OnLoginCallback onLogin = nullptr;
    EOS_LobbySearch_OnFindCallback onSearchFind = nullptr;
    EOS_Lobby_OnCreateLobbyCallback onCreateLobby = nullptr;
    EOS_Lobby_OnJoinLobbyCallback onJoinLobby = nullptr;
};

int g_dummyPlatform = 1;
int g_dummyConnect = 2;
int g_dummyLobby = 3;
int g_dummyP2P = 4;
int g_dummyPuid = 5;
int g_dummyRemotePuid = 8;
int g_dummySearch = 6;
int g_dummyDetails = 7;

std::string g_secret;
std::string g_productId;
std::string g_bucket;
std::string g_lobbyId;
bool g_mtuViolation = false;
uint32_t g_maxPacketSeen = 0;
uint32_t g_packetsSent = 0;
std::deque<PendingCb> g_cbs;
std::deque<QueuedPacket> g_rxQueue;

} // namespace

extern "C" {

__declspec(dllexport) EOS_EResult EOS_CALL EOS_Initialize(const EOS_InitializeOptions*) {
    g_secret.clear();
    g_productId.clear();
    g_bucket.clear();
    g_lobbyId.clear();
    g_mtuViolation = false;
    g_maxPacketSeen = 0;
    g_packetsSent = 0;
    g_cbs.clear();
    g_rxQueue.clear();
    return EOS_EResult::EOS_Success;
}

__declspec(dllexport) EOS_EResult EOS_CALL EOS_Shutdown() {
    return EOS_EResult::EOS_Success;
}

__declspec(dllexport) EOS_HPlatform EOS_CALL EOS_Platform_Create(const EOS_Platform_Options* opts) {
    if (!opts || !opts->ProductId || !opts->ClientCredentials.ClientSecret) return nullptr;
    g_productId = opts->ProductId;
    g_secret = opts->ClientCredentials.ClientSecret;
    return reinterpret_cast<EOS_HPlatform>(&g_dummyPlatform);
}

__declspec(dllexport) void EOS_CALL EOS_Platform_Release(EOS_HPlatform) {}

__declspec(dllexport) void EOS_CALL EOS_Platform_Tick(EOS_HPlatform) {
    std::deque<PendingCb> batch;
    batch.swap(g_cbs);
    for (const auto& cb : batch) {
        if (cb.kind == 1 && cb.onCreateDevId) {
            EOS_Connect_CreateDeviceIdCallbackInfo info{};
            info.ResultCode = EOS_EResult::EOS_Success;
            info.ClientData = cb.clientData;
            cb.onCreateDevId(&info);
        } else if (cb.kind == 2 && cb.onLogin) {
            EOS_Connect_LoginCallbackInfo info{};
            info.ResultCode = EOS_EResult::EOS_Success;
            info.ClientData = cb.clientData;
            info.LocalUserId = reinterpret_cast<EOS_ProductUserId>(&g_dummyPuid);
            cb.onLogin(&info);
        } else if (cb.kind == 3 && cb.onSearchFind) {
            EOS_LobbySearch_FindCallbackInfo info{};
            info.ResultCode = EOS_EResult::EOS_NotFound;
            info.ClientData = cb.clientData;
            cb.onSearchFind(&info);
        } else if (cb.kind == 4 && cb.onCreateLobby) {
            g_lobbyId = "MOCK_LOBBY_0001";
            EOS_Lobby_CreateLobbyCallbackInfo info{};
            info.ResultCode = EOS_EResult::EOS_Success;
            info.ClientData = cb.clientData;
            info.LobbyId = g_lobbyId.c_str();
            cb.onCreateLobby(&info);
        } else if (cb.kind == 5 && cb.onJoinLobby) {
            EOS_Lobby_JoinLobbyCallbackInfo info{};
            info.ResultCode = EOS_EResult::EOS_Success;
            info.ClientData = cb.clientData;
            info.LobbyId = g_lobbyId.c_str();
            cb.onJoinLobby(&info);
        }
    }
}

__declspec(dllexport) EOS_HConnect EOS_CALL EOS_Platform_GetConnectInterface(EOS_HPlatform) {
    return reinterpret_cast<EOS_HConnect>(&g_dummyConnect);
}
__declspec(dllexport) EOS_HLobby EOS_CALL EOS_Platform_GetLobbyInterface(EOS_HPlatform) {
    return reinterpret_cast<EOS_HLobby>(&g_dummyLobby);
}
__declspec(dllexport) EOS_HP2P EOS_CALL EOS_Platform_GetP2PInterface(EOS_HPlatform) {
    return reinterpret_cast<EOS_HP2P>(&g_dummyP2P);
}

__declspec(dllexport) void EOS_CALL EOS_Connect_CreateDeviceId(
    EOS_HConnect, const EOS_Connect_CreateDeviceIdOptions*, void* clientData,
    const EOS_Connect_OnCreateDeviceIdCallback cb) {
    PendingCb p; p.kind = 1; p.clientData = clientData; p.onCreateDevId = cb;
    g_cbs.push_back(p);
}
__declspec(dllexport) void EOS_CALL EOS_Connect_Login(
    EOS_HConnect, const EOS_Connect_LoginOptions*, void* clientData,
    const EOS_Connect_OnLoginCallback cb) {
    PendingCb p; p.kind = 2; p.clientData = clientData; p.onLogin = cb;
    g_cbs.push_back(p);
}
__declspec(dllexport) void EOS_CALL EOS_Connect_CreateUser(
    EOS_HConnect, const EOS_Connect_CreateUserOptions*, void*,
    const EOS_Connect_OnCreateUserCallback) {}

__declspec(dllexport) EOS_EResult EOS_CALL EOS_ProductUserId_ToString(
    EOS_ProductUserId puid, char* outBuf, int32_t* inOutLen) {
    const char* s = (puid == reinterpret_cast<EOS_ProductUserId>(&g_dummyRemotePuid))
        ? "0002mockpuid00000000000000000002"
        : "0002mockpuid00000000000000000001";
    const int32_t need = static_cast<int32_t>(std::strlen(s) + 1);
    if (!outBuf || !inOutLen || *inOutLen < need) return EOS_EResult::EOS_LimitExceeded;
    std::memcpy(outBuf, s, static_cast<size_t>(need));
    *inOutLen = need;
    return EOS_EResult::EOS_Success;
}

__declspec(dllexport) EOS_EResult EOS_CALL EOS_Lobby_CreateLobbySearch(
    EOS_HLobby, const EOS_Lobby_CreateLobbySearchOptions*, EOS_HLobbySearch* outSearch) {
    if (outSearch) *outSearch = reinterpret_cast<EOS_HLobbySearch>(&g_dummySearch);
    return EOS_EResult::EOS_Success;
}
__declspec(dllexport) void EOS_CALL EOS_LobbySearch_Release(EOS_HLobbySearch) {}
__declspec(dllexport) EOS_EResult EOS_CALL EOS_LobbySearch_SetMaxResults(
    EOS_HLobbySearch, const EOS_LobbySearch_SetMaxResultsOptions*) { return EOS_EResult::EOS_Success; }
__declspec(dllexport) EOS_EResult EOS_CALL EOS_LobbySearch_SetParameter(
    EOS_HLobbySearch, const EOS_LobbySearch_SetParameterOptions* opts) {
    if (opts && opts->Parameter && opts->Parameter->ValueType == EOS_ELobbyAttributeType::EOS_AT_STRING && opts->Parameter->Value.AsUtf8) {
        g_bucket = opts->Parameter->Value.AsUtf8;
    }
    return EOS_EResult::EOS_Success;
}
__declspec(dllexport) void EOS_CALL EOS_LobbySearch_Find(
    EOS_HLobbySearch, const EOS_LobbySearch_FindOptions*, void* clientData,
    const EOS_LobbySearch_OnFindCallback cb) {
    PendingCb p; p.kind = 3; p.clientData = clientData; p.onSearchFind = cb;
    g_cbs.push_back(p);
}
__declspec(dllexport) uint32_t EOS_CALL EOS_LobbySearch_GetSearchResultCount(
    EOS_HLobbySearch, const EOS_LobbySearch_GetSearchResultCountOptions*) { return 0; }
__declspec(dllexport) EOS_EResult EOS_CALL EOS_LobbySearch_CopySearchResultByIndex(
    EOS_HLobbySearch, const EOS_LobbySearch_CopySearchResultByIndexOptions*, EOS_HLobbyDetails*) {
    return EOS_EResult::EOS_NotFound;
}
__declspec(dllexport) void EOS_CALL EOS_LobbyDetails_Release(EOS_HLobbyDetails) {}
__declspec(dllexport) EOS_EResult EOS_CALL EOS_LobbyDetails_CopyInfo(
    EOS_HLobbyDetails, const EOS_LobbyDetails_CopyInfoOptions*, EOS_LobbyDetails_Info**) {
    return EOS_EResult::EOS_NotFound;
}
__declspec(dllexport) void EOS_CALL EOS_LobbyDetails_Info_Release(EOS_LobbyDetails_Info*) {}
__declspec(dllexport) uint32_t EOS_CALL EOS_LobbyDetails_GetMemberCount(
    EOS_HLobbyDetails, const EOS_LobbyDetails_GetMemberCountOptions*) { return 2; }
__declspec(dllexport) EOS_ProductUserId EOS_CALL EOS_LobbyDetails_GetMemberByIndex(
    EOS_HLobbyDetails, const EOS_LobbyDetails_GetMemberByIndexOptions* opts) {
    if (opts && opts->MemberIndex == 1) return reinterpret_cast<EOS_ProductUserId>(&g_dummyRemotePuid);
    return reinterpret_cast<EOS_ProductUserId>(&g_dummyPuid);
}
__declspec(dllexport) void EOS_CALL EOS_Lobby_CreateLobby(
    EOS_HLobby, const EOS_Lobby_CreateLobbyOptions*, void* clientData,
    const EOS_Lobby_OnCreateLobbyCallback cb) {
    PendingCb p; p.kind = 4; p.clientData = clientData; p.onCreateLobby = cb;
    g_cbs.push_back(p);
}
__declspec(dllexport) void EOS_CALL EOS_Lobby_JoinLobby(
    EOS_HLobby, const EOS_Lobby_JoinLobbyOptions*, void* clientData,
    const EOS_Lobby_OnJoinLobbyCallback cb) {
    PendingCb p; p.kind = 5; p.clientData = clientData; p.onJoinLobby = cb;
    g_cbs.push_back(p);
}
__declspec(dllexport) void EOS_CALL EOS_Lobby_LeaveLobby(
    EOS_HLobby, const EOS_Lobby_LeaveLobbyOptions*, void* clientData,
    const EOS_Lobby_OnLeaveLobbyCallback cb) {
    if (cb) {
        EOS_Lobby_LeaveLobbyCallbackInfo info{};
        info.ResultCode = EOS_EResult::EOS_Success;
        info.ClientData = clientData;
        info.LobbyId = g_lobbyId.c_str();
        cb(&info);
    }
}
__declspec(dllexport) EOS_EResult EOS_CALL EOS_Lobby_CopyLobbyDetailsHandle(
    EOS_HLobby, const EOS_Lobby_CopyLobbyDetailsHandleOptions*, EOS_HLobbyDetails* outDetails) {
    if (outDetails) *outDetails = reinterpret_cast<EOS_HLobbyDetails>(&g_dummyDetails);
    return EOS_EResult::EOS_Success;
}
__declspec(dllexport) EOS_NotificationId EOS_CALL EOS_Lobby_AddNotifyLobbyMemberStatusReceived(
    EOS_HLobby, const EOS_Lobby_AddNotifyLobbyMemberStatusReceivedOptions*, void*,
    const EOS_Lobby_OnLobbyMemberStatusReceivedCallback) { return 1; }

__declspec(dllexport) EOS_EResult EOS_CALL EOS_P2P_SetRelayControl(
    EOS_HP2P, const EOS_P2P_SetRelayControlOptions*) { return EOS_EResult::EOS_Success; }
__declspec(dllexport) EOS_NotificationId EOS_CALL EOS_P2P_AddNotifyPeerConnectionRequest(
    EOS_HP2P, const EOS_P2P_AddNotifyPeerConnectionRequestOptions*, void*,
    const EOS_P2P_OnIncomingConnectionRequestCallback) { return 2; }
__declspec(dllexport) EOS_EResult EOS_CALL EOS_P2P_AcceptConnection(
    EOS_HP2P, const EOS_P2P_AcceptConnectionOptions*) { return EOS_EResult::EOS_Success; }

__declspec(dllexport) EOS_EResult EOS_CALL EOS_P2P_SendPacket(
    EOS_HP2P, const EOS_P2P_SendPacketOptions* opts) {
    if (!opts || !opts->Data) return EOS_EResult::EOS_InvalidParameters;
    if (opts->DataLengthBytes > EOS_P2P_MAX_PACKET_SIZE) {
        g_mtuViolation = true;
        return EOS_EResult::EOS_InvalidParameters;
    }
    if (opts->DataLengthBytes > g_maxPacketSeen) g_maxPacketSeen = opts->DataLengthBytes;
    g_packetsSent++;
    QueuedPacket qp;
    qp.channel = opts->Channel;
    const auto* p = static_cast<const uint8_t*>(opts->Data);
    qp.data.assign(p, p + opts->DataLengthBytes);
    g_rxQueue.push_back(std::move(qp));
    return EOS_EResult::EOS_Success;
}

__declspec(dllexport) EOS_EResult EOS_CALL EOS_P2P_GetNextReceivedPacketSize(
    EOS_HP2P, const EOS_P2P_GetNextReceivedPacketSizeOptions*, uint32_t* outSize) {
    if (g_rxQueue.empty()) return EOS_EResult::EOS_NotFound;
    if (outSize) *outSize = static_cast<uint32_t>(g_rxQueue.front().data.size());
    return EOS_EResult::EOS_Success;
}

__declspec(dllexport) EOS_EResult EOS_CALL EOS_P2P_ReceivePacket(
    EOS_HP2P, const EOS_P2P_ReceivePacketOptions* opts,
    EOS_ProductUserId* outPeer, EOS_P2P_SocketId* outSock, uint8_t* outCh,
    void* outData, uint32_t* outBytesWritten) {
    if (g_rxQueue.empty()) return EOS_EResult::EOS_NotFound;
    QueuedPacket qp = std::move(g_rxQueue.front());
    g_rxQueue.pop_front();
    if (!opts || qp.data.size() > opts->MaxDataSizeBytes) return EOS_EResult::EOS_LimitExceeded;
    if (outPeer) *outPeer = reinterpret_cast<EOS_ProductUserId>(&g_dummyRemotePuid);
    if (outSock) {
        outSock->ApiVersion = EOS_P2P_SOCKETID_API_LATEST;
        strcpy_s(outSock->SocketName, sizeof(outSock->SocketName), "RFX_TUNNEL");
    }
    if (outCh) *outCh = qp.channel;
    std::memcpy(outData, qp.data.data(), qp.data.size());
    if (outBytesWritten) *outBytesWritten = static_cast<uint32_t>(qp.data.size());
    return EOS_EResult::EOS_Success;
}

} // extern "C"
