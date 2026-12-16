#include "pa_rooms.h"
#include "pa_mod_context.h"
#include "refix_gql.h"
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <map>
#include <mutex>
#include <set>
#include <vector>

namespace pa::rooms {

namespace {

constexpr const char* kPresenceKey = "refix_pa_room";
constexpr const char* kPresenceVersion = "v1";
constexpr const char* kPresenceVersionV2 = "v2";
constexpr size_t kMaxPresenceBytes = 255;
constexpr size_t kPresenceFields = 7;
constexpr size_t kPresenceFieldsV2 = 9;
constexpr int kDefaultPing = 40;

// ServerlessP2P wire protocol (P2PServerProxy / P2PClientProxy)
constexpr uint8_t kRelayJsonFlag = 0x01;
constexpr uint8_t kRelayPacketFlag = 0x02;
constexpr size_t kRelayEndpointBytes = 6; // ipv4:4 + port:2
constexpr uint8_t kRelayToHost = 0x01;
constexpr uint8_t kRelayToClient = 0x02;
constexpr uint8_t kVirtualNet0 = 10;
constexpr uint8_t kVirtualNet1 = 80;

std::string RelayBindIp() {
    char ip[64] = {};
    if (Backend() && Backend()->GetP2PRelayBindIp(ip, sizeof(ip)) && ip[0]) {
        return std::string(ip);
    }
    return "127.0.0.1";
}

uint16_t RelayPort() {
    uint16_t p = Backend() ? Backend()->GetP2PRelayPort() : 0;
    return p ? p : 27100;
}

struct RelayProxyState {
    std::mutex mutex;
    uint32_t serverIpHost = 0;
    uint16_t serverPort = 0;
    bool hasServerProxy = false;
    uint32_t clientIpHost = 0;
    uint16_t clientPort = 0;
    bool hasClientProxy = false;
    std::map<uint64_t, uint32_t> virtualBySteam;
    std::map<uint32_t, uint64_t> steamByVirtual;
} g_relay;

uint32_t VirtualAddressLocked(uint64_t steamId) {
    auto it = g_relay.virtualBySteam.find(steamId);
    if (it != g_relay.virtualBySteam.end()) return it->second;
    uint32_t index = static_cast<uint32_t>(g_relay.virtualBySteam.size()) + 1u;
    uint32_t ip = (static_cast<uint32_t>(kVirtualNet0) << 24) |
                  (static_cast<uint32_t>(kVirtualNet1) << 16) | (index & 0xFFFFu);
    g_relay.virtualBySteam[steamId] = ip;
    g_relay.steamByVirtual[ip] = steamId;
    PaLog("[PA-Rooms] P2P peer %llu -> virtual %u.%u.%u.%u",
          static_cast<unsigned long long>(steamId),
          (ip >> 24) & 0xFFu, (ip >> 16) & 0xFFu, (ip >> 8) & 0xFFu, ip & 0xFFu);
    return ip;
}

std::string DottedAddress(uint32_t ip) {
    return std::to_string((ip >> 24) & 0xFFu) + "." + std::to_string((ip >> 16) & 0xFFu) + "." +
           std::to_string((ip >> 8) & 0xFFu) + "." + std::to_string(ip & 0xFFu);
}

uint32_t HeaderAddress(const uint8_t* h) {
    return (static_cast<uint32_t>(h[0]) << 24) | (static_cast<uint32_t>(h[1]) << 16) |
           (static_cast<uint32_t>(h[2]) << 8) | static_cast<uint32_t>(h[3]);
}

void SendRelayJson(uint32_t ipHost, uint16_t portHost, const std::string& json) {
    if (!Backend()) return;
    std::string pkt;
    pkt.reserve(1 + json.size());
    pkt.push_back(static_cast<char>(kRelayJsonFlag));
    pkt.append(json);
    Backend()->SendP2PRelayToLocalUdp(pkt.data(), pkt.size(), ipHost, portHost);
}

std::string EndpointReplyJson(const char* msgType, bool ok, const std::string& ip, uint16_t port) {
    return std::string("{\"msgType\":\"") + msgType + "\",\"isSuccess\":" + (ok ? "true" : "false") +
           ",\"ip\":" + ReFixGql::JsonString(ip) + ",\"port\":" + std::to_string(port) + "}";
}

uint64_t ParseTargetSteamId(const std::string& target) {
    std::string s = target;
    if (s.rfind("fake_", 0) == 0) s = s.substr(5);
    return strtoull(s.c_str(), nullptr, 10);
}

void OnRelayLocalUdp(const uint8_t* data, size_t len, uint32_t srcIpHost, uint16_t srcPortHost, void* /*userData*/) {
    if (!data || len == 0 || !Backend()) return;
    if (data[0] == kRelayJsonFlag) {
        std::string json(reinterpret_cast<const char*>(data) + 1, len - 1);
        std::string type = ReFixGql::JsonStringMember(json, "msgType");
        if (type == "SERVER_LOGIN") {
            {
                std::lock_guard<std::mutex> lock(g_relay.mutex);
                g_relay.serverIpHost = srcIpHost;
                g_relay.serverPort = srcPortHost;
                g_relay.hasServerProxy = true;
            }
            PaLog("[PA-Rooms] P2PServerProxy logged in (local port %u)", srcPortHost);
            SendRelayJson(srcIpHost, srcPortHost, EndpointReplyJson("SERVER_LOGIN_REPLAY", true, RelayBindIp(), RelayPort()));
        } else if (type == "CLIENT_LOGIN") {
            std::lock_guard<std::mutex> lock(g_relay.mutex);
            g_relay.clientIpHost = srcIpHost;
            g_relay.clientPort = srcPortHost;
            g_relay.hasClientProxy = true;
            PaLog("[PA-Rooms] P2PClientProxy logged in (local port %u)", srcPortHost);
        } else if (type == "CLIENT_QUERY") {
            std::string target = ReFixGql::JsonStringMember(json, "targetId");
            uint64_t steamId = ParseTargetSteamId(target);
            uint64_t selfId = Backend()->GetLocalSteamId();
            bool ok = (steamId != 0 && steamId != selfId);
            uint32_t ip = 0;
            {
                std::lock_guard<std::mutex> lock(g_relay.mutex);
                g_relay.clientIpHost = srcIpHost;
                g_relay.clientPort = srcPortHost;
                g_relay.hasClientProxy = true;
                if (ok) ip = VirtualAddressLocked(steamId);
            }
            PaLog("[PA-Rooms] CLIENT_QUERY target='%s' -> %s", target.c_str(), ok ? DottedAddress(ip).c_str() : "rejected");
            SendRelayJson(srcIpHost, srcPortHost, EndpointReplyJson("CLIENT_QUERY_REPLY", ok, ok ? DottedAddress(ip) : "0", RelayPort()));
        }
        return;
    }

    if (data[0] == kRelayPacketFlag) {
        if (len <= 1 + kRelayEndpointBytes) return;
        uint64_t peerSteamId = 0;
        bool fromHost = false;
        {
            std::lock_guard<std::mutex> lock(g_relay.mutex);
            auto it = g_relay.steamByVirtual.find(HeaderAddress(data + 1));
            if (it == g_relay.steamByVirtual.end()) return;
            peerSteamId = it->second;
            fromHost = g_relay.hasServerProxy && srcPortHost == g_relay.serverPort;
        }
        size_t payloadLen = len - 1 - kRelayEndpointBytes;
        std::vector<uint8_t> envelope(1 + payloadLen);
        envelope[0] = fromHost ? kRelayToClient : kRelayToHost;
        memcpy(envelope.data() + 1, data + 1 + kRelayEndpointBytes, payloadLen);
        Backend()->SendP2PRelayToPeer(peerSteamId, envelope.data(), envelope.size(), false);
    }
}

void OnRelayPeerPacket(uint64_t fromSteamId, const uint8_t* data, size_t len, void* /*userData*/) {
    if (!data || len < 2 || !Backend()) return;
    bool toHost = (data[0] == kRelayToHost);
    uint32_t proxyIp = 0;
    uint16_t proxyPort = 0;
    uint32_t virtualIp = 0;
    {
        std::lock_guard<std::mutex> lock(g_relay.mutex);
        bool ready = toHost ? g_relay.hasServerProxy : g_relay.hasClientProxy;
        if (!ready) return;
        proxyIp = toHost ? g_relay.serverIpHost : g_relay.clientIpHost;
        proxyPort = toHost ? g_relay.serverPort : g_relay.clientPort;
        virtualIp = VirtualAddressLocked(fromSteamId);
    }

    uint16_t rPort = RelayPort();
    std::vector<uint8_t> packet(1 + kRelayEndpointBytes + (len - 1));
    packet[0] = kRelayPacketFlag;
    packet[1] = static_cast<uint8_t>((virtualIp >> 24) & 0xFFu);
    packet[2] = static_cast<uint8_t>((virtualIp >> 16) & 0xFFu);
    packet[3] = static_cast<uint8_t>((virtualIp >> 8) & 0xFFu);
    packet[4] = static_cast<uint8_t>(virtualIp & 0xFFu);
    packet[5] = static_cast<uint8_t>((rPort >> 8) & 0xFFu);
    packet[6] = static_cast<uint8_t>(rPort & 0xFFu);
    memcpy(packet.data() + 1 + kRelayEndpointBytes, data + 1, len - 1);
    Backend()->SendP2PRelayToLocalUdp(packet.data(), packet.size(), proxyIp, proxyPort);
}

struct Room {
    std::string roomId; // host SteamID64
    std::string name;
    std::string mode;
    std::string mapList;
    std::string curMapId = "0";
    std::string pwdHash;
    int gamers = 1;
    int closedSeatsMask = 0;
    bool isGaming = false;
    int64_t createTime = 0;
};

std::mutex g_mutex;
bool g_hosting = false;
Room g_ownRoom;
std::set<uint64_t> g_knownFriends;
int g_ownCurMapId = 0;
int g_ownStartTime = 0;

std::string OwnerAccountId(const std::string& steamId) {
    return "fake_" + steamId;
}

std::string Sanitize(const std::string& s) {
    std::string out = s;
    for (char& c : out) if (c == '|') c = '/';
    return out;
}

std::string EncodePresence(const Room& room) {
    std::string value = std::string(kPresenceVersionV2) + "|" + std::to_string(room.gamers) + "|" +
                        (room.isGaming ? "1" : "0") + "|" + std::to_string(room.closedSeatsMask) + "|" +
                        Sanitize(room.pwdHash) + "|" + Sanitize(room.curMapId) + "|" +
                        Sanitize(room.mode) + "|" + Sanitize(room.mapList) + "|";
    std::string name = room.name;
    if (value.size() + name.size() > kMaxPresenceBytes) {
        name = name.substr(0, kMaxPresenceBytes > value.size() ? kMaxPresenceBytes - value.size() : 0);
    }
    return value + name;
}

bool DecodePresence(uint64_t steamId, const std::string& value, Room& room) {
    auto splitFixed = [&](size_t count, std::vector<std::string>& parts) {
        parts.clear();
        size_t start = 0;
        while (parts.size() + 1 < count) {
            size_t bar = value.find('|', start);
            if (bar == std::string::npos) return false;
            parts.push_back(value.substr(start, bar - start));
            start = bar + 1;
        }
        parts.push_back(value.substr(start));
        return true;
    };

    std::vector<std::string> parts;
    if (value.rfind("v2|", 0) == 0 && splitFixed(kPresenceFieldsV2, parts)) {
        room.roomId = std::to_string(steamId);
        room.gamers = atoi(parts[1].c_str());
        room.isGaming = parts[2] == "1";
        room.closedSeatsMask = atoi(parts[3].c_str());
        room.pwdHash = parts[4];
        room.curMapId = parts[5].empty() ? "0" : parts[5];
        room.mode = parts[6];
        room.mapList = parts[7];
        room.name = parts[8];
        return true;
    }
    if (!splitFixed(kPresenceFields, parts) || parts[0] != kPresenceVersion) return false;
    room.roomId = std::to_string(steamId);
    room.gamers = atoi(parts[1].c_str());
    room.isGaming = parts[2] == "1";
    room.curMapId = parts[3].empty() ? "0" : parts[3];
    room.mode = parts[4];
    room.mapList = parts[5];
    room.name = parts[6];
    return true;
}

void PublishOwnRoomLocked() {
    auto* b = Backend();
    bool ok = b ? b->SetRichPresence(kPresenceKey, g_hosting ? EncodePresence(g_ownRoom).c_str() : "") : false;
    PaLog("[PA-Rooms] Rich presence %s %s", g_hosting ? "published" : "cleared", ok ? "" : "(Steam unavailable)");
}

std::string RoomJson(const Room& room) {
    using ReFixGql::JsonString;
    const char* digits = room.curMapId.find_first_not_of("-0123456789") == std::string::npos ? room.curMapId.c_str() : "0";
    std::string ownerAcc = OwnerAccountId(room.roomId);
    return "{\"roomId\":" + JsonString(room.roomId) + ",\"roomOwnerId\":" + JsonString(ownerAcc) +
           ",\"roomName\":" + JsonString(room.name) + ",\"p2pServerIp\":" + JsonString(RelayBindIp()) +
           ",\"curGamerNum\":" + std::to_string(room.gamers) +
           ",\"closedSeatsMask\":" + std::to_string(room.closedSeatsMask) +
           ",\"pwdHash\":" + JsonString(room.pwdHash) +
           ",\"createTime\":" + std::to_string(room.createTime) + ",\"isGaming\":" + (room.isGaming ? "true" : "false") +
           ",\"mapIndexListStr\":" + JsonString(room.mapList) + ",\"curMapId\":" + digits +
           ",\"modeName\":" + JsonString(room.mode) + ",\"roomRegion\":\"us-east-1\",\"ping\":" + std::to_string(kDefaultPing) +
           ",\"currentIds\":[" + JsonString(ownerAcc) + "],\"currentGamerIds\":[" + JsonString(ownerAcc) + "]" +
           ",\"settingInfo\":{\"loopMap\":false,\"reselectCharacterEveryGame\":false,\"teamSizeBalancing\":true" +
           ",\"isImmuneToDizzy\":false,\"disableWeapon\":false,\"disableFriendlyFire\":false,\"disableSabotage\":false" +
           ",\"maxHealthRatio\":1,\"maxPowerRatio\":1,\"powerRegenRatio\":1,\"lastStandTeamSize\":2" +
           ",\"difficulty\":0,\"language\":0,\"photoMode\":false}}";
}

std::string OkJson(bool ok = true) {
    return ok ? "{\"ok\":true}" : "{\"ok\":false}";
}

Room LookupRoom(const std::string& roomId, bool* outFound = nullptr) {
    if (outFound) *outFound = false;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (g_hosting && roomId == g_ownRoom.roomId) {
            if (outFound) *outFound = true;
            return g_ownRoom;
        }
    }
    Room room;
    uint64_t steamId = strtoull(roomId.c_str(), nullptr, 10);
    char rpBuf[512] = {};
    if (Backend() && Backend()->GetFriendRichPresence(steamId, kPresenceKey, rpBuf, sizeof(rpBuf)) &&
        DecodePresence(steamId, rpBuf, room)) {
        if (outFound) *outFound = true;
        return room;
    }
    room = Room();
    room.roomId = roomId;
    return room;
}

struct EnumContext {
    std::vector<Room>* out;
};

void OnFriendPresence(uint64_t steamId, const char* value, void* userData) {
    auto* ctx = static_cast<EnumContext*>(userData);
    if (!ctx || !value || !value[0]) return;
    Room room;
    if (DecodePresence(steamId, value, room)) {
        ctx->out->push_back(room);
    }
}

std::string ListRooms(const char* opName) {
    std::vector<Room> rooms;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (g_hosting && !g_ownRoom.roomId.empty()) {
            rooms.push_back(g_ownRoom);
        }
    }
    if (Backend()) {
        EnumContext ctx{ &rooms };
        Backend()->EnumerateFriendsWithRichPresence(kPresenceKey, &OnFriendPresence, &ctx);
    }
    std::string out = "[";
    for (size_t i = 0; i < rooms.size(); ++i) {
        if (i > 0) out += ",";
        out += RoomJson(rooms[i]);
    }
    PaLog("[PA-Rooms] %s -> %zu room(s)", opName, rooms.size());
    return out + "]";
}

std::string CreateRoom(const std::string& query) {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_ownRoom = Room();
    uint64_t localId = Backend() ? Backend()->GetLocalSteamId() : 0;
    g_ownRoom.roomId = std::to_string(localId);
    g_ownRoom.name = ReFixGql::StringArg(query, "roomName");
    g_ownRoom.mode = ReFixGql::StringArg(query, "gameMode");
    if (g_ownRoom.mode.empty()) g_ownRoom.mode = ReFixGql::ScalarArg(query, "gameMode");
    g_ownRoom.mapList = ReFixGql::StringArg(query, "mapIndexListStr");
    g_ownRoom.pwdHash = ReFixGql::StringArg(query, "pwdHash");
    std::string mask = ReFixGql::ScalarArg(query, "closedSeatsMask");
    if (!mask.empty()) g_ownRoom.closedSeatsMask = atoi(mask.c_str());
    g_ownRoom.createTime = (int64_t)time(nullptr);
    g_hosting = true;
    PaLog("[PA-Rooms] createRoom id=%s name='%s' mode='%s' maps='%s' priv=%d",
          g_ownRoom.roomId.c_str(), g_ownRoom.name.c_str(), g_ownRoom.mode.c_str(),
          g_ownRoom.mapList.c_str(), g_ownRoom.pwdHash.empty() ? 0 : 1);
    PublishOwnRoomLocked();
    return "{\"roomInfo\":" + RoomJson(g_ownRoom) + "}";
}

std::string UpdateRoom(const std::string& query) {
    std::string info = ReFixGql::StringArg(query, "roomInfoStr");
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_hosting || info.empty()) return OkJson();
    std::string gamers = ReFixGql::JsonScalarMember(info, "curGamerNum");
    std::string gaming = ReFixGql::JsonScalarMember(info, "isGaming");
    std::string mask = ReFixGql::JsonScalarMember(info, "closedSeatsMask");
    std::string mapId = ReFixGql::JsonScalarMember(info, "curMapId");
    std::string name = ReFixGql::JsonStringMember(info, "roomName");
    std::string mode = ReFixGql::JsonStringMember(info, "modeName");
    std::string maps = ReFixGql::JsonStringMember(info, "mapIndexListStr");
    if (!gamers.empty()) g_ownRoom.gamers = atoi(gamers.c_str());
    if (!gaming.empty()) g_ownRoom.isGaming = gaming == "true";
    if (!mask.empty()) g_ownRoom.closedSeatsMask = atoi(mask.c_str());
    if (info.find("\"pwdHash\"") != std::string::npos) {
        g_ownRoom.pwdHash = ReFixGql::JsonStringMember(info, "pwdHash");
    }
    if (!mapId.empty()) g_ownRoom.curMapId = mapId;
    if (!name.empty()) g_ownRoom.name = name;
    if (!mode.empty()) g_ownRoom.mode = mode;
    if (!maps.empty()) g_ownRoom.mapList = maps;
    PublishOwnRoomLocked();
    return OkJson();
}

std::string CloseOwnRoom() {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_hosting) {
        g_hosting = false;
        PublishOwnRoomLocked();
    }
    return OkJson();
}

} // namespace

void Initialize() {
    if (Backend()) {
        Backend()->AddServerBrowserPresenceKey(kPresenceKey);
        Backend()->SetP2PRelayHandler(&OnRelayLocalUdp, &OnRelayPeerPacket, nullptr);
    }
}

bool GetOwnRoomConfig(std::string& outMode, std::string& outMapList, std::string& outRoomName) {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_hosting || g_ownRoom.roomId.empty()) return false;
    outMode = g_ownRoom.mode;
    outMapList = g_ownRoom.mapList;
    outRoomName = g_ownRoom.name;
    return true;
}

static uint64_t ParseSteamIdFromAccountOrRaw(const std::string& id) {
    std::string s = id;
    if (s.rfind("fake_", 0) == 0) s = s.substr(5);
    return strtoull(s.c_str(), nullptr, 10);
}

void RecordKnownFriendSteamIds(const std::vector<std::string>& steamIds) {
    uint64_t localId = Backend() ? Backend()->GetLocalSteamId() : 0;
    std::lock_guard<std::mutex> lock(g_mutex);
    for (const auto& s : steamIds) {
        uint64_t sid = ParseSteamIdFromAccountOrRaw(s);
        if (sid != 0 && sid != localId) g_knownFriends.insert(sid);
    }
}

void SetOwnGameState(const std::string& state, const std::string& /*matchType*/,
                     const std::string& /*gameModeType*/, int curMapId, int startTime) {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_ownCurMapId = curMapId;
    g_ownStartTime = startTime;
    if (g_hosting && (state == "CustomGameInGame" || state == "CustomGameInRoom")) {
        g_ownRoom.isGaming = (state == "CustomGameInGame");
        if (curMapId > 0) g_ownRoom.curMapId = std::to_string(curMapId);
        PublishOwnRoomLocked();
    }
}

std::string GetFriendRoomInfoJson(const std::string& friendAccountId) {
    uint64_t sid = ParseSteamIdFromAccountOrRaw(friendAccountId);
    if (sid == 0) {
        return "{\"roomId\":\"\",\"roomMinVer\":\"\",\"roomGatewayRegion\":\"us-east-1\"}";
    }
    bool found = false;
    Room room = LookupRoom(std::to_string(sid), &found);
    return "{\"roomId\":" + ReFixGql::JsonString(found ? room.roomId : "") +
           ",\"roomMinVer\":\"\",\"roomGatewayRegion\":\"us-east-1\"}";
}

std::string GetFriendAccountStateString(uint64_t steamId) {
    if (steamId == 0) return "SteamOnline";
    bool found = false;
    Room room = LookupRoom(std::to_string(steamId), &found);
    if (found) return room.isGaming ? "CustomGameInGame" : "CustomGameInRoom";
    return "SteamOnline";
}

std::string GetFriendGameStatesJson() {
    std::set<uint64_t> ids;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        ids = g_knownFriends;
    }
    struct RpCollect { std::set<uint64_t>* ids; uint64_t localId; };
    uint64_t localId = Backend() ? Backend()->GetLocalSteamId() : 0;
    RpCollect collect{ &ids, localId };
    if (Backend()) {
        Backend()->EnumerateFriendsWithRichPresence(kPresenceKey,
            [](uint64_t steamId, const char* /*value*/, void* ud) {
                auto* c = static_cast<RpCollect*>(ud);
                if (c && steamId != 0 && steamId != c->localId) c->ids->insert(steamId);
            }, &collect);
    }
    std::string out = "[";
    bool first = true;
    for (uint64_t sid : ids) {
        bool inRoom = false;
        Room room = LookupRoom(std::to_string(sid), &inRoom);
        std::string state = inRoom ? (room.isGaming ? "CustomGameInGame" : "CustomGameInRoom") : "SteamOnline";
        const char* matchType = inRoom ? "Custom" : "Unknown";
        int curMapId = inRoom ? atoi(room.curMapId.c_str()) : 0;
        if (!first) out += ',';
        first = false;
        out += "{\"accountId\":" + ReFixGql::JsonString(OwnerAccountId(std::to_string(sid))) +
               ",\"accountInfoState\":" + ReFixGql::JsonString(state) +
               ",\"matchType\":" + ReFixGql::JsonString(matchType) +
               ",\"gameModeType\":\"Unknown\",\"curMapId\":" + std::to_string(curMapId) +
               ",\"gameStartTime\":0}";
    }
    out += ']';
    return out;
}

bool Handle(const std::string& operation, const std::string& query, std::string& dataJson) {
    if (operation == "createRoom") dataJson = CreateRoom(query);
    else if (operation == "describeRoom") dataJson = RoomJson(LookupRoom(ReFixGql::StringArg(query, "roomId")));
    else if (operation == "listRoom") dataJson = ListRooms("listRoom");
    else if (operation == "queryRoom" || operation == "queryRoomV2") dataJson = ListRooms(operation.c_str());
    else if (operation == "updateRoom") dataJson = UpdateRoom(query);
    else if (operation == "deleteRoom") dataJson = CloseOwnRoom();
    else if (operation == "createP2pJwt") dataJson = "{\"jwt\":" + ReFixGql::JsonString("refix." + ReFixGql::StringArg(query, "roomId")) + "}";
    else if (operation == "checkP2pJwt") dataJson = OkJson();
    else if (operation == "checkReconnectRoom") dataJson = "{\"canReConnect\":false,\"roomId\":\"\",\"roomRegion\":\"\",\"roomCreateTime\":0}";
    else if (operation == "pingPongRoom" || operation == "updateSelfRoomInfo" || operation == "clearSelfRoomInfo" || operation == "reportData") dataJson = OkJson();
    else return false;
    return true;
}

} // namespace pa::rooms
