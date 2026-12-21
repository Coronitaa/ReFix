#pragma once
// In-process controller for the optional BYO EOS Tunnel helper (refix_eoshost64.exe).
// Compiled only when REFIX_STEAM_LINK=1 (excluded from Pure ReFix LAN).
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace refix::eostunnel {

enum class State { Off, Starting, Online, Failed };

struct Config {
    std::string sdkPath;
    std::string productId;
    std::string sandboxId;
    std::string deploymentId;
    std::string clientId;
    std::string clientSecret;
    std::string bucketKey;
    std::string displayName;
};

using MessageCb = void (*)(uint64_t fromPeerId, const uint8_t* data, size_t len);
using PeersCb = void (*)(const std::vector<uint64_t>& peerIds);
using PumpCb = void (*)();

void SetCallbacks(MessageCb onMessage, PeersCb onPeers, PumpCb onPump = nullptr);
void Enable(const Config& cfg);
void Disable();
void ForceTerminateOnExit(); // loader-lock-safe

State GetState();
std::string LastError();
uint32_t PeerCount();
uint64_t LocalPeerId();

bool SendRaw(uint64_t toPeerId, const uint8_t* data, size_t len);
void BroadcastRaw(const uint8_t* data, size_t len);

} // namespace refix::eostunnel
