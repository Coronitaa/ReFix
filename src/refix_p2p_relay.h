#pragma once
#include <cstdint>

// Generic loopback UDP relay over Steam Networking Messages (ISteamNetworkingMessages).
// Maps remote SteamID64 peers to synthetic 10.80.x.y loopback endpoints so local game proxies can
// reach Steam friends via standard UDP sockets without touching game-specific headers.
namespace ReFixP2PRelay {
    uint16_t Start(uint16_t preferredPort, int steamChannel);
    uint16_t Port();
}
