// ReFix EOS v3 - EOS_RTC_*, EOS_RTCAudio_*, EOS_RTCAdmin_*, EOS_RTCData_*, and EOS_Lobby_*RTC* local stubs.
#include "../core/refix_common.h"
#include "../sdk/eos_rtc_admin.h"
#include "../sdk/eos_rtc_data.h"
#include "../core/refix_log.h"
#include "../core/eos_platform.h"
#include "../core/eos_dispatch.h"
#include "../net/lobby_directory.h"
#include "../eos_module.h"

#include <mutex>
#include <set>

using namespace refix;

namespace {

std::mutex g_rtcMutex;
std::set<std::string> g_leftLobbyRtc;

template <typename CallbackFn, typename MakeInfo>
void PostRtcCompletion(CallbackFn delegate, MakeInfo makeInfo) {
    if (!delegate) return;
    Dispatcher::Get().Post([delegate, makeInfo]() {
        auto info = makeInfo();
        delegate(&info);
    });
}

std::string SafeStr(const char* s) { return s ? std::string(s) : std::string(); }

} // namespace

// ---------------------------------------------------------------------------
// Lobby RTC integration
// ---------------------------------------------------------------------------
EOS_DECLARE_FUNC(EOS_EResult) EOS_Lobby_GetRTCRoomName(
    EOS_HLobby, const EOS_Lobby_GetRTCRoomNameOptions* Options,
    char* OutBuffer, uint32_t* InOutBufferLength) {
    if (!Options || !Options->LobbyId || !InOutBufferLength) return ER::EOS_InvalidParameters;
    LobbyRecord rec;
    if (!LobbyDirectory::Get().Get(Options->LobbyId, rec)) return ER::EOS_NotFound;
    if (!rec.RtcRoomEnabled) return ER::EOS_Disabled;
    const std::string name = std::string("rtc_") + Options->LobbyId;
    const uint32_t needed = (uint32_t)name.size() + 1;
    if (!OutBuffer || *InOutBufferLength < needed) {
        *InOutBufferLength = needed;
        return ER::EOS_LimitExceeded;
    }
    std::memcpy(OutBuffer, name.c_str(), needed);
    *InOutBufferLength = needed;
    return ER::EOS_Success;
}

EOS_DECLARE_FUNC(EOS_EResult) EOS_Lobby_IsRTCRoomConnected(
    EOS_HLobby, const EOS_Lobby_IsRTCRoomConnectedOptions* Options,
    EOS_Bool* bOutIsConnected) {
    if (!Options || !Options->LobbyId || !bOutIsConnected) return ER::EOS_InvalidParameters;
    LobbyRecord rec;
    if (!LobbyDirectory::Get().Get(Options->LobbyId, rec)) return ER::EOS_NotFound;
    if (!rec.RtcRoomEnabled) return ER::EOS_Disabled;
    std::lock_guard<std::mutex> lock(g_rtcMutex);
    *bOutIsConnected = g_leftLobbyRtc.count(Options->LobbyId) ? EOS_FALSE : EOS_TRUE;
    return ER::EOS_Success;
}

EOS_DECLARE_FUNC(void) EOS_Lobby_JoinRTCRoom(
    EOS_HLobby, const EOS_Lobby_JoinRTCRoomOptions* Options,
    void* ClientData, const EOS_Lobby_OnJoinRTCRoomCallback CompletionDelegate) {
    std::string lobbyId = (Options && Options->LobbyId) ? Options->LobbyId : "";
    EOS_ProductUserId local = Options ? Options->LocalUserId : nullptr;
    ER result = lobbyId.empty() ? ER::EOS_InvalidParameters : ER::EOS_Success;
    if (result == ER::EOS_Success) {
        LobbyRecord rec;
        if (!LobbyDirectory::Get().Get(lobbyId, rec)) result = ER::EOS_NotFound;
        else if (!rec.RtcRoomEnabled) result = ER::EOS_Disabled;
        else {
            std::lock_guard<std::mutex> lock(g_rtcMutex);
            g_leftLobbyRtc.erase(lobbyId);
        }
    }
    PostRtcCompletion(CompletionDelegate, [result, ClientData, lobbyId]() {
        EOS_Lobby_JoinRTCRoomCallbackInfo info{};
        info.ResultCode = result;
        info.ClientData = ClientData;
        info.LobbyId    = lobbyId.c_str();
        return info;
    });
    if (result == ER::EOS_Success) {
        Dispatcher::Get().Broadcast<EOS_Lobby_RTCRoomConnectionChangedCallbackInfo>(
            NotifyKind::LobbyRtcRoomConnectionChanged, [lobbyId, local](void* cd) {
                EOS_Lobby_RTCRoomConnectionChangedCallbackInfo info{};
                info.ClientData       = cd;
                info.LobbyId          = lobbyId.c_str();
                info.LocalUserId      = local;
                info.bIsConnected     = EOS_TRUE;
                info.DisconnectReason = ER::EOS_Success;
                return info;
            });
    }
}

EOS_DECLARE_FUNC(void) EOS_Lobby_LeaveRTCRoom(
    EOS_HLobby, const EOS_Lobby_LeaveRTCRoomOptions* Options,
    void* ClientData, const EOS_Lobby_OnLeaveRTCRoomCallback CompletionDelegate) {
    std::string lobbyId = (Options && Options->LobbyId) ? Options->LobbyId : "";
    EOS_ProductUserId local = Options ? Options->LocalUserId : nullptr;
    ER result = lobbyId.empty() ? ER::EOS_InvalidParameters : ER::EOS_Success;
    if (result == ER::EOS_Success) {
        std::lock_guard<std::mutex> lock(g_rtcMutex);
        g_leftLobbyRtc.insert(lobbyId);
    }
    PostRtcCompletion(CompletionDelegate, [result, ClientData, lobbyId]() {
        EOS_Lobby_LeaveRTCRoomCallbackInfo info{};
        info.ResultCode = result;
        info.ClientData = ClientData;
        info.LobbyId    = lobbyId.c_str();
        return info;
    });
    if (result == ER::EOS_Success) {
        Dispatcher::Get().Broadcast<EOS_Lobby_RTCRoomConnectionChangedCallbackInfo>(
            NotifyKind::LobbyRtcRoomConnectionChanged, [lobbyId, local](void* cd) {
                EOS_Lobby_RTCRoomConnectionChangedCallbackInfo info{};
                info.ClientData       = cd;
                info.LobbyId          = lobbyId.c_str();
                info.LocalUserId      = local;
                info.bIsConnected     = EOS_FALSE;
                info.DisconnectReason = ER::EOS_Success;
                return info;
            });
    }
}

EOS_DECLARE_FUNC(EOS_NotificationId) EOS_Lobby_AddNotifyRTCRoomConnectionChanged(
    EOS_HLobby, const EOS_Lobby_AddNotifyRTCRoomConnectionChangedOptions*,
    void* ClientData, const EOS_Lobby_OnRTCRoomConnectionChangedCallback NotificationFn) {
    return Dispatcher::Get().Register(NotifyKind::LobbyRtcRoomConnectionChanged, (void*)NotificationFn, ClientData);
}

EOS_DECLARE_FUNC(void) EOS_Lobby_RemoveNotifyRTCRoomConnectionChanged(EOS_HLobby, EOS_NotificationId InId) {
    Dispatcher::Get().Unregister(InId);
}

// ---------------------------------------------------------------------------
// EOS_RTC
// ---------------------------------------------------------------------------
EOS_DECLARE_FUNC(EOS_HRTCData) EOS_RTC_GetDataInterface(EOS_HRTC) {
    PlatformImpl* p = CurrentPlatform();
    return p ? (EOS_HRTCData)&p->RTCData : nullptr;
}

EOS_DECLARE_FUNC(void) EOS_RTC_JoinRoom(
    EOS_HRTC, const EOS_RTC_JoinRoomOptions* Options,
    void* ClientData, const EOS_RTC_OnJoinRoomCallback CompletionDelegate) {
    const ER result = Options ? ER::EOS_Success : ER::EOS_InvalidParameters;
    EOS_ProductUserId local = Options ? Options->LocalUserId : nullptr;
    std::string room = Options ? SafeStr(Options->RoomName) : "";
    PostRtcCompletion(CompletionDelegate, [result, ClientData, local, room]() {
        EOS_RTC_JoinRoomCallbackInfo info{};
        info.ResultCode       = result;
        info.ClientData       = ClientData;
        info.LocalUserId      = local;
        info.RoomName         = room.c_str();
        info.RoomOptionsCount = 0;
        info.RoomOptions      = nullptr;
        return info;
    });
}

EOS_DECLARE_FUNC(void) EOS_RTC_LeaveRoom(
    EOS_HRTC, const EOS_RTC_LeaveRoomOptions* Options,
    void* ClientData, const EOS_RTC_OnLeaveRoomCallback CompletionDelegate) {
    const ER result = Options ? ER::EOS_Success : ER::EOS_InvalidParameters;
    EOS_ProductUserId local = Options ? Options->LocalUserId : nullptr;
    std::string room = Options ? SafeStr(Options->RoomName) : "";
    PostRtcCompletion(CompletionDelegate, [result, ClientData, local, room]() {
        EOS_RTC_LeaveRoomCallbackInfo info{};
        info.ResultCode  = result;
        info.ClientData  = ClientData;
        info.LocalUserId = local;
        info.RoomName    = room.c_str();
        return info;
    });
}

EOS_DECLARE_FUNC(void) EOS_RTC_BlockParticipant(
    EOS_HRTC, const EOS_RTC_BlockParticipantOptions* Options,
    void* ClientData, const EOS_RTC_OnBlockParticipantCallback CompletionDelegate) {
    const ER result = Options ? ER::EOS_Success : ER::EOS_InvalidParameters;
    EOS_ProductUserId local = Options ? Options->LocalUserId : nullptr;
    EOS_ProductUserId target = Options ? Options->ParticipantId : nullptr;
    EOS_Bool blocked = Options ? Options->bBlocked : EOS_FALSE;
    std::string room = Options ? SafeStr(Options->RoomName) : "";
    PostRtcCompletion(CompletionDelegate, [result, ClientData, local, room, target, blocked]() {
        EOS_RTC_BlockParticipantCallbackInfo info{};
        info.ResultCode    = result;
        info.ClientData    = ClientData;
        info.LocalUserId   = local;
        info.RoomName      = room.c_str();
        info.ParticipantId = target;
        info.bBlocked      = blocked;
        return info;
    });
}

EOS_DECLARE_FUNC(EOS_NotificationId) EOS_RTC_AddNotifyDisconnected(
    EOS_HRTC, const EOS_RTC_AddNotifyDisconnectedOptions*,
    void* ClientData, const EOS_RTC_OnDisconnectedCallback CompletionDelegate) {
    return Dispatcher::Get().Register(NotifyKind::Count, (void*)CompletionDelegate, ClientData);
}

EOS_DECLARE_FUNC(void) EOS_RTC_RemoveNotifyDisconnected(EOS_HRTC, EOS_NotificationId NotificationId) {
    Dispatcher::Get().Unregister(NotificationId);
}

EOS_DECLARE_FUNC(EOS_NotificationId) EOS_RTC_AddNotifyParticipantStatusChanged(
    EOS_HRTC, const EOS_RTC_AddNotifyParticipantStatusChangedOptions*,
    void* ClientData, const EOS_RTC_OnParticipantStatusChangedCallback CompletionDelegate) {
    return Dispatcher::Get().Register(NotifyKind::Count, (void*)CompletionDelegate, ClientData);
}

EOS_DECLARE_FUNC(void) EOS_RTC_RemoveNotifyParticipantStatusChanged(EOS_HRTC, EOS_NotificationId NotificationId) {
    Dispatcher::Get().Unregister(NotificationId);
}

EOS_DECLARE_FUNC(EOS_NotificationId) EOS_RTC_AddNotifyRoomBeforeJoin(
    EOS_HRTC, const EOS_RTC_AddNotifyRoomBeforeJoinOptions*,
    void* ClientData, const EOS_RTC_OnRoomBeforeJoinCallback CompletionDelegate) {
    return Dispatcher::Get().Register(NotifyKind::Count, (void*)CompletionDelegate, ClientData);
}

EOS_DECLARE_FUNC(void) EOS_RTC_RemoveNotifyRoomBeforeJoin(EOS_HRTC, EOS_NotificationId NotificationId) {
    Dispatcher::Get().Unregister(NotificationId);
}

EOS_DECLARE_FUNC(EOS_NotificationId) EOS_RTC_AddNotifyRoomStatisticsUpdated(
    EOS_HRTC, const EOS_RTC_AddNotifyRoomStatisticsUpdatedOptions*,
    void* ClientData, const EOS_RTC_OnRoomStatisticsUpdatedCallback CompletionDelegate) {
    return Dispatcher::Get().Register(NotifyKind::Count, (void*)CompletionDelegate, ClientData);
}

EOS_DECLARE_FUNC(void) EOS_RTC_RemoveNotifyRoomStatisticsUpdated(EOS_HRTC, EOS_NotificationId NotificationId) {
    Dispatcher::Get().Unregister(NotificationId);
}

EOS_DECLARE_FUNC(EOS_EResult) EOS_RTC_SetSetting(EOS_HRTC, const EOS_RTC_SetSettingOptions* Options) {
    return Options ? ER::EOS_Success : ER::EOS_InvalidParameters;
}

EOS_DECLARE_FUNC(EOS_EResult) EOS_RTC_SetRoomSetting(EOS_HRTC, const EOS_RTC_SetRoomSettingOptions* Options) {
    return Options ? ER::EOS_Success : ER::EOS_InvalidParameters;
}

// ---------------------------------------------------------------------------
// EOS_RTCAudio
// ---------------------------------------------------------------------------
EOS_DECLARE_FUNC(EOS_EResult) EOS_RTCAudio_SendAudio(EOS_HRTCAudio, const EOS_RTCAudio_SendAudioOptions* Options) {
    return Options ? ER::EOS_Success : ER::EOS_InvalidParameters;
}

EOS_DECLARE_FUNC(void) EOS_RTCAudio_UpdateSending(
    EOS_HRTCAudio, const EOS_RTCAudio_UpdateSendingOptions* Options,
    void* ClientData, const EOS_RTCAudio_OnUpdateSendingCallback CompletionDelegate) {
    const ER result = Options ? ER::EOS_Success : ER::EOS_InvalidParameters;
    EOS_ProductUserId local = Options ? Options->LocalUserId : nullptr;
    EOS_ERTCAudioStatus status = Options ? Options->AudioStatus : EOS_ERTCAudioStatus::EOS_RTCAS_Enabled;
    std::string room = Options ? SafeStr(Options->RoomName) : "";
    PostRtcCompletion(CompletionDelegate, [result, ClientData, local, room, status]() {
        EOS_RTCAudio_UpdateSendingCallbackInfo info{};
        info.ResultCode  = result;
        info.ClientData  = ClientData;
        info.LocalUserId = local;
        info.RoomName    = room.c_str();
        info.AudioStatus = status;
        return info;
    });
}

EOS_DECLARE_FUNC(void) EOS_RTCAudio_UpdateReceiving(
    EOS_HRTCAudio, const EOS_RTCAudio_UpdateReceivingOptions* Options,
    void* ClientData, const EOS_RTCAudio_OnUpdateReceivingCallback CompletionDelegate) {
    const ER result = Options ? ER::EOS_Success : ER::EOS_InvalidParameters;
    EOS_ProductUserId local = Options ? Options->LocalUserId : nullptr;
    EOS_ProductUserId participant = Options ? Options->ParticipantId : nullptr;
    EOS_Bool enabled = Options ? Options->bAudioEnabled : EOS_TRUE;
    std::string room = Options ? SafeStr(Options->RoomName) : "";
    PostRtcCompletion(CompletionDelegate, [result, ClientData, local, room, participant, enabled]() {
        EOS_RTCAudio_UpdateReceivingCallbackInfo info{};
        info.ResultCode    = result;
        info.ClientData    = ClientData;
        info.LocalUserId   = local;
        info.RoomName      = room.c_str();
        info.ParticipantId = participant;
        info.bAudioEnabled = enabled;
        return info;
    });
}

EOS_DECLARE_FUNC(void) EOS_RTCAudio_UpdateSendingVolume(
    EOS_HRTCAudio, const EOS_RTCAudio_UpdateSendingVolumeOptions* Options,
    void* ClientData, const EOS_RTCAudio_OnUpdateSendingVolumeCallback CompletionDelegate) {
    const ER result = Options ? ER::EOS_Success : ER::EOS_InvalidParameters;
    EOS_ProductUserId local = Options ? Options->LocalUserId : nullptr;
    float vol = Options ? Options->Volume : 50.0f;
    std::string room = Options ? SafeStr(Options->RoomName) : "";
    PostRtcCompletion(CompletionDelegate, [result, ClientData, local, room, vol]() {
        EOS_RTCAudio_UpdateSendingVolumeCallbackInfo info{};
        info.ResultCode  = result;
        info.ClientData  = ClientData;
        info.LocalUserId = local;
        info.RoomName    = room.c_str();
        info.Volume      = vol;
        return info;
    });
}

EOS_DECLARE_FUNC(void) EOS_RTCAudio_UpdateReceivingVolume(
    EOS_HRTCAudio, const EOS_RTCAudio_UpdateReceivingVolumeOptions* Options,
    void* ClientData, const EOS_RTCAudio_OnUpdateReceivingVolumeCallback CompletionDelegate) {
    const ER result = Options ? ER::EOS_Success : ER::EOS_InvalidParameters;
    EOS_ProductUserId local = Options ? Options->LocalUserId : nullptr;
    float vol = Options ? Options->Volume : 50.0f;
    std::string room = Options ? SafeStr(Options->RoomName) : "";
    PostRtcCompletion(CompletionDelegate, [result, ClientData, local, room, vol]() {
        EOS_RTCAudio_UpdateReceivingVolumeCallbackInfo info{};
        info.ResultCode  = result;
        info.ClientData  = ClientData;
        info.LocalUserId = local;
        info.RoomName    = room.c_str();
        info.Volume      = vol;
        return info;
    });
}

EOS_DECLARE_FUNC(void) EOS_RTCAudio_UpdateParticipantVolume(
    EOS_HRTCAudio, const EOS_RTCAudio_UpdateParticipantVolumeOptions* Options,
    void* ClientData, const EOS_RTCAudio_OnUpdateParticipantVolumeCallback CompletionDelegate) {
    const ER result = Options ? ER::EOS_Success : ER::EOS_InvalidParameters;
    EOS_ProductUserId local = Options ? Options->LocalUserId : nullptr;
    EOS_ProductUserId participant = Options ? Options->ParticipantId : nullptr;
    float vol = Options ? Options->Volume : 50.0f;
    std::string room = Options ? SafeStr(Options->RoomName) : "";
    PostRtcCompletion(CompletionDelegate, [result, ClientData, local, room, participant, vol]() {
        EOS_RTCAudio_UpdateParticipantVolumeCallbackInfo info{};
        info.ResultCode    = result;
        info.ClientData    = ClientData;
        info.LocalUserId   = local;
        info.RoomName      = room.c_str();
        info.ParticipantId = participant;
        info.Volume        = vol;
        return info;
    });
}

EOS_DECLARE_FUNC(EOS_NotificationId) EOS_RTCAudio_AddNotifyParticipantUpdated(
    EOS_HRTCAudio, const EOS_RTCAudio_AddNotifyParticipantUpdatedOptions*,
    void* ClientData, const EOS_RTCAudio_OnParticipantUpdatedCallback CompletionDelegate) {
    return Dispatcher::Get().Register(NotifyKind::Count, (void*)CompletionDelegate, ClientData);
}

EOS_DECLARE_FUNC(void) EOS_RTCAudio_RemoveNotifyParticipantUpdated(EOS_HRTCAudio, EOS_NotificationId NotificationId) {
    Dispatcher::Get().Unregister(NotificationId);
}

EOS_DECLARE_FUNC(EOS_NotificationId) EOS_RTCAudio_AddNotifyAudioDevicesChanged(
    EOS_HRTCAudio, const EOS_RTCAudio_AddNotifyAudioDevicesChangedOptions*,
    void* ClientData, const EOS_RTCAudio_OnAudioDevicesChangedCallback CompletionDelegate) {
    return Dispatcher::Get().Register(NotifyKind::Count, (void*)CompletionDelegate, ClientData);
}

EOS_DECLARE_FUNC(void) EOS_RTCAudio_RemoveNotifyAudioDevicesChanged(EOS_HRTCAudio, EOS_NotificationId NotificationId) {
    Dispatcher::Get().Unregister(NotificationId);
}

EOS_DECLARE_FUNC(EOS_NotificationId) EOS_RTCAudio_AddNotifyAudioInputState(
    EOS_HRTCAudio, const EOS_RTCAudio_AddNotifyAudioInputStateOptions*,
    void* ClientData, const EOS_RTCAudio_OnAudioInputStateCallback CompletionDelegate) {
    return Dispatcher::Get().Register(NotifyKind::Count, (void*)CompletionDelegate, ClientData);
}

EOS_DECLARE_FUNC(void) EOS_RTCAudio_RemoveNotifyAudioInputState(EOS_HRTCAudio, EOS_NotificationId NotificationId) {
    Dispatcher::Get().Unregister(NotificationId);
}

EOS_DECLARE_FUNC(EOS_NotificationId) EOS_RTCAudio_AddNotifyAudioOutputState(
    EOS_HRTCAudio, const EOS_RTCAudio_AddNotifyAudioOutputStateOptions*,
    void* ClientData, const EOS_RTCAudio_OnAudioOutputStateCallback CompletionDelegate) {
    return Dispatcher::Get().Register(NotifyKind::Count, (void*)CompletionDelegate, ClientData);
}

EOS_DECLARE_FUNC(void) EOS_RTCAudio_RemoveNotifyAudioOutputState(EOS_HRTCAudio, EOS_NotificationId NotificationId) {
    Dispatcher::Get().Unregister(NotificationId);
}

EOS_DECLARE_FUNC(EOS_NotificationId) EOS_RTCAudio_AddNotifyAudioBeforeSend(
    EOS_HRTCAudio, const EOS_RTCAudio_AddNotifyAudioBeforeSendOptions*,
    void* ClientData, const EOS_RTCAudio_OnAudioBeforeSendCallback CompletionDelegate) {
    return Dispatcher::Get().Register(NotifyKind::Count, (void*)CompletionDelegate, ClientData);
}

EOS_DECLARE_FUNC(void) EOS_RTCAudio_RemoveNotifyAudioBeforeSend(EOS_HRTCAudio, EOS_NotificationId NotificationId) {
    Dispatcher::Get().Unregister(NotificationId);
}

EOS_DECLARE_FUNC(EOS_NotificationId) EOS_RTCAudio_AddNotifyAudioBeforeRender(
    EOS_HRTCAudio, const EOS_RTCAudio_AddNotifyAudioBeforeRenderOptions*,
    void* ClientData, const EOS_RTCAudio_OnAudioBeforeRenderCallback CompletionDelegate) {
    return Dispatcher::Get().Register(NotifyKind::Count, (void*)CompletionDelegate, ClientData);
}

EOS_DECLARE_FUNC(void) EOS_RTCAudio_RemoveNotifyAudioBeforeRender(EOS_HRTCAudio, EOS_NotificationId NotificationId) {
    Dispatcher::Get().Unregister(NotificationId);
}

EOS_DECLARE_FUNC(void) EOS_RTCAudio_RegisterPlatformUser(
    EOS_HRTCAudio, const EOS_RTCAudio_RegisterPlatformUserOptions* Options,
    void* ClientData, const EOS_RTCAudio_OnRegisterPlatformUserCallback CompletionDelegate) {
    const ER result = Options ? ER::EOS_Success : ER::EOS_InvalidParameters;
    std::string uid = Options ? SafeStr(Options->PlatformUserId) : "";
    PostRtcCompletion(CompletionDelegate, [result, ClientData, uid]() {
        EOS_RTCAudio_OnRegisterPlatformUserCallbackInfo info{};
        info.ResultCode     = result;
        info.ClientData     = ClientData;
        info.PlatformUserId = uid.c_str();
        return info;
    });
}

EOS_DECLARE_FUNC(void) EOS_RTCAudio_UnregisterPlatformUser(
    EOS_HRTCAudio, const EOS_RTCAudio_UnregisterPlatformUserOptions* Options,
    void* ClientData, const EOS_RTCAudio_OnUnregisterPlatformUserCallback CompletionDelegate) {
    const ER result = Options ? ER::EOS_Success : ER::EOS_InvalidParameters;
    std::string uid = Options ? SafeStr(Options->PlatformUserId) : "";
    PostRtcCompletion(CompletionDelegate, [result, ClientData, uid]() {
        EOS_RTCAudio_OnUnregisterPlatformUserCallbackInfo info{};
        info.ResultCode     = result;
        info.ClientData     = ClientData;
        info.PlatformUserId = uid.c_str();
        return info;
    });
}

EOS_DECLARE_FUNC(void) EOS_RTCAudio_QueryInputDevicesInformation(
    EOS_HRTCAudio, const EOS_RTCAudio_QueryInputDevicesInformationOptions* Options,
    void* ClientData, const EOS_RTCAudio_OnQueryInputDevicesInformationCallback CompletionDelegate) {
    const ER result = Options ? ER::EOS_Success : ER::EOS_InvalidParameters;
    PostRtcCompletion(CompletionDelegate, [result, ClientData]() {
        EOS_RTCAudio_OnQueryInputDevicesInformationCallbackInfo info{};
        info.ResultCode = result;
        info.ClientData = ClientData;
        return info;
    });
}

EOS_DECLARE_FUNC(uint32_t) EOS_RTCAudio_GetInputDevicesCount(
    EOS_HRTCAudio, const EOS_RTCAudio_GetInputDevicesCountOptions*) {
    return 1u;
}

EOS_DECLARE_FUNC(EOS_EResult) EOS_RTCAudio_CopyInputDeviceInformationByIndex(
    EOS_HRTCAudio, const EOS_RTCAudio_CopyInputDeviceInformationByIndexOptions* Options,
    EOS_RTCAudio_InputDeviceInformation** OutInputDeviceInformation) {
    if (!Options || !OutInputDeviceInformation) return ER::EOS_InvalidParameters;
    *OutInputDeviceInformation = nullptr;
    if (Options->DeviceIndex != 0) return ER::EOS_NotFound;
    auto* dev = new EOS_RTCAudio_InputDeviceInformation{};
    dev->ApiVersion     = EOS_RTCAUDIO_INPUTDEVICEINFORMATION_API_LATEST;
    dev->bDefaultDevice = EOS_TRUE;
    dev->DeviceId       = "default_input";
    dev->DeviceName     = "Default Input";
    *OutInputDeviceInformation = dev;
    return ER::EOS_Success;
}

EOS_DECLARE_FUNC(void) EOS_RTCAudio_InputDeviceInformation_Release(EOS_RTCAudio_InputDeviceInformation* DeviceInformation) {
    delete DeviceInformation;
}

EOS_DECLARE_FUNC(void) EOS_RTCAudio_QueryOutputDevicesInformation(
    EOS_HRTCAudio, const EOS_RTCAudio_QueryOutputDevicesInformationOptions* Options,
    void* ClientData, const EOS_RTCAudio_OnQueryOutputDevicesInformationCallback CompletionDelegate) {
    const ER result = Options ? ER::EOS_Success : ER::EOS_InvalidParameters;
    PostRtcCompletion(CompletionDelegate, [result, ClientData]() {
        EOS_RTCAudio_OnQueryOutputDevicesInformationCallbackInfo info{};
        info.ResultCode = result;
        info.ClientData = ClientData;
        return info;
    });
}

EOS_DECLARE_FUNC(uint32_t) EOS_RTCAudio_GetOutputDevicesCount(
    EOS_HRTCAudio, const EOS_RTCAudio_GetOutputDevicesCountOptions*) {
    return 1u;
}

EOS_DECLARE_FUNC(EOS_EResult) EOS_RTCAudio_CopyOutputDeviceInformationByIndex(
    EOS_HRTCAudio, const EOS_RTCAudio_CopyOutputDeviceInformationByIndexOptions* Options,
    EOS_RTCAudio_OutputDeviceInformation** OutOutputDeviceInformation) {
    if (!Options || !OutOutputDeviceInformation) return ER::EOS_InvalidParameters;
    *OutOutputDeviceInformation = nullptr;
    if (Options->DeviceIndex != 0) return ER::EOS_NotFound;
    auto* dev = new EOS_RTCAudio_OutputDeviceInformation{};
    dev->ApiVersion     = EOS_RTCAUDIO_OUTPUTDEVICEINFORMATION_API_LATEST;
    dev->bDefaultDevice = EOS_TRUE;
    dev->DeviceId       = "default_output";
    dev->DeviceName     = "Default Output";
    *OutOutputDeviceInformation = dev;
    return ER::EOS_Success;
}

EOS_DECLARE_FUNC(void) EOS_RTCAudio_OutputDeviceInformation_Release(EOS_RTCAudio_OutputDeviceInformation* DeviceInformation) {
    delete DeviceInformation;
}

EOS_DECLARE_FUNC(void) EOS_RTCAudio_SetInputDeviceSettings(
    EOS_HRTCAudio, const EOS_RTCAudio_SetInputDeviceSettingsOptions* Options,
    void* ClientData, const EOS_RTCAudio_OnSetInputDeviceSettingsCallback CompletionDelegate) {
    const ER result = Options ? ER::EOS_Success : ER::EOS_InvalidParameters;
    std::string devId = (Options && Options->RealDeviceId) ? Options->RealDeviceId : "default_input";
    PostRtcCompletion(CompletionDelegate, [result, ClientData, devId]() {
        EOS_RTCAudio_OnSetInputDeviceSettingsCallbackInfo info{};
        info.ResultCode   = result;
        info.ClientData   = ClientData;
        info.RealDeviceId = devId.c_str();
        return info;
    });
}

EOS_DECLARE_FUNC(void) EOS_RTCAudio_SetOutputDeviceSettings(
    EOS_HRTCAudio, const EOS_RTCAudio_SetOutputDeviceSettingsOptions* Options,
    void* ClientData, const EOS_RTCAudio_OnSetOutputDeviceSettingsCallback CompletionDelegate) {
    const ER result = Options ? ER::EOS_Success : ER::EOS_InvalidParameters;
    std::string devId = (Options && Options->RealDeviceId) ? Options->RealDeviceId : "default_output";
    PostRtcCompletion(CompletionDelegate, [result, ClientData, devId]() {
        EOS_RTCAudio_OnSetOutputDeviceSettingsCallbackInfo info{};
        info.ResultCode   = result;
        info.ClientData   = ClientData;
        info.RealDeviceId = devId.c_str();
        return info;
    });
}

// Deprecated RTCAudio entry points
EOS_DECLARE_FUNC(EOS_EResult) EOS_RTCAudio_RegisterPlatformAudioUser(
    EOS_HRTCAudio, const EOS_RTCAudio_RegisterPlatformAudioUserOptions* Options) {
    return Options ? ER::EOS_Success : ER::EOS_InvalidParameters;
}

EOS_DECLARE_FUNC(EOS_EResult) EOS_RTCAudio_UnregisterPlatformAudioUser(
    EOS_HRTCAudio, const EOS_RTCAudio_UnregisterPlatformAudioUserOptions* Options) {
    return Options ? ER::EOS_Success : ER::EOS_InvalidParameters;
}

EOS_DECLARE_FUNC(uint32_t) EOS_RTCAudio_GetAudioInputDevicesCount(
    EOS_HRTCAudio, const EOS_RTCAudio_GetAudioInputDevicesCountOptions*) {
    return 1u;
}

EOS_DECLARE_FUNC(const EOS_RTCAudio_AudioInputDeviceInfo*) EOS_RTCAudio_GetAudioInputDeviceByIndex(
    EOS_HRTCAudio, const EOS_RTCAudio_GetAudioInputDeviceByIndexOptions* Options) {
    if (!Options || Options->DeviceInfoIndex != 0) return nullptr;
    static const EOS_RTCAudio_AudioInputDeviceInfo kDefaultInput = {
        EOS_RTCAUDIO_AUDIOINPUTDEVICEINFO_API_LATEST, EOS_TRUE, "default_input", "Default Input"
    };
    return &kDefaultInput;
}

EOS_DECLARE_FUNC(uint32_t) EOS_RTCAudio_GetAudioOutputDevicesCount(
    EOS_HRTCAudio, const EOS_RTCAudio_GetAudioOutputDevicesCountOptions*) {
    return 1u;
}

EOS_DECLARE_FUNC(const EOS_RTCAudio_AudioOutputDeviceInfo*) EOS_RTCAudio_GetAudioOutputDeviceByIndex(
    EOS_HRTCAudio, const EOS_RTCAudio_GetAudioOutputDeviceByIndexOptions* Options) {
    if (!Options || Options->DeviceInfoIndex != 0) return nullptr;
    static const EOS_RTCAudio_AudioOutputDeviceInfo kDefaultOutput = {
        EOS_RTCAUDIO_AUDIOOUTPUTDEVICEINFO_API_LATEST, EOS_TRUE, "default_output", "Default Output"
    };
    return &kDefaultOutput;
}

EOS_DECLARE_FUNC(EOS_EResult) EOS_RTCAudio_SetAudioInputSettings(
    EOS_HRTCAudio, const EOS_RTCAudio_SetAudioInputSettingsOptions* Options) {
    return Options ? ER::EOS_Success : ER::EOS_InvalidParameters;
}

EOS_DECLARE_FUNC(EOS_EResult) EOS_RTCAudio_SetAudioOutputSettings(
    EOS_HRTCAudio, const EOS_RTCAudio_SetAudioOutputSettingsOptions* Options) {
    return Options ? ER::EOS_Success : ER::EOS_InvalidParameters;
}

// ---------------------------------------------------------------------------
// EOS_RTCAdmin
// ---------------------------------------------------------------------------
EOS_DECLARE_FUNC(void) EOS_RTCAdmin_QueryJoinRoomToken(
    EOS_HRTCAdmin, const EOS_RTCAdmin_QueryJoinRoomTokenOptions* Options,
    void* ClientData, const EOS_RTCAdmin_OnQueryJoinRoomTokenCompleteCallback CompletionDelegate) {
    const ER result = Options ? ER::EOS_Success : ER::EOS_InvalidParameters;
    std::string room = Options ? SafeStr(Options->RoomName) : "";
    PostRtcCompletion(CompletionDelegate, [result, ClientData, room]() {
        EOS_RTCAdmin_QueryJoinRoomTokenCompleteCallbackInfo info{};
        info.ResultCode    = result;
        info.ClientData    = ClientData;
        info.RoomName      = room.c_str();
        info.ClientBaseUrl = "http://127.0.0.1";
        info.QueryId       = 1;
        info.TokenCount    = 0;
        return info;
    });
}

EOS_DECLARE_FUNC(EOS_EResult) EOS_RTCAdmin_CopyUserTokenByIndex(
    EOS_HRTCAdmin, const EOS_RTCAdmin_CopyUserTokenByIndexOptions* Options,
    EOS_RTCAdmin_UserToken** OutUserToken) {
    if (!Options || !OutUserToken) return ER::EOS_InvalidParameters;
    *OutUserToken = nullptr;
    return ER::EOS_NotFound;
}

EOS_DECLARE_FUNC(EOS_EResult) EOS_RTCAdmin_CopyUserTokenByUserId(
    EOS_HRTCAdmin, const EOS_RTCAdmin_CopyUserTokenByUserIdOptions* Options,
    EOS_RTCAdmin_UserToken** OutUserToken) {
    if (!Options || !OutUserToken) return ER::EOS_InvalidParameters;
    *OutUserToken = nullptr;
    return ER::EOS_NotFound;
}

EOS_DECLARE_FUNC(void) EOS_RTCAdmin_UserToken_Release(EOS_RTCAdmin_UserToken* UserToken) {
    delete UserToken;
}

EOS_DECLARE_FUNC(void) EOS_RTCAdmin_Kick(
    EOS_HRTCAdmin, const EOS_RTCAdmin_KickOptions* Options,
    void* ClientData, const EOS_RTCAdmin_OnKickCompleteCallback CompletionDelegate) {
    const ER result = Options ? ER::EOS_Success : ER::EOS_InvalidParameters;
    PostRtcCompletion(CompletionDelegate, [result, ClientData]() {
        EOS_RTCAdmin_KickCompleteCallbackInfo info{};
        info.ResultCode = result;
        info.ClientData = ClientData;
        return info;
    });
}

EOS_DECLARE_FUNC(void) EOS_RTCAdmin_SetParticipantHardMute(
    EOS_HRTCAdmin, const EOS_RTCAdmin_SetParticipantHardMuteOptions* Options,
    void* ClientData, const EOS_RTCAdmin_OnSetParticipantHardMuteCompleteCallback CompletionDelegate) {
    const ER result = Options ? ER::EOS_Success : ER::EOS_InvalidParameters;
    PostRtcCompletion(CompletionDelegate, [result, ClientData]() {
        EOS_RTCAdmin_SetParticipantHardMuteCompleteCallbackInfo info{};
        info.ResultCode = result;
        info.ClientData = ClientData;
        return info;
    });
}

// ---------------------------------------------------------------------------
// EOS_RTCData
// ---------------------------------------------------------------------------
EOS_DECLARE_FUNC(EOS_NotificationId) EOS_RTCData_AddNotifyDataReceived(
    EOS_HRTCData, const EOS_RTCData_AddNotifyDataReceivedOptions*,
    void* ClientData, const EOS_RTCData_OnDataReceivedCallback CompletionDelegate) {
    return Dispatcher::Get().Register(NotifyKind::Count, (void*)CompletionDelegate, ClientData);
}

EOS_DECLARE_FUNC(void) EOS_RTCData_RemoveNotifyDataReceived(EOS_HRTCData, EOS_NotificationId NotificationId) {
    Dispatcher::Get().Unregister(NotificationId);
}

EOS_DECLARE_FUNC(EOS_EResult) EOS_RTCData_SendData(EOS_HRTCData, const EOS_RTCData_SendDataOptions* Options) {
    return Options ? ER::EOS_Success : ER::EOS_InvalidParameters;
}

EOS_DECLARE_FUNC(void) EOS_RTCData_UpdateSending(
    EOS_HRTCData, const EOS_RTCData_UpdateSendingOptions* Options,
    void* ClientData, const EOS_RTCData_OnUpdateSendingCallback CompletionDelegate) {
    const ER result = Options ? ER::EOS_Success : ER::EOS_InvalidParameters;
    EOS_ProductUserId local = Options ? Options->LocalUserId : nullptr;
    EOS_Bool enabled = Options ? Options->bDataEnabled : EOS_TRUE;
    std::string room = Options ? SafeStr(Options->RoomName) : "";
    PostRtcCompletion(CompletionDelegate, [result, ClientData, local, room, enabled]() {
        EOS_RTCData_UpdateSendingCallbackInfo info{};
        info.ResultCode   = result;
        info.ClientData   = ClientData;
        info.LocalUserId  = local;
        info.RoomName     = room.c_str();
        info.bDataEnabled = enabled;
        return info;
    });
}

EOS_DECLARE_FUNC(void) EOS_RTCData_UpdateReceiving(
    EOS_HRTCData, const EOS_RTCData_UpdateReceivingOptions* Options,
    void* ClientData, const EOS_RTCData_OnUpdateReceivingCallback CompletionDelegate) {
    const ER result = Options ? ER::EOS_Success : ER::EOS_InvalidParameters;
    EOS_ProductUserId local = Options ? Options->LocalUserId : nullptr;
    EOS_ProductUserId participant = Options ? Options->ParticipantId : nullptr;
    EOS_Bool enabled = Options ? Options->bDataEnabled : EOS_TRUE;
    std::string room = Options ? SafeStr(Options->RoomName) : "";
    PostRtcCompletion(CompletionDelegate, [result, ClientData, local, room, participant, enabled]() {
        EOS_RTCData_UpdateReceivingCallbackInfo info{};
        info.ResultCode    = result;
        info.ClientData    = ClientData;
        info.LocalUserId   = local;
        info.RoomName      = room.c_str();
        info.ParticipantId = participant;
        info.bDataEnabled  = enabled;
        return info;
    });
}

EOS_DECLARE_FUNC(EOS_NotificationId) EOS_RTCData_AddNotifyParticipantUpdated(
    EOS_HRTCData, const EOS_RTCData_AddNotifyParticipantUpdatedOptions*,
    void* ClientData, const EOS_RTCData_OnParticipantUpdatedCallback CompletionDelegate) {
    return Dispatcher::Get().Register(NotifyKind::Count, (void*)CompletionDelegate, ClientData);
}

EOS_DECLARE_FUNC(void) EOS_RTCData_RemoveNotifyParticipantUpdated(EOS_HRTCData, EOS_NotificationId NotificationId) {
    Dispatcher::Get().Unregister(NotificationId);
}

namespace refix {

void RegisterRtcApi(Registrar& reg) {
    REFIX_BIND(reg, EOS_Lobby_AddNotifyRTCRoomConnectionChanged);
    REFIX_BIND(reg, EOS_Lobby_GetRTCRoomName);
    REFIX_BIND(reg, EOS_Lobby_IsRTCRoomConnected);
    REFIX_BIND(reg, EOS_Lobby_JoinRTCRoom);
    REFIX_BIND(reg, EOS_Lobby_LeaveRTCRoom);
    REFIX_BIND(reg, EOS_Lobby_RemoveNotifyRTCRoomConnectionChanged);

    REFIX_BIND(reg, EOS_RTC_GetDataInterface);
    REFIX_BIND(reg, EOS_RTC_JoinRoom);
    REFIX_BIND(reg, EOS_RTC_LeaveRoom);
    REFIX_BIND(reg, EOS_RTC_BlockParticipant);
    REFIX_BIND(reg, EOS_RTC_AddNotifyDisconnected);
    REFIX_BIND(reg, EOS_RTC_RemoveNotifyDisconnected);
    REFIX_BIND(reg, EOS_RTC_AddNotifyParticipantStatusChanged);
    REFIX_BIND(reg, EOS_RTC_RemoveNotifyParticipantStatusChanged);
    REFIX_BIND(reg, EOS_RTC_AddNotifyRoomBeforeJoin);
    REFIX_BIND(reg, EOS_RTC_RemoveNotifyRoomBeforeJoin);
    REFIX_BIND(reg, EOS_RTC_AddNotifyRoomStatisticsUpdated);
    REFIX_BIND(reg, EOS_RTC_RemoveNotifyRoomStatisticsUpdated);
    REFIX_BIND(reg, EOS_RTC_SetSetting);
    REFIX_BIND(reg, EOS_RTC_SetRoomSetting);

    REFIX_BIND(reg, EOS_RTCAudio_SendAudio);
    REFIX_BIND(reg, EOS_RTCAudio_UpdateSending);
    REFIX_BIND(reg, EOS_RTCAudio_UpdateReceiving);
    REFIX_BIND(reg, EOS_RTCAudio_UpdateSendingVolume);
    REFIX_BIND(reg, EOS_RTCAudio_UpdateReceivingVolume);
    REFIX_BIND(reg, EOS_RTCAudio_UpdateParticipantVolume);
    REFIX_BIND(reg, EOS_RTCAudio_AddNotifyParticipantUpdated);
    REFIX_BIND(reg, EOS_RTCAudio_RemoveNotifyParticipantUpdated);
    REFIX_BIND(reg, EOS_RTCAudio_AddNotifyAudioDevicesChanged);
    REFIX_BIND(reg, EOS_RTCAudio_RemoveNotifyAudioDevicesChanged);
    REFIX_BIND(reg, EOS_RTCAudio_AddNotifyAudioInputState);
    REFIX_BIND(reg, EOS_RTCAudio_RemoveNotifyAudioInputState);
    REFIX_BIND(reg, EOS_RTCAudio_AddNotifyAudioOutputState);
    REFIX_BIND(reg, EOS_RTCAudio_RemoveNotifyAudioOutputState);
    REFIX_BIND(reg, EOS_RTCAudio_AddNotifyAudioBeforeSend);
    REFIX_BIND(reg, EOS_RTCAudio_RemoveNotifyAudioBeforeSend);
    REFIX_BIND(reg, EOS_RTCAudio_AddNotifyAudioBeforeRender);
    REFIX_BIND(reg, EOS_RTCAudio_RemoveNotifyAudioBeforeRender);
    REFIX_BIND(reg, EOS_RTCAudio_RegisterPlatformUser);
    REFIX_BIND(reg, EOS_RTCAudio_UnregisterPlatformUser);
    REFIX_BIND(reg, EOS_RTCAudio_QueryInputDevicesInformation);
    REFIX_BIND(reg, EOS_RTCAudio_GetInputDevicesCount);
    REFIX_BIND(reg, EOS_RTCAudio_CopyInputDeviceInformationByIndex);
    REFIX_BIND(reg, EOS_RTCAudio_InputDeviceInformation_Release);
    REFIX_BIND(reg, EOS_RTCAudio_QueryOutputDevicesInformation);
    REFIX_BIND(reg, EOS_RTCAudio_GetOutputDevicesCount);
    REFIX_BIND(reg, EOS_RTCAudio_CopyOutputDeviceInformationByIndex);
    REFIX_BIND(reg, EOS_RTCAudio_OutputDeviceInformation_Release);
    REFIX_BIND(reg, EOS_RTCAudio_SetInputDeviceSettings);
    REFIX_BIND(reg, EOS_RTCAudio_SetOutputDeviceSettings);
    REFIX_BIND(reg, EOS_RTCAudio_RegisterPlatformAudioUser);
    REFIX_BIND(reg, EOS_RTCAudio_UnregisterPlatformAudioUser);
    REFIX_BIND(reg, EOS_RTCAudio_GetAudioInputDevicesCount);
    REFIX_BIND(reg, EOS_RTCAudio_GetAudioInputDeviceByIndex);
    REFIX_BIND(reg, EOS_RTCAudio_GetAudioOutputDevicesCount);
    REFIX_BIND(reg, EOS_RTCAudio_GetAudioOutputDeviceByIndex);
    REFIX_BIND(reg, EOS_RTCAudio_SetAudioInputSettings);
    REFIX_BIND(reg, EOS_RTCAudio_SetAudioOutputSettings);

    REFIX_BIND(reg, EOS_RTCAdmin_QueryJoinRoomToken);
    REFIX_BIND(reg, EOS_RTCAdmin_CopyUserTokenByIndex);
    REFIX_BIND(reg, EOS_RTCAdmin_CopyUserTokenByUserId);
    REFIX_BIND(reg, EOS_RTCAdmin_UserToken_Release);
    REFIX_BIND(reg, EOS_RTCAdmin_Kick);
    REFIX_BIND(reg, EOS_RTCAdmin_SetParticipantHardMute);

    REFIX_BIND(reg, EOS_RTCData_AddNotifyDataReceived);
    REFIX_BIND(reg, EOS_RTCData_RemoveNotifyDataReceived);
    REFIX_BIND(reg, EOS_RTCData_SendData);
    REFIX_BIND(reg, EOS_RTCData_UpdateSending);
    REFIX_BIND(reg, EOS_RTCData_UpdateReceiving);
    REFIX_BIND(reg, EOS_RTCData_AddNotifyParticipantUpdated);
    REFIX_BIND(reg, EOS_RTCData_RemoveNotifyParticipantUpdated);
}

} // namespace refix
