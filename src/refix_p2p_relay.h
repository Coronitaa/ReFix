#pragma once
#include <cstddef>
#include <cstdint>

// Generic loopback UDP relay over Steam SDR and ILanCore P2P messaging.
// Probes 127.0.0.1..127.0.0.32 so sibling local instances can share preferredPort cleanly.
namespace ReFixP2PRelay {
    using LocalUdpHandlerFn = void (*)(const uint8_t* data, size_t len, uint32_t srcIpHost, uint16_t srcPortHost, void* userData);
    using PeerPacketHandlerFn = void (*)(uint64_t fromSteamId, const uint8_t* data, size_t len, void* userData);

    uint16_t Start(uint16_t preferredPort, int steamChannel);
    uint16_t Port();
    const char* BindIp();
    void SetPacketHandler(LocalUdpHandlerFn onLocalUdp, PeerPacketHandlerFn onPeerPacket, void* userData);
    bool SendToLocalUdp(const void* data, size_t len, uint32_t targetIpHostOrder, uint16_t targetPort);
    bool SendToPeer(uint64_t steamId, const void* data, size_t len, bool reliable);
}
