// Photon ENet unsequenced fragmentation test (#45): payloads > 1100 bytes with !reliable use CT_FRAGMENT_UNSEQUENCED.
#include "photon/pn_enet.h"

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace {

constexpr uint8_t CT_CONNECT = 2;
constexpr uint8_t CT_SENDFRAGMENT = 8;
constexpr uint8_t CT_SENDUNSEQUENCED = 11;
constexpr uint8_t CT_FRAGMENT_UNSEQUENCED = 15;
constexpr uint8_t FV_RELIABLE = 1;
constexpr uint8_t FV_UNRELIABLE_UNSEQUENCED = 2;
constexpr size_t kDatagramHeaderSize = 12;

int32_t ReadBE32(const uint8_t* p) {
    return (int32_t)((uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]);
}

void PutBE32(std::string& out, int32_t v) {
    out += (char)((uint32_t)v >> 24);
    out += (char)((uint32_t)v >> 16);
    out += (char)((uint32_t)v >> 8);
    out += (char)v;
}

std::string MakeConnectDatagram(int16_t peerId, int32_t challenge) {
    std::string d;
    d += (char)((uint16_t)peerId >> 8);
    d += (char)peerId;
    d += (char)0; // flags
    d += (char)1; // command count
    PutBE32(d, 10);
    PutBE32(d, challenge);

    // CT_CONNECT (size 12, reliableSeq 1)
    d += (char)CT_CONNECT;
    d += (char)255;
    d += (char)FV_RELIABLE;
    d += (char)0;
    PutBE32(d, 12);
    PutBE32(d, 1);
    return d;
}

void InspectCommandTypes(const std::string& datagram, std::vector<uint8_t>& outTypes, std::vector<uint8_t>& outFlags) {
    assert(datagram.size() >= kDatagramHeaderSize);
    uint8_t count = (uint8_t)datagram[3];
    size_t offset = kDatagramHeaderSize;
    for (uint8_t i = 0; i < count && offset + kDatagramHeaderSize <= datagram.size(); ++i) {
        const uint8_t* c = (const uint8_t*)datagram.data() + offset;
        int32_t cmdSize = ReadBE32(c + 4);
        assert(cmdSize >= (int32_t)kDatagramHeaderSize && offset + (size_t)cmdSize <= datagram.size());
        outTypes.push_back(c[0]);
        outFlags.push_back(c[2]);
        offset += (size_t)cmdSize;
    }
}

void TestUnreliable1139ByteFragmentation() {
    std::vector<std::string> emitted;
    std::vector<std::pair<std::string, bool>> received;

    PnEnetConnection sender(1, [&](const std::string& dgram) { emitted.push_back(dgram); },
                            [](const std::string&, bool, uint8_t) {});
    PnEnetConnection receiver(2, [](const std::string&) {},
                              [&](const std::string& msg, bool reliable, uint8_t ch) {
                                  assert(ch == 3);
                                  received.emplace_back(msg, reliable);
                              });

    const std::string conn = MakeConnectDatagram(1, 0x12345678);
    sender.OnDatagram((const uint8_t*)conn.data(), conn.size(), 100);
    receiver.OnDatagram((const uint8_t*)conn.data(), conn.size(), 100);
    sender.Tick(100);
    emitted.clear();

    std::string payload(1150, '\0');
    for (size_t i = 0; i < payload.size(); ++i) payload[i] = (char)((i * 37 + 11) & 0xFF);

    sender.SendPayload(payload, false, 3);
    sender.Tick(120);

    assert(emitted.size() == 1);
    std::vector<uint8_t> cmdTypes, cmdFlags;
    for (const std::string& d : emitted) InspectCommandTypes(d, cmdTypes, cmdFlags);
    assert(cmdTypes.size() == 1);
    assert(cmdTypes[0] == CT_SENDUNSEQUENCED);
    assert(cmdFlags[0] == FV_UNRELIABLE_UNSEQUENCED);

    for (const std::string& d : emitted) {
        receiver.OnDatagram((const uint8_t*)d.data(), d.size(), 125);
    }

    assert(received.size() == 1);
    assert(received[0].second == false);
    assert(received[0].first == payload);

    emitted.clear();
    received.clear();
    std::string bigPayload(2400, '\0');
    for (size_t i = 0; i < bigPayload.size(); ++i) bigPayload[i] = (char)((i * 19 + 5) & 0xFF);

    sender.SendPayload(bigPayload, false, 3);
    sender.Tick(135);

    assert(emitted.size() == 3);
    cmdTypes.clear();
    cmdFlags.clear();
    for (const std::string& d : emitted) InspectCommandTypes(d, cmdTypes, cmdFlags);

    int unseqFrags = 0;
    for (size_t i = 0; i < cmdTypes.size(); ++i) {
        assert(cmdTypes[i] != CT_SENDFRAGMENT);
        if (cmdTypes[i] == CT_FRAGMENT_UNSEQUENCED) {
            assert(cmdFlags[i] == FV_UNRELIABLE_UNSEQUENCED);
            unseqFrags++;
        }
    }
    assert(unseqFrags == 3);

    // Reverse datagram arrival order to exercise out-of-order reassembly.
    std::reverse(emitted.begin(), emitted.end());
    for (const std::string& d : emitted) {
        receiver.OnDatagram((const uint8_t*)d.data(), d.size(), 145);
    }

    assert(received.size() == 1);
    assert(received[0].second == false);
    assert(received[0].first == bigPayload);
}

} // namespace

int main() {
    TestUnreliable1139ByteFragmentation();
    std::printf("[PASS] test_enet_frag (all assertions passed)\n");
    return 0;
}
