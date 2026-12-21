// refix_eoshost64.exe: out-of-process BYO EOS Tunnel helper for ReFix Online.
// Started by ReFix with: <gamePort> <tokenHex> <gamePid>
// Credentials are NEVER passed via argv or environment variables: they arrive solely over
// authenticated localhost UDP (kConfig) after kHello(token), and clientSecret is wiped immediately
// after EOS_Platform_Create.
//
// Zero ReFix-owned EOS credentials exist in this binary.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <shellapi.h>

#include "eos_host_proto.h"
#include "eos_p2p_frag.h"
#include "../pe_export_probe.h"

#include "../eossdk/sdk/eos_sdk.h"
#include "../eossdk/sdk/eos_connect.h"
#include "../eossdk/sdk/eos_lobby.h"
#include "../eossdk/sdk/eos_p2p.h"

#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "shell32.lib")

namespace proto = refix::eostunnel::proto;
namespace frag = refix::eosfrag;

namespace {

constexpr const char* kTunnelSocketName = "RFX_TUNNEL";
constexpr uint8_t kTunnelChannel = 47;
constexpr uint32_t kMaxLobbyMembers = 64;
constexpr ULONGLONG kRescanAloneMs = 15000;
constexpr ULONGLONG kRescanAfterCreateMs = 4000;
constexpr ULONGLONG kPeerSyncMs = 2000;

struct EosApi {
    HMODULE dll = nullptr;
    EOS_EResult (EOS_CALL* Initialize)(const EOS_InitializeOptions*) = nullptr;
    EOS_EResult (EOS_CALL* Shutdown)() = nullptr;
    EOS_HPlatform (EOS_CALL* PlatformCreate)(const EOS_Platform_Options*) = nullptr;
    void (EOS_CALL* PlatformRelease)(EOS_HPlatform) = nullptr;
    void (EOS_CALL* PlatformTick)(EOS_HPlatform) = nullptr;
    EOS_HConnect (EOS_CALL* GetConnect)(EOS_HPlatform) = nullptr;
    EOS_HLobby (EOS_CALL* GetLobby)(EOS_HPlatform) = nullptr;
    EOS_HP2P (EOS_CALL* GetP2P)(EOS_HPlatform) = nullptr;

    void (EOS_CALL* CreateDeviceId)(EOS_HConnect, const EOS_Connect_CreateDeviceIdOptions*, void*, EOS_Connect_OnCreateDeviceIdCallback) = nullptr;
    void (EOS_CALL* Login)(EOS_HConnect, const EOS_Connect_LoginOptions*, void*, EOS_Connect_OnLoginCallback) = nullptr;
    void (EOS_CALL* CreateUser)(EOS_HConnect, const EOS_Connect_CreateUserOptions*, void*, EOS_Connect_OnCreateUserCallback) = nullptr;
    EOS_EResult (EOS_CALL* PuidToString)(EOS_ProductUserId, char*, int32_t*) = nullptr;

    EOS_EResult (EOS_CALL* CreateLobbySearch)(EOS_HLobby, const EOS_Lobby_CreateLobbySearchOptions*, EOS_HLobbySearch*) = nullptr;
    void (EOS_CALL* LobbySearchRelease)(EOS_HLobbySearch) = nullptr;
    EOS_EResult (EOS_CALL* SearchSetMaxResults)(EOS_HLobbySearch, const EOS_LobbySearch_SetMaxResultsOptions*) = nullptr;
    EOS_EResult (EOS_CALL* SearchSetParameter)(EOS_HLobbySearch, const EOS_LobbySearch_SetParameterOptions*) = nullptr;
    void (EOS_CALL* SearchFind)(EOS_HLobbySearch, const EOS_LobbySearch_FindOptions*, void*, EOS_LobbySearch_OnFindCallback) = nullptr;
    uint32_t (EOS_CALL* SearchGetCount)(EOS_HLobbySearch, const EOS_LobbySearch_GetSearchResultCountOptions*) = nullptr;
    EOS_EResult (EOS_CALL* SearchCopyResult)(EOS_HLobbySearch, const EOS_LobbySearch_CopySearchResultByIndexOptions*, EOS_HLobbyDetails*) = nullptr;
    void (EOS_CALL* DetailsRelease)(EOS_HLobbyDetails) = nullptr;
    EOS_EResult (EOS_CALL* DetailsCopyInfo)(EOS_HLobbyDetails, const EOS_LobbyDetails_CopyInfoOptions*, EOS_LobbyDetails_Info**) = nullptr;
    void (EOS_CALL* DetailsInfoRelease)(EOS_LobbyDetails_Info*) = nullptr;
    uint32_t (EOS_CALL* DetailsGetMemberCount)(EOS_HLobbyDetails, const EOS_LobbyDetails_GetMemberCountOptions*) = nullptr;
    EOS_ProductUserId (EOS_CALL* DetailsGetMemberByIndex)(EOS_HLobbyDetails, const EOS_LobbyDetails_GetMemberByIndexOptions*) = nullptr;
    void (EOS_CALL* CreateLobby)(EOS_HLobby, const EOS_Lobby_CreateLobbyOptions*, void*, EOS_Lobby_OnCreateLobbyCallback) = nullptr;
    void (EOS_CALL* JoinLobby)(EOS_HLobby, const EOS_Lobby_JoinLobbyOptions*, void*, EOS_Lobby_OnJoinLobbyCallback) = nullptr;
    void (EOS_CALL* LeaveLobby)(EOS_HLobby, const EOS_Lobby_LeaveLobbyOptions*, void*, EOS_Lobby_OnLeaveLobbyCallback) = nullptr;
    EOS_EResult (EOS_CALL* CopyLobbyDetailsHandle)(EOS_HLobby, const EOS_Lobby_CopyLobbyDetailsHandleOptions*, EOS_HLobbyDetails*) = nullptr;
    EOS_NotificationId (EOS_CALL* AddNotifyMemberStatus)(EOS_HLobby, const EOS_Lobby_AddNotifyLobbyMemberStatusReceivedOptions*, void*, EOS_Lobby_OnLobbyMemberStatusReceivedCallback) = nullptr;

    EOS_EResult (EOS_CALL* P2PSetRelayControl)(EOS_HP2P, const EOS_P2P_SetRelayControlOptions*) = nullptr;
    EOS_NotificationId (EOS_CALL* P2PAddNotifyConnReq)(EOS_HP2P, const EOS_P2P_AddNotifyPeerConnectionRequestOptions*, void*, EOS_P2P_OnIncomingConnectionRequestCallback) = nullptr;
    EOS_EResult (EOS_CALL* P2PAcceptConn)(EOS_HP2P, const EOS_P2P_AcceptConnectionOptions*) = nullptr;
    EOS_EResult (EOS_CALL* P2PSendPacket)(EOS_HP2P, const EOS_P2P_SendPacketOptions*) = nullptr;
    EOS_EResult (EOS_CALL* P2PGetNextSize)(EOS_HP2P, const EOS_P2P_GetNextReceivedPacketSizeOptions*, uint32_t*) = nullptr;
    EOS_EResult (EOS_CALL* P2PReceivePacket)(EOS_HP2P, const EOS_P2P_ReceivePacketOptions*, EOS_ProductUserId*, EOS_P2P_SocketId*, uint8_t*, void*, uint32_t*) = nullptr;
};

struct PeerEntry {
    uint64_t peerId = 0;
    std::string puidStr;
    EOS_ProductUserId puid = nullptr;
};

SOCKET g_sock = INVALID_SOCKET;
sockaddr_in g_gameAddr{};
uint64_t g_token = 0;
HANDLE g_parentProc = nullptr;
std::atomic<bool> g_quit{ false };
bool g_gotConfig = false;

EosApi g_eos;
EOS_HPlatform g_platform = nullptr;
EOS_HConnect g_connect = nullptr;
EOS_HLobby g_lobby = nullptr;
EOS_HP2P g_p2p = nullptr;
EOS_ProductUserId g_localPuid = nullptr;
std::string g_localPuidStr;
uint64_t g_localPeerId = 0;

std::string g_bucket;
std::string g_displayName = "Player";
std::string g_activeLobbyId;
std::string g_lastError;
proto::Step g_step = proto::kStepLoadingSdk;

bool g_searchInFlight = false;
bool g_createInFlight = false;
bool g_joinInFlight = false;
bool g_leaveInFlight = false;
bool g_createdLobby = false;
bool g_pendingJoinAfterLeave = false;
EOS_HLobbyDetails g_pendingJoinDetails = nullptr;
std::string g_pendingJoinLobbyId;
ULONGLONG g_nextSearchMs = 0;
ULONGLONG g_lastPeerSyncMs = 0;
uint32_t g_nextMsgId = 1;

std::map<uint64_t, PeerEntry> g_peers;
frag::Reassembler g_reassembler;

void SendIpc(const std::vector<uint8_t>& buf) {
    if (g_sock == INVALID_SOCKET || buf.empty() || buf.size() > proto::kMaxIpcPacket) return;
    sendto(g_sock, reinterpret_cast<const char*>(buf.data()), static_cast<int>(buf.size()), 0,
           reinterpret_cast<const sockaddr*>(&g_gameAddr), sizeof(g_gameAddr));
}

void LogLine(const char* fmt, ...) {
    char msg[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    proto::Writer w(proto::kLog);
    w.Str16(msg);
    SendIpc(w.buf);
}

void PushState() {
    proto::Writer w(proto::kState);
    w.U8(static_cast<uint8_t>(g_step));
    w.U64(g_localPeerId);
    w.U16(static_cast<uint16_t>(std::min<size_t>(g_peers.size(), 65535)));
    w.Str16(g_lastError);
    SendIpc(w.buf);
}

void Fail(const std::string& err) {
    g_lastError = err;
    g_step = proto::kStepFailed;
    LogLine("ERROR: %s", err.c_str());
    PushState();
}

std::string PuidToStr(EOS_ProductUserId puid) {
    if (!puid || !g_eos.PuidToString) return "";
    char buf[EOS_PRODUCTUSERID_MAX_LENGTH + 4] = {};
    int32_t len = sizeof(buf);
    if (g_eos.PuidToString(puid, buf, &len) == EOS_EResult::EOS_Success) {
        return std::string(buf);
    }
    return "";
}

void PushPeers() {
    proto::Writer w(proto::kPeers);
    const uint16_t count = static_cast<uint16_t>(std::min<size_t>(g_peers.size(), 1000));
    w.U16(count);
    uint16_t written = 0;
    for (const auto& kv : g_peers) {
        if (written++ >= count) break;
        w.U64(kv.second.peerId);
        w.Str16(kv.second.puidStr);
    }
    SendIpc(w.buf);
}

void RefreshLobbyMembers() {
    if (!g_lobby || !g_localPuid || g_activeLobbyId.empty() || !g_eos.CopyLobbyDetailsHandle) return;
    EOS_Lobby_CopyLobbyDetailsHandleOptions opts{};
    opts.ApiVersion = EOS_LOBBY_COPYLOBBYDETAILSHANDLE_API_LATEST;
    opts.LobbyId = g_activeLobbyId.c_str();
    opts.LocalUserId = g_localPuid;
    EOS_HLobbyDetails details = nullptr;
    if (g_eos.CopyLobbyDetailsHandle(g_lobby, &opts, &details) != EOS_EResult::EOS_Success || !details) return;

    std::map<uint64_t, PeerEntry> next;
    EOS_LobbyDetails_GetMemberCountOptions cOpts{};
    cOpts.ApiVersion = EOS_LOBBYDETAILS_GETMEMBERCOUNT_API_LATEST;
    uint32_t count = g_eos.DetailsGetMemberCount(details, &cOpts);
    for (uint32_t i = 0; i < count; ++i) {
        EOS_LobbyDetails_GetMemberByIndexOptions mOpts{};
        mOpts.ApiVersion = EOS_LOBBYDETAILS_GETMEMBERBYINDEX_API_LATEST;
        mOpts.MemberIndex = i;
        EOS_ProductUserId puid = g_eos.DetailsGetMemberByIndex(details, &mOpts);
        if (!puid || puid == g_localPuid) continue;
        std::string s = PuidToStr(puid);
        if (s.empty() || s == g_localPuidStr) continue;
        PeerEntry e;
        e.peerId = frag::Fnv1a64Peer(s.c_str());
        e.puidStr = std::move(s);
        e.puid = puid;
        next[e.peerId] = std::move(e);
    }
    g_eos.DetailsRelease(details);

    bool changed = (next.size() != g_peers.size());
    if (!changed) {
        for (const auto& kv : next) {
            if (g_peers.find(kv.first) == g_peers.end()) { changed = true; break; }
        }
    }
    g_peers = std::move(next);
    if (changed) {
        LogLine("Lobby %s members synced: %zu remote peer(s)", g_activeLobbyId.c_str(), g_peers.size());
        PushPeers();
        PushState();
    }
}

void StartLobbySearch();
void CreateSharedLobby();
void JoinLobbyDetails(EOS_HLobbyDetails details, const std::string& lobbyId);

void EOS_CALL OnLeaveLobbyCb(const EOS_Lobby_LeaveLobbyCallbackInfo*) {
    g_leaveInFlight = false;
    g_activeLobbyId.clear();
    g_peers.clear();
    PushPeers();
    if (g_pendingJoinAfterLeave && g_pendingJoinDetails) {
        g_pendingJoinAfterLeave = false;
        EOS_HLobbyDetails d = g_pendingJoinDetails;
        std::string id = g_pendingJoinLobbyId;
        g_pendingJoinDetails = nullptr;
        g_pendingJoinLobbyId.clear();
        JoinLobbyDetails(d, id);
    }
}

void EOS_CALL OnJoinLobbyCb(const EOS_Lobby_JoinLobbyCallbackInfo* info) {
    g_joinInFlight = false;
    if (!info || info->ResultCode != EOS_EResult::EOS_Success) {
        LogLine("JoinLobby failed (result=%d); retrying search", info ? (int)info->ResultCode : -1);
        g_nextSearchMs = GetTickCount64() + 3000;
        return;
    }
    g_activeLobbyId = info->LobbyId ? info->LobbyId : "";
    g_createdLobby = false;
    g_step = proto::kStepOnline;
    g_lastError.clear();
    LogLine("Joined EOS tunnel lobby '%s'", g_activeLobbyId.c_str());
    RefreshLobbyMembers();
    PushState();
}

void JoinLobbyDetails(EOS_HLobbyDetails details, const std::string& lobbyId) {
    if (!details || !g_lobby || !g_localPuid) {
        if (details && g_eos.DetailsRelease) g_eos.DetailsRelease(details);
        return;
    }
    if (!g_activeLobbyId.empty()) {
        if (g_leaveInFlight) {
            g_eos.DetailsRelease(details);
            return;
        }
        g_pendingJoinAfterLeave = true;
        g_pendingJoinDetails = details;
        g_pendingJoinLobbyId = lobbyId;
        g_leaveInFlight = true;
        EOS_Lobby_LeaveLobbyOptions lOpts{};
        lOpts.ApiVersion = EOS_LOBBY_LEAVELOBBY_API_LATEST;
        lOpts.LocalUserId = g_localPuid;
        lOpts.LobbyId = g_activeLobbyId.c_str();
        g_eos.LeaveLobby(g_lobby, &lOpts, nullptr, OnLeaveLobbyCb);
        return;
    }
    g_joinInFlight = true;
    EOS_Lobby_JoinLobbyOptions jOpts{};
    jOpts.ApiVersion = EOS_LOBBY_JOINLOBBY_API_LATEST;
    jOpts.LobbyDetailsHandle = details;
    jOpts.LocalUserId = g_localPuid;
    jOpts.bPresenceEnabled = EOS_FALSE;
    jOpts.bCrossplayOptOut = EOS_FALSE;
    g_eos.JoinLobby(g_lobby, &jOpts, nullptr, OnJoinLobbyCb);
    g_eos.DetailsRelease(details);
}

void EOS_CALL OnCreateLobbyCb(const EOS_Lobby_CreateLobbyCallbackInfo* info) {
    g_createInFlight = false;
    if (!info || info->ResultCode != EOS_EResult::EOS_Success) {
        LogLine("CreateLobby failed (result=%d); retrying search", info ? (int)info->ResultCode : -1);
        g_nextSearchMs = GetTickCount64() + 5000;
        return;
    }
    g_activeLobbyId = info->LobbyId ? info->LobbyId : "";
    g_createdLobby = true;
    g_step = proto::kStepOnline;
    g_lastError.clear();
    g_nextSearchMs = GetTickCount64() + kRescanAfterCreateMs;
    LogLine("Created EOS tunnel lobby '%s' (bucket='%s')", g_activeLobbyId.c_str(), g_bucket.c_str());
    RefreshLobbyMembers();
    PushState();
}

void CreateSharedLobby() {
    if (!g_lobby || !g_localPuid || g_createInFlight) return;
    g_createInFlight = true;
    EOS_Lobby_CreateLobbyOptions opts{};
    opts.ApiVersion = EOS_LOBBY_CREATELOBBY_API_LATEST;
    opts.LocalUserId = g_localPuid;
    opts.MaxLobbyMembers = kMaxLobbyMembers;
    opts.PermissionLevel = EOS_ELobbyPermissionLevel::EOS_LPL_PUBLICADVERTISED;
    opts.bPresenceEnabled = EOS_FALSE;
    opts.bAllowInvites = EOS_FALSE;
    opts.BucketId = g_bucket.c_str();
    opts.bDisableHostMigration = EOS_FALSE;
    opts.bEnableRTCRoom = EOS_FALSE;
    opts.bEnableJoinById = EOS_TRUE;
    opts.bCrossplayOptOut = EOS_FALSE;
    g_eos.CreateLobby(g_lobby, &opts, nullptr, OnCreateLobbyCb);
}

void EOS_CALL OnSearchFindCb(const EOS_LobbySearch_FindCallbackInfo* info) {
    g_searchInFlight = false;
    auto search = info ? static_cast<EOS_HLobbySearch>(info->ClientData) : nullptr;
    if (!search) return;

    std::string bestId;
    EOS_HLobbyDetails bestDetails = nullptr;

    if (info->ResultCode == EOS_EResult::EOS_Success) {
        EOS_LobbySearch_GetSearchResultCountOptions cOpts{};
        cOpts.ApiVersion = EOS_LOBBYSEARCH_GETSEARCHRESULTCOUNT_API_LATEST;
        uint32_t count = g_eos.SearchGetCount(search, &cOpts);
        for (uint32_t i = 0; i < count; ++i) {
            EOS_LobbySearch_CopySearchResultByIndexOptions rOpts{};
            rOpts.ApiVersion = EOS_LOBBYSEARCH_COPYSEARCHRESULTBYINDEX_API_LATEST;
            rOpts.LobbyIndex = i;
            EOS_HLobbyDetails details = nullptr;
            if (g_eos.SearchCopyResult(search, &rOpts, &details) != EOS_EResult::EOS_Success || !details) continue;

            EOS_LobbyDetails_CopyInfoOptions iOpts{};
            iOpts.ApiVersion = EOS_LOBBYDETAILS_COPYINFO_API_LATEST;
            EOS_LobbyDetails_Info* dInfo = nullptr;
            if (g_eos.DetailsCopyInfo(details, &iOpts, &dInfo) == EOS_EResult::EOS_Success && dInfo) {
                std::string id = dInfo->LobbyId ? dInfo->LobbyId : "";
                bool hasSpace = dInfo->AvailableSlots > 0;
                g_eos.DetailsInfoRelease(dInfo);
                // Deterministic split-brain convergence: pick lexicographically smallest non-full LobbyId.
                if (!id.empty() && (hasSpace || id == g_activeLobbyId)) {
                    if (bestId.empty() || id < bestId) {
                        if (bestDetails) g_eos.DetailsRelease(bestDetails);
                        bestId = id;
                        bestDetails = details;
                        details = nullptr;
                    }
                }
            }
            if (details) g_eos.DetailsRelease(details);
        }
    } else {
        LogLine("Lobby search returned result=%d", (int)info->ResultCode);
    }

    g_eos.LobbySearchRelease(search);

    if (!bestId.empty() && bestDetails) {
        if (bestId == g_activeLobbyId) {
            g_eos.DetailsRelease(bestDetails);
            g_nextSearchMs = GetTickCount64() + (g_peers.empty() ? kRescanAloneMs : 60000);
            return;
        }
        if (!g_activeLobbyId.empty() && bestId >= g_activeLobbyId) {
            g_eos.DetailsRelease(bestDetails);
            g_nextSearchMs = GetTickCount64() + (g_peers.empty() ? kRescanAloneMs : 60000);
            return;
        }
        LogLine("Converging onto smaller EOS tunnel lobby '%s'", bestId.c_str());
        JoinLobbyDetails(bestDetails, bestId);
        return;
    }

    if (g_activeLobbyId.empty()) {
        CreateSharedLobby();
    } else {
        g_nextSearchMs = GetTickCount64() + (g_peers.empty() ? kRescanAloneMs : 60000);
    }
}

void StartLobbySearch() {
    if (!g_lobby || !g_localPuid || g_searchInFlight || g_createInFlight || g_joinInFlight || g_leaveInFlight) return;
    EOS_Lobby_CreateLobbySearchOptions opts{};
    opts.ApiVersion = EOS_LOBBY_CREATELOBBYSEARCH_API_LATEST;
    opts.MaxResults = 25;
    EOS_HLobbySearch search = nullptr;
    if (g_eos.CreateLobbySearch(g_lobby, &opts, &search) != EOS_EResult::EOS_Success || !search) {
        if (g_activeLobbyId.empty()) CreateSharedLobby();
        return;
    }
    EOS_Lobby_AttributeData attr{};
    attr.ApiVersion = EOS_LOBBY_ATTRIBUTEDATA_API_LATEST;
    attr.Key = "bucket";
    attr.ValueType = EOS_ELobbyAttributeType::EOS_AT_STRING;
    attr.Value.AsUtf8 = g_bucket.c_str();
    EOS_LobbySearch_SetParameterOptions pOpts{};
    pOpts.ApiVersion = EOS_LOBBYSEARCH_SETPARAMETER_API_LATEST;
    pOpts.Parameter = &attr;
    pOpts.ComparisonOp = EOS_EComparisonOp::EOS_CO_EQUAL;
    if (g_eos.SearchSetParameter) {
        g_eos.SearchSetParameter(search, &pOpts);
    }
    if (g_eos.SearchSetMaxResults) {
        EOS_LobbySearch_SetMaxResultsOptions mOpts{};
        mOpts.ApiVersion = EOS_LOBBYSEARCH_SETMAXRESULTS_API_LATEST;
        mOpts.MaxResults = 25;
        g_eos.SearchSetMaxResults(search, &mOpts);
    }
    g_searchInFlight = true;
    EOS_LobbySearch_FindOptions fOpts{};
    fOpts.ApiVersion = EOS_LOBBYSEARCH_FIND_API_LATEST;
    fOpts.LocalUserId = g_localPuid;
    g_eos.SearchFind(search, &fOpts, search, OnSearchFindCb);
}

void EOS_CALL OnMemberStatusCb(const EOS_Lobby_LobbyMemberStatusReceivedCallbackInfo* info) {
    if (!info || !info->LobbyId || g_activeLobbyId != info->LobbyId) return;
    RefreshLobbyMembers();
}

void EOS_CALL OnIncomingP2PConnCb(const EOS_P2P_OnIncomingConnectionRequestInfo* info) {
    if (!info || !info->RemoteUserId || !g_p2p || !g_localPuid || !g_eos.P2PAcceptConn) return;
    if (info->SocketId && std::strcmp(info->SocketId->SocketName, kTunnelSocketName) != 0) return;
    std::string remoteStr = PuidToStr(info->RemoteUserId);
    uint64_t pid = frag::Fnv1a64Peer(remoteStr.c_str());
    // Accept peers in our active lobby only.
    if (g_peers.find(pid) == g_peers.end()) {
        RefreshLobbyMembers();
        if (g_peers.find(pid) == g_peers.end()) return;
    }
    EOS_P2P_SocketId sockId{};
    sockId.ApiVersion = EOS_P2P_SOCKETID_API_LATEST;
    strcpy_s(sockId.SocketName, sizeof(sockId.SocketName), kTunnelSocketName);
    EOS_P2P_AcceptConnectionOptions opts{};
    opts.ApiVersion = EOS_P2P_ACCEPTCONNECTION_API_LATEST;
    opts.LocalUserId = g_localPuid;
    opts.RemoteUserId = info->RemoteUserId;
    opts.SocketId = &sockId;
    g_eos.P2PAcceptConn(g_p2p, &opts);
}

void OnAuthenticated(EOS_ProductUserId puid) {
    g_localPuid = puid;
    g_localPuidStr = PuidToStr(puid);
    g_localPeerId = frag::Fnv1a64Peer(g_localPuidStr.c_str());
    g_step = proto::kStepJoiningLobby;
    g_lastError.clear();
    LogLine("Authenticated via DeviceId (PUID=%s)", g_localPuidStr.c_str());

    if (g_p2p) {
        if (g_eos.P2PSetRelayControl) {
            EOS_P2P_SetRelayControlOptions rOpts{};
            rOpts.ApiVersion = EOS_P2P_SETRELAYCONTROL_API_LATEST;
            rOpts.RelayControl = EOS_ERelayControl::EOS_RC_AllowRelays;
            g_eos.P2PSetRelayControl(g_p2p, &rOpts);
        }
        if (g_eos.P2PAddNotifyConnReq) {
            EOS_P2P_SocketId sockId{};
            sockId.ApiVersion = EOS_P2P_SOCKETID_API_LATEST;
            strcpy_s(sockId.SocketName, sizeof(sockId.SocketName), kTunnelSocketName);
            EOS_P2P_AddNotifyPeerConnectionRequestOptions cOpts{};
            cOpts.ApiVersion = EOS_P2P_ADDNOTIFYPEERCONNECTIONREQUEST_API_LATEST;
            cOpts.LocalUserId = g_localPuid;
            cOpts.SocketId = &sockId;
            g_eos.P2PAddNotifyConnReq(g_p2p, &cOpts, nullptr, OnIncomingP2PConnCb);
        }
    }
    if (g_lobby && g_eos.AddNotifyMemberStatus) {
        EOS_Lobby_AddNotifyLobbyMemberStatusReceivedOptions mOpts{};
        mOpts.ApiVersion = EOS_LOBBY_ADDNOTIFYLOBBYMEMBERSTATUSRECEIVED_API_LATEST;
        g_eos.AddNotifyMemberStatus(g_lobby, &mOpts, nullptr, OnMemberStatusCb);
    }

    PushState();
    StartLobbySearch();
}

void EOS_CALL OnCreateUserCb(const EOS_Connect_CreateUserCallbackInfo* info) {
    if (!info || info->ResultCode != EOS_EResult::EOS_Success || !info->LocalUserId) {
        Fail("EOS_Connect_CreateUser failed");
        return;
    }
    OnAuthenticated(info->LocalUserId);
}

void StartDeviceIdLogin();

void EOS_CALL OnLoginCb(const EOS_Connect_LoginCallbackInfo* info) {
    if (!info) {
        Fail("EOS_Connect_Login returned null info");
        return;
    }
    if (info->ResultCode == EOS_EResult::EOS_Success && info->LocalUserId) {
        OnAuthenticated(info->LocalUserId);
        return;
    }
    if (info->ResultCode == EOS_EResult::EOS_InvalidUser && info->ContinuanceToken && g_eos.CreateUser) {
        EOS_Connect_CreateUserOptions opts{};
        opts.ApiVersion = EOS_CONNECT_CREATEUSER_API_LATEST;
        opts.ContinuanceToken = info->ContinuanceToken;
        g_eos.CreateUser(g_connect, &opts, nullptr, OnCreateUserCb);
        return;
    }
    char err[96];
    snprintf(err, sizeof(err), "EOS_Connect_Login failed (code=%d)", (int)info->ResultCode);
    Fail(err);
}

void StartDeviceIdLogin() {
    EOS_Connect_Credentials creds{};
    creds.ApiVersion = EOS_CONNECT_CREDENTIALS_API_LATEST;
    creds.Type = EOS_EExternalCredentialType::EOS_ECT_DEVICEID_ACCESS_TOKEN;
    creds.Token = nullptr;

    EOS_Connect_UserLoginInfo uli{};
    uli.ApiVersion = EOS_CONNECT_USERLOGININFO_API_LATEST;
    uli.DisplayName = g_displayName.empty() ? "Player" : g_displayName.c_str();

    EOS_Connect_LoginOptions lOpts{};
    lOpts.ApiVersion = EOS_CONNECT_LOGIN_API_LATEST;
    lOpts.Credentials = &creds;
    lOpts.UserLoginInfo = &uli;
    g_eos.Login(g_connect, &lOpts, nullptr, OnLoginCb);
}

void EOS_CALL OnCreateDeviceIdCb(const EOS_Connect_CreateDeviceIdCallbackInfo* info) {
    if (!info) {
        Fail("EOS_Connect_CreateDeviceId returned null info");
        return;
    }
    if (info->ResultCode != EOS_EResult::EOS_Success && info->ResultCode != EOS_EResult::EOS_DuplicateNotAllowed) {
        char err[96];
        snprintf(err, sizeof(err), "EOS_Connect_CreateDeviceId failed (code=%d)", (int)info->ResultCode);
        Fail(err);
        return;
    }
    StartDeviceIdLogin();
}

bool LoadEosApi(const std::string& sdkPath) {
    if (!refix::pe::IsGenuineEosSdkA(sdkPath.c_str())) {
        Fail("Invalid or ReFix EOS SDK DLL path");
        return false;
    }
    g_eos.dll = LoadLibraryA(sdkPath.c_str());
    if (!g_eos.dll) {
        Fail("Failed to load EOS SDK DLL");
        return false;
    }
    auto bind = [&](auto& fn, const char* name) -> bool {
        fn = reinterpret_cast<std::decay_t<decltype(fn)>>(GetProcAddress(g_eos.dll, name));
        return fn != nullptr;
    };
    bool ok = bind(g_eos.Initialize, "EOS_Initialize") &&
              bind(g_eos.Shutdown, "EOS_Shutdown") &&
              bind(g_eos.PlatformCreate, "EOS_Platform_Create") &&
              bind(g_eos.PlatformRelease, "EOS_Platform_Release") &&
              bind(g_eos.PlatformTick, "EOS_Platform_Tick") &&
              bind(g_eos.GetConnect, "EOS_Platform_GetConnectInterface") &&
              bind(g_eos.GetLobby, "EOS_Platform_GetLobbyInterface") &&
              bind(g_eos.GetP2P, "EOS_Platform_GetP2PInterface") &&
              bind(g_eos.CreateDeviceId, "EOS_Connect_CreateDeviceId") &&
              bind(g_eos.Login, "EOS_Connect_Login") &&
              bind(g_eos.CreateUser, "EOS_Connect_CreateUser") &&
              bind(g_eos.PuidToString, "EOS_ProductUserId_ToString") &&
              bind(g_eos.CreateLobbySearch, "EOS_Lobby_CreateLobbySearch") &&
              bind(g_eos.LobbySearchRelease, "EOS_LobbySearch_Release") &&
              bind(g_eos.SearchSetMaxResults, "EOS_LobbySearch_SetMaxResults") &&
              bind(g_eos.SearchSetParameter, "EOS_LobbySearch_SetParameter") &&
              bind(g_eos.SearchFind, "EOS_LobbySearch_Find") &&
              bind(g_eos.SearchGetCount, "EOS_LobbySearch_GetSearchResultCount") &&
              bind(g_eos.SearchCopyResult, "EOS_LobbySearch_CopySearchResultByIndex") &&
              bind(g_eos.DetailsRelease, "EOS_LobbyDetails_Release") &&
              bind(g_eos.DetailsCopyInfo, "EOS_LobbyDetails_CopyInfo") &&
              bind(g_eos.DetailsInfoRelease, "EOS_LobbyDetails_Info_Release") &&
              bind(g_eos.DetailsGetMemberCount, "EOS_LobbyDetails_GetMemberCount") &&
              bind(g_eos.DetailsGetMemberByIndex, "EOS_LobbyDetails_GetMemberByIndex") &&
              bind(g_eos.CreateLobby, "EOS_Lobby_CreateLobby") &&
              bind(g_eos.JoinLobby, "EOS_Lobby_JoinLobby") &&
              bind(g_eos.LeaveLobby, "EOS_Lobby_LeaveLobby") &&
              bind(g_eos.CopyLobbyDetailsHandle, "EOS_Lobby_CopyLobbyDetailsHandle") &&
              bind(g_eos.AddNotifyMemberStatus, "EOS_Lobby_AddNotifyLobbyMemberStatusReceived") &&
              bind(g_eos.P2PSetRelayControl, "EOS_P2P_SetRelayControl") &&
              bind(g_eos.P2PAddNotifyConnReq, "EOS_P2P_AddNotifyPeerConnectionRequest") &&
              bind(g_eos.P2PAcceptConn, "EOS_P2P_AcceptConnection") &&
              bind(g_eos.P2PSendPacket, "EOS_P2P_SendPacket") &&
              bind(g_eos.P2PGetNextSize, "EOS_P2P_GetNextReceivedPacketSize") &&
              bind(g_eos.P2PReceivePacket, "EOS_P2P_ReceivePacket");
    if (!ok) {
        Fail("EOS SDK DLL is missing required Connect/Lobby/P2P exports");
        return false;
    }
    return true;
}

void HandleConfigPacket(proto::Reader& r) {
    if (g_gotConfig) return;
    uint64_t tok = r.U64();
    if (!r.ok || tok != g_token) return;

    std::string sdkPath = r.Str16();
    std::string productId = r.Str16();
    std::string sandboxId = r.Str16();
    std::string deploymentId = r.Str16();
    std::string clientId = r.Str16();
    std::string clientSecret = r.Str16();
    g_bucket = r.Str16();
    g_displayName = r.Str16();
    if (!r.ok || sdkPath.empty() || productId.empty() || sandboxId.empty() ||
        deploymentId.empty() || clientId.empty() || clientSecret.empty()) {
        if (!clientSecret.empty()) SecureZeroMemory(clientSecret.data(), clientSecret.size());
        Fail("Incomplete BYO EOS tunnel configuration");
        return;
    }
    if (g_bucket.empty()) g_bucket = "rfx_default";

    g_gotConfig = true;
    g_step = proto::kStepLoadingSdk;
    PushState();

    if (!LoadEosApi(sdkPath)) {
        SecureZeroMemory(clientSecret.data(), clientSecret.size());
        return;
    }

    EOS_InitializeOptions initOpts{};
    initOpts.ApiVersion = EOS_INITIALIZE_API_LATEST;
    initOpts.ProductName = "ReFixOnline";
    initOpts.ProductVersion = "1.0";
    EOS_EResult ires = g_eos.Initialize(&initOpts);
    if (ires != EOS_EResult::EOS_Success && ires != EOS_EResult::EOS_AlreadyConfigured) {
        SecureZeroMemory(clientSecret.data(), clientSecret.size());
        Fail("EOS_Initialize failed");
        return;
    }

    EOS_Platform_Options pOpts{};
    pOpts.ApiVersion = EOS_PLATFORM_OPTIONS_API_LATEST;
    pOpts.ProductId = productId.c_str();
    pOpts.SandboxId = sandboxId.c_str();
    pOpts.DeploymentId = deploymentId.c_str();
    pOpts.ClientCredentials.ClientId = clientId.c_str();
    pOpts.ClientCredentials.ClientSecret = clientSecret.c_str();
    pOpts.Flags = EOS_PF_DISABLE_OVERLAY;

    g_platform = g_eos.PlatformCreate(&pOpts);
    // Wipe ClientSecret immediately after EOS_Platform_Create consumes it.
    SecureZeroMemory(clientSecret.data(), clientSecret.size());
    clientSecret.clear();

    if (!g_platform) {
        Fail("EOS_Platform_Create returned null");
        return;
    }

    g_connect = g_eos.GetConnect(g_platform);
    g_lobby = g_eos.GetLobby(g_platform);
    g_p2p = g_eos.GetP2P(g_platform);
    if (!g_connect || !g_lobby || !g_p2p) {
        Fail("EOS Platform missing Connect/Lobby/P2P interface");
        return;
    }

    g_step = proto::kStepLoggingIn;
    PushState();

    EOS_Connect_CreateDeviceIdOptions dOpts{};
    dOpts.ApiVersion = EOS_CONNECT_CREATEDEVICEID_API_LATEST;
    dOpts.DeviceModel = "PC";
    g_eos.CreateDeviceId(g_connect, &dOpts, nullptr, OnCreateDeviceIdCb);
}

void SendToPeer(uint64_t peerId, const uint8_t* data, size_t len) {
    if (!g_p2p || !g_localPuid || !data || len == 0) return;
    auto it = g_peers.find(peerId);
    if (it == g_peers.end() || !it->second.puid) return;

    std::vector<std::vector<uint8_t>> frags;
    const uint32_t msgId = g_nextMsgId++;
    if (!frag::Fragment(msgId, data, len, frags)) return;

    EOS_P2P_SocketId sockId{};
    sockId.ApiVersion = EOS_P2P_SOCKETID_API_LATEST;
    strcpy_s(sockId.SocketName, sizeof(sockId.SocketName), kTunnelSocketName);

    for (const auto& pkt : frags) {
        EOS_P2P_SendPacketOptions sOpts{};
        sOpts.ApiVersion = EOS_P2P_SENDPACKET_API_LATEST;
        sOpts.LocalUserId = g_localPuid;
        sOpts.RemoteUserId = it->second.puid;
        sOpts.SocketId = &sockId;
        sOpts.Channel = kTunnelChannel;
        sOpts.DataLengthBytes = static_cast<uint32_t>(pkt.size());
        sOpts.Data = pkt.data();
        sOpts.bAllowDelayedDelivery = EOS_TRUE;
        sOpts.Reliability = EOS_EPacketReliability::EOS_PR_UnreliableUnordered;
        sOpts.bDisableAutoAcceptConnection = EOS_FALSE;
        g_eos.P2PSendPacket(g_p2p, &sOpts);
    }
}

void PumpIncomingP2P() {
    if (!g_p2p || !g_localPuid) return;
    uint8_t rawBuf[EOS_P2P_MAX_PACKET_SIZE + 16];
    const ULONGLONG now = GetTickCount64();

    for (int iter = 0; iter < 128; ++iter) {
        EOS_P2P_GetNextReceivedPacketSizeOptions szOpts{};
        szOpts.ApiVersion = EOS_P2P_GETNEXTRECEIVEDPACKETSIZE_API_LATEST;
        szOpts.LocalUserId = g_localPuid;
        szOpts.RequestedChannel = &kTunnelChannel;
        uint32_t nextSize = 0;
        if (g_eos.P2PGetNextSize(g_p2p, &szOpts, &nextSize) != EOS_EResult::EOS_Success || nextSize == 0) {
            break;
        }
        if (nextSize > sizeof(rawBuf)) nextSize = sizeof(rawBuf);

        EOS_P2P_ReceivePacketOptions rOpts{};
        rOpts.ApiVersion = EOS_P2P_RECEIVEPACKET_API_LATEST;
        rOpts.LocalUserId = g_localPuid;
        rOpts.MaxDataSizeBytes = sizeof(rawBuf);
        rOpts.RequestedChannel = &kTunnelChannel;

        EOS_ProductUserId peer = nullptr;
        EOS_P2P_SocketId sockId{};
        uint8_t ch = 0;
        uint32_t written = 0;
        if (g_eos.P2PReceivePacket(g_p2p, &rOpts, &peer, &sockId, &ch, rawBuf, &written) != EOS_EResult::EOS_Success) {
            break;
        }
        if (!peer || written == 0) continue;
        std::string remoteStr = PuidToStr(peer);
        uint64_t peerId = frag::Fnv1a64Peer(remoteStr.c_str());
        if (g_peers.find(peerId) == g_peers.end()) {
            RefreshLobbyMembers();
            if (g_peers.find(peerId) == g_peers.end()) continue;
        }

        std::vector<uint8_t> complete;
        if (g_reassembler.Feed(peerId, rawBuf, written, now, complete) && !complete.empty()) {
            proto::Writer w(proto::kMessage);
            w.U64(peerId);
            w.Raw(complete.data(), complete.size());
            SendIpc(w.buf);
        }
    }
}

void PumpIpc() {
    static uint8_t buf[proto::kMaxIpcPacket];
    for (int i = 0; i < 64; ++i) {
        sockaddr_in from{};
        int fromLen = sizeof(from);
        int n = recvfrom(g_sock, reinterpret_cast<char*>(buf), sizeof(buf), 0,
                         reinterpret_cast<sockaddr*>(&from), &fromLen);
        if (n <= 0) break;
        if (from.sin_addr.s_addr != htonl(INADDR_LOOPBACK) || from.sin_port != g_gameAddr.sin_port) continue;

        proto::Reader r(buf, static_cast<size_t>(n));
        uint8_t type = r.U8();
        if (!r.ok) continue;

        switch (type) {
        case proto::kConfig:
            HandleConfigPacket(r);
            SecureZeroMemory(buf, static_cast<size_t>(n));
            break;
        case proto::kSend: {
            uint64_t toPeerId = r.U64();
            if (r.ok && r.Left() > 0) SendToPeer(toPeerId, r.p, r.Left());
            break;
        }
        case proto::kBroadcast: {
            if (r.Left() > 0) {
                for (const auto& kv : g_peers) {
                    SendToPeer(kv.first, r.p, r.Left());
                }
            }
            break;
        }
        case proto::kQuit: {
            uint64_t tok = r.U64();
            if (r.ok && tok == g_token) g_quit = true;
            break;
        }
        default:
            break;
        }
    }
}

} // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    SetEnvironmentVariableW(L"REFIX_HELPER_PROCESS", L"1");
    SetEnvironmentVariableW(L"REFIX_NO_BOOTSTRAP", L"1");
    SetEnvironmentVariableW(L"REFIX_NO_OVERLAY", L"1");

    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv || argc < 4) {
        if (argv) LocalFree(argv);
        return 2;
    }
    const uint16_t gamePort = static_cast<uint16_t>(_wtoi(argv[1]));
    g_token = _wcstoui64(argv[2], nullptr, 16);
    const DWORD parentPid = static_cast<DWORD>(_wtoi(argv[3]));
    LocalFree(argv);

    if (!gamePort || !g_token) return 3;

    g_parentProc = parentPid ? OpenProcess(SYNCHRONIZE, FALSE, parentPid) : nullptr;

    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return 4;

    g_sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (g_sock == INVALID_SOCKET) {
        WSACleanup();
        return 5;
    }
    sockaddr_in local{};
    local.sin_family = AF_INET;
    local.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    local.sin_port = 0;
    if (bind(g_sock, reinterpret_cast<sockaddr*>(&local), sizeof(local)) != 0) {
        closesocket(g_sock);
        WSACleanup();
        return 6;
    }
    u_long nonblock = 1;
    ioctlsocket(g_sock, FIONBIO, &nonblock);

    g_gameAddr = {};
    g_gameAddr.sin_family = AF_INET;
    g_gameAddr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    g_gameAddr.sin_port = htons(gamePort);

    {
        proto::Writer w(proto::kHello);
        w.U64(g_token);
        SendIpc(w.buf);
    }

    const ULONGLONG helloDeadline = GetTickCount64() + 10000;
    while (!g_quit.load()) {
        if (g_parentProc && WaitForSingleObject(g_parentProc, 0) == WAIT_OBJECT_0) break;
        if (!g_gotConfig && GetTickCount64() > helloDeadline) break;

        PumpIpc();
        if (g_platform && g_eos.PlatformTick) {
            g_eos.PlatformTick(g_platform);
        }
        PumpIncomingP2P();

        const ULONGLONG now = GetTickCount64();
        if (g_localPuid && g_nextSearchMs != 0 && now >= g_nextSearchMs) {
            g_nextSearchMs = 0;
            StartLobbySearch();
        }
        if (g_localPuid && !g_activeLobbyId.empty() && (now - g_lastPeerSyncMs) >= kPeerSyncMs) {
            g_lastPeerSyncMs = now;
            RefreshLobbyMembers();
        }
        Sleep(2);
    }

    if (g_lobby && g_localPuid && !g_activeLobbyId.empty() && g_eos.LeaveLobby) {
        EOS_Lobby_LeaveLobbyOptions lOpts{};
        lOpts.ApiVersion = EOS_LOBBY_LEAVELOBBY_API_LATEST;
        lOpts.LocalUserId = g_localPuid;
        lOpts.LobbyId = g_activeLobbyId.c_str();
        g_eos.LeaveLobby(g_lobby, &lOpts, nullptr, nullptr);
        if (g_platform && g_eos.PlatformTick) {
            for (int i = 0; i < 10; ++i) { g_eos.PlatformTick(g_platform); Sleep(10); }
        }
    }
    if (g_pendingJoinDetails && g_eos.DetailsRelease) {
        g_eos.DetailsRelease(g_pendingJoinDetails);
        g_pendingJoinDetails = nullptr;
    }
    if (g_platform && g_eos.PlatformRelease) g_eos.PlatformRelease(g_platform);
    if (g_eos.Shutdown) g_eos.Shutdown();
    if (g_parentProc) CloseHandle(g_parentProc);
    closesocket(g_sock);
    WSACleanup();
    return 0;
}
