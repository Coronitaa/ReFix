#include "refix_lan_core.h"
#include "refix_lan_trace.h"
#include "refix_lan_wire.h"
#if REFIX_STEAM_LINK
#include "../steam_link/steam_link.h"
#endif
#include "../mods/mod_host.h"

namespace refix::lan::lan_bridge {
// Lobby member lists cross the Steam online services bridge (steam_link.h). Written by a PC with Steam on: a
// Steam friend's virtual address becomes the bridge port that stands for it on this LAN. Read from a friend:
// the friend itself is reached at its tunnel address, the LAN players behind it through it.
inline LanEndpoint Outgoing(LanEndpoint ep) {
#if REFIX_STEAM_LINK
    uint32_t ip = 0;
    uint16_t port = 0;
    if (steamlink::IsVirtual(ep.ipv4) && steamlink::BridgeEndpoint(ep.ipv4, ep.port, ip, port)) return LanEndpoint{ ip, port };
#endif
    return ep;
}

inline LanEndpoint Incoming(const LanEndpoint& sender, const PeerId& senderPeer, const PeerId& member, LanEndpoint ep) {
#if REFIX_STEAM_LINK
    if (!steamlink::IsVirtual(sender.ipv4) || !ep.IsValid() || steamlink::IsVirtual(ep.ipv4)) return ep;
    if (member == senderPeer) {
        ep.ipv4 = sender.ipv4;
    } else if (const uint32_t relay = steamlink::RelayAddress(sender.ipv4, ep.ipv4, ep.port)) {
        ep.ipv4 = relay;
    }
#else
    (void)sender; (void)senderPeer; (void)member;
#endif
    return ep;
}
} // namespace refix::lan::lan_bridge

#include <windows.h>
#include <ws2tcpip.h>
#include <algorithm>
#include <mutex>
#include <set>
#include <iostream>

namespace refix::lan {

// =============================================================================
// Helper: 64-bit FNV-1a Hash
// =============================================================================
static uint64_t Fnv1a64(const void* data, size_t len) {
    const auto* p = reinterpret_cast<const uint8_t*>(data);
    uint64_t h = 0xCBF29CE484222325ULL;
    for (size_t i = 0; i < len; ++i) {
        h ^= p[i];
        h *= 0x100000001B3ULL;
    }
    return h;
}

// =============================================================================
// LocalIdentityServiceImpl
// =============================================================================
class LocalIdentityServiceImpl : public ILocalIdentityService {
public:
    LocalIdentityServiceImpl() {
        // Derive MachineId from Volume Serial + Computer Name
        char compName[MAX_COMPUTERNAME_LENGTH + 1] = "REFIX_PC";
        DWORD compLen = sizeof(compName);
        GetComputerNameA(compName, &compLen);

        DWORD volSerial = 0x12345678;
        GetVolumeInformationA("C:\\", nullptr, 0, &volSerial, nullptr, nullptr, nullptr, 0);

        uint64_t h1 = Fnv1a64(compName, strlen(compName));
        uint64_t h2 = Fnv1a64(&volSerial, sizeof(volSerial));
        m_machineId = h1 ^ (h2 * 0x9E3779B97F4A7C15ULL);

        // Derive LocalPeerId (MachineId + Instance PID + Unique counter)
        m_localPeerId.high = m_machineId;
        uint32_t pid = GetCurrentProcessId();
        uint64_t now = static_cast<uint64_t>(std::chrono::system_clock::now().time_since_epoch().count());
        m_localPeerId.low = (static_cast<uint64_t>(pid) << 32) ^ (now & 0xFFFFFFFF);

        // Display Name from OS User
        char userName[256] = "Player";
        DWORD userLen = sizeof(userName);
        if (GetUserNameA(userName, &userLen)) {
            m_displayName = userName;
        } else {
            m_displayName = "Player_" + std::to_string(pid);
        }

        m_instanceTag = std::to_string(pid);
    }

    MachineId GetMachineId() const override { return m_machineId; }
    PeerId GetLocalPeerId() const override { return m_localPeerId; }
    std::string GetDisplayName() const override { return m_displayName; }
    void SetDisplayName(std::string_view name) override { m_displayName = std::string(name); }
    std::string GetInstanceTag() const override { return m_instanceTag; }

    void SetCustomAttribute(std::string_view key, std::string_view value) override {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_customAttrs[std::string(key)] = std::string(value);
    }

    std::string GetCustomAttribute(std::string_view key) const override {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_customAttrs.find(std::string(key));
        return it != m_customAttrs.end() ? it->second : "";
    }

private:
    MachineId m_machineId = 0;
    PeerId m_localPeerId;
    std::string m_displayName;
    std::string m_instanceTag;
    mutable std::mutex m_mutex;
    std::unordered_map<std::string, std::string> m_customAttrs;
};

// =============================================================================
// PeerRegistryImpl
// =============================================================================
class PeerRegistryImpl : public IPeerRegistry {
public:
    void RegisterOrUpdatePeer(const PeerInfo& info) override {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_peers.find(info.peerId);
        if (it != m_peers.end()) {
            if (it->second.endpoint != info.endpoint && it->second.endpoint.IsValid()) {
                auto epIt = m_byEndpoint.find(it->second.endpoint);
                if (epIt != m_byEndpoint.end() && epIt->second == info.peerId) {
                    m_byEndpoint.erase(epIt);
                }
            }
            if (it->second.externalId.numericId != info.externalId.numericId && it->second.externalId.numericId != 0) {
                auto sIt = m_bySteamId.find(it->second.externalId.numericId);
                if (sIt != m_bySteamId.end() && sIt->second == info.peerId) {
                    m_bySteamId.erase(sIt);
                }
            }
            if (it->second.externalId.stringId != info.externalId.stringId && !it->second.externalId.stringId.empty()) {
                auto pIt = m_byPuid.find(it->second.externalId.stringId);
                if (pIt != m_byPuid.end() && pIt->second == info.peerId) {
                    m_byPuid.erase(pIt);
                }
            }
        }

        // Collision resolution for new endpoint: if another peer held it, disassociate it
        if (info.endpoint.IsValid()) {
            auto collEp = m_byEndpoint.find(info.endpoint);
            if (collEp != m_byEndpoint.end() && collEp->second != info.peerId) {
                auto otherIt = m_peers.find(collEp->second);
                if (otherIt != m_peers.end()) {
                    otherIt->second.endpoint = LanEndpoint();
                }
            }
            m_byEndpoint[info.endpoint] = info.peerId;
        }

        auto now = std::chrono::steady_clock::now();
        if (info.externalId.numericId != 0) {
            UpdateSteamMappingLocked(info.externalId.numericId, info, now);
        }

        // Collision resolution for new PUID: if another peer held it, disassociate it
        if (!info.externalId.stringId.empty()) {
            auto collPuid = m_byPuid.find(info.externalId.stringId);
            if (collPuid != m_byPuid.end() && collPuid->second != info.peerId) {
                auto otherIt = m_peers.find(collPuid->second);
                if (otherIt != m_peers.end()) {
                    otherIt->second.externalId.stringId.clear();
                }
            }
            m_byPuid[info.externalId.stringId] = info.peerId;
        }

        auto& p = m_peers[info.peerId];
        p = info;
        p.lastSeen = now;
    }

    void TouchPeer(const PeerId& peerId) override {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_peers.find(peerId);
        if (it != m_peers.end()) {
            it->second.lastSeen = std::chrono::steady_clock::now();
        }
    }

    void BindExternalId(const PeerId& peerId, const ExternalId& extId) override {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_peers.find(peerId);
        if (it == m_peers.end()) {
            // Must not accidentally create partial peer if internal identifier does not exist!
            return;
        }

        // Disassociate old mappings belonging to this peer
        if (it->second.externalId.numericId != extId.numericId && it->second.externalId.numericId != 0) {
            auto sIt = m_bySteamId.find(it->second.externalId.numericId);
            if (sIt != m_bySteamId.end() && sIt->second == peerId) {
                m_bySteamId.erase(sIt);
            }
        }
        if (it->second.externalId.stringId != extId.stringId && !it->second.externalId.stringId.empty()) {
            auto pIt = m_byPuid.find(it->second.externalId.stringId);
            if (pIt != m_byPuid.end() && pIt->second == peerId) {
                m_byPuid.erase(pIt);
            }
        }

        auto now = std::chrono::steady_clock::now();
        if (extId.numericId != 0) {
            PeerInfo incoming = it->second;
            incoming.externalId = extId;
            UpdateSteamMappingLocked(extId.numericId, incoming, now);
        }

        // Collision handling for PUID
        if (!extId.stringId.empty()) {
            auto collPuid = m_byPuid.find(extId.stringId);
            if (collPuid != m_byPuid.end() && collPuid->second != peerId) {
                auto otherIt = m_peers.find(collPuid->second);
                if (otherIt != m_peers.end()) {
                    otherIt->second.externalId.stringId.clear();
                }
            }
            m_byPuid[extId.stringId] = peerId;
        }

        it->second.externalId = extId;
        it->second.lastSeen = now;
    }

    std::optional<PeerInfo> FindByPeerId(const PeerId& peerId) const override {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_peers.find(peerId);
        if (it != m_peers.end()) return it->second;
        return std::nullopt;
    }

    std::optional<PeerId> FindByEndpoint(const LanEndpoint& endpoint) const override {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_byEndpoint.find(endpoint);
        if (it != m_byEndpoint.end()) return it->second;
        return std::nullopt;
    }

    std::optional<PeerId> FindByExternalId(const ExternalId& extId) const override {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (extId.numericId != 0) {
            auto it = m_bySteamId.find(extId.numericId);
            if (it != m_bySteamId.end()) return it->second;
        }
        if (!extId.stringId.empty()) {
            auto it = m_byPuid.find(extId.stringId);
            if (it != m_byPuid.end()) return it->second;
        }
        return std::nullopt;
    }

    std::optional<PeerId> FindBySteamId(uint64_t steamId) const override {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_bySteamId.find(steamId);
        if (it != m_bySteamId.end()) return it->second;
        return std::nullopt;
    }

    std::optional<PeerId> FindByPuid(std::string_view puid) const override {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_byPuid.find(std::string(puid));
        if (it != m_byPuid.end()) return it->second;
        return std::nullopt;
    }

    std::vector<PeerInfo> GetAllPeers() const override {
        std::lock_guard<std::mutex> lock(m_mutex);
        std::vector<PeerInfo> res;
        res.reserve(m_peers.size());
        for (const auto& [_, p] : m_peers) {
            res.push_back(p);
        }
        return res;
    }

    bool UnregisterPeer(const PeerId& peerId) override {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_peers.find(peerId);
        if (it == m_peers.end()) return false;
        auto epIt = m_byEndpoint.find(it->second.endpoint);
        if (epIt != m_byEndpoint.end() && epIt->second == it->first) {
            m_byEndpoint.erase(epIt);
        }
        if (it->second.externalId.numericId != 0) {
            auto sIt = m_bySteamId.find(it->second.externalId.numericId);
            if (sIt != m_bySteamId.end() && sIt->second == it->first) {
                m_bySteamId.erase(sIt);
            }
        }
        if (!it->second.externalId.stringId.empty()) {
            auto pIt = m_byPuid.find(it->second.externalId.stringId);
            if (pIt != m_byPuid.end() && pIt->second == it->first) {
                m_byPuid.erase(pIt);
            }
        }
        m_peers.erase(it);
        return true;
    }

    std::vector<PeerId> PruneStalePeers(std::chrono::milliseconds maxAge) override {
        std::lock_guard<std::mutex> lock(m_mutex);
        std::vector<PeerId> pruned;
        auto now = std::chrono::steady_clock::now();
        for (auto it = m_peers.begin(); it != m_peers.end();) {
            if (std::chrono::duration_cast<std::chrono::milliseconds>(now - it->second.lastSeen) > maxAge) {
                pruned.push_back(it->first);
                auto epIt = m_byEndpoint.find(it->second.endpoint);
                if (epIt != m_byEndpoint.end() && epIt->second == it->first) {
                    m_byEndpoint.erase(epIt);
                }
                if (it->second.externalId.numericId != 0) {
                    auto sIt = m_bySteamId.find(it->second.externalId.numericId);
                    if (sIt != m_bySteamId.end() && sIt->second == it->first) {
                        m_bySteamId.erase(sIt);
                    }
                }
                if (!it->second.externalId.stringId.empty()) {
                    auto pIt = m_byPuid.find(it->second.externalId.stringId);
                    if (pIt != m_byPuid.end() && pIt->second == it->first) {
                        m_byPuid.erase(pIt);
                    }
                }
                it = m_peers.erase(it);
            } else {
                ++it;
            }
        }
        return pruned;
    }

private:
    static bool IsLoopbackIp(uint32_t ipv4) {
        return ipv4 != 0 && (ipv4 >> 24) == 127;
    }

    // Replace stale or restarted remote peers while preserving active local multi-instance mappings.
    void UpdateSteamMappingLocked(uint64_t steamId, const PeerInfo& incoming,
                                  std::chrono::steady_clock::time_point now) {
        auto sIt = m_bySteamId.find(steamId);
        if (sIt == m_bySteamId.end()) {
            m_bySteamId[steamId] = incoming.peerId;
            return;
        }
        if (sIt->second == incoming.peerId) return;
        auto oldIt = m_peers.find(sIt->second);
        const bool replace =
            (oldIt == m_peers.end()) ||
            (oldIt->second.state == PeerTransportState::Stale) ||
            (oldIt->second.state == PeerTransportState::Unreachable) ||
            ((now - oldIt->second.lastSeen) > std::chrono::seconds(8)) ||
            (!oldIt->second.endpoint.IsValid() && incoming.endpoint.IsValid()) ||
            (oldIt->second.endpoint.IsValid() && incoming.endpoint.IsValid() &&
             oldIt->second.endpoint != incoming.endpoint &&
             !IsLoopbackIp(oldIt->second.endpoint.ipv4) && !IsLoopbackIp(incoming.endpoint.ipv4));
        if (replace) sIt->second = incoming.peerId;
    }

    mutable std::mutex m_mutex;
    std::unordered_map<PeerId, PeerInfo> m_peers;
    std::unordered_map<LanEndpoint, PeerId> m_byEndpoint;
    std::unordered_map<uint64_t, PeerId> m_bySteamId;
    std::unordered_map<std::string, PeerId> m_byPuid;
};

// =============================================================================
// CallbackDispatcherImpl
// =============================================================================
class CallbackDispatcherImpl : public ICallbackDispatcher {
public:
    void PostEvent(const LanEvent& event) override {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_events.push_back(event);
    }

    void Subscribe(LanEvent::Type type, std::function<void(const LanEvent&)> handler) override {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_subscribers[type].push_back(handler);
    }

    void DispatchPending(uint32_t maxEvents) override {
        std::vector<LanEvent> toDispatch;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            uint32_t count = 0;
            while (!m_events.empty() && count < maxEvents) {
                toDispatch.push_back(std::move(m_events.front()));
                m_events.pop_front();
                count++;
            }
        }

        for (const auto& ev : toDispatch) {
            std::vector<std::function<void(const LanEvent&)>> handlers;
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                auto it = m_subscribers.find(ev.type);
                if (it != m_subscribers.end()) {
                    handlers = it->second;
                }
            }
            for (const auto& fn : handlers) {
                fn(ev);
            }
        }
    }

private:
    std::mutex m_mutex;
    std::deque<LanEvent> m_events;
    std::unordered_map<LanEvent::Type, std::vector<std::function<void(const LanEvent&)>>> m_subscribers;
};

// =============================================================================
// LobbyServiceImpl
// =============================================================================
class LobbyServiceImpl : public ILobbyService {
    // App scope can change at runtime (late AppID adoption) while the reactor thread reads it
    std::string Scope() const { std::lock_guard<std::mutex> lk(m_scopeMutex); return m_appScope; }
public:
    explicit LobbyServiceImpl(ILocalIdentityService& identity, ICallbackDispatcher& callbacks, LanTransport* transport = nullptr, IPeerRegistry* peers = nullptr)
        : m_identity(identity), m_callbacks(callbacks), m_transport(transport), m_peers(peers) {}

    void SetTransport(LanTransport* transport) { m_transport = transport; }
    void SetPeers(IPeerRegistry* peers) { m_peers = peers; }
    void SetAppScope(std::string_view scope) { std::lock_guard<std::mutex> lk(m_scopeMutex); m_appScope = std::string(scope); }

    void BroadcastLobbyState(const LobbyRecord& lob) {
        if (!m_transport || Scope().empty()) return;
        ByteWriter w;
        w.WriteString(Scope());
        w.WritePeerId(m_identity.GetLocalPeerId());
        w.WriteString(lob.lobbyId);
        w.WritePeerId(lob.ownerPeerId);
        w.WriteU32(lob.maxMembers);
        w.WriteU8(static_cast<uint8_t>(lob.permission));
        w.WriteBool(lob.joinable);
        w.WriteU32(lob.revision);
        w.WriteEndpoint(m_transport->GetLocalDataEndpoint());

        w.WriteU32(static_cast<uint32_t>(lob.attributes.size()));
        for (const auto& [k, v] : lob.attributes) {
            w.WriteString(k);
            w.WriteAttribute(v);
        }

        w.WriteU32(static_cast<uint32_t>(lob.members.size()));
        for (const auto& m : lob.members) {
            w.WritePeerId(m.peerId);
            w.WriteString(m.displayName);
            w.WriteEndpoint(lan_bridge::Outgoing(m.endpoint));
            w.WriteBool(m.isOwner);
        }

        m_transport->BroadcastLobbyAnnouncement(w.Data(), w.Size());
    }

    void BroadcastHostedLobbies() {
        std::lock_guard<std::mutex> lock(m_mutex);
        for (const auto& [_, lob] : m_lobbies) {
            if (lob.ownerPeerId == m_identity.GetLocalPeerId()) {
                BroadcastLobbyState(lob);
            }
        }
    }

    std::string CreateLobby(uint32_t maxMembers, LobbyPermissionLevel permission) override {
        std::lock_guard<std::mutex> lock(m_mutex);
        static uint32_t s_lobbyCount = 1;

        std::string lobbyId;
        do {
            lobbyId = "LOBBY_" + m_identity.GetLocalPeerId().ToString() + "_" + std::to_string(s_lobbyCount++);
        } while (m_lobbies.find(lobbyId) != m_lobbies.end());
        LobbyRecord r;
        r.lobbyId = lobbyId;
        r.ownerPeerId = m_identity.GetLocalPeerId();
        r.maxMembers = maxMembers;
        r.permission = permission;
        r.joinable = true;
        r.revision = 1;

        LobbyMember me;
        me.peerId = m_identity.GetLocalPeerId();
        me.displayName = m_identity.GetDisplayName();
        me.isOwner = true;
        r.members.push_back(me);

        m_lobbies[lobbyId] = r;

        LanEvent ev;
        ev.type = LanEvent::Type::LobbyCreated;
        ev.lobbyId = lobbyId;
        ev.peerId = m_identity.GetLocalPeerId();
        m_callbacks.PostEvent(ev);

        BroadcastLobbyState(r);

        return lobbyId;
    }

    bool DestroyLobby(std::string_view lobbyId) override {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_lobbies.find(std::string(lobbyId));
        if (it != m_lobbies.end()) {
            m_lobbies.erase(it);
            LanEvent ev;
            ev.type = LanEvent::Type::LobbyDestroyed;
            ev.lobbyId = std::string(lobbyId);
            m_callbacks.PostEvent(ev);
            return true;
        }
        return false;
    }

    bool SetLobbyData(std::string_view lobbyId, std::string_view key, const AttributeValue& value) override {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_lobbies.find(std::string(lobbyId));
        if (it != m_lobbies.end()) {
            it->second.attributes[std::string(key)] = value;
            it->second.revision++;
            LanEvent ev;
            ev.type = LanEvent::Type::LobbyUpdated;
            ev.lobbyId = std::string(lobbyId);
            m_callbacks.PostEvent(ev);
            BroadcastLobbyState(it->second);
            return true;
        }
        return false;
    }

    bool DeleteLobbyData(std::string_view lobbyId, std::string_view key) override {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_lobbies.find(std::string(lobbyId));
        if (it != m_lobbies.end()) {
            it->second.attributes.erase(std::string(key));
            it->second.revision++;
            BroadcastLobbyState(it->second);
            return true;
        }
        return false;
    }

    bool SetMemberData(std::string_view lobbyId, std::string_view key, const AttributeValue& value) override {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_lobbies.find(std::string(lobbyId));
        if (it != m_lobbies.end()) {
            for (auto& m : it->second.members) {
                if (m.peerId == m_identity.GetLocalPeerId()) {
                    m.attributes[std::string(key)] = value;
                    it->second.revision++;
                    return true;
                }
            }
        }
        return false;
    }

    bool SetMaxMembers(std::string_view lobbyId, uint32_t maxMembers) override {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_lobbies.find(std::string(lobbyId));
        if (it != m_lobbies.end()) {
            it->second.maxMembers = maxMembers;
            it->second.revision++;
            LanEvent ev;
            ev.type = LanEvent::Type::LobbyUpdated;
            ev.lobbyId = std::string(lobbyId);
            m_callbacks.PostEvent(ev);
            BroadcastLobbyState(it->second);
            return true;
        }
        return false;
    }

    bool SetJoinable(std::string_view lobbyId, bool joinable) override {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_lobbies.find(std::string(lobbyId));
        if (it != m_lobbies.end()) {
            it->second.joinable = joinable;
            it->second.revision++;
            LanEvent ev;
            ev.type = LanEvent::Type::LobbyUpdated;
            ev.lobbyId = std::string(lobbyId);
            m_callbacks.PostEvent(ev);
            BroadcastLobbyState(it->second);
            return true;
        }
        return false;
    }

    bool SetPermission(std::string_view lobbyId, LobbyPermissionLevel permission) override {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_lobbies.find(std::string(lobbyId));
        if (it != m_lobbies.end()) {
            it->second.permission = permission;
            it->second.revision++;
            LanEvent ev;
            ev.type = LanEvent::Type::LobbyUpdated;
            ev.lobbyId = std::string(lobbyId);
            m_callbacks.PostEvent(ev);
            BroadcastLobbyState(it->second);
            return true;
        }
        return false;
    }

    bool AddRemoteMember(std::string_view lobbyId, const PeerId& memberPid, const std::string& name, const LanEndpoint& ep) {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_lobbies.find(std::string(lobbyId));
        if (it != m_lobbies.end()) {
            for (const auto& m : it->second.members) {
                if (m.peerId == memberPid) return true; // Already member
            }
            LobbyMember m;
            m.peerId = memberPid;
            m.displayName = name;
            m.endpoint = ep;
            m.isOwner = false;
            it->second.members.push_back(m);
            it->second.revision++;

            LanEvent ev;
            ev.type = LanEvent::Type::MemberJoined;
            ev.lobbyId = std::string(lobbyId);
            ev.peerId = memberPid;
            m_callbacks.PostEvent(ev);
            return true;
        }
        return false;
    }

    bool RemoveRemoteMember(std::string_view lobbyId, const PeerId& memberPid) {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_lobbies.find(std::string(lobbyId));
        if (it != m_lobbies.end()) {
            auto& members = it->second.members;
            auto mit = std::remove_if(members.begin(), members.end(), [&](const LobbyMember& m) {
                return m.peerId == memberPid;
            });
            if (mit != members.end()) {
                members.erase(mit, members.end());
                it->second.revision++;

                LanEvent ev;
                ev.type = LanEvent::Type::MemberLeft;
                ev.lobbyId = std::string(lobbyId);
                ev.peerId = memberPid;
                ev.leaveReason = MemberLeaveReason::LeftGracefully;
                m_callbacks.PostEvent(ev);
                BroadcastLobbyState(it->second);
                return true;
            }
        }
        return false;
    }

    bool RequestJoin(std::string_view lobbyId) override {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_lobbies.find(std::string(lobbyId));
        if (it == m_lobbies.end()) return false;

        if (it->second.ownerPeerId == m_identity.GetLocalPeerId()) {
            return true; // Already hosting and member
        }

        // Send LobbyJoinReq to host
            LanEndpoint localDataEp = m_transport->GetLocalDataEndpoint();
            uint64_t mySteamId = 0;
            if (m_peers) {
                auto myPeer = m_peers->FindByPeerId(m_identity.GetLocalPeerId());
                if (myPeer && myPeer->externalId.platform == ExternalPlatform::Steam) {
                    mySteamId = myPeer->externalId.numericId;
                }
            }

            ByteWriter w;
            w.WriteString(Scope());
            w.WritePeerId(m_identity.GetLocalPeerId());
            w.WriteString(std::string(lobbyId));
            w.WritePeerId(m_identity.GetLocalPeerId());
            w.WriteString(m_identity.GetDisplayName());
            w.WriteEndpoint(localDataEp);
            w.WriteU64(mySteamId);

            LanEndpoint hostEp = it->second.hostEndpoint;
            if (hostEp.IsValid()) {
                m_transport->SendDiscoveryPacket(MsgType::LobbyJoinReq, hostEp, w.Data(), w.Size());
                return true;
            }
        return false;
    }

    bool LeaveLobby(std::string_view lobbyId) override {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_lobbies.find(std::string(lobbyId));
        if (it != m_lobbies.end()) {
            if (it->second.ownerPeerId != m_identity.GetLocalPeerId()) {
                // Client leaving remote lobby
                if (m_transport && !Scope().empty() && it->second.hostEndpoint.IsValid()) {
                    ByteWriter w;
                    w.WriteString(Scope());
                    w.WritePeerId(m_identity.GetLocalPeerId());
                    w.WriteString(std::string(lobbyId));
                    w.WritePeerId(m_identity.GetLocalPeerId());
                    m_transport->SendDiscoveryPacket(MsgType::LobbyLeaveReq, it->second.hostEndpoint, w.Data(), w.Size());
                }
                m_lobbies.erase(it);
                LanEvent ev;
                ev.type = LanEvent::Type::MemberLeft;
                ev.lobbyId = std::string(lobbyId);
                ev.peerId = m_identity.GetLocalPeerId();
                ev.leaveReason = MemberLeaveReason::LeftGracefully;
                m_callbacks.PostEvent(ev);
                return true;
            }

            // Host leaving: destroy or migrate
            auto& members = it->second.members;
            auto mit = std::remove_if(members.begin(), members.end(), [&](const LobbyMember& m) {
                return m.peerId == m_identity.GetLocalPeerId();
            });
            if (mit != members.end()) {
                members.erase(mit, members.end());
                it->second.revision++;

                LanEvent ev;
                ev.type = LanEvent::Type::MemberLeft;
                ev.lobbyId = std::string(lobbyId);
                ev.peerId = m_identity.GetLocalPeerId();
                ev.leaveReason = MemberLeaveReason::LeftGracefully;
                m_callbacks.PostEvent(ev);

                if (members.empty()) {
                    m_lobbies.erase(it);
                } else {
                    it->second.ownerPeerId = members.front().peerId;
                    members.front().isOwner = true;
                    BroadcastLobbyState(it->second);
                }
                return true;
            }
        }
        return false;
    }

    bool KickMember(std::string_view lobbyId, const PeerId& target) override {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_lobbies.find(std::string(lobbyId));
        if (it != m_lobbies.end() && it->second.ownerPeerId == m_identity.GetLocalPeerId()) {
            auto& members = it->second.members;
            auto mit = std::remove_if(members.begin(), members.end(), [&](const LobbyMember& m) {
                return m.peerId == target;
            });
            if (mit != members.end()) {
                members.erase(mit, members.end());
                it->second.revision++;
                LanEvent ev;
                ev.type = LanEvent::Type::MemberLeft;
                ev.lobbyId = std::string(lobbyId);
                ev.peerId = target;
                ev.leaveReason = MemberLeaveReason::Kicked;
                m_callbacks.PostEvent(ev);
                return true;
            }
        }
        return false;
    }

    bool PromoteMember(std::string_view lobbyId, const PeerId& newOwner) override {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_lobbies.find(std::string(lobbyId));
        if (it != m_lobbies.end() && it->second.ownerPeerId == m_identity.GetLocalPeerId()) {
            for (auto& m : it->second.members) {
                m.isOwner = (m.peerId == newOwner);
            }
            it->second.ownerPeerId = newOwner;
            it->second.revision++;
            return true;
        }
        return false;
    }

    std::optional<LobbyRecord> GetLobby(std::string_view lobbyId) const override {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_lobbies.find(std::string(lobbyId));
        if (it != m_lobbies.end()) return it->second;
        return std::nullopt;
    }

    std::vector<LobbyRecord> GetAllKnownLobbies() const override {
        std::lock_guard<std::mutex> lock(m_mutex);
        std::vector<LobbyRecord> res;
        res.reserve(m_lobbies.size());
        for (const auto& [_, lob] : m_lobbies) {
            res.push_back(lob);
        }
        return res;
    }

    bool IsHosting(std::string_view lobbyId) const override {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_lobbies.find(std::string(lobbyId));
        return (it != m_lobbies.end() && it->second.ownerPeerId == m_identity.GetLocalPeerId());
    }

    void ImportRemoteLobby(const LobbyRecord& record) {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_lobbies.find(record.lobbyId);
        if (it == m_lobbies.end() || record.revision > it->second.revision) {
            m_lobbies[record.lobbyId] = record;
            LanEvent ev;
            ev.type = LanEvent::Type::LobbyUpdated;
            ev.lobbyId = record.lobbyId;
            m_callbacks.PostEvent(ev);
        }
    }

private:
    mutable std::mutex m_mutex;
    ILocalIdentityService& m_identity;
    ICallbackDispatcher& m_callbacks;
    std::unordered_map<std::string, LobbyRecord> m_lobbies;
    LanTransport* m_transport = nullptr;
    IPeerRegistry* m_peers = nullptr;
    std::string m_appScope;
    mutable std::mutex m_scopeMutex;
};

// =============================================================================
// MatchmakingServiceImpl
// =============================================================================
bool SearchFilter::Matches(const LobbyRecord& lobby) const {
    auto it = lobby.attributes.find(key);
    if (it == lobby.attributes.end()) return false;
    const AttributeValue& actual = it->second;

    int cmp = actual.Compare(value);
    switch (op) {
        case ComparisonOp::Equal: return cmp == 0;
        case ComparisonOp::NotEqual: return cmp != 0;
        case ComparisonOp::GreaterThan: return cmp > 0;
        case ComparisonOp::GreaterThanOrEqual: return cmp >= 0;
        case ComparisonOp::LessThan: return cmp < 0;
        case ComparisonOp::LessThanOrEqual: return cmp <= 0;
        case ComparisonOp::Contains:
            if (actual.type == AttributeType::String && value.type == AttributeType::String) {
                return actual.asString.find(value.asString) != std::string::npos;
            }
            return false;
        default: return true;
    }
}

class MatchmakingServiceImpl : public IMatchmakingService {
    // App scope can change at runtime (late AppID adoption) while the reactor thread reads it
    std::string Scope() const { std::lock_guard<std::mutex> lk(m_scopeMutex); return m_appScope; }
public:
    explicit MatchmakingServiceImpl(ILobbyService& lobby, LanTransport* transport = nullptr, ILocalIdentityService* identity = nullptr)
        : m_lobby(lobby), m_transport(transport), m_identity(identity) {}

    void SetTransport(LanTransport* transport) { m_transport = transport; }
    void SetIdentity(ILocalIdentityService* identity) { m_identity = identity; }
    void SetAppScope(std::string_view scope) { std::lock_guard<std::mutex> lk(m_scopeMutex); m_appScope = std::string(scope); }

    void RefreshLobbyList() override {
        if (m_transport && !Scope().empty()) {
            ByteWriter w;
            w.WriteString(Scope());
            w.WritePeerId(m_identity ? m_identity->GetLocalPeerId() : PeerId{});
            m_transport->BroadcastLobbyQuery(w.Data(), w.Size());
        }
    }

    std::vector<LobbyRecord> SearchLobbies(const MatchmakingCriteria& criteria) override {
        std::vector<LobbyRecord> all = m_lobby.GetAllKnownLobbies();
        std::vector<LobbyRecord> matches;

        for (const auto& lob : all) {
            if (criteria.requireJoinableOnly && !lob.joinable) continue;
            if (lob.AvailableSlots() < criteria.minAvailableSlots) continue;

            bool allMatched = true;
            for (const auto& f : criteria.filters) {
                if (!f.Matches(lob)) {
                    allMatched = false;
                    break;
                }
            }
            if (allMatched) {
                matches.push_back(lob);
                if (matches.size() >= criteria.maxResults) break;
            }
        }
        return matches;
    }

private:
    ILobbyService& m_lobby;
    LanTransport* m_transport = nullptr;
    ILocalIdentityService* m_identity = nullptr;
    std::string m_appScope;
    mutable std::mutex m_scopeMutex;
};

// =============================================================================
// SessionServiceImpl
// =============================================================================
class SessionServiceImpl : public ISessionService {
public:
    explicit SessionServiceImpl(ILocalIdentityService& identity) : m_identity(identity) {}

    std::string CreateSession(std::string_view lobbyId, const LanEndpoint& gameServer) override {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_session.sessionId = "SESSION_" + std::string(lobbyId);
        m_session.lobbyId = std::string(lobbyId);
        m_session.hostPeerId = m_identity.GetLocalPeerId();
        m_session.gameServerEndpoint = gameServer;
        m_session.state = SessionState::Starting;
        m_session.sessionNonce = static_cast<uint64_t>(GetCurrentProcessId()) ^ 0xF00DCAFE;
        return m_session.sessionId;
    }

    bool UpdateSessionState(std::string_view sessionId, SessionState newState) override {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_session.sessionId == sessionId) {
            m_session.state = newState;
            return true;
        }
        return false;
    }

    bool RegisterPlayerReady(std::string_view sessionId, const PeerId& peer) override {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_session.sessionId == sessionId) {
            m_session.playerReadiness[peer] = true;
            return true;
        }
        return false;
    }

    std::optional<SessionRecord> GetActiveSession() const override {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_session.sessionId.empty()) return m_session;
        return std::nullopt;
    }

    void TerminateSession(std::string_view sessionId) override {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_session.sessionId == sessionId) {
            m_session.state = SessionState::Terminated;
            m_session.sessionId.clear();
        }
    }

private:
    mutable std::mutex m_mutex;
    ILocalIdentityService& m_identity;
    SessionRecord m_session;
};

// =============================================================================
// LocalRelayServiceImpl
// =============================================================================
class LocalRelayServiceImpl : public ILocalRelayService {
public:
    LocalRelayServiceImpl(LanTransport& transport, IPeerRegistry& peers)
        : m_transport(transport), m_peers(peers) {}

    bool SendOrRelay(const PeerId& target, uint8_t channel, const void* data, size_t len) override {
        auto pInfo = m_peers.FindByPeerId(target);
        if (!pInfo.has_value() || !pInfo->endpoint.IsValid()) {
            return false;
        }

        // Direct unicast via Universal Transport
        return m_transport.SendReliable(target, pInfo->endpoint, channel, data, len);
    }

    void SetDirectRouteAvailable(const PeerId& target, bool available) override {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_directRoutes[target] = available;
    }

    bool IsDirectRouteAvailable(const PeerId& target) const override {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_directRoutes.find(target);
        return it != m_directRoutes.end() ? it->second : true;
    }

private:
    mutable std::mutex m_mutex;
    LanTransport& m_transport;
    IPeerRegistry& m_peers;
    std::unordered_map<PeerId, bool> m_directRoutes;
};

// =============================================================================
// DiscoveryServiceImpl
// =============================================================================
class DiscoveryServiceImpl : public IDiscoveryService, public ILanTransportListener {
    // App scope can change at runtime (late AppID adoption) while the reactor thread reads it
    std::string Scope() const { std::lock_guard<std::mutex> lk(m_scopeMutex); return m_appScope; }
    std::string CrossplayKey() const { std::lock_guard<std::mutex> lk(m_scopeMutex); return m_crossplayKey; }
public:
    DiscoveryServiceImpl(LanTransport& transport, ILocalIdentityService& identity,
                         IPeerRegistry& peers, LobbyServiceImpl& lobby, ICallbackDispatcher& callbacks)
        : m_transport(transport), m_identity(identity), m_peers(peers), m_lobby(lobby), m_callbacks(callbacks) {}

    void SetAppScope(std::string_view scope) { std::lock_guard<std::mutex> lk(m_scopeMutex); m_appScope = std::string(scope); }
    void SetCrossplayKey(std::string_view key) { std::lock_guard<std::mutex> lk(m_scopeMutex); m_crossplayKey = std::string(key); }

    static int EndpointPriority(uint32_t ipv4HostOrder) {
#if REFIX_STEAM_LINK
        if (steamlink::IsEosVirtual(ipv4HostOrder)) return 1;
        if (steamlink::IsSteamVirtual(ipv4HostOrder)) return 2;
#else
        (void)ipv4HostOrder;
#endif
        return 3; // Physical LAN / loopback / VPN
    }

    bool Start(std::string_view appScope, uint16_t discoveryPort) override {
        { std::lock_guard<std::mutex> lk(m_scopeMutex); m_appScope = std::string(appScope); }
        m_transport.SetLocalPeerId(m_identity.GetLocalPeerId());
        return m_transport.Start(discoveryPort, this);
    }

    void Stop() override {
        m_transport.Stop();
    }

    void BroadcastQuery() override {
        ByteWriter w;
        w.WriteString(Scope());
        w.WritePeerId(m_identity.GetLocalPeerId());
        w.WriteString(m_identity.GetDisplayName());
        w.WriteEndpoint(m_transport.GetLocalDataEndpoint());
        uint64_t extSteamId = 0;
        auto myPeer = m_peers.FindByPeerId(m_identity.GetLocalPeerId());
        if (myPeer && myPeer->externalId.platform == ExternalPlatform::Steam) {
            extSteamId = myPeer->externalId.numericId;
        }
        w.WriteU64(extSteamId);
        const std::string cpk = CrossplayKey();
        if (!cpk.empty()) w.WriteString(cpk);
        m_transport.BroadcastDiscoveryQuery(w.Data(), w.Size());
    }

    void AnnouncePresence() override {
        ByteWriter w;
        w.WriteString(Scope());
        w.WritePeerId(m_identity.GetLocalPeerId());
        w.WriteString(m_identity.GetDisplayName());
        w.WriteEndpoint(m_transport.GetLocalDataEndpoint());
        uint64_t extSteamId = 0;
        auto myPeer = m_peers.FindByPeerId(m_identity.GetLocalPeerId());
        if (myPeer && myPeer->externalId.platform == ExternalPlatform::Steam) {
            extSteamId = myPeer->externalId.numericId;
        }
        w.WriteU64(extSteamId);
        const std::string cpk = CrossplayKey();
        if (!cpk.empty()) w.WriteString(cpk);
        m_transport.BroadcastDiscovery(w.Data(), w.Size());
    }

    LanEndpoint GetBoundEndpoint() const override {
        return m_transport.GetLocalDataEndpoint();
    }

    // ILanTransportListener Implementation
    // A packet from a ReFix Online peer advertises its own LAN address, which is not reachable from here:
    // keep the advertised port but address it through the tunnel IP. Same for a multi-adapter peer (ZeroTier, VPN).
    static LanEndpoint ViaTunnel(const LanEndpoint& sender, LanEndpoint advertised) {
#if REFIX_STEAM_LINK
        if (steamlink::IsVirtual(sender.ipv4) && advertised.IsValid())
            steamlink::NoteAdvertised(sender.ipv4, advertised.ipv4, advertised.port);
#endif
        return ReachableFrom(sender, advertised);
    }

    static bool IsCompatibleScope(const std::string& rxScope, const std::string& localScope,
                                  const std::string& rxCrossplay = "", const std::string& localCrossplay = "") {
        if (rxScope == localScope) return true;
        if (rxScope.rfind("Steam_", 0) == 0 && localScope.rfind("Steam_", 0) == 0) {
            uint32_t rxApp = (uint32_t)atoi(rxScope.c_str() + 6);
            uint32_t locApp = (uint32_t)atoi(localScope.c_str() + 6);
            if (rxApp && locApp) {
                const auto& modApps = refix::mods::GameAppIds();
                bool hasRx = std::find(modApps.begin(), modApps.end(), rxApp) != modApps.end();
                bool hasLoc = std::find(modApps.begin(), modApps.end(), locApp) != modApps.end();
                if (hasRx && hasLoc) return true;
            }
        }
        // Cross-store discovery (e.g. Steam_0 / Steam_480 <-> Steam_<AppId>) requires a matching normalized game key.
        if (!rxCrossplay.empty() && !localCrossplay.empty() && rxCrossplay == localCrossplay) {
            const bool rxGeneric = (rxScope == "Steam_0" || rxScope == "Steam_480" || rxScope.rfind("Steam_", 0) != 0);
            const bool locGeneric = (localScope == "Steam_0" || localScope == "Steam_480" || localScope.rfind("Steam_", 0) != 0);
            if (rxGeneric || locGeneric) return true;
        }
        return false;
    }

    void OnDiscoveryPacket(const LanEndpoint& sender, MsgType type, const uint8_t* data, size_t len) override {
        ByteReader r(data, len);
        std::string scope = r.ReadString();

        if (type == MsgType::DiscoveryBeacon || type == MsgType::DiscoveryResponse || type == MsgType::DiscoveryQuery) {
            PeerId pid = r.ReadPeerId();
            if (pid == m_identity.GetLocalPeerId()) return;
            std::string name = r.ReadString();
            LanEndpoint ep = ViaTunnel(sender, r.ReadEndpoint());
            if (!ep.IsValid()) ep = sender;
            if (m_transport.IsLocalHostIp(sender.ipv4)) ep.ipv4 = 0x7F000001;

            uint64_t extSteamId = 0;
            if (r.Remaining() >= 8) {
                extSteamId = r.ReadU64();
            }
            std::string rxCrossplay;
            if (r.Remaining() >= 2) {
                rxCrossplay = r.ReadString();
            }
            if (r.HasError()) return;

            if (!IsCompatibleScope(scope, Scope(), rxCrossplay, CrossplayKey())) {
                LanTrace("disc scope mismatch rx='%s' local='%s' cpk='%s'/'%s' type=%u",
                         scope.c_str(), Scope().c_str(), rxCrossplay.c_str(), CrossplayKey().c_str(), (unsigned)type);
                return;
            }

            auto existing = m_peers.FindByPeerId(pid);
            bool isNewPeer = !existing.has_value();
            // Announce again when the peer's SteamID shows up or changes: its first beacons can go out
            // before its Steam adapter binds the ID, and lobby/handshake paths may have registered it
            // earlier with a placeholder ID without posting PeerDiscovered.
            bool gainedSteamId = existing && extSteamId != 0 && existing->externalId.numericId != extSteamId;

            PeerInfo info;
            if (existing) {
                info = *existing; // Preserve externalId, verified state, pingMs
            } else {
                info.peerId = pid;
                info.machineId = pid.high;
                info.state = PeerTransportState::Discovered;
            }
            info.displayName = name;
            // Hybrid mode deterministic route priority: Physical LAN > Steam Virtual > EOS Virtual.
            if (!existing || !existing->endpoint.IsValid() ||
                EndpointPriority(ep.ipv4) >= EndpointPriority(existing->endpoint.ipv4)) {
                info.endpoint = ep;
            }
            if (extSteamId != 0) {
                info.externalId.platform = ExternalPlatform::Steam;
                info.externalId.numericId = extSteamId;
                info.externalId.stringId = std::to_string(extSteamId);
            }
            m_peers.RegisterOrUpdatePeer(info);

            // A peer another path (lobby/handshake) registered with its real SteamID before the first beacon
            // is neither new nor "gained"; still announce it once so adapters bind it (one-way discovery).
            bool firstAnnounceWithId = false;
            if (extSteamId != 0) {
                std::lock_guard<std::mutex> lock(m_announcedMutex);
                firstAnnounceWithId = m_announced.insert(pid).second;
            }
            LanTrace("disc type=%u pid=%llx new=%d gained=%d firstAnn=%d ext=%llu", (unsigned)type, (unsigned long long)pid.low, isNewPeer, gainedSteamId, firstAnnounceWithId, (unsigned long long)extSteamId);
            if (isNewPeer || gainedSteamId || firstAnnounceWithId) {
                LanEvent ev;
                ev.type = LanEvent::Type::PeerDiscovered;
                ev.peerId = pid;
                m_callbacks.PostEvent(ev);
            }

            // If we received a query, or a beacon from a new peer, send a unicast response back to sender
            if (type == MsgType::DiscoveryQuery || (type == MsgType::DiscoveryBeacon && isNewPeer)) {
                ByteWriter resp;
                resp.WriteString(Scope());
                resp.WritePeerId(m_identity.GetLocalPeerId());
                resp.WriteString(m_identity.GetDisplayName());
                resp.WriteEndpoint(m_transport.GetLocalDataEndpoint());
                uint64_t mySteamId = 0;
                auto myPeer = m_peers.FindByPeerId(m_identity.GetLocalPeerId());
                if (myPeer && myPeer->externalId.platform == ExternalPlatform::Steam) {
                    mySteamId = myPeer->externalId.numericId;
                }
                resp.WriteU64(mySteamId);
                const std::string cpk = CrossplayKey();
                if (!cpk.empty()) resp.WriteString(cpk);
                m_transport.SendDiscoveryResponse(ep.IsValid() ? ep : sender, resp.Data(), resp.Size());
            }
            if (isNewPeer || type == MsgType::DiscoveryQuery) {
                m_lobby.BroadcastHostedLobbies();
            }
            return;
        }

        PeerId pid = r.ReadPeerId();
        if (pid == m_identity.GetLocalPeerId()) return;
        const bool scopeOk = IsCompatibleScope(scope, Scope()) ||
                             (pid.IsValid() && m_peers.FindByPeerId(pid).has_value());
        if (!scopeOk) { LanTrace("disc scope mismatch rx='%s' local='%s' type=%u", scope.c_str(), Scope().c_str(), (unsigned)type); return; }

        if (type == MsgType::LobbyAnnouncement) {
            LobbyRecord rec;
            rec.lobbyId = r.ReadString();
            rec.ownerPeerId = r.ReadPeerId();
            rec.maxMembers = r.ReadU32();
            rec.permission = static_cast<LobbyPermissionLevel>(r.ReadU8());
            rec.joinable = r.ReadBool();
            rec.revision = r.ReadU32();
            rec.hostEndpoint = ViaTunnel(sender, r.ReadEndpoint());
            if (!rec.hostEndpoint.IsValid()) rec.hostEndpoint = sender;
            if (m_transport.IsLocalHostIp(sender.ipv4)) rec.hostEndpoint.ipv4 = 0x7F000001;

            uint32_t attrCount = r.ReadU32();
            if (!r.HasError() && attrCount <= 1000) {
                for (uint32_t i = 0; i < attrCount; ++i) {
                    std::string k = r.ReadString();
                    AttributeValue v = r.ReadAttribute();
                    if (r.HasError()) break;
                    rec.attributes[k] = v;
                }
            }

            uint32_t memberCount = r.ReadU32();
            if (!r.HasError() && memberCount <= 256) {
                for (uint32_t i = 0; i < memberCount; ++i) {
                    LobbyMember m;
                    m.peerId = r.ReadPeerId();
                    m.displayName = r.ReadString();
                    LanEndpoint rawEp = r.ReadEndpoint();
                    if (m.peerId == pid) {
                        m.endpoint = ViaTunnel(sender, rawEp);
                        if (!m.endpoint.IsValid()) m.endpoint = sender;
                        if (m_transport.IsLocalHostIp(sender.ipv4)) m.endpoint.ipv4 = 0x7F000001;
                    } else {
                        m.endpoint = lan_bridge::Incoming(sender, pid, m.peerId, rawEp);
                        if (m.endpoint.IsValid() && m_transport.IsLocalHostIp(m.endpoint.ipv4) && m_transport.IsLocalHostIp(sender.ipv4)) {
                            m.endpoint.ipv4 = 0x7F000001;
                        }
                    }
                    m.isOwner = r.ReadBool();
                    if (r.HasError()) break;
                    rec.members.push_back(m);
                }
            }

            if (!r.HasError()) {
                m_lobby.ImportRemoteLobby(rec);

                // Auto-register lobby owner and members into m_peers for SteamNetworkingSockets / P2P
                uint64_t ownerSteamId = 0;
                auto itOwner = rec.attributes.find("__steam_owner");
                if (itOwner != rec.attributes.end() && !itOwner->second.asString.empty()) {
                    try { ownerSteamId = std::stoull(itOwner->second.asString); } catch (...) {}
                }
                if (ownerSteamId == 0) {
                    auto itOwner2 = rec.attributes.find("OWNINGID");
                    if (itOwner2 != rec.attributes.end() && !itOwner2->second.asString.empty()) {
                        try { ownerSteamId = std::stoull(itOwner2->second.asString); } catch (...) {}
                    }
                }
                if (ownerSteamId != 0 && rec.ownerPeerId.IsValid()) {
                    PeerInfo hostInfo;
                    auto existing = m_peers.FindByPeerId(rec.ownerPeerId);
                    if (existing) hostInfo = *existing;
                    else {
                        hostInfo.peerId = rec.ownerPeerId;
                        hostInfo.machineId = rec.ownerPeerId.high;
                        hostInfo.state = PeerTransportState::Discovered;
                    }
                    hostInfo.endpoint = rec.hostEndpoint;
                    hostInfo.externalId.platform = ExternalPlatform::Steam;
                    hostInfo.externalId.numericId = ownerSteamId;
                    hostInfo.externalId.stringId = std::to_string(ownerSteamId);
                    if (hostInfo.displayName.empty()) {
                        for (const auto& m : rec.members) {
                            if (m.isOwner || m.peerId == rec.ownerPeerId) {
                                hostInfo.displayName = m.displayName;
                                break;
                            }
                        }
                    }
                    m_peers.RegisterOrUpdatePeer(hostInfo);
                }

                // Also register all remote members
                for (const auto& m : rec.members) {
                    if (m.peerId.IsValid() && m.peerId != m_identity.GetLocalPeerId()) {
                        PeerInfo memInfo;
                        auto ex = m_peers.FindByPeerId(m.peerId);
                        if (ex) memInfo = *ex;
                        else {
                            memInfo.peerId = m.peerId;
                            memInfo.machineId = m.peerId.high;
                            memInfo.state = PeerTransportState::Discovered;
                        }
                        if (m.peerId == rec.ownerPeerId && rec.hostEndpoint.IsValid()) memInfo.endpoint = rec.hostEndpoint;
                        else if (m.endpoint.IsValid()) memInfo.endpoint = m.endpoint;
                        else if (!memInfo.endpoint.IsValid()) memInfo.endpoint = rec.hostEndpoint;
                        if (!m.displayName.empty()) memInfo.displayName = m.displayName;
                        memInfo.externalId.platform = ExternalPlatform::Steam;
                        if (memInfo.externalId.numericId == 0) {
                            // R1 / P1.a: Forbid peerId.low as SteamID fallback. Request presence if endpoint valid.
                            if (memInfo.endpoint.IsValid()) {
                                ByteWriter q;
                                q.WriteString(Scope());
                                q.WritePeerId(m_identity.GetLocalPeerId());
                                q.WriteString(m_identity.GetDisplayName());
                                q.WriteEndpoint(m_transport.GetLocalDataEndpoint());
                                m_transport.SendDiscoveryPacket(MsgType::DiscoveryQuery, memInfo.endpoint, q.Data(), q.Size());
                            }
                        }
                        m_peers.RegisterOrUpdatePeer(memInfo);
                    }
                }
            }
        } else if (type == MsgType::LobbyQuery) {
            auto all = m_lobby.GetAllKnownLobbies();
            for (const auto& lob : all) {
                if (lob.ownerPeerId == m_identity.GetLocalPeerId()) {
                    ByteWriter w;
                    w.WriteString(Scope());
                    w.WritePeerId(m_identity.GetLocalPeerId());
                    w.WriteString(lob.lobbyId);
                    w.WritePeerId(lob.ownerPeerId);
                    w.WriteU32(lob.maxMembers);
                    w.WriteU8(static_cast<uint8_t>(lob.permission));
                    w.WriteBool(lob.joinable);
                    w.WriteU32(lob.revision);
                    w.WriteEndpoint(m_transport.GetLocalDataEndpoint());

                    w.WriteU32(static_cast<uint32_t>(lob.attributes.size()));
                    for (const auto& [k, v] : lob.attributes) {
                        w.WriteString(k);
                        w.WriteAttribute(v);
                    }

                    w.WriteU32(static_cast<uint32_t>(lob.members.size()));
                    for (const auto& m : lob.members) {
                        w.WritePeerId(m.peerId);
                        w.WriteString(m.displayName);
                        w.WriteEndpoint(lan_bridge::Outgoing(m.endpoint));
                        w.WriteBool(m.isOwner);
                    }

                    m_transport.SendDiscoveryPacket(MsgType::LobbyAnnouncement, sender, w.Data(), w.Size());
                }
            }
        } else if (type == MsgType::LobbyJoinReq) {
            std::string lobbyId = r.ReadString();
            PeerId clientPid = r.ReadPeerId();
            std::string clientName = r.ReadString();
            LanEndpoint clientEp = ViaTunnel(sender, r.ReadEndpoint());
            uint64_t clientSteamId = 0;
            if (r.Remaining() >= 8) clientSteamId = r.ReadU64();
            if (r.HasError()) return;

            LanEndpoint replyEp = clientEp.IsValid() ? clientEp : sender;
            if (m_transport.IsLocalHostIp(sender.ipv4)) replyEp.ipv4 = 0x7F000001;

            auto lobOpt = m_lobby.GetLobby(lobbyId);
            if (!lobOpt || !m_lobby.IsHosting(lobbyId)) {
                ByteWriter resp;
                resp.WriteString(Scope());
                resp.WritePeerId(m_identity.GetLocalPeerId());
                resp.WriteString(lobbyId);
                resp.WriteU8(3); // DoesNotExist
                m_transport.SendDiscoveryPacket(MsgType::LobbyJoinResp, replyEp, resp.Data(), resp.Size());
                return;
            }

            if (!lobOpt->joinable) {
                // Auto-enable joinable on LAN so players are never rejected with 'NotJoinable'
                m_lobby.SetJoinable(lobbyId, true);
            }

            if (lobOpt->AvailableSlots() == 0) {
                // Auto-expand lobby slots on LAN so players are never rejected with 'Session Full'
                m_lobby.SetMaxMembers(lobbyId, (uint32_t)(lobOpt->members.size() + 5));
            }

            // Accept and register client peer
            PeerInfo clientInfo;
            auto existing = m_peers.FindByPeerId(clientPid);
            if (existing) {
                clientInfo = *existing;
            } else {
                clientInfo.peerId = clientPid;
                clientInfo.machineId = clientPid.high;
                clientInfo.state = PeerTransportState::Connected;
            }
            clientInfo.displayName = clientName;
            clientInfo.endpoint = replyEp;
            if (clientSteamId != 0) {
                clientInfo.externalId.platform = ExternalPlatform::Steam;
                clientInfo.externalId.numericId = clientSteamId;
                clientInfo.externalId.stringId = std::to_string(clientSteamId);
            }
            m_peers.RegisterOrUpdatePeer(clientInfo);

            m_lobby.AddRemoteMember(lobbyId, clientPid, clientName, replyEp);

            auto updatedLob = m_lobby.GetLobby(lobbyId);
            if (!updatedLob) return;

            ByteWriter resp;
            resp.WriteString(Scope());
            resp.WritePeerId(m_identity.GetLocalPeerId());
            resp.WriteString(lobbyId);
            resp.WriteU8(0); // Success

            resp.WritePeerId(updatedLob->ownerPeerId);
            resp.WriteU32(updatedLob->maxMembers);
            resp.WriteU8(static_cast<uint8_t>(updatedLob->permission));
            resp.WriteBool(updatedLob->joinable);
            resp.WriteU32(updatedLob->revision);
            resp.WriteEndpoint(m_transport.GetLocalDataEndpoint());

            resp.WriteU32(static_cast<uint32_t>(updatedLob->attributes.size()));
            for (const auto& [k, v] : updatedLob->attributes) {
                resp.WriteString(k);
                resp.WriteAttribute(v);
            }

            resp.WriteU32(static_cast<uint32_t>(updatedLob->members.size()));
            for (const auto& m : updatedLob->members) {
                resp.WritePeerId(m.peerId);
                resp.WriteString(m.displayName);
                resp.WriteEndpoint(lan_bridge::Outgoing(m.endpoint));
                resp.WriteBool(m.isOwner);
            }

            m_transport.SendDiscoveryPacket(MsgType::LobbyJoinResp, replyEp, resp.Data(), resp.Size());
            m_lobby.BroadcastLobbyState(*updatedLob);
        } else if (type == MsgType::LobbyJoinResp) {
            std::string lobbyId = r.ReadString();
            uint8_t status = r.ReadU8();

            LanEvent ev;
            ev.type = LanEvent::Type::LobbyJoinResult;
            ev.lobbyId = lobbyId;
            ev.peerId = pid;
            ev.success = (status == 0);
            ev.joinResponseCode = status;

            if (status == 0 && !r.HasError()) {
                LobbyRecord rec;
                rec.lobbyId = lobbyId;
                rec.ownerPeerId = r.ReadPeerId();
                rec.maxMembers = r.ReadU32();
                rec.permission = static_cast<LobbyPermissionLevel>(r.ReadU8());
                rec.joinable = r.ReadBool();
                rec.revision = r.ReadU32();
                rec.hostEndpoint = ViaTunnel(sender, r.ReadEndpoint());
                if (!rec.hostEndpoint.IsValid()) rec.hostEndpoint = sender;
                if (m_transport.IsLocalHostIp(sender.ipv4)) rec.hostEndpoint.ipv4 = 0x7F000001;

                uint32_t attrCount = r.ReadU32();
                if (!r.HasError() && attrCount <= 1000) {
                    for (uint32_t i = 0; i < attrCount; ++i) {
                        std::string k = r.ReadString();
                        AttributeValue v = r.ReadAttribute();
                        if (r.HasError()) break;
                        rec.attributes[k] = v;
                    }
                }

                uint32_t memberCount = r.ReadU32();
                if (!r.HasError() && memberCount <= 256) {
                    for (uint32_t i = 0; i < memberCount; ++i) {
                        LobbyMember m;
                        m.peerId = r.ReadPeerId();
                        m.displayName = r.ReadString();
                        LanEndpoint rawEp = r.ReadEndpoint();
                        if (m.peerId == pid) {
                            m.endpoint = ViaTunnel(sender, rawEp);
                            if (!m.endpoint.IsValid()) m.endpoint = sender;
                            if (m_transport.IsLocalHostIp(sender.ipv4)) m.endpoint.ipv4 = 0x7F000001;
                        } else {
                            m.endpoint = lan_bridge::Incoming(sender, pid, m.peerId, rawEp);
                            if (m.endpoint.IsValid() && m_transport.IsLocalHostIp(m.endpoint.ipv4) && m_transport.IsLocalHostIp(sender.ipv4)) {
                                m.endpoint.ipv4 = 0x7F000001;
                            }
                        }
                        m.isOwner = r.ReadBool();
                        if (r.HasError()) break;
                        rec.members.push_back(m);
                    }
                }

                if (!r.HasError()) {
                    m_lobby.ImportRemoteLobby(rec);
                }
            }

            m_callbacks.PostEvent(ev);
        } else if (type == MsgType::LobbyLeaveReq) {
            std::string lobbyId = r.ReadString();
            PeerId leavingPid = r.ReadPeerId();
            if (m_lobby.IsHosting(lobbyId)) {
                m_lobby.RemoveRemoteMember(lobbyId, leavingPid);
            }
        }
    }

    void SetChannelHandler(uint8_t channel, ILanCore::ChannelHandler handler) {
        std::lock_guard<std::mutex> lock(m_channelMutex);
        m_channelHandlers[channel] = handler ? std::make_shared<ILanCore::ChannelHandler>(std::move(handler)) : nullptr;
    }

    void OnPeerActivity(const PeerId& peerId) override {
        m_peers.TouchPeer(peerId);
    }

    void OnInboundData(const InboundPacket& packet) override {
        m_peers.TouchPeer(packet.senderPeerId);
        std::shared_ptr<ILanCore::ChannelHandler> direct;
        {
            std::lock_guard<std::mutex> lock(m_channelMutex);
            direct = m_channelHandlers[packet.channel];
        }
        if (direct) {
            (*direct)(packet.senderPeerId, packet.payload.data(), packet.payload.size());
            return;
        }
        LanEvent ev;
        ev.type = LanEvent::Type::DataPacketReceived;
        ev.peerId = packet.senderPeerId;
        ev.channel = packet.channel;
        ev.payload = packet.payload;
        m_callbacks.PostEvent(ev);
    }

    void OnPeerTimeout(const PeerId& peerId, const LanEndpoint& endpoint) override {
        m_transport.ResetPeerState(peerId);

        LanEvent ev;
        ev.type = LanEvent::Type::PeerLost;
        ev.peerId = peerId;
        m_callbacks.PostEvent(ev);
    }

private:
    LanTransport& m_transport;
    ILocalIdentityService& m_identity;
    IPeerRegistry& m_peers;
    LobbyServiceImpl& m_lobby;
    ICallbackDispatcher& m_callbacks;
    std::string m_appScope;
    std::string m_crossplayKey;
    mutable std::mutex m_scopeMutex;
    std::mutex m_announcedMutex;
    std::set<PeerId> m_announced;   // peers announced (PeerDiscovered posted) with a known external ID
    std::mutex m_channelMutex;
    std::shared_ptr<ILanCore::ChannelHandler> m_channelHandlers[256]; // SetChannelHandler, by channel
};

// =============================================================================
// LanCore Facade Implementation
// =============================================================================
class LanCoreImpl : public ILanCore {
public:
    LanCoreImpl()
        : m_identity(),
          m_peers(),
          m_callbacks(),
          m_transport(),
          m_lobby(m_identity, m_callbacks, &m_transport, &m_peers),
          m_session(m_identity),
          m_matchmaking(m_lobby, &m_transport, &m_identity),
          m_relay(m_transport, m_peers),
          m_discovery(m_transport, m_identity, m_peers, m_lobby, m_callbacks) {}

    void SetAppScope(std::string_view appScope) override {
        m_lobby.SetAppScope(appScope);
        m_matchmaking.SetAppScope(appScope);
        m_discovery.SetAppScope(appScope);
    }

    void SetCrossplayKey(std::string_view key) override {
        m_discovery.SetCrossplayKey(key);
    }

    bool Initialize(std::string_view appScope, uint16_t discoveryPort) override {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_initialized) return true;
        m_lobby.SetAppScope(appScope);
        m_lobby.SetPeers(&m_peers);
        m_matchmaking.SetAppScope(appScope);
        m_matchmaking.SetIdentity(&m_identity);
        m_transport.SetPeerAdmissionFilter([this](const PeerId& pid) -> bool {
            return m_peers.FindByPeerId(pid).has_value();
        });
        m_transport.SetPeerEndpointValidator([this](const PeerId& pid, const LanEndpoint& ep) -> bool {
            auto pInfo = m_peers.FindByPeerId(pid);
            return pInfo.has_value() && pInfo->endpoint == ep;
        });
        m_initialized = m_discovery.Start(appScope, discoveryPort);
        if (!m_initialized) {
            return false;
        }

        // Configure custom broadcast destinations (VPN / ZeroTier / Tailscale)
        char exePath[MAX_PATH] = {0};
        GetModuleFileNameA(NULL, exePath, MAX_PATH);
        std::string exeDir(exePath);
        size_t lastSlash = exeDir.find_last_of("\\/");
        if (lastSlash != std::string::npos) exeDir = exeDir.substr(0, lastSlash + 1);

        std::vector<std::string> iniCandidates = {
            exeDir + "ReFix.ini",
            exeDir + "..\\ReFix.ini",
            exeDir + "..\\..\\ReFix.ini",
            exeDir + "..\\..\\..\\ReFix.ini"
        };
        char cbBuf[1024] = {0};
        for (const auto& cand : iniCandidates) {
            if (GetFileAttributesA(cand.c_str()) != INVALID_FILE_ATTRIBUTES) {
                GetPrivateProfileStringA("Network", "CustomBroadcasts", "", cbBuf, sizeof(cbBuf), cand.c_str());
                if (!cbBuf[0]) {
                    GetPrivateProfileStringA("Unreal.Networking", "CustomBroadcasts", "", cbBuf, sizeof(cbBuf), cand.c_str());
                }
                if (cbBuf[0]) break;
            }
        }
        std::string rawBroadcasts = cbBuf;
        if (rawBroadcasts.empty()) {
            std::vector<std::string> cbFiles = {
                exeDir + "steam_settings\\custom_broadcasts.txt",
                exeDir + "..\\steam_settings\\custom_broadcasts.txt",
                exeDir + "..\\..\\steam_settings\\custom_broadcasts.txt"
            };
            for (const auto& cbf : cbFiles) {
                FILE* f = fopen(cbf.c_str(), "r");
                if (f) {
                    char lineBuf[256];
                    while (fgets(lineBuf, sizeof(lineBuf), f)) {
                        std::string l(lineBuf);
                        while (!l.empty() && (l.back() == '\r' || l.back() == '\n' || l.back() == ' ')) l.pop_back();
                        if (!l.empty()) {
                            if (!rawBroadcasts.empty()) rawBroadcasts += ",";
                            rawBroadcasts += l;
                        }
                    }
                    fclose(f);
                    break;
                }
            }
        }

        if (!rawBroadcasts.empty()) {
            std::vector<LanEndpoint> customEndpoints;
            size_t start = 0;
            while (start < rawBroadcasts.size()) {
                size_t end = rawBroadcasts.find_first_of(",;\r\n", start);
                if (end == std::string::npos) end = rawBroadcasts.size();
                std::string token = rawBroadcasts.substr(start, end - start);
                start = end + 1;

                size_t first = token.find_first_not_of(" \t");
                if (first == std::string::npos) continue;
                size_t last = token.find_last_not_of(" \t");
                token = token.substr(first, (last - first + 1));
                if (token.empty()) continue;

                LanEndpoint ep;
                bool validTarget = false;
                if (token.find(':') != std::string::npos) {
                    ep = LanEndpoint::Parse(token);
                    validTarget = ep.IsValid();
                } else {
                    in_addr parsed{};
                    if (inet_pton(AF_INET, token.c_str(), &parsed) == 1) {
                        ep.ipv4 = ntohl(parsed.s_addr);
                        ep.port = 0; // Leave 0 so BroadcastDiscoveryPacket sweeps fallback ports.
                        validTarget = (ep.ipv4 != 0);
                    }
                }
                if (validTarget) {
                    customEndpoints.push_back(ep);
                    LanFirewall::Get().AddAllowedIp(ep.ipv4);
                }
            }
            if (!customEndpoints.empty()) {
                m_transport.SetCustomBroadcasts(customEndpoints);
            }
        }

        m_lastAnnounce = std::chrono::steady_clock::now();
        m_discovery.AnnouncePresence();
        return m_initialized;
    }

    void Shutdown() override {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_initialized) return;
        m_discovery.Stop();
        m_initialized = false;
    }

    void Tick() override {
        // Hosts may drive Tick from several threads (game RunCallbacks + an idle pump): never run it twice at once.
        std::unique_lock<std::mutex> tickLock(m_tickMutex, std::try_to_lock);
        if (!tickLock.owns_lock()) return;
        auto now = std::chrono::steady_clock::now();
        // Periodic heartbeat beacon every 2.0s
        if (std::chrono::duration_cast<std::chrono::milliseconds>(now - m_lastAnnounce).count() > 2000) {
            m_lastAnnounce = now;
            m_discovery.AnnouncePresence();
            m_lobby.BroadcastHostedLobbies();
        }

        // The local peer is never "heard from" on the wire (own beacons are dropped), so without a refresh it
        // aged out after 12s and beacons went out with no SteamID: peers that start later never learn it.
        if (auto self = m_peers.FindByPeerId(m_identity.GetLocalPeerId())) {
            m_peers.BindExternalId(self->peerId, self->externalId);
        }

        // Live peers stay fresh through beacons and OnPeerActivity (data, ACKs). Lobby members are not touched
        // here: a crashed player would otherwise never time out and stay in every lobby as a ghost.
        // Prune stale peers inactive > 60s and reset transport state
        auto pruned = m_peers.PruneStalePeers(std::chrono::milliseconds(60000));
        for (const auto& pid : pruned) {
            m_transport.ResetPeerState(pid);
        }

        // Pump event queue
        m_callbacks.DispatchPending(50);
    }

    ILocalIdentityService& Identity() override { return m_identity; }
    IPeerRegistry& Peers() override { return m_peers; }
    IDiscoveryService& Discovery() override { return m_discovery; }
    ILobbyService& Lobby() override { return m_lobby; }
    ISessionService& Session() override { return m_session; }
    IMatchmakingService& Matchmaking() override { return m_matchmaking; }
    ICallbackDispatcher& Callbacks() override { return m_callbacks; }
    ILocalRelayService& Relay() override { return m_relay; }
    LanTransport& Transport() override { return m_transport; }
    void SetChannelHandler(uint8_t channel, ChannelHandler handler) override {
        m_discovery.SetChannelHandler(channel, std::move(handler));
    }

private:
    std::mutex m_tickMutex;
    std::mutex m_mutex;
    bool m_initialized = false;
    std::chrono::steady_clock::time_point m_lastAnnounce;

    LocalIdentityServiceImpl m_identity;
    PeerRegistryImpl m_peers;
    CallbackDispatcherImpl m_callbacks;
    LobbyServiceImpl m_lobby;
    SessionServiceImpl m_session;
    MatchmakingServiceImpl m_matchmaking;
    LanTransport m_transport;
    LocalRelayServiceImpl m_relay;
    DiscoveryServiceImpl m_discovery;
};

ILanCore& ILanCore::Get() {
    static LanCoreImpl s_instance;
    return s_instance;
}

} // namespace refix::lan
