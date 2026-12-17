#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>

#ifndef GAA_FLAG_INCLUDE_GATEWAYS
#define GAA_FLAG_INCLUDE_GATEWAYS 0x0080
#endif

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>

#pragma comment(lib, "iphlpapi.lib")

namespace refix_vpn {

struct AdapterClassification {
    bool isGamingVpn = false;
    bool isLayer3TunVpn = false;
    bool isVirtual = false;
    bool isHostOnlyVirtual = false;
    int score = 0;
};

struct EligibleInterface {
    uint32_t ipHostOrder = 0;
    uint32_t broadcastHostOrder = 0;
    uint32_t ifIndex = 0;
    uint8_t prefixLen = 24;
    unsigned long ifType = 0;
    bool hasGateway = false;
    bool isGamingVpn = false;
    bool isLayer3TunVpn = false;
    bool isVirtual = false;
    bool isHostOnlyVirtual = false;
    bool isWindowsBestRoute = false;
    uint32_t ipv4Metric = 0xFFFFFFFFu;
    uint32_t defaultRouteMetric = 0xFFFFFFFFu;
    uint64_t linkSpeedBps = 0;
    std::string friendlyName;
    std::string description;
    std::string adapterGuid;
    int score = 0;
};

struct SubnetProbeTarget {
    uint32_t networkHostOrder = 0;
    uint32_t localIpHostOrder = 0;
    uint8_t prefixLen = 24;
    uint32_t cursor = 0;
};

inline std::string TrimAsciiStr(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return {};
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

inline std::string ToLowerAscii(const char* s) {
    if (!s) return {};
    std::string out(s);
    for (char& ch : out) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return out;
}

inline std::string WideToUtf8Raw(const wchar_t* ws) {
    if (!ws || !*ws) return {};
    int len = WideCharToMultiByte(CP_UTF8, 0, ws, -1, nullptr, 0, nullptr, nullptr);
    if (len <= 0) return {};
    std::string out(static_cast<size_t>(len), '\0');
    WideCharToMultiByte(CP_UTF8, 0, ws, -1, out.data(), len, nullptr, nullptr);
    if (!out.empty() && out.back() == '\0') out.pop_back();
    return out;
}

inline std::string WideToUtf8Lower(const wchar_t* ws) {
    std::string out = WideToUtf8Raw(ws);
    for (char& ch : out) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return out;
}

inline bool ContainsAny(const std::string& text, const char* const* keywords, size_t count) {
    for (size_t i = 0; i < count; ++i) {
        if (text.find(keywords[i]) != std::string::npos) {
            return true;
        }
    }
    return false;
}

inline AdapterClassification ClassifyAdapter(const std::string& lowerText, unsigned long ifType) {
    AdapterClassification res;

    static const char* const kVpnKeywords[] = {
        "easytier", "wintun", "zerotier", "tailscale", "radmin", "hamachi", "wireguard"
    };
    static const char* const kL3TunKeywords[] = {
        "easytier", "wintun", "tailscale", "wireguard", "tun"
    };
    static const char* const kHostOnlyVirtualKeywords[] = {
        "vbox", "virtualbox", "host-only", "wsl", "docker", "vmnet",
        "npcap", "pcap", "pseudo", "loopback", "km-test", "teredo", "6to4", "isatap"
    };
    static const char* const kGeneralVirtualKeywords[] = {
        "virtual", "vmware", "hyper-v", "hyperv", "vethernet", "veth",
        "switch", "conmutador", "bridge", "multiplexor"
    };
    static const char* const kPhysicalKeywords[] = {
        "wi-fi", "wifi", "wireless", "wlan", "ethernet", "gigabit", "realtek", "intel", "killer"
    };

    const bool isHostOnly = ContainsAny(lowerText, kHostOnlyVirtualKeywords, _countof(kHostOnlyVirtualKeywords));
    const bool isGeneralVirtual = ContainsAny(lowerText, kGeneralVirtualKeywords, _countof(kGeneralVirtualKeywords));
    const bool isVmVirtual = isHostOnly || isGeneralVirtual;
    const bool matchesGamingVpn = !isVmVirtual && ContainsAny(lowerText, kVpnKeywords, _countof(kVpnKeywords));

    if (matchesGamingVpn) {
        res.isGamingVpn = true;
        res.isLayer3TunVpn = ContainsAny(lowerText, kL3TunKeywords, _countof(kL3TunKeywords))
            || ifType == IF_TYPE_PROP_VIRTUAL /* 53 */
            || ifType == IF_TYPE_TUNNEL /* 131 */;
        res.score = 18;
        return res;
    }

    // Generic tap/tun adapters not associated with a recognized gaming VPN stay marked virtual.
    const bool hasGenericTapTun = (lowerText.find("tap") != std::string::npos || lowerText.find("tun") != std::string::npos);
    if (isVmVirtual || hasGenericTapTun) {
        res.isVirtual = true;
        res.isHostOnlyVirtual = isHostOnly;
        res.score = -25;
        return res;
    }

    if (ifType == IF_TYPE_IEEE80211) res.score += 12;
    else if (ifType == IF_TYPE_ETHERNET_CSMACD) res.score += 10;

    if (ContainsAny(lowerText, kPhysicalKeywords, _countof(kPhysicalKeywords))) {
        res.score += 5;
    }
    return res;
}

inline bool IsPrivateOrVpnIpv4(uint32_t ipHostOrder) {
    if (ipHostOrder == 0 || ipHostOrder == 0xFFFFFFFFu) return false;
    const uint8_t a = static_cast<uint8_t>((ipHostOrder >> 24) & 0xFFu);
    const uint8_t b = static_cast<uint8_t>((ipHostOrder >> 16) & 0xFFu);
    if (a == 127 || a == 0 || a >= 224) return false; // loopback, 0/8, multicast, reserved
    if (a == 169 && b == 254) return false;           // link-local
    if (a == 10) return true;                         // RFC1918 10/8 (common for EasyTier / LAN)
    if (a == 172 && b >= 16 && b <= 31) return true;  // RFC1918 172.16/12
    if (a == 192 && b == 168) return true;            // RFC1918 192.168/16
    if (a == 26) return true;                         // Radmin VPN 26/8
    if (a == 25) return true;                         // Hamachi 25/8
    if (a == 100 && b >= 64 && b <= 127) return true; // CGNAT / Tailscale 100.64/10
    return false;
}

inline std::set<uint32_t> CollectLocalIpv4Set() {
    std::set<uint32_t> ips;
    ips.insert(0x7F000001u);

    ULONG size = 0;
    if (GetIpAddrTable(nullptr, &size, FALSE) == ERROR_INSUFFICIENT_BUFFER && size > 0) {
        std::vector<uint8_t> buf(size);
        auto* table = reinterpret_cast<MIB_IPADDRTABLE*>(buf.data());
        if (GetIpAddrTable(table, &size, FALSE) == NO_ERROR) {
            for (DWORD i = 0; i < table->dwNumEntries; ++i) {
                uint32_t ipHost = ntohl(table->table[i].dwAddr);
                if (ipHost != 0) {
                    ips.insert(ipHost);
                }
            }
        }
    }
    return ips;
}

inline uint32_t QueryWindowsBestInterfaceIndex() {
    DWORD bestIf = 0;
    if (GetBestInterface(htonl(0x08080808u), &bestIf) == NO_ERROR) {
        return static_cast<uint32_t>(bestIf);
    }
    return 0;
}

inline std::map<uint32_t, uint32_t> QueryDefaultRouteMetrics() {
    std::map<uint32_t, uint32_t> metrics;
    ULONG fwdSize = 0;
    if (GetIpForwardTable(nullptr, &fwdSize, FALSE) == ERROR_INSUFFICIENT_BUFFER && fwdSize > 0) {
        std::vector<uint8_t> buf(fwdSize);
        auto* fwd = reinterpret_cast<MIB_IPFORWARDTABLE*>(buf.data());
        if (GetIpForwardTable(fwd, &fwdSize, FALSE) == NO_ERROR) {
            for (DWORD i = 0; i < fwd->dwNumEntries; ++i) {
                const auto& row = fwd->table[i];
                if (row.dwForwardDest != 0 || row.dwForwardMask != 0) continue;
                uint32_t ifIdx = row.dwForwardIfIndex;
                uint32_t m = row.dwForwardMetric1;
                auto it = metrics.find(ifIdx);
                if (it == metrics.end() || m < it->second) {
                    metrics[ifIdx] = m;
                }
            }
        }
    }
    return metrics;
}

inline std::string ReadGlobalPreferredAdapter() {
    std::wstring baseRoot;
    wchar_t buf[MAX_PATH] = {};
    if (GetEnvironmentVariableW(L"REFIX_APPDATA_OVERRIDE", buf, MAX_PATH) > 0 && buf[0]) {
        baseRoot = buf;
    } else if (GetEnvironmentVariableW(L"APPDATA", buf, MAX_PATH) > 0 && buf[0]) {
        baseRoot = buf;
    }
    if (baseRoot.empty()) return {};
    while (!baseRoot.empty() && (baseRoot.back() == L'\\' || baseRoot.back() == L'/')) {
        baseRoot.pop_back();
    }
    std::wstring iniPath = baseRoot + L"\\ReFix\\profiles.ini";
    if (GetFileAttributesW(iniPath.c_str()) == INVALID_FILE_ATTRIBUTES) return {};
    wchar_t val[256] = {};
    GetPrivateProfileStringW(L"Network", L"PreferredAdapter", L"", val, 256, iniPath.c_str());
    return TrimAsciiStr(WideToUtf8Raw(val));
}

struct AdapterSelectCandidate {
    uint32_t ipHostOrder = 0;
    uint8_t prefixLen = 24;
    uint32_t ifIndex = 0;
    unsigned long ifType = 0;
    bool hasGateway = false;
    bool isGamingVpn = false;
    bool isLayer3TunVpn = false;
    bool isVirtual = false;
    bool isHostOnlyVirtual = false;
    bool isWindowsBestRoute = false;
    bool matchesCustomBroadcast = false;
    uint32_t ipv4Metric = 0xFFFFFFFFu;
    uint32_t defaultRouteMetric = 0xFFFFFFFFu;
    uint64_t linkSpeedBps = 0;
    std::string friendlyName;
    std::string description;
    std::string adapterGuid;
    int score = 0;
    std::string reason;
};

inline bool IsExternalBridgedOrGuestCandidate(const AdapterSelectCandidate& c) {
    const uint32_t ip = c.ipHostOrder;
    const bool isApipa = ((ip & 0xFFFF0000u) == 0xA9FE0000u);
    const bool isVBoxDefault = ((ip & 0xFFFFFF00u) == 0xC0A83800u);
    return c.isVirtual && !c.isHostOnlyVirtual &&
           (c.hasGateway || c.isWindowsBestRoute || c.defaultRouteMetric != 0xFFFFFFFFu) &&
           !isVBoxDefault && !isApipa;
}

inline void ScoreAdapterCandidate(AdapterSelectCandidate& c) {
    const uint32_t ip = c.ipHostOrder;
    const bool isRfc1918_10 = ((ip & 0xFF000000u) == 0x0A000000u);
    const bool isRfc1918_172 = ((ip & 0xFFF00000u) == 0xAC100000u);
    const bool isRfc1918_192 = ((ip & 0xFFFF0000u) == 0xC0A80000u);
    const bool isApipa = ((ip & 0xFFFF0000u) == 0xA9FE0000u);
    const bool isVBoxDefault = ((ip & 0xFFFFFF00u) == 0xC0A83800u);
    const bool isExternalBridgedOrGuest = IsExternalBridgedOrGuestCandidate(c);

    int score = 0;
    std::string reason;

    if (c.isGamingVpn && !c.isVirtual) {
        score += c.hasGateway ? 90 : 45;
        reason = "Gaming VPN Adapter";
    } else if (isExternalBridgedOrGuest) {
        score += 100;
        reason = "Bridged / External Virtual Adapter";
    } else if (c.ifType == IF_TYPE_ETHERNET_CSMACD && !c.isVirtual) {
        score += c.hasGateway ? 120 : 60;
        reason = "Physical Ethernet";
    } else if (c.ifType == IF_TYPE_IEEE80211 && !c.isVirtual) {
        score += c.hasGateway ? 110 : 50;
        reason = "Physical Wi-Fi";
    } else if (!c.isVirtual) {
        score += c.hasGateway ? 70 : 30;
        reason = "Physical Adapter";
    } else {
        score -= c.isGamingVpn ? 25 : 100;
        reason = c.isGamingVpn ? "Gaming VPN Adapter" : "Virtual Adapter";
    }

    if (c.hasGateway) {
        score += 50;
        reason += " (Gateway Present)";
    } else if (!c.isGamingVpn) {
        score -= 40;
        reason += " (No Gateway)";
    }

    if (isRfc1918_192 || isRfc1918_10) {
        score += 30;
    } else if (isRfc1918_172) {
        if (c.hasGateway && (!c.isVirtual || isExternalBridgedOrGuest)) {
            score += 20;
        } else if (!c.isGamingVpn) {
            score -= 80;
            reason += " (172.16-31 Internal Subnet without Gateway)";
        }
    }

    if (isApipa) {
        score -= 100;
        reason += " (APIPA Link-Local)";
    }
    if (isVBoxDefault) {
        score -= 150;
        reason += " (VirtualBox Subnet)";
    }
    const bool eligibleForRouteBonus = !c.isHostOnlyVirtual && !isVBoxDefault && !isApipa;
    if (eligibleForRouteBonus && c.isWindowsBestRoute) {
        score += 80;
        reason += " (Windows Default Route)";
    } else if (eligibleForRouteBonus && c.defaultRouteMetric != 0xFFFFFFFFu) {
        score += 20;
        reason += " (Has Default Route)";
    }
    if (c.matchesCustomBroadcast) {
        score += 250;
        reason += " (Matches CustomBroadcasts)";
    }

    c.score = score;
    c.reason = std::move(reason);
}

inline int SelectBestAdapterIndex(
    std::vector<AdapterSelectCandidate>& candidates,
    const std::string& explicitAdapterFilter = "",
    std::string* outReason = nullptr,
    bool* outMatchedExplicit = nullptr) {
    if (outMatchedExplicit) *outMatchedExplicit = false;
    if (candidates.empty()) return -1;

    for (auto& c : candidates) {
        ScoreAdapterCandidate(c);
    }

    auto compareBetter = [&](size_t ia, size_t ib) {
        const auto& a = candidates[ia];
        const auto& b = candidates[ib];
        if (a.score != b.score) return a.score > b.score;
        if (a.isWindowsBestRoute != b.isWindowsBestRoute) return a.isWindowsBestRoute > b.isWindowsBestRoute;
        if (a.defaultRouteMetric != b.defaultRouteMetric) return a.defaultRouteMetric < b.defaultRouteMetric;
        if (a.ipv4Metric != b.ipv4Metric) return a.ipv4Metric < b.ipv4Metric;
        if (a.linkSpeedBps != b.linkSpeedBps) return a.linkSpeedBps > b.linkSpeedBps;
        if (a.ipHostOrder != b.ipHostOrder) return a.ipHostOrder < b.ipHostOrder;
        return a.friendlyName < b.friendlyName;
    };

    const std::string filter = TrimAsciiStr(explicitAdapterFilter);
    if (!filter.empty()) {
        in_addr parsedIp{};
        if (inet_pton(AF_INET, filter.c_str(), &parsedIp) == 1 && parsedIp.s_addr != 0 && parsedIp.s_addr != INADDR_NONE) {
            const uint32_t wantIp = ntohl(parsedIp.s_addr);
            std::vector<size_t> ipMatches;
            for (size_t i = 0; i < candidates.size(); ++i) {
                if (candidates[i].ipHostOrder == wantIp) ipMatches.push_back(i);
            }
            if (!ipMatches.empty()) {
                std::sort(ipMatches.begin(), ipMatches.end(), compareBetter);
                if (outMatchedExplicit) *outMatchedExplicit = true;
                if (outReason) *outReason = "Matched configured IPv4";
                return static_cast<int>(ipMatches.front());
            }
            return -1;
        }

        const std::string filterLower = ToLowerAscii(filter.c_str());
        std::vector<size_t> exactMatches;
        std::vector<size_t> subMatches;
        for (size_t i = 0; i < candidates.size(); ++i) {
            const std::string fnLower = ToLowerAscii(candidates[i].friendlyName.c_str());
            const std::string descLower = ToLowerAscii(candidates[i].description.c_str());
            const std::string guidLower = ToLowerAscii(candidates[i].adapterGuid.c_str());
            if (fnLower == filterLower || (!guidLower.empty() && guidLower == filterLower)) {
                exactMatches.push_back(i);
            } else if ((!fnLower.empty() && fnLower.find(filterLower) != std::string::npos) ||
                       (!descLower.empty() && descLower.find(filterLower) != std::string::npos)) {
                subMatches.push_back(i);
            }
        }
        auto& pool = !exactMatches.empty() ? exactMatches : subMatches;
        if (!pool.empty()) {
            std::sort(pool.begin(), pool.end(), compareBetter);
            if (outMatchedExplicit) *outMatchedExplicit = true;
            if (outReason) *outReason = "Matched preferred adapter '" + filter + "'";
            return static_cast<int>(pool.front());
        }
    }

    std::vector<size_t> order(candidates.size());
    for (size_t i = 0; i < candidates.size(); ++i) order[i] = i;
    std::sort(order.begin(), order.end(), compareBetter);
    const size_t bestIdx = order.front();
    if (outReason) {
        *outReason = candidates[bestIdx].reason;
    }
    return static_cast<int>(bestIdx);
}

inline bool MatchesCustomBroadcastTarget(uint32_t ip, uint8_t prefixLen, const std::vector<uint32_t>& targets) {
    if (targets.empty()) return false;
    uint32_t mask = (prefixLen >= 1 && prefixLen < 32) ? (~0u << (32 - prefixLen)) : 0xFFFFFFFFu;
    for (uint32_t target : targets) {
        if ((ip & mask) == (target & mask)) return true;
        if ((ip & 0xFF000000u) == 0x1A000000u && (target & 0xFF000000u) == 0x1A000000u) return true;
        if ((ip & 0xFF000000u) == 0x19000000u && (target & 0xFF000000u) == 0x19000000u) return true;
        if ((ip & 0xFFC00000u) == 0x64400000u && (target & 0xFFC00000u) == 0x64400000u) return true;
    }
    return false;
}

inline bool HasValidIpv4Gateway(const IP_ADAPTER_ADDRESSES* a) {
    if (!a || !a->FirstGatewayAddress) return false;
    for (const auto* gw = a->FirstGatewayAddress; gw; gw = gw->Next) {
        if (!gw->Address.lpSockaddr) continue;
        if (gw->Address.lpSockaddr->sa_family == AF_INET) {
            const auto* sin = reinterpret_cast<const sockaddr_in*>(gw->Address.lpSockaddr);
            if (sin->sin_addr.s_addr != 0 && sin->sin_addr.s_addr != INADDR_NONE) {
                return true;
            }
        }
    }
    return false;
}

inline EligibleInterface ToEligibleInterface(const AdapterSelectCandidate& cand) {
    EligibleInterface item;
    item.ipHostOrder = cand.ipHostOrder;
    item.ifIndex = cand.ifIndex;
    item.prefixLen = cand.prefixLen;
    item.ifType = cand.ifType;
    item.hasGateway = cand.hasGateway;
    item.isGamingVpn = cand.isGamingVpn;
    item.isLayer3TunVpn = cand.isLayer3TunVpn;
    item.isVirtual = cand.isVirtual;
    item.isHostOnlyVirtual = cand.isHostOnlyVirtual;
    item.isWindowsBestRoute = cand.isWindowsBestRoute;
    item.ipv4Metric = cand.ipv4Metric;
    item.defaultRouteMetric = cand.defaultRouteMetric;
    item.linkSpeedBps = cand.linkSpeedBps;
    item.friendlyName = cand.friendlyName;
    item.description = cand.description;
    item.adapterGuid = cand.adapterGuid;
    item.score = cand.score;
    if (cand.prefixLen >= 1 && cand.prefixLen < 31) {
        uint32_t mask = (~0u) << (32 - cand.prefixLen);
        item.broadcastHostOrder = cand.ipHostOrder | ~mask;
    }
    return item;
}

inline void CollectRoutedVpnSubnets(
    uint32_t ifIndex,
    uint32_t localIpHostOrder,
    std::vector<SubnetProbeTarget>& outProbes) {
    if (ifIndex == 0) return;
    ULONG fwdSize = 0;
    if (GetIpForwardTable(nullptr, &fwdSize, FALSE) != ERROR_INSUFFICIENT_BUFFER || fwdSize == 0) {
        return;
    }
    std::vector<uint8_t> buf(fwdSize);
    auto* fwd = reinterpret_cast<MIB_IPFORWARDTABLE*>(buf.data());
    if (GetIpForwardTable(fwd, &fwdSize, FALSE) != NO_ERROR) {
        return;
    }
    for (DWORD i = 0; i < fwd->dwNumEntries; ++i) {
        const auto& row = fwd->table[i];
        if (row.dwForwardIfIndex != ifIndex) continue;
        const uint32_t dest = ntohl(row.dwForwardDest);
        const uint32_t mask = ntohl(row.dwForwardMask);
        if (dest == 0 || mask == 0) continue;

        uint8_t pLen = 0;
        uint32_t bit = 0x80000000u;
        while (bit != 0 && (mask & bit) != 0) {
            ++pLen;
            bit >>= 1;
        }
        if (pLen < 24 || pLen > 30) continue;
        if (mask != ((~0u) << (32u - pLen))) continue;
        const uint32_t net = dest & mask;
        if (!IsPrivateOrVpnIpv4(net | 1u)) continue;

        bool dup = false;
        for (const auto& existing : outProbes) {
            if (existing.networkHostOrder == net && existing.prefixLen == pLen) {
                dup = true;
                break;
            }
        }
        if (!dup) {
            SubnetProbeTarget target;
            target.networkHostOrder = net;
            target.localIpHostOrder = localIpHostOrder;
            target.prefixLen = pLen;
            target.cursor = 0;
            outProbes.push_back(target);
        }
    }
}

inline void AddVpnSubnetsForCandidate(
    const AdapterSelectCandidate& cand,
    std::vector<SubnetProbeTarget>* outSubnetProbes) {
    if (!outSubnetProbes) return;
    const bool isTun = cand.isLayer3TunVpn ||
                       cand.ifType == IF_TYPE_PROP_VIRTUAL ||
                       cand.ifType == IF_TYPE_TUNNEL;
    if (!isTun) return;

    if (cand.prefixLen >= 24 && cand.prefixLen <= 30) {
        uint32_t mask = (~0u) << (32 - cand.prefixLen);
        uint32_t network = cand.ipHostOrder & mask;
        bool dup = false;
        for (const auto& existing : *outSubnetProbes) {
            if (existing.networkHostOrder == network && existing.prefixLen == cand.prefixLen) {
                dup = true;
                break;
            }
        }
        if (!dup) {
            SubnetProbeTarget target;
            target.networkHostOrder = network;
            target.localIpHostOrder = cand.ipHostOrder;
            target.prefixLen = cand.prefixLen;
            target.cursor = 0;
            outSubnetProbes->push_back(target);
        }
    }
    CollectRoutedVpnSubnets(cand.ifIndex, cand.ipHostOrder, *outSubnetProbes);
}

inline std::vector<AdapterSelectCandidate> CollectAdapterSelectCandidates(
    const std::vector<uint32_t>& customTargets,
    std::vector<uint32_t>* outInterfaceBcasts = nullptr) {
    std::vector<AdapterSelectCandidate> candidates;
    if (outInterfaceBcasts) outInterfaceBcasts->clear();

    ULONG size = 0;
    const ULONG flags = GAA_FLAG_INCLUDE_PREFIX | GAA_FLAG_INCLUDE_GATEWAYS | GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;
    if (GetAdaptersAddresses(AF_INET, flags, nullptr, nullptr, &size) != ERROR_BUFFER_OVERFLOW || size == 0) {
        return candidates;
    }

    std::vector<uint8_t> buf(size);
    auto* addrs = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buf.data());
    if (GetAdaptersAddresses(AF_INET, flags, nullptr, addrs, &size) != NO_ERROR) {
        return candidates;
    }

    const uint32_t winBestIf = QueryWindowsBestInterfaceIndex();
    const std::map<uint32_t, uint32_t> defaultMetrics = QueryDefaultRouteMetrics();

    for (auto* a = addrs; a; a = a->Next) {
        if (a->OperStatus != IfOperStatusUp) continue;
        if (a->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;

        std::string rawDesc = WideToUtf8Raw(a->Description);
        std::string rawFriendly = WideToUtf8Raw(a->FriendlyName);
        std::string rawGuid = a->AdapterName ? a->AdapterName : "";

        std::string combined = ToLowerAscii(rawDesc.c_str()) + " " + ToLowerAscii(rawFriendly.c_str());
        if (!rawGuid.empty()) {
            combined += " ";
            combined += ToLowerAscii(rawGuid.c_str());
        }

        AdapterClassification cls = ClassifyAdapter(combined, a->IfType);
        bool hasGateway = HasValidIpv4Gateway(a);
        uint32_t ifaceMetric = (a->Ipv4Metric != 0) ? static_cast<uint32_t>(a->Ipv4Metric) : 0xFFFFFFFFu;
        uint32_t defMetric = 0xFFFFFFFFu;
        auto dmIt = defaultMetrics.find(a->IfIndex);
        if (dmIt != defaultMetrics.end()) defMetric = dmIt->second;
        bool isBestRoute = (winBestIf != 0 && a->IfIndex == winBestIf);
        uint64_t speedBps = (a->TransmitLinkSpeed != ~0ULL) ? static_cast<uint64_t>(a->TransmitLinkSpeed) : 0;

        for (auto* u = a->FirstUnicastAddress; u; u = u->Next) {
            if (!u->Address.lpSockaddr || u->Address.lpSockaddr->sa_family != AF_INET) continue;
            auto* sin = reinterpret_cast<sockaddr_in*>(u->Address.lpSockaddr);
            uint32_t ip = ntohl(sin->sin_addr.s_addr);
            if (ip == 0 || (ip >> 24) == 127) continue;

            uint8_t prefixLen = (u->OnLinkPrefixLength >= 1 && u->OnLinkPrefixLength <= 32) ? u->OnLinkPrefixLength : 24;

            AdapterSelectCandidate cand;
            cand.ipHostOrder = ip;
            cand.prefixLen = prefixLen;
            cand.ifIndex = a->IfIndex;
            cand.ifType = a->IfType;
            cand.hasGateway = hasGateway;
            cand.isGamingVpn = cls.isGamingVpn;
            cand.isLayer3TunVpn = cls.isLayer3TunVpn;
            cand.isVirtual = cls.isVirtual;
            cand.isHostOnlyVirtual = cls.isHostOnlyVirtual;
            cand.isWindowsBestRoute = isBestRoute;
            cand.matchesCustomBroadcast = MatchesCustomBroadcastTarget(ip, prefixLen, customTargets);
            cand.ipv4Metric = ifaceMetric;
            cand.defaultRouteMetric = defMetric;
            cand.linkSpeedBps = speedBps;
            cand.friendlyName = rawFriendly;
            cand.description = rawDesc;
            cand.adapterGuid = rawGuid;
            ScoreAdapterCandidate(cand);

            const bool broadcastEligible = (!cls.isVirtual || IsExternalBridgedOrGuestCandidate(cand));
            if (outInterfaceBcasts && broadcastEligible && (ip & 0xFFFF0000u) != 0xA9FE0000u && prefixLen >= 1 && prefixLen < 31) {
                uint32_t mask = (~0u) << (32 - prefixLen);
                uint32_t bcast = ip | ~mask;
                if (std::find(outInterfaceBcasts->begin(), outInterfaceBcasts->end(), bcast) == outInterfaceBcasts->end()) {
                    outInterfaceBcasts->push_back(bcast);
                }
            }

            candidates.push_back(std::move(cand));
        }
    }
    return candidates;
}

inline std::vector<EligibleInterface> BuildDiscoveryInterfacesForSelection(
    std::vector<AdapterSelectCandidate>& candidates,
    int pinnedIndex,
    std::vector<SubnetProbeTarget>* outSubnetProbes = nullptr) {
    std::vector<EligibleInterface> result;
    if (outSubnetProbes) outSubnetProbes->clear();

    if (pinnedIndex >= 0 && pinnedIndex < static_cast<int>(candidates.size())) {
        const auto& cand = candidates[pinnedIndex];
        ScoreAdapterCandidate(candidates[pinnedIndex]);
        result.push_back(ToEligibleInterface(cand));
        AddVpnSubnetsForCandidate(cand, outSubnetProbes);
        return result;
    }

    for (auto& cand : candidates) {
        if ((cand.ipHostOrder & 0xFFFF0000u) == 0xA9FE0000u) continue;
        if (cand.isVirtual && !IsExternalBridgedOrGuestCandidate(cand)) continue;
        ScoreAdapterCandidate(cand);
        result.push_back(ToEligibleInterface(cand));
        AddVpnSubnetsForCandidate(cand, outSubnetProbes);
    }
    return result;
}

inline std::vector<EligibleInterface> EnumerateSelectableIpv4Adapters() {
    std::vector<AdapterSelectCandidate> candidates = CollectAdapterSelectCandidates({});
    std::vector<size_t> order;
    order.reserve(candidates.size());
    for (size_t i = 0; i < candidates.size(); ++i) {
        const uint32_t ip = candidates[i].ipHostOrder;
        if (ip == 0 || (ip >> 24) == 127 || (ip & 0xFFFF0000u) == 0xA9FE0000u) continue;
        ScoreAdapterCandidate(candidates[i]);
        order.push_back(i);
    }
    std::sort(order.begin(), order.end(), [&](size_t ia, size_t ib) {
        const auto& a = candidates[ia];
        const auto& b = candidates[ib];
        if (a.score != b.score) return a.score > b.score;
        if (a.isWindowsBestRoute != b.isWindowsBestRoute) return a.isWindowsBestRoute > b.isWindowsBestRoute;
        if (a.defaultRouteMetric != b.defaultRouteMetric) return a.defaultRouteMetric < b.defaultRouteMetric;
        if (a.ipv4Metric != b.ipv4Metric) return a.ipv4Metric < b.ipv4Metric;
        if (a.linkSpeedBps != b.linkSpeedBps) return a.linkSpeedBps > b.linkSpeedBps;
        if (a.ipHostOrder != b.ipHostOrder) return a.ipHostOrder < b.ipHostOrder;
        return a.friendlyName < b.friendlyName;
    });
    std::vector<EligibleInterface> result;
    result.reserve(order.size());
    for (size_t idx : order) {
        result.push_back(ToEligibleInterface(candidates[idx]));
    }
    return result;
}

inline std::vector<EligibleInterface> EnumerateEligibleIpv4Interfaces(
    std::vector<SubnetProbeTarget>* outSubnetProbes = nullptr,
    uint32_t* outBestPrimaryIpHostOrder = nullptr) {
    if (outSubnetProbes) outSubnetProbes->clear();

    std::vector<AdapterSelectCandidate> rawCandidates = CollectAdapterSelectCandidates({});
    std::vector<AdapterSelectCandidate> eligibleCandidates;
    std::vector<EligibleInterface> result;
    for (auto& cand : rawCandidates) {
        if (cand.ipHostOrder == 0 || (cand.ipHostOrder >> 24) == 127 || (cand.ipHostOrder & 0xFFFF0000u) == 0xA9FE0000u) {
            continue;
        }
        if (cand.isVirtual && !IsExternalBridgedOrGuestCandidate(cand)) {
            continue;
        }
        result.push_back(ToEligibleInterface(cand));
        AddVpnSubnetsForCandidate(cand, outSubnetProbes);
        eligibleCandidates.push_back(std::move(cand));
    }

    if (outBestPrimaryIpHostOrder) {
        int bestIdx = SelectBestAdapterIndex(eligibleCandidates);
        *outBestPrimaryIpHostOrder = (bestIdx >= 0) ? eligibleCandidates[bestIdx].ipHostOrder : 0;
    }
    return result;
}

inline std::vector<uint32_t> CollectVpnPeerCandidates(
    const std::set<uint32_t>& localIps,
    const std::set<uint32_t>& eligibleIfIndices = {}) {
    std::vector<uint32_t> out;
    auto pushUnique = [&](uint32_t ipHost) {
        if (!IsPrivateOrVpnIpv4(ipHost)) return;
        if (localIps.count(ipHost) != 0) return;
        if (std::find(out.begin(), out.end(), ipHost) == out.end()) {
            out.push_back(ipHost);
        }
    };

    // 1. Check /32 host routes in IPv4 routing table (common for Tailscale/EasyTier/WireGuard mesh peers)
    ULONG fwdSize = 0;
    if (GetIpForwardTable(nullptr, &fwdSize, FALSE) == ERROR_INSUFFICIENT_BUFFER && fwdSize > 0) {
        std::vector<uint8_t> buf(fwdSize);
        auto* fwd = reinterpret_cast<MIB_IPFORWARDTABLE*>(buf.data());
        if (GetIpForwardTable(fwd, &fwdSize, FALSE) == NO_ERROR) {
            for (DWORD i = 0; i < fwd->dwNumEntries; ++i) {
                const auto& row = fwd->table[i];
                uint32_t dest = ntohl(row.dwForwardDest);
                uint32_t mask = ntohl(row.dwForwardMask);
                if (mask != 0xFFFFFFFFu) continue;
                if (!eligibleIfIndices.empty() && eligibleIfIndices.count(row.dwForwardIfIndex) == 0) {
                    continue;
                }
                pushUnique(dest);
            }
        }
    }

    // 2. Check ARP / neighbor table for active VPN / LAN neighbors on eligible interfaces
    ULONG arpSize = 0;
    if (GetIpNetTable(nullptr, &arpSize, FALSE) == ERROR_INSUFFICIENT_BUFFER && arpSize > 0) {
        std::vector<uint8_t> buf(arpSize);
        auto* arp = reinterpret_cast<MIB_IPNETTABLE*>(buf.data());
        if (GetIpNetTable(arp, &arpSize, FALSE) == NO_ERROR) {
            for (DWORD i = 0; i < arp->dwNumEntries; ++i) {
                const auto& row = arp->table[i];
                if (row.dwType != MIB_IPNET_TYPE_DYNAMIC && row.dwType != MIB_IPNET_TYPE_STATIC) continue;
                if (!eligibleIfIndices.empty() && eligibleIfIndices.count(row.dwIndex) == 0) {
                    continue;
                }
                uint32_t ipHost = ntohl(row.dwAddr);
                if ((ipHost & 0xFFu) == 0 || (ipHost & 0xFFu) == 255) continue;
                pushUnique(ipHost);
            }
        }
    }

    return out;
}

inline std::vector<uint32_t> GeneratePacedSubnetProbeSlice(
    uint32_t baseNetworkHostOrder,
    uint8_t prefixLen,
    uint32_t localIpHostOrder,
    uint32_t cursor,
    uint32_t maxCount,
    uint32_t* nextCursor) {
    std::vector<uint32_t> targets;
    if (prefixLen < 24 || prefixLen > 30 || maxCount == 0) {
        if (nextCursor) *nextCursor = 0;
        return targets;
    }

    const uint32_t hostBits = 32u - static_cast<uint32_t>(prefixLen);
    const uint32_t totalAddrs = 1u << hostBits;
    if (totalAddrs <= 2u) {
        if (nextCursor) *nextCursor = 0;
        return targets;
    }

    const uint32_t mask = (~0u) << hostBits;
    const uint32_t net = baseNetworkHostOrder & mask;
    const uint32_t usableHosts = totalAddrs - 2u; // host offsets 1 .. totalAddrs-2

    uint32_t pos = cursor % usableHosts;
    uint32_t steps = (std::min)(maxCount, usableHosts);
    targets.reserve(steps);

    for (uint32_t i = 0; i < steps; ++i) {
        uint32_t hostOffset = 1u + ((pos + i) % usableHosts);
        uint32_t candidate = net | hostOffset;
        if (candidate != localIpHostOrder) {
            targets.push_back(candidate);
        }
    }

    if (nextCursor) {
        *nextCursor = (pos + steps) % usableHosts;
    }
    return targets;
}

} // namespace refix_vpn
