#if REFIX_STEAM_LINK
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <windows.h>
#include <bcrypt.h>

#include "eos_tunnel.h"
#include "eos_host_proto.h"

#include <atomic>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "bcrypt.lib")

extern void ReFixLog(const char* fmt, ...);

namespace refix::eostunnel {
namespace {

constexpr const wchar_t* kHostExe = L"refix_eoshost64.exe";
constexpr DWORD kHelloTimeoutMs = 12000;
constexpr DWORD kQuitWaitMs = 4000;

std::mutex g_mu;
std::mutex g_enableMu;
HANDLE g_thread = nullptr;
std::atomic<HANDLE> g_activeProc{ nullptr };
std::atomic<bool> g_wanted{ false };
std::atomic<State> g_state{ State::Off };
std::atomic<uint32_t> g_peerCount{ 0 };
std::atomic<uint64_t> g_localPeerId{ 0 };
std::string g_lastError;

std::mutex g_ipcMu;
SOCKET g_ipc = INVALID_SOCKET;
sockaddr_in g_hostAddr{};
std::atomic<bool> g_hostKnown{ false };
std::atomic<uint64_t> g_token{ 0 };

Config g_pendingCfg;
std::vector<uint64_t> g_peerIds;
MessageCb g_onMessage = nullptr;
PeersCb g_onPeers = nullptr;
PumpCb g_onPump = nullptr;

std::wstring ModuleDir() {
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&Enable), &self);
    wchar_t path[MAX_PATH] = {};
    GetModuleFileNameW(self, path, MAX_PATH);
    std::wstring dir = path;
    size_t pos = dir.find_last_of(L"\\/");
    return (pos != std::wstring::npos) ? dir.substr(0, pos + 1) : L".\\";
}

uint64_t RandomToken() {
    uint64_t tok = 0;
    if (BCryptGenRandom(nullptr, reinterpret_cast<PUCHAR>(&tok), sizeof(tok), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0 || tok == 0) {
        tok = (static_cast<uint64_t>(GetTickCount64()) << 32) ^ static_cast<uint64_t>(GetCurrentProcessId()) ^ 0xA5A55A5A3C3CC3C3ULL;
    }
    return tok ? tok : 1ULL;
}

void WipeConfig(Config& c) {
    if (!c.clientSecret.empty()) {
        SecureZeroMemory(c.clientSecret.data(), c.clientSecret.size());
        c.clientSecret.clear();
    }
}

void SetError(const std::string& e) {
    {
        std::lock_guard<std::mutex> lock(g_mu);
        g_lastError = e;
    }
    ReFixLog("[EosTunnel] %s", e.c_str());
}

void SendToHost(const std::vector<uint8_t>& buf) {
    if (buf.empty()) return;
    std::lock_guard<std::mutex> lock(g_ipcMu);
    if (g_ipc == INVALID_SOCKET || !g_hostKnown.load(std::memory_order_acquire)) return;
    sendto(g_ipc, reinterpret_cast<const char*>(buf.data()), static_cast<int>(buf.size()), 0,
           reinterpret_cast<const sockaddr*>(&g_hostAddr), sizeof(g_hostAddr));
}

void HandleHostPacket(const uint8_t* data, size_t len, const sockaddr_in& from, Config& cfg) {
    proto::Reader r(data, len);
    uint8_t type = r.U8();
    if (!r.ok) return;

    switch (type) {
    case proto::kHello: {
        uint64_t tok = r.U64();
        const uint64_t expectedTok = g_token.load(std::memory_order_acquire);
        if (!r.ok || tok != expectedTok) return;
        {
            std::lock_guard<std::mutex> lock(g_ipcMu);
            g_hostAddr = from;
            g_hostKnown.store(true, std::memory_order_release);
        }

        proto::Writer w(proto::kConfig);
        w.U64(expectedTok);
        w.Str16(cfg.sdkPath);
        w.Str16(cfg.productId);
        w.Str16(cfg.sandboxId);
        w.Str16(cfg.deploymentId);
        w.Str16(cfg.clientId);
        w.Str16(cfg.clientSecret);
        w.Str16(cfg.bucketKey);
        w.Str16(cfg.displayName);
        SendToHost(w.buf);
        w.Wipe();
        WipeConfig(cfg);
        break;
    }
    case proto::kState: {
        uint8_t step = r.U8();
        uint64_t selfPid = r.U64();
        uint16_t peers = r.U16();
        std::string err = r.Str16();
        if (!r.ok) break;
        g_localPeerId.store(selfPid, std::memory_order_release);
        g_peerCount.store(peers, std::memory_order_release);
        if (step == proto::kStepOnline) {
            g_state.store(State::Online, std::memory_order_release);
            std::lock_guard<std::mutex> lock(g_mu);
            g_lastError.clear();
        } else if (step == proto::kStepFailed) {
            SetError(err.empty() ? "BYO EOS tunnel failed" : err);
            g_state.store(State::Failed, std::memory_order_release);
        } else {
            g_state.store(State::Starting, std::memory_order_release);
        }
        break;
    }
    case proto::kPeers: {
        uint16_t count = r.U16();
        std::vector<uint64_t> ids;
        ids.reserve(count);
        for (uint16_t i = 0; i < count && r.ok; ++i) {
            uint64_t pid = r.U64();
            std::string puidStr = r.Str16();
            (void)puidStr;
            if (pid != 0) ids.push_back(pid);
        }
        if (!r.ok) break;
        g_peerCount.store(static_cast<uint32_t>(ids.size()), std::memory_order_release);
        PeersCb cb = nullptr;
        {
            std::lock_guard<std::mutex> lock(g_mu);
            g_peerIds = ids;
            cb = g_onPeers;
        }
        if (cb) cb(ids);
        break;
    }
    case proto::kMessage: {
        uint64_t fromPeer = r.U64();
        if (!r.ok || r.Left() == 0) break;
        MessageCb cb = nullptr;
        {
            std::lock_guard<std::mutex> lock(g_mu);
            cb = g_onMessage;
        }
        if (cb) cb(fromPeer, r.p, r.Left());
        break;
    }
    case proto::kLog: {
        std::string line = r.Str16();
        if (r.ok && !line.empty()) ReFixLog("[EosHost] %s", line.c_str());
        break;
    }
    default:
        break;
    }
}

DWORD WINAPI TunnelThreadProc(LPVOID) {
    Config cfg;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        cfg = g_pendingCfg;
        WipeConfig(g_pendingCfg);
        g_lastError.clear();
    }

    const std::wstring dir = ModuleDir();
    std::wstring exe = dir + kHostExe;
    if (GetFileAttributesW(exe.c_str()) == INVALID_FILE_ATTRIBUTES) exe = dir + L"ReFix\\" + kHostExe;
    if (GetFileAttributesW(exe.c_str()) == INVALID_FILE_ATTRIBUTES) {
        WipeConfig(cfg);
        SetError("refix_eoshost64.exe not found");
        g_state.store(State::Failed, std::memory_order_release);
        return 1;
    }

    WSADATA wsa{};
    WSAStartup(MAKEWORD(2, 2), &wsa);

    SOCKET sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock == INVALID_SOCKET) {
        WipeConfig(cfg);
        SetError("Failed to create loopback IPC socket");
        g_state.store(State::Failed, std::memory_order_release);
        return 1;
    }
    sockaddr_in local{};
    local.sin_family = AF_INET;
    local.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    local.sin_port = 0;
    if (bind(sock, reinterpret_cast<sockaddr*>(&local), sizeof(local)) != 0) {
        closesocket(sock);
        WipeConfig(cfg);
        SetError("Failed to bind loopback IPC socket");
        g_state.store(State::Failed, std::memory_order_release);
        return 1;
    }
    sockaddr_in bound{};
    int boundLen = sizeof(bound);
    getsockname(sock, reinterpret_cast<sockaddr*>(&bound), &boundLen);
    const uint16_t port = ntohs(bound.sin_port);
    u_long nonblock = 1;
    ioctlsocket(sock, FIONBIO, &nonblock);

    const uint64_t tok = RandomToken();
    g_token.store(tok, std::memory_order_release);
    {
        std::lock_guard<std::mutex> lock(g_ipcMu);
        g_ipc = sock;
        g_hostKnown.store(false, std::memory_order_release);
    }

    wchar_t tail[96];
    swprintf_s(tail, L" %u %016llx %lu", (unsigned)port,
               (unsigned long long)tok, (unsigned long)GetCurrentProcessId());
    std::wstring cmd = L"\"" + exe + L"\"" + tail;

    STARTUPINFOW si{ sizeof(si) };
    PROCESS_INFORMATION pi{};
    const std::wstring workDir = dir.substr(0, dir.size() - 1);
    const DWORD flags = CREATE_NO_WINDOW;
    BOOL ok = CreateProcessW(exe.c_str(), &cmd[0], nullptr, nullptr, FALSE,
                             flags | CREATE_BREAKAWAY_FROM_JOB, nullptr, workDir.c_str(), &si, &pi);
    if (!ok) {
        ok = CreateProcessW(exe.c_str(), &cmd[0], nullptr, nullptr, FALSE,
                            flags, nullptr, workDir.c_str(), &si, &pi);
    }
    if (!ok) {
        {
            std::lock_guard<std::mutex> lock(g_ipcMu);
            g_ipc = INVALID_SOCKET;
            g_hostKnown.store(false, std::memory_order_release);
        }
        closesocket(sock);
        WipeConfig(cfg);
        SetError("Failed to start refix_eoshost64.exe");
        g_state.store(State::Failed, std::memory_order_release);
        return 1;
    }
    CloseHandle(pi.hThread);
    g_activeProc.store(pi.hProcess, std::memory_order_release);

    const ULONGLONG helloDeadline = GetTickCount64() + kHelloTimeoutMs;
    static uint8_t buf[proto::kMaxIpcPacket];

    while (g_wanted.load(std::memory_order_acquire)) {
        if (WaitForSingleObject(pi.hProcess, 0) == WAIT_OBJECT_0) {
            if (g_state.load(std::memory_order_acquire) != State::Failed) {
                SetError("refix_eoshost64.exe exited unexpectedly");
                g_state.store(State::Failed, std::memory_order_release);
            }
            break;
        }
        if (!g_hostKnown.load(std::memory_order_acquire) && GetTickCount64() > helloDeadline) {
            SetError("Timed out waiting for refix_eoshost64.exe handshake");
            g_state.store(State::Failed, std::memory_order_release);
            break;
        }

        for (int i = 0; i < 64; ++i) {
            sockaddr_in from{};
            int fromLen = sizeof(from);
            int n = recvfrom(sock, reinterpret_cast<char*>(buf), sizeof(buf), 0,
                             reinterpret_cast<sockaddr*>(&from), &fromLen);
            if (n <= 0) break;
            if (from.sin_addr.s_addr != htonl(INADDR_LOOPBACK)) continue;
            bool portMismatch = false;
            {
                std::lock_guard<std::mutex> lock(g_ipcMu);
                if (g_hostKnown.load(std::memory_order_acquire) && from.sin_port != g_hostAddr.sin_port) {
                    portMismatch = true;
                }
            }
            if (portMismatch) continue;
            HandleHostPacket(buf, static_cast<size_t>(n), from, cfg);
        }
        PumpCb pumpCb = nullptr;
        {
            std::lock_guard<std::mutex> lock(g_mu);
            pumpCb = g_onPump;
        }
        if (pumpCb) pumpCb();
        Sleep(2);
    }

    WipeConfig(cfg);
    if (g_hostKnown.load(std::memory_order_acquire)) {
        proto::Writer q(proto::kQuit);
        q.U64(g_token.load(std::memory_order_acquire));
        SendToHost(q.buf);
    }
    if (WaitForSingleObject(pi.hProcess, kQuitWaitMs) != WAIT_OBJECT_0) {
        TerminateProcess(pi.hProcess, 0);
        WaitForSingleObject(pi.hProcess, 1000);
    }
    {
        HANDLE expected = pi.hProcess;
        g_activeProc.compare_exchange_strong(expected, nullptr, std::memory_order_acq_rel);
    }
    CloseHandle(pi.hProcess);

    {
        std::lock_guard<std::mutex> lock(g_ipcMu);
        g_hostKnown.store(false, std::memory_order_release);
        g_ipc = INVALID_SOCKET;
    }
    closesocket(sock);
    g_peerCount.store(0, std::memory_order_release);
    g_localPeerId.store(0, std::memory_order_release);
    {
        PeersCb cb = nullptr;
        {
            std::lock_guard<std::mutex> lock(g_mu);
            g_peerIds.clear();
            cb = g_onPeers;
        }
        if (cb) cb({});
    }
    if (!g_wanted.load(std::memory_order_acquire)) {
        g_state.store(State::Off, std::memory_order_release);
    }
    return 0;
}

} // namespace

void SetCallbacks(MessageCb onMessage, PeersCb onPeers, PumpCb onPump) {
    std::lock_guard<std::mutex> lock(g_mu);
    g_onMessage = onMessage;
    g_onPeers = onPeers;
    g_onPump = onPump;
}

void Enable(const Config& cfg) {
    std::lock_guard<std::mutex> lock(g_enableMu);
    if (g_thread && WaitForSingleObject(g_thread, 0) == WAIT_TIMEOUT) return;
    if (g_thread) { CloseHandle(g_thread); g_thread = nullptr; }

    {
        std::lock_guard<std::mutex> mlock(g_mu);
        g_pendingCfg = cfg;
        g_lastError.clear();
    }
    g_wanted.store(true, std::memory_order_release);
    g_state.store(State::Starting, std::memory_order_release);
    g_thread = CreateThread(nullptr, 0, TunnelThreadProc, nullptr, 0, nullptr);
    if (!g_thread) {
        std::lock_guard<std::mutex> mlock(g_mu);
        WipeConfig(g_pendingCfg);
        g_state.store(State::Failed, std::memory_order_release);
    }
}

void Disable() {
    std::lock_guard<std::mutex> lock(g_enableMu);
    g_wanted.store(false, std::memory_order_release);
    if (g_thread) {
        WaitForSingleObject(g_thread, kQuitWaitMs + 2000);
        CloseHandle(g_thread);
        g_thread = nullptr;
    }
    g_state.store(State::Off, std::memory_order_release);
}

void ForceTerminateOnExit() {
    HANDLE h = g_activeProc.exchange(nullptr, std::memory_order_acq_rel);
    if (h) TerminateProcess(h, 0);
}

State GetState() { return g_state.load(std::memory_order_acquire); }

std::string LastError() {
    std::lock_guard<std::mutex> lock(g_mu);
    return g_lastError;
}

uint32_t PeerCount() { return g_peerCount.load(std::memory_order_acquire); }
uint64_t LocalPeerId() { return g_localPeerId.load(std::memory_order_acquire); }

bool SendRaw(uint64_t toPeerId, const uint8_t* data, size_t len) {
    if (!toPeerId || !data || len == 0 || len > proto::kMaxIpcPacket - 16) return false;
    if (!g_hostKnown.load(std::memory_order_acquire)) return false;
    proto::Writer w(proto::kSend);
    w.U64(toPeerId);
    w.Raw(data, len);
    SendToHost(w.buf);
    return true;
}

void BroadcastRaw(const uint8_t* data, size_t len) {
    if (!data || len == 0 || len > proto::kMaxIpcPacket - 16) return;
    if (!g_hostKnown.load(std::memory_order_acquire)) return;
    proto::Writer w(proto::kBroadcast);
    w.Raw(data, len);
    SendToHost(w.buf);
}

} // namespace refix::eostunnel
#endif // REFIX_STEAM_LINK
