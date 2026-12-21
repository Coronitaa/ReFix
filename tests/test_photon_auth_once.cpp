// Photon AuthOnce (HTTP POST /?init and binary InitV3 0xF5) handshake tests.
#include "photon/pn_server.h"

#include <cassert>
#include <cstdio>
#include <string>
#include <vector>

using namespace PnProto18;

namespace {

constexpr uint8_t kMagic = 0xF3;
constexpr uint8_t kInitV3Magic = 0xF5;
constexpr uint8_t MT_INIT = 0, MT_INIT_RESPONSE = 1, MT_OPERATION = 2, MT_RESPONSE = 3;
constexpr uint8_t OP_AUTHENTICATE_ONCE = 231, OP_GET_REGIONS = 220, OP_CREATE_GAME = 227, OP_JOIN_GAME = 226;
constexpr uint8_t P_ROOM_NAME = 255, P_ADDRESS = 230, P_USER_ID = 225, P_TOKEN = 221, P_REGION = 210;

void NoopLog(const char*, ...) {}

PnServer::Environment MakeEnv() {
    PnServer::Environment env;
    env.localUserId = "host_user";
    env.masterAddress = "127.0.0.1:27001";
    env.localGameAddress = "127.0.0.1:27002";
    env.gameAddress = [](const std::string&) { return std::string("127.0.0.1:27002"); };
    env.newRoomName = []() { return std::string("room_auto"); };
    env.joinableRooms = []() { return std::vector<std::string>{}; };
    env.roomHosted = [](const std::string&, bool) {};
    env.log = NoopLog;
    return env;
}

std::string MakeClassicInit(const std::string& appId) {
    std::string msg(41, '\0');
    msg[0] = (char)kMagic;
    msg[1] = (char)MT_INIT;
    for (size_t i = 0; i < appId.size() && i < 32; ++i) msg[9 + i] = appId[i];
    return msg;
}

std::string MakeHttpInit(const std::string& appId, const std::string& token) {
    std::string req = "POST /?init&app=" + appId + "&clientversion=5.1.0&protocol=GpBinaryV18&sid=8 HTTP/1.1\r\n"
                      "Host: 127.0.0.1:27001\r\n"
                      "Content-Length: " + std::to_string(token.size()) + "\r\n\r\n" + token;
    return req;
}

std::string MakeInitV3(const std::string& appId, const std::string& token) {
    std::string msg;
    msg.push_back((char)kInitV3Magic);
    msg.push_back(0x00); // flags hi
    msg.push_back(0x00); // flags lo
    msg.push_back(18);   // GpBinaryV18
    msg.append(4, '\x05');
    msg.push_back(8);    // ClientSdkIdShifted
    msg.push_back(0);    // reserved
    msg.push_back((char)(appId.size() & 0xFF));
    msg.append(appId);
    uint16_t tlen = (uint16_t)token.size();
    msg.push_back((char)((tlen >> 8) & 0xFF));
    msg.push_back((char)(tlen & 0xFF));
    msg.append(token);
    return msg;
}

std::string MakeOp(uint8_t op, const Params& params) {
    return std::string{ (char)kMagic, (char)MT_OPERATION } + OperationRequest(op, params);
}

struct DecodedResponse {
    uint8_t op = 0;
    int16_t code = -1;
    Params params;
};

bool IsInitResponse(const std::string& frame) {
    return frame.size() >= 3 && (uint8_t)frame[0] == kMagic && (uint8_t)frame[1] == MT_INIT_RESPONSE && frame[2] == 0;
}

bool TryParseResponse(const std::string& frame, DecodedResponse& out) {
    if (frame.size() < 6 || (uint8_t)frame[0] != kMagic || (uint8_t)frame[1] != MT_RESPONSE) return false;
    Reader r(frame.data() + 2, frame.size() - 2);
    out.op = r.U8();
    uint8_t lo = r.U8();
    uint8_t hi = r.U8();
    out.code = (int16_t)((uint16_t)lo | ((uint16_t)hi << 8));
    (void)r.ReadRaw();
    out.params.clear();
    return ReadParams(r, out.params);
}

void TestNameServerAndHttpInitWithToken() {
    PnServer::Emulator emu(MakeEnv());
    const std::string guid = "12345678-1234-5678-9abc-def012345678";

    std::vector<std::string> nsOut;
    emu.OnConnect(1, PnServer::Role::NameServer, "76561198000000001",
                  [&](const std::string& m, bool, uint8_t) { nsOut.push_back(m); });
    emu.OnMessage(1, MakeClassicInit(guid), true, 0);
    assert(nsOut.size() == 1 && IsInitResponse(nsOut[0]));

    nsOut.clear();
    emu.OnMessage(1, MakeOp(OP_GET_REGIONS, {}), true, 0);
    assert(nsOut.size() == 1);
    DecodedResponse r;
    assert(TryParseResponse(nsOut[0], r) && r.op == OP_GET_REGIONS && r.code == 0);
    assert(r.params.count(P_REGION) == 1 && r.params.count(P_ADDRESS) == 1);

    nsOut.clear();
    emu.OnMessage(1, MakeOp(OP_AUTHENTICATE_ONCE, {}), true, 0);
    assert(nsOut.size() == 1);
    assert(TryParseResponse(nsOut[0], r) && r.op == OP_AUTHENTICATE_ONCE && r.code == 0);
    std::string tok;
    assert(AsString(r.params[P_TOKEN], tok) && tok == "refix");

    // MasterServer HTTP POST /?init with token -> MT_INIT_RESPONSE + OpResponse(231)
    std::vector<std::string> masterOut;
    emu.OnConnect(2, PnServer::Role::Master, "76561198000000001",
                  [&](const std::string& m, bool, uint8_t) { masterOut.push_back(m); });
    emu.OnMessage(2, MakeHttpInit(guid, "refix_tok"), true, 0);
    assert(masterOut.size() == 2);
    assert(IsInitResponse(masterOut[0]));
    assert(TryParseResponse(masterOut[1], r) && r.op == OP_AUTHENTICATE_ONCE && r.code == 0);
    std::string uid;
    assert(AsString(r.params[P_USER_ID], uid) && uid == "76561198000000001");
    assert(AsString(r.params[P_TOKEN], tok) && tok == "refix");

    // MasterServer HTTP POST /?init WITHOUT token -> only MT_INIT_RESPONSE
    std::vector<std::string> masterNoTok;
    emu.OnConnect(3, PnServer::Role::Master, "76561198000000002",
                  [&](const std::string& m, bool, uint8_t) { masterNoTok.push_back(m); });
    emu.OnMessage(3, MakeHttpInit(guid, ""), true, 0);
    assert(masterNoTok.size() == 1);
    assert(IsInitResponse(masterNoTok[0]));
}

void TestGameServerAppIdNormalizationAcrossInitFormats() {
    PnServer::Emulator emu(MakeEnv());
    const std::string guid = "abcdef01-2345-6789-abcd-ef0123456789"; // 36 chars

    // Host connects via HTTP POST /?init with full 36-char GUID and creates room
    std::vector<std::string> hostOut;
    emu.OnConnect(10, PnServer::Role::Game, "host",
                  [&](const std::string& m, bool, uint8_t) { hostOut.push_back(m); });
    emu.OnMessage(10, MakeHttpInit(guid, "tok"), true, 0);
    assert(hostOut.size() == 2);
    assert(IsInitResponse(hostOut[0]));
    DecodedResponse r;
    assert(TryParseResponse(hostOut[1], r) && r.op == OP_AUTHENTICATE_ONCE && r.code == 0);
    assert(r.params.count(P_USER_ID) == 1);

    hostOut.clear();
    emu.OnMessage(10, MakeOp(OP_CREATE_GAME, { { P_ROOM_NAME, Str("STORE1") } }), true, 0);
    assert(!hostOut.empty());
    assert(TryParseResponse(hostOut[0], r) && r.op == OP_CREATE_GAME && r.code == 0);

    // Guest connects via classic 41-byte MT_INIT (which truncates GUID to 32 bytes)
    std::vector<std::string> guestOut;
    emu.OnConnect(11, PnServer::Role::Game, "guest",
                  [&](const std::string& m, bool, uint8_t) { guestOut.push_back(m); });
    emu.OnMessage(11, MakeClassicInit(guid), true, 0);
    assert(guestOut.size() == 1 && IsInitResponse(guestOut[0]));
    guestOut.clear();
    emu.OnMessage(11, MakeOp(OP_JOIN_GAME, { { P_ROOM_NAME, Str("STORE1") } }), true, 0);
    assert(!guestOut.empty());
    assert(TryParseResponse(guestOut[0], r) && r.op == OP_JOIN_GAME && r.code == 0);
}

void TestBinaryInitV3AndMalformedInputs() {
    PnServer::Emulator emu(MakeEnv());
    const std::string guid = "98765432-1111-2222-3333-444455556666";

    // InitV3 with token on MasterServer
    std::vector<std::string> out1;
    emu.OnConnect(20, PnServer::Role::Master, "u20",
                  [&](const std::string& m, bool, uint8_t) { out1.push_back(m); });
    emu.OnMessage(20, MakeInitV3(guid, "v3tok"), true, 0);
    assert(out1.size() == 2);
    assert(IsInitResponse(out1[0]));
    DecodedResponse r;
    assert(TryParseResponse(out1[1], r) && r.op == OP_AUTHENTICATE_ONCE && r.code == 0);

    // InitV3 without token on GameServer
    std::vector<std::string> out2;
    emu.OnConnect(21, PnServer::Role::Game, "u21",
                  [&](const std::string& m, bool, uint8_t) { out2.push_back(m); });
    emu.OnMessage(21, MakeInitV3(guid, ""), true, 0);
    assert(out2.size() == 1 && IsInitResponse(out2[0]));

    // InitV3 URL/encoded query and malformed/truncated buffers must not crash or reply
    std::vector<std::string> out3;
    emu.OnConnect(22, PnServer::Role::Master, "u22",
                  [&](const std::string& m, bool, uint8_t) { out3.push_back(m); });
    emu.OnMessage(22, std::string(1, (char)kInitV3Magic), true, 0);
    emu.OnMessage(22, std::string{ (char)kInitV3Magic, 0, 0, 18, 0, 0, 0, 0, 0, 0, 50, 'a', 'b' }, true, 0);
    std::string badTokLen = MakeInitV3("abc", "x");
    badTokLen[11 + 3] = 0x7F; // tokenLen claims 32513 bytes
    emu.OnMessage(22, badTokLen, true, 0);
    emu.OnMessage(22, "POST /?init&app=abc HTTP/1.1", true, 0); // no header terminator
    emu.OnMessage(22, "POST /?other=1 HTTP/1.1\r\n\r\n", true, 0);
    assert(out3.empty());

    // URL-encoded app= parameter on HTTP init with \n\n terminator (even when body contains \r\n\r\n)
    std::string encReq = "POST /?init&app=my%2Dapp+id&sid=1 HTTP/1.1\nHost: x\n\ntok\r\n\r\nbody";
    emu.OnMessage(22, encReq, true, 0);
    assert(out3.size() == 2 && IsInitResponse(out3[0]));
    assert(TryParseResponse(out3[1], r) && r.op == OP_AUTHENTICATE_ONCE && r.code == 0);

    // Whitespace-only body and Content-Length: 0 must not emit unsolicited op 231
    std::vector<std::string> out4;
    emu.OnConnect(23, PnServer::Role::Master, "u23",
                  [&](const std::string& m, bool, uint8_t) { out4.push_back(m); });
    emu.OnMessage(23, "POST /?init&app=abc HTTP/1.1\r\nContent-Length: 0\r\n\r\n", true, 0);
    assert(out4.size() == 1 && IsInitResponse(out4[0]));
    emu.OnMessage(23, "POST /?init&app=abc HTTP/1.1\r\n\r\n   \r\n", true, 0);
    assert(out4.size() == 2 && IsInitResponse(out4[1]));

    // Null Environment::log must not crash on AuthOnce or malformed packets, and %0A in app= must be stripped
    PnServer::Emulator silentEmu({});
    std::vector<std::string> out5;
    silentEmu.OnConnect(24, PnServer::Role::Master, "u24",
                        [&](const std::string& m, bool, uint8_t) { out5.push_back(m); });
    silentEmu.OnMessage(24, "POST /?init&app=safe%0Aevil HTTP/1.1\r\n\r\ntok", true, 0);
    assert(out5.size() == 2 && IsInitResponse(out5[0]));
    assert(TryParseResponse(out5[1], r) && r.op == OP_AUTHENTICATE_ONCE && r.code == 0);
    silentEmu.OnMessage(24, std::string{ (char)0xF3, (char)MT_OPERATION, 0x01 }, true, 0);
}

} // namespace

int main() {
    TestNameServerAndHttpInitWithToken();
    TestGameServerAppIdNormalizationAcrossInitFormats();
    TestBinaryInitV3AndMalformedInputs();
    std::printf("[PASS] test_photon_auth_once\n");
    return 0;
}
