#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include "refix_p2p_relay.h"
#include "refix_steam_flat.h"
#include "unreal_steam_emu.h"
#include <atomic>
#include <cstdio>
#include <cstring>
#include <mutex>

extern void ReFixLog(const char* fmt, ...);

namespace ReFixP2PRelay {

namespace {

constexpr int kMaxDatagram = 65536;
constexpr int kSelectTimeoutUs = 1000;
constexpr int kMaxSteamBatch = 64;
constexpr DWORD kAcceptSweepMs = 2000;
constexpr uint8_t kMaxLoopbackOffset = 32;

std::atomic<bool> g_started{ false };
std::atomic<uint16_t> g_port{ 0 };
int g_channel = 7;
SOCKET g_socket = INVALID_SOCKET;
char g_bindIp[32] = "127.0.0.1";

std::mutex g_handlerMutex;
LocalUdpHandlerFn g_onLocalUdp = nullptr;
PeerPacketHandlerFn g_onPeerPacket = nullptr;
void* g_handlerUserData = nullptr;

void DrainLocalSocket() {
    static uint8_t buf[kMaxDatagram];
    for (;;) {
        sockaddr_in from = {};
        int fromLen = sizeof(from);
        int n = recvfrom(g_socket, reinterpret_cast<char*>(buf), sizeof(buf), 0,
                         reinterpret_cast<sockaddr*>(&from), &fromLen);
        if (n <= 0) return;

        LocalUdpHandlerFn cb = nullptr;
        void* ud = nullptr;
        {
            std::lock_guard<std::mutex> lock(g_handlerMutex);
            cb = g_onLocalUdp;
            ud = g_handlerUserData;
        }
        if (cb) {
            cb(buf, static_cast<size_t>(n), ntohl(from.sin_addr.s_addr), ntohs(from.sin_port), ud);
        }
    }
}

void HandlePeerMessage(uint64_t steamID, const uint8_t* data, uint32_t size) {
    PeerPacketHandlerFn cb = nullptr;
    void* ud = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_handlerMutex);
        cb = g_onPeerPacket;
        ud = g_handlerUserData;
    }
    if (cb && data && size > 0) {
        cb(steamID, data, size, ud);
    }
}

void DrainLanPeerPackets() {
    static uint8_t lanBuf[kMaxDatagram];
    for (int i = 0; i < kMaxSteamBatch; ++i) {
        uint32_t avail = 0;
        if (!UnrealSteamEmu::Networking_IsP2PPacketAvailable(&avail, g_channel) || avail == 0) break;
        uint32_t readLen = 0;
        uint64_t fromId = 0;
        if (!UnrealSteamEmu::Networking_ReadP2PPacket(lanBuf, sizeof(lanBuf), &readLen, &fromId, g_channel) || readLen == 0) {
            break;
        }
        HandlePeerMessage(fromId, lanBuf, readLen);
    }
}

DWORD WINAPI RelayThread(LPVOID) {
    DWORD lastSweep = 0;
    for (;;) {
        fd_set readable;
        FD_ZERO(&readable);
        FD_SET(g_socket, &readable);
        timeval timeout = { 0, kSelectTimeoutUs };
        if (select(0, &readable, nullptr, nullptr, &timeout) > 0) {
            DrainLocalSocket();
        }
        while (ReFixSteamFlat::ReceiveMessages(g_channel, kMaxSteamBatch, HandlePeerMessage) == kMaxSteamBatch) {}
        DrainLanPeerPackets();
        DWORD now = GetTickCount();
        if (now - lastSweep >= kAcceptSweepMs) {
            ReFixSteamFlat::AcceptFriendSessions();
            lastSweep = now;
        }
    }
}

bool TryBindLoopback(uint32_t ipHostOrder, uint16_t port) {
    SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET) return false;

    BOOL reportConnReset = FALSE; // a closed local proxy socket must not surface as WSAECONNRESET on recvfrom
    DWORD bytes = 0;
    WSAIoctl(s, _WSAIOW(IOC_VENDOR, 12) /* SIO_UDP_CONNRESET */, &reportConnReset, sizeof(reportConnReset),
             nullptr, 0, &bytes, nullptr, nullptr);

    sockaddr_in addr = {};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(ipHostOrder);
    addr.sin_port = htons(port);

    u_long nonBlocking = 1;
    if (bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 ||
        ioctlsocket(s, FIONBIO, &nonBlocking) != 0) {
        closesocket(s);
        return false;
    }

    sockaddr_in bound = {};
    int boundLen = sizeof(bound);
    if (getsockname(s, reinterpret_cast<sockaddr*>(&bound), &boundLen) == 0) {
        g_port.store(ntohs(bound.sin_port));
    } else {
        g_port.store(port);
    }

    std::snprintf(g_bindIp, sizeof(g_bindIp), "%u.%u.%u.%u",
                  (ipHostOrder >> 24) & 0xFFu,
                  (ipHostOrder >> 16) & 0xFFu,
                  (ipHostOrder >> 8) & 0xFFu,
                  ipHostOrder & 0xFFu);
    g_socket = s;
    return true;
}

bool OpenSocket(uint16_t preferredPort) {
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);

    // Probe 127.0.0.1..127.0.0.32 so sibling local instances can share preferredPort cleanly.
    for (uint8_t offset = 1; offset <= kMaxLoopbackOffset; ++offset) {
        uint32_t ip = (127u << 24) | static_cast<uint32_t>(offset);
        if (TryBindLoopback(ip, preferredPort)) return true;
    }
    return TryBindLoopback(INADDR_LOOPBACK, 0);
}

} // namespace

uint16_t Start(uint16_t preferredPort, int steamChannel) {
    if (g_started.exchange(true)) return g_port.load();
    g_channel = steamChannel > 0 ? steamChannel : 7;
    uint16_t port = preferredPort ? preferredPort : 27100;
    if (!OpenSocket(port)) {
        ReFixLog("[P2P-Relay] Could not bind local loopback relay socket (%d)", WSAGetLastError());
        g_started.store(false);
        return 0;
    }
    HANDLE h = CreateThread(nullptr, 0, RelayThread, nullptr, 0, nullptr);
    if (!h) {
        ReFixLog("[P2P-Relay] Could not start relay thread");
        closesocket(g_socket);
        g_socket = INVALID_SOCKET;
        g_started.store(false);
        return 0;
    }
    CloseHandle(h);
    ReFixLog("[P2P-Relay] P2P relay listening on %s:%u (channel %d)", g_bindIp, g_port.load(), g_channel);
    return g_port.load();
}

uint16_t Port() {
    return g_port.load();
}

const char* BindIp() {
    return g_bindIp;
}

void SetPacketHandler(LocalUdpHandlerFn onLocalUdp, PeerPacketHandlerFn onPeerPacket, void* userData) {
    std::lock_guard<std::mutex> lock(g_handlerMutex);
    g_onLocalUdp = onLocalUdp;
    g_onPeerPacket = onPeerPacket;
    g_handlerUserData = userData;
}

bool SendToLocalUdp(const void* data, size_t len, uint32_t targetIpHostOrder, uint16_t targetPort) {
    if (g_socket == INVALID_SOCKET || !data || len == 0 || targetPort == 0) return false;
    sockaddr_in to = {};
    to.sin_family = AF_INET;
    to.sin_addr.s_addr = htonl(targetIpHostOrder ? targetIpHostOrder : INADDR_LOOPBACK);
    to.sin_port = htons(targetPort);
    return sendto(g_socket, reinterpret_cast<const char*>(data), static_cast<int>(len), 0,
                  reinterpret_cast<const sockaddr*>(&to), sizeof(to)) >= 0;
}

bool SendToPeer(uint64_t steamId, const void* data, size_t len, bool reliable) {
    if (!steamId || !data || len == 0) return false;
    // Prefer direct ILanCore P2P when the peer is on our LAN/VPN, then Steam Spacewar SDR, then legacy LAN.
    if (UnrealSteamEmu::Networking_HasLanPeer(steamId)) {
        return UnrealSteamEmu::Networking_SendP2PPacket(
            steamId, data, static_cast<uint32_t>(len), reliable ? 2 : 0, g_channel);
    }
    if (ReFixSteamFlat::LocalSteamID() != 0 &&
        ReFixSteamFlat::SendMessage(steamId, data, static_cast<uint32_t>(len), g_channel, reliable)) {
        return true;
    }
    return UnrealSteamEmu::Networking_SendP2PPacket(
        steamId, data, static_cast<uint32_t>(len), reliable ? 2 : 0, g_channel);
}

} // namespace ReFixP2PRelay
