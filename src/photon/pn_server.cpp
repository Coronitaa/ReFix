#include "pn_server.h"
#include "pn_crypto.h"
#include "pn_fusion.h"
#include <windows.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>

namespace PnServer {

using namespace PnProto18;

namespace {

// Message types (ExitGames.Client.Photon.EgMessageType); 0x80 marks an encrypted body.
constexpr uint8_t kMagic = 0xF3;
constexpr uint8_t kInitV3Magic = 0xF5;
constexpr uint8_t MT_INIT = 0, MT_INIT_RESPONSE = 1, MT_OPERATION = 2, MT_RESPONSE = 3, MT_EVENT = 4,
                  MT_INTERNAL = 6, MT_INTERNAL_RESPONSE = 7, MT_ENCRYPTED = 0x80;
constexpr size_t kInitAppIdOffset = 9, kInitAppIdSize = 32;

// Photon.Realtime OperationCode / ParameterCode / EventCode / GamePropertyKey / ErrorCode.
constexpr uint8_t OP_AUTHENTICATE = 230, OP_AUTHENTICATE_ONCE = 231, OP_JOIN_LOBBY = 229, OP_LEAVE_LOBBY = 228,
                  OP_CREATE_GAME = 227, OP_JOIN_GAME = 226, OP_JOIN_RANDOM = 225, OP_LEAVE = 254,
                  OP_RAISE_EVENT = 253, OP_SET_PROPERTIES = 252, OP_GET_PROPERTIES = 251,
                  OP_CHANGE_GROUPS = 248, OP_FIND_FRIENDS = 222, OP_GET_REGIONS = 220, OP_GET_GAME_LIST = 217;
constexpr uint8_t OPI_INIT_ENCRYPTION = 0, OPI_PING = 1;
constexpr uint8_t P_ROOM_NAME = 255, P_ACTOR_NR = 254, P_TARGET_ACTOR = 253, P_ACTOR_LIST = 252, P_PROPERTIES = 251,
                  P_BROADCAST = 250, P_PLAYER_PROPS = 249, P_GAME_PROPS = 248, P_CACHE = 247, P_RECEIVERS = 246,
                  P_DATA = 245, P_CODE = 244, P_CLEANUP_CACHE = 241, P_GROUP = 240, P_REMOVE = 239,
                  P_PUBLISH_USER_ID = 239, P_ADD = 238, P_IS_INACTIVE = 233, P_EXPECTED = 231, P_ADDRESS = 230,
                  P_USER_ID = 225, P_GAME_LIST = 222, P_TOKEN = 221, P_JOIN_MODE = 215, P_REGION = 210,
                  P_MASTER_CLIENT = 203, P_CLUSTER = 196, P_ROOM_FLAGS = 191;
constexpr uint8_t EV_GAME_LIST_UPDATE = 229, EV_GAME_LIST = 230, EV_JOIN = 255, EV_LEAVE = 254, EV_PROPERTIES_CHANGED = 253;
constexpr uint8_t GP_MAX_PLAYERS = 255, GP_IS_OPEN = 253, GP_MASTER_CLIENT = 248, GP_MAX_PLAYERS_INT = 243;
constexpr uint8_t AP_USER_ID = 253;
constexpr int16_t ERR_GAME_EXISTS = 32766, ERR_GAME_FULL = 32765, ERR_GAME_CLOSED = 32764,
                  ERR_NO_RANDOM_MATCH = 32760, ERR_GAME_MISSING = 32758, ERR_INVALID_OPERATION = -2;
constexpr uint8_t JOIN_MODE_CREATE_IF_MISSING = 1;
// RoomOptionFlags and EventCaching.
constexpr int32_t RF_DELETE_CACHE_ON_LEAVE = 2, RF_SUPPRESS_ROOM_EVENTS = 4, RF_PUBLISH_USER_ID = 8,
                  RF_DELETE_NULL_PROPS = 16, RF_BROADCAST_PROPS_TO_ALL = 32;
constexpr int64_t CACHE_ADD = 4, CACHE_ADD_GLOBAL = 5, CACHE_REMOVE = 6, CACHE_REMOVE_LEFT = 7;
constexpr int64_t RECEIVERS_OTHERS = 0, RECEIVERS_ALL = 1, RECEIVERS_MASTER = 2;

const char* const kRegions[] = { "eu", "us", "usw", "asia", "jp", "au", "sa", "cae", "kr", "in", "za", "ru", "rue", "tr", "uae", "hk" };

int64_t IntParam(const Params& p, uint8_t code, int64_t fallback) {
    auto it = p.find(code);
    int64_t v;
    return it != p.end() && AsInt(it->second, v) ? v : fallback;
}

bool BoolParam(const Params& p, uint8_t code, bool fallback) {
    auto it = p.find(code);
    bool v;
    return it != p.end() && AsBool(it->second, v) ? v : fallback;
}

std::string StrParam(const Params& p, uint8_t code) {
    auto it = p.find(code);
    std::string v;
    return it != p.end() && AsString(it->second, v) ? v : std::string();
}

Table TableParam(const Params& p, uint8_t code) {
    auto it = p.find(code);
    Table t;
    if (it != p.end()) AsTable(it->second, t);
    return t;
}

// ByteArray parameter; returns false when absent or null.
bool ByteArrayParam(const Params& p, uint8_t code, std::vector<uint8_t>& out) {
    auto it = p.find(code);
    if (it == p.end() || IsNull(it->second)) return false;
    Reader r(it->second);
    if (r.U8() != kByteArray) return false;
    uint32_t n = r.VarU32();
    if (!r.Has(n)) return false;
    out.assign(r.data + r.pos, r.data + r.pos + n);
    return true;
}

Raw ByteArray(const std::string& bytes) {
    Raw r(1, (char)kByteArray);
    PutVarU32(r, (uint32_t)bytes.size());
    return r + bytes;
}

std::string Message(uint8_t type, const Bytes& body) {
    return std::string{ (char)kMagic, (char)type } + body;
}

// Clamp to classic MT_INIT's 32-byte field and drop control chars (e.g. '\n') so room keys match across init encodings.
std::string NormalizeAppId(std::string appId) {
    for (size_t i = 0; i < appId.size(); ++i) {
        if ((unsigned char)appId[i] < 0x20) {
            appId.resize(i);
            break;
        }
    }
    if (appId.size() > kInitAppIdSize) appId.resize(kInitAppIdSize);
    return appId;
}

int HexDigit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

std::string UrlDecodeQueryValue(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '+') {
            out.push_back(' ');
        } else if (s[i] == '%' && i + 2 < s.size()) {
            int hi = HexDigit(s[i + 1]);
            int lo = HexDigit(s[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out.push_back((char)((hi << 4) | lo));
                i += 2;
                continue;
            }
            out.push_back(s[i]);
        } else {
            out.push_back(s[i]);
        }
    }
    return out;
}

// Photon PeerBase.WriteInitRequest sends HTTP POST /?init&app=... when AuthOnce carries a token.
bool TryParseHttpInit(const std::string& message, std::string& outAppId, bool& outHasToken) {
    constexpr const char kPrefix[] = "POST /?";
    if (message.rfind(kPrefix, 0) != 0) return false;
    size_t crlf = message.find("\r\n\r\n");
    size_t lf = message.find("\n\n");
    size_t headerEnd = std::string::npos;
    size_t bodyStart = std::string::npos;
    if (crlf != std::string::npos && (lf == std::string::npos || crlf <= lf)) {
        headerEnd = crlf;
        bodyStart = crlf + 4;
    } else if (lf != std::string::npos) {
        headerEnd = lf;
        bodyStart = lf + 2;
    } else {
        return false;
    }
    size_t qStart = sizeof(kPrefix) - 1;
    size_t qEnd = message.find_first_of(" \r\n", qStart);
    if (qEnd == std::string::npos || qEnd > headerEnd) return false;
    std::string query = message.substr(qStart, qEnd - qStart);

    bool isInit = false;
    outAppId.clear();
    size_t pos = 0;
    while (pos <= query.size()) {
        size_t amp = query.find('&', pos);
        std::string part = query.substr(pos, amp == std::string::npos ? std::string::npos : amp - pos);
        if (part == "init" || part.rfind("init=", 0) == 0) {
            isInit = true;
        } else if (part.rfind("app=", 0) == 0) {
            outAppId = NormalizeAppId(UrlDecodeQueryValue(part.substr(4)));
        }
        if (amp == std::string::npos) break;
        pos = amp + 1;
    }
    if (!isInit) return false;

    bool hasContentLength = false;
    size_t contentLength = 0;
    size_t linePos = message.find('\n', qEnd);
    while (linePos != std::string::npos && linePos < headerEnd) {
        ++linePos;
        size_t lineEnd = message.find('\n', linePos);
        if (lineEnd == std::string::npos || lineEnd > headerEnd) lineEnd = headerEnd;
        std::string header = message.substr(linePos, lineEnd - linePos);
        if (!header.empty() && header.back() == '\r') header.pop_back();
        size_t colon = header.find(':');
        if (colon != std::string::npos) {
            std::string name = header.substr(0, colon);
            for (char& c : name) {
                if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
            }
            if (name == "content-length") {
                size_t valStart = colon + 1;
                while (valStart < header.size() && (header[valStart] == ' ' || header[valStart] == '\t')) ++valStart;
                size_t parsed = 0;
                bool valid = (valStart < header.size());
                for (size_t i = valStart; i < header.size(); ++i) {
                    if (header[i] >= '0' && header[i] <= '9') {
                        parsed = parsed * 10 + (size_t)(header[i] - '0');
                    } else if (header[i] == ' ' || header[i] == '\t') {
                        break;
                    } else {
                        valid = false;
                        break;
                    }
                }
                if (valid) {
                    hasContentLength = true;
                    contentLength = parsed;
                }
            }
        }
        if (lineEnd >= headerEnd) break;
        linePos = lineEnd;
    }

    size_t availBody = (bodyStart < message.size()) ? (message.size() - bodyStart) : 0;
    if (hasContentLength) {
        if (contentLength == 0 || availBody < contentLength) {
            outHasToken = false;
            return true;
        }
        availBody = contentLength;
    }
    bool nonWhitespace = false;
    for (size_t i = 0; i < availBody; ++i) {
        unsigned char ch = (unsigned char)message[bodyStart + i];
        if (ch != ' ' && ch != '\t' && ch != '\r' && ch != '\n') {
            nonWhitespace = true;
            break;
        }
    }
    outHasToken = nonWhitespace;
    return true;
}

// Photon PeerBase.WriteInitV3 binary frame: [0xF5][flags:2][proto:1][ver:4][sdk:1][0:1][appLen:1][app][tokLen:2][tok].
bool TryParseInitV3(const std::string& message, std::string& outAppId, bool& outHasToken) {
    if (message.size() < 13 || (uint8_t)message[0] != kInitV3Magic) return false;
    size_t appIdLen = (uint8_t)message[10];
    if (11u + appIdLen + 2u > message.size()) return false;
    size_t tokLen = ((size_t)(uint8_t)message[11 + appIdLen] << 8) | (uint8_t)message[12 + appIdLen];
    if (13u + appIdLen + tokLen > message.size()) return false;
    outAppId = NormalizeAppId(message.substr(11, appIdLen));
    outHasToken = (tokLen > 0);
    return true;
}

} // namespace

Emulator::Emulator(Environment env) : m_env(std::move(env)) {}

bool Emulator::HostsRoom(const std::string& name) const {
    if (name.empty()) return false;
    std::string canon = CanonicalRoomCode(name);
    for (const auto& [key, room] : m_rooms) {
        if (room->name == name) return true;
        if (!canon.empty() && CanonicalRoomCode(room->name) == canon) return true;
    }
    return false;
}

Table Emulator::LocalPublicRooms() const {
    Table gameList;
    for (const auto& [key, room] : m_rooms) {
        bool isVoice = false;
        StripVoiceSuffix(room->name, &isVoice);
        if (isVoice) continue;
        bool open = true;
        if (const Raw* v = room->props.Find(Byte(GP_IS_OPEN))) AsBool(*v, open);
        bool visible = true;
        if (const Raw* v = room->props.Find(Byte(254))) AsBool(*v, visible);
        if (!visible) continue;
        Table props = room->props;
        // Photon.Realtime.RoomInfo.InternalCacheProperties unboxes key 255 (MaxPlayers) and key 252 (PlayerCount) as Byte.
        props.Set(Byte(GP_MAX_PLAYERS), Byte((uint8_t)std::clamp<int32_t>(room->maxPlayers, 0, 255)));
        if (room->maxPlayers > 255) props.Set(Byte(GP_MAX_PLAYERS_INT), Int(room->maxPlayers));
        props.Set(Byte(GP_IS_OPEN), Bool(open));
        props.Set(Byte(252), Byte((uint8_t)std::clamp<int32_t>((int32_t)room->actors.size(), 0, 255)));
        gameList.Set(Str(room->name), props.Encode());
    }
    return gameList;
}

void Emulator::PublishLobbyRoom(const std::string& name, const Table* props) {
    constexpr uint8_t kGpRemoved = 251; // GamePropertyKey.Removed
    Table entry;
    if (props) {
        entry = *props;
    } else {
        entry.Set(Byte(kGpRemoved), Bool(true));
    }
    Table update;
    update.Set(Str(name), entry.Encode());
    const Bytes event = Message(MT_EVENT, EventData(EV_GAME_LIST_UPDATE, { { P_GAME_LIST, update.Encode() } }));
    for (auto& [key, peer] : m_peers) {
        if (peer.role == Role::Master && peer.inLobby) peer.send(event, true, 0);
    }
}

void Emulator::OnConnect(uint64_t peerKey, Role role, const std::string& userId, SendFn send) {
    Peer peer;
    peer.role = role;
    peer.userId = userId;
    peer.send = std::move(send);
    m_peers[peerKey] = std::move(peer);
}

void Emulator::OnDisconnect(uint64_t peerKey) {
    auto it = m_peers.find(peerKey);
    const bool masterGone = it != m_peers.end() && it->second.role == Role::Master;
    LeaveRoom(peerKey, false);
    m_peers.erase(peerKey);
    if (masterGone && m_env.roomLeft) m_env.roomLeft();
}

void Emulator::OnMessage(uint64_t peerKey, const std::string& message, bool reliable, uint8_t channel) {
    auto it = m_peers.find(peerKey);
    if (it == m_peers.end() || message.size() < 2) return;
    Peer& peer = it->second;

    std::string initAppId;
    bool hasInitToken = false;
    if (TryParseHttpInit(message, initAppId, hasInitToken) || TryParseInitV3(message, initAppId, hasInitToken)) {
        if (!initAppId.empty()) peer.appId = initAppId;
        peer.send(Message(MT_INIT_RESPONSE, std::string(1, '\0')), true, 0);
        // AuthOnce skips OP_AUTHENTICATE after MT_INIT_RESPONSE on Master/Game and waits for op 231.
        if (hasInitToken && (peer.role == Role::Master || peer.role == Role::Game)) {
            HandleOperation(peer, peerKey, OP_AUTHENTICATE_ONCE, {}, true, 0);
        }
        return;
    }

    if ((uint8_t)message[0] != kMagic) return;
    uint8_t type = (uint8_t)message[1] & 0x7F;
    bool encrypted = ((uint8_t)message[1] & MT_ENCRYPTED) != 0;
    Bytes body = message.substr(2);

    if (type == MT_INIT) {
        if (message.size() >= kInitAppIdOffset + kInitAppIdSize) {
            peer.appId = NormalizeAppId(message.substr(kInitAppIdOffset, kInitAppIdSize));
        }
        peer.send(Message(MT_INIT_RESPONSE, std::string(1, '\0')), true, 0);
        return;
    }
    if (encrypted) {
        Bytes plain;
        if (peer.aesKey.empty() || !PnCrypto::AesCbcDecrypt(peer.aesKey, body, plain)) {
            if (m_env.log) m_env.log("[Photon] Could not decrypt a type %u message (%zu bytes)", type, body.size());
            return;
        }
        body = plain;
    }
    uint8_t op;
    Params params;
    if (!ParseOperationRequest(body, op, params)) {
        if (m_env.log) m_env.log("[Photon] Malformed request (type %u, %zu bytes)", type, body.size());
        return;
    }
    if (type == MT_INTERNAL) HandleInternal(peer, op, params);
    else if (type == MT_OPERATION) HandleOperation(peer, peerKey, op, params, reliable, channel);
}

void Emulator::HandleInternal(Peer& peer, uint8_t op, const Params& params) {
    Params out;
    if (op == OPI_INIT_ENCRYPTION) {
        std::vector<uint8_t> clientKey;
        PnDiffieHellman dh;
        if (!ByteArrayParam(params, 1, clientKey) ||
            !dh.DeriveKey(std::string(clientKey.begin(), clientKey.end()), peer.aesKey)) {
            if (m_env.log) m_env.log("[Photon] InitEncryption without a usable client key");
        }
        out[1] = ByteArray(dh.PublicKey());
    } else if (op == OPI_PING) {
        auto it = params.find(1);
        if (it != params.end()) out[1] = it->second;
        out[2] = Int((int32_t)GetTickCount());
    }
    peer.send(Message(MT_INTERNAL_RESPONSE, OperationResponse(op, 0, "", out)), true, 0);
}

void Emulator::HandleOperation(Peer& peer, uint64_t key, uint8_t op, const Params& params, bool reliable, uint8_t channel) {
    if (m_env.log && (peer.role != Role::Game || (op != OP_RAISE_EVENT && op != OP_SET_PROPERTIES))) {
        static const char* const kRoleNames[] = { "NameServer", "Master", "Game" };
        m_env.log("[Photon] %s op %u from %s (%zu params)", kRoleNames[(int)peer.role], op, peer.userId.c_str(), params.size());
    }
    switch (peer.role) {
        case Role::NameServer: HandleNameServer(peer, op, params); break;
        case Role::Master: HandleMaster(peer, op, params); break;
        case Role::Game: HandleGame(peer, key, op, params, reliable, channel); break;
    }
}

void Emulator::HandleNameServer(Peer& peer, uint8_t op, const Params& params) {
    if (op == OP_AUTHENTICATE || op == OP_AUTHENTICATE_ONCE) {
        Respond(peer, op, 0, { { P_ADDRESS, Str(m_env.masterAddress) }, { P_USER_ID, Str(peer.userId) },
                               { P_TOKEN, Str("refix") }, { P_CLUSTER, Str("default") } });
    } else if (op == OP_GET_REGIONS) {
        std::vector<std::string> regions(std::begin(kRegions), std::end(kRegions));
        std::vector<std::string> addresses(regions.size(), m_env.masterAddress);
        Respond(peer, op, 0, { { P_REGION, StrArray(regions) }, { P_ADDRESS, StrArray(addresses) } });
    } else {
        Respond(peer, op, 0);
    }
}

void Emulator::HandleMaster(Peer& peer, uint8_t op, const Params& params) {
    switch (op) {
        case OP_AUTHENTICATE:
        case OP_AUTHENTICATE_ONCE:
            Respond(peer, op, 0, { { P_USER_ID, Str(peer.userId) }, { P_TOKEN, Str("refix") } });
            return;
        case OP_JOIN_LOBBY: {
            // Back in the lobby means no longer in a gameplay room: clear stale same-room presence.
            if (m_env.roomLeft) m_env.roomLeft();
            Respond(peer, op, 0);
            Table gameList = LocalPublicRooms();
            if (m_env.publicLobbies) {
                for (const auto& [name, props] : m_env.publicLobbies()) {
                    if (!gameList.Find(Str(name))) {
                        gameList.Set(Str(name), props.Encode());
                    }
                }
            }
            peer.send(Message(MT_EVENT, EventData(EV_GAME_LIST, { { P_GAME_LIST, gameList.Encode() } })), true, 0);
            peer.inLobby = true; // after the GameList: updates gathered while building it are already in it
            return;
        }
        case OP_LEAVE_LOBBY: {
            peer.inLobby = false;
            Respond(peer, op, 0);
            return;
        }
        case OP_GET_GAME_LIST: {
            Table gameList = LocalPublicRooms();
            if (m_env.publicLobbies) {
                for (const auto& [name, props] : m_env.publicLobbies()) {
                    if (!gameList.Find(Str(name))) {
                        gameList.Set(Str(name), props.Encode());
                    }
                }
            }
            Respond(peer, op, 0, { { P_GAME_LIST, gameList.Encode() } });
            return;
        }
        case OP_FIND_FRIENDS: {
            std::vector<std::string> friends;
            auto itList = params.find(1);
            if (itList != params.end()) AsStringArray(itList->second, friends);
            std::map<std::string, std::string> status;
            if (m_env.friendRooms) status = m_env.friendRooms();
            for (const auto& [pk, p] : m_peers) {
                if (p.role == Role::Game && p.room && !p.userId.empty()) status[p.userId] = p.room->name;
                else if (!p.userId.empty() && status.find(p.userId) == status.end()) status[p.userId] = "";
            }
            std::vector<bool> online;
            std::vector<std::string> rooms;
            online.reserve(friends.size());
            rooms.reserve(friends.size());
            for (const std::string& f : friends) {
                auto sit = status.find(f);
                if (sit != status.end()) {
                    online.push_back(true);
                    rooms.push_back(sit->second);
                } else {
                    online.push_back(false);
                    rooms.push_back("");
                }
            }
            Respond(peer, op, 0, { { 1, BoolArray(online) }, { 2, StrArray(rooms) } });
            return;
        }
        case OP_CREATE_GAME: {
            std::string name = StrParam(params, P_ROOM_NAME);
            if (name.empty()) name = m_env.newRoomName();
            Respond(peer, op, 0, { { P_ADDRESS, Str(m_env.localGameAddress) }, { P_ROOM_NAME, Str(name) } });
            return;
        }
        case OP_JOIN_GAME: {
            std::string name = StrParam(params, P_ROOM_NAME);
            std::string address = HostsRoom(name) ? m_env.localGameAddress : m_env.gameAddress(name);
            if (address.empty() && IntParam(params, P_JOIN_MODE, 0) == JOIN_MODE_CREATE_IF_MISSING) address = m_env.localGameAddress;
            m_env.log("[Photon] JoinGame '%s' -> %s", name.c_str(), address.empty() ? "<not found>" : address.c_str());
            if (address.empty()) {
                Respond(peer, op, ERR_GAME_MISSING, {}, "Game does not exist");
                return;
            }
            if (m_env.roomJoined && address != m_env.localGameAddress) m_env.roomJoined(name, true);
            Respond(peer, op, 0, { { P_ADDRESS, Str(address) }, { P_ROOM_NAME, Str(name) } });
            return;
        }
        case OP_JOIN_RANDOM: {
            for (const std::string& name : m_env.joinableRooms()) {
                std::string address = m_env.gameAddress(name);
                if (address.empty()) continue;
                if (m_env.roomJoined && address != m_env.localGameAddress) m_env.roomJoined(name, true);
                Respond(peer, op, 0, { { P_ADDRESS, Str(address) }, { P_ROOM_NAME, Str(name) } });
                return;
            }
            if (IntParam(params, P_JOIN_MODE, 0) == JOIN_MODE_CREATE_IF_MISSING) {
                std::string name = StrParam(params, P_ROOM_NAME);
                if (name.empty()) name = m_env.newRoomName();
                Respond(peer, op, 0, { { P_ADDRESS, Str(m_env.localGameAddress) }, { P_ROOM_NAME, Str(name) } });
                return;
            }
            Respond(peer, op, ERR_NO_RANDOM_MATCH, {}, "No match found");
            return;
        }
        default:
            Respond(peer, op, 0);
            return;
    }
}

void Emulator::HandleGame(Peer& peer, uint64_t key, uint8_t op, const Params& params, bool reliable, uint8_t channel) {
    switch (op) {
        case OP_AUTHENTICATE:
        case OP_AUTHENTICATE_ONCE: Respond(peer, op, 0, { { P_USER_ID, Str(peer.userId) } }); break;
        case OP_CREATE_GAME:
        case OP_JOIN_GAME: EnterRoom(peer, key, op, params); break;
        case OP_RAISE_EVENT: RaiseEvent(peer, params, reliable, channel); break;
        case OP_SET_PROPERTIES: SetProperties(peer, params); break;
        case OP_CHANGE_GROUPS: ChangeGroups(peer, params); break;
        case OP_LEAVE: LeaveRoom(key, true); break;
        case OP_GET_PROPERTIES:
            if (peer.room) Respond(peer, op, 0, { { P_GAME_PROPS, peer.room->props.Encode() }, { P_PLAYER_PROPS, ActorTable(*peer.room) } });
            else Respond(peer, op, ERR_INVALID_OPERATION);
            break;
        default: Respond(peer, op, 0); break;
    }
}

void Emulator::EnterRoom(Peer& peer, uint64_t key, uint8_t op, const Params& params) {
    std::string name = StrParam(params, P_ROOM_NAME);
    if (name.empty()) name = m_env.newRoomName();
    std::string roomKey = peer.appId + '\n' + name;
    auto it = m_rooms.find(roomKey);
    if (it == m_rooms.end() && op != OP_CREATE_GAME) {
        std::string canon = CanonicalRoomCode(name);
        if (!canon.empty()) {
            for (auto roomIt = m_rooms.begin(); roomIt != m_rooms.end(); ++roomIt) {
                if (roomIt->second->appId == peer.appId && CanonicalRoomCode(roomIt->second->name) == canon) {
                    it = roomIt;
                    name = it->second->name;
                    roomKey = it->first;
                    break;
                }
            }
        }
    }
    bool exists = it != m_rooms.end();
    bool create = op == OP_CREATE_GAME || (!exists && IntParam(params, P_JOIN_MODE, 0) == JOIN_MODE_CREATE_IF_MISSING);
    if (op == OP_CREATE_GAME && exists) { Respond(peer, op, ERR_GAME_EXISTS, {}, "Game already exists"); return; }
    if (!exists && !create) { Respond(peer, op, ERR_GAME_MISSING, {}, "Game does not exist"); return; }
    if (peer.room) LeaveRoom(key, false);

    if (!exists) {
        auto room = std::make_unique<Room>();
        room->appId = peer.appId;
        room->name = name;
        room->props = TableParam(params, P_GAME_PROPS);
        room->flags = (int32_t)IntParam(params, P_ROOM_FLAGS, 0);
        int64_t maxPlayers = 0;
        if (const Raw* v = room->props.Find(Byte(GP_MAX_PLAYERS))) AsInt(*v, maxPlayers);
        if (const Raw* v = room->props.Find(Byte(GP_MAX_PLAYERS_INT))) AsInt(*v, maxPlayers);
        room->maxPlayers = (int32_t)maxPlayers;
        room->cleanupCacheOnLeave = BoolParam(params, P_CLEANUP_CACHE, true) || (room->flags & RF_DELETE_CACHE_ON_LEAVE);
        room->publishUserId = BoolParam(params, P_PUBLISH_USER_ID, false) || (room->flags & RF_PUBLISH_USER_ID);
        it = m_rooms.emplace(roomKey, std::move(room)).first;
        m_env.roomHosted(name, true);
        m_env.log("[Photon] Room '%s' created (app %.8s..., max %d)", name.c_str(), peer.appId.c_str(), (int)maxPlayers);
    }
    Room& room = *it->second;
    // If the same userId reconnects on a new socket/port before the old connection times out,
    // evict the stale ghost actor first so room capacity and Quantum player slots aren't exhausted.
    // Never evict the room master or local loopback peer when another instance shares the same tunnel ID.
    if (exists && !peer.userId.empty()) {
        std::vector<uint64_t> staleKeys;
        for (const auto& [nr, act] : room.actors) {
            if (act.peerKey == key || nr == room.master) continue;
            auto pitOld = m_peers.find(act.peerKey);
            if (pitOld != m_peers.end() && pitOld->second.role == Role::Game && pitOld->second.userId == peer.userId) {
                staleKeys.push_back(act.peerKey);
            }
        }
        for (uint64_t sk : staleKeys) {
            m_env.log("[Photon] Evicting stale connection %llu for rejoining user %s in '%s'",
                      (unsigned long long)sk, peer.userId.c_str(), room.name.c_str());
            LeaveRoom(sk, false);
        }
    }
    // IsOpen only gates later joins: like Photon Cloud, the creator always enters (Fusion creates rooms closed).
    bool open = true;
    if (const Raw* v = room.props.Find(Byte(GP_IS_OPEN))) AsBool(*v, open);
    if (!open && exists && !room.fusionShared && !m_env.startFusionShared) { Respond(peer, op, ERR_GAME_CLOSED, {}, "Game closed"); return; }
    if (room.maxPlayers > 0 && (int32_t)room.actors.size() >= room.maxPlayers) { Respond(peer, op, ERR_GAME_FULL, {}, "Game full"); return; }

    Actor actor;
    actor.peerKey = key;
    actor.number = room.nextActor++;
    actor.props = TableParam(params, P_PLAYER_PROPS);
    if (room.publishUserId) actor.props.Set(Byte(AP_USER_ID), Str(peer.userId));
    int32_t number = actor.number;
    room.actors[number] = std::move(actor);
    peer.room = &room;
    peer.actor = number;
    if (!room.master) SetMaster(room, number);

    Respond(peer, op, 0, { { P_ROOM_NAME, Str(room.name) }, { P_ACTOR_NR, Int(number) },
                           { P_PLAYER_PROPS, ActorTable(room) }, { P_GAME_PROPS, room.props.Encode() },
                           { P_ACTOR_LIST, IntArray(ActorNumbers(room)) }, { P_MASTER_CLIENT, Int(room.master) } });
    if (!(room.flags & RF_SUPPRESS_ROOM_EVENTS)) {
        Params join = { { P_ACTOR_NR, Int(number) }, { P_PLAYER_PROPS, room.actors[number].props.Encode() },
                        { P_ACTOR_LIST, IntArray(ActorNumbers(room)) } };
        for (const auto& [nr, a] : room.actors) SendEvent(room, nr, EV_JOIN, join, true, 0);
    }
    for (const CachedEvent& ev : room.cache) {
        Params p = { { P_ACTOR_NR, Int(ev.sender) } };
        if (!ev.data.empty()) p[P_DATA] = ev.data;
        SendEvent(room, number, ev.code, p, true, 0);
    }
    m_env.log("[Photon] Actor %d (%s) joined '%s' (%zu actors, master %d)", number, peer.userId.c_str(), room.name.c_str(),
              room.actors.size(), room.master);
}

// Photon Cloud runs a "Fusion" plugin in Fusion rooms that answers the protocol messages peers send to the
// server actor; peers time out without them. The emulator plays its client/server part:
//  - Join is confirmed to the sender with its PlayerRef, then Start tells it which actor runs the Fusion
//    server (the peer that joined as Server).
//  - A client whose Join asks for the NetworkConfig is started only after the host's config was requested
//    (NetworkConfigSync Request) and the host's Response forwarded to it.
//  - ReflexiveInfo (NAT-punch addresses) is relayed between clients and the host unchanged. A client only
//    connects once it has the server's ReflexiveInfo, and Fusion hosts here never send one, so the emulator
//    sends each client one without addresses shortly after Start: the client then connects through the relay
//    (Photon events to the server's actor), which is what the Steam tunnel carries.
bool Emulator::HandleFusionProtocol(Peer& peer, const Raw& data) {
    std::string buffer;
    if (!AsBytes(data, buffer) || !peer.room) return false;
    Room& room = *peer.room;
    switch (PnFusion::FirstMessageId(buffer)) {
        case PnFusion::MSG_JOIN: return HandleFusionJoin(peer, room, buffer);
        case PnFusion::MSG_NETWORK_CONFIG_SYNC: return HandleFusionConfigSync(peer, room, buffer);
        case PnFusion::MSG_SNAPSHOT: return HandleFusionSnapshot(peer, room, buffer);
        case PnFusion::MSG_REFLEXIVE_INFO:
            if (peer.actor == room.fusionServer) {
                room.fusionRelayInfo.clear(); // the host's own addresses replace the relay-only ones
                for (const auto& [nr, a] : room.actors)
                    if (nr != room.fusionServer) SendFusionMessage(room, nr, buffer);
                return true;
            } else if (room.fusionServer) {
                SendFusionMessage(room, room.fusionServer, buffer);
                return true;
            }
            return false;
        case PnFusion::MSG_DISCONNECT:
            room.fusionRelayInfo.erase(peer.actor);
            room.fusionConfigWaiters.erase(peer.actor);
            if (peer.actor == room.fusionServer) {
                for (const auto& [nr, a] : room.actors)
                    if (nr != peer.actor) SendFusionMessage(room, nr, buffer);
            } else if (room.fusionServer) {
                SendFusionMessage(room, room.fusionServer, buffer);
            }
            return true;
        case PnFusion::MSG_HOST_MIGRATION:
        case PnFusion::MSG_CHANGE_MASTER_CLIENT:
            if (room.fusionServer && peer.actor != room.fusionServer) {
                SendFusionMessage(room, room.fusionServer, buffer);
            } else {
                for (const auto& [nr, a] : room.actors)
                    if (nr != peer.actor) SendFusionMessage(room, nr, buffer);
            }
            return true;
        case PnFusion::MSG_DUMMY_TRAFFIC_SYNC:
            if (room.fusionDisableNatPunch) return true;
            if (room.fusionServer && peer.actor != room.fusionServer) {
                SendFusionMessage(room, room.fusionServer, buffer);
            } else {
                for (const auto& [nr, a] : room.actors)
                    if (nr != peer.actor) SendFusionMessage(room, nr, buffer);
            }
            return true;
        default:
            return false;
    }
}

void Emulator::SendQuantumMessage(Room& room, int32_t actor, uint8_t code, const std::string& buffer, bool reliable) {
    Params ev = { { P_ACTOR_NR, Int(PnQuantum::SERVER_ACTOR) }, { PnQuantum::P_QUANTUM_DATA, ByteArray(buffer) } };
    SendEvent(room, actor, code, ev, reliable, 0);
}

void Emulator::StartQuantumActor(Room& room, int32_t actor, uint32_t nowMs) {
    auto it = room.quantum.actors.find(actor);
    if (it == room.quantum.actors.end() || it->second.started) return;
    const bool isLateJoin = room.quantum.running && room.quantum.nextTick > 0;
    it->second.started = !isLateJoin;
    if (!room.quantum.running) {
        room.quantum.running = true;
        room.quantum.startMs = nowMs;
        room.quantum.nextTick = 0;
        room.quantum.lastPacketTime = 0.0;
    }
    double serverTimeSec = (nowMs - room.quantum.startMs) / 1000.0;
    if (serverTimeSec < room.quantum.lastPacketTime) serverTimeSec = room.quantum.lastPacketTime;

    PnQuantum::SimulationStart start;
    start.reconnect = isLateJoin;
    start.serverTime = serverTimeSec;
    start.runtimeConfig = room.quantum.runtimeConfig;
    start.sessionConfig = room.quantum.sessionConfig;
    SendQuantumMessage(room, actor, PnQuantum::EV_PROTOCOL, PnQuantum::BuildSimulationStart(start), true);
    if (isLateJoin) {
        int32_t snapshotProvider = 0;
        for (const auto& [nr, st] : room.quantum.actors) {
            if (nr != actor && st.started) {
                snapshotProvider = nr;
                break;
            }
        }
        if (snapshotProvider) {
            if (!room.quantum.snapshotRequested) {
                room.quantum.activeSnapshotWaiters.push_back(actor);
                room.quantum.snapshotRequested = true;
                room.quantum.snapshotRequester = snapshotProvider;
                m_env.log("[Photon] Quantum: requesting snapshot for actor %d from actor %d (nextTick=%d)",
                          actor, snapshotProvider, room.quantum.nextTick);
                SendQuantumMessage(room, snapshotProvider, PnQuantum::EV_PROTOCOL,
                                   PnQuantum::BuildFrameSnapshotRequest(room.quantum.nextTick), true);
            } else {
                room.quantum.pendingSnapshotWaiters.push_back(actor);
            }
        } else {
            it->second.started = true;
        }
    }
    m_env.log("[Photon] Quantum: started actor %d (playerCount=%d fps=%d)",
              actor, room.quantum.playerCount, room.quantum.updateFps);
}

bool Emulator::HandleQuantumEvent(Peer& peer, Room& room, uint8_t code, const Raw& data) {
    std::string buffer;
    if (!AsBytes(data, buffer) || buffer.empty()) return false;

    if (code == PnQuantum::EV_INPUT) {
        if (!room.quantum.active) return false;
        std::vector<PnQuantum::ClientInput> inputs;
        if (!PnQuantum::ParseClientInputs(buffer, inputs)) return true;
        for (const auto& in : inputs) PnQuantum::StoreClientInput(room.quantum, peer.actor, in);
        return true;
    }

    if (code != PnQuantum::EV_PROTOCOL && code != PnQuantum::EV_UNRELIABLE) return false;
    if (!room.quantum.active) {
        std::string detectedVer;
        if (code != PnQuantum::EV_PROTOCOL || !PnQuantum::DetectStartRequest(buffer, detectedVer)) return false;
    }

    std::vector<PnQuantum::ParsedMessage> msgs;
    if (!PnQuantum::ParseProtocolPacket(buffer, room.quantum.protoVer, msgs)) {
        if (code == PnQuantum::EV_PROTOCOL) {
            m_env.log("[Photon] Quantum: ParseProtocolPacket failed from actor %d (code=%u len=%zu first=0x%02x)",
                      peer.actor, code, buffer.size(), static_cast<unsigned>(static_cast<uint8_t>(buffer[0])));
        }
        return room.quantum.active;
    }

    for (const auto& m : msgs) {
        switch (m.msgId) {
            case PnQuantum::MSG_START_REQUEST: {
                room.quantum.active = true;
                if (room.quantum.actors.empty()) {
                    room.quantum.protocolVersion = m.startReq.protocolVersion.bytes;
                    room.quantum.protoVer = PnQuantum::ParseProtocolVersion(room.quantum.protocolVersion);
                    room.quantum.playerCount = std::clamp(m.startReq.playerCount, 1, 64);
                }
                auto& actorState = room.quantum.actors[peer.actor];
                actorState.actor = peer.actor;
                actorState.protoVer = room.quantum.protoVer;
                if (actorState.slots.empty()) {
                    std::set<int32_t> used;
                    for (const auto& [nr, st] : room.quantum.actors) {
                        if (nr == peer.actor) continue;
                        for (int32_t s : st.slots) used.insert(s);
                    }
                    int32_t want = std::clamp(m.startReq.playerSlots, 1, 8);
                    for (int32_t s = 0; s < room.quantum.playerCount && static_cast<int32_t>(actorState.slots.size()) < want; ++s) {
                        if (!used.count(s)) actorState.slots.push_back(s);
                    }
                }
                PnQuantum::Joined joined;
                joined.status = actorState.slots.empty() ? PnQuantum::JOIN_STATUS_FAILED : PnQuantum::JOIN_STATUS_CONFIRMED;
                joined.playerSlots = actorState.slots;
                SendQuantumMessage(room, peer.actor, PnQuantum::EV_PROTOCOL,
                                   PnQuantum::BuildJoined(actorState.protoVer, joined), true);
                m_env.log("[Photon] Quantum: actor %d joined (ver=%s proto=%d slots=%zu playerCount=%d)",
                          peer.actor, room.quantum.protocolVersion.c_str(), actorState.protoVer,
                          actorState.slots.size(), room.quantum.playerCount);

                if (actorState.slots.empty()) break;
                if (room.quantum.hasSessionConfig && room.quantum.hasRuntimeConfig) {
                    StartQuantumActor(room, peer.actor, m_nowMs);
                } else if (!room.quantum.configRequested) {
                    room.quantum.configRequested = true;
                    room.quantum.configRequester = peer.actor;
                    SendQuantumMessage(room, peer.actor, PnQuantum::EV_PROTOCOL, PnQuantum::BuildSessionConfigRequest(), true);
                    SendQuantumMessage(room, peer.actor, PnQuantum::EV_PROTOCOL, PnQuantum::BuildRuntimeConfigRequest(), true);
                }
                break;
            }
            case PnQuantum::MSG_SESSION_CONFIG: {
                if (!m.sessionCfg.requested && m.sessionCfg.config.present) {
                    room.quantum.sessionConfig = m.sessionCfg.config;
                    if (m.sessionCfg.config.playerCount >= 1 && m.sessionCfg.config.playerCount <= 64) {
                        room.quantum.playerCount = m.sessionCfg.config.playerCount;
                    }
                    if (m.sessionCfg.config.updateFps >= 1 && m.sessionCfg.config.updateFps <= 240) {
                        room.quantum.updateFps = m.sessionCfg.config.updateFps;
                    }
                    room.quantum.hasSessionConfig = true;
                    m_env.log("[Photon] Quantum: actor %d provided SessionConfig (playerCount=%d fps=%d firstTick=%d hardTolerance=%d repeatMax=%d)",
                              peer.actor, room.quantum.playerCount, room.quantum.updateFps,
                              PnQuantum::FirstSimulatedTick(room.quantum.sessionConfig),
                              PnQuantum::InputHardTolerance(room.quantum.sessionConfig),
                              PnQuantum::InputRepeatMaxDistance(room.quantum.sessionConfig));
                    if (room.quantum.hasRuntimeConfig) {
                        for (const auto& [nr, st] : room.quantum.actors) {
                            if (!st.started) StartQuantumActor(room, nr, m_nowMs);
                        }
                    }
                }
                break;
            }
            case PnQuantum::MSG_RUNTIME_CONFIG: {
                if (!m.runtimeCfg.requested && m.runtimeCfg.config.present) {
                    room.quantum.runtimeConfig = m.runtimeCfg.config;
                    room.quantum.hasRuntimeConfig = true;
                    m_env.log("[Photon] Quantum: actor %d provided RuntimeConfig (%zu bytes)",
                              peer.actor, room.quantum.runtimeConfig.bytes.size());
                    if (room.quantum.hasSessionConfig) {
                        for (const auto& [nr, st] : room.quantum.actors) {
                            if (!st.started) StartQuantumActor(room, nr, m_nowMs);
                        }
                    }
                }
                break;
            }
            case PnQuantum::MSG_RTT_UPDATE: {
                auto ait = room.quantum.actors.find(peer.actor);
                if (ait != room.quantum.actors.end()) {
                    int32_t rtt = 1;
                    if (m_env.peerRttMs) {
                        auto actIt = room.actors.find(peer.actor);
                        if (actIt != room.actors.end()) {
                            rtt = std::clamp(m_env.peerRttMs(actIt->second.peerKey), 1, 500);
                        }
                    }
                    ait->second.lastRttMs = rtt;
                }
                SendQuantumMessage(room, peer.actor, PnQuantum::EV_UNRELIABLE, PnQuantum::BuildRttUpdate(m.rtt), false);
                break;
            }
            case PnQuantum::MSG_COMMAND:
            case PnQuantum::MSG_SET_PLAYER_DATA: {
                PnQuantum::QueuePlayerRpc(room.quantum, peer.actor, m.player, m.payload, m.msgId == PnQuantum::MSG_COMMAND);
                break;
            }
            case PnQuantum::MSG_FRAME_SNAPSHOT: {
                if (peer.actor != room.quantum.snapshotRequester) break;
                const std::string encoded = PnQuantum::BuildFrameSnapshot(m.frameSnapshot);
                for (int32_t waiter : room.quantum.activeSnapshotWaiters) {
                    SendQuantumMessage(room, waiter, PnQuantum::EV_PROTOCOL, encoded, true);
                }
                if (m.frameSnapshot.last) {
                    m_env.log("[Photon] Quantum: forwarded snapshot (tick=%d, %d bytes) to %zu waiter(s)",
                              m.frameSnapshot.tick, m.frameSnapshot.totalSize, room.quantum.activeSnapshotWaiters.size());
                    std::vector<PnQuantum::ServerTickEntry> catchup;
                    for (const auto& t : room.quantum.recentTicks) {
                        if (t.tick > m.frameSnapshot.tick) catchup.push_back(t);
                    }
                    for (int32_t waiter : room.quantum.activeSnapshotWaiters) {
                        auto ait = room.quantum.actors.find(waiter);
                        if (ait == room.quantum.actors.end()) continue;
                        if (!catchup.empty()) {
                            std::string pkt = PnQuantum::BuildServerTickPacket(
                                ait->second.lastRttMs, room.quantum.playerCount, room.quantum.lastPacketTime, catchup);
                            SendQuantumMessage(room, waiter, PnQuantum::EV_INPUT, pkt, true);
                        }
                        ait->second.started = true;
                    }
                    room.quantum.activeSnapshotWaiters.clear();
                    room.quantum.snapshotRequested = false;
                    room.quantum.snapshotRequester = 0;

                    if (!room.quantum.pendingSnapshotWaiters.empty()) {
                        int32_t provider = 0;
                        for (const auto& [nr, st] : room.quantum.actors) {
                            if (st.started) {
                                provider = nr;
                                break;
                            }
                        }
                        if (provider) {
                            room.quantum.activeSnapshotWaiters = std::move(room.quantum.pendingSnapshotWaiters);
                            room.quantum.pendingSnapshotWaiters.clear();
                            room.quantum.snapshotRequested = true;
                            room.quantum.snapshotRequester = provider;
                            SendQuantumMessage(room, provider, PnQuantum::EV_PROTOCOL,
                                               PnQuantum::BuildFrameSnapshotRequest(room.quantum.nextTick), true);
                        } else {
                            for (int32_t waiter : room.quantum.pendingSnapshotWaiters) {
                                if (auto ait = room.quantum.actors.find(waiter); ait != room.quantum.actors.end()) {
                                    ait->second.started = true;
                                }
                            }
                            room.quantum.pendingSnapshotWaiters.clear();
                        }
                    }
                }
                break;
            }
            default:
                break;
        }
    }
    return true;
}

void Emulator::PumpQuantum(Room& room, uint32_t nowMs) {
    if (!room.quantum.active || !room.quantum.running || room.quantum.actors.empty()) return;
    uint32_t elapsedMs = nowMs - room.quantum.startMs;
    int32_t targetTick = static_cast<int32_t>((static_cast<uint64_t>(elapsedMs) * static_cast<uint64_t>(room.quantum.updateFps)) / 1000ULL);
    if (room.quantum.nextTick > targetTick) return;

    std::vector<PnQuantum::ServerTickEntry> batch = PnQuantum::VerifyTicks(room.quantum, targetTick, 8);
    if (batch.empty()) return;

    double serverTimeSec = elapsedMs / 1000.0;
    if (serverTimeSec <= room.quantum.lastPacketTime) serverTimeSec = room.quantum.lastPacketTime + 0.0001;
    room.quantum.lastPacketTime = serverTimeSec;

    for (const auto& [nr, st] : room.quantum.actors) {
        if (!st.started) continue;
        std::string pkt = PnQuantum::BuildServerTickPacket(st.lastRttMs, room.quantum.playerCount, serverTimeSec, batch);
        SendQuantumMessage(room, nr, PnQuantum::EV_INPUT, pkt, true);
    }
}

bool Emulator::HandleFusionJoin(Peer& peer, Room& room, const std::string& buffer) {
    PnFusion::Header header;
    PnFusion::Join join;
    if (!PnFusion::ParseJoin(buffer, header, join) || join.type != PnFusion::JOIN_REQUEST) return false;
    if (header.versionMajor != 1 && header.versionMajor != 2) return false;
    if (join.gameMode != PnFusion::GAME_MODE_CLIENT_SERVER && join.gameMode != PnFusion::GAME_MODE_SHARED) return false;
    if (join.peerMode != PnFusion::PEER_SERVER && join.peerMode != PnFusion::PEER_CLIENT) return false;

    if (join.gameMode == PnFusion::GAME_MODE_SHARED) {
        HandleFusionSharedJoin(peer, room, header, join);
        return true;
    }
    if (join.peerMode == PnFusion::PEER_SERVER) {
        room.fusionServer = peer.actor;
        room.fusionDisableNatPunch = (join.joinRequests & PnFusion::JOIN_REQUEST_DISABLE_NAT_PUNCH) != 0;
    }
    if ((join.joinRequests & PnFusion::JOIN_REQUEST_DISABLE_NAT_PUNCH) != 0) {
        room.fusionDisableNatPunch = true;
    }
    join.type = PnFusion::JOIN_CONFIRMATION;
    join.playerRef = peer.actor;
    if (join.uniqueId.bytes.size() != PnFusion::UNIQUE_ID_SIZE) join.uniqueId = { true, FusionUniqueId(peer) };
    room.fusionUniqueIds[peer.actor] = join.uniqueId.bytes;
    SendFusionMessage(room, peer.actor, PnFusion::BuildJoin(header, join));

    bool wantsConfig = (join.joinRequests & PnFusion::JOIN_REQUEST_NETWORK_CONFIG) && room.fusionServer &&
                       room.fusionServer != peer.actor;
    if (wantsConfig) {
        room.fusionConfigWaiters[peer.actor] = header;
        SendFusionMessage(room, room.fusionServer,
                          PnFusion::BuildNetworkConfigSync(header, PnFusion::SYNC_REQUEST, PnFusion::OptionalBytes()));
        m_env.log("[Photon] Fusion: actor %d joined; NetworkConfig requested from server actor %d", peer.actor,
                  room.fusionServer);
        return true;
    }
    StartFusionPeer(room, peer.actor, header);
    m_env.log("[Photon] Fusion: actor %d joined and started (mode %u, peer %u, protocol %u, Fusion %d.%d.%d)", peer.actor,
              join.gameMode, join.peerMode, header.protocolVersion, header.versionMajor, header.versionMinor,
              header.versionBuild);
    return true;
}

bool Emulator::HandleFusionConfigSync(Peer& peer, Room& room, const std::string& buffer) {
    PnFusion::Header header;
    uint8_t type = 0;
    PnFusion::OptionalBytes config;
    if (room.fusionShared) {
        if (!PnFusion::ParseNetworkConfigSync(buffer, header, type, config) || type != PnFusion::SYNC_RESPONSE ||
            !config.present || room.fusionSharedConfigSent) {
            return false;
        }
        room.fusionSharedConfigSent = true;
        room.fusionShared->Config(room.maxPlayers, config.bytes);
        m_env.log("[Photon] Fusion Shared: actor %d sent the NetworkProjectConfig (%zu bytes)", peer.actor,
                  config.bytes.size());
        return true;
    }
    if (peer.actor != room.fusionServer || !PnFusion::ParseNetworkConfigSync(buffer, header, type, config)) {
        m_env.log("[Photon] Fusion: ignored NetworkConfigSync from actor %d", peer.actor);
        return false;
    }
    if (type == PnFusion::SYNC_OVERRIDE) { // host pushes a new config to everyone
        for (const auto& [nr, a] : room.actors)
            if (nr != room.fusionServer) SendFusionMessage(room, nr, buffer);
        return true;
    }
    auto waiters = std::move(room.fusionConfigWaiters);
    room.fusionConfigWaiters.clear();
    for (const auto& [actor, clientHeader] : waiters) {
        if (!room.actors.count(actor)) continue;
        SendFusionMessage(room, actor, buffer);
        StartFusionPeer(room, actor, clientHeader);
        m_env.log("[Photon] Fusion: forwarded host NetworkConfig (%zu bytes) to actor %d and started it",
                  config.bytes.size(), actor);
    }
    return true;
}

bool Emulator::HandleFusionSnapshot(Peer& peer, Room& room, const std::string& buffer) {
    PnFusion::Header header;
    PnFusion::Snapshot snap;
    if (!PnFusion::ParseSnapshot(buffer, header, snap)) {
        return false;
    }
    m_env.log("[Photon] Fusion: snapshot from actor %d (type %u, tick %d, netId %u, size %d)",
              peer.actor, (unsigned)snap.snapshotType, snap.tick, snap.networkId, snap.totalSize);
    if (snap.snapshotType == PnFusion::SNAPSHOT_DATA) {
        std::string reply = PnFusion::BuildSnapshotConfirmation(header, snap.tick, snap.networkId);
        SendFusionMessage(room, peer.actor, reply);
        m_env.log("[Photon] Fusion: confirmed snapshot tick %d (netId %u) to actor %d",
                  snap.tick, snap.networkId, peer.actor);
    }
    return true;
}

// Shared mode: every client connects to the plugin's server simulation (actor 0), which the emulator runs in the
// companion process. The first client is asked for its NetworkProjectConfig, the server is configured from it,
// and each client is started (ConnectToShared) once that server is running.
void Emulator::HandleFusionSharedJoin(Peer& peer, Room& room, const PnFusion::Header& header, PnFusion::Join join) {
    if (!room.fusionShared && m_env.startFusionShared) room.fusionShared = m_env.startFusionShared();
    if (!room.fusionShared) {
        m_env.log("[Photon] Fusion Shared: no server simulation available, actor %d cannot start", peer.actor);
        return;
    }
    join.type = PnFusion::JOIN_CONFIRMATION;
    join.playerRef = peer.actor;
    if (join.uniqueId.bytes.size() != PnFusion::UNIQUE_ID_SIZE) join.uniqueId = { true, FusionUniqueId(peer) };
    room.fusionUniqueIds[peer.actor] = join.uniqueId.bytes;
    room.fusionShared->Join(peer.actor, join.uniqueId.bytes);
    room.fusionShared->Master(room.master);

    join.joinRequests &= ~(PnFusion::JOIN_REQUEST_NETWORK_CONFIG | PnFusion::JOIN_REQUEST_REFLEXIVE_INFO);
    if (!room.fusionSharedConfigSent && !room.fusionSharedConfigActor) {
        room.fusionSharedConfigActor = peer.actor;
        join.joinRequests |= PnFusion::JOIN_REQUEST_NETWORK_CONFIG;
    }
    SendFusionMessage(room, peer.actor, PnFusion::BuildJoin(header, join));
    m_env.log("[Photon] Fusion Shared: actor %d joined (protocol %u, Fusion %d.%d.%d)%s", peer.actor,
              header.protocolVersion, header.versionMajor, header.versionMinor, header.versionBuild,
              room.fusionSharedConfigActor == peer.actor ? ", NetworkProjectConfig requested" : "");
    if (room.fusionSharedRunning) StartFusionSharedPeer(room, peer.actor, header);
    else room.fusionConfigWaiters[peer.actor] = header;
}

void Emulator::StartFusionSharedPeer(Room& room, int32_t actor, const PnFusion::Header& header) {

    PnFusion::Start start;
    start.remoteServerId = PnFusion::SERVER_ACTOR;
    start.startRequests = PnFusion::START_REQUEST_CONNECT_TO_SHARED;
    SendFusionMessage(room, actor, PnFusion::BuildStart(header, start));
    m_env.log("[Photon] Fusion Shared: actor %d started", actor);
}

void Emulator::PumpFusionShared(Room& room) {
    bool started = room.fusionShared->Poll(m_nowMs, [&](int32_t target, const std::string& packet, bool reliable) {
        if (!room.actors.count(target)) return;
        Params ev = { { P_ACTOR_NR, Int(PnFusion::SERVER_ACTOR) }, { P_DATA, ByteArray(packet) } };
        SendEvent(room, target, PnFusion::EV_DATA, ev, reliable, reliable ? 1 : 0);
    });
    if (!started || room.fusionSharedRunning) return;
    room.fusionSharedRunning = true;
    auto waiters = std::move(room.fusionConfigWaiters);
    room.fusionConfigWaiters.clear();
    for (const auto& [actor, header] : waiters)
        if (room.actors.count(actor)) StartFusionSharedPeer(room, actor, header);
}

void Emulator::StartFusionPeer(Room& room, int32_t actor, const PnFusion::Header& header) {
    PnFusion::Start start;
    start.remoteServerId = (uint32_t)(room.fusionServer ? room.fusionServer : room.master);
    SendFusionMessage(room, actor, PnFusion::BuildStart(header, start));
    if (room.fusionServer && actor != room.fusionServer) ScheduleServerReflexiveInfo(room, actor, header);
}

// Photon Cloud's plugin gives every peer an 8-byte UniqueId in its Join confirmation; a client cannot connect
// without one ("UniqueId is required"). The SteamID is unique per player and never zero.
std::string Emulator::FusionUniqueId(const Peer& peer) const {
    uint64_t id = std::strtoull(peer.userId.c_str(), nullptr, 10);
    if (!id) id = std::hash<std::string>()(peer.userId) | 1;
    std::string bytes(PnFusion::UNIQUE_ID_SIZE, '\0');
    for (size_t i = 0; i < bytes.size(); i++) bytes[i] = (char)(id >> (8 * i));
    return bytes;
}

// The client handles Start asynchronously and waits only ~100 ms for it to finish when a ReflexiveInfo arrives
// (it then fails with StartGameException), so the message is held back for a moment instead of following Start.
void Emulator::ScheduleServerReflexiveInfo(Room& room, int32_t actor, const PnFusion::Header& header) {
    const uint32_t delayMs = room.fusionDisableNatPunch ? 600 : 1500;
    PnFusion::ReflexiveInfo info;
    info.actorId = (uint32_t)room.fusionServer;
    room.fusionRelayInfo[actor] = { m_nowMs + delayMs, PnFusion::BuildReflexiveInfo(header, info) };

    // The server maps the UniqueId in a client's connect request to that client's actor from the client's own
    // ReflexiveInfo, which these clients never send, so the plugin sends it on their behalf (no addresses).
    const std::string& uniqueId = room.fusionUniqueIds[actor];
    PnFusion::ReflexiveInfo client;
    client.actorId = (uint32_t)actor;
    client.uniqueId = { true, uniqueId };
    SendFusionMessage(room, room.fusionServer, PnFusion::BuildReflexiveInfo(header, client));
    // ...and only accepts the connect once that UniqueId is registered as the client's player.
    PnFusion::PlayerRefMapping mapping;
    mapping.actorId = (uint32_t)actor;
    mapping.playerIndex = (uint32_t)actor; // same value as the client's Join.playerRef; the host is player 1
    mapping.uniqueId = { true, uniqueId };
    SendFusionMessage(room, room.fusionServer, PnFusion::BuildPlayerRefMapping(header, mapping));
}

void Emulator::Tick(uint32_t nowMs) {
    m_nowMs = nowMs;
    for (auto& [key, room] : m_rooms) {
        if (room->fusionShared) PumpFusionShared(*room);
        if (room->quantum.active) PumpQuantum(*room, nowMs);
        for (auto it = room->fusionRelayInfo.begin(); it != room->fusionRelayInfo.end();) {
            if ((int32_t)(nowMs - it->second.dueMs) < 0) {
                ++it;
                continue;
            }
            if (room->actors.count(it->first)) {
                SendFusionMessage(*room, it->first, it->second.buffer);
                m_env.log("[Photon] Fusion: sent server actor %d's relay ReflexiveInfo to actor %d", room->fusionServer,
                          it->first);
            }
            it = room->fusionRelayInfo.erase(it);
        }
    }
}

void Emulator::SendFusionMessage(Room& room, int32_t actor, const std::string& buffer) {
    Params ev = { { P_ACTOR_NR, Int(PnFusion::SERVER_ACTOR) }, { PnFusion::P_FUSION_DATA, ByteArray(buffer) } };
    SendEvent(room, actor, PnFusion::EV_PROTOCOL, ev, true, 0);
}

// Diagnostic: the first events of each session, with their parameter codes and a hex prefix of each value, so
// server-plugin protocols (e.g. Photon Fusion's handshake to the server actor) can be read from ReFix.log.
void Emulator::LogEventSample(const Peer& peer, uint8_t code, int64_t receivers, const std::vector<int32_t>& targets,
                              const Params& params) {
    constexpr int kMaxSampledEvents = 16;
    constexpr size_t kMaxHexBytes = 64;
    if (m_sampledEvents >= kMaxSampledEvents) return;
    m_sampledEvents++;
    std::string detail;
    char buf[8];
    for (const auto& [key, value] : params) {
        std::snprintf(buf, sizeof(buf), " %u=", key);
        detail += buf;
        for (size_t i = 0; i < value.size() && i < kMaxHexBytes; i++) {
            std::snprintf(buf, sizeof(buf), "%02x", (uint8_t)value[i]);
            detail += buf;
        }
        if (value.size() > kMaxHexBytes) detail += "..";
    }
    m_env.log("[Photon] Event %u from actor %d (receivers %lld, %zu targets%s%d):%s", code, peer.actor,
              (long long)receivers, targets.size(), targets.empty() ? "" : " first ", targets.empty() ? 0 : targets[0],
              detail.c_str());
}

// Diagnostic: Fusion's peer-to-peer packets travel as DATA events between two actors; the first few of every
// sender -> target pair are logged with their size, so a direction that never carries anything shows up.
void Emulator::LogRelaySample(int32_t sender, const std::vector<int32_t>& targets, size_t size, bool reliable,
                              uint8_t channel) {
    constexpr int kMaxPerPair = 10;
    int32_t target = targets.empty() ? -1 : targets[0];
    int& count = m_relaySamples[{ sender, target }];
    if (count >= kMaxPerPair) return;
    count++;
    m_env.log("[Photon] Relay data actor %d -> %d (%zu bytes, %s, channel %u, #%d)", sender, target, size,
              reliable ? "reliable" : "unreliable", channel, count);
}

void Emulator::RaiseEvent(Peer& peer, const Params& params, bool reliable, uint8_t channel) {
    if (!peer.room) return;
    Room& room = *peer.room;
    uint8_t code = (uint8_t)IntParam(params, P_CODE, 0);
    int64_t cache = IntParam(params, P_CACHE, 0);
    int64_t receivers = IntParam(params, P_RECEIVERS, RECEIVERS_OTHERS);
    int64_t group = IntParam(params, P_GROUP, 0);
    auto dataIt = params.find(P_DATA);
    Raw data = dataIt != params.end() ? dataIt->second : Raw();
    std::vector<int32_t> targets;
    if (params.count(P_ACTOR_LIST)) AsIntArray(params.at(P_ACTOR_LIST), targets);
    if (code == PnFusion::EV_DATA) LogRelaySample(peer.actor, targets, data.size(), reliable, channel);
    else LogEventSample(peer, code, receivers, targets, params);
    if ((code == PnQuantum::EV_PROTOCOL || code == PnQuantum::EV_UNRELIABLE || code == PnQuantum::EV_INPUT) &&
        targets.size() == 1 && targets[0] == PnQuantum::SERVER_ACTOR) {
        if (code == PnFusion::EV_PROTOCOL && !room.quantum.active && HandleFusionProtocol(peer, data)) return;
        if (HandleQuantumEvent(peer, room, code, data)) return;
    }
    if (code == PnFusion::EV_DATA && room.fusionShared && targets.size() == 1 && targets[0] == PnFusion::SERVER_ACTOR) {
        std::string packet;
        if (AsBytes(data, packet)) room.fusionShared->Data(peer.actor, packet, reliable);
        return;
    }

    if (cache == CACHE_REMOVE) { RemoveFromCache(room, code, targets, data); return; }
    if (cache == CACHE_REMOVE_LEFT) {
        room.cache.erase(std::remove_if(room.cache.begin(), room.cache.end(),
                                        [&](const CachedEvent& e) { return !e.global && !room.actors.count(e.sender); }),
                         room.cache.end());
        return;
    }
    if (cache == CACHE_ADD || cache == CACHE_ADD_GLOBAL) room.cache.push_back({ code, peer.actor, cache == CACHE_ADD_GLOBAL, data });

    Params ev = { { P_ACTOR_NR, Int(peer.actor) } };
    if (!data.empty()) ev[P_DATA] = data;
    if (!targets.empty()) {
        for (int32_t nr : targets) {
            if (nr == 0) {
                if (peer.actor == room.master) {
                    for (const auto& [actNr, _] : room.actors) {
                        SendEvent(room, actNr, code, ev, reliable, channel);
                    }
                } else {
                    SendEvent(room, room.master, code, ev, reliable, channel);
                }
            } else {
                SendEvent(room, nr, code, ev, reliable, channel);
            }
        }
        return;
    }
    for (const auto& [nr, actor] : room.actors) {
        bool wanted = receivers == RECEIVERS_ALL || (receivers == RECEIVERS_OTHERS && nr != peer.actor) ||
                      (receivers == RECEIVERS_MASTER && nr == room.master);
        if (wanted && group && !actor.groups.count((uint8_t)group)) wanted = false;
        if (wanted) SendEvent(room, nr, code, ev, reliable, channel);
    }
}

void Emulator::RemoveFromCache(Room& room, uint8_t code, const std::vector<int32_t>& senders, const Raw& filter) {
    Table filterTable;
    bool hasFilter = !filter.empty() && AsTable(filter, filterTable) && !filterTable.entries.empty();
    room.cache.erase(std::remove_if(room.cache.begin(), room.cache.end(), [&](const CachedEvent& e) {
        if (code && e.code != code) return false;
        if (!senders.empty() && std::find(senders.begin(), senders.end(), e.sender) == senders.end()) return false;
        if (!hasFilter) return true;
        Table data;
        return AsTable(e.data, data) && data.Contains(filterTable);
    }), room.cache.end());
}

void Emulator::SetProperties(Peer& peer, const Params& params) {
    if (!peer.room) { Respond(peer, OP_SET_PROPERTIES, ERR_INVALID_OPERATION); return; }
    Room& room = *peer.room;
    int32_t target = (int32_t)IntParam(params, P_ACTOR_NR, 0);
    Table changes = TableParam(params, P_PROPERTIES);
    Table* props = &room.props;
    if (target) {
        auto it = room.actors.find(target);
        if (it == room.actors.end()) { Respond(peer, OP_SET_PROPERTIES, ERR_INVALID_OPERATION, {}, "Actor not found"); return; }
        props = &it->second.props;
    }
    if (params.count(P_EXPECTED) && !props->Contains(TableParam(params, P_EXPECTED))) {
        Respond(peer, OP_SET_PROPERTIES, ERR_INVALID_OPERATION, {}, "Expected values mismatch");
        return;
    }
    props->Merge(changes, (room.flags & RF_DELETE_NULL_PROPS) != 0);
    if (!target) {
        int64_t master;
        if (const Raw* v = changes.Find(Byte(GP_MASTER_CLIENT)); v && AsInt(*v, master) && room.actors.count((int32_t)master)) {
            room.master = (int32_t)master;
            if (room.fusionShared) room.fusionShared->Master(room.master);
        }
    }
    Respond(peer, OP_SET_PROPERTIES, 0);
    Params ev = { { P_TARGET_ACTOR, Int(target) }, { P_PROPERTIES, changes.Encode() }, { P_ACTOR_NR, Int(peer.actor) } };
    bool toAll = (room.flags & RF_BROADCAST_PROPS_TO_ALL) != 0;
    for (const auto& [nr, a] : room.actors) {
        if (toAll || nr != peer.actor) SendEvent(room, nr, EV_PROPERTIES_CHANGED, ev, true, 0);
    }
    if (!target && m_env.roomHosted) {
        bool vis = true;
        if (const Raw* v = room.props.Find(Byte(254))) AsBool(*v, vis);
        m_env.roomHosted(room.name, vis);
    }
}

void Emulator::ChangeGroups(Peer& peer, const Params& params) {
    if (!peer.room) return;
    auto it = peer.room->actors.find(peer.actor);
    if (it == peer.room->actors.end()) return;
    std::vector<uint8_t> groups;
    if (ByteArrayParam(params, P_REMOVE, groups)) {
        if (groups.empty()) it->second.groups.clear();
        for (uint8_t g : groups) it->second.groups.erase(g);
    }
    if (ByteArrayParam(params, P_ADD, groups)) {
        for (uint8_t g : groups) it->second.groups.insert(g);
    }
}

void Emulator::LeaveRoom(uint64_t key, bool sendResponse) {
    auto pit = m_peers.find(key);
    if (pit == m_peers.end()) return;
    Peer& peer = pit->second;
    if (sendResponse) Respond(peer, OP_LEAVE, 0);
    if (!peer.room) return;
    Room& room = *peer.room;
    int32_t actor = peer.actor;
    peer.room = nullptr;
    peer.actor = 0;
    room.actors.erase(actor);
    if (room.fusionServer == actor) room.fusionServer = 0;
    room.fusionConfigWaiters.erase(actor);
    room.fusionRelayInfo.erase(actor);
    room.fusionUniqueIds.erase(actor);
    if (room.fusionShared) {
        room.fusionShared->Leave(actor);
        if (room.fusionSharedConfigActor == actor && !room.fusionSharedConfigSent) room.fusionSharedConfigActor = 0;
    }
    if (auto qit = room.quantum.actors.find(actor); qit != room.quantum.actors.end()) {
        for (int32_t slot : qit->second.slots) {
            if (slot < 0 || slot >= 64) continue;
            uint8_t uSlot = static_cast<uint8_t>(slot);
            room.quantum.pendingRpcs.erase(uSlot);
            room.quantum.lastInputs.erase(uSlot);
            room.quantum.lastSeenTick.erase(uSlot);
            for (auto inputIt = room.quantum.pendingInputs.begin(); inputIt != room.quantum.pendingInputs.end(); ) {
                inputIt->second.erase(uSlot);
                if (inputIt->second.empty()) inputIt = room.quantum.pendingInputs.erase(inputIt);
                else ++inputIt;
            }
        }
        room.quantum.actors.erase(qit);
    }
    {
        auto& aw = room.quantum.activeSnapshotWaiters;
        auto& pw = room.quantum.pendingSnapshotWaiters;
        aw.erase(std::remove(aw.begin(), aw.end(), actor), aw.end());
        pw.erase(std::remove(pw.begin(), pw.end(), actor), pw.end());
        if (room.quantum.snapshotRequested && (room.quantum.snapshotRequester == actor || aw.empty())) {
            room.quantum.snapshotRequested = false;
            room.quantum.snapshotRequester = 0;
            if (aw.empty() && !pw.empty()) {
                aw = std::move(pw);
                pw.clear();
            }
            if (!aw.empty()) {
                int32_t provider = 0;
                for (const auto& [nr, st] : room.quantum.actors) {
                    if (st.started) {
                        provider = nr;
                        break;
                    }
                }
                if (provider) {
                    room.quantum.snapshotRequested = true;
                    room.quantum.snapshotRequester = provider;
                    SendQuantumMessage(room, provider, PnQuantum::EV_PROTOCOL,
                                       PnQuantum::BuildFrameSnapshotRequest(room.quantum.nextTick), true);
                } else {
                    for (int32_t waiter : aw) {
                        if (auto ait = room.quantum.actors.find(waiter); ait != room.quantum.actors.end()) {
                            ait->second.started = true;
                        }
                    }
                    aw.clear();
                }
            }
        }
    }
    if (room.quantum.actors.empty()) {
        room.quantum.running = false;
        room.quantum.nextTick = 0;
        room.quantum.pendingInputs.clear();
        room.quantum.pendingRpcs.clear();
        room.quantum.lastInputs.clear();
        room.quantum.lastSeenTick.clear();
        room.quantum.recentTicks.clear();
        room.quantum.activeSnapshotWaiters.clear();
        room.quantum.pendingSnapshotWaiters.clear();
        room.quantum.snapshotRequested = false;
        room.quantum.snapshotRequester = 0;
    }
    if (room.quantum.configRequester == actor) {
        room.quantum.configRequester = 0;
        if (!room.quantum.actors.empty() && (!room.quantum.hasSessionConfig || !room.quantum.hasRuntimeConfig)) {
            int32_t nextActor = room.quantum.actors.begin()->first;
            room.quantum.configRequester = nextActor;
            if (!room.quantum.hasSessionConfig)
                SendQuantumMessage(room, nextActor, PnQuantum::EV_PROTOCOL, PnQuantum::BuildSessionConfigRequest(), true);
            if (!room.quantum.hasRuntimeConfig)
                SendQuantumMessage(room, nextActor, PnQuantum::EV_PROTOCOL, PnQuantum::BuildRuntimeConfigRequest(), true);
        } else {
            room.quantum.configRequested = false;
        }
    }
    if (room.cleanupCacheOnLeave) {
        room.cache.erase(std::remove_if(room.cache.begin(), room.cache.end(),
                                        [&](const CachedEvent& e) { return !e.global && e.sender == actor; }),
                         room.cache.end());
    }
    m_env.log("[Photon] Actor %d left '%s' (%zu remaining)", actor, room.name.c_str(), room.actors.size());
    if (room.actors.empty()) {
        std::string name = room.name;
        m_rooms.erase(room.appId + '\n' + room.name);
        m_env.roomHosted(name, false);
        return;
    }
    const bool masterChanged = (room.master == actor);
    if (masterChanged) SetMaster(room, room.actors.begin()->first);
    if (room.flags & RF_SUPPRESS_ROOM_EVENTS) return;
    Params ev = { { P_ACTOR_NR, Int(actor) }, { P_IS_INACTIVE, Bool(false) } };
    if (masterChanged) ev[P_MASTER_CLIENT] = Int(room.master);
    for (const auto& [nr, a] : room.actors) SendEvent(room, nr, EV_LEAVE, ev, true, 0);
}

void Emulator::SetMaster(Room& room, int32_t actor) {
    room.master = actor;
    if (room.fusionShared) room.fusionShared->Master(actor);
    room.props.Set(Byte(GP_MASTER_CLIENT), Int(actor));
}

void Emulator::Respond(Peer& peer, uint8_t op, int16_t code, const Params& params, const std::string& message) {
    peer.send(Message(MT_RESPONSE, OperationResponse(op, code, message, params)), true, 0);
}

void Emulator::SendEvent(Room& room, int32_t actor, uint8_t code, const Params& params, bool reliable, uint8_t channel) {
    auto it = room.actors.find(actor);
    if (it == room.actors.end()) return;
    auto pit = m_peers.find(it->second.peerKey);
    if (pit != m_peers.end()) pit->second.send(Message(MT_EVENT, EventData(code, params)), reliable, channel);
}

Raw Emulator::ActorTable(const Room& room) const {
    Table t;
    for (const auto& [nr, actor] : room.actors) t.Set(Int(nr), actor.props.Encode());
    return t.Encode();
}

std::vector<int32_t> Emulator::ActorNumbers(const Room& room) const {
    std::vector<int32_t> numbers;
    for (const auto& [nr, actor] : room.actors) numbers.push_back(nr);
    return numbers;
}

} // namespace PnServer
