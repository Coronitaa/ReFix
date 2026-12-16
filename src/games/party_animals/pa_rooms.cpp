#include "pa_rooms.h"
#include "pa_mod_context.h"
#include "refix_gql.h"
#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <mutex>
#include <vector>

namespace pa::rooms {

namespace {

constexpr const char* kPresenceKey = "refix_pa_room";
constexpr const char* kPresenceVersion = "v1";
constexpr const char* kRelayHost = "127.0.0.1";
constexpr size_t kMaxPresenceBytes = 255;
constexpr size_t kPresenceFields = 7;
constexpr int kDefaultPing = 40;

struct Room {
    std::string roomId; // host SteamID64
    std::string name;
    std::string mode;
    std::string mapList;
    std::string curMapId = "0";
    int gamers = 1;
    bool isGaming = false;
    int64_t createTime = 0;
};

std::mutex g_mutex;
bool g_hosting = false;
Room g_ownRoom;

std::string OwnerAccountId(const std::string& steamId) {
    return "fake_" + steamId;
}

std::string Sanitize(const std::string& s) {
    std::string out = s;
    for (char& c : out) if (c == '|') c = '/';
    return out;
}

std::string EncodePresence(const Room& room) {
    std::string value = std::string(kPresenceVersion) + "|" + std::to_string(room.gamers) + "|" +
                        (room.isGaming ? "1" : "0") + "|" + Sanitize(room.curMapId) + "|" +
                        Sanitize(room.mode) + "|" + Sanitize(room.mapList) + "|";
    std::string name = room.name;
    if (value.size() + name.size() > kMaxPresenceBytes) {
        name = name.substr(0, kMaxPresenceBytes > value.size() ? kMaxPresenceBytes - value.size() : 0);
    }
    return value + name;
}

bool DecodePresence(uint64_t steamId, const std::string& value, Room& room) {
    std::vector<std::string> parts;
    size_t start = 0;
    while (parts.size() + 1 < kPresenceFields) {
        size_t bar = value.find('|', start);
        if (bar == std::string::npos) return false;
        parts.push_back(value.substr(start, bar - start));
        start = bar + 1;
    }
    parts.push_back(value.substr(start));
    if (parts[0] != kPresenceVersion) return false;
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
           ",\"roomName\":" + JsonString(room.name) + ",\"p2pServerIp\":" + JsonString(kRelayHost) +
           ",\"curGamerNum\":" + std::to_string(room.gamers) + ",\"closedSeatsMask\":0,\"pwdHash\":\"\"" +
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

Room LookupRoom(const std::string& roomId) {
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (g_hosting && roomId == g_ownRoom.roomId) return g_ownRoom;
    }
    Room room;
    uint64_t steamId = strtoull(roomId.c_str(), nullptr, 10);
    char rpBuf[512] = {};
    if (Backend() && Backend()->GetFriendRichPresence(steamId, kPresenceKey, rpBuf, sizeof(rpBuf)) &&
        DecodePresence(steamId, rpBuf, room)) {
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
    g_ownRoom.createTime = (int64_t)time(nullptr);
    g_hosting = true;
    PaLog("[PA-Rooms] createRoom id=%s name='%s' mode='%s' maps='%s'",
          g_ownRoom.roomId.c_str(), g_ownRoom.name.c_str(), g_ownRoom.mode.c_str(), g_ownRoom.mapList.c_str());
    PublishOwnRoomLocked();
    return "{\"roomInfo\":" + RoomJson(g_ownRoom) + "}";
}

std::string UpdateRoom(const std::string& query) {
    std::string info = ReFixGql::StringArg(query, "roomInfoStr");
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_hosting || info.empty()) return OkJson();
    std::string gamers = ReFixGql::JsonScalarMember(info, "curGamerNum");
    std::string gaming = ReFixGql::JsonScalarMember(info, "isGaming");
    std::string mapId = ReFixGql::JsonScalarMember(info, "curMapId");
    std::string name = ReFixGql::JsonStringMember(info, "roomName");
    std::string mode = ReFixGql::JsonStringMember(info, "modeName");
    std::string maps = ReFixGql::JsonStringMember(info, "mapIndexListStr");
    if (!gamers.empty()) g_ownRoom.gamers = atoi(gamers.c_str());
    if (!gaming.empty()) g_ownRoom.isGaming = gaming == "true";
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
    if (Backend()) Backend()->AddServerBrowserPresenceKey(kPresenceKey);
}

bool GetOwnRoomConfig(std::string& outMode, std::string& outMapList, std::string& outRoomName) {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_hosting || g_ownRoom.roomId.empty()) return false;
    outMode = g_ownRoom.mode;
    outMapList = g_ownRoom.mapList;
    outRoomName = g_ownRoom.name;
    return true;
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
