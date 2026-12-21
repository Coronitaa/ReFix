#pragma once
// Transparent fragmentation and reassembly codec for EOS P2P packets.
// Genuine Epic EOS_P2P_SendPacket strictly enforces EOS_P2P_MAX_PACKET_SIZE = 1170 bytes.
// Header layout (10 bytes, little-endian):
//   [0] magic0 = 0x52 ('R')
//   [1] magic1 = 0x46 ('F')
//   [2..5] msgId (u32)
//   [6..7] fragIdx (u16)
//   [8..9] fragCount (u16)
//   [10..] payload (<= 1100 bytes; max wire packet = 1110 bytes <= 1170)
#include <cstdint>
#include <cstring>
#include <unordered_map>
#include <vector>

namespace refix::eosfrag {

constexpr uint8_t kMagic0 = 0x52;
constexpr uint8_t kMagic1 = 0x46;
constexpr size_t kHeaderSize = 10;
constexpr size_t kMaxPayloadPerFrag = 1100;
constexpr size_t kMaxWireSize = kHeaderSize + kMaxPayloadPerFrag; // 1110 <= 1170
constexpr size_t kMaxMessageSize = 64984; // fits proto::kMaxIpcPacket (65000) minus kMessage header
constexpr uint16_t kMaxFragments = 64;
constexpr uint64_t kExpiryMs = 2500;
constexpr size_t kMaxInflightPerPeer = 32;

inline void WriteU16(uint8_t* p, uint16_t v) {
    p[0] = static_cast<uint8_t>(v & 0xFF);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFF);
}
inline void WriteU32(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>(v & 0xFF);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFF);
    p[2] = static_cast<uint8_t>((v >> 16) & 0xFF);
    p[3] = static_cast<uint8_t>((v >> 24) & 0xFF);
}
inline uint16_t ReadU16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}
inline uint32_t ReadU32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

inline uint64_t Fnv1a64Peer(const char* str) {
    uint64_t h = 14695981039346656037ULL;
    if (str) {
        for (const unsigned char* p = reinterpret_cast<const unsigned char*>(str); *p; ++p) {
            h ^= static_cast<uint64_t>(*p);
            h *= 1099511628211ULL;
        }
    }
    return h ? h : 1ULL;
}

inline bool Fragment(uint32_t msgId, const uint8_t* data, size_t len, std::vector<std::vector<uint8_t>>& outFrags) {
    outFrags.clear();
    if ((!data && len > 0) || len > kMaxMessageSize) return false;
    if (len == 0) return false;
    const size_t count = (len + kMaxPayloadPerFrag - 1) / kMaxPayloadPerFrag;
    if (count == 0 || count > kMaxFragments) return false;

    outFrags.reserve(count);
    for (size_t i = 0; i < count; ++i) {
        const size_t off = i * kMaxPayloadPerFrag;
        const size_t chunk = (len - off < kMaxPayloadPerFrag) ? (len - off) : kMaxPayloadPerFrag;
        std::vector<uint8_t> pkt(kHeaderSize + chunk);
        pkt[0] = kMagic0;
        pkt[1] = kMagic1;
        WriteU32(&pkt[2], msgId);
        WriteU16(&pkt[6], static_cast<uint16_t>(i));
        WriteU16(&pkt[8], static_cast<uint16_t>(count));
        std::memcpy(&pkt[kHeaderSize], data + off, chunk);
        outFrags.push_back(std::move(pkt));
    }
    return true;
}

class Reassembler {
public:
    // Feeds one incoming EOS P2P packet from `peerId`.
    // Returns true and populates `outComplete` when a full datagram is assembled.
    bool Feed(uint64_t peerId, const uint8_t* wire, size_t wireLen, uint64_t nowMs, std::vector<uint8_t>& outComplete) {
        outComplete.clear();
        if (!wire || wireLen <= kHeaderSize || wireLen > kMaxWireSize) return false;
        if (wire[0] != kMagic0 || wire[1] != kMagic1) return false;

        const uint32_t msgId = ReadU32(&wire[2]);
        const uint16_t fragIdx = ReadU16(&wire[6]);
        const uint16_t fragCount = ReadU16(&wire[8]);
        if (fragCount == 0 || fragCount > kMaxFragments || fragIdx >= fragCount) return false;

        const uint8_t* payload = wire + kHeaderSize;
        const size_t payloadLen = wireLen - kHeaderSize;

        // Fast path: single-fragment datagram (no map allocation).
        if (fragCount == 1) {
            outComplete.assign(payload, payload + payloadLen);
            return true;
        }

        Prune(nowMs);

        auto& peerMap = m_peers[peerId];
        auto it = peerMap.find(msgId);
        if (it == peerMap.end()) {
            if (peerMap.size() >= kMaxInflightPerPeer) {
                // Evict oldest inflight entry for this peer.
                auto oldest = peerMap.begin();
                for (auto cand = peerMap.begin(); cand != peerMap.end(); ++cand) {
                    if (cand->second.createdMs < oldest->second.createdMs) oldest = cand;
                }
                peerMap.erase(oldest);
            }
            Pending p;
            p.createdMs = nowMs;
            p.fragCount = fragCount;
            p.received = 0;
            p.totalBytes = 0;
            p.parts.resize(fragCount);
            p.seen.assign(fragCount, 0);
            it = peerMap.emplace(msgId, std::move(p)).first;
        }

        Pending& pend = it->second;
        if (pend.fragCount != fragCount) return false;
        if (!pend.seen[fragIdx]) {
            pend.seen[fragIdx] = 1;
            pend.parts[fragIdx].assign(payload, payload + payloadLen);
            pend.received++;
            pend.totalBytes += payloadLen;
            if (pend.totalBytes > kMaxMessageSize) {
                peerMap.erase(it);
                return false;
            }
        }

        if (pend.received == pend.fragCount) {
            outComplete.reserve(pend.totalBytes);
            for (const auto& part : pend.parts) {
                outComplete.insert(outComplete.end(), part.begin(), part.end());
            }
            peerMap.erase(it);
            if (peerMap.empty()) m_peers.erase(peerId);
            return true;
        }
        return false;
    }

    void Prune(uint64_t nowMs) {
        if (m_lastPruneMs != 0 && nowMs >= m_lastPruneMs && (nowMs - m_lastPruneMs) < 500) return;
        m_lastPruneMs = nowMs;
        for (auto pit = m_peers.begin(); pit != m_peers.end(); ) {
            auto& pmap = pit->second;
            for (auto mit = pmap.begin(); mit != pmap.end(); ) {
                if (nowMs >= mit->second.createdMs && (nowMs - mit->second.createdMs) > kExpiryMs) {
                    mit = pmap.erase(mit);
                } else {
                    ++mit;
                }
            }
            if (pmap.empty()) pit = m_peers.erase(pit);
            else ++pit;
        }
    }

    size_t InflightCount() const {
        size_t total = 0;
        for (const auto& kv : m_peers) total += kv.second.size();
        return total;
    }

private:
    struct Pending {
        uint64_t createdMs = 0;
        uint16_t fragCount = 0;
        uint16_t received = 0;
        size_t totalBytes = 0;
        std::vector<std::vector<uint8_t>> parts;
        std::vector<uint8_t> seen;
    };
    std::unordered_map<uint64_t, std::unordered_map<uint32_t, Pending>> m_peers;
    uint64_t m_lastPruneMs = 0;
};

} // namespace refix::eosfrag
