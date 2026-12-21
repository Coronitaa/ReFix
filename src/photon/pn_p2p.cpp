#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include "pn_p2p.h"
#include "pn_dns.h"
#include "pn_enet.h"
#include "pn_server.h"
#include "../refix_steam_flat.h"
#include <steamnetworkingtypes.h>
#include "../steam_p2p_hook.h"
#include "../overlay/overlay_settings.h"
#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <map>
#include <set>
#include <memory>
#include <random>
#include <sstream>
#include <string>
#include <vector>
#include <mutex>

extern void ReFixLog(const char* fmt, ...);

namespace ReFixPhotonP2P {

namespace {

// Photon Cloud UDP ports per role (default and "alternative" sets of PhotonPortDefinition).
const uint16_t kNameServerPorts[] = { 5058, 27000 };
const uint16_t kMasterPorts[] = { 5055, 27001 };
const uint16_t kGamePorts[] = { 5056, 27002 };
constexpr const char* kDefaultHostSuffixes = "photonengine.io;photonengine.com;exitgames.com;partyanimalsgame.com;partyanimals.cn";
constexpr const char* kPresenceKey = "refix_photon_room";
constexpr const char* kP2PBackend = "ReFixCloud";     // canonical ecosystem token: local Photon emulator over Steam P2P
constexpr const char* kP2PBackendLegacy = "ReFixP2P"; // back-compat alias for configs written before the rename
constexpr uint8_t kHello = 0, kToHost = 1, kToClient = 2;  // Steam envelope: [kind][clientPort:2][Photon datagram]
constexpr uint8_t kHelloRequest = 0, kHelloReply = 1;      // hello: [kHello][request|reply][0][0], opens the session early
constexpr uint8_t kRoomQuery = 3, kRoomReply = 4, kLobbyAnnounce = 5;
constexpr uint64_t kSteamIdMin = 76561197960265728ull, kSteamIdMax = 76561202255233023ull;
constexpr uint64_t kRemoteKeyFlag = 1ull << 63;
constexpr int kMaxDatagram = 65536;
constexpr LONGLONG kPumpIntervalMs = 1;  // high-resolution wake-up to poll Steam between socket events
#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif
constexpr int kSteamBatch = 64;
constexpr uint8_t kForwarderNet0 = 127, kForwarderNet1 = 80;
constexpr int kRegionPingSize = 13;
constexpr uint8_t kRegionPingByte = 0x7D;

struct Listener {
    SOCKET socket;
    PnServer::Role role;
    uint16_t port;
};

struct Connection {
    std::unique_ptr<PnEnetConnection> enet;
};

// One loopback address per remote host; local Photon clients talk to it as if it were that host's GameServer.
// It listens on every GameServer port: Photon clients may swap the port the Master returned for their
// alternative one (5056 <-> 27002, e.g. R.E.P.O.), and nothing would answer on the other port.
struct Forwarder {
    std::vector<SOCKET> sockets;               // one per kGamePorts entry
    std::map<uint16_t, SOCKET> clientSocket;   // local client port -> socket it talks to
    std::map<uint16_t, sockaddr_in> clientAddr; // local client port -> actual client sockaddr_in
    std::string address; // "127.80.x.y:port" handed to the client
};

std::atomic<bool> g_started{ false };
std::atomic<bool> g_stopRequested{ false };
std::atomic<bool> g_inRoom{ false };
std::mutex g_localRoomMutex;
std::string g_localRoom;  // gameplay room hosted/joined locally, for overlay same-room status
DWORD g_localRoomAt = 0;
HANDLE g_thread = nullptr;
std::atomic<bool> g_photonActive{ false };  // true once the game actually uses Photon (hit our
                                            // loopback listeners or hosts a room); gates all background
                                            // Steam calls so non-Photon games never touch Steamworks here.
int g_channel = 9;
uint64_t g_self = 0;
std::vector<Listener> g_listeners;
WSAEVENT g_socketEvent = WSA_INVALID_EVENT; // signalled when any emulator socket is readable
HANDLE g_pumpTimer = nullptr;               // periodic 1 ms timer (high resolution when the OS offers it)
std::map<uint64_t, Connection> g_connections;   // peer key -> transport
std::map<uint64_t, Forwarder> g_forwarders;     // host SteamID -> forwarder
std::mutex g_discoveryMutex;
std::map<std::string, uint64_t> g_resolvedRooms;           // roomName -> hostSteamId
std::map<std::string, PnProto18::Table> g_remotePublicLobbies; // roomName -> properties
std::map<std::string, DWORD> g_remoteLobbySeen;                 // roomName -> last announce (GetTickCount)
// Hosts re-announce their public rooms; a room not heard of for kRemoteRoomTtlMs is dropped (host quit or crashed).
constexpr DWORD kRoomAnnounceIntervalMs = 3000, kRemoteRoomTtlMs = 10000;
// JoinLobby waits this long for peers to answer the lobby query: games such as R.E.P.O. read only the first
// GameList and disconnect, so rooms arriving later as GameListUpdate would never be listed.
constexpr DWORD kLobbyQueryWaitMs = 300;
Forwarder* ForwarderFor(uint64_t host);
void OnSteamMessage(uint64_t from, const uint8_t* data, uint32_t size);

// Tunnel diagnostics: per-peer message and byte counts, logged by the pump while they change.
struct TunnelStats {
    uint32_t sent = 0, sentBytes = 0, sentMax = 0, received = 0, receivedBytes = 0, receivedMax = 0;
    uint32_t loggedSent = 0, loggedReceived = 0;
};
std::map<uint64_t, TunnelStats> g_tunnelStats;
std::unique_ptr<PnServer::Emulator> g_emulator;
std::string g_masterAddress, g_gameAddress;
uint16_t g_gamePort = 0;
// Several game instances on one PC each run an emulator: instance k listens on 127.0.0.(1+k) and puts its
// forwarders in 127.(80+k)/16, so their fixed Photon ports and forwarder addresses never collide.
constexpr uint32_t kMaxLocalInstances = 16;
uint32_t g_instance = 0;
uint32_t g_listenIp = INADDR_LOOPBACK;

std::string GameDir() {
    char buf[MAX_PATH] = { 0 };
    GetModuleFileNameA(NULL, buf, MAX_PATH);
    std::string p(buf);
    size_t pos = p.find_last_of("\\/");
    return pos != std::string::npos ? p.substr(0, pos + 1) : ".\\";
}

std::string IniPath() {
    std::string p = GameDir() + "ReFix.ini";
    if (GetFileAttributesA(p.c_str()) != INVALID_FILE_ATTRIBUTES) return p;
    HMODULE hm = nullptr;
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCSTR)&IniPath, &hm) && hm) {
        char buf[MAX_PATH] = {};
        if (GetModuleFileNameA(hm, buf, MAX_PATH) > 0) {
            std::string dp(buf);
            size_t pos = dp.find_last_of("\\/");
            std::string cand = (pos != std::string::npos ? dp.substr(0, pos + 1) : ".\\") + "ReFix.ini";
            if (GetFileAttributesA(cand.c_str()) != INVALID_FILE_ATTRIBUTES) return cand;
        }
    }
    if (GetFileAttributesA(".\\ReFix.ini") != INVALID_FILE_ATTRIBUTES) return ".\\ReFix.ini";
    return p;
}

void Log(const char* fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf_s(buf, sizeof(buf), _TRUNCATE, fmt, ap);
    va_end(ap);
    ReFixLog("%s", buf);
}

std::vector<std::string> Split(const std::string& s, char sep) {
    std::vector<std::string> out;
    std::stringstream ss(s);
    for (std::string item; std::getline(ss, item, sep);) if (!item.empty()) out.push_back(item);
    return out;
}

sockaddr_in Loopback(uint32_t ipHostOrder, uint16_t port) {
    sockaddr_in a = {};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(ipHostOrder);
    a.sin_port = htons(port);
    return a;
}

SOCKET OpenUdp(uint32_t ipHostOrder, uint16_t port) {
    SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET) return s;
    SteamP2PHook::ExcludeSocket(s); // the legacy UDP-over-SDR layer must not reclassify emulator sockets
    sockaddr_in a = Loopback(ipHostOrder, port);
    u_long nonBlocking = 1;
    BOOL noConnReset = FALSE;
    DWORD bytes = 0;
    WSAIoctl(s, _WSAIOW(IOC_VENDOR, 12) /* SIO_UDP_CONNRESET */, &noConnReset, sizeof(noConnReset), nullptr, 0, &bytes, nullptr, nullptr);
    if (bind(s, (sockaddr*)&a, sizeof(a)) != 0 || ioctlsocket(s, FIONBIO, &nonBlocking) != 0 ||
        WSAEventSelect(s, g_socketEvent, FD_READ) != 0) {
        int error = WSAGetLastError(); // closesocket resets it; callers log it
        closesocket(s);
        WSASetLastError(error);
        return INVALID_SOCKET;
    }
    return s;
}

std::string AddressString(uint32_t ipHostOrder, uint16_t port) {
    char buf[32];
    snprintf(buf, sizeof(buf), "%u.%u.%u.%u:%u", ipHostOrder >> 24, (ipHostOrder >> 16) & 0xFF, (ipHostOrder >> 8) & 0xFF,
             ipHostOrder & 0xFF, port);
    return buf;
}

// --- Room directory ----------------------------------------------------------------------------------------

void SendHello(uint64_t steamId, uint8_t which) {
    const char hello[4] = { (char)kHello, (char)which, 0, 0 };
    ReFixSteamFlat::SendMessage(steamId, hello, sizeof(hello), g_channel, /*reliable=*/true);
}

uint64_t SteamIdPrefix(const std::string& name) {
    size_t digits = 0;
    while (digits < name.size() && isdigit((unsigned char)name[digits])) digits++;
    if (digits < 17 || digits > 20) return 0;
    uint64_t id = strtoull(name.substr(0, digits).c_str(), nullptr, 10);
    if (id >= kSteamIdMin && id <= kSteamIdMax) return id;  // "<hostSteamId>-..." names
    return ReFixSteamFlat::LobbyOwner(id);                    // lobby id as room name, also "<lobbyId>_voice_"
}

std::vector<uint64_t> KnownPeers() {
    std::set<uint64_t> peers;
    for (uint64_t id : ReFixSteamFlat::FriendSteamIDs()) {
        if (id && id != g_self) peers.insert(id);
    }
    for (uint64_t id : SteamP2PHook::GetRegisteredPeers()) {
        if (id && id != g_self) peers.insert(id);
    }
    {
        std::lock_guard<std::mutex> lock(g_discoveryMutex);
        for (const auto& [_, host] : g_resolvedRooms) {
            if (host && host != g_self) peers.insert(host);
        }
        for (const auto& [host, _] : g_forwarders) {
            if (host && host != g_self) peers.insert(host);
        }
        for (const auto& [peer, _] : g_tunnelStats) {
            if (peer && peer != g_self) peers.insert(peer);
        }
    }
    return std::vector<uint64_t>(peers.begin(), peers.end());
}

// Returns false when there is nobody to ask.
bool BroadcastLobbyQuery() {
    std::vector<uint64_t> peers = KnownPeers();
    if (peers.empty()) return false;
    const char query[4] = { (char)kLobbyAnnounce, 0, 0, 0 };
    for (uint64_t peer : peers) {
        ReFixSteamFlat::SendMessage(peer, query, sizeof(query), g_channel);
    }
    return true;
}

void BroadcastRoomAnnounce(const std::string& roomName, bool open) {
    std::vector<uint64_t> peers = KnownPeers();
    if (peers.empty()) return;
    if (open) {
        if (!g_emulator) return;
        auto local = g_emulator->LocalPublicRooms();
        const PnProto18::Raw* rawProps = local.Find(PnProto18::Str(roomName));
        if (!rawProps) return;
        std::string ann;
        ann.reserve(4 + roomName.size() + rawProps->size());
        ann.push_back((char)kLobbyAnnounce);
        ann.push_back(1);
        ann.push_back((char)(roomName.size() >> 8));
        ann.push_back((char)(roomName.size() & 0xFF));
        ann.append(roomName);
        ann.append(*rawProps);
        for (uint64_t peer : peers) {
            ReFixSteamFlat::SendMessage(peer, ann.data(), (uint32_t)ann.size(), g_channel, /*reliable=*/true);
        }
    } else {
        std::string ann;
        ann.reserve(4 + roomName.size());
        ann.push_back((char)kLobbyAnnounce);
        ann.push_back(2);
        ann.push_back((char)(roomName.size() >> 8));
        ann.push_back((char)(roomName.size() & 0xFF));
        ann.append(roomName);
        for (uint64_t peer : peers) {
            ReFixSteamFlat::SendMessage(peer, ann.data(), (uint32_t)ann.size(), g_channel, /*reliable=*/true);
        }
    }
}

std::vector<std::string> RoomVariants(const std::string& name) {
    std::vector<std::string> out;
    if (name.empty()) return out;
    out.push_back(name);
    bool isVoice = false;
    std::string base = PnServer::StripVoiceSuffix(name, &isVoice);
    if (isVoice) {
        out.push_back(base);
    } else {
        out.push_back(name + "_voice");
        out.push_back(name + "_voice_");
    }
    std::string canon = PnServer::CanonicalRoomCode(name);
    if (!canon.empty() && std::find(out.begin(), out.end(), canon) == out.end()) {
        out.push_back(canon);
    }
    return out;
}

void RegisterResolvedRoomLocked(const std::string& name, uint64_t host) {
    for (const std::string& v : RoomVariants(name)) {
        g_resolvedRooms[v] = host;
    }
}

void EraseResolvedRoomLocked(const std::string& name) {
    for (const std::string& v : RoomVariants(name)) {
        g_resolvedRooms.erase(v);
    }
}

bool HostsRoomOrVariant(const std::string& name) {
    if (!g_emulator) return false;
    for (const std::string& v : RoomVariants(name)) {
        if (g_emulator->HostsRoom(v)) return true;
    }
    return false;
}

bool LookupResolvedRoomLocked(const std::string& name, uint64_t& outHost) {
    for (const std::string& v : RoomVariants(name)) {
        auto it = g_resolvedRooms.find(v);
        if (it != g_resolvedRooms.end()) {
            outHost = it->second;
            return true;
        }
    }
    return false;
}

uint64_t ResolveHost(const std::string& name) {
    if (uint64_t id = SteamIdPrefix(name)) {
        Log("[Photon] Room '%s' hosted by %llu (name/lobby)", name.c_str(), (unsigned long long)id);
        return id;
    }
    std::string canon = PnServer::CanonicalRoomCode(name);
    {
        std::lock_guard<std::mutex> lock(g_discoveryMutex);
        if (HostsRoomOrVariant(name)) {
            Log("[Photon] Room '%s' (canon '%s') is hosted locally", name.c_str(), canon.c_str());
            return g_self;
        }
        uint64_t resolved = 0;
        if (LookupResolvedRoomLocked(name, resolved)) {
            Log("[Photon] Room '%s' resolved to %llu from cache", name.c_str(), (unsigned long long)resolved);
            return resolved;
        }
    }
    uint64_t activeLobby = ReFixSteamFlat::ActiveLobbyID();
    if (activeLobby) {
        uint64_t owner = ReFixSteamFlat::LobbyOwner(activeLobby);
        if (owner && owner != g_self) {
            Log("[Photon] Active lobby %llu owner %llu assumed host for room '%s'",
                (unsigned long long)activeLobby, (unsigned long long)owner, name.c_str());
            std::lock_guard<std::mutex> lock(g_discoveryMutex);
            RegisterResolvedRoomLocked(name, owner);
            return owner;
        }
    }
    for (const char* key : { kPresenceKey, "refix_photon_voice", "connect", "status" }) {
        for (const auto& entry : ReFixSteamFlat::FriendsWithRichPresence(key)) {
            bool match = (entry.value == name);
            if (!match && !entry.value.empty()) {
                std::string entryCanon = PnServer::CanonicalRoomCode(entry.value);
                if (!canon.empty() && !entryCanon.empty() && entryCanon == canon) {
                    match = true;
                } else if (name == entry.value + "_voice" || name == entry.value + "_voice_" ||
                    entry.value == name + "_voice" || entry.value == name + "_voice_" ||
                    entry.value.find(name) != std::string::npos ||
                    (!canon.empty() && entry.value.find(canon) != std::string::npos)) {
                    match = true;
                }
            }
            if (match) {
                Log("[Photon] Room '%s' found in friend %llu presence ('%s' = '%s')",
                    name.c_str(), (unsigned long long)entry.steamID, key, entry.value.c_str());
                std::lock_guard<std::mutex> lock(g_discoveryMutex);
                RegisterResolvedRoomLocked(name, entry.steamID);
                return entry.steamID;
            }
        }
    }
    std::vector<uint64_t> targets = KnownPeers();
    if (!targets.empty()) {
        Log("[Photon] Broadcasting P2P room query for '%s' to %zu candidate peer(s)", name.c_str(), targets.size());
        static std::atomic<uint16_t> s_querySeq{ 1 };
        uint16_t qid = s_querySeq.fetch_add(1);
        std::string query;
        query.push_back((char)kRoomQuery);
        query.push_back(0);
        query.push_back((char)(qid >> 8));
        query.push_back((char)(qid & 0xFF));
        query.append(name);
        for (uint64_t peer : targets) {
            ReFixSteamFlat::SendMessage(peer, query.data(), (uint32_t)query.size(), g_channel, /*reliable=*/true);
        }
        for (int i = 0; i < 80; i++) {
            Sleep(25);
            ReFixSteamFlat::ReceiveMessages(g_channel, kSteamBatch, OnSteamMessage);
            std::lock_guard<std::mutex> lock(g_discoveryMutex);
            uint64_t resolved = 0;
            if (LookupResolvedRoomLocked(name, resolved)) {
                Log("[Photon] P2P room query succeeded: '%s' is hosted by %llu", name.c_str(), (unsigned long long)resolved);
                return resolved;
            }
        }
    }
    Log("[Photon] Room '%s' could not be resolved to any host", name.c_str());
    return 0;
}

Forwarder* ForwarderFor(uint64_t host) {
    std::lock_guard<std::mutex> lock(g_discoveryMutex);
    auto it = g_forwarders.find(host);
    if (it != g_forwarders.end()) return &it->second;
    uint32_t index = (uint32_t)g_forwarders.size() + 1;
    uint32_t ip = (uint32_t)kForwarderNet0 << 24 | (uint32_t)(kForwarderNet1 + g_instance) << 16 | (index & 0xFFFF);
    Forwarder f;
    for (uint16_t port : kGamePorts) {
        SOCKET s = OpenUdp(ip, port);
        if (s == INVALID_SOCKET) {
            Log("[Photon] Could not open forwarder %s for host %llu (%d)", AddressString(ip, port).c_str(),
                (unsigned long long)host, WSAGetLastError());
            continue;
        }
        f.sockets.push_back(s);
        if (f.address.empty() || port == g_gamePort) f.address = AddressString(ip, port);
    }
    if (f.sockets.empty()) return nullptr;
    Log("[Photon] Host %llu reachable at %s via Steam P2P", (unsigned long long)host, f.address.c_str());
    SendHello(host, kHelloRequest); // start session setup now, in parallel with the client's own connect
    return &g_forwarders.emplace(host, f).first->second;
}

std::string GameAddress(const std::string& name) {
    uint64_t host = ResolveHost(name);
    if (!host) return "";
    if (host == g_self) return g_gameAddress;
    Forwarder* f = ForwarderFor(host);
    return f ? f->address : "";
}

std::string NewRoomName() {
    static std::mt19937 rng{ std::random_device{}() };
    char buf[64];
    snprintf(buf, sizeof(buf), "%llu-%08x", (unsigned long long)g_self, (unsigned)rng());
    return buf;
}

std::vector<std::string> JoinableRooms() {
    std::set<std::string> rooms;
    auto insertIfGameplay = [&rooms](const std::string& name) {
        if (name.empty()) return;
        bool isVoice = false;
        PnServer::StripVoiceSuffix(name, &isVoice);
        if (!isVoice) rooms.insert(name);
    };
    for (const auto& entry : ReFixSteamFlat::FriendsWithRichPresence(kPresenceKey)) insertIfGameplay(entry.value);
    for (const auto& entry : ReFixSteamFlat::FriendsWithRichPresence("connect")) insertIfGameplay(entry.value);
    {
        std::lock_guard<std::mutex> lock(g_discoveryMutex);
        for (const auto& [name, _] : g_remotePublicLobbies) insertIfGameplay(name);
        for (const auto& [name, _] : g_resolvedRooms) insertIfGameplay(name);
    }
    return std::vector<std::string>(rooms.begin(), rooms.end());
}

void RoomJoined(const std::string& name, bool open) {
    // Guests must advertise the room too: the overlay detects "same room"
    // from refix_photon_room presence, which only the host set before.
    bool isVoice = false;
    PnServer::StripVoiceSuffix(name, &isVoice);
    if (!isVoice) {
        bool suppressClose = false;
        {
            std::lock_guard<std::mutex> lock(g_localRoomMutex);
            if (open) { g_localRoom = name; g_localRoomAt = GetTickCount(); }
            else if (g_localRoom == name && GetTickCount() - g_localRoomAt < 15000) suppressClose = true;
            else if (g_localRoom == name) g_localRoom.clear();
        }
        if (!suppressClose) ReFixSteamFlat::SetRichPresence(kPresenceKey, open ? name : std::string());
        Log("[Photon] RoomJoined presence '%s' open=%d", name.c_str(), (int)open);
    }
}

void RoomHosted(const std::string& name, bool open) {
    if (open) g_photonActive.store(true, std::memory_order_relaxed);
    bool isVoice = false;
    PnServer::StripVoiceSuffix(name, &isVoice);
    if (!isVoice) {
        bool suppressClose = false;
        {
            std::lock_guard<std::mutex> lock(g_localRoomMutex);
            if (open) { g_localRoom = name; g_localRoomAt = GetTickCount(); }
            else if (g_localRoom == name && GetTickCount() - g_localRoomAt < 15000) suppressClose = true;
            else if (g_localRoom == name) g_localRoom.clear();
        }
        if (!suppressClose) ReFixSteamFlat::SetRichPresence(kPresenceKey, open ? name : std::string());
    } else {
        ReFixSteamFlat::SetRichPresence("refix_photon_voice", open ? name : std::string());
    }
    {
        std::lock_guard<std::mutex> lock(g_discoveryMutex);
        if (open) {
            RegisterResolvedRoomLocked(name, g_self);
        } else {
            EraseResolvedRoomLocked(name);
        }
    }
    BroadcastRoomAnnounce(name, open);
}

// --- Connections -------------------------------------------------------------------------------------------

uint64_t LocalKey(size_t listenerIndex, const sockaddr_in& from) {
    return (uint64_t)listenerIndex << 48 | (uint64_t)ntohl(from.sin_addr.s_addr) << 16 | ntohs(from.sin_port);
}

uint64_t RemoteKey(uint64_t steamId, uint16_t clientPort) {
    return kRemoteKeyFlag | (steamId & 0xFFFFFFFFull) << 16 | clientPort;
}

Connection& Connect(uint64_t key, PnServer::Role role, const std::string& userId, PnEnetConnection::SendFn send) {
    auto it = g_connections.find(key);
    if (it != g_connections.end()) return it->second;
    Connection& c = g_connections[key];
    c.enet = std::make_unique<PnEnetConnection>(
        (int16_t)(g_connections.size() & 0x7FFF), std::move(send),
        [key](const std::string& m, bool reliable, uint8_t channel) { g_emulator->OnMessage(key, m, reliable, channel); });
    PnEnetConnection* enet = c.enet.get();
    g_emulator->OnConnect(key, role, userId,
                          [enet](const std::string& m, bool reliable, uint8_t channel) { enet->SendPayload(m, reliable, channel); });
    return c;
}


void CountTunnel(uint32_t& messages, uint32_t& bytes, uint32_t& largest, size_t size) {
    messages++;
    bytes += (uint32_t)size;
    if (size > largest) largest = (uint32_t)size;
}

void LogTunnelStats(DWORD now) {
    constexpr DWORD kIntervalMs = 5000;
    static DWORD s_last = 0;
    if (now - s_last < kIntervalMs) return;
    s_last = now;
    for (auto& [peer, st] : g_tunnelStats) {
        if (st.sent == st.loggedSent && st.received == st.loggedReceived) continue;
        st.loggedSent = st.sent;
        st.loggedReceived = st.received;
        Log("[Photon] Steam tunnel %llu: sent %u (%u bytes, largest %u), received %u (%u bytes, largest %u)",
            (unsigned long long)peer, st.sent, st.sentBytes, st.sentMax, st.received, st.receivedBytes, st.receivedMax);
        ReFixSteamFlat::SessionStatus ss;
        if (ReFixSteamFlat::SessionInfo(peer, ss))
            Log("[Photon] Steam session %llu: state %d, %s, ping %d ms, quality %.2f, send queue %lld us "
                "(pending %d unreliable / %d reliable bytes, rate %d B/s)", (unsigned long long)peer, ss.state,
                ss.relayed ? "RELAYED" : "direct", ss.pingMs, ss.qualityLocal, (long long)ss.queueTimeUs,
                ss.pendingUnreliable, ss.pendingReliable, ss.sendRate);
    }
}

bool IsReliableENet(const char* data, size_t size) {
    if (size < 12) return false;
    const uint8_t* p = reinterpret_cast<const uint8_t*>(data);
    uint8_t flags = p[2];
    uint8_t count = p[3];
    size_t offset = 12 + (flags == 204 ? 4 : 0);
    while (count-- > 0 && offset + 12 <= size) {
        uint8_t cmdType = p[offset];
        uint8_t cmdFlags = p[offset + 2];
        int32_t cmdSize = (int32_t)((uint32_t)p[offset + 4] << 24 | (uint32_t)p[offset + 5] << 16 |
                                    (uint32_t)p[offset + 6] << 8 | (uint32_t)p[offset + 7]);
        if (cmdType == 2 || cmdType == 3 || cmdType == 4 || cmdType == 6 || cmdType == 8 ||
            cmdType == 14 || (cmdFlags & 1)) {
            return true;
        }
        if (cmdSize <= 0) break;
        offset += cmdSize;
    }
    return false;
}

void SendSteam(uint64_t steamId, uint8_t kind, uint16_t clientPort, const char* data, size_t size) {
    std::string envelope{ (char)kind, (char)(clientPort >> 8), (char)clientPort };
    envelope.append(data, size);
    // kToHost/kToClient carry ENet datagrams which already run ENet reliability and ARQ;
    // wrapping them in a second LanTransport ARQ layer causes packet-storm retransmissions (EResult 25) over Steam P2P.
    bool reliable = (kind != kToHost && kind != kToClient);
    bool sent = ReFixSteamFlat::SendMessage(steamId, envelope.data(), (uint32_t)envelope.size(), g_channel, reliable);
    {
        std::lock_guard<std::mutex> lock(g_discoveryMutex);
        TunnelStats& stats = g_tunnelStats[steamId];
        if (sent) CountTunnel(stats.sent, stats.sentBytes, stats.sentMax, size);
    }
    // Tunnel diagnostics: the first packet to each peer and every failed send (rate-limited per peer).
    static std::map<uint64_t, uint32_t> s_sent, s_failed;
    uint32_t& count = sent ? s_sent[steamId] : s_failed[steamId];
    if (count++ == 0 || (!sent && count % 100 == 0))
        Log("[Photon] Steam P2P %s to %llu (%s, %zu bytes, %u so far)", sent ? "first send" : "SEND FAILED",
            (unsigned long long)steamId, kind == kToHost ? "to host" : "to client", size, count);
}

// Periodic directory upkeep: re-announces this host's public rooms and drops remote rooms that went silent.
void RefreshRoomDirectory(DWORD now) {
    static DWORD s_lastAnnounce = 0;
    if (now - s_lastAnnounce < kRoomAnnounceIntervalMs) return;
    s_lastAnnounce = now;
    for (const auto& entry : g_emulator->LocalPublicRooms().entries) {
        std::string name;
        if (PnProto18::AsString(entry.first, name)) BroadcastRoomAnnounce(name, true);
    }
    std::vector<std::string> expired;
    {
        std::lock_guard<std::mutex> lock(g_discoveryMutex);
        for (auto it = g_remoteLobbySeen.begin(); it != g_remoteLobbySeen.end();) {
            if (now - it->second < kRemoteRoomTtlMs) { ++it; continue; }
            expired.push_back(it->first);
            g_remotePublicLobbies.erase(it->first);
            it = g_remoteLobbySeen.erase(it);
        }
    }
    for (const std::string& name : expired) {
        Log("[Photon] Remote public room '%s' expired (no announce for %u ms)", name.c_str(), kRemoteRoomTtlMs);
        g_emulator->PublishLobbyRoom(name, nullptr);
    }
}

// Region ping (Photon.Realtime.PhotonPing): 12 x 0x7D + ping id, answered by echoing it.
bool IsRegionPing(const char* data, int size) {
    if (size != kRegionPingSize) return false;
    for (int i = 0; i < kRegionPingSize - 1; i++) if ((uint8_t)data[i] != kRegionPingByte) return false;
    return true;
}

void OnListenerDatagram(size_t index, const sockaddr_in& from, const char* data, int size) {
    const Listener& l = g_listeners[index];
    g_photonActive.store(true, std::memory_order_relaxed); // the game is speaking Photon to us
    SOCKET s = l.socket;
    if (IsRegionPing(data, size)) {
        sendto(s, data, size, 0, (const sockaddr*)&from, sizeof(from));
        return;
    }
    Connection& c = Connect(LocalKey(index, from), l.role, std::to_string(g_self), [s, from](const std::string& d) {
        sendto(s, d.data(), (int)d.size(), 0, (const sockaddr*)&from, sizeof(from));
    });
    c.enet->OnDatagram((const uint8_t*)data, (size_t)size, GetTickCount());
}

void OnSteamMessage(uint64_t from, const uint8_t* data, uint32_t size) {
    if (size < 4) return;
    if (data[0] == kHello) {
        if (data[1] == kHelloRequest) SendHello(from, kHelloReply); // open the reverse direction as well
        Log("[Photon] Steam P2P hello %s from %llu", data[1] == kHelloRequest ? "request" : "reply", (unsigned long long)from);
        return;
    }
    if (data[0] == kRoomQuery) {
        if (size < 4) return;
        uint8_t flags = data[1];
        uint16_t queryId = (uint16_t)((data[2] << 8) | data[3]);
        std::string roomName((const char*)data + 4, size - 4);
        bool hosted = HostsRoomOrVariant(roomName);
        if (hosted) {
            Log("[Photon] Responding to room query for '%s' from %llu", roomName.c_str(), (unsigned long long)from);
            std::string reply;
            reply.push_back((char)kRoomReply);
            reply.push_back(0);
            reply.push_back((char)(queryId >> 8));
            reply.push_back((char)(queryId & 0xFF));
            uint16_t port = g_gamePort ? g_gamePort : 27002;
            reply.push_back((char)(port >> 8));
            reply.push_back((char)(port & 0xFF));
            reply.append(roomName);
            ReFixSteamFlat::SendMessage(from, reply.data(), (uint32_t)reply.size(), g_channel, /*reliable=*/true);
        }
        return;
    }
    if (data[0] == kRoomReply) {
        if (size < 6) return;
        uint8_t flags = data[1];
        uint16_t queryId = (uint16_t)((data[2] << 8) | data[3]);
        uint16_t gamePort = (uint16_t)((data[4] << 8) | data[5]);
        std::string roomName((const char*)data + 6, size - 6);
        Log("[Photon] Discovered host %llu for room '%s' (port %u) via P2P query", (unsigned long long)from, roomName.c_str(), gamePort);
        {
            std::lock_guard<std::mutex> lock(g_discoveryMutex);
            RegisterResolvedRoomLocked(roomName, from);
        }
        ForwarderFor(from);
        return;
    }
    if (data[0] == kLobbyAnnounce) {
        if (size < 4) return;
        uint8_t action = data[1];
        uint16_t nameLen = (uint16_t)((data[2] << 8) | data[3]);
        if (action == 0) {
            if (g_emulator) {
                auto localRooms = g_emulator->LocalPublicRooms();
                for (const auto& entry : localRooms.entries) {
                    std::string name;
                    PnProto18::AsString(entry.first, name);
                    const std::string& rawProps = entry.second;
                    std::string ann;
                    ann.push_back((char)kLobbyAnnounce);
                    ann.push_back(1);
                    ann.push_back((char)(name.size() >> 8));
                    ann.push_back((char)(name.size() & 0xFF));
                    ann.append(name);
                    ann.append(rawProps);
                    ReFixSteamFlat::SendMessage(from, ann.data(), (uint32_t)ann.size(), g_channel, /*reliable=*/true);
                }
            }
            return;
        }
        if (4 + nameLen > size) return;
        std::string roomName((const char*)data + 4, nameLen);
        if (action == 1) {
            std::string rawProps((const char*)data + 4 + nameLen, size - (4 + nameLen));
            PnProto18::Table props;
            if (PnProto18::AsTable(rawProps, props)) {
                bool isNew;
                {
                    std::lock_guard<std::mutex> lock(g_discoveryMutex);
                    isNew = g_remotePublicLobbies.count(roomName) == 0;
                    g_remotePublicLobbies[roomName] = props;
                    g_remoteLobbySeen[roomName] = GetTickCount();
                    RegisterResolvedRoomLocked(roomName, from);
                }
                if (isNew) Log("[Photon] Stored remote public room '%s' from host %llu", roomName.c_str(), (unsigned long long)from);
                if (g_emulator && !g_emulator->HostsRoom(roomName)) g_emulator->PublishLobbyRoom(roomName, &props);
            }
        } else if (action == 2) {
            {
                std::lock_guard<std::mutex> lock(g_discoveryMutex);
                g_remotePublicLobbies.erase(roomName);
                g_remoteLobbySeen.erase(roomName);
            }
            Log("[Photon] Removed remote public room '%s'", roomName.c_str());
            if (g_emulator) g_emulator->PublishLobbyRoom(roomName, nullptr);
        }
        return;
    }
    static std::set<uint64_t> s_seen;
    if (s_seen.insert(from).second)
        Log("[Photon] Steam P2P first message from %llu (%s)", (unsigned long long)from, data[0] == kToHost ? "to host" : "to client");
    {
        std::lock_guard<std::mutex> lock(g_discoveryMutex);
        TunnelStats& stats = g_tunnelStats[from];
        CountTunnel(stats.received, stats.receivedBytes, stats.receivedMax, size - 3);
    }
    uint16_t port = (uint16_t)(data[1] << 8 | data[2]);
    if (data[0] == kToHost) {
        std::string peerUid = (from == g_self) ? (std::to_string(from) + "#" + std::to_string(port)) : std::to_string(from);
        Connection& c = Connect(RemoteKey(from, port), PnServer::Role::Game, peerUid, [from, port](const std::string& d) {
            SendSteam(from, kToClient, port, d.data(), d.size());
        });
        c.enet->OnDatagram(data + 3, size - 3, GetTickCount());
    } else if (data[0] == kToClient) {
        SOCKET s = INVALID_SOCKET;
        sockaddr_in client = Loopback(g_listenIp, port);
        {
            std::lock_guard<std::mutex> lock(g_discoveryMutex);
            auto it = g_forwarders.find(from);
            if (it == g_forwarders.end() || it->second.sockets.empty()) return;
            auto cs = it->second.clientSocket.find(port);
            s = cs != it->second.clientSocket.end() ? cs->second : it->second.sockets[0];
            auto ca = it->second.clientAddr.find(port);
            if (ca != it->second.clientAddr.end()) {
                client = ca->second;
            }
        }
        if (s != INVALID_SOCKET) {
            sendto(s, (const char*)data + 3, (int)size - 3, 0, (const sockaddr*)&client, sizeof(client));
        }
    }
}

// Reads every pending datagram of a non-blocking socket.
template <typename Handler>
void Drain(SOCKET s, char* buf, Handler&& onDatagram) {
    for (;;) {
        sockaddr_in from = {};
        int len = sizeof(from);
        int n = recvfrom(s, buf, kMaxDatagram, 0, (sockaddr*)&from, &len);
        if (n <= 0) break;
        onDatagram(from, n);
    }
}

// Sleeps until a socket is readable or the pump timer fires. A select/Sleep timeout is rounded up to the system
// timer tick (~15.6 ms), which delayed every Steam message by up to a tick on each hop.
void WaitForWork() {
    HANDLE handles[2] = { g_socketEvent, g_pumpTimer };
    DWORD count = g_pumpTimer ? 2 : 1;
    WaitForMultipleObjects(count, handles, FALSE, g_pumpTimer ? INFINITE : (DWORD)kPumpIntervalMs);
}

void Pump() {
    static char buf[kMaxDatagram];
    WSAResetEvent(g_socketEvent); // before draining: anything arriving later signals it again
    for (size_t i = 0; i < g_listeners.size(); i++)
        Drain(g_listeners[i].socket, buf, [&](const sockaddr_in& from, int n) { OnListenerDatagram(i, from, buf, n); });
    for (auto& [host, f] : g_forwarders) {
        for (SOCKET s : f.sockets) {
            uint64_t peer = host;
            Drain(s, buf, [&, peer, s](const sockaddr_in& from, int n) {
                f.clientSocket[ntohs(from.sin_port)] = s;
                f.clientAddr[ntohs(from.sin_port)] = from;
                SendSteam(peer, kToHost, ntohs(from.sin_port), buf, (size_t)n);
            });
        }
    }
    if (g_photonActive.load(std::memory_order_relaxed)) { // only poll Steam once Photon is actually in use
        while (ReFixSteamFlat::ReceiveMessages(g_channel, kSteamBatch, OnSteamMessage) == kSteamBatch) {}
    }

    DWORD now = GetTickCount();
    g_emulator->Tick(now);
    LogTunnelStats(now);
    if (g_photonActive.load(std::memory_order_relaxed)) RefreshRoomDirectory(now);
    for (auto it = g_connections.begin(); it != g_connections.end();) {
        it->second.enet->Tick(now);
        if (it->second.enet->IsClosed()) {
            g_emulator->OnDisconnect(it->first);
            it = g_connections.erase(it);
        } else {
            ++it;
        }
    }
    g_inRoom.store((g_emulator && g_emulator->HasActiveRooms()) || !g_forwarders.empty(), std::memory_order_relaxed);
    // Incoming P2P sessions are accepted reactively: Steam posts SteamNetworkingMessagesSessionRequest_t
    // (callback 1251), handled on the game's own thread in steam_proxy via ReFixSteamFlat::OnSessionRequestCallback.
    // We must NOT enumerate the Steam friends list from this background pump thread: doing so races the game's
    // own Steam calls (e.g. the Steam auth burst during Photon room creation) and crashes inside the Valve DLL.
    WaitForWork();
}

void ConfigureSteamNetworking() {
    std::string ini = IniPath();
    ReFixSteamFlat::NetworkingConfig config;
    // Direct routes (LAN and STUN/public addresses) besides SDR: SNS picks the faster one, so nearby players stop
    // bouncing through a Valve relay. DirectConnections = 0 keeps Steam's default.
    if (GetPrivateProfileIntA("Photon", "DirectConnections", 1, ini.c_str()))
        config.iceEnable = k_nSteamNetworkingConfig_P2P_Transport_ICE_Enable_Private |
                           k_nSteamNetworkingConfig_P2P_Transport_ICE_Enable_Public;
    // The host forwards every player's traffic (voice included); Steam's default rate cap queues it up.
    config.sendRateMin = GetPrivateProfileIntA("Photon", "SendRateMinKB", 256, ini.c_str()) * 1024;
    config.sendRateMax = GetPrivateProfileIntA("Photon", "SendRateMaxKB", 4096, ini.c_str()) * 1024;
    // Photon clients give up after ~10 s; let the Steam session itself ride out a host's unstable link longer.
    config.timeoutInitialMs = GetPrivateProfileIntA("Photon", "SessionConnectTimeoutMs", 20000, ini.c_str());
    config.timeoutConnectedMs = GetPrivateProfileIntA("Photon", "SessionTimeoutMs", 30000, ini.c_str());
    while (!g_stopRequested.load(std::memory_order_relaxed) && !ReFixSteamFlat::ConfigureNetworking(config)) Sleep(50);
}

void StartPumpTimer() {
    g_pumpTimer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    bool highResolution = g_pumpTimer != nullptr;
    if (!g_pumpTimer) g_pumpTimer = CreateWaitableTimerExW(nullptr, nullptr, 0, TIMER_ALL_ACCESS); // pre-1803 Windows
    LARGE_INTEGER due;
    due.QuadPart = -kPumpIntervalMs * 10000; // relative, 100 ns units
    if (g_pumpTimer && !SetWaitableTimer(g_pumpTimer, &due, (LONG)kPumpIntervalMs, nullptr, nullptr, FALSE)) {
        CloseHandle(g_pumpTimer);
        g_pumpTimer = nullptr;
    }
    Log("[Photon] Pump timer: %s", !g_pumpTimer ? "none (timer tick)" : highResolution ? "high resolution 1 ms" : "1 ms (timer tick)");
}

DWORD WINAPI Thread(LPVOID) {
    while (!g_stopRequested.load(std::memory_order_relaxed) && !(g_self = ReFixSteamFlat::LocalSteamID())) Sleep(50); // wait for Steam
    if (g_stopRequested.load(std::memory_order_relaxed)) return 0;
    PnServer::Environment env;
    env.localUserId = std::to_string(g_self);
    env.masterAddress = g_masterAddress;
    env.localGameAddress = g_gameAddress;
    env.gameAddress = GameAddress;
    env.newRoomName = NewRoomName;
    env.joinableRooms = JoinableRooms;
    env.roomHosted = RoomHosted;
    env.roomJoined = RoomJoined;
    env.roomLeft = [] {
        // Some clients JoinLobby right after JoinGame (PEAK: 12 ms later) while
        // staying in the room; only a later lobby return means the player left.
        {
            std::lock_guard<std::mutex> lock(g_localRoomMutex);
            if (!g_localRoom.empty() && GetTickCount() - g_localRoomAt < 15000) return;
        }
        std::string room;
        {
            std::lock_guard<std::mutex> lock(g_localRoomMutex);
            room = g_localRoom;
            g_localRoom.clear();
        }
        if (!room.empty()) {
            ReFixSteamFlat::SetRichPresence(kPresenceKey, std::string());
            Log("[Photon] RoomLeft presence cleared ('%s')", room.c_str());
        }
    };
    env.peerRttMs = [](uint64_t peerKey) -> int32_t {
        auto it = g_connections.find(peerKey);
        return (it != g_connections.end() && it->second.enet) ? it->second.enet->RttMs() : 1;
    };
    env.publicLobbies = []() {
        if (BroadcastLobbyQuery()) {
            // Runs on the pump thread: collect the answers here (they are applied by OnSteamMessage).
            for (DWORD start = GetTickCount(); GetTickCount() - start < kLobbyQueryWaitMs;) {
                Sleep(10);
                while (ReFixSteamFlat::ReceiveMessages(g_channel, kSteamBatch, OnSteamMessage) == kSteamBatch) {}
            }
        }
        std::lock_guard<std::mutex> lock(g_discoveryMutex);
        for (const char* key : { kPresenceKey, "connect" }) {
            for (const auto& entry : ReFixSteamFlat::FriendsWithRichPresence(key)) {
                if (entry.value.empty()) continue;
                RegisterResolvedRoomLocked(entry.value, entry.steamID);
                if (g_remotePublicLobbies.find(entry.value) == g_remotePublicLobbies.end()) {
                    PnProto18::Table props;
                    props.Set(PnProto18::Byte(255), PnProto18::Byte(8));
                    props.Set(PnProto18::Byte(253), PnProto18::Bool(true));
                    props.Set(PnProto18::Byte(254), PnProto18::Bool(true));
                    props.Set(PnProto18::Byte(252), PnProto18::Byte(1));
                    g_remotePublicLobbies[entry.value] = props;
                }
                g_remoteLobbySeen[entry.value] = GetTickCount();
            }
        }
        return g_remotePublicLobbies;
    };
    env.friendRooms = []() {
        std::map<std::string, std::string> out;
        for (uint64_t peer : KnownPeers()) out[std::to_string(peer)] = "";
        for (const char* key : { kPresenceKey, "connect" }) {
            for (const auto& entry : ReFixSteamFlat::FriendsWithRichPresence(key)) {
                if (!entry.value.empty()) out[std::to_string(entry.steamID)] = entry.value;
            }
        }
        std::lock_guard<std::mutex> lock(g_discoveryMutex);
        for (const auto& [room, host] : g_resolvedRooms) {
            if (host && host != g_self) out[std::to_string(host)] = room;
        }
        return out;
    };
    env.startFusionShared = [] {
        char exe[MAX_PATH] = { 0 };
        GetModuleFileNameA(NULL, exe, MAX_PATH);
        std::string stem(exe);
        size_t dot = stem.find_last_of('.');
        if (dot != std::string::npos) stem.resize(dot);
        std::string managed = stem + "_Data\\Managed";
        if (GetFileAttributesA((managed + "\\Fusion.Runtime.dll").c_str()) == INVALID_FILE_ATTRIBUTES) managed.clear();
        return PnShared::StartProcess(GameDir() + "ReFix\\FusionShared\\ReFixFusionShared.exe",
                                      GameDir() + "ReFixFusionShared.log", Log, managed);
    };
    env.log = Log;
    g_emulator = std::make_unique<PnServer::Emulator>(env);
    ConfigureSteamNetworking();
    StartPumpTimer();
    // Start watching friends' room presence now, so the presence cache (refreshed on the game thread) is warm by
    // the time a join needs it; a cold cache made the first join of a code-named room fail ("not found").
    ReFixSteamFlat::FriendsWithRichPresence(kPresenceKey);
    ReFixSteamFlat::FriendsWithRichPresence("refix_photon_voice");
    Log("[Photon] P2P emulator ready (self %llu, master %s, game %s, Steam channel %d)", (unsigned long long)g_self,
        g_masterAddress.c_str(), g_gameAddress.c_str(), g_channel);
    while (!g_stopRequested.load(std::memory_order_relaxed)) Pump();
    return 0;
}

bool OpenListeners(const uint16_t* ports, size_t count, PnServer::Role role, std::string* firstAddress) {
    bool any = false;
    for (size_t i = 0; i < count; i++) {
        SOCKET s = OpenUdp(g_listenIp, ports[i]);
        if (s == INVALID_SOCKET) {
            Log("[Photon] Port %s unavailable (%d)", AddressString(g_listenIp, ports[i]).c_str(), WSAGetLastError());
            continue;
        }
        any = true;
        g_listeners.push_back({ s, role, ports[i] });
        if (firstAddress && firstAddress->empty()) *firstAddress = AddressString(g_listenIp, ports[i]);
        if (role == PnServer::Role::Game && !g_gamePort) g_gamePort = ports[i];
    }
    return any;
}

void CloseListeners() {
    for (const Listener& l : g_listeners) closesocket(l.socket);
    g_listeners.clear();
    g_masterAddress.clear();
    g_gameAddress.clear();
    g_gamePort = 0;
}

// Takes the first loopback address where every role gets a port (another instance of the game on this PC
// already holds 127.0.0.1).
bool OpenAllListeners() {
    for (g_instance = 0; g_instance < kMaxLocalInstances; g_instance++) {
        g_listenIp = INADDR_LOOPBACK + g_instance;
        bool ns = OpenListeners(kNameServerPorts, _countof(kNameServerPorts), PnServer::Role::NameServer, nullptr);
        bool master = OpenListeners(kMasterPorts, _countof(kMasterPorts), PnServer::Role::Master, &g_masterAddress);
        bool game = OpenListeners(kGamePorts, _countof(kGamePorts), PnServer::Role::Game, &g_gameAddress);
        if (ns && master && game) return true;
        CloseListeners();
    }
    return false;
}

bool g_localEmulatorActive = false;

#if REFIX_LAN_EDITION
bool FileExists(const std::string& path) {
    DWORD attr = GetFileAttributesA(path.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
}

bool FileContains(const std::string& path, const std::vector<std::string>& needles) {
    HANDLE f = CreateFileA(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    constexpr DWORD kChunk = 1 << 20;
    size_t overlap = 0;
    for (const auto& n : needles) overlap = (std::max)(overlap, n.size());
    std::string window;
    std::vector<char> buf(kChunk);
    bool found = false;
    for (DWORD got = 0; !found && ReadFile(f, buf.data(), kChunk, &got, nullptr) && got;) {
        window.append(buf.data(), got);
        for (const auto& n : needles) if (window.find(n) != std::string::npos) { found = true; break; }
        if (window.size() > overlap) window.erase(0, window.size() - overlap);
    }
    CloseHandle(f);
    return found;
}

// ReFix LAN has no Photon Cloud (internet is blocked), so a game with a Photon stack gets the emulator even when
// ReFix.ini has no [Photon] Backend (a copied or hand-made install). Mono: the Photon/Fusion assemblies;
// IL2CPP: their type names in global-metadata.dat.
bool DetectPhotonStack() {
    char exe[MAX_PATH] = { 0 };
    GetModuleFileNameA(NULL, exe, MAX_PATH);
    std::string stem(exe);
    size_t dot = stem.find_last_of('.');
    if (dot != std::string::npos) stem.resize(dot);
    const std::string data = stem + "_Data\\";
    for (const char* dll : { "Photon3Unity3D.dll", "PhotonRealtime.dll", "Photon.Realtime.dll", "PhotonClient.dll", "Fusion.Runtime.dll", "PhotonUnityNetworking.dll", "PhotonDeterministic.dll" })
        if (FileExists(data + "Managed\\" + dll)) return true;
    return FileContains(data + "il2cpp_data\\Metadata\\global-metadata.dat",
                        { "ExitGames.Client.Photon", "Photon.Realtime", "Fusion.NetworkRunner", "Photon.Deterministic" });
}
#endif

} // namespace

void Initialize() {
    if (g_started.exchange(true)) return;
    g_stopRequested.store(false, std::memory_order_relaxed);
    if (refix::overlay::settings::IsOfficialServersActive()) {
        Log("[Photon] Official servers enabled; local Photon emulator off (OfficialPhoton)");
        return;
    }
    std::string ini = IniPath();
    char backend[64] = { 0 };
    // Off unless ReFix.ini selects it: deploy_helper writes Backend=ReFixCloud only for games where it detected
    // a Photon stack, so other games never get the emulator's DNS hooks and loopback listeners.
    const char* defaultBackend = "OfficialPhoton";
#if REFIX_LAN_EDITION
    GetPrivateProfileStringA("Photon", "Backend", "", backend, sizeof(backend), ini.c_str());
    if (!backend[0] && DetectPhotonStack()) {
        defaultBackend = kP2PBackend;
        Log("[Photon] Photon stack detected and no [Photon] Backend in ReFix.ini: using the LAN emulator");
    }
#endif
    GetPrivateProfileStringA("Photon", "Backend", defaultBackend, backend, sizeof(backend), ini.c_str());
    if (_stricmp(backend, kP2PBackend) != 0 && _stricmp(backend, kP2PBackendLegacy) != 0) {
        Log("[Photon] Backend '%s' selected in ReFix.ini; local Photon emulator off (real/self-hosted Photon)", backend);
        return;
    }
    char suffixes[512] = { 0 };
    GetPrivateProfileStringA("Photon", "HostSuffixes", kDefaultHostSuffixes, suffixes, sizeof(suffixes), ini.c_str());
    g_channel = GetPrivateProfileIntA("Photon", "SteamChannel", 9, ini.c_str());

    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
    g_socketEvent = WSACreateEvent();
    if (!OpenAllListeners()) {
        Log("[Photon] Emulator ports unavailable; Photon P2P disabled");
        return;
    }
    const std::string listenAddress = AddressString(g_listenIp, 0);
    PnDns::Install(Split(suffixes, ';'), listenAddress.substr(0, listenAddress.find(':')));
    g_localEmulatorActive = true;
    if (g_instance) Log("[Photon] Another instance holds 127.0.0.1: this one listens on %s", g_masterAddress.c_str());
    g_thread = CreateThread(nullptr, 0, Thread, nullptr, 0, nullptr);
}

void Shutdown() {
    if (!g_started.exchange(false)) return;
    g_localEmulatorActive = false;
    g_stopRequested.store(true, std::memory_order_relaxed);
    if (g_socketEvent != WSA_INVALID_EVENT) WSASetEvent(g_socketEvent);
    bool joined = true;
    if (g_thread) {
        joined = (WaitForSingleObject(g_thread, 2000) == WAIT_OBJECT_0);
        CloseHandle(g_thread);
        g_thread = nullptr;
    }
    if (joined) {
        if (g_pumpTimer) {
            CancelWaitableTimer(g_pumpTimer);
            CloseHandle(g_pumpTimer);
            g_pumpTimer = nullptr;
        }
        CloseListeners();
        for (auto& [_, f] : g_forwarders) {
            for (SOCKET s : f.sockets) closesocket(s);
        }
        g_forwarders.clear();
        g_connections.clear();
        g_emulator.reset();
        if (g_socketEvent != WSA_INVALID_EVENT) {
            WSACloseEvent(g_socketEvent);
            g_socketEvent = WSA_INVALID_EVENT;
        }
    }
}

void RegisterRoomHost(const std::string& roomName, uint64_t hostSteamID) {
    if (roomName.empty() || !hostSteamID) return;
    std::lock_guard<std::mutex> lock(g_discoveryMutex);
    RegisterResolvedRoomLocked(roomName, hostSteamID);
    Log("[Photon] RegisterRoomHost: '%s' mapped to host %llu", roomName.c_str(), (unsigned long long)hostSteamID);
}

bool InRoom() {
    return g_started.load(std::memory_order_relaxed) && g_inRoom.load(std::memory_order_relaxed);
}

bool IsActive() {
    return g_localEmulatorActive;
}

std::string LocalRoom() {
    std::lock_guard<std::mutex> lock(g_localRoomMutex);
    return g_localRoom;
}

bool PeerInLocalRoom(uint64_t steamId) {
    const std::string local = LocalRoom();
    if (local.empty() || !steamId) return false;
    // Overlay calls this per row per frame: cache the presence snapshot briefly.
    static std::mutex cacheMutex;
    static DWORD cacheAt = 0;
    static std::string cacheRoom;
    static std::map<uint64_t, bool> cache;
    const DWORD now = GetTickCount();
    {
        std::lock_guard<std::mutex> lock(cacheMutex);
        if (cacheRoom == local && now - cacheAt < 300) {
            auto it = cache.find(steamId);
            if (it != cache.end()) return it->second;
        }
    }
    const std::string canon = PnServer::CanonicalRoomCode(local);
    bool same = false;
    for (const auto& entry : ReFixSteamFlat::FriendsWithRichPresence(kPresenceKey)) {
        if (entry.steamID != steamId || entry.value.empty()) continue;
        if (entry.value == local) { same = true; break; }
        const std::string entryCanon = PnServer::CanonicalRoomCode(entry.value);
        same = !canon.empty() && entryCanon == canon;
        break;
    }
    {
        std::lock_guard<std::mutex> lock(cacheMutex);
        if (cacheRoom != local || now - cacheAt >= 300) { cache.clear(); cacheRoom = local; cacheAt = now; }
        cache[steamId] = same;
    }
    return same;
}

} // namespace ReFixPhotonP2P
