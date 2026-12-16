#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include "refix_local_backend.h"
#include "refix_il2cpp_scene.h"
#include "refix_p2p_relay.h"
#include "refix_steam_flat.h"
#include "unreal_steam_emu.h"
#include "overlay/save_swap.h"
#include "overlay/profile_store.h"
#include "minhook/MinHook.h"
#include <atomic>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <set>
#include <shlobj.h>
#include <string>
#include <utility>
#include <vector>

extern void ReFixLog(const char* fmt, ...);

namespace ReFixOverlay {
    std::wstring ActiveProfileId();
}

namespace refix {

namespace {

constexpr size_t kMaxHeaderBytes = 64 * 1024;
constexpr size_t kMaxBodyBytes = 8 * 1024 * 1024;
constexpr size_t kMaxLoggedBodyChars = 700;
constexpr DWORD kSocketTimeoutMs = 15000;
constexpr const char* kUnconfiguredHost = "lambda.unconfigured";
constexpr size_t kMaxUriHooks = 8;

struct HttpRequest {
    std::string method;
    std::string host;
    std::string path;
    std::string headers;
    std::string body;
};

struct HttpResponse {
    int status = 0; // 0 = close without response
    std::string body;
};

struct HandlerEntry {
    LocalHttpHandlerFn fn = nullptr;
    void* userData = nullptr;
};

std::mutex g_stateMutex;
std::atomic<uint16_t> g_httpPort{ 0 };
std::atomic<bool> g_httpStarting{ false };
std::atomic<bool> g_rewriteEmptyUrls{ false };
std::vector<std::string> g_hostFilters;
std::vector<HandlerEntry> g_httpHandlers;
std::set<std::string> g_seenHosts;
std::set<void*> g_hookedUriCodes;

typedef void* (*fn_NewUri_t)(void* str, void* method);
fn_NewUri_t g_origNewUri[kMaxUriHooks] = {};
size_t g_newUriHookCount = 0;

typedef void* (*fn_MakeInitialUrl_t)(void* targetUrl, void* localUrl, void* method);
fn_MakeInitialUrl_t g_origMakeInitialUrl = nullptr;

typedef void (*fn_UnityWebRequest_set_url_t)(void* thisPtr, void* value, void* method);
fn_UnityWebRequest_set_url_t g_origUnityWebRequestSetUrl = nullptr;
std::atomic<bool> g_uwrHooksInstalled{ false };

std::string Printable(const std::string& s) {
    if (s.size() >= 2 && (uint8_t)s[0] == 0x1F && (uint8_t)s[1] == 0x8B) {
        return "<gzip " + std::to_string(s.size()) + " bytes>";
    }
    std::string out = s.substr(0, kMaxLoggedBodyChars);
    for (char& c : out) {
        if (c == '\r' || c == '\n') c = ' ';
        else if ((uint8_t)c < 0x20) c = '.';
    }
    return s.size() > kMaxLoggedBodyChars ? out + "..." : out;
}

bool CopyUtf8(const std::string& src, char* outBuf, size_t maxLen) {
    if (!outBuf || maxLen == 0) return false;
    if (src.size() >= maxLen) {
        memcpy(outBuf, src.data(), maxLen - 1);
        outBuf[maxLen - 1] = '\0';
    } else {
        memcpy(outBuf, src.data(), src.size());
        outBuf[src.size()] = '\0';
    }
    return true;
}

std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    int needed = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string out((size_t)needed, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), &out[0], needed, nullptr, nullptr);
    return out;
}

void LogHostOnce(const std::string& host, bool redirected) {
    std::lock_guard<std::mutex> lock(g_stateMutex);
    if (g_seenHosts.insert(host).second) {
        ReFixLog("[LocalBackend] URL host '%s' %s", host.c_str(), redirected ? "-> local backend" : "left untouched");
    }
}

bool ShouldRedirectHost(const std::string& host) {
    std::lock_guard<std::mutex> lock(g_stateMutex);
    for (const auto& filter : g_hostFilters) {
        if (!filter.empty() && host.find(filter) != std::string::npos) return true;
    }
    return false;
}

// Rewrites "https://host/path?q" -> "http://127.0.0.1:<port>/host/path?q" when host matches
// any registered filter. Returns empty string if the URL should remain untouched.
std::string RewriteUrl(const std::string& url) {
    uint16_t port = g_httpPort.load();
    if (!port) return {};
    std::string base = "http://127.0.0.1:" + std::to_string(port) + "/";
    if (url.empty()) {
        return g_rewriteEmptyUrls.load() ? (base + kUnconfiguredHost + "/") : std::string();
    }
    size_t scheme = url.find("://");
    if (scheme == std::string::npos) return {};
    size_t hostStart = scheme + 3;
    size_t pathStart = url.find('/', hostStart);
    std::string host = url.substr(hostStart, pathStart == std::string::npos ? std::string::npos : pathStart - hostStart);
    bool redirect = ShouldRedirectHost(host);
    LogHostOnce(host, redirect);
    if (!redirect) return {};
    std::string path = pathStart == std::string::npos ? "/" : url.substr(pathStart);
    return base + host + path;
}

struct ReplyContext {
    HttpResponse res;
    bool replied = false;
};

void HttpReplyCallback(int status, const char* body, size_t len, void* replyCtx) {
    auto* ctx = static_cast<ReplyContext*>(replyCtx);
    if (!ctx) return;
    ctx->res.status = status;
    if (body && len > 0) ctx->res.body.assign(body, len);
    else if (body) ctx->res.body.assign(body);
    else ctx->res.body.clear();
    ctx->replied = true;
}

HttpResponse DispatchHttp(const HttpRequest& req) {
    ReFixLog("[LocalBackend] %s %s%s body=%s", req.method.c_str(), req.host.c_str(), req.path.c_str(), Printable(req.body).c_str());
    std::vector<HandlerEntry> handlers;
    {
        std::lock_guard<std::mutex> lock(g_stateMutex);
        handlers = g_httpHandlers;
    }
    for (const auto& entry : handlers) {
        if (!entry.fn) continue;
        ReplyContext ctx;
        if (entry.fn(req.method.c_str(), req.host.c_str(), req.path.c_str(),
                     req.body.data(), req.body.size(), &HttpReplyCallback, &ctx, entry.userData)) {
            if (!ctx.replied) {
                ctx.res.status = 200;
                ctx.res.body = "{\"ok\":true}";
            }
            return ctx.res;
        }
    }
    HttpResponse res;
    res.status = 404;
    res.body = "{\"error\":\"unhandled\"}";
    return res;
}

bool RecvUntilHeadersEnd(SOCKET s, std::string& data, size_t& headerEnd) {
    char buf[4096];
    while ((headerEnd = data.find("\r\n\r\n")) == std::string::npos) {
        if (data.size() > kMaxHeaderBytes) return false;
        int n = recv(s, buf, sizeof(buf), 0);
        if (n <= 0) return false;
        data.append(buf, n);
    }
    return true;
}

size_t ContentLength(const std::string& headers) {
    std::string lower = headers;
    for (char& c : lower) c = (char)std::tolower((unsigned char)c);
    size_t pos = lower.find("\r\ncontent-length:");
    if (pos == std::string::npos) return 0;
    return (size_t)std::strtoull(lower.c_str() + pos + 17, nullptr, 10);
}

void SendHttpResponse(SOCKET s, const HttpResponse& res) {
    const char* reason = res.status == 200 ? "OK" : (res.status == 404 ? "Not Found" : "Service Unavailable");
    std::string out = "HTTP/1.1 " + std::to_string(res.status) + " " + reason +
                      "\r\nContent-Type: application/json; charset=utf-8\r\nContent-Length: " +
                      std::to_string(res.body.size()) + "\r\nConnection: close\r\n\r\n" + res.body;
    size_t sent = 0;
    while (sent < out.size()) {
        int n = send(s, out.data() + sent, (int)(out.size() - sent), 0);
        if (n <= 0) return;
        sent += (size_t)n;
    }
}

DWORD WINAPI ConnectionThread(LPVOID param) {
    SOCKET s = (SOCKET)(uintptr_t)param;
    DWORD timeout = kSocketTimeoutMs;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char*)&timeout, sizeof(timeout));

    std::string data;
    size_t headerEnd = 0;
    if (RecvUntilHeadersEnd(s, data, headerEnd)) {
        HttpRequest req;
        std::string head = data.substr(0, headerEnd);
        size_t lineEnd = head.find("\r\n");
        std::string requestLine = head.substr(0, lineEnd);
        req.headers = lineEnd == std::string::npos ? "" : head.substr(lineEnd);
        size_t sp1 = requestLine.find(' ');
        size_t sp2 = (sp1 != std::string::npos) ? requestLine.find(' ', sp1 + 1) : std::string::npos;
        if (sp1 != std::string::npos && sp2 != std::string::npos) {
            req.method = requestLine.substr(0, sp1);
            std::string target = requestLine.substr(sp1 + 1, sp2 - sp1 - 1);
            size_t slash = target.find('/', 1);
            size_t dot = target.find('.', 1);
            bool hasHost = (dot != std::string::npos && (slash == std::string::npos || dot < slash));
            req.host = hasHost ? target.substr(1, slash == std::string::npos ? std::string::npos : slash - 1) : "127.0.0.1";
            req.path = hasHost ? (slash == std::string::npos ? "/" : target.substr(slash)) : (target.empty() ? "/" : target);

            size_t length = ContentLength(req.headers);
            req.body = data.substr(headerEnd + 4);
            char buf[8192];
            while (req.body.size() < length && length <= kMaxBodyBytes) {
                int n = recv(s, buf, sizeof(buf), 0);
                if (n <= 0) break;
                req.body.append(buf, n);
            }
            HttpResponse res = DispatchHttp(req);
            if (res.status != 0) SendHttpResponse(s, res);
        }
    }
    shutdown(s, SD_BOTH);
    closesocket(s);
    return 0;
}

DWORD WINAPI AcceptThread(LPVOID param) {
    SOCKET listener = (SOCKET)(uintptr_t)param;
    for (;;) {
        SOCKET client = accept(listener, nullptr, nullptr);
        if (client == INVALID_SOCKET) {
            ReFixLog("[LocalBackend] accept failed (%d); local backend stopped", WSAGetLastError());
            return 0;
        }
        HANDLE h = CreateThread(nullptr, 0, ConnectionThread, (LPVOID)(uintptr_t)client, 0, nullptr);
        if (h) CloseHandle(h);
        else closesocket(client);
    }
}

template <size_t Slot>
void* Hooked_NewUriSlot(void* str, void* method) {
    if (g_httpPort.load()) {
        std::string url = str ? ReFixIL2CPPScene::StringToUtf8(str) : std::string();
        std::string rewritten = RewriteUrl(url);
        if (!rewritten.empty()) {
            void* replacement = ReFixIL2CPPScene::NewString(rewritten.c_str());
            if (replacement) str = replacement;
        }
    }
    return g_origNewUri[Slot] ? g_origNewUri[Slot](str, method) : nullptr;
}

void* Hooked_MakeInitialUrl(void* targetUrl, void* localUrl, void* method) {
    if (g_httpPort.load() && targetUrl) {
        std::string url = ReFixIL2CPPScene::StringToUtf8(targetUrl);
        std::string rewritten = RewriteUrl(url);
        if (!rewritten.empty()) {
            void* replacement = ReFixIL2CPPScene::NewString(rewritten.c_str());
            if (replacement) targetUrl = replacement;
        }
    }
    void* result = g_origMakeInitialUrl ? g_origMakeInitialUrl(targetUrl, localUrl, method) : nullptr;
    if (g_httpPort.load() && result) {
        std::string resStr = ReFixIL2CPPScene::StringToUtf8(result);
        std::string rewritten = RewriteUrl(resStr);
        if (!rewritten.empty()) {
            void* rep = ReFixIL2CPPScene::NewString(rewritten.c_str());
            if (rep) return rep;
        }
    }
    return result;
}

void Hooked_UnityWebRequest_set_url(void* thisPtr, void* value, void* method) {
    if (g_httpPort.load() && value) {
        std::string url = ReFixIL2CPPScene::StringToUtf8(value);
        std::string rewritten = RewriteUrl(url);
        if (!rewritten.empty()) {
            void* rep = ReFixIL2CPPScene::NewString(rewritten.c_str());
            if (rep) value = rep;
        }
    }
    if (g_origUnityWebRequestSetUrl) {
        g_origUnityWebRequestSetUrl(thisPtr, value, method);
    }
}

class LocalBackendImpl final : public ILocalBackend {
public:
    uint16_t StartHttpServer() override {
        uint16_t existing = g_httpPort.load();
        if (existing != 0) return existing;

        std::lock_guard<std::mutex> lock(g_stateMutex);
        existing = g_httpPort.load();
        if (existing != 0) return existing;

        WSADATA wsa;
        WSAStartup(MAKEWORD(2, 2), &wsa);
        SOCKET listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (listener == INVALID_SOCKET) return 0;

        sockaddr_in addr = {};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = 0; // ephemeral loopback port
        int len = sizeof(addr);
        if (bind(listener, (sockaddr*)&addr, sizeof(addr)) != 0 ||
            listen(listener, SOMAXCONN) != 0 ||
            getsockname(listener, (sockaddr*)&addr, &len) != 0) {
            closesocket(listener);
            return 0;
        }
        uint16_t port = ntohs(addr.sin_port);
        g_httpPort.store(port);
        HANDLE h = CreateThread(nullptr, 0, AcceptThread, (LPVOID)(uintptr_t)listener, 0, nullptr);
        if (!h) {
            closesocket(listener);
            g_httpPort.store(0);
            return 0;
        }
        CloseHandle(h);
        ReFixLog("[LocalBackend] HTTP loopback server listening on 127.0.0.1:%u", port);
        return port;
    }

    uint16_t GetHttpPort() override {
        return g_httpPort.load();
    }

    void AddHttpHostFilter(const char* hostSubstring) override {
        if (!hostSubstring || !hostSubstring[0]) return;
        std::lock_guard<std::mutex> lock(g_stateMutex);
        for (const auto& f : g_hostFilters) {
            if (f == hostSubstring) return;
        }
        g_hostFilters.emplace_back(hostSubstring);
    }

    void SetRewriteEmptyUrls(bool enable) override {
        g_rewriteEmptyUrls.store(enable);
    }

    bool InstallUriHook(const char* ns, const char* className, const char* methodName) override {
        static void* const kDetours[kMaxUriHooks] = {
            (void*)&Hooked_NewUriSlot<0>, (void*)&Hooked_NewUriSlot<1>,
            (void*)&Hooked_NewUriSlot<2>, (void*)&Hooked_NewUriSlot<3>,
            (void*)&Hooked_NewUriSlot<4>, (void*)&Hooked_NewUriSlot<5>,
            (void*)&Hooked_NewUriSlot<6>, (void*)&Hooked_NewUriSlot<7>,
        };
        if (!className || !className[0] || !methodName || !methodName[0]) return false;
        void* klass = ReFixIL2CPPScene::FindClassByName(ns ? ns : "", className);
        if (!klass) return false;
        void* code = ReFixIL2CPPScene::GetMethodCode(klass, methodName, 1);
        if (!code) return false;

        std::lock_guard<std::mutex> lock(g_stateMutex);
        if (!g_hookedUriCodes.insert(code).second) return true;
        if (g_newUriHookCount >= kMaxUriHooks) return false;

        MH_Initialize();
        size_t slot = g_newUriHookCount;
        if (MH_CreateHook(code, kDetours[slot], (void**)&g_origNewUri[slot]) == MH_OK &&
            MH_EnableHook(code) == MH_OK) {
            ++g_newUriHookCount;
            ReFixLog("[LocalBackend] Hooked %s.%s.%s at %p", (ns && ns[0]) ? ns : "<global>", className, methodName, code);
            return true;
        }
        return false;
    }

    bool InstallUnityWebRequestHooks() override {
        if (g_uwrHooksInstalled.exchange(true)) return true;
        MH_Initialize();
        bool any = false;
        void* klassUtil = ReFixIL2CPPScene::FindClassByName("UnityEngine.Networking", "WebRequestUtils");
        if (klassUtil) {
            void* code = ReFixIL2CPPScene::GetMethodCode(klassUtil, "MakeInitialUrl", 2);
            if (code && MH_CreateHook(code, (void*)&Hooked_MakeInitialUrl, (void**)&g_origMakeInitialUrl) == MH_OK &&
                MH_EnableHook(code) == MH_OK) {
                ReFixLog("[LocalBackend] Hooked WebRequestUtils.MakeInitialUrl at %p", code);
                any = true;
            }
        }
        void* klassUwr = ReFixIL2CPPScene::FindClassByName("UnityEngine.Networking", "UnityWebRequest");
        if (klassUwr) {
            void* code = ReFixIL2CPPScene::GetMethodCode(klassUwr, "set_url", 1);
            if (code && MH_CreateHook(code, (void*)&Hooked_UnityWebRequest_set_url, (void**)&g_origUnityWebRequestSetUrl) == MH_OK &&
                MH_EnableHook(code) == MH_OK) {
                ReFixLog("[LocalBackend] Hooked UnityWebRequest.set_url at %p", code);
                any = true;
            }
        }
        return any;
    }

    void RegisterHttpHandler(LocalHttpHandlerFn handler, void* userData) override {
        if (!handler) return;
        std::lock_guard<std::mutex> lock(g_stateMutex);
        for (const auto& entry : g_httpHandlers) {
            if (entry.fn == handler && entry.userData == userData) return;
        }
        g_httpHandlers.push_back({ handler, userData });
    }

    uint16_t StartP2PRelay(uint16_t preferredPort, int steamChannel) override {
        return ReFixP2PRelay::Start(preferredPort, steamChannel);
    }

    uint16_t GetP2PRelayPort() override {
        return ReFixP2PRelay::Port();
    }

    uint64_t GetLocalSteamId() override {
        uint64_t id = UnrealSteamEmu::GetLocalSteamID();
        if (!id) id = ReFixSteamFlat::LocalSteamID();
        return id;
    }

    uint32_t GetAppId() override {
        return UnrealSteamEmu::GetAppID();
    }

    bool GetPersonaName(char* outBuf, size_t maxLen) override {
        const char* name = UnrealSteamEmu::GetPersonaName();
        if (!name || !name[0]) return false;
        return CopyUtf8(name, outBuf, maxLen);
    }

    bool GetExeDir(char* outBuf, size_t maxLen) override {
        char buf[MAX_PATH] = {};
        if (!GetModuleFileNameA(NULL, buf, MAX_PATH)) return false;
        std::string p(buf);
        size_t pos = p.find_last_of("\\/");
        std::string dir = (pos != std::string::npos) ? p.substr(0, pos) : ".";
        return CopyUtf8(dir, outBuf, maxLen);
    }

    bool GetProfileDir(char* outBuf, size_t maxLen) override {
        std::wstring dir = refix::overlay::saves::GetActiveSaveDir();
        if (dir.empty()) {
            wchar_t appData[MAX_PATH] = {};
            if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, appData))) {
                std::wstring profileId = ReFixOverlay::ActiveProfileId();
                if (profileId.empty()) profileId = L"_default";
                dir = std::wstring(appData) + L"\\ReFix\\Profiles\\" + profileId;
            }
        }
        if (dir.empty()) return false;
        return CopyUtf8(WideToUtf8(dir), outBuf, maxLen);
    }

    bool SetRichPresence(const char* key, const char* value) override {
        if (!key || !key[0]) return false;
        const char* valStr = value ? value : "";
        bool emuOk = UnrealSteamEmu::SetRichPresence(key, valStr);
        bool flatOk = (ReFixSteamFlat::LocalSteamID() != 0) ? ReFixSteamFlat::SetRichPresence(key, valStr) : false;
        return emuOk || flatOk;
    }

    bool GetFriendRichPresence(uint64_t steamId, const char* key, char* outBuf, size_t maxLen) override {
        if (!key || !key[0] || !outBuf || maxLen == 0) return false;
        const char* emuVal = UnrealSteamEmu::GetFriendRichPresence(steamId, key);
        if (emuVal && emuVal[0]) return CopyUtf8(emuVal, outBuf, maxLen);
        std::string flatVal = ReFixSteamFlat::FriendRichPresence(steamId, key);
        if (!flatVal.empty()) return CopyUtf8(flatVal, outBuf, maxLen);
        outBuf[0] = '\0';
        return false;
    }

    void EnumerateFriendsWithRichPresence(const char* key, RichPresenceEnumFn cb, void* userData) override {
        if (!key || !key[0] || !cb) return;
        std::set<uint64_t> seen;
        for (const auto& entry : UnrealSteamEmu::GetAllFriendsWithRichPresence(key)) {
            if (seen.insert(entry.first).second) {
                cb(entry.first, entry.second.c_str(), userData);
            }
        }
        for (const auto& entry : ReFixSteamFlat::FriendsWithRichPresence(key)) {
            if (seen.insert(entry.steamID).second) {
                cb(entry.steamID, entry.value.c_str(), userData);
            }
        }
    }

    void AddServerBrowserPresenceKey(const char* key) override {
        UnrealSteamEmu::AddServerBrowserPresenceKey(key);
    }

    bool GetP2PRelayBindIp(char* outBuf, size_t maxLen) override {
        return CopyUtf8(ReFixP2PRelay::BindIp(), outBuf, maxLen);
    }

    void SetP2PRelayHandler(P2PRelayLocalUdpFn onLocalUdp, P2PRelayPeerPacketFn onPeerPacket, void* userData) override {
        ReFixP2PRelay::SetPacketHandler(onLocalUdp, onPeerPacket, userData);
    }

    bool SendP2PRelayToLocalUdp(const void* data, size_t len, uint32_t targetIpHostOrder, uint16_t targetPort) override {
        return ReFixP2PRelay::SendToLocalUdp(data, len, targetIpHostOrder, targetPort);
    }

    bool SendP2PRelayToPeer(uint64_t steamId, const void* data, size_t len, bool reliable) override {
        return ReFixP2PRelay::SendToPeer(steamId, data, len, reliable);
    }
};

LocalBackendImpl g_localBackend;

} // namespace

ILocalBackend& GetLocalBackend() {
    return g_localBackend;
}

} // namespace refix
