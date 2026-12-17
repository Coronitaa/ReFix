// Radmin VPN (26.0.0.0/8), CustomBroadcasts multi-port sweep, and EOSSDK Radmin transport/directory tests.
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include "lan_core/refix_lan_firewall.h"
#include "lan_core/refix_lan_transport.h"
#include "lan_core/refix_vpn_discovery.h"
#include "eossdk/core/lobby_model.h"
#include "eossdk/core/eos_online.h"
#include "eossdk/core/eos_platform.h"
#include "eossdk/net/lobby_directory.h"
#include "eossdk/net/refix_transport.h"

#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

namespace refix {
PlatformImpl* CurrentPlatform() { return nullptr; }
} // namespace refix

namespace {

uint32_t Ipv4Host(uint8_t a, uint8_t b, uint8_t c, uint8_t d) {
    return (uint32_t(a) << 24) | (uint32_t(b) << 16) | (uint32_t(c) << 8) | uint32_t(d);
}

uint32_t Ipv4Net(uint8_t a, uint8_t b, uint8_t c, uint8_t d) {
    return htonl(Ipv4Host(a, b, c, d));
}

SOCKET BindUdp(uint32_t ipHost, uint16_t port, bool exclusive = false) {
    SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    assert(s != INVALID_SOCKET);
    if (exclusive) {
        BOOL ex = TRUE;
        assert(setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&ex), sizeof(ex)) == 0);
    }
    sockaddr_in sin{};
    sin.sin_family = AF_INET;
    sin.sin_addr.s_addr = htonl(ipHost);
    sin.sin_port = htons(port);
    int rc = bind(s, reinterpret_cast<const sockaddr*>(&sin), sizeof(sin));
    assert(rc == 0);
    return s;
}

bool RecvWithinMs(SOCKET s, std::vector<uint8_t>& out, int timeoutMs) {
    fd_set rd;
    FD_ZERO(&rd);
    FD_SET(s, &rd);
    timeval tv{};
    tv.tv_sec = timeoutMs / 1000;
    tv.tv_usec = (timeoutMs % 1000) * 1000;
    int r = select(0, &rd, nullptr, nullptr, &tv);
    if (r <= 0 || !FD_ISSET(s, &rd)) return false;
    out.resize(4096);
    sockaddr_in from{};
    int fromLen = sizeof(from);
    int n = recvfrom(s, reinterpret_cast<char*>(out.data()), (int)out.size(), 0,
                     reinterpret_cast<sockaddr*>(&from), &fromLen);
    if (n <= 0) return false;
    out.resize((size_t)n);
    return true;
}

void TestLanFirewallRadminAndWanBlocks() {
    auto& fw = refix::lan::LanFirewall::Get();
    fw.ClearCustomSubnets();

    // Radmin VPN 26.0.0.0/8 must be allowed natively without CustomBroadcasts.
    assert(fw.IsAllowedIpv4(Ipv4Host(26, 18, 56, 64)));
    assert(fw.IsAllowedIpv4(Ipv4Host(26, 63, 76, 41)));
    assert(fw.IsAllowedIpv4(Ipv4Host(26, 255, 255, 255)));

    // Existing LAN/VPN blocks remain allowed.
    assert(fw.IsAllowedIpv4(Ipv4Host(25, 1, 2, 3)));
    assert(fw.IsAllowedIpv4(Ipv4Host(100, 64, 1, 2)));
    assert(fw.IsAllowedIpv4(Ipv4Host(192, 168, 1, 10)));
    assert(fw.IsAllowedIpv4(Ipv4Host(10, 0, 0, 5)));
    assert(fw.IsAllowedIpv4(Ipv4Host(172, 16, 0, 5)));
    assert(fw.IsAllowedIpv4(Ipv4Host(127, 0, 0, 1)));

    // WAN addresses must remain blocked.
    assert(!fw.IsAllowedIpv4(Ipv4Host(8, 8, 8, 8)));
    assert(!fw.IsAllowedIpv4(Ipv4Host(1, 1, 1, 1)));
    assert(!fw.IsAllowedIpv4(Ipv4Host(162, 254, 0, 1)));
    assert(!fw.IsAllowedIpv4(Ipv4Host(27, 0, 0, 1)));
}

void TestLanTransportCustomBroadcastSweepAndExchange() {
    using namespace refix::lan;

    // Hold INADDR_ANY:47584 exclusively so txB falls back to 47585, and bind 127.0.0.2:47586
    // to verify port-less CustomBroadcasts sweeps fallback ports.
    SOCKET blocker47584 = BindUdp(INADDR_ANY, 47584, true);
    SOCKET rxCustom47586 = BindUdp(Ipv4Host(127, 0, 0, 2), 47586);

    struct Listener : public ILanTransportListener {
        std::atomic<int> lobbyCount{ 0 };
        std::atomic<int> dataCount{ 0 };
        std::string lastLobbyPayload;
        std::string lastDataPayload;
        void OnDiscoveryPacket(const LanEndpoint&, MsgType type, const uint8_t* data, size_t len) override {
            if (type == MsgType::LobbyAnnouncement && data && len > 0) {
                lastLobbyPayload.assign(reinterpret_cast<const char*>(data), len);
                lobbyCount.fetch_add(1);
            }
        }
        void OnInboundData(const InboundPacket& pkt) override {
            if (pkt.channel == 7 && !pkt.payload.empty()) {
                lastDataPayload.assign(reinterpret_cast<const char*>(pkt.payload.data()), pkt.payload.size());
                dataCount.fetch_add(1);
            }
        }
        void OnPeerTimeout(const PeerId&, const LanEndpoint&) override {}
    };

    Listener listenA, listenB;
    LanTransport txA, txB;

    PeerId idA{ 0x1111111111111111ULL, 0xAAAAAAAAAAAAAAAAULL };
    PeerId idB{ 0x2222222222222222ULL, 0xBBBBBBBBBBBBBBBBULL };
    txA.SetLocalPeerId(idA);
    txB.SetLocalPeerId(idB);
    txA.SetPeerAdmissionFilter([&](const PeerId& p) { return p == idB; });
    txB.SetPeerAdmissionFilter([&](const PeerId& p) { return p == idA; });

    assert(txB.Start(47584, &listenB));
    assert(txB.GetDiscoveryPort() == 47585);
    assert(txA.Start(47590, &listenA));

    txA.SetCustomBroadcasts({ LanEndpoint{ Ipv4Host(127, 0, 0, 2), 0 }, LanEndpoint{ Ipv4Host(127, 0, 0, 1), 0 } });
    const std::string lobbyMsg = "lobby_radmin_ok";
    assert(txA.BroadcastLobbyAnnouncement(lobbyMsg.data(), lobbyMsg.size()));

    std::vector<uint8_t> customPkt;
    assert(RecvWithinMs(rxCustom47586, customPkt, 1000));
    assert(customPkt.size() >= sizeof(WireHeader) + lobbyMsg.size());

    for (int i = 0; i < 40 && listenB.lobbyCount.load() == 0; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
    }
    assert(listenB.lobbyCount.load() >= 1);
    assert(listenB.lastLobbyPayload == lobbyMsg);

    LanEndpoint epB = txB.GetLocalDataEndpoint();
    epB.ipv4 = Ipv4Host(127, 0, 0, 1);
    const std::string dataMsg = "hello_radmin_data";
    assert(txA.SendReliableDetailed(idB, epB, 7, dataMsg.data(), dataMsg.size()) == LanSendResult::Success);
    for (int i = 0; i < 40 && listenB.dataCount.load() == 0; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
    }
    assert(listenB.dataCount.load() >= 1);
    assert(listenB.lastDataPayload == dataMsg);

    txA.Stop();
    txB.Stop();
    closesocket(rxCustom47586);
    closesocket(blocker47584);
}

void TestEosTransportAndLobbyDirectoryRadmin() {
    SetEnvironmentVariableA("REFIX_DEBUG_ENABLELOG", "0");
    SetEnvironmentVariableA("REFIX_NETWORK_CUSTOMBROADCASTS", "26.63.76.41,127.0.0.2");
    refix::lan::LanFirewall::Get().ClearCustomSubnets();

    // Bind 127.0.0.2:47611 to verify port-less CustomBroadcasts sweeps EOS fallback ports 47610..47615.
    SOCKET rxEos47611 = BindUdp(Ipv4Host(127, 0, 0, 2), 47611);

    auto& transport = refix::Transport::Get();
    assert(transport.Start());
    assert(refix::lan::LanFirewall::Get().IsAllowedIpv4(Ipv4Host(26, 63, 76, 41)));

    const std::string probe = "RFX3probe";
    assert(transport.SendToGroup(probe.data(), probe.size()));
    std::vector<uint8_t> eosPkt;
    assert(RecvWithinMs(rxEos47611, eosPkt, 1000));
    assert(eosPkt.size() == probe.size());

    // Direct SendTo to Radmin 26.63.76.41 must pass LanFirewall without recording blocked egress.
    const uint64_t blockedBefore = refix::lan::LanFirewall::Get().GetBlockedEgressCount();
    refix::Endpoint radminTarget{ Ipv4Net(26, 63, 76, 41), 47610 };
    assert(transport.SendTo(radminTarget, "ping", 4));
    assert(refix::lan::LanFirewall::Get().GetBlockedEgressCount() == blockedBefore);

    // LobbyDirectory::OnDatagram must replace stale 192.168.x.x HostAddress with reachable Radmin from.Udp.
    auto buildAnnounce = [](const std::string& scope, const refix::LobbyRecord& rec) {
        refix::Writer w;
        w.U32(0x33584652u); // 'RFX3'
        w.U8(1);            // MSG_ANNOUNCE
        w.Str(scope);
        rec.Write(w);
        return w.Data();
    };

    const std::string scope = "test-eos-radmin";
    refix::LobbyRecord radminLobby;
    radminLobby.LobbyId = "rfx_radmin_1";
    radminLobby.OwnerPuid = "hostpuid0001";
    radminLobby.MaxMembers = 4;
    radminLobby.HostAddress = refix::Endpoint{ Ipv4Net(192, 168, 1, 50), 51234 };

    refix::PeerRef radminFrom;
    radminFrom.Udp = refix::Endpoint{ Ipv4Net(26, 63, 76, 41), 47610 };
    radminFrom.UdpVerified = true;

    std::vector<uint8_t> ann1 = buildAnnounce(scope, radminLobby);
    auto& dir = refix::LobbyDirectory::Get();
    dir.InjectDatagramForTest(scope, radminFrom, ann1.data(), ann1.size());

    refix::LobbyRecord got1;
    assert(dir.Get("rfx_radmin_1", got1));
    assert(got1.HostAddress == radminFrom.Udp);
    refix::PeerRef peerAddr = dir.AddressOf("hostpuid0001");
    assert(peerAddr.Udp == radminFrom.Udp);
    assert(peerAddr.UdpVerified);

    // Loopback sender must preserve the advertised HostAddress.
    refix::LobbyRecord loopLobby;
    loopLobby.LobbyId = "rfx_loopback_1";
    loopLobby.OwnerPuid = "hostpuid0002";
    loopLobby.MaxMembers = 4;
    loopLobby.HostAddress = refix::Endpoint{ Ipv4Net(192, 168, 1, 60), 51234 };

    refix::PeerRef loopFrom;
    loopFrom.Udp = refix::Endpoint{ Ipv4Net(127, 0, 0, 1), 51235 };
    loopFrom.UdpVerified = true;

    std::vector<uint8_t> ann2 = buildAnnounce(scope, loopLobby);
    dir.InjectDatagramForTest(scope, loopFrom, ann2.data(), ann2.size());

    refix::LobbyRecord got2;
    assert(dir.Get("rfx_loopback_1", got2));
    assert(got2.HostAddress == loopLobby.HostAddress);

    transport.Stop();
    closesocket(rxEos47611);
    SetEnvironmentVariableA("REFIX_NETWORK_CUSTOMBROADCASTS", nullptr);
}

void TestIssue50EasyTierVpnClassificationAndProbing() {
    using namespace refix_vpn;

    // EasyTier / Wintun MUST be recognized as gaming Layer-3 TUN VPN (NOT penalized by "tun" keyword!)
    auto easy = ClassifyAdapter("easytier wintun userspace tunnel", IF_TYPE_PROP_VIRTUAL);
    assert(easy.isGamingVpn);
    assert(easy.isLayer3TunVpn);
    assert(!easy.isVirtual);
    assert(easy.score > 0);

    // Other supported gaming VPNs
    auto radmin = ClassifyAdapter("radmin vpn family", IF_TYPE_ETHERNET_CSMACD);
    assert(radmin.isGamingVpn && !radmin.isVirtual);

    auto tail = ClassifyAdapter("tailscale tunnel wintun", IF_TYPE_PROP_VIRTUAL);
    assert(tail.isGamingVpn && tail.isLayer3TunVpn && !tail.isVirtual);

    auto zero = ClassifyAdapter("zerotier one [deadbeef]", IF_TYPE_ETHERNET_CSMACD);
    assert(zero.isGamingVpn && !zero.isLayer3TunVpn && !zero.isVirtual);

    // Physical LAN / Wi-Fi
    auto eth = ClassifyAdapter("intel(r) ethernet controller i225-v", IF_TYPE_ETHERNET_CSMACD);
    assert(!eth.isGamingVpn && !eth.isVirtual && eth.score > 0);

    // Hyper-V / WSL / VMware / VirtualBox / Docker MUST remain excluded
    for (const char* vm : {
        "vethernet (wsl (hyper-v firewall))",
        "vethernet (default switch)",
        "vmware virtual ethernet adapter for vmnet8",
        "virtualbox host-only ethernet adapter",
        "dockernat"
    }) {
        auto v = ClassifyAdapter(vm, IF_TYPE_ETHERNET_CSMACD);
        assert(v.isVirtual && !v.isGamingVpn);
    }

    // Paced subnet probing strictly bounded to /24../30 (never sweeps /16, /10, /8)
    assert(GeneratePacedSubnetProbeSlice(0x0A000000u, 8,  0x0A000005u, 0, 64, nullptr).empty());
    assert(GeneratePacedSubnetProbeSlice(0xAC100000u, 16, 0xAC100005u, 0, 64, nullptr).empty());
    assert(GeneratePacedSubnetProbeSlice(0x64400000u, 10, 0x64400005u, 0, 64, nullptr).empty());

    // /24 with cursor progression skipping local IP
    uint32_t nextCur = 0;
    const uint32_t net24 = 0x0A909000u; // 10.144.144.0/24
    const uint32_t self24 = 0x0A909005u;
    auto slice1 = GeneratePacedSubnetProbeSlice(net24, 24, self24, 0, 64, &nextCur);
    assert(slice1.size() == 63); // 1..64 minus local .5
    assert(nextCur == 64);
    assert(std::find(slice1.begin(), slice1.end(), self24) == slice1.end());
    assert(std::find(slice1.begin(), slice1.end(), net24) == slice1.end());
    assert(std::find(slice1.begin(), slice1.end(), net24 | 255u) == slice1.end());

    // /29 wraps cleanly across 6 usable hosts (.1 .. .6)
    auto slice29 = GeneratePacedSubnetProbeSlice(0xC0A80100u, 29, 0xC0A80102u, 0, 64, &nextCur);
    assert(slice29.size() == 5); // .1,.3,.4,.5,.6
    assert(nextCur == 0);

    // IsLocalHostIp must normalize any local host IP (including loopback / VM switch IPs) cleanly
    refix::lan::LanTransport tx;
    assert(tx.IsLocalHostIp(0x7F000001u));
}

void TestIssue61PreferredEthernetAdapterSelection() {
    using namespace refix_vpn;

    auto makeEth = [](uint32_t ip, uint32_t metric, uint32_t defMetric, uint64_t speedBps,
                      bool isBestRoute, const char* name, const char* desc, const char* guid) {
        AdapterSelectCandidate c;
        c.ipHostOrder = ip;
        c.prefixLen = 24;
        c.ifType = IF_TYPE_ETHERNET_CSMACD;
        c.hasGateway = (defMetric != 0xFFFFFFFFu);
        c.isWindowsBestRoute = isBestRoute;
        c.ipv4Metric = metric;
        c.defaultRouteMetric = defMetric;
        c.linkSpeedBps = speedBps;
        c.friendlyName = name;
        c.description = desc;
        c.adapterGuid = guid;
        return c;
    };

    // 1. Dual Ethernet (Issue #61): 10GbE has higher IPv4 (192.168.1.50) than 1GbE (192.168.1.5),
    //    but Windows routes default traffic via 10GbE with lower metric. Old (ip < ip) picked 1GbE wrongly;
    //    new selector must pick 10GbE.
    {
        std::vector<AdapterSelectCandidate> list = {
            makeEth(Ipv4Host(192, 168, 1, 5),  25, 25, 1000000000ULL,  false, "Ethernet",   "Intel(R) I225-V 1GbE",   "{1111}"),
            makeEth(Ipv4Host(192, 168, 1, 50), 15, 15, 10000000000ULL, true,  "Ethernet 2", "Marvell AQtion 10Gbase-T", "{2222}")
        };
        std::string reason;
        int idx = SelectBestAdapterIndex(list, "", &reason);
        assert(idx == 1);
        assert(list[idx].ipHostOrder == Ipv4Host(192, 168, 1, 50));
    }

    // 2. User sets lower Windows interface/route metric on 1GbE -> Windows preferred adapter is 1GbE.
    {
        std::vector<AdapterSelectCandidate> list = {
            makeEth(Ipv4Host(192, 168, 1, 5),  5,  5,  1000000000ULL,  true,  "Ethernet",   "Intel(R) I225-V 1GbE",   "{1111}"),
            makeEth(Ipv4Host(192, 168, 1, 50), 20, 20, 10000000000ULL, false, "Ethernet 2", "Marvell AQtion 10Gbase-T", "{2222}")
        };
        int idx = SelectBestAdapterIndex(list);
        assert(idx == 0);
        assert(list[idx].ipHostOrder == Ipv4Host(192, 168, 1, 5));
    }

    // 3. Gateway-less dual Ethernet with identical metric -> faster 10GbE link speed must break the tie.
    {
        std::vector<AdapterSelectCandidate> list = {
            makeEth(Ipv4Host(192, 168, 50, 2),  25, 0xFFFFFFFFu, 1000000000ULL,  false, "Ethernet",   "1GbE Port",  "{1111}"),
            makeEth(Ipv4Host(192, 168, 50, 99), 25, 0xFFFFFFFFu, 10000000000ULL, false, "Ethernet 2", "10GbE Port", "{2222}")
        };
        int idx = SelectBestAdapterIndex(list);
        assert(idx == 1);
        assert(list[idx].ipHostOrder == Ipv4Host(192, 168, 50, 99));
    }

    // 4. Explicit adapter name / partial description / GUID / IPv4 override works regardless of Windows route.
    {
        std::vector<AdapterSelectCandidate> list = {
            makeEth(Ipv4Host(192, 168, 1, 5),  25, 25, 1000000000ULL,  false, "Ethernet",   "Realtek PCIe GbE",       "{AAAA}"),
            makeEth(Ipv4Host(192, 168, 1, 50), 15, 15, 10000000000ULL, true,  "Ethernet 2", "Marvell AQtion 10Gbase-T", "{BBBB}")
        };
        assert(SelectBestAdapterIndex(list, "Ethernet") == 0);
        assert(SelectBestAdapterIndex(list, "Realtek") == 0);
        assert(SelectBestAdapterIndex(list, "{AAAA}") == 0);
        assert(SelectBestAdapterIndex(list, "192.168.1.5") == 0);
        assert(SelectBestAdapterIndex(list, "Ethernet 2") == 1);
    }

    // 5. CustomBroadcasts match on gaming VPN still overrides physical Ethernet.
    {
        std::vector<AdapterSelectCandidate> list = {
            makeEth(Ipv4Host(192, 168, 1, 50), 15, 15, 10000000000ULL, true, "Ethernet 2", "10GbE Port", "{2222}")
        };
        AdapterSelectCandidate radmin = makeEth(Ipv4Host(26, 63, 76, 10), 25, 0xFFFFFFFFu, 100000000ULL, false,
                                                "Radmin VPN", "Famatech Radmin VPN Ethernet Adapter", "{RRRR}");
        radmin.isGamingVpn = true;
        radmin.matchesCustomBroadcast = true;
        list.push_back(radmin);
        assert(SelectBestAdapterIndex(list) == 1);
    }

    // 6. Reporter scenario (Issue #61): 10GbE secondary NIC (10.10.10.2/28, No Gateway) vs Hyper-V / bridged
    //    External 1GbE adapter carrying Windows' Default Route & Gateway -> bridged/default-route 1GbE MUST win!
    {
        AdapterSelectCandidate nic10g = makeEth(Ipv4Host(10, 10, 10, 2), 15, 0xFFFFFFFFu, 10000000000ULL, false,
                                                "Ethernet 2", "Marvell AQtion 10Gbit Network Adapter", "{10G}");
        nic10g.prefixLen = 28;

        auto brCls = ClassifyAdapter("hyper-v virtual ethernet adapter vethernet (external 1gbe)", IF_TYPE_ETHERNET_CSMACD);
        assert(brCls.isVirtual && !brCls.isHostOnlyVirtual);
        AdapterSelectCandidate extBridge = makeEth(Ipv4Host(192, 168, 1, 50), 25, 25, 1000000000ULL, true,
                                                   "vEthernet (External 1GbE)", "Hyper-V Virtual Ethernet Adapter", "{1GBE}");
        extBridge.isVirtual = brCls.isVirtual;
        extBridge.isHostOnlyVirtual = brCls.isHostOnlyVirtual;

        std::vector<AdapterSelectCandidate> list = { nic10g, extBridge };
        bool matched = false;
        int idx = SelectBestAdapterIndex(list, "", nullptr, &matched);
        assert(!matched && idx == 1);
        assert(list[idx].ipHostOrder == Ipv4Host(192, 168, 1, 50));

        // Discovery in automatic mode keeps both physical Ethernet and External Bridged adapter
        std::vector<SubnetProbeTarget> probes;
        auto disc = BuildDiscoveryInterfacesForSelection(list, -1, &probes);
        assert(disc.size() == 2);
    }

    // 7. WSL and VirtualBox Host-Only virtual adapters MUST still lose to physical Ethernet (even vs gateway-less physical NIC).
    {
        AdapterSelectCandidate nic10g = makeEth(Ipv4Host(10, 10, 10, 2), 15, 0xFFFFFFFFu, 10000000000ULL, false,
                                                "Ethernet 2", "Marvell AQtion 10Gbit Network Adapter", "{10G}");

        auto wslCls = ClassifyAdapter("hyper-v virtual ethernet adapter vethernet (wsl)", IF_TYPE_ETHERNET_CSMACD);
        assert(wslCls.isVirtual && wslCls.isHostOnlyVirtual);
        AdapterSelectCandidate wsl = makeEth(Ipv4Host(172, 25, 0, 1), 15, 0xFFFFFFFFu, 10000000000ULL, false,
                                             "vEthernet (WSL)", "Hyper-V Virtual Ethernet Adapter", "{WSL}");
        wsl.prefixLen = 20;
        wsl.isVirtual = wslCls.isVirtual;
        wsl.isHostOnlyVirtual = wslCls.isHostOnlyVirtual;

        auto vboxCls = ClassifyAdapter("virtualbox host-only ethernet adapter", IF_TYPE_ETHERNET_CSMACD);
        assert(vboxCls.isVirtual && vboxCls.isHostOnlyVirtual);
        AdapterSelectCandidate vbox = makeEth(Ipv4Host(192, 168, 56, 1), 25, 0xFFFFFFFFu, 1000000000ULL, false,
                                              "VirtualBox Host-Only Network", "VirtualBox Host-Only Ethernet Adapter", "{VBOX}");
        vbox.isVirtual = vboxCls.isVirtual;
        vbox.isHostOnlyVirtual = vboxCls.isHostOnlyVirtual;

        std::vector<AdapterSelectCandidate> list = { wsl, vbox, nic10g };
        int idx = SelectBestAdapterIndex(list);
        assert(idx == 2);
        auto disc = BuildDiscoveryInterfacesForSelection(list, -1, nullptr);
        assert(disc.size() == 1 && disc[0].ipHostOrder == Ipv4Host(10, 10, 10, 2));
    }

    // 8. Pinning WireGuard (/32 L3 TUN) selects ONLY wg0 and excludes the unwanted 10GbE port.
    {
        AdapterSelectCandidate nic10g = makeEth(Ipv4Host(10, 10, 10, 2), 15, 0xFFFFFFFFu, 10000000000ULL, false,
                                                "Ethernet 2", "Marvell AQtion 10Gbit Network Adapter", "{10G}");
        nic10g.prefixLen = 28;

        auto wgCls = ClassifyAdapter("wireguard tunnel wg0", IF_TYPE_PROP_VIRTUAL);
        assert(wgCls.isGamingVpn && wgCls.isLayer3TunVpn && !wgCls.isVirtual);
        AdapterSelectCandidate wg = makeEth(Ipv4Host(10, 66, 66, 2), 5, 0xFFFFFFFFu, 10000000000ULL, false,
                                            "wg0", "WireGuard Tunnel", "{WG0}");
        wg.ifIndex = 0; // avoid live route table lookup in unit test
        wg.ifType = IF_TYPE_PROP_VIRTUAL;
        wg.prefixLen = 32;
        wg.isGamingVpn = wgCls.isGamingVpn;
        wg.isLayer3TunVpn = wgCls.isLayer3TunVpn;

        std::vector<AdapterSelectCandidate> list = { nic10g, wg };
        bool matched = false;
        int idx = SelectBestAdapterIndex(list, "wg0", nullptr, &matched);
        assert(matched && idx == 1);
        assert(list[idx].ipHostOrder == Ipv4Host(10, 66, 66, 2));

        std::vector<SubnetProbeTarget> probes;
        auto disc = BuildDiscoveryInterfacesForSelection(list, idx, &probes);
        assert(disc.size() == 1 && disc[0].ipHostOrder == Ipv4Host(10, 66, 66, 2));
    }

    // 9. Pinning a bridged/virtual adapter scopes discovery strictly to that single adapter.
    {
        AdapterSelectCandidate nic10g = makeEth(Ipv4Host(10, 10, 10, 2), 15, 0xFFFFFFFFu, 10000000000ULL, false,
                                                "Ethernet 2", "Marvell AQtion 10Gbit Network Adapter", "{10G}");
        AdapterSelectCandidate extBridge = makeEth(Ipv4Host(192, 168, 1, 50), 25, 25, 1000000000ULL, true,
                                                   "vEthernet (External 1GbE)", "Hyper-V Virtual Ethernet Adapter", "{1GBE}");
        extBridge.isVirtual = true;

        std::vector<AdapterSelectCandidate> list = { nic10g, extBridge };
        bool matched = false;
        int idx = SelectBestAdapterIndex(list, "vEthernet (External 1GbE)", nullptr, &matched);
        assert(matched && idx == 1);
        auto disc = BuildDiscoveryInterfacesForSelection(list, idx, nullptr);
        assert(disc.size() == 1 && disc[0].ipHostOrder == Ipv4Host(192, 168, 1, 50));
    }

    // 10. Live ResolveLocalIpv4 integrates [Overlay] PreferredAdapter via REFIX_APPDATA_OVERRIDE + REFIX_NETWORK_ADAPTER.
    auto ifaces = EnumerateEligibleIpv4Interfaces();
    if (!ifaces.empty()) {
        const auto& chosen = ifaces.front();
        if (!chosen.friendlyName.empty()) {
            char tmpPath[MAX_PATH] = {};
            GetTempPathA(MAX_PATH, tmpPath);
            std::string appDataDir = std::string(tmpPath) + "refix_issue61_test_" + std::to_string(GetCurrentProcessId());
            std::string refixDir = appDataDir + "\\ReFix";
            CreateDirectoryA(appDataDir.c_str(), nullptr);
            CreateDirectoryA(refixDir.c_str(), nullptr);
            std::string iniPath = refixDir + "\\profiles.ini";
            WritePrivateProfileStringA("Network", "PreferredAdapter", chosen.friendlyName.c_str(), iniPath.c_str());

            SetEnvironmentVariableA("REFIX_APPDATA_OVERRIDE", appDataDir.c_str());
            assert(ReadGlobalPreferredAdapter() == chosen.friendlyName);
            assert(refix::lan::ResolveLocalIpv4() == chosen.ipHostOrder);

            SetEnvironmentVariableA("REFIX_NETWORK_ADAPTER", chosen.friendlyName.c_str());
            assert(refix::lan::ResolveLocalIpv4() == chosen.ipHostOrder);
            SetEnvironmentVariableA("REFIX_NETWORK_ADAPTER", nullptr);
            SetEnvironmentVariableA("REFIX_APPDATA_OVERRIDE", nullptr);

            DeleteFileA(iniPath.c_str());
            RemoveDirectoryA(refixDir.c_str());
            RemoveDirectoryA(appDataDir.c_str());
        }
    }
}

void TestLiveAdapterSwitchingOnHost() {
    using namespace refix_vpn;
    auto selectable = EnumerateSelectableIpv4Adapters();
    auto candidates = CollectAdapterSelectCandidates({});
    std::vector<EligibleInterface> distinct;
    for (const auto& c : selectable) {
        if (c.ipHostOrder == 0 || c.friendlyName.empty()) continue;
        bool seenIp = false;
        for (const auto& d : distinct) {
            if (d.ipHostOrder == c.ipHostOrder) {
                seenIp = true;
                break;
            }
        }
        if (!seenIp) distinct.push_back(c);
    }

    auto formatIp = [](uint32_t ip) {
        char buf[32] = {};
        snprintf(buf, sizeof(buf), "%u.%u.%u.%u",
                 (ip >> 24) & 0xFF, (ip >> 16) & 0xFF, (ip >> 8) & 0xFF, ip & 0xFF);
        return std::string(buf);
    };

    std::printf("[Info] Selectable live adapters on host (%zu distinct IPs):\n", distinct.size());
    for (const auto& d : distinct) {
        std::printf("       - %s | %s/%u | virtual=%d | gateway=%d\n",
                    d.friendlyName.c_str(), formatIp(d.ipHostOrder).c_str(),
                    d.prefixLen, d.isVirtual ? 1 : 0, d.hasGateway ? 1 : 0);
    }

    if (distinct.size() < 2) {
        std::printf("[Skip] Host has fewer than 2 active IPv4 adapters; skipping 2-adapter live bind switch.\n");
        return;
    }

    const auto nicA = distinct[0];
    const auto nicB = distinct[1];
    assert(nicA.ipHostOrder != nicB.ipHostOrder);

    // Clear any leftover env override first and capture automatic best-route IP.
    SetEnvironmentVariableA("REFIX_NETWORK_ADAPTER", nullptr);
    SetEnvironmentVariableA("REFIX_LOCAL_IP", nullptr);
    const uint32_t autoIp = refix::lan::ResolveLocalIpv4();
    assert(autoIp != 0);

    // Pin Adapter A and start real LanTransport sockets
    {
        SetEnvironmentVariableA("REFIX_NETWORK_ADAPTER", nicA.friendlyName.c_str());
        assert(refix::lan::ResolveLocalIpv4() == nicA.ipHostOrder);

        refix::lan::LanTransport tr;
        assert(tr.Start(19601));
        const uint32_t boundA = tr.GetLocalDataEndpoint().ipv4;
        assert(boundA == nicA.ipHostOrder);

        int idxA = SelectBestAdapterIndex(candidates, nicA.friendlyName);
        assert(idxA >= 0);
        auto discA = BuildDiscoveryInterfacesForSelection(candidates, idxA);
        assert(discA.size() == 1 && discA[0].ipHostOrder == nicA.ipHostOrder);
        tr.Stop();
        std::printf("[LiveSwitch] Pinned '%s' -> bound IPv4 %s (discovery ifaces=%zu)\n",
                    nicA.friendlyName.c_str(), formatIp(boundA).c_str(), discA.size());
    }

    // Switch live to Adapter B and verify LanTransport binds the new adapter's IP
    {
        SetEnvironmentVariableA("REFIX_NETWORK_ADAPTER", nicB.friendlyName.c_str());
        assert(refix::lan::ResolveLocalIpv4() == nicB.ipHostOrder);

        refix::lan::LanTransport tr;
        assert(tr.Start(19602));
        const uint32_t boundB = tr.GetLocalDataEndpoint().ipv4;
        assert(boundB == nicB.ipHostOrder);
        assert(boundB != nicA.ipHostOrder);

        int idxB = SelectBestAdapterIndex(candidates, nicB.friendlyName);
        assert(idxB >= 0);
        auto discB = BuildDiscoveryInterfacesForSelection(candidates, idxB);
        assert(discB.size() == 1 && discB[0].ipHostOrder == nicB.ipHostOrder);
        tr.Stop();
        std::printf("[LiveSwitch] Switched '%s' -> bound IPv4 %s (discovery ifaces=%zu)\n",
                    nicB.friendlyName.c_str(), formatIp(boundB).c_str(), discB.size());
    }

    // Restore Automatic and verify it reverts to Windows default best-route IP
    {
        SetEnvironmentVariableA("REFIX_NETWORK_ADAPTER", nullptr);
        assert(refix::lan::ResolveLocalIpv4() == autoIp);
        refix::lan::LanTransport tr;
        assert(tr.Start(19603));
        assert(tr.GetLocalDataEndpoint().ipv4 == autoIp);
        tr.Stop();
        std::printf("[LiveSwitch] Restored Automatic -> bound IPv4 %s\n", formatIp(autoIp).c_str());
    }
}

} // namespace

int main() {
    WSADATA wsa{};
    assert(WSAStartup(MAKEWORD(2, 2), &wsa) == 0);
    TestLanFirewallRadminAndWanBlocks();
    TestLanTransportCustomBroadcastSweepAndExchange();
    TestEosTransportAndLobbyDirectoryRadmin();
    TestIssue50EasyTierVpnClassificationAndProbing();
    TestIssue61PreferredEthernetAdapterSelection();
    TestLiveAdapterSwitchingOnHost();
    WSACleanup();
    std::printf("[PASS] test_radmin_vpn_and_eos (all assertions passed)\n");
    return 0;
}
