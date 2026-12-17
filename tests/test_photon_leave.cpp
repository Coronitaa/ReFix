// Photon LeaveRoom master-client tracking (#46) and _voice_ room suffix normalization tests.
#include "photon/pn_server.h"

#include <cassert>
#include <cstdio>
#include <map>
#include <string>
#include <vector>

using namespace PnProto18;

namespace {

constexpr uint8_t kMagic = 0xF3;
constexpr uint8_t MT_INIT = 0, MT_OPERATION = 2, MT_RESPONSE = 3, MT_EVENT = 4;
constexpr uint8_t OP_CREATE_GAME = 227, OP_JOIN_GAME = 226, OP_LEAVE = 254;
constexpr uint8_t P_ROOM_NAME = 255, P_ACTOR_NR = 254, P_MASTER_CLIENT = 203;
constexpr uint8_t EV_LEAVE = 254;

void NoopLog(const char*, ...) {}

std::string MakeInitFrame(const std::string& appId) {
    std::string msg(41, '\0');
    msg[0] = (char)kMagic;
    msg[1] = (char)MT_INIT;
    for (size_t i = 0; i < appId.size() && i < 32; ++i) msg[9 + i] = appId[i];
    return msg;
}

std::string MakeOpFrame(uint8_t op, const Params& params) {
    std::string msg;
    msg += (char)kMagic;
    msg += (char)MT_OPERATION;
    msg += OperationRequest(op, params);
    return msg;
}

struct DecodedEvent {
    uint8_t code = 0;
    Params params;
};

bool TryParseEvent(const std::string& frame, DecodedEvent& out) {
    if (frame.size() < 4 || (uint8_t)frame[0] != kMagic || (uint8_t)frame[1] != MT_EVENT) return false;
    Reader r(frame.data() + 2, frame.size() - 2);
    out.code = r.U8();
    out.params.clear();
    return ReadParams(r, out.params);
}

struct DecodedResponse {
    uint8_t op = 0;
    int16_t code = -1;
    Params params;
};

bool TryParseResponse(const std::string& frame, DecodedResponse& out) {
    if (frame.size() < 6 || (uint8_t)frame[0] != kMagic || (uint8_t)frame[1] != MT_RESPONSE) return false;
    Reader r(frame.data() + 2, frame.size() - 2);
    out.op = r.U8();
    uint8_t lo = r.U8();
    uint8_t hi = r.U8();
    out.code = (int16_t)((uint16_t)lo | ((uint16_t)hi << 8));
    (void)r.ReadRaw(); // debugMessage
    out.params.clear();
    return ReadParams(r, out.params);
}

void TestNonHostLeaveDoesNotEmitMasterClient() {
    PnServer::Environment env;
    env.localUserId = "host_user";
    env.masterAddress = "127.0.0.1:27001";
    env.localGameAddress = "127.0.0.1:27002";
    env.gameAddress = [](const std::string&) { return std::string("127.0.0.1:27002"); };
    env.newRoomName = []() { return std::string("fallback_room"); };
    env.joinableRooms = []() { return std::vector<std::string>{}; };
    env.roomHosted = [](const std::string&, bool) {};
    env.log = NoopLog;

    PnServer::Emulator emu(env);
    std::map<uint64_t, std::vector<std::string>> inbox;
    auto sendFor = [&](uint64_t key) {
        return [&inbox, key](const std::string& msg, bool, uint8_t) { inbox[key].push_back(msg); };
    };

    emu.OnConnect(1, PnServer::Role::Game, "host", sendFor(1));
    emu.OnConnect(2, PnServer::Role::Game, "guest_a", sendFor(2));
    emu.OnConnect(3, PnServer::Role::Game, "guest_b", sendFor(3));

    const std::string init = MakeInitFrame("test-app");
    emu.OnMessage(1, init, true, 0);
    emu.OnMessage(2, init, true, 0);
    emu.OnMessage(3, init, true, 0);

    emu.OnMessage(1, MakeOpFrame(OP_CREATE_GAME, { { P_ROOM_NAME, Str("REPO_ROOM") } }), true, 0);
    emu.OnMessage(2, MakeOpFrame(OP_JOIN_GAME, { { P_ROOM_NAME, Str("REPO_ROOM") } }), true, 0);
    emu.OnMessage(3, MakeOpFrame(OP_JOIN_GAME, { { P_ROOM_NAME, Str("REPO_ROOM") } }), true, 0);

    inbox[1].clear();
    inbox[3].clear();

    // Guest A (actor 2, non-master) leaves: EV_LEAVE must NOT include P_MASTER_CLIENT (203).
    emu.OnMessage(2, MakeOpFrame(OP_LEAVE, {}), true, 0);
    for (uint64_t receiver : { 1ULL, 3ULL }) {
        bool sawLeave = false;
        for (const std::string& frame : inbox[receiver]) {
            DecodedEvent ev;
            if (TryParseEvent(frame, ev) && ev.code == EV_LEAVE) {
                sawLeave = true;
                int64_t actorNr = -1;
                assert(AsInt(ev.params.at(P_ACTOR_NR), actorNr) && actorNr == 2);
                assert(ev.params.count(P_MASTER_CLIENT) == 0);
            }
        }
        assert(sawLeave);
    }

    inbox[3].clear();

    // Host (actor 1, master) leaves: EV_LEAVE MUST promote actor 3 via P_MASTER_CLIENT (203).
    emu.OnMessage(1, MakeOpFrame(OP_LEAVE, {}), true, 0);
    bool sawHostLeave = false;
    for (const std::string& frame : inbox[3]) {
        DecodedEvent ev;
        if (TryParseEvent(frame, ev) && ev.code == EV_LEAVE) {
            sawHostLeave = true;
            int64_t actorNr = -1;
            int64_t newMaster = -1;
            assert(AsInt(ev.params.at(P_ACTOR_NR), actorNr) && actorNr == 1);
            assert(ev.params.count(P_MASTER_CLIENT) == 1);
            assert(AsInt(ev.params.at(P_MASTER_CLIENT), newMaster) && newMaster == 3);
        }
    }
    assert(sawHostLeave);
}

void TestVoiceRoomSuffixNormalization() {
    bool isVoice = false;
    assert(PnServer::StripVoiceSuffix("109212295089568923_voice_", &isVoice) == "109212295089568923");
    assert(isVoice);
    assert(PnServer::StripVoiceSuffix("room_abc_voice", &isVoice) == "room_abc");
    assert(isVoice);
    assert(PnServer::StripVoiceSuffix("plain_room", &isVoice) == "plain_room");
    assert(!isVoice);

    assert(PnServer::CanonicalRoomCode("us#109212295089568923_voice_") == "109212295089568923");
    assert(PnServer::CanonicalRoomCode("eu#109212295089568923_voice") == "109212295089568923");

    PnServer::Environment env;
    env.localUserId = "host";
    env.localGameAddress = "127.0.0.1:27002";
    env.gameAddress = [](const std::string&) { return std::string("127.0.0.1:27002"); };
    env.newRoomName = []() { return std::string("fallback"); };
    env.joinableRooms = []() { return std::vector<std::string>{}; };
    env.roomHosted = [](const std::string&, bool) {};
    env.log = NoopLog;

    PnServer::Emulator emu(env);
    std::vector<std::string> voiceOut;
    auto noopSend = [](const std::string&, bool, uint8_t) {};

    emu.OnConnect(10, PnServer::Role::Game, "host", noopSend);
    emu.OnConnect(11, PnServer::Role::Game, "voice_client", [&](const std::string& m, bool, uint8_t) {
        voiceOut.push_back(m);
    });
    const std::string init = MakeInitFrame("repo-voice-app");
    emu.OnMessage(10, init, true, 0);
    emu.OnMessage(11, init, true, 0);

    emu.OnMessage(10, MakeOpFrame(OP_CREATE_GAME, { { P_ROOM_NAME, Str("109212295089568923") } }), true, 0);
    voiceOut.clear();
    emu.OnMessage(11, MakeOpFrame(OP_JOIN_GAME, { { P_ROOM_NAME, Str("109212295089568923_voice_") } }), true, 0);

    bool joinedCanonical = false;
    for (const std::string& frame : voiceOut) {
        DecodedResponse resp;
        if (TryParseResponse(frame, resp) && resp.op == OP_JOIN_GAME && resp.code == 0) {
            std::string roomName;
            assert(AsString(resp.params.at(P_ROOM_NAME), roomName));
            assert(roomName == "109212295089568923");
            joinedCanonical = true;
        }
    }
    assert(joinedCanonical);
}

void TestVoiceMirroringRoomHiddenFromPublicLobbyAndCoexists() {
    PnServer::Environment env;
    env.localUserId = "host";
    env.masterAddress = "127.0.0.1:27001";
    env.localGameAddress = "127.0.0.1:27002";
    env.gameAddress = [](const std::string&) { return std::string("127.0.0.1:27002"); };
    env.newRoomName = []() { return std::string("fallback"); };
    env.joinableRooms = []() { return std::vector<std::string>{}; };
    env.roomHosted = [](const std::string&, bool) {};
    env.log = NoopLog;

    PnServer::Emulator emu(env);
    std::map<uint64_t, std::vector<std::string>> inbox;
    auto sendFor = [&](uint64_t key) {
        return [&inbox, key](const std::string& msg, bool, uint8_t) { inbox[key].push_back(msg); };
    };

    emu.OnConnect(20, PnServer::Role::Game, "host_gameplay", sendFor(20));
    emu.OnConnect(21, PnServer::Role::Game, "host_voice", sendFor(21));
    emu.OnConnect(22, PnServer::Role::Game, "client_gameplay", sendFor(22));
    emu.OnConnect(23, PnServer::Role::Game, "client_voice", sendFor(23));

    const std::string initFusion = MakeInitFrame("app-fusion");
    const std::string initVoice = MakeInitFrame("app-voice");
    emu.OnMessage(20, initFusion, true, 0);
    emu.OnMessage(22, initFusion, true, 0);
    emu.OnMessage(21, initVoice, true, 0);
    emu.OnMessage(23, initVoice, true, 0);

    emu.OnMessage(20, MakeOpFrame(OP_CREATE_GAME, { { P_ROOM_NAME, Str("YK3KD4") } }), true, 0);
    emu.OnMessage(21, MakeOpFrame(OP_CREATE_GAME, { { P_ROOM_NAME, Str("YK3KD4_voice") } }), true, 0);

    assert(emu.HostsRoom("YK3KD4"));
    assert(emu.HostsRoom("YK3KD4_voice"));

    Table pub = emu.LocalPublicRooms();
    assert(pub.Find(Str("YK3KD4")) != nullptr);
    assert(pub.Find(Str("YK3KD4_voice")) == nullptr);

    inbox[22].clear();
    inbox[23].clear();
    emu.OnMessage(22, MakeOpFrame(OP_JOIN_GAME, { { P_ROOM_NAME, Str("YK3KD4") } }), true, 0);
    emu.OnMessage(23, MakeOpFrame(OP_JOIN_GAME, { { P_ROOM_NAME, Str("YK3KD4_voice") } }), true, 0);

    auto assertJoinedExact = [&](uint64_t key, const char* expectedName) {
        bool ok = false;
        for (const std::string& frame : inbox[key]) {
            DecodedResponse resp;
            if (TryParseResponse(frame, resp) && resp.op == OP_JOIN_GAME && resp.code == 0) {
                std::string roomName;
                assert(AsString(resp.params.at(P_ROOM_NAME), roomName));
                assert(roomName == expectedName);
                ok = true;
            }
        }
        assert(ok);
    };
    assertJoinedExact(22, "YK3KD4");
    assertJoinedExact(23, "YK3KD4_voice");
}

} // namespace

int main() {
    TestNonHostLeaveDoesNotEmitMasterClient();
    TestVoiceRoomSuffixNormalization();
    TestVoiceMirroringRoomHiddenFromPublicLobbyAndCoexists();
    std::printf("[PASS] test_photon_leave (all assertions passed)\n");
    return 0;
}
