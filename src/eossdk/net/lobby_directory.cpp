#include "lobby_directory.h"
#include <cstdlib>
#include "../core/refix_config.h"
#include "../core/refix_log.h"
#include "../core/refix_hash.h"
#include "../core/eos_identity.h"
#include <chrono>
#include <mutex>
#include <unordered_set>

namespace refix {
namespace {

// 'RFX3' - datagrams that do not start with this are not ours and are dropped
// before anything else is parsed.
const uint32_t kMagic = 0x33584652u;

enum MsgType : uint8_t {
    MSG_ANNOUNCE   = 1,   // host -> everyone: here is a lobby I own
    MSG_WITHDRAW   = 2,   // host -> everyone: that lobby is gone
    MSG_QUERY      = 3,   // searcher -> everyone: please re-announce
    MSG_JOIN_REQ   = 4,   // client -> host
    MSG_JOIN_RSP   = 5,   // host -> client
    MSG_LEAVE      = 6,   // client -> host
    MSG_UPDATE     = 7,   // host -> members: authoritative new state
    MSG_KICK       = 8,   // host -> client
    MSG_INVITE     = 9,   // member -> target
    MSG_P2P        = 10,  // peer -> peer, game traffic
};

// How long a lobby stays in the cache after its last advertisement. Long enough
// to survive a dropped datagram, short enough that a closed lobby disappears
// from the browser promptly.
const uint64_t kLobbyTtlMs      = 12000;
const uint64_t kAnnounceEveryMs = 2000;
const uint64_t kSteamListEveryMs = 1500;

uint64_t NowMillis() {
    using namespace std::chrono;
    return (uint64_t)duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

std::string NewLobbyId(const std::string& ownerPuid) {
    // Unique without a coordinator, and stable enough to log: owner + time.
    char buf[128];
    snprintf(buf, sizeof(buf), "%s|%llu|%lu", ownerPuid.c_str(),
             (unsigned long long)NowMillis(), (unsigned long)GetCurrentProcessId());
    return "rfx" + DerivedId(buf, 12);
}

uint64_t DeterministicOverlayLobbyId(const std::string& lobbyId) {
    if (lobbyId.empty()) return 0;
    uint64_t h = 0xCBF29CE484222325ULL;
    for (char c : lobbyId) {
        h ^= static_cast<uint8_t>(c);
        h *= 0x100000001B3ULL;
    }
    h ^= (h >> 33); h *= 0xFF51AFD7ED558CCDULL;
    h ^= (h >> 33); h *= 0xC4CEB9FE1A85EC53ULL;
    h ^= (h >> 33);
    uint32_t accountId = static_cast<uint32_t>(h ^ (h >> 32));
    if (accountId == 0) accountId = 1;
    return (1ULL << 56) | (8ULL << 52) | (0x40000ULL << 32) | static_cast<uint64_t>(accountId);
}

void PushExternalOverlayLobbyState(uint64_t lobbyId, uint32_t members, uint32_t maxMembers, bool joinable) {
    typedef void (*fn_SetExternalLobbyState)(uint64_t, uint32_t, uint32_t, bool);
    static fn_SetExternalLobbyState pfn = nullptr;
    if (!pfn) {
        HMODULE mod = GetModuleHandleA("steam_api64.dll");
        if (!mod) mod = GetModuleHandleA("steam_api.dll");
        if (mod) pfn = (fn_SetExternalLobbyState)GetProcAddress(mod, "ReFix_SetExternalLobbyState");
    }
    if (pfn) pfn(lobbyId, members, maxMembers, joinable);
}

} // namespace

LobbyDirectory& LobbyDirectory::Get() { static LobbyDirectory d; return d; }

void LobbyDirectory::SyncOverlayLobby() const {
    uint64_t lobbyId = 0;
    uint32_t members = 0;
    uint32_t maxMembers = 0;
    bool joinable = false;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        const LobbyRecord* active = nullptr;
        if (!m_hosted.empty()) {
            active = &m_hosted.begin()->second;
        } else if (!m_localPuid.empty()) {
            for (const auto& kv : m_known) {
                if (kv.second.FindMember(m_localPuid) != nullptr) {
                    active = &kv.second;
                    break;
                }
            }
        }
        if (active && !active->LobbyId.empty()) {
            lobbyId = DeterministicOverlayLobbyId(active->LobbyId);
            members = (uint32_t)(std::max<size_t>)(1, active->Members.size());
            maxMembers = active->MaxMembers;
            joinable = active->Permission != EOS_ELobbyPermissionLevel::EOS_LPL_INVITEONLY &&
                       (active->MaxMembers == 0 || active->AvailableSlots() > 0);
        }
    }
    PushExternalOverlayLobbyState(lobbyId, members, maxMembers, joinable);
}

void LobbyDirectory::BeginMessage(Writer& w, uint8_t type) const {
    w.U32(kMagic);
    w.U8(type);
    w.Str(m_scope);
}

void LobbyDirectory::SetLocalPuid(const std::string& puid) {
    std::string name;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_localPuid = puid;
        name = m_localName;
    }
    SteamBackend::Get().SetLocalIdentity(puid, name);
}

void LobbyDirectory::SetLocalName(const std::string& name) {
    std::string puid;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_localName = name;
        puid = m_localPuid;
    }
    SteamBackend::Get().SetLocalIdentity(puid, name);
}

// Prefer the non-loopback sender endpoint when the advertised HostAddress is missing, loopback, or on another /16 subnet.
static Endpoint ResolveReachableHostAddress(const Endpoint& advertised, const Endpoint& fromUdp) {
    if (!fromUdp.Valid()) return advertised;
    if (!advertised.Valid()) return fromUdp;
    const uint32_t fromHost = _byteswap_ulong(fromUdp.Ipv4);
    if ((fromHost >> 24) == 127) return advertised;
    const uint32_t advHost = _byteswap_ulong(advertised.Ipv4);
    if ((advHost >> 24) == 127 || (advHost & 0xFFFF0000u) != (fromHost & 0xFFFF0000u)) {
        return fromUdp;
    }
    return advertised;
}

// Preserve verified UDP flags when Steam or announcements merge peer info.
static void MergePeer(PeerRef& slot, const PeerRef& peer) {
    if (peer.SteamId) slot.SteamId = peer.SteamId;
    if (peer.Udp.Valid()) {
        if (!(slot.Udp == peer.Udp)) {
            slot.Udp = peer.Udp;
            slot.UdpVerified = peer.UdpVerified;
        } else if (peer.UdpVerified) {
            slot.UdpVerified = true;
        }
    }
}

// The first packet of each game connection is the one worth seeing in the log: which route it
// took, or that the peer had no known address at all.
static bool FirstP2PFor(const std::string& key) {
    static std::mutex s_mutex;
    static std::unordered_set<std::string> s_seen;
    std::lock_guard<std::mutex> lock(s_mutex);
    return s_seen.insert(key).second;
}

bool LobbyDirectory::SendToPeer(const PeerRef& to, const void* data, size_t len) {
    // Only prefer UDP when packet reachability was verified or Steam is unavailable.
    const bool steamAvail = to.SteamId && SteamBackend::Get().Available();
    if (to.Udp.Valid() && (to.UdpVerified || !steamAvail)) {
        if (Transport::Get().SendTo(to.Udp, data, len)) return true;
    }
    if (steamAvail && SteamBackend::Get().SendTo(to.SteamId, data, len)) {
        return true;
    }
    return to.Udp.Valid() && !to.UdpVerified && Transport::Get().SendTo(to.Udp, data, len);
}

void LobbyDirectory::EnsureSteam() {
    static std::mutex s_steamInitMutex;
    std::lock_guard<std::mutex> initLock(s_steamInitMutex);
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_steamInstalled) return;
    }
    if (!SteamBackend::Get().Start()) return;
    std::string puid, name;
    bool shouldInstall = false;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_steamInstalled) {
            m_steamInstalled = true;
            shouldInstall = true;
            puid = m_localPuid;
            name = m_localName;
        }
    }
    if (shouldInstall) {
        InstallSteamEvents();
        SteamBackend::Get().SetEosScope(m_scope);
        SteamBackend::Get().SetLocalIdentity(puid, name);
        RFLOG(Net, "Steam backend attached: WAN discovery, invites and relay are available");
    }
}

void LobbyDirectory::InstallSteamEvents() {
    auto& steam = SteamBackend::Get();

    steam.OnMessage = [this](uint64_t fromSteamId, const uint8_t* data, size_t len) {
        PeerRef peer;
        peer.SteamId = fromSteamId;
        OnDatagram(peer, data, len);
    };

    steam.OnLobbyDiscovered = [this](const LobbyRecord& record) {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_hosted.count(record.LobbyId)) return;
        LobbyRecord copy = record;
        // Must use the same clock as the TTL sweep in MaintenanceLoop (NowMillis): NowMs() counts
        // from process start, so the sweep saw an age of "uptime" ms and dropped every
        // Steam-mirrored lobby within 250 ms of discovery.
        copy.LastSeenMs = NowMillis();
        copy.DiscoveredViaSteam = true;
        auto prev = m_known.find(copy.LobbyId);
        if (prev != m_known.end()) {
            copy.DiscoveredViaLan = prev->second.DiscoveredViaLan;
            if (!copy.HostAddress.Valid() && prev->second.HostAddress.Valid())
                copy.HostAddress = prev->second.HostAddress;
        }
        for (const auto& m : copy.Members)
            if (m.SteamId || m.Address.Valid()) {
                PeerRef p; p.Udp = m.Address; p.SteamId = m.SteamId;
                MergePeer(m_addresses[m.Puid], p);
            }
        if (copy.OwnerSteamId || copy.HostAddress.Valid()) {
            PeerRef p; p.Udp = copy.HostAddress; p.SteamId = copy.OwnerSteamId;
            MergePeer(m_addresses[copy.OwnerPuid], p);
        }
        m_known[copy.LobbyId] = copy;
    };

    // A player entered or left the Steam lobby carrying one of our lobbies.
    // Steam's membership is authoritative for the WAN path, so mirror it.
    steam.OnMemberChanged = [this](const std::string& lobbyId, uint64_t steamId,
                                   const std::string& puid, const std::string& name, bool joined) {
        if (puid.empty() && joined) return;          // member data not replicated yet
        LobbyRecord updated;
        bool changed = false;
        std::string who = puid;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            auto it = m_hosted.find(lobbyId);
            if (it == m_hosted.end()) return;
            auto& members = it->second.Members;
            if (joined) {
                if (it->second.FindMember(puid)) return;
                if (it->second.AvailableSlots() == 0) return;
                LobbyMember m;
                m.Puid        = puid;
                m.DisplayName = name;
                m.SteamId     = steamId;
                members.push_back(m);
                PeerRef p; p.SteamId = steamId;
                MergePeer(m_addresses[puid], p);
                changed = true;
            } else {
                for (size_t i = 0; i < members.size(); i++) {
                    if (members[i].SteamId == steamId || (!puid.empty() && members[i].Puid == puid)) {
                        who = members[i].Puid;
                        members.erase(members.begin() + i);
                        changed = true;
                        break;
                    }
                }
            }
            if (!changed) return;
            it->second.Revision++;
            updated = it->second;
        }
        RFLOG(Lobby, "%s %s lobby %s over Steam", who.c_str(), joined ? "joined" : "left", lobbyId.c_str());
        PublishUpdate(updated);
        SyncOverlayLobby();
        if (m_events.OnMemberChanged)
            m_events.OnMemberChanged(updated, who, joined ? MemberChange::Joined : MemberChange::Left);
    };

    steam.OnInviteReceived = [this](const std::string& lobbyId, uint64_t fromSteamId) {
        std::string fromId = std::to_string(fromSteamId);
        std::string fromPuid = fromSteamId
            ? Identity::Get().RememberExternalAccount(fromId, EAT::EOS_EAT_STEAM,
                                                      SteamBackend::Get().PersonaNameFor(fromSteamId)).Puid
            : std::string();
        std::string invId = "steam:" + (lobbyId.empty() ? std::string("unknown") : lobbyId) + ":" + fromId;
        if (!lobbyId.empty()) RememberInvite(invId, lobbyId);
        if (m_events.OnInviteReceived && !lobbyId.empty())
            m_events.OnInviteReceived(lobbyId, fromPuid, invId);
    };

    steam.OnJoinRequested = [this](const std::string& lobbyId, uint64_t fromSteamId) {
        std::string fromId = std::to_string(fromSteamId);
        std::string fromPuid = fromSteamId
            ? Identity::Get().RememberExternalAccount(fromId, EAT::EOS_EAT_STEAM,
                                                      SteamBackend::Get().PersonaNameFor(fromSteamId)).Puid
            : std::string();
        if (m_events.OnInviteAccepted && !lobbyId.empty())
            m_events.OnInviteAccepted(lobbyId, fromPuid);
    };
    steam.IsLobbyKnown = [this](const std::string& lobbyId) {
        LobbyRecord rec;
        return Get(lobbyId, rec);
    };
}

bool LobbyDirectory::Start(const std::string& scope) {
    if (m_running) return true;
    m_scope = scope;
    if (!Transport::Get().Start()) {
        RFLOG(Net, "LobbyDirectory: transport unavailable; online play is disabled");
        return false;
    }
    Transport::Get().SetHandler([this](const Endpoint& from, const uint8_t* d, size_t n) {
        PeerRef peer;
        peer.Udp = from;
        peer.UdpVerified = true;
        OnDatagram(peer, d, n);
    });

    // The Steam backend is what makes play work beyond the local subnet. It is
    // brought up lazily because the title has usually not called SteamAPI_Init
    // yet at this point; its absence is not an error, LAN play carries on.
    EnsureSteam();
    m_running = true;
    m_maintenance = std::thread(&LobbyDirectory::MaintenanceLoop, this);
    RFLOG(Net, "LobbyDirectory up for scope '%s' at %s",
          m_scope.c_str(), Transport::Get().LocalEndpoint().ToString().c_str());
    return true;
}

void LobbyDirectory::Stop() {
    if (!m_running) return;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        for (auto& kv : m_hosted) {
            Writer w;
            BeginMessage(w, MSG_WITHDRAW);
            w.Str(kv.first);
            Transport::Get().SendToGroup(w.Data().data(), w.Size());
        }
        m_hosted.clear();
    }
    m_running = false;
    if (m_maintenance.joinable()) m_maintenance.join();
    Transport::Get().Stop();
    PushExternalOverlayLobbyState(0, 0, 0, false);
}

// ---------------------------------------------------------------------------
// Host side
// ---------------------------------------------------------------------------
std::string LobbyDirectory::CreateLobby(LobbyRecord record) {
    EnsureSteam();
    if (record.LobbyId.empty()) record.LobbyId = NewLobbyId(record.OwnerPuid);
    record.HostAddress  = Transport::Get().LocalEndpoint();
    if (SteamBackend::Get().Available()) {
        if (uint64_t sid = SteamBackend::Get().LocalSteamId()) record.OwnerSteamId = sid;
    }
    record.Revision     = 1;
    record.LastSeenMs   = NowMillis();

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_hosted[record.LobbyId] = record;
    }
    RFLOG(Lobby, "hosting lobby %s owner=%s bucket='%s' maxMembers=%u members=%zu",
          record.LobbyId.c_str(), record.OwnerPuid.c_str(), record.BucketId.c_str(),
          record.MaxMembers, record.Members.size());
    Announce(record);
    SteamBackend::Get().PublishLobby(record);
    SyncOverlayLobby();
    return record.LobbyId;
}

bool LobbyDirectory::UpdateLobby(const LobbyRecord& record) {
    LobbyRecord updated;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_hosted.find(record.LobbyId);
        if (it == m_hosted.end()) return false;
        updated = record;
        updated.HostAddress = Transport::Get().LocalEndpoint();
        updated.Revision    = it->second.Revision + 1;
        updated.LastSeenMs  = NowMillis();
        it->second = updated;
    }
    PublishUpdate(updated);
    SteamBackend::Get().PublishLobby(updated);
    SyncOverlayLobby();
    return true;
}

bool LobbyDirectory::DestroyLobby(const std::string& lobbyId) {
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_hosted.erase(lobbyId)) return false;
        m_known.erase(lobbyId);
    }
    Writer w;
    BeginMessage(w, MSG_WITHDRAW);
    w.Str(lobbyId);
    Transport::Get().SendToGroup(w.Data().data(), w.Size());
    SteamBackend::Get().WithdrawLobby(lobbyId);
    SyncOverlayLobby();
    RFLOG(Lobby, "destroyed lobby %s", lobbyId.c_str());
    return true;
}

bool LobbyDirectory::KickMember(const std::string& lobbyId, const std::string& puid) {
    LobbyRecord updated;
    PeerRef victim;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_hosted.find(lobbyId);
        if (it == m_hosted.end()) return false;
        auto& members = it->second.Members;
        bool found = false;
        for (size_t i = 0; i < members.size(); i++) {
            if (members[i].Puid == puid) {
                victim.Udp = members[i].Address;
                victim.SteamId = members[i].SteamId;
                members.erase(members.begin() + i);
                found = true;
                break;
            }
        }
        if (!found) return false;
        it->second.Revision++;
        updated = it->second;
    }
    Writer w;
    BeginMessage(w, MSG_KICK);
    w.Str(lobbyId);
    w.Str(puid);
    if (victim.Valid()) SendToPeer(victim, w.Data().data(), w.Size());
    PublishUpdate(updated);
    if (m_events.OnMemberChanged) m_events.OnMemberChanged(updated, puid, MemberChange::Kicked);
    return true;
}

bool LobbyDirectory::PromoteMember(const std::string& lobbyId, const std::string& puid) {
    LobbyRecord updated;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_hosted.find(lobbyId);
        if (it == m_hosted.end()) return false;
        if (!it->second.FindMember(puid)) return false;
        it->second.OwnerPuid = puid;
        for (auto& m : it->second.Members) m.IsOwner = (m.Puid == puid);
        it->second.Revision++;
        updated = it->second;
    }
    PublishUpdate(updated);
    if (m_events.OnMemberChanged) m_events.OnMemberChanged(updated, puid, MemberChange::Promoted);
    return true;
}

// ---------------------------------------------------------------------------
// Client side
// ---------------------------------------------------------------------------
void LobbyDirectory::RequestSearch() {
    EnsureSteam();
    Writer w;
    BeginMessage(w, MSG_QUERY);
    Transport::Get().SendToGroup(w.Data().data(), w.Size());
    SteamBackend::Get().RequestList();
}

std::vector<LobbyRecord> LobbyDirectory::Snapshot() const {
    std::vector<LobbyRecord> out;
    std::lock_guard<std::mutex> lock(m_mutex);
    out.reserve(m_hosted.size() + m_known.size());
    for (const auto& kv : m_hosted) out.push_back(kv.second);
    for (const auto& kv : m_known)  if (!m_hosted.count(kv.first)) out.push_back(kv.second);
    return out;
}

bool LobbyDirectory::JoinViaSteam(const LobbyRecord& target, const LobbyMember& self) {
    if (!SteamBackend::Get().Available()) return false;
    bool sent = false;
    if (target.OwnerSteamId) {
        Writer w;
        BeginMessage(w, MSG_JOIN_REQ);
        w.Str(target.LobbyId);
        w.Str(self.Puid);
        w.Str(self.DisplayName);
        w.U32(Transport::Get().LocalEndpoint().Ipv4);
        w.U16(Transport::Get().LocalEndpoint().Port);
        RFLOG(Lobby, "join request for %s -> host Steam %llu",
              target.LobbyId.c_str(), (unsigned long long)target.OwnerSteamId);
        sent = SteamBackend::Get().SendTo(target.OwnerSteamId, w.Data().data(), w.Size());
    }
    if (target.SteamLobbyId) {
        RFLOG(Lobby, "joining %s through Steam lobby %llu",
              target.LobbyId.c_str(), (unsigned long long)target.SteamLobbyId);
        sent = SteamBackend::Get().JoinSteamLobby(target.SteamLobbyId) || sent;
    }
    return sent;
}

bool LobbyDirectory::Join(const LobbyRecord& target, const LobbyMember& self) {
    if ((!target.DiscoveredViaLan || !target.HostAddress.Valid()) &&
        (target.OwnerSteamId || target.SteamLobbyId) && SteamBackend::Get().Available()) {
        return JoinViaSteam(target, self);
    }
    if (!target.HostAddress.Valid()) {
        RFLOG(Lobby, "join %s: host address unknown", target.LobbyId.c_str());
        return false;
    }
    Writer w;
    BeginMessage(w, MSG_JOIN_REQ);
    w.Str(target.LobbyId);
    w.Str(self.Puid);
    w.Str(self.DisplayName);
    w.U32(Transport::Get().LocalEndpoint().Ipv4);
    w.U16(Transport::Get().LocalEndpoint().Port);
    RFLOG(Lobby, "join request for %s -> host %s",
          target.LobbyId.c_str(), target.HostAddress.ToString().c_str());
    if (Transport::Get().SendTo(target.HostAddress, w.Data().data(), w.Size())) return true;
    return JoinViaSteam(target, self);
}

bool LobbyDirectory::Leave(const std::string& lobbyId, const std::string& puid) {
    LobbyRecord record;
    if (!Get(lobbyId, record)) return false;

    if (IsHosting(lobbyId)) return DestroyLobby(lobbyId);

    Writer w;
    BeginMessage(w, MSG_LEAVE);
    w.Str(lobbyId);
    w.Str(puid);
    PeerRef host;
    host.Udp = record.HostAddress;
    host.SteamId = record.OwnerSteamId;
    SendToPeer(host, w.Data().data(), w.Size());
    SteamBackend::Get().LeaveLobby(lobbyId);
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_known.erase(lobbyId);
    }
    SyncOverlayLobby();
    return true;
}

bool LobbyDirectory::SendInvite(const std::string& lobbyId, const std::string& targetPuid) {
    LobbyRecord record;
    if (!Get(lobbyId, record)) {
        RFLOG(Lobby, "invite: lobby %s is not one we know", lobbyId.c_str());
        return false;
    }

    PeerRef to = AddressOf(targetPuid);

    // m_addresses only holds people we have actually heard from over the wire,
    // so inviting a friend who is not already in a lobby with us found nothing
    // and the invite went nowhere. But a ProductUserId derived from a Steam
    // account is recorded with that account id the moment the title maps it, so
    // the Steam id is known even for a friend we have never met online - which
    // is exactly who a player wants to invite.
    if (!to.SteamId) {
        if (const UserRecord* peer = Identity::Get().FindByPuid(targetPuid)) {
            if (peer->External.Valid && peer->External.Type == EAT::EOS_EAT_STEAM &&
                !peer->External.AccountId.empty() &&
                peer->External.AccountId.find_first_not_of("0123456789") == std::string::npos) {
                to.SteamId = std::strtoull(peer->External.AccountId.c_str(), nullptr, 10);
                RFLOG(Lobby, "invite to %s: addressed by Steam account %s",
                      targetPuid.c_str(), peer->External.AccountId.c_str());
            }
        }
    }

    // Prefer a real Steam invite: it reaches the player through the overlay and
    // their friends list even if the game is not currently showing our lobby.
    if (to.SteamId && SteamBackend::Get().InviteToLobby(lobbyId, to.SteamId)) return true;

    if (!to.Valid()) {
        RFLOG(Lobby, "invite to %s: no known address", targetPuid.c_str());
        return false;
    }

    Writer w;
    BeginMessage(w, MSG_INVITE);
    w.Str(lobbyId);
    w.Str(record.OwnerPuid);
    w.Str("inv" + DerivedId(lobbyId + targetPuid + std::to_string(NowMillis()), 8));
    record.Write(w);
    return SendToPeer(to, w.Data().data(), w.Size());
}

bool LobbyDirectory::Get(const std::string& lobbyId, LobbyRecord& out) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto h = m_hosted.find(lobbyId);
    if (h != m_hosted.end()) { out = h->second; return true; }
    auto k = m_known.find(lobbyId);
    if (k != m_known.end()) { out = k->second; return true; }
    return false;
}

bool LobbyDirectory::IsHosting(const std::string& lobbyId) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_hosted.count(lobbyId) != 0;
}

void LobbyDirectory::RememberInvite(const std::string& inviteId, const std::string& lobbyId) {
    if (inviteId.empty() || lobbyId.empty()) return;
    std::lock_guard<std::mutex> lock(m_mutex);
    m_inviteToLobby[inviteId] = lobbyId;
}

void LobbyDirectory::ForgetInvite(const std::string& inviteId) {
    if (inviteId.empty()) return;
    std::lock_guard<std::mutex> lock(m_mutex);
    m_inviteToLobby.erase(inviteId);
}

bool LobbyDirectory::GetInviteLobbyId(const std::string& inviteId, std::string& outLobbyId) const {
    if (inviteId.empty()) return false;
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_inviteToLobby.find(inviteId);
    if (it == m_inviteToLobby.end()) return false;
    outLobbyId = it->second;
    return true;
}

std::vector<std::string> LobbyDirectory::KnownInviteIds() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    std::vector<std::string> out;
    out.reserve(m_inviteToLobby.size());
    for (const auto& kv : m_inviteToLobby) out.push_back(kv.first);
    return out;
}

EOS_UI_EventId LobbyDirectory::AllocateUiEvent(const std::string& lobbyId) {
    if (lobbyId.empty()) return EOS_UI_EVENTID_INVALID;
    std::lock_guard<std::mutex> lock(m_mutex);
    EOS_UI_EventId id = m_nextUiEventId++;
    if (id == EOS_UI_EVENTID_INVALID) id = m_nextUiEventId++;
    m_uiEventToLobby[id] = lobbyId;
    return id;
}

bool LobbyDirectory::GetUiEventLobbyId(EOS_UI_EventId evId, std::string& outLobbyId) const {
    if (evId == EOS_UI_EVENTID_INVALID) return false;
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_uiEventToLobby.find(evId);
    if (it == m_uiEventToLobby.end()) return false;
    outLobbyId = it->second;
    return true;
}

// ---------------------------------------------------------------------------
// Peer addressing and game traffic
// ---------------------------------------------------------------------------
PeerRef LobbyDirectory::AddressOf(const std::string& puid) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_addresses.find(puid);
    return it == m_addresses.end() ? PeerRef{} : it->second;
}

void LobbyDirectory::RememberAddress(const std::string& puid, const PeerRef& peer) {
    if (puid.empty() || !peer.Valid()) return;
    std::lock_guard<std::mutex> lock(m_mutex);
    MergePeer(m_addresses[puid], peer);
}

bool LobbyDirectory::SendP2P(const std::string& toPuid, const std::string& socketName,
                             uint8_t channel, const void* data, size_t len) {
    PeerRef to = AddressOf(toPuid);
    std::string localPuid;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        localPuid = m_localPuid;
    }
    if (FirstP2PFor("out:" + toPuid + "/" + socketName)) {
        const bool steamAvail = to.SteamId && SteamBackend::Get().Available();
        RFLOG(P2P, "first packet to %s socket '%s' via %s", toPuid.c_str(), socketName.c_str(),
              (to.Udp.Valid() && (to.UdpVerified || !steamAvail)) ? to.Udp.ToString().c_str()
              : (steamAvail ? "Steam" : (to.Udp.Valid() ? to.Udp.ToString().c_str() : "<no known address>")));
    }
    if (!to.Valid()) return false;
    Writer w;
    BeginMessage(w, MSG_P2P);
    w.Str(localPuid);
    w.Str(socketName);
    w.U8(channel);
    w.Bytes(data, len);
    return SendToPeer(to, w.Data().data(), w.Size());
}

// ---------------------------------------------------------------------------
// Announcements and maintenance
// ---------------------------------------------------------------------------
void LobbyDirectory::Announce(const LobbyRecord& record, const PeerRef* to) {
    // Private lobbies are not advertised; they are reachable by invite or id.
    if (!to && record.Permission == EOS_ELobbyPermissionLevel::EOS_LPL_INVITEONLY) return;

    Writer w;
    BeginMessage(w, MSG_ANNOUNCE);
    record.Write(w);
    if (to) SendToPeer(*to, w.Data().data(), w.Size());
    else    Transport::Get().SendToGroup(w.Data().data(), w.Size());
}

void LobbyDirectory::PublishUpdate(const LobbyRecord& record) {
    Writer w;
    BeginMessage(w, MSG_UPDATE);
    record.Write(w);
    // Members are told directly so an update never depends on multicast
    // reaching them, and the group copy keeps lobby browsers current.
    for (const auto& m : record.Members) {
        PeerRef peer = AddressOf(m.Puid);
        PeerRef memberAddr; memberAddr.Udp = m.Address; memberAddr.SteamId = m.SteamId;
        MergePeer(peer, memberAddr);
        if (peer.Valid()) SendToPeer(peer, w.Data().data(), w.Size());
    }
    Transport::Get().SendToGroup(w.Data().data(), w.Size());
    SteamBackend::Get().PublishLobby(record);

    if (m_events.OnLobbyUpdated) m_events.OnLobbyUpdated(record);
}

void LobbyDirectory::MaintenanceLoop() {
    while (m_running) {
        EnsureSteam();
        uint64_t localSteam = SteamBackend::Get().Available() ? SteamBackend::Get().LocalSteamId() : 0;
        std::vector<LobbyRecord> toAnnounce;
        std::vector<LobbyRecord> toPublishSteam;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            uint64_t now = NowMillis();
            if (localSteam != 0) {
                for (auto& kv : m_hosted) {
                    if (kv.second.OwnerSteamId == 0) {
                        kv.second.OwnerSteamId = localSteam;
                        toPublishSteam.push_back(kv.second);
                    }
                }
            }
            if (now - m_lastAnnounceMs >= kAnnounceEveryMs) {
                m_lastAnnounceMs = now;
                for (const auto& kv : m_hosted) toAnnounce.push_back(kv.second);
            }
            for (auto it = m_known.begin(); it != m_known.end(); ) {
                if (now - it->second.LastSeenMs > kLobbyTtlMs) it = m_known.erase(it);
                else ++it;
            }
        }
        for (const auto& r : toPublishSteam) SteamBackend::Get().PublishLobby(r);
        for (const auto& r : toAnnounce) Announce(r);
        Sleep(250);
    }
}

void LobbyDirectory::InjectDatagramForTest(const std::string& scope, const PeerRef& from, const uint8_t* data, size_t len) {
    if (!scope.empty()) m_scope = scope;
    OnDatagram(from, data, len);
}

// ---------------------------------------------------------------------------
// Receive path. Everything below runs on the transport thread and treats the
// datagram as untrusted input.
// ---------------------------------------------------------------------------
void LobbyDirectory::OnDatagram(const PeerRef& from, const uint8_t* data, size_t len) {
    Reader r(data, len);
    if (r.U32() != kMagic) return;
    const uint8_t type = r.U8();
    const std::string scope = r.Str(256);
    if (!r.Ok() || scope != m_scope) return;

    switch (type) {
    case MSG_ANNOUNCE:
    case MSG_UPDATE: {
        LobbyRecord record;
        if (!LobbyRecord::Read(r, record)) return;
        // Never let a remote advertisement overwrite a lobby we own.
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (m_hosted.count(record.LobbyId)) return;
            // Somebody else is advertising a lobby owned by *our* id. The two
            // installs will fight over every packet addressed to that id, so
            // say so plainly rather than letting it fail mysteriously later.
            if (!m_localPuid.empty() && record.OwnerPuid == m_localPuid &&
                !(record.HostAddress == Transport::Get().LocalEndpoint()) &&
                record.OwnerSteamId != SteamBackend::Get().LocalSteamId()) {
                if (!m_warnedDuplicateIdentity) {
                    m_warnedDuplicateIdentity = true;
                    RFLOG(Lobby, "DUPLICATE IDENTITY: %s at %s is advertising a lobby owned by "
                                 "our own ProductUserId. Set a different [User] Instance "
                                 "(or REFIX_USER_INSTANCE) on one of them.",
                          record.OwnerPuid.c_str(), record.HostAddress.ToString().c_str());
                }
                return;
            }
            record.LastSeenMs = NowMillis();
            if (from.Udp.Valid()) record.DiscoveredViaLan = true;
            if (from.SteamId != 0) record.DiscoveredViaSteam = true;
            record.HostAddress = ResolveReachableHostAddress(record.HostAddress, from.Udp);
            if (!record.OwnerSteamId) record.OwnerSteamId = from.SteamId;
            auto it = m_known.find(record.LobbyId);
            if (it != m_known.end()) {
                record.DiscoveredViaLan   |= it->second.DiscoveredViaLan;
                record.DiscoveredViaSteam |= it->second.DiscoveredViaSteam;
            }
            PeerRef owner;
            owner.Udp = record.HostAddress;
            owner.SteamId = record.OwnerSteamId;
            owner.UdpVerified = from.UdpVerified && from.Udp == record.HostAddress;
            if (it != m_known.end() && it->second.Revision > record.Revision) {
                it->second.LastSeenMs = record.LastSeenMs;   // stale copy, keep ours
                it->second.DiscoveredViaLan |= record.DiscoveredViaLan;
                it->second.DiscoveredViaSteam |= record.DiscoveredViaSteam;
                if (owner.Valid()) MergePeer(m_addresses[record.OwnerPuid], owner);
                return;
            }
            for (const auto& m : record.Members) {
                PeerRef p; p.Udp = m.Address; p.SteamId = m.SteamId;
                if (p.Valid()) MergePeer(m_addresses[m.Puid], p);
            }
            if (owner.Valid()) MergePeer(m_addresses[record.OwnerPuid], owner);
            m_known[record.LobbyId] = record;
        }
        if (type == MSG_UPDATE && m_events.OnLobbyUpdated) m_events.OnLobbyUpdated(record);
        SyncOverlayLobby();
        break;
    }

    case MSG_WITHDRAW: {
        std::string lobbyId = r.Str(256);
        if (!r.Ok()) return;
        LobbyRecord gone;
        bool had = false;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            auto it = m_known.find(lobbyId);
            if (it != m_known.end()) { gone = it->second; had = true; m_known.erase(it); }
        }
        if (had) SyncOverlayLobby();
        if (had && m_events.OnMemberChanged)
            m_events.OnMemberChanged(gone, gone.OwnerPuid, MemberChange::Closed);
        break;
    }

    case MSG_QUERY: {
        std::vector<LobbyRecord> mine;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            for (const auto& kv : m_hosted) mine.push_back(kv.second);
        }
        // Answer directly as well as on the group: a searcher that just started
        // gets its results without waiting for the next periodic announcement.
        for (const auto& record : mine) { Announce(record, &from); Announce(record); }
        break;
    }

    case MSG_JOIN_REQ: {
        std::string lobbyId = r.Str(256);
        LobbyMember joiner;
        joiner.Puid        = r.Str(64);
        joiner.DisplayName = r.Str(256);
        joiner.Address.Ipv4 = r.U32();
        joiner.Address.Port = r.U16();
        if (!r.Ok() || joiner.Puid.empty()) return;
        // Trust where the datagram actually came from over what it claims.
        joiner.Address = from.Udp;
        joiner.SteamId = from.SteamId;

        ER result = ER::EOS_NotFound;
        LobbyRecord updated;
        bool isNew = false;
        bool duplicateIdentity = false;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            auto it = m_hosted.find(lobbyId);
            const bool fromElsewhere = from.SteamId != 0 || !(from.Udp == Transport::Get().LocalEndpoint());

            if (it == m_hosted.end()) {
                result = ER::EOS_NotFound;
            } else if (fromElsewhere && joiner.Puid == it->second.OwnerPuid) {
                // A different process is presenting the host's own identity.
                // That happens when two copies of the game run on one machine
                // under the same account: both derive the same ProductUserId.
                // Accepting it would silently produce a one-member lobby that
                // the second player can never appear in, so refuse loudly.
                result = ER::EOS_DuplicateNotAllowed;
                duplicateIdentity = true;
            } else if (it->second.Permission == EOS_ELobbyPermissionLevel::EOS_LPL_INVITEONLY) {
                result = ER::EOS_Lobby_NotAllowed;
            } else if (LobbyMember* existing = it->second.FindMember(joiner.Puid)) {
                const bool sameOrigin =
                    (from.SteamId && existing->SteamId == from.SteamId) ||
                    (from.Udp.Valid() && existing->Address == from.Udp) ||
                    (from.Udp.Valid() && !existing->Address.Valid() && existing->SteamId != 0);
                if (fromElsewhere && (existing->SteamId || existing->Address.Valid()) && !sameOrigin) {
                    // Same id, different machine: also a duplicate identity.
                    result = ER::EOS_DuplicateNotAllowed;
                    duplicateIdentity = true;
                } else {
                    if (from.SteamId && !existing->SteamId) existing->SteamId = from.SteamId;
                    if (from.Udp.Valid() && !existing->Address.Valid()) existing->Address = from.Udp;
                    result = ER::EOS_Success;             // genuine re-join
                    updated = it->second;
                }
            } else if (it->second.AvailableSlots() == 0) {
                result = ER::EOS_Lobby_TooManyPlayers;
            } else {
                it->second.Members.push_back(joiner);
                it->second.Revision++;
                updated = it->second;
                result = ER::EOS_Success;
                isNew = true;
            }
            // Never let a joiner's address replace the host's own entry.
            if (result == ER::EOS_Success && joiner.Puid != it->second.OwnerPuid) {
                PeerRef p = from;
                if (!p.Udp.Valid()) p.Udp = joiner.Address;
                if (!p.SteamId) p.SteamId = joiner.SteamId;
                if (p.Valid()) MergePeer(m_addresses[joiner.Puid], p);
            }
        }

        if (duplicateIdentity) {
            RFLOG(Lobby, "REJECTED join for %s: the joining player presents the same "
                         "ProductUserId as someone already in the lobby (%s). Two instances "
                         "on one PC share a Steam account and therefore an identity - give "
                         "the second one a different [User] Instance (or REFIX_USER_INSTANCE).",
                  lobbyId.c_str(), joiner.Puid.c_str());
        }

        Writer w;
        BeginMessage(w, MSG_JOIN_RSP);
        w.Str(lobbyId);
        w.U32((uint32_t)result);
        if (result == ER::EOS_Success) updated.Write(w);
        SendToPeer(from, w.Data().data(), w.Size());

        RFLOG(Lobby, "join request from %s ('%s') for %s -> result=%d",
              joiner.Puid.c_str(), joiner.DisplayName.c_str(), lobbyId.c_str(), (int)result);

        if (isNew) {
            PublishUpdate(updated);
            SyncOverlayLobby();
            if (m_events.OnMemberChanged)
                m_events.OnMemberChanged(updated, joiner.Puid, MemberChange::Joined);
        }
        break;
    }

    case MSG_JOIN_RSP: {
        std::string lobbyId = r.Str(256);
        ER result = (ER)r.U32();
        if (!r.Ok()) return;
        LobbyRecord record;
        if (result == ER::EOS_Success) {
            if (!LobbyRecord::Read(r, record)) return;
            record.LastSeenMs = NowMillis();
            if (from.Udp.Valid()) record.DiscoveredViaLan = true;
            if (from.SteamId != 0) record.DiscoveredViaSteam = true;
            record.HostAddress = ResolveReachableHostAddress(record.HostAddress, from.Udp);
            if (!record.OwnerSteamId) record.OwnerSteamId = from.SteamId;
            std::lock_guard<std::mutex> lock(m_mutex);
            for (const auto& m : record.Members) {
                PeerRef p; p.Udp = m.Address; p.SteamId = m.SteamId;
                if (p.Valid()) MergePeer(m_addresses[m.Puid], p);
            }
            PeerRef owner;
            owner.Udp = record.HostAddress;
            owner.SteamId = record.OwnerSteamId;
            owner.UdpVerified = from.UdpVerified && from.Udp == record.HostAddress;
            if (owner.Valid()) MergePeer(m_addresses[record.OwnerPuid], owner);
            m_known[record.LobbyId] = record;
        }
        RFLOG(Lobby, "join response for %s -> result=%d", lobbyId.c_str(), (int)result);
        if (result == ER::EOS_Success) SyncOverlayLobby();
        if (m_events.OnLobbyUpdated && result == ER::EOS_Success) m_events.OnLobbyUpdated(record);
        break;
    }

    case MSG_LEAVE: {
        std::string lobbyId = r.Str(256);
        std::string puid    = r.Str(64);
        if (!r.Ok()) return;
        LobbyRecord updated;
        bool changed = false;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            auto it = m_hosted.find(lobbyId);
            if (it == m_hosted.end()) return;
            auto& members = it->second.Members;
            for (size_t i = 0; i < members.size(); i++) {
                if (members[i].Puid == puid) { members.erase(members.begin() + i); changed = true; break; }
            }
            if (!changed) return;
            it->second.Revision++;
            updated = it->second;
        }
        RFLOG(Lobby, "%s left %s", puid.c_str(), lobbyId.c_str());
        PublishUpdate(updated);
        SyncOverlayLobby();
        if (m_events.OnMemberChanged) m_events.OnMemberChanged(updated, puid, MemberChange::Left);
        break;
    }

    case MSG_KICK: {
        std::string lobbyId = r.Str(256);
        std::string puid    = r.Str(64);
        if (!r.Ok()) return;
        LobbyRecord record;
        bool had = Get(lobbyId, record);
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_known.erase(lobbyId);
        }
        if (had) SyncOverlayLobby();
        if (had && m_events.OnMemberChanged)
            m_events.OnMemberChanged(record, puid, MemberChange::Kicked);
        break;
    }

    case MSG_INVITE: {
        std::string lobbyId  = r.Str(256);
        std::string fromPuid = r.Str(64);
        std::string inviteId = r.Str(64);
        LobbyRecord record;
        if (!LobbyRecord::Read(r, record)) return;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            record.LastSeenMs = NowMillis();
            if (from.Udp.Valid()) record.DiscoveredViaLan = true;
            if (from.SteamId != 0) record.DiscoveredViaSteam = true;
            record.HostAddress = ResolveReachableHostAddress(record.HostAddress, from.Udp);
            if (!record.OwnerSteamId) record.OwnerSteamId = from.SteamId;
            m_known[record.LobbyId] = record;
            PeerRef owner;
            owner.Udp = record.HostAddress;
            owner.SteamId = record.OwnerSteamId;
            owner.UdpVerified = from.UdpVerified && from.Udp == record.HostAddress;
            if (owner.Valid()) MergePeer(m_addresses[record.OwnerPuid], owner);
        }
        RFLOG(Lobby, "invite %s to %s from %s", inviteId.c_str(), lobbyId.c_str(), fromPuid.c_str());
        RememberInvite(inviteId, lobbyId);
        if (m_events.OnInviteReceived) m_events.OnInviteReceived(lobbyId, fromPuid, inviteId);
        break;
    }

    case MSG_P2P: {
        std::string fromPuid = r.Str(64);
        std::string socketName = r.Str(256);
        uint8_t channel = r.U8();
        std::vector<uint8_t> payload = r.Bytes(64 * 1024);
        if (!r.Ok()) return;
        // If fromPuid wasn't explicitly populated (legacy wire format), fallback to reverse address lookup
        if (fromPuid.empty()) {
            std::lock_guard<std::mutex> lock(m_mutex);
            for (const auto& kv : m_addresses) {
                if ((from.SteamId && kv.second.SteamId == from.SteamId) ||
                    (from.Udp.Valid() && kv.second.Udp == from.Udp)) { fromPuid = kv.first; break; }
            }
        }
        // The answer goes back where this came from: a joiner may reach the host before the host heard of it.
        RememberAddress(fromPuid, from);
        if (FirstP2PFor("in:" + fromPuid + "/" + socketName))
            RFLOG(P2P, "first packet from %s socket '%s' (%s)", fromPuid.empty() ? "<unknown>" : fromPuid.c_str(),
                  socketName.c_str(), from.Udp.Valid() ? from.Udp.ToString().c_str() : "Steam");
        if (m_events.OnP2PPacket)
            m_events.OnP2PPacket(fromPuid, socketName, channel, payload.data(), payload.size());
        else if (FirstP2PFor("dropped:" + fromPuid))
            RFLOG(P2P, "packet from %s dropped: no P2P receiver installed", fromPuid.c_str());
        break;
    }

    default:
        break;
    }
}

} // namespace refix
