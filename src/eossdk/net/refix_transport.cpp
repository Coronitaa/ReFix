#include "refix_transport.h"
#include "../core/refix_config.h"
#include "../core/refix_log.h"
#include "../../lan_core/refix_lan_firewall.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <set>
#include <unordered_set>
#include <vector>
#include <algorithm>

#ifndef SIO_UDP_CONNRESET
#define SIO_UDP_CONNRESET _WSAIOW(IOC_VENDOR, 12)
#endif

// EOS LAN discovery ports, kept apart from the Steam LanCore range (47584..47599)
static constexpr uint16_t kEosDiscoveryPortBase = 47610;
static constexpr uint16_t kEosDiscoveryPortLast = 47615;

namespace refix {

std::string Endpoint::ToString() const {
    in_addr a{};
    a.s_addr = Ipv4;
    char buf[64];
    snprintf(buf, sizeof(buf), "%s:%u", inet_ntoa(a), (unsigned)Port);
    return buf;
}

Endpoint Endpoint::Parse(const std::string& hostPort) {
    Endpoint e;
    size_t colon = hostPort.find_last_of(':');
    if (colon == std::string::npos) return e;
    std::string host = hostPort.substr(0, colon);
    e.Ipv4 = inet_addr(host.c_str());
    if (e.Ipv4 == INADDR_NONE) e.Ipv4 = 0;
    e.Port = (uint16_t)std::atoi(hostPort.c_str() + colon + 1);
    return e;
}

Transport& Transport::Get() { static Transport t; return t; }

namespace {

struct LocalIpv4Info {
    uint32_t    ipNetOrder = 0;
    uint8_t     prefixLen  = 24;
    bool        isPinned   = false;
    bool        isWindowsBestRoute = false;
    std::string pinnedFilter;
};

void DisableUdpConnReset(SOCKET s) {
    DWORD bytesReturned = 0;
    BOOL newBehavior = FALSE;
    WSAIoctl(s, SIO_UDP_CONNRESET, &newBehavior, sizeof(newBehavior),
             nullptr, 0, &bytesReturned, nullptr, nullptr);
}

std::string ResolveConfiguredLocalIp(const char*& outSource) {
    for (const char* envName : { "REFIX_LOCAL_IP", "REFIX_LAN_INTERFACE_IP", "REFIX_BIND_IP", "REFIX_NETWORK_LOCALIP", "REFIX_NETWORK_ADAPTER" }) {
        char buf[256] = {};
        DWORD n = GetEnvironmentVariableA(envName, buf, (DWORD)sizeof(buf));
        if (n > 0 && n < sizeof(buf)) {
            std::string trimmed = Trim(std::string(buf, n));
            if (!trimmed.empty()) {
                outSource = envName;
                return trimmed;
            }
        }
    }
    std::string cfgIp = Trim(Config::Get().GetString("Network", "LocalIP", ""));
    if (!cfgIp.empty()) {
        outSource = "[Network] LocalIP";
        return cfgIp;
    }
    std::string cfgAdapter = Trim(Config::Get().GetString("Network", "NetworkAdapter", ""));
    if (!cfgAdapter.empty()) {
        outSource = "[Network] NetworkAdapter";
        return cfgAdapter;
    }
    std::string globalPref = refix_vpn::ReadGlobalPreferredAdapter();
    if (!globalPref.empty()) {
        outSource = "[Overlay] PreferredAdapter";
        return globalPref;
    }
    return "";
}

std::vector<uint32_t> ParseCustomBroadcastIps() {
    std::string raw;
    char envBuf[1024] = {};
    DWORD n = GetEnvironmentVariableA("REFIX_NETWORK_CUSTOMBROADCASTS", envBuf, (DWORD)sizeof(envBuf));
    if (n > 0 && n < sizeof(envBuf)) raw = Trim(std::string(envBuf, n));
    if (raw.empty()) raw = Trim(Config::Get().GetString("Network", "CustomBroadcasts", ""));
    if (raw.empty()) raw = Trim(Config::Get().GetString("Unreal.Networking", "CustomBroadcasts", ""));

    std::vector<uint32_t> out;
    size_t start = 0;
    while (start < raw.size()) {
        size_t end = raw.find_first_of(",;\r\n", start);
        if (end == std::string::npos) end = raw.size();
        std::string tok = Trim(raw.substr(start, end - start));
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

// Best-effort local IPv4 using Windows-preferred adapter scoring and [Network] LocalIP/NetworkAdapter override.
LocalIpv4Info DiscoverLocalIpv4() {
    const char* explicitSource = nullptr;
    std::string explicitStr = ResolveConfiguredLocalIp(explicitSource);
    uint32_t explicitNetIp = 0;
    if (!explicitStr.empty()) {
        in_addr parsed{};
        if (inet_pton(AF_INET, explicitStr.c_str(), &parsed) == 1 &&
            parsed.s_addr != 0 && parsed.s_addr != INADDR_NONE) {
            explicitNetIp = parsed.s_addr;
        }
    }

    const std::vector<uint32_t> customTargets = ParseCustomBroadcastIps();
    std::vector<refix_vpn::AdapterSelectCandidate> candidates =
        refix_vpn::CollectAdapterSelectCandidates(customTargets, nullptr);

    if (!candidates.empty()) {
        std::string reason;
        bool matchedExplicit = false;
        int bestIdx = refix_vpn::SelectBestAdapterIndex(candidates, explicitStr, &reason, &matchedExplicit);
        if (bestIdx >= 0) {
            const auto& best = candidates[bestIdx];
            LocalIpv4Info info;
            info.ipNetOrder = htonl(best.ipHostOrder);
            info.prefixLen = best.prefixLen;
            info.isPinned = matchedExplicit && !explicitStr.empty();
            info.isWindowsBestRoute = best.isWindowsBestRoute;
            if (info.isPinned) {
                info.pinnedFilter = explicitStr;
                if (best.prefixLen >= 1 && best.prefixLen < 32) {
                    uint32_t mask = (~0u) << (32u - best.prefixLen);
                    refix::lan::LanFirewall::Get().AddAllowedSubnet(best.ipHostOrder & mask, mask);
                } else {
                    refix::lan::LanFirewall::Get().AddAllowedIp(best.ipHostOrder);
                }
            }
            if (info.isPinned && explicitSource) {
                RFLOG(Net, "Transport: using configured %s '%s' -> %u.%u.%u.%u/%u [%s]",
                      explicitSource, explicitStr.c_str(),
                      (best.ipHostOrder >> 24) & 0xFF, (best.ipHostOrder >> 16) & 0xFF,
                      (best.ipHostOrder >> 8) & 0xFF, best.ipHostOrder & 0xFF,
                      (unsigned)best.prefixLen, best.friendlyName.c_str());
            } else {
                RFLOG(Net, "Transport: selected %u.%u.%u.%u/%u [%s] (%s, metric=%u, speed=%lluMbps)",
                      (best.ipHostOrder >> 24) & 0xFF, (best.ipHostOrder >> 16) & 0xFF,
                      (best.ipHostOrder >> 8) & 0xFF, best.ipHostOrder & 0xFF,
                      (unsigned)best.prefixLen, best.friendlyName.c_str(), reason.c_str(),
                      best.ipv4Metric, static_cast<unsigned long long>(best.linkSpeedBps / 1000000ULL));
            }
            return info;
        }
    }

    if (explicitNetIp != 0) {
        RFLOG(Net, "Transport: using configured %s %s/24", explicitSource, explicitStr.c_str());
        uint32_t hostIp = ntohl(explicitNetIp);
        refix::lan::LanFirewall::Get().AddAllowedSubnet(hostIp & 0xFFFFFF00u, 0xFFFFFF00u);
        LocalIpv4Info info;
        info.ipNetOrder = explicitNetIp;
        info.prefixLen = 24;
        info.isPinned = true;
        info.pinnedFilter = explicitStr;
        return info;
    }

    char host[256] = {0};
    if (gethostname(host, sizeof(host)) != 0) return { htonl(INADDR_LOOPBACK), 8 };

    addrinfo hints{}; hints.ai_family = AF_INET; hints.ai_socktype = SOCK_DGRAM;
    addrinfo* res = nullptr;
    if (getaddrinfo(host, nullptr, &hints, &res) != 0 || !res) return { htonl(INADDR_LOOPBACK), 8 };

    uint32_t best = 0;
    for (addrinfo* p = res; p; p = p->ai_next) {
        auto* sa = (sockaddr_in*)p->ai_addr;
        uint32_t addr = sa->sin_addr.s_addr;
        uint32_t hostOrder = ntohl(addr);
        if ((hostOrder >> 24) == 127) continue;      // loopback
        best = addr;
        break;
    }
    freeaddrinfo(res);
    return best ? LocalIpv4Info{ best, 24 } : LocalIpv4Info{ htonl(INADDR_LOOPBACK), 8 };
}

} // namespace

bool Transport::Start() {
    if (m_running) return true;

    WSADATA wsa{};
    WSAStartup(MAKEWORD(2, 2), &wsa);

    auto& cfg = Config::Get();
    std::string group = cfg.GetString("Network", "DiscoveryGroup", "239.255.71.84");
    // Not [Network] ListenPort: that one belongs to the Steam LanCore discovery (47584..47599), and
    // sharing it with SO_REUSEADDR lets this socket swallow LanCore's unicast beacons.
    m_groupPort = (uint16_t)cfg.GetInt("Network", "EOSDiscoveryPort", kEosDiscoveryPortBase);
    m_groupAddr = inet_addr(group.c_str());
    if (m_groupAddr == INADDR_NONE) m_groupAddr = inet_addr("239.255.71.84");

    // Unicast socket: an ephemeral port, so any number of instances coexist.
    SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET) { RFLOG(Net, "Transport: socket() failed (%d)", WSAGetLastError()); return false; }
    DisableUdpConnReset(s);

    sockaddr_in bindAddr{};
    bindAddr.sin_family = AF_INET;
    bindAddr.sin_addr.s_addr = htonl(INADDR_ANY);
    bindAddr.sin_port = 0;
    if (bind(s, (sockaddr*)&bindAddr, sizeof(bindAddr)) != 0) {
        RFLOG(Net, "Transport: bind() failed (%d)", WSAGetLastError());
        closesocket(s);
        return false;
    }

    int yes = 1;
    setsockopt(s, SOL_SOCKET, SO_BROADCAST, (const char*)&yes, sizeof(yes));
    // Loop multicast back to this host so instances on one PC find each other.
    unsigned char loop = 1;
    setsockopt(s, IPPROTO_IP, IP_MULTICAST_LOOP, (const char*)&loop, sizeof(loop));
    unsigned char ttl = (unsigned char)cfg.GetInt("Network", "DiscoveryTtl", 1);
    setsockopt(s, IPPROTO_IP, IP_MULTICAST_TTL, (const char*)&ttl, sizeof(ttl));

    // Pin multicast egress to the adapter we advertise, so the looped-back copy reaches the other
    // instances' group sockets on this PC instead of leaving through whatever the route picks.
    const LocalIpv4Info localInfo = DiscoverLocalIpv4();
    const uint32_t localIp = localInfo.ipNetOrder;
    m_isAdapterPinned = localInfo.isPinned;
    m_pinnedIsWindowsBestRoute = localInfo.isWindowsBestRoute;
    m_pinnedAdapterFilter = localInfo.pinnedFilter;
    if (localIp != 0 && localIp != htonl(INADDR_LOOPBACK)) {
        in_addr ifAddr{}; ifAddr.s_addr = localIp;
        setsockopt(s, IPPROTO_IP, IP_MULTICAST_IF, (const char*)&ifAddr, sizeof(ifAddr));
    }

    // Populate eligible VPN/LAN discovery state before joining multicast groups.
    {
        std::lock_guard<std::mutex> lk(m_discoveryMutex);
        RefreshDiscoveryStateLocked();
    }

    sockaddr_in bound{};
    int boundLen = sizeof(bound);
    getsockname(s, (sockaddr*)&bound, &boundLen);

    // Group socket: shared port, joined by every instance on the machine.
    SOCKET g = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (g != INVALID_SOCKET) {
        DisableUdpConnReset(g);
        setsockopt(g, SOL_SOCKET, SO_REUSEADDR, (const char*)&yes, sizeof(yes));
        sockaddr_in ga{};
        ga.sin_family = AF_INET;
        ga.sin_addr.s_addr = htonl(INADDR_ANY);
        ga.sin_port = htons(m_groupPort);
        bool boundGroup = (bind(g, (sockaddr*)&ga, sizeof(ga)) == 0);
        if (!boundGroup) {
            for (uint16_t altPort = kEosDiscoveryPortBase + 1; altPort <= kEosDiscoveryPortLast; ++altPort) {
                ga.sin_port = htons(altPort);
                if (bind(g, (sockaddr*)&ga, sizeof(ga)) == 0) {
                    m_groupPort = altPort;
                    boundGroup = true;
                    RFLOG(Net, "Transport: discovery bound to fallback port %u", altPort);
                    break;
                }
            }
        }
        if (!boundGroup) {
            RFLOG(Net, "Transport: discovery bind(%u) failed (%d)", m_groupPort, WSAGetLastError());
            closesocket(g);
            g = INVALID_SOCKET;
        } else {
            ip_mreq mreq{};
            mreq.imr_multiaddr.s_addr = m_groupAddr;
            if (m_isAdapterPinned) {
                if (localIp != 0 && localIp != htonl(INADDR_LOOPBACK)) {
                    mreq.imr_interface.s_addr = localIp;
                    if (setsockopt(g, IPPROTO_IP, IP_ADD_MEMBERSHIP, (const char*)&mreq, sizeof(mreq)) != 0) {
                        RFLOG(Net, "Transport: joining %s on pinned adapter failed (%d) - using unicast/subnet discovery",
                              group.c_str(), WSAGetLastError());
                    }
                }
            } else {
                mreq.imr_interface.s_addr = htonl(INADDR_ANY);
                if (setsockopt(g, IPPROTO_IP, IP_ADD_MEMBERSHIP, (const char*)&mreq, sizeof(mreq)) != 0)
                    RFLOG(Net, "Transport: joining %s failed (%d) - LAN discovery may be limited",
                          group.c_str(), WSAGetLastError());
                // Also join on the advertised adapter and all eligible LAN/VPN adapters; ANY may resolve to only one.
                if (localIp != 0 && localIp != htonl(INADDR_LOOPBACK)) {
                    mreq.imr_interface.s_addr = localIp;
                    setsockopt(g, IPPROTO_IP, IP_ADD_MEMBERSHIP, (const char*)&mreq, sizeof(mreq));
                }
                std::lock_guard<std::mutex> lk(m_discoveryMutex);
                for (const auto& iface : m_eligibleInterfaces) {
                    uint32_t netIf = htonl(iface.ipHostOrder);
                    if (netIf != 0 && netIf != localIp && netIf != htonl(INADDR_LOOPBACK)) {
                        mreq.imr_interface.s_addr = netIf;
                        setsockopt(g, IPPROTO_IP, IP_ADD_MEMBERSHIP, (const char*)&mreq, sizeof(mreq));
                    }
                }
            }
        }
    }

    // Additional broadcast targets for VPNs and multi-subnet setups.
    m_extraBroadcasts.clear();
    std::string extras = cfg.GetString("Network", "CustomBroadcasts", "");
    if (extras.empty()) extras = cfg.GetString("Unreal.Networking", "CustomBroadcasts", "");
    if (extras.empty()) {
        char envBuf[1024] = {};
        DWORD n = GetEnvironmentVariableA("REFIX_NETWORK_CUSTOMBROADCASTS", envBuf, (DWORD)sizeof(envBuf));
        if (n > 0 && n < sizeof(envBuf)) extras.assign(envBuf, n);
    }
    size_t start = 0;
    while (start < extras.size()) {
        size_t end = extras.find_first_of(",;\r\n", start);
        if (end == std::string::npos) end = extras.size();
        std::string one = Trim(extras.substr(start, end - start));
        start = end + 1;
        if (one.empty()) continue;
        Endpoint ep;
        bool ok = false;
        if (one.find(':') != std::string::npos) {
            ep = Endpoint::Parse(one);
            ok = ep.Valid();
        } else {
            in_addr parsed{};
            if (inet_pton(AF_INET, one.c_str(), &parsed) == 1 && parsed.s_addr != 0 && parsed.s_addr != INADDR_NONE) {
                ep.Ipv4 = parsed.s_addr;
                ep.Port = 0; // Port-less entries sweep discovery fallback ports in SendToGroup.
                ok = true;
            }
        }
        if (ok) {
            m_extraBroadcasts.push_back(ep);
            refix::lan::LanFirewall::Get().AddAllowedIp(ntohl(ep.Ipv4));
        }
    }

    m_socket      = (uintptr_t)s;
    m_groupSocket = (uintptr_t)g;
    m_local.Ipv4  = localIp;
    m_local.Port  = ntohs(bound.sin_port);
    m_localPrefixLen = localInfo.prefixLen;
    m_running     = true;
    m_thread      = std::thread(&Transport::ReceiveLoop, this);

    RFLOG(Net, "Transport up: local=%s discovery=%s:%u",
          m_local.ToString().c_str(), group.c_str(), (unsigned)m_groupPort);
    return true;
}

void Transport::Stop() {
    if (!m_running) return;
    m_running = false;
    // Wake up ReceiveLoop thread gracefully
    if (m_socket != (uintptr_t)-1 && m_local.Port != 0) {
        sockaddr_in loopSin{};
        loopSin.sin_family = AF_INET;
        loopSin.sin_addr.s_addr = htonl(0x7F000001);
        loopSin.sin_port = htons(m_local.Port);
        char wake = 0;
        sendto((SOCKET)m_socket, &wake, 1, 0, (sockaddr*)&loopSin, sizeof(loopSin));
    }
    if (m_thread.joinable()) m_thread.join();
    if (m_socket != (uintptr_t)-1)      closesocket((SOCKET)m_socket);
    if (m_groupSocket != (uintptr_t)-1) closesocket((SOCKET)m_groupSocket);
    m_socket = m_groupSocket = (uintptr_t)-1;
}

void Transport::RefreshDiscoveryStateLocked() {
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
    for (auto& np : newProbes) {
        uint32_t mask = (np.prefixLen >= 1 && np.prefixLen < 32) ? (~0u << (32u - np.prefixLen)) : 0xFFFFFFFFu;
        refix::lan::LanFirewall::Get().AddAllowedSubnet(np.networkHostOrder & mask, mask);
        for (const auto& old : m_vpnSubnetProbes) {
            if (old.networkHostOrder == np.networkHostOrder && old.prefixLen == np.prefixLen) {
                np.cursor = old.cursor;
                break;
            }
        }
    }
    std::set<uint32_t> vpnIfIndices;
    for (const auto& iface : ifaces) {
        if (iface.isGamingVpn || iface.isLayer3TunVpn) {
            vpnIfIndices.insert(iface.ifIndex);
        }
    }
    std::set<uint32_t> localIps = refix_vpn::CollectLocalIpv4Set();
    std::vector<uint32_t> directPeers = vpnIfIndices.empty()
        ? std::vector<uint32_t>{}
        : refix_vpn::CollectVpnPeerCandidates(localIps, vpnIfIndices);
    m_eligibleInterfaces = std::move(ifaces);
    m_vpnSubnetProbes = std::move(newProbes);
    m_vpnDirectPeers = std::move(directPeers);
    m_lastDiscoveryRefreshMs = GetTickCount64();
}

bool Transport::SendTo(const Endpoint& to, const void* data, size_t len) {
    if (!m_running || !to.Valid()) return false;
    uint32_t ipHost = ntohl(to.Ipv4);
    if (!refix::lan::LanFirewall::Get().IsAllowedIpv4(ipHost)) {
        refix::lan::LanFirewall::Get().RecordBlockedEgress();
        return false;
    }
    if (to.Ipv4 != htonl(INADDR_LOOPBACK) && to.Ipv4 != htonl(INADDR_BROADCAST)) {
        std::lock_guard<std::mutex> lk(m_discoveryMutex);
        auto it = std::find(m_knownPeers.begin(), m_knownPeers.end(), to);
        if (it == m_knownPeers.end()) {
            if (m_knownPeers.size() >= 64) m_knownPeers.erase(m_knownPeers.begin());
            m_knownPeers.push_back(to);
        }
    }
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = to.Ipv4;
    a.sin_port = htons(to.Port);
    int sent = sendto((SOCKET)m_socket, (const char*)data, (int)len, 0, (sockaddr*)&a, sizeof(a));
    return sent == (int)len;
}

bool Transport::SendToGroup(const void* data, size_t len) {
    if (!m_running) return false;

    std::vector<refix_vpn::EligibleInterface> ifacesCopy;
    std::vector<uint32_t> vpnDirectPeers;
    std::vector<uint32_t> vpnPacedProbes;
    std::vector<Endpoint> knownPeersCopy;
    {
        std::lock_guard<std::mutex> lk(m_discoveryMutex);
        if (m_lastDiscoveryRefreshMs == 0 || (GetTickCount64() - m_lastDiscoveryRefreshMs) > 15000) {
            RefreshDiscoveryStateLocked();
        }
        ifacesCopy = m_eligibleInterfaces;
        vpnDirectPeers = m_vpnDirectPeers;
        knownPeersCopy = m_knownPeers;
        if (!m_vpnSubnetProbes.empty()) {
            static size_t s_eosProbeIdx = 0;
            size_t idx = s_eosProbeIdx % m_vpnSubnetProbes.size();
            ++s_eosProbeIdx;
            auto& probe = m_vpnSubnetProbes[idx];
            uint32_t nextCur = probe.cursor;
            vpnPacedProbes = refix_vpn::GeneratePacedSubnetProbeSlice(
                probe.networkHostOrder, probe.prefixLen, probe.localIpHostOrder, probe.cursor, 64, &nextCur);
            probe.cursor = nextCur;
        }
    }

    auto blastPort = [&](uint32_t addr, uint16_t port) {
        if (!refix::lan::LanFirewall::Get().IsAllowedIpv4(ntohl(addr))) {
            refix::lan::LanFirewall::Get().RecordBlockedEgress();
            return false;
        }
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = addr;
        a.sin_port = htons(port);
        return sendto((SOCKET)m_socket, (const char*)data, (int)len, 0,
                      (sockaddr*)&a, sizeof(a)) == (int)len;
    };

    auto blast = [&](uint32_t addr) {
        bool res = blastPort(addr, m_groupPort);
        for (uint16_t alt = kEosDiscoveryPortBase; alt <= kEosDiscoveryPortLast; ++alt) {
            if (alt != m_groupPort) {
                blastPort(addr, alt);
            }
        }
        return res;
    };

    // Multicast is the primary channel (it reaches other instances on this
    // machine and other machines on the LAN). Limited broadcast is sent as well
    // because some networks and virtual adapters drop multicast: duplicate
    // announcements are harmless, a missed lobby is not.
    bool any = blast(m_groupAddr);
    for (const auto& iface : ifacesCopy) {
        uint32_t ifNet = htonl(iface.ipHostOrder);
        if (ifNet != 0 && ifNet != m_local.Ipv4 && (iface.isGamingVpn || iface.broadcastHostOrder != 0)) {
            in_addr mif{};
            mif.s_addr = ifNet;
            if (setsockopt((SOCKET)m_socket, IPPROTO_IP, IP_MULTICAST_IF, (const char*)&mif, sizeof(mif)) == 0) {
                any = blast(m_groupAddr) || any;
            }
        }
    }
    if (m_local.Ipv4 != 0 && m_local.Ipv4 != htonl(INADDR_LOOPBACK)) {
        in_addr restoreIf{};
        restoreIf.s_addr = m_local.Ipv4;
        setsockopt((SOCKET)m_socket, IPPROTO_IP, IP_MULTICAST_IF, (const char*)&restoreIf, sizeof(restoreIf));
    }

    if (!m_isAdapterPinned || m_pinnedIsWindowsBestRoute) {
        any = blast(htonl(INADDR_BROADCAST)) || any;
    }
    any = blast(htonl(INADDR_LOOPBACK)) || any;
    uint32_t primaryBcastNet = 0;
    if (m_local.Ipv4 != 0 && m_local.Ipv4 != htonl(INADDR_LOOPBACK)) {
        blast(m_local.Ipv4);
        uint32_t hostIp = ntohl(m_local.Ipv4);
        if (m_localPrefixLen >= 1 && m_localPrefixLen < 31) {
            uint32_t mask = (~0u) << (32 - m_localPrefixLen);
            primaryBcastNet = htonl(hostIp | ~mask);
            blast(primaryBcastNet);
        }
    }
    for (const auto& iface : ifacesCopy) {
        if (iface.broadcastHostOrder != 0) {
            uint32_t bNet = htonl(iface.broadcastHostOrder);
            if (bNet != primaryBcastNet && bNet != htonl(INADDR_BROADCAST)) {
                any = blast(bNet) || any;
            }
        }
    }
    for (const Endpoint& extra : m_extraBroadcasts) {
        if (extra.Port != 0) any = blastPort(extra.Ipv4, extra.Port) || any;
        else any = blast(extra.Ipv4) || any;
    }

    // Layer-3 TUN VPN unicast discovery (EasyTier/Tailscale/WireGuard/Radmin)
    std::unordered_set<uint64_t> sentUnicast;
    auto sendUnicast = [&](uint32_t netIp, uint16_t port) {
        if (netIp == 0 || port == 0 || netIp == m_local.Ipv4 || netIp == htonl(INADDR_LOOPBACK)) return;
        uint64_t key = (static_cast<uint64_t>(netIp) << 16) | port;
        if (!sentUnicast.insert(key).second) return;
        any = blastPort(netIp, port) || any;
    };
    for (const auto& kp : knownPeersCopy) {
        sendUnicast(kp.Ipv4, kp.Port);
        sendUnicast(kp.Ipv4, m_groupPort);
    }
    for (uint32_t vpnHostIp : vpnDirectPeers) {
        uint32_t netIp = htonl(vpnHostIp);
        sendUnicast(netIp, m_groupPort);
        for (uint16_t alt = kEosDiscoveryPortBase; alt <= kEosDiscoveryPortLast && alt <= kEosDiscoveryPortBase + 2; ++alt) {
            sendUnicast(netIp, alt);
        }
    }
    for (uint32_t probeHostIp : vpnPacedProbes) {
        sendUnicast(htonl(probeHostIp), m_groupPort);
    }
    return any;
}

void Transport::ReceiveLoop() {
    std::vector<uint8_t> buf(64 * 1024);
    while (m_running) {
        fd_set rd;
        FD_ZERO(&rd);
        SOCKET s = (SOCKET)m_socket;
        SOCKET g = (SOCKET)m_groupSocket;
        if (s != INVALID_SOCKET) FD_SET(s, &rd);
        if (g != INVALID_SOCKET) FD_SET(g, &rd);

        timeval tv{};
        tv.tv_sec = 0;
        tv.tv_usec = 200 * 1000;
        int ready = select(0, &rd, nullptr, nullptr, &tv);
        if (ready <= 0) continue;

        for (SOCKET sock : { s, g }) {
            if (sock == INVALID_SOCKET || !FD_ISSET(sock, &rd)) continue;
            sockaddr_in from{};
            int fromLen = sizeof(from);
            int n = recvfrom(sock, (char*)buf.data(), (int)buf.size(), 0, (sockaddr*)&from, &fromLen);
            if (n <= 0) continue;
            Endpoint ep;
            ep.Ipv4 = from.sin_addr.s_addr;
            ep.Port = ntohs(from.sin_port);
            if (ep.Valid() && ep.Ipv4 != m_local.Ipv4 && ep.Ipv4 != htonl(INADDR_LOOPBACK)) {
                auto localIps = refix_vpn::CollectLocalIpv4Set();
                if (localIps.count(ntohl(ep.Ipv4)) == 0) {
                    std::lock_guard<std::mutex> lk(m_discoveryMutex);
                    auto it = std::find(m_knownPeers.begin(), m_knownPeers.end(), ep);
                    if (it == m_knownPeers.end()) {
                        if (m_knownPeers.size() >= 64) m_knownPeers.erase(m_knownPeers.begin());
                        m_knownPeers.push_back(ep);
                    }
                }
            }
            if (m_handler) m_handler(ep, buf.data(), (size_t)n);
        }
    }
}

} // namespace refix
