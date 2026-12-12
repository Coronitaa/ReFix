#pragma once
#include <cstdint>
#include <windows.h>

// Minimal C ABI definitions matching PlayFabMultiplayer 1.9.5 (PFLobby/PFMatchmaking)
// and PlayFabParty 1.10.27 (Party_c/PartyTypes) under 8-byte packing on Win64.
#pragma pack(push, 8)

extern "C" {

// PlayFabMultiplayer / PFLobby / PFMatchmaking
using PFMultiplayerHandle = const struct PFMultiplayer*;
using PFLobbyHandle = const struct PFLobby*;
using PFMatchmakingTicketHandle = const struct PFMatchmakingTicket*;

struct PFEntityKey {
    const char* id;
    const char* type;
};

enum class PFLobbyStateChangeType : uint32_t {
    CreateAndJoinLobbyCompleted = 0,
    JoinLobbyCompleted = 1,
    MemberAdded = 2,
    AddMemberCompleted = 3,
    MemberRemoved = 4,
    ForceRemoveMemberCompleted = 5,
    LeaveLobbyCompleted = 6,
    Updated = 7,
    PostUpdateCompleted = 8,
    Disconnecting = 9,
    Disconnected = 10,
    JoinArrangedLobbyCompleted = 11,
    FindLobbiesCompleted = 12,
    InviteReceived = 13,
    InviteListenerStatusChanged = 14,
    SendInviteCompleted = 15,
    ConnectToLobbyCompleted = 23,
};

enum class PFLobbyMemberRemovedReason : uint32_t {
    LocalUserLeftLobby = 0,
    LocalUserForciblyRemoved = 1,
    RemoteUserLeftLobby = 2,
};

enum class PFLobbyDisconnectingReason : uint32_t {
    NoLocalMembers = 0,
    LobbyDeleted = 1,
    ConnectionInterruption = 2,
    LobbyServerLeft = 3,
};

enum class PFLobbyOwnerMigrationPolicy : uint32_t {
    Automatic = 0,
    Manual = 1,
    None = 2,
    Server = 3,
};

enum class PFLobbyAccessPolicy : uint32_t {
    Public = 0,
    Friends = 1,
    Private = 2,
};

enum class PFLobbyMembershipLock : uint32_t {
    Unlocked = 0,
    Locked = 1,
};

enum class PFLobbyMemberConnectionStatus : uint32_t {
    NotConnected = 0,
    Connected = 1,
};

enum class PFLobbyInviteListenerStatus : uint32_t {
    NotListening = 0,
    Listening = 1,
    NotAuthorized = 2,
};

struct PFLobbyCreateConfiguration {
    uint32_t maxMemberCount;
    PFLobbyOwnerMigrationPolicy ownerMigrationPolicy;
    PFLobbyAccessPolicy accessPolicy;
    uint32_t searchPropertyCount;
    const char* const* searchPropertyKeys;
    const char* const* searchPropertyValues;
    uint32_t lobbyPropertyCount;
    const char* const* lobbyPropertyKeys;
    const char* const* lobbyPropertyValues;
    bool restrictInvitesToLobbyOwner;
};

struct PFLobbyArrangedJoinConfiguration {
    uint32_t maxMemberCount;
    PFLobbyOwnerMigrationPolicy ownerMigrationPolicy;
    PFLobbyAccessPolicy accessPolicy;
    uint32_t memberPropertyCount;
    const char* const* memberPropertyKeys;
    const char* const* memberPropertyValues;
    bool restrictInvitesToLobbyOwner;
};

struct PFLobbyJoinConfiguration {
    uint32_t memberPropertyCount;
    const char* const* memberPropertyKeys;
    const char* const* memberPropertyValues;
};

struct PFLobbyDataUpdate {
    const PFEntityKey* newOwner;
    const uint32_t* maxMemberCount;
    const PFLobbyAccessPolicy* accessPolicy;
    const PFLobbyMembershipLock* membershipLock;
    uint32_t searchPropertyCount;
    const char* const* searchPropertyKeys;
    const char* const* searchPropertyValues;
    uint32_t lobbyPropertyCount;
    const char* const* lobbyPropertyKeys;
    const char* const* lobbyPropertyValues;
    const bool* restrictInvitesToLobbyOwner;
};

struct PFLobbyMemberDataUpdate {
    uint32_t memberPropertyCount;
    const char* const* memberPropertyKeys;
    const char* const* memberPropertyValues;
};

struct PFLobbyMemberUpdateSummary {
    PFEntityKey member;
    bool connectionStatusUpdated;
    uint32_t updatedMemberPropertyCount;
    const char* const* updatedMemberPropertyKeys;
};

struct PFLobbySearchFriendsFilter {
    bool includeSteamFriends;
    bool includeFacebookFriends;
    const char* includeXboxFriendsToken;
};

struct PFLobbySearchConfiguration {
    const PFLobbySearchFriendsFilter* friendsFilter;
    const char* filterString;
    const char* sortString;
    const uint32_t* clientSearchResultCount;
};

struct PFLobbySearchResult {
    const char* lobbyId;
    const char* connectionString;
    const PFEntityKey* ownerEntity;
    uint32_t maxMemberCount;
    uint32_t currentMemberCount;
    uint32_t searchPropertyCount;
    const char* const* searchPropertyKeys;
    const char* const* searchPropertyValues;
    uint32_t friendCount;
    const PFEntityKey* friends;
    PFLobbyMembershipLock membershipLock;
};

struct PFLobbyStateChange {
    PFLobbyStateChangeType stateChangeType;
};

struct PFLobbyCreateAndJoinLobbyCompletedStateChange : PFLobbyStateChange {
    HRESULT result;
    void* asyncContext;
    PFLobbyHandle lobby;
};

struct PFLobbyJoinLobbyCompletedStateChange : PFLobbyStateChange {
    HRESULT result;
    PFEntityKey newMember;
    void* asyncContext;
    PFLobbyHandle lobby;
};

struct PFLobbyConnectToLobbyCompletedStateChange : PFLobbyStateChange {
    HRESULT result;
    PFEntityKey newMember;
    const char* lobbyId;
    void* asyncContext;
    PFLobbyHandle lobby;
};

struct PFLobbyMemberAddedStateChange : PFLobbyStateChange {
    PFLobbyHandle lobby;
    PFEntityKey member;
};

struct PFLobbyAddMemberCompletedStateChange : PFLobbyStateChange {
    HRESULT result;
    PFLobbyHandle lobby;
    PFEntityKey localUser;
    void* asyncContext;
};

struct PFLobbyMemberRemovedStateChange : PFLobbyStateChange {
    PFLobbyHandle lobby;
    PFEntityKey member;
    PFLobbyMemberRemovedReason reason;
};

struct PFLobbyLeaveLobbyCompletedStateChange : PFLobbyStateChange {
    PFLobbyHandle lobby;
    const PFEntityKey* localUser;
    void* asyncContext;
};

struct PFLobbyUpdatedStateChange : PFLobbyStateChange {
    PFLobbyHandle lobby;
    bool ownerUpdated;
    bool maxMembersUpdated;
    bool accessPolicyUpdated;
    bool membershipLockUpdated;
    uint32_t updatedSearchPropertyCount;
    const char* const* updatedSearchPropertyKeys;
    uint32_t updatedLobbyPropertyCount;
    const char* const* updatedLobbyPropertyKeys;
    uint32_t memberUpdateCount;
    const PFLobbyMemberUpdateSummary* memberUpdates;
    bool serverUpdated;
    uint32_t updatedServerPropertyCount;
    const char* const* updatedServerPropertyKeys;
    bool serverConnectionStatusUpdated;
    bool restrictInvitesToLobbyOwnerUpdated;
};

struct PFLobbyPostUpdateCompletedStateChange : PFLobbyStateChange {
    HRESULT result;
    PFLobbyHandle lobby;
    PFEntityKey localUser;
    void* asyncContext;
};

struct PFLobbyDisconnectingStateChange : PFLobbyStateChange {
    PFLobbyHandle lobby;
    PFLobbyDisconnectingReason reason;
};

struct PFLobbyDisconnectedStateChange : PFLobbyStateChange {
    PFLobbyHandle lobby;
};

struct PFLobbyJoinArrangedLobbyCompletedStateChange : PFLobbyStateChange {
    HRESULT result;
    PFEntityKey newMember;
    void* asyncContext;
    PFLobbyHandle lobby;
};

struct PFLobbyFindLobbiesCompletedStateChange : PFLobbyStateChange {
    HRESULT result;
    PFEntityKey searchingEntity;
    void* asyncContext;
    uint32_t searchResultCount;
    const PFLobbySearchResult* searchResults;
};

struct PFLobbyInviteListenerStatusChangedStateChange : PFLobbyStateChange {
    PFEntityKey listeningEntity;
};

enum class PFMatchmakingTicketStatus : uint32_t {
    Creating = 0,
    Joining = 1,
    WaitingForPlayers = 2,
    WaitingForMatch = 3,
    Matched = 4,
    Canceled = 5,
    Failed = 6,
};

enum class PFMatchmakingStateChangeType : uint32_t {
    TicketStatusChanged = 0,
    TicketCompleted = 1,
};

struct PFMatchmakingStateChange {
    PFMatchmakingStateChangeType stateChangeType;
};

struct PFMatchmakingTicketStatusChangedStateChange : PFMatchmakingStateChange {
    PFMatchmakingTicketHandle ticket;
};

struct PFMatchmakingTicketCompletedStateChange : PFMatchmakingStateChange {
    HRESULT result;
    PFMatchmakingTicketHandle ticket;
    void* asyncContext;
};

struct PFMatchmakingTicketConfiguration {
    uint32_t timeoutInSeconds;
    const char* queueName;
    uint32_t membersToMatchWithCount;
    const PFEntityKey* membersToMatchWith;
};

struct PFMatchmakingMatchMember {
    PFEntityKey entityKey;
    const char* teamId;
    const char* attributes;
};

struct PFMatchmakingMatchDetails {
    const char* matchId;
    const PFMatchmakingMatchMember* members;
    uint32_t memberCount;
    const char* const* regionPreferences;
    uint32_t regionPreferenceCount;
    const char* lobbyArrangementString;
    const void* serverDetails;
};

// PlayFab Party 1.10.27
using PartyBool = uint8_t;
using PartyError = uint32_t;
using PartyString = const char*;
static constexpr PartyError kPartyErrorSuccess = 0;

using PARTY_HANDLE = struct PARTY_HANDLE_T*;
using PARTY_LOCAL_USER_HANDLE = struct PARTY_LOCAL_USER_HANDLE_T*;
using PARTY_DEVICE_HANDLE = struct PARTY_DEVICE_HANDLE_T*;
using PARTY_NETWORK_HANDLE = struct PARTY_NETWORK_HANDLE_T*;
using PARTY_ENDPOINT_HANDLE = struct PARTY_ENDPOINT_HANDLE_T*;
using PARTY_CHAT_CONTROL_HANDLE = struct PARTY_CHAT_CONTROL_HANDLE_T*;
using PARTY_INVITATION_HANDLE = struct PARTY_INVITATION_HANDLE_T*;
using PARTY_TEXT_TO_SPEECH_PROFILE_HANDLE = struct PARTY_TEXT_TO_SPEECH_PROFILE_HANDLE_T*;

static constexpr uint32_t kPartyOpaqueConnInfoSize = 300;
static constexpr uint32_t kPartyNetIdLen = 36;
static constexpr uint32_t kPartyRegionNameLen = 19;
static constexpr uint32_t kPartySerializedDescriptorLen = 448;
static constexpr uint32_t kPartyMaxInviteIdLen = 127;

enum PARTY_STATE_CHANGE_TYPE : uint32_t {
    PARTY_SC_REGIONS_CHANGED = 0,
    PARTY_SC_DESTROY_LOCAL_USER_COMPLETED = 1,
    PARTY_SC_CREATE_NEW_NETWORK_COMPLETED = 2,
    PARTY_SC_CONNECT_TO_NETWORK_COMPLETED = 3,
    PARTY_SC_AUTHENTICATE_LOCAL_USER_COMPLETED = 4,
    PARTY_SC_NETWORK_CONFIGURATION_MADE_AVAILABLE = 5,
    PARTY_SC_NETWORK_DESCRIPTOR_CHANGED = 6,
    PARTY_SC_CREATE_ENDPOINT_COMPLETED = 10,
    PARTY_SC_ENDPOINT_CREATED = 12,
    PARTY_SC_ENDPOINT_DESTROYED = 13,
    PARTY_SC_REMOTE_DEVICE_CREATED = 14,
    PARTY_SC_REMOTE_DEVICE_DESTROYED = 15,
    PARTY_SC_REMOTE_DEVICE_JOINED_NETWORK = 16,
    PARTY_SC_REMOTE_DEVICE_LEFT_NETWORK = 17,
    PARTY_SC_LEAVE_NETWORK_COMPLETED = 19,
    PARTY_SC_NETWORK_DESTROYED = 20,
    PARTY_SC_ENDPOINT_MESSAGE_RECEIVED = 21,
    PARTY_SC_DATA_BUFFERS_RETURNED = 22,
    PARTY_SC_CREATE_CHAT_CONTROL_COMPLETED = 31,
    PARTY_SC_DESTROY_CHAT_CONTROL_COMPLETED = 32,
    PARTY_SC_CHAT_CONTROL_CREATED = 33,
    PARTY_SC_CHAT_CONTROL_DESTROYED = 34,
    PARTY_SC_SET_CHAT_AUDIO_INPUT_COMPLETED = 38,
    PARTY_SC_SET_CHAT_AUDIO_OUTPUT_COMPLETED = 39,
    PARTY_SC_SET_TEXT_TO_SPEECH_PROFILE_COMPLETED = 42,
    PARTY_SC_CONNECT_CHAT_CONTROL_COMPLETED = 48,
    PARTY_SC_POPULATE_TTS_PROFILES_COMPLETED = 50,
    PARTY_SC_CREATE_INVITATION_COMPLETED = 51,
    PARTY_SC_REVOKE_INVITATION_COMPLETED = 52,
    PARTY_SC_INVITATION_CREATED = 53,
    PARTY_SC_SET_TRANSCRIPTION_OPTIONS_COMPLETED = 56,
    PARTY_SC_SET_TEXT_CHAT_OPTIONS_COMPLETED = 57,
};

struct PARTY_NETWORK_DESCRIPTOR {
    char networkIdentifier[kPartyNetIdLen + 1];
    char regionName[kPartyRegionNameLen + 1];
    uint8_t opaqueConnectionInformation[kPartyOpaqueConnInfoSize];
};

struct PARTY_NETWORK_CONFIGURATION {
    uint32_t maxUserCount;
    uint32_t maxDeviceCount;
    uint32_t maxUsersPerDeviceCount;
    uint32_t maxDevicesPerUserCount;
    uint32_t maxEndpointsPerDeviceCount;
    uint32_t directPeerConnectivityOptions;
};

struct PARTY_REGION {
    char regionName[kPartyRegionNameLen + 1];
    uint32_t roundTripLatencyInMilliseconds;
};

struct PARTY_INVITATION_CONFIGURATION {
    PartyString identifier;
    uint32_t revocability;
    uint32_t entityIdCount;
    const PartyString* entityIds;
};

struct PARTY_DATA_BUFFER {
    const void* buffer;
    uint32_t bufferByteCount;
};

struct PARTY_STATE_CHANGE {
    uint32_t stateChangeType;
};

struct PARTY_REGIONS_CHANGED_STATE_CHANGE {
    PARTY_STATE_CHANGE stateChange;
    uint32_t result;
    PartyError errorDetail;
};

struct PARTY_CREATE_NEW_NETWORK_COMPLETED_STATE_CHANGE {
    PARTY_STATE_CHANGE stateChange;
    uint32_t result;
    PartyError errorDetail;
    PARTY_LOCAL_USER_HANDLE localUser;
    PARTY_NETWORK_CONFIGURATION networkConfiguration;
    uint32_t regionCount;
    const PARTY_REGION* regions;
    void* asyncIdentifier;
    PARTY_NETWORK_DESCRIPTOR networkDescriptor;
    PartyString appliedInitialInvitationIdentifier;
};

struct PARTY_CONNECT_TO_NETWORK_COMPLETED_STATE_CHANGE {
    PARTY_STATE_CHANGE stateChange;
    uint32_t result;
    PartyError errorDetail;
    PARTY_NETWORK_DESCRIPTOR networkDescriptor;
    void* asyncIdentifier;
    PARTY_NETWORK_HANDLE network;
};

struct PARTY_AUTHENTICATE_LOCAL_USER_COMPLETED_STATE_CHANGE {
    PARTY_STATE_CHANGE stateChange;
    uint32_t result;
    PartyError errorDetail;
    PARTY_NETWORK_HANDLE network;
    PARTY_LOCAL_USER_HANDLE localUser;
    PartyString invitationIdentifier;
    void* asyncIdentifier;
};

struct PARTY_NETWORK_CONFIGURATION_MADE_AVAILABLE_STATE_CHANGE {
    PARTY_STATE_CHANGE stateChange;
    PARTY_NETWORK_HANDLE network;
    PARTY_NETWORK_CONFIGURATION* networkConfiguration;
};

struct PARTY_DESTROY_LOCAL_USER_COMPLETED_STATE_CHANGE {
    PARTY_STATE_CHANGE stateChange;
    uint32_t result;
    PartyError errorDetail;
    PARTY_LOCAL_USER_HANDLE localUser;
    void* asyncIdentifier;
};

struct PARTY_CREATE_ENDPOINT_COMPLETED_STATE_CHANGE {
    PARTY_STATE_CHANGE stateChange;
    uint32_t result;
    PartyError errorDetail;
    PARTY_NETWORK_HANDLE network;
    PARTY_LOCAL_USER_HANDLE localUser;
    void* asyncIdentifier;
    PARTY_ENDPOINT_HANDLE localEndpoint;
};

struct PARTY_ENDPOINT_CREATED_STATE_CHANGE {
    PARTY_STATE_CHANGE stateChange;
    PARTY_NETWORK_HANDLE network;
    PARTY_ENDPOINT_HANDLE endpoint;
};

struct PARTY_ENDPOINT_DESTROYED_STATE_CHANGE {
    PARTY_STATE_CHANGE stateChange;
    PARTY_NETWORK_HANDLE network;
    PARTY_ENDPOINT_HANDLE endpoint;
    uint32_t reason;
    PartyError errorDetail;
};

struct PARTY_REMOTE_DEVICE_CREATED_STATE_CHANGE {
    PARTY_STATE_CHANGE stateChange;
    PARTY_DEVICE_HANDLE device;
};

struct PARTY_REMOTE_DEVICE_DESTROYED_STATE_CHANGE {
    PARTY_STATE_CHANGE stateChange;
    PARTY_DEVICE_HANDLE device;
};

struct PARTY_REMOTE_DEVICE_JOINED_NETWORK_STATE_CHANGE {
    PARTY_STATE_CHANGE stateChange;
    PARTY_DEVICE_HANDLE device;
    PARTY_NETWORK_HANDLE network;
};

struct PARTY_REMOTE_DEVICE_LEFT_NETWORK_STATE_CHANGE {
    PARTY_STATE_CHANGE stateChange;
    uint32_t reason;
    PartyError errorDetail;
    PARTY_DEVICE_HANDLE device;
    PARTY_NETWORK_HANDLE network;
};

struct PARTY_LEAVE_NETWORK_COMPLETED_STATE_CHANGE {
    PARTY_STATE_CHANGE stateChange;
    uint32_t result;
    PartyError errorDetail;
    PARTY_NETWORK_HANDLE network;
    void* asyncIdentifier;
};

struct PARTY_NETWORK_DESTROYED_STATE_CHANGE {
    PARTY_STATE_CHANGE stateChange;
    uint32_t reason;
    PartyError errorDetail;
    PARTY_NETWORK_HANDLE network;
};

struct PARTY_ENDPOINT_MESSAGE_RECEIVED_STATE_CHANGE {
    PARTY_STATE_CHANGE stateChange;
    PARTY_NETWORK_HANDLE network;
    PARTY_ENDPOINT_HANDLE senderEndpoint;
    uint32_t receiverEndpointCount;
    PARTY_ENDPOINT_HANDLE* receiverEndpoints;
    uint32_t options;
    uint32_t messageSize;
    const void* messageBuffer;
};

struct PARTY_DATA_BUFFERS_RETURNED_STATE_CHANGE {
    PARTY_STATE_CHANGE stateChange;
    PARTY_NETWORK_HANDLE network;
    PARTY_ENDPOINT_HANDLE localSenderEndpoint;
    uint32_t dataBufferCount;
    const PARTY_DATA_BUFFER* dataBuffers;
    void* messageIdentifier;
};

struct PARTY_CREATE_CHAT_CONTROL_COMPLETED_STATE_CHANGE {
    PARTY_STATE_CHANGE stateChange;
    uint32_t result;
    PartyError errorDetail;
    PARTY_DEVICE_HANDLE localDevice;
    PARTY_LOCAL_USER_HANDLE localUser;
    PartyString languageCode;
    void* asyncIdentifier;
    PARTY_CHAT_CONTROL_HANDLE localChatControl;
};

struct PARTY_DESTROY_CHAT_CONTROL_COMPLETED_STATE_CHANGE {
    PARTY_STATE_CHANGE stateChange;
    uint32_t result;
    PartyError errorDetail;
    PARTY_DEVICE_HANDLE localDevice;
    PARTY_CHAT_CONTROL_HANDLE localChatControl;
    void* asyncIdentifier;
};

struct PARTY_CHAT_CONTROL_CREATED_STATE_CHANGE {
    PARTY_STATE_CHANGE stateChange;
    PARTY_CHAT_CONTROL_HANDLE chatControl;
};

struct PARTY_CONNECT_CHAT_CONTROL_COMPLETED_STATE_CHANGE {
    PARTY_STATE_CHANGE stateChange;
    uint32_t result;
    PartyError errorDetail;
    PARTY_NETWORK_HANDLE network;
    PARTY_CHAT_CONTROL_HANDLE localChatControl;
    void* asyncIdentifier;
};

struct PARTY_SET_CHAT_AUDIO_COMPLETED_STATE_CHANGE {
    PARTY_STATE_CHANGE stateChange;
    uint32_t result;
    PartyError errorDetail;
    PARTY_CHAT_CONTROL_HANDLE localChatControl;
    uint32_t audioDeviceSelectionType;
    PartyString audioDeviceSelectionContext;
    void* asyncIdentifier;
};

struct PARTY_POPULATE_AVAILABLE_TTS_PROFILES_COMPLETED_STATE_CHANGE {
    PARTY_STATE_CHANGE stateChange;
    uint32_t result;
    PartyError errorDetail;
    PARTY_CHAT_CONTROL_HANDLE localChatControl;
    void* asyncIdentifier;
};

struct PARTY_SET_TEXT_TO_SPEECH_PROFILE_COMPLETED_STATE_CHANGE {
    PARTY_STATE_CHANGE stateChange;
    uint32_t result;
    PartyError errorDetail;
    PARTY_CHAT_CONTROL_HANDLE localChatControl;
    uint32_t type;
    PartyString profileIdentifier;
    void* asyncIdentifier;
};

struct PARTY_SET_TRANSCRIPTION_OPTIONS_COMPLETED_STATE_CHANGE {
    PARTY_STATE_CHANGE stateChange;
    uint32_t result;
    PartyError errorDetail;
    PARTY_CHAT_CONTROL_HANDLE localChatControl;
    uint32_t options;
    void* asyncIdentifier;
};

struct PARTY_SET_TEXT_CHAT_OPTIONS_COMPLETED_STATE_CHANGE {
    PARTY_STATE_CHANGE stateChange;
    uint32_t result;
    PartyError errorDetail;
    PARTY_CHAT_CONTROL_HANDLE localChatControl;
    uint32_t options;
    void* asyncIdentifier;
};

struct PARTY_CREATE_INVITATION_COMPLETED_STATE_CHANGE {
    PARTY_STATE_CHANGE stateChange;
    uint32_t result;
    PartyError errorDetail;
    PARTY_NETWORK_HANDLE network;
    PARTY_LOCAL_USER_HANDLE localUser;
    void* asyncIdentifier;
    PARTY_INVITATION_HANDLE invitation;
};

struct PARTY_INVITATION_CREATED_STATE_CHANGE {
    PARTY_STATE_CHANGE stateChange;
    PARTY_NETWORK_HANDLE network;
    PARTY_INVITATION_HANDLE invitation;
};

} // extern "C"

#pragma pack(pop)
