#include "refix_transport.h"
#include "../core/refix_config.h"
#include "../core/refix_log.h"
#include "../../lan_core/refix_lan_firewall.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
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
    uint32_t ipNetOrder = 0;
    uint8_t  prefixLen  = 24;
};

void DisableUdpConnReset(SOCKET s) {
    DWORD bytesReturned = 0;
    BOOL newBehavior = FALSE;
    WSAIoctl(s, SIO_UDP_CONNRESET, &newBehavior, sizeof(newBehavior),
             nullptr, 0, &bytesReturned, nullptr, nullptr);
}

std::string ResolveConfiguredLocalIp(const char*& outSource) {
    for (const char* envName : { "REFIX_LOCAL_IP", "REFIX_LAN_INTERFACE_IP", "REFIX_BIND_IP" }) {
        char buf[128] = {};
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

bool MatchesCustomBroadcastSubnet(uint32_t ip, uint8_t prefixLen, const std::vector<uint32_t>& targets) {
    if (targets.empty()) return false;
    uint32_t mask = (prefixLen >= 1 && prefixLen < 32) ? (~0u << (32 - prefixLen)) : 0xFFFFFFFFu;
    for (uint32_t target : targets) {
        if ((ip & mask) == (target & mask)) return true;
        // Gaming VPNs share a fixed overlay block even when Windows reports a tighter adapter mask.
        if ((ip & 0xFF000000u) == 0x1A000000u && (target & 0xFF000000u) == 0x1A000000u) return true;
        if ((ip & 0xFF000000u) == 0x19000000u && (target & 0xFF000000u) == 0x19000000u) return true;
        if ((ip & 0xFFC00000u) == 0x64400000u && (target & 0xFFC00000u) == 0x64400000u) return true;
    }
    return false;
}

// Best-effort local IPv4 with [Network] LocalIP override and adapter scoring.
LocalIpv4Info DiscoverLocalIpv4() {
    ULONG outBufLen = 15000;
    std::vector<uint8_t> buffer(outBufLen);
    PIP_ADAPTER_ADDRESSES pAddresses = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buffer.data());

#ifndef GAA_FLAG_INCLUDE_GATEWAYS
#define GAA_FLAG_INCLUDE_GATEWAYS 0x0080
#endif
    ULONG flags = GAA_FLAG_INCLUDE_PREFIX | GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER | GAA_FLAG_INCLUDE_GATEWAYS;
    DWORD ret = GetAdaptersAddresses(AF_INET, flags, nullptr, pAddresses, &outBufLen);
    if (ret == ERROR_BUFFER_OVERFLOW) {
        buffer.resize(outBufLen);
        pAddresses = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buffer.data());
        ret = GetAdaptersAddresses(AF_INET, flags, nullptr, pAddresses, &outBufLen);
    }

    const char* explicitSource = nullptr;
    std::string explicitStr = ResolveConfiguredLocalIp(explicitSource);
    uint32_t explicitNetIp = 0;
    if (!explicitStr.empty()) {
        in_addr parsed{};
        if (inet_pton(AF_INET, explicitStr.c_str(), &parsed) == 1 &&
            parsed.s_addr != 0 && parsed.s_addr != INADDR_NONE) {
            explicitNetIp = parsed.s_addr;
        } else {
            RFLOG(Net, "Transport: ignoring invalid %s '%s'", explicitSource, explicitStr.c_str());
        }
    }

    struct Candidate {
        uint32_t ip; // host byte order
        uint8_t  prefixLen;
        int      score;
    };
    std::vector<Candidate> candidates;
    const std::vector<uint32_t> customTargets = ParseCustomBroadcastIps();

    if (ret == NO_ERROR) {
        for (PIP_ADAPTER_ADDRESSES curr = pAddresses; curr != nullptr; curr = curr->Next) {
            if (curr->OperStatus != IfOperStatusUp) continue;
            if (curr->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;

            std::string nameLower;
            if (curr->FriendlyName) {
                int len = WideCharToMultiByte(CP_UTF8, 0, curr->FriendlyName, -1, nullptr, 0, nullptr, nullptr);
                if (len > 0) {
                    nameLower.resize(len - 1);
                    WideCharToMultiByte(CP_UTF8, 0, curr->FriendlyName, -1, &nameLower[0], len, nullptr, nullptr);
                    std::transform(nameLower.begin(), nameLower.end(), nameLower.begin(), [](unsigned char c){ return static_cast<char>(::tolower(c)); });
                }
            }
            std::string descLower;
            if (curr->Description) {
                int len = WideCharToMultiByte(CP_UTF8, 0, curr->Description, -1, nullptr, 0, nullptr, nullptr);
                if (len > 0) {
                    descLower.resize(len - 1);
                    WideCharToMultiByte(CP_UTF8, 0, curr->Description, -1, &descLower[0], len, nullptr, nullptr);
                    std::transform(descLower.begin(), descLower.end(), descLower.begin(), [](unsigned char c){ return static_cast<char>(::tolower(c)); });
                }
            }

            bool isGamingVpn = false;
            const char* vpnKeywords[] = { "zerotier", "tailscale", "radmin", "hamachi", "wireguard", "wintun" };
            for (const char* kw : vpnKeywords) {
                if (nameLower.find(kw) != std::string::npos || descLower.find(kw) != std::string::npos) {
                    isGamingVpn = true;
                    break;
                }
            }

            bool isVirtual = false;
            const char* vKeywords[] = {
                "virtual", "vbox", "vmware", "hyper-v", "hyperv", "wsl", "docker",
                "tap", "tun", "host-only", "vethernet", "veth", "switch", "conmutador",
                "npcap", "pcap", "bridge", "multiplexor", "pseudo", "loopback", "vmnet"
            };
            for (const char* kw : vKeywords) {
                if (nameLower.find(kw) != std::string::npos || descLower.find(kw) != std::string::npos) {
                    isVirtual = true;
                    break;
                }
            }

            bool hasGateway = (curr->FirstGatewayAddress != nullptr);

            for (PIP_ADAPTER_UNICAST_ADDRESS u = curr->FirstUnicastAddress; u != nullptr; u = u->Next) {
                if (!u->Address.lpSockaddr || u->Address.lpSockaddr->sa_family != AF_INET) continue;
                auto* sin = reinterpret_cast<sockaddr_in*>(u->Address.lpSockaddr);
                uint32_t netIp = sin->sin_addr.s_addr;
                uint32_t ip = ntohl(netIp);
                uint8_t prefixLen = (u->OnLinkPrefixLength >= 1 && u->OnLinkPrefixLength <= 32) ? u->OnLinkPrefixLength : 24;

                if (explicitNetIp != 0 && netIp == explicitNetIp) {
                    RFLOG(Net, "Transport: using configured %s %s/%u", explicitSource, explicitStr.c_str(), (unsigned)prefixLen);
                    return { explicitNetIp, prefixLen };
                }

                if ((ip & 0xFF000000) == 0x7F000000) continue; // Loopback

                bool isRfc1918_10 = ((ip & 0xFF000000) == 0x0A000000);   // 10.0.0.0/8
                bool isRfc1918_172 = ((ip & 0xFFF00000) == 0xAC100000);  // 172.16.0.0/12
                bool isRfc1918_192 = ((ip & 0xFFFF0000) == 0xC0A80000);  // 192.168.0.0/16
                bool isApipa = ((ip & 0xFFFF0000) == 0xA9FE0000);       // 169.254.0.0/16
                bool isVBoxDefault = ((ip & 0xFFFFFF00) == 0xC0A83800); // 192.168.56.0/24

                int score = 0;
                if (isGamingVpn && !isVirtual) {
                    score += hasGateway ? 90 : 45;
                } else if (curr->IfType == IF_TYPE_ETHERNET_CSMACD && !isVirtual) {
                    score += hasGateway ? 120 : 60;
                } else if (curr->IfType == IF_TYPE_IEEE80211 && !isVirtual) {
                    score += hasGateway ? 110 : 50;
                } else if (!isVirtual) {
                    score += hasGateway ? 70 : 30;
                } else {
                    score -= isGamingVpn ? 25 : 100;
                }

                if (hasGateway) {
                    score += 50;
                } else if (!isGamingVpn) {
                    score -= 40;
                }

                if (isRfc1918_192 || isRfc1918_10) {
                    score += 30;
                } else if (isRfc1918_172) {
                    if (hasGateway && !isVirtual) {
                        score += 20;
                    } else if (!isGamingVpn) {
                        score -= 80;
                    }
                }

                if (isApipa) score -= 100;
                if (isVBoxDefault) score -= 150;
                if (MatchesCustomBroadcastSubnet(ip, prefixLen, customTargets)) score += 250;

                candidates.push_back({ip, prefixLen, score});
            }
        }
    }

    if (explicitNetIp != 0) {
        RFLOG(Net, "Transport: using configured %s %s/24", explicitSource, explicitStr.c_str());
        return { explicitNetIp, 24 };
    }

    if (!candidates.empty()) {
        std::sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) {
            return a.score > b.score;
        });
        return { htonl(candidates.front().ip), candidates.front().prefixLen };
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
    if (localIp != 0 && localIp != htonl(INADDR_LOOPBACK)) {
        in_addr ifAddr{}; ifAddr.s_addr = localIp;
        setsockopt(s, IPPROTO_IP, IP_MULTICAST_IF, (const char*)&ifAddr, sizeof(ifAddr));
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
            mreq.imr_interface.s_addr = htonl(INADDR_ANY);
            if (setsockopt(g, IPPROTO_IP, IP_ADD_MEMBERSHIP, (const char*)&mreq, sizeof(mreq)) != 0)
                RFLOG(Net, "Transport: joining %s failed (%d) - LAN discovery may be limited",
                      group.c_str(), WSAGetLastError());
            // Also join on the advertised adapter; ANY may resolve to a different one.
            if (localIp != 0 && localIp != htonl(INADDR_LOOPBACK)) {
                mreq.imr_interface.s_addr = localIp;
                setsockopt(g, IPPROTO_IP, IP_ADD_MEMBERSHIP, (const char*)&mreq, sizeof(mreq));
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

bool Transport::SendTo(const Endpoint& to, const void* data, size_t len) {
    if (!m_running || !to.Valid()) return false;
    uint32_t ipHost = ntohl(to.Ipv4);
    if (!refix::lan::LanFirewall::Get().IsAllowedIpv4(ipHost)) {
        refix::lan::LanFirewall::Get().RecordBlockedEgress();
        return false;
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
    any = blast(htonl(INADDR_BROADCAST)) || any;
    any = blast(htonl(INADDR_LOOPBACK)) || any;
    if (m_local.Ipv4 != 0 && m_local.Ipv4 != htonl(INADDR_LOOPBACK)) {
        blast(m_local.Ipv4);
        uint32_t hostIp = ntohl(m_local.Ipv4);
        if (m_localPrefixLen >= 1 && m_localPrefixLen < 31) {
            uint32_t mask = (~0u) << (32 - m_localPrefixLen);
            blast(htonl(hostIp | ~mask));
        }
    }
    for (const Endpoint& extra : m_extraBroadcasts) {
        if (extra.Port != 0) any = blastPort(extra.Ipv4, extra.Port) || any;
        else any = blast(extra.Ipv4) || any;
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
            if (m_handler) m_handler(ep, buf.data(), (size_t)n);
        }
    }
}

} // namespace refix
