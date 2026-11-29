// Quantum 2.x server emulation tests: tick verification, input tolerance, repeat, player data (pn_quantum.cpp).
#include "photon/pn_quantum.h"

#include <cassert>
#include <cstdio>

using namespace PnQuantum;

// Sonic Pico Park shape: host actor 1 owns slots 0-2 (asked for 3), joiner actor 2 owns slot 3, playerCount 8.
static RoomState MakeRoom() {
    RoomState q;
    q.active = q.running = true;
    q.playerCount = 8;
    q.sessionConfig.present = true;
    q.sessionConfig.i6[3] = 8;    // InputHardTolerance
    q.sessionConfig.i6[5] = 10;   // InputRepeatMaxDistance
    q.actors[1].slots = { 0, 1, 2 };
    q.actors[1].started = true;
    q.actors[2].slots = { 3 };
    q.actors[2].started = true;
    return q;
}

static ClientInput In(uint8_t player, int32_t tick, const char* data, uint8_t flags = 0) {
    ClientInput in;
    in.player = player;
    in.tick = tick;
    in.data = { true, data };
    in.flags = flags;
    return in;
}

static OptionalBytes Bytes(const std::string& s) { return { true, s }; }

static int32_t TrailingActor(const std::string& rpc) {
    uint32_t v = 0;
    for (int i = 0; i < 4; ++i) v |= static_cast<uint32_t>(static_cast<uint8_t>(rpc[rpc.size() - 4 + i])) << (8 * i);
    return static_cast<int32_t>(v);
}

static void TestWaitsForLateInputThenExpires() {
    RoomState q = MakeRoom();
    StoreClientInput(q, 2, In(3, 0, "g"));
    VerifyTicks(q, 0, 8);                                    // joiner is now known to be sending
    StoreClientInput(q, 1, In(0, 1, "h"));                   // tick 1: only the host's input is in
    assert(VerifyTicks(q, 8, 8).empty());                    // joiner late: the tick waits
    assert(StoreClientInput(q, 2, In(3, 1, "late")));        // late but inside the tolerance
    auto b = VerifyTicks(q, 8, 1);
    assert(b.size() == 1 && b[0].inputs[3].data.bytes == "late" && b[0].inputs[3].flags == 0);

    auto x = VerifyTicks(q, 2 + 8, 1);                       // tick 2 never arrives: expires at tick + tolerance
    assert(x.size() == 1 && x[0].tick == 2 && x[0].inputs[3].flags == INPUT_FLAG_REPLACED_BY_SERVER);
    assert(x[0].inputs[6].flags == INPUT_FLAG_PLAYER_NOT_PRESENT);
}

static void TestSilentSlotsAreNotWaitedFor() {
    RoomState q = MakeRoom();   // host owns 3 slots but only plays slot 0
    StoreClientInput(q, 1, In(0, 0, "h"));
    StoreClientInput(q, 2, In(3, 0, "g"));
    assert(VerifyTicks(q, 0, 8).size() == 1);                // slots 1 and 2 never sent: no wait
}

static void TestStaleSlotStopsBlocking() {
    RoomState q = MakeRoom();
    StoreClientInput(q, 2, In(3, 0, "g"));
    VerifyTicks(q, 0, 8);
    assert(VerifyTicks(q, 7, 8).empty());                    // joiner went silent: tick 1 waits...
    VerifyTicks(q, 60, 64);                                  // ...until the tolerance expires them
    assert(VerifyTicks(q, 61, 1).size() == 1);               // and a long-silent slot is no longer waited for
}

static void TestLateResendIsDroppedNotShifted() {
    RoomState q = MakeRoom();
    StoreClientInput(q, 2, In(3, 0, "jump"));
    assert(VerifyTicks(q, 0, 8).size() == 1);
    assert(!StoreClientInput(q, 2, In(3, 0, "jump")));       // redundant resend of a verified tick
    StoreClientInput(q, 2, In(3, 1, "idle"));
    auto b = VerifyTicks(q, 1, 8);
    assert(b.size() == 1 && b[0].inputs[3].data.bytes == "idle");
    assert(!StoreClientInput(q, 1, In(3, 5, "spoof")));      // slot 3 belongs to actor 2
    assert(!StoreClientInput(q, 2, In(8, 5, "range")));
}

static void TestRepeatableInputIsRepeated() {
    RoomState q = MakeRoom();
    StoreClientInput(q, 2, In(3, 0, "right", INPUT_FLAG_REPEATABLE));
    VerifyTicks(q, 0, 8);
    auto b = VerifyTicks(q, 1 + 8, 1);                       // tick 1 never arrives
    assert(b.size() == 1 && b[0].inputs[3].data.bytes == "right");
    assert(b[0].inputs[3].flags == (INPUT_FLAG_REPLACED_BY_SERVER | INPUT_FLAG_REPEATABLE));

    RoomState n = MakeRoom();                                // without the flag it becomes empty input
    StoreClientInput(n, 2, In(3, 0, "right"));
    VerifyTicks(n, 0, 8);
    auto c = VerifyTicks(n, 1 + 8, 1);
    assert(c.size() == 1 && !c[0].inputs[3].data.present && c[0].inputs[3].flags == INPUT_FLAG_REPLACED_BY_SERVER);
}

static void TestRepeatStopsAfterMaxDistance() {
    RoomState q = MakeRoom();
    q.sessionConfig.i6[5] = 2;
    StoreClientInput(q, 2, In(3, 0, "right", INPUT_FLAG_REPEATABLE));
    VerifyTicks(q, 0, 8);
    auto b = VerifyTicks(q, 3 + 8, 8);                       // ticks 1.. get no input
    assert(b.size() >= 3 && b[0].inputs[3].data.present && b[1].inputs[3].data.present);
    assert(!b[2].inputs[3].data.present);                    // tick 3 is 3 > InputRepeatMaxDistance past the last input
}

static void TestSetPlayerDataCarriesActor() {
    RoomState q = MakeRoom();
    const std::string rp = std::string(16, '\0') + '\x01';   // 17-byte RuntimePlayer: ends in IsHost=1
    assert(QueuePlayerRpc(q, 2, 3, Bytes(rp), false));
    assert(QueuePlayerRpc(q, 1, 1, Bytes("cmd"), true));
    assert(!QueuePlayerRpc(q, 2, 0, Bytes(rp), false));      // not its slot
    auto b = VerifyTicks(q, 0, 8);
    const std::string& r = b[0].inputs[3].rpc.bytes;
    assert(r.size() == rp.size() + 4 && r.compare(0, rp.size(), rp) == 0 && TrailingActor(r) == 2);
    assert(b[0].inputs[1].rpc.bytes == "cmd" && (b[0].inputs[1].flags & INPUT_FLAG_COMMAND));
}

static void TestRpcWaitsForFirstSimulatedTick() {
    RoomState q = MakeRoom();
    q.sessionConfig.i6[1] = 60;
    assert(FirstSimulatedTick(q.sessionConfig) == 60);
    assert(QueuePlayerRpc(q, 1, 0, Bytes("player"), false));
    auto early = VerifyTicks(q, 59, 64);
    assert(early.size() == 60);
    for (const auto& t : early) assert(!t.inputs.at(0).rpc.present);
    auto b = VerifyTicks(q, 60, 8);
    assert(b.size() == 1 && b[0].tick == 60 && TrailingActor(b[0].inputs[0].rpc.bytes) == 1);
    assert(q.pendingRpcs.empty());
}

static void TestConfigFallbacks() {
    SessionConfigData cfg;
    assert(InputHardTolerance(cfg) == 8 && InputRepeatMaxDistance(cfg) == 10 && FirstSimulatedTick(cfg) == 0);
    cfg.present = true;
    cfg.i6[3] = -1;
    cfg.i6[5] = 9999;
    cfg.i6[1] = 60;
    assert(InputHardTolerance(cfg) == 8 && InputRepeatMaxDistance(cfg) == 10 && FirstSimulatedTick(cfg) == 60);
}

static void TestToleranceZeroKeepsClockPacing() {
    RoomState q = MakeRoom();
    q.sessionConfig.i6[3] = 0;
    StoreClientInput(q, 2, In(3, 0, "g"));
    assert(VerifyTicks(q, 2, 8).size() == 3);
}

int main() {
    TestWaitsForLateInputThenExpires();
    TestSilentSlotsAreNotWaitedFor();
    TestStaleSlotStopsBlocking();
    TestLateResendIsDroppedNotShifted();
    TestRepeatableInputIsRepeated();
    TestRepeatStopsAfterMaxDistance();
    TestSetPlayerDataCarriesActor();
    TestRpcWaitsForFirstSimulatedTick();
    TestConfigFallbacks();
    TestToleranceZeroKeepsClockPacing();
    std::puts("quantum tick tests passed");
    return 0;
}
