#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include "pf_transport.h"
#include "../unreal_steam_emu.h"
#include "../lan_core/refix_lan_core.h"

#include <atomic>
#include <cstring>
#include <mutex>

extern void ReFixLog(const char* fmt, ...);

namespace refix::playfab::transport {
namespace {

constexpr uint8_t kPlayFabLanChannel = 244;

std::mutex g_mu;
PacketHandler g_handler;
std::atomic<bool> g_installed{ false };

} // namespace

bool Init(PacketHandler handler) {
    {
        std::lock_guard<std::mutex> lock(g_mu);
        g_handler = std::move(handler);
    }
    if (g_installed.exchange(true)) return true;

    refix::lan::ILanCore::Get().SetChannelHandler(kPlayFabLanChannel,
        [](const refix::lan::PeerId& sender, const uint8_t* data, size_t len) {
            if (!data || len < 1) return;
            uint64_t senderSteamId = 0;
            auto info = refix::lan::ILanCore::Get().Peers().FindByPeerId(sender);
            if (info && info->externalId.numericId != 0) {
                senderSteamId = info->externalId.numericId;
            } else {
                for (const auto& p : refix::lan::ILanCore::Get().Peers().GetAllPeers()) {
                    if (p.peerId == sender && p.externalId.numericId != 0) {
                        senderSteamId = p.externalId.numericId;
                        break;
                    }
                }
            }
            if (!senderSteamId) return;
            PacketHandler cb;
            {
                std::lock_guard<std::mutex> lock(g_mu);
                cb = g_handler;
            }
            if (cb) cb(senderSteamId, data[0], data + 1, (uint32_t)(len - 1));
        });

    ReFixLog("[PlayFab-Net] Registered ILanCore PlayFab LAN+WAN channel %u", (unsigned)kPlayFabLanChannel);
    return true;
}

void Shutdown() {
    std::lock_guard<std::mutex> lock(g_mu);
    g_handler = nullptr;
}

uint64_t LocalSteamId() {
    return UnrealSteamEmu::GetLocalSteamID();
}

std::vector<uint64_t> AllPeerSteamIds() {
    std::vector<uint64_t> out;
    const uint64_t self = LocalSteamId();
    for (const auto& peer : refix::lan::ILanCore::Get().Peers().GetAllPeers()) {
        uint64_t id = peer.externalId.numericId;
        if (id != 0 && id != self) out.push_back(id);
    }
    return out;
}

bool SendToPeer(uint64_t targetSteamId, uint8_t msgType, const void* payload, uint32_t len, bool reliable) {
    if (!targetSteamId) return false;
    auto& core = refix::lan::ILanCore::Get();
    auto peerId = core.Peers().FindBySteamId(targetSteamId);
    if (!peerId) {
        for (const auto& p : core.Peers().GetAllPeers()) {
            if (p.externalId.numericId == targetSteamId) {
                peerId = p.peerId;
                break;
            }
        }
    }
    if (!peerId) return false;
    auto peer = core.Peers().FindByPeerId(*peerId);
    if (!peer || !peer->endpoint.IsValid()) return false;

    std::vector<uint8_t> pkt(1 + len);
    pkt[0] = msgType;
    if (len > 0 && payload) memcpy(pkt.data() + 1, payload, len);

    if (reliable || pkt.size() > refix::lan::REFIX_MAX_UNRELIABLE_PAYLOAD) {
        return core.Transport().SendReliable(*peerId, peer->endpoint, kPlayFabLanChannel, pkt.data(), pkt.size());
    }
    return core.Transport().SendUnreliable(peer->endpoint, kPlayFabLanChannel, pkt.data(), pkt.size());
}

void Broadcast(uint8_t msgType, const void* payload, uint32_t len, bool reliable) {
    for (uint64_t sid : AllPeerSteamIds()) {
        SendToPeer(sid, msgType, payload, len, reliable);
    }
}

} // namespace refix::playfab::transport
