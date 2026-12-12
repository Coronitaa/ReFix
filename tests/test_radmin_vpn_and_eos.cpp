// Radmin VPN (26.0.0.0/8), CustomBroadcasts multi-port sweep, and EOSSDK Radmin transport/directory tests.
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include "lan_core/refix_lan_firewall.h"
#include "lan_core/refix_lan_transport.h"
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

} // namespace

int main() {
    WSADATA wsa{};
    assert(WSAStartup(MAKEWORD(2, 2), &wsa) == 0);
    TestLanFirewallRadminAndWanBlocks();
    TestLanTransportCustomBroadcastSweepAndExchange();
    TestEosTransportAndLobbyDirectoryRadmin();
    WSACleanup();
    std::printf("[PASS] test_radmin_vpn_and_eos (all assertions passed)\n");
    return 0;
}
