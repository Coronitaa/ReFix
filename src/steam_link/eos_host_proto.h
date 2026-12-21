#pragma once
// Loopback UDP IPC protocol between ReFix (in the game) and refix_eoshost64.exe (BYO EOS Tunnel helper).
// Credentials are NEVER passed on the command line or environment: the game sends kConfig only after
// receiving kHello(token) from the helper on 127.0.0.1.
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace refix::eostunnel::proto {

enum Type : uint8_t {
    // helper -> game
    kHello = 1,      // u64 token
    kState = 2,      // u8 step (0=init,1=login,2=lobby,3=online,4=failed), u64 selfPeerId, u16 peerCount, str16 error
    kPeers = 3,      // u16 count, then per peer: u64 peerId, str16 puidStr
    kMessage = 4,    // u64 fromPeerId, raw datagram
    kLog = 5,        // str16 line

    // game -> helper
    kConfig = 10,    // u64 token, str16 sdkPath, str16 productId, str16 sandboxId, str16 deploymentId,
                     // str16 clientId, str16 clientSecret, str16 bucketKey, str16 displayName
    kSend = 11,      // u64 toPeerId, raw datagram
    kBroadcast = 12, // raw datagram
    kQuit = 13,      // u64 token
};

enum Step : uint8_t {
    kStepLoadingSdk = 0,
    kStepLoggingIn = 1,
    kStepJoiningLobby = 2,
    kStepOnline = 3,
    kStepFailed = 4,
};

constexpr size_t kMaxIpcPacket = 65000;

struct Writer {
    std::vector<uint8_t> buf;
    explicit Writer(Type t) { buf.push_back(static_cast<uint8_t>(t)); }
    void U8(uint8_t v) { buf.push_back(v); }
    void U16(uint16_t v) {
        buf.push_back(static_cast<uint8_t>(v & 0xFF));
        buf.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    }
    void U32(uint32_t v) {
        for (int i = 0; i < 4; ++i) buf.push_back(static_cast<uint8_t>((v >> (i * 8)) & 0xFF));
    }
    void U64(uint64_t v) {
        for (int i = 0; i < 8; ++i) buf.push_back(static_cast<uint8_t>((v >> (i * 8)) & 0xFF));
    }
    void Str16(const std::string& s) {
        const uint16_t n = s.size() > 60000 ? 60000 : static_cast<uint16_t>(s.size());
        U16(n);
        if (n) buf.insert(buf.end(), s.data(), s.data() + n);
    }
    void Raw(const void* data, size_t len) {
        if (data && len) {
            const auto* p = static_cast<const uint8_t*>(data);
            buf.insert(buf.end(), p, p + len);
        }
    }
    void Wipe() {
        if (!buf.empty()) {
            volatile uint8_t* p = buf.data();
            for (size_t i = 0; i < buf.size(); ++i) p[i] = 0;
        }
        buf.clear();
    }
};

struct Reader {
    const uint8_t* p = nullptr;
    const uint8_t* end = nullptr;
    bool ok = true;
    Reader(const uint8_t* data, size_t len) : p(data), end(data + len) {}
    size_t Left() const { return ok && end >= p ? static_cast<size_t>(end - p) : 0; }
    uint8_t U8() {
        if (Left() < 1) { ok = false; return 0; }
        return *p++;
    }
    uint16_t U16() {
        if (Left() < 2) { ok = false; return 0; }
        uint16_t v = static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
        p += 2;
        return v;
    }
    uint32_t U32() {
        if (Left() < 4) { ok = false; return 0; }
        uint32_t v = static_cast<uint32_t>(p[0]) |
                     (static_cast<uint32_t>(p[1]) << 8) |
                     (static_cast<uint32_t>(p[2]) << 16) |
                     (static_cast<uint32_t>(p[3]) << 24);
        p += 4;
        return v;
    }
    uint64_t U64() {
        if (Left() < 8) { ok = false; return 0; }
        uint64_t v = 0;
        for (int i = 0; i < 8; ++i) v |= static_cast<uint64_t>(p[i]) << (i * 8);
        p += 8;
        return v;
    }
    std::string Str16() {
        uint16_t n = U16();
        if (!ok || Left() < n) { ok = false; return ""; }
        std::string s(reinterpret_cast<const char*>(p), n);
        p += n;
        return s;
    }
};

} // namespace refix::eostunnel::proto
