#pragma once
#include <cstdint>
#include <functional>
#include <vector>

namespace refix::playfab::transport {

enum MsgType : uint8_t {
    MSG_LOBBY_QUERY      = 1,
    MSG_LOBBY_ANNOUNCE   = 2,
    MSG_LOBBY_JOIN       = 3,
    MSG_LOBBY_JOIN_ACK   = 4,
    MSG_LOBBY_UPDATE     = 5,
    MSG_LOBBY_LEAVE      = 6,
    MSG_PARTY_JOIN       = 7,
    MSG_PARTY_JOIN_ACK   = 8,
    MSG_PARTY_ENDPOINTS  = 9,
    MSG_PARTY_DATA       = 10,
    MSG_PARTY_LEAVE      = 11,
};

using PacketHandler = std::function<void(uint64_t senderSteamId, uint8_t msgType, const uint8_t* payload, uint32_t len)>;

bool Init(PacketHandler handler);
void Shutdown();

uint64_t LocalSteamId();
std::vector<uint64_t> AllPeerSteamIds();
bool SendToPeer(uint64_t targetSteamId, uint8_t msgType, const void* payload, uint32_t len, bool reliable = true);
void Broadcast(uint8_t msgType, const void* payload, uint32_t len, bool reliable = true);

} // namespace refix::playfab::transport
