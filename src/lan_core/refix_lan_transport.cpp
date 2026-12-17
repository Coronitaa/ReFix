#include "refix_lan_transport.h"
#include "refix_lan_trace.h"
#if REFIX_STEAM_LINK
#include "../steam_link/steam_link.h"
#endif
#include <iostream>
#include <algorithm>
#include <vector>
#include <unordered_set>
#include <string>
#include <array>
#include <cstdio>
#include <iphlpapi.h>
#pragma comment(lib, "iphlpapi.lib")

#ifndef SIO_UDP_CONNRESET
#define SIO_UDP_CONNRESET _WSAIOW(IOC_VENDOR, 12)
#endif

namespace refix::lan {

namespace {

bool IsLocalHostInterfaceIp(uint32_t ipHostOrder) {
    if (ipHostOrder == 0x7F000001u) return true;
    static std::mutex s_ipMu;
    static std::set<uint32_t> s_localIps;
    static ULONGLONG s_lastRefresh = 0;
    const ULONGLONG now = GetTickCount64();
    std::lock_guard<std::mutex> lock(s_ipMu);
    if (s_lastRefresh == 0 || now - s_lastRefresh > 10000) {
        s_lastRefresh = now;
        s_localIps = refix_vpn::CollectLocalIpv4Set();
    }
    return s_localIps.count(ipHostOrder) != 0;
}

void DisableUdpConnReset(SOCKET s) {
    DWORD bytesReturned = 0;
    BOOL newBehavior = FALSE;
    WSAIoctl(s, SIO_UDP_CONNRESET, &newBehavior, sizeof(newBehavior),
             nullptr, 0, &bytesReturned, nullptr, nullptr);
}

std::string TrimAscii(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

std::string ReadNetworkIniSetting(const char* key, const char* fallbackSection = nullptr) {
    std::vector<std::string> iniCandidates;
    auto pushDirIni = [&](const std::string& dir) {
        if (!dir.empty()) iniCandidates.push_back(dir + "ReFix.ini");
    };

    HMODULE hm = nullptr;
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCSTR>(&ReadNetworkIniSetting), &hm) && hm) {
        char modPath[MAX_PATH] = {};
        if (GetModuleFileNameA(hm, modPath, MAX_PATH) > 0) {
            std::string dp(modPath);
            size_t slash = dp.find_last_of("\\/");
            if (slash != std::string::npos) pushDirIni(dp.substr(0, slash + 1));
        }
    }

    char exePath[MAX_PATH] = {};
    if (GetModuleFileNameA(nullptr, exePath, MAX_PATH) > 0) {
        std::string exeDir(exePath);
        size_t slash = exeDir.find_last_of("\\/");
        if (slash != std::string::npos) exeDir = exeDir.substr(0, slash + 1);
        pushDirIni(exeDir);
        pushDirIni(exeDir + "..\\");
        pushDirIni(exeDir + "..\\..\\");
        pushDirIni(exeDir + "..\\..\\..\\");
    }

    for (const auto& cand : iniCandidates) {
        if (GetFileAttributesA(cand.c_str()) != INVALID_FILE_ATTRIBUTES) {
            char buf[1024] = {};
            GetPrivateProfileStringA("Network", key, "", buf, sizeof(buf), cand.c_str());
            if (!buf[0] && fallbackSection) {
                GetPrivateProfileStringA(fallbackSection, key, "", buf, sizeof(buf), cand.c_str());
            }
            std::string val = TrimAscii(buf);
            if (!val.empty()) return val;
        }
    }
    return "";
}

std::vector<uint32_t> ReadCustomBroadcastTargets() {
    std::string raw;
    char envBuf[1024] = {};
    DWORD n = GetEnvironmentVariableA("REFIX_NETWORK_CUSTOMBROADCASTS", envBuf, sizeof(envBuf));
    if (n > 0 && n < sizeof(envBuf)) raw = TrimAscii(std::string(envBuf, n));
    if (raw.empty()) raw = ReadNetworkIniSetting("CustomBroadcasts", "Unreal.Networking");

    std::vector<uint32_t> out;
    size_t start = 0;
    while (start < raw.size()) {
        size_t end = raw.find_first_of(",;\r\n", start);
        if (end == std::string::npos) end = raw.size();
        std::string tok = TrimAscii(raw.substr(start, end - start));
        start = end + 1;
        if (tok.empty()) continue;
        size_t colon = tok.find(':');
        if (colon != std::string::npos) tok = tok.substr(0, colon);
        in_addr addr{};
        if (inet_pton(AF_INET, tok.c_str(), &addr) == 1 && addr.s_addr != 0 && addr.s_addr != INADDR_NONE) {
            out.push_back(ntohl(addr.s_addr));
        }
    }
    return out;
}

struct ResolvedAdapterInfo {
    uint32_t ipv4 = 0x7F000001u;
    uint8_t prefixLen = 24;
    bool isPinned = false;
    bool isWindowsBestRoute = false;
    bool isL3TunVpn = false;
    std::string pinnedFilter;
    std::vector<uint32_t> interfaceBroadcasts;
    std::string reason;
};

void FormatIpv4Str(uint32_t ipHost, char* outBuf, size_t outCap) {
    snprintf(outBuf, outCap, "%u.%u.%u.%u",
             (ipHost >> 24) & 0xFFu, (ipHost >> 16) & 0xFFu,
             (ipHost >> 8) & 0xFFu, ipHost & 0xFFu);
}

void AllowAdapterSubnetInFirewall(uint32_t ipHost, uint8_t prefixLen) {
    if (ipHost == 0 || (ipHost >> 24) == 127) return;
    if (prefixLen >= 1 && prefixLen < 32) {
        uint32_t mask = (~0u) << (32u - prefixLen);
        LanFirewall::Get().AddAllowedSubnet(ipHost & mask, mask);
    } else {
        LanFirewall::Get().AddAllowedIp(ipHost);
    }
}

ResolvedAdapterInfo ResolveLocalIpv4Detailed() {
    ResolvedAdapterInfo result;

    // 1. Explicit configuration via environment variable, ReFix.ini, or global overlay preference
    std::string explicitStr;
    const char* explicitSource = nullptr;
    for (const char* envName : { "REFIX_LOCAL_IP", "REFIX_LAN_INTERFACE_IP", "REFIX_BIND_IP", "REFIX_NETWORK_LOCALIP", "REFIX_NETWORK_ADAPTER" }) {
        char envBuf[256] = {0};
        DWORD n = GetEnvironmentVariableA(envName, envBuf, sizeof(envBuf));
        if (n > 0 && n < sizeof(envBuf)) {
            std::string trimmed = TrimAscii(std::string(envBuf, n));
            if (!trimmed.empty()) {
                explicitStr = trimmed;
                explicitSource = envName;
                break;
            }
        }
    }
    if (explicitStr.empty()) {
        std::string iniVal = ReadNetworkIniSetting("LocalIP");
        if (!iniVal.empty()) {
            explicitStr = iniVal;
            explicitSource = "[Network] LocalIP";
        }
    }
    if (explicitStr.empty()) {
        std::string iniAd = ReadNetworkIniSetting("NetworkAdapter");
        if (!iniAd.empty()) {
            explicitStr = iniAd;
            explicitSource = "[Network] NetworkAdapter";
        }
    }
    if (explicitStr.empty()) {
        std::string globalPref = refix_vpn::ReadGlobalPreferredAdapter();
        if (!globalPref.empty()) {
            explicitStr = globalPref;
            explicitSource = "[Overlay] PreferredAdapter";
        }
    }

    uint32_t explicitIpHost = 0;
    if (!explicitStr.empty()) {
        in_addr parsedAddr{};
        if (inet_pton(AF_INET, explicitStr.c_str(), &parsedAddr) == 1 &&
            parsedAddr.s_addr != INADDR_NONE && parsedAddr.s_addr != 0) {
            explicitIpHost = ntohl(parsedAddr.s_addr);
        }
    }

    // 2. Shared Windows-preferred adapter selection (respects default route, metric, link speed, and name/IP override)
    const std::vector<uint32_t> customTargets = ReadCustomBroadcastTargets();
    std::vector<uint32_t> autoBcasts;
    std::vector<refix_vpn::AdapterSelectCandidate> candidates =
        refix_vpn::CollectAdapterSelectCandidates(customTargets, &autoBcasts);

    if (!candidates.empty()) {
        std::string selectReason;
        bool matchedExplicit = false;
        int bestIdx = refix_vpn::SelectBestAdapterIndex(candidates, explicitStr, &selectReason, &matchedExplicit);

        std::vector<size_t> diagOrder(candidates.size());
        for (size_t i = 0; i < candidates.size(); ++i) diagOrder[i] = i;
        std::sort(diagOrder.begin(), diagOrder.end(), [&](size_t ia, size_t ib) {
            const auto& a = candidates[ia];
            const auto& b = candidates[ib];
            if (a.score != b.score) return a.score > b.score;
            if (a.isWindowsBestRoute != b.isWindowsBestRoute) return a.isWindowsBestRoute > b.isWindowsBestRoute;
            if (a.defaultRouteMetric != b.defaultRouteMetric) return a.defaultRouteMetric < b.defaultRouteMetric;
            if (a.ipv4Metric != b.ipv4Metric) return a.ipv4Metric < b.ipv4Metric;
            return a.linkSpeedBps > b.linkSpeedBps;
        });
        std::string diagLine;
        for (size_t j = 0; j < diagOrder.size(); ++j) {
            const auto& c = candidates[diagOrder[j]];
            char cIp[32] = {};
            FormatIpv4Str(c.ipHostOrder, cIp, sizeof(cIp));
            if (j > 0) diagLine += "; ";
            diagLine += (c.friendlyName.empty() ? std::string("?") : c.friendlyName)
                     + "=" + cIp + "/" + std::to_string(c.prefixLen)
                     + "(score=" + std::to_string(c.score)
                     + ",gw=" + std::to_string(c.hasGateway ? 1 : 0)
                     + ",best=" + std::to_string(c.isWindowsBestRoute ? 1 : 0)
                     + ",virt=" + std::to_string(c.isVirtual ? 1 : 0)
                     + ",vpn=" + std::to_string(c.isGamingVpn ? 1 : 0)
                     + ",m=" + std::to_string(c.ipv4Metric)
                     + "," + std::to_string(c.linkSpeedBps / 1000000ULL) + "Mbps)";
        }
        printf("[LanTransport] Adapter candidates: %s\n", diagLine.c_str());

        if (bestIdx >= 0) {
            const auto& best = candidates[bestIdx];
            result.ipv4 = best.ipHostOrder;
            result.prefixLen = best.prefixLen;
            result.isPinned = matchedExplicit && !explicitStr.empty();
            result.pinnedFilter = result.isPinned ? explicitStr : std::string();
            result.isWindowsBestRoute = best.isWindowsBestRoute;
            result.isL3TunVpn = best.isLayer3TunVpn ||
                                best.ifType == IF_TYPE_PROP_VIRTUAL ||
                                best.ifType == IF_TYPE_TUNNEL;

            if (result.isPinned) {
                AllowAdapterSubnetInFirewall(best.ipHostOrder, best.prefixLen);
                if (best.prefixLen >= 1 && best.prefixLen < 31) {
                    uint32_t mask = (~0u) << (32u - best.prefixLen);
                    result.interfaceBroadcasts.push_back(best.ipHostOrder | ~mask);
                }
            } else {
                result.interfaceBroadcasts = std::move(autoBcasts);
            }

            char ipStr[32];
            FormatIpv4Str(best.ipHostOrder, ipStr, sizeof(ipStr));
            const std::string& reasonText = selectReason.empty() ? best.reason : selectReason;
            std::string finalReason = reasonText;
            if (result.isPinned && explicitSource) {
                finalReason += " via ";
                finalReason += explicitSource;
            }
            finalReason += " [" + best.friendlyName + " (" + best.description + ")]"
                         + " (score=" + std::to_string(best.score)
                         + ", metric=" + std::to_string(best.ipv4Metric)
                         + ", speed=" + std::to_string(best.linkSpeedBps / 1000000ULL) + "Mbps)";
            result.reason = finalReason;
            printf("[LanTransport] Interface selected: %s/%u (Reason: %s)\n",
                   ipStr, (unsigned)best.prefixLen, finalReason.c_str());
            return result;
        }
    }

    if (explicitIpHost != 0) {
        result.ipv4 = explicitIpHost;
        result.prefixLen = 24;
        result.isPinned = true;
        result.pinnedFilter = explicitStr;
        AllowAdapterSubnetInFirewall(explicitIpHost, 24);
        result.interfaceBroadcasts.push_back(explicitIpHost | 0xFFu);
        result.reason = std::string("Explicitly configured via ") + (explicitSource ? explicitSource : "config") + ": " + explicitStr +
                        "/24 (not matched on adapter, default /24)";
        printf("[LanTransport] Interface selected: %s (Reason: %s)\n", explicitStr.c_str(), result.reason.c_str());
        return result;
    }

    // 3. Fallback to gethostname / gethostbyname
    char hostname[256];
    if (gethostname(hostname, sizeof(hostname)) == 0) {
        struct hostent* he = gethostbyname(hostname);
        if (he && he->h_addr_list) {
            uint32_t fallbackIp = 0;
            for (int i = 0; he->h_addr_list[i] != nullptr; ++i) {
                auto* in = reinterpret_cast<struct in_addr*>(he->h_addr_list[i]);
                uint32_t ip = ntohl(in->s_addr);
                if ((ip & 0xFF000000) == 0x0A000000 ||
                    (ip & 0xFFF00000) == 0xAC100000 ||
                    (ip & 0xFFFF0000) == 0xC0A80000) {
                    if ((ip & 0xFFFFFF00) == 0xC0A83800) {
                        if (fallbackIp == 0) fallbackIp = ip;
                    } else {
                        result.ipv4 = ip;
                        result.prefixLen = 24;
                        result.reason = "RFC1918 private IP from hostname lookup";
                        printf("[LanTransport] Interface selected: %u.%u.%u.%u (Reason: RFC1918 Hostname Fallback)\n",
                               (ip >> 24) & 0xFF, (ip >> 16) & 0xFF, (ip >> 8) & 0xFF, ip & 0xFF);
                        return result;
                    }
                }
            }
            if (fallbackIp != 0) {
                result.ipv4 = fallbackIp;
                result.prefixLen = 24;
                result.reason = "Fallback private IP from hostname lookup";
                return result;
            }
        }
    }

    result.ipv4 = 0x7F000001u;
    result.prefixLen = 8;
    result.reason = "Fallback to localhost loopback (127.0.0.1)";
    printf("[LanTransport] Interface selected: 127.0.0.1 (Reason: Fallback loopback)\n");
    return result;
}

} // namespace

bool LanTransport::IsLocalHostIp(uint32_t ipHostOrder) const {
    return IsLocalHostInterfaceIp(ipHostOrder);
}

std::vector<LanEndpoint> LanTransport::GetKnownPeerEndpoints() const {
    std::vector<LanEndpoint> eps;
    std::lock_guard<std::mutex> lock(m_stateMutex);
    eps.reserve(m_peerStates.size());
    for (const auto& kv : m_peerStates) {
        if (kv.second.lastEndpoint.IsValid()) {
            eps.push_back(kv.second.lastEndpoint);
        }
    }
    return eps;
}

void LanTransport::RefreshDiscoveryInterfacesLocked() {
    std::vector<refix_vpn::EligibleInterface> ifaces;
    std::vector<refix_vpn::SubnetProbeTarget> newProbes;

    if (m_isAdapterPinned && !m_pinnedAdapterFilter.empty()) {
        std::vector<refix_vpn::AdapterSelectCandidate> cands =
            refix_vpn::CollectAdapterSelectCandidates({});
        bool matched = false;
        int pinnedIdx = refix_vpn::SelectBestAdapterIndex(cands, m_pinnedAdapterFilter, nullptr, &matched);
        if (matched && pinnedIdx >= 0) {
            ifaces = refix_vpn::BuildDiscoveryInterfacesForSelection(cands, pinnedIdx, &newProbes);
        }
    } else {
        uint32_t dummyPrimary = 0;
        ifaces = refix_vpn::EnumerateEligibleIpv4Interfaces(&newProbes, &dummyPrimary);
    }

    // Preserve cursors on existing subnet targets so scans continue smoothly across refreshes.
    for (auto& np : newProbes) {
        uint32_t mask = (np.prefixLen >= 1 && np.prefixLen < 32) ? (~0u << (32u - np.prefixLen)) : 0xFFFFFFFFu;
        LanFirewall::Get().AddAllowedSubnet(np.networkHostOrder & mask, mask);
        for (const auto& old : m_vpnSubnetProbes) {
            if (old.networkHostOrder == np.networkHostOrder && old.prefixLen == np.prefixLen) {
                np.cursor = old.cursor;
                break;
            }
        }
    }

    std::set<uint32_t> eligibleIfIndices;
    for (const auto& iface : ifaces) {
        if (iface.isGamingVpn || iface.isLayer3TunVpn) {
            eligibleIfIndices.insert(iface.ifIndex);
        }
    }
    std::set<uint32_t> localIps = refix_vpn::CollectLocalIpv4Set();
    std::vector<uint32_t> directPeers = eligibleIfIndices.empty()
        ? std::vector<uint32_t>{}
        : refix_vpn::CollectVpnPeerCandidates(localIps, eligibleIfIndices);

    m_eligibleInterfaces = std::move(ifaces);
    m_vpnSubnetProbes = std::move(newProbes);
    m_vpnDirectPeers = std::move(directPeers);
    m_lastDiscoveryRefreshMs = GetTickCount64();
}

uint32_t ResolveLocalIpv4(std::string* outReason) {
    ResolvedAdapterInfo info = ResolveLocalIpv4Detailed();
    if (outReason) *outReason = std::move(info.reason);
    return info.ipv4;
}

constexpr uint16_t REFIX_DEFAULT_DISCOVERY_PORT = 47584;
constexpr uint16_t REFIX_FALLBACK_DISCOVERY_PORTS[] = {
    47584, 47585, 47586, 47587, 47588, 47589, 47590, 47591,
    47592, 47593, 47594, 47595, 47596, 47597, 47598, 47599
};

static refix::lan::LanTransport::SocketLifecycleCallback g_socketLifecycleCb = nullptr;

void LanTransport::SetGlobalSocketLifecycleCallback(SocketLifecycleCallback cb) {
    g_socketLifecycleCb = cb;
}

// 32-bit generation seed: provides full uint32_t space for ARQ session generation counters.
// Stream generation correlation uses RFC 1982 modular serial number arithmetic (modulo 2^32 signed half-space).
static std::atomic<uint32_t> g_globalGenerationSeed{1};

LanTransport::LanTransport() {
    uint32_t gen = g_globalGenerationSeed.fetch_add(1);
    if (gen == 0) gen = g_globalGenerationSeed.fetch_add(1);
    m_localGenerationCounter.store(gen);
}

LanTransport::~LanTransport() {
    // Avoid blocking mutexes or joining threads under the Windows OS loader lock during ExitProcess.
    m_running.store(false, std::memory_order_release);
    if (m_reactorThread.joinable()) {
        m_reactorThread.detach();
    }
    if (m_groupSocket != INVALID_SOCKET) {
        closesocket(m_groupSocket);
        m_groupSocket = INVALID_SOCKET;
    }
    if (m_dataSocket != INVALID_SOCKET) {
        closesocket(m_dataSocket);
        m_dataSocket = INVALID_SOCKET;
    }
}


bool LanTransport::Start(uint16_t discoveryPort, ILanTransportListener* listener) {
    std::lock_guard<std::recursive_mutex> lifeLock(m_lifecycleMutex);
    if (m_running.load()) return true;

    m_discoveryPort = discoveryPort;
    m_listener = listener;

    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);

    ResolvedAdapterInfo resolved = ResolveLocalIpv4Detailed();
    m_localDataEndpoint.ipv4 = resolved.ipv4;
    m_localPrefixLen = resolved.prefixLen;
    m_interfaceBroadcasts = std::move(resolved.interfaceBroadcasts);
    m_isAdapterPinned = resolved.isPinned;
    m_pinnedIsWindowsBestRoute = resolved.isWindowsBestRoute;
    m_pinnedIsL3TunVpn = resolved.isL3TunVpn;
    m_pinnedAdapterFilter = std::move(resolved.pinnedFilter);
    {
        std::lock_guard<std::mutex> dlock(m_discoveryNetMutex);
        RefreshDiscoveryInterfacesLocked();
    }

    // 1. Setup Group Socket (Multicast + Broadcast Listener)
    m_groupSocket = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (m_groupSocket == INVALID_SOCKET) {
        return false;
    }
    DisableUdpConnReset(m_groupSocket);
    if (g_socketLifecycleCb) g_socketLifecycleCb((uintptr_t)m_groupSocket, true);

    BOOL reuse = TRUE;
    setsockopt(m_groupSocket, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&reuse), sizeof(reuse));
    BOOL bcast = TRUE;
    setsockopt(m_groupSocket, SOL_SOCKET, SO_BROADCAST, reinterpret_cast<const char*>(&bcast), sizeof(bcast));

    bool boundGroup = false;
    sockaddr_in groupSin{};
    groupSin.sin_family = AF_INET;
    groupSin.sin_addr.s_addr = htonl(INADDR_ANY);

    if (discoveryPort != 0) {
        groupSin.sin_port = htons(discoveryPort);
        if (bind(m_groupSocket, reinterpret_cast<const sockaddr*>(&groupSin), sizeof(groupSin)) == 0) {
            boundGroup = true;
            m_discoveryPort = discoveryPort;
        }
    }
    if (!boundGroup) {
        for (uint16_t candPort : REFIX_FALLBACK_DISCOVERY_PORTS) {
            if (candPort == discoveryPort) continue;
            groupSin.sin_port = htons(candPort);
            if (bind(m_groupSocket, reinterpret_cast<const sockaddr*>(&groupSin), sizeof(groupSin)) == 0) {
                boundGroup = true;
                m_discoveryPort = candPort;
                break;
            }
        }
    }

    if (!boundGroup) {
        if (g_socketLifecycleCb) g_socketLifecycleCb((uintptr_t)m_groupSocket, false);
        closesocket(m_groupSocket);
        m_groupSocket = INVALID_SOCKET;
        return false;
    }

    // Join IPv4 Multicast Group 239.255.71.84 on selected network interface and all eligible VPN/LAN interfaces
    struct ip_mreq mreq{};
    mreq.imr_multiaddr.s_addr = inet_addr("239.255.71.84");
    mreq.imr_interface.s_addr = htonl(m_localDataEndpoint.ipv4);

    m_multicastJoined = false;
    uint32_t joinedInterface = 0;
    int mcastErr = 0;

    if (m_simulateMulticastFailure) {
        printf("[LanTransport] Simulated multicast membership failure. Operating in degraded broadcast-only discovery mode on port %u\n",
               m_discoveryPort);
    } else {
        std::vector<uint32_t> joinIfs;
        if (m_localDataEndpoint.ipv4 != 0 && m_localDataEndpoint.ipv4 != 0x7F000001u) {
            joinIfs.push_back(m_localDataEndpoint.ipv4);
        }
        if (!m_isAdapterPinned) {
            std::lock_guard<std::mutex> dlock(m_discoveryNetMutex);
            for (const auto& iface : m_eligibleInterfaces) {
                if (iface.ipHostOrder != 0 && iface.ipHostOrder != 0x7F000001u &&
                    std::find(joinIfs.begin(), joinIfs.end(), iface.ipHostOrder) == joinIfs.end()) {
                    joinIfs.push_back(iface.ipHostOrder);
                }
            }
        }
        for (uint32_t ifIp : joinIfs) {
            mreq.imr_interface.s_addr = htonl(ifIp);
            if (setsockopt(m_groupSocket, IPPROTO_IP, IP_ADD_MEMBERSHIP, reinterpret_cast<const char*>(&mreq), sizeof(mreq)) == 0) {
                if (!m_multicastJoined) {
                    m_multicastJoined = true;
                    joinedInterface = ifIp;
                }
                char ipStr[32] = {};
                snprintf(ipStr, sizeof(ipStr), "%u.%u.%u.%u",
                         (ifIp >> 24) & 0xFF, (ifIp >> 16) & 0xFF, (ifIp >> 8) & 0xFF, ifIp & 0xFF);
                printf("[LanTransport] Multicast membership established on interface %s for group 239.255.71.84 (port %u)\n",
                       ipStr, m_discoveryPort);
            } else if (ifIp == m_localDataEndpoint.ipv4) {
                mcastErr = WSAGetLastError();
            }
        }
        if (!m_multicastJoined && !m_isAdapterPinned) {
            // Fallback attempt to INADDR_ANY (only when adapter is not explicitly pinned)
            mreq.imr_interface.s_addr = htonl(INADDR_ANY);
            if (setsockopt(m_groupSocket, IPPROTO_IP, IP_ADD_MEMBERSHIP, reinterpret_cast<const char*>(&mreq), sizeof(mreq)) == 0) {
                m_multicastJoined = true;
                joinedInterface = INADDR_ANY;
                printf("[LanTransport] Multicast membership established on INADDR_ANY fallback (iface err %d) for group 239.255.71.84 (port %u)\n",
                       mcastErr, m_discoveryPort);
            } else {
                int fallbackErr = WSAGetLastError();
                m_multicastJoined = false;
                printf("[LanTransport] Multicast membership FAILED on interface %s (err %d) and INADDR_ANY (err %d). Operating in degraded broadcast-only discovery mode on port %u\n",
                       m_localDataEndpoint.ToIpString().c_str(), mcastErr, fallbackErr, m_discoveryPort);
            }
        } else if (!m_multicastJoined && m_isAdapterPinned) {
            if (m_pinnedIsL3TunVpn) {
                printf("[LanTransport] Multicast unavailable on pinned L3 VPN adapter %s (err %d); using unicast/peer-probe discovery on port %u\n",
                       m_localDataEndpoint.ToIpString().c_str(), mcastErr, m_discoveryPort);
            } else {
                printf("[LanTransport] Multicast membership failed on pinned adapter %s (err %d); operating in subnet-broadcast discovery mode on port %u\n",
                       m_localDataEndpoint.ToIpString().c_str(), mcastErr, m_discoveryPort);
            }
        }
    }

    u_long nonblock = 1;
    ioctlsocket(m_groupSocket, FIONBIO, &nonblock);

    // 2. Setup Data Socket (Unicast Sender/Receiver with Ephemeral Port)
    m_dataSocket = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (m_dataSocket == INVALID_SOCKET) {
        if (g_socketLifecycleCb) g_socketLifecycleCb((uintptr_t)m_groupSocket, false);
        closesocket(m_groupSocket);
        m_groupSocket = INVALID_SOCKET;
        return false;
    }
    DisableUdpConnReset(m_dataSocket);
    if (g_socketLifecycleCb) g_socketLifecycleCb((uintptr_t)m_dataSocket, true);

    setsockopt(m_dataSocket, SOL_SOCKET, SO_BROADCAST, reinterpret_cast<const char*>(&bcast), sizeof(bcast));
    int rcvBufSize = 4 * 1024 * 1024;
    setsockopt(m_dataSocket, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&rcvBufSize), sizeof(rcvBufSize));

    BOOL loop = TRUE;
    setsockopt(m_dataSocket, IPPROTO_IP, IP_MULTICAST_LOOP, reinterpret_cast<const char*>(&loop), sizeof(loop));

    BYTE ttl = 1;
    setsockopt(m_dataSocket, IPPROTO_IP, IP_MULTICAST_TTL, reinterpret_cast<const char*>(&ttl), sizeof(ttl));

    sockaddr_in dataSin{};
    dataSin.sin_family = AF_INET;
    dataSin.sin_addr.s_addr = htonl(INADDR_ANY);
    dataSin.sin_port = 0; // Request OS ephemeral port!

    if (bind(m_dataSocket, reinterpret_cast<const sockaddr*>(&dataSin), sizeof(dataSin)) == SOCKET_ERROR) {
        if (g_socketLifecycleCb) {
            g_socketLifecycleCb((uintptr_t)m_groupSocket, false);
            g_socketLifecycleCb((uintptr_t)m_dataSocket, false);
        }
        closesocket(m_groupSocket);
        closesocket(m_dataSocket);
        m_groupSocket = INVALID_SOCKET;
        m_dataSocket = INVALID_SOCKET;
        return false;
    }

    int sinLen = sizeof(dataSin);
    if (getsockname(m_dataSocket, reinterpret_cast<sockaddr*>(&dataSin), &sinLen) == 0) {
        m_localDataEndpoint.port = ntohs(dataSin.sin_port);
    }

    if (m_multicastJoined) {
        struct in_addr mcastIf{};
        mcastIf.s_addr = htonl(joinedInterface);
        int ifErr1 = setsockopt(m_dataSocket, IPPROTO_IP, IP_MULTICAST_IF, reinterpret_cast<const char*>(&mcastIf), sizeof(mcastIf));
        int ifErr2 = setsockopt(m_groupSocket, IPPROTO_IP, IP_MULTICAST_IF, reinterpret_cast<const char*>(&mcastIf), sizeof(mcastIf));
        if (ifErr1 != 0 || ifErr2 != 0) {
            printf("[LanTransport] Warning: IP_MULTICAST_IF set failed (dataSocket err: %d, groupSocket err: %d)\n",
                   ifErr1 != 0 ? WSAGetLastError() : 0, ifErr2 != 0 ? WSAGetLastError() : 0);
        }
    }

    ioctlsocket(m_dataSocket, FIONBIO, &nonblock);

    // 3. Launch Reactor Thread
    m_running.store(true);
    m_reactorThread = std::thread(&LanTransport::ReactorThreadLoop, this);
#if REFIX_STEAM_LINK
    steamlink::SetSocketCallback(g_socketLifecycleCb);
    steamlink::SetLanSide(m_localDataEndpoint.ipv4, &RewriteAdvertisedEndpoint);
    steamlink::AddSink(&LanTransport::TunnelSink, this);
#endif

    return true;
}

void LanTransport::Stop() {
    std::lock_guard<std::recursive_mutex> lifeLock(m_lifecycleMutex);
    if (!m_running.exchange(false)) {
        return;
    }
#if REFIX_STEAM_LINK
    steamlink::RemoveSink(&LanTransport::TunnelSink, this);   // waits for a delivery in progress
#endif

    // Wake up reactor thread by sending a local ping datagram to ephemeral port
    if (m_localDataEndpoint.port != 0) {
        std::lock_guard<std::mutex> outLock(m_outputMutex);
        if (m_dataSocket != INVALID_SOCKET) {
            sockaddr_in loopSin{};
            loopSin.sin_family = AF_INET;
            loopSin.sin_addr.s_addr = htonl(0x7F000001);
            loopSin.sin_port = htons(m_localDataEndpoint.port);
            char wake = 0;
            sendto(m_dataSocket, &wake, 1, 0, reinterpret_cast<const sockaddr*>(&loopSin), sizeof(loopSin));
        }
    }

    if (m_reactorThread.joinable()) {
        if (m_reactorThread.get_id() == std::this_thread::get_id()) {
            m_reactorThread.detach();
        } else {
            m_reactorThread.join();
        }
    }

    {
        std::lock_guard<std::mutex> outLock(m_outputMutex);
        if (m_groupSocket != INVALID_SOCKET) {
            if (g_socketLifecycleCb) g_socketLifecycleCb((uintptr_t)m_groupSocket, false);
            closesocket(m_groupSocket);
            m_groupSocket = INVALID_SOCKET;
        }

        if (m_dataSocket != INVALID_SOCKET) {
            if (g_socketLifecycleCb) g_socketLifecycleCb((uintptr_t)m_dataSocket, false);
            closesocket(m_dataSocket);
            m_dataSocket = INVALID_SOCKET;
        }
    }

    {
        std::lock_guard<std::mutex> stateLock(m_stateMutex);
        m_peerStates.clear();
        m_fragmentMap.clear();
        m_peerReassemblyBytes.clear();
        m_globalReassemblyBytes = 0;
    }

    {
        std::lock_guard<std::mutex> qlock(m_inboundQueueMutex);
        m_inboundQueue.clear();
    }
}


void LanTransport::ReactorThreadLoop() {
    uint8_t rxBuf[65536];

    while (m_running.load()) {
        fd_set readSet;
        FD_ZERO(&readSet);
        if (m_groupSocket != INVALID_SOCKET) FD_SET(m_groupSocket, &readSet);
        if (m_dataSocket != INVALID_SOCKET)  FD_SET(m_dataSocket, &readSet);

        timeval tv{};
        tv.tv_sec = 0;
        tv.tv_usec = 25000; // 25ms tick

        int sel = select(0, &readSet, nullptr, nullptr, &tv);
        if (sel < 0) {
            if (!m_running.load()) break;
            Sleep(10);
            continue;
        }
        if (sel > 0) {
            // Drain Group Socket (Discovery)
            if (m_groupSocket != INVALID_SOCKET && FD_ISSET(m_groupSocket, &readSet)) {
                sockaddr_in fromSin{};
                int fromLen = sizeof(fromSin);
                int r = recvfrom(m_groupSocket, reinterpret_cast<char*>(rxBuf), sizeof(rxBuf), 0,
                                 reinterpret_cast<sockaddr*>(&fromSin), &fromLen);
                while (r > 0) {
                    if (LanFirewall::Get().IsAllowedSockaddr(reinterpret_cast<const sockaddr*>(&fromSin))) {
                        LanEndpoint fromEp{ntohl(fromSin.sin_addr.s_addr), ntohs(fromSin.sin_port)};
                        ProcessInboundWirePacket(rxBuf, static_cast<size_t>(r), fromEp);
                    }
                    fromLen = sizeof(fromSin);
                    r = recvfrom(m_groupSocket, reinterpret_cast<char*>(rxBuf), sizeof(rxBuf), 0,
                                 reinterpret_cast<sockaddr*>(&fromSin), &fromLen);
                }
            }

            // Drain Data Socket (Unicast Data & ACKs)
            if (m_dataSocket != INVALID_SOCKET && FD_ISSET(m_dataSocket, &readSet)) {
                sockaddr_in fromSin{};
                int fromLen = sizeof(fromSin);
                int r = recvfrom(m_dataSocket, reinterpret_cast<char*>(rxBuf), sizeof(rxBuf), 0,
                                 reinterpret_cast<sockaddr*>(&fromSin), &fromLen);
                while (r > 0) {
                    if (LanFirewall::Get().IsAllowedSockaddr(reinterpret_cast<const sockaddr*>(&fromSin))) {
                        LanEndpoint fromEp{ntohl(fromSin.sin_addr.s_addr), ntohs(fromSin.sin_port)};
                        ProcessInboundWirePacket(rxBuf, static_cast<size_t>(r), fromEp);
                    }
                    fromLen = sizeof(fromSin);
                    r = recvfrom(m_dataSocket, reinterpret_cast<char*>(rxBuf), sizeof(rxBuf), 0,
                                 reinterpret_cast<sockaddr*>(&fromSin), &fromLen);
                }
            }
        }

        DrainTunnelQueue();

        // Periodic Retransmissions & Timeouts
        CheckRetransmissionsAndTimeouts();
    }
}

// Discovery packets (beacon, query, response) carry the sender's data endpoint after the scope, the peer id and
// the display name; a lobby join request after the scope, peer id, lobby id, client peer id and client name.
// The Steam bridge replaces it by the bridge socket that stands for a friend on this LAN.
bool LanTransport::RewriteAdvertisedEndpoint(uint8_t* wire, size_t len, uint32_t ip, uint16_t port) {
    if (len < sizeof(WireHeader)) return false;
    const auto* hdr = reinterpret_cast<const WireHeader*>(wire);
    if (hdr->magic != REFIX_WIRE_MAGIC || hdr->version != REFIX_WIRE_VERSION) return false;
    const auto type = static_cast<MsgType>(hdr->msgType);
    const bool join = type == MsgType::LobbyJoinReq;
    const bool lobbyAnnounce = type == MsgType::LobbyAnnouncement;
    if (!join && !lobbyAnnounce && type != MsgType::DiscoveryBeacon && type != MsgType::DiscoveryQuery && type != MsgType::DiscoveryResponse)
        return false;
    const size_t end = (std::min)(len, sizeof(WireHeader) + hdr->payloadLen);
    size_t off = sizeof(WireHeader);
    auto skipString = [&]() {
        if (off + 4 > end) return false;
        uint32_t n = 0;
        memcpy(&n, wire + off, 4);
        if (n > end - off - 4) return false;
        off += 4 + n;
        return true;
    };
    if (lobbyAnnounce) {
        if (!skipString()) return false;          // scope
        off += 16;                                // sender peer id
        if (off > end || !skipString()) return false; // lobby id
        off += 16;                                // owner peer id
        off += 4;                                 // maxMembers
        off += 1;                                 // permission
        off += 1;                                 // joinable
        off += 4;                                 // revision
        if (off + 6 > end) return false;
        memcpy(wire + off, &ip, 4);               // WriteEndpoint: u32 + u16, little-endian
        memcpy(wire + off + 4, &port, 2);
        return true;
    }
    if (!skipString()) return false;          // scope
    off += 16;                                // peer id
    if (join) {
        if (off > end || !skipString()) return false;   // lobby id
        off += 16;                                      // client peer id
    }
    if (off > end || !skipString()) return false;   // display name
    if (off + 6 > end) return false;
    memcpy(wire + off, &ip, 4);               // WriteEndpoint: u32 + u16, little-endian
    memcpy(wire + off + 4, &port, 2);
    return true;
}

int LanTransport::WireSend(const char* buf, int len, const sockaddr* to, int tolen) {
#if REFIX_STEAM_LINK
    const auto* sin = reinterpret_cast<const sockaddr_in*>(to);
    if (to->sa_family == AF_INET && steamlink::IsVirtual(ntohl(sin->sin_addr.s_addr))) {
        return steamlink::Send(ntohl(sin->sin_addr.s_addr), m_localDataEndpoint.port, ntohs(sin->sin_port), buf, (size_t)len)
                   ? len : SOCKET_ERROR;
    }
#endif
    return sendto(m_dataSocket, buf, len, 0, to, tolen);
}

void LanTransport::TunnelSink(void* ctx, uint32_t fromIp, uint16_t fromPort, uint16_t dstPort, const uint8_t* data, size_t len) {
    auto* self = static_cast<LanTransport*>(ctx);
    if (dstPort != 0 && dstPort != self->m_localDataEndpoint.port && dstPort != self->m_discoveryPort) return;
    {
        std::lock_guard<std::mutex> lock(self->m_tunnelMutex);
        if (self->m_tunnelQueue.size() >= 4096) return;   // reactor stalled: drop like a full UDP buffer
        self->m_tunnelQueue.emplace_back(LanEndpoint{ fromIp, fromPort }, std::vector<uint8_t>(data, data + len));
    }
    // Wake the reactor's select() with a 1-byte loopback datagram (dropped as too short for a wire header).
    std::lock_guard<std::mutex> outLock(self->m_outputMutex);
    if (self->m_dataSocket == INVALID_SOCKET) return;
    sockaddr_in loop{};
    loop.sin_family = AF_INET;
    loop.sin_addr.s_addr = htonl(0x7F000001);
    loop.sin_port = htons(self->m_localDataEndpoint.port);
    const char wake = 0;
    sendto(self->m_dataSocket, &wake, 1, 0, reinterpret_cast<const sockaddr*>(&loop), sizeof(loop));
}

void LanTransport::DrainTunnelQueue() {
    std::vector<std::pair<LanEndpoint, std::vector<uint8_t>>> batch;
    {
        std::lock_guard<std::mutex> lock(m_tunnelMutex);
        if (m_tunnelQueue.empty()) return;
        batch.swap(m_tunnelQueue);
    }
    for (auto& item : batch) ProcessInboundWirePacket(item.second.data(), item.second.size(), item.first);
}

void LanTransport::ProcessInboundWirePacket(const uint8_t* buf, size_t len, const LanEndpoint& fromEp) {
    if (LanTraceEnabled() && len >= sizeof(WireHeader)) {
        const auto* th = reinterpret_cast<const WireHeader*>(buf);
        LanTrace("rx %u.%u.%u.%u:%u type=%u len=%zu magicOk=%d verOk=%d self=%d port=%u", (fromEp.ipv4>>24)&255,(fromEp.ipv4>>16)&255,(fromEp.ipv4>>8)&255,fromEp.ipv4&255, fromEp.port, (unsigned)th->msgType, len, th->magic==REFIX_WIRE_MAGIC, th->version==REFIX_WIRE_VERSION, GetLocalPeerId().IsValid() && th->GetSenderPeerId()==GetLocalPeerId(), m_discoveryPort);
    }
    if (len < sizeof(WireHeader)) return;

    const auto* hdr = reinterpret_cast<const WireHeader*>(buf);
    if (hdr->magic != REFIX_WIRE_MAGIC || hdr->version != REFIX_WIRE_VERSION) {
        return;
    }

    if (sizeof(WireHeader) + hdr->payloadLen > len) {
        return; // Truncated packet
    }

    PeerId senderPeer = hdr->GetSenderPeerId();
    // Ignore self-announcements
    PeerId localId = GetLocalPeerId();
    if (localId.IsValid() && senderPeer == localId) {
        return;
    }
#if REFIX_STEAM_LINK
    // Steam online services bridge: LAN discovery reaches our Steam friends, and the copies of our friends'
    // discovery that we repeat on the LAN are not taken back in (even if received via another local NIC/VPN).
    if (!steamlink::IsVirtual(fromEp.ipv4)) {
        const bool fromThisPc = (fromEp.ipv4 == m_localDataEndpoint.ipv4) || IsLocalHostInterfaceIp(fromEp.ipv4);
        if (fromThisPc && steamlink::IsBridgePort(fromEp.port)) return;
        if (hdr->msgType == static_cast<uint8_t>(MsgType::DiscoveryBeacon) ||
            hdr->msgType == static_cast<uint8_t>(MsgType::DiscoveryQuery) ||
            hdr->msgType == static_cast<uint8_t>(MsgType::LobbyAnnouncement))   // rooms hosted on this LAN
            steamlink::ForwardFromLan(fromEp.ipv4, fromEp.port, buf, len);
    }
#endif

    const uint8_t* payload = buf + sizeof(WireHeader);
    size_t payloadLen = hdr->payloadLen;
    MsgType type = static_cast<MsgType>(hdr->msgType);

    // 1. Discovery & Lobby Messages
    if (type == MsgType::DiscoveryBeacon || type == MsgType::DiscoveryQuery || type == MsgType::DiscoveryResponse ||
        type == MsgType::LobbyAnnouncement || type == MsgType::LobbyQuery ||
        type == MsgType::LobbyJoinReq || type == MsgType::LobbyJoinResp || type == MsgType::LobbyLeaveReq) {
        auto* listener = m_listener.load();
        if (listener) {
            listener->OnDiscoveryPacket(fromEp, type, payload, payloadLen);
        }
        return;
    }

    // 2. Explicit Disconnect
    if (type == MsgType::Disconnect) {
        if (payloadLen > 0) return; // Strict framing: Disconnect has no payload
        std::lock_guard<std::mutex> lock(m_stateMutex);
        auto it = m_peerStates.find(senderPeer);
        if (it == m_peerStates.end()) return;

        // Disconnect must carry a non-zero generation
        if (hdr->generationId == 0) return;

        // Verify source endpoint: spoofed Disconnect from another endpoint must NOT wipe state
        if (it->second.lastEndpoint.IsValid() && fromEp != it->second.lastEndpoint) {
            return;
        }

        // Verify generation: Disconnect must match either the local session generation (peer rejecting our outbound flow)
        // or remote session generation (peer closing their inbound flow).
        bool matchesLocalGen = (it->second.localGeneration != 0 && hdr->generationId == it->second.localGeneration);
        bool matchesRemoteGen = (it->second.hasRemoteGeneration && hdr->generationId == it->second.remoteGeneration);

        if (!matchesLocalGen && !matchesRemoteGen) {
            return; // Delayed / foreign generation Disconnect
        }

        m_peerStates.erase(it);
        CleanupPeerReassemblyLocked(senderPeer);
        return;
    }

    // 3. Data ACKs
    if (type == MsgType::DataAck) {
        if (payloadLen > 0) return; // Strict framing: DataAck has no payload
        std::lock_guard<std::mutex> lock(m_stateMutex);
        auto it = m_peerStates.find(senderPeer);
        if (it == m_peerStates.end()) return;
        auto& state = it->second;

        // P0 Validation 1: Verify source endpoint against registered session endpoint
        if (state.lastEndpoint.IsValid() && !IsSameOrEquivalentEndpoint(fromEp, state.lastEndpoint)) {
            return; // Reject spoofed ACK from unauthorized endpoint without mutating state
        }

        // P0 Validation 2: Verify generation correlation (strictly non-zero and matching local generation)
        if (hdr->generationId == 0 || hdr->generationId != state.localGeneration) {
            return; // Reject DataAck with zero or mismatched session generation
        }

        // P0 Validation 3: Cumulative ACK must not exceed next sequence out (modular comparison)
        if (SeqGe(hdr->ack, state.nextSequenceOut)) {
            return; // Future / falsified cumulative ACK
        }

        // P0 Validation 4: SACK mask must not reference sequences >= nextSequenceOut
        if (hdr->sackMask != 0) {
            for (uint32_t i = 0; i < 32; ++i) {
                if ((hdr->sackMask & (1u << i)) != 0) {
                    uint32_t sackSeq = hdr->ack + 1 + i;
                    if (SeqGe(sackSeq, state.nextSequenceOut)) {
                        return; // Manipulated SACK referencing untransmitted future sequence
                    }
                }
            }
        }

        auto now = std::chrono::steady_clock::now();
        state.lastAckRecvTime = now;
        state.lastActivityTime = now;
        state.lastReceivedTime = now;
        // Do NOT update state.lastEndpoint on ACK! Prevents unauthorized endpoint mutation.
        ProcessReliableAck(state, hdr->ack, hdr->sackMask);

        auto* listener = m_listener.load();
        if (listener) {
            listener->OnPeerActivity(senderPeer);
        }
        return;
    }

    // 4. Reliable Data Packets
    if (type == MsgType::DataReliable) {
        // Strict framing and metadata validation
        if ((hdr->flags & FLAG_RELIABLE) == 0) {
            return;
        }
        if (payloadLen > REFIX_MAX_FRAGMENT_PAYLOAD) {
            return; // Individual payload exceeds MTU chunk limit
        }

        // P0 Validation: DataReliable must always carry a non-zero session generation
        if (hdr->generationId == 0) {
            return; // Reject generation zero in reliable flows
        }

        bool isFrag = ((hdr->flags & FLAG_FRAGMENT) != 0);
        if (!isFrag) {
            if (hdr->fragTotal > 1 || hdr->fragIndex != 0 || (hdr->flags & FLAG_LAST_FRAGMENT) != 0) {
                return; // Inconsistent unfragmented metadata
            }
        } else {
            if (hdr->fragTotal == 0 || hdr->fragIndex >= hdr->fragTotal) {
                return; // Inconsistent fragmented metadata
            }
            if (hdr->fragIndex == hdr->fragTotal - 1) {
                if ((hdr->flags & FLAG_LAST_FRAGMENT) == 0) return;
            } else {
                if ((hdr->flags & FLAG_LAST_FRAGMENT) != 0) return;
            }
            if (static_cast<size_t>(hdr->fragTotal) * REFIX_MAX_FRAGMENT_PAYLOAD > REFIX_MAX_MESSAGE_SIZE + REFIX_MAX_FRAGMENT_PAYLOAD) {
                return; // Total message reconstruction limit exceeded
            }
        }

        std::vector<InboundPacket> readyPackets;
        {
            std::lock_guard<std::mutex> lock(m_stateMutex);
            auto now = std::chrono::steady_clock::now();
            auto it = TryAdmitPeerStateLocked(senderPeer, false, now);
            if (it == m_peerStates.end()) {
                return; // Peer admission rejected under capacity limit
            }
            auto& state = it->second;

            uint32_t seq = hdr->sequence;

            // RFC 1982 modular comparison (signed 32-bit half-space arithmetic modulo 2^32)
            int32_t genDiff = state.hasRemoteGeneration ? static_cast<int32_t>(hdr->generationId - state.remoteGeneration) : 1;

            // Reject obsolete generation from a prior session
            if (state.hasRemoteGeneration && genDiff < 0) {
                return;
            }

            // Reject out-of-order packet from new generation before seq 1 establishes session
            if (state.hasRemoteGeneration && genDiff > 0 && seq != 1) {
                return;
            }

            // P1 Active session endpoint hijacking protection:
            // Packets belonging to an active session MUST originate from state.lastEndpoint!
            // A foreign endpoint cannot hijack or reset an active session by presenting a higher generation,
            // unless the migration has been explicitly authorized or the previous session has timed out.
            bool isMigrationAuthorized = (m_endpointValidator && m_endpointValidator(senderPeer, fromEp)) ||
                                         (state.authorizedMigrationEndpoint.IsValid() && fromEp == state.authorizedMigrationEndpoint);
            if (state.lastEndpoint.IsValid() && !IsSameOrEquivalentEndpoint(fromEp, state.lastEndpoint)) {
                if (!isMigrationAuthorized && !state.timedOut) {
                    return; // Reject foreign endpoint attempt to hijack or reset active session
                }
            }

            // Remote sequence stream restart detection vs old duplicates
            if (!state.hasRemoteGeneration) {
                if (state.lastEndpoint.IsValid() && !IsSameOrEquivalentEndpoint(fromEp, state.lastEndpoint) && !isMigrationAuthorized) {
                    return;
                }
                state.remoteGeneration = hdr->generationId;
                state.hasRemoteGeneration = true;
                if (!state.lastEndpoint.IsValid() || IsSameOrEquivalentEndpoint(fromEp, state.lastEndpoint)) {
                    state.lastEndpoint = fromEp;
                }
                state.authorizedMigrationEndpoint = LanEndpoint{};
                genDiff = 0;
            }

            if (state.hasRemoteGeneration && genDiff > 0 && seq == 1) {
                // Authentically new generation! Peer reconnected or restarted a fresh session.
                state.remoteGeneration = hdr->generationId;
                state.expectedSequenceIn = 1;
                state.outOfOrderInbound.clear();
                state.lastEndpoint = fromEp;
                state.authorizedMigrationEndpoint = LanEndpoint{};
                CleanupPeerReassemblyLocked(senderPeer);
                state.timedOut = false;
                genDiff = 0;
            }

            // Old duplicate packet: reject before updating endpoint (RFC 1982 modular comparison)
            if (SeqLt(seq, state.expectedSequenceIn)) {
                uint32_t ackSeq = state.expectedSequenceIn - 1;
                uint32_t sackMask = CalculateSackMask(state.outOfOrderInbound, ackSeq);
                SendAckPacket(state.lastEndpoint, hdr->channel, ackSeq, sackMask, state.remoteGeneration);
                return;
            }

            // P0 Piggybacked ACKs Contract:
            // WireHeader contains generationId which identifies the peer's outbound stream.
            // It does not independently identify the generation of the local outbound stream being acknowledged.
            // Per protocol contract, piggybacked ACKs are not processed via ProcessReliableAck().
            // Outbound reliability and unackedOutbound retirement strictly require standalone DataAck datagrams.
            // The data payload of DataReliable remains completely valid and is processed normally below.

            // Validated packet belonging to current session
            state.lastDataRecvTime = now;
            state.lastActivityTime = now;
            state.lastReceivedTime = now;
            if (!state.lastEndpoint.IsValid() || IsSameOrEquivalentEndpoint(fromEp, state.lastEndpoint)) {
                state.lastEndpoint = fromEp;
            }
            state.timedOut = false;

            // Early check: if fragmented, verify compatibility with any existing assembler context
            if (isFrag) {
                auto fragKey = std::make_pair(senderPeer, hdr->fragmentMsgId);
                auto itFrag = m_fragmentMap.find(fragKey);
                if (itFrag != m_fragmentMap.end()) {
                    const auto& fa = itFrag->second;
                    if (hdr->fragIndex >= fa.totalFragments ||
                        hdr->fragTotal != fa.totalFragments ||
                        hdr->channel != fa.channel ||
                        ((hdr->flags & FLAG_RELIABLE) != 0) != fa.isReliable) {
                        // Reject incompatible fragment early: do not buffer OOO or emit SACK
                        return;
                    }
                }
            }

            if (SeqGt(seq, state.expectedSequenceIn)) {
                // Out-of-order packet: buffer in outOfOrderInbound and send immediate advisory SACK
                uint32_t seqDiff = seq - state.expectedSequenceIn;
                if (seqDiff < REFIX_MAX_OUT_OF_ORDER_INBOUND && state.outOfOrderInbound.size() < REFIX_MAX_OUT_OF_ORDER_INBOUND) {
                    InboundPacket pkt;
                    pkt.senderPeerId = senderPeer;
                    pkt.senderEndpoint = fromEp;
                    pkt.channel = hdr->channel;
                    pkt.isReliable = true;
                    pkt.sequence = seq;
                    pkt.flags = hdr->flags;
                    pkt.fragmentMsgId = hdr->fragmentMsgId;
                    pkt.sessionId = hdr->sessionId;
                    pkt.fragIndex = hdr->fragIndex;
                    pkt.fragTotal = hdr->fragTotal;
                    pkt.generationId = hdr->generationId;
                    pkt.wasSacked = true;
                    pkt.payload.assign(payload, payload + payloadLen);
                    state.outOfOrderInbound[seq] = std::move(pkt);
                }

                uint32_t ackSeq = state.expectedSequenceIn - 1;
                uint32_t sackMask = CalculateSackMask(state.outOfOrderInbound, ackSeq);
                SendAckPacket(state.lastEndpoint, hdr->channel, ackSeq, sackMask, state.remoteGeneration);
                return;
            }

            // In-order packet (seq == state.expectedSequenceIn)
            bool isFrag = ((hdr->flags & FLAG_FRAGMENT) != 0);
            if (!isFrag) {
                if (!m_listener.load()) {
                    std::lock_guard<std::mutex> qlock(m_inboundQueueMutex);
                    if (m_inboundQueue.size() >= REFIX_MAX_INBOUND_QUEUE_SIZE) {
                        m_inboundQueueDroppedPackets.fetch_add(1);
                        uint32_t ackSeq = state.expectedSequenceIn - 1;
                        uint32_t sackMask = CalculateSackMask(state.outOfOrderInbound, ackSeq);
                        SendAckPacket(state.lastEndpoint, hdr->channel, ackSeq, sackMask, state.remoteGeneration);
                        return;
                    }
                    InboundPacket pkt;
                    pkt.senderPeerId = senderPeer;
                    pkt.senderEndpoint = fromEp;
                    pkt.channel = hdr->channel;
                    pkt.isReliable = true;
                    pkt.sequence = seq;
                    pkt.flags = hdr->flags;
                    pkt.fragmentMsgId = hdr->fragmentMsgId;
                    pkt.sessionId = hdr->sessionId;
                    pkt.fragIndex = hdr->fragIndex;
                    pkt.fragTotal = hdr->fragTotal;
                    pkt.generationId = hdr->generationId;
                    pkt.payload.assign(payload, payload + payloadLen);
                    m_inboundQueue.push_back(std::move(pkt));
                } else {
                    InboundPacket pkt;
                    pkt.senderPeerId = senderPeer;
                    pkt.senderEndpoint = fromEp;
                    pkt.channel = hdr->channel;
                    pkt.isReliable = true;
                    pkt.sequence = seq;
                    pkt.flags = hdr->flags;
                    pkt.fragmentMsgId = hdr->fragmentMsgId;
                    pkt.sessionId = hdr->sessionId;
                    pkt.fragIndex = hdr->fragIndex;
                    pkt.fragTotal = hdr->fragTotal;
                    pkt.generationId = hdr->generationId;
                    pkt.payload.assign(payload, payload + payloadLen);
                    readyPackets.push_back(std::move(pkt));
                }
                state.expectedSequenceIn++;
                // Drain any contiguous candidates retained in outOfOrderInbound
                DrainRetainedInboundLocked(&state, readyPackets);
                if (!state.timedOut) {
                    uint32_t ackSeq = state.expectedSequenceIn - 1;
                    uint32_t sackMask = CalculateSackMask(state.outOfOrderInbound, ackSeq);
                    SendAckPacket(state.lastEndpoint, hdr->channel, ackSeq, sackMask, state.remoteGeneration);
                }
            } else {
                // Fragmented in-order candidate
                if (state.outOfOrderInbound.size() < REFIX_MAX_OUT_OF_ORDER_INBOUND) {
                    InboundPacket pkt;
                    pkt.senderPeerId = senderPeer;
                    pkt.senderEndpoint = fromEp;
                    pkt.channel = hdr->channel;
                    pkt.isReliable = true;
                    pkt.sequence = seq;
                    pkt.flags = hdr->flags;
                    pkt.fragmentMsgId = hdr->fragmentMsgId;
                    pkt.sessionId = hdr->sessionId;
                    pkt.fragIndex = hdr->fragIndex;
                    pkt.fragTotal = hdr->fragTotal;
                    pkt.generationId = hdr->generationId;
                    pkt.payload.assign(payload, payload + payloadLen);
                    state.outOfOrderInbound[seq] = std::move(pkt);
                }
                uint32_t prevExpected = state.expectedSequenceIn;
                DrainRetainedInboundLocked(&state, readyPackets);
                if (!state.timedOut) {
                    if (state.expectedSequenceIn == prevExpected) {
                        uint32_t ackSeq = state.expectedSequenceIn - 1;
                        uint32_t sackMask = CalculateSackMask(state.outOfOrderInbound, ackSeq);
                        SendAckPacket(state.lastEndpoint, hdr->channel, ackSeq, sackMask, state.remoteGeneration);
                    }
                }
            }
        } // release state lock

        auto* listener = m_listener.load();
        if (listener) {
            for (const auto& pkt : readyPackets) {
                listener->OnInboundData(pkt);
            }
        }
        return;
    }

    // 5. Unreliable Data Packets
    if (type == MsgType::DataUnreliable) {
        if ((hdr->flags & (FLAG_RELIABLE | FLAG_FRAGMENT | FLAG_LAST_FRAGMENT)) != 0) {
            return; // Inconsistent flags on unreliable packet
        }
        if (payloadLen > REFIX_MAX_UNRELIABLE_PAYLOAD) {
            return;
        }

        // Keep peer reliability state alive during active unreliable data streams
        {
            std::lock_guard<std::mutex> lock(m_stateMutex);
            auto it = m_peerStates.find(senderPeer);
            if (it != m_peerStates.end()) {
                auto now = std::chrono::steady_clock::now();
                it->second.lastActivityTime = now;
                it->second.lastReceivedTime = now;
            }
        }

        InboundPacket pkt;
        pkt.senderPeerId = senderPeer;
        pkt.senderEndpoint = fromEp;
        pkt.channel = hdr->channel;
        pkt.isReliable = false;
        pkt.sequence = 0;
        pkt.flags = 0;
        pkt.sessionId = 0;
        pkt.fragIndex = 0;
        pkt.fragTotal = 1;
        pkt.payload.assign(payload, payload + payloadLen);

        auto* listener = m_listener.load();
        if (!listener) {
            std::lock_guard<std::mutex> qlock(m_inboundQueueMutex);
            if (m_inboundQueue.size() < REFIX_MAX_INBOUND_QUEUE_SIZE) {
                m_inboundQueue.push_back(pkt);
            } else {
                m_inboundQueueDroppedPackets.fetch_add(1);
            }
        } else {
            listener->OnInboundData(pkt);
        }
        return;
    }
}

void LanTransport::ProcessReliableAck(PeerReliabilityState& state, uint32_t ackSeq, uint32_t sackMask) {
    auto& unacked = state.unackedOutbound;
    auto now = std::chrono::steady_clock::now();

    // 1. Remove all cumulatively acknowledged sequences <= ackSeq (RFC 1982 modular comparison)
    auto it = std::remove_if(unacked.begin(), unacked.end(), [&](const OutboundReliable& r) {
        if (SeqLe(r.sequence, ackSeq)) {
            auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - r.sendTime).count();
            if (elapsed > 0) {
                state.lastMeasuredRttMs = static_cast<uint32_t>(elapsed);
            }
            return true;
        }
        return false;
    });
    unacked.erase(it, unacked.end());

    // 2. Process selective ACK (SACK): dynamically update advisory reception state.
    // Cleared bits revoke SACK if the remote receiver dropped/reneged an OOO candidate.
    for (auto& r : unacked) {
        if (SeqGt(r.sequence, ackSeq)) {
            uint32_t diff = r.sequence - ackSeq - 1;
            if (diff < 32) {
                r.isSacked = ((sackMask & (1u << diff)) != 0);
            }
        }
    }
}

void LanTransport::SendAckPacket(const LanEndpoint& target, uint8_t channel, uint32_t ackSeq, uint32_t sackMask, uint32_t generationId) {
    if (!LanFirewall::Get().IsAllowedEndpoint(target)) return;

    WireHeader hdr{};
    hdr.magic = REFIX_WIRE_MAGIC;
    hdr.version = REFIX_WIRE_VERSION;
    hdr.msgType = static_cast<uint8_t>(MsgType::DataAck);
    hdr.flags = FLAG_HAS_ACK;
    hdr.SetSenderPeerId(m_localPeerId);
    hdr.generationId = generationId;
    hdr.fragmentMsgId = 0;
    hdr.channel = channel;
    hdr.ack = ackSeq;
    hdr.sackMask = sackMask;
    hdr.payloadLen = 0;

    sockaddr_in sin{};
    sin.sin_family = AF_INET;
    sin.sin_addr.s_addr = htonl(target.ipv4);
    sin.sin_port = htons(target.port);

    std::lock_guard<std::mutex> outLock(m_outputMutex);
    if (m_dataSocket == INVALID_SOCKET) return;

    WireSend(reinterpret_cast<const char*>(&hdr), sizeof(hdr),
             reinterpret_cast<const sockaddr*>(&sin), sizeof(sin));
}

void LanTransport::SendDisconnectPacketLocked(const LanEndpoint& target, uint32_t generationId) {
    if (!target.IsValid()) return;
    if (!LanFirewall::Get().IsAllowedEndpoint(target)) return;

    WireHeader dHdr{};
    dHdr.magic = REFIX_WIRE_MAGIC;
    dHdr.version = REFIX_WIRE_VERSION;
    dHdr.msgType = static_cast<uint8_t>(MsgType::Disconnect);
    dHdr.flags = 0;
    dHdr.SetSenderPeerId(m_localPeerId);
    dHdr.sessionId = 0;
    dHdr.channel = 0;
    dHdr.fragIndex = 0;
    dHdr.fragTotal = 1;
    dHdr.generationId = generationId;
    dHdr.sequence = 0;
    dHdr.ack = 0;
    dHdr.sackMask = 0;
    dHdr.payloadLen = 0;

    sockaddr_in sin{};
    sin.sin_family = AF_INET;
    sin.sin_addr.s_addr = htonl(target.ipv4);
    sin.sin_port = htons(target.port);

    std::lock_guard<std::mutex> outLock(m_outputMutex);
    if (m_dataSocket == INVALID_SOCKET) return;

    WireSend(reinterpret_cast<const char*>(&dHdr), sizeof(dHdr),
             reinterpret_cast<const sockaddr*>(&sin), sizeof(sin));
}

uint32_t LanTransport::CalculateSackMask(const std::map<uint32_t, InboundPacket>& ooo, uint32_t ackSeq) {
    uint32_t sackMask = 0;
    for (const auto& [bufferedSeq, _] : ooo) {
        if (SeqGt(bufferedSeq, ackSeq)) {
            uint32_t diff = bufferedSeq - ackSeq - 1;
            if (diff < 32) sackMask |= (1u << diff);
        }
    }
    return sackMask;
}

void LanTransport::DrainRetainedInboundLocked(PeerReliabilityState* targetPeer, std::vector<InboundPacket>& readyPackets) {
    auto drainSingle = [&](const PeerId& peerId, PeerReliabilityState& state) {
        if (state.outOfOrderInbound.empty()) return;
        auto now = std::chrono::steady_clock::now();
        bool advanced = false;

        while (!state.outOfOrderInbound.empty()) {
            auto itCandidate = state.outOfOrderInbound.find(state.expectedSequenceIn);
            if (itCandidate == state.outOfOrderInbound.end()) {
                break;
            }
            auto& cand = itCandidate->second;
            bool candIsFrag = ((cand.flags & FLAG_FRAGMENT) != 0);

            if (!candIsFrag) {
                if (!m_listener.load()) {
                    std::lock_guard<std::mutex> qlock(m_inboundQueueMutex);
                    if (m_inboundQueue.size() >= REFIX_MAX_INBOUND_QUEUE_SIZE) {
                        m_inboundQueueDroppedPackets.fetch_add(1);
                        break; // Queue full: hold back in outOfOrderInbound
                    }
                    m_inboundQueue.push_back(std::move(cand));
                } else {
                    readyPackets.push_back(std::move(cand));
                }
                state.expectedSequenceIn++;
                advanced = true;
                state.outOfOrderInbound.erase(itCandidate);
            } else {
                auto fragKey = std::make_pair(cand.senderPeerId, cand.fragmentMsgId);
                auto itFrag = m_fragmentMap.find(fragKey);
                size_t chunkLen = cand.payload.size();

                if (itFrag == m_fragmentMap.end()) {
                    size_t peerContextCount = 0;
                    for (const auto& kv : m_fragmentMap) {
                        if (kv.first.first == cand.senderPeerId) peerContextCount++;
                    }
                    if (peerContextCount >= REFIX_MAX_PEER_REASSEMBLY_CONTEXTS) {
                        EvictOldestReassemblyContextLocked(&cand.senderPeerId);
                    }
                    if (m_fragmentMap.size() >= REFIX_MAX_REASSEMBLY_CONTEXTS) {
                        EvictOldestReassemblyContextLocked(nullptr);
                    }

                    auto pIt = m_peerReassemblyBytes.find(cand.senderPeerId);
                    size_t currentPeerBytes = (pIt != m_peerReassemblyBytes.end()) ? pIt->second : 0;
                    if (m_globalReassemblyBytes + chunkLen > REFIX_MAX_GLOBAL_REASSEMBLY_MEM ||
                        currentPeerBytes + chunkLen > REFIX_MAX_PEER_REASSEMBLY_MEM) {
                        if (cand.wasSacked) {
                            // SACKed candidate: sender suppressed retransmissions, must remain recoverable in outOfOrderInbound
                            break;
                        } else {
                            // In-order candidate arriving while budget saturated: sender has not received SACK and will retransmit
                            state.outOfOrderInbound.erase(itCandidate);
                            break;
                        }
                    }

                    FragmentAssembler fa;
                    fa.totalFragments = cand.fragTotal;
                    fa.channel = cand.channel;
                    fa.isReliable = cand.isReliable;
                    fa.sessionId = cand.fragmentMsgId;
                    fa.senderPeerId = cand.senderPeerId;
                    fa.allocatedBytes = 0;
                    fa.fragments.resize(cand.fragTotal);
                    fa.received.resize(cand.fragTotal, false);
                    fa.startTime = now;
                    fa.lastActivityTime = now;
                    itFrag = m_fragmentMap.emplace(fragKey, std::move(fa)).first;
                }

                auto& fa = itFrag->second;

                // Section 6: Incompatible metadata handling policy
                if (cand.fragIndex >= fa.totalFragments ||
                    cand.fragTotal != fa.totalFragments ||
                    cand.channel != fa.channel ||
                    cand.isReliable != fa.isReliable) {
                    // Policy: Reject incompatible datagram without confirming sequence or corrupting valid context.
                    // If candidate was previously SACKed, send an immediate advisory ACK with updated SACK mask
                    // so sender clears isSacked and can recover rather than permanently stalling.
                    PeerId senderPeerId = cand.senderPeerId;
                    bool wasSacked = cand.wasSacked;
                    state.outOfOrderInbound.erase(itCandidate);
                    if (wasSacked) {
                        uint32_t ackSeq = state.expectedSequenceIn - 1;
                        uint32_t sackMask = CalculateSackMask(state.outOfOrderInbound, ackSeq);
                        SendAckPacket(state.lastEndpoint, 0, ackSeq, sackMask, state.remoteGeneration);
                    }
                    ReleaseReassemblyContextLocked(itFrag);
                    uint32_t termGen = (state.remoteGeneration != 0) ? state.remoteGeneration : state.localGeneration;
                    SendDisconnectPacketLocked(state.lastEndpoint, termGen);
                    state.outOfOrderInbound.clear();
                    CleanupPeerReassemblyLocked(senderPeerId);
                    state.timedOut = true;
                    break;
                }

                // Duplicate fragment within active context
                if (cand.fragIndex < fa.received.size() && fa.received[cand.fragIndex]) {
                    fa.lastActivityTime = now;
                    state.outOfOrderInbound.erase(itCandidate);
                    state.expectedSequenceIn++;
                    advanced = true;
                    continue;
                }

                // Reconstruction limit (256 KB)
                if (fa.allocatedBytes + chunkLen > REFIX_MAX_MESSAGE_SIZE) {
                    PeerId senderPeerId = cand.senderPeerId;
                    bool wasSacked = cand.wasSacked;
                    ReleaseReassemblyContextLocked(itFrag);
                    state.outOfOrderInbound.erase(itCandidate);
                    if (wasSacked) {
                        uint32_t ackSeq = state.expectedSequenceIn - 1;
                        uint32_t sackMask = CalculateSackMask(state.outOfOrderInbound, ackSeq);
                        SendAckPacket(state.lastEndpoint, 0, ackSeq, sackMask, state.remoteGeneration);
                    }
                    uint32_t termGen = (state.remoteGeneration != 0) ? state.remoteGeneration : state.localGeneration;
                    SendDisconnectPacketLocked(state.lastEndpoint, termGen);
                    state.outOfOrderInbound.clear();
                    CleanupPeerReassemblyLocked(senderPeerId);
                    state.timedOut = true;
                    break;
                }

                auto pIt2 = m_peerReassemblyBytes.find(cand.senderPeerId);
                size_t currentPeerBytes2 = (pIt2 != m_peerReassemblyBytes.end()) ? pIt2->second : 0;
                if (m_globalReassemblyBytes + chunkLen > REFIX_MAX_GLOBAL_REASSEMBLY_MEM ||
                    currentPeerBytes2 + chunkLen > REFIX_MAX_PEER_REASSEMBLY_MEM) {
                    if (cand.wasSacked) {
                        // SACKed candidate: sender suppressed retransmissions, must remain recoverable in outOfOrderInbound
                        break;
                    } else {
                        // In-order candidate arriving while budget saturated: sender has not received SACK and will retransmit
                        state.outOfOrderInbound.erase(itCandidate);
                        break;
                    }
                }

                bool willComplete = true;
                for (size_t fi = 0; fi < fa.received.size(); ++fi) {
                    if (fi != cand.fragIndex && !fa.received[fi]) {
                        willComplete = false;
                        break;
                    }
                }

                if (willComplete && !m_listener.load()) {
                    std::lock_guard<std::mutex> qlock(m_inboundQueueMutex);
                    if (m_inboundQueue.size() >= REFIX_MAX_INBOUND_QUEUE_SIZE) {
                        m_inboundQueueDroppedPackets.fetch_add(1);
                        break; // Queue full: hold back completing fragment
                    }
                }

                fa.fragments[cand.fragIndex] = std::move(cand.payload);
                fa.received[cand.fragIndex] = true;
                fa.allocatedBytes += chunkLen;
                m_globalReassemblyBytes += chunkLen;
                m_peerReassemblyBytes[cand.senderPeerId] += chunkLen;
                fa.lastActivityTime = now;
                state.expectedSequenceIn++;
                advanced = true;

                if (willComplete) {
                    InboundPacket fullMsg;
                    fullMsg.senderPeerId = cand.senderPeerId;
                    fullMsg.senderEndpoint = cand.senderEndpoint;
                    fullMsg.channel = fa.channel;
                    fullMsg.isReliable = fa.isReliable;
                    fullMsg.sequence = cand.sequence;
                    fullMsg.fragmentMsgId = cand.fragmentMsgId;
                    fullMsg.sessionId = cand.sessionId;
                    fullMsg.generationId = cand.generationId;
                    fullMsg.payload.reserve(fa.allocatedBytes);
                    for (auto& chunk : fa.fragments) {
                        fullMsg.payload.insert(fullMsg.payload.end(), chunk.begin(), chunk.end());
                    }
                    ReleaseReassemblyContextLocked(itFrag);

                    if (!m_listener.load()) {
                        std::lock_guard<std::mutex> qlock(m_inboundQueueMutex);
                        m_inboundQueue.push_back(std::move(fullMsg));
                    } else {
                        readyPackets.push_back(std::move(fullMsg));
                    }
                }

                state.outOfOrderInbound.erase(itCandidate);
            }
        }

        if (advanced) {
            uint32_t ackSeq = state.expectedSequenceIn - 1;
            uint32_t sackMask = CalculateSackMask(state.outOfOrderInbound, ackSeq);
            SendAckPacket(state.lastEndpoint, 0, ackSeq, sackMask, state.remoteGeneration);
        }
    };

    if (targetPeer) {
        for (auto& [pId, pState] : m_peerStates) {
            if (&pState == targetPeer) {
                drainSingle(pId, pState);
                break;
            }
        }
    } else {
        for (auto& [pId, pState] : m_peerStates) {
            drainSingle(pId, pState);
        }
    }
}

void LanTransport::CheckRetransmissionsAndTimeouts() {
    std::vector<std::pair<PeerId, LanEndpoint>> timedOutPeers;
    std::vector<InboundPacket> readyPackets;
    {
        std::lock_guard<std::mutex> lock(m_stateMutex);
        auto now = std::chrono::steady_clock::now();

        // Expire incomplete fragment assemblers using unified 10s sliding inactivity window
        PruneExpiredFragmentsLocked(now);

        // Attempt drain of any retained packets that became processable
        DrainRetainedInboundLocked(nullptr, readyPackets);

        for (auto& [peerId, state] : m_peerStates) {
            if (state.timedOut) continue;

            size_t peerRetransmits = 0;
            constexpr size_t kMaxPeerRetransmitsPerTick = 16;

            for (auto it = state.unackedOutbound.begin(); it != state.unackedOutbound.end();) {
                if (peerRetransmits >= kMaxPeerRetransmitsPerTick) break;
                auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - it->sendTime).count();
#if REFIX_STEAM_LINK
                const bool isVirtual = steamlink::IsVirtual(it->target.ipv4);
#else
                const bool isVirtual = false;
#endif
                const long long baseRtoMs = isVirtual ? 250LL : 120LL;
                const uint32_t expShift = (std::min)(static_cast<uint32_t>(it->retries), 3u);
                const long long rtoMs = (std::min)(2000LL, baseRtoMs << expShift);
                if (elapsed > rtoMs) {
                    if (it->isSacked) {
                        // Advisory selective ACK: remote peer already holds it in outOfOrderInbound.
                        // Suppress redundant retransmission while awaiting cumulative ACK.
                        if (elapsed < 1200) {
                            ++it;
                            continue;
                        }
                        it->isSacked = false;
                    }
                    it->retries++;
                    const uint32_t maxRetries = isVirtual ? 24u : 40u;
                    if (it->retries > maxRetries) {
                        timedOutPeers.emplace_back(peerId, it->target);
                        state.unackedOutbound.clear();
                        state.timedOut = true;
                        break;
                    }
                    it->sendTime = now;
                    peerRetransmits++;
                    sockaddr_in sin{};
                    sin.sin_family = AF_INET;
                    sin.sin_addr.s_addr = htonl(it->target.ipv4);
                    sin.sin_port = htons(it->target.port);

                    {
                        std::lock_guard<std::mutex> outLock(m_outputMutex);
                        if (m_dataSocket != INVALID_SOCKET) {
                            WireSend(reinterpret_cast<const char*>(it->packetBytes.data()),
                                   static_cast<int>(it->packetBytes.size()),
                                   reinterpret_cast<const sockaddr*>(&sin), sizeof(sin));
                        }
                    }
                    ++it;
                } else {
                    ++it;
                }
            }
        }

        // Clean up inactive/timed out peer states with no pending ARQ or reassembly
        PruneInactivePeerStatesLocked(now);
    }

    auto* listener = m_listener.load();
    if (listener) {
        for (const auto& pkt : readyPackets) {
            listener->OnInboundData(pkt);
        }
        for (const auto& [pId, target] : timedOutPeers) {
            listener->OnPeerTimeout(pId, target);
        }
    }
}

bool LanTransport::BroadcastDiscoveryPacket(MsgType type, const void* data, size_t len, uint16_t targetPort) {
    std::vector<uint8_t> buffer(sizeof(WireHeader) + len);
    auto* hdr = reinterpret_cast<WireHeader*>(buffer.data());
    hdr->magic = REFIX_WIRE_MAGIC;
    hdr->version = REFIX_WIRE_VERSION;
    hdr->msgType = static_cast<uint8_t>(type);
    hdr->flags = 0;
    {
        std::lock_guard<std::mutex> lock(m_stateMutex);
        hdr->SetSenderPeerId(m_localPeerId);
    }
    hdr->sessionId = 0;
    hdr->channel = 0;
    hdr->fragIndex = 0;
    hdr->fragTotal = 1;
    hdr->generationId = 0;
    hdr->sequence = 0;
    hdr->ack = 0;
    hdr->sackMask = 0;
    hdr->payloadLen = static_cast<uint16_t>(len);

    if (len > 0 && data) {
        std::memcpy(buffer.data() + sizeof(WireHeader), data, len);
    }

    const std::vector<LanEndpoint> knownPeers = GetKnownPeerEndpoints();
    std::vector<refix_vpn::EligibleInterface> eligibleCopy;
    std::vector<uint32_t> vpnDirectPeers;
    std::vector<uint32_t> vpnPacedProbes;
    {
        std::lock_guard<std::mutex> dlock(m_discoveryNetMutex);
        if (m_lastDiscoveryRefreshMs == 0 || (GetTickCount64() - m_lastDiscoveryRefreshMs) > 15000) {
            RefreshDiscoveryInterfacesLocked();
        }
        eligibleCopy = m_eligibleInterfaces;
        vpnDirectPeers = m_vpnDirectPeers;
        if (!m_vpnSubnetProbes.empty()) {
            // Probe at most 1 subnet slice per discovery tick (~64 hosts) to stay zero-spam
            static size_t s_subnetRoundRobin = 0;
            size_t idx = s_subnetRoundRobin % m_vpnSubnetProbes.size();
            ++s_subnetRoundRobin;
            auto& probe = m_vpnSubnetProbes[idx];
            uint32_t nextCur = probe.cursor;
            vpnPacedProbes = refix_vpn::GeneratePacedSubnetProbeSlice(
                probe.networkHostOrder, probe.prefixLen, probe.localIpHostOrder, probe.cursor, 64, &nextCur);
            probe.cursor = nextCur;
        }
    }

    std::lock_guard<std::mutex> outLock(m_outputMutex);
    if (!m_running.load() || m_dataSocket == INVALID_SOCKET) return false;

    auto sendToPort = [&](uint16_t p) {
        auto sendToTarget = [&](uint32_t ip) {
            sockaddr_in sin{};
            sin.sin_family = AF_INET;
            sin.sin_addr.s_addr = htonl(ip);
            sin.sin_port = htons(p);
            WireSend(reinterpret_cast<const char*>(buffer.data()),
                   static_cast<int>(buffer.size()),
                   reinterpret_cast<const sockaddr*>(&sin), sizeof(sin));
        };
        // 1. Multicast Group (239.255.71.84) - ONLY when multicast group successfully joined!
        if (m_multicastJoined) {
            sendToTarget(0xEFFF4754);
            // Explicitly emit multicast datagram out secondary/VPN eligible interfaces too.
            for (const auto& iface : eligibleCopy) {
                if (iface.ipHostOrder != 0 && iface.ipHostOrder != 0x7F000001u &&
                    iface.ipHostOrder != m_localDataEndpoint.ipv4 &&
                    (iface.isGamingVpn || iface.broadcastHostOrder != 0)) {
                    struct in_addr mcastIf{};
                    mcastIf.s_addr = htonl(iface.ipHostOrder);
                    if (setsockopt(m_dataSocket, IPPROTO_IP, IP_MULTICAST_IF,
                                   reinterpret_cast<const char*>(&mcastIf), sizeof(mcastIf)) == 0) {
                        sendToTarget(0xEFFF4754);
                    }
                }
            }
            if (m_localDataEndpoint.ipv4 != 0 && m_localDataEndpoint.ipv4 != 0x7F000001u) {
                struct in_addr restoreIf{};
                restoreIf.s_addr = htonl(m_localDataEndpoint.ipv4);
                setsockopt(m_dataSocket, IPPROTO_IP, IP_MULTICAST_IF,
                           reinterpret_cast<const char*>(&restoreIf), sizeof(restoreIf));
            }
        }
        // 2. Limited Broadcast (255.255.255.255) - omit if user pinned a non-default adapter so other NICs aren't leaked
        if (!m_isAdapterPinned || m_pinnedIsWindowsBestRoute) {
            sendToTarget(0xFFFFFFFF);
        }
        // 3. Localhost (127.0.0.1)
        sendToTarget(0x7F000001);
        // 4. Local adapter IP, real subnet broadcast, and secondary eligible interface broadcasts
        uint32_t primaryBcast = 0;
        if (m_localDataEndpoint.ipv4 != 0 && m_localDataEndpoint.ipv4 != 0x7F000001) {
            sendToTarget(m_localDataEndpoint.ipv4);
            if (m_localPrefixLen >= 1 && m_localPrefixLen < 31) {
                uint32_t mask = (~0u) << (32 - m_localPrefixLen);
                primaryBcast = m_localDataEndpoint.ipv4 | ~mask;
                sendToTarget(primaryBcast);
            }
        }
        for (uint32_t bcastIp : m_interfaceBroadcasts) {
            if (bcastIp != 0 && bcastIp != 0xFFFFFFFF && bcastIp != primaryBcast) {
                sendToTarget(bcastIp);
            }
        }
    };

#if REFIX_STEAM_LINK
    steamlink::Broadcast(m_localDataEndpoint.port, 0, buffer.data(), buffer.size());
#endif
    if (targetPort != 0) {
        sendToPort(targetPort);
    } else {
        sendToPort(m_discoveryPort);
        for (uint16_t altPort : REFIX_FALLBACK_DISCOVERY_PORTS) {
            if (altPort != m_discoveryPort) {
                sendToPort(altPort);
            }
        }
    }

    // 5. Custom broadcast targets (e.g. ZeroTier, Tailscale, Radmin VPN endpoints)
    // Port-less entries sweep the primary discovery port and the first 6 fallback ports
    // so multi-instance or occupied-port peers still receive discovery packets.
    std::vector<LanEndpoint> customTargets;
    {
        std::lock_guard<std::mutex> lock(m_customBroadcastMutex);
        customTargets = m_customBroadcastEndpoints;
    }
    if (!customTargets.empty()) {
        std::unordered_set<uint64_t> sentKeys;
        auto sendCustom = [&](uint32_t ipv4, uint16_t dstPort) {
            uint64_t key = (static_cast<uint64_t>(ipv4) << 16) | dstPort;
            if (!sentKeys.insert(key).second) return;
            sockaddr_in sin{};
            sin.sin_family = AF_INET;
            sin.sin_addr.s_addr = htonl(ipv4);
            sin.sin_port = htons(dstPort);
            WireSend(reinterpret_cast<const char*>(buffer.data()),
                     static_cast<int>(buffer.size()),
                     reinterpret_cast<const sockaddr*>(&sin), sizeof(sin));
        };
        for (const auto& ep : customTargets) {
            if (ep.ipv4 == 0) continue;
            if (ep.port != 0) {
                sendCustom(ep.ipv4, ep.port);
            } else if (targetPort != 0) {
                sendCustom(ep.ipv4, targetPort);
            } else {
                sendCustom(ep.ipv4, m_discoveryPort);
                constexpr size_t kCustomFallbackSweep = 6;
                for (size_t i = 0; i < kCustomFallbackSweep && i < (sizeof(REFIX_FALLBACK_DISCOVERY_PORTS) / sizeof(REFIX_FALLBACK_DISCOVERY_PORTS[0])); ++i) {
                    sendCustom(ep.ipv4, REFIX_FALLBACK_DISCOVERY_PORTS[i]);
                }
            }
        }
    }

    // 6. Layer-3 / mesh VPN unicast discovery (EasyTier, Tailscale, WireGuard, Radmin, ZeroTier):
    // send unicast discovery to already-known peers, kernel VPN host routes / ARP neighbors,
    // and one paced /24../30 subnet slice per tick when broadcast/multicast is unrouted.
    if (!knownPeers.empty() || !vpnDirectPeers.empty() || !vpnPacedProbes.empty()) {
        std::unordered_set<uint64_t> sentUnicast;
        auto sendUnicast = [&](uint32_t ipv4, uint16_t dstPort) {
            if (ipv4 == 0 || dstPort == 0 || IsLocalHostInterfaceIp(ipv4)) return;
            uint64_t key = (static_cast<uint64_t>(ipv4) << 16) | dstPort;
            if (!sentUnicast.insert(key).second) return;
            sockaddr_in sin{};
            sin.sin_family = AF_INET;
            sin.sin_addr.s_addr = htonl(ipv4);
            sin.sin_port = htons(dstPort);
            WireSend(reinterpret_cast<const char*>(buffer.data()),
                     static_cast<int>(buffer.size()),
                     reinterpret_cast<const sockaddr*>(&sin), sizeof(sin));
        };
        const uint16_t baseDiscPort = (targetPort != 0) ? targetPort : m_discoveryPort;
        for (const auto& kp : knownPeers) {
            if (kp.ipv4 != 0 && !IsLocalHostInterfaceIp(kp.ipv4)) {
                sendUnicast(kp.ipv4, baseDiscPort);
                if (kp.port != 0) sendUnicast(kp.ipv4, kp.port);
            }
        }
        for (uint32_t vpnIp : vpnDirectPeers) {
            sendUnicast(vpnIp, baseDiscPort);
            if (targetPort == 0) {
                for (size_t i = 0; i < 4 && i < (sizeof(REFIX_FALLBACK_DISCOVERY_PORTS) / sizeof(REFIX_FALLBACK_DISCOVERY_PORTS[0])); ++i) {
                    sendUnicast(vpnIp, REFIX_FALLBACK_DISCOVERY_PORTS[i]);
                }
            }
        }
        for (uint32_t probeIp : vpnPacedProbes) {
            sendUnicast(probeIp, baseDiscPort);
        }
    }

    return true;
}

bool LanTransport::BroadcastDiscovery(const void* data, size_t len, uint16_t targetPort) {
    return BroadcastDiscoveryPacket(MsgType::DiscoveryBeacon, data, len, targetPort);
}

bool LanTransport::BroadcastDiscoveryQuery(const void* data, size_t len, uint16_t targetPort) {
    return BroadcastDiscoveryPacket(MsgType::DiscoveryQuery, data, len, targetPort);
}

bool LanTransport::BroadcastLobbyAnnouncement(const void* data, size_t len, uint16_t targetPort) {
    return BroadcastDiscoveryPacket(MsgType::LobbyAnnouncement, data, len, targetPort);
}

bool LanTransport::BroadcastLobbyQuery(const void* data, size_t len, uint16_t targetPort) {
    return BroadcastDiscoveryPacket(MsgType::LobbyQuery, data, len, targetPort);
}

bool LanTransport::SendDiscoveryPacket(MsgType type, const LanEndpoint& target, const void* data, size_t len) {
    if (!LanFirewall::Get().IsAllowedEndpoint(target)) return false;

    std::vector<uint8_t> buffer(sizeof(WireHeader) + len);
    auto* hdr = reinterpret_cast<WireHeader*>(buffer.data());
    hdr->magic = REFIX_WIRE_MAGIC;
    hdr->version = REFIX_WIRE_VERSION;
    hdr->msgType = static_cast<uint8_t>(type);
    hdr->flags = 0;
    {
        std::lock_guard<std::mutex> lock(m_stateMutex);
        hdr->SetSenderPeerId(m_localPeerId);
    }
    hdr->channel = 0;
    hdr->payloadLen = static_cast<uint16_t>(len);

    if (len > 0 && data) {
        std::memcpy(buffer.data() + sizeof(WireHeader), data, len);
    }

    sockaddr_in sin{};
    sin.sin_family = AF_INET;
    sin.sin_addr.s_addr = htonl(target.ipv4);
    sin.sin_port = htons(target.port);

    std::lock_guard<std::mutex> outLock(m_outputMutex);
    if (!m_running.load() || m_dataSocket == INVALID_SOCKET) return false;

    int sent = WireSend(reinterpret_cast<const char*>(buffer.data()),
                      static_cast<int>(buffer.size()),
                      reinterpret_cast<const sockaddr*>(&sin), sizeof(sin));
    return sent > 0;
}

bool LanTransport::SendDiscoveryResponse(const LanEndpoint& target, const void* data, size_t len) {
    if (!LanFirewall::Get().IsAllowedEndpoint(target)) return false;

    std::vector<uint8_t> buffer(sizeof(WireHeader) + len);
    auto* hdr = reinterpret_cast<WireHeader*>(buffer.data());
    hdr->magic = REFIX_WIRE_MAGIC;
    hdr->version = REFIX_WIRE_VERSION;
    hdr->msgType = static_cast<uint8_t>(MsgType::DiscoveryResponse);
    hdr->flags = 0;
    {
        std::lock_guard<std::mutex> lock(m_stateMutex);
        hdr->SetSenderPeerId(m_localPeerId);
    }
    hdr->channel = 0;
    hdr->payloadLen = static_cast<uint16_t>(len);

    if (len > 0 && data) {
        std::memcpy(buffer.data() + sizeof(WireHeader), data, len);
    }

    sockaddr_in sin{};
    sin.sin_family = AF_INET;
    sin.sin_addr.s_addr = htonl(target.ipv4);
    sin.sin_port = htons(target.port);

    std::lock_guard<std::mutex> outLock(m_outputMutex);
    if (!m_running.load() || m_dataSocket == INVALID_SOCKET) return false;

    int sent = WireSend(reinterpret_cast<const char*>(buffer.data()),
                      static_cast<int>(buffer.size()),
                      reinterpret_cast<const sockaddr*>(&sin), sizeof(sin));
    return sent > 0;
}

LanSendResult LanTransport::SendUnreliableDetailed(const LanEndpoint& target, uint8_t channel, const void* data, size_t len) {
    if (!m_running.load() || m_dataSocket == INVALID_SOCKET) {
        return LanSendResult::SocketClosed;
    }

    if (!target.IsValid()) {
        return LanSendResult::InvalidParam;
    }

    if (!LanFirewall::Get().IsAllowedEndpoint(target)) {
        LanFirewall::Get().RecordBlockedEgress();
        return LanSendResult::FirewallBlocked;
    }

    if (len > REFIX_MAX_UNRELIABLE_PAYLOAD) {
        return LanSendResult::MessageTooLarge;
    }

    if (len > 0 && data == nullptr) {
        return LanSendResult::InvalidParam;
    }

    std::vector<uint8_t> buffer(sizeof(WireHeader) + len);
    auto* hdr = reinterpret_cast<WireHeader*>(buffer.data());
    hdr->magic = REFIX_WIRE_MAGIC;
    hdr->version = REFIX_WIRE_VERSION;
    hdr->msgType = static_cast<uint8_t>(MsgType::DataUnreliable);
    hdr->flags = 0;
    {
        std::lock_guard<std::mutex> lock(m_stateMutex);
        hdr->SetSenderPeerId(m_localPeerId);
    }
    hdr->sessionId = 0;
    hdr->channel = channel;
    hdr->fragIndex = 0;
    hdr->fragTotal = 1;
    hdr->generationId = 0;
    hdr->sequence = 0;
    hdr->ack = 0;
    hdr->sackMask = 0;
    hdr->payloadLen = static_cast<uint16_t>(len);

    if (len > 0 && data) {
        std::memcpy(buffer.data() + sizeof(WireHeader), data, len);
    }

    sockaddr_in sin{};
    sin.sin_family = AF_INET;
    sin.sin_addr.s_addr = htonl(target.ipv4);
    sin.sin_port = htons(target.port);

    std::lock_guard<std::mutex> outLock(m_outputMutex);
    if (!m_running.load() || m_dataSocket == INVALID_SOCKET) {
        return LanSendResult::SocketClosed;
    }

    int sent = WireSend(reinterpret_cast<const char*>(buffer.data()),
                      static_cast<int>(buffer.size()),
                      reinterpret_cast<const sockaddr*>(&sin), sizeof(sin));
    return (sent > 0) ? LanSendResult::Success : LanSendResult::SocketError;
}

bool LanTransport::SendUnreliable(const LanEndpoint& target, uint8_t channel, const void* data, size_t len) {
    return SendUnreliableDetailed(target, channel, data, len) == LanSendResult::Success;
}

LanSendResult LanTransport::SendReliableDetailed(const PeerId& targetPeer, const LanEndpoint& target, uint8_t channel, const void* data, size_t len) {
    if (!targetPeer.IsValid() || !target.IsValid()) {
        return LanSendResult::InvalidParam;
    }

    if (!LanFirewall::Get().IsAllowedEndpoint(target)) {
        LanFirewall::Get().RecordBlockedEgress();
        return LanSendResult::FirewallBlocked;
    }

    if (len > REFIX_MAX_MESSAGE_SIZE) {
        return LanSendResult::MessageTooLarge;
    }

    if (len > 0 && data == nullptr) {
        return LanSendResult::InvalidParam;
    }

    if (!m_running.load() || m_dataSocket == INVALID_SOCKET) {
        return LanSendResult::SocketClosed;
    }

    size_t totalFrags = (len == 0) ? 1 : ((len + REFIX_MAX_FRAGMENT_PAYLOAD - 1) / REFIX_MAX_FRAGMENT_PAYLOAD);
    if (totalFrags == 0 || totalFrags > 255) {
        return LanSendResult::InvalidParam;
    }

    std::lock_guard<std::mutex> lock(m_stateMutex);
    auto now = std::chrono::steady_clock::now();
    auto it = TryAdmitPeerStateLocked(targetPeer, true, now);
    if (it == m_peerStates.end()) {
        return LanSendResult::PeerTableFull;
    }
    auto& state = it->second;

    // P1: ARQ Outbound Window Limit (REFIX_MAX_UNACKED_OUTBOUND = 512 datagrams per peer)
    // Enforce that all fragments can be admitted before allocating sequence numbers or transmitting.
    if (state.unackedOutbound.size() + totalFrags > REFIX_MAX_UNACKED_OUTBOUND) {
        return LanSendResult::QueueFull;
    }

    if (state.localGeneration == 0) {
        state.localGeneration = m_localGenerationCounter.fetch_add(1);
        if (state.localGeneration == 0) state.localGeneration = m_localGenerationCounter.fetch_add(1);
    }
    state.lastSendTime = now;
    state.lastActivityTime = now;
    state.lastReceivedTime = now;
    state.lastEndpoint = target;
    state.timedOut = false;

    sockaddr_in sin{};
    sin.sin_family = AF_INET;
    sin.sin_addr.s_addr = htonl(target.ipv4);
    sin.sin_port = htons(target.port);

    if (len <= REFIX_MAX_FRAGMENT_PAYLOAD) {
        uint32_t seq = state.nextSequenceOut++;

        std::vector<uint8_t> buffer(sizeof(WireHeader) + len);
        auto* hdr = reinterpret_cast<WireHeader*>(buffer.data());
        hdr->magic = REFIX_WIRE_MAGIC;
        hdr->version = REFIX_WIRE_VERSION;
        hdr->msgType = static_cast<uint8_t>(MsgType::DataReliable);
        hdr->flags = FLAG_RELIABLE;
        hdr->SetSenderPeerId(m_localPeerId);
        hdr->sessionId = 0;
        hdr->channel = channel;
        hdr->fragIndex = 0;
        hdr->fragTotal = 1;
        hdr->generationId = state.localGeneration;
        hdr->sequence = seq;
        hdr->ack = state.expectedSequenceIn - 1;
        hdr->sackMask = 0;
        hdr->payloadLen = static_cast<uint16_t>(len);

        if (len > 0 && data) {
            std::memcpy(buffer.data() + sizeof(WireHeader), data, len);
        }

        OutboundReliable out;
        out.sequence = seq;
        out.channel = channel;
        out.target = target;
        out.targetPeer = targetPeer;
        out.packetBytes = buffer;
        out.sendTime = std::chrono::steady_clock::now();
        out.retries = 0;
        state.unackedOutbound.push_back(out);

        int sent = 0;
        {
            std::lock_guard<std::mutex> outLock(m_outputMutex);
            if (m_dataSocket == INVALID_SOCKET) {
                state.unackedOutbound.pop_back();
                state.nextSequenceOut--;
                return LanSendResult::SocketClosed;
            }
            sent = WireSend(reinterpret_cast<const char*>(buffer.data()),
                          static_cast<int>(buffer.size()),
                          reinterpret_cast<const sockaddr*>(&sin), sizeof(sin));
        }

        if (sent == SOCKET_ERROR) {
            state.unackedOutbound.pop_back();
            state.nextSequenceOut--;
            return LanSendResult::SocketError;
        }
        return LanSendResult::Success;
    }

    // Application-level fragmentation for payloads > REFIX_MAX_FRAGMENT_PAYLOAD
    uint8_t fragTotal = static_cast<uint8_t>(totalFrags);
    uint32_t msgId = state.nextMessageIdOut++;

    const auto* srcPtr = reinterpret_cast<const uint8_t*>(data);
    size_t bytesRemaining = len;
    size_t offset = 0;
    uint32_t startSeq = state.nextSequenceOut;

    std::vector<OutboundReliable> preparedFrags;
    preparedFrags.reserve(fragTotal);

    for (uint8_t i = 0; i < fragTotal; ++i) {
        size_t chunkLen = (std::min)(static_cast<size_t>(REFIX_MAX_FRAGMENT_PAYLOAD), bytesRemaining);
        uint32_t seq = state.nextSequenceOut++;

        std::vector<uint8_t> buffer(sizeof(WireHeader) + chunkLen);
        auto* hdr = reinterpret_cast<WireHeader*>(buffer.data());
        hdr->magic = REFIX_WIRE_MAGIC;
        hdr->version = REFIX_WIRE_VERSION;
        hdr->msgType = static_cast<uint8_t>(MsgType::DataReliable);
        hdr->flags = FLAG_RELIABLE | FLAG_FRAGMENT;
        if (i == fragTotal - 1) {
            hdr->flags |= FLAG_LAST_FRAGMENT;
        }
        hdr->SetSenderPeerId(m_localPeerId);
        hdr->sessionId = msgId;
        hdr->channel = channel;
        hdr->fragIndex = i;
        hdr->fragTotal = fragTotal;
        hdr->generationId = state.localGeneration;
        hdr->sequence = seq;
        hdr->ack = state.expectedSequenceIn - 1;
        hdr->sackMask = 0;
        hdr->payloadLen = static_cast<uint16_t>(chunkLen);

        if (chunkLen > 0 && srcPtr) {
            std::memcpy(buffer.data() + sizeof(WireHeader), srcPtr + offset, chunkLen);
        }

        OutboundReliable out;
        out.sequence = seq;
        out.channel = channel;
        out.target = target;
        out.targetPeer = targetPeer;
        out.packetBytes = std::move(buffer);
        out.sendTime = std::chrono::steady_clock::now();
        out.retries = 0;
        preparedFrags.push_back(std::move(out));

        offset += chunkLen;
        bytesRemaining -= chunkLen;
    }

    // Attempt initial send of fragment 0. If socket error occurs immediately, rollback without leaking retransmissions.
    int sent0 = 0;
    {
        std::lock_guard<std::mutex> outLock(m_outputMutex);
        if (m_dataSocket == INVALID_SOCKET) {
            state.nextSequenceOut = startSeq;
            state.nextMessageIdOut--;
            return LanSendResult::SocketClosed;
        }
        sent0 = WireSend(reinterpret_cast<const char*>(preparedFrags[0].packetBytes.data()),
                       static_cast<int>(preparedFrags[0].packetBytes.size()),
                       reinterpret_cast<const sockaddr*>(&sin), sizeof(sin));
    }

    if (sent0 == SOCKET_ERROR) {
        state.nextSequenceOut = startSeq;
        state.nextMessageIdOut--;
        return LanSendResult::SocketError;
    }

    // Enqueue all fragments into ARQ unackedOutbound and transmit remaining fragments
    state.unackedOutbound.push_back(preparedFrags[0]);
    {
        std::lock_guard<std::mutex> outLock(m_outputMutex);
        for (size_t i = 1; i < preparedFrags.size(); ++i) {
            state.unackedOutbound.push_back(preparedFrags[i]);
            if (m_dataSocket != INVALID_SOCKET) {
                WireSend(reinterpret_cast<const char*>(preparedFrags[i].packetBytes.data()),
                       static_cast<int>(preparedFrags[i].packetBytes.size()),
                       reinterpret_cast<const sockaddr*>(&sin), sizeof(sin));
            }
        }
    }

    return LanSendResult::Success;
}

bool LanTransport::SendReliable(const PeerId& targetPeer, const LanEndpoint& target, uint8_t channel, const void* data, size_t len) {
    return SendReliableDetailed(targetPeer, target, channel, data, len) == LanSendResult::Success;
}

bool LanTransport::PollInbound(InboundPacket& outPacket) {
    std::vector<InboundPacket> readyPackets;
    {
        std::lock_guard<std::mutex> stateLock(m_stateMutex);
        {
            std::lock_guard<std::mutex> lock(m_inboundQueueMutex);
            if (m_inboundQueue.empty()) return false;
            outPacket = std::move(m_inboundQueue.front());
            m_inboundQueue.pop_front();
        }
        // Freed capacity in m_inboundQueue: drain any retained in-order packets
        DrainRetainedInboundLocked(nullptr, readyPackets);
    }
    auto* listener = m_listener.load();
    if (listener) {
        for (const auto& pkt : readyPackets) {
            listener->OnInboundData(pkt);
        }
    }
    return true;
}

void LanTransport::ReleaseReassemblyMemoryLocked(const PeerId& peerId, size_t bytes) {
    if (m_globalReassemblyBytes >= bytes) {
        m_globalReassemblyBytes -= bytes;
    } else {
        m_globalReassemblyBytes = 0; // Defensively prevent underflow
    }

    auto it = m_peerReassemblyBytes.find(peerId);
    if (it != m_peerReassemblyBytes.end()) {
        if (it->second <= bytes) {
            m_peerReassemblyBytes.erase(it);
        } else {
            it->second -= bytes;
        }
    }
}

void LanTransport::ReleaseReassemblyContextLocked(std::map<std::pair<PeerId, uint32_t>, FragmentAssembler>::iterator it) {
    if (it == m_fragmentMap.end()) return;
    PeerId peerId = it->second.senderPeerId;
    size_t allocated = it->second.allocatedBytes;
    m_fragmentMap.erase(it);

    ReleaseReassemblyMemoryLocked(peerId, allocated);

    // If this peer has no remaining reassembly contexts, prune any 0-byte accounting entry
    bool hasRemainingContext = false;
    for (const auto& kv : m_fragmentMap) {
        if (kv.first.first == peerId) {
            hasRemainingContext = true;
            break;
        }
    }
    if (!hasRemainingContext) {
        m_peerReassemblyBytes.erase(peerId);
    }
}

void LanTransport::CleanupPeerReassemblyLocked(const PeerId& peerId) {
    for (auto fIt = m_fragmentMap.begin(); fIt != m_fragmentMap.end(); ) {
        if (fIt->first.first == peerId) {
            auto toErase = fIt++;
            ReleaseReassemblyContextLocked(toErase);
        } else {
            ++fIt;
        }
    }
    m_peerReassemblyBytes.erase(peerId);
}

void LanTransport::PruneExpiredFragmentsLocked(std::chrono::steady_clock::time_point now) {
    for (auto it = m_fragmentMap.begin(); it != m_fragmentMap.end(); ) {
        if (now - it->second.lastActivityTime > std::chrono::seconds(REFIX_REASSEMBLY_TIMEOUT_SEC)) {
            PeerId pId = it->second.senderPeerId;
            uint32_t msgId = it->second.sessionId;
            auto toErase = it++;
            ReleaseReassemblyContextLocked(toErase);

            // Incomplete message expired via inactivity: purge any retained chunks for this dead message
            auto pIt = m_peerStates.find(pId);
            if (pIt != m_peerStates.end()) {
                auto& ooo = pIt->second.outOfOrderInbound;
                for (auto oIt = ooo.begin(); oIt != ooo.end(); ) {
                    if (((oIt->second.flags & FLAG_FRAGMENT) != 0) && oIt->second.fragmentMsgId == msgId) {
                        oIt = ooo.erase(oIt);
                    } else {
                        ++oIt;
                    }
                }
            }
        } else {
            ++it;
        }
    }
}

void LanTransport::EvictOldestReassemblyContextLocked(const PeerId* preferredPeer) {
    auto oldestIt = m_fragmentMap.end();
    std::chrono::steady_clock::time_point oldestTime = (std::chrono::steady_clock::time_point::max)();

    for (auto it = m_fragmentMap.begin(); it != m_fragmentMap.end(); ++it) {
        if (preferredPeer && it->first.first != *preferredPeer) continue;
        if (it->second.lastActivityTime < oldestTime) {
            oldestTime = it->second.lastActivityTime;
            oldestIt = it;
        }
    }

    if (oldestIt != m_fragmentMap.end()) {
        ReleaseReassemblyContextLocked(oldestIt);
    }
}

size_t LanTransport::GetGlobalReassemblyBytes() const {
    std::lock_guard<std::mutex> lock(m_stateMutex);
    return m_globalReassemblyBytes;
}

size_t LanTransport::GetReassemblyContextCount() const {
    std::lock_guard<std::mutex> lock(m_stateMutex);
    return m_fragmentMap.size();
}

size_t LanTransport::GetPeerReassemblyBytes(const PeerId& peerId) const {
    std::lock_guard<std::mutex> lock(m_stateMutex);
    auto it = m_peerReassemblyBytes.find(peerId);
    return (it != m_peerReassemblyBytes.end()) ? it->second : 0;
}

size_t LanTransport::GetTrackedPeerReassemblyCount() const {
    std::lock_guard<std::mutex> lock(m_stateMutex);
    return m_peerReassemblyBytes.size();
}

std::string LanTransport::GetDiscoveryStatus() const {
    if (m_multicastJoined) {
        return "Multicast Active (239.255.71.84:" + std::to_string(m_discoveryPort) + ")";
    }
    return "Degraded Broadcast-Only (Port " + std::to_string(m_discoveryPort) + ")";
}

void LanTransport::ResetPeerState(const PeerId& peerId) {
    std::vector<InboundPacket> readyPackets;
    {
        std::lock_guard<std::mutex> lock(m_stateMutex);
        auto it = m_peerStates.find(peerId);
        if (it != m_peerStates.end()) {
            if (it->second.lastEndpoint.IsValid()) {
                SendDisconnectPacketLocked(it->second.lastEndpoint, it->second.localGeneration);
            }
            m_peerStates.erase(it);
        }

        m_localGenerationCounter.fetch_add(1);
        CleanupPeerReassemblyLocked(peerId);
        DrainRetainedInboundLocked(nullptr, readyPackets);
    }
    auto* listener = m_listener.load();
    if (listener) {
        for (const auto& pkt : readyPackets) {
            listener->OnInboundData(pkt);
        }
    }
}

size_t LanTransport::GetPeerStateCount() const {
    std::lock_guard<std::mutex> lock(m_stateMutex);
    return m_peerStates.size();
}

size_t LanTransport::GetInboundQueueSize() const {
    std::lock_guard<std::mutex> lock(m_inboundQueueMutex);
    return m_inboundQueue.size();
}

uint64_t LanTransport::GetInboundQueueDroppedCount() const {
    return m_inboundQueueDroppedPackets.load();
}

std::unordered_map<PeerId, LanTransport::PeerReliabilityState>::iterator LanTransport::TryAdmitPeerStateLocked(
    const PeerId& peerId, bool isLocalSend, std::chrono::steady_clock::time_point now) {
    auto it = m_peerStates.find(peerId);
    if (it != m_peerStates.end()) {
        return it;
    }

    PruneInactivePeerStatesLocked(now);

    bool isLegitimate = isLocalSend || (m_admissionFilter && m_admissionFilter(peerId));

    if (m_peerStates.size() < REFIX_MAX_CONCURRENT_PEER_STATES) {
        auto ins = m_peerStates.emplace(peerId, PeerReliabilityState{}).first;
        ins->second.isRegisteredPeer = isLegitimate;
        ins->second.lastActivityTime = now;
        ins->second.lastReceivedTime = now;
        ins->second.localGeneration = m_localGenerationCounter.fetch_add(1);
        if (ins->second.localGeneration == 0) ins->second.localGeneration = m_localGenerationCounter.fetch_add(1);
        return ins;
    }

    // Capacity reached (128 concurrent states)
    if (!isLegitimate) {
        return m_peerStates.end(); // Reject untrusted/unregistered incoming peer
    }

    // For legitimate peer, find an unregistered peer to evict (LRU)
    auto oldestCandidate = m_peerStates.end();
    for (auto candidateIt = m_peerStates.begin(); candidateIt != m_peerStates.end(); ++candidateIt) {
        const auto& candState = candidateIt->second;
        bool candIsLegit = candState.isRegisteredPeer || (m_admissionFilter && m_admissionFilter(candidateIt->first));
        if (candIsLegit) continue;

        if (oldestCandidate == m_peerStates.end() || candState.lastActivityTime < oldestCandidate->second.lastActivityTime) {
            oldestCandidate = candidateIt;
        }
    }

    auto targetCandidate = oldestCandidate;

    if (targetCandidate != m_peerStates.end()) {
        if (targetCandidate->second.lastEndpoint.IsValid()) {
            SendDisconnectPacketLocked(targetCandidate->second.lastEndpoint, targetCandidate->second.localGeneration);
        }
        PeerId evictedPeer = targetCandidate->first;
        m_peerStates.erase(targetCandidate);
        CleanupPeerReassemblyLocked(evictedPeer);

        auto ins = m_peerStates.emplace(peerId, PeerReliabilityState{}).first;
        ins->second.isRegisteredPeer = true;
        ins->second.lastActivityTime = now;
        ins->second.lastReceivedTime = now;
        ins->second.localGeneration = m_localGenerationCounter.fetch_add(1);
        if (ins->second.localGeneration == 0) ins->second.localGeneration = m_localGenerationCounter.fetch_add(1);
        return ins;
    }

    return m_peerStates.end();
}

void LanTransport::PruneInactivePeerStatesLocked(std::chrono::steady_clock::time_point now) {
    for (auto it = m_peerStates.begin(); it != m_peerStates.end(); ) {
        const auto& peerId = it->first;
        auto& state = it->second;

        // Condition 1: Must not have pending unacked outbound retransmissions
        if (!state.unackedOutbound.empty()) {
            ++it;
            continue;
        }

        // Condition 2: Must not have pending out-of-order inbound packets
        if (!state.outOfOrderInbound.empty()) {
            ++it;
            continue;
        }

        // Condition 3: Must not have active in-flight reassembly sessions
        if (m_peerReassemblyBytes.find(peerId) != m_peerReassemblyBytes.end()) {
            ++it;
            continue;
        }

        // Condition 4: Termination condition: timed out or idle beyond timeout threshold
        bool isTimedOut = state.timedOut;
        bool isIdle = (std::chrono::duration_cast<std::chrono::seconds>(now - state.lastActivityTime).count() >= static_cast<int64_t>(REFIX_PEER_STATE_IDLE_TIMEOUT_SEC));

        if (isTimedOut || isIdle) {
            PeerId prunedPeer = it->first;
            it = m_peerStates.erase(it);
            CleanupPeerReassemblyLocked(prunedPeer);
        } else {
            ++it;
        }
    }
}

size_t LanTransport::GetUnackedOutboundCount(const PeerId& peerId) const {
    std::lock_guard<std::mutex> lock(m_stateMutex);
    auto it = m_peerStates.find(peerId);
    return (it != m_peerStates.end()) ? it->second.unackedOutbound.size() : 0;
}

bool LanTransport::IsSequenceSacked(const PeerId& peerId, uint32_t seq) const {
    std::lock_guard<std::mutex> lock(m_stateMutex);
    auto it = m_peerStates.find(peerId);
    if (it == m_peerStates.end()) return false;
    for (const auto& r : it->second.unackedOutbound) {
        if (r.sequence == seq) return r.isSacked;
    }
    return false;
}

LanEndpoint LanTransport::GetPeerLastEndpoint(const PeerId& peerId) const {
    std::lock_guard<std::mutex> lock(m_stateMutex);
    auto it = m_peerStates.find(peerId);
    return (it != m_peerStates.end()) ? it->second.lastEndpoint : LanEndpoint{};
}

uint32_t LanTransport::GetPeerLocalGeneration(const PeerId& peerId) const {
    std::lock_guard<std::mutex> lock(m_stateMutex);
    auto it = m_peerStates.find(peerId);
    return (it != m_peerStates.end()) ? it->second.localGeneration : 0;
}

uint32_t LanTransport::GetPeerRemoteGeneration(const PeerId& peerId) const {
    std::lock_guard<std::mutex> lock(m_stateMutex);
    auto it = m_peerStates.find(peerId);
    return (it != m_peerStates.end()) ? it->second.remoteGeneration : 0;
}

uint32_t LanTransport::GetPeerExpectedSequenceIn(const PeerId& peerId) const {
    std::lock_guard<std::mutex> lock(m_stateMutex);
    auto it = m_peerStates.find(peerId);
    return (it != m_peerStates.end()) ? it->second.expectedSequenceIn : 0;
}

uint32_t LanTransport::GetPeerNextSequenceOut(const PeerId& peerId) const {
    std::lock_guard<std::mutex> lock(m_stateMutex);
    auto it = m_peerStates.find(peerId);
    return (it != m_peerStates.end()) ? it->second.nextSequenceOut : 0;
}

size_t LanTransport::GetPeerOutOfOrderCount(const PeerId& peerId) const {
    std::lock_guard<std::mutex> lock(m_stateMutex);
    auto it = m_peerStates.find(peerId);
    return (it != m_peerStates.end()) ? it->second.outOfOrderInbound.size() : 0;
}

bool LanTransport::AuthorizePeerMigration(const PeerId& peerId, const LanEndpoint& newEndpoint) {
    std::lock_guard<std::mutex> lock(m_stateMutex);
    auto it = m_peerStates.find(peerId);
    if (it != m_peerStates.end()) {
        it->second.authorizedMigrationEndpoint = newEndpoint;
        return true;
    }
    return false;
}

void LanTransport::SetPeerNextSequenceOutForTesting(const PeerId& peerId, uint32_t seq) {
    std::lock_guard<std::mutex> lock(m_stateMutex);
    auto it = TryAdmitPeerStateLocked(peerId, true, std::chrono::steady_clock::now());
    if (it != m_peerStates.end()) {
        it->second.nextSequenceOut = seq;
    }
}

void LanTransport::SetPeerExpectedSequenceInForTesting(const PeerId& peerId, uint32_t seq) {
    std::lock_guard<std::mutex> lock(m_stateMutex);
    auto it = TryAdmitPeerStateLocked(peerId, true, std::chrono::steady_clock::now());
    if (it != m_peerStates.end()) {
        it->second.expectedSequenceIn = seq;
    }
}

void LanTransport::SetPeerLocalGenerationForTesting(const PeerId& peerId, uint32_t gen) {
    std::lock_guard<std::mutex> lock(m_stateMutex);
    auto it = TryAdmitPeerStateLocked(peerId, true, std::chrono::steady_clock::now());
    if (it != m_peerStates.end()) {
        it->second.localGeneration = gen;
    }
}

} // namespace refix::lan
