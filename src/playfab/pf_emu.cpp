#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include "pf_emu.h"
#include "pf_http.h"
#include "pf_transport.h"
#include "pf_types.h"
#include "../minhook/MinHook.h"
#include "../overlay/overlay_settings.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

extern void ReFixLog(const char* fmt, ...);

namespace refix::playfab {
namespace {

std::atomic<bool> g_active{ false };
std::atomic<bool> g_hooksInstalled{ false };

// Binary wire serializer helpers for PlayFab LanCore payloads.
void WriteU8(std::vector<uint8_t>& b, uint8_t v) { b.push_back(v); }
void WriteU16(std::vector<uint8_t>& b, uint16_t v) {
    const uint8_t* p = (const uint8_t*)&v;
    b.insert(b.end(), p, p + 2);
}
void WriteU32(std::vector<uint8_t>& b, uint32_t v) {
    const uint8_t* p = (const uint8_t*)&v;
    b.insert(b.end(), p, p + 4);
}
void WriteU64(std::vector<uint8_t>& b, uint64_t v) {
    const uint8_t* p = (const uint8_t*)&v;
    b.insert(b.end(), p, p + 8);
}
void WriteStr(std::vector<uint8_t>& b, const std::string& s) {
    uint32_t n = (uint32_t)s.size();
    WriteU32(b, n);
    if (n > 0) b.insert(b.end(), s.begin(), s.end());
}
void WriteMap(std::vector<uint8_t>& b, const std::map<std::string, std::string>& m) {
    WriteU32(b, (uint32_t)m.size());
    for (const auto& [k, v] : m) {
        WriteStr(b, k);
        WriteStr(b, v);
    }
}

struct Reader {
    const uint8_t* p;
    const uint8_t* end;
    bool ok = true;
    uint8_t U8() { if (p + 1 > end) { ok = false; return 0; } return *p++; }
    uint16_t U16() { uint16_t v = 0; if (p + 2 > end) { ok = false; return 0; } memcpy(&v, p, 2); p += 2; return v; }
    uint32_t U32() { uint32_t v = 0; if (p + 4 > end) { ok = false; return 0; } memcpy(&v, p, 4); p += 4; return v; }
    uint64_t U64() { uint64_t v = 0; if (p + 8 > end) { ok = false; return 0; } memcpy(&v, p, 8); p += 8; return v; }
    std::string Str() {
        uint32_t n = U32();
        if (!ok || p + n > end) { ok = false; return ""; }
        std::string s((const char*)p, n);
        p += n;
        return s;
    }
    void Map(std::map<std::string, std::string>& out) {
        out.clear();
        uint32_t cnt = U32();
        if (!ok || cnt > 256) { ok = false; return; }
        for (uint32_t i = 0; i < cnt && ok; ++i) {
            std::string k = Str();
            std::string v = Str();
            if (ok) out[k] = v;
        }
    }
};

std::string MakeGuidString(uint64_t seed) {
    static std::atomic<uint32_t> s_seq{ 1 };
    uint32_t a = s_seq.fetch_add(1);
    uint64_t t = GetTickCount64() ^ seed;
    char buf[40];
    sprintf_s(buf, "%08x-%04x-4%03x-8%03x-%012llx",
        (uint32_t)(t & 0xFFFFFFFFu),
        (uint16_t)((t >> 32) & 0xFFFFu),
        (uint16_t)(a & 0x0FFFu),
        (uint16_t)((GetCurrentProcessId() ^ a) & 0x0FFFu),
        (unsigned long long)((seed ^ ((uint64_t)a << 24)) & 0xFFFFFFFFFFFFULL));
    return buf;
}

static const char kTitlePlayerType[] = "title_player_account";

// PlayFabMultiplayer / PFLobby / PFMatchmaking state.
struct LobbyMember {
    uint64_t steamId = 0;
    std::string entityId;
    std::map<std::string, std::string> props;
};

struct LobbyObj {
    std::string lobbyId;
    std::string connectionString;
    uint64_t hostSteamId = 0;
    std::string ownerEntityId;
    PFEntityKey ownerKey{};
    uint32_t maxMemberCount = 8;
    PFLobbyOwnerMigrationPolicy migrationPolicy = PFLobbyOwnerMigrationPolicy::Automatic;
    PFLobbyAccessPolicy accessPolicy = PFLobbyAccessPolicy::Public;
    PFLobbyMembershipLock lockState = PFLobbyMembershipLock::Unlocked;
    bool restrictInvites = false;
    void* customContext = nullptr;
    uint64_t lastSeenMs = 0;

    std::map<std::string, std::string> searchProps;
    std::map<std::string, std::string> lobbyProps;
    std::vector<LobbyMember> members;
};

struct LobbyBatch {
    std::vector<const PFLobbyStateChange*> ptrs;
    std::vector<std::unique_ptr<uint8_t[]>> allocs;

    // Heap-backed strings inside unique_ptr<uint8_t[]> keep stable c_str() addresses across merges.
    const char* KeepStr(const std::string& s) {
        auto mem = std::make_unique<uint8_t[]>(s.size() + 1);
        memcpy(mem.get(), s.c_str(), s.size() + 1);
        const char* raw = reinterpret_cast<const char*>(mem.get());
        allocs.push_back(std::move(mem));
        return raw;
    }
    template <typename T>
    T* Alloc(size_t count = 1) {
        auto mem = std::make_unique<uint8_t[]>(sizeof(T) * count);
        memset(mem.get(), 0, sizeof(T) * count);
        T* raw = reinterpret_cast<T*>(mem.get());
        allocs.push_back(std::move(mem));
        return raw;
    }
};

struct PendingFindLobbies {
    bool active = false;
    uint64_t startMs = 0;
    uint64_t deadlineMs = 0;
    PFEntityKey searcher{};
    std::string searcherId;
    std::string filterString;
    void* asyncCtx = nullptr;
};

struct MatchTicketObj {
    std::string id;
    std::string queueName;
    PFEntityKey user{};
    std::string userId;
    std::string arrangement;
    PFMatchmakingTicketStatus status = PFMatchmakingTicketStatus::WaitingForMatch;
    void* asyncCtx = nullptr;
    uint64_t readyMs = 0;
};

struct PendingJoinReq {
    void* asyncCtx = nullptr;
    bool arranged = false;
};

std::mutex g_pfMu;
int g_pfHandleDummy = 1;
std::map<std::string, std::string> g_entityTokens;
std::vector<std::unique_ptr<LobbyObj>> g_lobbies;
std::unordered_map<std::string, LobbyObj*> g_discoveredLobbies; // cache from FindLobbies
std::unordered_map<std::string, PendingJoinReq> g_pendingJoins; // lobbyId -> caller asyncContext
std::vector<std::unique_ptr<LobbyBatch>> g_pendingLobbyEvents;
std::unordered_map<const void*, std::unique_ptr<LobbyBatch>> g_inflightLobbyBatches;
PendingFindLobbies g_pendingFind;
bool g_inviteListenerOn = false;
std::string g_inviteListenerEntityId;

std::vector<std::unique_ptr<MatchTicketObj>> g_matchTickets;
std::vector<std::vector<PFMatchmakingStateChange*>> g_inflightMatchBatches; // simple alloc per event

LobbyObj* FindLobbyByHandle(PFLobbyHandle h) {
    for (const auto& up : g_lobbies) {
        if ((PFLobbyHandle)up.get() == h) return up.get();
    }
    return nullptr;
}

LobbyObj* FindLobbyById(const std::string& id) {
    for (const auto& up : g_lobbies) {
        if (up->lobbyId == id) return up.get();
    }
    return nullptr;
}

std::string MakeConnStr(uint64_t hostSteamId, const std::string& lobbyId) {
    char buf[128];
    sprintf_s(buf, "rfxpf:%llu:%s", (unsigned long long)hostSteamId, lobbyId.c_str());
    return buf;
}

bool ParseConnStr(const char* cs, uint64_t& hostSteamId, std::string& lobbyId) {
    if (!cs) return false;
    if (strncmp(cs, "rfxpf:", 6) == 0) {
        const char* p1 = cs + 6;
        const char* colon = strchr(p1, ':');
        if (!colon) return false;
        hostSteamId = _strtoui64(p1, nullptr, 10);
        lobbyId = colon + 1;
        return hostSteamId != 0 && !lobbyId.empty();
    }
    return false;
}

std::string TrimAscii(std::string s) {
    size_t a = 0;
    while (a < s.size() && (unsigned char)s[a] <= ' ') ++a;
    size_t b = s.size();
    while (b > a && (unsigned char)s[b - 1] <= ' ') --b;
    return s.substr(a, b - a);
}

std::string LowerAscii(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    }
    return s;
}

std::string StripOuterParens(std::string s) {
    s = TrimAscii(std::move(s));
    while (s.size() >= 2 && s.front() == '(' && s.back() == ')') {
        int depth = 0;
        bool inQuote = false;
        bool wrapsAll = true;
        for (size_t i = 0; i < s.size(); ++i) {
            if (s[i] == '\'') inQuote = !inQuote;
            else if (!inQuote) {
                if (s[i] == '(') ++depth;
                else if (s[i] == ')') --depth;
                if (depth == 0 && i + 1 < s.size()) { wrapsAll = false; break; }
            }
        }
        if (!wrapsAll) break;
        s = TrimAscii(s.substr(1, s.size() - 2));
    }
    return s;
}

std::vector<std::string> SplitODataTopLevel(const std::string& s, const char* opWord) {
    std::vector<std::string> parts;
    const std::string lowOp = LowerAscii(opWord);
    const size_t opLen = lowOp.size();
    int depth = 0;
    bool inQuote = false;
    size_t start = 0;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\'') {
            if (inQuote && i + 1 < s.size() && s[i + 1] == '\'') { ++i; continue; }
            inQuote = !inQuote;
            continue;
        }
        if (inQuote) continue;
        if (s[i] == '(') { ++depth; continue; }
        if (s[i] == ')') { if (depth > 0) --depth; continue; }
        if (depth == 0 && i > 0 && (unsigned char)s[i - 1] <= ' ' && i + opLen < s.size() &&
            (unsigned char)s[i + opLen] <= ' ') {
            if (LowerAscii(s.substr(i, opLen)) == lowOp) {
                parts.push_back(TrimAscii(s.substr(start, i - start)));
                i += opLen;
                start = i + 1;
            }
        }
    }
    if (!parts.empty()) parts.push_back(TrimAscii(s.substr(start)));
    else parts.push_back(TrimAscii(s));
    return parts;
}

bool LookupLobbyField(const LobbyObj& l, const std::string& field, std::string& outVal) {
    const std::string low = LowerAscii(field);
    if (low == "lobbyid") { outVal = l.lobbyId; return true; }
    if (low == "connectionstring") { outVal = l.connectionString; return true; }
    for (const auto& [k, v] : l.searchProps) {
        if (LowerAscii(k) == low) { outVal = v; return true; }
    }
    for (const auto& [k, v] : l.lobbyProps) {
        if (LowerAscii(k) == low) { outVal = v; return true; }
    }
    return false;
}

bool EvalODataAtom(const LobbyObj& l, const std::string& expr) {
    const std::string s = StripOuterParens(expr);
    if (s.empty()) return true;
    // Scan for comparison operator outside quotes
    bool inQuote = false;
    size_t sp1 = std::string::npos, sp2 = std::string::npos;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\'') {
            if (inQuote && i + 1 < s.size() && s[i + 1] == '\'') { ++i; continue; }
            inQuote = !inQuote;
            continue;
        }
        if (inQuote) continue;
        if ((unsigned char)s[i] <= ' ') {
            if (sp1 == std::string::npos) sp1 = i;
            else if (sp2 == std::string::npos && i > sp1 + 1 && (unsigned char)s[i - 1] > ' ') { sp2 = i; break; }
        }
    }
    if (sp1 == std::string::npos || sp2 == std::string::npos) return true;
    const std::string lhs = TrimAscii(s.substr(0, sp1));
    const std::string op = LowerAscii(TrimAscii(s.substr(sp1, sp2 - sp1)));
    std::string rhs = TrimAscii(s.substr(sp2 + 1));
    if (rhs.size() >= 2 && rhs.front() == '\'' && rhs.back() == '\'') {
        rhs = rhs.substr(1, rhs.size() - 2);
        std::string unesc;
        for (size_t i = 0; i < rhs.size(); ++i) {
            if (rhs[i] == '\'' && i + 1 < rhs.size() && rhs[i + 1] == '\'') { unesc.push_back('\''); ++i; }
            else unesc.push_back(rhs[i]);
        }
        rhs = std::move(unesc);
    }

    std::string actual;
    if (!LookupLobbyField(l, lhs, actual)) return (op == "ne");
    if (op == "eq") return actual == rhs;
    if (op == "ne") return actual != rhs;

    char* e1 = nullptr; char* e2 = nullptr;
    double aNum = strtod(actual.c_str(), &e1);
    double rNum = strtod(rhs.c_str(), &e2);
    if (e1 != actual.c_str() && e2 != rhs.c_str()) {
        if (op == "gt") return aNum > rNum;
        if (op == "ge") return aNum >= rNum;
        if (op == "lt") return aNum < rNum;
        if (op == "le") return aNum <= rNum;
    }
    return true;
}

bool EvalODataFilter(const LobbyObj& l, const std::string& filter) {
    const std::string s = StripOuterParens(filter);
    if (s.empty()) return true;
    const auto orParts = SplitODataTopLevel(s, "or");
    if (orParts.size() > 1) {
        for (const auto& p : orParts) if (EvalODataFilter(l, p)) return true;
        return false;
    }
    const auto andParts = SplitODataTopLevel(s, "and");
    if (andParts.size() > 1) {
        for (const auto& p : andParts) if (!EvalODataFilter(l, p)) return false;
        return true;
    }
    return EvalODataAtom(l, s);
}

bool MatchesLobbyFilter(const LobbyObj& l, const std::string& filter) {
    const std::string trimmed = TrimAscii(filter);
    if (trimmed.empty()) {
        return l.accessPolicy == PFLobbyAccessPolicy::Public || l.accessPolicy == PFLobbyAccessPolicy::Friends;
    }
    // An explicit filter (e.g. "string_key2 eq 'CODE'") is allowed to resolve Private code-protected lobbies too.
    return EvalODataFilter(l, trimmed);
}

std::vector<uint8_t> SerializeLobby(const LobbyObj& l) {
    std::vector<uint8_t> b;
    WriteStr(b, l.lobbyId);
    WriteStr(b, l.connectionString);
    WriteU64(b, l.hostSteamId);
    WriteStr(b, l.ownerEntityId);
    WriteU32(b, l.maxMemberCount);
    WriteU32(b, (uint32_t)l.migrationPolicy);
    WriteU32(b, (uint32_t)l.accessPolicy);
    WriteU32(b, (uint32_t)l.lockState);
    WriteU8(b, l.restrictInvites ? 1 : 0);
    WriteMap(b, l.searchProps);
    WriteMap(b, l.lobbyProps);
    WriteU32(b, (uint32_t)l.members.size());
    for (const auto& m : l.members) {
        WriteU64(b, m.steamId);
        WriteStr(b, m.entityId);
        WriteMap(b, m.props);
    }
    return b;
}

bool DeserializeLobby(Reader& r, LobbyObj& out) {
    out.lobbyId = r.Str();
    out.connectionString = r.Str();
    out.hostSteamId = r.U64();
    out.ownerEntityId = r.Str();
    out.maxMemberCount = r.U32();
    out.migrationPolicy = (PFLobbyOwnerMigrationPolicy)r.U32();
    out.accessPolicy = (PFLobbyAccessPolicy)r.U32();
    out.lockState = (PFLobbyMembershipLock)r.U32();
    out.restrictInvites = r.U8() != 0;
    r.Map(out.searchProps);
    r.Map(out.lobbyProps);
    uint32_t mc = r.U32();
    if (!r.ok || mc > 128) return false;
    out.members.resize(mc);
    for (uint32_t i = 0; i < mc && r.ok; ++i) {
        out.members[i].steamId = r.U64();
        out.members[i].entityId = r.Str();
        r.Map(out.members[i].props);
    }
    return r.ok;
}

LobbyBatch* NextLobbyBatchLocked() {
    auto b = std::make_unique<LobbyBatch>();
    LobbyBatch* raw = b.get();
    g_pendingLobbyEvents.push_back(std::move(b));
    return raw;
}

void QueueLobbyUpdatedLocked(LobbyObj* l, const std::vector<std::string>& updatedLobbyKeys,
                             const std::vector<std::string>& updatedSearchKeys) {
    LobbyBatch* b = NextLobbyBatchLocked();
    auto* sc = b->Alloc<PFLobbyUpdatedStateChange>();
    sc->stateChangeType = PFLobbyStateChangeType::Updated;
    sc->lobby = (PFLobbyHandle)l;
    if (!updatedSearchKeys.empty()) {
        const char** ks = b->Alloc<const char*>(updatedSearchKeys.size());
        for (size_t i = 0; i < updatedSearchKeys.size(); ++i) ks[i] = b->KeepStr(updatedSearchKeys[i]);
        sc->updatedSearchPropertyCount = (uint32_t)updatedSearchKeys.size();
        sc->updatedSearchPropertyKeys = ks;
    }
    if (!updatedLobbyKeys.empty()) {
        const char** ks = b->Alloc<const char*>(updatedLobbyKeys.size());
        for (size_t i = 0; i < updatedLobbyKeys.size(); ++i) ks[i] = b->KeepStr(updatedLobbyKeys[i]);
        sc->updatedLobbyPropertyCount = (uint32_t)updatedLobbyKeys.size();
        sc->updatedLobbyPropertyKeys = ks;
    }
    b->ptrs.push_back(sc);
}

// PlayFab Party state.
struct PartyEndpointObj {
    uint16_t uniqueId = 0;
    uint64_t ownerSteamId = 0;
    std::string entityId;
    bool isLocal = false;
    bool destroyed = false;
    struct PartyNetworkObj* network = nullptr;
    struct PartyUserObj* localUser = nullptr;
};

struct PartyDeviceObj {
    uint64_t steamId = 0;
    bool isLocal = false;
};

struct PartyUserObj {
    std::string entityId;
    std::string entityType = kTitlePlayerType;
    std::string token;
};

struct PartyChatObj {
    std::string entityId;
    std::string entityType = kTitlePlayerType;
    std::string lang = "en-US";
    bool isLocal = true;
    bool muted = false;
    bool incomingAudioMuted = false;
    bool incomingTextMuted = false;
    float renderVolume = 1.0f;
    PartyUserObj* localUser = nullptr;
    PartyDeviceObj* device = nullptr;
};

struct PartyInvitationObj {
    std::string id;
    std::string creatorEntityId;
    PARTY_INVITATION_CONFIGURATION cfg{};
};

struct PartyNetworkObj {
    std::string networkId;
    uint64_t hostSteamId = 0;
    PARTY_NETWORK_DESCRIPTOR descriptor{};
    PARTY_NETWORK_CONFIGURATION config{};
    std::vector<PartyUserObj*> localUsers;
    std::vector<PartyDeviceObj*> devices;
    std::vector<PartyChatObj*> chatControls;
    std::vector<std::unique_ptr<PartyEndpointObj>> endpoints;
    std::vector<std::unique_ptr<PartyInvitationObj>> invitations;
    std::vector<PARTY_ENDPOINT_HANDLE> cachedEpHandles;
    std::vector<PARTY_INVITATION_HANDLE> cachedInvHandles;
    std::vector<PARTY_CHAT_CONTROL_HANDLE> cachedChatHandles;
    std::vector<PARTY_LOCAL_USER_HANDLE> cachedUserHandles;
    uint16_t nextHostEpId = 1;
    uint16_t nextClientEpId = 0;
    bool isHost = false;
    bool destroyed = false;
};

struct PartyBatch {
    std::vector<const PARTY_STATE_CHANGE*> ptrs;
    std::vector<std::unique_ptr<uint8_t[]>> allocs;

    const char* KeepStr(const std::string& s) {
        return reinterpret_cast<const char*>(AllocBytes(s.c_str(), s.size() + 1));
    }
    template <typename T>
    T* Alloc(size_t count = 1) {
        auto mem = std::make_unique<uint8_t[]>(sizeof(T) * count);
        memset(mem.get(), 0, sizeof(T) * count);
        T* raw = reinterpret_cast<T*>(mem.get());
        allocs.push_back(std::move(mem));
        return raw;
    }
    uint8_t* AllocBytes(const void* data, size_t len) {
        auto mem = std::make_unique<uint8_t[]>(len ? len : 1);
        if (len && data) memcpy(mem.get(), data, len);
        uint8_t* raw = mem.get();
        allocs.push_back(std::move(mem));
        return raw;
    }
};

std::mutex g_partyMu;
int g_partyHandleDummy = 1;
std::vector<std::unique_ptr<PartyUserObj>> g_partyUsers;
std::vector<std::unique_ptr<PartyDeviceObj>> g_partyDevices;
PartyDeviceObj* g_localPartyDevice = nullptr;
std::vector<std::unique_ptr<PartyNetworkObj>> g_partyNetworks;
std::vector<std::unique_ptr<PartyEndpointObj>> g_retiredPartyEndpoints;
std::vector<std::unique_ptr<PartyChatObj>> g_partyChats;
std::vector<std::unique_ptr<PartyBatch>> g_pendingPartyEvents;
std::unordered_map<const void*, std::unique_ptr<PartyBatch>> g_inflightPartyBatches;

PartyError PartyFail(const char* fn, const char* reason = "") {
    ReFixLog("[PlayFab-Party] Warning: %s returned 1%s%s", fn, (reason && reason[0]) ? " - " : "", reason ? reason : "");
    return 1;
}

PartyBatch* NextPartyBatchLocked() {
    auto b = std::make_unique<PartyBatch>();
    PartyBatch* raw = b.get();
    g_pendingPartyEvents.push_back(std::move(b));
    return raw;
}

PartyDeviceObj* GetOrCreateDeviceLocked(uint64_t steamId, bool isLocal) {
    for (auto& d : g_partyDevices) {
        if (d->steamId == steamId && d->isLocal == isLocal) return d.get();
    }
    auto d = std::make_unique<PartyDeviceObj>();
    d->steamId = steamId;
    d->isLocal = isLocal;
    PartyDeviceObj* raw = d.get();
    g_partyDevices.push_back(std::move(d));
    return raw;
}

PartyNetworkObj* FindPartyNetworkLocked(const std::string& netId) {
    for (auto& n : g_partyNetworks) {
        if (!n->destroyed && n->networkId == netId) return n.get();
    }
    return nullptr;
}

bool ValidPartyNetworkLocked(PARTY_NETWORK_HANDLE h) {
    for (auto& n : g_partyNetworks) if ((PARTY_NETWORK_HANDLE)n.get() == h) return true;
    return false;
}

bool ValidActivePartyNetworkLocked(PARTY_NETWORK_HANDLE h) {
    for (auto& n : g_partyNetworks) if ((PARTY_NETWORK_HANDLE)n.get() == h && !n->destroyed) return true;
    return false;
}

bool IsDeviceInAnyActiveNetworkLocked(PartyDeviceObj* dev) {
    for (const auto& n : g_partyNetworks) {
        if (n->destroyed) continue;
        for (PartyDeviceObj* d : n->devices) {
            if (d == dev) return true;
        }
    }
    return false;
}

PartyEndpointObj* FindEndpointByHandleLocked(PARTY_ENDPOINT_HANDLE h, PartyNetworkObj** outNet = nullptr, bool includeRetired = true) {
    for (auto& n : g_partyNetworks) {
        for (auto& e : n->endpoints) {
            if ((PARTY_ENDPOINT_HANDLE)e.get() == h && (includeRetired || !e->destroyed)) {
                if (outNet) *outNet = n.get();
                return e.get();
            }
        }
    }
    if (includeRetired) {
        for (auto& e : g_retiredPartyEndpoints) {
            if ((PARTY_ENDPOINT_HANDLE)e.get() == h) {
                if (outNet) {
                    *outNet = (e->network && ValidPartyNetworkLocked((PARTY_NETWORK_HANDLE)e->network)) ? e->network : nullptr;
                }
                return e.get();
            }
        }
    }
    return nullptr;
}

void RetirePeerEndpointsLocked(PartyNetworkObj* net, uint64_t peerSteamId, bool allEndpoints, bool emitDestroyed) {
    if (!net) return;
    PartyBatch* b = nullptr;
    for (auto it = net->endpoints.begin(); it != net->endpoints.end();) {
        PartyEndpointObj* ep = it->get();
        const bool match = allEndpoints || (!ep->isLocal && ep->ownerSteamId == peerSteamId);
        if (match) {
            ep->destroyed = true;
            if (emitDestroyed) {
                if (!b) b = NextPartyBatchLocked();
                auto* sc = b->Alloc<PARTY_ENDPOINT_DESTROYED_STATE_CHANGE>();
                sc->stateChange.stateChangeType = PARTY_SC_ENDPOINT_DESTROYED;
                sc->network = (PARTY_NETWORK_HANDLE)net;
                sc->endpoint = (PARTY_ENDPOINT_HANDLE)ep;
                sc->reason = 1; // Disconnected
                b->ptrs.push_back(&sc->stateChange);
            }
            g_retiredPartyEndpoints.push_back(std::move(*it));
            it = net->endpoints.erase(it);
        } else {
            ++it;
        }
    }
}

void RemoveRemoteDeviceLocked(PartyNetworkObj* net, uint64_t peerSteamId, bool allRemote, bool emitEvents) {
    if (!net) return;
    PartyBatch* b = nullptr;
    for (auto dit = net->devices.begin(); dit != net->devices.end();) {
        PartyDeviceObj* d = *dit;
        if (d && !d->isLocal && (allRemote || d->steamId == peerSteamId)) {
            dit = net->devices.erase(dit);
            if (emitEvents) {
                if (!b) b = NextPartyBatchLocked();
                auto* sc = b->Alloc<PARTY_REMOTE_DEVICE_LEFT_NETWORK_STATE_CHANGE>();
                sc->stateChange.stateChangeType = PARTY_SC_REMOTE_DEVICE_LEFT_NETWORK;
                sc->reason = 1;
                sc->device = (PARTY_DEVICE_HANDLE)d;
                sc->network = (PARTY_NETWORK_HANDLE)net;
                b->ptrs.push_back(&sc->stateChange);
                if (!IsDeviceInAnyActiveNetworkLocked(d)) {
                    auto* sc2 = b->Alloc<PARTY_REMOTE_DEVICE_DESTROYED_STATE_CHANGE>();
                    sc2->stateChange.stateChangeType = PARTY_SC_REMOTE_DEVICE_DESTROYED;
                    sc2->device = (PARTY_DEVICE_HANDLE)d;
                    b->ptrs.push_back(&sc2->stateChange);
                }
            }
        } else {
            ++dit;
        }
    }
}

PartyInvitationObj* AddInvitationLocked(PartyNetworkObj* net, const std::string& id, const std::string& creatorEntId, uint32_t revocability = 0) {
    if (!net) return nullptr;
    for (auto& existing : net->invitations) {
        if (existing->id == id) return existing.get();
    }
    auto inv = std::make_unique<PartyInvitationObj>();
    inv->id = id.empty() ? net->networkId : id;
    inv->creatorEntityId = creatorEntId;
    inv->cfg.identifier = inv->id.c_str();
    inv->cfg.revocability = revocability;
    inv->cfg.entityIdCount = 0;
    inv->cfg.entityIds = nullptr;
    PartyInvitationObj* raw = inv.get();
    net->invitations.push_back(std::move(inv));
    return raw;
}

PartyInvitationObj* FindInvitationByHandleLocked(PARTY_INVITATION_HANDLE h) {
    for (auto& n : g_partyNetworks) {
        for (auto& inv : n->invitations) {
            if ((PARTY_INVITATION_HANDLE)inv.get() == h) return inv.get();
        }
    }
    return nullptr;
}

PartyChatObj* FindChatControlByHandleLocked(PARTY_CHAT_CONTROL_HANDLE h) {
    for (auto& c : g_partyChats) {
        if ((PARTY_CHAT_CONTROL_HANDLE)c.get() == h) return c.get();
    }
    return nullptr;
}

void SendPartyEndpointsToPeer(PartyNetworkObj* net, uint64_t targetSteamId) {
    if (!net || net->destroyed) return;
    std::vector<uint8_t> pkt;
    WriteStr(pkt, net->networkId);
    uint32_t localCount = 0;
    for (const auto& ep : net->endpoints) {
        if (!ep->destroyed && ep->ownerSteamId == transport::LocalSteamId()) ++localCount;
    }
    WriteU32(pkt, localCount);
    for (const auto& ep : net->endpoints) {
        if (!ep->destroyed && ep->ownerSteamId == transport::LocalSteamId()) {
            WriteU16(pkt, ep->uniqueId);
            WriteU64(pkt, ep->ownerSteamId);
            WriteStr(pkt, ep->entityId);
        }
    }
    if (localCount > 0) transport::SendToPeer(targetSteamId, transport::MSG_PARTY_ENDPOINTS, pkt.data(), (uint32_t)pkt.size(), true);
}

void BroadcastPartyEndpointsLocked(PartyNetworkObj* net) {
    if (!net || net->destroyed) return;
    bool sentToHost = false;
    const uint64_t selfSid = transport::LocalSteamId();
    for (PartyDeviceObj* d : net->devices) {
        if (!d->isLocal && d->steamId != 0) {
            SendPartyEndpointsToPeer(net, d->steamId);
            if (d->steamId == net->hostSteamId) sentToHost = true;
        }
    }
    if (!sentToHost && !net->isHost && net->hostSteamId != 0 && net->hostSteamId != selfSid) {
        SendPartyEndpointsToPeer(net, net->hostSteamId);
    }
}

void RegisterRemoteEndpointLocked(PartyNetworkObj* net, uint16_t uniqueId, uint64_t ownerSteamId, const std::string& entityId) {
    if (!net || net->destroyed) return;
    for (const auto& ep : net->endpoints) {
        if (!ep->destroyed && ep->uniqueId == uniqueId && ep->ownerSteamId == ownerSteamId) return;
    }
    bool newDev = true;
    for (PartyDeviceObj* d : net->devices) {
        if (d->steamId == ownerSteamId) { newDev = false; break; }
    }
    if (newDev) {
        PartyDeviceObj* rd = GetOrCreateDeviceLocked(ownerSteamId, false);
        net->devices.push_back(rd);
        PartyBatch* bd = NextPartyBatchLocked();
        auto* sc1 = bd->Alloc<PARTY_REMOTE_DEVICE_CREATED_STATE_CHANGE>();
        sc1->stateChange.stateChangeType = PARTY_SC_REMOTE_DEVICE_CREATED;
        sc1->device = (PARTY_DEVICE_HANDLE)rd;
        bd->ptrs.push_back(&sc1->stateChange);

        auto* sc2 = bd->Alloc<PARTY_REMOTE_DEVICE_JOINED_NETWORK_STATE_CHANGE>();
        sc2->stateChange.stateChangeType = PARTY_SC_REMOTE_DEVICE_JOINED_NETWORK;
        sc2->device = (PARTY_DEVICE_HANDLE)rd;
        sc2->network = (PARTY_NETWORK_HANDLE)net;
        bd->ptrs.push_back(&sc2->stateChange);
    }

    auto ep = std::make_unique<PartyEndpointObj>();
    ep->uniqueId = uniqueId;
    ep->ownerSteamId = ownerSteamId;
    ep->entityId = entityId.empty() ? http::EntityIdFromSteamId(ownerSteamId) : entityId;
    ep->isLocal = false;
    ep->network = net;
    PartyEndpointObj* raw = ep.get();
    net->endpoints.push_back(std::move(ep));

    PartyBatch* b = NextPartyBatchLocked();
    auto* sc = b->Alloc<PARTY_ENDPOINT_CREATED_STATE_CHANGE>();
    sc->stateChange.stateChangeType = PARTY_SC_ENDPOINT_CREATED;
    sc->network = (PARTY_NETWORK_HANDLE)net;
    sc->endpoint = (PARTY_ENDPOINT_HANDLE)raw;
    b->ptrs.push_back(&sc->stateChange);
    ReFixLog("[PlayFab-Party] Remote endpoint %u created from peer %llu on network %s",
             (unsigned)uniqueId, (unsigned long long)ownerSteamId, net->networkId.c_str());
}

// Runs on the ILanCore transport thread.
void QueueJoinCompletedLocked(LobbyObj* l, const std::string& entId, void* asyncCtx, bool arranged) {
    LobbyBatch* b = NextLobbyBatchLocked();
    if (arranged) {
        auto* sc = b->Alloc<PFLobbyJoinArrangedLobbyCompletedStateChange>();
        sc->stateChangeType = PFLobbyStateChangeType::JoinArrangedLobbyCompleted;
        sc->result = S_OK;
        sc->newMember = PFEntityKey{ b->KeepStr(entId), kTitlePlayerType };
        sc->asyncContext = asyncCtx;
        sc->lobby = (PFLobbyHandle)l;
        b->ptrs.push_back(sc);
    } else {
        auto* sc = b->Alloc<PFLobbyJoinLobbyCompletedStateChange>();
        sc->stateChangeType = PFLobbyStateChangeType::JoinLobbyCompleted;
        sc->result = S_OK;
        sc->newMember = PFEntityKey{ b->KeepStr(entId), kTitlePlayerType };
        sc->asyncContext = asyncCtx;
        sc->lobby = (PFLobbyHandle)l;
        b->ptrs.push_back(sc);
    }
    ReFixLog("[PlayFab-MP] JoinLobbyCompleted lob=%s asyncCtx=%p arranged=%d",
             l ? l->lobbyId.c_str() : "", asyncCtx, arranged ? 1 : 0);
}

void OnPlayFabPacket(uint64_t senderSteamId, uint8_t msgType, const uint8_t* payload, uint32_t len) {
    Reader r{ payload, payload + len };
    switch (msgType) {
        case transport::MSG_LOBBY_QUERY: {
            std::lock_guard<std::mutex> lock(g_pfMu);
            for (const auto& up : g_lobbies) {
                if (up->hostSteamId == transport::LocalSteamId()) {
                    auto bytes = SerializeLobby(*up);
                    transport::SendToPeer(senderSteamId, transport::MSG_LOBBY_ANNOUNCE, bytes.data(), (uint32_t)bytes.size(), true);
                }
            }
            break;
        }
        case transport::MSG_LOBBY_ANNOUNCE: {
            auto lob = std::make_unique<LobbyObj>();
            if (!DeserializeLobby(r, *lob)) break;
            lob->ownerKey = PFEntityKey{ lob->ownerEntityId.c_str(), kTitlePlayerType };
            lob->lastSeenMs = GetTickCount64();
            std::lock_guard<std::mutex> lock(g_pfMu);
            g_discoveredLobbies[lob->lobbyId] = lob.get();
            bool updated = false;
            for (auto& ex : g_lobbies) {
                if (ex->lobbyId == lob->lobbyId) {
                    if (ex->hostSteamId != transport::LocalSteamId()) {
                        *ex = *lob;
                        ex->ownerKey = PFEntityKey{ ex->ownerEntityId.c_str(), kTitlePlayerType };
                    }
                    updated = true;
                    break;
                }
            }
            if (!updated) {
                ReFixLog("[PlayFab-MP] Discovered remote lobby %s from host %llu (policy=%u, searchProps=%zu)",
                         lob->lobbyId.c_str(), (unsigned long long)lob->hostSteamId,
                         (unsigned)lob->accessPolicy, lob->searchProps.size());
                g_lobbies.push_back(std::move(lob));
                g_discoveredLobbies[g_lobbies.back()->lobbyId] = g_lobbies.back().get();
            }
            break;
        }
        case transport::MSG_LOBBY_JOIN: {
            std::string lobId = r.Str();
            std::string memberEntId = r.Str();
            std::map<std::string, std::string> memberProps;
            r.Map(memberProps);
            if (!r.ok) break;
            std::lock_guard<std::mutex> lock(g_pfMu);
            LobbyObj* l = FindLobbyById(lobId);
            if (!l || l->hostSteamId != transport::LocalSteamId()) break;
            bool exists = false;
            for (auto& m : l->members) {
                if (m.entityId == memberEntId) {
                    m.steamId = senderSteamId;
                    m.props = memberProps;
                    exists = true;
                    break;
                }
            }
            if (!exists) {
                l->members.push_back(LobbyMember{ senderSteamId, memberEntId, memberProps });
                LobbyBatch* b = NextLobbyBatchLocked();
                auto* sc = b->Alloc<PFLobbyMemberAddedStateChange>();
                sc->stateChangeType = PFLobbyStateChangeType::MemberAdded;
                sc->lobby = (PFLobbyHandle)l;
                sc->member = PFEntityKey{ b->KeepStr(memberEntId), kTitlePlayerType };
                b->ptrs.push_back(sc);
            }
            auto snap = SerializeLobby(*l);
            transport::SendToPeer(senderSteamId, transport::MSG_LOBBY_JOIN_ACK, snap.data(), (uint32_t)snap.size(), true);
            for (const auto& m : l->members) {
                if (m.steamId != 0 && m.steamId != transport::LocalSteamId() && m.steamId != senderSteamId) {
                    transport::SendToPeer(m.steamId, transport::MSG_LOBBY_UPDATE, snap.data(), (uint32_t)snap.size(), true);
                }
            }
            break;
        }
        case transport::MSG_LOBBY_JOIN_ACK:
        case transport::MSG_LOBBY_UPDATE: {
            LobbyObj snap;
            if (!DeserializeLobby(r, snap)) break;
            std::lock_guard<std::mutex> lock(g_pfMu);
            LobbyObj* l = FindLobbyById(snap.lobbyId);
            if (!l) {
                auto created = std::make_unique<LobbyObj>(snap);
                l = created.get();
                g_lobbies.push_back(std::move(created));
            } else {
                std::vector<std::string> changedKeys;
                for (const auto& [k, v] : snap.lobbyProps) {
                    auto it = l->lobbyProps.find(k);
                    if (it == l->lobbyProps.end() || it->second != v) changedKeys.push_back(k);
                }
                for (const auto& m : snap.members) {
                    bool had = false;
                    for (const auto& em : l->members) if (em.entityId == m.entityId) { had = true; break; }
                    if (!had && msgType == transport::MSG_LOBBY_UPDATE) {
                        LobbyBatch* bm = NextLobbyBatchLocked();
                        auto* sc = bm->Alloc<PFLobbyMemberAddedStateChange>();
                        sc->stateChangeType = PFLobbyStateChangeType::MemberAdded;
                        sc->lobby = (PFLobbyHandle)l;
                        sc->member = PFEntityKey{ bm->KeepStr(m.entityId), kTitlePlayerType };
                        bm->ptrs.push_back(sc);
                    }
                }
                *l = snap;
                l->ownerKey = PFEntityKey{ l->ownerEntityId.c_str(), kTitlePlayerType };
                if (msgType == transport::MSG_LOBBY_UPDATE && !changedKeys.empty()) {
                    QueueLobbyUpdatedLocked(l, changedKeys, {});
                }
            }
            l->ownerKey = PFEntityKey{ l->ownerEntityId.c_str(), kTitlePlayerType };
            if (msgType == transport::MSG_LOBBY_JOIN_ACK) {
                PendingJoinReq req{};
                auto itJoin = g_pendingJoins.find(snap.lobbyId);
                if (itJoin != g_pendingJoins.end()) {
                    req = itJoin->second;
                    g_pendingJoins.erase(itJoin);
                }
                QueueJoinCompletedLocked(l, http::EntityIdFromSteamId(transport::LocalSteamId()), req.asyncCtx, req.arranged);
                // Real PlayFab delivers initial lobby/search properties via PFLobbyUpdated after JoinLobbyCompleted,
                // even when a prior FindLobbies snapshot already cached discovery metadata.
                std::vector<std::string> allLobbyKeys, allSearchKeys;
                allLobbyKeys.reserve(l->lobbyProps.size());
                allSearchKeys.reserve(l->searchProps.size());
                for (const auto& [k, _] : l->lobbyProps) allLobbyKeys.push_back(k);
                for (const auto& [k, _] : l->searchProps) allSearchKeys.push_back(k);
                if (!allLobbyKeys.empty() || !allSearchKeys.empty()) {
                    QueueLobbyUpdatedLocked(l, allLobbyKeys, allSearchKeys);
                }
                ReFixLog("[PlayFab-MP] Delivered initial Updated for joined lobby %s (lobbyProps=%zu, searchProps=%zu)",
                         l->lobbyId.c_str(), allLobbyKeys.size(), allSearchKeys.size());
            }
            break;
        }
        case transport::MSG_LOBBY_LEAVE: {
            std::string lobId = r.Str();
            std::string entId = r.Str();
            if (!r.ok) break;
            std::lock_guard<std::mutex> lock(g_pfMu);
            LobbyObj* l = FindLobbyById(lobId);
            if (!l) break;
            for (auto it = l->members.begin(); it != l->members.end(); ++it) {
                if (it->entityId == entId) {
                    l->members.erase(it);
                    LobbyBatch* b = NextLobbyBatchLocked();
                    auto* sc = b->Alloc<PFLobbyMemberRemovedStateChange>();
                    sc->stateChangeType = PFLobbyStateChangeType::MemberRemoved;
                    sc->lobby = (PFLobbyHandle)l;
                    sc->member = PFEntityKey{ b->KeepStr(entId), kTitlePlayerType };
                    sc->reason = PFLobbyMemberRemovedReason::RemoteUserLeftLobby;
                    b->ptrs.push_back(sc);
                    break;
                }
            }
            break;
        }
        case transport::MSG_PARTY_JOIN: {
            std::string netId = r.Str();
            if (!r.ok) break;
            std::lock_guard<std::mutex> lock(g_partyMu);
            PartyNetworkObj* net = FindPartyNetworkLocked(netId);
            if (!net) break;
            // Clean up any stale remote endpoints left over from a prior connection by this peer.
            RetirePeerEndpointsLocked(net, senderSteamId, false, true);
            PartyDeviceObj* rd = GetOrCreateDeviceLocked(senderSteamId, false);
            bool devAdded = true;
            for (auto* d : net->devices) if (d == rd) { devAdded = false; break; }
            if (devAdded) {
                net->devices.push_back(rd);
                PartyBatch* b = NextPartyBatchLocked();
                auto* sc1 = b->Alloc<PARTY_REMOTE_DEVICE_CREATED_STATE_CHANGE>();
                sc1->stateChange.stateChangeType = PARTY_SC_REMOTE_DEVICE_CREATED;
                sc1->device = (PARTY_DEVICE_HANDLE)rd;
                b->ptrs.push_back(&sc1->stateChange);

                auto* sc2 = b->Alloc<PARTY_REMOTE_DEVICE_JOINED_NETWORK_STATE_CHANGE>();
                sc2->stateChange.stateChangeType = PARTY_SC_REMOTE_DEVICE_JOINED_NETWORK;
                sc2->device = (PARTY_DEVICE_HANDLE)rd;
                sc2->network = (PARTY_NETWORK_HANDLE)net;
                b->ptrs.push_back(&sc2->stateChange);
            }
            std::vector<const PartyEndpointObj*> activeEps;
            for (const auto& ep : net->endpoints) {
                if (!ep->destroyed) activeEps.push_back(ep.get());
            }
            std::vector<uint8_t> ack;
            WriteStr(ack, net->networkId);
            WriteU32(ack, (uint32_t)activeEps.size());
            for (const auto* ep : activeEps) {
                WriteU16(ack, ep->uniqueId);
                WriteU64(ack, ep->ownerSteamId);
                WriteStr(ack, ep->entityId);
            }
            ReFixLog("[PlayFab-Party] MSG_PARTY_JOIN from %llu net=%s (localEps=%zu)",
                     (unsigned long long)senderSteamId, net->networkId.c_str(), activeEps.size());
            transport::SendToPeer(senderSteamId, transport::MSG_PARTY_JOIN_ACK, ack.data(), (uint32_t)ack.size(), true);
            break;
        }
        case transport::MSG_PARTY_JOIN_ACK:
        case transport::MSG_PARTY_ENDPOINTS: {
            std::string netId = r.Str();
            uint32_t count = r.U32();
            if (!r.ok || count > 256) break;
            std::lock_guard<std::mutex> lock(g_partyMu);
            PartyNetworkObj* net = FindPartyNetworkLocked(netId);
            ReFixLog("[PlayFab-Party] %s from %llu net=%s found=%d eps=%u",
                     msgType == transport::MSG_PARTY_JOIN_ACK ? "MSG_PARTY_JOIN_ACK" : "MSG_PARTY_ENDPOINTS",
                     (unsigned long long)senderSteamId, netId.c_str(), net ? 1 : 0, count);
            if (!net) break;
            for (uint32_t i = 0; i < count && r.ok; ++i) {
                uint16_t uid = r.U16();
                uint64_t ownerSid = r.U64();
                std::string entId = r.Str();
                if (ownerSid != 0 && ownerSid != transport::LocalSteamId()) {
                    RegisterRemoteEndpointLocked(net, uid, ownerSid, entId);
                }
            }
            if (msgType == transport::MSG_PARTY_JOIN_ACK && senderSteamId != 0 && senderSteamId != transport::LocalSteamId()) {
                SendPartyEndpointsToPeer(net, senderSteamId);
            }
            break;
        }
        case transport::MSG_PARTY_DATA: {
            std::string netId = r.Str();
            uint16_t senderUid = r.U16();
            uint16_t targetUid = r.U16();
            uint32_t recvOpts = r.U32();
            uint32_t dataLen = r.U32();
            if (!r.ok || r.p + dataLen > r.end) break;
            const uint8_t* msgBytes = r.p;

            std::lock_guard<std::mutex> lock(g_partyMu);
            PartyNetworkObj* net = FindPartyNetworkLocked(netId);
            if (!net) break;
            PartyEndpointObj* senderEp = nullptr;
            for (const auto& ep : net->endpoints) {
                if (!ep->destroyed && !ep->isLocal && ep->ownerSteamId == senderSteamId && ep->uniqueId == senderUid) {
                    senderEp = ep.get();
                    break;
                }
            }
            if (!senderEp) {
                RegisterRemoteEndpointLocked(net, senderUid, senderSteamId, "");
                for (const auto& ep : net->endpoints) {
                    if (!ep->destroyed && !ep->isLocal && ep->ownerSteamId == senderSteamId && ep->uniqueId == senderUid) {
                        senderEp = ep.get();
                        break;
                    }
                }
            }
            std::vector<PARTY_ENDPOINT_HANDLE> receivers;
            for (const auto& ep : net->endpoints) {
                if (!ep->destroyed && ep->isLocal && (targetUid == 0 || ep->uniqueId == targetUid)) {
                    receivers.push_back((PARTY_ENDPOINT_HANDLE)ep.get());
                }
            }
            if (!senderEp || receivers.empty()) break;

            PartyBatch* b = NextPartyBatchLocked();
            auto* sc = b->Alloc<PARTY_ENDPOINT_MESSAGE_RECEIVED_STATE_CHANGE>();
            sc->stateChange.stateChangeType = PARTY_SC_ENDPOINT_MESSAGE_RECEIVED;
            sc->network = (PARTY_NETWORK_HANDLE)net;
            sc->senderEndpoint = (PARTY_ENDPOINT_HANDLE)senderEp;
            sc->receiverEndpointCount = (uint32_t)receivers.size();
            sc->receiverEndpoints = b->Alloc<PARTY_ENDPOINT_HANDLE>(receivers.size());
            memcpy(sc->receiverEndpoints, receivers.data(), sizeof(PARTY_ENDPOINT_HANDLE) * receivers.size());
            sc->options = recvOpts;
            sc->messageSize = dataLen;
            sc->messageBuffer = b->AllocBytes(msgBytes, dataLen);
            b->ptrs.push_back(&sc->stateChange);
            break;
        }
        case transport::MSG_PARTY_LEAVE: {
            std::string netId = r.Str();
            if (!r.ok) break;
            std::lock_guard<std::mutex> lock(g_partyMu);
            PartyNetworkObj* net = FindPartyNetworkLocked(netId);
            if (!net) break;
            // Keep retired endpoints alive until FinishProcessingStateChanges so
            // PARTY_SC_ENDPOINT_DESTROYED handlers can query PartyEndpointGetEntityId/etc.
            RetirePeerEndpointsLocked(net, senderSteamId, false, true);
            RemoveRemoteDeviceLocked(net, senderSteamId, false, true);
            ReFixLog("[PlayFab-Party] MSG_PARTY_LEAVE from %llu net=%s (remainingEps=%zu, remainingDevs=%zu)",
                     (unsigned long long)senderSteamId, net->networkId.c_str(),
                     net->endpoints.size(), net->devices.size());
            break;
        }
    }
}

// PlayFabMultiplayerWin.dll detours.
HRESULT __stdcall Hook_PFMultiplayerInitialize(const char* playFabTitleId, PFMultiplayerHandle* handle) {
    if (!handle) return E_POINTER;
    *handle = (PFMultiplayerHandle)&g_pfHandleDummy;
    ReFixLog("[PlayFab-MP] PFMultiplayerInitialize(title='%s')", playFabTitleId ? playFabTitleId : "");
    return S_OK;
}

HRESULT __stdcall Hook_PFMultiplayerUninitialize(PFMultiplayerHandle) {
    std::lock_guard<std::mutex> lock(g_pfMu);
    g_lobbies.clear();
    g_pendingLobbyEvents.clear();
    g_inflightLobbyBatches.clear();
    return S_OK;
}

HRESULT __stdcall Hook_PFMultiplayerSetEntityToken(PFMultiplayerHandle, const PFEntityKey* entity, const char* entityToken) {
    if (!entity || !entity->id) return E_INVALIDARG;
    std::lock_guard<std::mutex> lock(g_pfMu);
    g_entityTokens[entity->id] = entityToken ? entityToken : "";
    return S_OK;
}

const char* __stdcall Hook_PFMultiplayerGetErrorMessage(HRESULT err) {
    static char buf[64];
    if (SUCCEEDED(err)) return "Succeeded";
    sprintf_s(buf, "PlayFabMultiplayer error 0x%08lx", (unsigned long)err);
    return buf;
}

HRESULT __stdcall Hook_PFMultiplayerStartProcessingLobbyStateChanges(
    PFMultiplayerHandle, uint32_t* stateChangeCount, const PFLobbyStateChange* const** stateChanges) {
    if (!stateChangeCount || !stateChanges) return E_POINTER;
    *stateChangeCount = 0;
    *stateChanges = nullptr;

    std::lock_guard<std::mutex> lock(g_pfMu);
    const uint64_t nowMs = GetTickCount64();
    static uint64_t s_lastAnnounceMs = 0;
    if (nowMs - s_lastAnnounceMs >= 2500) {
        s_lastAnnounceMs = nowMs;
        const uint64_t selfSid = transport::LocalSteamId();
        for (const auto& up : g_lobbies) {
            if (up->hostSteamId == selfSid) {
                auto bytes = SerializeLobby(*up);
                transport::Broadcast(transport::MSG_LOBBY_ANNOUNCE, bytes.data(), (uint32_t)bytes.size(), true);
            }
        }
    }

    if (g_pendingFind.active) {
        std::vector<const LobbyObj*> matches;
        bool hasRemoteMatch = false;
        for (const auto& up : g_lobbies) {
            if (MatchesLobbyFilter(*up, g_pendingFind.filterString)) {
                matches.push_back(up.get());
                if (up->hostSteamId != transport::LocalSteamId()) hasRemoteMatch = true;
            }
        }
        const bool peersEmpty = transport::AllPeerSteamIds().empty();
        const bool earlyReady = (nowMs >= g_pendingFind.startMs + 120) && (hasRemoteMatch || peersEmpty);
        if (nowMs < g_pendingFind.deadlineMs && !earlyReady) {
            // Re-send query halfway through in case initial multicast peer table was warming up
            if (nowMs >= g_pendingFind.startMs + 180 && nowMs <= g_pendingFind.startMs + 220) {
                transport::Broadcast(transport::MSG_LOBBY_QUERY, nullptr, 0, true);
            }
        } else {
            g_pendingFind.active = false;
            LobbyBatch* fb = NextLobbyBatchLocked();
            auto* fsc = fb->Alloc<PFLobbyFindLobbiesCompletedStateChange>();
            fsc->stateChangeType = PFLobbyStateChangeType::FindLobbiesCompleted;
            fsc->result = S_OK;
            fsc->searchingEntity = PFEntityKey{ fb->KeepStr(g_pendingFind.searcherId), kTitlePlayerType };
            fsc->asyncContext = g_pendingFind.asyncCtx;

            if (!matches.empty()) {
                auto* res = fb->Alloc<PFLobbySearchResult>(matches.size());
                for (size_t i = 0; i < matches.size(); ++i) {
                    const LobbyObj* l = matches[i];
                    res[i].lobbyId = fb->KeepStr(l->lobbyId);
                    res[i].connectionString = fb->KeepStr(l->connectionString);
                    auto* okKey = fb->Alloc<PFEntityKey>();
                    okKey->id = fb->KeepStr(l->ownerEntityId);
                    okKey->type = kTitlePlayerType;
                    res[i].ownerEntity = okKey;
                    res[i].maxMemberCount = l->maxMemberCount;
                    res[i].currentMemberCount = (uint32_t)l->members.size();
                    if (!l->searchProps.empty()) {
                        const char** ks = fb->Alloc<const char*>(l->searchProps.size());
                        const char** vs = fb->Alloc<const char*>(l->searchProps.size());
                        size_t idx = 0;
                        for (const auto& [k, v] : l->searchProps) {
                            ks[idx] = fb->KeepStr(k);
                            vs[idx] = fb->KeepStr(v);
                            ++idx;
                        }
                        res[i].searchPropertyCount = (uint32_t)l->searchProps.size();
                        res[i].searchPropertyKeys = ks;
                        res[i].searchPropertyValues = vs;
                    }
                    res[i].membershipLock = l->lockState;
                }
                fsc->searchResultCount = (uint32_t)matches.size();
                fsc->searchResults = res;
            }
            ReFixLog("[PlayFab-MP] FindLobbiesCompleted filter='%s' -> %zu match(es) (knownLobbies=%zu, peers=%zu)",
                     g_pendingFind.filterString.c_str(), matches.size(), g_lobbies.size(),
                     transport::AllPeerSteamIds().size());
            fb->ptrs.push_back(fsc);
        }
    }

    if (g_pendingLobbyEvents.empty()) return S_OK;
    auto merged = std::make_unique<LobbyBatch>();
    for (auto& b : g_pendingLobbyEvents) {
        merged->ptrs.insert(merged->ptrs.end(), b->ptrs.begin(), b->ptrs.end());
        for (auto& a : b->allocs) merged->allocs.push_back(std::move(a));
    }
    g_pendingLobbyEvents.clear();
    *stateChangeCount = (uint32_t)merged->ptrs.size();
    *stateChanges = merged->ptrs.data();
    g_inflightLobbyBatches[merged->ptrs.data()] = std::move(merged);
    return S_OK;
}

HRESULT __stdcall Hook_PFMultiplayerFinishProcessingLobbyStateChanges(
    PFMultiplayerHandle, uint32_t, const PFLobbyStateChange* const* stateChanges) {
    if (!stateChanges) return S_OK;
    std::lock_guard<std::mutex> lock(g_pfMu);
    g_inflightLobbyBatches.erase(stateChanges);
    return S_OK;
}

HRESULT __stdcall Hook_PFMultiplayerCreateAndJoinLobby(
    PFMultiplayerHandle, const PFEntityKey* creator, const PFLobbyCreateConfiguration* createCfg,
    const PFLobbyJoinConfiguration* joinCfg, void* asyncContext, PFLobbyHandle* lobby) {
    if (!creator || !createCfg) return E_INVALIDARG;
    const uint64_t selfSid = transport::LocalSteamId();
    auto l = std::make_unique<LobbyObj>();
    l->lobbyId = MakeGuidString(selfSid);
    l->connectionString = MakeConnStr(selfSid, l->lobbyId);
    l->hostSteamId = selfSid;
    l->ownerEntityId = creator->id ? creator->id : http::EntityIdFromSteamId(selfSid);
    l->ownerKey = PFEntityKey{ l->ownerEntityId.c_str(), kTitlePlayerType };
    l->maxMemberCount = createCfg->maxMemberCount ? createCfg->maxMemberCount : 8;
    l->migrationPolicy = createCfg->ownerMigrationPolicy;
    l->accessPolicy = createCfg->accessPolicy;
    l->restrictInvites = createCfg->restrictInvitesToLobbyOwner;

    for (uint32_t i = 0; i < createCfg->searchPropertyCount; ++i) {
        if (createCfg->searchPropertyKeys && createCfg->searchPropertyKeys[i]) {
            l->searchProps[createCfg->searchPropertyKeys[i]] =
                (createCfg->searchPropertyValues && createCfg->searchPropertyValues[i]) ? createCfg->searchPropertyValues[i] : "";
        }
    }
    for (uint32_t i = 0; i < createCfg->lobbyPropertyCount; ++i) {
        if (createCfg->lobbyPropertyKeys && createCfg->lobbyPropertyKeys[i]) {
            l->lobbyProps[createCfg->lobbyPropertyKeys[i]] =
                (createCfg->lobbyPropertyValues && createCfg->lobbyPropertyValues[i]) ? createCfg->lobbyPropertyValues[i] : "";
        }
    }
    LobbyMember me{ selfSid, l->ownerEntityId, {} };
    if (joinCfg) {
        for (uint32_t i = 0; i < joinCfg->memberPropertyCount; ++i) {
            if (joinCfg->memberPropertyKeys && joinCfg->memberPropertyKeys[i]) {
                me.props[joinCfg->memberPropertyKeys[i]] =
                    (joinCfg->memberPropertyValues && joinCfg->memberPropertyValues[i]) ? joinCfg->memberPropertyValues[i] : "";
            }
        }
    }
    l->members.push_back(std::move(me));

    std::lock_guard<std::mutex> lock(g_pfMu);
    LobbyObj* raw = l.get();
    g_lobbies.push_back(std::move(l));
    if (lobby) *lobby = (PFLobbyHandle)raw;

    LobbyBatch* b = NextLobbyBatchLocked();
    auto* sc = b->Alloc<PFLobbyCreateAndJoinLobbyCompletedStateChange>();
    sc->stateChangeType = PFLobbyStateChangeType::CreateAndJoinLobbyCompleted;
    sc->result = S_OK;
    sc->asyncContext = asyncContext;
    sc->lobby = (PFLobbyHandle)raw;
    b->ptrs.push_back(sc);

    auto snap = SerializeLobby(*raw);
    transport::Broadcast(transport::MSG_LOBBY_ANNOUNCE, snap.data(), (uint32_t)snap.size(), true);

    std::string lobbyKeys, searchKeys;
    for (const auto& [k, _] : raw->lobbyProps) {
        if (!lobbyKeys.empty()) lobbyKeys += ",";
        lobbyKeys += k;
    }
    for (const auto& [k, _] : raw->searchProps) {
        if (!searchKeys.empty()) searchKeys += ",";
        searchKeys += k;
    }
    ReFixLog("[PlayFab-MP] Created lobby %s (max=%u, policy=%u, searchProps=%zu[%s], lobbyProps=%zu[%s], conn='%s')",
             raw->lobbyId.c_str(), raw->maxMemberCount, (unsigned)raw->accessPolicy,
             raw->searchProps.size(), searchKeys.c_str(),
             raw->lobbyProps.size(), lobbyKeys.c_str(), raw->connectionString.c_str());
    return S_OK;
}

HRESULT __stdcall Hook_PFMultiplayerFindLobbies(
    PFMultiplayerHandle, const PFEntityKey* searchingEntity, const PFLobbySearchConfiguration* searchCfg, void* asyncContext) {
    if (!searchingEntity) return E_INVALIDARG;
    std::lock_guard<std::mutex> lock(g_pfMu);
    const uint64_t nowMs = GetTickCount64();
    const uint64_t selfSid = transport::LocalSteamId();
    // Prune only stale (>15s) remote lobbies instead of wiping active peer discoveries before querying
    for (auto it = g_lobbies.begin(); it != g_lobbies.end();) {
        if ((*it)->hostSteamId != selfSid && (*it)->lastSeenMs != 0 && (nowMs - (*it)->lastSeenMs) > 15000) {
            it = g_lobbies.erase(it);
        } else {
            ++it;
        }
    }
    g_discoveredLobbies.clear();
    g_pendingFind.active = true;
    g_pendingFind.startMs = nowMs;
    g_pendingFind.deadlineMs = nowMs + 420;
    g_pendingFind.searcherId = searchingEntity->id ? searchingEntity->id : http::EntityIdFromSteamId(selfSid);
    g_pendingFind.filterString = (searchCfg && searchCfg->filterString) ? searchCfg->filterString : "";
    g_pendingFind.asyncCtx = asyncContext;
    ReFixLog("[PlayFab-MP] FindLobbies filter='%s' (peers=%zu)",
             g_pendingFind.filterString.c_str(), transport::AllPeerSteamIds().size());
    transport::Broadcast(transport::MSG_LOBBY_QUERY, nullptr, 0, true);
    return S_OK;
}

static HRESULT JoinLobbyInternal(
    PFMultiplayerHandle, const PFEntityKey* newMember, const char* connectionString,
    const PFLobbyJoinConfiguration* config, void* asyncContext, PFLobbyHandle* lobby, bool isArranged) {
    if (!newMember || !connectionString) return E_INVALIDARG;
    uint64_t hostSid = 0;
    std::string lobId;
    if (!ParseConnStr(connectionString, hostSid, lobId)) {
        std::lock_guard<std::mutex> lock(g_pfMu);
        for (const auto& up : g_lobbies) {
            if (up->connectionString == connectionString || up->lobbyId == connectionString) {
                hostSid = up->hostSteamId;
                lobId = up->lobbyId;
                break;
            }
        }
    }
    if (!hostSid || lobId.empty()) return E_FAIL;

    std::lock_guard<std::mutex> lock(g_pfMu);
    LobbyObj* l = FindLobbyById(lobId);
    if (!l) {
        auto created = std::make_unique<LobbyObj>();
        created->lobbyId = lobId;
        created->connectionString = connectionString;
        created->hostSteamId = hostSid;
        created->ownerEntityId = http::EntityIdFromSteamId(hostSid);
        created->ownerKey = PFEntityKey{ created->ownerEntityId.c_str(), kTitlePlayerType };
        l = created.get();
        g_lobbies.push_back(std::move(created));
    }
    if (lobby) *lobby = (PFLobbyHandle)l;

    std::map<std::string, std::string> myProps;
    if (config) {
        for (uint32_t i = 0; i < config->memberPropertyCount; ++i) {
            if (config->memberPropertyKeys && config->memberPropertyKeys[i]) {
                myProps[config->memberPropertyKeys[i]] =
                    (config->memberPropertyValues && config->memberPropertyValues[i]) ? config->memberPropertyValues[i] : "";
            }
        }
    }
    const std::string myEntId = newMember->id ? newMember->id : http::EntityIdFromSteamId(transport::LocalSteamId());
    if (hostSid == transport::LocalSteamId()) {
        QueueJoinCompletedLocked(l, myEntId, asyncContext, isArranged);
        std::vector<std::string> allLobbyKeys, allSearchKeys;
        allLobbyKeys.reserve(l->lobbyProps.size());
        allSearchKeys.reserve(l->searchProps.size());
        for (const auto& [k, _] : l->lobbyProps) allLobbyKeys.push_back(k);
        for (const auto& [k, _] : l->searchProps) allSearchKeys.push_back(k);
        if (!allLobbyKeys.empty() || !allSearchKeys.empty()) {
            QueueLobbyUpdatedLocked(l, allLobbyKeys, allSearchKeys);
        }
        return S_OK;
    }

    g_pendingJoins[lobId] = PendingJoinReq{ asyncContext, isArranged };

    std::vector<uint8_t> pkt;
    WriteStr(pkt, lobId);
    WriteStr(pkt, myEntId);
    WriteMap(pkt, myProps);
    transport::SendToPeer(hostSid, transport::MSG_LOBBY_JOIN, pkt.data(), (uint32_t)pkt.size(), true);
    ReFixLog("[PlayFab-MP] Joining lobby %s on host %llu (asyncCtx=%p, arranged=%d)",
             lobId.c_str(), (unsigned long long)hostSid, asyncContext, isArranged ? 1 : 0);
    return S_OK;
}

HRESULT __stdcall Hook_PFMultiplayerJoinLobby(
    PFMultiplayerHandle h, const PFEntityKey* newMember, const char* connectionString,
    const PFLobbyJoinConfiguration* config, void* asyncContext, PFLobbyHandle* lobby) {
    return JoinLobbyInternal(h, newMember, connectionString, config, asyncContext, lobby, false);
}

HRESULT __stdcall Hook_PFMultiplayerJoinArrangedLobby(
    PFMultiplayerHandle h, const PFEntityKey* newMember, const char* arrangementString,
    const PFLobbyArrangedJoinConfiguration* cfg, void* asyncContext, PFLobbyHandle* lobby) {
    PFLobbyJoinConfiguration jcfg{};
    if (cfg) {
        jcfg.memberPropertyCount = cfg->memberPropertyCount;
        jcfg.memberPropertyKeys = cfg->memberPropertyKeys;
        jcfg.memberPropertyValues = cfg->memberPropertyValues;
    }
    return JoinLobbyInternal(h, newMember, arrangementString, &jcfg, asyncContext, lobby, true);
}

HRESULT __stdcall Hook_PFMultiplayerStartListeningForLobbyInvites(PFMultiplayerHandle, const PFEntityKey* e) {
    std::lock_guard<std::mutex> lock(g_pfMu);
    g_inviteListenerOn = true;
    g_inviteListenerEntityId = (e && e->id) ? e->id : "";
    LobbyBatch* b = NextLobbyBatchLocked();
    auto* sc = b->Alloc<PFLobbyInviteListenerStatusChangedStateChange>();
    sc->stateChangeType = PFLobbyStateChangeType::InviteListenerStatusChanged;
    sc->listeningEntity = PFEntityKey{ b->KeepStr(g_inviteListenerEntityId), kTitlePlayerType };
    b->ptrs.push_back(sc);
    return S_OK;
}

HRESULT __stdcall Hook_PFMultiplayerStopListeningForLobbyInvites(PFMultiplayerHandle, const PFEntityKey*) {
    std::lock_guard<std::mutex> lock(g_pfMu);
    g_inviteListenerOn = false;
    return S_OK;
}

HRESULT __stdcall Hook_PFMultiplayerGetLobbyInviteListenerStatus(
    PFMultiplayerHandle, const PFEntityKey*, PFLobbyInviteListenerStatus* status) {
    if (!status) return E_POINTER;
    *status = g_inviteListenerOn ? PFLobbyInviteListenerStatus::Listening : PFLobbyInviteListenerStatus::NotListening;
    return S_OK;
}

HRESULT __stdcall Hook_PFLobbyGetLobbyId(PFLobbyHandle lobby, const char** id) {
    std::lock_guard<std::mutex> lock(g_pfMu);
    LobbyObj* l = FindLobbyByHandle(lobby);
    if (!l || !id) return E_INVALIDARG;
    *id = l->lobbyId.c_str();
    return S_OK;
}

HRESULT __stdcall Hook_PFLobbyGetMaxMemberCount(PFLobbyHandle lobby, uint32_t* maxCount) {
    std::lock_guard<std::mutex> lock(g_pfMu);
    LobbyObj* l = FindLobbyByHandle(lobby);
    if (!l || !maxCount) return E_INVALIDARG;
    *maxCount = l->maxMemberCount;
    return S_OK;
}

HRESULT __stdcall Hook_PFLobbyGetOwner(PFLobbyHandle lobby, const PFEntityKey** owner) {
    std::lock_guard<std::mutex> lock(g_pfMu);
    LobbyObj* l = FindLobbyByHandle(lobby);
    if (!l || !owner) return E_INVALIDARG;
    l->ownerKey = PFEntityKey{ l->ownerEntityId.c_str(), kTitlePlayerType };
    *owner = &l->ownerKey;
    return S_OK;
}

HRESULT __stdcall Hook_PFLobbyGetAccessPolicy(PFLobbyHandle lobby, PFLobbyAccessPolicy* policy) {
    std::lock_guard<std::mutex> lock(g_pfMu);
    LobbyObj* l = FindLobbyByHandle(lobby);
    if (!l || !policy) return E_INVALIDARG;
    *policy = l->accessPolicy;
    return S_OK;
}

HRESULT __stdcall Hook_PFLobbyGetConnectionString(PFLobbyHandle lobby, const char** cs) {
    std::lock_guard<std::mutex> lock(g_pfMu);
    LobbyObj* l = FindLobbyByHandle(lobby);
    if (!l || !cs) return E_INVALIDARG;
    *cs = l->connectionString.c_str();
    return S_OK;
}

HRESULT __stdcall Hook_PFLobbyAddMember(
    PFLobbyHandle lobby, const PFEntityKey* localUser, uint32_t propCount,
    const char* const* keys, const char* const* vals, void* asyncContext) {
    if (!localUser) return E_INVALIDARG;
    std::lock_guard<std::mutex> lock(g_pfMu);
    LobbyObj* l = FindLobbyByHandle(lobby);
    if (!l) return E_INVALIDARG;
    LobbyMember m{ transport::LocalSteamId(), localUser->id ? localUser->id : http::EntityIdFromSteamId(transport::LocalSteamId()), {} };
    for (uint32_t i = 0; i < propCount; ++i) {
        if (keys && keys[i]) m.props[keys[i]] = (vals && vals[i]) ? vals[i] : "";
    }
    l->members.push_back(std::move(m));
    LobbyBatch* b = NextLobbyBatchLocked();
    auto* sc = b->Alloc<PFLobbyAddMemberCompletedStateChange>();
    sc->stateChangeType = PFLobbyStateChangeType::AddMemberCompleted;
    sc->result = S_OK;
    sc->lobby = lobby;
    sc->localUser = PFEntityKey{ b->KeepStr(localUser->id ? localUser->id : ""), kTitlePlayerType };
    sc->asyncContext = asyncContext;
    b->ptrs.push_back(sc);
    return S_OK;
}

HRESULT __stdcall Hook_PFLobbyLeave(PFLobbyHandle lobby, const PFEntityKey* localUser, void* asyncContext) {
    std::lock_guard<std::mutex> lock(g_pfMu);
    LobbyObj* l = FindLobbyByHandle(lobby);
    if (!l) return E_INVALIDARG;
    std::string uid = (localUser && localUser->id) ? localUser->id : http::EntityIdFromSteamId(transport::LocalSteamId());
    if (l->hostSteamId && l->hostSteamId != transport::LocalSteamId()) {
        std::vector<uint8_t> pkt;
        WriteStr(pkt, l->lobbyId);
        WriteStr(pkt, uid);
        transport::SendToPeer(l->hostSteamId, transport::MSG_LOBBY_LEAVE, pkt.data(), (uint32_t)pkt.size(), true);
    }
    LobbyBatch* b = NextLobbyBatchLocked();
    auto* sc1 = b->Alloc<PFLobbyLeaveLobbyCompletedStateChange>();
    sc1->stateChangeType = PFLobbyStateChangeType::LeaveLobbyCompleted;
    sc1->lobby = lobby;
    if (localUser) {
        auto* k = b->Alloc<PFEntityKey>();
        k->id = b->KeepStr(uid);
        k->type = kTitlePlayerType;
        sc1->localUser = k;
    }
    sc1->asyncContext = asyncContext;
    b->ptrs.push_back(sc1);

    auto* sc2 = b->Alloc<PFLobbyDisconnectingStateChange>();
    sc2->stateChangeType = PFLobbyStateChangeType::Disconnecting;
    sc2->lobby = lobby;
    sc2->reason = PFLobbyDisconnectingReason::NoLocalMembers;
    b->ptrs.push_back(sc2);

    auto* sc3 = b->Alloc<PFLobbyDisconnectedStateChange>();
    sc3->stateChangeType = PFLobbyStateChangeType::Disconnected;
    sc3->lobby = lobby;
    b->ptrs.push_back(sc3);
    return S_OK;
}

HRESULT __stdcall Hook_PFLobbyPostUpdate(
    PFLobbyHandle lobby, const PFEntityKey* localUser, const PFLobbyDataUpdate* lobbyUpdate,
    const PFLobbyMemberDataUpdate* memberUpdate, void* asyncContext) {
    std::lock_guard<std::mutex> lock(g_pfMu);
    LobbyObj* l = FindLobbyByHandle(lobby);
    if (!l) return E_INVALIDARG;
    std::vector<std::string> chLobby, chSearch;
    if (lobbyUpdate) {
        if (lobbyUpdate->newOwner && lobbyUpdate->newOwner->id) l->ownerEntityId = lobbyUpdate->newOwner->id;
        if (lobbyUpdate->maxMemberCount) l->maxMemberCount = *lobbyUpdate->maxMemberCount;
        if (lobbyUpdate->accessPolicy) l->accessPolicy = *lobbyUpdate->accessPolicy;
        if (lobbyUpdate->membershipLock) l->lockState = *lobbyUpdate->membershipLock;
        if (lobbyUpdate->restrictInvitesToLobbyOwner) l->restrictInvites = *lobbyUpdate->restrictInvitesToLobbyOwner;
        for (uint32_t i = 0; i < lobbyUpdate->searchPropertyCount; ++i) {
            if (!lobbyUpdate->searchPropertyKeys || !lobbyUpdate->searchPropertyKeys[i]) continue;
            std::string k = lobbyUpdate->searchPropertyKeys[i];
            if (lobbyUpdate->searchPropertyValues && lobbyUpdate->searchPropertyValues[i]) l->searchProps[k] = lobbyUpdate->searchPropertyValues[i];
            else l->searchProps.erase(k);
            chSearch.push_back(k);
        }
        for (uint32_t i = 0; i < lobbyUpdate->lobbyPropertyCount; ++i) {
            if (!lobbyUpdate->lobbyPropertyKeys || !lobbyUpdate->lobbyPropertyKeys[i]) continue;
            std::string k = lobbyUpdate->lobbyPropertyKeys[i];
            if (lobbyUpdate->lobbyPropertyValues && lobbyUpdate->lobbyPropertyValues[i]) l->lobbyProps[k] = lobbyUpdate->lobbyPropertyValues[i];
            else l->lobbyProps.erase(k);
            chLobby.push_back(k);
        }
    }
    const std::string uid = (localUser && localUser->id) ? localUser->id : http::EntityIdFromSteamId(transport::LocalSteamId());
    if (memberUpdate) {
        for (auto& m : l->members) {
            if (m.entityId == uid) {
                for (uint32_t i = 0; i < memberUpdate->memberPropertyCount; ++i) {
                    if (!memberUpdate->memberPropertyKeys || !memberUpdate->memberPropertyKeys[i]) continue;
                    std::string k = memberUpdate->memberPropertyKeys[i];
                    if (memberUpdate->memberPropertyValues && memberUpdate->memberPropertyValues[i]) m.props[k] = memberUpdate->memberPropertyValues[i];
                    else m.props.erase(k);
                }
                break;
            }
        }
    }
    auto snap = SerializeLobby(*l);
    for (const auto& m : l->members) {
        if (m.steamId != 0 && m.steamId != transport::LocalSteamId()) {
            transport::SendToPeer(m.steamId, transport::MSG_LOBBY_UPDATE, snap.data(), (uint32_t)snap.size(), true);
        }
    }
    if (l->hostSteamId == transport::LocalSteamId() && (!chSearch.empty() || !chLobby.empty() || (lobbyUpdate && lobbyUpdate->accessPolicy))) {
        transport::Broadcast(transport::MSG_LOBBY_ANNOUNCE, snap.data(), (uint32_t)snap.size(), true);
    }
    ReFixLog("[PlayFab-MP] PostUpdate lobby %s (isHost=%d, policy=%u, chSearch=%zu, chLobby=%zu, memUpd=%u, totalSearch=%zu, totalLobby=%zu)",
             l->lobbyId.c_str(), l->hostSteamId == transport::LocalSteamId() ? 1 : 0, (unsigned)l->accessPolicy,
             chSearch.size(), chLobby.size(), memberUpdate ? memberUpdate->memberPropertyCount : 0u,
             l->searchProps.size(), l->lobbyProps.size());
    LobbyBatch* b = NextLobbyBatchLocked();
    auto* sc = b->Alloc<PFLobbyPostUpdateCompletedStateChange>();
    sc->stateChangeType = PFLobbyStateChangeType::PostUpdateCompleted;
    sc->result = S_OK;
    sc->lobby = lobby;
    sc->localUser = PFEntityKey{ b->KeepStr(uid), kTitlePlayerType };
    sc->asyncContext = asyncContext;
    b->ptrs.push_back(sc);
    if (!chLobby.empty() || !chSearch.empty()) QueueLobbyUpdatedLocked(l, chLobby, chSearch);
    return S_OK;
}

HRESULT __stdcall Hook_PFLobbyGetLobbyProperty(PFLobbyHandle lobby, const char* key, const char** val) {
    if (!key || !val) return E_INVALIDARG;
    std::lock_guard<std::mutex> lock(g_pfMu);
    LobbyObj* l = FindLobbyByHandle(lobby);
    if (!l) return E_INVALIDARG;
    auto it = l->lobbyProps.find(key);
    *val = (it != l->lobbyProps.end()) ? it->second.c_str() : nullptr;
    return S_OK;
}

HRESULT __stdcall Hook_PFLobbyGetSearchProperty(PFLobbyHandle lobby, const char* key, const char** val) {
    if (!key || !val) return E_INVALIDARG;
    std::lock_guard<std::mutex> lock(g_pfMu);
    LobbyObj* l = FindLobbyByHandle(lobby);
    if (!l) return E_INVALIDARG;
    auto it = l->searchProps.find(key);
    *val = (it != l->searchProps.end()) ? it->second.c_str() : nullptr;
    return S_OK;
}

HRESULT __stdcall Hook_PFLobbyGetMemberProperty(PFLobbyHandle lobby, const PFEntityKey* member, const char* key, const char** val) {
    if (!member || !member->id || !key || !val) return E_INVALIDARG;
    std::lock_guard<std::mutex> lock(g_pfMu);
    LobbyObj* l = FindLobbyByHandle(lobby);
    if (!l) return E_INVALIDARG;
    *val = nullptr;
    for (const auto& m : l->members) {
        if (m.entityId == member->id) {
            auto it = m.props.find(key);
            if (it != m.props.end()) *val = it->second.c_str();
            return S_OK;
        }
    }
    return S_OK;
}

// Matchmaking detours (minimal stub implementation).
HRESULT __stdcall Hook_PFMultiplayerCreateMatchmakingTicket(
    PFMultiplayerHandle, uint32_t localUserCount, const PFEntityKey* localUsers, const char* const*,
    const PFMatchmakingTicketConfiguration* cfg, void* asyncCtx, PFMatchmakingTicketHandle* ticket) {
    if (!ticket) return E_POINTER;
    auto t = std::make_unique<MatchTicketObj>();
    t->id = MakeGuidString(transport::LocalSteamId());
    t->queueName = (cfg && cfg->queueName) ? cfg->queueName : "default";
    t->userId = (localUserCount > 0 && localUsers && localUsers[0].id) ? localUsers[0].id : http::EntityIdFromSteamId(transport::LocalSteamId());
    t->user = PFEntityKey{ t->userId.c_str(), kTitlePlayerType };
    t->arrangement = MakeConnStr(transport::LocalSteamId(), t->id);
    t->status = PFMatchmakingTicketStatus::Matched;
    t->asyncCtx = asyncCtx;
    t->readyMs = GetTickCount64() + 50;
    std::lock_guard<std::mutex> lock(g_pfMu);
    MatchTicketObj* raw = t.get();
    g_matchTickets.push_back(std::move(t));
    *ticket = (PFMatchmakingTicketHandle)raw;
    return S_OK;
}

HRESULT __stdcall Hook_PFMultiplayerDestroyMatchmakingTicket(PFMultiplayerHandle, PFMatchmakingTicketHandle ticket) {
    std::lock_guard<std::mutex> lock(g_pfMu);
    for (auto it = g_matchTickets.begin(); it != g_matchTickets.end(); ++it) {
        if ((PFMatchmakingTicketHandle)it->get() == ticket) {
            g_matchTickets.erase(it);
            break;
        }
    }
    return S_OK;
}

HRESULT __stdcall Hook_PFMatchmakingTicketGetStatus(PFMatchmakingTicketHandle ticket, PFMatchmakingTicketStatus* status) {
    if (!status) return E_POINTER;
    std::lock_guard<std::mutex> lock(g_pfMu);
    for (const auto& t : g_matchTickets) {
        if ((PFMatchmakingTicketHandle)t.get() == ticket) { *status = t->status; return S_OK; }
    }
    return E_INVALIDARG;
}

HRESULT __stdcall Hook_PFMatchmakingTicketCancel(PFMatchmakingTicketHandle ticket) {
    std::lock_guard<std::mutex> lock(g_pfMu);
    for (const auto& t : g_matchTickets) {
        if ((PFMatchmakingTicketHandle)t.get() == ticket) { t->status = PFMatchmakingTicketStatus::Canceled; return S_OK; }
    }
    return E_INVALIDARG;
}

HRESULT __stdcall Hook_PFMatchmakingTicketGetMatch(PFMatchmakingTicketHandle, const PFMatchmakingMatchDetails** match) {
    if (match) *match = nullptr;
    return E_FAIL;
}

HRESULT __stdcall Hook_PFMultiplayerStartProcessingMatchmakingStateChanges(
    PFMultiplayerHandle, uint32_t* count, const PFMatchmakingStateChange* const** changes) {
    if (!count || !changes) return E_POINTER;
    *count = 0;
    *changes = nullptr;
    return S_OK;
}

HRESULT __stdcall Hook_PFMultiplayerFinishProcessingMatchmakingStateChanges(
    PFMultiplayerHandle, uint32_t, const PFMatchmakingStateChange* const*) {
    return S_OK;
}

// PartyWin.dll detours.
PartyError __stdcall Hook_PartyInitialize(PartyString, PARTY_HANDLE* handle) {
    if (!handle) return 1;
    std::lock_guard<std::mutex> lock(g_partyMu);
    if (!g_localPartyDevice) g_localPartyDevice = GetOrCreateDeviceLocked(transport::LocalSteamId(), true);
    *handle = (PARTY_HANDLE)&g_partyHandleDummy;
    ReFixLog("[PlayFab-Party] PartyInitialize succeeded");
    return kPartyErrorSuccess;
}

PartyError __stdcall Hook_PartyCleanup(PARTY_HANDLE) {
    std::lock_guard<std::mutex> lock(g_partyMu);
    for (const auto& n : g_partyNetworks) {
        if (!n->destroyed) {
            std::vector<uint8_t> pkt;
            WriteStr(pkt, n->networkId);
            transport::Broadcast(transport::MSG_PARTY_LEAVE, pkt.data(), (uint32_t)pkt.size(), true);
        }
    }
    g_partyNetworks.clear();
    g_retiredPartyEndpoints.clear();
    g_partyChats.clear();
    g_partyUsers.clear();
    g_pendingPartyEvents.clear();
    g_inflightPartyBatches.clear();
    return kPartyErrorSuccess;
}

PartyError __stdcall Hook_PartySetMemoryCallbacks(void*, void*) { return kPartyErrorSuccess; }

PartyError __stdcall Hook_PartyGetErrorMessage(PartyError err, PartyString* errorMessage) {
    if (!errorMessage) return 1;
    static char buf[64];
    if (err == 0) *errorMessage = "Success";
    else {
        sprintf_s(buf, "Party error 0x%08x", (unsigned)err);
        *errorMessage = buf;
    }
    return kPartyErrorSuccess;
}

PartyError __stdcall Hook_PartyStartProcessingStateChanges(
    PARTY_HANDLE, uint32_t* stateChangeCount, const PARTY_STATE_CHANGE* const** stateChanges) {
    if (!stateChangeCount || !stateChanges) return 1;
    *stateChangeCount = 0;
    *stateChanges = nullptr;
    std::lock_guard<std::mutex> lock(g_partyMu);
    if (g_pendingPartyEvents.empty()) return kPartyErrorSuccess;
    auto merged = std::make_unique<PartyBatch>();
    for (auto& b : g_pendingPartyEvents) {
        merged->ptrs.insert(merged->ptrs.end(), b->ptrs.begin(), b->ptrs.end());
        for (auto& a : b->allocs) merged->allocs.push_back(std::move(a));
    }
    g_pendingPartyEvents.clear();
    *stateChangeCount = (uint32_t)merged->ptrs.size();
    *stateChanges = merged->ptrs.data();
    g_inflightPartyBatches[merged->ptrs.data()] = std::move(merged);
    return kPartyErrorSuccess;
}

PartyError __stdcall Hook_PartyFinishProcessingStateChanges(
    PARTY_HANDLE, uint32_t, const PARTY_STATE_CHANGE* const* stateChanges) {
    if (!stateChanges) return kPartyErrorSuccess;
    std::lock_guard<std::mutex> lock(g_partyMu);
    g_inflightPartyBatches.erase(stateChanges);
    if (g_retiredPartyEndpoints.size() > 256 && g_pendingPartyEvents.empty() && g_inflightPartyBatches.empty()) {
        g_retiredPartyEndpoints.clear();
    }
    return kPartyErrorSuccess;
}

PartyError __stdcall Hook_PartyCreateLocalUser(PARTY_HANDLE, PartyString entityId, PartyString token, PARTY_LOCAL_USER_HANDLE* localUser) {
    if (!localUser) return 1;
    auto u = std::make_unique<PartyUserObj>();
    u->entityId = entityId ? entityId : http::EntityIdFromSteamId(transport::LocalSteamId());
    u->token = token ? token : "";
    std::lock_guard<std::mutex> lock(g_partyMu);
    PartyUserObj* raw = u.get();
    g_partyUsers.push_back(std::move(u));
    *localUser = (PARTY_LOCAL_USER_HANDLE)raw;
    return kPartyErrorSuccess;
}

PartyError __stdcall Hook_PartyDestroyLocalUser(PARTY_HANDLE, PARTY_LOCAL_USER_HANDLE localUser, void* asyncId) {
    std::lock_guard<std::mutex> lock(g_partyMu);
    PartyBatch* b = NextPartyBatchLocked();
    auto* sc = b->Alloc<PARTY_DESTROY_LOCAL_USER_COMPLETED_STATE_CHANGE>();
    sc->stateChange.stateChangeType = PARTY_SC_DESTROY_LOCAL_USER_COMPLETED;
    sc->localUser = localUser;
    sc->asyncIdentifier = asyncId;
    b->ptrs.push_back(&sc->stateChange);
    return kPartyErrorSuccess;
}

PartyError __stdcall Hook_PartyLocalUserUpdateEntityToken(PARTY_LOCAL_USER_HANDLE localUser, PartyString token) {
    std::lock_guard<std::mutex> lock(g_partyMu);
    for (auto& u : g_partyUsers) {
        if ((PARTY_LOCAL_USER_HANDLE)u.get() == localUser) { u->token = token ? token : ""; return kPartyErrorSuccess; }
    }
    return 1;
}

PartyError __stdcall Hook_PartyLocalUserGetEntityId(PARTY_LOCAL_USER_HANDLE localUser, PartyString* entityId) {
    if (!entityId) return 1;
    std::lock_guard<std::mutex> lock(g_partyMu);
    for (auto& u : g_partyUsers) {
        if ((PARTY_LOCAL_USER_HANDLE)u.get() == localUser) { *entityId = u->entityId.c_str(); return kPartyErrorSuccess; }
    }
    return 1;
}

PartyError __stdcall Hook_PartyGetLocalDevice(PARTY_HANDLE, PARTY_DEVICE_HANDLE* localDevice) {
    if (!localDevice) return 1;
    std::lock_guard<std::mutex> lock(g_partyMu);
    if (!g_localPartyDevice) g_localPartyDevice = GetOrCreateDeviceLocked(transport::LocalSteamId(), true);
    *localDevice = (PARTY_DEVICE_HANDLE)g_localPartyDevice;
    return kPartyErrorSuccess;
}

PartyError __stdcall Hook_PartyCreateNewNetwork(
    PARTY_HANDLE, PARTY_LOCAL_USER_HANDLE localUser, const PARTY_NETWORK_CONFIGURATION* cfg,
    uint32_t regionCount, const PARTY_REGION* regions, const PARTY_INVITATION_CONFIGURATION* invCfg,
    void* asyncId, PARTY_NETWORK_DESCRIPTOR* outDesc, char* outInviteId) {
    const uint64_t selfSid = transport::LocalSteamId();
    auto net = std::make_unique<PartyNetworkObj>();
    net->networkId = MakeGuidString(selfSid);
    net->hostSteamId = selfSid;
    net->isHost = true;
    if (cfg) net->config = *cfg;
    else { net->config.maxUserCount = 8; net->config.maxDeviceCount = 8; net->config.maxUsersPerDeviceCount = 1; net->config.maxDevicesPerUserCount = 1; net->config.maxEndpointsPerDeviceCount = 4; }
    strncpy_s(net->descriptor.networkIdentifier, sizeof(net->descriptor.networkIdentifier), net->networkId.c_str(), _TRUNCATE);
    strncpy_s(net->descriptor.regionName, sizeof(net->descriptor.regionName), (regionCount > 0 && regions) ? regions[0].regionName : "EastUs", _TRUNCATE);
    snprintf((char*)net->descriptor.opaqueConnectionInformation, kPartyOpaqueConnInfoSize,
             "rfxparty:%llu:%s", (unsigned long long)selfSid, net->networkId.c_str());

    if (outDesc) *outDesc = net->descriptor;
    std::string invite = (invCfg && invCfg->identifier && invCfg->identifier[0]) ? invCfg->identifier : net->networkId;
    if (outInviteId) strncpy_s(outInviteId, kPartyMaxInviteIdLen + 1, invite.c_str(), _TRUNCATE);

    std::lock_guard<std::mutex> lock(g_partyMu);
    if (!g_localPartyDevice) g_localPartyDevice = GetOrCreateDeviceLocked(selfSid, true);
    net->devices.push_back(g_localPartyDevice);
    AddInvitationLocked(net.get(), invite, localUser ? ((PartyUserObj*)localUser)->entityId : http::EntityIdFromSteamId(selfSid), invCfg ? invCfg->revocability : 0);
    PARTY_NETWORK_DESCRIPTOR descCopy = net->descriptor;
    g_partyNetworks.push_back(std::move(net));

    PartyBatch* b = NextPartyBatchLocked();
    auto* sc = b->Alloc<PARTY_CREATE_NEW_NETWORK_COMPLETED_STATE_CHANGE>();
    sc->stateChange.stateChangeType = PARTY_SC_CREATE_NEW_NETWORK_COMPLETED;
    sc->localUser = localUser;
    sc->networkConfiguration = cfg ? *cfg : PARTY_NETWORK_CONFIGURATION{};
    sc->asyncIdentifier = asyncId;
    sc->networkDescriptor = descCopy;
    sc->appliedInitialInvitationIdentifier = b->KeepStr(invite);
    b->ptrs.push_back(&sc->stateChange);

    ReFixLog("[PlayFab-Party] Created Party network %s", descCopy.networkIdentifier);
    return kPartyErrorSuccess;
}

PartyError __stdcall Hook_PartyConnectToNetwork(
    PARTY_HANDLE, const PARTY_NETWORK_DESCRIPTOR* desc, void* asyncId, PARTY_NETWORK_HANDLE* outNet) {
    if (!desc) return 1;
    uint64_t hostSid = 0;
    std::string netId = desc->networkIdentifier;
    const char* op = (const char*)desc->opaqueConnectionInformation;
    if (strncmp(op, "rfxparty:", 9) == 0) {
        const char* colon = strchr(op + 9, ':');
        hostSid = _strtoui64(op + 9, nullptr, 10);
        if (colon && colon[1]) netId = colon + 1;
    }
    if (!hostSid) hostSid = transport::LocalSteamId();

    std::lock_guard<std::mutex> lock(g_partyMu);
    PartyNetworkObj* net = FindPartyNetworkLocked(netId);
    if (!net) {
        auto created = std::make_unique<PartyNetworkObj>();
        created->networkId = netId;
        created->hostSteamId = hostSid;
        created->isHost = (hostSid == transport::LocalSteamId());
        created->descriptor = *desc;
        created->config.maxUserCount = 8;
        created->config.maxDeviceCount = 8;
        created->config.maxUsersPerDeviceCount = 1;
        created->config.maxDevicesPerUserCount = 1;
        created->config.maxEndpointsPerDeviceCount = 4;
        if (!g_localPartyDevice) g_localPartyDevice = GetOrCreateDeviceLocked(transport::LocalSteamId(), true);
        created->devices.push_back(g_localPartyDevice);
        AddInvitationLocked(created.get(), netId, http::EntityIdFromSteamId(hostSid));
        net = created.get();
        g_partyNetworks.push_back(std::move(created));
    }
    if (outNet) *outNet = (PARTY_NETWORK_HANDLE)net;

    if (hostSid != transport::LocalSteamId()) {
        std::vector<uint8_t> pkt;
        WriteStr(pkt, net->networkId);
        transport::SendToPeer(hostSid, transport::MSG_PARTY_JOIN, pkt.data(), (uint32_t)pkt.size(), true);
    }

    PartyBatch* b = NextPartyBatchLocked();
    auto* sc1 = b->Alloc<PARTY_CONNECT_TO_NETWORK_COMPLETED_STATE_CHANGE>();
    sc1->stateChange.stateChangeType = PARTY_SC_CONNECT_TO_NETWORK_COMPLETED;
    sc1->networkDescriptor = *desc;
    sc1->asyncIdentifier = asyncId;
    sc1->network = (PARTY_NETWORK_HANDLE)net;
    b->ptrs.push_back(&sc1->stateChange);

    auto* sc2 = b->Alloc<PARTY_NETWORK_CONFIGURATION_MADE_AVAILABLE_STATE_CHANGE>();
    sc2->stateChange.stateChangeType = PARTY_SC_NETWORK_CONFIGURATION_MADE_AVAILABLE;
    sc2->network = (PARTY_NETWORK_HANDLE)net;
    auto* cfgCopy = b->Alloc<PARTY_NETWORK_CONFIGURATION>();
    *cfgCopy = net->config;
    sc2->networkConfiguration = cfgCopy;
    b->ptrs.push_back(&sc2->stateChange);
    ReFixLog("[PlayFab-Party] ConnectToNetwork net=%s host=%llu self=%llu isHost=%d outNet=%p",
             net->networkId.c_str(), (unsigned long long)hostSid,
             (unsigned long long)transport::LocalSteamId(), net->isHost ? 1 : 0, net);
    return kPartyErrorSuccess;
}

PartyError __stdcall Hook_PartySerializeNetworkDescriptor(const PARTY_NETWORK_DESCRIPTOR* desc, char* outStr) {
    if (!desc || !outStr) return 1;
    const char* op = (const char*)desc->opaqueConnectionInformation;
    snprintf(outStr, kPartySerializedDescriptorLen + 1, "RFX1|%s|%s|%s",
             desc->networkIdentifier, desc->regionName, op[0] ? op : "");
    return kPartyErrorSuccess;
}

PartyError __stdcall Hook_PartyDeserializeNetworkDescriptor(PartyString str, PARTY_NETWORK_DESCRIPTOR* outDesc) {
    if (!str || !outDesc) return 1;
    memset(outDesc, 0, sizeof(*outDesc));
    if (strncmp(str, "RFX1|", 5) == 0) {
        const char* p1 = str + 5;
        const char* p2 = strchr(p1, '|');
        const char* p3 = p2 ? strchr(p2 + 1, '|') : nullptr;
        if (p2 && p3) {
            std::string netId(p1, (size_t)(p2 - p1));
            std::string reg(p2 + 1, (size_t)(p3 - (p2 + 1)));
            std::string op(p3 + 1);
            strncpy_s(outDesc->networkIdentifier, sizeof(outDesc->networkIdentifier), netId.c_str(), _TRUNCATE);
            strncpy_s(outDesc->regionName, sizeof(outDesc->regionName), reg.c_str(), _TRUNCATE);
            strncpy_s((char*)outDesc->opaqueConnectionInformation, kPartyOpaqueConnInfoSize, op.c_str(), _TRUNCATE);
            ReFixLog("[PlayFab-Party] DeserializeNetworkDescriptor('%s') -> OK net=%s", str, netId.c_str());
            return kPartyErrorSuccess;
        }
    }
    ReFixLog("[PlayFab-Party] DeserializeNetworkDescriptor('%s') -> FAIL", str);
    return 1;
}

PartyError __stdcall Hook_PartyNetworkGetNetworkDescriptor(PARTY_NETWORK_HANDLE network, PARTY_NETWORK_DESCRIPTOR* outDesc) {
    if (!outDesc) return PartyFail("PartyNetworkGetNetworkDescriptor", "null outDesc");
    std::lock_guard<std::mutex> lock(g_partyMu);
    if (!ValidPartyNetworkLocked(network)) return PartyFail("PartyNetworkGetNetworkDescriptor", "invalid net");
    *outDesc = ((PartyNetworkObj*)network)->descriptor;
    return kPartyErrorSuccess;
}

PartyError __stdcall Hook_PartyNetworkAuthenticateLocalUser(
    PARTY_NETWORK_HANDLE network, PARTY_LOCAL_USER_HANDLE localUser, PartyString inviteId, void* asyncId) {
    std::lock_guard<std::mutex> lock(g_partyMu);
    if (!ValidActivePartyNetworkLocked(network)) return PartyFail("PartyNetworkAuthenticateLocalUser", "inactive/invalid net");
    auto* net = (PartyNetworkObj*)network;
    if (localUser) net->localUsers.push_back((PartyUserObj*)localUser);
    PartyBatch* b = NextPartyBatchLocked();
    auto* sc = b->Alloc<PARTY_AUTHENTICATE_LOCAL_USER_COMPLETED_STATE_CHANGE>();
    sc->stateChange.stateChangeType = PARTY_SC_AUTHENTICATE_LOCAL_USER_COMPLETED;
    sc->network = network;
    sc->localUser = localUser;
    sc->invitationIdentifier = b->KeepStr(inviteId ? inviteId : "");
    sc->asyncIdentifier = asyncId;
    b->ptrs.push_back(&sc->stateChange);
    return kPartyErrorSuccess;
}

PartyError __stdcall Hook_PartyNetworkLeaveNetwork(PARTY_NETWORK_HANDLE network, void* asyncId) {
    std::lock_guard<std::mutex> lock(g_partyMu);
    if (!ValidPartyNetworkLocked(network)) return PartyFail("PartyNetworkLeaveNetwork", "invalid net");
    auto* net = (PartyNetworkObj*)network;
    if (net->destroyed) return kPartyErrorSuccess;
    net->destroyed = true;

    std::vector<uint8_t> pkt;
    WriteStr(pkt, net->networkId);
    transport::Broadcast(transport::MSG_PARTY_LEAVE, pkt.data(), (uint32_t)pkt.size(), true);

    ReFixLog("[PlayFab-Party] LeaveNetwork net=%s handle=%p (eps=%zu, devs=%zu)",
             net->networkId.c_str(), net, net->endpoints.size(), net->devices.size());

    RetirePeerEndpointsLocked(net, 0, true, true);
    RemoveRemoteDeviceLocked(net, 0, true, true);
    net->devices.clear();
    net->localUsers.clear();
    net->chatControls.clear();

    PartyBatch* b = NextPartyBatchLocked();
    auto* sc1 = b->Alloc<PARTY_LEAVE_NETWORK_COMPLETED_STATE_CHANGE>();
    sc1->stateChange.stateChangeType = PARTY_SC_LEAVE_NETWORK_COMPLETED;
    sc1->network = network;
    sc1->asyncIdentifier = asyncId;
    b->ptrs.push_back(&sc1->stateChange);

    auto* sc2 = b->Alloc<PARTY_NETWORK_DESTROYED_STATE_CHANGE>();
    sc2->stateChange.stateChangeType = PARTY_SC_NETWORK_DESTROYED;
    sc2->reason = 0;
    sc2->network = network;
    b->ptrs.push_back(&sc2->stateChange);
    return kPartyErrorSuccess;
}

PartyError __stdcall Hook_PartyNetworkCreateEndpoint(
    PARTY_NETWORK_HANDLE network, PARTY_LOCAL_USER_HANDLE localUser, uint32_t, const PartyString*,
    const PARTY_DATA_BUFFER*, void* asyncId, PARTY_ENDPOINT_HANDLE* outEp) {
    std::lock_guard<std::mutex> lock(g_partyMu);
    if (!ValidActivePartyNetworkLocked(network)) return PartyFail("PartyNetworkCreateEndpoint", "inactive/invalid net");
    auto* net = (PartyNetworkObj*)network;
    const uint64_t selfSid = transport::LocalSteamId();

    auto ep = std::make_unique<PartyEndpointObj>();
    ep->isLocal = true;
    ep->ownerSteamId = selfSid;
    ep->entityId = localUser ? ((PartyUserObj*)localUser)->entityId : http::EntityIdFromSteamId(selfSid);
    ep->network = net;
    ep->localUser = (PartyUserObj*)localUser;
    ep->uniqueId = net->isHost ? net->nextHostEpId++ : (uint16_t)(0x4000u | (((selfSid ^ net->nextClientEpId++) & 0x3FFFu) + 1));
    PartyEndpointObj* raw = ep.get();
    net->endpoints.push_back(std::move(ep));
    if (outEp) *outEp = (PARTY_ENDPOINT_HANDLE)raw;

    BroadcastPartyEndpointsLocked(net);

    PartyBatch* b = NextPartyBatchLocked();
    auto* sc1 = b->Alloc<PARTY_CREATE_ENDPOINT_COMPLETED_STATE_CHANGE>();
    sc1->stateChange.stateChangeType = PARTY_SC_CREATE_ENDPOINT_COMPLETED;
    sc1->network = network;
    sc1->localUser = localUser;
    sc1->asyncIdentifier = asyncId;
    sc1->localEndpoint = (PARTY_ENDPOINT_HANDLE)raw;
    b->ptrs.push_back(&sc1->stateChange);

    auto* sc2 = b->Alloc<PARTY_ENDPOINT_CREATED_STATE_CHANGE>();
    sc2->stateChange.stateChangeType = PARTY_SC_ENDPOINT_CREATED;
    sc2->network = network;
    sc2->endpoint = (PARTY_ENDPOINT_HANDLE)raw;
    b->ptrs.push_back(&sc2->stateChange);
    ReFixLog("[PlayFab-Party] CreateEndpoint net=%s isHost=%d uid=%u owner=%llu handle=%p (totalEps=%zu)",
             net->networkId.c_str(), net->isHost ? 1 : 0, (unsigned)raw->uniqueId,
             (unsigned long long)selfSid, raw, net->endpoints.size());
    return kPartyErrorSuccess;
}

PartyError __stdcall Hook_PartyNetworkGetDevices(
    PARTY_NETWORK_HANDLE network, uint32_t* deviceCount, const PARTY_DEVICE_HANDLE** devices) {
    if (!deviceCount || !devices) return PartyFail("PartyNetworkGetDevices", "null arg");
    std::lock_guard<std::mutex> lock(g_partyMu);
    if (!ValidPartyNetworkLocked(network)) return PartyFail("PartyNetworkGetDevices", "invalid net");
    auto* net = (PartyNetworkObj*)network;
    *deviceCount = (uint32_t)net->devices.size();
    *devices = (const PARTY_DEVICE_HANDLE*)net->devices.data();
    return kPartyErrorSuccess;
}

PartyError __stdcall Hook_PartyNetworkGetDeviceConnectionType(
    PARTY_NETWORK_HANDLE, PARTY_DEVICE_HANDLE, uint32_t* connType) {
    if (!connType) return PartyFail("PartyNetworkGetDeviceConnectionType", "null arg");
    *connType = 1; // PARTY_DEVICE_CONNECTION_TYPE_DIRECT_PEER_CONNECTION
    return kPartyErrorSuccess;
}

PartyError __stdcall Hook_PartyEndpointGetUniqueIdentifier(PARTY_ENDPOINT_HANDLE ep, uint16_t* uid) {
    if (!uid) return PartyFail("PartyEndpointGetUniqueIdentifier", "null arg");
    std::lock_guard<std::mutex> lock(g_partyMu);
    PartyEndpointObj* obj = FindEndpointByHandleLocked(ep);
    if (!obj) return PartyFail("PartyEndpointGetUniqueIdentifier", "unknown ep");
    *uid = obj->uniqueId;
    return kPartyErrorSuccess;
}

PartyError __stdcall Hook_PartyEndpointSendMessage(
    PARTY_ENDPOINT_HANDLE ep, uint32_t targetCount, const PARTY_ENDPOINT_HANDLE* targets,
    uint32_t options, const void*, uint32_t dataBufferCount, const PARTY_DATA_BUFFER* dataBuffers, void* msgId) {
    std::vector<uint8_t> combined;
    for (uint32_t i = 0; i < dataBufferCount; ++i) {
        if (dataBuffers && dataBuffers[i].buffer && dataBuffers[i].bufferByteCount > 0) {
            const uint8_t* p = (const uint8_t*)dataBuffers[i].buffer;
            combined.insert(combined.end(), p, p + dataBuffers[i].bufferByteCount);
        }
    }

    std::lock_guard<std::mutex> lock(g_partyMu);
    PartyNetworkObj* net = nullptr;
    PartyEndpointObj* src = FindEndpointByHandleLocked(ep, &net, false);
    if (!src || !net || net->destroyed) return PartyFail("PartyEndpointSendMessage", "invalid/destroyed endpoint or net");

    const bool reliable = (options & 0x0001u) != 0;
    const uint32_t recvOpts = options & 0x0003u;
    if (targetCount == 0 || !targets) {
        std::vector<uint8_t> pkt;
        WriteStr(pkt, net->networkId);
        WriteU16(pkt, src->uniqueId);
        WriteU16(pkt, 0);
        WriteU32(pkt, recvOpts);
        WriteU32(pkt, (uint32_t)combined.size());
        pkt.insert(pkt.end(), combined.begin(), combined.end());
        bool sentToHost = false;
        const uint64_t selfSid = transport::LocalSteamId();
        for (PartyDeviceObj* d : net->devices) {
            if (!d->isLocal && d->steamId != 0) {
                transport::SendToPeer(d->steamId, transport::MSG_PARTY_DATA, pkt.data(), (uint32_t)pkt.size(), reliable);
                if (d->steamId == net->hostSteamId) sentToHost = true;
            }
        }
        if (!sentToHost && !net->isHost && net->hostSteamId != 0 && net->hostSteamId != selfSid) {
            transport::SendToPeer(net->hostSteamId, transport::MSG_PARTY_DATA, pkt.data(), (uint32_t)pkt.size(), reliable);
        }
    } else {
        for (uint32_t i = 0; i < targetCount; ++i) {
            PartyEndpointObj* dst = FindEndpointByHandleLocked(targets[i], nullptr, false);
            if (!dst || dst->isLocal) continue;
            std::vector<uint8_t> pkt;
            WriteStr(pkt, net->networkId);
            WriteU16(pkt, src->uniqueId);
            WriteU16(pkt, dst->uniqueId);
            WriteU32(pkt, recvOpts);
            WriteU32(pkt, (uint32_t)combined.size());
            pkt.insert(pkt.end(), combined.begin(), combined.end());
            transport::SendToPeer(dst->ownerSteamId, transport::MSG_PARTY_DATA, pkt.data(), (uint32_t)pkt.size(), reliable);
        }
    }

    if ((options & 0x0004u) != 0) { // DONT_COPY_DATA_BUFFERS
        PartyBatch* b = NextPartyBatchLocked();
        auto* sc = b->Alloc<PARTY_DATA_BUFFERS_RETURNED_STATE_CHANGE>();
        sc->stateChange.stateChangeType = PARTY_SC_DATA_BUFFERS_RETURNED;
        sc->network = (PARTY_NETWORK_HANDLE)net;
        sc->localSenderEndpoint = ep;
        sc->dataBufferCount = dataBufferCount;
        if (dataBufferCount > 0 && dataBuffers) {
            auto* cpy = b->Alloc<PARTY_DATA_BUFFER>(dataBufferCount);
            memcpy(cpy, dataBuffers, sizeof(PARTY_DATA_BUFFER) * dataBufferCount);
            sc->dataBuffers = cpy;
        }
        sc->messageIdentifier = msgId;
        b->ptrs.push_back(&sc->stateChange);
    }
    return kPartyErrorSuccess;
}

PartyError __stdcall Hook_PartyDeviceCreateChatControl(
    PARTY_DEVICE_HANDLE device, PARTY_LOCAL_USER_HANDLE localUser, PartyString lang, void* asyncId, PARTY_CHAT_CONTROL_HANDLE* outChat) {
    auto ch = std::make_unique<PartyChatObj>();
    ch->device = (PartyDeviceObj*)device;
    ch->localUser = (PartyUserObj*)localUser;
    ch->entityId = localUser ? ((PartyUserObj*)localUser)->entityId : http::EntityIdFromSteamId(transport::LocalSteamId());
    if (lang && lang[0]) ch->lang = lang;
    std::lock_guard<std::mutex> lock(g_partyMu);
    PartyChatObj* raw = ch.get();
    g_partyChats.push_back(std::move(ch));
    if (outChat) *outChat = (PARTY_CHAT_CONTROL_HANDLE)raw;

    PartyBatch* b = NextPartyBatchLocked();
    auto* sc1 = b->Alloc<PARTY_CREATE_CHAT_CONTROL_COMPLETED_STATE_CHANGE>();
    sc1->stateChange.stateChangeType = PARTY_SC_CREATE_CHAT_CONTROL_COMPLETED;
    sc1->localDevice = device;
    sc1->localUser = localUser;
    sc1->languageCode = b->KeepStr(raw->lang);
    sc1->asyncIdentifier = asyncId;
    sc1->localChatControl = (PARTY_CHAT_CONTROL_HANDLE)raw;
    b->ptrs.push_back(&sc1->stateChange);

    auto* sc2 = b->Alloc<PARTY_CHAT_CONTROL_CREATED_STATE_CHANGE>();
    sc2->stateChange.stateChangeType = PARTY_SC_CHAT_CONTROL_CREATED;
    sc2->chatControl = (PARTY_CHAT_CONTROL_HANDLE)raw;
    b->ptrs.push_back(&sc2->stateChange);
    return kPartyErrorSuccess;
}

PartyError __stdcall Hook_PartyDeviceDestroyChatControl(
    PARTY_DEVICE_HANDLE device, PARTY_CHAT_CONTROL_HANDLE chatControl, void* asyncId) {
    std::lock_guard<std::mutex> lock(g_partyMu);
    PartyBatch* b = NextPartyBatchLocked();
    auto* sc = b->Alloc<PARTY_DESTROY_CHAT_CONTROL_COMPLETED_STATE_CHANGE>();
    sc->stateChange.stateChangeType = PARTY_SC_DESTROY_CHAT_CONTROL_COMPLETED;
    sc->localDevice = device;
    sc->localChatControl = chatControl;
    sc->asyncIdentifier = asyncId;
    b->ptrs.push_back(&sc->stateChange);
    return kPartyErrorSuccess;
}

PartyError __stdcall Hook_PartyNetworkConnectChatControl(
    PARTY_NETWORK_HANDLE netH, PARTY_CHAT_CONTROL_HANDLE chatControl, void* asyncId) {
    std::lock_guard<std::mutex> lock(g_partyMu);
    if (ValidPartyNetworkLocked(netH) && chatControl) {
        auto* net = (PartyNetworkObj*)netH;
        auto* ch = (PartyChatObj*)chatControl;
        if (std::find(net->chatControls.begin(), net->chatControls.end(), ch) == net->chatControls.end()) {
            net->chatControls.push_back(ch);
        }
    }
    PartyBatch* b = NextPartyBatchLocked();
    auto* sc = b->Alloc<PARTY_CONNECT_CHAT_CONTROL_COMPLETED_STATE_CHANGE>();
    sc->stateChange.stateChangeType = PARTY_SC_CONNECT_CHAT_CONTROL_COMPLETED;
    sc->network = netH;
    sc->localChatControl = chatControl;
    sc->asyncIdentifier = asyncId;
    b->ptrs.push_back(&sc->stateChange);
    return kPartyErrorSuccess;
}

PartyError __stdcall Hook_PartyChatControlGetEntityId(PARTY_CHAT_CONTROL_HANDLE ch, PartyString* entityId) {
    if (!entityId || !ch) return 1;
    *entityId = ((PartyChatObj*)ch)->entityId.c_str();
    return kPartyErrorSuccess;
}

PartyError __stdcall Hook_PartyChatControlIsLocal(PARTY_CHAT_CONTROL_HANDLE ch, PartyBool* isLocal) {
    if (!isLocal || !ch) return 1;
    *isLocal = ((PartyChatObj*)ch)->isLocal ? 1 : 0;
    return kPartyErrorSuccess;
}

PartyError __stdcall Hook_PartyChatControlSetAudioInputMuted(PARTY_CHAT_CONTROL_HANDLE ch, PartyBool muted) {
    if (ch) ((PartyChatObj*)ch)->muted = muted != 0;
    return kPartyErrorSuccess;
}

PartyError __stdcall Hook_PartyChatControlPopulateAvailableTextToSpeechProfiles(PARTY_CHAT_CONTROL_HANDLE ch, void* asyncId) {
    std::lock_guard<std::mutex> lock(g_partyMu);
    PartyBatch* b = NextPartyBatchLocked();
    auto* sc = b->Alloc<PARTY_POPULATE_AVAILABLE_TTS_PROFILES_COMPLETED_STATE_CHANGE>();
    sc->stateChange.stateChangeType = PARTY_SC_POPULATE_TTS_PROFILES_COMPLETED;
    sc->localChatControl = ch;
    sc->asyncIdentifier = asyncId;
    b->ptrs.push_back(&sc->stateChange);
    return kPartyErrorSuccess;
}

PartyError __stdcall Hook_PartyChatControlSetAudioInput(PARTY_CHAT_CONTROL_HANDLE ch, uint32_t selType, PartyString ctx, void* asyncId) {
    std::lock_guard<std::mutex> lock(g_partyMu);
    PartyBatch* b = NextPartyBatchLocked();
    auto* sc = b->Alloc<PARTY_SET_CHAT_AUDIO_COMPLETED_STATE_CHANGE>();
    sc->stateChange.stateChangeType = PARTY_SC_SET_CHAT_AUDIO_INPUT_COMPLETED;
    sc->localChatControl = ch;
    sc->audioDeviceSelectionType = selType;
    sc->audioDeviceSelectionContext = b->KeepStr(ctx ? ctx : "");
    sc->asyncIdentifier = asyncId;
    b->ptrs.push_back(&sc->stateChange);
    return kPartyErrorSuccess;
}

PartyError __stdcall Hook_PartyChatControlSetAudioOutput(PARTY_CHAT_CONTROL_HANDLE ch, uint32_t selType, PartyString ctx, void* asyncId) {
    std::lock_guard<std::mutex> lock(g_partyMu);
    PartyBatch* b = NextPartyBatchLocked();
    auto* sc = b->Alloc<PARTY_SET_CHAT_AUDIO_COMPLETED_STATE_CHANGE>();
    sc->stateChange.stateChangeType = PARTY_SC_SET_CHAT_AUDIO_OUTPUT_COMPLETED;
    sc->localChatControl = ch;
    sc->audioDeviceSelectionType = selType;
    sc->audioDeviceSelectionContext = b->KeepStr(ctx ? ctx : "");
    sc->asyncIdentifier = asyncId;
    b->ptrs.push_back(&sc->stateChange);
    return kPartyErrorSuccess;
}

PartyError __stdcall Hook_PartyChatControlSetPermissions(PARTY_CHAT_CONTROL_HANDLE, PARTY_CHAT_CONTROL_HANDLE, uint32_t) {
    return kPartyErrorSuccess;
}

PartyError __stdcall Hook_PartyEndpointGetEntityId(PARTY_ENDPOINT_HANDLE ep, PartyString* entityId) {
    if (!entityId || !ep) return PartyFail("PartyEndpointGetEntityId", "null arg");
    std::lock_guard<std::mutex> lock(g_partyMu);
    PartyEndpointObj* obj = FindEndpointByHandleLocked(ep);
    if (!obj) return PartyFail("PartyEndpointGetEntityId", "unknown ep");
    *entityId = obj->entityId.c_str();
    return kPartyErrorSuccess;
}

PartyError __stdcall Hook_PartyEndpointGetEntityType(PARTY_ENDPOINT_HANDLE ep, PartyString* entityType) {
    if (!entityType || !ep) return PartyFail("PartyEndpointGetEntityType", "null arg");
    std::lock_guard<std::mutex> lock(g_partyMu);
    if (!FindEndpointByHandleLocked(ep)) return PartyFail("PartyEndpointGetEntityType", "unknown ep");
    *entityType = kTitlePlayerType;
    return kPartyErrorSuccess;
}

PartyError __stdcall Hook_PartyEndpointIsLocal(PARTY_ENDPOINT_HANDLE ep, PartyBool* isLocal) {
    if (!isLocal || !ep) return PartyFail("PartyEndpointIsLocal", "null arg");
    std::lock_guard<std::mutex> lock(g_partyMu);
    PartyEndpointObj* obj = FindEndpointByHandleLocked(ep);
    if (!obj) return PartyFail("PartyEndpointIsLocal", "unknown ep");
    *isLocal = obj->isLocal ? 1 : 0;
    return kPartyErrorSuccess;
}

PartyError __stdcall Hook_PartyEndpointGetDevice(PARTY_ENDPOINT_HANDLE ep, PARTY_DEVICE_HANDLE* device) {
    if (!device || !ep) return PartyFail("PartyEndpointGetDevice", "null arg");
    std::lock_guard<std::mutex> lock(g_partyMu);
    PartyNetworkObj* net = nullptr;
    PartyEndpointObj* obj = FindEndpointByHandleLocked(ep, &net);
    if (!obj) return PartyFail("PartyEndpointGetDevice", "unknown ep");
    PartyDeviceObj* found = nullptr;
    if (net) {
        for (PartyDeviceObj* d : net->devices) {
            if (d && d->steamId == obj->ownerSteamId) { found = d; break; }
        }
    }
    if (!found) found = GetOrCreateDeviceLocked(obj->ownerSteamId, obj->isLocal);
    *device = (PARTY_DEVICE_HANDLE)found;
    return kPartyErrorSuccess;
}

PartyError __stdcall Hook_PartyEndpointGetLocalUser(PARTY_ENDPOINT_HANDLE ep, PARTY_LOCAL_USER_HANDLE* localUser) {
    if (!localUser || !ep) return PartyFail("PartyEndpointGetLocalUser", "null arg");
    std::lock_guard<std::mutex> lock(g_partyMu);
    PartyEndpointObj* obj = FindEndpointByHandleLocked(ep);
    if (!obj) return PartyFail("PartyEndpointGetLocalUser", "unknown ep");
    *localUser = (PARTY_LOCAL_USER_HANDLE)obj->localUser;
    return kPartyErrorSuccess;
}

PartyError __stdcall Hook_PartyEndpointGetNetwork(PARTY_ENDPOINT_HANDLE ep, PARTY_NETWORK_HANDLE* network) {
    if (!network || !ep) return PartyFail("PartyEndpointGetNetwork", "null arg");
    std::lock_guard<std::mutex> lock(g_partyMu);
    PartyNetworkObj* net = nullptr;
    if (!FindEndpointByHandleLocked(ep, &net) || !net) return PartyFail("PartyEndpointGetNetwork", "unknown ep/net");
    *network = (PARTY_NETWORK_HANDLE)net;
    return kPartyErrorSuccess;
}

PartyError __stdcall Hook_PartyDeviceIsLocal(PARTY_DEVICE_HANDLE dev, PartyBool* isLocal) {
    if (!isLocal || !dev) return PartyFail("PartyDeviceIsLocal", "null arg");
    std::lock_guard<std::mutex> lock(g_partyMu);
    for (const auto& d : g_partyDevices) {
        if ((PARTY_DEVICE_HANDLE)d.get() == dev) {
            *isLocal = d->isLocal ? 1 : 0;
            return kPartyErrorSuccess;
        }
    }
    return PartyFail("PartyDeviceIsLocal", "unknown dev");
}

PartyError __stdcall Hook_PartyGetRegions(PARTY_HANDLE, uint32_t* count, const PARTY_REGION** regions) {
    if (!count || !regions) return 1;
    static const PARTY_REGION kRegions[] = {
        { "EastUs", 12 },
        { "WestUs", 25 },
        { "WestEurope", 42 }
    };
    *count = 3;
    *regions = kRegions;
    return kPartyErrorSuccess;
}

PartyError __stdcall Hook_PartyNetworkGetEndpoints(PARTY_NETWORK_HANDLE netH, uint32_t* count, const PARTY_ENDPOINT_HANDLE** endpoints) {
    if (!count || !endpoints) return PartyFail("PartyNetworkGetEndpoints", "null arg");
    std::lock_guard<std::mutex> lock(g_partyMu);
    if (!ValidPartyNetworkLocked(netH)) return PartyFail("PartyNetworkGetEndpoints", "invalid net");
    auto* net = (PartyNetworkObj*)netH;
    net->cachedEpHandles.clear();
    for (const auto& ep : net->endpoints) {
        if (!ep->destroyed) net->cachedEpHandles.push_back((PARTY_ENDPOINT_HANDLE)ep.get());
    }
    *count = (uint32_t)net->cachedEpHandles.size();
    *endpoints = net->cachedEpHandles.data();
    return kPartyErrorSuccess;
}

PartyError __stdcall Hook_PartyNetworkGetLocalUsers(PARTY_NETWORK_HANDLE netH, uint32_t* count, const PARTY_LOCAL_USER_HANDLE** users) {
    if (!count || !users) return 1;
    std::lock_guard<std::mutex> lock(g_partyMu);
    if (!ValidPartyNetworkLocked(netH)) return 1;
    auto* net = (PartyNetworkObj*)netH;
    net->cachedUserHandles.clear();
    for (PartyUserObj* u : net->localUsers) net->cachedUserHandles.push_back((PARTY_LOCAL_USER_HANDLE)u);
    *count = (uint32_t)net->cachedUserHandles.size();
    *users = net->cachedUserHandles.data();
    return kPartyErrorSuccess;
}

PartyError __stdcall Hook_PartyNetworkGetChatControls(PARTY_NETWORK_HANDLE netH, uint32_t* count, const PARTY_CHAT_CONTROL_HANDLE** chats) {
    if (!count || !chats) return 1;
    std::lock_guard<std::mutex> lock(g_partyMu);
    if (!ValidPartyNetworkLocked(netH)) return 1;
    auto* net = (PartyNetworkObj*)netH;
    net->cachedChatHandles.clear();
    for (PartyChatObj* c : net->chatControls) net->cachedChatHandles.push_back((PARTY_CHAT_CONTROL_HANDLE)c);
    *count = (uint32_t)net->cachedChatHandles.size();
    *chats = net->cachedChatHandles.data();
    return kPartyErrorSuccess;
}

PartyError __stdcall Hook_PartyNetworkGetInvitations(PARTY_NETWORK_HANDLE netH, uint32_t* count, const PARTY_INVITATION_HANDLE** invitations) {
    if (!count || !invitations) return 1;
    std::lock_guard<std::mutex> lock(g_partyMu);
    if (!ValidPartyNetworkLocked(netH)) return 1;
    auto* net = (PartyNetworkObj*)netH;
    net->cachedInvHandles.clear();
    for (const auto& inv : net->invitations) net->cachedInvHandles.push_back((PARTY_INVITATION_HANDLE)inv.get());
    *count = (uint32_t)net->cachedInvHandles.size();
    *invitations = net->cachedInvHandles.data();
    return kPartyErrorSuccess;
}

PartyError __stdcall Hook_PartyNetworkCreateInvitation(
    PARTY_NETWORK_HANDLE netH, PARTY_LOCAL_USER_HANDLE localUser, const PARTY_INVITATION_CONFIGURATION* cfg,
    void* asyncId, PARTY_INVITATION_HANDLE* outInv) {
    std::lock_guard<std::mutex> lock(g_partyMu);
    if (!ValidPartyNetworkLocked(netH)) return 1;
    auto* net = (PartyNetworkObj*)netH;
    const std::string invId = (cfg && cfg->identifier && cfg->identifier[0]) ? cfg->identifier : MakeGuidString(transport::LocalSteamId());
    const std::string creator = localUser ? ((PartyUserObj*)localUser)->entityId : http::EntityIdFromSteamId(transport::LocalSteamId());
    PartyInvitationObj* inv = AddInvitationLocked(net, invId, creator, cfg ? cfg->revocability : 0);
    if (outInv) *outInv = (PARTY_INVITATION_HANDLE)inv;

    PartyBatch* b = NextPartyBatchLocked();
    auto* sc1 = b->Alloc<PARTY_CREATE_INVITATION_COMPLETED_STATE_CHANGE>();
    sc1->stateChange.stateChangeType = PARTY_SC_CREATE_INVITATION_COMPLETED;
    sc1->network = netH;
    sc1->localUser = localUser;
    sc1->asyncIdentifier = asyncId;
    sc1->invitation = (PARTY_INVITATION_HANDLE)inv;
    b->ptrs.push_back(&sc1->stateChange);

    auto* sc2 = b->Alloc<PARTY_INVITATION_CREATED_STATE_CHANGE>();
    sc2->stateChange.stateChangeType = PARTY_SC_INVITATION_CREATED;
    sc2->network = netH;
    sc2->invitation = (PARTY_INVITATION_HANDLE)inv;
    b->ptrs.push_back(&sc2->stateChange);
    return kPartyErrorSuccess;
}

PartyError __stdcall Hook_PartyInvitationGetInvitationConfiguration(PARTY_INVITATION_HANDLE invH, const PARTY_INVITATION_CONFIGURATION** cfg) {
    if (!cfg || !invH) return 1;
    std::lock_guard<std::mutex> lock(g_partyMu);
    PartyInvitationObj* inv = FindInvitationByHandleLocked(invH);
    if (!inv) return 1;
    *cfg = &inv->cfg;
    return kPartyErrorSuccess;
}

PartyError __stdcall Hook_PartyInvitationGetCreatorEntityId(PARTY_INVITATION_HANDLE invH, PartyString* entityId) {
    if (!entityId || !invH) return 1;
    std::lock_guard<std::mutex> lock(g_partyMu);
    PartyInvitationObj* inv = FindInvitationByHandleLocked(invH);
    if (!inv) return 1;
    *entityId = inv->creatorEntityId.c_str();
    return kPartyErrorSuccess;
}

PartyError __stdcall Hook_PartyGetNetworks(PARTY_HANDLE, uint32_t* count, const PARTY_NETWORK_HANDLE** networks) {
    if (!count || !networks) return 1;
    static std::vector<PARTY_NETWORK_HANDLE> s_nets;
    std::lock_guard<std::mutex> lock(g_partyMu);
    s_nets.clear();
    for (const auto& n : g_partyNetworks) {
        if (!n->destroyed) s_nets.push_back((PARTY_NETWORK_HANDLE)n.get());
    }
    *count = (uint32_t)s_nets.size();
    *networks = s_nets.data();
    return kPartyErrorSuccess;
}

PartyError __stdcall Hook_PartyGetLocalUsers(PARTY_HANDLE, uint32_t* count, const PARTY_LOCAL_USER_HANDLE** users) {
    if (!count || !users) return 1;
    static std::vector<PARTY_LOCAL_USER_HANDLE> s_users;
    std::lock_guard<std::mutex> lock(g_partyMu);
    s_users.clear();
    for (const auto& u : g_partyUsers) s_users.push_back((PARTY_LOCAL_USER_HANDLE)u.get());
    *count = (uint32_t)s_users.size();
    *users = s_users.data();
    return kPartyErrorSuccess;
}

PartyError __stdcall Hook_PartyGetChatControls(PARTY_HANDLE, uint32_t* count, const PARTY_CHAT_CONTROL_HANDLE** chats) {
    if (!count || !chats) return 1;
    static std::vector<PARTY_CHAT_CONTROL_HANDLE> s_chats;
    std::lock_guard<std::mutex> lock(g_partyMu);
    s_chats.clear();
    for (const auto& c : g_partyChats) s_chats.push_back((PARTY_CHAT_CONTROL_HANDLE)c.get());
    *count = (uint32_t)s_chats.size();
    *chats = s_chats.data();
    return kPartyErrorSuccess;
}

PartyError __stdcall Hook_PartyChatControlGetLocalUser(PARTY_CHAT_CONTROL_HANDLE ch, PARTY_LOCAL_USER_HANDLE* localUser) {
    if (!localUser || !ch) return 1;
    std::lock_guard<std::mutex> lock(g_partyMu);
    PartyChatObj* obj = FindChatControlByHandleLocked(ch);
    if (!obj) return 1;
    *localUser = (PARTY_LOCAL_USER_HANDLE)obj->localUser;
    return kPartyErrorSuccess;
}

PartyError __stdcall Hook_PartyChatControlGetEntityType(PARTY_CHAT_CONTROL_HANDLE ch, PartyString* entityType) {
    if (!entityType || !ch) return 1;
    *entityType = kTitlePlayerType;
    return kPartyErrorSuccess;
}

PartyError __stdcall Hook_PartyChatControlGetLanguage(PARTY_CHAT_CONTROL_HANDLE ch, PartyString* lang) {
    if (!lang || !ch) return 1;
    std::lock_guard<std::mutex> lock(g_partyMu);
    PartyChatObj* obj = FindChatControlByHandleLocked(ch);
    *lang = obj ? obj->lang.c_str() : "en-US";
    return kPartyErrorSuccess;
}

PartyError __stdcall Hook_PartyChatControlSetAudioRenderVolume(PARTY_CHAT_CONTROL_HANDLE ch, PARTY_CHAT_CONTROL_HANDLE, float volume) {
    std::lock_guard<std::mutex> lock(g_partyMu);
    if (PartyChatObj* obj = FindChatControlByHandleLocked(ch)) obj->renderVolume = volume;
    return kPartyErrorSuccess;
}

PartyError __stdcall Hook_PartyChatControlGetAudioRenderVolume(PARTY_CHAT_CONTROL_HANDLE ch, PARTY_CHAT_CONTROL_HANDLE, float* volume) {
    if (!volume) return 1;
    std::lock_guard<std::mutex> lock(g_partyMu);
    PartyChatObj* obj = FindChatControlByHandleLocked(ch);
    *volume = obj ? obj->renderVolume : 1.0f;
    return kPartyErrorSuccess;
}

PartyError __stdcall Hook_PartyChatControlSetIncomingAudioMuted(PARTY_CHAT_CONTROL_HANDLE ch, PARTY_CHAT_CONTROL_HANDLE, PartyBool muted) {
    std::lock_guard<std::mutex> lock(g_partyMu);
    if (PartyChatObj* obj = FindChatControlByHandleLocked(ch)) obj->incomingAudioMuted = muted != 0;
    return kPartyErrorSuccess;
}

PartyError __stdcall Hook_PartyChatControlGetIncomingAudioMuted(PARTY_CHAT_CONTROL_HANDLE ch, PARTY_CHAT_CONTROL_HANDLE, PartyBool* muted) {
    if (!muted) return 1;
    std::lock_guard<std::mutex> lock(g_partyMu);
    PartyChatObj* obj = FindChatControlByHandleLocked(ch);
    *muted = (obj && obj->incomingAudioMuted) ? 1 : 0;
    return kPartyErrorSuccess;
}

PartyError __stdcall Hook_PartyChatControlSetIncomingTextMuted(PARTY_CHAT_CONTROL_HANDLE ch, PARTY_CHAT_CONTROL_HANDLE, PartyBool muted) {
    std::lock_guard<std::mutex> lock(g_partyMu);
    if (PartyChatObj* obj = FindChatControlByHandleLocked(ch)) obj->incomingTextMuted = muted != 0;
    return kPartyErrorSuccess;
}

PartyError __stdcall Hook_PartyChatControlGetIncomingTextMuted(PARTY_CHAT_CONTROL_HANDLE ch, PARTY_CHAT_CONTROL_HANDLE, PartyBool* muted) {
    if (!muted) return 1;
    std::lock_guard<std::mutex> lock(g_partyMu);
    PartyChatObj* obj = FindChatControlByHandleLocked(ch);
    *muted = (obj && obj->incomingTextMuted) ? 1 : 0;
    return kPartyErrorSuccess;
}

PartyError __stdcall Hook_PartyChatControlSetTextChatOptions(PARTY_CHAT_CONTROL_HANDLE ch, uint32_t options, void* asyncId) {
    std::lock_guard<std::mutex> lock(g_partyMu);
    PartyBatch* b = NextPartyBatchLocked();
    auto* sc = b->Alloc<PARTY_SET_TEXT_CHAT_OPTIONS_COMPLETED_STATE_CHANGE>();
    sc->stateChange.stateChangeType = PARTY_SC_SET_TEXT_CHAT_OPTIONS_COMPLETED;
    sc->localChatControl = ch;
    sc->options = options;
    sc->asyncIdentifier = asyncId;
    b->ptrs.push_back(&sc->stateChange);
    return kPartyErrorSuccess;
}

PartyError __stdcall Hook_PartyChatControlSetTranscriptionOptions(PARTY_CHAT_CONTROL_HANDLE ch, uint32_t options, void* asyncId) {
    std::lock_guard<std::mutex> lock(g_partyMu);
    PartyBatch* b = NextPartyBatchLocked();
    auto* sc = b->Alloc<PARTY_SET_TRANSCRIPTION_OPTIONS_COMPLETED_STATE_CHANGE>();
    sc->stateChange.stateChangeType = PARTY_SC_SET_TRANSCRIPTION_OPTIONS_COMPLETED;
    sc->localChatControl = ch;
    sc->options = options;
    sc->asyncIdentifier = asyncId;
    b->ptrs.push_back(&sc->stateChange);
    return kPartyErrorSuccess;
}

PartyError __stdcall Hook_PartyChatControlGetLocalChatIndicator(PARTY_CHAT_CONTROL_HANDLE, uint32_t* indicator) {
    if (!indicator) return 1;
    *indicator = 0;
    return kPartyErrorSuccess;
}

PartyError __stdcall Hook_PartyChatControlGetChatIndicator(PARTY_CHAT_CONTROL_HANDLE, PARTY_CHAT_CONTROL_HANDLE, uint32_t* indicator) {
    if (!indicator) return 1;
    *indicator = 0;
    return kPartyErrorSuccess;
}

PartyError __stdcall Hook_PartyChatControlGetAvailableTextToSpeechProfiles(
    PARTY_CHAT_CONTROL_HANDLE, uint32_t* count, const PARTY_TEXT_TO_SPEECH_PROFILE_HANDLE** profiles) {
    if (!count || !profiles) return 1;
    *count = 0;
    *profiles = nullptr;
    return kPartyErrorSuccess;
}

PartyError __stdcall Hook_PartyChatControlSetTextToSpeechProfile(
    PARTY_CHAT_CONTROL_HANDLE ch, uint32_t type, PartyString profileId, void* asyncId) {
    std::lock_guard<std::mutex> lock(g_partyMu);
    PartyBatch* b = NextPartyBatchLocked();
    auto* sc = b->Alloc<PARTY_SET_TEXT_TO_SPEECH_PROFILE_COMPLETED_STATE_CHANGE>();
    sc->stateChange.stateChangeType = PARTY_SC_SET_TEXT_TO_SPEECH_PROFILE_COMPLETED;
    sc->localChatControl = ch;
    sc->type = type;
    sc->profileIdentifier = b->KeepStr(profileId ? profileId : "");
    sc->asyncIdentifier = asyncId;
    b->ptrs.push_back(&sc->stateChange);
    return kPartyErrorSuccess;
}

PartyError __stdcall Hook_PartyChatControlSendText(
    PARTY_CHAT_CONTROL_HANDLE, uint32_t, const PARTY_CHAT_CONTROL_HANDLE*, PartyString, uint32_t, const PARTY_DATA_BUFFER*) {
    return kPartyErrorSuccess;
}

PartyError __stdcall Hook_PartyChatControlSynthesizeTextToSpeech(PARTY_CHAT_CONTROL_HANDLE, uint32_t, PartyString, void*) {
    return kPartyErrorSuccess;
}

PartyError __stdcall Hook_PartySetWorkMode(uint32_t, uint32_t) { return kPartyErrorSuccess; }
PartyError __stdcall Hook_PartyGetWorkMode(uint32_t, uint32_t* mode) { if (mode) *mode = 0; return kPartyErrorSuccess; }
PartyError __stdcall Hook_PartyDoWork(PARTY_HANDLE, uint32_t) { return kPartyErrorSuccess; }
PartyError __stdcall Hook_PartySetOption(void*, uint32_t, const void*) { return kPartyErrorSuccess; }
PartyError __stdcall Hook_PartyGetOption(void*, uint32_t, void*) { return kPartyErrorSuccess; }
PartyError __stdcall Hook_PartySetThreadAffinityMask(uint32_t, uint64_t) { return kPartyErrorSuccess; }

void HookExport(HMODULE mod, const char* name, void* detour) {
    if (!mod) return;
    void* target = (void*)GetProcAddress(mod, name);
    if (!target) return;
    void* unused = nullptr;
    MH_STATUS st = MH_CreateHook(target, detour, &unused);
    if (st == MH_OK || st == MH_ERROR_ALREADY_CREATED) {
        MH_EnableHook(target);
    }
}

std::string DirOfPath(const std::string& path) {
    const size_t slash = path.find_last_of("\\/");
    return (slash != std::string::npos) ? path.substr(0, slash + 1) : ".\\";
}

std::vector<std::string> GetPlayFabSearchDirs(const std::string& iniPath) {
    std::vector<std::string> dirs;
    auto addUnique = [&dirs](const std::string& d) {
        if (d.empty()) return;
        for (const auto& existing : dirs) {
            if (_stricmp(existing.c_str(), d.c_str()) == 0) return;
        }
        dirs.push_back(d);
    };

    HMODULE hm = nullptr;
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCSTR)&GetPlayFabSearchDirs, &hm) && hm) {
        char dllBuf[MAX_PATH] = {};
        if (GetModuleFileNameA(hm, dllBuf, MAX_PATH) > 0) {
            addUnique(DirOfPath(dllBuf));
        }
    }
    if (!iniPath.empty()) addUnique(DirOfPath(iniPath));

    char exeBuf[MAX_PATH] = {};
    if (GetModuleFileNameA(nullptr, exeBuf, MAX_PATH) > 0) {
        addUnique(DirOfPath(exeBuf));
    }
    return dirs;
}

bool HasAnyPlayFabModule(const std::vector<std::string>& dirs, std::initializer_list<const char*> names) {
    for (const char* name : names) {
        if (GetModuleHandleA(name) != nullptr) return true;
        for (const auto& dir : dirs) {
            if (GetFileAttributesA((dir + name).c_str()) != INVALID_FILE_ATTRIBUTES) {
                return true;
            }
        }
    }
    return false;
}

HMODULE LoadOrFindPlayFabModule(const std::vector<std::string>& dirs, std::initializer_list<const char*> names) {
    for (const char* name : names) {
        if (HMODULE h = GetModuleHandleA(name)) return h;
    }
    for (const char* name : names) {
        for (const auto& dir : dirs) {
            const std::string full = dir + name;
            if (GetFileAttributesA(full.c_str()) != INVALID_FILE_ATTRIBUTES) {
                if (HMODULE h = LoadLibraryA(full.c_str())) return h;
            }
        }
    }
    return nullptr;
}

std::string ResolvePlayFabIniPath() {
    char iniPath[MAX_PATH] = {};
    GetModuleFileNameA(nullptr, iniPath, MAX_PATH);
    std::string cand = DirOfPath(iniPath) + "ReFix.ini";
    if (GetFileAttributesA(cand.c_str()) != INVALID_FILE_ATTRIBUTES) return cand;
    HMODULE hm = nullptr;
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCSTR)&ResolvePlayFabIniPath, &hm) && hm) {
        char dllBuf[MAX_PATH] = {};
        if (GetModuleFileNameA(hm, dllBuf, MAX_PATH) > 0) {
            std::string dc = DirOfPath(dllBuf) + "ReFix.ini";
            if (GetFileAttributesA(dc.c_str()) != INVALID_FILE_ATTRIBUTES) return dc;
        }
    }
    if (GetFileAttributesA(".\\ReFix.ini") != INVALID_FILE_ATTRIBUTES) return ".\\ReFix.ini";
    return cand;
}

bool ShouldActivatePlayFab() {
    if (refix::overlay::settings::IsOfficialServersActive()) {
        ReFixLog("[PlayFab] Official servers active; skipping PlayFab/Party emulation");
        return false;
    }
    const std::string ini = ResolvePlayFabIniPath();

    char backend[64] = {};
    GetPrivateProfileStringA("PlayFab", "Backend", "auto", backend, sizeof(backend), ini.c_str());
    if (_stricmp(backend, "OfficialPlayFab") == 0 || _stricmp(backend, "none") == 0 || _stricmp(backend, "off") == 0) {
        ReFixLog("[PlayFab] Backend='%s' in ReFix.ini; PlayFab emulation disabled", backend);
        return false;
    }
    if (_stricmp(backend, "ReFixPlayFab") == 0) return true;

    // Auto-detect PlayFabMultiplayerWin.dll, PartyWin.dll, or Unity's PartyWin32.dll
    // across our own DLL folder (e.g. <Game>_Data\Plugins\x86_64\), ini dir, and exe dir.
    const auto dirs = GetPlayFabSearchDirs(ini);
    return HasAnyPlayFabModule(dirs, { "PlayFabMultiplayerWin.dll", "PartyWin.dll", "PartyWin32.dll" });
}

} // namespace

void Initialize() {
    if (!ShouldActivatePlayFab()) return;
    if (g_active.exchange(true)) return;

    MH_Initialize();

    char persona[128] = "Player";
    const std::string ini = ResolvePlayFabIniPath();
    GetPrivateProfileStringA("User", "Name", "Player", persona, sizeof(persona), ini.c_str());

    transport::Init(OnPlayFabPacket);
    http::Install(transport::LocalSteamId(), persona);

    const auto searchDirs = GetPlayFabSearchDirs(ini);
    HMODULE hMp = LoadOrFindPlayFabModule(searchDirs, { "PlayFabMultiplayerWin.dll" });
    if (hMp) {
#define HMP(fn) HookExport(hMp, #fn, (void*)&Hook_##fn)
        HMP(PFMultiplayerInitialize);
        HMP(PFMultiplayerUninitialize);
        HMP(PFMultiplayerSetEntityToken);
        HMP(PFMultiplayerGetErrorMessage);
        HMP(PFMultiplayerStartProcessingLobbyStateChanges);
        HMP(PFMultiplayerFinishProcessingLobbyStateChanges);
        HMP(PFMultiplayerCreateAndJoinLobby);
        HMP(PFMultiplayerFindLobbies);
        HMP(PFMultiplayerJoinLobby);
        HMP(PFMultiplayerJoinArrangedLobby);
        HMP(PFMultiplayerStartListeningForLobbyInvites);
        HMP(PFMultiplayerStopListeningForLobbyInvites);
        HMP(PFMultiplayerGetLobbyInviteListenerStatus);
        HMP(PFLobbyGetLobbyId);
        HMP(PFLobbyGetMaxMemberCount);
        HMP(PFLobbyGetOwner);
        HMP(PFLobbyGetAccessPolicy);
        HMP(PFLobbyGetConnectionString);
        HMP(PFLobbyAddMember);
        HMP(PFLobbyLeave);
        HMP(PFLobbyPostUpdate);
        HMP(PFLobbyGetLobbyProperty);
        HMP(PFLobbyGetMemberProperty);
        HMP(PFLobbyGetSearchProperty);
        HMP(PFMultiplayerStartProcessingMatchmakingStateChanges);
        HMP(PFMultiplayerFinishProcessingMatchmakingStateChanges);
        HMP(PFMultiplayerCreateMatchmakingTicket);
        HMP(PFMultiplayerDestroyMatchmakingTicket);
        HMP(PFMatchmakingTicketGetStatus);
        HMP(PFMatchmakingTicketCancel);
        HMP(PFMatchmakingTicketGetMatch);
#undef HMP
        ReFixLog("[PlayFab-MP] Hooked PlayFabMultiplayerWin.dll (31 exports)");
    }

    HMODULE hParty = LoadOrFindPlayFabModule(searchDirs, { "PartyWin.dll", "PartyWin32.dll" });
    if (hParty) {
#define HPT(fn) HookExport(hParty, #fn, (void*)&Hook_##fn)
        HPT(PartyInitialize);
        HPT(PartyCleanup);
        HPT(PartySetMemoryCallbacks);
        HPT(PartyGetErrorMessage);
        HPT(PartyStartProcessingStateChanges);
        HPT(PartyFinishProcessingStateChanges);
        HPT(PartyCreateLocalUser);
        HPT(PartyDestroyLocalUser);
        HPT(PartyLocalUserUpdateEntityToken);
        HPT(PartyLocalUserGetEntityId);
        HPT(PartyGetLocalDevice);
        HPT(PartyCreateNewNetwork);
        HPT(PartyConnectToNetwork);
        HPT(PartySerializeNetworkDescriptor);
        HPT(PartyDeserializeNetworkDescriptor);
        HPT(PartyNetworkGetNetworkDescriptor);
        HPT(PartyNetworkAuthenticateLocalUser);
        HPT(PartyNetworkLeaveNetwork);
        HPT(PartyNetworkCreateEndpoint);
        HPT(PartyNetworkGetDevices);
        HPT(PartyNetworkGetDeviceConnectionType);
        HPT(PartyEndpointGetUniqueIdentifier);
        HPT(PartyEndpointSendMessage);
        HPT(PartyNetworkConnectChatControl);
        HPT(PartyDeviceCreateChatControl);
        HPT(PartyDeviceDestroyChatControl);
        HPT(PartyChatControlGetEntityId);
        HPT(PartyChatControlIsLocal);
        HPT(PartyChatControlSetAudioInputMuted);
        HPT(PartyChatControlPopulateAvailableTextToSpeechProfiles);
        HPT(PartyChatControlSetAudioOutput);
        HPT(PartyChatControlSetAudioInput);
        HPT(PartyChatControlSetPermissions);
        HPT(PartyEndpointGetEntityId);
        HPT(PartyEndpointGetEntityType);
        HPT(PartyEndpointIsLocal);
        HPT(PartyEndpointGetDevice);
        HPT(PartyEndpointGetLocalUser);
        HPT(PartyEndpointGetNetwork);
        HPT(PartyDeviceIsLocal);
        HPT(PartyGetRegions);
        HPT(PartyNetworkGetEndpoints);
        HPT(PartyNetworkGetLocalUsers);
        HPT(PartyNetworkGetChatControls);
        HPT(PartyNetworkGetInvitations);
        HPT(PartyNetworkCreateInvitation);
        HPT(PartyInvitationGetInvitationConfiguration);
        HPT(PartyInvitationGetCreatorEntityId);
        HPT(PartyGetNetworks);
        HPT(PartyGetLocalUsers);
        HPT(PartyGetChatControls);
        HPT(PartyChatControlGetLocalUser);
        HPT(PartyChatControlGetEntityType);
        HPT(PartyChatControlGetLanguage);
        HPT(PartyChatControlSetAudioRenderVolume);
        HPT(PartyChatControlGetAudioRenderVolume);
        HPT(PartyChatControlSetIncomingAudioMuted);
        HPT(PartyChatControlGetIncomingAudioMuted);
        HPT(PartyChatControlSetIncomingTextMuted);
        HPT(PartyChatControlGetIncomingTextMuted);
        HPT(PartyChatControlSetTextChatOptions);
        HPT(PartyChatControlSetTranscriptionOptions);
        HPT(PartyChatControlGetLocalChatIndicator);
        HPT(PartyChatControlGetChatIndicator);
        HPT(PartyChatControlGetAvailableTextToSpeechProfiles);
        HPT(PartyChatControlSetTextToSpeechProfile);
        HPT(PartyChatControlSendText);
        HPT(PartyChatControlSynthesizeTextToSpeech);
        HPT(PartySetWorkMode);
        HPT(PartyGetWorkMode);
        HPT(PartyDoWork);
        HPT(PartySetOption);
        HPT(PartyGetOption);
        HPT(PartySetThreadAffinityMask);
#undef HPT
        ReFixLog("[PlayFab-Party] Hooked Party DLL (74 exports)");
    }

    g_hooksInstalled.store(true);
}

void Shutdown() {
    if (!g_active.exchange(false)) return;
    http::Shutdown();
    transport::Shutdown();
}

bool IsActive() {
    return g_active.load(std::memory_order_acquire);
}

static std::string EscapeJsonStr(const std::string& s) {
    std::string out;
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') { out.push_back('\\'); out.push_back((char)c); }
        else if (c < 0x20) continue;
        else out.push_back((char)c);
    }
    return out;
}

static std::string ExtractJsonField(const std::string& body, const char* key) {
    std::string needle = std::string("\"") + key + "\"";
    size_t pos = body.find(needle);
    if (pos == std::string::npos) return "";
    pos = body.find(':', pos + needle.size());
    if (pos == std::string::npos) return "";
    size_t q1 = body.find('"', pos + 1);
    if (q1 == std::string::npos) return "";
    size_t q2 = body.find('"', q1 + 1);
    if (q2 == std::string::npos) return "";
    return body.substr(q1 + 1, q2 - (q1 + 1));
}

static std::string SerializeLobbyJson(const LobbyObj& l) {
    static const char* kPolicies[] = { "Public", "Friends", "Private" };
    const char* policyStr = ((uint32_t)l.accessPolicy < 3) ? kPolicies[(uint32_t)l.accessPolicy] : "Public";
    const char* lockStr = (l.lockState == PFLobbyMembershipLock::Locked) ? "Locked" : "Unlocked";
    std::string out = "{\"LobbyId\":\"" + EscapeJsonStr(l.lobbyId) + "\",\"ConnectionString\":\"" + EscapeJsonStr(l.connectionString) +
                      "\",\"MaxPlayers\":" + std::to_string(l.maxMemberCount) + ",\"CurrentPlayers\":" + std::to_string(l.members.size()) +
                      ",\"ChangeNumber\":1,\"AccessPolicy\":\"" + policyStr + "\",\"MembershipLock\":\"" + lockStr +
                      "\",\"Owner\":{\"Id\":\"" + EscapeJsonStr(l.ownerEntityId) + "\",\"Type\":\"title_player_account\"},\"SearchData\":{";
    bool first = true;
    for (const auto& [k, v] : l.searchProps) {
        if (!first) out += ",";
        first = false;
        out += "\"" + EscapeJsonStr(k) + "\":\"" + EscapeJsonStr(v) + "\"";
    }
    out += "},\"LobbyData\":{";
    first = true;
    for (const auto& [k, v] : l.lobbyProps) {
        if (!first) out += ",";
        first = false;
        out += "\"" + EscapeJsonStr(k) + "\":\"" + EscapeJsonStr(v) + "\"";
    }
    out += "},\"Members\":[";
    bool firstMem = true;
    for (const auto& m : l.members) {
        if (!firstMem) out += ",";
        firstMem = false;
        out += "{\"MemberEntity\":{\"Id\":\"" + EscapeJsonStr(m.entityId) + "\",\"Type\":\"title_player_account\"},\"MemberData\":{";
        bool fp = true;
        for (const auto& [pk, pv] : m.props) {
            if (!fp) out += ",";
            fp = false;
            out += "\"" + EscapeJsonStr(pk) + "\":\"" + EscapeJsonStr(pv) + "\"";
        }
        out += "}}";
    }
    out += "]}";
    return out;
}

std::string HandleRestFindLobbies(const std::string& reqBody) {
    std::string filter = ExtractJsonField(reqBody, "Filter");
    transport::Broadcast(transport::MSG_LOBBY_QUERY, nullptr, 0, true);
    std::lock_guard<std::mutex> lock(g_pfMu);
    std::string list = "[";
    bool first = true;
    for (const auto& up : g_lobbies) {
        if (!MatchesLobbyFilter(*up, filter)) continue;
        if (!first) list += ",";
        first = false;
        list += SerializeLobbyJson(*up);
    }
    list += "]";
    return "{\"code\":200,\"status\":\"OK\",\"data\":{\"Lobbies\":" + list + ",\"Pagination\":{\"ContinuationToken\":\"\",\"TotalMatchedLobbyCount\":" + std::to_string(first ? 0 : 1) + "}}}";
}

std::string HandleRestGetLobby(const std::string& reqBody) {
    std::string lid = ExtractJsonField(reqBody, "LobbyId");
    std::lock_guard<std::mutex> lock(g_pfMu);
    LobbyObj* l = FindLobbyById(lid);
    if (!l) return "{\"code\":404,\"status\":\"NotFound\",\"error\":\"LobbyNotFound\",\"errorMessage\":\"Lobby not found\"}";
    return "{\"code\":200,\"status\":\"OK\",\"data\":{\"Lobby\":" + SerializeLobbyJson(*l) + "}}";
}

} // namespace refix::playfab
