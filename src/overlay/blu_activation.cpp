// See blu_activation.h.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "blu_activation.h"
#include "blu_keys.h"
#include "blu_license.h"
#include "mini_json.h"

#include <windows.h>
#include <winhttp.h>
#include <atomic>
#include <ctime>
#include <thread>

namespace refix::overlay::blu {
namespace {

constexpr int kTimeoutMs = 15000;
constexpr size_t kMaxReply = 4096;

std::atomic<bool> g_busy{false}, g_done{false};
std::atomic<Error> g_result{Error::None};
std::atomic<Error> g_dropped{Error::None};
std::atomic<long long> g_lastTry{0};   // unix seconds of the last background renewal

// HTTPS POST to the BLU server, certificate checked by Windows, no redirects, no cookies, no identifying agent.
bool Post(const std::string& body, std::string& reply) {
    HINTERNET s = WinHttpOpen(L"ReFix", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s) return false;
    WinHttpSetTimeouts(s, kTimeoutMs, kTimeoutMs, kTimeoutMs, kTimeoutMs);
    HINTERNET c = WinHttpConnect(s, kApiHost, INTERNET_DEFAULT_HTTPS_PORT, 0);
    HINTERNET q = c ? WinHttpOpenRequest(c, L"POST", L"/activate", nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                         WINHTTP_FLAG_SECURE) : nullptr;
    bool ok = false;
    if (q) {
        DWORD off = WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_REDIRECTS;
        WinHttpSetOption(q, WINHTTP_OPTION_DISABLE_FEATURE, &off, sizeof(off));
        ok = WinHttpSendRequest(q, L"Content-Type: application/json\r\n", (DWORD)-1L, (LPVOID)body.data(), (DWORD)body.size(),
                                (DWORD)body.size(), 0) && WinHttpReceiveResponse(q, nullptr);
        for (DWORD avail = 0; ok && WinHttpQueryDataAvailable(q, &avail) && avail;) {
            if (reply.size() + avail > kMaxReply) { ok = false; break; }
            const size_t at = reply.size();
            reply.resize(at + avail);
            DWORD got = 0;
            ok = WinHttpReadData(q, &reply[at], avail, &got) != FALSE;
            reply.resize(at + got);
        }
    }
    if (q) WinHttpCloseHandle(q);
    if (c) WinHttpCloseHandle(c);
    WinHttpCloseHandle(s);
    return ok;
}

Error Activate(const std::string& code, bool refresh) {
    const std::string device = DeviceTag(code);
    if (device.empty()) return Error::Server;
    std::string reply;
    if (!Post(ActivationBody(code, device, refresh), reply)) return Error::Network;
    const auto doc = json::Parse(reply);
    const std::string token = doc.Str("token"), error = doc.Str("error");
    if (!token.empty()) return Save(code, token, (int)doc.Num("slots_used")) ? Error::None : Error::Server;
    if (error == "unknown") return Error::UnknownCode;
    if (error == "slot_lost") return Error::SlotLost;
    if (error == "expired") return Error::Expired;
    if (error == "revoked") return Error::Revoked;
    return Error::Server;
}

// `silent`: a background renewal; it reports nothing, but drops a licence the server no longer recognises.
bool Start(const std::string& code, bool silent) {
    if (g_busy.exchange(true)) return false;
    g_done = false;
    // Keeps the DLL loaded while the thread runs.
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, reinterpret_cast<LPCWSTR>(&Post), &self);
    std::thread([code, silent, self] {
        const Error e = Activate(code, silent);
        if (silent) {
            if (e == Error::SlotLost) MarkSlotLost();   // the token keeps working until its own end
            else if (e == Error::UnknownCode || e == Error::Revoked || e == Error::Expired) { g_dropped = e; Remove(); }   // gone at once, no restart
            else if (e == Error::None) g_dropped = Error::None;
        } else {
            g_result = e;
            g_done = true;
        }
        g_busy = false;
        if (self) FreeLibraryAndExitThread(self, 0);
    }).detach();
    return true;
}

} // namespace

bool BeginActivation(const std::string& typed) {
    const std::string code = NormalizeCode(typed);
    if (code.empty()) {
        if (g_busy.exchange(true)) return false;
        g_result = Error::BadCode;
        g_done = true;
        g_busy = false;
        return true;
    }
    return Start(code, false);
}

void AutoRefresh() {
    const std::string code = SavedCode();
    const Status st = State();
    // Expired token with a live membership is renewed too; offline, the old token keeps working until token_exp.
    if (code.empty() || (st != Status::Active && st != Status::Expired)) return;
    g_lastTry = (long long)time(nullptr);
    Start(code, true);   // own thread: neither the render loop nor the game's start waits for the network
}

void Tick() {
    const long long now = (long long)time(nullptr);
    if (!NeedsRefresh(now, g_lastTry) || g_busy) return;
    const std::string code = SavedCode();
    const Status st = State();
    if (code.empty() || (st != Status::Active && st != Status::Expired)) return;
    g_lastTry = now;
    Start(code, true);
}

Error DropReason() { return g_dropped; }

bool Activating() { return g_busy; }

bool PollActivation(Error& out) {
    if (!g_done.exchange(false)) return false;
    out = g_result;
    return true;
}

} // namespace refix::overlay::blu
