#pragma once

#include "refix_lan_types.h"
#include "refix_lan_wire.h"
#include "refix_lan_firewall.h"
#include "refix_vpn_discovery.h"

#include <memory>
#include <functional>
#include <vector>
#include <deque>
#include <unordered_map>
#include <map>
#include <mutex>
#include <thread>
#include <atomic>
#include <chrono>

namespace refix::lan {

struct InboundPacket {
    PeerId senderPeerId;
    LanEndpoint senderEndpoint;
    uint8_t channel = 0;
    bool isReliable = false;
    uint32_t sequence = 0;
    uint16_t flags = 0;
    uint32_t fragmentMsgId = 0;
    uint32_t sessionId = 0;
    uint8_t fragIndex = 0;
    uint8_t fragTotal = 1;
    uint32_t generationId = 0;
    bool wasSacked = false;
    std::vector<uint8_t> payload;
};

class ILanTransportListener {
public:
    virtual ~ILanTransportListener() = default;

    virtual void OnDiscoveryPacket(const LanEndpoint& sender, MsgType type, const uint8_t* data, size_t len) = 0;
    virtual void OnInboundData(const InboundPacket& packet) = 0;
    virtual void OnPeerTimeout(const PeerId& peerId, const LanEndpoint& endpoint) = 0;
    virtual void OnPeerActivity(const PeerId& peerId) { (void)peerId; }
};

// Deterministic LAN network interface selection
uint32_t ResolveLocalIpv4(std::string* outReason = nullptr);

class LanTransport {
public:
    LanTransport();
    ~LanTransport();

    // Lifecycle
    bool Start(uint16_t discoveryPort = 47584, ILanTransportListener* listener = nullptr);
    void Stop();
    bool IsRunning() const noexcept { return m_running.load(); }

    void SetListener(ILanTransportListener* listener) { m_listener.store(listener); }
    void SetLocalPeerId(const PeerId& id) {
        std::lock_guard<std::mutex> lock(m_stateMutex);
        m_localPeerId = id;
    }
    PeerId GetLocalPeerId() const {
        std::lock_guard<std::mutex> lock(m_stateMutex);
        return m_localPeerId;
    }
    void SetPeerAdmissionFilter(std::function<bool(const PeerId&)> filter) {
        std::lock_guard<std::mutex> lock(m_stateMutex);
        m_admissionFilter = std::move(filter);
    }

    LanEndpoint GetLocalDataEndpoint() const { return m_localDataEndpoint; }
    uint16_t GetDiscoveryPort() const { return m_discoveryPort; }
    bool IsLocalHostIp(uint32_t ipHostOrder) const;
    std::vector<LanEndpoint> GetKnownPeerEndpoints() const;

    // Transmission APIs
    bool BroadcastDiscovery(const void* data, size_t len, uint16_t targetPort = 0);
    bool BroadcastDiscoveryQuery(const void* data, size_t len, uint16_t targetPort = 0);
    bool BroadcastLobbyAnnouncement(const void* data, size_t len, uint16_t targetPort = 0);
    bool BroadcastLobbyQuery(const void* data, size_t len, uint16_t targetPort = 0);
    bool SendDiscoveryResponse(const LanEndpoint& target, const void* data, size_t len);
    bool SendDiscoveryPacket(MsgType type, const LanEndpoint& target, const void* data, size_t len);

    LanSendResult SendUnreliableDetailed(const LanEndpoint& target, uint8_t channel, const void* data, size_t len);
    bool SendUnreliable(const LanEndpoint& target, uint8_t channel, const void* data, size_t len);

    /**
     * Send reliable message.
     */
    LanSendResult SendReliableDetailed(const PeerId& targetPeer, const LanEndpoint& target, uint8_t channel, const void* data, size_t len);
    bool SendReliable(const PeerId& targetPeer, const LanEndpoint& target, uint8_t channel, const void* data, size_t len);

    void SetCustomBroadcasts(const std::vector<LanEndpoint>& endpoints) {
        std::lock_guard<std::mutex> lock(m_customBroadcastMutex);
        m_customBroadcastEndpoints = endpoints;
    }
    std::vector<LanEndpoint> GetCustomBroadcasts() const {
        std::lock_guard<std::mutex> lock(m_customBroadcastMutex);
        return m_customBroadcastEndpoints;
    }

    // Queue Polling (if caller wants to drain synchronously)
    bool PollInbound(InboundPacket& outPacket);

    // Peer Connection Management
    void ResetPeerState(const PeerId& peerId);

    // Diagnostics & Test Inspection
    size_t GetGlobalReassemblyBytes() const;
    size_t GetReassemblyContextCount() const;
    size_t GetPeerReassemblyBytes(const PeerId& peerId) const;
    size_t GetTrackedPeerReassemblyCount() const;
    size_t GetPeerStateCount() const;
    size_t GetInboundQueueSize() const;
    uint64_t GetInboundQueueDroppedCount() const;
    bool IsMulticastJoined() const { return m_multicastJoined; }
    std::string GetDiscoveryStatus() const;
    void SetSimulateMulticastFailure(bool fail) { m_simulateMulticastFailure = fail; }

    size_t GetUnackedOutboundCount(const PeerId& peerId) const;
    bool IsSequenceSacked(const PeerId& peerId, uint32_t seq) const;
    LanEndpoint GetPeerLastEndpoint(const PeerId& peerId) const;
    uint32_t GetPeerLocalGeneration(const PeerId& peerId) const;
    uint32_t GetPeerRemoteGeneration(const PeerId& peerId) const;
    uint32_t GetPeerExpectedSequenceIn(const PeerId& peerId) const;
    uint32_t GetPeerNextSequenceOut(const PeerId& peerId) const;
    size_t GetPeerOutOfOrderCount(const PeerId& peerId) const;

    void SetPeerNextSequenceOutForTesting(const PeerId& peerId, uint32_t seq);
    void SetPeerExpectedSequenceInForTesting(const PeerId& peerId, uint32_t seq);
    void SetPeerLocalGenerationForTesting(const PeerId& peerId, uint32_t gen);

    void SetPeerEndpointValidator(std::function<bool(const PeerId&, const LanEndpoint&)> validator) {
        std::lock_guard<std::mutex> lock(m_stateMutex);
        m_endpointValidator = std::move(validator);
    }
    bool AuthorizePeerMigration(const PeerId& peerId, const LanEndpoint& newEndpoint);

    bool IsSameOrEquivalentEndpoint(const LanEndpoint& a, const LanEndpoint& b) const noexcept {
        if (a == b) return true;
        if (a.port == b.port && a.port != 0) {
            bool aLocal = IsLocalHostIp(a.ipv4);
            bool bLocal = IsLocalHostIp(b.ipv4);
            if (aLocal && bLocal) return true;
        }
        return false;
    }

    using SocketLifecycleCallback = void (*)(uintptr_t sock, bool isCreated);
    static void SetGlobalSocketLifecycleCallback(SocketLifecycleCallback cb);
    // Steam bridge: replace the endpoint a discovery packet or a lobby join request advertises (false = no such field).
    static bool RewriteAdvertisedEndpoint(uint8_t* wire, size_t len, uint32_t ip, uint16_t port);

private:
    struct OutboundReliable {
        uint32_t sequence = 0;
        uint8_t channel = 0;
        LanEndpoint target;
        PeerId targetPeer;
        std::vector<uint8_t> packetBytes; // Formatted wire packet
        std::chrono::steady_clock::time_point sendTime;
        int retries = 0;
        bool isSacked = false; // Advisory selective ACK: kept in send buffer until cumulative ACK
    };

    struct PeerReliabilityState {
        uint32_t nextSequenceOut = 1;
        uint32_t nextMessageIdOut = 1;
        uint32_t expectedSequenceIn = 1;
        uint32_t localGeneration = 1;
        uint32_t remoteGeneration = 0;
        bool     hasRemoteGeneration = false;
        bool timedOut = false;
        bool isRegisteredPeer = false;
        std::map<uint32_t, InboundPacket> outOfOrderInbound;
        std::vector<OutboundReliable> unackedOutbound;
        LanEndpoint lastEndpoint;
        LanEndpoint authorizedMigrationEndpoint;
        std::chrono::steady_clock::time_point lastReceivedTime; // Maintained for backwards compatibility
        std::chrono::steady_clock::time_point lastDataRecvTime;
        std::chrono::steady_clock::time_point lastAckRecvTime;
        std::chrono::steady_clock::time_point lastSendTime;
        std::chrono::steady_clock::time_point lastActivityTime;
        uint32_t lastMeasuredRttMs = 20;
    };

    struct FragmentAssembler {
        uint8_t totalFragments = 0;
        uint8_t channel = 0;
        bool isReliable = false;
        uint32_t sessionId = 0;
        PeerId senderPeerId;
        size_t allocatedBytes = 0;
        std::vector<std::vector<uint8_t>> fragments;
        std::vector<bool> received;
        std::chrono::steady_clock::time_point startTime;
        std::chrono::steady_clock::time_point lastActivityTime;
    };

    void ReactorThreadLoop();
    void HandleGroupSocketRead();
    void HandleDataSocketRead();
    void ProcessInboundWirePacket(const uint8_t* buf, size_t len, const LanEndpoint& fromEp);
    void ProcessReliableAck(PeerReliabilityState& state, uint32_t ackSeq, uint32_t sackMask);
    void SendAckPacket(const LanEndpoint& target, uint8_t channel, uint32_t ackSeq, uint32_t sackMask, uint32_t generationId = 0);
    void SendDisconnectPacketLocked(const LanEndpoint& target, uint32_t generationId);
    static uint32_t CalculateSackMask(const std::map<uint32_t, InboundPacket>& ooo, uint32_t ackSeq);
    void DrainRetainedInboundLocked(PeerReliabilityState* targetPeer, std::vector<InboundPacket>& readyPackets);
    void CheckRetransmissionsAndTimeouts();
    bool BroadcastDiscoveryPacket(MsgType type, const void* data, size_t len, uint16_t targetPort = 0);
    void PruneExpiredFragmentsLocked(std::chrono::steady_clock::time_point now);
    void PruneInactivePeerStatesLocked(std::chrono::steady_clock::time_point now);
    std::unordered_map<PeerId, PeerReliabilityState>::iterator TryAdmitPeerStateLocked(
        const PeerId& peerId, bool isLocalSend, std::chrono::steady_clock::time_point now);
    void EvictOldestReassemblyContextLocked(const PeerId* preferredPeer = nullptr);
    void ReleaseReassemblyContextLocked(std::map<std::pair<PeerId, uint32_t>, FragmentAssembler>::iterator it);
    void ReleaseReassemblyMemoryLocked(const PeerId& peerId, size_t bytes);
    void CleanupPeerReassemblyLocked(const PeerId& peerId);

    std::atomic<bool> m_running{false};
    std::atomic<uint32_t> m_localGenerationCounter{1};
    bool m_multicastJoined = false;
    bool m_simulateMulticastFailure = false;
    uint16_t m_discoveryPort = 47584;
    PeerId m_localPeerId;
    LanEndpoint m_localDataEndpoint;
    uint8_t m_localPrefixLen = 24;
    bool m_isAdapterPinned = false;
    bool m_pinnedIsWindowsBestRoute = false;
    bool m_pinnedIsL3TunVpn = false;
    std::string m_pinnedAdapterFilter;
    std::vector<uint32_t> m_interfaceBroadcasts;
    void RefreshDiscoveryInterfacesLocked();
    mutable std::mutex m_discoveryNetMutex;
    std::vector<refix_vpn::EligibleInterface> m_eligibleInterfaces;
    std::vector<refix_vpn::SubnetProbeTarget> m_vpnSubnetProbes;
    std::vector<uint32_t> m_vpnDirectPeers;
    uint64_t m_lastDiscoveryRefreshMs = 0;
    std::atomic<ILanTransportListener*> m_listener{nullptr};
    std::function<bool(const PeerId&)> m_admissionFilter;
    std::function<bool(const PeerId&, const LanEndpoint&)> m_endpointValidator;

    SOCKET m_groupSocket = INVALID_SOCKET;
    SOCKET m_dataSocket = INVALID_SOCKET;
    std::thread m_reactorThread;

    mutable std::recursive_mutex m_lifecycleMutex;
    mutable std::mutex m_outputMutex;
    mutable std::mutex m_stateMutex;
    std::unordered_map<PeerId, PeerReliabilityState> m_peerStates;
    std::map<std::pair<PeerId, uint32_t>, FragmentAssembler> m_fragmentMap;
    size_t m_globalReassemblyBytes = 0;
    std::unordered_map<PeerId, size_t> m_peerReassemblyBytes;

    // Datagrams from Steam friends (ReFix Online tunnel), drained by the reactor thread
    static void TunnelSink(void* ctx, uint32_t fromIp, uint16_t fromPort, uint16_t dstPort, const uint8_t* data, size_t len);
    void DrainTunnelQueue();
    int WireSend(const char* buf, int len, const sockaddr* to, int tolen);
    std::mutex m_tunnelMutex;
    std::vector<std::pair<LanEndpoint, std::vector<uint8_t>>> m_tunnelQueue;

    mutable std::mutex m_customBroadcastMutex;
    std::vector<LanEndpoint> m_customBroadcastEndpoints;

    mutable std::mutex m_inboundQueueMutex;
    std::deque<InboundPacket> m_inboundQueue;
    std::atomic<uint64_t> m_inboundQueueDroppedPackets{0};
};

} // namespace refix::lan
