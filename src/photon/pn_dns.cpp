#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include "pn_dns.h"
#include "../minhook/MinHook.h"
#include "../playfab/pf_http.h"
#include <algorithm>
#include <atomic>
#include <cctype>
#include <mutex>
#include <set>

extern void ReFixLog(const char* fmt, ...);

namespace PnDns {

namespace {

std::string g_target = "127.0.0.1";
std::wstring g_targetW = L"127.0.0.1";
std::atomic<bool> g_hooksInstalled{ false };
std::mutex g_initMutex;

typedef int (WSAAPI* fn_getaddrinfo_t)(PCSTR, PCSTR, const ADDRINFOA*, PADDRINFOA*);
typedef int (WSAAPI* fn_GetAddrInfoW_t)(PCWSTR, PCWSTR, const ADDRINFOW*, PADDRINFOW*);
typedef int (WSAAPI* fn_GetAddrInfoExW_t)(PCWSTR, PCWSTR, DWORD, LPGUID, const ADDRINFOEXW*, PADDRINFOEXW*, timeval*, LPOVERLAPPED, LPLOOKUPSERVICE_COMPLETION_ROUTINE, LPHANDLE);
typedef hostent* (WSAAPI* fn_gethostbyname_t)(const char*);

fn_getaddrinfo_t g_origGetAddrInfo = nullptr;
fn_GetAddrInfoW_t g_origGetAddrInfoW = nullptr;
fn_GetAddrInfoExW_t g_origGetAddrInfoExW = nullptr;
fn_gethostbyname_t g_origGetHostByName = nullptr;
std::vector<std::string> g_suffixes;
std::mutex g_logMutex;
std::set<std::string> g_logged;

void LogOnce(const char* tag, const std::string& host, const char* dst) {
    std::lock_guard<std::mutex> lock(g_logMutex);
    if (g_logged.insert(std::string(tag) + ":" + host).second) {
        ReFixLog("[%s] %s -> %s", tag, host.c_str(), dst);
    }
}

bool Matches(std::string host) {
    if (g_suffixes.empty()) return false;
    std::transform(host.begin(), host.end(), host.begin(), [](unsigned char c) { return (char)tolower(c); });
    for (const auto& suffix : g_suffixes) {
        if (host.size() >= suffix.size() && host.compare(host.size() - suffix.size(), suffix.size(), suffix) == 0) {
            LogOnce("Photon-DNS", host, (g_target + " (local emulator)").c_str());
            return true;
        }
    }
    return false;
}

std::string Narrow(PCWSTR w) {
    std::string s;
    for (; w && *w; w++) s += (char)(*w < 128 ? *w : '?');
    return s;
}

int WSAAPI Hooked_getaddrinfo(PCSTR node, PCSTR service, const ADDRINFOA* hints, PADDRINFOA* result) {
    if (node) {
        if (refix::playfab::http::IsHttpsReady() && refix::playfab::http::IsPlayFabHost(node)) {
            LogOnce("PlayFab-DNS", node, refix::playfab::http::VirtualIpString());
            node = refix::playfab::http::VirtualIpString();
        } else if (Matches(node)) {
            node = g_target.c_str();
        }
    }
    return g_origGetAddrInfo(node, service, hints, result);
}

int WSAAPI Hooked_GetAddrInfoW(PCWSTR node, PCWSTR service, const ADDRINFOW* hints, PADDRINFOW* result) {
    if (node) {
        std::string n = Narrow(node);
        if (refix::playfab::http::IsHttpsReady() && refix::playfab::http::IsPlayFabHost(n.c_str())) {
            LogOnce("PlayFab-DNS", n, refix::playfab::http::VirtualIpString());
            node = refix::playfab::http::VirtualIpWideString();
        } else if (Matches(n)) {
            node = g_targetW.c_str();
        }
    }
    return g_origGetAddrInfoW(node, service, hints, result);
}

int WSAAPI Hooked_GetAddrInfoExW(PCWSTR pName, PCWSTR pServiceName, DWORD dwNameSpace, LPGUID lpNspId,
                                 const ADDRINFOEXW* hints, PADDRINFOEXW* ppResult, timeval* timeout,
                                 LPOVERLAPPED lpOverlapped, LPLOOKUPSERVICE_COMPLETION_ROUTINE lpCompletionRoutine,
                                 LPHANDLE lpHandle) {
    if (pName) {
        std::string n = Narrow(pName);
        if (refix::playfab::http::IsHttpsReady() && refix::playfab::http::IsPlayFabHost(n.c_str())) {
            LogOnce("PlayFab-DNS", n, refix::playfab::http::VirtualIpString());
            pName = refix::playfab::http::VirtualIpWideString();
        } else if (Matches(n)) {
            pName = g_targetW.c_str();
        }
    }
    return g_origGetAddrInfoExW(pName, pServiceName, dwNameSpace, lpNspId, hints, ppResult, timeout,
                                lpOverlapped, lpCompletionRoutine, lpHandle);
}

hostent* WSAAPI Hooked_gethostbyname(const char* name) {
    if (name) {
        if (refix::playfab::http::IsHttpsReady() && refix::playfab::http::IsPlayFabHost(name)) {
            LogOnce("PlayFab-DNS", name, refix::playfab::http::VirtualIpString());
            return (hostent*)refix::playfab::http::PlayFabHostEnt();
        }
        if (Matches(name)) name = g_target.c_str();
    }
    return g_origGetHostByName(name);
}

bool Hook(HMODULE ws2, const char* name, void* detour, void** original) {
    void* target = (void*)GetProcAddress(ws2, name);
    if (!target) return false;
    MH_STATUS st = MH_CreateHook(target, detour, original);
    return (st == MH_OK || st == MH_ERROR_ALREADY_CREATED) && MH_EnableHook(target) == MH_OK;
}

} // namespace

bool EnsureHooks() {
    std::lock_guard<std::mutex> lock(g_initMutex);
    if (g_hooksInstalled.load(std::memory_order_acquire)) return true;
    HMODULE ws2 = LoadLibraryA("ws2_32.dll");
    if (!ws2) return false;
    MH_Initialize(); // no-op if another ReFix module already initialized MinHook
    bool a = Hook(ws2, "getaddrinfo", (void*)&Hooked_getaddrinfo, (void**)&g_origGetAddrInfo);
    bool w = Hook(ws2, "GetAddrInfoW", (void*)&Hooked_GetAddrInfoW, (void**)&g_origGetAddrInfoW);
    bool ex = Hook(ws2, "GetAddrInfoExW", (void*)&Hooked_GetAddrInfoExW, (void**)&g_origGetAddrInfoExW);
    bool h = Hook(ws2, "gethostbyname", (void*)&Hooked_gethostbyname, (void**)&g_origGetHostByName);
    g_hooksInstalled.store(a || w || ex || h, std::memory_order_release);
    ReFixLog("[DNS] WS2 hooks getaddrinfo=%d GetAddrInfoW=%d GetAddrInfoExW=%d gethostbyname=%d", a, w, ex, h);
    return a || w || ex || h;
}

bool Install(const std::vector<std::string>& hostSuffixes, const std::string& target) {
    {
        std::lock_guard<std::mutex> lock(g_logMutex);
        g_target = target;
        g_targetW.assign(target.begin(), target.end());
        g_suffixes.clear();
        for (std::string s : hostSuffixes) {
            std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return (char)tolower(c); });
            if (!s.empty()) g_suffixes.push_back(s);
        }
    }
    bool ok = EnsureHooks();
    ReFixLog("[Photon-DNS] Configured %zu suffix(es) -> %s", hostSuffixes.size(), target.c_str());
    return ok;
}

} // namespace PnDns
