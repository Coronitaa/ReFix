#include "panorama/refix_play_menu_js.h"
// ReFix - steam_api64.dll proxy forwarder and LAN multiplayer layer

#pragma comment(lib, "user32.lib")
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <cstdio>
#include <cstdint>
#include <string>
#include "network/network_mode.h"
#include "providers/provider_factory.h"
#include <vector>
#include <unordered_map>
#include <thread>
#include <mutex>
#include <set>
#include <intrin.h>
#include "upnp_firewall.h"
#include "steam_p2p_hook.h"
#include "unreal_detect.h"
#include "unreal_steam_emu.h"
#include "minhook/MinHook.h"
#include "steam_network_compat.h"
#include "network/fault_injector.h"
#include "network/message_tracker.h"
#include "lan_core/refix_lan_core.h"
#include "refix_module_dedupe.h"
#include "refix_multi_instance.h"
#include "refix_crash_log.h"
#include "refix_portable_com.h"
#if REFIX_LAN_EDITION
#include "photon/pn_p2p.h"
#include "playfab/pf_emu.h"
#include "playfab/pf_http.h"
#include "refix_steam_flat.h"
#include "overlay/refix_overlay.h"
#include "entitlements/xstore_hook.h"
#if REFIX_STEAM_LINK
#include "steam_link/steam_link.h"
#endif
#include "overlay/save_swap.h"
#include "overlay/achievements.h"
#if REFIX_LAN_EDITION
#include "mods/mod_host.h"
#endif
#include "refix_il2cpp.h"
#endif
#include "source_main_thread_queue.h"
#include "gc/lan_rooms.h"
#include "csgo_operation_patch.h"
#include "overlay/overlay_i18n.h"
#include <atomic>

static bool EnsureOriginal();

#define STEAM_FORWARD_COUNT 1184

extern "C" {
    __declspec(dllexport) FARPROC g_steamProcs[STEAM_FORWARD_COUNT] = { 0 };
}

static const char* g_forwardNames[STEAM_FORWARD_COUNT] = {
    "GetHSteamPipe",
    "GetHSteamUser",
    "SteamAPI_GetHSteamPipe",
    "SteamAPI_GetHSteamUser",
    "SteamAPI_GetSteamInstallPath",
    "SteamAPI_ISteamAppList_GetAppBuildId",
    "SteamAPI_ISteamAppList_GetAppInstallDir",
    "SteamAPI_ISteamAppList_GetAppName",
    "SteamAPI_ISteamAppList_GetInstalledApps",
    "SteamAPI_ISteamAppList_GetNumInstalledApps",
    "SteamAPI_ISteamApps_BGetDLCDataByIndex",
    "SteamAPI_ISteamApps_BIsAppInstalled",
    "SteamAPI_ISteamApps_BIsCybercafe",
    "SteamAPI_ISteamApps_BIsDlcInstalled",
    "SteamAPI_ISteamApps_BIsLowViolence",
    "SteamAPI_ISteamApps_BIsSubscribed",
    "SteamAPI_ISteamApps_BIsSubscribedApp",
    "SteamAPI_ISteamApps_BIsSubscribedFromFamilySharing",
    "SteamAPI_ISteamApps_BIsSubscribedFromFreeWeekend",
    "SteamAPI_ISteamApps_BIsTimedTrial",
    "SteamAPI_ISteamApps_BIsVACBanned",
    "SteamAPI_ISteamApps_GetAppBuildId",
    "SteamAPI_ISteamApps_GetAppInstallDir",
    "SteamAPI_ISteamApps_GetAppOwner",
    "SteamAPI_ISteamApps_GetAvailableGameLanguages",
    "SteamAPI_ISteamApps_GetCurrentBetaName",
    "SteamAPI_ISteamApps_GetCurrentGameLanguage",
    "SteamAPI_ISteamApps_GetDLCCount",
    "SteamAPI_ISteamApps_GetDlcDownloadProgress",
    "SteamAPI_ISteamApps_GetEarliestPurchaseUnixTime",
    "SteamAPI_ISteamApps_GetFileDetails",
    "SteamAPI_ISteamApps_GetInstalledDepots",
    "SteamAPI_ISteamApps_GetLaunchCommandLine",
    "SteamAPI_ISteamApps_GetLaunchQueryParam",
    "SteamAPI_ISteamApps_InstallDLC",
    "SteamAPI_ISteamApps_MarkContentCorrupt",
    "SteamAPI_ISteamApps_RequestAllProofOfPurchaseKeys",
    "SteamAPI_ISteamApps_RequestAppProofOfPurchaseKey",
    "SteamAPI_ISteamApps_UninstallDLC",
    "SteamAPI_ISteamClient_BReleaseSteamPipe",
    "SteamAPI_ISteamClient_BShutdownIfAllPipesClosed",
    "SteamAPI_ISteamClient_ConnectToGlobalUser",
    "SteamAPI_ISteamClient_CreateLocalUser",
    "SteamAPI_ISteamClient_CreateSteamPipe",
    "SteamAPI_ISteamClient_GetIPCCallCount",
    "SteamAPI_ISteamClient_GetISteamAppList",
    "SteamAPI_ISteamClient_GetISteamApps",
    "SteamAPI_ISteamClient_GetISteamController",
    "SteamAPI_ISteamClient_GetISteamFriends",
    "SteamAPI_ISteamClient_GetISteamGameSearch",
    "SteamAPI_ISteamClient_GetISteamGameServer",
    "SteamAPI_ISteamClient_GetISteamGameServerStats",
    "SteamAPI_ISteamClient_GetISteamGenericInterface",
    "SteamAPI_ISteamClient_GetISteamHTMLSurface",
    "SteamAPI_ISteamClient_GetISteamHTTP",
    "SteamAPI_ISteamClient_GetISteamInput",
    "SteamAPI_ISteamClient_GetISteamInventory",
    "SteamAPI_ISteamClient_GetISteamMatchmaking",
    "SteamAPI_ISteamClient_GetISteamMatchmakingServers",
    "SteamAPI_ISteamClient_GetISteamMusic",
    "SteamAPI_ISteamClient_GetISteamMusicRemote",
    "SteamAPI_ISteamClient_GetISteamNetworking",
    "SteamAPI_ISteamClient_GetISteamParentalSettings",
    "SteamAPI_ISteamClient_GetISteamParties",
    "SteamAPI_ISteamClient_GetISteamRemotePlay",
    "SteamAPI_ISteamClient_GetISteamRemoteStorage",
    "SteamAPI_ISteamClient_GetISteamScreenshots",
    "SteamAPI_ISteamClient_GetISteamUGC",
    "SteamAPI_ISteamClient_GetISteamUser",
    "SteamAPI_ISteamClient_GetISteamUserStats",
    "SteamAPI_ISteamClient_GetISteamUtils",
    "SteamAPI_ISteamClient_GetISteamVideo",
    "SteamAPI_ISteamClient_ReleaseUser",
    "SteamAPI_ISteamClient_SetLocalIPBinding",
    "SteamAPI_ISteamClient_SetWarningMessageHook",
    "SteamAPI_ISteamController_ActivateActionSet",
    "SteamAPI_ISteamController_ActivateActionSetLayer",
    "SteamAPI_ISteamController_DeactivateActionSetLayer",
    "SteamAPI_ISteamController_DeactivateAllActionSetLayers",
    "SteamAPI_ISteamController_GetActionOriginFromXboxOrigin",
    "SteamAPI_ISteamController_GetActionSetHandle",
    "SteamAPI_ISteamController_GetActiveActionSetLayers",
    "SteamAPI_ISteamController_GetAnalogActionData",
    "SteamAPI_ISteamController_GetAnalogActionHandle",
    "SteamAPI_ISteamController_GetAnalogActionOrigins",
    "SteamAPI_ISteamController_GetConnectedControllers",
    "SteamAPI_ISteamController_GetControllerBindingRevision",
    "SteamAPI_ISteamController_GetControllerForGamepadIndex",
    "SteamAPI_ISteamController_GetCurrentActionSet",
    "SteamAPI_ISteamController_GetDigitalActionData",
    "SteamAPI_ISteamController_GetDigitalActionHandle",
    "SteamAPI_ISteamController_GetDigitalActionOrigins",
    "SteamAPI_ISteamController_GetGamepadIndexForController",
    "SteamAPI_ISteamController_GetGlyphForActionOrigin",
    "SteamAPI_ISteamController_GetGlyphForXboxOrigin",
    "SteamAPI_ISteamController_GetInputTypeForHandle",
    "SteamAPI_ISteamController_GetMotionData",
    "SteamAPI_ISteamController_GetStringForActionOrigin",
    "SteamAPI_ISteamController_GetStringForXboxOrigin",
    "SteamAPI_ISteamController_Init",
    "SteamAPI_ISteamController_RunFrame",
    "SteamAPI_ISteamController_SetLEDColor",
    "SteamAPI_ISteamController_ShowBindingPanel",
    "SteamAPI_ISteamController_Shutdown",
    "SteamAPI_ISteamController_StopAnalogActionMomentum",
    "SteamAPI_ISteamController_TranslateActionOrigin",
    "SteamAPI_ISteamController_TriggerHapticPulse",
    "SteamAPI_ISteamController_TriggerRepeatedHapticPulse",
    "SteamAPI_ISteamController_TriggerVibration",
    "SteamAPI_ISteamFriends_ActivateGameOverlay",
    "SteamAPI_ISteamFriends_ActivateGameOverlayInviteDialog",
    "SteamAPI_ISteamFriends_ActivateGameOverlayInviteDialogConnectString",
    "SteamAPI_ISteamFriends_ActivateGameOverlayRemotePlayTogetherInviteDialog",
    "SteamAPI_ISteamFriends_ActivateGameOverlayToStore",
    "SteamAPI_ISteamFriends_ActivateGameOverlayToUser",
    "SteamAPI_ISteamFriends_ActivateGameOverlayToWebPage",
    "SteamAPI_ISteamFriends_ClearRichPresence",
    "SteamAPI_ISteamFriends_CloseClanChatWindowInSteam",
    "SteamAPI_ISteamFriends_DownloadClanActivityCounts",
    "SteamAPI_ISteamFriends_EnumerateFollowingList",
    "SteamAPI_ISteamFriends_GetChatMemberByIndex",
    "SteamAPI_ISteamFriends_GetClanActivityCounts",
    "SteamAPI_ISteamFriends_GetClanByIndex",
    "SteamAPI_ISteamFriends_GetClanChatMemberCount",
    "SteamAPI_ISteamFriends_GetClanChatMessage",
    "SteamAPI_ISteamFriends_GetClanCount",
    "SteamAPI_ISteamFriends_GetClanName",
    "SteamAPI_ISteamFriends_GetClanOfficerByIndex",
    "SteamAPI_ISteamFriends_GetClanOfficerCount",
    "SteamAPI_ISteamFriends_GetClanOwner",
    "SteamAPI_ISteamFriends_GetClanTag",
    "SteamAPI_ISteamFriends_GetCoplayFriend",
    "SteamAPI_ISteamFriends_GetCoplayFriendCount",
    "SteamAPI_ISteamFriends_GetFollowerCount",
    "SteamAPI_ISteamFriends_GetFriendByIndex",
    "SteamAPI_ISteamFriends_GetFriendCoplayGame",
    "SteamAPI_ISteamFriends_GetFriendCoplayTime",
    "SteamAPI_ISteamFriends_GetFriendCount",
    "SteamAPI_ISteamFriends_GetFriendCountFromSource",
    "SteamAPI_ISteamFriends_GetFriendFromSourceByIndex",
    "SteamAPI_ISteamFriends_GetFriendGamePlayed",
    "SteamAPI_ISteamFriends_GetFriendMessage",
    "SteamAPI_ISteamFriends_GetFriendPersonaName",
    "SteamAPI_ISteamFriends_GetFriendPersonaNameHistory",
    "SteamAPI_ISteamFriends_GetFriendPersonaState",
    "SteamAPI_ISteamFriends_GetFriendRelationship",
    "SteamAPI_ISteamFriends_GetFriendRichPresence",
    "SteamAPI_ISteamFriends_GetFriendRichPresenceKeyByIndex",
    "SteamAPI_ISteamFriends_GetFriendRichPresenceKeyCount",
    "SteamAPI_ISteamFriends_GetFriendSteamLevel",
    "SteamAPI_ISteamFriends_GetFriendsGroupCount",
    "SteamAPI_ISteamFriends_GetFriendsGroupIDByIndex",
    "SteamAPI_ISteamFriends_GetFriendsGroupMembersCount",
    "SteamAPI_ISteamFriends_GetFriendsGroupMembersList",
    "SteamAPI_ISteamFriends_GetFriendsGroupName",
    "SteamAPI_ISteamFriends_GetLargeFriendAvatar",
    "SteamAPI_ISteamFriends_GetMediumFriendAvatar",
    "SteamAPI_ISteamFriends_GetNumChatsWithUnreadPriorityMessages",
    "SteamAPI_ISteamFriends_GetPersonaName",
    "SteamAPI_ISteamFriends_GetPersonaState",
    "SteamAPI_ISteamFriends_GetPlayerNickname",
    "SteamAPI_ISteamFriends_GetSmallFriendAvatar",
    "SteamAPI_ISteamFriends_GetUserRestrictions",
    "SteamAPI_ISteamFriends_HasFriend",
    "SteamAPI_ISteamFriends_InviteUserToGame",
    "SteamAPI_ISteamFriends_IsClanChatAdmin",
    "SteamAPI_ISteamFriends_IsClanChatWindowOpenInSteam",
    "SteamAPI_ISteamFriends_IsClanOfficialGameGroup",
    "SteamAPI_ISteamFriends_IsClanPublic",
    "SteamAPI_ISteamFriends_IsFollowing",
    "SteamAPI_ISteamFriends_IsUserInSource",
    "SteamAPI_ISteamFriends_JoinClanChatRoom",
    "SteamAPI_ISteamFriends_LeaveClanChatRoom",
    "SteamAPI_ISteamFriends_OpenClanChatWindowInSteam",
    "SteamAPI_ISteamFriends_RegisterProtocolInOverlayBrowser",
    "SteamAPI_ISteamFriends_ReplyToFriendMessage",
    "SteamAPI_ISteamFriends_RequestClanOfficerList",
    "SteamAPI_ISteamFriends_RequestFriendRichPresence",
    "SteamAPI_ISteamFriends_RequestUserInformation",
    "SteamAPI_ISteamFriends_SendClanChatMessage",
    "SteamAPI_ISteamFriends_SetInGameVoiceSpeaking",
    "SteamAPI_ISteamFriends_SetListenForFriendsMessages",
    "SteamAPI_ISteamFriends_SetPersonaName",
    "SteamAPI_ISteamFriends_SetPlayedWith",
    "SteamAPI_ISteamFriends_SetRichPresence",
    "SteamAPI_ISteamGameSearch_AcceptGame",
    "SteamAPI_ISteamGameSearch_AddGameSearchParams",
    "SteamAPI_ISteamGameSearch_CancelRequestPlayersForGame",
    "SteamAPI_ISteamGameSearch_DeclineGame",
    "SteamAPI_ISteamGameSearch_EndGame",
    "SteamAPI_ISteamGameSearch_EndGameSearch",
    "SteamAPI_ISteamGameSearch_HostConfirmGameStart",
    "SteamAPI_ISteamGameSearch_RequestPlayersForGame",
    "SteamAPI_ISteamGameSearch_RetrieveConnectionDetails",
    "SteamAPI_ISteamGameSearch_SearchForGameSolo",
    "SteamAPI_ISteamGameSearch_SearchForGameWithLobby",
    "SteamAPI_ISteamGameSearch_SetConnectionDetails",
    "SteamAPI_ISteamGameSearch_SetGameHostParams",
    "SteamAPI_ISteamGameSearch_SubmitPlayerResult",
    "SteamAPI_ISteamGameServerStats_ClearUserAchievement",
    "SteamAPI_ISteamGameServerStats_GetUserAchievement",
    "SteamAPI_ISteamGameServerStats_GetUserStatFloat",
    "SteamAPI_ISteamGameServerStats_GetUserStatInt32",
    "SteamAPI_ISteamGameServerStats_RequestUserStats",
    "SteamAPI_ISteamGameServerStats_SetUserAchievement",
    "SteamAPI_ISteamGameServerStats_SetUserStatFloat",
    "SteamAPI_ISteamGameServerStats_SetUserStatInt32",
    "SteamAPI_ISteamGameServerStats_StoreUserStats",
    "SteamAPI_ISteamGameServerStats_UpdateUserAvgRateStat",
    "SteamAPI_ISteamGameServer_AssociateWithClan",
    "SteamAPI_ISteamGameServer_BLoggedOn",
    "SteamAPI_ISteamGameServer_BSecure",
    "SteamAPI_ISteamGameServer_BUpdateUserData",
    "SteamAPI_ISteamGameServer_BeginAuthSession",
    "SteamAPI_ISteamGameServer_CancelAuthTicket",
    "SteamAPI_ISteamGameServer_ClearAllKeyValues",
    "SteamAPI_ISteamGameServer_ComputeNewPlayerCompatibility",
    "SteamAPI_ISteamGameServer_CreateUnauthenticatedUserConnection",
    "SteamAPI_ISteamGameServer_EndAuthSession",
    "SteamAPI_ISteamGameServer_GetAuthSessionTicket",
    "SteamAPI_ISteamGameServer_GetGameplayStats",
    "SteamAPI_ISteamGameServer_GetNextOutgoingPacket",
    "SteamAPI_ISteamGameServer_GetPublicIP",
    "SteamAPI_ISteamGameServer_GetServerReputation",
    "SteamAPI_ISteamGameServer_GetSteamID",
    "SteamAPI_ISteamGameServer_HandleIncomingPacket",
    "SteamAPI_ISteamGameServer_LogOff",
    "SteamAPI_ISteamGameServer_LogOn",
    "SteamAPI_ISteamGameServer_LogOnAnonymous",
    "SteamAPI_ISteamGameServer_RequestUserGroupStatus",
    "SteamAPI_ISteamGameServer_SendUserConnectAndAuthenticate_DEPRECATED",
    "SteamAPI_ISteamGameServer_SendUserDisconnect_DEPRECATED",
    "SteamAPI_ISteamGameServer_SetAdvertiseServerActive",
    "SteamAPI_ISteamGameServer_SetBotPlayerCount",
    "SteamAPI_ISteamGameServer_SetDedicatedServer",
    "SteamAPI_ISteamGameServer_SetGameData",
    "SteamAPI_ISteamGameServer_SetGameDescription",
    "SteamAPI_ISteamGameServer_SetGameTags",
    "SteamAPI_ISteamGameServer_SetKeyValue",
    "SteamAPI_ISteamGameServer_SetMapName",
    "SteamAPI_ISteamGameServer_SetMaxPlayerCount",
    "SteamAPI_ISteamGameServer_SetModDir",
    "SteamAPI_ISteamGameServer_SetPasswordProtected",
    "SteamAPI_ISteamGameServer_SetProduct",
    "SteamAPI_ISteamGameServer_SetRegion",
    "SteamAPI_ISteamGameServer_SetServerName",
    "SteamAPI_ISteamGameServer_SetSpectatorPort",
    "SteamAPI_ISteamGameServer_SetSpectatorServerName",
    "SteamAPI_ISteamGameServer_UserHasLicenseForApp",
    "SteamAPI_ISteamGameServer_WasRestartRequested",
    "SteamAPI_ISteamHTMLSurface_AddHeader",
    "SteamAPI_ISteamHTMLSurface_AllowStartRequest",
    "SteamAPI_ISteamHTMLSurface_CopyToClipboard",
    "SteamAPI_ISteamHTMLSurface_CreateBrowser",
    "SteamAPI_ISteamHTMLSurface_ExecuteJavascript",
    "SteamAPI_ISteamHTMLSurface_FileLoadDialogResponse",
    "SteamAPI_ISteamHTMLSurface_Find",
    "SteamAPI_ISteamHTMLSurface_GetLinkAtPosition",
    "SteamAPI_ISteamHTMLSurface_GoBack",
    "SteamAPI_ISteamHTMLSurface_GoForward",
    "SteamAPI_ISteamHTMLSurface_Init",
    "SteamAPI_ISteamHTMLSurface_JSDialogResponse",
    "SteamAPI_ISteamHTMLSurface_KeyChar",
    "SteamAPI_ISteamHTMLSurface_KeyDown",
    "SteamAPI_ISteamHTMLSurface_KeyUp",
    "SteamAPI_ISteamHTMLSurface_LoadURL",
    "SteamAPI_ISteamHTMLSurface_MouseDoubleClick",
    "SteamAPI_ISteamHTMLSurface_MouseDown",
    "SteamAPI_ISteamHTMLSurface_MouseMove",
    "SteamAPI_ISteamHTMLSurface_MouseUp",
    "SteamAPI_ISteamHTMLSurface_MouseWheel",
    "SteamAPI_ISteamHTMLSurface_OpenDeveloperTools",
    "SteamAPI_ISteamHTMLSurface_PasteFromClipboard",
    "SteamAPI_ISteamHTMLSurface_Reload",
    "SteamAPI_ISteamHTMLSurface_RemoveBrowser",
    "SteamAPI_ISteamHTMLSurface_SetBackgroundMode",
    "SteamAPI_ISteamHTMLSurface_SetCookie",
    "SteamAPI_ISteamHTMLSurface_SetDPIScalingFactor",
    "SteamAPI_ISteamHTMLSurface_SetHorizontalScroll",
    "SteamAPI_ISteamHTMLSurface_SetKeyFocus",
    "SteamAPI_ISteamHTMLSurface_SetPageScaleFactor",
    "SteamAPI_ISteamHTMLSurface_SetSize",
    "SteamAPI_ISteamHTMLSurface_SetVerticalScroll",
    "SteamAPI_ISteamHTMLSurface_Shutdown",
    "SteamAPI_ISteamHTMLSurface_StopFind",
    "SteamAPI_ISteamHTMLSurface_StopLoad",
    "SteamAPI_ISteamHTMLSurface_ViewSource",
    "SteamAPI_ISteamHTTP_CreateCookieContainer",
    "SteamAPI_ISteamHTTP_CreateHTTPRequest",
    "SteamAPI_ISteamHTTP_DeferHTTPRequest",
    "SteamAPI_ISteamHTTP_GetHTTPDownloadProgressPct",
    "SteamAPI_ISteamHTTP_GetHTTPRequestWasTimedOut",
    "SteamAPI_ISteamHTTP_GetHTTPResponseBodyData",
    "SteamAPI_ISteamHTTP_GetHTTPResponseBodySize",
    "SteamAPI_ISteamHTTP_GetHTTPResponseHeaderSize",
    "SteamAPI_ISteamHTTP_GetHTTPResponseHeaderValue",
    "SteamAPI_ISteamHTTP_GetHTTPStreamingResponseBodyData",
    "SteamAPI_ISteamHTTP_PrioritizeHTTPRequest",
    "SteamAPI_ISteamHTTP_ReleaseCookieContainer",
    "SteamAPI_ISteamHTTP_ReleaseHTTPRequest",
    "SteamAPI_ISteamHTTP_SendHTTPRequest",
    "SteamAPI_ISteamHTTP_SendHTTPRequestAndStreamResponse",
    "SteamAPI_ISteamHTTP_SetCookie",
    "SteamAPI_ISteamHTTP_SetHTTPRequestAbsoluteTimeoutMS",
    "SteamAPI_ISteamHTTP_SetHTTPRequestContextValue",
    "SteamAPI_ISteamHTTP_SetHTTPRequestCookieContainer",
    "SteamAPI_ISteamHTTP_SetHTTPRequestGetOrPostParameter",
    "SteamAPI_ISteamHTTP_SetHTTPRequestHeaderValue",
    "SteamAPI_ISteamHTTP_SetHTTPRequestNetworkActivityTimeout",
    "SteamAPI_ISteamHTTP_SetHTTPRequestRawPostBody",
    "SteamAPI_ISteamHTTP_SetHTTPRequestRequiresVerifiedCertificate",
    "SteamAPI_ISteamHTTP_SetHTTPRequestUserAgentInfo",
    "SteamAPI_ISteamInput_ActivateActionSet",
    "SteamAPI_ISteamInput_ActivateActionSetLayer",
    "SteamAPI_ISteamInput_BNewDataAvailable",
    "SteamAPI_ISteamInput_BWaitForData",
    "SteamAPI_ISteamInput_DeactivateActionSetLayer",
    "SteamAPI_ISteamInput_DeactivateAllActionSetLayers",
    "SteamAPI_ISteamInput_EnableActionEventCallbacks",
    "SteamAPI_ISteamInput_EnableDeviceCallbacks",
    "SteamAPI_ISteamInput_GetActionOriginFromXboxOrigin",
    "SteamAPI_ISteamInput_GetActionSetHandle",
    "SteamAPI_ISteamInput_GetActiveActionSetLayers",
    "SteamAPI_ISteamInput_GetAnalogActionData",
    "SteamAPI_ISteamInput_GetAnalogActionHandle",
    "SteamAPI_ISteamInput_GetAnalogActionOrigins",
    "SteamAPI_ISteamInput_GetConnectedControllers",
    "SteamAPI_ISteamInput_GetControllerForGamepadIndex",
    "SteamAPI_ISteamInput_GetCurrentActionSet",
    "SteamAPI_ISteamInput_GetDeviceBindingRevision",
    "SteamAPI_ISteamInput_GetDigitalActionData",
    "SteamAPI_ISteamInput_GetDigitalActionHandle",
    "SteamAPI_ISteamInput_GetDigitalActionOrigins",
    "SteamAPI_ISteamInput_GetGamepadIndexForController",
    "SteamAPI_ISteamInput_GetGlyphForActionOrigin_Legacy",
    "SteamAPI_ISteamInput_GetGlyphForXboxOrigin",
    "SteamAPI_ISteamInput_GetGlyphPNGForActionOrigin",
    "SteamAPI_ISteamInput_GetGlyphSVGForActionOrigin",
    "SteamAPI_ISteamInput_GetInputTypeForHandle",
    "SteamAPI_ISteamInput_GetMotionData",
    "SteamAPI_ISteamInput_GetRemotePlaySessionID",
    "SteamAPI_ISteamInput_GetSessionInputConfigurationSettings",
    "SteamAPI_ISteamInput_GetStringForActionOrigin",
    "SteamAPI_ISteamInput_GetStringForAnalogActionName",
    "SteamAPI_ISteamInput_GetStringForDigitalActionName",
    "SteamAPI_ISteamInput_GetStringForXboxOrigin",
    "SteamAPI_ISteamInput_Init",
    "SteamAPI_ISteamInput_Legacy_TriggerHapticPulse",
    "SteamAPI_ISteamInput_Legacy_TriggerRepeatedHapticPulse",
    "SteamAPI_ISteamInput_RunFrame",
    "SteamAPI_ISteamInput_SetInputActionManifestFilePath",
    "SteamAPI_ISteamInput_SetLEDColor",
    "SteamAPI_ISteamInput_ShowBindingPanel",
    "SteamAPI_ISteamInput_Shutdown",
    "SteamAPI_ISteamInput_StopAnalogActionMomentum",
    "SteamAPI_ISteamInput_TranslateActionOrigin",
    "SteamAPI_ISteamInput_TriggerSimpleHapticEvent",
    "SteamAPI_ISteamInput_TriggerVibration",
    "SteamAPI_ISteamInput_TriggerVibrationExtended",
    "SteamAPI_ISteamInventory_AddPromoItem",
    "SteamAPI_ISteamInventory_AddPromoItems",
    "SteamAPI_ISteamInventory_CheckResultSteamID",
    "SteamAPI_ISteamInventory_ConsumeItem",
    "SteamAPI_ISteamInventory_DeserializeResult",
    "SteamAPI_ISteamInventory_DestroyResult",
    "SteamAPI_ISteamInventory_ExchangeItems",
    "SteamAPI_ISteamInventory_GenerateItems",
    "SteamAPI_ISteamInventory_GetAllItems",
    "SteamAPI_ISteamInventory_GetEligiblePromoItemDefinitionIDs",
    "SteamAPI_ISteamInventory_GetItemDefinitionIDs",
    "SteamAPI_ISteamInventory_GetItemDefinitionProperty",
    "SteamAPI_ISteamInventory_GetItemPrice",
    "SteamAPI_ISteamInventory_GetItemsByID",
    "SteamAPI_ISteamInventory_GetItemsWithPrices",
    "SteamAPI_ISteamInventory_GetNumItemsWithPrices",
    "SteamAPI_ISteamInventory_GetResultItemProperty",
    "SteamAPI_ISteamInventory_GetResultItems",
    "SteamAPI_ISteamInventory_GetResultStatus",
    "SteamAPI_ISteamInventory_GetResultTimestamp",
    "SteamAPI_ISteamInventory_GrantPromoItems",
    "SteamAPI_ISteamInventory_InspectItem",
    "SteamAPI_ISteamInventory_LoadItemDefinitions",
    "SteamAPI_ISteamInventory_RemoveProperty",
    "SteamAPI_ISteamInventory_RequestEligiblePromoItemDefinitionsIDs",
    "SteamAPI_ISteamInventory_RequestPrices",
    "SteamAPI_ISteamInventory_SendItemDropHeartbeat",
    "SteamAPI_ISteamInventory_SerializeResult",
    "SteamAPI_ISteamInventory_SetPropertyBool",
    "SteamAPI_ISteamInventory_SetPropertyFloat",
    "SteamAPI_ISteamInventory_SetPropertyInt64",
    "SteamAPI_ISteamInventory_SetPropertyString",
    "SteamAPI_ISteamInventory_StartPurchase",
    "SteamAPI_ISteamInventory_StartUpdateProperties",
    "SteamAPI_ISteamInventory_SubmitUpdateProperties",
    "SteamAPI_ISteamInventory_TradeItems",
    "SteamAPI_ISteamInventory_TransferItemQuantity",
    "SteamAPI_ISteamInventory_TriggerItemDrop",
    "SteamAPI_ISteamMatchmakingPingResponse_ServerFailedToRespond",
    "SteamAPI_ISteamMatchmakingPingResponse_ServerResponded",
    "SteamAPI_ISteamMatchmakingPlayersResponse_AddPlayerToList",
    "SteamAPI_ISteamMatchmakingPlayersResponse_PlayersFailedToRespond",
    "SteamAPI_ISteamMatchmakingPlayersResponse_PlayersRefreshComplete",
    "SteamAPI_ISteamMatchmakingRulesResponse_RulesFailedToRespond",
    "SteamAPI_ISteamMatchmakingRulesResponse_RulesRefreshComplete",
    "SteamAPI_ISteamMatchmakingRulesResponse_RulesResponded",
    "SteamAPI_ISteamMatchmakingServerListResponse_RefreshComplete",
    "SteamAPI_ISteamMatchmakingServerListResponse_ServerFailedToRespond",
    "SteamAPI_ISteamMatchmakingServerListResponse_ServerResponded",
    "SteamAPI_ISteamMatchmakingServers_CancelQuery",
    "SteamAPI_ISteamMatchmakingServers_CancelServerQuery",
    "SteamAPI_ISteamMatchmakingServers_GetServerCount",
    "SteamAPI_ISteamMatchmakingServers_GetServerDetails",
    "SteamAPI_ISteamMatchmakingServers_IsRefreshing",
    "SteamAPI_ISteamMatchmakingServers_PingServer",
    "SteamAPI_ISteamMatchmakingServers_PlayerDetails",
    "SteamAPI_ISteamMatchmakingServers_RefreshQuery",
    "SteamAPI_ISteamMatchmakingServers_RefreshServer",
    "SteamAPI_ISteamMatchmakingServers_ReleaseRequest",
    "SteamAPI_ISteamMatchmakingServers_RequestFavoritesServerList",
    "SteamAPI_ISteamMatchmakingServers_RequestFriendsServerList",
    "SteamAPI_ISteamMatchmakingServers_RequestHistoryServerList",
    "SteamAPI_ISteamMatchmakingServers_RequestInternetServerList",
    "SteamAPI_ISteamMatchmakingServers_RequestLANServerList",
    "SteamAPI_ISteamMatchmakingServers_RequestSpectatorServerList",
    "SteamAPI_ISteamMatchmakingServers_ServerRules",
    "SteamAPI_ISteamMatchmaking_AddFavoriteGame",
    "SteamAPI_ISteamMatchmaking_AddRequestLobbyListCompatibleMembersFilter",
    "SteamAPI_ISteamMatchmaking_AddRequestLobbyListDistanceFilter",
    "SteamAPI_ISteamMatchmaking_AddRequestLobbyListFilterSlotsAvailable",
    "SteamAPI_ISteamMatchmaking_AddRequestLobbyListNearValueFilter",
    "SteamAPI_ISteamMatchmaking_AddRequestLobbyListNumericalFilter",
    "SteamAPI_ISteamMatchmaking_AddRequestLobbyListResultCountFilter",
    "SteamAPI_ISteamMatchmaking_AddRequestLobbyListStringFilter",
    "SteamAPI_ISteamMatchmaking_CreateLobby",
    "SteamAPI_ISteamMatchmaking_DeleteLobbyData",
    "SteamAPI_ISteamMatchmaking_GetFavoriteGame",
    "SteamAPI_ISteamMatchmaking_GetFavoriteGameCount",
    "SteamAPI_ISteamMatchmaking_GetLobbyByIndex",
    "SteamAPI_ISteamMatchmaking_GetLobbyChatEntry",
    "SteamAPI_ISteamMatchmaking_GetLobbyData",
    "SteamAPI_ISteamMatchmaking_GetLobbyDataByIndex",
    "SteamAPI_ISteamMatchmaking_GetLobbyDataCount",
    "SteamAPI_ISteamMatchmaking_GetLobbyGameServer",
    "SteamAPI_ISteamMatchmaking_GetLobbyMemberByIndex",
    "SteamAPI_ISteamMatchmaking_GetLobbyMemberData",
    "SteamAPI_ISteamMatchmaking_GetLobbyMemberLimit",
    "SteamAPI_ISteamMatchmaking_GetLobbyOwner",
    "SteamAPI_ISteamMatchmaking_GetNumLobbyMembers",
    "SteamAPI_ISteamMatchmaking_InviteUserToLobby",
    "SteamAPI_ISteamMatchmaking_JoinLobby",
    "SteamAPI_ISteamMatchmaking_LeaveLobby",
    "SteamAPI_ISteamMatchmaking_RemoveFavoriteGame",
    "SteamAPI_ISteamMatchmaking_RequestLobbyData",
    "SteamAPI_ISteamMatchmaking_RequestLobbyList",
    "SteamAPI_ISteamMatchmaking_SendLobbyChatMsg",
    "SteamAPI_ISteamMatchmaking_SetLinkedLobby",
    "SteamAPI_ISteamMatchmaking_SetLobbyData",
    "SteamAPI_ISteamMatchmaking_SetLobbyGameServer",
    "SteamAPI_ISteamMatchmaking_SetLobbyJoinable",
    "SteamAPI_ISteamMatchmaking_SetLobbyMemberData",
    "SteamAPI_ISteamMatchmaking_SetLobbyMemberLimit",
    "SteamAPI_ISteamMatchmaking_SetLobbyOwner",
    "SteamAPI_ISteamMatchmaking_SetLobbyType",
    "SteamAPI_ISteamMusicRemote_BActivationSuccess",
    "SteamAPI_ISteamMusicRemote_BIsCurrentMusicRemote",
    "SteamAPI_ISteamMusicRemote_CurrentEntryDidChange",
    "SteamAPI_ISteamMusicRemote_CurrentEntryIsAvailable",
    "SteamAPI_ISteamMusicRemote_CurrentEntryWillChange",
    "SteamAPI_ISteamMusicRemote_DeregisterSteamMusicRemote",
    "SteamAPI_ISteamMusicRemote_EnableLooped",
    "SteamAPI_ISteamMusicRemote_EnablePlayNext",
    "SteamAPI_ISteamMusicRemote_EnablePlayPrevious",
    "SteamAPI_ISteamMusicRemote_EnablePlaylists",
    "SteamAPI_ISteamMusicRemote_EnableQueue",
    "SteamAPI_ISteamMusicRemote_EnableShuffled",
    "SteamAPI_ISteamMusicRemote_PlaylistDidChange",
    "SteamAPI_ISteamMusicRemote_PlaylistWillChange",
    "SteamAPI_ISteamMusicRemote_QueueDidChange",
    "SteamAPI_ISteamMusicRemote_QueueWillChange",
    "SteamAPI_ISteamMusicRemote_RegisterSteamMusicRemote",
    "SteamAPI_ISteamMusicRemote_ResetPlaylistEntries",
    "SteamAPI_ISteamMusicRemote_ResetQueueEntries",
    "SteamAPI_ISteamMusicRemote_SetCurrentPlaylistEntry",
    "SteamAPI_ISteamMusicRemote_SetCurrentQueueEntry",
    "SteamAPI_ISteamMusicRemote_SetDisplayName",
    "SteamAPI_ISteamMusicRemote_SetPNGIcon_64x64",
    "SteamAPI_ISteamMusicRemote_SetPlaylistEntry",
    "SteamAPI_ISteamMusicRemote_SetQueueEntry",
    "SteamAPI_ISteamMusicRemote_UpdateCurrentEntryCoverArt",
    "SteamAPI_ISteamMusicRemote_UpdateCurrentEntryElapsedSeconds",
    "SteamAPI_ISteamMusicRemote_UpdateCurrentEntryText",
    "SteamAPI_ISteamMusicRemote_UpdateLooped",
    "SteamAPI_ISteamMusicRemote_UpdatePlaybackStatus",
    "SteamAPI_ISteamMusicRemote_UpdateShuffled",
    "SteamAPI_ISteamMusicRemote_UpdateVolume",
    "SteamAPI_ISteamMusic_BIsEnabled",
    "SteamAPI_ISteamMusic_BIsPlaying",
    "SteamAPI_ISteamMusic_GetPlaybackStatus",
    "SteamAPI_ISteamMusic_GetVolume",
    "SteamAPI_ISteamMusic_Pause",
    "SteamAPI_ISteamMusic_Play",
    "SteamAPI_ISteamMusic_PlayNext",
    "SteamAPI_ISteamMusic_PlayPrevious",
    "SteamAPI_ISteamMusic_SetVolume",
    "SteamAPI_ISteamNetworkingFakeUDPPort_DestroyFakeUDPPort",
    "SteamAPI_ISteamNetworkingFakeUDPPort_ReceiveMessages",
    "SteamAPI_ISteamNetworkingFakeUDPPort_ScheduleCleanup",
    "SteamAPI_ISteamNetworkingFakeUDPPort_SendMessageToFakeIP",
    "SteamAPI_ISteamNetworkingMessages_AcceptSessionWithUser",
    "SteamAPI_ISteamNetworkingMessages_CloseChannelWithUser",
    "SteamAPI_ISteamNetworkingMessages_CloseSessionWithUser",
    "SteamAPI_ISteamNetworkingMessages_GetSessionConnectionInfo",
    "SteamAPI_ISteamNetworkingMessages_ReceiveMessagesOnChannel",
    "SteamAPI_ISteamNetworkingMessages_SendMessageToUser",
    "SteamAPI_ISteamNetworkingSockets_AcceptConnection",
    "SteamAPI_ISteamNetworkingSockets_BeginAsyncRequestFakeIP",
    "SteamAPI_ISteamNetworkingSockets_CloseConnection",
    "SteamAPI_ISteamNetworkingSockets_CloseListenSocket",
    "SteamAPI_ISteamNetworkingSockets_ConfigureConnectionLanes",
    "SteamAPI_ISteamNetworkingSockets_ConnectByIPAddress",
    "SteamAPI_ISteamNetworkingSockets_ConnectP2P",
    "SteamAPI_ISteamNetworkingSockets_ConnectP2PCustomSignaling",
    "SteamAPI_ISteamNetworkingSockets_ConnectToHostedDedicatedServer",
    "SteamAPI_ISteamNetworkingSockets_CreateFakeUDPPort",
    "SteamAPI_ISteamNetworkingSockets_CreateHostedDedicatedServerListenSocket",
    "SteamAPI_ISteamNetworkingSockets_CreateListenSocketIP",
    "SteamAPI_ISteamNetworkingSockets_CreateListenSocketP2P",
    "SteamAPI_ISteamNetworkingSockets_CreateListenSocketP2PFakeIP",
    "SteamAPI_ISteamNetworkingSockets_CreatePollGroup",
    "SteamAPI_ISteamNetworkingSockets_CreateSocketPair",
    "SteamAPI_ISteamNetworkingSockets_DestroyPollGroup",
    "SteamAPI_ISteamNetworkingSockets_FindRelayAuthTicketForServer",
    "SteamAPI_ISteamNetworkingSockets_FlushMessagesOnConnection",
    "SteamAPI_ISteamNetworkingSockets_GetAuthenticationStatus",
    "SteamAPI_ISteamNetworkingSockets_GetCertificateRequest",
    "SteamAPI_ISteamNetworkingSockets_GetConnectionInfo",
    "SteamAPI_ISteamNetworkingSockets_GetConnectionName",
    "SteamAPI_ISteamNetworkingSockets_GetConnectionRealTimeStatus",
    "SteamAPI_ISteamNetworkingSockets_GetConnectionUserData",
    "SteamAPI_ISteamNetworkingSockets_GetDetailedConnectionStatus",
    "SteamAPI_ISteamNetworkingSockets_GetFakeIP",
    "SteamAPI_ISteamNetworkingSockets_GetGameCoordinatorServerLogin",
    "SteamAPI_ISteamNetworkingSockets_GetHostedDedicatedServerAddress",
    "SteamAPI_ISteamNetworkingSockets_GetHostedDedicatedServerPOPID",
    "SteamAPI_ISteamNetworkingSockets_GetHostedDedicatedServerPort",
    "SteamAPI_ISteamNetworkingSockets_GetIdentity",
    "SteamAPI_ISteamNetworkingSockets_GetListenSocketAddress",
    "SteamAPI_ISteamNetworkingSockets_GetRemoteFakeIPForConnection",
    "SteamAPI_ISteamNetworkingSockets_InitAuthentication",
    "SteamAPI_ISteamNetworkingSockets_ReceiveMessagesOnConnection",
    "SteamAPI_ISteamNetworkingSockets_ReceiveMessagesOnPollGroup",
    "SteamAPI_ISteamNetworkingSockets_ReceivedP2PCustomSignal",
    "SteamAPI_ISteamNetworkingSockets_ReceivedRelayAuthTicket",
    "SteamAPI_ISteamNetworkingSockets_ResetIdentity",
    "SteamAPI_ISteamNetworkingSockets_RunCallbacks",
    "SteamAPI_ISteamNetworkingSockets_SendMessageToConnection",
    "SteamAPI_ISteamNetworkingSockets_SendMessages",
    "SteamAPI_ISteamNetworkingSockets_SetCertificate",
    "SteamAPI_ISteamNetworkingSockets_SetConnectionName",
    "SteamAPI_ISteamNetworkingSockets_SetConnectionPollGroup",
    "SteamAPI_ISteamNetworkingSockets_SetConnectionUserData",
    "SteamAPI_ISteamNetworkingUtils_AllocateMessage",
    "SteamAPI_ISteamNetworkingUtils_CheckPingDataUpToDate",
    "SteamAPI_ISteamNetworkingUtils_ConvertPingLocationToString",
    "SteamAPI_ISteamNetworkingUtils_EstimatePingTimeBetweenTwoLocations",
    "SteamAPI_ISteamNetworkingUtils_EstimatePingTimeFromLocalHost",
    "SteamAPI_ISteamNetworkingUtils_GetConfigValue",
    "SteamAPI_ISteamNetworkingUtils_GetConfigValueInfo",
    "SteamAPI_ISteamNetworkingUtils_GetDirectPingToPOP",
    "SteamAPI_ISteamNetworkingUtils_GetIPv4FakeIPType",
    "SteamAPI_ISteamNetworkingUtils_GetLocalPingLocation",
    "SteamAPI_ISteamNetworkingUtils_GetLocalTimestamp",
    "SteamAPI_ISteamNetworkingUtils_GetPOPCount",
    "SteamAPI_ISteamNetworkingUtils_GetPOPList",
    "SteamAPI_ISteamNetworkingUtils_GetPingToDataCenter",
    "SteamAPI_ISteamNetworkingUtils_GetRealIdentityForFakeIP",
    "SteamAPI_ISteamNetworkingUtils_GetRelayNetworkStatus",
    "SteamAPI_ISteamNetworkingUtils_InitRelayNetworkAccess",
    "SteamAPI_ISteamNetworkingUtils_IsFakeIPv4",
    "SteamAPI_ISteamNetworkingUtils_IterateGenericEditableConfigValues",
    "SteamAPI_ISteamNetworkingUtils_ParsePingLocationString",
    "SteamAPI_ISteamNetworkingUtils_SetConfigValue",
    "SteamAPI_ISteamNetworkingUtils_SetConfigValueStruct",
    "SteamAPI_ISteamNetworkingUtils_SetConnectionConfigValueFloat",
    "SteamAPI_ISteamNetworkingUtils_SetConnectionConfigValueInt32",
    "SteamAPI_ISteamNetworkingUtils_SetConnectionConfigValueString",
    "SteamAPI_ISteamNetworkingUtils_SetDebugOutputFunction",
    "SteamAPI_ISteamNetworkingUtils_SetGlobalCallback_FakeIPResult",
    "SteamAPI_ISteamNetworkingUtils_SetGlobalCallback_MessagesSessionFailed",
    "SteamAPI_ISteamNetworkingUtils_SetGlobalCallback_MessagesSessionRequest",
    "SteamAPI_ISteamNetworkingUtils_SetGlobalCallback_SteamNetAuthenticationStatusChanged",
    "SteamAPI_ISteamNetworkingUtils_SetGlobalCallback_SteamNetConnectionStatusChanged",
    "SteamAPI_ISteamNetworkingUtils_SetGlobalCallback_SteamRelayNetworkStatusChanged",
    "SteamAPI_ISteamNetworkingUtils_SetGlobalConfigValueFloat",
    "SteamAPI_ISteamNetworkingUtils_SetGlobalConfigValueInt32",
    "SteamAPI_ISteamNetworkingUtils_SetGlobalConfigValuePtr",
    "SteamAPI_ISteamNetworkingUtils_SetGlobalConfigValueString",
    "SteamAPI_ISteamNetworkingUtils_SteamNetworkingIPAddr_GetFakeIPType",
    "SteamAPI_ISteamNetworkingUtils_SteamNetworkingIPAddr_ParseString",
    "SteamAPI_ISteamNetworkingUtils_SteamNetworkingIPAddr_ToString",
    "SteamAPI_ISteamNetworkingUtils_SteamNetworkingIdentity_ParseString",
    "SteamAPI_ISteamNetworkingUtils_SteamNetworkingIdentity_ToString",
    "SteamAPI_ISteamNetworking_AcceptP2PSessionWithUser",
    "SteamAPI_ISteamNetworking_AllowP2PPacketRelay",
    "SteamAPI_ISteamNetworking_CloseP2PChannelWithUser",
    "SteamAPI_ISteamNetworking_CloseP2PSessionWithUser",
    "SteamAPI_ISteamNetworking_CreateConnectionSocket",
    "SteamAPI_ISteamNetworking_CreateListenSocket",
    "SteamAPI_ISteamNetworking_CreateP2PConnectionSocket",
    "SteamAPI_ISteamNetworking_DestroyListenSocket",
    "SteamAPI_ISteamNetworking_DestroySocket",
    "SteamAPI_ISteamNetworking_GetListenSocketInfo",
    "SteamAPI_ISteamNetworking_GetMaxPacketSize",
    "SteamAPI_ISteamNetworking_GetP2PSessionState",
    "SteamAPI_ISteamNetworking_GetSocketConnectionType",
    "SteamAPI_ISteamNetworking_GetSocketInfo",
    "SteamAPI_ISteamNetworking_IsDataAvailable",
    "SteamAPI_ISteamNetworking_IsDataAvailableOnSocket",
    "SteamAPI_ISteamNetworking_IsP2PPacketAvailable",
    "SteamAPI_ISteamNetworking_ReadP2PPacket",
    "SteamAPI_ISteamNetworking_RetrieveData",
    "SteamAPI_ISteamNetworking_RetrieveDataFromSocket",
    "SteamAPI_ISteamNetworking_SendDataOnSocket",
    "SteamAPI_ISteamNetworking_SendP2PPacket",
    "SteamAPI_ISteamParentalSettings_BIsAppBlocked",
    "SteamAPI_ISteamParentalSettings_BIsAppInBlockList",
    "SteamAPI_ISteamParentalSettings_BIsFeatureBlocked",
    "SteamAPI_ISteamParentalSettings_BIsFeatureInBlockList",
    "SteamAPI_ISteamParentalSettings_BIsParentalLockEnabled",
    "SteamAPI_ISteamParentalSettings_BIsParentalLockLocked",
    "SteamAPI_ISteamParties_CancelReservation",
    "SteamAPI_ISteamParties_ChangeNumOpenSlots",
    "SteamAPI_ISteamParties_CreateBeacon",
    "SteamAPI_ISteamParties_DestroyBeacon",
    "SteamAPI_ISteamParties_GetAvailableBeaconLocations",
    "SteamAPI_ISteamParties_GetBeaconByIndex",
    "SteamAPI_ISteamParties_GetBeaconDetails",
    "SteamAPI_ISteamParties_GetBeaconLocationData",
    "SteamAPI_ISteamParties_GetNumActiveBeacons",
    "SteamAPI_ISteamParties_GetNumAvailableBeaconLocations",
    "SteamAPI_ISteamParties_JoinParty",
    "SteamAPI_ISteamParties_OnReservationCompleted",
    "SteamAPI_ISteamRemotePlay_BGetSessionClientResolution",
    "SteamAPI_ISteamRemotePlay_BSendRemotePlayTogetherInvite",
    "SteamAPI_ISteamRemotePlay_GetSessionClientFormFactor",
    "SteamAPI_ISteamRemotePlay_GetSessionClientName",
    "SteamAPI_ISteamRemotePlay_GetSessionCount",
    "SteamAPI_ISteamRemotePlay_GetSessionID",
    "SteamAPI_ISteamRemotePlay_GetSessionSteamID",
    "SteamAPI_ISteamRemoteStorage_BeginFileWriteBatch",
    "SteamAPI_ISteamRemoteStorage_CommitPublishedFileUpdate",
    "SteamAPI_ISteamRemoteStorage_CreatePublishedFileUpdateRequest",
    "SteamAPI_ISteamRemoteStorage_DeletePublishedFile",
    "SteamAPI_ISteamRemoteStorage_EndFileWriteBatch",
    "SteamAPI_ISteamRemoteStorage_EnumeratePublishedFilesByUserAction",
    "SteamAPI_ISteamRemoteStorage_EnumeratePublishedWorkshopFiles",
    "SteamAPI_ISteamRemoteStorage_EnumerateUserPublishedFiles",
    "SteamAPI_ISteamRemoteStorage_EnumerateUserSharedWorkshopFiles",
    "SteamAPI_ISteamRemoteStorage_EnumerateUserSubscribedFiles",
    "SteamAPI_ISteamRemoteStorage_FileDelete",
    "SteamAPI_ISteamRemoteStorage_FileExists",
    "SteamAPI_ISteamRemoteStorage_FileForget",
    "SteamAPI_ISteamRemoteStorage_FilePersisted",
    "SteamAPI_ISteamRemoteStorage_FileRead",
    "SteamAPI_ISteamRemoteStorage_FileReadAsync",
    "SteamAPI_ISteamRemoteStorage_FileReadAsyncComplete",
    "SteamAPI_ISteamRemoteStorage_FileShare",
    "SteamAPI_ISteamRemoteStorage_FileWrite",
    "SteamAPI_ISteamRemoteStorage_FileWriteAsync",
    "SteamAPI_ISteamRemoteStorage_FileWriteStreamCancel",
    "SteamAPI_ISteamRemoteStorage_FileWriteStreamClose",
    "SteamAPI_ISteamRemoteStorage_FileWriteStreamOpen",
    "SteamAPI_ISteamRemoteStorage_FileWriteStreamWriteChunk",
    "SteamAPI_ISteamRemoteStorage_GetCachedUGCCount",
    "SteamAPI_ISteamRemoteStorage_GetCachedUGCHandle",
    "SteamAPI_ISteamRemoteStorage_GetFileCount",
    "SteamAPI_ISteamRemoteStorage_GetFileNameAndSize",
    "SteamAPI_ISteamRemoteStorage_GetFileSize",
    "SteamAPI_ISteamRemoteStorage_GetFileTimestamp",
    "SteamAPI_ISteamRemoteStorage_GetLocalFileChange",
    "SteamAPI_ISteamRemoteStorage_GetLocalFileChangeCount",
    "SteamAPI_ISteamRemoteStorage_GetPublishedFileDetails",
    "SteamAPI_ISteamRemoteStorage_GetPublishedItemVoteDetails",
    "SteamAPI_ISteamRemoteStorage_GetQuota",
    "SteamAPI_ISteamRemoteStorage_GetSyncPlatforms",
    "SteamAPI_ISteamRemoteStorage_GetUGCDetails",
    "SteamAPI_ISteamRemoteStorage_GetUGCDownloadProgress",
    "SteamAPI_ISteamRemoteStorage_GetUserPublishedItemVoteDetails",
    "SteamAPI_ISteamRemoteStorage_IsCloudEnabledForAccount",
    "SteamAPI_ISteamRemoteStorage_IsCloudEnabledForApp",
    "SteamAPI_ISteamRemoteStorage_PublishVideo",
    "SteamAPI_ISteamRemoteStorage_PublishWorkshopFile",
    "SteamAPI_ISteamRemoteStorage_SetCloudEnabledForApp",
    "SteamAPI_ISteamRemoteStorage_SetSyncPlatforms",
    "SteamAPI_ISteamRemoteStorage_SetUserPublishedFileAction",
    "SteamAPI_ISteamRemoteStorage_SubscribePublishedFile",
    "SteamAPI_ISteamRemoteStorage_UGCDownload",
    "SteamAPI_ISteamRemoteStorage_UGCDownloadToLocation",
    "SteamAPI_ISteamRemoteStorage_UGCRead",
    "SteamAPI_ISteamRemoteStorage_UnsubscribePublishedFile",
    "SteamAPI_ISteamRemoteStorage_UpdatePublishedFileDescription",
    "SteamAPI_ISteamRemoteStorage_UpdatePublishedFileFile",
    "SteamAPI_ISteamRemoteStorage_UpdatePublishedFilePreviewFile",
    "SteamAPI_ISteamRemoteStorage_UpdatePublishedFileSetChangeDescription",
    "SteamAPI_ISteamRemoteStorage_UpdatePublishedFileTags",
    "SteamAPI_ISteamRemoteStorage_UpdatePublishedFileTitle",
    "SteamAPI_ISteamRemoteStorage_UpdatePublishedFileVisibility",
    "SteamAPI_ISteamRemoteStorage_UpdateUserPublishedItemVote",
    "SteamAPI_ISteamScreenshots_AddScreenshotToLibrary",
    "SteamAPI_ISteamScreenshots_AddVRScreenshotToLibrary",
    "SteamAPI_ISteamScreenshots_HookScreenshots",
    "SteamAPI_ISteamScreenshots_IsScreenshotsHooked",
    "SteamAPI_ISteamScreenshots_SetLocation",
    "SteamAPI_ISteamScreenshots_TagPublishedFile",
    "SteamAPI_ISteamScreenshots_TagUser",
    "SteamAPI_ISteamScreenshots_TriggerScreenshot",
    "SteamAPI_ISteamScreenshots_WriteScreenshot",
    "SteamAPI_ISteamUGC_AddAppDependency",
    "SteamAPI_ISteamUGC_AddDependency",
    "SteamAPI_ISteamUGC_AddExcludedTag",
    "SteamAPI_ISteamUGC_AddItemKeyValueTag",
    "SteamAPI_ISteamUGC_AddItemPreviewFile",
    "SteamAPI_ISteamUGC_AddItemPreviewVideo",
    "SteamAPI_ISteamUGC_AddItemToFavorites",
    "SteamAPI_ISteamUGC_AddRequiredKeyValueTag",
    "SteamAPI_ISteamUGC_AddRequiredTag",
    "SteamAPI_ISteamUGC_AddRequiredTagGroup",
    "SteamAPI_ISteamUGC_BInitWorkshopForGameServer",
    "SteamAPI_ISteamUGC_CreateItem",
    "SteamAPI_ISteamUGC_CreateQueryAllUGCRequestCursor",
    "SteamAPI_ISteamUGC_CreateQueryAllUGCRequestPage",
    "SteamAPI_ISteamUGC_CreateQueryUGCDetailsRequest",
    "SteamAPI_ISteamUGC_CreateQueryUserUGCRequest",
    "SteamAPI_ISteamUGC_DeleteItem",
    "SteamAPI_ISteamUGC_DownloadItem",
    "SteamAPI_ISteamUGC_GetAppDependencies",
    "SteamAPI_ISteamUGC_GetItemDownloadInfo",
    "SteamAPI_ISteamUGC_GetItemInstallInfo",
    "SteamAPI_ISteamUGC_GetItemState",
    "SteamAPI_ISteamUGC_GetItemUpdateProgress",
    "SteamAPI_ISteamUGC_GetNumSubscribedItems",
    "SteamAPI_ISteamUGC_GetQueryFirstUGCKeyValueTag",
    "SteamAPI_ISteamUGC_GetQueryUGCAdditionalPreview",
    "SteamAPI_ISteamUGC_GetQueryUGCChildren",
    "SteamAPI_ISteamUGC_GetQueryUGCKeyValueTag",
    "SteamAPI_ISteamUGC_GetQueryUGCMetadata",
    "SteamAPI_ISteamUGC_GetQueryUGCNumAdditionalPreviews",
    "SteamAPI_ISteamUGC_GetQueryUGCNumKeyValueTags",
    "SteamAPI_ISteamUGC_GetQueryUGCNumTags",
    "SteamAPI_ISteamUGC_GetQueryUGCPreviewURL",
    "SteamAPI_ISteamUGC_GetQueryUGCResult",
    "SteamAPI_ISteamUGC_GetQueryUGCStatistic",
    "SteamAPI_ISteamUGC_GetQueryUGCTag",
    "SteamAPI_ISteamUGC_GetQueryUGCTagDisplayName",
    "SteamAPI_ISteamUGC_GetSubscribedItems",
    "SteamAPI_ISteamUGC_GetUserItemVote",
    "SteamAPI_ISteamUGC_GetWorkshopEULAStatus",
    "SteamAPI_ISteamUGC_ReleaseQueryUGCRequest",
    "SteamAPI_ISteamUGC_RemoveAllItemKeyValueTags",
    "SteamAPI_ISteamUGC_RemoveAppDependency",
    "SteamAPI_ISteamUGC_RemoveDependency",
    "SteamAPI_ISteamUGC_RemoveItemFromFavorites",
    "SteamAPI_ISteamUGC_RemoveItemKeyValueTags",
    "SteamAPI_ISteamUGC_RemoveItemPreview",
    "SteamAPI_ISteamUGC_RequestUGCDetails",
    "SteamAPI_ISteamUGC_SendQueryUGCRequest",
    "SteamAPI_ISteamUGC_SetAllowCachedResponse",
    "SteamAPI_ISteamUGC_SetAllowLegacyUpload",
    "SteamAPI_ISteamUGC_SetCloudFileNameFilter",
    "SteamAPI_ISteamUGC_SetItemContent",
    "SteamAPI_ISteamUGC_SetItemDescription",
    "SteamAPI_ISteamUGC_SetItemMetadata",
    "SteamAPI_ISteamUGC_SetItemPreview",
    "SteamAPI_ISteamUGC_SetItemTags",
    "SteamAPI_ISteamUGC_SetItemTitle",
    "SteamAPI_ISteamUGC_SetItemUpdateLanguage",
    "SteamAPI_ISteamUGC_SetItemVisibility",
    "SteamAPI_ISteamUGC_SetLanguage",
    "SteamAPI_ISteamUGC_SetMatchAnyTag",
    "SteamAPI_ISteamUGC_SetRankedByTrendDays",
    "SteamAPI_ISteamUGC_SetReturnAdditionalPreviews",
    "SteamAPI_ISteamUGC_SetReturnChildren",
    "SteamAPI_ISteamUGC_SetReturnKeyValueTags",
    "SteamAPI_ISteamUGC_SetReturnLongDescription",
    "SteamAPI_ISteamUGC_SetReturnMetadata",
    "SteamAPI_ISteamUGC_SetReturnOnlyIDs",
    "SteamAPI_ISteamUGC_SetReturnPlaytimeStats",
    "SteamAPI_ISteamUGC_SetReturnTotalOnly",
    "SteamAPI_ISteamUGC_SetSearchText",
    "SteamAPI_ISteamUGC_SetTimeCreatedDateRange",
    "SteamAPI_ISteamUGC_SetTimeUpdatedDateRange",
    "SteamAPI_ISteamUGC_SetUserItemVote",
    "SteamAPI_ISteamUGC_ShowWorkshopEULA",
    "SteamAPI_ISteamUGC_StartItemUpdate",
    "SteamAPI_ISteamUGC_StartPlaytimeTracking",
    "SteamAPI_ISteamUGC_StopPlaytimeTracking",
    "SteamAPI_ISteamUGC_StopPlaytimeTrackingForAllItems",
    "SteamAPI_ISteamUGC_SubmitItemUpdate",
    "SteamAPI_ISteamUGC_SubscribeItem",
    "SteamAPI_ISteamUGC_SuspendDownloads",
    "SteamAPI_ISteamUGC_UnsubscribeItem",
    "SteamAPI_ISteamUGC_UpdateItemPreviewFile",
    "SteamAPI_ISteamUGC_UpdateItemPreviewVideo",
    "SteamAPI_ISteamUserStats_AttachLeaderboardUGC",
    "SteamAPI_ISteamUserStats_ClearAchievement",
    "SteamAPI_ISteamUserStats_DownloadLeaderboardEntries",
    "SteamAPI_ISteamUserStats_DownloadLeaderboardEntriesForUsers",
    "SteamAPI_ISteamUserStats_FindLeaderboard",
    "SteamAPI_ISteamUserStats_FindOrCreateLeaderboard",
    "SteamAPI_ISteamUserStats_GetAchievement",
    "SteamAPI_ISteamUserStats_GetAchievementAchievedPercent",
    "SteamAPI_ISteamUserStats_GetAchievementAndUnlockTime",
    "SteamAPI_ISteamUserStats_GetAchievementDisplayAttribute",
    "SteamAPI_ISteamUserStats_GetAchievementIcon",
    "SteamAPI_ISteamUserStats_GetAchievementName",
    "SteamAPI_ISteamUserStats_GetAchievementProgressLimitsFloat",
    "SteamAPI_ISteamUserStats_GetAchievementProgressLimitsInt32",
    "SteamAPI_ISteamUserStats_GetDownloadedLeaderboardEntry",
    "SteamAPI_ISteamUserStats_GetGlobalStatDouble",
    "SteamAPI_ISteamUserStats_GetGlobalStatHistoryDouble",
    "SteamAPI_ISteamUserStats_GetGlobalStatHistoryInt64",
    "SteamAPI_ISteamUserStats_GetGlobalStatInt64",
    "SteamAPI_ISteamUserStats_GetLeaderboardDisplayType",
    "SteamAPI_ISteamUserStats_GetLeaderboardEntryCount",
    "SteamAPI_ISteamUserStats_GetLeaderboardName",
    "SteamAPI_ISteamUserStats_GetLeaderboardSortMethod",
    "SteamAPI_ISteamUserStats_GetMostAchievedAchievementInfo",
    "SteamAPI_ISteamUserStats_GetNextMostAchievedAchievementInfo",
    "SteamAPI_ISteamUserStats_GetNumAchievements",
    "SteamAPI_ISteamUserStats_GetNumberOfCurrentPlayers",
    "SteamAPI_ISteamUserStats_GetStatFloat",
    "SteamAPI_ISteamUserStats_GetStatInt32",
    "SteamAPI_ISteamUserStats_GetUserAchievement",
    "SteamAPI_ISteamUserStats_GetUserAchievementAndUnlockTime",
    "SteamAPI_ISteamUserStats_GetUserStatFloat",
    "SteamAPI_ISteamUserStats_GetUserStatInt32",
    "SteamAPI_ISteamUserStats_IndicateAchievementProgress",
    "SteamAPI_ISteamUserStats_RequestCurrentStats",
    "SteamAPI_ISteamUserStats_RequestGlobalAchievementPercentages",
    "SteamAPI_ISteamUserStats_RequestGlobalStats",
    "SteamAPI_ISteamUserStats_RequestUserStats",
    "SteamAPI_ISteamUserStats_ResetAllStats",
    "SteamAPI_ISteamUserStats_SetAchievement",
    "SteamAPI_ISteamUserStats_SetStatFloat",
    "SteamAPI_ISteamUserStats_SetStatInt32",
    "SteamAPI_ISteamUserStats_StoreStats",
    "SteamAPI_ISteamUserStats_UpdateAvgRateStat",
    "SteamAPI_ISteamUserStats_UploadLeaderboardScore",
    "SteamAPI_ISteamUser_AdvertiseGame",
    "SteamAPI_ISteamUser_BIsBehindNAT",
    "SteamAPI_ISteamUser_BIsPhoneIdentifying",
    "SteamAPI_ISteamUser_BIsPhoneRequiringVerification",
    "SteamAPI_ISteamUser_BIsPhoneVerified",
    "SteamAPI_ISteamUser_BIsTwoFactorEnabled",
    "SteamAPI_ISteamUser_BLoggedOn",
    "SteamAPI_ISteamUser_BSetDurationControlOnlineState",
    "SteamAPI_ISteamUser_BeginAuthSession",
    "SteamAPI_ISteamUser_CancelAuthTicket",
    "SteamAPI_ISteamUser_DecompressVoice",
    "SteamAPI_ISteamUser_EndAuthSession",
    "SteamAPI_ISteamUser_GetAuthSessionTicket",
    "SteamAPI_ISteamUser_GetAvailableVoice",
    "SteamAPI_ISteamUser_GetDurationControl",
    "SteamAPI_ISteamUser_GetEncryptedAppTicket",
    "SteamAPI_ISteamUser_GetGameBadgeLevel",
    "SteamAPI_ISteamUser_GetHSteamUser",
    "SteamAPI_ISteamUser_GetMarketEligibility",
    "SteamAPI_ISteamUser_GetPlayerSteamLevel",
    "SteamAPI_ISteamUser_GetSteamID",
    "SteamAPI_ISteamUser_GetUserDataFolder",
    "SteamAPI_ISteamUser_GetVoice",
    "SteamAPI_ISteamUser_GetVoiceOptimalSampleRate",
    "SteamAPI_ISteamUser_InitiateGameConnection_DEPRECATED",
    "SteamAPI_ISteamUser_RequestEncryptedAppTicket",
    "SteamAPI_ISteamUser_RequestStoreAuthURL",
    "SteamAPI_ISteamUser_StartVoiceRecording",
    "SteamAPI_ISteamUser_StopVoiceRecording",
    "SteamAPI_ISteamUser_TerminateGameConnection_DEPRECATED",
    "SteamAPI_ISteamUser_TrackAppUsageEvent",
    "SteamAPI_ISteamUser_UserHasLicenseForApp",
    "SteamAPI_ISteamUtils_BOverlayNeedsPresent",
    "SteamAPI_ISteamUtils_CheckFileSignature",
    "SteamAPI_ISteamUtils_DismissFloatingGamepadTextInput",
    "SteamAPI_ISteamUtils_FilterText",
    "SteamAPI_ISteamUtils_GetAPICallFailureReason",
    "SteamAPI_ISteamUtils_GetAPICallResult",
    "SteamAPI_ISteamUtils_GetAppID",
    "SteamAPI_ISteamUtils_GetConnectedUniverse",
    "SteamAPI_ISteamUtils_GetCurrentBatteryPower",
    "SteamAPI_ISteamUtils_GetEnteredGamepadTextInput",
    "SteamAPI_ISteamUtils_GetEnteredGamepadTextLength",
    "SteamAPI_ISteamUtils_GetIPCCallCount",
    "SteamAPI_ISteamUtils_GetIPCountry",
    "SteamAPI_ISteamUtils_GetIPv6ConnectivityState",
    "SteamAPI_ISteamUtils_GetImageRGBA",
    "SteamAPI_ISteamUtils_GetImageSize",
    "SteamAPI_ISteamUtils_GetSecondsSinceAppActive",
    "SteamAPI_ISteamUtils_GetSecondsSinceComputerActive",
    "SteamAPI_ISteamUtils_GetServerRealTime",
    "SteamAPI_ISteamUtils_GetSteamUILanguage",
    "SteamAPI_ISteamUtils_InitFilterText",
    "SteamAPI_ISteamUtils_IsAPICallCompleted",
    "SteamAPI_ISteamUtils_IsOverlayEnabled",
    "SteamAPI_ISteamUtils_IsSteamChinaLauncher",
    "SteamAPI_ISteamUtils_IsSteamInBigPictureMode",
    "SteamAPI_ISteamUtils_IsSteamRunningInVR",
    "SteamAPI_ISteamUtils_IsSteamRunningOnSteamDeck",
    "SteamAPI_ISteamUtils_IsVRHeadsetStreamingEnabled",
    "SteamAPI_ISteamUtils_SetGameLauncherMode",
    "SteamAPI_ISteamUtils_SetOverlayNotificationInset",
    "SteamAPI_ISteamUtils_SetOverlayNotificationPosition",
    "SteamAPI_ISteamUtils_SetVRHeadsetStreamingEnabled",
    "SteamAPI_ISteamUtils_SetWarningMessageHook",
    "SteamAPI_ISteamUtils_ShowFloatingGamepadTextInput",
    "SteamAPI_ISteamUtils_ShowGamepadTextInput",
    "SteamAPI_ISteamUtils_StartVRDashboard",
    "SteamAPI_ISteamVideo_GetOPFSettings",
    "SteamAPI_ISteamVideo_GetOPFStringForApp",
    "SteamAPI_ISteamVideo_GetVideoURL",
    "SteamAPI_ISteamVideo_IsBroadcasting",
    "SteamAPI_IsSteamRunning",
    "SteamAPI_ManualDispatch_FreeLastCallback",
    "SteamAPI_ManualDispatch_GetAPICallResult",
    "SteamAPI_ManualDispatch_GetNextCallback",
    "SteamAPI_ManualDispatch_Init",
    "SteamAPI_ManualDispatch_RunFrame",
    "SteamAPI_MatchMakingKeyValuePair_t_Construct",
    "SteamAPI_RegisterCallResult",
    "SteamAPI_RegisterCallback",
    "SteamAPI_ReleaseCurrentThreadMemory",
    "SteamAPI_RunCallbacks",
    "SteamAPI_SetBreakpadAppID",
    "SteamAPI_SetMiniDumpComment",
    "SteamAPI_SetTryCatchCallbacks",
    "SteamAPI_Shutdown",
    "SteamAPI_SteamAppList_v001",
    "SteamAPI_SteamApps_v008",
    "SteamAPI_SteamController_v008",
    "SteamAPI_SteamDatagramHostedAddress_Clear",
    "SteamAPI_SteamDatagramHostedAddress_GetPopID",
    "SteamAPI_SteamDatagramHostedAddress_SetDevAddress",
    "SteamAPI_SteamFriends_v017",
    "SteamAPI_SteamGameSearch_v001",
    "SteamAPI_SteamGameServerHTTP_v003",
    "SteamAPI_SteamGameServerInventory_v003",
    "SteamAPI_SteamGameServerNetworkingMessages_SteamAPI_v002",
    "SteamAPI_SteamGameServerNetworkingSockets_SteamAPI_v012",
    "SteamAPI_SteamGameServerNetworking_v006",
    "SteamAPI_SteamGameServerStats_v001",
    "SteamAPI_SteamGameServerUGC_v016",
    "SteamAPI_SteamGameServerUtils_v010",
    "SteamAPI_SteamGameServer_v014",
    "SteamAPI_SteamHTMLSurface_v005",
    "SteamAPI_SteamHTTP_v003",
    "SteamAPI_SteamIPAddress_t_IsSet",
    "SteamAPI_SteamInput_v006",
    "SteamAPI_SteamInventory_v003",
    "SteamAPI_SteamMatchmakingServers_v002",
    "SteamAPI_SteamMatchmaking_v009",
    "SteamAPI_SteamMusicRemote_v001",
    "SteamAPI_SteamMusic_v001",
    "SteamAPI_SteamNetworkingConfigValue_t_SetFloat",
    "SteamAPI_SteamNetworkingConfigValue_t_SetInt32",
    "SteamAPI_SteamNetworkingConfigValue_t_SetInt64",
    "SteamAPI_SteamNetworkingConfigValue_t_SetPtr",
    "SteamAPI_SteamNetworkingConfigValue_t_SetString",
    "SteamAPI_SteamNetworkingIPAddr_Clear",
    "SteamAPI_SteamNetworkingIPAddr_GetFakeIPType",
    "SteamAPI_SteamNetworkingIPAddr_GetIPv4",
    "SteamAPI_SteamNetworkingIPAddr_IsEqualTo",
    "SteamAPI_SteamNetworkingIPAddr_IsFakeIP",
    "SteamAPI_SteamNetworkingIPAddr_IsIPv4",
    "SteamAPI_SteamNetworkingIPAddr_IsIPv6AllZeros",
    "SteamAPI_SteamNetworkingIPAddr_IsLocalHost",
    "SteamAPI_SteamNetworkingIPAddr_ParseString",
    "SteamAPI_SteamNetworkingIPAddr_SetIPv4",
    "SteamAPI_SteamNetworkingIPAddr_SetIPv6",
    "SteamAPI_SteamNetworkingIPAddr_SetIPv6LocalHost",
    "SteamAPI_SteamNetworkingIPAddr_ToString",
    "SteamAPI_SteamNetworkingIdentity_Clear",
    "SteamAPI_SteamNetworkingIdentity_GetFakeIPType",
    "SteamAPI_SteamNetworkingIdentity_GetGenericBytes",
    "SteamAPI_SteamNetworkingIdentity_GetGenericString",
    "SteamAPI_SteamNetworkingIdentity_GetIPAddr",
    "SteamAPI_SteamNetworkingIdentity_GetIPv4",
    "SteamAPI_SteamNetworkingIdentity_GetPSNID",
    "SteamAPI_SteamNetworkingIdentity_GetStadiaID",
    "SteamAPI_SteamNetworkingIdentity_GetSteamID",
    "SteamAPI_SteamNetworkingIdentity_GetSteamID64",
    "SteamAPI_SteamNetworkingIdentity_GetXboxPairwiseID",
    "SteamAPI_SteamNetworkingIdentity_IsEqualTo",
    "SteamAPI_SteamNetworkingIdentity_IsFakeIP",
    "SteamAPI_SteamNetworkingIdentity_IsInvalid",
    "SteamAPI_SteamNetworkingIdentity_IsLocalHost",
    "SteamAPI_SteamNetworkingIdentity_ParseString",
    "SteamAPI_SteamNetworkingIdentity_SetGenericBytes",
    "SteamAPI_SteamNetworkingIdentity_SetGenericString",
    "SteamAPI_SteamNetworkingIdentity_SetIPAddr",
    "SteamAPI_SteamNetworkingIdentity_SetIPv4Addr",
    "SteamAPI_SteamNetworkingIdentity_SetLocalHost",
    "SteamAPI_SteamNetworkingIdentity_SetPSNID",
    "SteamAPI_SteamNetworkingIdentity_SetStadiaID",
    "SteamAPI_SteamNetworkingIdentity_SetSteamID",
    "SteamAPI_SteamNetworkingIdentity_SetSteamID64",
    "SteamAPI_SteamNetworkingIdentity_SetXboxPairwiseID",
    "SteamAPI_SteamNetworkingIdentity_ToString",
    "SteamAPI_SteamNetworkingMessage_t_Release",
    "SteamAPI_SteamNetworkingMessages_SteamAPI_v002",
    "SteamAPI_SteamNetworkingSockets_SteamAPI_v012",
    "SteamAPI_SteamNetworkingUtils_SteamAPI_v004",
    "SteamAPI_SteamNetworking_v006",
    "SteamAPI_SteamParentalSettings_v001",
    "SteamAPI_SteamParties_v002",
    "SteamAPI_SteamRemotePlay_v001",
    "SteamAPI_SteamRemoteStorage_v016",
    "SteamAPI_SteamScreenshots_v003",
    "SteamAPI_SteamUGC_v016",
    "SteamAPI_SteamUserStats_v012",
    "SteamAPI_SteamUser_v021",
    "SteamAPI_SteamUtils_v010",
    "SteamAPI_SteamVideo_v002",
    "SteamAPI_UnregisterCallResult",
    "SteamAPI_UnregisterCallback",
    "SteamAPI_UseBreakpadCrashHandler",
    "SteamAPI_WriteMiniDump",
    "SteamAPI_gameserveritem_t_Construct",
    "SteamAPI_gameserveritem_t_GetName",
    "SteamAPI_gameserveritem_t_SetName",
    "SteamAPI_servernetadr_t_Assign",
    "SteamAPI_servernetadr_t_Construct",
    "SteamAPI_servernetadr_t_GetConnectionAddressString",
    "SteamAPI_servernetadr_t_GetConnectionPort",
    "SteamAPI_servernetadr_t_GetIP",
    "SteamAPI_servernetadr_t_GetQueryAddressString",
    "SteamAPI_servernetadr_t_GetQueryPort",
    "SteamAPI_servernetadr_t_Init",
    "SteamAPI_servernetadr_t_IsLessThan",
    "SteamAPI_servernetadr_t_SetConnectionPort",
    "SteamAPI_servernetadr_t_SetIP",
    "SteamAPI_servernetadr_t_SetQueryPort",
    "SteamClient",
    "SteamGameServer_BSecure",
    "SteamGameServer_GetHSteamPipe",
    "SteamGameServer_GetHSteamUser",
    "SteamGameServer_GetIPCCallCount",
    "SteamGameServer_GetSteamID",
    "SteamGameServer_InitSafe",
    "SteamGameServer_RunCallbacks",
    "SteamGameServer_Shutdown",
    "SteamInternal_ContextInit",
    "SteamInternal_CreateInterface",
    "SteamInternal_FindOrCreateGameServerInterface",
    "SteamInternal_FindOrCreateUserInterface",
    "SteamInternal_GameServer_Init",
    "g_pSteamClientGameServer",
    "SteamInternal_SteamAPI_Init",
    "SteamInternal_GameServer_Init_V2",
    "SteamAPI_ISteamGameServer_EnableHeartbeats",
    "SteamAPI_ISteamGameServer_ForceHeartbeat",
    "SteamAPI_ISteamGameServer_SendUserConnectAndAuthenticate",
    "SteamAPI_ISteamGameServer_SendUserDisconnect",
    "SteamAPI_ISteamGameServer_SetHeartbeatInterval",
    "SteamAPI_ISteamInput_GetGlyphForActionOrigin",
    "SteamAPI_ISteamInput_TriggerHapticPulse",
    "SteamAPI_ISteamInput_TriggerRepeatedHapticPulse",
    "SteamAPI_ISteamNetworkingConnectionCustomSignaling_Release",
    "SteamAPI_ISteamNetworkingConnectionCustomSignaling_SendSignal",
    "SteamAPI_ISteamNetworkingCustomSignalingRecvContext_OnConnectRequest",
    "SteamAPI_ISteamNetworkingCustomSignalingRecvContext_SendRejectionSignal",
    "SteamAPI_ISteamNetworkingSockets_GetQuickConnectionStatus",
    "SteamAPI_ISteamNetworkingUtils_GetFirstConfigValue",
    "SteamAPI_ISteamTV_AddBroadcastGameData",
    "SteamAPI_ISteamTV_AddRegion",
    "SteamAPI_ISteamTV_AddTimelineMarker",
    "SteamAPI_ISteamTV_IsBroadcasting",
    "SteamAPI_ISteamTV_RemoveBroadcastGameData",
    "SteamAPI_ISteamTV_RemoveRegion",
    "SteamAPI_ISteamTV_RemoveTimelineMarker",
    "SteamAPI_ISteamUser_InitiateGameConnection",
    "SteamAPI_ISteamUser_TerminateGameConnection",
    "SteamAPI_ISteamUtils_GetCSERIPPort",
    "SteamAPI_SteamController_v007",
    "SteamAPI_SteamGameServerApps_v008",
    "SteamAPI_SteamGameServerNetworkingSockets_v008",
    "SteamAPI_SteamGameServerUGC_v014",
    "SteamAPI_SteamGameServerUtils_v009",
    "SteamAPI_SteamGameServer_v013",
    "SteamAPI_SteamInput_v001",
    "SteamAPI_SteamNetworkingSockets_v008",
    "SteamAPI_SteamNetworkingUtils_v003",
    "SteamAPI_SteamRemoteStorage_v014",
    "SteamAPI_SteamTV_v001",
    "SteamAPI_SteamUGC_v014",
    "SteamAPI_SteamUserStats_v011",
    "SteamAPI_SteamUser_v020",
    "SteamAPI_SteamUtils_v009",
    "SteamAPI_ISteamApps_GetBetaInfo",
    "SteamAPI_ISteamApps_GetNumBetas",
    "SteamAPI_ISteamApps_SetActiveBeta",
    "SteamAPI_ISteamApps_SetDlcContext",
    "SteamAPI_ISteamFriends_BHasEquippedProfileItem",
    "SteamAPI_ISteamFriends_GetProfileItemPropertyString",
    "SteamAPI_ISteamFriends_GetProfileItemPropertyUint",
    "SteamAPI_ISteamFriends_RequestEquippedProfileItems",
    "SteamAPI_ISteamInput_SetDualSenseTriggerEffect",
    "SteamAPI_ISteamRemotePlay_BStartRemotePlayTogether",
    "SteamAPI_ISteamTimeline_AddGamePhaseTag",
    "SteamAPI_ISteamTimeline_AddInstantaneousTimelineEvent",
    "SteamAPI_ISteamTimeline_AddRangeTimelineEvent",
    "SteamAPI_ISteamTimeline_ClearTimelineTooltip",
    "SteamAPI_ISteamTimeline_DoesEventRecordingExist",
    "SteamAPI_ISteamTimeline_DoesGamePhaseRecordingExist",
    "SteamAPI_ISteamTimeline_EndGamePhase",
    "SteamAPI_ISteamTimeline_EndRangeTimelineEvent",
    "SteamAPI_ISteamTimeline_OpenOverlayToGamePhase",
    "SteamAPI_ISteamTimeline_OpenOverlayToTimelineEvent",
    "SteamAPI_ISteamTimeline_RemoveTimelineEvent",
    "SteamAPI_ISteamTimeline_SetGamePhaseAttribute",
    "SteamAPI_ISteamTimeline_SetGamePhaseID",
    "SteamAPI_ISteamTimeline_SetTimelineGameMode",
    "SteamAPI_ISteamTimeline_SetTimelineTooltip",
    "SteamAPI_ISteamTimeline_StartGamePhase",
    "SteamAPI_ISteamTimeline_StartRangeTimelineEvent",
    "SteamAPI_ISteamTimeline_UpdateRangeTimelineEvent",
    "SteamAPI_ISteamUGC_AddContentDescriptor",
    "SteamAPI_ISteamUGC_GetNumSupportedGameVersions",
    "SteamAPI_ISteamUGC_GetQueryUGCContentDescriptors",
    "SteamAPI_ISteamUGC_GetSupportedGameVersionData",
    "SteamAPI_ISteamUGC_GetUserContentDescriptorPreferences",
    "SteamAPI_ISteamUGC_RemoveContentDescriptor",
    "SteamAPI_ISteamUGC_SetAdminQuery",
    "SteamAPI_ISteamUGC_SetRequiredGameVersions",
    "SteamAPI_ISteamUtils_DismissGamepadTextInput",
    "SteamAPI_SteamGameServerUGC_v020",
    "SteamAPI_SteamGameServer_v015",
    "SteamAPI_SteamRemotePlay_v002",
    "SteamAPI_SteamTimeline_v004",
    "SteamAPI_SteamUGC_v020",
    "SteamAPI_SteamUserStats_v013",
    "SteamAPI_SteamUser_v023",
    "SteamAPI_SteamVideo_v007",
    "SteamAPI_ISteamRemotePlay_BEnableRemotePlayTogetherDirectInput",
    "SteamAPI_ISteamRemotePlay_BSessionRemotePlayTogether",
    "SteamAPI_ISteamRemotePlay_CreateMouseCursor",
    "SteamAPI_ISteamRemotePlay_DisableRemotePlayTogetherDirectInput",
    "SteamAPI_ISteamRemotePlay_GetInput",
    "SteamAPI_ISteamRemotePlay_GetLargeSessionAvatar",
    "SteamAPI_ISteamRemotePlay_GetMediumSessionAvatar",
    "SteamAPI_ISteamRemotePlay_GetSessionGuestID",
    "SteamAPI_ISteamRemotePlay_GetSmallSessionAvatar",
    "SteamAPI_ISteamRemotePlay_SetMouseCursor",
    "SteamAPI_ISteamRemotePlay_SetMousePosition",
    "SteamAPI_ISteamRemotePlay_SetMouseVisibility",
    "SteamAPI_ISteamRemotePlay_ShowRemotePlayTogetherUI",
    "SteamAPI_ISteamUGC_SetItemsDisabledLocally",
    "SteamAPI_ISteamUGC_SetSubscriptionsLoadOrder",
    "SteamAPI_ISteamUser_GetAuthTicketForWebApi",
    "SteamAPI_SteamApps_v009",
    "SteamAPI_SteamFriends_v018",
    "SteamAPI_SteamGameServerApps_v009",
    "SteamAPI_SteamGameServerNetworkingMessages_v002",
    "SteamAPI_SteamGameServerNetworkingSockets_SteamAPI_v009",
    "SteamAPI_SteamGameServerNetworkingSockets_SteamAPI_v011",
    "SteamAPI_SteamGameServerNetworkingSockets_v009",
    "SteamAPI_SteamGameServerUGC_v015",
    "SteamAPI_SteamGameServerUGC_v017",
    "SteamAPI_SteamGameServerUGC_v018",
    "SteamAPI_SteamGameServerUGC_v021",
    "SteamAPI_SteamInput_v002",
    "SteamAPI_SteamInput_v005",
    "SteamAPI_SteamNetworkingMessages_v002",
    "SteamAPI_SteamNetworkingSockets_SteamAPI_v009",
    "SteamAPI_SteamNetworkingSockets_SteamAPI_v011",
    "SteamAPI_SteamNetworkingSockets_v009",
    "SteamAPI_SteamNetworkingUtils_SteamAPI_v003",
    "SteamAPI_SteamRemotePlay_v003",
    "SteamAPI_SteamRemotePlay_v004",
    "SteamAPI_SteamTimeline_v001",
    "SteamAPI_SteamUGC_v015",
    "SteamAPI_SteamUGC_v017",
    "SteamAPI_SteamUGC_v018",
    "SteamAPI_SteamUGC_v021",
    "SteamAPI_SteamUser_v022",
    "SteamAPI_SteamVideo_v001"
};

extern "C" HMODULE g_hOriginalDll = nullptr;
static HMODULE g_hSelfModule = nullptr;
static bool g_configLoaded = false;
static bool g_enableLogAllowed = false;
static char g_gameFilterSP[128] = "";  // Set dynamically by LoadConfig() from [Network] GameFilter or refix_game_<RealAppId>
static char g_maskAppId[16] = "480";
static uint32_t g_maskAppIdNum = 480;
static char g_realAppId[64] = "";
static uint32_t g_realAppIdNum = 0;    // Numeric RealAppId - used for workshop UGC and server browser
static char g_language[32] = "english";
static std::string g_hostPublicIP = "";
static std::string g_hostLocalIP = "";

static void InitializeLanForwardTable();

// Function pointer typedefs
typedef bool(*fn_SteamAPI_Init_t)();
typedef bool(*fn_SteamAPI_InitSafe_t)();
typedef int(*fn_SteamAPI_InitFlat_t)(char* pOutErrMsg);
typedef bool(*fn_SteamAPI_RestartAppIfNecessary_t)(unsigned int);
typedef bool(*fn_SteamInternal_GameServer_Init_t)(uint32_t, uint16_t, uint16_t, int, const char*);
typedef bool(*fn_SteamGameServer_InitSafe_t)();
// SteamInternal_SteamAPI_Init: new SDK primary init (returns ESteamAPIInitResult enum, 0=OK)
typedef int(*fn_SteamInternal_SteamAPI_Init_t)(const char* pszInternalCheckInterfaceVersions, char* pOutErrMsg);

typedef const char* (*fn_GetPersonaName_t)(void* self);
typedef void* (*fn_SteamFriends_v017_t)();

typedef uint64_t(*fn_GetSteamID_t)(void* self);
typedef void* (*fn_SteamUser_v021_t)();

typedef void* (*fn_RequestServerList4_t)(void* self, uint32_t iApp, void** ppchFilters, uint32_t nFilters, void* pResponse);
typedef void* (*fn_RequestLANServerList_t)(void* self, uint32_t iApp, void* pResponse);
typedef int (*fn_AddFavoriteGame_t)(void* self, uint32_t nAppID, uint32_t nIP, uint16_t nConnPort, uint16_t nQueryPort, uint32_t unFlags, uint32_t rTime32);

typedef void(*fn_SteamAPI_RegisterCallback_t)(void* pCallback, int iCallback);
typedef uint64_t(*fn_SteamAPI_ISteamMatchmaking_CreateLobby_t)(void* self, int eLobbyType, int cMaxMembers);
typedef bool(*fn_SteamAPI_ISteamMatchmaking_SetLobbyData_t)(void* self, uint64_t steamIDLobby, const char* pchKey, const char* pchValue);
typedef uint64_t(*fn_SteamAPI_ISteamMatchmaking_RequestLobbyList_t)(void* self);
typedef void(*fn_SteamAPI_ISteamMatchmaking_AddRequestLobbyListStringFilter_t)(void* self, const char* pchKeyToMatch, const char* pchValueToMatch, int eComparisonType);
typedef void(*fn_SteamAPI_ISteamMatchmaking_AddRequestLobbyListDistanceFilter_t)(void* self, int eLobbyDistanceFilter);
typedef bool(*fn_SteamAPI_ISteamFriends_SetRichPresence_t)(void* self, const char* pchKey, const char* pchValue);

// Lobby member query typedefs (used to register P2P peers)
typedef int     (*fn_GetNumLobbyMembers_t)(void* self, uint64_t steamIDLobby);
typedef uint64_t(*fn_GetLobbyMemberByIndex_t)(void* self, uint64_t steamIDLobby, int iMember);
typedef const char* (*fn_GetFriendPersonaName_t)(void* self, uint64_t steamIDFriend);
typedef bool    (*fn_GetFriendGamePlayed_t)(void* self, uint64_t steamIDFriend, void* pFriendGameInfo);
typedef uint64_t(*fn_GetLobbyOwner_t)(void* self, uint64_t steamIDLobby);
typedef const char* (*fn_GetLobbyData_t)(void* self, uint64_t steamIDLobby, const char* pchKey);

static fn_SteamAPI_Init_t g_pfn_Init = nullptr;
static fn_SteamAPI_InitSafe_t g_pfn_InitSafe = nullptr;
static fn_SteamAPI_InitFlat_t g_pfn_InitFlat = nullptr;
static fn_SteamAPI_Init_t g_pfn_InitAnon = nullptr;
static fn_SteamAPI_RestartAppIfNecessary_t g_pfn_Restart = nullptr;
static fn_SteamInternal_GameServer_Init_t g_pfn_GSInit = nullptr;
static fn_SteamGameServer_InitSafe_t g_pfn_GSInitSafe = nullptr;
static fn_SteamInternal_SteamAPI_Init_t g_pfn_SteamAPIInit_Internal = nullptr;

static fn_GetPersonaName_t g_pfn_GetPersonaName = nullptr;
static fn_SteamFriends_v017_t g_pfn_SteamFriends = nullptr;
static fn_GetSteamID_t g_pfn_GetSteamID = nullptr;
static fn_SteamUser_v021_t g_pfn_SteamUser = nullptr;

static fn_RequestServerList4_t g_pfn_RequestFavoritesServerList = nullptr;
static fn_RequestServerList4_t g_pfn_RequestFriendsServerList = nullptr;
static fn_RequestServerList4_t g_pfn_RequestHistoryServerList = nullptr;
static fn_RequestServerList4_t g_pfn_RequestInternetServerList = nullptr;
static fn_RequestLANServerList_t g_pfn_RequestLANServerList = nullptr;
static fn_RequestServerList4_t g_pfn_RequestSpectatorServerList = nullptr;
static fn_AddFavoriteGame_t g_pfn_AddFavoriteGame = nullptr;

static fn_SteamAPI_ISteamMatchmaking_CreateLobby_t g_pfn_CreateLobby = nullptr;

// Forward declarations of exported interceptor functions
extern "C" __declspec(dllexport) void* SteamAPI_ISteamMatchmakingServers_RequestInternetServerList(void* self, uint32_t iApp, void** ppchFilters, uint32_t nFilters, void* pResponse);
extern "C" __declspec(dllexport) void* SteamAPI_ISteamMatchmakingServers_RequestFavoritesServerList(void* self, uint32_t iApp, void** ppchFilters, uint32_t nFilters, void* pResponse);
extern "C" __declspec(dllexport) void* SteamAPI_ISteamMatchmakingServers_RequestFriendsServerList(void* self, uint32_t iApp, void** ppchFilters, uint32_t nFilters, void* pResponse);
extern "C" __declspec(dllexport) void* SteamAPI_ISteamMatchmakingServers_RequestHistoryServerList(void* self, uint32_t iApp, void** ppchFilters, uint32_t nFilters, void* pResponse);
extern "C" __declspec(dllexport) void* SteamAPI_ISteamMatchmakingServers_RequestSpectatorServerList(void* self, uint32_t iApp, void** ppchFilters, uint32_t nFilters, void* pResponse);
extern "C" __declspec(dllexport) void* SteamAPI_ISteamMatchmakingServers_RequestLANServerList(void* self, uint32_t iApp, void* pResponse);
extern "C" __declspec(dllexport) uint32_t SteamAPI_ISteamUtils_GetAppID(void* self);
extern "C" __declspec(dllexport) bool SteamAPI_ISteamUtils_IsAPICallCompleted(void* self, uint64_t hSteamAPICall, bool* pbFailed);
extern "C" __declspec(dllexport) int SteamAPI_ISteamUtils_GetAPICallFailureReason(void* self, uint64_t hSteamAPICall);
extern "C" __declspec(dllexport) bool SteamAPI_ISteamUtils_GetAPICallResult(void* self, uint64_t hSteamAPICall, void* pCallback, int cubCallback, int iCallbackExpected, bool* pbFailed);
extern "C" __declspec(dllexport) const char* SteamAPI_ISteamUtils_GetIPCountry(void* self);
extern "C" __declspec(dllexport) const char* SteamAPI_ISteamUtils_GetSteamUILanguage(void* self);
extern "C" __declspec(dllexport) uint32_t SteamAPI_ISteamUtils_GetSecondsSinceAppActive(void* self);
extern "C" __declspec(dllexport) uint32_t SteamAPI_ISteamUtils_GetServerRealTime(void* self);
extern "C" __declspec(dllexport) bool SteamAPI_ISteamNetworking_SendP2PPacket(void* self, uint64_t steamIDRemote, const void* pubData, uint32_t cubData, int eP2PSendType, int nChannel);
extern "C" __declspec(dllexport) bool SteamAPI_ISteamNetworking_IsP2PPacketAvailable(void* self, uint32_t* pcubMsgSize, int nChannel);
extern "C" __declspec(dllexport) bool SteamAPI_ISteamNetworking_ReadP2PPacket(void* self, void* pubDest, uint32_t cubDest, uint32_t* pcubMsgSize, uint64_t* psteamIDRemote, int nChannel);
extern "C" __declspec(dllexport) bool SteamAPI_ISteamNetworking_AcceptP2PSessionWithUser(void* self, uint64_t steamIDRemote);
extern "C" __declspec(dllexport) bool SteamAPI_ISteamNetworking_CloseP2PSessionWithUser(void* self, uint64_t steamIDRemote);

typedef void (*fn_SteamAPI_Shutdown_t)();
static fn_SteamAPI_Shutdown_t g_pfn_Shutdown = nullptr;
extern "C" __declspec(dllexport) void SteamAPI_Shutdown();

extern "C" __declspec(dllexport) void SteamAPI_RunCallbacks();
extern "C" __declspec(dllexport) void SteamAPI_ManualDispatch_RunFrame(uint32_t hSteamPipe);
extern "C" __declspec(dllexport) bool SteamAPI_ManualDispatch_GetNextCallback(uint32_t hSteamPipe, void* pCallbackMsg);
extern "C" __declspec(dllexport) void SteamAPI_ManualDispatch_FreeLastCallback(uint32_t hSteamPipe);
extern "C" __declspec(dllexport) bool SteamAPI_ManualDispatch_GetAPICallResult(uint32_t hSteamPipe, uint64_t hSteamAPICall, void* pCallback, int cubCallback, int iCallbackExpected, bool* pbFailed);
extern "C" __declspec(dllexport) uint32_t SteamAPI_ISteamUser_GetAuthSessionTicket(void* self, void* pTicket, int cbMaxTicket, uint32_t* pcbTicket);
extern "C" __declspec(dllexport) uint32_t SteamAPI_ISteamUser_GetAuthTicketForWebApi(void* self, const char* pchIdentity);

extern "C" __declspec(dllexport) uint64_t SteamAPI_ISteamMatchmaking_RequestLobbyList(void* self);
extern "C" __declspec(dllexport) uint64_t SteamAPI_ISteamMatchmaking_CreateLobby(void* self, int eLobbyType, int cMaxMembers);
extern "C" __declspec(dllexport) uint64_t SteamAPI_ISteamMatchmaking_JoinLobby(void* self, uint64_t steamIDLobby);
extern "C" __declspec(dllexport) bool SteamAPI_ISteamMatchmaking_SetLobbyData(void* self, uint64_t steamIDLobby, const char* pchKey, const char* pchValue);
extern "C" __declspec(dllexport) void SteamAPI_ISteamMatchmaking_LeaveLobby(void* self, uint64_t steamIDLobby);
extern "C" __declspec(dllexport) bool SteamAPI_ISteamMatchmaking_InviteUserToLobby(void* self, uint64_t steamIDLobby, uint64_t steamIDInvitee);
extern "C" __declspec(dllexport) const char* SteamAPI_ISteamMatchmaking_GetLobbyMemberData(void* self, uint64_t steamIDLobby, uint64_t steamIDUser, const char* pchKey);
extern "C" __declspec(dllexport) void SteamAPI_ISteamMatchmaking_AddRequestLobbyListStringFilter(void* self, const char* pchKeyToMatch, const char* pchValueToMatch, int eComparisonType);
extern "C" __declspec(dllexport) void SteamAPI_ISteamMatchmaking_AddRequestLobbyListNumericalFilter(void* self, const char* pchKeyToMatch, int nValueToMatch, int eComparisonType);
extern "C" __declspec(dllexport) void SteamAPI_ISteamMatchmaking_AddRequestLobbyListNearValueFilter(void* self, const char* pchKeyToMatch, int nValueToBeCloseTo);
extern "C" __declspec(dllexport) void SteamAPI_ISteamMatchmaking_AddRequestLobbyListFilterSlotsAvailable(void* self, int nSlotsAvailable);
extern "C" __declspec(dllexport) void SteamAPI_ISteamMatchmaking_AddRequestLobbyListDistanceFilter(void* self, int eLobbyDistanceFilter);
extern "C" __declspec(dllexport) void SteamAPI_ISteamMatchmaking_AddRequestLobbyListResultCountFilter(void* self, int cMaxResults);
extern "C" __declspec(dllexport) void SteamAPI_ISteamMatchmaking_AddRequestLobbyListCompatibleMembersFilter(void* self, uint64_t steamIDLobby);
extern "C" __declspec(dllexport) uint64_t SteamAPI_ISteamMatchmaking_GetLobbyByIndex(void* self, int iLobby);
extern "C" __declspec(dllexport) const char* SteamAPI_ISteamMatchmaking_GetLobbyData(void* self, uint64_t steamIDLobby, const char* pchKey);
extern "C" __declspec(dllexport) int SteamAPI_ISteamMatchmaking_GetLobbyDataCount(void* self, uint64_t steamIDLobby);
extern "C" __declspec(dllexport) bool SteamAPI_ISteamMatchmaking_GetLobbyDataByIndex(void* self, uint64_t steamIDLobby, int iLobbyData, char* pchKey, int cchKeyBufferSize, char* pchValue, int cchValueBufferSize);

typedef uint64_t(*fn_SteamAPI_ISteamMatchmaking_JoinLobby_t)(void* self, uint64_t steamIDLobby);
static fn_SteamAPI_ISteamMatchmaking_JoinLobby_t g_pfn_JoinLobby = nullptr;
static fn_SteamAPI_ISteamMatchmaking_SetLobbyData_t g_pfn_SetLobbyData = nullptr;
static fn_SteamAPI_ISteamMatchmaking_RequestLobbyList_t g_pfn_RequestLobbyList = nullptr;
static fn_SteamAPI_ISteamMatchmaking_AddRequestLobbyListStringFilter_t g_pfn_AddRequestLobbyListStringFilter = nullptr;
static fn_SteamAPI_ISteamMatchmaking_AddRequestLobbyListDistanceFilter_t g_pfn_AddRequestLobbyListDistanceFilter = nullptr;
typedef void(*fn_SteamAPI_ISteamMatchmaking_AddRequestLobbyListNumericalFilter_t)(void* self, const char* pchKeyToMatch, int nValueToMatch, int eComparisonType);
typedef void(*fn_SteamAPI_ISteamMatchmaking_AddRequestLobbyListNearValueFilter_t)(void* self, const char* pchKeyToMatch, int nValueToBeCloseTo);
typedef void(*fn_SteamAPI_ISteamMatchmaking_AddRequestLobbyListFilterSlotsAvailable_t)(void* self, int nSlotsAvailable);
typedef void(*fn_SteamAPI_ISteamMatchmaking_AddRequestLobbyListResultCountFilter_t)(void* self, int cMaxResults);
typedef void(*fn_SteamAPI_ISteamMatchmaking_AddRequestLobbyListCompatibleMembersFilter_t)(void* self, uint64_t steamIDLobby);
typedef uint64_t(*fn_SteamAPI_ISteamMatchmaking_GetLobbyByIndex_t)(void* self, int iLobby);
typedef const char*(*fn_SteamAPI_ISteamMatchmaking_GetLobbyData_t)(void* self, uint64_t steamIDLobby, const char* pchKey);
typedef int(*fn_SteamAPI_ISteamMatchmaking_GetLobbyDataCount_t)(void* self, uint64_t steamIDLobby);
typedef bool(*fn_SteamAPI_ISteamMatchmaking_GetLobbyDataByIndex_t)(void* self, uint64_t steamIDLobby, int iLobbyData, char* pchKey, int cchKeyBufferSize, char* pchValue, int cchValueBufferSize);

static fn_SteamAPI_ISteamMatchmaking_AddRequestLobbyListNumericalFilter_t g_pfn_AddRequestLobbyListNumericalFilter = nullptr;
static fn_SteamAPI_ISteamMatchmaking_AddRequestLobbyListNearValueFilter_t g_pfn_AddRequestLobbyListNearValueFilter = nullptr;
static fn_SteamAPI_ISteamMatchmaking_AddRequestLobbyListFilterSlotsAvailable_t g_pfn_AddRequestLobbyListFilterSlotsAvailable = nullptr;
static fn_SteamAPI_ISteamMatchmaking_AddRequestLobbyListResultCountFilter_t g_pfn_AddRequestLobbyListResultCountFilter = nullptr;
static fn_SteamAPI_ISteamMatchmaking_AddRequestLobbyListCompatibleMembersFilter_t g_pfn_AddRequestLobbyListCompatibleMembersFilter = nullptr;
static fn_SteamAPI_ISteamMatchmaking_GetLobbyByIndex_t g_pfn_GetLobbyByIndex = nullptr;
static fn_SteamAPI_ISteamMatchmaking_GetLobbyData_t g_pfn_GetLobbyDataFlat = nullptr;
static fn_SteamAPI_ISteamMatchmaking_GetLobbyDataCount_t g_pfn_GetLobbyDataCountFlat = nullptr;
static fn_SteamAPI_ISteamMatchmaking_GetLobbyDataByIndex_t g_pfn_GetLobbyDataByIndexFlat = nullptr;

typedef void(*fn_SteamAPI_ISteamMatchmaking_LeaveLobby_t)(void* self, uint64_t steamIDLobby);
static fn_SteamAPI_ISteamMatchmaking_LeaveLobby_t g_pfn_LeaveLobby = nullptr;

typedef bool(*fn_SteamAPI_ISteamMatchmaking_InviteUserToLobby_t)(void* self, uint64_t steamIDLobby, uint64_t steamIDInvitee);
static fn_SteamAPI_ISteamMatchmaking_InviteUserToLobby_t g_pfn_InviteUserToLobby = nullptr;

typedef const char*(*fn_GetLobbyMemberData_t)(void* self, uint64_t steamIDLobby, uint64_t steamIDUser, const char* pchKey);
static fn_GetLobbyMemberData_t g_pfn_GetLobbyMemberData = nullptr;

typedef void(*fn_SteamAPI_ManualDispatch_FreeLastCallback_t)(uint32_t hSteamPipe);
static fn_SteamAPI_ManualDispatch_FreeLastCallback_t g_pfn_ManualDispatch_FreeLastCallback = nullptr;

typedef void* (*fn_SteamInternal_FindOrCreateUserInterface_t)(uint32_t hSteamUser, const char* pszVersion);
static fn_SteamInternal_FindOrCreateUserInterface_t g_pfn_FindOrCreateUserInterface = nullptr;

typedef void* (*fn_SteamInternal_CreateInterface_t)(const char* pszVersion);
static fn_SteamInternal_CreateInterface_t g_pfn_SteamInternal_CreateInterface = nullptr;

typedef void(*fn_SteamAPI_RegisterCallResult_t)(void* pCallback, uint64_t hAPICall);
static fn_SteamAPI_RegisterCallback_t g_pfn_RegisterCallback = nullptr;
static fn_SteamAPI_RegisterCallResult_t g_pfn_RegisterCallResult = nullptr;
static fn_SteamAPI_ISteamFriends_SetRichPresence_t g_pfn_SetRichPresence = nullptr;

static fn_GetNumLobbyMembers_t    g_pfn_GetNumLobbyMembers    = nullptr;
static fn_GetLobbyMemberByIndex_t g_pfn_GetLobbyMemberByIndex = nullptr;
static fn_GetLobbyOwner_t         g_pfn_GetLobbyOwner         = nullptr;
static fn_GetLobbyData_t          g_pfn_GetLobbyData          = nullptr;

// Currently tracked Steam lobby ID (for peer scanning)
static uint64_t g_activeLobbyID = 0;
static uint64_t g_hostedLobbyID = 0;
static uint64_t g_capturedSteamID = 0;

// Forward declaration (defined later in this file)
void ReFixLog(const char* fmt, ...);
extern "C" void ReFix_NotifyLobbyID(uint64_t lobbyID);

#pragma pack(push, 8)
struct LobbyCreated_t {
    enum { k_iCallback = 513 };
    int32_t m_eResult;       // 0x00: 1 = k_EResultOK
    uint64_t m_ulSteamIDLobby; // 0x08: 64-bit Steam ID of created lobby
};

// LobbyEnter_t: fired when the local user joins a lobby (iCallback=504)
// GodotSteam's steam-multiplayer-peer listens for this to know join succeeded,
// then calls ISteamNetworkingSockets::ConnectP2P(hostSteamID, 0).
struct LobbyEnter_t {
    enum { k_iCallback = 504 };
    uint64_t m_ulSteamIDLobby;  // 0x00: lobby entered
    uint32_t m_rgfChatPermissions; // 0x08
    bool     m_bLocked;         // 0x0C
    uint32_t m_EChatRoomEnterResponse; // 0x10: 1=success
};
#pragma pack(pop)

static uint64_t ExtractLobbyIDFromParam(void* pvParam, const char* srcName) {
    if (!pvParam) return 0;

    uint8_t* b = (uint8_t*)pvParam;
    uint32_t* u32 = (uint32_t*)pvParam;
    uint64_t* u64 = (uint64_t*)pvParam;

    ReFixLog("%s pvParam RAW DUMP: u32[0]=%u (0x%X), u32[1]=%u (0x%X), u32[2]=%u (0x%X), u32[3]=%u (0x%X)",
             srcName, u32[0], u32[0], u32[1], u32[1], u32[2], u32[2], u32[3], u32[3]);
    ReFixLog("  Bytes[0..15]: %02X %02X %02X %02X | %02X %02X %02X %02X | %02X %02X %02X %02X | %02X %02X %02X %02X",
             b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7], b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15]);

    uint64_t foundLobbyID = 0;

    // Standard 8-byte aligned struct: m_eResult (0..3), pad (4..7), m_ulSteamIDLobby (8..15)
    LobbyCreated_t* pStandard = (LobbyCreated_t*)pvParam;
    if (pStandard->m_ulSteamIDLobby != 0) {
        foundLobbyID = pStandard->m_ulSteamIDLobby;
        ReFixLog("  -> Extracted LobbyID (pack 8): %llu", foundLobbyID);
    }

    // 4-byte packed struct: m_eResult (0..3), m_ulSteamIDLobby (4..11)
    if (foundLobbyID == 0) {
        uint64_t packed4ID = *(uint64_t*)(b + 4);
        if (packed4ID != 0) {
            foundLobbyID = packed4ID;
            ReFixLog("  -> Extracted LobbyID (pack 4): %llu", foundLobbyID);
        }
    }

    // Direct scan across first 24 bytes for valid 64-bit Steam ID (> 100000000000000ULL)
    if (foundLobbyID == 0) {
        for (int i = 0; i < 3; i++) {
            if (u64[i] > 100000000000000ULL) {
                foundLobbyID = u64[i];
                ReFixLog("  -> Extracted LobbyID via u64[%d] scan: %llu", i, foundLobbyID);
                break;
            }
        }
    }

    return foundLobbyID;
}

class CRefixLobbyCreatedCallResult {
public:
    void** m_pVtable;
    uint8_t m_nCallbackFlags;
    int32_t m_iCallback;
    uint64_t m_hAPICall;

    CRefixLobbyCreatedCallResult() {
        m_pVtable = *(void***)this;
        m_nCallbackFlags = 0;
        m_iCallback = LobbyCreated_t::k_iCallback;
        m_hAPICall = 0;
    }

    virtual void Run(void* pvParam) {
        if (!pvParam) return;
        uint64_t lobbyID = ExtractLobbyIDFromParam(pvParam, "CCallResult[LobbyCreated_t]");
        if (lobbyID != 0) {
            ReFix_NotifyLobbyID(lobbyID);
        }
    }

    virtual void Run(void* pvParam, bool bIOFailure, uint64_t hSteamAPICall) {
        Run(pvParam);
    }

    virtual int GetCallbackSizeBytes() {
        return sizeof(LobbyCreated_t);
    }
};

static CRefixLobbyCreatedCallResult g_lobbyCreatedCallResult;

// =============================================================================
// Scan lobby members and register P2P peer mappings
// Called whenever a lobby member joins or lobby data changes
// =============================================================================
// =============================================================================
// Godot (GodotSteam) - Synthetic LobbyEnter_t callback injection
// =============================================================================
// When EngineType=Godot, the game uses steam-multiplayer-peer.dll which
// listens for LobbyEnter_t (iCallback=504) to know the lobby join succeeded,
// and only then calls ISteamNetworkingSockets::ConnectP2P(hostSteamID, 0).
//
// When our lobby is synthetic (not a real Steam lobby), JoinLobby() returns
// without firing LobbyEnter_t - causing a timeout. We inject the callback
// manually so Godot can proceed with the P2P connection.
// =============================================================================
static bool g_godotIsEngine = false;  // Set to true once config is loaded and EngineType=Godot
static bool g_unrealIsEngine = false; // Set to true once config is loaded and EngineType=Unreal
static bool g_enableWinsockHooks = true; // Set to false if [P2P] EnableWinsockHooks=false
extern "C" void* SafeUnsupportedExportStub();
// Mode check now happens via NetworkModeManager

struct CRefixCallback {
    void** m_pVtable;
    uint8_t m_nCallbackFlags;
    int m_iCallback;
};

// Registered LobbyEnter_t callback pointers captured from the game
struct GodotCallbackEntry {
    void* pCallback;
    int iCallback;
};
static std::vector<GodotCallbackEntry> g_registeredCallbacks;
static std::mutex g_callbackMutex;

// Called from Intercepted_SteamAPI_RegisterCallback to track registered callbacks
static void TrackCallback(void* pCallback, int iCallback) {
    std::lock_guard<std::mutex> lg(g_callbackMutex);
    for (auto& e : g_registeredCallbacks) {
        if (e.pCallback == pCallback) { e.iCallback = iCallback; return; }
    }
    g_registeredCallbacks.push_back({ pCallback, iCallback });
}

static void UntrackCallback(void* pCallback) {
    std::lock_guard<std::mutex> lg(g_callbackMutex);
    for (auto it = g_registeredCallbacks.begin(); it != g_registeredCallbacks.end(); ) {
        if (it->pCallback == pCallback) {
            it = g_registeredCallbacks.erase(it);
        } else {
            ++it;
        }
    }
}

// Synthesize a LobbyEnter_t callback dispatch into all registered listeners
static void SynthesizeLobbyEnterCallback(uint64_t lobbyID) {
    if (!lobbyID) return;

    LobbyEnter_t evt;
    memset(&evt, 0, sizeof(evt));
    evt.m_ulSteamIDLobby         = lobbyID;
    evt.m_rgfChatPermissions     = 0;
    evt.m_bLocked                = false;
    evt.m_EChatRoomEnterResponse = 1; // k_EChatRoomEnterResponseSuccess

    ReFixLog("[Godot] SynthesizeLobbyEnterCallback: lobbyID=%llu, scanning registered callbacks", lobbyID);

    std::vector<GodotCallbackEntry> snapshot;
    {
        std::lock_guard<std::mutex> lg(g_callbackMutex);
        snapshot = g_registeredCallbacks;
    }

    int dispatched = 0;
    for (auto& entry : snapshot) {
        if (entry.iCallback != LobbyEnter_t::k_iCallback) continue;
        if (!entry.pCallback) continue;

        // The Steam callback object layout:
        // [0] vtable ptr  -> Run(void* pvParam) is vt[0]
        // Call Run(pvParam) via vtable slot 0
        void** vt = *(void***)entry.pCallback;
        if (!vt || !vt[0]) continue;

        using fn_Run_t = void(__thiscall*)(void*, void*);
        auto fn = (fn_Run_t)vt[0];
        fn(entry.pCallback, &evt);
        dispatched++;
        ReFixLog("[Godot]   -> Dispatched LobbyEnter_t to callback %p", entry.pCallback);
    }

    ReFixLog("[Godot] SynthesizeLobbyEnterCallback: dispatched to %d listeners", dispatched);
}

static void UpdateP2PPeers(uint64_t lobbyID) {
    if (!lobbyID) return;

    void* matchmaking = nullptr;
    typedef void* (*fn_SteamMatchmaking_t)();
    auto pfnMM = (fn_SteamMatchmaking_t)GetProcAddress((HMODULE)g_hOriginalDll,
        "SteamAPI_SteamMatchmaking_v009");
    if (!pfnMM) pfnMM = (fn_SteamMatchmaking_t)GetProcAddress((HMODULE)g_hOriginalDll,
        "SteamMatchmaking");
    if (pfnMM) matchmaking = pfnMM();
    if (!matchmaking) return;

    // Retrieve host IP from lobby data
    const char* serverIP = nullptr;
    if (g_pfn_GetLobbyData) {
        serverIP = g_pfn_GetLobbyData(matchmaking, lobbyID, "SERVER_IP");
        if (!serverIP || serverIP[0] == '\0')
            serverIP = g_pfn_GetLobbyData(matchmaking, lobbyID, "connect");
    }

    // Also register the lobby owner (Host)
    typedef uint64_t (*fn_GetLobbyOwner_t)(void*, uint64_t);
    auto pfnGetOwner = (fn_GetLobbyOwner_t)GetProcAddress((HMODULE)g_hOriginalDll,
        "SteamAPI_ISteamMatchmaking_GetLobbyOwner");
    if (pfnGetOwner) {
        uint64_t ownerID = pfnGetOwner(matchmaking, lobbyID);
        if (ownerID != 0) {
            uint32_t ownerIP = 0;
            if (serverIP && serverIP[0] != '\0') {
                struct in_addr addr;
                if (inet_pton(AF_INET, serverIP, &addr) == 1) {
                    ownerIP = ntohl(addr.s_addr);
                }
            }
            if (ownerIP == 0) {
                ownerIP = 0x0A000001u | (uint32_t)(ownerID & 0x00FFFFFFu);
            }
            if (!g_godotIsEngine && g_enableWinsockHooks) {
                SteamP2PHook::RegisterPeer(ownerID, ownerIP);
            }
        }
    }

    if (!g_pfn_GetNumLobbyMembers || !g_pfn_GetLobbyMemberByIndex) return;
    int count = g_pfn_GetNumLobbyMembers(matchmaking, lobbyID);
    ReFixLog("UpdateP2PPeers: lobby=%llu members=%d (serverIP='%s')", lobbyID, count, serverIP ? serverIP : "");

    for (int i = 0; i < count; i++) {
        uint64_t memberID = g_pfn_GetLobbyMemberByIndex(matchmaking, lobbyID, i);
        if (!memberID) continue;

        // Resolve IP: use SERVER_IP from lobby data for the host; for other members
        // we derive a synthetic IP from their SteamID so sendto can find them.
        uint32_t ip4 = 0;
        if (serverIP && serverIP[0] != '\0') {
            // Parse the host IP
            struct in_addr addr;
            if (inet_pton(AF_INET, serverIP, &addr) == 1) {
                ip4 = ntohl(addr.s_addr);
            }
        }
        if (ip4 == 0) {
            // Synthetic: use low 24 bits of SteamID offset from 10.x.x.x range
            ip4 = 0x0A000001u | (uint32_t)(memberID & 0x00FFFFFFu);
        }

        // Skip Winsock peer registration for Godot or if Winsock hooks are disabled
        if (!g_godotIsEngine && g_enableWinsockHooks) {
            SteamP2PHook::RegisterPeer(memberID, ip4);
        }
    }
}

static std::string GetExeDir() {
    char path[MAX_PATH];
    GetModuleFileNameA(NULL, path, MAX_PATH);
    std::string dir(path);
    size_t pos = dir.find_last_of("\\/");
    return (pos != std::string::npos) ? dir.substr(0, pos + 1) : ".\\";
}

static std::string GetProxyDllDir() {
    char path[MAX_PATH] = { 0 };
    if (g_hSelfModule) {
        GetModuleFileNameA(g_hSelfModule, path, MAX_PATH);
    } else {
        GetModuleFileNameA(NULL, path, MAX_PATH);
    }
    std::string dir(path);
    size_t pos = dir.find_last_of("\\/");
    return (pos != std::string::npos) ? dir.substr(0, pos + 1) : ".\\";
}

struct ReFixConfig {
    std::string gameName = "Shift At Midnight";
    std::string engineType = "Unity";

    std::string maskAppId = "480";
    uint32_t maskAppIdNum = 480;
    std::string realAppId = "";
    uint32_t realAppIdNum = 0;
    std::string language = "english";
    std::string getAppIdMode = "auto";
    bool bypassLicenseCheck = true;
    bool msStoreOfficial = false;

    bool enableLobbyFilter = false;
    char lobbyFilterKey[64] = "game_filter";
    char lobbyFilterValue[128] = "";
    bool overrideDistanceFilter = false;
    std::string lobbyDistanceFilterStr = "worldwide";
    uint32_t lobbyDistanceFilterEnum = 3;
    uint32_t maxLobbyResults = 50;

    bool overrideServerListAppId = false;
    uint32_t serverListAppIdNum = 0;

    bool enableOverlay = true;
    std::string overlayAppId = "480";

    std::string workshopAppId = "";
    uint32_t workshopAppIdNum = 0;
    bool autoCreateSteamAppIdFile = true;

    std::string playerName = "Player";
    std::string steamId = "";
    uint64_t steamIdNum = 0;

    bool enableLog = true;
    bool enableConsole = false;
    bool enableServerBrowser = true;
};

static ReFixConfig g_config;

static void LoadConfig() {
    if (g_configLoaded) return;
    g_configLoaded = true;

    std::string ini = GetExeDir() + "ReFix.ini";
    DWORD attrib = GetFileAttributesA(ini.c_str());
    if (attrib == INVALID_FILE_ATTRIBUTES) {
        ini = GetProxyDllDir() + "ReFix.ini";
        attrib = GetFileAttributesA(ini.c_str());
    }
    if (attrib == INVALID_FILE_ATTRIBUTES) {
        std::string cand = GetExeDir() + "..\\ReFix.ini";
        if (GetFileAttributesA(cand.c_str()) != INVALID_FILE_ATTRIBUTES) {
            ini = cand;
            attrib = 0;
        }
    }
    if (attrib == INVALID_FILE_ATTRIBUTES) {
        std::string cand = GetExeDir() + "..\\..\\ReFix.ini";
        if (GetFileAttributesA(cand.c_str()) != INVALID_FILE_ATTRIBUTES) {
            ini = cand;
            attrib = 0;
        }
    }

    ReFix::NetworkModeManager::LoadMode(ini);

    auto ReadBool = [&](const char* section, const char* key, bool defaultVal) -> bool {
        char buf[64];
        GetPrivateProfileStringA(section, key, defaultVal ? "true" : "false", buf, sizeof(buf), ini.c_str());
        return (_stricmp(buf, "true") == 0 || strcmp(buf, "1") == 0 || _stricmp(buf, "yes") == 0);
    };

    auto ReadString = [&](const char* section, const char* key, const char* defaultVal, char* outBuf, size_t outSize) {
        GetPrivateProfileStringA(section, key, defaultVal, outBuf, (DWORD)outSize, ini.c_str());
    };

    // [Online]
    char bufOnlineMode[64];
    ReadString("Online", "Mode", "valve", bufOnlineMode, sizeof(bufOnlineMode));
    // Mode check now happens via NetworkModeManager

    // [Game]
    char bufGameName[128], bufEngine[64];
    ReadString("Game", "GameName", "", bufGameName, sizeof(bufGameName));
    ReadString("Game", "EngineType", "Auto", bufEngine, sizeof(bufEngine));
    g_config.gameName = bufGameName;
    g_config.engineType = bufEngine;
    g_godotIsEngine = (_stricmp(g_config.engineType.c_str(), "Godot") == 0);
    g_unrealIsEngine = (_stricmp(g_config.engineType.c_str(), "Unreal") == 0);

    // Auto-detect engine if EngineType is "Auto" or empty
    if (!g_unrealIsEngine && !g_godotIsEngine && (_stricmp(g_config.engineType.c_str(), "Auto") == 0 || g_config.engineType.empty())) {
        if (UnrealDetect_IsUnrealProcess()) {
            g_unrealIsEngine = true;
            g_config.engineType = "Unreal";
            ReFixLog("EngineType auto-detected as Unreal Engine (Winsock P2P hooks will be installed)");
        } else {
            // Check for Godot by inspecting .pck files in exe directory
            char exePath[MAX_PATH] = { 0 };
            GetModuleFileNameA(NULL, exePath, MAX_PATH);
            std::string fullPath(exePath);
            size_t lastSlash = fullPath.find_last_of("\\/");
            std::string exeDir = (lastSlash != std::string::npos) ? fullPath.substr(0, lastSlash + 1) : "";

            WIN32_FIND_DATAA fd;
            HANDLE hFind = FindFirstFileA((exeDir + "*.pck").c_str(), &fd);
            if (hFind != INVALID_HANDLE_VALUE) {
                FindClose(hFind);
                g_godotIsEngine = true;
                g_config.engineType = "Godot";
                ReFixLog("EngineType auto-detected as Godot Engine (.pck package found)");
            } else {
                g_config.engineType = "Unity";
                ReFixLog("EngineType defaulted to Unity / Generic Engine");
            }
        }
    }

    // [Steam]
    char bufMask[64], bufReal[64], bufLang[64];
    ReadString("Steam", "MaskAppId", "480", bufMask, sizeof(bufMask));
    ReadString("Steam", "RealAppId", "", bufReal, sizeof(bufReal));
    ReadString("Steam", "Language", "english", bufLang, sizeof(bufLang));

    g_config.maskAppId = bufMask;
    g_config.maskAppIdNum = (uint32_t)atoi(bufMask);
    if (g_config.maskAppIdNum == 0) g_config.maskAppIdNum = 480;

    g_config.realAppId = bufReal;
    g_config.realAppIdNum = (uint32_t)atoi(bufReal);

    // If RealAppId is empty, 0, or default 480, check steam_appid.txt for game's actual AppID
    if (g_config.realAppId.empty() || g_config.realAppId == "0" || g_config.realAppId == "480") {
        std::string txtPaths[] = { GetExeDir() + "steam_appid.txt", GetProxyDllDir() + "steam_appid.txt", ".\\steam_appid.txt" };
        for (const auto& tp : txtPaths) {
            FILE* f = nullptr;
            fopen_s(&f, tp.c_str(), "r");
            if (f) {
                char abuf[64] = {0};
                if (fgets(abuf, sizeof(abuf), f)) {
                    std::string s(abuf);
                    s.erase(s.find_last_not_of(" \r\n\t") + 1);
                    s.erase(0, s.find_first_not_of(" \r\n\t"));
                    if (!s.empty() && s != "0" && s != "480") {
                        bool allDigits = true;
                        for (char c : s) if (!isdigit((unsigned char)c)) { allDigits = false; break; }
                        if (allDigits) {
                            g_config.realAppId = s;
                            g_config.realAppIdNum = (uint32_t)atoi(s.c_str());
                            fclose(f);
                            break;
                        }
                    }
                }
                fclose(f);
            }
        }
    }

    g_config.language = bufLang;
    ReFix_MultiInstanceConfigure(ReadBool("User", "AllowMultipleInstances", true));
    g_config.bypassLicenseCheck = ReadBool("Steam", "BypassLicenseCheck", true);
    {
        char bufMsMode[32] = "";
        ReadString("MicrosoftStore", "Mode", "emulated", bufMsMode, sizeof(bufMsMode));
        g_config.msStoreOfficial = (_stricmp(bufMsMode, "official") == 0);
    }

    char bufAppIdMode[32] = "";
    ReadString("Steam", "GetAppIdMode", "auto", bufAppIdMode, sizeof(bufAppIdMode));
    g_config.getAppIdMode = bufAppIdMode;

    // Sync legacy globals for full compatibility
    strcpy_s(g_maskAppId, sizeof(g_maskAppId), g_config.maskAppId.c_str());
    g_maskAppIdNum = g_config.maskAppIdNum;
    strcpy_s(g_realAppId, sizeof(g_realAppId), g_config.realAppId.c_str());
    g_realAppIdNum = g_config.realAppIdNum;
    strcpy_s(g_language, sizeof(g_language), g_config.language.c_str());

    // [Matchmaking]
    g_config.enableLobbyFilter = ReadBool("Matchmaking", "EnableLobbyFilter", false);
    ReadString("Matchmaking", "LobbyFilterKey", "game_filter", g_config.lobbyFilterKey, sizeof(g_config.lobbyFilterKey));
    ReadString("Matchmaking", "LobbyFilterValue", "", g_config.lobbyFilterValue, sizeof(g_config.lobbyFilterValue));

    // Also check legacy [Network] GameFilter
    char bufLegacyFilter[128] = "";
    ReadString("Network", "GameFilter", "", bufLegacyFilter, sizeof(bufLegacyFilter));
    if (bufLegacyFilter[0] != '\0') {
        strcpy_s(g_config.lobbyFilterValue, sizeof(g_config.lobbyFilterValue), bufLegacyFilter);
    }

    if (g_config.lobbyFilterValue[0] == '\0') {
        if (g_config.realAppIdNum != 0) {
            sprintf_s(g_config.lobbyFilterValue, sizeof(g_config.lobbyFilterValue), "%u", g_config.realAppIdNum);
        } else {
            strcpy_s(g_config.lobbyFilterValue, sizeof(g_config.lobbyFilterValue), "480");
        }
    }
    strcpy_s(g_gameFilterSP, sizeof(g_gameFilterSP), g_config.lobbyFilterValue);
    SetEnvironmentVariableA("REFIX_GAME_FILTER", g_gameFilterSP);

    g_config.overrideDistanceFilter = ReadBool("Matchmaking", "OverrideDistanceFilter", false);
    char bufDist[64];
    ReadString("Matchmaking", "LobbyDistanceFilter", "worldwide", bufDist, sizeof(bufDist));
    g_config.lobbyDistanceFilterStr = bufDist;
    if (_stricmp(bufDist, "close") == 0) g_config.lobbyDistanceFilterEnum = 0;
    else if (_stricmp(bufDist, "default") == 0) g_config.lobbyDistanceFilterEnum = 1;
    else if (_stricmp(bufDist, "far") == 0) g_config.lobbyDistanceFilterEnum = 2;
    else g_config.lobbyDistanceFilterEnum = 3; // worldwide

    g_config.maxLobbyResults = (uint32_t)GetPrivateProfileIntA("Matchmaking", "MaxLobbyResults", 50, ini.c_str());

    // [ServerBrowser]
    g_config.overrideServerListAppId = ReadBool("ServerBrowser", "OverrideServerListAppId", false);
    uint32_t sbAppId = (uint32_t)GetPrivateProfileIntA("ServerBrowser", "ServerListAppId", 0, ini.c_str());
    g_config.serverListAppIdNum = (sbAppId != 0) ? sbAppId : (g_config.realAppIdNum != 0 ? g_config.realAppIdNum : g_config.maskAppIdNum);

    // [Overlay]
    if (ReFix::NetworkModeManager::IsGoldbergBackendActive()) {
        g_config.enableOverlay = false;
    } else {
        g_config.enableOverlay = ReadBool("Overlay", "EnableOverlay", true);
    }
    char bufOverlayAppId[64];
    ReadString("Overlay", "OverlayAppId", "480", bufOverlayAppId, sizeof(bufOverlayAppId));
    g_config.overlayAppId = bufOverlayAppId;

    // [Workshop]
    char bufWorkshopAppId[64];
    ReadString("Workshop", "WorkshopAppId", "", bufWorkshopAppId, sizeof(bufWorkshopAppId));
    g_config.workshopAppId = bufWorkshopAppId;
    g_config.workshopAppIdNum = (uint32_t)atoi(bufWorkshopAppId);
    if (g_config.workshopAppIdNum == 0) g_config.workshopAppIdNum = (g_config.realAppIdNum != 0 ? g_config.realAppIdNum : g_config.maskAppIdNum);
    g_config.autoCreateSteamAppIdFile = ReadBool("Workshop", "AutoCreateSteamAppIdFile", true);

    // [User]
    char bufUser[128] = "";
    ReadString("User", "Name", "Player", bufUser, sizeof(bufUser));
    g_config.playerName = bufUser;

    char bufSteamId[64] = "";
    ReadString("User", "SteamId", "", bufSteamId, sizeof(bufSteamId));
    g_config.steamId = bufSteamId;
    if (bufSteamId[0] != '\0') {
        g_config.steamIdNum = _strtoui64(bufSteamId, nullptr, 10);
    }

    // [P2P]
    g_enableWinsockHooks = ReadBool("P2P", "EnableWinsockHooks", true);

    // [Debug]
    g_config.enableLog = ReadBool("Debug", "EnableLog", true);
    g_enableLogAllowed = g_config.enableLog;
    g_config.enableConsole = ReadBool("Debug", "EnableConsole", false);
    g_config.enableServerBrowser = ReadBool("Debug", "EnableServerBrowser", true);

    // [Mods]
    char modsEnabledStr[64] = "true";
    ReadString("Mods", "Enabled", "true", modsEnabledStr, sizeof(modsEnabledStr));
    bool modsEnabled = (_stricmp(modsEnabledStr, "true") == 0 || strcmp(modsEnabledStr, "1") == 0);

    char modsDevModeStr[64] = "false";
    ReadString("Mods", "DevMode", "false", modsDevModeStr, sizeof(modsDevModeStr));
    bool modsDevMode = (_stricmp(modsDevModeStr, "true") == 0 || strcmp(modsDevModeStr, "1") == 0);

    char modsDirBuf[MAX_PATH] = "";
    ReadString("Mods", "ModsDirectory", "", modsDirBuf, sizeof(modsDirBuf));

#if REFIX_LAN_EDITION
    if (modsEnabled) {
        std::string exeDir = GetExeDir();
        std::string modsDir = modsDirBuf[0] != '\0' ? modsDirBuf : "";
        if (modsDir.empty()) {
            std::string candidateMods = exeDir + "mods";
            std::string candidateRefixMods = exeDir + "refix_mods";
            DWORD attrMods = GetFileAttributesA(candidateMods.c_str());
            DWORD attrRefixMods = GetFileAttributesA(candidateRefixMods.c_str());
            if (attrMods != INVALID_FILE_ATTRIBUTES && (attrMods & FILE_ATTRIBUTE_DIRECTORY)) {
                modsDir = candidateMods;
            } else if (attrRefixMods != INVALID_FILE_ATTRIBUTES && (attrRefixMods & FILE_ATTRIBUTE_DIRECTORY)) {
                modsDir = candidateRefixMods;
            }
        }

        bool hasMods = false;
        if (!modsDir.empty()) {
            std::string searchPattern = modsDir + "\\*.rfmod";
            WIN32_FIND_DATAA fd;
            HANDLE hFind = FindFirstFileA(searchPattern.c_str(), &fd);
            if (hFind != INVALID_HANDLE_VALUE) {
                hasMods = true;
                FindClose(hFind);
            }
        }

        if (hasMods || modsDevMode) {
            refix::mods::ModHost::GetInstance().Initialize(modsDir.empty() ? (exeDir + "mods") : modsDir, modsDevMode);
            refix::mods::ModHost::GetInstance().OnPhase(refix::mods::ModPhase::Boot);
            refix::mods::ModHost::GetInstance().DiscoverAndLoad();
            refix::mods::ModHost::GetInstance().OnPhase(refix::mods::ModPhase::PreRefix);
            refix::mods::ModHost::GetInstance().OnPhase(refix::mods::ModPhase::PostRefix);
            refix::mods::ModHost::GetInstance().OnPhase(refix::mods::ModPhase::EngineReady);
        }
    }
#endif
}

void ReFixLog(const char* fmt, ...) {
    LoadConfig();
    va_list args;
    va_start(args, fmt);
    char buf[16384];
    // Truncate instead of vsprintf_s: an over-long message would trigger the CRT invalid-parameter
    // handler and fail-fast the whole game process (0xC0000409).
    _vsnprintf_s(buf, sizeof(buf), _TRUNCATE, fmt, args);
    va_end(args);

    HWND hCons = GetConsoleWindow();
    if (hCons) {
        printf("[SteamProxy] %s\n", buf);
        fflush(stdout);
    }

    if (!g_enableLogAllowed) return;

    static const std::string logPath = [] {
        char exePath[MAX_PATH] = {};
        GetModuleFileNameA(NULL, exePath, MAX_PATH);
        std::string p(exePath);
        size_t pos = p.find_last_of("\\/");
        return (pos != std::string::npos) ? p.substr(0, pos + 1) + "ReFix.log" : std::string("ReFix.log");
    }();

    SYSTEMTIME st;
    GetLocalTime(&st);
    // REFIX_LOG_VERBOSE=1: tag each line with pid/tid and the module that logged (multi-module diagnosis)
    static const bool verbose = []() {
        char v[8] = {};
        return GetEnvironmentVariableA("REFIX_LOG_VERBOSE", v, sizeof(v)) > 0 && v[0] == '1';
    }();
    char tag[MAX_PATH + 64] = {};
    if (verbose) {
        HMODULE self = nullptr;
        GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCSTR>(&ReFixLog), &self);
        char modPath[MAX_PATH] = {};
        GetModuleFileNameA(self, modPath, MAX_PATH);
        sprintf_s(tag, "[pid=%lu tid=%lu mod=%p %s] ", GetCurrentProcessId(), GetCurrentThreadId(), (void*)self, modPath);
    }
    char head[96];
    int hn = sprintf_s(head, "[%04d-%02d-%02d %02d:%02d:%02d.%03d] [%lu] ",
                       st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
                       GetCurrentProcessId());
    std::string line(head, hn > 0 ? static_cast<size_t>(hn) : 0);
    line += tag;
    line += buf;
    line += "\n";

    // One atomic append per line: the CRT "a" mode seeks then writes, so two processes sharing ReFix.log
    // (multi-instance on one PC) overwrote each other's lines.
    HANDLE hf = CreateFileA(logPath.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                            nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hf == INVALID_HANDLE_VALUE) return;
    // A log that is never trimmed grows for the whole session: past the cap only one notice is written.
    constexpr LONGLONG kLogCapBytes = 64LL * 1024 * 1024;
    LARGE_INTEGER size{};
    DWORD written = 0;
    if (!GetFileSizeEx(hf, &size) || size.QuadPart < kLogCapBytes) {
        WriteFile(hf, line.data(), static_cast<DWORD>(line.size()), &written, nullptr);
    } else {
        static std::atomic<bool> s_capNoted{ false };
        static const char kCapLine[] = "[ReFix] ReFix.log reached 64 MB; further lines are dropped. Delete it to log again.\n";
        if (!s_capNoted.exchange(true)) WriteFile(hf, kCapLine, sizeof(kCapLine) - 1, &written, nullptr);
    }
    CloseHandle(hf);
}

#pragma comment(lib, "advapi32.lib")

static bool InjectSteamOverlay() {
#ifdef _WIN64
    const char* overlayDllName = "GameOverlayRenderer64.dll";
#else
    const char* overlayDllName = "GameOverlayRenderer.dll";
#endif

    if (GetModuleHandleA(overlayDllName) != NULL) {
        ReFixLog("InjectSteamOverlay: '%s' is already loaded in process.", overlayDllName);
        return true;
    }

    char steamPath[MAX_PATH] = { 0 };
    DWORD pathSize = sizeof(steamPath);
    HKEY hKey = NULL;

    if (RegOpenKeyExA(HKEY_CURRENT_USER, "Software\\Valve\\Steam", 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        RegQueryValueExA(hKey, "SteamPath", NULL, NULL, (LPBYTE)steamPath, &pathSize);
        RegCloseKey(hKey);
    }

    if (steamPath[0] == '\0') {
        if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, "SOFTWARE\\WOW6432Node\\Valve\\Steam", 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
            pathSize = sizeof(steamPath);
            RegQueryValueExA(hKey, "InstallPath", NULL, NULL, (LPBYTE)steamPath, &pathSize);
            RegCloseKey(hKey);
        }
    }

    if (steamPath[0] == '\0') {
        if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, "SOFTWARE\\Valve\\Steam", 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
            pathSize = sizeof(steamPath);
            RegQueryValueExA(hKey, "InstallPath", NULL, NULL, (LPBYTE)steamPath, &pathSize);
            RegCloseKey(hKey);
        }
    }

    if (steamPath[0] == '\0') {
        ReFixLog("InjectSteamOverlay: Could not locate SteamPath in Registry.");
        return false;
    }

    std::string sPath(steamPath);
    for (size_t i = 0; i < sPath.size(); i++) {
        if (sPath[i] == '/') sPath[i] = '\\';
    }

    const char* targetAppId = g_config.overlayAppId.c_str();

    char pidStr[32];
    sprintf_s(pidStr, sizeof(pidStr), "%lu", GetCurrentProcessId());

    SetEnvironmentVariableA("SteamPath", sPath.c_str());
    SetEnvironmentVariableA("SteamAppId", targetAppId);
    SetEnvironmentVariableA("SteamGameId", targetAppId);
    SetEnvironmentVariableA("SteamOverlayGameId", targetAppId);
    SetEnvironmentVariableA("_SteamInjectionPIDs", pidStr);
    SetEnvironmentVariableA("ENABLE_STEAM_OVERLAY", "1");

    char eventName[128];
    sprintf_s(eventName, sizeof(eventName), "SteamOverlayRunning_%s", targetAppId);
    HANDLE hEvt = CreateEventA(NULL, TRUE, TRUE, eventName);
    (void)hEvt;

    std::string fullOverlayPath = sPath + "\\" + overlayDllName;
    ReFixLog("InjectSteamOverlay: Attempting to load '%s' (AppID=%s, PID=%s)...", fullOverlayPath.c_str(), targetAppId, pidStr);

    HMODULE hOverlay = LoadLibraryA(fullOverlayPath.c_str());
    if (hOverlay) {
        ReFixLog("InjectSteamOverlay: SUCCESS! Steam Overlay loaded successfully.");
        return true;
    } else {
        ReFixLog("InjectSteamOverlay: LoadLibraryA failed for '%s' (Error %lu)", fullOverlayPath.c_str(), GetLastError());
        return false;
    }
}

static void EnsureSteamAppIdFile(const char* appIdStr) {
    if (!g_config.autoCreateSteamAppIdFile) return;

    auto checkOrWriteAppId = [](const std::string& dir, const char* defaultAppId) {
        if (dir.empty()) return;
        std::string appIdPath = dir + "steam_appid.txt";
        FILE* fRead = nullptr;
        fopen_s(&fRead, appIdPath.c_str(), "r");
        if (fRead) {
            char buf[64] = {0};
            if (fgets(buf, sizeof(buf), fRead)) {
                fclose(fRead);
                std::string s(buf);
                s.erase(s.find_last_not_of(" \r\n\t") + 1);
                s.erase(0, s.find_first_not_of(" \r\n\t"));
                if (!s.empty() && s != "0") {
                    bool allDigits = true;
                    for (char c : s) {
                        if (!isdigit(static_cast<unsigned char>(c))) { allDigits = false; break; }
                    }
                    if (allDigits) {
                        if (s != "480" && (g_config.realAppId.empty() || g_config.realAppId == "480" || g_config.realAppId == "0")) {
                            g_config.realAppId = s;
                            g_config.realAppIdNum = (uint32_t)atoi(s.c_str());
                            g_realAppIdNum = g_config.realAppIdNum;
                            strcpy_s(g_realAppId, sizeof(g_realAppId), s.c_str());
                            SetEnvironmentVariableA("SteamAppId", s.c_str());
                            ReFixLog("EnsureSteamAppIdFile: Adopted existing AppID %s from %s", s.c_str(), appIdPath.c_str());
                            if (!ReFix::NetworkModeManager::IsOnline()) UnrealSteamEmu::AdoptAppId(g_config.realAppIdNum);
                        }
                        return; // Preserve existing valid steam_appid.txt
                    }
                }
            } else {
                fclose(fRead);
            }
        }

        const char* toWrite = (defaultAppId && defaultAppId[0] != '\0') ? defaultAppId : "480";
        FILE* fWrite = nullptr;
        fopen_s(&fWrite, appIdPath.c_str(), "w");
        if (fWrite) {
            fprintf(fWrite, "%s\n", toWrite);
            fclose(fWrite);
            ReFixLog("EnsureSteamAppIdFile: Created steam_appid.txt (%s) at %s", toWrite, appIdPath.c_str());
        }
    };

    checkOrWriteAppId(GetExeDir(), appIdStr);
    if (GetProxyDllDir() != GetExeDir()) {
        checkOrWriteAppId(GetProxyDllDir(), appIdStr);
    }
}

static void ApplySteamEnv() {
    LoadConfig();
    EnsureSteamAppIdFile(nullptr);
    uint32_t adopted = UnrealSteamEmu::GetAppID();
    std::string targetApp = (!g_config.realAppId.empty() && g_config.realAppId != "0") ? g_config.realAppId : g_config.maskAppId;
    if (adopted != 0 && adopted != 480) {
        targetApp = std::to_string(adopted);
    }
    if (targetApp.empty() || targetApp == "0") targetApp = "480";

    if (ReFix::NetworkModeManager::IsGoldbergBackendActive()) {
        SetEnvironmentVariableA("SteamAppId", targetApp.c_str());
        SetEnvironmentVariableA("SteamGameId", targetApp.c_str());
        SetEnvironmentVariableA("SteamOverlayGameId", targetApp.c_str());
        SetEnvironmentVariableA("STEAM_COMPAT_APP_ID", targetApp.c_str());
        EnsureSteamAppIdFile(targetApp.c_str());
        ReFixLog("ApplySteamEnv (Goldberg LAN): AppId=%s", targetApp.c_str());
    } else {
        SetEnvironmentVariableA("SteamAppId", targetApp.c_str());
        SetEnvironmentVariableA("SteamGameId", targetApp.c_str());
        SetEnvironmentVariableA("SteamOverlayGameId", targetApp.c_str());
        SetEnvironmentVariableA("STEAM_COMPAT_APP_ID", targetApp.c_str());
        EnsureSteamAppIdFile(targetApp.c_str());
        ReFixLog("ApplySteamEnv (Valve Online): AppId=%s (mask=%s)", targetApp.c_str(), g_config.maskAppId.c_str());
    }

    if (!g_config.language.empty()) {
        SetEnvironmentVariableA("SteamLanguage", g_config.language.c_str());
    }
}

// =============================================================================
// VTABLE HOOKING SYSTEM (MinHook on ISteamMatchmaking, ISteamMatchmakingServers, etc.)
// =============================================================================

typedef uint64_t(*fn_VTable_RequestLobbyList_t)(void* self);
typedef void(*fn_VTable_AddStringFilter_t)(void* self, const char* pchKeyToMatch, const char* pchValueToMatch, int eComparisonType);
typedef void(*fn_VTable_AddNumericalFilter_t)(void* self, const char* pchKeyToMatch, int nValueToMatch, int eComparisonType);
typedef void(*fn_VTable_AddNearValueFilter_t)(void* self, const char* pchKeyToMatch, int nValueToBeCloseTo);
typedef void(*fn_VTable_AddFilterSlotsAvailable_t)(void* self, int nSlotsAvailable);
typedef void(*fn_VTable_AddDistanceFilter_t)(void* self, int eLobbyDistanceFilter);
typedef void(*fn_VTable_AddResultCountFilter_t)(void* self, int cMaxResults);
typedef void(*fn_VTable_AddCompatibleMembersFilter_t)(void* self, uint64_t steamIDLobby);
typedef uint64_t(*fn_VTable_GetLobbyByIndex_t)(void* self, int iLobby);
typedef uint64_t(*fn_VTable_CreateLobby_t)(void* self, int eLobbyType, int cMaxMembers);
typedef uint64_t(*fn_VTable_JoinLobby_t)(void* self, uint64_t steamIDLobby);
typedef bool(*fn_VTable_SetLobbyData_t)(void* self, uint64_t steamIDLobby, const char* pchKey, const char* pchValue);
typedef void(*fn_VTable_LeaveLobby_t)(void* self, uint64_t steamIDLobby);
typedef bool(*fn_VTable_InviteUserToLobby_t)(void* self, uint64_t steamIDLobby, uint64_t steamIDInvitee);
typedef const char*(*fn_VTable_GetLobbyData_t)(void* self, uint64_t steamIDLobby, const char* pchKey);
typedef int(*fn_VTable_GetLobbyDataCount_t)(void* self, uint64_t steamIDLobby);
typedef bool(*fn_VTable_GetLobbyDataByIndex_t)(void* self, uint64_t steamIDLobby, int iLobbyData, char* pchKey, int cchKeyBufferSize, char* pchValue, int cchValueBufferSize);
typedef const char*(*fn_VTable_GetLobbyMemberData_t)(void* self, uint64_t steamIDLobby, uint64_t steamIDUser, const char* pchKey);

typedef void*(*fn_VTable_RequestInternetServerList_t)(void* self, uint32_t iApp, void** ppchFilters, uint32_t nFilters, void* pResponse);
typedef void*(*fn_VTable_RequestLANServerList_t)(void* self, uint32_t iApp, void* pResponse);

typedef uint32_t(*fn_VTable_GetAppID_t)(void* self);
typedef bool(*fn_VTable_BIsSubscribedApp_t)(void* self, uint32_t appID);
typedef bool(*fn_VTable_BIsDlcInstalled_t)(void* self, uint32_t appID);

typedef uint32_t(*fn_VTable_GetNumSubscribedItems_t)(void* self);
typedef uint32_t(*fn_VTable_GetSubscribedItems_t)(void* self, uint64_t* pvecPublishedFileID, uint32_t cMaxEntries);
typedef bool(*fn_VTable_GetItemInstallInfo_t)(void* self, uint64_t nPublishedFileID, uint64_t* punSizeOnDisk, char* pchFolder, uint32_t cchFolderSize, uint32_t* punTimeStamp);
typedef void(*fn_VTable_ActivateGameOverlayInviteDialog_t)(void* self, uint64_t steamIDLobby);
typedef bool(*fn_VTable_SetRichPresence_t)(void* self, const char* pchKey, const char* pchValue);

static fn_VTable_RequestLobbyList_t g_orig_VTable_RequestLobbyList = nullptr;
static fn_VTable_AddStringFilter_t g_orig_VTable_AddStringFilter = nullptr;
static fn_VTable_AddNumericalFilter_t g_orig_VTable_AddNumericalFilter = nullptr;
static fn_VTable_AddNearValueFilter_t g_orig_VTable_AddNearValueFilter = nullptr;
static fn_VTable_AddFilterSlotsAvailable_t g_orig_VTable_AddFilterSlotsAvailable = nullptr;
static fn_VTable_AddDistanceFilter_t g_orig_VTable_AddDistanceFilter = nullptr;
static fn_VTable_AddResultCountFilter_t g_orig_VTable_AddResultCountFilter = nullptr;
static fn_VTable_AddCompatibleMembersFilter_t g_orig_VTable_AddCompatibleMembersFilter = nullptr;
static fn_VTable_GetLobbyByIndex_t g_orig_VTable_GetLobbyByIndex = nullptr;
static fn_VTable_CreateLobby_t g_orig_VTable_CreateLobby = nullptr;
static fn_VTable_JoinLobby_t g_orig_VTable_JoinLobby = nullptr;
static fn_VTable_SetLobbyData_t g_orig_VTable_SetLobbyData = nullptr;
static fn_VTable_LeaveLobby_t g_orig_VTable_LeaveLobby = nullptr;
static fn_VTable_InviteUserToLobby_t g_orig_VTable_InviteUserToLobby = nullptr;
static fn_VTable_GetLobbyData_t g_orig_VTable_GetLobbyData = nullptr;
static fn_VTable_GetLobbyDataCount_t g_orig_VTable_GetLobbyDataCount = nullptr;
static fn_VTable_GetLobbyDataByIndex_t g_orig_VTable_GetLobbyDataByIndex = nullptr;
static fn_VTable_GetLobbyMemberData_t g_orig_VTable_GetLobbyMemberData = nullptr;

static fn_VTable_RequestInternetServerList_t g_orig_VTable_RequestInternetServerList = nullptr;
static fn_VTable_RequestLANServerList_t g_orig_VTable_RequestLANServerList = nullptr;

static fn_VTable_GetAppID_t g_orig_VTable_GetAppID = nullptr;
static fn_VTable_BIsSubscribedApp_t g_orig_VTable_BIsSubscribedApp = nullptr;
static fn_VTable_BIsDlcInstalled_t g_orig_VTable_BIsDlcInstalled = nullptr;

static fn_VTable_GetNumSubscribedItems_t g_orig_VTable_GetNumSubscribedItems = nullptr;
static fn_VTable_GetSubscribedItems_t g_orig_VTable_GetSubscribedItems = nullptr;
static fn_VTable_GetItemInstallInfo_t g_orig_VTable_GetItemInstallInfo = nullptr;
static fn_VTable_ActivateGameOverlayInviteDialog_t g_orig_VTable_ActivateGameOverlayInviteDialog = nullptr;
typedef bool(*fn_VTable_InviteUserToGame_t)(void* self, uint64_t steamIDFriend, const char* pchConnectString);
static fn_VTable_InviteUserToGame_t g_orig_VTable_InviteUserToGame = nullptr;
static fn_VTable_SetRichPresence_t g_orig_VTable_SetRichPresence = nullptr;

struct ReFix_FriendGameInfo_t {
    uint64_t m_gameID;
    uint32_t m_unGameIP;
    uint16_t m_usGamePort;
    uint16_t m_usQueryPort;
    uint64_t m_steamIDLobby;
};

typedef bool (*fn_VTable_GetFriendGamePlayed_t)(void* self, uint64_t steamIDFriend, void* pFriendGameInfo);
static fn_VTable_GetFriendGamePlayed_t g_orig_VTable_GetFriendGamePlayed = nullptr;

typedef bool (*fn_Flat_GetFriendGamePlayed_t)(void* self, uint64_t steamIDFriend, void* pFriendGameInfo);
static fn_Flat_GetFriendGamePlayed_t g_pfn_Flat_GetFriendGamePlayed = nullptr;

// === ISteamNetworkingUtils relay hook (fix: 'Checking Steam Relay...' hang) ===
// k_ESteamNetworkingAvailability_Current = 100 (in official Steam SDK & Steamworks.NET)
// ISteamNetworkingUtils vtable (v003+): [0]=AllocateMessage, [1]=GetRelayNetworkStatus
typedef int(__thiscall* fn_VTable_GetRelayNetworkStatus_t)(void* self, void* pDetails);
static fn_VTable_GetRelayNetworkStatus_t g_orig_VTable_GetRelayNetworkStatus = nullptr;

// =============================================================================
// ISteamNetworkingUtils::GetRelayNetworkStatus Hook
// =============================================================================
// Fixes the "Checking Steam Relay..." infinite hang for games using
// ISteamNetworkingSockets (spacewar / AppID 480 and similar).
//
// Root cause: the real Steam SDR network takes 1-5s to initialize after
// SteamAPI_Init(). Games polling GetRelayNetworkStatus() immediately, or
// waiting for SteamRelayNetworkStatus_t with m_eAvail==Current(100), hang.
//
// Fix: always return k_ESteamNetworkingAvailability_Current(100). The real
// SDR init continues in background; the game proceeds immediately.
// GENERAL: applies to ALL games using ISteamNetworkingUtils.
// =============================================================================
struct ReFix_SteamRelayNetworkStatus_t {
    int  m_eAvail;
    int  m_bPingMeasurementInProgress;
    int  m_eAvailNetworkConfig;
    int  m_eAvailAnyRelay;
    char m_debugMsg[256];
};
static const int k_eRelayAvail_Current = 100;
static DWORD g_steamInitTick = 0;

static int Hooked_ISteamNetworkingUtils_GetRelayNetworkStatus(
    void* self, void* pDetails)
{
    if (g_orig_VTable_GetRelayNetworkStatus)
        g_orig_VTable_GetRelayNetworkStatus(self, pDetails);
    
    DWORD elapsed = (g_steamInitTick != 0) ? (GetTickCount() - g_steamInitTick) : 1000;
    int avail = (!ReFix::NetworkModeManager::IsOnline() || elapsed >= 500) ? k_eRelayAvail_Current : 3;

    if (pDetails) {
        auto* d = static_cast<ReFix_SteamRelayNetworkStatus_t*>(pDetails);
        d->m_eAvail = avail;
        d->m_bPingMeasurementInProgress = (avail == 3) ? 1 : 0;
        d->m_eAvailNetworkConfig = avail;
        d->m_eAvailAnyRelay = avail;
        if (d->m_debugMsg[0] == '\0')
            strncpy_s(d->m_debugMsg, sizeof(d->m_debugMsg), (avail == 100) ? "OK (ReFix)" : "Connecting (ReFix)", _TRUNCATE);
    }
    return avail;
}

static bool HookVTableMethod(void* pInterface, int vtableIndex, void* pHookFn, void** ppOriginalFn) {
    if (!pInterface) return false;
    void** vtable = *(void***)pInterface;
    if (!vtable || !vtable[vtableIndex]) return false;

    void* pTarget = vtable[vtableIndex];
    if (pTarget == pHookFn) return true; // Already hooked

    if (ppOriginalFn && *ppOriginalFn == nullptr) {
        *ppOriginalFn = pTarget;
    }

    DWORD oldProtect = 0;
    if (VirtualProtect(&vtable[vtableIndex], sizeof(void*), PAGE_READWRITE, &oldProtect)) {
        vtable[vtableIndex] = pHookFn;
        VirtualProtect(&vtable[vtableIndex], sizeof(void*), oldProtect, &oldProtect);
        ReFixLog("VTable Hook Installed: Interface %p index %d (Original %p -> Hook %p)",
                 pInterface, vtableIndex, pTarget, pHookFn);
        return true;
    }
    return false;
}

static bool IsWorkshopItemCompatible(void* pUGC, uint64_t nPublishedFileID) {
    if (!pUGC || !g_orig_VTable_GetItemInstallInfo) return true;
    uint64_t sizeOnDisk = 0;
    char folder[MAX_PATH] = { 0 };
    uint32_t timestamp = 0;
    if (!g_orig_VTable_GetItemInstallInfo(pUGC, nPublishedFileID, &sizeOnDisk, folder, sizeof(folder), &timestamp)) {
        return true;
    }
    if (folder[0] == '\0') return true;

    std::string folderStr(folder);
    if (folderStr.back() != '\\' && folderStr.back() != '/') folderStr += "\\";

    char appidBuf[64] = { 0 };
    std::string refixAppIdFile = folderStr + "refix_appid.txt";
    FILE* f = nullptr;
    fopen_s(&f, refixAppIdFile.c_str(), "r");
    if (!f) {
        std::string steamAppIdFile = folderStr + "steam_appid.txt";
        fopen_s(&f, steamAppIdFile.c_str(), "r");
    }
    if (f) {
        if (fgets(appidBuf, sizeof(appidBuf), f)) {
            uint32_t fileAppId = (uint32_t)atoi(appidBuf);
            fclose(f);
            if (fileAppId != 0 && g_config.realAppIdNum != 0 && fileAppId != g_config.realAppIdNum) {
                ReFixLog("IsWorkshopItemCompatible: Item %llu belongs to AppID %u, skipping (realAppId=%u)",
                         nPublishedFileID, fileAppId, g_config.realAppIdNum);
                return false;
            }
        } else {
            fclose(f);
        }
    }
    return true;
}

static uint32_t Hooked_ISteamUGC_GetSubscribedItems(void* self, uint64_t* pvecPublishedFileID, uint32_t cMaxEntries) {
    if (!g_orig_VTable_GetSubscribedItems) return 0;
    uint32_t count = g_orig_VTable_GetSubscribedItems(self, pvecPublishedFileID, cMaxEntries);
    if (count == 0 || !pvecPublishedFileID) return count;

    uint32_t validCount = 0;
    for (uint32_t i = 0; i < count; i++) {
        if (IsWorkshopItemCompatible(self, pvecPublishedFileID[i])) {
            pvecPublishedFileID[validCount++] = pvecPublishedFileID[i];
        }
    }
    ReFixLog("ISteamUGC::GetSubscribedItems Hook: total=%u, compatible=%u", count, validCount);
    return validCount;
}

static uint32_t Hooked_ISteamUGC_GetNumSubscribedItems(void* self) {
    if (!g_orig_VTable_GetNumSubscribedItems) return 0;
    if (!g_orig_VTable_GetSubscribedItems) return g_orig_VTable_GetNumSubscribedItems(self);

    uint32_t total = g_orig_VTable_GetNumSubscribedItems(self);
    if (total == 0) return 0;

    std::vector<uint64_t> items(total);
    uint32_t fetched = g_orig_VTable_GetSubscribedItems(self, items.data(), total);
    uint32_t validCount = 0;
    for (uint32_t i = 0; i < fetched; i++) {
        if (IsWorkshopItemCompatible(self, items[i])) {
            validCount++;
        }
    }
    ReFixLog("ISteamUGC::GetNumSubscribedItems Hook: total=%u, compatible=%u", total, validCount);
    return validCount;
}

static void Hooked_ISteamFriends_ActivateGameOverlayInviteDialog(void* self, uint64_t steamIDLobby) {
    uint64_t target = steamIDLobby;
    if (g_activeLobbyID != 0 && steamIDLobby != g_activeLobbyID) {
        ReFixLog("ISteamFriends::ActivateGameOverlayInviteDialog Hook: retargeting %llu -> Steam lobby %llu",
                 steamIDLobby, g_activeLobbyID);
        target = g_activeLobbyID;
    } else {
        ReFixLog("ISteamFriends::ActivateGameOverlayInviteDialog Hook called for lobby=%llu", steamIDLobby);
    }
    if (g_orig_VTable_ActivateGameOverlayInviteDialog) {
        g_orig_VTable_ActivateGameOverlayInviteDialog(self, target);
    }
}

static bool Hooked_ISteamFriends_InviteUserToGame(void* self, uint64_t steamIDFriend, const char* pchConnectString) {
    char rebuilt[128] = {0};
    const char* connect = pchConnectString;
    if ((!connect || !*connect) && g_activeLobbyID != 0) {
        _snprintf_s(rebuilt, sizeof(rebuilt), _TRUNCATE, "+connect_lobby %llu", g_activeLobbyID);
        connect = rebuilt;
    }
    ReFixLog("ISteamFriends::InviteUserToGame Hook: friend=%llu connect='%s'%s",
             steamIDFriend, connect ? connect : "",
             (connect != pchConnectString) ? " (supplied by ReFix)" : "");
    if (g_orig_VTable_InviteUserToGame) {
        return g_orig_VTable_InviteUserToGame(self, steamIDFriend, connect);
    }
    return false;
}

static bool Hooked_ISteamFriends_SetRichPresence(void* self, const char* pchKey, const char* pchValue) {
    ReFixLog("ISteamFriends::SetRichPresence Hook: Key='%s', Value='%s'",
             pchKey ? pchKey : "", pchValue ? pchValue : "");
    UnrealSteamEmu::SetRichPresence(pchKey, pchValue);
    if (ReFix::NetworkModeManager::IsOnline() && g_orig_VTable_SetRichPresence && self) {
        return g_orig_VTable_SetRichPresence(self, pchKey, pchValue);
    }
    return true;
}

static bool DetectHeathenAsset() {
    if (g_config.realAppIdNum == 4001890 || g_config.realAppIdNum == 3070070) return true;
    std::string exeDir = GetExeDir();
    WIN32_FIND_DATAA fd;
    HANDLE hFind = FindFirstFileA((exeDir + "*_Data\\Managed\\*Heathen*.dll").c_str(), &fd);
    if (hFind != INVALID_HANDLE_VALUE) {
        FindClose(hFind);
        return true;
    }
    return false;
}

static uint32_t GetResolvedAppID() {
    LoadConfig();
    uint32_t targetApp = 0;
    if (_stricmp(g_config.getAppIdMode.c_str(), "mask") == 0) {
        targetApp = (g_config.maskAppIdNum != 0) ? g_config.maskAppIdNum : g_config.realAppIdNum;
    } else if (_stricmp(g_config.getAppIdMode.c_str(), "real") == 0) {
        const uint32_t adopted = UnrealSteamEmu::GetAppID();
        targetApp = (adopted != 0 && adopted != 480)
                        ? adopted
                        : ((g_config.realAppIdNum != 0) ? g_config.realAppIdNum : g_config.maskAppIdNum);
    } else { // "auto"
        if (!ReFix::NetworkModeManager::IsGoldbergBackendActive()) {
            // In Valve Online mode (Spacewar 480):
            // Steam client, invites, lobbies, and presence run under MaskAppId (480).
            // Engines (Unreal, Unity Steamworks.NET, Godot) require GetAppID() to return
            // MaskAppId so that incoming friend invites (GameLobbyJoinRequested_t) and
            // lobby/server browser queries match the active Steam session.
            // Exception: Heathen Steamworks Foundation (How to Fish, TCG Card Shop Simulator)
            // strictly asserts GetAppID() == RealAppId and throws NullReferenceException otherwise.
            if (DetectHeathenAsset() && g_config.realAppIdNum != 0) {
                targetApp = g_config.realAppIdNum;
            } else {
                targetApp = (g_config.maskAppIdNum != 0) ? g_config.maskAppIdNum : 480;
            }
        } else {
            // In Goldberg LAN/emulator mode, return the game's own AppID. The AppID the
            // game states itself (RestartAppIfNecessary, adopted by the emulator) wins
            // over a stale RealAppId in the ini (e.g. a demo AppID next to the full game).
            const uint32_t adopted = UnrealSteamEmu::GetAppID();
            if (adopted != 0 && adopted != 480) {
                targetApp = adopted;
            } else {
                targetApp = (g_config.realAppIdNum != 0) ? g_config.realAppIdNum : g_config.maskAppIdNum;
            }
        }
    }
    if (targetApp == 0) targetApp = 480;
    return targetApp;
}

static void NormalizeFriendGameInfo(void* pFriendGameInfo, uint64_t steamIDFriend) {
    if (!pFriendGameInfo) return;
    auto* info = (ReFix_FriendGameInfo_t*)pFriendGameInfo;
    uint32_t fid = (uint32_t)(info->m_gameID & 0x00FFFFFF);
    if (fid != 0) {
        uint32_t myAppId = GetResolvedAppID();
        if (fid == 480 || fid == g_config.maskAppIdNum || fid == g_config.realAppIdNum || fid == myAppId) {
            info->m_gameID = (info->m_gameID & 0xFFFFFFFFFF000000ULL) | (uint64_t)myAppId;

            // Check if m_steamIDLobby is invalid or 0.
            // A valid Steam lobby ID has bit 63 clear (positive int64) and universe == 1 (e.g. 0x0186... / 0x0110...).
            // Invalid values like 0x8000000042C70FD3 (9223372037975117779) or 0 must be recovered from Rich Presence
            bool isLobbyValid = false;
            if (info->m_steamIDLobby != 0 && (info->m_steamIDLobby & 0x8000000000000000ULL) == 0) {
                uint8_t universe = (uint8_t)((info->m_steamIDLobby >> 56) & 0xFF);
                if (universe == 1) {
                    isLobbyValid = true;
                }
            }

            if (!isLobbyValid) {
                typedef const char* (*fn_GetFriendRP_t)(void* self, uint64_t steamIDFriend, const char* pchKey);
                static fn_GetFriendRP_t s_pfnGetFriendRP = nullptr;
                if (!s_pfnGetFriendRP) {
                    s_pfnGetFriendRP = (fn_GetFriendRP_t)GetProcAddress((HMODULE)g_hOriginalDll, "SteamAPI_ISteamFriends_GetFriendRichPresence");
                }
                typedef void* (*fn_SteamFriends_t)();
                static fn_SteamFriends_t s_pfnFriends = nullptr;
                if (!s_pfnFriends) {
                    s_pfnFriends = (fn_SteamFriends_t)GetProcAddress((HMODULE)g_hOriginalDll, "SteamAPI_SteamFriends_v017");
                    if (!s_pfnFriends) s_pfnFriends = (fn_SteamFriends_t)GetProcAddress((HMODULE)g_hOriginalDll, "SteamFriends");
                }
                void* pFriends = s_pfnFriends ? s_pfnFriends() : nullptr;
                if (pFriends && s_pfnGetFriendRP) {
                    const char* connectStr = s_pfnGetFriendRP(pFriends, steamIDFriend, "connect");
                    if (connectStr && connectStr[0] != '\0') {
                        const char* pLobby = strstr(connectStr, "+connect_lobby ");
                        if (pLobby) {
                            uint64_t rpLobbyId = _strtoui64(pLobby + 15, nullptr, 10);
                            if (rpLobbyId != 0) {
                                info->m_steamIDLobby = rpLobbyId;
                                info->m_unGameIP = 0; // Clear raw IP so Unreal/Unity joins via Steam Lobby
                                ReFixLog("GetFriendGamePlayed: Recovered valid LobbyID %llu from Rich Presence connect string for friend %llu",
                                         rpLobbyId, steamIDFriend);
                            }
                        }
                    }
                }
            }

            ReFixLog("GetFriendGamePlayed: Normalized friend %llu AppID (%u -> %u, Lobby=%llu)", steamIDFriend, fid, myAppId, info->m_steamIDLobby);
        }
    }
}

static bool Hooked_ISteamFriends_GetFriendGamePlayed(void* self, uint64_t steamIDFriend, void* pFriendGameInfo) {
    bool res = false;
    if (g_orig_VTable_GetFriendGamePlayed) {
        res = g_orig_VTable_GetFriendGamePlayed(self, steamIDFriend, pFriendGameInfo);
    }
    if (res) NormalizeFriendGameInfo(pFriendGameInfo, steamIDFriend);
    return res;
}

static bool Intercepted_SteamAPI_ISteamFriends_GetFriendGamePlayed(void* self, uint64_t steamIDFriend, void* pFriendGameInfo) {
    bool res = false;
    if (g_pfn_Flat_GetFriendGamePlayed) {
        res = g_pfn_Flat_GetFriendGamePlayed(self, steamIDFriend, pFriendGameInfo);
    }
    if (res) NormalizeFriendGameInfo(pFriendGameInfo, steamIDFriend);
    return res;
}

static void Hooked_ISteamMatchmaking_AddRequestLobbyListStringFilter(void* self, const char* pchKeyToMatch, const char* pchValueToMatch, int eComparisonType) {
    ReFixLog("ISteamMatchmaking::AddRequestLobbyListStringFilter Hook: key='%s', value='%s', comparison=%d (self=%p)",
             pchKeyToMatch ? pchKeyToMatch : "(null)", pchValueToMatch ? pchValueToMatch : "(null)", eComparisonType, self);
    if (!ReFix::NetworkModeManager::IsOnline()) {
        UnrealSteamEmu::Matchmaking_AddRequestLobbyListStringFilter(pchKeyToMatch, pchValueToMatch, eComparisonType);
        return;
    }
    if (g_orig_VTable_AddStringFilter && self) {
        g_orig_VTable_AddStringFilter(self, pchKeyToMatch, pchValueToMatch, eComparisonType);
    } else if (g_pfn_AddRequestLobbyListStringFilter && self) {
        g_pfn_AddRequestLobbyListStringFilter(self, pchKeyToMatch, pchValueToMatch, eComparisonType);
    }
}
extern "C" __declspec(dllexport) void SteamAPI_ISteamMatchmaking_AddRequestLobbyListStringFilter(void* self, const char* pchKeyToMatch, const char* pchValueToMatch, int eComparisonType) {
    Hooked_ISteamMatchmaking_AddRequestLobbyListStringFilter(self, pchKeyToMatch, pchValueToMatch, eComparisonType);
}

static void Hooked_ISteamMatchmaking_AddRequestLobbyListNumericalFilter(void* self, const char* pchKeyToMatch, int nValueToMatch, int eComparisonType) {
    ReFixLog("ISteamMatchmaking::AddRequestLobbyListNumericalFilter Hook: key='%s', value=%d, comparison=%d (self=%p)",
             pchKeyToMatch ? pchKeyToMatch : "(null)", nValueToMatch, eComparisonType, self);
    if (!ReFix::NetworkModeManager::IsOnline()) {
        UnrealSteamEmu::Matchmaking_AddRequestLobbyListNumericalFilter(pchKeyToMatch, nValueToMatch, eComparisonType);
        return;
    }
    if (g_orig_VTable_AddNumericalFilter && self) {
        g_orig_VTable_AddNumericalFilter(self, pchKeyToMatch, nValueToMatch, eComparisonType);
    } else if (g_pfn_AddRequestLobbyListNumericalFilter && self) {
        g_pfn_AddRequestLobbyListNumericalFilter(self, pchKeyToMatch, nValueToMatch, eComparisonType);
    }
}
extern "C" __declspec(dllexport) void SteamAPI_ISteamMatchmaking_AddRequestLobbyListNumericalFilter(void* self, const char* pchKeyToMatch, int nValueToMatch, int eComparisonType) {
    Hooked_ISteamMatchmaking_AddRequestLobbyListNumericalFilter(self, pchKeyToMatch, nValueToMatch, eComparisonType);
}

static void Hooked_ISteamMatchmaking_AddRequestLobbyListNearValueFilter(void* self, const char* pchKeyToMatch, int nValueToBeCloseTo) {
    ReFixLog("ISteamMatchmaking::AddRequestLobbyListNearValueFilter Hook: key='%s', nearValue=%d (self=%p)",
             pchKeyToMatch ? pchKeyToMatch : "(null)", nValueToBeCloseTo, self);
    if (!ReFix::NetworkModeManager::IsOnline()) {
        UnrealSteamEmu::Matchmaking_AddRequestLobbyListNearValueFilter(pchKeyToMatch, nValueToBeCloseTo);
        return;
    }
    if (g_orig_VTable_AddNearValueFilter && self) {
        g_orig_VTable_AddNearValueFilter(self, pchKeyToMatch, nValueToBeCloseTo);
    } else if (g_pfn_AddRequestLobbyListNearValueFilter && self) {
        g_pfn_AddRequestLobbyListNearValueFilter(self, pchKeyToMatch, nValueToBeCloseTo);
    }
}
extern "C" __declspec(dllexport) void SteamAPI_ISteamMatchmaking_AddRequestLobbyListNearValueFilter(void* self, const char* pchKeyToMatch, int nValueToBeCloseTo) {
    Hooked_ISteamMatchmaking_AddRequestLobbyListNearValueFilter(self, pchKeyToMatch, nValueToBeCloseTo);
}

static void Hooked_ISteamMatchmaking_AddRequestLobbyListFilterSlotsAvailable(void* self, int nSlotsAvailable) {
    ReFixLog("ISteamMatchmaking::AddRequestLobbyListFilterSlotsAvailable Hook: slots=%d (self=%p)",
             nSlotsAvailable, self);
    if (!ReFix::NetworkModeManager::IsOnline()) {
        UnrealSteamEmu::Matchmaking_AddRequestLobbyListFilterSlotsAvailable(nSlotsAvailable);
        return;
    }
    if (g_orig_VTable_AddFilterSlotsAvailable && self) {
        g_orig_VTable_AddFilterSlotsAvailable(self, nSlotsAvailable);
    } else if (g_pfn_AddRequestLobbyListFilterSlotsAvailable && self) {
        g_pfn_AddRequestLobbyListFilterSlotsAvailable(self, nSlotsAvailable);
    }
}
extern "C" __declspec(dllexport) void SteamAPI_ISteamMatchmaking_AddRequestLobbyListFilterSlotsAvailable(void* self, int nSlotsAvailable) {
    Hooked_ISteamMatchmaking_AddRequestLobbyListFilterSlotsAvailable(self, nSlotsAvailable);
}

static void Hooked_ISteamMatchmaking_AddRequestLobbyListDistanceFilter(void* self, int eLobbyDistanceFilter) {
    ReFixLog("ISteamMatchmaking::AddRequestLobbyListDistanceFilter Hook: filter=%d (self=%p)",
             eLobbyDistanceFilter, self);
    if (!ReFix::NetworkModeManager::IsOnline()) {
        UnrealSteamEmu::Matchmaking_AddRequestLobbyListDistanceFilter(eLobbyDistanceFilter);
        return;
    }
    if (g_orig_VTable_AddDistanceFilter && self) {
        g_orig_VTable_AddDistanceFilter(self, eLobbyDistanceFilter);
    } else if (g_pfn_AddRequestLobbyListDistanceFilter && self) {
        g_pfn_AddRequestLobbyListDistanceFilter(self, eLobbyDistanceFilter);
    }
}
extern "C" __declspec(dllexport) void SteamAPI_ISteamMatchmaking_AddRequestLobbyListDistanceFilter(void* self, int eLobbyDistanceFilter) {
    Hooked_ISteamMatchmaking_AddRequestLobbyListDistanceFilter(self, eLobbyDistanceFilter);
}

static void Hooked_ISteamMatchmaking_AddRequestLobbyListResultCountFilter(void* self, int cMaxResults) {
    ReFixLog("ISteamMatchmaking::AddRequestLobbyListResultCountFilter Hook: maxResults=%d (self=%p)",
             cMaxResults, self);
    if (!ReFix::NetworkModeManager::IsOnline()) {
        UnrealSteamEmu::Matchmaking_AddRequestLobbyListResultCountFilter(cMaxResults);
        return;
    }
    if (g_orig_VTable_AddResultCountFilter && self) {
        g_orig_VTable_AddResultCountFilter(self, cMaxResults);
    } else if (g_pfn_AddRequestLobbyListResultCountFilter && self) {
        g_pfn_AddRequestLobbyListResultCountFilter(self, cMaxResults);
    }
}
extern "C" __declspec(dllexport) void SteamAPI_ISteamMatchmaking_AddRequestLobbyListResultCountFilter(void* self, int cMaxResults) {
    Hooked_ISteamMatchmaking_AddRequestLobbyListResultCountFilter(self, cMaxResults);
}

static void Hooked_ISteamMatchmaking_AddRequestLobbyListCompatibleMembersFilter(void* self, uint64_t steamIDLobby) {
    ReFixLog("ISteamMatchmaking::AddRequestLobbyListCompatibleMembersFilter Hook: lobbyID=%llu (self=%p)",
             steamIDLobby, self);
    if (!ReFix::NetworkModeManager::IsOnline()) {
        UnrealSteamEmu::Matchmaking_AddRequestLobbyListCompatibleMembersFilter(steamIDLobby);
        return;
    }
    if (g_orig_VTable_AddCompatibleMembersFilter && self) {
        g_orig_VTable_AddCompatibleMembersFilter(self, steamIDLobby);
    } else if (g_pfn_AddRequestLobbyListCompatibleMembersFilter && self) {
        g_pfn_AddRequestLobbyListCompatibleMembersFilter(self, steamIDLobby);
    }
}
extern "C" __declspec(dllexport) void SteamAPI_ISteamMatchmaking_AddRequestLobbyListCompatibleMembersFilter(void* self, uint64_t steamIDLobby) {
    Hooked_ISteamMatchmaking_AddRequestLobbyListCompatibleMembersFilter(self, steamIDLobby);
}

extern "C" __declspec(dllexport) uint64_t SteamAPI_ISteamMatchmaking_GetLobbyByIndex(void* self, int iLobby) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        uint64_t lobbyID = UnrealSteamEmu::Matchmaking_GetLobbyByIndex(iLobby);
        ReFixLog("SteamAPI_ISteamMatchmaking_GetLobbyByIndex (LAN): iLobby=%d -> LobbyID=%llu", iLobby, lobbyID);
        return lobbyID;
    }
    uint64_t lobbyID = 0;
    if (g_pfn_GetLobbyByIndex && self) {
        lobbyID = g_pfn_GetLobbyByIndex(self, iLobby);
    } else if (g_orig_VTable_GetLobbyByIndex && self) {
        lobbyID = g_orig_VTable_GetLobbyByIndex(self, iLobby);
    }
    ReFixLog("SteamAPI_ISteamMatchmaking_GetLobbyByIndex: iLobby=%d -> LobbyID=%llu (self=%p)",
             iLobby, lobbyID, self);
    return lobbyID;
}

static const char* Hooked_ISteamMatchmaking_GetLobbyData(void* self, uint64_t steamIDLobby, const char* pchKey) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        const char* val = UnrealSteamEmu::Matchmaking_GetLobbyData(steamIDLobby, pchKey);
        ReFixLog("ISteamMatchmaking::GetLobbyData Hook (LAN): lobbyID=%llu, key='%s' -> '%s'",
                 steamIDLobby, pchKey ? pchKey : "(null)", val ? val : "(null)");
        return val ? val : "";
    }
    const char* val = "";
    if (g_orig_VTable_GetLobbyData && self) {
        val = g_orig_VTable_GetLobbyData(self, steamIDLobby, pchKey);
    } else if (g_pfn_GetLobbyDataFlat && self) {
        val = g_pfn_GetLobbyDataFlat(self, steamIDLobby, pchKey);
    }
    ReFixLog("ISteamMatchmaking::GetLobbyData Hook: lobbyID=%llu, key='%s' -> '%s' (self=%p)",
             steamIDLobby, pchKey ? pchKey : "(null)", val ? val : "(null)", self);
    return val ? val : "";
}
extern "C" __declspec(dllexport) const char* SteamAPI_ISteamMatchmaking_GetLobbyData(void* self, uint64_t steamIDLobby, const char* pchKey) {
    return Hooked_ISteamMatchmaking_GetLobbyData(self, steamIDLobby, pchKey);
}

static int Hooked_ISteamMatchmaking_GetLobbyDataCount(void* self, uint64_t steamIDLobby) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        int count = UnrealSteamEmu::Matchmaking_GetLobbyDataCount(steamIDLobby);
        ReFixLog("ISteamMatchmaking::GetLobbyDataCount Hook (LAN): lobbyID=%llu -> count=%d",
                 steamIDLobby, count);
        return count;
    }
    int count = 0;
    if (g_orig_VTable_GetLobbyDataCount && self) {
        count = g_orig_VTable_GetLobbyDataCount(self, steamIDLobby);
    } else if (g_pfn_GetLobbyDataCountFlat && self) {
        count = g_pfn_GetLobbyDataCountFlat(self, steamIDLobby);
    }
    ReFixLog("ISteamMatchmaking::GetLobbyDataCount Hook: lobbyID=%llu -> count=%d (self=%p)",
             steamIDLobby, count, self);
    return count;
}
extern "C" __declspec(dllexport) int SteamAPI_ISteamMatchmaking_GetLobbyDataCount(void* self, uint64_t steamIDLobby) {
    return Hooked_ISteamMatchmaking_GetLobbyDataCount(self, steamIDLobby);
}

static bool Hooked_ISteamMatchmaking_GetLobbyDataByIndex(void* self, uint64_t steamIDLobby, int iLobbyData, char* pchKey, int cchKeyBufferSize, char* pchValue, int cchValueBufferSize) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        bool res = UnrealSteamEmu::Matchmaking_GetLobbyDataByIndex(steamIDLobby, iLobbyData, pchKey, cchKeyBufferSize, pchValue, cchValueBufferSize);
        ReFixLog("ISteamMatchmaking::GetLobbyDataByIndex Hook (LAN): lobbyID=%llu, index=%d -> res=%d",
                 steamIDLobby, iLobbyData, res ? 1 : 0);
        return res;
    }
    bool res = false;
    if (g_orig_VTable_GetLobbyDataByIndex && self) {
        res = g_orig_VTable_GetLobbyDataByIndex(self, steamIDLobby, iLobbyData, pchKey, cchKeyBufferSize, pchValue, cchValueBufferSize);
    } else if (g_pfn_GetLobbyDataByIndexFlat && self) {
        res = g_pfn_GetLobbyDataByIndexFlat(self, steamIDLobby, iLobbyData, pchKey, cchKeyBufferSize, pchValue, cchValueBufferSize);
    }
    ReFixLog("ISteamMatchmaking::GetLobbyDataByIndex Hook: lobbyID=%llu, index=%d -> res=%d, key='%s', val='%s' (self=%p)",
             steamIDLobby, iLobbyData, res ? 1 : 0, (res && pchKey) ? pchKey : "", (res && pchValue) ? pchValue : "", self);
    return res;
}
extern "C" __declspec(dllexport) bool SteamAPI_ISteamMatchmaking_GetLobbyDataByIndex(void* self, uint64_t steamIDLobby, int iLobbyData, char* pchKey, int cchKeyBufferSize, char* pchValue, int cchValueBufferSize) {
    return Hooked_ISteamMatchmaking_GetLobbyDataByIndex(self, steamIDLobby, iLobbyData, pchKey, cchKeyBufferSize, pchValue, cchValueBufferSize);
}

static uint64_t Hooked_ISteamMatchmaking_RequestLobbyList(void* self) {
    ReFixLog("ISteamMatchmaking::RequestLobbyList Hook called (self=%p)", self);
    if (!ReFix::NetworkModeManager::IsOnline()) {
        uint64_t hCall = UnrealSteamEmu::Matchmaking_RequestLobbyList();
        ReFixLog("  -> RequestLobbyList APICall handle (LAN): %llu", hCall);
        return hCall;
    }
    if (self) {
        if (g_config.overrideDistanceFilter) {
            if (g_orig_VTable_AddDistanceFilter) {
                g_orig_VTable_AddDistanceFilter(self, g_config.lobbyDistanceFilterEnum);
                ReFixLog("  -> Applied DistanceFilter=%d (%s)", g_config.lobbyDistanceFilterEnum, g_config.lobbyDistanceFilterStr.c_str());
            } else if (g_pfn_AddRequestLobbyListDistanceFilter) {
                g_pfn_AddRequestLobbyListDistanceFilter(self, g_config.lobbyDistanceFilterEnum);
                ReFixLog("  -> Applied DistanceFilter (flat)=%d (%s)", g_config.lobbyDistanceFilterEnum, g_config.lobbyDistanceFilterStr.c_str());
            }
        } else {
            ReFixLog("  -> DistanceFilter override disabled (preserving game filter preferences)");
        }

        if (g_config.enableLobbyFilter && g_config.lobbyFilterKey[0] != '\0' && g_config.lobbyFilterValue[0] != '\0') {
            if (g_orig_VTable_AddStringFilter) {
                g_orig_VTable_AddStringFilter(self, g_config.lobbyFilterKey, g_config.lobbyFilterValue, 0);
                ReFixLog("  -> Applied StringFilter '%s'='%s'", g_config.lobbyFilterKey, g_config.lobbyFilterValue);
            } else if (g_pfn_AddRequestLobbyListStringFilter) {
                g_pfn_AddRequestLobbyListStringFilter(self, g_config.lobbyFilterKey, g_config.lobbyFilterValue, 0);
                ReFixLog("  -> Applied StringFilter (flat) '%s'='%s'", g_config.lobbyFilterKey, g_config.lobbyFilterValue);
            }
        }
    }

    uint64_t hCall = 0;
    if (g_orig_VTable_RequestLobbyList) {
        hCall = g_orig_VTable_RequestLobbyList(self);
    } else if (g_pfn_RequestLobbyList) {
        hCall = g_pfn_RequestLobbyList(self);
    }
    ReFixLog("  -> RequestLobbyList APICall handle: %llu", hCall);
    return hCall;
}

static uint64_t Hooked_ISteamMatchmaking_CreateLobby(void* self, int eLobbyType, int cMaxMembers) {
    int safeMaxMembers = cMaxMembers;
    if (safeMaxMembers <= 0 || safeMaxMembers > 250) {
        safeMaxMembers = 20;
        ReFixLog("ISteamMatchmaking::CreateLobby Hook called with invalid MaxMembers (%d), adjusted to %d (Type=%d, self=%p)",
                 cMaxMembers, safeMaxMembers, eLobbyType, self);
    } else {
        ReFixLog("ISteamMatchmaking::CreateLobby Hook called (Type=%d, MaxMembers=%d, self=%p)", eLobbyType, safeMaxMembers, self);
    }

    if (!ReFix::NetworkModeManager::IsOnline()) {
        uint64_t hResult = UnrealSteamEmu::Matchmaking_CreateLobby(eLobbyType, safeMaxMembers);
        ReFixLog("  -> CreateLobby APICall handle (LAN): %llu", hResult);
        return hResult;
    }

    uint64_t hResult = 0;
    if (g_orig_VTable_CreateLobby) {
        hResult = g_orig_VTable_CreateLobby(self, eLobbyType, safeMaxMembers);
    } else if (g_pfn_CreateLobby) {
        hResult = g_pfn_CreateLobby(self, eLobbyType, safeMaxMembers);
    }
    ReFixLog("  -> CreateLobby APICall handle: %llu", hResult);

    std::thread([]() {
        // Wait before fallback - Godot/Unreal lobby creation can take up to 2-3s
        int waitMs = (g_godotIsEngine || g_unrealIsEngine) ? 3000 : 1000;
        Sleep(waitMs);
        if (g_activeLobbyID == 0) {
            uint64_t userSteamID = g_capturedSteamID != 0 ? g_capturedSteamID : 76561198362393833ULL;
            uint64_t syntheticLobbyID = 0x0110000100000000ULL | (userSteamID & 0xFFFFFFFFULL);
            ReFixLog("  -> CreateLobby Fallback: Active Lobby ID still 0 after %dms. Assigning Synthetic Lobby ID: %llu", waitMs, syntheticLobbyID);
            ReFix_NotifyLobbyID(syntheticLobbyID);
        }
    }).detach();

    return hResult;
}

static uint64_t Hooked_ISteamMatchmaking_JoinLobby(void* self, uint64_t steamIDLobby) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        uint64_t hCall = UnrealSteamEmu::Matchmaking_JoinLobby(steamIDLobby);
        ReFixLog("ISteamMatchmaking::JoinLobby (LAN): Lobby=%llu -> hCall=%llu", steamIDLobby, hCall);
        return hCall;
    }

    LoadConfig();
    uint32_t realApp = (g_config.realAppIdNum != 0) ? g_config.realAppIdNum : g_config.maskAppIdNum;
    uint32_t maskApp = g_config.maskAppIdNum;

    static std::atomic<uint64_t> s_lastJoinLobbyID{0};
    static std::atomic<DWORD> s_lastJoinLogTick{0};
    DWORD now = GetTickCount();
    bool shouldLog = (s_lastJoinLobbyID.exchange(steamIDLobby) != steamIDLobby) || ((now - s_lastJoinLogTick.load()) > 2000);

    bool isRealLobby = ((steamIDLobby >> 56) == 1);

    if (shouldLog && isRealLobby) {
        s_lastJoinLogTick.store(now);
        ReFixLog("ISteamMatchmaking::JoinLobby Hook called: Input LobbyID=%llu (RealAppId=%u, MaskAppId=%u, self=%p)",
                 steamIDLobby, realApp, maskApp, self);
    }

    uint64_t hCall = 0;
    if (g_orig_VTable_JoinLobby) {
        hCall = g_orig_VTable_JoinLobby(self, steamIDLobby);
    } else if (g_pfn_JoinLobby) {
        hCall = g_pfn_JoinLobby(self, steamIDLobby);
    }

    if (hCall != 0 && isRealLobby) {
        ReFix_NotifyLobbyID(steamIDLobby);
    }

    if (shouldLog && isRealLobby) {
        ReFixLog("  Target Selected: VTable (%p), APICall handle: %llu", (void*)g_orig_VTable_JoinLobby, hCall);
    }

    // ONLY for Godot: steam-multiplayer-peer requires a synthetic LobbyEnter_t if the backend returned 0
    if (g_godotIsEngine && isRealLobby && (hCall == 0 || (steamIDLobby >> 52) == 0x011)) {
        static std::atomic<uint64_t> s_lastSyntheticLobby{0};
        static std::atomic<DWORD> s_lastSyntheticTick{0};
        if (s_lastSyntheticLobby.exchange(steamIDLobby) != steamIDLobby || (now - s_lastSyntheticTick.load()) > 2000) {
            s_lastSyntheticTick.store(now);
            ReFixLog("[Godot] JoinLobby: Scheduling synthetic LobbyEnter_t for LobbyID=%llu", steamIDLobby);
            std::thread([steamIDLobby]() {
                Sleep(200);
                SynthesizeLobbyEnterCallback(steamIDLobby);
            }).detach();
        }
    }

    return hCall;
}

static bool Hooked_ISteamMatchmaking_SetLobbyData(void* self, uint64_t steamIDLobby, const char* pchKey, const char* pchValue) {
    ReFixLog("ISteamMatchmaking::SetLobbyData Hook: Lobby=%llu, Key='%s', Value='%s'",
             steamIDLobby, pchKey ? pchKey : "", pchValue ? pchValue : "");

    // Setting lobby metadata implies this process is hosting/managing this lobby
    if (steamIDLobby != 0) {
        g_hostedLobbyID = steamIDLobby;
        if (g_activeLobbyID != steamIDLobby) {
            ReFix_NotifyLobbyID(steamIDLobby);
        }
    }

    if (!ReFix::NetworkModeManager::IsOnline()) {
        return UnrealSteamEmu::Matchmaking_SetLobbyData(steamIDLobby, pchKey, pchValue);
    }

    if (g_config.enableLobbyFilter && g_config.lobbyFilterKey[0] != '\0' && g_config.lobbyFilterValue[0] != '\0' && self) {
        if (g_orig_VTable_SetLobbyData) {
            g_orig_VTable_SetLobbyData(self, steamIDLobby, g_config.lobbyFilterKey, g_config.lobbyFilterValue);
        } else if (g_pfn_SetLobbyData) {
            g_pfn_SetLobbyData(self, steamIDLobby, g_config.lobbyFilterKey, g_config.lobbyFilterValue);
        }
        ReFixLog("  -> Injected metadata '%s'='%s' into Lobby %llu", g_config.lobbyFilterKey, g_config.lobbyFilterValue, steamIDLobby);
    }
    if (g_orig_VTable_SetLobbyData) {
        return g_orig_VTable_SetLobbyData(self, steamIDLobby, pchKey, pchValue);
    } else if (g_pfn_SetLobbyData) {
        return g_pfn_SetLobbyData(self, steamIDLobby, pchKey, pchValue);
    }
    return false;
}

static void Hooked_ISteamMatchmaking_LeaveLobby(void* self, uint64_t steamIDLobby) {
    ReFixLog("ISteamMatchmaking::LeaveLobby Hook called: LobbyID=%llu", steamIDLobby);
    if (steamIDLobby == g_activeLobbyID) {
        g_activeLobbyID = 0;
    }
    if (steamIDLobby == g_hostedLobbyID) {
        g_hostedLobbyID = 0;
    }

    if (!ReFix::NetworkModeManager::IsOnline()) {
        UnrealSteamEmu::Matchmaking_LeaveLobby(steamIDLobby);
        return;
    }

    if (g_orig_VTable_LeaveLobby) {
        g_orig_VTable_LeaveLobby(self, steamIDLobby);
    } else if (g_pfn_LeaveLobby) {
        g_pfn_LeaveLobby(self, steamIDLobby);
    }
}
extern "C" __declspec(dllexport) void SteamAPI_ISteamMatchmaking_LeaveLobby(void* self, uint64_t steamIDLobby) {
    Hooked_ISteamMatchmaking_LeaveLobby(self, steamIDLobby);
}

static bool Hooked_ISteamMatchmaking_InviteUserToLobby(void* self, uint64_t steamIDLobby, uint64_t steamIDInvitee) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        return UnrealSteamEmu::Matchmaking_InviteUserToLobby(steamIDLobby, steamIDInvitee);
    }

    bool result = false;
    if (g_orig_VTable_InviteUserToLobby && self)
        result = g_orig_VTable_InviteUserToLobby(self, steamIDLobby, steamIDInvitee);
    else if (g_pfn_InviteUserToLobby)
        result = g_pfn_InviteUserToLobby(self, steamIDLobby, steamIDInvitee);
    ReFixLog("ISteamMatchmaking::InviteUserToLobby Hook: Lobby=%llu, Invitee=%llu -> %s",
             steamIDLobby, steamIDInvitee, result ? "success" : "failed");
    return result;
}
extern "C" __declspec(dllexport) bool SteamAPI_ISteamMatchmaking_InviteUserToLobby(void* self, uint64_t steamIDLobby, uint64_t steamIDInvitee) {
    return Hooked_ISteamMatchmaking_InviteUserToLobby(self, steamIDLobby, steamIDInvitee);
}

static const char* Hooked_ISteamMatchmaking_GetLobbyMemberData(void* self, uint64_t steamIDLobby, uint64_t steamIDUser, const char* pchKey) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        return UnrealSteamEmu::Matchmaking_GetLobbyMemberData(steamIDLobby, steamIDUser, pchKey);
    }

    const char* r = nullptr;
    if (g_orig_VTable_GetLobbyMemberData && self) {
        __try {
            r = g_orig_VTable_GetLobbyMemberData(self, steamIDLobby, steamIDUser, pchKey);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            r = nullptr;
        }
    } else if (g_pfn_GetLobbyMemberData && self) {
        __try {
            r = g_pfn_GetLobbyMemberData(self, steamIDLobby, steamIDUser, pchKey);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            r = nullptr;
        }
    }

    if (pchKey && (_stricmp(pchKey, "name") == 0 || _stricmp(pchKey, "persona_name") == 0 || _stricmp(pchKey, "display_name") == 0)) {
        if (!r || r[0] == '\0') {
            uint64_t localId = (g_capturedSteamID != 0) ? g_capturedSteamID : g_config.steamIdNum;
            if (steamIDUser == 0 || steamIDUser == localId || steamIDUser == g_config.steamIdNum) {
                if (!g_config.playerName.empty() && g_config.playerName != "Player" && g_config.playerName != "Noob") {
                    return g_config.playerName.c_str();
                }
            }
        }
    }

    return r ? r : "";
}
extern "C" __declspec(dllexport) const char* SteamAPI_ISteamMatchmaking_GetLobbyMemberData(void* self, uint64_t steamIDLobby, uint64_t steamIDUser, const char* pchKey) {
    return Hooked_ISteamMatchmaking_GetLobbyMemberData(self, steamIDLobby, steamIDUser, pchKey);
}

extern "C" __declspec(dllexport) uint64_t SteamAPI_ISteamMatchmaking_RequestLobbyList(void* self) {
    return Hooked_ISteamMatchmaking_RequestLobbyList(self);
}
extern "C" __declspec(dllexport) uint64_t SteamAPI_ISteamMatchmaking_CreateLobby(void* self, int eLobbyType, int cMaxMembers) {
    return Hooked_ISteamMatchmaking_CreateLobby(self, eLobbyType, cMaxMembers);
}
extern "C" __declspec(dllexport) uint64_t SteamAPI_ISteamMatchmaking_JoinLobby(void* self, uint64_t steamIDLobby) {
    return Hooked_ISteamMatchmaking_JoinLobby(self, steamIDLobby);
}
extern "C" __declspec(dllexport) bool SteamAPI_ISteamMatchmaking_SetLobbyData(void* self, uint64_t steamIDLobby, const char* pchKey, const char* pchValue) {
    return Hooked_ISteamMatchmaking_SetLobbyData(self, steamIDLobby, pchKey, pchValue);
}

extern "C" __declspec(dllexport) int SteamAPI_ISteamMatchmaking_GetNumLobbyMembers(void* self, uint64_t steamIDLobby) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        return UnrealSteamEmu::Matchmaking_GetNumLobbyMembers(steamIDLobby);
    }
    if (EnsureOriginal()) {
        typedef int (*fn_t)(void*, uint64_t);
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_ISteamMatchmaking_GetNumLobbyMembers");
        if (pfn) return pfn(self, steamIDLobby);
    }
    return 0;
}

extern "C" __declspec(dllexport) uint64_t SteamAPI_ISteamMatchmaking_GetLobbyMemberByIndex(void* self, uint64_t steamIDLobby, int iMember) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        return UnrealSteamEmu::Matchmaking_GetLobbyMemberByIndex(steamIDLobby, iMember);
    }
    if (EnsureOriginal()) {
        typedef uint64_t (*fn_t)(void*, uint64_t, int);
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_ISteamMatchmaking_GetLobbyMemberByIndex");
        if (pfn) return pfn(self, steamIDLobby, iMember);
    }
    return 0;
}

extern "C" __declspec(dllexport) uint64_t SteamAPI_ISteamMatchmaking_GetLobbyOwner(void* self, uint64_t steamIDLobby) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        uint64_t owner = UnrealSteamEmu::Matchmaking_GetLobbyOwner(steamIDLobby);
        ReFixLog("ISteamMatchmaking::GetLobbyOwner Hook (LAN): lobbyID=%llu -> owner=%llu", steamIDLobby, owner);
        return owner;
    }
    if (EnsureOriginal()) {
        typedef uint64_t (*fn_t)(void*, uint64_t);
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_ISteamMatchmaking_GetLobbyOwner");
        if (pfn) return pfn(self, steamIDLobby);
    }
    return 0;
}

extern "C" __declspec(dllexport) bool SteamAPI_ISteamMatchmaking_SetLobbyOwner(void* self, uint64_t steamIDLobby, uint64_t steamIDNewOwner) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        return UnrealSteamEmu::Matchmaking_SetLobbyOwner(steamIDLobby, steamIDNewOwner);
    }
    if (EnsureOriginal()) {
        typedef bool (*fn_t)(void*, uint64_t, uint64_t);
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_ISteamMatchmaking_SetLobbyOwner");
        if (pfn) return pfn(self, steamIDLobby, steamIDNewOwner);
    }
    return false;
}

extern "C" __declspec(dllexport) bool SteamAPI_ISteamMatchmaking_SetLobbyJoinable(void* self, uint64_t steamIDLobby, bool bLobbyJoinable) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        return UnrealSteamEmu::Matchmaking_SetLobbyJoinable(steamIDLobby, bLobbyJoinable);
    }
    if (EnsureOriginal()) {
        typedef bool (*fn_t)(void*, uint64_t, bool);
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_ISteamMatchmaking_SetLobbyJoinable");
        if (pfn) return pfn(self, steamIDLobby, bLobbyJoinable);
    }
    return false;
}

extern "C" __declspec(dllexport) void SteamAPI_ISteamMatchmaking_SetLobbyMemberData(void* self, uint64_t steamIDLobby, const char* pchKey, const char* pchValue) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        UnrealSteamEmu::Matchmaking_SetLobbyMemberData(steamIDLobby, pchKey, pchValue);
        return;
    }
    if (EnsureOriginal()) {
        typedef void (*fn_t)(void*, uint64_t, const char*, const char*);
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_ISteamMatchmaking_SetLobbyMemberData");
        if (pfn) pfn(self, steamIDLobby, pchKey, pchValue);
    }
}

extern "C" __declspec(dllexport) bool SteamAPI_ISteamMatchmaking_SetLobbyMemberLimit(void* self, uint64_t steamIDLobby, int cMaxMembers) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        return UnrealSteamEmu::Matchmaking_SetLobbyMemberLimit(steamIDLobby, cMaxMembers);
    }
    if (EnsureOriginal()) {
        typedef bool (*fn_t)(void*, uint64_t, int);
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_ISteamMatchmaking_SetLobbyMemberLimit");
        if (pfn) return pfn(self, steamIDLobby, cMaxMembers);
    }
    return false;
}

extern "C" __declspec(dllexport) int SteamAPI_ISteamMatchmaking_GetLobbyMemberLimit(void* self, uint64_t steamIDLobby) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        return UnrealSteamEmu::Matchmaking_GetLobbyMemberLimit(steamIDLobby);
    }
    if (EnsureOriginal()) {
        typedef int (*fn_t)(void*, uint64_t);
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_ISteamMatchmaking_GetLobbyMemberLimit");
        if (pfn) return pfn(self, steamIDLobby);
    }
    return 0;
}

extern "C" __declspec(dllexport) bool SteamAPI_ISteamMatchmaking_SetLobbyType(void* self, uint64_t steamIDLobby, int eLobbyType) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        return UnrealSteamEmu::Matchmaking_SetLobbyType(steamIDLobby, eLobbyType);
    }
    if (EnsureOriginal()) {
        typedef bool (*fn_t)(void*, uint64_t, int);
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_ISteamMatchmaking_SetLobbyType");
        if (pfn) return pfn(self, steamIDLobby, eLobbyType);
    }
    return false;
}

extern "C" __declspec(dllexport) bool SteamAPI_ISteamMatchmaking_SetLinkedLobby(void* self, uint64_t steamIDLobby, uint64_t steamIDLobbyDependent) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        return UnrealSteamEmu::Matchmaking_SetLinkedLobby(steamIDLobby, steamIDLobbyDependent);
    }
    if (EnsureOriginal()) {
        typedef bool (*fn_t)(void*, uint64_t, uint64_t);
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_ISteamMatchmaking_SetLinkedLobby");
        if (pfn) return pfn(self, steamIDLobby, steamIDLobbyDependent);
    }
    return false;
}

extern "C" __declspec(dllexport) bool SteamAPI_ISteamMatchmaking_DeleteLobbyData(void* self, uint64_t steamIDLobby, const char* pchKey) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        return UnrealSteamEmu::Matchmaking_DeleteLobbyData(steamIDLobby, pchKey);
    }
    if (EnsureOriginal()) {
        typedef bool (*fn_t)(void*, uint64_t, const char*);
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_ISteamMatchmaking_DeleteLobbyData");
        if (pfn) return pfn(self, steamIDLobby, pchKey);
    }
    return false;
}

extern "C" __declspec(dllexport) bool SteamAPI_ISteamMatchmaking_SendLobbyChatMsg(void* self, uint64_t steamIDLobby, const void* pvMsgBody, int cubMsgBody) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        return UnrealSteamEmu::Matchmaking_SendLobbyChatMsg(steamIDLobby, pvMsgBody, cubMsgBody);
    }
    if (EnsureOriginal()) {
        typedef bool (*fn_t)(void*, uint64_t, const void*, int);
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_ISteamMatchmaking_SendLobbyChatMsg");
        if (pfn) return pfn(self, steamIDLobby, pvMsgBody, cubMsgBody);
    }
    return false;
}

extern "C" __declspec(dllexport) int SteamAPI_ISteamMatchmaking_GetLobbyChatEntry(void* self, uint64_t steamIDLobby, int iChatID, uint64_t* pSteamIDUser, void* pvData, int cubData, int* peChatEntryType) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        return UnrealSteamEmu::Matchmaking_GetLobbyChatEntry(steamIDLobby, iChatID, pSteamIDUser, pvData, cubData, peChatEntryType);
    }
    if (EnsureOriginal()) {
        typedef int (*fn_t)(void*, uint64_t, int, uint64_t*, void*, int, int*);
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_ISteamMatchmaking_GetLobbyChatEntry");
        if (pfn) return pfn(self, steamIDLobby, iChatID, pSteamIDUser, pvData, cubData, peChatEntryType);
    }
    return 0;
}

extern "C" __declspec(dllexport) bool SteamAPI_ISteamMatchmaking_RequestLobbyData(void* self, uint64_t steamIDLobby) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        return UnrealSteamEmu::Matchmaking_RequestLobbyData(steamIDLobby);
    }
    if (EnsureOriginal()) {
        typedef bool (*fn_t)(void*, uint64_t);
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_ISteamMatchmaking_RequestLobbyData");
        if (pfn) return pfn(self, steamIDLobby);
    }
    return false;
}

extern "C" __declspec(dllexport) void SteamAPI_ISteamMatchmaking_SetLobbyGameServer(void* self, uint64_t steamIDLobby, uint32_t unGameServerIP, uint16_t unGameServerPort, uint64_t steamIDGameServer) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        UnrealSteamEmu::Matchmaking_SetLobbyGameServer(steamIDLobby, unGameServerIP, unGameServerPort, steamIDGameServer);
        return;
    }
    if (EnsureOriginal()) {
        typedef void (*fn_t)(void*, uint64_t, uint32_t, uint16_t, uint64_t);
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_ISteamMatchmaking_SetLobbyGameServer");
        if (pfn) pfn(self, steamIDLobby, unGameServerIP, unGameServerPort, steamIDGameServer);
    }
}

extern "C" __declspec(dllexport) bool SteamAPI_ISteamMatchmaking_GetLobbyGameServer(void* self, uint64_t steamIDLobby, uint32_t* punGameServerIP, uint16_t* punGameServerPort, uint64_t* psteamIDGameServer) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        return UnrealSteamEmu::Matchmaking_GetLobbyGameServer(steamIDLobby, punGameServerIP, punGameServerPort, psteamIDGameServer);
    }
    if (EnsureOriginal()) {
        typedef bool (*fn_t)(void*, uint64_t, uint32_t*, uint16_t*, uint64_t*);
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_ISteamMatchmaking_GetLobbyGameServer");
        if (pfn) return pfn(self, steamIDLobby, punGameServerIP, punGameServerPort, psteamIDGameServer);
    }
    return false;
}

extern "C" __declspec(dllexport) int SteamAPI_ISteamMatchmaking_GetFavoriteGameCount(void* self) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        return UnrealSteamEmu::Matchmaking_GetFavoriteGameCount();
    }
    if (EnsureOriginal()) {
        typedef int (*fn_t)(void*);
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_ISteamMatchmaking_GetFavoriteGameCount");
        if (pfn) return pfn(self);
    }
    return 0;
}

extern "C" __declspec(dllexport) bool SteamAPI_ISteamMatchmaking_GetFavoriteGame(void* self, int iGame, uint32_t* pnAppID, uint32_t* pnIP, uint16_t* pnConnPort, uint16_t* pnQueryPort, uint32_t* punFlags, uint32_t* pRTime32LastPlayedOnServer) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        return UnrealSteamEmu::Matchmaking_GetFavoriteGame(iGame, pnAppID, pnIP, pnConnPort, pnQueryPort, punFlags, pRTime32LastPlayedOnServer);
    }
    if (EnsureOriginal()) {
        typedef bool (*fn_t)(void*, int, uint32_t*, uint32_t*, uint16_t*, uint16_t*, uint32_t*, uint32_t*);
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_ISteamMatchmaking_GetFavoriteGame");
        if (pfn) return pfn(self, iGame, pnAppID, pnIP, pnConnPort, pnQueryPort, punFlags, pRTime32LastPlayedOnServer);
    }
    return false;
}

extern "C" __declspec(dllexport) bool SteamAPI_ISteamMatchmaking_RemoveFavoriteGame(void* self, uint32_t nAppID, uint32_t nIP, uint16_t nConnPort, uint16_t nQueryPort, uint32_t unFlags) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        return UnrealSteamEmu::Matchmaking_RemoveFavoriteGame(nAppID, nIP, nConnPort, nQueryPort, unFlags);
    }
    if (EnsureOriginal()) {
        typedef bool (*fn_t)(void*, uint32_t, uint32_t, uint16_t, uint16_t, uint32_t);
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_ISteamMatchmaking_RemoveFavoriteGame");
        if (pfn) return pfn(self, nAppID, nIP, nConnPort, nQueryPort, unFlags);
    }
    return false;
}

static void* Intercept_RequestServerList4(
    fn_RequestServerList4_t pfnOriginal,
    void* self, uint32_t iApp, void** ppchFilters, uint32_t nFilters, void* pResponse)
{
    LoadConfig();
    uint32_t targetApp = g_config.overrideServerListAppId ? g_config.serverListAppIdNum : g_config.maskAppIdNum;
    ReFixLog("RequestServerList: replacing AppID %u -> %u (serverListAppId=%u, mask=%u)",
             iApp, targetApp, g_config.serverListAppIdNum, g_config.maskAppIdNum);
    if (!pfnOriginal) return nullptr;
    return pfnOriginal(self, targetApp, ppchFilters, nFilters, pResponse);
}

extern "C" __declspec(dllexport) void* SteamAPI_ISteamMatchmakingServers_RequestInternetServerList(
    void* self, uint32_t iApp, void** ppchFilters, uint32_t nFilters, void* pResponse) {
    return Intercept_RequestServerList4(g_pfn_RequestInternetServerList, self, iApp, ppchFilters, nFilters, pResponse);
}

extern "C" __declspec(dllexport) void* SteamAPI_ISteamMatchmakingServers_RequestFavoritesServerList(
    void* self, uint32_t iApp, void** ppchFilters, uint32_t nFilters, void* pResponse) {
    return Intercept_RequestServerList4(g_pfn_RequestFavoritesServerList, self, iApp, ppchFilters, nFilters, pResponse);
}

extern "C" __declspec(dllexport) void* SteamAPI_ISteamMatchmakingServers_RequestFriendsServerList(
    void* self, uint32_t iApp, void** ppchFilters, uint32_t nFilters, void* pResponse) {
    return Intercept_RequestServerList4(g_pfn_RequestFriendsServerList, self, iApp, ppchFilters, nFilters, pResponse);
}

extern "C" __declspec(dllexport) void* SteamAPI_ISteamMatchmakingServers_RequestHistoryServerList(
    void* self, uint32_t iApp, void** ppchFilters, uint32_t nFilters, void* pResponse) {
    return Intercept_RequestServerList4(g_pfn_RequestHistoryServerList, self, iApp, ppchFilters, nFilters, pResponse);
}

extern "C" __declspec(dllexport) void* SteamAPI_ISteamMatchmakingServers_RequestSpectatorServerList(
    void* self, uint32_t iApp, void** ppchFilters, uint32_t nFilters, void* pResponse) {
    return Intercept_RequestServerList4(g_pfn_RequestSpectatorServerList, self, iApp, ppchFilters, nFilters, pResponse);
}

extern "C" __declspec(dllexport) void* SteamAPI_ISteamMatchmakingServers_RequestLANServerList(
    void* self, uint32_t iApp, void* pResponse) {
    LoadConfig();
    if (!g_pfn_RequestLANServerList) return nullptr;
    uint32_t targetApp = g_config.overrideServerListAppId ? g_config.serverListAppIdNum : g_config.maskAppIdNum;
    return g_pfn_RequestLANServerList(self, targetApp, pResponse);
}

extern "C" __declspec(dllexport) uint32_t SteamAPI_ISteamUtils_GetAppID(void* self) {
    uint32_t targetApp = GetResolvedAppID();
    static bool s_logged = false;
    if (!s_logged) {
        s_logged = true;
        ReFixLog("SteamAPI_ISteamUtils_GetAppID returning AppId=%u (Engine=%s, Mode=%s)",
                 targetApp, g_config.engineType.c_str(), ReFix::NetworkModeManager::IsGoldbergBackendActive() ? "Goldberg" : "Valve");
    }
    return targetApp;
}

extern "C" __declspec(dllexport) bool SteamAPI_ISteamUtils_IsAPICallCompleted(void* self, uint64_t hSteamAPICall, bool* pbFailed) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        return UnrealSteamEmu::IsAPICallCompleted(hSteamAPICall, pbFailed);
    }
    if (EnsureOriginal()) {
        typedef bool (*fn_t)(void*, uint64_t, bool*);
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_ISteamUtils_IsAPICallCompleted");
        if (pfn) return pfn(self, hSteamAPICall, pbFailed);
    }
    return false;
}

extern "C" __declspec(dllexport) int SteamAPI_ISteamUtils_GetAPICallFailureReason(void* self, uint64_t hSteamAPICall) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        return UnrealSteamEmu::GetAPICallFailureReason(hSteamAPICall);
    }
    if (EnsureOriginal()) {
        typedef int (*fn_t)(void*, uint64_t);
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_ISteamUtils_GetAPICallFailureReason");
        if (pfn) return pfn(self, hSteamAPICall);
    }
    return -1; // k_ESteamAPICallFailureNone
}

extern "C" __declspec(dllexport) bool SteamAPI_ISteamUtils_GetAPICallResult(void* self, uint64_t hSteamAPICall, void* pCallback, int cubCallback, int iCallbackExpected, bool* pbFailed) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        return UnrealSteamEmu::GetAPICallResult(hSteamAPICall, pCallback, cubCallback, iCallbackExpected, pbFailed);
    }
    if (EnsureOriginal()) {
        typedef bool (*fn_t)(void*, uint64_t, void*, int, int, bool*);
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_ISteamUtils_GetAPICallResult");
        if (pfn) return pfn(self, hSteamAPICall, pCallback, cubCallback, iCallbackExpected, pbFailed);
    }
    return false;
}

extern "C" __declspec(dllexport) const char* SteamAPI_ISteamUtils_GetIPCountry(void* self) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        return "US";
    }
    if (EnsureOriginal()) {
        typedef const char* (*fn_t)(void*);
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_ISteamUtils_GetIPCountry");
        if (pfn) return pfn(self);
    }
    return "US";
}

extern "C" __declspec(dllexport) const char* SteamAPI_ISteamUtils_GetSteamUILanguage(void* self) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        return UnrealSteamEmu::GetGameLanguage();
    }
    if (EnsureOriginal()) {
        typedef const char* (*fn_t)(void*);
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_ISteamUtils_GetSteamUILanguage");
        if (pfn) return pfn(self);
    }
    return "english";
}

extern "C" __declspec(dllexport) uint32_t SteamAPI_ISteamUtils_GetSecondsSinceAppActive(void* self) {
    static auto s_appStart = std::chrono::steady_clock::now();
    auto now = std::chrono::steady_clock::now();
    return (uint32_t)std::chrono::duration_cast<std::chrono::seconds>(now - s_appStart).count();
}

extern "C" __declspec(dllexport) uint32_t SteamAPI_ISteamUtils_GetServerRealTime(void* self) {
    return (uint32_t)time(nullptr);
}

extern "C" __declspec(dllexport) bool SteamAPI_ISteamNetworking_SendP2PPacket(void* self, uint64_t steamIDRemote, const void* pubData, uint32_t cubData, int eP2PSendType, int nChannel) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        return UnrealSteamEmu::Networking_SendP2PPacket(steamIDRemote, pubData, cubData, eP2PSendType, nChannel);
    }
    if (EnsureOriginal()) {
        typedef bool (*fn_t)(void*, uint64_t, const void*, uint32_t, int, int);
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_ISteamNetworking_SendP2PPacket");
        if (pfn) return pfn(self, steamIDRemote, pubData, cubData, eP2PSendType, nChannel);
    }
    return false;
}

extern "C" __declspec(dllexport) bool SteamAPI_ISteamNetworking_IsP2PPacketAvailable(void* self, uint32_t* pcubMsgSize, int nChannel) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        return UnrealSteamEmu::Networking_IsP2PPacketAvailable(pcubMsgSize, nChannel);
    }
    if (EnsureOriginal()) {
        typedef bool (*fn_t)(void*, uint32_t*, int);
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_ISteamNetworking_IsP2PPacketAvailable");
        if (pfn) return pfn(self, pcubMsgSize, nChannel);
    }
    return false;
}

extern "C" __declspec(dllexport) bool SteamAPI_ISteamNetworking_ReadP2PPacket(void* self, void* pubDest, uint32_t cubDest, uint32_t* pcubMsgSize, uint64_t* psteamIDRemote, int nChannel) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        return UnrealSteamEmu::Networking_ReadP2PPacket(pubDest, cubDest, pcubMsgSize, psteamIDRemote, nChannel);
    }
    if (EnsureOriginal()) {
        typedef bool (*fn_t)(void*, void*, uint32_t, uint32_t*, uint64_t*, int);
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_ISteamNetworking_ReadP2PPacket");
        if (pfn) return pfn(self, pubDest, cubDest, pcubMsgSize, psteamIDRemote, nChannel);
    }
    return false;
}

extern "C" __declspec(dllexport) bool SteamAPI_ISteamNetworking_AcceptP2PSessionWithUser(void* self, uint64_t steamIDRemote) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        return UnrealSteamEmu::Networking_AcceptP2PSessionWithUser(steamIDRemote);
    }
    if (EnsureOriginal()) {
        typedef bool (*fn_t)(void*, uint64_t);
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_ISteamNetworking_AcceptP2PSessionWithUser");
        if (pfn) return pfn(self, steamIDRemote);
    }
    return true;
}

extern "C" __declspec(dllexport) bool SteamAPI_ISteamNetworking_CloseP2PSessionWithUser(void* self, uint64_t steamIDRemote) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        return UnrealSteamEmu::Networking_CloseP2PSessionWithUser(steamIDRemote);
    }
    if (EnsureOriginal()) {
        typedef bool (*fn_t)(void*, uint64_t);
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_ISteamNetworking_CloseP2PSessionWithUser");
        if (pfn) return pfn(self, steamIDRemote);
    }
    return true;
}

extern "C" __declspec(dllexport) bool SteamAPI_ISteamUser_BLoggedOn(void* self) {
    return true;
}

extern "C" __declspec(dllexport) const char* __cdecl SteamAPI_ISteamFriends_GetPersonaName(void* self) {
    if (UnrealSteamEmu::IsInitialized()) {
        return UnrealSteamEmu::GetPersonaName();
    }
    if (g_pfn_GetPersonaName && self) {
        return g_pfn_GetPersonaName(self);
    }
    return UnrealSteamEmu::GetPersonaName();
}

extern "C" __declspec(dllexport) int __cdecl SteamAPI_ISteamFriends_GetPersonaState(void* self) {
    return 1; // k_EPersonaStateOnline
}

extern "C" __declspec(dllexport) const char* __cdecl SteamAPI_ISteamFriends_GetFriendPersonaName(void* self, uint64_t steamIDFriend) {
    return UnrealSteamEmu::GetFriendPersonaName(steamIDFriend);
}

extern "C" __declspec(dllexport) int __cdecl SteamAPI_ISteamFriends_GetSmallFriendAvatar(void* self, uint64_t steamIDFriend) {
    return ReFixOverlay::GetAvatarHandle(steamIDFriend, 32);
}

extern "C" __declspec(dllexport) int __cdecl SteamAPI_ISteamFriends_GetMediumFriendAvatar(void* self, uint64_t steamIDFriend) {
    return ReFixOverlay::GetAvatarHandle(steamIDFriend, 64);
}

extern "C" __declspec(dllexport) int __cdecl SteamAPI_ISteamFriends_GetLargeFriendAvatar(void* self, uint64_t steamIDFriend) {
    return ReFixOverlay::GetAvatarHandle(steamIDFriend, 184);
}

extern "C" __declspec(dllexport) bool __cdecl SteamAPI_ISteamFriends_SetRichPresence(void* self, const char* pchKey, const char* pchValue) {
    ReFixLog("SteamAPI_ISteamFriends_SetRichPresence Hook: Key='%s', Value='%s'",
             pchKey ? pchKey : "", pchValue ? pchValue : "");
    bool emuOk = UnrealSteamEmu::SetRichPresence(pchKey, pchValue);
    if (ReFix::NetworkModeManager::IsOnline() && g_pfn_SetRichPresence && self) {
        return g_pfn_SetRichPresence(self, pchKey, pchValue);
    }
    return emuOk;
}

extern "C" __declspec(dllexport) bool __cdecl SteamAPI_ISteamFriends_ClearRichPresence(void* self) {
    UnrealSteamEmu::ClearRichPresence();
    if (ReFix::NetworkModeManager::IsOnline() && EnsureOriginal() && g_hOriginalDll && self) {
        typedef void(__cdecl* fn_t)(void*);
        static fn_t pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_ISteamFriends_ClearRichPresence");
        if (pfn) pfn(self);
    }
    return true;
}

extern "C" __declspec(dllexport) uint64_t __cdecl SteamAPI_ISteamUser_GetSteamID(void* self) {
    if (UnrealSteamEmu::IsInitialized()) {
        return UnrealSteamEmu::GetLocalSteamID();
    }
    if (g_pfn_GetSteamID && self) {
        return g_pfn_GetSteamID(self);
    }
    return UnrealSteamEmu::GetLocalSteamID();
}

extern "C" __declspec(dllexport) bool __cdecl SteamAPI_ISteamUtils_GetImageSize(void* self, int iImage, uint32_t* pnWidth, uint32_t* pnHeight) {
    return ReFixOverlay::GetImageSize(iImage, pnWidth, pnHeight);
}

extern "C" __declspec(dllexport) bool __cdecl SteamAPI_ISteamUtils_GetImageRGBA(void* self, int iImage, uint8_t* pubDest, int nDestBufferSize) {
    return ReFixOverlay::GetImageRGBA(iImage, pubDest, nDestBufferSize);
}

extern "C" __declspec(dllexport) bool __cdecl SteamAPI_ISteamUserStats_RequestCurrentStats(void* self) {
    return UnrealSteamEmu::RequestCurrentStats();
}

extern "C" __declspec(dllexport) bool __cdecl SteamAPI_ISteamRemoteStorage_FileWrite(void* self, const char* pchFile, const void* pvData, int32_t cubData) {
    return UnrealSteamEmu::RemoteStorage_FileWrite(pchFile, pvData, cubData);
}

extern "C" __declspec(dllexport) int32_t __cdecl SteamAPI_ISteamRemoteStorage_FileRead(void* self, const char* pchFile, void* pvData, int32_t cubDataToRead) {
    return UnrealSteamEmu::RemoteStorage_FileRead(pchFile, pvData, cubDataToRead);
}

extern "C" __declspec(dllexport) bool __cdecl SteamAPI_ISteamRemoteStorage_FileExists(void* self, const char* pchFile) {
    return UnrealSteamEmu::RemoteStorage_FileExists(pchFile);
}

extern "C" __declspec(dllexport) int32_t __cdecl SteamAPI_ISteamRemoteStorage_GetFileSize(void* self, const char* pchFile) {
    return UnrealSteamEmu::RemoteStorage_GetFileSize(pchFile);
}

extern "C" __declspec(dllexport) bool __cdecl SteamAPI_ISteamRemoteStorage_FileDelete(void* self, const char* pchFile) {
    return UnrealSteamEmu::RemoteStorage_FileDelete(pchFile);
}

extern "C" __declspec(dllexport) bool __cdecl SteamAPI_ISteamRemoteStorage_IsCloudEnabledForAccount(void* self) {
    return true;
}

extern "C" __declspec(dllexport) bool __cdecl SteamAPI_ISteamRemoteStorage_IsCloudEnabledForApp(void* self) {
    return true;
}

extern "C" __declspec(dllexport) bool __cdecl SteamAPI_ISteamRemoteStorage_GetQuota(void* self, uint64_t* pnTotalBytes, uint64_t* puAvailableBytes) {
    if (pnTotalBytes) *pnTotalBytes = 10737418240ULL;
    if (puAvailableBytes) *puAvailableBytes = 10737418240ULL;
    return true;
}


// =============================================================================
// CS:GO Panorama UI Hook (Fixes mainmenu.js ItemInfo reference error & enables Right Sidebar)
// =============================================================================
typedef void* (__thiscall *FnPanoramaRunScript)(void* pThis, void* pPanel, const char* pchScript, const char* pchPath, int nLine, int nParam5, int bParam6, int bParam7);
static FnPanoramaRunScript g_orig_PanoramaRunScript = nullptr;

static const std::string& GetInjectedBundle() {
    static const std::string s_stubs =
        "var CharacterAnims=CharacterAnims||{PlayAnimsOnPanel:function(){}};\n"
        "var ItemInfo=ItemInfo||{GetOrUpdateVanityCharacterSettings:function(){return{activity:'',arrModifiers:[]};}};\n"
        "var LicenseUtil=LicenseUtil||{GetCurrentLicense:function(){return 'purchased';}};\n";
    return s_stubs;
}

static void* __fastcall Hooked_PanoramaRunScript(void* pThis, void* /*edx*/, void* pPanel, const char* pchScript, const char* pchPath, int nLine, int nParam5, int bParam6, int bParam7)
{
    if (pchPath && pchScript) {
        if (strstr(pchPath, "mainmenu.js") && !strstr(pchPath, "mainmenu_play.js")) {
            ReFixLog("[PanoramaHook] Intercepting mainmenu.js execution (%zu bytes)", strlen(pchScript));
            std::string script = pchScript;

            const std::string& bundle = GetInjectedBundle();

            auto replaceAll = [](std::string& str, const std::string& from, const std::string& to) {
                size_t start_pos = 0;
                while((start_pos = str.find(from, start_pos)) != std::string::npos) {
                    str.replace(start_pos, from.length(), to);
                    start_pos += to.length();
                }
            };

            replaceAll(script, "MainMenu.InitVanity();", "try{MainMenu.InitVanity();}catch(e){$.Msg('InitVanity err: '+e);}");
            replaceAll(script, "MainMenu.InitFriendsList();", "try{MainMenu.InitFriendsList();}catch(e){$.Msg('InitFriendsList err: '+e);}");
            replaceAll(script, "MainMenu.InitNewsAndStore();", "try{MainMenu.InitNewsAndStore();}catch(e){$.Msg('InitNewsAndStore err: '+e);}");

            std::string modifiedScript = bundle + script;
            return g_orig_PanoramaRunScript(pThis, pPanel, modifiedScript.c_str(), pchPath, nLine, nParam5, bParam6, bParam7);
        }
        else if (strstr(pchPath, "mainmenu_play.js")) {
            ReFixLog("[PanoramaHook] Intercepting mainmenu_play.js execution (%zu bytes) - injecting ReFix LAN Play Menu", strlen(pchScript));
            std::string playExt = refix::panorama::GetRefixPlayMenuScript();
            static const std::string kLabelToken = "__REFIX_LAN_SERVER_LABEL__";
            size_t tok = playExt.find(kLabelToken);
            if (tok != std::string::npos)
                playExt.replace(tok, kLabelToken.size(), refix::overlay::i18n::Spanish() ? "SERVIDOR LAN" : "LAN SERVER");
            std::string modifiedScript = std::string(pchScript) + "\n;\n" + playExt;
            return g_orig_PanoramaRunScript(pThis, pPanel, modifiedScript.c_str(), pchPath, nLine, nParam5, bParam6, bParam7);
        }
    }
    return g_orig_PanoramaRunScript(pThis, pPanel, pchScript, pchPath, nLine, nParam5, bParam6, bParam7);
}

// Version-independent lookup: CUIEngine::RunScript pushes its VPROF label "CUIEngine::RunScript (compile+run)".
// Find the instruction that references the string and walk back to the function prologue (55 8B EC) that follows
// int3/nop padding. Falls back to the 2019 byte pattern when the label is missing.
static void* FindPanoramaRunScriptByAnchor(uint8_t* base, size_t size) {
    static const char kLabel[] = "CUIEngine::RunScript (compile+run)";
    uint8_t* str = nullptr;
    for (size_t i = 0; i + sizeof(kLabel) <= size; ++i)
        if (base[i] == 'C' && memcmp(base + i, kLabel, sizeof(kLabel)) == 0) { str = base + i; break; }
    if (!str) return nullptr;
    uint32_t va = (uint32_t)(uintptr_t)str;
    // Only code references count (data tables also hold the pointer), and only the stack-aligned prologue
    // (55 8B EC 83 E4 F8) of the 8-argument RunScript the hook is written for: other shapes are left alone.
    PIMAGE_NT_HEADERS nt = (PIMAGE_NT_HEADERS)(base + ((PIMAGE_DOS_HEADER)base)->e_lfanew);
    PIMAGE_SECTION_HEADER sec = IMAGE_FIRST_SECTION(nt);
    for (WORD s = 0; s < nt->FileHeader.NumberOfSections; ++s, ++sec) {
        if (!(sec->Characteristics & IMAGE_SCN_MEM_EXECUTE)) continue;
        uint8_t* begin = base + sec->VirtualAddress;
        uint8_t* end = begin + (std::min<size_t>)(sec->Misc.VirtualSize, size - sec->VirtualAddress);
        for (uint8_t* ref = begin + 1; ref + 4 <= end; ++ref) {
            if (memcmp(ref, &va, 4) != 0) continue;
            for (uint8_t* p = ref; p > ref - 0x200 && p > begin + 1; --p) {
                // The first padding boundary is the start of the referencing function: never walk past it into
                // a neighbour (e.g. when RunScript is already patched by MinHook and no longer starts with 55).
                if (p[-1] != 0xCC && p[-1] != 0x90 && p[-1] != 0xC3) continue;
                if (p[0] == 0x55 && p[1] == 0x8B && p[2] == 0xEC && p[3] == 0x83 && p[4] == 0xE4 && p[5] == 0xF8) {
                    ReFixLog("[PanoramaHook] RunScript located through its VPROF label at %p", p);
                    return p;
                }
                if (p[-1] == 0xCC && p[-2] == 0xCC) break;
            }
        }
    }
    return nullptr;
}

static DWORD WINAPI Source_PanoramaHookThread(LPVOID) {
    // Initialisation runs several times per process: hook once, never re-scan a patched panorama.dll.
    static std::atomic<bool> s_started{ false };
    if (s_started.exchange(true)) return 0;
    HMODULE hPan = NULL;
    for (int i = 0; i < 200; ++i) {
        hPan = GetModuleHandleA("panorama.dll");
        if (hPan) break;
        Sleep(50);
    }
    if (!hPan) return 0;

    ReFixLog("[PanoramaHook] Found panorama.dll at %p", hPan);

    PIMAGE_DOS_HEADER dos = (PIMAGE_DOS_HEADER)hPan;
    if (dos->e_magic == IMAGE_DOS_SIGNATURE) {
        PIMAGE_NT_HEADERS nt = (PIMAGE_NT_HEADERS)((uint8_t*)hPan + dos->e_lfanew);
        if (nt->Signature == IMAGE_NT_SIGNATURE) {
            uint8_t* base = (uint8_t*)hPan;
            size_t size = nt->OptionalHeader.SizeOfImage;
            const uint8_t pat[] = { 0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF8, 0x81, 0xEC, 0x74, 0x01 };
            void* found = FindPanoramaRunScriptByAnchor(base, size);
            for (size_t i = 0; !found && i + sizeof(pat) <= size; ++i)
                if (memcmp(base + i, pat, sizeof(pat)) == 0) found = base + i;
            if (found) {
                {
                    void* target = found;
                    ReFixLog("[PanoramaHook] Located RunScript at %p", target);
                    MH_Initialize();
                    if (MH_CreateHook(target, (void*)&Hooked_PanoramaRunScript, (void**)&g_orig_PanoramaRunScript) == MH_OK) {
                        MH_EnableHook(target);
                        ReFixLog("[PanoramaHook] Hooked Panorama RunScript successfully!");
                    } else {
                        ReFixLog("[PanoramaHook] Failed to hook RunScript");
                    }
                }
            } else {
                ReFixLog("[PanoramaHook] RunScript not found in this panorama.dll build");
            }
        }
    }
    return 0;
}

static void* Hooked_ISteamMatchmakingServers_RequestInternetServerList(
    void* self, uint32_t iApp, void** ppchFilters, uint32_t nFilters, void* pResponse)
{
    uint32_t targetApp = g_config.overrideServerListAppId ? g_config.serverListAppIdNum : g_config.maskAppIdNum;
    ReFixLog("ISteamMatchmakingServers::RequestInternetServerList Hook: AppID %u -> %u", iApp, targetApp);
    if (g_orig_VTable_RequestInternetServerList) {
        return g_orig_VTable_RequestInternetServerList(self, targetApp, ppchFilters, nFilters, pResponse);
    } else if (g_pfn_RequestInternetServerList) {
        return g_pfn_RequestInternetServerList(self, targetApp, ppchFilters, nFilters, pResponse);
    }
    return nullptr;
}

static void* Hooked_ISteamMatchmakingServers_RequestLANServerList(
    void* self, uint32_t iApp, void* pResponse)
{
    uint32_t targetApp = g_config.overrideServerListAppId ? g_config.serverListAppIdNum : g_config.maskAppIdNum;
    ReFixLog("ISteamMatchmakingServers::RequestLANServerList Hook: AppID %u -> %u", iApp, targetApp);
    if (g_orig_VTable_RequestLANServerList) {
        return g_orig_VTable_RequestLANServerList(self, targetApp, pResponse);
    } else if (g_pfn_RequestLANServerList) {
        return g_pfn_RequestLANServerList(self, targetApp, pResponse);
    }
    return nullptr;
}

static uint32_t Hooked_ISteamUtils_GetAppID(void* self) {
    uint32_t targetApp = GetResolvedAppID();
    ReFixLog("ISteamUtils::GetAppID Hook returning AppId=%u (Engine=%s, Mode=%s)",
             targetApp, g_config.engineType.c_str(), ReFix::NetworkModeManager::IsGoldbergBackendActive() ? "Goldberg" : "Valve");
    return targetApp;
}

static bool Hooked_ISteamApps_BIsSubscribedApp(void* self, uint32_t appID) {
    if (g_config.bypassLicenseCheck) {
        ReFixLog("ISteamApps::BIsSubscribedApp Hook: appID=%u -> returning true (bypassed)", appID);
        return true;
    }
    if (g_orig_VTable_BIsSubscribedApp) {
        return g_orig_VTable_BIsSubscribedApp(self, appID);
    }
    return true;
}

static bool Hooked_ISteamApps_BIsDlcInstalled(void* self, uint32_t appID) {
    if (g_config.bypassLicenseCheck) {
        ReFixLog("ISteamApps::BIsDlcInstalled Hook: appID=%u -> returning true (bypassed)", appID);
        return true;
    }
    if (g_orig_VTable_BIsDlcInstalled) {
        return g_orig_VTable_BIsDlcInstalled(self, appID);
    }
    return true;
}

static uint32_t g_lastAuthTicketHandle = 0;
static std::vector<uint8_t> g_lastAuthTicketData;

static uint64_t GetMachineUniqueHash() {
    static uint64_t s_hash = 0;
    if (s_hash != 0) return s_hash;

    char compName[MAX_COMPUTERNAME_LENGTH + 1] = { 0 };
    DWORD compLen = sizeof(compName);
    GetComputerNameA(compName, &compLen);

    DWORD volSerial = 0;
    char sysDrive[4] = "C:\\";
    char sysDir[MAX_PATH];
    if (GetSystemDirectoryA(sysDir, MAX_PATH) >= 3) {
        sysDrive[0] = sysDir[0];
        sysDrive[1] = ':';
        sysDrive[2] = '\\';
        sysDrive[3] = '\0';
    }
    GetVolumeInformationA(sysDrive, NULL, 0, &volSerial, NULL, NULL, NULL, 0);

    // FNV-1a 64-bit hash
    uint64_t h = 14695981039346656037ULL;
    for (const char* p = compName; *p; ++p) {
        h ^= (uint8_t)*p;
        h *= 1099511628211ULL;
    }
    h ^= volSerial;
    h *= 1099511628211ULL;

    s_hash = h ? h : 0x123456789ABCDEF0ULL;
    return s_hash;
}

static uint64_t GetMachineUniqueSteamID() {
    if (g_capturedSteamID != 0) return g_capturedSteamID;
    char envBuf[64] = { 0 };
    if (GetEnvironmentVariableA("REFIX_STEAM_ID", envBuf, sizeof(envBuf)) > 0) {
        uint64_t sid = _strtoui64(envBuf, nullptr, 10);
        if (sid != 0) return sid;
    }
    uint64_t mHash = GetMachineUniqueHash();
    uint32_t accountId = (uint32_t)(mHash & 0x0FFFFFFF);
    if (accountId == 0) accountId = 100001;
    return 76561197960265728ULL + accountId; // Standard Steam ID64 calculation
}

static uint64_t GetMachineUniqueToken() {
    uint64_t mHash = GetMachineUniqueHash();
    uint32_t pid = GetCurrentProcessId();
    uint64_t token = (mHash ^ ((uint64_t)pid << 32) ^ 0xA5A5A5A5A5A5A5A5ULL);
    return token ? token : 0x0102030405060708ULL;
}

static std::vector<uint8_t> GenerateDummyAuthTicket() {
    uint64_t steam_id = GetMachineUniqueSteamID();
    uint64_t token = GetMachineUniqueToken();
    uint32_t date = (uint32_t)time(nullptr);
    uint32_t gc_len = 24;

    std::vector<uint8_t> ticket(72, 0);
    memcpy(ticket.data(), &gc_len, 4);
    memcpy(ticket.data() + 4, &token, 8);
    memcpy(ticket.data() + 12, &steam_id, 8);
    memcpy(ticket.data() + 20, &date, 4);

    uint32_t appId = g_maskAppIdNum ? g_maskAppIdNum : 480;
    memcpy(ticket.data() + 24, &appId, 4);
    uint32_t ip = 0x0100007F; // 127.0.0.1
    memcpy(ticket.data() + 28, &ip, 4);
    memcpy(ticket.data() + 32, &ip, 4);

    for (size_t i = 36; i < ticket.size(); i++) {
        ticket[i] = (uint8_t)((token >> ((i % 8) * 8)) ^ (steam_id >> ((i % 8) * 8)) ^ (uint8_t)i);
    }
    ReFixLog("GenerateDummyAuthTicket: steam_id=%llu, token=0x%016llX, size=%zu", steam_id, token, ticket.size());
    return ticket;
}

typedef bool (*fn_BLoggedOn_t)(void* self);
static fn_BLoggedOn_t g_orig_VTable_BLoggedOn = nullptr;

static bool Hooked_ISteamUser_BLoggedOn(void* self) {
    ReFixLog("ISteamUser::BLoggedOn Hook -> returning true");
    return true;
}

typedef uint32_t (*fn_VTable_GetAuthSessionTicket_t)(void* self, void* pTicket, int cbMaxTicket, uint32_t* pcbTicket);
static fn_VTable_GetAuthSessionTicket_t g_orig_VTable_GetAuthSessionTicket = nullptr;

static void DispatchAuthCallbacksImmediately(int targetCallback);

static uint32_t Hooked_VTable_GetAuthSessionTicket(void* self, void* pTicket, int cbMaxTicket, uint32_t* pcbTicket) {
    uint32_t handle = 1;
    if (g_orig_VTable_GetAuthSessionTicket) {
        handle = g_orig_VTable_GetAuthSessionTicket(self, pTicket, cbMaxTicket, pcbTicket);
    }
    ReFixLog("ISteamUser::GetAuthSessionTicket (VTable index 13) -> handle=%u, cbTicket=%u", handle, (pcbTicket ? *pcbTicket : 0));
    if (handle != 0) {
        g_lastAuthTicketHandle = handle;
    }
    if (pTicket && pcbTicket && *pcbTicket > 0) {
        g_lastAuthTicketData.assign((uint8_t*)pTicket, (uint8_t*)pTicket + *pcbTicket);
    }
    DispatchAuthCallbacksImmediately(163);
    DispatchAuthCallbacksImmediately(168);
    return handle;
}

typedef uint32_t (*fn_VTable_GetAuthTicketForWebApi_t)(void* self, const char* pchIdentity);
static fn_VTable_GetAuthTicketForWebApi_t g_orig_VTable_GetAuthTicketForWebApi = nullptr;

static uint32_t Hooked_VTable_GetAuthTicketForWebApi(void* self, const char* pchIdentity) {
    uint32_t handle = 1;
    if (g_orig_VTable_GetAuthTicketForWebApi) {
        handle = g_orig_VTable_GetAuthTicketForWebApi(self, pchIdentity);
    }
    ReFixLog("ISteamUser::GetAuthTicketForWebApi (VTable index 14) -> handle=%u, pchIdentity='%s'", handle, pchIdentity ? pchIdentity : "");
    if (handle != 0) {
        g_lastAuthTicketHandle = handle;
    }
    if (g_lastAuthTicketData.empty()) {
        g_lastAuthTicketData = GenerateDummyAuthTicket();
    }
    DispatchAuthCallbacksImmediately(168);
    DispatchAuthCallbacksImmediately(163);
    return handle;
}

static bool g_vtableHooksInstalled = false;

static void EnsureMatchmakingServersInterfaceHooked(void* pMMS, const char* pszVersion) {
    if (!pMMS) return;
    HookVTableMethod(pMMS, 0, (void*)Hooked_ISteamMatchmakingServers_RequestInternetServerList, (void**)&g_orig_VTable_RequestInternetServerList);
    HookVTableMethod(pMMS, 1, (void*)Hooked_ISteamMatchmakingServers_RequestLANServerList, (void**)&g_orig_VTable_RequestLANServerList);
    ReFixLog("EnsureMatchmakingServersInterfaceHooked: Hooked RequestInternetServerList(0), RequestLANServerList(1) for %p (version='%s')",
             pMMS, pszVersion ? pszVersion : "unknown");
}

static void EnsureMatchmakingInterfaceHooked(void* pMM, const char* pszVersion) {
    if (!pMM) return;
    void** vt = *(void***)pMM;
    if (vt) {
        if (!g_orig_VTable_AddStringFilter) g_orig_VTable_AddStringFilter = (fn_VTable_AddStringFilter_t)vt[5];
        if (!g_orig_VTable_AddNumericalFilter) g_orig_VTable_AddNumericalFilter = (fn_VTable_AddNumericalFilter_t)vt[6];
        if (!g_orig_VTable_AddNearValueFilter) g_orig_VTable_AddNearValueFilter = (fn_VTable_AddNearValueFilter_t)vt[7];
        if (!g_orig_VTable_AddFilterSlotsAvailable) g_orig_VTable_AddFilterSlotsAvailable = (fn_VTable_AddFilterSlotsAvailable_t)vt[8];
        if (!g_orig_VTable_AddDistanceFilter) g_orig_VTable_AddDistanceFilter = (fn_VTable_AddDistanceFilter_t)vt[9];
        if (!g_orig_VTable_AddResultCountFilter) g_orig_VTable_AddResultCountFilter = (fn_VTable_AddResultCountFilter_t)vt[10];
        if (!g_orig_VTable_AddCompatibleMembersFilter) g_orig_VTable_AddCompatibleMembersFilter = (fn_VTable_AddCompatibleMembersFilter_t)vt[11];
        if (!g_orig_VTable_GetLobbyData) g_orig_VTable_GetLobbyData = (fn_VTable_GetLobbyData_t)vt[19];
        if (!g_orig_VTable_GetLobbyDataCount) g_orig_VTable_GetLobbyDataCount = (fn_VTable_GetLobbyDataCount_t)vt[21];
        if (!g_orig_VTable_GetLobbyDataByIndex) g_orig_VTable_GetLobbyDataByIndex = (fn_VTable_GetLobbyDataByIndex_t)vt[22];
    }
    HookVTableMethod(pMM, 4, (void*)Hooked_ISteamMatchmaking_RequestLobbyList, (void**)&g_orig_VTable_RequestLobbyList);
    HookVTableMethod(pMM, 5, (void*)Hooked_ISteamMatchmaking_AddRequestLobbyListStringFilter, (void**)&g_orig_VTable_AddStringFilter);
    HookVTableMethod(pMM, 6, (void*)Hooked_ISteamMatchmaking_AddRequestLobbyListNumericalFilter, (void**)&g_orig_VTable_AddNumericalFilter);
    HookVTableMethod(pMM, 7, (void*)Hooked_ISteamMatchmaking_AddRequestLobbyListNearValueFilter, (void**)&g_orig_VTable_AddNearValueFilter);
    HookVTableMethod(pMM, 8, (void*)Hooked_ISteamMatchmaking_AddRequestLobbyListFilterSlotsAvailable, (void**)&g_orig_VTable_AddFilterSlotsAvailable);
    HookVTableMethod(pMM, 9, (void*)Hooked_ISteamMatchmaking_AddRequestLobbyListDistanceFilter, (void**)&g_orig_VTable_AddDistanceFilter);
    HookVTableMethod(pMM, 10, (void*)Hooked_ISteamMatchmaking_AddRequestLobbyListResultCountFilter, (void**)&g_orig_VTable_AddResultCountFilter);
    HookVTableMethod(pMM, 11, (void*)Hooked_ISteamMatchmaking_AddRequestLobbyListCompatibleMembersFilter, (void**)&g_orig_VTable_AddCompatibleMembersFilter);
    HookVTableMethod(pMM, 13, (void*)Hooked_ISteamMatchmaking_CreateLobby, (void**)&g_orig_VTable_CreateLobby);
    HookVTableMethod(pMM, 14, (void*)Hooked_ISteamMatchmaking_JoinLobby, (void**)&g_orig_VTable_JoinLobby);
    HookVTableMethod(pMM, 15, (void*)Hooked_ISteamMatchmaking_LeaveLobby, (void**)&g_orig_VTable_LeaveLobby);
    HookVTableMethod(pMM, 16, (void*)Hooked_ISteamMatchmaking_InviteUserToLobby, (void**)&g_orig_VTable_InviteUserToLobby);
    HookVTableMethod(pMM, 19, (void*)Hooked_ISteamMatchmaking_GetLobbyData, (void**)&g_orig_VTable_GetLobbyData);
    HookVTableMethod(pMM, 20, (void*)Hooked_ISteamMatchmaking_SetLobbyData, (void**)&g_orig_VTable_SetLobbyData);
    HookVTableMethod(pMM, 21, (void*)Hooked_ISteamMatchmaking_GetLobbyDataCount, (void**)&g_orig_VTable_GetLobbyDataCount);
    HookVTableMethod(pMM, 22, (void*)Hooked_ISteamMatchmaking_GetLobbyDataByIndex, (void**)&g_orig_VTable_GetLobbyDataByIndex);
    HookVTableMethod(pMM, 24, (void*)Hooked_ISteamMatchmaking_GetLobbyMemberData, (void**)&g_orig_VTable_GetLobbyMemberData);
    ReFixLog("EnsureMatchmakingInterfaceHooked: Installed VTable hooks (slots 4-16, 19-22, 24) for %p (version='%s')",
             pMM, pszVersion ? pszVersion : "unknown");
}

// Trailing digits of an interface version string ("SteamFriends013" -> 13), 0 when there are none.
static int ReFixInterfaceVersionNumber(const char* pszVersion) {
    const char* end = pszVersion + strlen(pszVersion);
    const char* digits = end;
    while (digits > pszVersion && digits[-1] >= '0' && digits[-1] <= '9') --digits;
    return digits < end ? atoi(digits) : 0;
}

static void HookInterfaceByVersion(void* iface, const char* pszVersion) {
    if (!iface || !pszVersion) return;
    if (strstr(pszVersion, "SteamMatchMakingServers") || strstr(pszVersion, "SteamMatchmakingServers")) {
        EnsureMatchmakingServersInterfaceHooked(iface, pszVersion);
    }
    else if (strstr(pszVersion, "SteamMatchMaking") || strstr(pszVersion, "SteamMatchmaking")) {
        EnsureMatchmakingInterfaceHooked(iface, pszVersion);
    }
    else if (strstr(pszVersion, "SteamUtils")) {
        HookVTableMethod(iface, 9, (void*)Hooked_ISteamUtils_GetAppID, (void**)&g_orig_VTable_GetAppID);
    }
    else if (strstr(pszVersion, "SteamApps")) {
        HookVTableMethod(iface, 6, (void*)Hooked_ISteamApps_BIsSubscribedApp, (void**)&g_orig_VTable_BIsSubscribedApp);
        HookVTableMethod(iface, 7, (void*)Hooked_ISteamApps_BIsDlcInstalled, (void**)&g_orig_VTable_BIsDlcInstalled);
    }
    else if (strstr(pszVersion, "SteamFriends") && ReFixInterfaceVersionNumber(pszVersion) >= 15) {
        // These slots are the SteamFriends015+ layout; older ABIs (SteamFriends013 in Dark Souls III) hold other methods there
        HookVTableMethod(iface, 8, (void*)Hooked_ISteamFriends_GetFriendGamePlayed, (void**)&g_orig_VTable_GetFriendGamePlayed);
        HookVTableMethod(iface, 15, (void*)Hooked_ISteamFriends_ActivateGameOverlayInviteDialog, (void**)&g_orig_VTable_ActivateGameOverlayInviteDialog);
        HookVTableMethod(iface, 16, (void*)Hooked_ISteamFriends_InviteUserToGame, (void**)&g_orig_VTable_InviteUserToGame);
        HookVTableMethod(iface, 43, (void*)Hooked_ISteamFriends_SetRichPresence, (void**)&g_orig_VTable_SetRichPresence);
    }
}

// Logs each interface version once, with whether it was served: a game that quits right after SteamAPI_Init
// usually asked for one ReFix did not serve.
static void* LogInterfaceOnce(const char* how, const char* version, void* iface) {
    static std::mutex mu;
    static std::set<std::string> seen;
    std::lock_guard<std::mutex> lock(mu);
    if (seen.insert(version).second) ReFixLog("[Interfaces] %s '%s' -> %s", how, version, iface ? "served" : "NULL");
    return iface;
}

extern "C" __declspec(dllexport) void* SteamInternal_FindOrCreateUserInterface(uint32_t hSteamUser, const char* pszVersion) {
    if (!pszVersion) return nullptr;
    auto provider = ReFix::ProviderFactory::GetSteamProvider();

    // In LAN/offline mode, strictly route through LanSteamProvider (BLOQUEANTE 9 & 10)
    if (!ReFix::NetworkModeManager::IsOnline()) {
        return LogInterfaceOnce("user", pszVersion, provider->FindOrCreateUserInterface(hSteamUser, pszVersion));
    }

    // In Online mode, query provider (which delegates to original Valve DLL)
    void* iface = provider->FindOrCreateUserInterface(hSteamUser, pszVersion);
    if (!iface && pszVersion && strstr(pszVersion, "STEAMTIMELINE")) {
        // Fallback to UnrealSteamEmu only for modern interfaces (such as STEAMTIMELINE_INTERFACE_V004)
        iface = UnrealSteamEmu::FindOrCreateUserInterface(hSteamUser, pszVersion);
    }
    if (!iface) return nullptr;
    HookInterfaceByVersion(iface, pszVersion);
    return iface;
}

extern "C" __declspec(dllexport) void* SteamInternal_CreateInterface(const char* pszVersion) {
    if (!pszVersion) return nullptr;
    auto provider = ReFix::ProviderFactory::GetSteamProvider();
    
    if (!ReFix::NetworkModeManager::IsOnline()) {
        return LogInterfaceOnce("create", pszVersion, provider->CreateInterface(pszVersion));
    }

    // In Online mode, query provider (which delegates to original Valve DLL)
    void* iface = provider->CreateInterface(pszVersion);
    if (!iface && pszVersion && strstr(pszVersion, "STEAMTIMELINE")) {
        iface = UnrealSteamEmu::CreateInterface(pszVersion);
    }
    if (!iface) return nullptr;
    HookInterfaceByVersion(iface, pszVersion);
    return iface;
}

// Pre-1.44 SDKs (CS:GO, older Source games) import a separate game-server flavour of CreateInterface; the
// emulator serves both pipes from the same objects.
extern "C" __declspec(dllexport) void* SteamGameServerInternal_CreateInterface(const char* pszVersion) {
    if (ReFix::NetworkModeManager::IsOnline() && g_hOriginalDll) {
        typedef void* (*fn_t)(const char*);
        if (auto pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamGameServerInternal_CreateInterface")) {
            void* iface = pfn(pszVersion);
            if (iface) HookInterfaceByVersion(iface, pszVersion);
            return iface;
        }
    }
    return SteamInternal_CreateInterface(pszVersion);
}

extern "C" __declspec(dllexport) void* CreateInterface(const char* pszVersion, int* pReturnCode) {
    if (!pszVersion) {
        if (pReturnCode) *pReturnCode = 1;
        return nullptr;
    }
    auto provider = ReFix::ProviderFactory::GetSteamProvider();
    void* iface = provider->CreateInterface(pszVersion);
    if (pReturnCode) *pReturnCode = (iface != nullptr) ? 0 : 1;
    return iface;
}

extern "C" __declspec(dllexport) void* SteamAPI_SteamNetworkingSockets_SteamAPI_v012() {
    auto provider = ReFix::ProviderFactory::GetSteamProvider();
    return provider->GetNetworkingSockets();
}

extern "C" __declspec(dllexport) void* SteamAPI_SteamNetworkingUtils_SteamAPI_v004() {
    auto provider = ReFix::ProviderFactory::GetSteamProvider();
    return provider->GetNetworkingUtils();
}

extern "C" __declspec(dllexport) void* SteamAPI_SteamNetworkingMessages_SteamAPI_v002() {
    auto provider = ReFix::ProviderFactory::GetSteamProvider();
    return provider->GetNetworkingMessages();
}

extern "C" __declspec(dllexport) void* SteamAPI_SteamGameServerNetworkingSockets_SteamAPI_v012() {
    auto provider = ReFix::ProviderFactory::GetSteamProvider();
    return provider->GetGameServerNetworkingSockets();
}

extern "C" __declspec(dllexport) void* SteamAPI_SteamGameServerNetworkingMessages_SteamAPI_v002() {
    auto provider = ReFix::ProviderFactory::GetSteamProvider();
    return provider->GetGameServerNetworkingMessages();
}

static void InstallVTableHooks() {
    if (g_vtableHooksInstalled) return;
    if (!ReFix::NetworkModeManager::IsOnline()) {
        ReFixLog("InstallVTableHooks: Skipped in LAN/Offline mode (no Valve DLL hook target needed)");
        return;
    }

    MH_Initialize();

    typedef void* (*fn_GetInterface_t)();

    // 1. ISteamMatchmaking
    fn_GetInterface_t pfnMM = (fn_GetInterface_t)GetProcAddress((HMODULE)g_hOriginalDll, "SteamAPI_SteamMatchmaking_v009");
    if (!pfnMM) pfnMM = (fn_GetInterface_t)GetProcAddress((HMODULE)g_hOriginalDll, "SteamMatchmaking");
    if (pfnMM) {
        void* pMM = pfnMM();
        if (pMM) {
            EnsureMatchmakingInterfaceHooked(pMM, "InstallVTableHooks");
        }
    }

    // 1b. ISteamMatchmakingServers
    fn_GetInterface_t pfnMMS = (fn_GetInterface_t)GetProcAddress((HMODULE)g_hOriginalDll, "SteamAPI_SteamMatchmakingServers_v002");
    if (!pfnMMS) pfnMMS = (fn_GetInterface_t)GetProcAddress((HMODULE)g_hOriginalDll, "SteamMatchmakingServers");
    if (pfnMMS) {
        void* pMMS = pfnMMS();
        if (pMMS) {
            EnsureMatchmakingServersInterfaceHooked(pMMS, "InstallVTableHooks");
        }
    }

    // 2. ISteamUtils
    fn_GetInterface_t pfnUtils = (fn_GetInterface_t)GetProcAddress((HMODULE)g_hOriginalDll, "SteamAPI_SteamUtils_v010");
    if (!pfnUtils) pfnUtils = (fn_GetInterface_t)GetProcAddress((HMODULE)g_hOriginalDll, "SteamUtils");
    if (pfnUtils) {
        void* pUtils = pfnUtils();
        if (pUtils) {
            HookVTableMethod(pUtils, 9, (void*)Hooked_ISteamUtils_GetAppID, (void**)&g_orig_VTable_GetAppID);
        }
    }

    // 3. ISteamUser - No VTable hooks needed; exported wrappers handle user auth cleanly.

    // 4. ISteamApps
    fn_GetInterface_t pfnApps = (fn_GetInterface_t)GetProcAddress((HMODULE)g_hOriginalDll, "SteamAPI_SteamApps_v008");
    if (!pfnApps) pfnApps = (fn_GetInterface_t)GetProcAddress((HMODULE)g_hOriginalDll, "SteamApps");
    if (pfnApps) {
        void* pApps = pfnApps();
        if (pApps) {
            HookVTableMethod(pApps, 6, (void*)Hooked_ISteamApps_BIsSubscribedApp, (void**)&g_orig_VTable_BIsSubscribedApp);
            HookVTableMethod(pApps, 7, (void*)Hooked_ISteamApps_BIsDlcInstalled, (void**)&g_orig_VTable_BIsDlcInstalled);
        }
    }

    // 5. ISteamFriends
    fn_GetInterface_t pfnFriends = (fn_GetInterface_t)GetProcAddress((HMODULE)g_hOriginalDll, "SteamAPI_SteamFriends_v017");
    if (!pfnFriends) pfnFriends = (fn_GetInterface_t)GetProcAddress((HMODULE)g_hOriginalDll, "SteamFriends");
    if (pfnFriends) {
        void* pFriends = pfnFriends();
        if (pFriends) {
            HookVTableMethod(pFriends, 8, (void*)Hooked_ISteamFriends_GetFriendGamePlayed, (void**)&g_orig_VTable_GetFriendGamePlayed);
            HookVTableMethod(pFriends, 15, (void*)Hooked_ISteamFriends_ActivateGameOverlayInviteDialog, (void**)&g_orig_VTable_ActivateGameOverlayInviteDialog);
            HookVTableMethod(pFriends, 16, (void*)Hooked_ISteamFriends_InviteUserToGame, (void**)&g_orig_VTable_InviteUserToGame);
            HookVTableMethod(pFriends, 43, (void*)Hooked_ISteamFriends_SetRichPresence, (void**)&g_orig_VTable_SetRichPresence);
        }
    }

    // 6. ISteamUGC
    fn_GetInterface_t pfnUGC = (fn_GetInterface_t)GetProcAddress((HMODULE)g_hOriginalDll, "SteamAPI_SteamUGC_v016");
    if (!pfnUGC) pfnUGC = (fn_GetInterface_t)GetProcAddress((HMODULE)g_hOriginalDll, "SteamUGC");
    if (pfnUGC) {
        void* pUGC = pfnUGC();
        if (pUGC) {
            void** vtable = *(void***)pUGC;
            if (vtable && vtable[30]) {
                g_orig_VTable_GetItemInstallInfo = (fn_VTable_GetItemInstallInfo_t)vtable[30];
            }
            HookVTableMethod(pUGC, 27, (void*)Hooked_ISteamUGC_GetNumSubscribedItems, (void**)&g_orig_VTable_GetNumSubscribedItems);
            HookVTableMethod(pUGC, 28, (void*)Hooked_ISteamUGC_GetSubscribedItems, (void**)&g_orig_VTable_GetSubscribedItems);
        }
    }

    // 7. ISteamNetworkingUtils -- GetRelayNetworkStatus hook
    // Fixes "Checking Steam Relay..." hang for all ISteamNetworkingSockets games.
    // vtable[0]=AllocateMessage, vtable[1]=GetRelayNetworkStatus (hooked).
    {
        fn_GetInterface_t pfnNetUtils = nullptr;
        pfnNetUtils = (fn_GetInterface_t)GetProcAddress(
            (HMODULE)g_hOriginalDll, "SteamAPI_SteamNetworkingUtils_v003");
        if (!pfnNetUtils)
            pfnNetUtils = (fn_GetInterface_t)GetProcAddress(
                (HMODULE)g_hOriginalDll, "SteamNetworkingUtils_v003");
        if (!pfnNetUtils)
            pfnNetUtils = (fn_GetInterface_t)GetProcAddress(
                (HMODULE)g_hOriginalDll, "SteamNetworkingUtils");
        if (pfnNetUtils) {
            void* pNetUtils = pfnNetUtils();
            if (pNetUtils) {
                HookVTableMethod(pNetUtils, 1,
                    (void*)Hooked_ISteamNetworkingUtils_GetRelayNetworkStatus,
                    (void**)&g_orig_VTable_GetRelayNetworkStatus);
                ReFixLog("InstallVTableHooks: ISteamNetworkingUtils relay hook OK (vtable[1])");
            } else {
                ReFixLog("InstallVTableHooks: ISteamNetworkingUtils->pfn returned null");
            }
        } else {
            ReFixLog("InstallVTableHooks: SteamNetworkingUtils accessor not in valve DLL");
        }
    }
    g_vtableHooksInstalled = true;
    ReFixLog("InstallVTableHooks: All VTable hooks initialized successfully.");
}

typedef void (*fn_SteamAPI_RunCallbacks_t)();
static fn_SteamAPI_RunCallbacks_t g_pfn_RunCallbacks = nullptr;

typedef void (*fn_SteamAPI_ManualDispatch_RunFrame_t)(uint32_t hSteamPipe);
static fn_SteamAPI_ManualDispatch_RunFrame_t g_pfn_ManualDispatch_RunFrame = nullptr;

typedef bool (*fn_SteamAPI_ManualDispatch_GetNextCallback_t)(uint32_t hSteamPipe, void* pCallbackMsg);
static fn_SteamAPI_ManualDispatch_GetNextCallback_t g_pfn_ManualDispatch_GetNextCallback = nullptr;

typedef bool (*fn_SteamAPI_ManualDispatch_GetAPICallResult_t)(uint32_t hSteamPipe, uint64_t hSteamAPICall, void* pCallback, int cubCallback, int iCallbackExpected, bool* pbFailed);
static fn_SteamAPI_ManualDispatch_GetAPICallResult_t g_pfn_ManualDispatch_GetAPICallResult = nullptr;

typedef uint32_t (*fn_SteamAPI_ISteamUser_GetAuthSessionTicket_t)(void* self, void* pTicket, int cbMaxTicket, uint32_t* pcbTicket);
static fn_SteamAPI_ISteamUser_GetAuthSessionTicket_t g_pfn_GetAuthSessionTicket = nullptr;

typedef uint32_t (*fn_SteamAPI_ISteamUser_GetAuthTicketForWebApi_t)(void* self, const char* pchIdentity);
static fn_SteamAPI_ISteamUser_GetAuthTicketForWebApi_t g_pfn_GetAuthTicketForWebApi = nullptr;

static int s_runCallbacksLogged = 0;

struct PendingAuthCallback {
    void* pCallback;
    int iCallback;
    int framesRemaining;
    int dispatchCount;
};
static std::vector<PendingAuthCallback> g_pendingAuthCallbacks;
static std::mutex g_pendingAuthMutex;

#ifndef _WIN64
// Same virtual layout as Valve's CCallbackBase (declaration order identical, so MSVC emits the
// identical vtable); kept local because steam_api_common.h is not included in this TU.
struct ReFixCallbackBaseAbi {
    virtual void Run(void* pvParam) = 0;
    virtual void Run(void* pvParam, bool bIOFailure, uint64_t hSteamAPICall) = 0;
    virtual int GetCallbackSizeBytes() = 0;
};
#endif

static bool SafeCallRun(void* pCallback, void* pData, uint64_t hAPICall = 0) {
    if (!pCallback) return false;
    __try {
#ifndef _WIN64
        // x86: MSVC lays the two CCallbackBase::Run overloads out in reverse declaration order
        // (slot 0 = Run(pv,bIOFailure,hCall), slot 1 = Run(pv)) and they are __thiscall
        // (callee pops args). Let the compiler pick slot + convention via a real virtual call;
        // hand-indexing slots here would unbalance the stack. x64 path below is unchanged.
        if (!*(void***)pCallback) return false;
        if (hAPICall != 0) ((ReFixCallbackBaseAbi*)pCallback)->Run(pData, false, hAPICall);
        else ((ReFixCallbackBaseAbi*)pCallback)->Run(pData);
        return true;
#else
        void** vtable = *(void***)pCallback;
        if (!vtable) return false;

        if (hAPICall != 0) {
            typedef void (*fn_Run1_t)(void* self, void* pvParam, bool bIOFailure, uint64_t hAPICall);
            fn_Run1_t pRun1 = (fn_Run1_t)vtable[1];
            if (pRun1) {
                pRun1(pCallback, pData, false, hAPICall);
                return true;
            }
        } else {
            typedef void (*fn_Run0_t)(void* self, void* pvParam);
            fn_Run0_t pRun0 = (fn_Run0_t)vtable[0];
            if (pRun0) {
                pRun0(pCallback, pData);
                return true;
            }
        }
#endif
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        DWORD code = GetExceptionCode();
        ReFixLog("SafeCallRun: Handled exception 0x%08X on %p", code, pCallback);
        return false;
    }
    return false;
}

// =============================================================================
// ISteamNetworkingUtils Flat Export Interception & Relay Callback Dispatcher
// =============================================================================
struct ReFix_CallbackMsg_t {
    int32_t  m_hSteamUser;
    int32_t  m_iCallback;
    uint8_t* m_pubParam;
    int32_t  m_cubParam;
};

#pragma pack(push, 8)
struct ReFix_SteamAPICallCompleted_t {
    uint64_t m_hAsyncCall;
    int32_t  m_iCallback;
    uint32_t m_cubParam;
};

struct ReFix_LobbyMatchList_t {
    uint32_t m_nLobbiesMatching;
};
#pragma pack(pop)

static std::atomic<bool> g_syntheticRelayPending{ false };
static ReFix_SteamRelayNetworkStatus_t g_syntheticRelayData = {};

static void TriggerSyntheticRelayCallback() {
    g_syntheticRelayPending.store(true, std::memory_order_relaxed);
}

struct RelayCallbackEntry {
    void* pCallback;
    int iCallback;
};
static std::vector<RelayCallbackEntry> g_registeredRelayCallbacks;
static std::mutex g_relayCallbackMutex;

static void TrackRelayCallback(void* pCallback, int iCallback) {
    std::lock_guard<std::mutex> lg(g_relayCallbackMutex);
    for (auto& e : g_registeredRelayCallbacks) {
        if (e.pCallback == pCallback) { e.iCallback = iCallback; return; }
    }
    g_registeredRelayCallbacks.push_back({ pCallback, iCallback });
}

static void UntrackRelayCallback(void* pCallback) {
    std::lock_guard<std::mutex> lg(g_relayCallbackMutex);
    for (auto it = g_registeredRelayCallbacks.begin(); it != g_registeredRelayCallbacks.end(); ) {
        if (it->pCallback == pCallback) {
            it = g_registeredRelayCallbacks.erase(it);
        } else {
            ++it;
        }
    }
}

static void DispatchRelayCallbacks() {
    std::vector<RelayCallbackEntry> snapshot;
    {
        std::lock_guard<std::mutex> lg(g_relayCallbackMutex);
        snapshot = g_registeredRelayCallbacks;
    }
    if (snapshot.empty()) return;

    ReFix_SteamRelayNetworkStatus_t data = {};
    data.m_eAvail = k_eRelayAvail_Current; // 100
    data.m_bPingMeasurementInProgress = 0;
    data.m_eAvailNetworkConfig = k_eRelayAvail_Current;
    data.m_eAvailAnyRelay = k_eRelayAvail_Current;
    strncpy_s(data.m_debugMsg, sizeof(data.m_debugMsg), "OK (ReFix)", _TRUNCATE);

    for (auto& entry : snapshot) {
        if (entry.pCallback) {
            SafeCallRun(entry.pCallback, &data);
        }
    }
}

typedef int (*fn_Flat_GetRelayNetworkStatus_t)(void* self, void* pDetails);
static fn_Flat_GetRelayNetworkStatus_t g_pfn_Flat_GetRelayNetworkStatus = nullptr;

static int Intercepted_SteamAPI_ISteamNetworkingUtils_GetRelayNetworkStatus(void* self, void* pDetails) {
    if (g_pfn_Flat_GetRelayNetworkStatus) {
        g_pfn_Flat_GetRelayNetworkStatus(self, pDetails);
    }
    DWORD elapsed = (g_steamInitTick != 0) ? (GetTickCount() - g_steamInitTick) : 2000;
    // In LAN mode, SDR relay availability is immediate instead of delaying 1500ms.
    int avail = (!ReFix::NetworkModeManager::IsOnline() || elapsed >= 1500) ? k_eRelayAvail_Current : 2;

    if (pDetails) {
        auto* d = static_cast<ReFix_SteamRelayNetworkStatus_t*>(pDetails);
        d->m_eAvail = avail;
        d->m_bPingMeasurementInProgress = (avail != k_eRelayAvail_Current) ? 1 : 0;
        d->m_eAvailNetworkConfig = avail;
        d->m_eAvailAnyRelay = avail;
        if (d->m_debugMsg[0] == '\0')
            strncpy_s(d->m_debugMsg, sizeof(d->m_debugMsg), (avail == k_eRelayAvail_Current) ? "OK (ReFix)" : "Waiting (ReFix)", _TRUNCATE);
    }
    return avail;
}

typedef void (*fn_Flat_InitRelayNetworkAccess_t)(void* self);
static fn_Flat_InitRelayNetworkAccess_t g_pfn_Flat_InitRelayNetworkAccess = nullptr;

static void Intercepted_SteamAPI_ISteamNetworkingUtils_InitRelayNetworkAccess(void* self) {
    if (g_pfn_Flat_InitRelayNetworkAccess) {
        g_pfn_Flat_InitRelayNetworkAccess(self);
    }
    g_syntheticRelayPending.store(true, std::memory_order_relaxed);
    DispatchRelayCallbacks();
}



static void DispatchAuthCallbacksImmediately(int targetCallback) {
    if (g_lastAuthTicketData.empty()) {
        g_lastAuthTicketData = GenerateDummyAuthTicket();
    }
    uint32_t handle = g_lastAuthTicketHandle ? g_lastAuthTicketHandle : 1;
    
    std::vector<void*> targets;
    {
        std::lock_guard<std::mutex> lg(g_pendingAuthMutex);
        for (const auto& item : g_pendingAuthCallbacks) {
            if (item.iCallback == targetCallback && item.pCallback) {
                targets.push_back(item.pCallback);
            }
        }
    }
    for (void* pCb : targets) {
        if (targetCallback == 168) {
            struct {
                uint32_t m_hAuthTicket;
                int32_t  m_eResult;
                int32_t  m_cubTicket;
                uint8_t  m_rgubTicket[1024];
            } data = {};
            data.m_hAuthTicket = handle;
            data.m_eResult = 1; // k_EResultOK
            data.m_cubTicket = (int32_t)g_lastAuthTicketData.size();
            if (data.m_cubTicket > 0 && data.m_cubTicket <= sizeof(data.m_rgubTicket)) {
                memcpy(data.m_rgubTicket, g_lastAuthTicketData.data(), data.m_cubTicket);
            }
            if (SafeCallRun(pCb, &data)) {
                ReFixLog("DispatchAuthCallbacksImmediately: Dispatched 168 (handle=%u) to %p", handle, pCb);
            }
        } else if (targetCallback == 163) {
            struct {
                uint32_t m_hAuthTicket;
                int32_t  m_eResult;
            } data = {};
            data.m_hAuthTicket = handle;
            data.m_eResult = 1; // k_EResultOK
            if (SafeCallRun(pCb, &data)) {
                ReFixLog("DispatchAuthCallbacksImmediately: Dispatched 163 (handle=%u) to %p", handle, pCb);
            }
        }
    }
}

static void DispatchPendingAuthCallbacks() {
    std::vector<PendingAuthCallback> toFire;
    {
        std::lock_guard<std::mutex> lg(g_pendingAuthMutex);
        for (auto it = g_pendingAuthCallbacks.begin(); it != g_pendingAuthCallbacks.end(); ) {
            if (--it->framesRemaining <= 0) {
                toFire.push_back(*it);
                if (it->iCallback == 101 && ++it->dispatchCount < 3) {
                    it->framesRemaining = 1;
                    ++it;
                } else {
                    it = g_pendingAuthCallbacks.erase(it);
                }
            } else {
                ++it;
            }
        }
    }

    for (const auto& item : toFire) {
        if (!item.pCallback) continue;

        if (item.iCallback == 101) {
            struct {
                enum { k_iCallback = 101 };
            } data = {};
            if (SafeCallRun(item.pCallback, &data)) {
                ReFixLog("DispatchPendingAuthCallbacks: Successfully dispatched SteamServersConnected_t (101) to %p (count=%d)", item.pCallback, item.dispatchCount);
            }
        } else if (item.iCallback == 154) {
            struct {
                int32_t m_eResult;
            } data = {};
            data.m_eResult = 1; // k_EResultOK
            if (SafeCallRun(item.pCallback, &data)) {
                ReFixLog("DispatchPendingAuthCallbacks: Successfully dispatched EncryptedAppTicketResponse_t (154) to %p", item.pCallback);
            }
        } else if (item.iCallback == 168) {
            uint32_t handle = g_lastAuthTicketHandle ? g_lastAuthTicketHandle : 1;
            if (g_lastAuthTicketData.empty()) {
                g_lastAuthTicketData = GenerateDummyAuthTicket();
            }
            struct {
                uint32_t m_hAuthTicket;
                int32_t  m_eResult;
                int32_t  m_cubTicket;
                uint8_t  m_rgubTicket[1024];
            } data = {};
            data.m_hAuthTicket = handle;
            data.m_eResult = 1; // k_EResultOK
            data.m_cubTicket = (int32_t)g_lastAuthTicketData.size();
            if (data.m_cubTicket > 0 && data.m_cubTicket <= sizeof(data.m_rgubTicket)) {
                memcpy(data.m_rgubTicket, g_lastAuthTicketData.data(), data.m_cubTicket);
            }

            if (SafeCallRun(item.pCallback, &data, handle)) {
                ReFixLog("DispatchPendingAuthCallbacks: Successfully dispatched GetTicketForWebApiResponse_t (168, handle=%u) to %p", handle, item.pCallback);
            }
        } else if (item.iCallback == 163) {
            uint32_t handle = g_lastAuthTicketHandle ? g_lastAuthTicketHandle : 1;
            struct {
                uint32_t m_hAuthTicket;
                int32_t  m_eResult;
            } data = {};
            data.m_hAuthTicket = handle;
            data.m_eResult = 1; // k_EResultOK

            if (SafeCallRun(item.pCallback, &data, handle)) {
                ReFixLog("DispatchPendingAuthCallbacks: Successfully dispatched GetAuthSessionTicketResponse_t (163, handle=%u) to %p", handle, item.pCallback);
            }
        }
    }
}

static std::thread g_authDispatchThread;
static std::atomic<bool> g_authDispatchRunning{ true };
static std::once_flag g_authDispatchOnce;

static void AuthDispatchWorker() {
    while (g_authDispatchRunning) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        DispatchPendingAuthCallbacks();
    }
}

static void StartAuthDispatchWorker() {
    std::call_once(g_authDispatchOnce, []() {
        g_authDispatchThread = std::thread(AuthDispatchWorker);
        g_authDispatchThread.detach();
    });
}

typedef void (*fn_SteamAPI_UnregisterCallback_t)(void* pCallback);
static fn_SteamAPI_UnregisterCallback_t g_pfn_UnregisterCallback = nullptr;

static void Intercepted_SteamAPI_UnregisterCallback(void* pCallback) {
    UntrackRelayCallback(pCallback);
    UntrackCallback(pCallback);
    {
        std::lock_guard<std::mutex> lg(g_pendingAuthMutex);
        for (auto it = g_pendingAuthCallbacks.begin(); it != g_pendingAuthCallbacks.end(); ) {
            if (it->pCallback == pCallback) {
                it = g_pendingAuthCallbacks.erase(it);
            } else {
                ++it;
            }
        }
    }
    if (!ReFix::NetworkModeManager::IsOnline()) {
        UnrealSteamEmu::UnregisterCallback((CCallbackBase*)pCallback);
    } else if (g_pfn_UnregisterCallback) {
        g_pfn_UnregisterCallback(pCallback);
    }
}

// C++ Interception handlers
extern "C" __declspec(dllexport) void ReFix_EarlyBootHooks();

static void Intercepted_SteamAPI_RegisterCallback(void* pCallback, int iCallback) {
    ReFix_EarlyBootHooks();
    ReFixLog("SteamAPI_RegisterCallback: pCallback=%p, iCallback=%d", pCallback, iCallback);
    
    if (iCallback == 1281) {
        ReFixLog("  -> Intercepted SteamRelayNetworkStatus_t (1281) callback registration for %p", pCallback);
        TrackRelayCallback(pCallback, iCallback);
    }

    if (iCallback == 333) ReFixLog("  -> Intercepted GameLobbyJoinRequested_t (333)");
    else if (iCallback == 337) ReFixLog("  -> Intercepted GameRichPresenceJoinRequested_t (337)");

    // Track join-request callbacks across all engines plus LobbyEnter_t for Godot.
    if (iCallback == 333 || iCallback == 337 || (g_godotIsEngine && iCallback == LobbyEnter_t::k_iCallback)) {
        TrackCallback(pCallback, iCallback);
    }

    if (!ReFix::NetworkModeManager::IsOnline()) {
        UnrealSteamEmu::RegisterCallback((CCallbackBase*)pCallback, iCallback);
    } else if (g_pfn_RegisterCallback) {
        g_pfn_RegisterCallback(pCallback, iCallback);
    } else {
        // g_pfn_RegisterCallback is null (pre-EnsureOriginal or pending):
        // Register in UnrealSteamEmu so static callbacks are never dropped
        UnrealSteamEmu::RegisterCallback((CCallbackBase*)pCallback, iCallback);
    }

    if (ReFix::NetworkModeManager::IsGoldbergBackendActive()) {
        if (iCallback == 101 || iCallback == 154 || iCallback == 163) {
            std::lock_guard<std::mutex> lg(g_pendingAuthMutex);
            g_pendingAuthCallbacks.push_back({ pCallback, iCallback, 0, 0 });
            ReFixLog("  -> Queued auth callback %d for %p", iCallback, pCallback);
        } else if (iCallback == 168) {
            if (s_runCallbacksLogged > 0) {
                // Runtime auth ticket request (e.g. RedpointEOS FSteamCredentialObtainer)
                uint32_t handle = g_lastAuthTicketHandle ? g_lastAuthTicketHandle : 1;
                if (g_lastAuthTicketData.empty()) {
                    g_lastAuthTicketData = GenerateDummyAuthTicket();
                }
                struct {
                    uint32_t m_hAuthTicket;
                    int32_t  m_eResult;
                    int32_t  m_cubTicket;
                    uint8_t  m_rgubTicket[1024];
                } data = {};
                data.m_hAuthTicket = handle;
                data.m_eResult = 1; // k_EResultOK
                data.m_cubTicket = (int32_t)g_lastAuthTicketData.size();
                if (data.m_cubTicket > 0 && data.m_cubTicket <= sizeof(data.m_rgubTicket)) {
                    memcpy(data.m_rgubTicket, g_lastAuthTicketData.data(), data.m_cubTicket);
                }
                if (SafeCallRun(pCallback, &data, handle)) {
                    ReFixLog("  -> Runtime: Immediately dispatched GetTicketForWebApiResponse_t (168, handle=%u) to %p", handle, pCallback);
                }
            } else {
                std::lock_guard<std::mutex> lg(g_pendingAuthMutex);
                g_pendingAuthCallbacks.push_back({ pCallback, iCallback, 0, 0 });
                ReFixLog("  -> Startup: Queued auth callback 168 for %p", pCallback);
            }
        }
    }
}

static bool Intercepted_SetRichPresence(void* self, const char* pchKey, const char* pchValue) {
    ReFixLog("SteamAPI_ISteamFriends_SetRichPresence: Key='%s', Value='%s'",
             pchKey ? pchKey : "", pchValue ? pchValue : "");
    UnrealSteamEmu::SetRichPresence(pchKey, pchValue);

    if (ReFix::NetworkModeManager::IsOnline() && g_pfn_SetRichPresence && self) {
        return g_pfn_SetRichPresence(self, pchKey, pchValue);
    }
    return true;
}

static uint64_t Intercepted_CreateLobby(void* self, int eLobbyType, int cMaxMembers) {
    return Hooked_ISteamMatchmaking_CreateLobby(self, eLobbyType, cMaxMembers);
}

static uint64_t Intercepted_JoinLobby(void* self, uint64_t steamIDLobby) {
    return Hooked_ISteamMatchmaking_JoinLobby(self, steamIDLobby);
}

extern "C" void ReFix_NotifyLobbyID(uint64_t lobbyID) {
    if (lobbyID && lobbyID != g_activeLobbyID) {
        // PROTECTION: If g_activeLobbyID is already a real Steam lobby (0x0186...),
        // do not let a non-lobby / individual SteamID overwrite it and wipe P2P peers.
        bool isCurrentRealLobby = ((g_activeLobbyID >> 56) == 1) && (((g_activeLobbyID >> 48) & 0xFF) == 0x86);
        bool isNewRealLobby = ((lobbyID >> 56) == 1) && (((lobbyID >> 48) & 0xFF) == 0x86);
        if (isCurrentRealLobby && !isNewRealLobby) {
            ReFixLog("ReFix_NotifyLobbyID: Ignored non-lobby ID %llu because real lobby %llu is already active", lobbyID, g_activeLobbyID);
            return;
        }

        g_activeLobbyID = lobbyID;
        ReFixLog("ReFix_NotifyLobbyID: tracking lobby=%llu", lobbyID);

        UpdateP2PPeers(lobbyID);

        // Notify EOS proxy if loaded
        HMODULE hEOS = GetModuleHandleA("EOSSDK-Win64-Shipping.dll");
        if (hEOS) {
            auto pfnSet = (void(*)(uint64_t))GetProcAddress(hEOS, "ReFix_EOS_SetLobbyID");
            if (pfnSet) pfnSet(lobbyID);
        }

        // Register +connect_lobby in Steam Rich Presence for 1-click Steam Join/Invitations
        if (g_pfn_SetRichPresence && g_pfn_SteamFriends) {
            void* friends = g_pfn_SteamFriends();
            if (friends) {
                char connectString[128];
                sprintf_s(connectString, sizeof(connectString), "+connect_lobby %llu", lobbyID);
                g_pfn_SetRichPresence(friends, "connect", connectString);
                ReFixLog("  -> Updated Steam Rich Presence connect string: '%s'", connectString);
            }
        }
    }
}

// Called from eos_proxy.cpp when lobby member list changes (LobbyChatUpdate_t)
extern "C" void ReFix_NotifyLobbyMemberChange(uint64_t lobbyID) {
    if (lobbyID) {
        if (lobbyID != g_activeLobbyID) g_activeLobbyID = lobbyID;
        UpdateP2PPeers(lobbyID);
    }
}

extern "C" __declspec(dllexport) void* ReFix_GetLanCore() {
    return &refix::lan::ILanCore::Get();
}

extern "C" void ReFix_OnGamePortVirtualized(uint16_t newPort) {
    uint64_t targetLobby = g_activeLobbyID;
    if (targetLobby != 0) {
        void* matchmaking = nullptr;
        typedef void* (*fn_SteamMatchmaking_t)();
        auto pfnMM = (fn_SteamMatchmaking_t)GetProcAddress((HMODULE)g_hOriginalDll, "SteamAPI_SteamMatchmaking_v009");
        if (!pfnMM) pfnMM = (fn_SteamMatchmaking_t)GetProcAddress((HMODULE)g_hOriginalDll, "SteamMatchmaking");
        if (pfnMM) matchmaking = pfnMM();
        if (matchmaking) {
            char portStr[16];
            sprintf_s(portStr, sizeof(portStr), "%u", newPort);
            Hooked_ISteamMatchmaking_SetLobbyData(matchmaking, targetLobby, "refix_p2p_port", portStr);
            ReFixLog("[PortVirtualization] Dynamically updated Steam Lobby %llu refix_p2p_port -> %u", targetLobby, newPort);
        }
    }
}

static bool Intercepted_SetLobbyData(void* self, uint64_t steamIDLobby, const char* pchKey, const char* pchValue) {
    return Hooked_ISteamMatchmaking_SetLobbyData(self, steamIDLobby, pchKey, pchValue);
}

static uint64_t Intercepted_RequestLobbyList(void* self) {
    return Hooked_ISteamMatchmaking_RequestLobbyList(self);
}


extern "C" __declspec(dllexport) bool SteamAPI_Init();

static std::atomic<uint64_t> g_ensureOriginalCallCount{ 0 };
static std::atomic<uint64_t> g_valveDllLoadCount{ 0 };

static bool EnsureOriginal() {
    g_ensureOriginalCallCount.fetch_add(1, std::memory_order_relaxed);
    if (!ReFix::NetworkModeManager::IsOnline()) {
        InitializeLanForwardTable();
#if REFIX_LAN_EDITION
        if (refix::overlay::saves::IsIsolateSavesEnabled()) refix::overlay::saves::InitEarly();
#endif
        return true;
    }
    if (g_hOriginalDll) return true;

    std::string proxyDir = GetProxyDllDir();
    std::string exeDir = GetExeDir();

    const char* candNames[] = {
        "steam_api64_valve.dll",
        "steam_api64_original.dll",
        "steam_api64_o.dll",
        "steam_api64.dll.valve"
    };

    std::vector<std::string> fullPaths;
    for (auto name : candNames) fullPaths.push_back(proxyDir + name);
    for (auto name : candNames) fullPaths.push_back(exeDir + name);
    for (auto name : candNames) {
        fullPaths.push_back(std::string(name));
        fullPaths.push_back(proxyDir + "bin\\" + name);
        fullPaths.push_back(exeDir + "bin\\" + name);
        fullPaths.push_back(exeDir + "..\\..\\..\\Engine\\Binaries\\ThirdParty\\Steamworks\\Steamv157\\Win64\\" + name);
        fullPaths.push_back(exeDir + "..\\..\\..\\Engine\\Binaries\\ThirdParty\\Steamworks\\Steamv153\\Win64\\" + name);
    }
    fullPaths.push_back(proxyDir + "valve\\steam_api64.dll");
    fullPaths.push_back(exeDir + "valve\\steam_api64.dll");
    fullPaths.push_back(proxyDir + "bin\\valve\\steam_api64.dll");
    fullPaths.push_back(exeDir + "bin\\valve\\steam_api64.dll");

    // Auto-discover Unity *_Data/Plugins and Plugins/ folders
    std::vector<std::string> searchDirs;
    searchDirs.push_back(proxyDir);
    if (proxyDir != exeDir) searchDirs.push_back(exeDir);

    for (const auto& sDir : searchDirs) {
        WIN32_FIND_DATAA ffd;
        HANDLE hFind = FindFirstFileA((sDir + "*_Data").c_str(), &ffd);
        if (hFind != INVALID_HANDLE_VALUE) {
            do {
                if (ffd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                    std::string dataPlugins64 = sDir + ffd.cFileName + "\\Plugins\\x86_64\\";
                    std::string dataPlugins = sDir + ffd.cFileName + "\\Plugins\\";
                    for (auto name : candNames) {
                        fullPaths.push_back(dataPlugins64 + name);
                        fullPaths.push_back(dataPlugins + name);
                    }
                    fullPaths.push_back(dataPlugins64 + "steam_api64.dll");
                    fullPaths.push_back(dataPlugins + "steam_api64.dll");
                }
            } while (FindNextFileA(hFind, &ffd));
            FindClose(hFind);
        }

        std::string p64 = sDir + "Plugins\\x86_64\\";
        std::string p = sDir + "Plugins\\";
        for (auto name : candNames) {
            fullPaths.push_back(p64 + name);
            fullPaths.push_back(p + name);
        }
        fullPaths.push_back(p64 + "steam_api64.dll");
        fullPaths.push_back(p + "steam_api64.dll");
    }

    // Probe exports to identify a genuine Valve DLL. Newer SDK versions
    // (v08.63+) removed the classic SteamAPI_Init export and only ship
    // SteamAPI_InitFlat / SteamAPI_InitSafe, so we try a chain of known
    // init-family exports before giving up.
    const char* probeExports[] = {
        "SteamAPI_Init",
        "SteamAPI_InitFlat",
        "SteamAPI_InitSafe",
        "SteamAPI_Shutdown"   // last-resort: any real Valve DLL has this
    };

    for (const auto& path : fullPaths) {
        HMODULE hMod = LoadLibraryA(path.c_str());
        if (hMod && hMod != g_hSelfModule) {
            // Ensure this is not another instance of ReFix proxy
            if (GetProcAddress(hMod, "g_steamProcs") != nullptr) {
                FreeLibrary(hMod);
                continue;
            }

            FARPROC pProbe = nullptr;
            for (auto probeName : probeExports) {
                pProbe = GetProcAddress(hMod, probeName);
                if (pProbe) break;
            }
            if (pProbe && pProbe != (FARPROC)SteamAPI_Init) {
                g_hOriginalDll = hMod;
                g_valveDllLoadCount.fetch_add(1, std::memory_order_relaxed);
                ReFixLog("EnsureOriginal: Successfully loaded original Valve DLL from '%s'", path.c_str());
                break;
            } else {
                FreeLibrary(hMod);
            }
        }
    }

    // Fallback: If steam_api64_valve.dll was not found in target dir, try copying it from proxyDir/bin
    if (!g_hOriginalDll) {
        std::string fallbackSource = proxyDir + "steam_api64_valve.dll";
        std::string fallbackTarget = proxyDir + "steam_api64_valve.dll";
        if (proxyDir != exeDir) {
            std::string exeTarget = exeDir + "steam_api64_valve.dll";
            CopyFileA(fallbackSource.c_str(), exeTarget.c_str(), FALSE);
            HMODULE hMod = LoadLibraryA(exeTarget.c_str());
            if (hMod && hMod != g_hSelfModule) {
                g_hOriginalDll = hMod;
                g_valveDllLoadCount.fetch_add(1, std::memory_order_relaxed);
            }
        }
    }

    if (!g_hOriginalDll) {
        if (!ReFix::NetworkModeManager::IsOnline()) {
            InitializeLanForwardTable();
            ReFixLog("EnsureOriginal: Original Valve DLL not present; running autonomous Steam-free LAN mode.");
            return true;
        }
        ReFixLog("EnsureOriginal: ERROR - Could not find steam_api64_valve.dll (proxyDir='%s', exeDir='%s')",
                 proxyDir.c_str(), exeDir.c_str());
        char envHeadless[32] = { 0 };
        if (GetEnvironmentVariableA("REFIX_HEADLESS_TEST", envHeadless, sizeof(envHeadless)) == 0) {
            MessageBoxA(NULL,
                "ReFix Error: Could not find 'steam_api64_valve.dll'.\n\n"
                "Please ensure 'steam_api64_valve.dll' is present in the game's plugins folder.",
                "ReFix - Steam Proxy", MB_ICONERROR | MB_OK);
        }
        return false;
    }

    g_pfn_Init                  = (fn_SteamAPI_Init_t)GetProcAddress(g_hOriginalDll, "SteamAPI_Init");
    g_pfn_InitFlat              = (fn_SteamAPI_InitFlat_t)GetProcAddress(g_hOriginalDll, "SteamAPI_InitFlat");
    g_pfn_InitSafe              = (fn_SteamAPI_InitSafe_t)GetProcAddress(g_hOriginalDll, "SteamAPI_InitSafe");
    g_pfn_InitAnon              = (fn_SteamAPI_Init_t)GetProcAddress(g_hOriginalDll, "SteamAPI_InitAnonymousUser");
    g_pfn_Restart               = (fn_SteamAPI_RestartAppIfNecessary_t)GetProcAddress(g_hOriginalDll, "SteamAPI_RestartAppIfNecessary");

    g_pfn_GSInit                = (fn_SteamInternal_GameServer_Init_t)GetProcAddress(g_hOriginalDll, "SteamInternal_GameServer_Init");
    if (!g_pfn_GSInit)
        g_pfn_GSInit            = (fn_SteamInternal_GameServer_Init_t)GetProcAddress(g_hOriginalDll, "SteamInternal_GameServer_Init_V2");
    g_pfn_GSInitSafe            = (fn_SteamGameServer_InitSafe_t)GetProcAddress(g_hOriginalDll, "SteamGameServer_InitSafe");
    g_pfn_SteamAPIInit_Internal = (fn_SteamInternal_SteamAPI_Init_t)GetProcAddress(g_hOriginalDll, "SteamInternal_SteamAPI_Init");

    g_pfn_GetPersonaName = (fn_GetPersonaName_t)GetProcAddress((HMODULE)g_hOriginalDll, "SteamAPI_ISteamFriends_GetPersonaName");
    if (!g_pfn_GetPersonaName)
        g_pfn_GetPersonaName = (fn_GetPersonaName_t)GetProcAddress((HMODULE)g_hOriginalDll, "SteamFriends");

    const char* friendsVersions[] = {
        "SteamAPI_SteamFriends_v017", "SteamAPI_SteamFriends_v016", "SteamAPI_SteamFriends_v015",
        "SteamAPI_SteamFriends_v014", "SteamAPI_SteamFriends_v013", "SteamFriends", nullptr
    };
    for (int i = 0; friendsVersions[i]; i++) {
        g_pfn_SteamFriends = (fn_SteamFriends_v017_t)GetProcAddress((HMODULE)g_hOriginalDll, friendsVersions[i]);
        if (g_pfn_SteamFriends) break;
    }

    g_pfn_GetSteamID = (fn_GetSteamID_t)GetProcAddress((HMODULE)g_hOriginalDll, "SteamAPI_ISteamUser_GetSteamID");
    if (!g_pfn_GetSteamID)
        g_pfn_GetSteamID = (fn_GetSteamID_t)GetProcAddress((HMODULE)g_hOriginalDll, "SteamUser");

    const char* userVersions[] = {
        "SteamAPI_SteamUser_v021", "SteamAPI_SteamUser_v020", "SteamAPI_SteamUser_v019",
        "SteamAPI_SteamUser_v018", "SteamAPI_SteamUser_v017", "SteamAPI_SteamUser_v016",
        "SteamAPI_SteamUser_v015", "SteamAPI_SteamUser_v014", "SteamUser", nullptr
    };
    for (int i = 0; userVersions[i]; i++) {
        g_pfn_SteamUser = (fn_SteamUser_v021_t)GetProcAddress((HMODULE)g_hOriginalDll, userVersions[i]);
        if (g_pfn_SteamUser) break;
    }

    g_pfn_RegisterCallback   = (fn_SteamAPI_RegisterCallback_t)GetProcAddress(g_hOriginalDll, "SteamAPI_RegisterCallback");
    g_pfn_RegisterCallResult = (fn_SteamAPI_RegisterCallResult_t)GetProcAddress(g_hOriginalDll, "SteamAPI_RegisterCallResult");

    // Populate forwarding table for ASM trampolines
    int resolvedCount = 0;
    for (int i = 0; i < STEAM_FORWARD_COUNT; i++) {
        g_steamProcs[i] = GetProcAddress(g_hOriginalDll, g_forwardNames[i]);
        if (g_steamProcs[i]) resolvedCount++;
        else g_steamProcs[i] = (FARPROC)SafeUnsupportedExportStub;  // an older Valve DLL lacks newer exports: never jmp to null
    }
    ReFixLog("steam_api64 forwarding table populated: %d/%d exports resolved", resolvedCount, STEAM_FORWARD_COUNT);

    // Assign custom C++ function pointers using dynamic string-based export index lookup
    auto FindSteamExportIndex = [](const char* name) -> int {
        for (int i = 0; i < STEAM_FORWARD_COUNT; i++) {
            if (g_forwardNames[i] && strcmp(g_forwardNames[i], name) == 0) return i;
        }
        return -1;
    };

    int idxFavorites = FindSteamExportIndex("SteamAPI_ISteamMatchmakingServers_RequestFavoritesServerList");
    if (idxFavorites >= 0) {
        g_pfn_RequestFavoritesServerList = (fn_RequestServerList4_t)g_steamProcs[idxFavorites];
        g_steamProcs[idxFavorites] = (FARPROC)SteamAPI_ISteamMatchmakingServers_RequestFavoritesServerList;
    }

    int idxFriends = FindSteamExportIndex("SteamAPI_ISteamMatchmakingServers_RequestFriendsServerList");
    if (idxFriends >= 0) {
        g_pfn_RequestFriendsServerList = (fn_RequestServerList4_t)g_steamProcs[idxFriends];
        g_steamProcs[idxFriends] = (FARPROC)SteamAPI_ISteamMatchmakingServers_RequestFriendsServerList;
    }

    int idxHistory = FindSteamExportIndex("SteamAPI_ISteamMatchmakingServers_RequestHistoryServerList");
    if (idxHistory >= 0) {
        g_pfn_RequestHistoryServerList = (fn_RequestServerList4_t)g_steamProcs[idxHistory];
        g_steamProcs[idxHistory] = (FARPROC)SteamAPI_ISteamMatchmakingServers_RequestHistoryServerList;
    }

    int idxInternet = FindSteamExportIndex("SteamAPI_ISteamMatchmakingServers_RequestInternetServerList");
    if (idxInternet >= 0) {
        g_pfn_RequestInternetServerList = (fn_RequestServerList4_t)g_steamProcs[idxInternet];
        g_steamProcs[idxInternet] = (FARPROC)SteamAPI_ISteamMatchmakingServers_RequestInternetServerList;
    }

    int idxLAN = FindSteamExportIndex("SteamAPI_ISteamMatchmakingServers_RequestLANServerList");
    if (idxLAN >= 0) {
        g_pfn_RequestLANServerList = (fn_RequestLANServerList_t)g_steamProcs[idxLAN];
        g_steamProcs[idxLAN] = (FARPROC)SteamAPI_ISteamMatchmakingServers_RequestLANServerList;
    }

    int idxSpectator = FindSteamExportIndex("SteamAPI_ISteamMatchmakingServers_RequestSpectatorServerList");
    if (idxSpectator >= 0) {
        g_pfn_RequestSpectatorServerList = (fn_RequestServerList4_t)g_steamProcs[idxSpectator];
        g_steamProcs[idxSpectator] = (FARPROC)SteamAPI_ISteamMatchmakingServers_RequestSpectatorServerList;
    }

    int idxAddFavorite = FindSteamExportIndex("SteamAPI_ISteamMatchmaking_AddFavoriteGame");
    if (idxAddFavorite >= 0) g_pfn_AddFavoriteGame = (fn_AddFavoriteGame_t)g_steamProcs[idxAddFavorite];

    int idxGetNumMembers = FindSteamExportIndex("SteamAPI_ISteamMatchmaking_GetNumLobbyMembers");
    if (idxGetNumMembers >= 0) g_pfn_GetNumLobbyMembers = (fn_GetNumLobbyMembers_t)g_steamProcs[idxGetNumMembers];

    int idxGetMemberByIdx = FindSteamExportIndex("SteamAPI_ISteamMatchmaking_GetLobbyMemberByIndex");
    if (idxGetMemberByIdx >= 0) g_pfn_GetLobbyMemberByIndex = (fn_GetLobbyMemberByIndex_t)g_steamProcs[idxGetMemberByIdx];

    int idxGetLobbyOwner = FindSteamExportIndex("SteamAPI_ISteamMatchmaking_GetLobbyOwner");
    if (idxGetLobbyOwner >= 0) g_pfn_GetLobbyOwner = (fn_GetLobbyOwner_t)g_steamProcs[idxGetLobbyOwner];

    int idxSetRichPresence = FindSteamExportIndex("SteamAPI_ISteamFriends_SetRichPresence");
    if (idxSetRichPresence >= 0) {
        g_pfn_SetRichPresence = (fn_SteamAPI_ISteamFriends_SetRichPresence_t)g_steamProcs[idxSetRichPresence];
        g_steamProcs[idxSetRichPresence] = (FARPROC)Intercepted_SetRichPresence;
    }

    int idxGetFriendGamePlayed = FindSteamExportIndex("SteamAPI_ISteamFriends_GetFriendGamePlayed");
    if (idxGetFriendGamePlayed >= 0) {
        g_pfn_Flat_GetFriendGamePlayed = (fn_Flat_GetFriendGamePlayed_t)g_steamProcs[idxGetFriendGamePlayed];
        g_steamProcs[idxGetFriendGamePlayed] = (FARPROC)Intercepted_SteamAPI_ISteamFriends_GetFriendGamePlayed;
        ReFixLog("EnsureOriginal: Intercepted flat export SteamAPI_ISteamFriends_GetFriendGamePlayed");
    }

    int idxAddStringFilter = FindSteamExportIndex("SteamAPI_ISteamMatchmaking_AddRequestLobbyListStringFilter");
    if (idxAddStringFilter >= 0) {
        g_pfn_AddRequestLobbyListStringFilter = (fn_SteamAPI_ISteamMatchmaking_AddRequestLobbyListStringFilter_t)g_steamProcs[idxAddStringFilter];
        g_steamProcs[idxAddStringFilter] = (FARPROC)Hooked_ISteamMatchmaking_AddRequestLobbyListStringFilter;
    }

    int idxAddNumericalFilter = FindSteamExportIndex("SteamAPI_ISteamMatchmaking_AddRequestLobbyListNumericalFilter");
    if (idxAddNumericalFilter >= 0) {
        g_pfn_AddRequestLobbyListNumericalFilter = (fn_SteamAPI_ISteamMatchmaking_AddRequestLobbyListNumericalFilter_t)g_steamProcs[idxAddNumericalFilter];
        g_steamProcs[idxAddNumericalFilter] = (FARPROC)Hooked_ISteamMatchmaking_AddRequestLobbyListNumericalFilter;
    }

    int idxAddNearValueFilter = FindSteamExportIndex("SteamAPI_ISteamMatchmaking_AddRequestLobbyListNearValueFilter");
    if (idxAddNearValueFilter >= 0) {
        g_pfn_AddRequestLobbyListNearValueFilter = (fn_SteamAPI_ISteamMatchmaking_AddRequestLobbyListNearValueFilter_t)g_steamProcs[idxAddNearValueFilter];
        g_steamProcs[idxAddNearValueFilter] = (FARPROC)Hooked_ISteamMatchmaking_AddRequestLobbyListNearValueFilter;
    }

    int idxAddFilterSlots = FindSteamExportIndex("SteamAPI_ISteamMatchmaking_AddRequestLobbyListFilterSlotsAvailable");
    if (idxAddFilterSlots >= 0) {
        g_pfn_AddRequestLobbyListFilterSlotsAvailable = (fn_SteamAPI_ISteamMatchmaking_AddRequestLobbyListFilterSlotsAvailable_t)g_steamProcs[idxAddFilterSlots];
        g_steamProcs[idxAddFilterSlots] = (FARPROC)Hooked_ISteamMatchmaking_AddRequestLobbyListFilterSlotsAvailable;
    }

    int idxDistanceFilter = FindSteamExportIndex("SteamAPI_ISteamMatchmaking_AddRequestLobbyListDistanceFilter");
    if (idxDistanceFilter >= 0) {
        g_pfn_AddRequestLobbyListDistanceFilter = (fn_SteamAPI_ISteamMatchmaking_AddRequestLobbyListDistanceFilter_t)g_steamProcs[idxDistanceFilter];
        g_steamProcs[idxDistanceFilter] = (FARPROC)Hooked_ISteamMatchmaking_AddRequestLobbyListDistanceFilter;
    }

    int idxResultCountFilter = FindSteamExportIndex("SteamAPI_ISteamMatchmaking_AddRequestLobbyListResultCountFilter");
    if (idxResultCountFilter >= 0) {
        g_pfn_AddRequestLobbyListResultCountFilter = (fn_SteamAPI_ISteamMatchmaking_AddRequestLobbyListResultCountFilter_t)g_steamProcs[idxResultCountFilter];
        g_steamProcs[idxResultCountFilter] = (FARPROC)Hooked_ISteamMatchmaking_AddRequestLobbyListResultCountFilter;
    }

    int idxCompatibleMembersFilter = FindSteamExportIndex("SteamAPI_ISteamMatchmaking_AddRequestLobbyListCompatibleMembersFilter");
    if (idxCompatibleMembersFilter >= 0) {
        g_pfn_AddRequestLobbyListCompatibleMembersFilter = (fn_SteamAPI_ISteamMatchmaking_AddRequestLobbyListCompatibleMembersFilter_t)g_steamProcs[idxCompatibleMembersFilter];
        g_steamProcs[idxCompatibleMembersFilter] = (FARPROC)Hooked_ISteamMatchmaking_AddRequestLobbyListCompatibleMembersFilter;
    }

    int idxGetLobbyByIndex = FindSteamExportIndex("SteamAPI_ISteamMatchmaking_GetLobbyByIndex");
    if (idxGetLobbyByIndex >= 0) {
        g_pfn_GetLobbyByIndex = (fn_SteamAPI_ISteamMatchmaking_GetLobbyByIndex_t)g_steamProcs[idxGetLobbyByIndex];
        g_steamProcs[idxGetLobbyByIndex] = (FARPROC)SteamAPI_ISteamMatchmaking_GetLobbyByIndex;
    }

    int idxGetLobbyData = FindSteamExportIndex("SteamAPI_ISteamMatchmaking_GetLobbyData");
    if (idxGetLobbyData >= 0) {
        g_pfn_GetLobbyData = (fn_GetLobbyData_t)g_steamProcs[idxGetLobbyData];
        g_pfn_GetLobbyDataFlat = (fn_SteamAPI_ISteamMatchmaking_GetLobbyData_t)g_steamProcs[idxGetLobbyData];
        g_steamProcs[idxGetLobbyData] = (FARPROC)Hooked_ISteamMatchmaking_GetLobbyData;
    }

    int idxGetLobbyDataCount = FindSteamExportIndex("SteamAPI_ISteamMatchmaking_GetLobbyDataCount");
    if (idxGetLobbyDataCount >= 0) {
        g_pfn_GetLobbyDataCountFlat = (fn_SteamAPI_ISteamMatchmaking_GetLobbyDataCount_t)g_steamProcs[idxGetLobbyDataCount];
        g_steamProcs[idxGetLobbyDataCount] = (FARPROC)Hooked_ISteamMatchmaking_GetLobbyDataCount;
    }

    int idxGetLobbyDataByIndex = FindSteamExportIndex("SteamAPI_ISteamMatchmaking_GetLobbyDataByIndex");
    if (idxGetLobbyDataByIndex >= 0) {
        g_pfn_GetLobbyDataByIndexFlat = (fn_SteamAPI_ISteamMatchmaking_GetLobbyDataByIndex_t)g_steamProcs[idxGetLobbyDataByIndex];
        g_steamProcs[idxGetLobbyDataByIndex] = (FARPROC)Hooked_ISteamMatchmaking_GetLobbyDataByIndex;
    }

    int idxCreateLobby = FindSteamExportIndex("SteamAPI_ISteamMatchmaking_CreateLobby");
    if (idxCreateLobby >= 0) {
        g_pfn_CreateLobby = (fn_SteamAPI_ISteamMatchmaking_CreateLobby_t)g_steamProcs[idxCreateLobby];
        g_steamProcs[idxCreateLobby] = (FARPROC)Intercepted_CreateLobby;
    }

    int idxRequestLobbies = FindSteamExportIndex("SteamAPI_ISteamMatchmaking_RequestLobbyList");
    if (idxRequestLobbies >= 0) {
        g_pfn_RequestLobbyList = (fn_SteamAPI_ISteamMatchmaking_RequestLobbyList_t)g_steamProcs[idxRequestLobbies];
        g_steamProcs[idxRequestLobbies] = (FARPROC)Intercepted_RequestLobbyList;
    }

    int idxSetLobbyData = FindSteamExportIndex("SteamAPI_ISteamMatchmaking_SetLobbyData");
    if (idxSetLobbyData >= 0) {
        g_pfn_SetLobbyData = (fn_SteamAPI_ISteamMatchmaking_SetLobbyData_t)g_steamProcs[idxSetLobbyData];
        g_steamProcs[idxSetLobbyData] = (FARPROC)Intercepted_SetLobbyData;
    }

    int idxJoinLobby = FindSteamExportIndex("SteamAPI_ISteamMatchmaking_JoinLobby");
    if (idxJoinLobby >= 0) {
        g_pfn_JoinLobby = (fn_SteamAPI_ISteamMatchmaking_JoinLobby_t)g_steamProcs[idxJoinLobby];
        g_steamProcs[idxJoinLobby] = (FARPROC)Intercepted_JoinLobby;
    }

    int idxRegisterNotif = FindSteamExportIndex("SteamAPI_RegisterCallback");
    if (idxRegisterNotif >= 0) {
        g_pfn_RegisterCallback = (fn_SteamAPI_RegisterCallback_t)g_steamProcs[idxRegisterNotif];
        g_steamProcs[idxRegisterNotif] = (FARPROC)Intercepted_SteamAPI_RegisterCallback;
    }

    int idxUnregisterNotif = FindSteamExportIndex("SteamAPI_UnregisterCallback");
    if (idxUnregisterNotif >= 0) {
        g_pfn_UnregisterCallback = (fn_SteamAPI_UnregisterCallback_t)g_steamProcs[idxUnregisterNotif];
        g_steamProcs[idxUnregisterNotif] = (FARPROC)Intercepted_SteamAPI_UnregisterCallback;
    }

    int idxGetAppID = FindSteamExportIndex("SteamAPI_ISteamUtils_GetAppID");
    if (idxGetAppID >= 0) {
        g_steamProcs[idxGetAppID] = (FARPROC)SteamAPI_ISteamUtils_GetAppID;
    }

    int idxBLoggedOn = FindSteamExportIndex("SteamAPI_ISteamUser_BLoggedOn");
    if (idxBLoggedOn >= 0) {
        g_steamProcs[idxBLoggedOn] = (FARPROC)SteamAPI_ISteamUser_BLoggedOn;
    }

    g_pfn_GetAuthSessionTicket = (fn_SteamAPI_ISteamUser_GetAuthSessionTicket_t)GetProcAddress((HMODULE)g_hOriginalDll, "SteamAPI_ISteamUser_GetAuthSessionTicket");
    int idxGetAuthSessionTicket = FindSteamExportIndex("SteamAPI_ISteamUser_GetAuthSessionTicket");
    if (idxGetAuthSessionTicket >= 0) {
        g_steamProcs[idxGetAuthSessionTicket] = (FARPROC)SteamAPI_ISteamUser_GetAuthSessionTicket;
    }

    g_pfn_GetAuthTicketForWebApi = (fn_SteamAPI_ISteamUser_GetAuthTicketForWebApi_t)GetProcAddress((HMODULE)g_hOriginalDll, "SteamAPI_ISteamUser_GetAuthTicketForWebApi");
    int idxGetAuthTicketForWebApi = FindSteamExportIndex("SteamAPI_ISteamUser_GetAuthTicketForWebApi");
    if (idxGetAuthTicketForWebApi >= 0) {
        g_steamProcs[idxGetAuthTicketForWebApi] = (FARPROC)SteamAPI_ISteamUser_GetAuthTicketForWebApi;
    }

    
    int idxGetRelayStatus = FindSteamExportIndex("SteamAPI_ISteamNetworkingUtils_GetRelayNetworkStatus");
    if (idxGetRelayStatus >= 0) {
        g_pfn_Flat_GetRelayNetworkStatus = (fn_Flat_GetRelayNetworkStatus_t)g_steamProcs[idxGetRelayStatus];
        g_steamProcs[idxGetRelayStatus] = (FARPROC)Intercepted_SteamAPI_ISteamNetworkingUtils_GetRelayNetworkStatus;
        ReFixLog("EnsureOriginal: Intercepted flat export SteamAPI_ISteamNetworkingUtils_GetRelayNetworkStatus");
    }

    int idxInitRelay = FindSteamExportIndex("SteamAPI_ISteamNetworkingUtils_InitRelayNetworkAccess");
    if (idxInitRelay >= 0) {
        g_pfn_Flat_InitRelayNetworkAccess = (fn_Flat_InitRelayNetworkAccess_t)g_steamProcs[idxInitRelay];
        g_steamProcs[idxInitRelay] = (FARPROC)Intercepted_SteamAPI_ISteamNetworkingUtils_InitRelayNetworkAccess;
        ReFixLog("EnsureOriginal: Intercepted flat export SteamAPI_ISteamNetworkingUtils_InitRelayNetworkAccess");
    }

    
    int idxShutdown = FindSteamExportIndex("SteamAPI_Shutdown");
    if (idxShutdown >= 0) {
        g_pfn_Shutdown = (fn_SteamAPI_Shutdown_t)g_steamProcs[idxShutdown];
        g_steamProcs[idxShutdown] = (FARPROC)SteamAPI_Shutdown;
        ReFixLog("EnsureOriginal: Intercepted SteamAPI_Shutdown");
    }

    int idxRunCallbacks = FindSteamExportIndex("SteamAPI_RunCallbacks");
    if (idxRunCallbacks >= 0) {
        g_pfn_RunCallbacks = (fn_SteamAPI_RunCallbacks_t)g_steamProcs[idxRunCallbacks];
        g_steamProcs[idxRunCallbacks] = (FARPROC)SteamAPI_RunCallbacks;
    }

    int idxManualRunFrame = FindSteamExportIndex("SteamAPI_ManualDispatch_RunFrame");
    if (idxManualRunFrame >= 0) {
        g_pfn_ManualDispatch_RunFrame = (fn_SteamAPI_ManualDispatch_RunFrame_t)g_steamProcs[idxManualRunFrame];
        g_steamProcs[idxManualRunFrame] = (FARPROC)SteamAPI_ManualDispatch_RunFrame;
    }

    int idxManualGetNext = FindSteamExportIndex("SteamAPI_ManualDispatch_GetNextCallback");
    if (idxManualGetNext >= 0) {
        g_pfn_ManualDispatch_GetNextCallback = (fn_SteamAPI_ManualDispatch_GetNextCallback_t)g_steamProcs[idxManualGetNext];
        g_steamProcs[idxManualGetNext] = (FARPROC)SteamAPI_ManualDispatch_GetNextCallback;
    }

    int idxManualFree = FindSteamExportIndex("SteamAPI_ManualDispatch_FreeLastCallback");
    if (idxManualFree >= 0) {
        g_pfn_ManualDispatch_FreeLastCallback = (fn_SteamAPI_ManualDispatch_FreeLastCallback_t)g_steamProcs[idxManualFree];
        g_steamProcs[idxManualFree] = (FARPROC)SteamAPI_ManualDispatch_FreeLastCallback;
    }

    int idxManualGetResult = FindSteamExportIndex("SteamAPI_ManualDispatch_GetAPICallResult");
    if (idxManualGetResult >= 0) {
        g_pfn_ManualDispatch_GetAPICallResult = (fn_SteamAPI_ManualDispatch_GetAPICallResult_t)g_steamProcs[idxManualGetResult];
        g_steamProcs[idxManualGetResult] = (FARPROC)SteamAPI_ManualDispatch_GetAPICallResult;
    }

    int idxLeaveLobby = FindSteamExportIndex("SteamAPI_ISteamMatchmaking_LeaveLobby");
    if (idxLeaveLobby >= 0) {
        g_pfn_LeaveLobby = (fn_SteamAPI_ISteamMatchmaking_LeaveLobby_t)g_steamProcs[idxLeaveLobby];
        g_steamProcs[idxLeaveLobby] = (FARPROC)SteamAPI_ISteamMatchmaking_LeaveLobby;
    }

    int idxInviteUser = FindSteamExportIndex("SteamAPI_ISteamMatchmaking_InviteUserToLobby");
    if (idxInviteUser >= 0) {
        g_pfn_InviteUserToLobby = (fn_SteamAPI_ISteamMatchmaking_InviteUserToLobby_t)g_steamProcs[idxInviteUser];
        g_steamProcs[idxInviteUser] = (FARPROC)SteamAPI_ISteamMatchmaking_InviteUserToLobby;
    }

    int idxGetLobbyMemberData = FindSteamExportIndex("SteamAPI_ISteamMatchmaking_GetLobbyMemberData");
    if (idxGetLobbyMemberData >= 0) {
        g_pfn_GetLobbyMemberData = (fn_GetLobbyMemberData_t)g_steamProcs[idxGetLobbyMemberData];
        g_steamProcs[idxGetLobbyMemberData] = (FARPROC)SteamAPI_ISteamMatchmaking_GetLobbyMemberData;
    }

    int idxFindOrCreateUser = FindSteamExportIndex("SteamInternal_FindOrCreateUserInterface");
    if (idxFindOrCreateUser >= 0) {
        g_pfn_FindOrCreateUserInterface = (fn_SteamInternal_FindOrCreateUserInterface_t)g_steamProcs[idxFindOrCreateUser];
        g_steamProcs[idxFindOrCreateUser] = (FARPROC)SteamInternal_FindOrCreateUserInterface;
        ReFixLog("EnsureOriginal: Intercepted SteamInternal_FindOrCreateUserInterface");
    }

    int idxCreateInterface = FindSteamExportIndex("SteamInternal_CreateInterface");
    if (idxCreateInterface >= 0) {
        g_pfn_SteamInternal_CreateInterface = (fn_SteamInternal_CreateInterface_t)g_steamProcs[idxCreateInterface];
        g_steamProcs[idxCreateInterface] = (FARPROC)SteamInternal_CreateInterface;
        ReFixLog("EnsureOriginal: Intercepted SteamInternal_CreateInterface");
    }

    int idxSockets = FindSteamExportIndex("SteamAPI_SteamNetworkingSockets_SteamAPI_v012");
    if (idxSockets >= 0) {
        g_steamProcs[idxSockets] = (FARPROC)SteamAPI_SteamNetworkingSockets_SteamAPI_v012;
        ReFixLog("EnsureOriginal: Intercepted SteamAPI_SteamNetworkingSockets_SteamAPI_v012");
    }

    int idxUtils = FindSteamExportIndex("SteamAPI_SteamNetworkingUtils_SteamAPI_v004");
    if (idxUtils >= 0) {
        g_steamProcs[idxUtils] = (FARPROC)SteamAPI_SteamNetworkingUtils_SteamAPI_v004;
        ReFixLog("EnsureOriginal: Intercepted SteamAPI_SteamNetworkingUtils_SteamAPI_v004");
    }

    int idxMsgs = FindSteamExportIndex("SteamAPI_SteamNetworkingMessages_SteamAPI_v002");
    if (idxMsgs >= 0) {
        g_steamProcs[idxMsgs] = (FARPROC)SteamAPI_SteamNetworkingMessages_SteamAPI_v002;
        ReFixLog("EnsureOriginal: Intercepted SteamAPI_SteamNetworkingMessages_SteamAPI_v002");
    }

    int idxGSSockets = FindSteamExportIndex("SteamAPI_SteamGameServerNetworkingSockets_SteamAPI_v012");
    if (idxGSSockets >= 0) {
        g_steamProcs[idxGSSockets] = (FARPROC)SteamAPI_SteamGameServerNetworkingSockets_SteamAPI_v012;
        ReFixLog("EnsureOriginal: Intercepted SteamAPI_SteamGameServerNetworkingSockets_SteamAPI_v012");
    }

    int idxGSMsgs = FindSteamExportIndex("SteamAPI_SteamGameServerNetworkingMessages_SteamAPI_v002");
    if (idxGSMsgs >= 0) {
        g_steamProcs[idxGSMsgs] = (FARPROC)SteamAPI_SteamGameServerNetworkingMessages_SteamAPI_v002;
        ReFixLog("EnsureOriginal: Intercepted SteamAPI_SteamGameServerNetworkingMessages_SteamAPI_v002");
    }

    // SteamInternal_SteamAPI_Init is handled via C++ __declspec(dllexport) below
    // (no slot redirect needed - dllexport takes precedence over the .def passthrough)


    // Intercept SteamNetworkingSockets APIs for generic networking compatibility (SteamNetCompat)
    if (ReFix::NetworkModeManager::IsOnline()) {
        int idxCreateListen = FindSteamExportIndex("SteamAPI_ISteamNetworkingSockets_CreateListenSocketP2P");
        if (idxCreateListen >= 0) {
            g_steamProcs[idxCreateListen] = (FARPROC)SteamNetCompat::Intercept_CreateListenSocketP2P;
        }
        int idxConnectP2P = FindSteamExportIndex("SteamAPI_ISteamNetworkingSockets_ConnectP2P");
        if (idxConnectP2P >= 0) {
            g_steamProcs[idxConnectP2P] = (FARPROC)SteamNetCompat::Intercept_ConnectP2P;
        }
        int idxAcceptConn = FindSteamExportIndex("SteamAPI_ISteamNetworkingSockets_AcceptConnection");
        if (idxAcceptConn >= 0) {
            g_steamProcs[idxAcceptConn] = (FARPROC)SteamNetCompat::Intercept_AcceptConnection;
        }
        int idxCloseConn = FindSteamExportIndex("SteamAPI_ISteamNetworkingSockets_CloseConnection");
        if (idxCloseConn >= 0) {
            g_steamProcs[idxCloseConn] = (FARPROC)SteamNetCompat::Intercept_CloseConnection;
        }
        int idxSocketsV8 = FindSteamExportIndex("SteamAPI_SteamNetworkingSockets_v008");
        if (idxSocketsV8 >= 0) {
            g_steamProcs[idxSocketsV8] = (FARPROC)SteamNetCompat::Intercept_SteamNetworkingSockets_v008;
        }
        int idxUtilsV3 = FindSteamExportIndex("SteamAPI_SteamNetworkingUtils_v003");
        if (idxUtilsV3 >= 0) {
            g_steamProcs[idxUtilsV3] = (FARPROC)SteamNetCompat::Intercept_SteamNetworkingUtils_v003;
        }
    }

    // Check engine type for Godot-specific behavior
    g_godotIsEngine = (_stricmp(g_config.engineType.c_str(), "Godot") == 0);
    if (g_godotIsEngine) {
        ReFixLog("EngineType=Godot detected: Winsock P2P hook disabled, LobbyEnter_t synthesis enabled");
    }

    ReFixLog("steam_api64.dll proxy initialized successfully");
    return true;
}

static void CapturePersonaName() {
    if (!g_pfn_GetPersonaName || !g_pfn_SteamFriends) return;
    void* friends = g_pfn_SteamFriends();
    if (!friends) return;
    const char* name = g_pfn_GetPersonaName(friends);
    if (name && name[0] != '\0') {
        SetEnvironmentVariableA("REFIX_STEAM_PERSONA_NAME", name);
        ReFixLog("CapturePersonaName: %s", name);
    }
    if (g_pfn_GetSteamID && g_pfn_SteamUser) {
        void* user = g_pfn_SteamUser();
        if (user) {
            uint64_t steamId = g_pfn_GetSteamID(user);
            if (steamId != 0) {
                g_capturedSteamID = steamId;
                char idStr[32];
                sprintf_s(idStr, sizeof(idStr), "%llu", steamId);
                SetEnvironmentVariableA("REFIX_STEAM_ID", idStr);
                ReFixLog("CaptureSteamID: %s", idStr);
            }
        }
    }
}

// Intercepted Exports implemented directly
extern "C" void SteamP2PHook_ForceResolve();
static void InstallD3D9CompatHook();

static bool IsHelperOrToolProcess() {
    char envBuf[16] = {};
    if (GetEnvironmentVariableA("REFIX_HELPER_PROCESS", envBuf, sizeof(envBuf)) > 0 && envBuf[0] == '1') {
        return true;
    }
    if (GetEnvironmentVariableA("REFIX_NO_BOOTSTRAP", envBuf, sizeof(envBuf)) > 0 && envBuf[0] == '1') {
        return true;
    }
    char exePath[MAX_PATH] = {};
    if (GetModuleFileNameA(NULL, exePath, MAX_PATH) > 0) {
        std::string s(exePath);
        for (char& c : s) c = (char)::tolower((unsigned char)c);
        if (
#if REFIX_STEAM_LINK
            s.find("refix_steamhost") != std::string::npos ||
            s.find("refix_eoshost") != std::string::npos ||
#endif
            s.find("gamelaunchhelper") != std::string::npos ||
            s.find("refixmod") != std::string::npos ||
            s.find("refixfusionshared") != std::string::npos ||
            s.find("crashpad") != std::string::npos ||
            s.find("crashhandler") != std::string::npos) {
            return true;
        }
    }
    return false;
}

// Microsoft Store (GDK) games: gameplatformservices.dll makes a synchronous COM call to the app-state broker from
// its DllMain during ExitProcess, when no RPC thread is left to deliver the reply, so the process never ends (same
// with no ReFix at all). Once the game asks to exit, and while the other threads still run, ReFix closes the GDK
// runtime itself (XGameRuntimeUninitialize) so Gaming Services learns the game ended; without that, the next launch
// is refused as "already running". Then it saves its own state and ends the process with the game's exit code.
using FnRtlExitUserProcess = void(NTAPI*)(LONG);
static FnRtlExitUserProcess g_origRtlExitUserProcess = nullptr;

static void UninitializeGdkRuntime() {
    using FnUninit = void(WINAPI*)();
    HMODULE rt = GetModuleHandleW(L"xgameruntime.dll");
    auto uninit = rt ? reinterpret_cast<FnUninit>(GetProcAddress(rt, "UninitializeApiImpl")) : nullptr;
    if (!uninit) return;
    // On its own thread: the broker call must never be able to block the exit.
    HANDLE th = CreateThread(nullptr, 0, [](LPVOID p) -> DWORD { reinterpret_cast<FnUninit>(p)(); return 0; },
                             reinterpret_cast<LPVOID>(uninit), 0, nullptr);
    if (!th) return;
    const DWORD wait = WaitForSingleObject(th, 5000);
    CloseHandle(th);
    ReFixLog("[Exit] GDK runtime uninitialized%s", wait == WAIT_OBJECT_0 ? "" : " (timed out after 5 s)");
}

static void NTAPI Hook_RtlExitUserProcess(LONG exitStatus) {
    if (GetModuleHandleW(L"gameplatformservices.dll")) {
        ReFixLog("[Exit] GDK runtime loaded: ending the process directly (exit code %ld)", exitStatus);
        UninitializeGdkRuntime();
#if REFIX_LAN_EDITION
#if REFIX_STEAM_LINK
        refix::steamlink::ForceTerminateHelpersOnExit();
#endif
        refix::overlay::ach::Flush();
#endif
        TerminateProcess(GetCurrentProcess(), (UINT)exitStatus);
    }
    g_origRtlExitUserProcess(exitStatus);
}

static void InstallGdkExitHook() {
    static std::once_flag once;
    std::call_once(once, [] {
        void* target = (void*)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlExitUserProcess");
        MH_Initialize();
        if (!target || MH_CreateHook(target, (void*)&Hook_RtlExitUserProcess, (void**)&g_origRtlExitUserProcess) != MH_OK ||
            MH_EnableHook(target) != MH_OK) {
            ReFixLog("[Exit] Could not hook RtlExitUserProcess");
        }
    });
}

struct PendingSteamUriEvent {
    int iCallback = 0;
    uint64_t lobbyId = 0;
    uint64_t friendId = 0;
    std::string connectStr;
};
static std::mutex g_steamUriMutex;
static std::vector<PendingSteamUriEvent> g_pendingSteamUriEvents;

static void DispatchTrackedCallback(int iCallback, const void* payload) {
    std::vector<GodotCallbackEntry> snapshot;
    {
        std::lock_guard<std::mutex> lg(g_callbackMutex);
        snapshot = g_registeredCallbacks;
    }
    for (const auto& entry : snapshot) {
        if (entry.iCallback != iCallback || !entry.pCallback) continue;
        void** vt = *(void***)entry.pCallback;
        if (!vt || !vt[0]) continue;
        using fn_Run_t = void(__thiscall*)(void*, const void*);
        ((fn_Run_t)vt[0])(entry.pCallback, payload);
    }
}

static void DispatchPendingSteamUriCallbacks() {
    std::vector<PendingSteamUriEvent> pending;
    {
        std::lock_guard<std::mutex> lg(g_steamUriMutex);
        if (g_pendingSteamUriEvents.empty()) return;
        pending.swap(g_pendingSteamUriEvents);
    }
#pragma pack(push, 8)
    struct RefixGameLobbyJoinRequested {
        uint64_t m_steamIDLobby;
        uint64_t m_steamIDFriend;
    };
    struct RefixGameRichPresenceJoinRequested {
        uint64_t m_steamIDFriend;
        char     m_rgchConnect[256];
    };
#pragma pack(pop)
    for (const auto& ev : pending) {
        if (ev.iCallback == 333) {
            RefixGameLobbyJoinRequested req{};
            req.m_steamIDLobby = ev.lobbyId;
            req.m_steamIDFriend = ev.friendId;
            if (!ReFix::NetworkModeManager::IsOnline()) {
                UnrealSteamEmu::PostCallback(333, &req, sizeof(req));
            } else {
                DispatchTrackedCallback(333, &req);
            }
        } else if (ev.iCallback == 337) {
            RefixGameRichPresenceJoinRequested req{};
            req.m_steamIDFriend = ev.friendId;
            strncpy_s(req.m_rgchConnect, sizeof(req.m_rgchConnect), ev.connectStr.c_str(), _TRUNCATE);
            if (!ReFix::NetworkModeManager::IsOnline()) {
                UnrealSteamEmu::PostCallback(337, &req, sizeof(req));
            } else {
                DispatchTrackedCallback(337, &req);
            }
        }
    }
}

static bool TryHandleSteamUriW(const wchar_t* file) {
    if (!file || _wcsnicmp(file, L"steam://", 8) != 0) return false;
    const wchar_t* rest = file + 8;
    if (_wcsnicmp(rest, L"joinlobby/", 10) == 0) {
        const wchar_t* p = rest + 10;
        wchar_t* end = nullptr;
        unsigned long long appId = wcstoull(p, &end, 10);
        uint64_t lobbyId = 0;
        uint64_t friendId = 0;
        if (end && *end == L'/') {
            p = end + 1;
            lobbyId = wcstoull(p, &end, 10);
            if (end && *end == L'/') {
                friendId = wcstoull(end + 1, nullptr, 10);
            }
        }
        if (lobbyId != 0) {
            ReFixLog("[ShellExecute] Intercepted steam://joinlobby/%llu/%llu/%llu -> dispatching local join",
                     appId, (unsigned long long)lobbyId, (unsigned long long)friendId);
            std::lock_guard<std::mutex> lg(g_steamUriMutex);
            g_pendingSteamUriEvents.push_back({ 333, lobbyId, friendId, {} });
            return true;
        }
    } else if (_wcsnicmp(rest, L"connect/", 8) == 0) {
        std::wstring ws(rest + 8);
        int len = WideCharToMultiByte(CP_UTF8, 0, ws.c_str(), (int)ws.size(), nullptr, 0, nullptr, nullptr);
        std::string utf8(len > 0 ? len : 0, '\0');
        if (len > 0) WideCharToMultiByte(CP_UTF8, 0, ws.c_str(), (int)ws.size(), utf8.data(), len, nullptr, nullptr);
        ReFixLog("[ShellExecute] Intercepted steam://connect/%s -> dispatching rich presence join", utf8.c_str());
        std::lock_guard<std::mutex> lg(g_steamUriMutex);
        g_pendingSteamUriEvents.push_back({ 337, 0, 0, utf8 });
        return true;
    }
#if !REFIX_STEAM_LINK
    ReFixLog("[ShellExecute] Blocked steam:// URI in ReFix LAN: %ls", file);
    return true;
#else
    return false;
#endif
}

static bool TryHandleSteamUriA(const char* file) {
    if (!file || _strnicmp(file, "steam://", 8) != 0) return false;
    int len = MultiByteToWideChar(CP_UTF8, 0, file, -1, nullptr, 0);
    if (len <= 0) return false;
    std::wstring wfile((size_t)len, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, file, -1, wfile.data(), len);
    return TryHandleSteamUriW(wfile.c_str());
}

using fn_ShellExecuteW_t = HINSTANCE(WINAPI*)(HWND, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR, INT);
using fn_ShellExecuteA_t = HINSTANCE(WINAPI*)(HWND, LPCSTR, LPCSTR, LPCSTR, LPCSTR, INT);
using fn_ShellExecuteExW_t = BOOL(WINAPI*)(SHELLEXECUTEINFOW*);
using fn_ShellExecuteExA_t = BOOL(WINAPI*)(SHELLEXECUTEINFOA*);
static fn_ShellExecuteW_t g_origShellExecuteW = nullptr;
static fn_ShellExecuteA_t g_origShellExecuteA = nullptr;
static fn_ShellExecuteExW_t g_origShellExecuteExW = nullptr;
static fn_ShellExecuteExA_t g_origShellExecuteExA = nullptr;

static HINSTANCE WINAPI Hook_ShellExecuteW(HWND hwnd, LPCWSTR op, LPCWSTR file, LPCWSTR params, LPCWSTR dir, INT show) {
    if (TryHandleSteamUriW(file)) return (HINSTANCE)33;
    return g_origShellExecuteW ? g_origShellExecuteW(hwnd, op, file, params, dir, show) : (HINSTANCE)2;
}
static HINSTANCE WINAPI Hook_ShellExecuteA(HWND hwnd, LPCSTR op, LPCSTR file, LPCSTR params, LPCSTR dir, INT show) {
    if (TryHandleSteamUriA(file)) return (HINSTANCE)33;
    return g_origShellExecuteA ? g_origShellExecuteA(hwnd, op, file, params, dir, show) : (HINSTANCE)2;
}
static BOOL WINAPI Hook_ShellExecuteExW(SHELLEXECUTEINFOW* info) {
    if (info && TryHandleSteamUriW(info->lpFile)) {
        info->hInstApp = (HINSTANCE)33;
        info->hProcess = nullptr;
        return TRUE;
    }
    return g_origShellExecuteExW ? g_origShellExecuteExW(info) : FALSE;
}
static BOOL WINAPI Hook_ShellExecuteExA(SHELLEXECUTEINFOA* info) {
    if (info && TryHandleSteamUriA(info->lpFile)) {
        info->hInstApp = (HINSTANCE)33;
        info->hProcess = nullptr;
        return TRUE;
    }
    return g_origShellExecuteExA ? g_origShellExecuteExA(info) : FALSE;
}

static void InstallShellExecuteHooks() {
    static bool installed = false;
    if (installed) return;
    installed = true;
    HMODULE shell32 = GetModuleHandleA("shell32.dll");
    if (!shell32) shell32 = LoadLibraryA("shell32.dll");
    if (!shell32) return;
    MH_Initialize();
    auto hook = [&](const char* name, void* detour, void** orig) {
        if (void* target = (void*)GetProcAddress(shell32, name)) {
            if (MH_CreateHook(target, detour, orig) == MH_OK) {
                MH_EnableHook(target);
            }
        }
    };
    hook("ShellExecuteW",   (void*)&Hook_ShellExecuteW,   (void**)&g_origShellExecuteW);
    hook("ShellExecuteA",   (void*)&Hook_ShellExecuteA,   (void**)&g_origShellExecuteA);
    hook("ShellExecuteExW", (void*)&Hook_ShellExecuteExW, (void**)&g_origShellExecuteExW);
    hook("ShellExecuteExA", (void*)&Hook_ShellExecuteExA, (void**)&g_origShellExecuteExA);
}

static void ReFixInitializePre() {
    if (IsHelperOrToolProcess()) return;
    InstallGdkExitHook();
    InstallShellExecuteHooks();
    ApplySteamEnv();
    ReFix_InstallPortableXAudio2();  // before the engine starts its sound system
    InstallD3D9CompatHook();
    if (!ReFix::NetworkModeManager::IsOnline()) {
        InitializeLanForwardTable();
        auto provider = ReFix::ProviderFactory::GetSteamProvider();
        provider->Init();
        ReFixLog("Provider initialized (LAN): %s", provider->GetName());
    } else {
        EnsureOriginal();
        ReFixLog("ReFixInitializePre: Online mode, EnsureOriginal called");
    }
}

typedef void* (WINAPI *pfnDirect3DCreate9)(UINT);
typedef HRESULT (WINAPI *pfnDirect3DCreate9Ex)(UINT, void**);
static pfnDirect3DCreate9 g_origDirect3DCreate9 = nullptr;
static std::atomic<bool> s_d3d9HookInstalled{ false };

static void* SafeCallDirect3DCreate9(pfnDirect3DCreate9 fn, UINT sdkVersion) {
    if (!fn) return nullptr;
    __try {
        return fn(sdkVersion);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

static std::string GetReFixD3D9IniPath() {
    std::string ini = GetExeDir() + "ReFix.ini";
    if (GetFileAttributesA(ini.c_str()) != INVALID_FILE_ATTRIBUTES) return ini;
    ini = GetProxyDllDir() + "ReFix.ini";
    if (GetFileAttributesA(ini.c_str()) != INVALID_FILE_ATTRIBUTES) return ini;
    ini = GetExeDir() + "..\\ReFix.ini";
    if (GetFileAttributesA(ini.c_str()) != INVALID_FILE_ATTRIBUTES) return ini;
    return GetExeDir() + "ReFix.ini";
}

static void* WINAPI Hooked_Direct3DCreate9(UINT SDKVersion) {
    ReFixLog("[D3D9Compat] Hooked_Direct3DCreate9 called: SDKVersion=%u", SDKVersion);
    if (!g_origDirect3DCreate9) {
        HMODULE hD3D9 = GetModuleHandleW(L"d3d9.dll");
        if (hD3D9) {
            g_origDirect3DCreate9 = reinterpret_cast<pfnDirect3DCreate9>(GetProcAddress(hD3D9, "Direct3DCreate9"));
        }
    }

    std::string ini = GetReFixD3D9IniPath();
    char modeBuf[32] = { 0 };
    GetPrivateProfileStringA("Compat", "D3D9Ex", "auto", modeBuf, sizeof(modeBuf), ini.c_str());
    bool forceEx = (_stricmp(modeBuf, "true") == 0 || strcmp(modeBuf, "1") == 0);
    bool disableEx = (_stricmp(modeBuf, "false") == 0 || strcmp(modeBuf, "0") == 0);
    if (!forceEx && !disableEx) {
        char exePath[MAX_PATH] = { 0 };
        GetModuleFileNameA(NULL, exePath, MAX_PATH);
        const char* pName = strrchr(exePath, '\\');
        if (!pName) pName = strrchr(exePath, '/');
        pName = pName ? pName + 1 : exePath;
        if (_stricmp(pName, "pico_park.exe") == 0 || _stricmp(pName, "pico_park2.exe") == 0) {
            forceEx = true;
        }
    }

    if (!forceEx && g_origDirect3DCreate9) {
        void* pNative = SafeCallDirect3DCreate9(g_origDirect3DCreate9, SDKVersion);
        if (pNative) {
            ReFixLog("[D3D9Compat] Native Direct3DCreate9 succeeded -> %p", pNative);
            return pNative;
        }
        ReFixLog("[D3D9Compat] Native Direct3DCreate9 returned null or faulted; evaluating D3D9Ex fallback");
    }

    if (!disableEx) {
        HMODULE hD3D9 = GetModuleHandleW(L"d3d9.dll");
        if (!hD3D9) hD3D9 = LoadLibraryW(L"d3d9.dll");
        if (hD3D9) {
            auto pCreate9Ex = reinterpret_cast<pfnDirect3DCreate9Ex>(GetProcAddress(hD3D9, "Direct3DCreate9Ex"));
            if (pCreate9Ex) {
                void* pEx = nullptr;
                HRESULT hr = pCreate9Ex(SDKVersion, &pEx);
                if (SUCCEEDED(hr) && pEx) {
                    ReFixLog("[D3D9Compat] Direct3DCreate9 upgraded to Direct3DCreate9Ex -> %p", pEx);
                    return pEx;
                }
            }
        }
    }

    if (g_origDirect3DCreate9) {
        return SafeCallDirect3DCreate9(g_origDirect3DCreate9, SDKVersion);
    }
    return nullptr;
}

static void HookD3D9InModuleIAT(HMODULE hMod) {
    if (!hMod) return;
    __try {
        auto dos = reinterpret_cast<IMAGE_DOS_HEADER*>(hMod);
        if (dos->e_magic != IMAGE_DOS_SIGNATURE) return;
        if (dos->e_lfanew <= 0 || dos->e_lfanew > 0x10000000) return;
        
        auto nt = reinterpret_cast<IMAGE_NT_HEADERS*>((uintptr_t)hMod + dos->e_lfanew);
        if (nt->Signature != IMAGE_NT_SIGNATURE) return;
        
        auto importDir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
        if (importDir.VirtualAddress == 0 || importDir.Size == 0) return;
        
        auto desc = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>((uintptr_t)hMod + importDir.VirtualAddress);
        for (; desc->Name != 0; ++desc) {
            const char* modName = reinterpret_cast<const char*>((uintptr_t)hMod + desc->Name);
            if (_stricmp(modName, "d3d9.dll") == 0) {
                if (desc->FirstThunk == 0) break;
                auto thunk = reinterpret_cast<IMAGE_THUNK_DATA*>((uintptr_t)hMod + desc->FirstThunk);
                auto origThunk = desc->OriginalFirstThunk ? 
                    reinterpret_cast<IMAGE_THUNK_DATA*>((uintptr_t)hMod + desc->OriginalFirstThunk) : nullptr;
                
                HMODULE hD3D9 = GetModuleHandleW(L"d3d9.dll");
                void* pRealFunc = hD3D9 ? reinterpret_cast<void*>(GetProcAddress(hD3D9, "Direct3DCreate9")) : nullptr;

                for (; thunk->u1.Function != 0; ++thunk) {
                    bool match = false;
                    if (origThunk) {
                        if (!IMAGE_SNAP_BY_ORDINAL(origThunk->u1.Ordinal)) {
                            auto importByName = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>((uintptr_t)hMod + origThunk->u1.AddressOfData);
                            if (strcmp(reinterpret_cast<const char*>(importByName->Name), "Direct3DCreate9") == 0) {
                                match = true;
                            }
                        }
                        ++origThunk;
                    } else if (pRealFunc && thunk->u1.Function == reinterpret_cast<uintptr_t>(pRealFunc)) {
                        match = true;
                    }

                    if (match) {
                        DWORD oldProtect;
                        if (VirtualProtect(&thunk->u1.Function, sizeof(void*), PAGE_READWRITE, &oldProtect)) {
                            if (!g_origDirect3DCreate9) {
                                g_origDirect3DCreate9 = reinterpret_cast<pfnDirect3DCreate9>(thunk->u1.Function);
                            }
                            thunk->u1.Function = (uintptr_t)&Hooked_Direct3DCreate9;
                            VirtualProtect(&thunk->u1.Function, sizeof(void*), oldProtect, &oldProtect);
                            ReFixLog("[D3D9Compat] IAT hook installed for Direct3DCreate9 in module %p (orig=%p)", hMod, g_origDirect3DCreate9);
                        }
                        break;
                    }
                }
                break;
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ReFixLog("[D3D9Compat] Exception caught during IAT traversal in module %p", hMod);
    }
}

static void InstallD3D9CompatHook() {
    if (s_d3d9HookInstalled.exchange(true)) return;
    HookD3D9InModuleIAT(GetModuleHandleW(NULL));
}

static std::atomic<bool> s_refixInitializedPost{ false };

static void ReFixInitializePost(bool success) {
    if (!success) return;
    if (s_refixInitializedPost.exchange(true)) return;
    
    InstallD3D9CompatHook();
    g_steamInitTick = GetTickCount();
    CapturePersonaName();
    TriggerSyntheticRelayCallback();
    
    // Winsock hooks (Internet-Zero egress protection, port virtualization) unless [P2P] EnableWinsockHooks=false
    if (g_enableWinsockHooks) {
        SteamP2PHook::Install(g_hOriginalDll);
        ReFixLog("ReFixInitializePost: Winsock hooks active (mode=%d)", (int)ReFix::NetworkModeManager::GetMode());
        if (g_unrealIsEngine && !ReFix::NetworkModeManager::IsLanOnly() && !ReFix::NetworkModeManager::IsOffline()) {
            SteamP2PHook_ForceResolve();
        }
    } else {
        ReFixLog("ReFixInitializePost: Winsock hooks disabled by EnableWinsockHooks=false");
    }

    if (!ReFix::NetworkModeManager::IsOnline()) {
        UnrealSteamEmu::Initialize();
        ReFixLog("ReFixInitializePost: UnrealSteamEmu LAN initialized");
#if REFIX_LAN_EDITION
        ReFixPhotonP2P::Initialize(); // Photon Cloud replaced by the local emulator over LanCore (no-op without Photon)
        refix::playfab::Initialize(); // Generic PlayFab HTTP / Multiplayer / Party LAN+WAN layer (no-op if unused)
        ReFixOverlay::Start();        // Shift+Tab overlay, LAN presence and invites
        ReFixIL2CPP::Initialize();     // Generic IL2CPP bridge and hooks (no-op without GameAssembly.dll)
        refix::entitlements::InstallXStoreHooks(g_config.bypassLicenseCheck && !g_config.msStoreOfficial);
        // Game-specific built-ins run only when the game's own mod asks for them (signed manifest "features").
        if (refix::mods::GameFeatureRequested("csgo.operation_patch")) {
            refix::csgo::ApplyOperationPatch(); // later operation missions, before the game reads items_game
        }
        if (refix::mods::GameFeatureRequested("csgo.play_menu")) {
            CreateThread(NULL, 0, Source_PanoramaHookThread, NULL, 0, NULL);
        }
#endif
    } else {
        SteamNetCompat::OnSteamInitialized(false, g_config.maskAppIdNum, g_config.realAppIdNum);
        if (g_config.enableOverlay && !ReFix::NetworkModeManager::IsGoldbergBackendActive()) {
            InjectSteamOverlay();
        }
    }

    if (!ReFix::NetworkModeManager::IsOnline()) {
        ReFix_MultiInstanceOnSteamInit();
        ReFix_MultiInstanceAvoidExclusiveFullscreen(UnrealSteamEmu::GetInstanceSlot());
    }
    InstallVTableHooks();
}

static void EnsureReFixPostInitialized() {
    if (s_refixInitializedPost.load()) return;
    ReFixInitializePre();
    ReFixInitializePost(true);
}

extern "C" __declspec(dllexport) void ReFix_EarlyBootHooks() {
    if (IsHelperOrToolProcess()) return;
    static std::atomic<bool> s_done{ false };
    if (s_done.exchange(true)) return;
#if REFIX_LAN_EDITION
    if (!ReFix::NetworkModeManager::IsOnline()) {
        if (refix::overlay::saves::IsIsolateSavesEnabled()) refix::overlay::saves::InitEarly();
        refix::playfab::http::InstallCryptoHooks();
    }
#endif
}

extern "C" __declspec(dllexport) bool SteamAPI_Init() {
    if (IsHelperOrToolProcess()) return false;
    ReFixInitializePre();
    ReFixLog("SteamAPI_Init called");
    if (!ReFix::NetworkModeManager::IsOnline()) {
        auto provider = ReFix::ProviderFactory::GetSteamProvider();
        bool result = provider ? provider->Init() : UnrealSteamEmu::Initialize();
        ReFixLog("SteamAPI_Init: autonomous LAN mode -> result=%d", result);
        ReFixInitializePost(result);
        return result;
    }
    
    if (!EnsureOriginal()) {
        ReFixLog("SteamAPI_Init: EnsureOriginal failed -> dynamic LAN fallback");
        ReFix::NetworkModeManager::SetMode(ReFix::ReFixNetworkMode::Lan);
        ReFix::ProviderFactory::Reset();
        InitializeLanForwardTable();
        auto provider = ReFix::ProviderFactory::GetSteamProvider();
        bool result = provider ? provider->Init() : UnrealSteamEmu::Initialize();
        ReFixInitializePost(result);
        return result;
    }
    auto provider = ReFix::ProviderFactory::GetSteamProvider();
    bool result = provider->Init();
    ReFixLog("SteamAPI_Init: provider->Init() result=%d", result);
    if (!result) {
        ReFixLog("SteamAPI_Init: provider->Init() returned false -> dynamic LAN fallback");
        ReFix::NetworkModeManager::SetMode(ReFix::ReFixNetworkMode::Lan);
        ReFix::ProviderFactory::Reset();
        InitializeLanForwardTable();
        auto lanProvider = ReFix::ProviderFactory::GetSteamProvider();
        result = lanProvider ? lanProvider->Init() : UnrealSteamEmu::Initialize();
        ReFixLog("SteamAPI_Init: dynamic LAN fallback result=%d", result);
    }
    
    ReFixInitializePost(result);
    return result;
}

extern "C" __declspec(dllexport) bool SteamAPI_InitSafe() {
    if (IsHelperOrToolProcess()) return false;
    ReFixInitializePre();
    ReFixLog("SteamAPI_InitSafe called");
    if (!ReFix::NetworkModeManager::IsOnline()) {
        auto provider = ReFix::ProviderFactory::GetSteamProvider();
        bool result = provider ? provider->Init() : UnrealSteamEmu::Initialize();
        ReFixLog("SteamAPI_InitSafe: autonomous LAN mode -> result=%d", result);
        ReFixInitializePost(result);
        return result;
    }
    if (!EnsureOriginal()) {
        ReFixLog("SteamAPI_InitSafe: EnsureOriginal failed -> dynamic LAN fallback");
        ReFix::NetworkModeManager::SetMode(ReFix::ReFixNetworkMode::Lan);
        ReFix::ProviderFactory::Reset();
        InitializeLanForwardTable();
        auto provider = ReFix::ProviderFactory::GetSteamProvider();
        bool result = provider ? provider->Init() : UnrealSteamEmu::Initialize();
        ReFixInitializePost(result);
        return result;
    }
    bool result = false;
    if (g_pfn_InitSafe) {
        result = g_pfn_InitSafe();
    } else if (g_pfn_Init) {
        result = g_pfn_Init();
    } else if (g_pfn_InitFlat) {
        char errMsg[1024] = { 0 };
        result = (g_pfn_InitFlat(errMsg) == 0);
    } else if (g_pfn_SteamAPIInit_Internal) {
        char errMsg[1024] = { 0 };
        result = (g_pfn_SteamAPIInit_Internal("", errMsg) == 0);
    }
    ReFixLog("SteamAPI_InitSafe: result=%d", result);
    if (!result) {
        ReFixLog("SteamAPI_InitSafe: Online init failed -> dynamic LAN fallback");
        ReFix::NetworkModeManager::SetMode(ReFix::ReFixNetworkMode::Lan);
        ReFix::ProviderFactory::Reset();
        InitializeLanForwardTable();
        auto provider = ReFix::ProviderFactory::GetSteamProvider();
        result = provider ? provider->Init() : UnrealSteamEmu::Initialize();
        ReFixLog("SteamAPI_InitSafe: dynamic LAN fallback result=%d", result);
    }
    ReFixInitializePost(result);
    return result;
}

extern "C" __declspec(dllexport) int SteamAPI_InitFlat(char* pOutErrMsg) {
    ReFixInitializePre();
    ReFixLog("SteamAPI_InitFlat called");
    if (!ReFix::NetworkModeManager::IsOnline()) {
        bool ok = UnrealSteamEmu::InitFlat(pOutErrMsg);
        ReFixLog("SteamAPI_InitFlat: autonomous LAN mode -> returning %d", ok ? 0 : 1);
        ReFixInitializePost(ok);
        return ok ? 0 : 1;
    }
    if (!EnsureOriginal()) {
        ReFixLog("SteamAPI_InitFlat: EnsureOriginal failed -> dynamic LAN fallback");
        ReFix::NetworkModeManager::SetMode(ReFix::ReFixNetworkMode::Lan);
        ReFix::ProviderFactory::Reset();
        InitializeLanForwardTable();
        bool ok = UnrealSteamEmu::InitFlat(pOutErrMsg);
        ReFixInitializePost(ok);
        return ok ? 0 : 1;
    }
    char localErr[1024] = { 0 };
    char* targetErr = pOutErrMsg ? pOutErrMsg : localErr;
    int result = 1;

    if (g_pfn_InitFlat) {
        result = g_pfn_InitFlat(targetErr);
    } else if (g_pfn_SteamAPIInit_Internal) {
        result = g_pfn_SteamAPIInit_Internal("", targetErr);
    } else if (g_pfn_Init) {
        bool ok = g_pfn_Init();
        result = ok ? 0 : 1;
    } else if (g_pfn_InitSafe) {
        bool ok = g_pfn_InitSafe();
        result = ok ? 0 : 1;
    }
    ReFixLog("SteamAPI_InitFlat: result=%d, msg='%s'", result, targetErr);
    if (result != 0) {
        ReFixLog("SteamAPI_InitFlat: Online init failed -> dynamic LAN fallback");
        ReFix::NetworkModeManager::SetMode(ReFix::ReFixNetworkMode::Lan);
        ReFix::ProviderFactory::Reset();
        InitializeLanForwardTable();
        bool ok = UnrealSteamEmu::InitFlat(targetErr);
        result = ok ? 0 : 1;
        ReFixLog("SteamAPI_InitFlat: dynamic LAN fallback result=%d", result);
    }
    ReFixInitializePost(result == 0);
    return result;
}

extern "C" __declspec(dllexport) bool SteamAPI_InitAnonymousUser() {
    ReFixInitializePre();
    if (!ReFix::NetworkModeManager::IsOnline()) {
        ReFixLog("SteamAPI_InitAnonymousUser: autonomous LAN mode -> returning true");
        ReFixInitializePost(true);
        return true;
    }
    if (!EnsureOriginal()) return false;
    bool result = false;
    if (g_pfn_InitAnon) result = g_pfn_InitAnon();
    else if (g_pfn_Init) result = g_pfn_Init();
    ReFixInitializePost(result);
    return result;
}

extern "C" __declspec(dllexport) bool SteamAPI_RestartAppIfNecessary(unsigned int unOwnAppID) {
    ReFix_EarlyBootHooks();
    // The game states its own AppID here: use it for the LAN scope so every instance agrees
    if (!ReFix::NetworkModeManager::IsOnline()) UnrealSteamEmu::AdoptAppId(unOwnAppID);
    return false;
}

// Bytes of the game's own steam_api, preserved next to ours by the deployer (Online keeps it as _original,
// LAN as _valve). Old SDKs bake their interface version strings into that DLL; empty when none is found.
static const std::string& ReFixGameSteamApiImage() {
    static std::string s_image;
    static std::once_flag s_once;
    std::call_once(s_once, [] {
        char self[MAX_PATH] = { 0 };
        GetModuleFileNameA(g_hSelfModule, self, MAX_PATH);
        char* slash = strrchr(self, '\\');
        if (!slash) return;
#ifdef _WIN64
        const char* backups[] = { "steam_api64_original.dll", "steam_api64_o.dll", "steam_api64_valve.dll" };
#else
        const char* backups[] = { "steam_api_original.dll", "steam_api_o.dll", "steam_api_valve.dll" };
#endif
        for (const char* name : backups) {
            std::string path = std::string(self, slash + 1) + name;
            FILE* f = nullptr;
            if (fopen_s(&f, path.c_str(), "rb") != 0 || !f) continue;
            char chunk[65536];
            size_t n;
            while ((n = fread(chunk, 1, sizeof(chunk), f)) > 0) s_image.append(chunk, n);
            fclose(f);
            if (!s_image.empty()) return;
        }
    });
    return s_image;
}

// Interface version the game's steam_api was built with: versionPrefix followed by its digits
// (e.g. "SteamNetworking" -> "SteamNetworking005"), else fallbackVersion.
static std::string ReFixLegacyInterfaceVersion(const char* versionPrefix, const char* fallbackVersion) {
    const std::string& image = ReFixGameSteamApiImage();
    const size_t prefixLen = strlen(versionPrefix);
    for (size_t pos = image.find(versionPrefix); pos != std::string::npos; pos = image.find(versionPrefix, pos + 1)) {
        size_t end = pos + prefixLen;
        while (end < image.size() && image[end] >= '0' && image[end] <= '9') ++end;
        if (end > pos + prefixLen && (end == image.size() || image[end] == '\0')) return image.substr(pos, end - pos);
    }
    return fallbackVersion;
}

#ifndef _WIN64
extern "C" __declspec(dllexport) void* g_pSteamClientGameServer;

// ISteamClient version behind g_pSteamClientGameServer: the one the game's own steam_api was built with, else SteamClient017.
static const char* ReFixLegacyGameServerClientVersion() {
    static const std::string s_version = [] {
        std::string version = ReFixLegacyInterfaceVersion("SteamClient", "SteamClient017");
        ReFixLog("g_pSteamClientGameServer will use %s", version.c_str());
        return version;
    }();
    return s_version.c_str();
}
#endif

// SDKs up to 1.47 (GoldSrc/Source-era games such as CS 1.6) export the same name with an extra usSteamPort:
// (unIP, usSteamPort, usGamePort, usQueryPort, eServerMode, pchVersionString). Read as the modern layout,
// eServerMode lands in the version pointer (0x1) and the init log crashed in strnlen. The 5th argument tells
// them apart: a server mode (1..3) in the legacy layout, a string pointer (or null) in the modern one.
// Reading a 6th argument the caller did not pass is harmless: the caller cleans up the stack (cdecl / x64).
static bool SteamInternal_GameServer_InitImpl(uint32_t unIP, uint16_t usGamePort, uint16_t usQueryPort,
                                              int eServerMode, const char* pchVersionString);

extern "C" __declspec(dllexport) bool SteamInternal_GameServer_Init(
    uint32_t unIP, uint16_t arg2, uint16_t arg3, uintptr_t arg4, uintptr_t arg5, uintptr_t arg6)
{
    constexpr uintptr_t kMaxServerMode = 3; // eServerModeAuthenticationAndSecure
    if (arg5 >= 1 && arg5 <= kMaxServerMode) {
        ReFixLog("SteamInternal_GameServer_Init: legacy layout (SteamPort=%u)", arg2);
        return SteamInternal_GameServer_InitImpl(unIP, arg3, (uint16_t)arg4, (int)arg5, (const char*)arg6);
    }
    return SteamInternal_GameServer_InitImpl(unIP, arg2, arg3, (int)arg4, (const char*)arg5);
}

static bool SteamInternal_GameServer_InitImpl(uint32_t unIP, uint16_t usGamePort, uint16_t usQueryPort,
                                              int eServerMode, const char* pchVersionString)
{
    ReFixInitializePre();
    ReFixLog("SteamInternal_GameServer_Init: IP=%u, GamePort=%u, QueryPort=%u, Mode=%d, Ver=%s",
             unIP, usGamePort, usQueryPort, eServerMode, pchVersionString ? pchVersionString : "null");
    if (!ReFix::NetworkModeManager::IsOnline()) {
        bool result = UnrealSteamEmu::GameServer_Init(unIP, usGamePort, usQueryPort, eServerMode, pchVersionString);
        ReFixLog("SteamInternal_GameServer_Init: autonomous LAN mode -> returning %d", result);
#ifndef _WIN64
        if (result) g_pSteamClientGameServer = UnrealSteamEmu::GetGenericInterface(ReFixLegacyGameServerClientVersion());
#endif
        ReFixInitializePost(result);
        return result;
    }
    if (!EnsureOriginal() || !g_pfn_GSInit) return false;
    return g_pfn_GSInit(unIP, usGamePort, usQueryPort, eServerMode, pchVersionString);
}

#ifndef _WIN64
// SDK 1.58+ game server init (x64 gets it through the forward table). Returns ESteamAPIInitResult (0 = OK).
extern "C" __declspec(dllexport) int SteamInternal_GameServer_Init_V2(
    uint32_t unIP, uint16_t usGamePort, uint16_t usQueryPort, int eServerMode,
    const char* pchVersionString, const char* pszInternalCheckInterfaceVersions, char* pOutErrMsg)
{
    (void)pszInternalCheckInterfaceVersions;
    bool ok = SteamInternal_GameServer_InitImpl(unIP, usGamePort, usQueryPort, eServerMode, pchVersionString);
    if (!ok && pOutErrMsg) strcpy_s(pOutErrMsg, 1024, "ReFix LAN game server init failed");
    return ok ? 0 : 1;
}
#endif

// SteamInternal_SteamAPI_Init: new Steam SDK primary init path (SDK v08.63+)
// Returns ESteamAPIInitResult: 0 = k_ESteamAPIInitResult_OK
extern "C" __declspec(dllexport) int SteamInternal_SteamAPI_Init(
    const char* pszInternalCheckInterfaceVersions, char* pOutErrMsg)
{
    ReFixInitializePre();
    ReFixLog("SteamInternal_SteamAPI_Init called (ver='%s')", pszInternalCheckInterfaceVersions ? pszInternalCheckInterfaceVersions : "");
    if (!ReFix::NetworkModeManager::IsOnline()) {
        int result = UnrealSteamEmu::InitInternal(pszInternalCheckInterfaceVersions, pOutErrMsg);
        ReFixLog("SteamInternal_SteamAPI_Init: autonomous LAN mode -> returning %d", result);
        ReFixInitializePost(result == 0);
        return result;
    }
    if (!EnsureOriginal()) {
        ReFixLog("SteamInternal_SteamAPI_Init: EnsureOriginal failed -> dynamic LAN fallback");
        ReFix::NetworkModeManager::SetMode(ReFix::ReFixNetworkMode::Lan);
        ReFix::ProviderFactory::Reset();
        InitializeLanForwardTable();
        int result = UnrealSteamEmu::InitInternal(pszInternalCheckInterfaceVersions, pOutErrMsg);
        ReFixInitializePost(result == 0);
        return result;
    }
    char localErr[1024] = { 0 };
    char* targetErr = pOutErrMsg ? pOutErrMsg : localErr;
    int result = 1;

    if (g_pfn_SteamAPIInit_Internal) {
        result = g_pfn_SteamAPIInit_Internal(pszInternalCheckInterfaceVersions, targetErr);
    } else if (g_pfn_InitFlat) {
        result = g_pfn_InitFlat(targetErr);
    } else if (g_pfn_Init) {
        bool ok = g_pfn_Init();
        result = ok ? 0 : 1;
    } else if (g_pfn_InitSafe) {
        bool ok = g_pfn_InitSafe();
        result = ok ? 0 : 1;
    }
    ReFixLog("SteamInternal_SteamAPI_Init: result=%d, msg='%s'", result, targetErr);
    if (result != 0) {
        ReFixLog("SteamInternal_SteamAPI_Init: Online init failed (code %d: '%s') -> dynamic LAN fallback", result, targetErr);
        ReFix::NetworkModeManager::SetMode(ReFix::ReFixNetworkMode::Lan);
        ReFix::ProviderFactory::Reset();
        InitializeLanForwardTable();
        result = UnrealSteamEmu::InitInternal(pszInternalCheckInterfaceVersions, targetErr);
        ReFixLog("SteamInternal_SteamAPI_Init: dynamic LAN fallback result=%d", result);
    }
    ReFixInitializePost(result == 0);
    return result;
}

extern "C" __declspec(dllexport) bool SteamGameServer_InitSafe() {
    ReFixInitializePre();
    ReFixLog("SteamGameServer_InitSafe called");
    if (!ReFix::NetworkModeManager::IsOnline()) {
        bool result = UnrealSteamEmu::GameServer_InitSafe();
        ReFixLog("SteamGameServer_InitSafe: autonomous LAN mode -> returning %d", result);
        ReFixInitializePost(result);
        return result;
    }
    if (!EnsureOriginal() || !g_pfn_GSInitSafe) return false;
    return g_pfn_GSInitSafe();
}

extern "C" __declspec(dllexport) int SteamAPI_ISteamUser_UserHasLicenseForApp(
    void* self, uint64_t steamID, uint32_t appID) {
    ReFixLog("UserHasLicenseForApp: steamID=%llu, appID=%u -> HasLicense(0)", steamID, appID);
    return 0;
}

extern "C" __declspec(dllexport) int SteamAPI_ISteamGameServer_UserHasLicenseForApp(
    void* self, uint64_t steamID, uint32_t appID) {
    ReFixLog("GS_UserHasLicenseForApp: steamID=%llu, appID=%u -> HasLicense(0)", steamID, appID);
    return 0;
}

extern "C" __declspec(dllexport) int SteamAPI_ISteamMatchmaking_AddFavoriteGame(
    void* self, uint32_t nAppID, uint32_t nIP, uint16_t nConnPort,
    uint16_t nQueryPort, uint32_t unFlags, uint32_t rTime32) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        return UnrealSteamEmu::Matchmaking_AddFavoriteGame(nAppID, nIP, nConnPort, nQueryPort, unFlags, rTime32);
    }
    LoadConfig();
    if (!g_pfn_AddFavoriteGame) return 0;
    return g_pfn_AddFavoriteGame(self, g_maskAppIdNum, nIP, nConnPort, nQueryPort, unFlags, rTime32);
}

extern "C" __declspec(dllexport) void SteamAPI_RunCallbacks() {
    if (s_runCallbacksLogged++ < 3) {
        ReFixLog("SteamAPI_RunCallbacks called (frame=%d)", s_runCallbacksLogged);
    }
    refix::source::MainThreadQueue::Drain();
    refix::rooms::Tick();
    ReFixSteamFlat::ServiceMainThread();
    DispatchPendingSteamUriCallbacks();
    auto provider = ReFix::ProviderFactory::GetSteamProvider();
    if (provider) {
        provider->RunCallbacks();
    }
    if (!ReFix::NetworkModeManager::IsOnline()) {
        DispatchRelayCallbacks();
        DispatchPendingAuthCallbacks();
#if REFIX_LAN_EDITION
        ReFixIL2CPP::Update();
#endif
    }
    if (s_runCallbacksLogged <= 3) {
        ReFixLog("SteamAPI_RunCallbacks: done");
    }
}

extern "C" __declspec(dllexport) void SteamAPI_ManualDispatch_Init() {
    ReFixLog("SteamAPI_ManualDispatch_Init called");
    EnsureReFixPostInitialized();
    UnrealSteamEmu::ManualDispatch_Init();
}

static int s_manualRunFrameLogged = 0;
extern "C" __declspec(dllexport) void SteamAPI_ManualDispatch_RunFrame(uint32_t hSteamPipe) {
    EnsureReFixPostInitialized();
    if (s_manualRunFrameLogged++ < 3) {
        ReFixLog("SteamAPI_ManualDispatch_RunFrame called (pipe=%u, frame=%d)", hSteamPipe, s_manualRunFrameLogged);
    }
    if (g_pfn_ManualDispatch_RunFrame) {
        g_pfn_ManualDispatch_RunFrame(hSteamPipe);
    } else {
        UnrealSteamEmu::ManualDispatch_RunFrame(hSteamPipe);
    }
    ReFixSteamFlat::ServiceMainThread();
    DispatchPendingSteamUriCallbacks();
    DispatchPendingAuthCallbacks();
#if REFIX_LAN_EDITION
    ReFixIL2CPP::Update();
#endif
}

static std::atomic<bool> s_lastManualCallbackWasSynthetic{ false };

extern "C" __declspec(dllexport) bool SteamAPI_ManualDispatch_GetNextCallback(uint32_t hSteamPipe, void* pCallbackMsg) {
    if (g_pfn_ManualDispatch_GetNextCallback) {
        bool res = g_pfn_ManualDispatch_GetNextCallback(hSteamPipe, pCallbackMsg);
        if (res) {
            s_lastManualCallbackWasSynthetic.store(false);
            if (pCallbackMsg) {
                auto* msg = (ReFix_CallbackMsg_t*)pCallbackMsg;
                if (msg->m_iCallback == 1281) { // k_iSteamRelayNetworkStatusChanged
                    if (msg->m_pubParam && msg->m_cubParam >= (int32_t)sizeof(ReFix_SteamRelayNetworkStatus_t)) {
                        auto* d = (ReFix_SteamRelayNetworkStatus_t*)msg->m_pubParam;
                        d->m_eAvail = k_eRelayAvail_Current; // 100
                        d->m_bPingMeasurementInProgress = 0;
                        d->m_eAvailNetworkConfig = k_eRelayAvail_Current; // 100
                        d->m_eAvailAnyRelay = k_eRelayAvail_Current; // 100
                        strncpy_s(d->m_debugMsg, sizeof(d->m_debugMsg), "OK (ReFix)", _TRUNCATE);
                        ReFixLog("ManualDispatch_GetNextCallback: Overrode Callback 1281 to Current (100)");
                    }
                } else if (msg->m_iCallback == 510) {
                    if (msg->m_pubParam && msg->m_cubParam >= (int32_t)sizeof(ReFix_LobbyMatchList_t)) {
                        auto* pList = (ReFix_LobbyMatchList_t*)msg->m_pubParam;
                        ReFixLog("ManualDispatch_GetNextCallback: Callback 510 (LobbyMatchList_t) -> m_nLobbiesMatching=%u", pList->m_nLobbiesMatching);
                    } else {
                        ReFixLog("ManualDispatch_GetNextCallback: Callback 510 (LobbyMatchList_t)");
                    }
                } else if (msg->m_iCallback == 703) {
                    if (msg->m_pubParam && msg->m_cubParam >= (int32_t)sizeof(ReFix_SteamAPICallCompleted_t)) {
                        auto* pCallComp = (ReFix_SteamAPICallCompleted_t*)msg->m_pubParam;
                        ReFixLog("ManualDispatch_GetNextCallback: Callback 703 (SteamAPICallCompleted_t) -> hAsyncCall=%llu, iCallback=%d, cubParam=%u",
                                 pCallComp->m_hAsyncCall, pCallComp->m_iCallback, pCallComp->m_cubParam);
                    } else {
                        ReFixLog("ManualDispatch_GetNextCallback: Callback 703 (SteamAPICallCompleted_t)");
                    }
                } else if (msg->m_iCallback == 333) {
                    ReFixLog("ManualDispatch_GetNextCallback: Callback 333 (GameLobbyJoinRequested_t)");
                } else if (msg->m_iCallback == 504) {
                    ReFixLog("ManualDispatch_GetNextCallback: Callback 504 (LobbyEnter_t)");
                } else if (msg->m_iCallback == 1251) {
                    ReFixSteamFlat::OnSessionRequestCallback(msg->m_pubParam, msg->m_cubParam);
                }
            }
            return true;
        }
    }
    bool res = UnrealSteamEmu::ManualDispatch_GetNextCallback(hSteamPipe, pCallbackMsg);
    if (res) {
        s_lastManualCallbackWasSynthetic.store(false);
        if (pCallbackMsg) {
            auto* msg = (ReFix_CallbackMsg_t*)pCallbackMsg;
            if (msg->m_iCallback == 703 && msg->m_pubParam && msg->m_cubParam >= (int32_t)sizeof(ReFix_SteamAPICallCompleted_t)) {
                auto* pCallComp = (ReFix_SteamAPICallCompleted_t*)msg->m_pubParam;
                ReFixLog("ManualDispatch_GetNextCallback (LAN): Callback 703 (SteamAPICallCompleted_t) -> hAsyncCall=%llu, iCallback=%d",
                         pCallComp->m_hAsyncCall, pCallComp->m_iCallback);
            } else if (msg->m_iCallback == 504) {
                ReFixLog("ManualDispatch_GetNextCallback (LAN): Callback 504 (LobbyEnter_t)");
            } else if (msg->m_iCallback == 513) {
                ReFixLog("ManualDispatch_GetNextCallback (LAN): Callback 513 (LobbyCreated_t)");
            }
        }
        return true;
    }
    if (g_syntheticRelayPending.exchange(false) && pCallbackMsg) {
        s_lastManualCallbackWasSynthetic.store(true);
        g_syntheticRelayData.m_eAvail = k_eRelayAvail_Current; // 100
        g_syntheticRelayData.m_bPingMeasurementInProgress = 0;
        g_syntheticRelayData.m_eAvailNetworkConfig = k_eRelayAvail_Current; // 100
        g_syntheticRelayData.m_eAvailAnyRelay = k_eRelayAvail_Current; // 100
        strncpy_s(g_syntheticRelayData.m_debugMsg, sizeof(g_syntheticRelayData.m_debugMsg), "OK (ReFix)", _TRUNCATE);

        auto* msg = (ReFix_CallbackMsg_t*)pCallbackMsg;
        msg->m_hSteamUser = 0;
        msg->m_iCallback = 1281; // k_iSteamRelayNetworkStatusChanged
        msg->m_pubParam = (uint8_t*)&g_syntheticRelayData;
        msg->m_cubParam = (int32_t)sizeof(ReFix_SteamRelayNetworkStatus_t);
        ReFixLog("ManualDispatch_GetNextCallback: Delivered synthetic Callback 1281 (Current 100)");
        return true;
    }
    return false;
}

extern "C" __declspec(dllexport) void SteamAPI_ManualDispatch_FreeLastCallback(uint32_t hSteamPipe) {
    if (s_lastManualCallbackWasSynthetic.exchange(false)) {
        return;
    }
    if (g_pfn_ManualDispatch_FreeLastCallback) {
        g_pfn_ManualDispatch_FreeLastCallback(hSteamPipe);
    } else {
        UnrealSteamEmu::ManualDispatch_FreeLastCallback(hSteamPipe);
    }
}

extern "C" __declspec(dllexport) bool SteamAPI_ManualDispatch_GetAPICallResult(
    uint32_t hSteamPipe,
    uint64_t hSteamAPICall,
    void* pCallback,
    int cubCallback,
    int iCallbackExpected,
    bool* pbFailed
) {
    bool res = false;
    if (g_pfn_ManualDispatch_GetAPICallResult) {
        res = g_pfn_ManualDispatch_GetAPICallResult(hSteamPipe, hSteamAPICall, pCallback, cubCallback, iCallbackExpected, pbFailed);
    } else {
        res = UnrealSteamEmu::ManualDispatch_GetAPICallResult(hSteamPipe, hSteamAPICall, pCallback, cubCallback, iCallbackExpected, pbFailed);
    }
    bool bFailedVal = pbFailed ? *pbFailed : false;
    if (iCallbackExpected == 510) { // LobbyMatchList_t
        uint32_t nLobbies = 0;
        if (res && pCallback && cubCallback >= (int)sizeof(uint32_t)) {
            nLobbies = *(uint32_t*)pCallback;
        }
        ReFixLog("ManualDispatch_GetAPICallResult: hCall=%llu, expected=510 (LobbyMatchList_t), res=%d, bFailed=%d -> m_nLobbiesMatching=%u",
                 hSteamAPICall, res ? 1 : 0, bFailedVal ? 1 : 0, nLobbies);
    } else {
        ReFixLog("ManualDispatch_GetAPICallResult: hCall=%llu, expected=%d, cubCallback=%d, res=%d, bFailed=%d",
                 hSteamAPICall, iCallbackExpected, cubCallback, res ? 1 : 0, bFailedVal ? 1 : 0);
    }
    return res;
}

extern "C" __declspec(dllexport) uint32_t SteamAPI_ISteamUser_GetAuthSessionTicket(void* self, void* pTicket, int cbMaxTicket, uint32_t* pcbTicket) {
    uint32_t handle = 1;
    if (g_pfn_GetAuthSessionTicket) {
        handle = g_pfn_GetAuthSessionTicket(self, pTicket, cbMaxTicket, pcbTicket);
    } else {
        // LAN: no real Steam behind us; the emulator fills the ticket and posts GetAuthSessionTicketResponse_t (163)
        handle = UnrealSteamEmu::GetAuthSessionTicket(pTicket, cbMaxTicket, pcbTicket);
    }
    ReFixLog("SteamAPI_ISteamUser_GetAuthSessionTicket: handle=%u, cbTicket=%u", handle, (pcbTicket ? *pcbTicket : 0));
    g_lastAuthTicketHandle = handle;
    if (pTicket && pcbTicket && *pcbTicket > 0) {
        g_lastAuthTicketData.assign((uint8_t*)pTicket, (uint8_t*)pTicket + *pcbTicket);
    }
    return handle;
}

extern "C" __declspec(dllexport) uint32_t SteamAPI_ISteamUser_GetAuthTicketForWebApi(void* self, const char* pchIdentity) {
    uint32_t handle = 1;
    if (g_pfn_GetAuthTicketForWebApi) {
        handle = g_pfn_GetAuthTicketForWebApi(self, pchIdentity);
    } else {
        // LAN: the emulator posts GetTicketForWebApiResponse_t (168) through the callback queue
        handle = UnrealSteamEmu::GetAuthTicketForWebApi(pchIdentity);
    }
    ReFixLog("SteamAPI_ISteamUser_GetAuthTicketForWebApi ('%s'): handle=%u", pchIdentity ? pchIdentity : "", handle);
    if (handle != 0) {
        g_lastAuthTicketHandle = handle;
    }
    return handle;
}


static void SafeBackendShutdown() {
    if (g_pfn_Shutdown) {
        __try {
            g_pfn_Shutdown();
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
    }
}

extern "C" __declspec(dllexport) void SteamAPI_Shutdown() {
    {
        // Who shut Steam down: a game that quits right after SteamAPI_Init is diagnosed from this caller.
        HMODULE caller = nullptr;
        void* ret = _ReturnAddress();
        char mod[MAX_PATH] = "?";
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               reinterpret_cast<LPCSTR>(ret), &caller)) {
            GetModuleFileNameA(caller, mod, MAX_PATH);
        }
        const char* base = strrchr(mod, '\\');
        ReFixLog("SteamAPI_Shutdown called - cleaning up proxy state (caller %s+0x%llx)", base ? base + 1 : mod,
                 (unsigned long long)((uintptr_t)ret - (uintptr_t)caller));
    }
#if REFIX_LAN_EDITION
    ReFixIL2CPP::Shutdown();
#endif
    UnrealSteamEmu::FlushUserStats();
#if REFIX_LAN_EDITION
    ReFixOverlay::Shutdown();   // after the stats flush, so the last achievements go up too
    refix::overlay::saves::UninstallFileSystemHooks();
#endif
    ReFixPhotonP2P::Shutdown();
    refix::playfab::Shutdown();
    SteamNetCompat::Shutdown();
    g_authDispatchRunning.store(false, std::memory_order_relaxed);
    SteamP2PHook::Uninstall();
    {
        std::lock_guard<std::mutex> lg(g_relayCallbackMutex);
        g_registeredRelayCallbacks.clear();
    }
    {
        std::lock_guard<std::mutex> lg(g_callbackMutex);
        g_registeredCallbacks.clear();
    }
    if (!ReFix::NetworkModeManager::IsOnline()) {
        auto provider = ReFix::ProviderFactory::GetSteamProvider();
        if (provider) provider->Shutdown();
    } else {
        SafeBackendShutdown();
    }
}

// =============================================================================
// ZERO-CRASH LAN FORWARD TABLE SAFETY & CORE STEAMWORKS IMPLEMENTATIONS
// =============================================================================


extern "C" __declspec(dllexport) int32_t SteamAPI_GetHSteamUser();
#ifndef _WIN64
// x86 build has no steam_fwd.asm / .def forwarders: export the legacy entry points that
// CSteamworks.dll (Steamworks.NET era wrappers, e.g. Overcooked 2) imports by name.
extern "C" {
__declspec(dllexport) const char* SteamAPI_GetSteamInstallPath() { return ""; }
__declspec(dllexport) void SteamAPI_SetBreakpadAppID(uint32_t) {}
__declspec(dllexport) void SteamAPI_SetMiniDumpComment(const char*) {}
__declspec(dllexport) void SteamAPI_SetTryCatchCallbacks(bool) {}
__declspec(dllexport) void SteamAPI_UseBreakpadCrashHandler(const char*, const char*, const char*, void*, void*, void*) {}
__declspec(dllexport) void SteamAPI_WriteMiniDump(uint32_t, void*, uint32_t) {}
__declspec(dllexport) int32_t Steam_GetHSteamUserCurrent() { return SteamAPI_GetHSteamUser(); }
__declspec(dllexport) void Steam_RegisterInterfaceFuncs(void*) {}
__declspec(dllexport) void Steam_RunCallbacks(int32_t, bool) { SteamAPI_RunCallbacks(); }
__declspec(dllexport) uint32_t SteamGameServer_GetIPCCallCount() { return 0; }
// Old SDKs (Left 4 Dead era) read this data export through inline accessors after SteamGameServer_Init
__declspec(dllexport) void* g_pSteamClientGameServer = nullptr;
}
#endif

extern "C" void* SafeUnsupportedExportStub();

static std::atomic<uint64_t> s_unsupportedLanCallCount{ 0 };
extern "C" __declspec(dllexport) uint64_t ReFix_GetUnsupportedLanCallCount() {
    return s_unsupportedLanCallCount.load(std::memory_order_relaxed);
}

extern "C" __declspec(dllexport) int32_t SteamAPI_GetHSteamUser() {
    auto provider = ReFix::ProviderFactory::GetSteamProvider();
    return provider ? provider->GetHSteamUser() : 0;
}

extern "C" __declspec(dllexport) int32_t GetHSteamUser() {
    return SteamAPI_GetHSteamUser();
}

extern "C" __declspec(dllexport) int32_t SteamAPI_GetHSteamPipe() {
    auto provider = ReFix::ProviderFactory::GetSteamProvider();
    return provider ? provider->GetHSteamPipe() : 0;
}

extern "C" __declspec(dllexport) int32_t GetHSteamPipe() {
    return SteamAPI_GetHSteamPipe();
}

extern "C" __declspec(dllexport) void* SteamClient() {
    auto provider = ReFix::ProviderFactory::GetSteamProvider();
    return provider ? provider->GetSteamClient() : nullptr;
}

extern "C" __declspec(dllexport) bool SteamAPI_IsSteamRunning() {
    ReFix_EarlyBootHooks();
    auto provider = ReFix::ProviderFactory::GetSteamProvider();
    return provider ? provider->IsSteamRunning() : false;
}

extern "C" __declspec(dllexport) void SteamAPI_ReleaseCurrentThreadMemory() {
    if (ReFix::NetworkModeManager::IsOnline()) {
        if (EnsureOriginal()) {
            typedef void (*fn_t)();
            static fn_t pfn = nullptr;
            if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_ReleaseCurrentThreadMemory");
            if (pfn) pfn();
        }
    }
}

extern "C" __declspec(dllexport) void* SteamInternal_ContextInit(void* pContextInitData) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        return UnrealSteamEmu::ContextInit(pContextInitData);
    }
    if (EnsureOriginal()) {
        typedef void* (*fn_t)(void*);
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamInternal_ContextInit");
        if (pfn) return pfn(pContextInitData);
    }
    return nullptr;
}

extern "C" __declspec(dllexport) void* SteamInternal_FindOrCreateGameServerInterface(int32_t hUser, const char* pszVersion) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        void* iface = UnrealSteamEmu::FindOrCreateGameServerInterface(hUser, pszVersion);
        return pszVersion ? LogInterfaceOnce("server", pszVersion, iface) : iface;
    }
    if (EnsureOriginal()) {
        typedef void* (*fn_t)(int32_t, const char*);
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamInternal_FindOrCreateGameServerInterface");
        if (pfn) return pfn(hUser, pszVersion);
    }
    return nullptr;
}

extern "C" __declspec(dllexport) void SteamAPI_RegisterCallResult(void* pCallback, uint64_t hAPICall) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        UnrealSteamEmu::RegisterCallResult((CCallbackBase*)pCallback, hAPICall);
        return;
    }
    if (EnsureOriginal()) {
        if (g_pfn_RegisterCallResult) g_pfn_RegisterCallResult(pCallback, hAPICall);
    }
}

extern "C" __declspec(dllexport) void SteamAPI_UnregisterCallResult(void* pCallback, uint64_t hAPICall) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        UnrealSteamEmu::UnregisterCallResult((CCallbackBase*)pCallback, hAPICall);
        return;
    }
    if (EnsureOriginal()) {
        typedef void (*fn_t)(void*, uint64_t);
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_UnregisterCallResult");
        if (pfn) pfn(pCallback, hAPICall);
    }
}

extern "C" __declspec(dllexport) void SteamAPI_RegisterCallback(void* pCallback, int iCallback) {
    Intercepted_SteamAPI_RegisterCallback(pCallback, iCallback);
}

extern "C" __declspec(dllexport) void SteamAPI_UnregisterCallback(void* pCallback) {
    Intercepted_SteamAPI_UnregisterCallback(pCallback);
}

extern "C" __declspec(dllexport) void* SteamAPI_SteamUser_v021() {
    auto provider = ReFix::ProviderFactory::GetSteamProvider();
    return provider ? provider->GetSteamUser() : nullptr;
}

extern "C" __declspec(dllexport) void* SteamAPI_SteamUser_v022() {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        return UnrealSteamEmu::GetGenericInterface("SteamUser022");
    }
    if (EnsureOriginal()) {
        typedef void* (*fn_t)();
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_SteamUser_v022");
        if (pfn) return pfn();
    }
    auto provider = ReFix::ProviderFactory::GetSteamProvider();
    return provider ? provider->GetSteamUser() : nullptr;
}

extern "C" __declspec(dllexport) void* SteamAPI_SteamUser_v023() {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        return UnrealSteamEmu::GetGenericInterface("SteamUser023");
    }
    if (EnsureOriginal()) {
        typedef void* (*fn_t)();
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_SteamUser_v023");
        if (pfn) return pfn();
    }
    auto provider = ReFix::ProviderFactory::GetSteamProvider();
    return provider ? provider->GetSteamUser() : nullptr;
}

extern "C" __declspec(dllexport) void* SteamAPI_SteamUserStats_v013() {
    auto provider = ReFix::ProviderFactory::GetSteamProvider();
    return provider ? UnrealSteamEmu::GetSteamUserStats() : nullptr;
}

extern "C" __declspec(dllexport) void* SteamAPI_SteamFriends_v017() {
    auto provider = ReFix::ProviderFactory::GetSteamProvider();
    return provider ? provider->GetSteamFriends() : nullptr;
}

extern "C" __declspec(dllexport) void* SteamAPI_SteamApps_v008() {
    auto provider = ReFix::ProviderFactory::GetSteamProvider();
    return provider ? provider->GetSteamApps() : nullptr;
}

extern "C" __declspec(dllexport) void* SteamAPI_SteamUtils_v010() {
    auto provider = ReFix::ProviderFactory::GetSteamProvider();
    return provider ? provider->GetSteamUtils() : nullptr;
}

extern "C" __declspec(dllexport) void* SteamAPI_SteamMatchmaking_v009() {
    auto provider = ReFix::ProviderFactory::GetSteamProvider();
    return provider ? provider->GetSteamMatchmaking() : nullptr;
}

extern "C" __declspec(dllexport) void* SteamAPI_SteamMatchmakingServers_v002() {
    auto provider = ReFix::ProviderFactory::GetSteamProvider();
    return provider ? provider->GetSteamMatchmakingServers() : nullptr;
}

extern "C" __declspec(dllexport) void* SteamAPI_SteamNetworking_v006() {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        return UnrealSteamEmu::GetSteamNetworking();
    }
    if (EnsureOriginal()) {
        typedef void* (*fn_t)();
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_SteamNetworking_v006");
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamNetworking");
        if (pfn) return pfn();
    }
    return nullptr;
}

extern "C" __declspec(dllexport) void* SteamAPI_SteamUserStats_v012() {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        return UnrealSteamEmu::GetSteamUserStats();
    }
    if (EnsureOriginal()) {
        typedef void* (*fn_t)();
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_SteamUserStats_v012");
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamUserStats");
        if (pfn) return pfn();
    }
    return nullptr;
}

extern "C" __declspec(dllexport) void* SteamAPI_ISteamClient_GetISteamGenericInterface(void* self, int32_t hSteamUser, int32_t hSteamPipe, const char* pchVersion) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        return UnrealSteamEmu::GetGenericInterface(pchVersion);
    }
    if (EnsureOriginal()) {
        typedef void* (*fn_t)(void*, int32_t, int32_t, const char*);
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_ISteamClient_GetISteamGenericInterface");
        if (pfn) return pfn(self, hSteamUser, hSteamPipe, pchVersion);
    }
    return nullptr;
}

extern "C" __declspec(dllexport) void* SteamAPI_ISteamClient_GetISteamUser(void* self, int32_t hSteamUser, int32_t hSteamPipe, const char* pchVersion) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        return UnrealSteamEmu::GetGenericInterface(pchVersion ? pchVersion : "SteamUser021");
    }
    if (EnsureOriginal()) {
        typedef void* (*fn_t)(void*, int32_t, int32_t, const char*);
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_ISteamClient_GetISteamUser");
        if (pfn) return pfn(self, hSteamUser, hSteamPipe, pchVersion);
    }
    return nullptr;
}

extern "C" __declspec(dllexport) void* SteamAPI_ISteamClient_GetISteamFriends(void* self, int32_t hSteamUser, int32_t hSteamPipe, const char* pchVersion) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        return UnrealSteamEmu::GetGenericInterface(pchVersion ? pchVersion : "SteamFriends017");
    }
    if (EnsureOriginal()) {
        typedef void* (*fn_t)(void*, int32_t, int32_t, const char*);
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_ISteamClient_GetISteamFriends");
        if (pfn) return pfn(self, hSteamUser, hSteamPipe, pchVersion);
    }
    return nullptr;
}

extern "C" __declspec(dllexport) void* SteamAPI_ISteamClient_GetISteamUtils(void* self, int32_t hSteamPipe, const char* pchVersion) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        return UnrealSteamEmu::GetGenericInterface(pchVersion ? pchVersion : "SteamUtils010");
    }
    if (EnsureOriginal()) {
        typedef void* (*fn_t)(void*, int32_t, const char*);
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_ISteamClient_GetISteamUtils");
        if (pfn) return pfn(self, hSteamPipe, pchVersion);
    }
    return nullptr;
}

extern "C" __declspec(dllexport) void* SteamAPI_ISteamClient_GetISteamMatchmaking(void* self, int32_t hSteamUser, int32_t hSteamPipe, const char* pchVersion) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        return UnrealSteamEmu::GetGenericInterface(pchVersion ? pchVersion : "SteamMatchMaking009");
    }
    if (EnsureOriginal()) {
        typedef void* (*fn_t)(void*, int32_t, int32_t, const char*);
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_ISteamClient_GetISteamMatchmaking");
        if (pfn) return pfn(self, hSteamUser, hSteamPipe, pchVersion);
    }
    return nullptr;
}

extern "C" __declspec(dllexport) void* SteamAPI_ISteamClient_GetISteamMatchmakingServers(void* self, int32_t hSteamUser, int32_t hSteamPipe, const char* pchVersion) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        return UnrealSteamEmu::GetGenericInterface(pchVersion ? pchVersion : "SteamMatchMakingServers002");
    }
    if (EnsureOriginal()) {
        typedef void* (*fn_t)(void*, int32_t, int32_t, const char*);
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_ISteamClient_GetISteamMatchmakingServers");
        if (pfn) return pfn(self, hSteamUser, hSteamPipe, pchVersion);
    }
    return nullptr;
}

extern "C" __declspec(dllexport) void* SteamAPI_ISteamClient_GetISteamApps(void* self, int32_t hSteamUser, int32_t hSteamPipe, const char* pchVersion) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        return UnrealSteamEmu::GetGenericInterface(pchVersion ? pchVersion : "STEAMAPPS_INTERFACE_VERSION008");
    }
    if (EnsureOriginal()) {
        typedef void* (*fn_t)(void*, int32_t, int32_t, const char*);
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_ISteamClient_GetISteamApps");
        if (pfn) return pfn(self, hSteamUser, hSteamPipe, pchVersion);
    }
    return nullptr;
}

extern "C" __declspec(dllexport) void* SteamAPI_ISteamClient_GetISteamNetworking(void* self, int32_t hSteamUser, int32_t hSteamPipe, const char* pchVersion) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        return UnrealSteamEmu::GetGenericInterface(pchVersion ? pchVersion : "SteamNetworking006");
    }
    if (EnsureOriginal()) {
        typedef void* (*fn_t)(void*, int32_t, int32_t, const char*);
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_ISteamClient_GetISteamNetworking");
        if (pfn) return pfn(self, hSteamUser, hSteamPipe, pchVersion);
    }
    return nullptr;
}

extern "C" __declspec(dllexport) int32_t SteamAPI_ISteamClient_CreateSteamPipe(void* self) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        return UnrealSteamEmu::GetHSteamPipe();
    }
    if (EnsureOriginal()) {
        typedef int32_t (*fn_t)(void*);
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_ISteamClient_CreateSteamPipe");
        if (pfn) return pfn(self);
    }
    return 0;
}

extern "C" __declspec(dllexport) bool SteamAPI_ISteamClient_BReleaseSteamPipe(void* self, int32_t hSteamPipe) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        return true;
    }
    if (EnsureOriginal()) {
        typedef bool (*fn_t)(void*, int32_t);
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_ISteamClient_BReleaseSteamPipe");
        if (pfn) return pfn(self, hSteamPipe);
    }
    return false;
}

extern "C" __declspec(dllexport) int32_t SteamAPI_ISteamClient_ConnectToGlobalUser(void* self, int32_t hSteamPipe) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        return UnrealSteamEmu::GetHSteamUser();
    }
    if (EnsureOriginal()) {
        typedef int32_t (*fn_t)(void*, int32_t);
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_ISteamClient_ConnectToGlobalUser");
        if (pfn) return pfn(self, hSteamPipe);
    }
    return 0;
}

extern "C" __declspec(dllexport) int32_t SteamAPI_ISteamClient_CreateLocalUser(void* self, int32_t* phSteamPipe, int eAccountType) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        if (phSteamPipe) *phSteamPipe = UnrealSteamEmu::GetHSteamPipe();
        return UnrealSteamEmu::GetHSteamUser();
    }
    if (EnsureOriginal()) {
        typedef int32_t (*fn_t)(void*, int32_t*, int);
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_ISteamClient_CreateLocalUser");
        if (pfn) return pfn(self, phSteamPipe, eAccountType);
    }
    return 0;
}

extern "C" __declspec(dllexport) void SteamAPI_ISteamClient_ReleaseUser(void* self, int32_t hSteamPipe, int32_t hUser) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        return;
    }
    if (EnsureOriginal()) {
        typedef void (*fn_t)(void*, int32_t, int32_t);
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_ISteamClient_ReleaseUser");
        if (pfn) pfn(self, hSteamPipe, hUser);
    }
}

extern "C" __declspec(dllexport) bool SteamAPI_ISteamClient_BShutdownIfAllPipesClosed(void* self) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        return true;
    }
    if (EnsureOriginal()) {
        typedef bool (*fn_t)(void*);
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_ISteamClient_BShutdownIfAllPipesClosed");
        if (pfn) return pfn(self);
    }
    return false;
}

extern "C" __declspec(dllexport) void* SteamAPI_ISteamClient_GetISteamUserStats(void* self, int32_t hSteamUser, int32_t hSteamPipe, const char* pchVersion) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        return UnrealSteamEmu::GetGenericInterface(pchVersion ? pchVersion : "STEAMUSERSTATS_INTERFACE_VERSION012");
    }
    if (EnsureOriginal()) {
        typedef void* (*fn_t)(void*, int32_t, int32_t, const char*);
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_ISteamClient_GetISteamUserStats");
        if (pfn) return pfn(self, hSteamUser, hSteamPipe, pchVersion);
    }
    return UnrealSteamEmu::GetGenericInterface(pchVersion ? pchVersion : "STEAMUSERSTATS_INTERFACE_VERSION012");
}

extern "C" __declspec(dllexport) void* SteamAPI_ISteamClient_GetISteamRemoteStorage(void* self, int32_t hSteamUser, int32_t hSteamPipe, const char* pchVersion) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        return UnrealSteamEmu::GetGenericInterface(pchVersion ? pchVersion : "STEAMREMOTESTORAGE_INTERFACE_VERSION016");
    }
    if (EnsureOriginal()) {
        typedef void* (*fn_t)(void*, int32_t, int32_t, const char*);
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_ISteamClient_GetISteamRemoteStorage");
        if (pfn) return pfn(self, hSteamUser, hSteamPipe, pchVersion);
    }
    return UnrealSteamEmu::GetGenericInterface(pchVersion ? pchVersion : "STEAMREMOTESTORAGE_INTERFACE_VERSION016");
}

extern "C" __declspec(dllexport) void* SteamAPI_ISteamClient_GetISteamScreenshots(void* self, int32_t hSteamUser, int32_t hSteamPipe, const char* pchVersion) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        return UnrealSteamEmu::GetGenericInterface(pchVersion ? pchVersion : "STEAMSCREENSHOTS_INTERFACE_VERSION003");
    }
    if (EnsureOriginal()) {
        typedef void* (*fn_t)(void*, int32_t, int32_t, const char*);
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_ISteamClient_GetISteamScreenshots");
        if (pfn) return pfn(self, hSteamUser, hSteamPipe, pchVersion);
    }
    return UnrealSteamEmu::GetGenericInterface(pchVersion ? pchVersion : "STEAMSCREENSHOTS_INTERFACE_VERSION003");
}

extern "C" __declspec(dllexport) void* SteamAPI_ISteamClient_GetISteamHTTP(void* self, int32_t hSteamUser, int32_t hSteamPipe, const char* pchVersion) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        return UnrealSteamEmu::GetGenericInterface(pchVersion ? pchVersion : "STEAMHTTP_INTERFACE_VERSION003");
    }
    if (EnsureOriginal()) {
        typedef void* (*fn_t)(void*, int32_t, int32_t, const char*);
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_ISteamClient_GetISteamHTTP");
        if (pfn) return pfn(self, hSteamUser, hSteamPipe, pchVersion);
    }
    return UnrealSteamEmu::GetGenericInterface(pchVersion ? pchVersion : "STEAMHTTP_INTERFACE_VERSION003");
}

extern "C" __declspec(dllexport) void* SteamAPI_ISteamClient_GetISteamUGC(void* self, int32_t hSteamUser, int32_t hSteamPipe, const char* pchVersion) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        return UnrealSteamEmu::GetGenericInterface(pchVersion ? pchVersion : "STEAMUGC_INTERFACE_VERSION017");
    }
    if (EnsureOriginal()) {
        typedef void* (*fn_t)(void*, int32_t, int32_t, const char*);
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_ISteamClient_GetISteamUGC");
        if (pfn) return pfn(self, hSteamUser, hSteamPipe, pchVersion);
    }
    return UnrealSteamEmu::GetGenericInterface(pchVersion ? pchVersion : "STEAMUGC_INTERFACE_VERSION017");
}

extern "C" __declspec(dllexport) void* SteamAPI_ISteamClient_GetISteamInput(void* self, int32_t hSteamUser, int32_t hSteamPipe, const char* pchVersion) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        return UnrealSteamEmu::GetGenericInterface(pchVersion ? pchVersion : "SteamInput006");
    }
    if (EnsureOriginal()) {
        typedef void* (*fn_t)(void*, int32_t, int32_t, const char*);
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_ISteamClient_GetISteamInput");
        if (pfn) return pfn(self, hSteamUser, hSteamPipe, pchVersion);
    }
    return UnrealSteamEmu::GetGenericInterface(pchVersion ? pchVersion : "SteamInput006");
}

extern "C" __declspec(dllexport) void* SteamAPI_ISteamClient_GetISteamInventory(void* self, int32_t hSteamUser, int32_t hSteamPipe, const char* pchVersion) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        return UnrealSteamEmu::GetGenericInterface(pchVersion ? pchVersion : "STEAMINVENTORY_INTERFACE_V003");
    }
    if (EnsureOriginal()) {
        typedef void* (*fn_t)(void*, int32_t, int32_t, const char*);
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_ISteamClient_GetISteamInventory");
        if (pfn) return pfn(self, hSteamUser, hSteamPipe, pchVersion);
    }
    return UnrealSteamEmu::GetGenericInterface(pchVersion ? pchVersion : "STEAMINVENTORY_INTERFACE_V003");
}

extern "C" __declspec(dllexport) void* SteamAPI_ISteamClient_GetISteamGameSearch(void* self, int32_t hSteamUser, int32_t hSteamPipe, const char* pchVersion) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        return UnrealSteamEmu::GetGenericInterface(pchVersion ? pchVersion : "SteamMatchGameSearch001");
    }
    if (EnsureOriginal()) {
        typedef void* (*fn_t)(void*, int32_t, int32_t, const char*);
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_ISteamClient_GetISteamGameSearch");
        if (pfn) return pfn(self, hSteamUser, hSteamPipe, pchVersion);
    }
    return UnrealSteamEmu::GetGenericInterface(pchVersion ? pchVersion : "SteamMatchGameSearch001");
}

extern "C" __declspec(dllexport) void* SteamAPI_ISteamClient_GetISteamMusic(void* self, int32_t hSteamUser, int32_t hSteamPipe, const char* pchVersion) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        return UnrealSteamEmu::GetGenericInterface(pchVersion ? pchVersion : "STEAMMUSIC_INTERFACE_VERSION001");
    }
    if (EnsureOriginal()) {
        typedef void* (*fn_t)(void*, int32_t, int32_t, const char*);
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_ISteamClient_GetISteamMusic");
        if (pfn) return pfn(self, hSteamUser, hSteamPipe, pchVersion);
    }
    return UnrealSteamEmu::GetGenericInterface(pchVersion ? pchVersion : "STEAMMUSIC_INTERFACE_VERSION001");
}

extern "C" __declspec(dllexport) void* SteamAPI_ISteamClient_GetISteamMusicRemote(void* self, int32_t hSteamUser, int32_t hSteamPipe, const char* pchVersion) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        return UnrealSteamEmu::GetGenericInterface(pchVersion ? pchVersion : "STEAMMUSICREMOTE_INTERFACE_VERSION001");
    }
    if (EnsureOriginal()) {
        typedef void* (*fn_t)(void*, int32_t, int32_t, const char*);
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_ISteamClient_GetISteamMusicRemote");
        if (pfn) return pfn(self, hSteamUser, hSteamPipe, pchVersion);
    }
    return UnrealSteamEmu::GetGenericInterface(pchVersion ? pchVersion : "STEAMMUSICREMOTE_INTERFACE_VERSION001");
}

extern "C" __declspec(dllexport) void* SteamAPI_ISteamClient_GetISteamHTMLSurface(void* self, int32_t hSteamUser, int32_t hSteamPipe, const char* pchVersion) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        return UnrealSteamEmu::GetGenericInterface(pchVersion ? pchVersion : "STEAMHTMLSURFACE_INTERFACE_VERSION_005");
    }
    if (EnsureOriginal()) {
        typedef void* (*fn_t)(void*, int32_t, int32_t, const char*);
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_ISteamClient_GetISteamHTMLSurface");
        if (pfn) return pfn(self, hSteamUser, hSteamPipe, pchVersion);
    }
    return UnrealSteamEmu::GetGenericInterface(pchVersion ? pchVersion : "STEAMHTMLSURFACE_INTERFACE_VERSION_005");
}

extern "C" __declspec(dllexport) void* SteamAPI_ISteamClient_GetISteamVideo(void* self, int32_t hSteamUser, int32_t hSteamPipe, const char* pchVersion) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        return UnrealSteamEmu::GetGenericInterface(pchVersion ? pchVersion : "STEAMVIDEO_INTERFACE_V007");
    }
    if (EnsureOriginal()) {
        typedef void* (*fn_t)(void*, int32_t, int32_t, const char*);
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_ISteamClient_GetISteamVideo");
        if (pfn) return pfn(self, hSteamUser, hSteamPipe, pchVersion);
    }
    return UnrealSteamEmu::GetGenericInterface(pchVersion ? pchVersion : "STEAMVIDEO_INTERFACE_V007");
}

extern "C" __declspec(dllexport) void* SteamAPI_ISteamClient_GetISteamParentalSettings(void* self, int32_t hSteamUser, int32_t hSteamPipe, const char* pchVersion) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        return UnrealSteamEmu::GetGenericInterface(pchVersion ? pchVersion : "STEAMPARENTALSETTINGS_INTERFACE_VERSION001");
    }
    if (EnsureOriginal()) {
        typedef void* (*fn_t)(void*, int32_t, int32_t, const char*);
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_ISteamClient_GetISteamParentalSettings");
        if (pfn) return pfn(self, hSteamUser, hSteamPipe, pchVersion);
    }
    return UnrealSteamEmu::GetGenericInterface(pchVersion ? pchVersion : "STEAMPARENTALSETTINGS_INTERFACE_VERSION001");
}

extern "C" __declspec(dllexport) void* SteamAPI_ISteamClient_GetISteamParties(void* self, int32_t hSteamUser, int32_t hSteamPipe, const char* pchVersion) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        return UnrealSteamEmu::GetGenericInterface(pchVersion ? pchVersion : "SteamParties002");
    }
    if (EnsureOriginal()) {
        typedef void* (*fn_t)(void*, int32_t, int32_t, const char*);
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_ISteamClient_GetISteamParties");
        if (pfn) return pfn(self, hSteamUser, hSteamPipe, pchVersion);
    }
    return UnrealSteamEmu::GetGenericInterface(pchVersion ? pchVersion : "SteamParties002");
}

extern "C" __declspec(dllexport) void* SteamAPI_ISteamClient_GetISteamRemotePlay(void* self, int32_t hSteamUser, int32_t hSteamPipe, const char* pchVersion) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        return UnrealSteamEmu::GetGenericInterface(pchVersion ? pchVersion : "STEAMREMOTEPLAY_INTERFACE_VERSION004");
    }
    if (EnsureOriginal()) {
        typedef void* (*fn_t)(void*, int32_t, int32_t, const char*);
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_ISteamClient_GetISteamRemotePlay");
        if (pfn) return pfn(self, hSteamUser, hSteamPipe, pchVersion);
    }
    return UnrealSteamEmu::GetGenericInterface(pchVersion ? pchVersion : "STEAMREMOTEPLAY_INTERFACE_VERSION004");
}

extern "C" __declspec(dllexport) void* SteamAPI_ISteamClient_GetISteamAppList(void* self, int32_t hSteamUser, int32_t hSteamPipe, const char* pchVersion) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        return UnrealSteamEmu::GetGenericInterface(pchVersion ? pchVersion : "STEAMAPPLIST_INTERFACE_VERSION001");
    }
    if (EnsureOriginal()) {
        typedef void* (*fn_t)(void*, int32_t, int32_t, const char*);
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_ISteamClient_GetISteamAppList");
        if (pfn) return pfn(self, hSteamUser, hSteamPipe, pchVersion);
    }
    return UnrealSteamEmu::GetGenericInterface(pchVersion ? pchVersion : "STEAMAPPLIST_INTERFACE_VERSION001");
}

extern "C" __declspec(dllexport) void* SteamAPI_ISteamClient_GetISteamController(void* self, int32_t hSteamUser, int32_t hSteamPipe, const char* pchVersion) {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        return UnrealSteamEmu::GetSteamInput();
    }
    if (EnsureOriginal()) {
        typedef void* (*fn_t)(void*, int32_t, int32_t, const char*);
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_ISteamClient_GetISteamController");
        if (pfn) return pfn(self, hSteamUser, hSteamPipe, pchVersion);
    }
    return UnrealSteamEmu::GetSteamInput();
}

extern "C" __declspec(dllexport) void* SteamAPI_SteamGameSearch_v001() {
    if (!ReFix::NetworkModeManager::IsOnline()) return UnrealSteamEmu::GetSteamGameSearch();
    if (EnsureOriginal()) {
        typedef void* (*fn_t)();
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_SteamGameSearch_v001");
        if (pfn) return pfn();
    }
    return UnrealSteamEmu::GetSteamGameSearch();
}

extern "C" __declspec(dllexport) void* SteamAPI_SteamAppList_v001() {
    if (!ReFix::NetworkModeManager::IsOnline()) return UnrealSteamEmu::GetSteamAppList();
    if (EnsureOriginal()) {
        typedef void* (*fn_t)();
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_SteamAppList_v001");
        if (pfn) return pfn();
    }
    return UnrealSteamEmu::GetSteamAppList();
}

extern "C" __declspec(dllexport) void* SteamAPI_SteamMusic_v001() {
    if (!ReFix::NetworkModeManager::IsOnline()) return UnrealSteamEmu::GetSteamMusic();
    if (EnsureOriginal()) {
        typedef void* (*fn_t)();
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_SteamMusic_v001");
        if (pfn) return pfn();
    }
    return UnrealSteamEmu::GetSteamMusic();
}

extern "C" __declspec(dllexport) void* SteamAPI_SteamMusicRemote_v001() {
    if (!ReFix::NetworkModeManager::IsOnline()) return UnrealSteamEmu::GetSteamMusicRemote();
    if (EnsureOriginal()) {
        typedef void* (*fn_t)();
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_SteamMusicRemote_v001");
        if (pfn) return pfn();
    }
    return UnrealSteamEmu::GetSteamMusicRemote();
}

extern "C" __declspec(dllexport) void* SteamAPI_SteamHTMLSurface_v005() {
    if (!ReFix::NetworkModeManager::IsOnline()) return UnrealSteamEmu::GetSteamHTMLSurface();
    if (EnsureOriginal()) {
        typedef void* (*fn_t)();
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_SteamHTMLSurface_v005");
        if (pfn) return pfn();
    }
    return UnrealSteamEmu::GetSteamHTMLSurface();
}

extern "C" __declspec(dllexport) void* SteamAPI_SteamVideo_v002() {
    if (!ReFix::NetworkModeManager::IsOnline()) return UnrealSteamEmu::GetSteamVideo();
    if (EnsureOriginal()) {
        typedef void* (*fn_t)();
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_SteamVideo_v002");
        if (pfn) return pfn();
    }
    return UnrealSteamEmu::GetSteamVideo();
}

extern "C" __declspec(dllexport) void* SteamAPI_SteamVideo_v007() {
    if (!ReFix::NetworkModeManager::IsOnline()) return UnrealSteamEmu::GetSteamVideo();
    if (EnsureOriginal()) {
        typedef void* (*fn_t)();
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_SteamVideo_v007");
        if (pfn) return pfn();
    }
    return UnrealSteamEmu::GetSteamVideo();
}

extern "C" __declspec(dllexport) void* SteamAPI_SteamParentalSettings_v001() {
    if (!ReFix::NetworkModeManager::IsOnline()) return UnrealSteamEmu::GetSteamParentalSettings();
    if (EnsureOriginal()) {
        typedef void* (*fn_t)();
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_SteamParentalSettings_v001");
        if (pfn) return pfn();
    }
    return UnrealSteamEmu::GetSteamParentalSettings();
}

extern "C" __declspec(dllexport) void* SteamAPI_SteamParties_v002() {
    if (!ReFix::NetworkModeManager::IsOnline()) return UnrealSteamEmu::GetSteamParties();
    if (EnsureOriginal()) {
        typedef void* (*fn_t)();
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_SteamParties_v002");
        if (pfn) return pfn();
    }
    return UnrealSteamEmu::GetSteamParties();
}

extern "C" __declspec(dllexport) void* SteamAPI_SteamRemotePlay_v001() {
    if (!ReFix::NetworkModeManager::IsOnline()) return UnrealSteamEmu::GetSteamRemotePlay();
    if (EnsureOriginal()) {
        typedef void* (*fn_t)();
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_SteamRemotePlay_v001");
        if (pfn) return pfn();
    }
    return UnrealSteamEmu::GetSteamRemotePlay();
}

extern "C" __declspec(dllexport) void* SteamAPI_SteamRemotePlay_v002() {
    if (!ReFix::NetworkModeManager::IsOnline()) return UnrealSteamEmu::GetSteamRemotePlay();
    if (EnsureOriginal()) {
        typedef void* (*fn_t)();
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_SteamRemotePlay_v002");
        if (pfn) return pfn();
    }
    return UnrealSteamEmu::GetSteamRemotePlay();
}

extern "C" __declspec(dllexport) void* SteamAPI_SteamHTTP_v003() {
    if (!ReFix::NetworkModeManager::IsOnline()) return UnrealSteamEmu::GetSteamHTTP();
    if (EnsureOriginal()) {
        typedef void* (*fn_t)();
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_SteamHTTP_v003");
        if (pfn) return pfn();
    }
    return UnrealSteamEmu::GetSteamHTTP();
}

extern "C" __declspec(dllexport) void* SteamAPI_SteamController_v008() {
    if (!ReFix::NetworkModeManager::IsOnline()) return UnrealSteamEmu::GetSteamInput();
    if (EnsureOriginal()) {
        typedef void* (*fn_t)();
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_SteamController_v008");
        if (pfn) return pfn();
    }
    return UnrealSteamEmu::GetSteamInput();
}

extern "C" __declspec(dllexport) void* SteamAPI_SteamInventory_v003() {
    if (!ReFix::NetworkModeManager::IsOnline()) return UnrealSteamEmu::GetSteamInventory();
    if (EnsureOriginal()) {
        typedef void* (*fn_t)();
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_SteamInventory_v003");
        if (pfn) return pfn();
    }
    return UnrealSteamEmu::GetSteamInventory();
}

extern "C" __declspec(dllexport) void* SteamAPI_SteamScreenshots_v003() {
    if (!ReFix::NetworkModeManager::IsOnline()) return UnrealSteamEmu::GetSteamScreenshots();
    if (EnsureOriginal()) {
        typedef void* (*fn_t)();
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_SteamScreenshots_v003");
        if (pfn) return pfn();
    }
    return UnrealSteamEmu::GetSteamScreenshots();
}

extern "C" __declspec(dllexport) void* SteamAPI_SteamTimeline_v004() {
    if (!ReFix::NetworkModeManager::IsOnline()) return UnrealSteamEmu::GetSteamTimeline();
    if (EnsureOriginal()) {
        typedef void* (*fn_t)();
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamAPI_SteamTimeline_v004");
        if (pfn) return pfn();
    }
    return UnrealSteamEmu::GetSteamTimeline();
}

extern "C" __declspec(dllexport) void SteamGameServer_RunCallbacks() {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        UnrealSteamEmu::GameServer_RunCallbacks();
        return;
    }
    if (EnsureOriginal()) {
        typedef void (*fn_t)();
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamGameServer_RunCallbacks");
        if (pfn) pfn();
    }
}

extern "C" __declspec(dllexport) void SteamGameServer_Shutdown() {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        UnrealSteamEmu::SetLocalPresence("refix:server", ""); // the listen server is gone: stop advertising it
        UnrealSteamEmu::Shutdown();
        return;
    }
    if (EnsureOriginal()) {
        typedef void (*fn_t)();
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamGameServer_Shutdown");
        if (pfn) pfn();
    }
}

extern "C" __declspec(dllexport) int32_t SteamGameServer_GetHSteamUser() {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        return UnrealSteamEmu::GameServer_GetHSteamUser();
    }
    if (EnsureOriginal()) {
        typedef int32_t (*fn_t)();
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamGameServer_GetHSteamUser");
        if (pfn) return pfn();
    }
    return 0;
}

extern "C" __declspec(dllexport) int32_t SteamGameServer_GetHSteamPipe() {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        return UnrealSteamEmu::GameServer_GetHSteamPipe();
    }
    if (EnsureOriginal()) {
        typedef int32_t (*fn_t)();
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamGameServer_GetHSteamPipe");
        if (pfn) return pfn();
    }
    return 0;
}

// SDKs before ~1.42 (Dark Souls III and other 2016-era games) import the interface accessors from steam_api instead
// of inlining them: SteamUser(), SteamNetworking(), ... each returns the version that SDK's steam_api was built with.
// Online asks the game's own DLL when it still exports the accessor; otherwise (LAN, or a modern Valve backend) the
// version is resolved from the preserved DLL and served through the FindOrCreate*Interface path.
namespace {
struct LegacyAccessor {
    const char* exportName;
    const char* versionPrefix;
    const char* fallbackVersion;
    bool gameServer;
};
}

static void* ReFixLegacyAccessor(const LegacyAccessor& accessor) {
    const std::string version = ReFixLegacyInterfaceVersion(accessor.versionPrefix, accessor.fallbackVersion);
    if (ReFix::NetworkModeManager::IsOnline() && EnsureOriginal() && g_hOriginalDll) {
        typedef void* (*fn_t)();
        if (auto pfn = (fn_t)GetProcAddress(g_hOriginalDll, accessor.exportName)) {
            void* iface = pfn();
            if (iface) HookInterfaceByVersion(iface, version.c_str());
            return iface;
        }
    }
    return accessor.gameServer
        ? SteamInternal_FindOrCreateGameServerInterface(SteamGameServer_GetHSteamUser(), version.c_str())
        : SteamInternal_FindOrCreateUserInterface((uint32_t)SteamAPI_GetHSteamUser(), version.c_str());
}

#define REFIX_LEGACY_ACCESSOR(name, prefix, fallback, gameServer)                         \
    extern "C" __declspec(dllexport) void* name() {                                      \
        static const LegacyAccessor kAccessor = { #name, prefix, fallback, gameServer }; \
        return ReFixLegacyAccessor(kAccessor);                                           \
    }

REFIX_LEGACY_ACCESSOR(SteamUser, "SteamUser", "SteamUser019", false)
REFIX_LEGACY_ACCESSOR(SteamFriends, "SteamFriends", "SteamFriends015", false)
REFIX_LEGACY_ACCESSOR(SteamUtils, "SteamUtils", "SteamUtils009", false)
REFIX_LEGACY_ACCESSOR(SteamMatchmaking, "SteamMatchMaking", "SteamMatchMaking009", false)
REFIX_LEGACY_ACCESSOR(SteamMatchmakingServers, "SteamMatchMakingServers", "SteamMatchMakingServers002", false)
REFIX_LEGACY_ACCESSOR(SteamUserStats, "STEAMUSERSTATS_INTERFACE_VERSION", "STEAMUSERSTATS_INTERFACE_VERSION011", false)
REFIX_LEGACY_ACCESSOR(SteamApps, "STEAMAPPS_INTERFACE_VERSION", "STEAMAPPS_INTERFACE_VERSION008", false)
REFIX_LEGACY_ACCESSOR(SteamNetworking, "SteamNetworking", "SteamNetworking005", false)
REFIX_LEGACY_ACCESSOR(SteamRemoteStorage, "STEAMREMOTESTORAGE_INTERFACE_VERSION", "STEAMREMOTESTORAGE_INTERFACE_VERSION014", false)
REFIX_LEGACY_ACCESSOR(SteamScreenshots, "STEAMSCREENSHOTS_INTERFACE_VERSION", "STEAMSCREENSHOTS_INTERFACE_VERSION002", false)
REFIX_LEGACY_ACCESSOR(SteamHTTP, "STEAMHTTP_INTERFACE_VERSION", "STEAMHTTP_INTERFACE_VERSION002", false)
REFIX_LEGACY_ACCESSOR(SteamUnifiedMessages, "STEAMUNIFIEDMESSAGES_INTERFACE_VERSION", "STEAMUNIFIEDMESSAGES_INTERFACE_VERSION001", false)
REFIX_LEGACY_ACCESSOR(SteamController, "SteamController", "SteamController005", false)
REFIX_LEGACY_ACCESSOR(SteamUGC, "STEAMUGC_INTERFACE_VERSION", "STEAMUGC_INTERFACE_VERSION010", false)
REFIX_LEGACY_ACCESSOR(SteamAppList, "STEAMAPPLIST_INTERFACE_VERSION", "STEAMAPPLIST_INTERFACE_VERSION001", false)
REFIX_LEGACY_ACCESSOR(SteamMusic, "STEAMMUSIC_INTERFACE_VERSION", "STEAMMUSIC_INTERFACE_VERSION001", false)
REFIX_LEGACY_ACCESSOR(SteamMusicRemote, "STEAMMUSICREMOTE_INTERFACE_VERSION", "STEAMMUSICREMOTE_INTERFACE_VERSION001", false)
REFIX_LEGACY_ACCESSOR(SteamHTMLSurface, "STEAMHTMLSURFACE_INTERFACE_VERSION_", "STEAMHTMLSURFACE_INTERFACE_VERSION_003", false)
REFIX_LEGACY_ACCESSOR(SteamInventory, "STEAMINVENTORY_INTERFACE_V", "STEAMINVENTORY_INTERFACE_V001", false)
REFIX_LEGACY_ACCESSOR(SteamVideo, "STEAMVIDEO_INTERFACE_V", "STEAMVIDEO_INTERFACE_V001", false)
REFIX_LEGACY_ACCESSOR(SteamGameServer, "SteamGameServer", "SteamGameServer012", true)
REFIX_LEGACY_ACCESSOR(SteamGameServerUtils, "SteamUtils", "SteamUtils009", true)
REFIX_LEGACY_ACCESSOR(SteamGameServerNetworking, "SteamNetworking", "SteamNetworking005", true)
REFIX_LEGACY_ACCESSOR(SteamGameServerStats, "SteamGameServerStats", "SteamGameServerStats001", true)
REFIX_LEGACY_ACCESSOR(SteamGameServerHTTP, "STEAMHTTP_INTERFACE_VERSION", "STEAMHTTP_INTERFACE_VERSION002", true)
REFIX_LEGACY_ACCESSOR(SteamGameServerApps, "STEAMAPPS_INTERFACE_VERSION", "STEAMAPPS_INTERFACE_VERSION008", true)
REFIX_LEGACY_ACCESSOR(SteamGameServerUGC, "STEAMUGC_INTERFACE_VERSION", "STEAMUGC_INTERFACE_VERSION010", true)
#undef REFIX_LEGACY_ACCESSOR

extern "C" __declspec(dllexport) uint64_t ReFix_GetLocalSteamID() {
    return UnrealSteamEmu::GetLocalSteamID();
}

extern "C" __declspec(dllexport) uint64_t ReFix_GetGameServerSteamID() {
    return UnrealSteamEmu::GameServer_GetSteamID();
}

extern "C" __declspec(dllexport) int ReFix_GetInstanceSlot() {
    return UnrealSteamEmu::GetInstanceSlot();
}

static std::atomic<uint64_t> g_lastRemoteClientSteamID{ 0 };

extern "C" __declspec(dllexport) void ReFix_SetLastRemoteClientSteamID(uint64_t sid) {
    if (sid != 0 && sid != UnrealSteamEmu::GetLocalSteamID()) {
        g_lastRemoteClientSteamID.store(sid);
    }
}

extern "C" __declspec(dllexport) uint64_t ReFix_GetLastRemoteClientSteamID() {
    return g_lastRemoteClientSteamID.load();
}

extern "C" __declspec(dllexport) void ReFix_SetExternalLobbyState(uint64_t lobbyId, uint32_t members, uint32_t maxMembers, bool joinable) {
    UnrealSteamEmu::SetExternalLobbyState(lobbyId, members, maxMembers, joinable);
}

extern "C" __declspec(dllexport) bool ReFix_PromptPurchase(uint32_t appId, const char* itemName, const char* itemDesc, void (*onComplete)(bool approved, void* ctx), void* ctx) {
#if REFIX_LAN_EDITION
    if (!ReFixOverlay::IsEnabled()) return false;
    std::string name = (itemName && itemName[0]) ? itemName : "Item";
    std::string desc = itemDesc ? itemDesc : "";
    ReFixOverlay::PromptPurchase(appId, 0, name, desc, false, [onComplete, ctx](bool approved) {
        if (onComplete) onComplete(approved, ctx);
    });
    return true;
#else
    return false;
#endif
}

extern "C" __declspec(dllexport) uint64_t SteamGameServer_GetSteamID() {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        return UnrealSteamEmu::GameServer_GetSteamID();
    }
    if (EnsureOriginal()) {
        typedef uint64_t (*fn_t)();
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamGameServer_GetSteamID");
        if (pfn) return pfn();
    }
    return 0;
}

extern "C" __declspec(dllexport) bool SteamGameServer_BSecure() {
    if (!ReFix::NetworkModeManager::IsOnline()) {
        return true;
    }
    if (EnsureOriginal()) {
        typedef bool (*fn_t)();
        static fn_t pfn = nullptr;
        if (!pfn && g_hOriginalDll) pfn = (fn_t)GetProcAddress(g_hOriginalDll, "SteamGameServer_BSecure");
        if (pfn) return pfn();
    }
    return true;
}

typedef uint32_t HSteamListenSocket;
typedef uint32_t HSteamNetConnection;
typedef uint32_t HSteamNetPollGroup;

extern "C" {
    HSteamListenSocket SteamAPI_ISteamNetworkingSockets_CreateListenSocketIP(void* self, const void* localAddress, int nOptions, const void* pOptions);
    HSteamNetConnection SteamAPI_ISteamNetworkingSockets_ConnectByIPAddress(void* self, const void* address, int nOptions, const void* pOptions);
    HSteamListenSocket SteamAPI_ISteamNetworkingSockets_CreateListenSocketP2P(void* self, int nLocalVirtualPort, int nOptions, const void* pOptions);
    HSteamNetConnection SteamAPI_ISteamNetworkingSockets_ConnectP2P(void* self, const void* identityRemote, int nRemoteVirtualPort, int nOptions, const void* pOptions);
    int SteamAPI_ISteamNetworkingSockets_AcceptConnection(void* self, HSteamNetConnection hConn);
    bool SteamAPI_ISteamNetworkingSockets_CloseConnection(void* self, HSteamNetConnection hPeer, int nReason, const char* pszDebug, bool bEnableLinger);
    bool SteamAPI_ISteamNetworkingSockets_CloseListenSocket(void* self, HSteamListenSocket hSocket);
    bool SteamAPI_ISteamNetworkingSockets_SetConnectionUserData(void* self, HSteamNetConnection hPeer, int64_t nUserData);
    int64_t SteamAPI_ISteamNetworkingSockets_GetConnectionUserData(void* self, HSteamNetConnection hPeer);
    void SteamAPI_ISteamNetworkingSockets_SetConnectionName(void* self, HSteamNetConnection hPeer, const char* pszName);
    bool SteamAPI_ISteamNetworkingSockets_GetConnectionName(void* self, HSteamNetConnection hPeer, char* pszName, int nMaxLen);
    int SteamAPI_ISteamNetworkingSockets_SendMessageToConnection(void* self, HSteamNetConnection hConn, const void* pData, uint32_t cbData, int nSendFlags, int64_t* pOutMessageNumber);
    void SteamAPI_ISteamNetworkingSockets_SendMessages(void* self, int nMessages, void* const* pMessages, int64_t* pOutMessageNumberOrResult);
    int SteamAPI_ISteamNetworkingSockets_FlushMessagesOnConnection(void* self, HSteamNetConnection hConn);
    int SteamAPI_ISteamNetworkingSockets_ReceiveMessagesOnConnection(void* self, HSteamNetConnection hConn, void** ppOutMessages, int nMaxMessages);
    bool SteamAPI_ISteamNetworkingSockets_GetConnectionInfo(void* self, HSteamNetConnection hConn, void* pInfo);
    int SteamAPI_ISteamNetworkingSockets_GetConnectionRealTimeStatus(void* self, HSteamNetConnection hConn, void* pStatus, int nLanes, void* pLanes);
    bool SteamAPI_ISteamNetworkingSockets_GetQuickConnectionStatus(void* self, HSteamNetConnection hConn, void* pStats);
    int SteamAPI_ISteamNetworkingSockets_GetDetailedConnectionStatus(void* self, HSteamNetConnection hConn, char* pszBuf, int cbBuf);
    bool SteamAPI_ISteamNetworkingSockets_GetListenSocketAddress(void* self, HSteamListenSocket hSocket, void* address);
    bool SteamAPI_ISteamNetworkingSockets_CreateSocketPair(void* self, HSteamNetConnection* pOutConnection1, HSteamNetConnection* pOutConnection2, bool bUseNetworkLoopback, const void* pIdentity1, const void* pIdentity2);
    int SteamAPI_ISteamNetworkingSockets_ConfigureConnectionLanes(void* self, HSteamNetConnection hConn, int nNumLanes, const int* pLanePriorities, const uint16_t* pLaneWeights);
    bool SteamAPI_ISteamNetworkingSockets_GetIdentity(void* self, void* pIdentity);
    int SteamAPI_ISteamNetworkingSockets_InitAuthentication(void* self);
    int SteamAPI_ISteamNetworkingSockets_GetAuthenticationStatus(void* self, void* pDetails);
    HSteamNetPollGroup SteamAPI_ISteamNetworkingSockets_CreatePollGroup(void* self);
    bool SteamAPI_ISteamNetworkingSockets_DestroyPollGroup(void* self, HSteamNetPollGroup hPollGroup);
    bool SteamAPI_ISteamNetworkingSockets_SetConnectionPollGroup(void* self, HSteamNetConnection hConn, HSteamNetPollGroup hPollGroup);
    int SteamAPI_ISteamNetworkingSockets_ReceiveMessagesOnPollGroup(void* self, HSteamNetPollGroup hPollGroup, void** ppOutMessages, int nMaxMessages);
    bool SteamAPI_ISteamNetworkingSockets_ReceivedRelayAuthTicket(void* self, const void* pvTicket, int cbTicket, void* pOutParsedTicket);
    int SteamAPI_ISteamNetworkingSockets_FindRelayAuthTicketForServer(void* self, const void* identityGameServer, int nRemoteVirtualPort, void* pOutParsedTicket);
    HSteamNetConnection SteamAPI_ISteamNetworkingSockets_ConnectToHostedDedicatedServer(void* self, const void* identityTarget, int nRemoteVirtualPort, int nOptions, const void* pOptions);
    uint16_t SteamAPI_ISteamNetworkingSockets_GetHostedDedicatedServerPort(void* self);
    uint32_t SteamAPI_ISteamNetworkingSockets_GetHostedDedicatedServerPOPID(void* self);
    int SteamAPI_ISteamNetworkingSockets_GetHostedDedicatedServerAddress(void* self, void* pRouting);
    HSteamListenSocket SteamAPI_ISteamNetworkingSockets_CreateHostedDedicatedServerListenSocket(void* self, int nLocalVirtualPort, int nOptions, const void* pOptions);
    int SteamAPI_ISteamNetworkingSockets_GetGameCoordinatorServerLogin(void* self, void* pLoginInfo, int* pcbSignedBlob, void* pBlob);
    HSteamNetConnection SteamAPI_ISteamNetworkingSockets_ConnectP2PCustomSignaling(void* self, void* pSignaling, const void* pPeerIdentity, int nRemoteVirtualPort, int nOptions, const void* pOptions);
    bool SteamAPI_ISteamNetworkingSockets_ReceivedP2PCustomSignal(void* self, const void* pMsg, int cbMsg, void* pContext);
    bool SteamAPI_ISteamNetworkingSockets_GetCertificateRequest(void* self, int* pcbBlob, void* pBlob, void* errMsg);
    bool SteamAPI_ISteamNetworkingSockets_SetCertificate(void* self, const void* pCertificate, int cbCertificate, void* errMsg);
    void SteamAPI_ISteamNetworkingSockets_ResetIdentity(void* self, const void* pIdentity);
    void SteamAPI_ISteamNetworkingSockets_RunCallbacks(void* self);
    bool SteamAPI_ISteamNetworkingSockets_BeginAsyncRequestFakeIP(void* self, int nNumPorts);
    void SteamAPI_ISteamNetworkingSockets_GetFakeIP(void* self, int idxFirstPort, void* pInfo);
    HSteamListenSocket SteamAPI_ISteamNetworkingSockets_CreateListenSocketP2PFakeIP(void* self, int idxFakePort, int nOptions, const void* pOptions);
    int SteamAPI_ISteamNetworkingSockets_GetRemoteFakeIPForConnection(void* self, HSteamNetConnection hConn, void* pOutAddr);
    void* SteamAPI_ISteamNetworkingSockets_CreateFakeUDPPort(void* self, int idxFakeServerPort);

    int64_t SteamAPI_ISteamNetworkingUtils_GetLocalTimestamp(void* self);
    void SteamAPI_ISteamNetworkingUtils_SetDebugOutputFunction(void* self, int eDetailLevel, void* pfnFunc);
    bool SteamAPI_ISteamNetworkingUtils_SetConfigValue(void* self, int eValue, int eScopeType, intptr_t scopeObj, int eDataType, const void* pArg);
    int SteamAPI_ISteamNetworkingUtils_GetConfigValue(void* self, int eValue, int eScopeType, intptr_t scopeObj, int* pOutDataType, void* pResult, size_t* cbResult);
    void* SteamAPI_ISteamNetworkingUtils_AllocateMessage(void* self, int cbAllocateBuffer);

    // SteamNetworkingIdentity / IPAddr helpers (steam_sockets_flat.cpp); only their addresses are taken here.
    void ReFix_Identity_Clear(); void ReFix_Identity_IsInvalid(); void ReFix_Identity_SetSteamID64();
    void ReFix_Identity_GetSteamID64(); void ReFix_Identity_SetIPAddr(); void ReFix_Identity_GetIPAddr();
    void ReFix_Identity_SetIPv4Addr(); void ReFix_Identity_GetIPv4(); void ReFix_Identity_SetLocalHost();
    void ReFix_Identity_IsLocalHost(); void ReFix_Identity_IsEqualTo(); void ReFix_Identity_ToString();
    void ReFix_Identity_ParseString();
    void ReFix_IPAddr_Clear(); void ReFix_IPAddr_IsIPv6AllZeros(); void ReFix_IPAddr_SetIPv6();
    void ReFix_IPAddr_SetIPv4(); void ReFix_IPAddr_IsIPv4(); void ReFix_IPAddr_GetIPv4();
    void ReFix_IPAddr_SetIPv6LocalHost(); void ReFix_IPAddr_IsLocalHost(); void ReFix_IPAddr_IsEqualTo();
    void ReFix_IPAddr_ToString(); void ReFix_IPAddr_ParseString();
}

FARPROC ReFixFlatDispatchLookup(const char* name);  // generated/flat_dispatch.cpp

static FARPROC LookupLanExport(const char* name) {
    static const std::unordered_map<std::string, FARPROC> s_lanExports = {
        { "SteamAPI_SteamNetworkingIdentity_Clear", (FARPROC)ReFix_Identity_Clear },
        { "SteamAPI_SteamNetworkingIdentity_IsInvalid", (FARPROC)ReFix_Identity_IsInvalid },
        { "SteamAPI_SteamNetworkingIdentity_SetSteamID", (FARPROC)ReFix_Identity_SetSteamID64 },
        { "SteamAPI_SteamNetworkingIdentity_GetSteamID", (FARPROC)ReFix_Identity_GetSteamID64 },
        { "SteamAPI_SteamNetworkingIdentity_SetSteamID64", (FARPROC)ReFix_Identity_SetSteamID64 },
        { "SteamAPI_SteamNetworkingIdentity_GetSteamID64", (FARPROC)ReFix_Identity_GetSteamID64 },
        { "SteamAPI_SteamNetworkingIdentity_SetIPAddr", (FARPROC)ReFix_Identity_SetIPAddr },
        { "SteamAPI_SteamNetworkingIdentity_GetIPAddr", (FARPROC)ReFix_Identity_GetIPAddr },
        { "SteamAPI_SteamNetworkingIdentity_SetIPv4Addr", (FARPROC)ReFix_Identity_SetIPv4Addr },
        { "SteamAPI_SteamNetworkingIdentity_GetIPv4", (FARPROC)ReFix_Identity_GetIPv4 },
        { "SteamAPI_SteamNetworkingIdentity_SetLocalHost", (FARPROC)ReFix_Identity_SetLocalHost },
        { "SteamAPI_SteamNetworkingIdentity_IsLocalHost", (FARPROC)ReFix_Identity_IsLocalHost },
        { "SteamAPI_SteamNetworkingIdentity_IsEqualTo", (FARPROC)ReFix_Identity_IsEqualTo },
        { "SteamAPI_SteamNetworkingIdentity_ToString", (FARPROC)ReFix_Identity_ToString },
        { "SteamAPI_SteamNetworkingIdentity_ParseString", (FARPROC)ReFix_Identity_ParseString },
        { "SteamAPI_SteamNetworkingIPAddr_Clear", (FARPROC)ReFix_IPAddr_Clear },
        { "SteamAPI_SteamNetworkingIPAddr_IsIPv6AllZeros", (FARPROC)ReFix_IPAddr_IsIPv6AllZeros },
        { "SteamAPI_SteamNetworkingIPAddr_SetIPv6", (FARPROC)ReFix_IPAddr_SetIPv6 },
        { "SteamAPI_SteamNetworkingIPAddr_SetIPv4", (FARPROC)ReFix_IPAddr_SetIPv4 },
        { "SteamAPI_SteamNetworkingIPAddr_IsIPv4", (FARPROC)ReFix_IPAddr_IsIPv4 },
        { "SteamAPI_SteamNetworkingIPAddr_GetIPv4", (FARPROC)ReFix_IPAddr_GetIPv4 },
        { "SteamAPI_SteamNetworkingIPAddr_SetIPv6LocalHost", (FARPROC)ReFix_IPAddr_SetIPv6LocalHost },
        { "SteamAPI_SteamNetworkingIPAddr_IsLocalHost", (FARPROC)ReFix_IPAddr_IsLocalHost },
        { "SteamAPI_SteamNetworkingIPAddr_IsEqualTo", (FARPROC)ReFix_IPAddr_IsEqualTo },
        { "SteamAPI_SteamNetworkingIPAddr_ToString", (FARPROC)ReFix_IPAddr_ToString },
        { "SteamAPI_SteamNetworkingIPAddr_ParseString", (FARPROC)ReFix_IPAddr_ParseString },
        { "SteamClient", (FARPROC)SteamClient },
        { "SteamAPI_GetHSteamUser", (FARPROC)SteamAPI_GetHSteamUser },
        { "GetHSteamUser", (FARPROC)SteamAPI_GetHSteamUser },
        { "SteamAPI_GetHSteamPipe", (FARPROC)SteamAPI_GetHSteamPipe },
        { "GetHSteamPipe", (FARPROC)SteamAPI_GetHSteamPipe },
        { "SteamAPI_Init", (FARPROC)SteamAPI_Init },
        { "SteamAPI_InitSafe", (FARPROC)SteamAPI_InitSafe },
        { "SteamAPI_InitFlat", (FARPROC)SteamAPI_InitFlat },
        { "SteamAPI_Shutdown", (FARPROC)SteamAPI_Shutdown },
        { "SteamAPI_RunCallbacks", (FARPROC)SteamAPI_RunCallbacks },
        { "SteamAPI_RegisterCallback", (FARPROC)SteamAPI_RegisterCallback },
        { "SteamAPI_RegisterCallResult", (FARPROC)SteamAPI_RegisterCallResult },
        { "SteamAPI_UnregisterCallback", (FARPROC)SteamAPI_UnregisterCallback },
        { "SteamAPI_UnregisterCallResult", (FARPROC)SteamAPI_UnregisterCallResult },
        { "SteamAPI_ReleaseCurrentThreadMemory", (FARPROC)SteamAPI_ReleaseCurrentThreadMemory },
        { "SteamAPI_IsSteamRunning", (FARPROC)SteamAPI_IsSteamRunning },
        { "SteamAPI_RestartAppIfNecessary", (FARPROC)SteamAPI_RestartAppIfNecessary },
        { "SteamInternal_ContextInit", (FARPROC)SteamInternal_ContextInit },
        { "SteamInternal_FindOrCreateGameServerInterface", (FARPROC)SteamInternal_FindOrCreateGameServerInterface },
        { "SteamAPI_SteamFriends_v017", (FARPROC)SteamAPI_SteamFriends_v017 },
        { "SteamAPI_SteamUser_v021", (FARPROC)SteamAPI_SteamUser_v021 },
        { "SteamAPI_SteamApps_v008", (FARPROC)SteamAPI_SteamApps_v008 },
        { "SteamAPI_SteamUtils_v010", (FARPROC)SteamAPI_SteamUtils_v010 },
        { "SteamAPI_SteamMatchmaking_v009", (FARPROC)SteamAPI_SteamMatchmaking_v009 },
        { "SteamAPI_SteamMatchmakingServers_v002", (FARPROC)SteamAPI_SteamMatchmakingServers_v002 },
        { "SteamAPI_SteamNetworking_v006", (FARPROC)SteamAPI_SteamNetworking_v006 },
        { "SteamAPI_SteamUserStats_v012", (FARPROC)SteamAPI_SteamUserStats_v012 },
        { "SteamAPI_ISteamClient_GetISteamGenericInterface", (FARPROC)SteamAPI_ISteamClient_GetISteamGenericInterface },
        { "SteamAPI_ISteamClient_GetISteamUser", (FARPROC)SteamAPI_ISteamClient_GetISteamUser },
        { "SteamAPI_ISteamClient_GetISteamFriends", (FARPROC)SteamAPI_ISteamClient_GetISteamFriends },
        { "SteamAPI_ISteamClient_GetISteamUtils", (FARPROC)SteamAPI_ISteamClient_GetISteamUtils },
        { "SteamAPI_ISteamClient_GetISteamMatchmaking", (FARPROC)SteamAPI_ISteamClient_GetISteamMatchmaking },
        { "SteamAPI_ISteamClient_GetISteamMatchmakingServers", (FARPROC)SteamAPI_ISteamClient_GetISteamMatchmakingServers },
        { "SteamAPI_ISteamClient_GetISteamApps", (FARPROC)SteamAPI_ISteamClient_GetISteamApps },
        { "SteamAPI_ISteamClient_GetISteamNetworking", (FARPROC)SteamAPI_ISteamClient_GetISteamNetworking },
        { "SteamAPI_ISteamClient_CreateSteamPipe", (FARPROC)SteamAPI_ISteamClient_CreateSteamPipe },
        { "SteamAPI_ISteamClient_ConnectToGlobalUser", (FARPROC)SteamAPI_ISteamClient_ConnectToGlobalUser },
        { "SteamAPI_ISteamClient_CreateLocalUser", (FARPROC)SteamAPI_ISteamClient_CreateLocalUser },
        { "SteamAPI_ISteamClient_BReleaseSteamPipe", (FARPROC)SteamAPI_ISteamClient_BReleaseSteamPipe },
        { "SteamAPI_ISteamClient_ReleaseUser", (FARPROC)SteamAPI_ISteamClient_ReleaseUser },
        { "SteamAPI_ISteamClient_BShutdownIfAllPipesClosed", (FARPROC)SteamAPI_ISteamClient_BShutdownIfAllPipesClosed },
        { "SteamAPI_ISteamClient_GetISteamUserStats", (FARPROC)SteamAPI_ISteamClient_GetISteamUserStats },
        { "SteamAPI_ISteamClient_GetISteamRemoteStorage", (FARPROC)SteamAPI_ISteamClient_GetISteamRemoteStorage },
        { "SteamAPI_ISteamClient_GetISteamScreenshots", (FARPROC)SteamAPI_ISteamClient_GetISteamScreenshots },
        { "SteamAPI_ISteamClient_GetISteamHTTP", (FARPROC)SteamAPI_ISteamClient_GetISteamHTTP },
        { "SteamAPI_ISteamClient_GetISteamUGC", (FARPROC)SteamAPI_ISteamClient_GetISteamUGC },
        { "SteamAPI_ISteamClient_GetISteamInput", (FARPROC)SteamAPI_ISteamClient_GetISteamInput },
        { "SteamAPI_ISteamClient_GetISteamInventory", (FARPROC)SteamAPI_ISteamClient_GetISteamInventory },
        { "SteamAPI_ISteamClient_GetISteamGameSearch", (FARPROC)SteamAPI_ISteamClient_GetISteamGameSearch },
        { "SteamAPI_ISteamClient_GetISteamMusic", (FARPROC)SteamAPI_ISteamClient_GetISteamMusic },
        { "SteamAPI_ISteamClient_GetISteamMusicRemote", (FARPROC)SteamAPI_ISteamClient_GetISteamMusicRemote },
        { "SteamAPI_ISteamClient_GetISteamHTMLSurface", (FARPROC)SteamAPI_ISteamClient_GetISteamHTMLSurface },
        { "SteamAPI_ISteamClient_GetISteamVideo", (FARPROC)SteamAPI_ISteamClient_GetISteamVideo },
        { "SteamAPI_ISteamClient_GetISteamParentalSettings", (FARPROC)SteamAPI_ISteamClient_GetISteamParentalSettings },
        { "SteamAPI_ISteamClient_GetISteamParties", (FARPROC)SteamAPI_ISteamClient_GetISteamParties },
        { "SteamAPI_ISteamClient_GetISteamRemotePlay", (FARPROC)SteamAPI_ISteamClient_GetISteamRemotePlay },
        { "SteamAPI_ISteamClient_GetISteamAppList", (FARPROC)SteamAPI_ISteamClient_GetISteamAppList },
        { "SteamAPI_ISteamClient_GetISteamController", (FARPROC)SteamAPI_ISteamClient_GetISteamController },
        { "SteamAPI_SteamGameSearch_v001", (FARPROC)SteamAPI_SteamGameSearch_v001 },
        { "SteamAPI_SteamAppList_v001", (FARPROC)SteamAPI_SteamAppList_v001 },
        { "SteamAPI_SteamMusic_v001", (FARPROC)SteamAPI_SteamMusic_v001 },
        { "SteamAPI_SteamMusicRemote_v001", (FARPROC)SteamAPI_SteamMusicRemote_v001 },
        { "SteamAPI_SteamHTMLSurface_v005", (FARPROC)SteamAPI_SteamHTMLSurface_v005 },
        { "SteamAPI_SteamVideo_v002", (FARPROC)SteamAPI_SteamVideo_v007 },
        { "SteamAPI_SteamVideo_v007", (FARPROC)SteamAPI_SteamVideo_v007 },
        { "SteamAPI_SteamParentalSettings_v001", (FARPROC)SteamAPI_SteamParentalSettings_v001 },
        { "SteamAPI_SteamParties_v002", (FARPROC)SteamAPI_SteamParties_v002 },
        { "SteamAPI_SteamRemotePlay_v001", (FARPROC)SteamAPI_SteamRemotePlay_v001 },
        { "SteamAPI_SteamRemotePlay_v002", (FARPROC)SteamAPI_SteamRemotePlay_v001 },
        { "SteamAPI_SteamHTTP_v003", (FARPROC)SteamAPI_SteamHTTP_v003 },
        { "SteamAPI_SteamController_v008", (FARPROC)SteamAPI_SteamController_v008 },
        { "SteamAPI_SteamInventory_v003", (FARPROC)SteamAPI_SteamInventory_v003 },
        { "SteamAPI_SteamScreenshots_v003", (FARPROC)SteamAPI_SteamScreenshots_v003 },
        { "SteamAPI_SteamTimeline_v004", (FARPROC)SteamAPI_SteamTimeline_v004 },
        { "SteamGameServer_RunCallbacks", (FARPROC)SteamGameServer_RunCallbacks },
        { "SteamGameServer_Shutdown", (FARPROC)SteamGameServer_Shutdown },
        { "SteamGameServer_GetHSteamUser", (FARPROC)SteamGameServer_GetHSteamUser },
        { "SteamGameServer_GetHSteamPipe", (FARPROC)SteamGameServer_GetHSteamPipe },
        { "SteamGameServer_GetSteamID", (FARPROC)SteamGameServer_GetSteamID },
        { "SteamAPI_ISteamFriends_GetPersonaName", (FARPROC)SteamAPI_ISteamFriends_GetPersonaName },
        { "SteamAPI_ISteamFriends_GetPersonaState", (FARPROC)SteamAPI_ISteamFriends_GetPersonaState },
        { "SteamAPI_ISteamFriends_GetFriendPersonaName", (FARPROC)SteamAPI_ISteamFriends_GetFriendPersonaName },
        { "SteamAPI_ISteamFriends_GetSmallFriendAvatar", (FARPROC)SteamAPI_ISteamFriends_GetSmallFriendAvatar },
        { "SteamAPI_ISteamFriends_GetMediumFriendAvatar", (FARPROC)SteamAPI_ISteamFriends_GetMediumFriendAvatar },
        { "SteamAPI_ISteamFriends_GetLargeFriendAvatar", (FARPROC)SteamAPI_ISteamFriends_GetLargeFriendAvatar },
        { "SteamAPI_ISteamFriends_SetRichPresence", (FARPROC)SteamAPI_ISteamFriends_SetRichPresence },
        { "SteamAPI_ISteamFriends_ClearRichPresence", (FARPROC)SteamAPI_ISteamFriends_ClearRichPresence },
        { "SteamAPI_ISteamUser_GetSteamID", (FARPROC)SteamAPI_ISteamUser_GetSteamID },
        { "SteamAPI_ISteamUser_BLoggedOn", (FARPROC)SteamAPI_ISteamUser_BLoggedOn },
        { "SteamAPI_ISteamUser_GetAuthSessionTicket", (FARPROC)SteamAPI_ISteamUser_GetAuthSessionTicket },
        { "SteamAPI_ISteamUtils_GetImageSize", (FARPROC)SteamAPI_ISteamUtils_GetImageSize },
        { "SteamAPI_ISteamUtils_GetImageRGBA", (FARPROC)SteamAPI_ISteamUtils_GetImageRGBA },
        { "SteamAPI_ISteamUserStats_RequestCurrentStats", (FARPROC)SteamAPI_ISteamUserStats_RequestCurrentStats },
        { "SteamAPI_ISteamRemoteStorage_FileWrite", (FARPROC)SteamAPI_ISteamRemoteStorage_FileWrite },
        { "SteamAPI_ISteamRemoteStorage_FileRead", (FARPROC)SteamAPI_ISteamRemoteStorage_FileRead },
        { "SteamAPI_ISteamRemoteStorage_FileExists", (FARPROC)SteamAPI_ISteamRemoteStorage_FileExists },
        { "SteamAPI_ISteamRemoteStorage_GetFileSize", (FARPROC)SteamAPI_ISteamRemoteStorage_GetFileSize },
        { "SteamAPI_ISteamRemoteStorage_FileDelete", (FARPROC)SteamAPI_ISteamRemoteStorage_FileDelete },
        { "SteamAPI_ISteamRemoteStorage_IsCloudEnabledForAccount", (FARPROC)SteamAPI_ISteamRemoteStorage_IsCloudEnabledForAccount },
        { "SteamAPI_ISteamRemoteStorage_IsCloudEnabledForApp", (FARPROC)SteamAPI_ISteamRemoteStorage_IsCloudEnabledForApp },
        { "SteamAPI_ISteamRemoteStorage_GetQuota", (FARPROC)SteamAPI_ISteamRemoteStorage_GetQuota },
        { "SteamAPI_ISteamMatchmaking_GetFavoriteGameCount", (FARPROC)SteamAPI_ISteamMatchmaking_GetFavoriteGameCount },
        { "SteamAPI_ISteamMatchmaking_GetFavoriteGame", (FARPROC)SteamAPI_ISteamMatchmaking_GetFavoriteGame },
        { "SteamAPI_ISteamMatchmaking_AddFavoriteGame", (FARPROC)SteamAPI_ISteamMatchmaking_AddFavoriteGame },
        { "SteamAPI_ISteamMatchmaking_RemoveFavoriteGame", (FARPROC)SteamAPI_ISteamMatchmaking_RemoveFavoriteGame },
        { "SteamAPI_ISteamMatchmaking_RequestLobbyList", (FARPROC)SteamAPI_ISteamMatchmaking_RequestLobbyList },
        { "SteamAPI_ISteamMatchmaking_AddRequestLobbyListStringFilter", (FARPROC)SteamAPI_ISteamMatchmaking_AddRequestLobbyListStringFilter },
        { "SteamAPI_ISteamMatchmaking_AddRequestLobbyListNumericalFilter", (FARPROC)SteamAPI_ISteamMatchmaking_AddRequestLobbyListNumericalFilter },
        { "SteamAPI_ISteamMatchmaking_AddRequestLobbyListNearValueFilter", (FARPROC)SteamAPI_ISteamMatchmaking_AddRequestLobbyListNearValueFilter },
        { "SteamAPI_ISteamMatchmaking_AddRequestLobbyListFilterSlotsAvailable", (FARPROC)SteamAPI_ISteamMatchmaking_AddRequestLobbyListFilterSlotsAvailable },
        { "SteamAPI_ISteamMatchmaking_AddRequestLobbyListDistanceFilter", (FARPROC)SteamAPI_ISteamMatchmaking_AddRequestLobbyListDistanceFilter },
        { "SteamAPI_ISteamMatchmaking_AddRequestLobbyListResultCountFilter", (FARPROC)SteamAPI_ISteamMatchmaking_AddRequestLobbyListResultCountFilter },
        { "SteamAPI_ISteamMatchmaking_AddRequestLobbyListCompatibleMembersFilter", (FARPROC)SteamAPI_ISteamMatchmaking_AddRequestLobbyListCompatibleMembersFilter },
        { "SteamAPI_ISteamMatchmaking_GetLobbyByIndex", (FARPROC)SteamAPI_ISteamMatchmaking_GetLobbyByIndex },
        { "SteamAPI_ISteamMatchmaking_CreateLobby", (FARPROC)SteamAPI_ISteamMatchmaking_CreateLobby },
        { "SteamAPI_ISteamMatchmaking_JoinLobby", (FARPROC)SteamAPI_ISteamMatchmaking_JoinLobby },
        { "SteamAPI_ISteamMatchmaking_LeaveLobby", (FARPROC)SteamAPI_ISteamMatchmaking_LeaveLobby },
        { "SteamAPI_ISteamMatchmaking_InviteUserToLobby", (FARPROC)SteamAPI_ISteamMatchmaking_InviteUserToLobby },
        { "SteamAPI_ISteamMatchmaking_GetNumLobbyMembers", (FARPROC)SteamAPI_ISteamMatchmaking_GetNumLobbyMembers },
        { "SteamAPI_ISteamMatchmaking_GetLobbyMemberByIndex", (FARPROC)SteamAPI_ISteamMatchmaking_GetLobbyMemberByIndex },
        { "SteamAPI_ISteamMatchmaking_GetLobbyData", (FARPROC)SteamAPI_ISteamMatchmaking_GetLobbyData },
        { "SteamAPI_ISteamMatchmaking_SetLobbyData", (FARPROC)SteamAPI_ISteamMatchmaking_SetLobbyData },
        { "SteamAPI_ISteamMatchmaking_GetLobbyDataCount", (FARPROC)SteamAPI_ISteamMatchmaking_GetLobbyDataCount },
        { "SteamAPI_ISteamMatchmaking_GetLobbyDataByIndex", (FARPROC)SteamAPI_ISteamMatchmaking_GetLobbyDataByIndex },
        { "SteamAPI_ISteamMatchmaking_DeleteLobbyData", (FARPROC)SteamAPI_ISteamMatchmaking_DeleteLobbyData },
        { "SteamAPI_ISteamMatchmaking_GetLobbyMemberData", (FARPROC)SteamAPI_ISteamMatchmaking_GetLobbyMemberData },
        { "SteamAPI_ISteamMatchmaking_SetLobbyMemberData", (FARPROC)SteamAPI_ISteamMatchmaking_SetLobbyMemberData },
        { "SteamAPI_ISteamMatchmaking_SendLobbyChatMsg", (FARPROC)SteamAPI_ISteamMatchmaking_SendLobbyChatMsg },
        { "SteamAPI_ISteamMatchmaking_GetLobbyChatEntry", (FARPROC)SteamAPI_ISteamMatchmaking_GetLobbyChatEntry },
        { "SteamAPI_ISteamMatchmaking_RequestLobbyData", (FARPROC)SteamAPI_ISteamMatchmaking_RequestLobbyData },
        { "SteamAPI_ISteamMatchmaking_SetLobbyGameServer", (FARPROC)SteamAPI_ISteamMatchmaking_SetLobbyGameServer },
        { "SteamAPI_ISteamMatchmaking_GetLobbyGameServer", (FARPROC)SteamAPI_ISteamMatchmaking_GetLobbyGameServer },
        { "SteamAPI_ISteamMatchmaking_SetLobbyMemberLimit", (FARPROC)SteamAPI_ISteamMatchmaking_SetLobbyMemberLimit },
        { "SteamAPI_ISteamMatchmaking_GetLobbyMemberLimit", (FARPROC)SteamAPI_ISteamMatchmaking_GetLobbyMemberLimit },
        { "SteamAPI_ISteamMatchmaking_SetLobbyType", (FARPROC)SteamAPI_ISteamMatchmaking_SetLobbyType },
        { "SteamAPI_ISteamMatchmaking_SetLobbyJoinable", (FARPROC)SteamAPI_ISteamMatchmaking_SetLobbyJoinable },
        { "SteamAPI_ISteamMatchmaking_GetLobbyOwner", (FARPROC)SteamAPI_ISteamMatchmaking_GetLobbyOwner },
        { "SteamAPI_ISteamMatchmaking_SetLobbyOwner", (FARPROC)SteamAPI_ISteamMatchmaking_SetLobbyOwner },
        { "SteamAPI_ISteamMatchmaking_SetLinkedLobby", (FARPROC)SteamAPI_ISteamMatchmaking_SetLinkedLobby },
        { "SteamAPI_ISteamMatchmakingServers_RequestInternetServerList", (FARPROC)SteamAPI_ISteamMatchmakingServers_RequestInternetServerList },
        { "SteamAPI_ISteamMatchmakingServers_RequestFavoritesServerList", (FARPROC)SteamAPI_ISteamMatchmakingServers_RequestFavoritesServerList },
        { "SteamAPI_ISteamMatchmakingServers_RequestFriendsServerList", (FARPROC)SteamAPI_ISteamMatchmakingServers_RequestFriendsServerList },
        { "SteamAPI_ISteamMatchmakingServers_RequestHistoryServerList", (FARPROC)SteamAPI_ISteamMatchmakingServers_RequestHistoryServerList },
        { "SteamAPI_ISteamMatchmakingServers_RequestSpectatorServerList", (FARPROC)SteamAPI_ISteamMatchmakingServers_RequestSpectatorServerList },
        { "SteamAPI_ISteamMatchmakingServers_RequestLANServerList", (FARPROC)SteamAPI_ISteamMatchmakingServers_RequestLANServerList },
        { "SteamAPI_ISteamUtils_GetAppID", (FARPROC)SteamAPI_ISteamUtils_GetAppID },
        { "SteamAPI_ISteamUtils_GetIPCountry", (FARPROC)SteamAPI_ISteamUtils_GetIPCountry },
        { "SteamAPI_ISteamUtils_GetSteamUILanguage", (FARPROC)SteamAPI_ISteamUtils_GetSteamUILanguage },
        { "SteamAPI_ISteamUtils_GetSecondsSinceAppActive", (FARPROC)SteamAPI_ISteamUtils_GetSecondsSinceAppActive },
        { "SteamAPI_ISteamUtils_GetServerRealTime", (FARPROC)SteamAPI_ISteamUtils_GetServerRealTime },
        { "SteamAPI_ISteamUtils_IsAPICallCompleted", (FARPROC)SteamAPI_ISteamUtils_IsAPICallCompleted },
        { "SteamAPI_ISteamUtils_GetAPICallFailureReason", (FARPROC)SteamAPI_ISteamUtils_GetAPICallFailureReason },
        { "SteamAPI_ISteamUtils_GetAPICallResult", (FARPROC)SteamAPI_ISteamUtils_GetAPICallResult },
        { "SteamAPI_ISteamNetworking_SendP2PPacket", (FARPROC)SteamAPI_ISteamNetworking_SendP2PPacket },
        { "SteamAPI_ISteamNetworking_IsP2PPacketAvailable", (FARPROC)SteamAPI_ISteamNetworking_IsP2PPacketAvailable },
        { "SteamAPI_ISteamNetworking_ReadP2PPacket", (FARPROC)SteamAPI_ISteamNetworking_ReadP2PPacket },
        { "SteamAPI_ISteamNetworking_AcceptP2PSessionWithUser", (FARPROC)SteamAPI_ISteamNetworking_AcceptP2PSessionWithUser },
        { "SteamAPI_ISteamNetworking_CloseP2PSessionWithUser", (FARPROC)SteamAPI_ISteamNetworking_CloseP2PSessionWithUser },
        { "SteamAPI_ManualDispatch_Init", (FARPROC)SteamAPI_ManualDispatch_Init },
        { "SteamAPI_ManualDispatch_RunFrame", (FARPROC)SteamAPI_ManualDispatch_RunFrame },
        { "SteamAPI_ManualDispatch_GetNextCallback", (FARPROC)SteamAPI_ManualDispatch_GetNextCallback },
        { "SteamAPI_ManualDispatch_FreeLastCallback", (FARPROC)SteamAPI_ManualDispatch_FreeLastCallback },
        { "SteamAPI_ManualDispatch_GetAPICallResult", (FARPROC)SteamAPI_ManualDispatch_GetAPICallResult },
        { "SteamAPI_ISteamNetworkingUtils_GetRelayNetworkStatus", (FARPROC)Intercepted_SteamAPI_ISteamNetworkingUtils_GetRelayNetworkStatus },
        { "SteamAPI_ISteamNetworkingUtils_InitRelayNetworkAccess", (FARPROC)Intercepted_SteamAPI_ISteamNetworkingUtils_InitRelayNetworkAccess },
        { "SteamAPI_SteamNetworkingSockets_SteamAPI_v012", (FARPROC)SteamAPI_SteamNetworkingSockets_SteamAPI_v012 },
        { "SteamAPI_SteamNetworkingUtils_SteamAPI_v004", (FARPROC)SteamAPI_SteamNetworkingUtils_SteamAPI_v004 },
        { "SteamAPI_SteamNetworkingMessages_SteamAPI_v002", (FARPROC)SteamAPI_SteamNetworkingMessages_SteamAPI_v002 },
        { "SteamAPI_SteamGameServerNetworkingSockets_SteamAPI_v012", (FARPROC)SteamAPI_SteamGameServerNetworkingSockets_SteamAPI_v012 },
        { "SteamAPI_SteamGameServerNetworkingMessages_SteamAPI_v002", (FARPROC)SteamAPI_SteamGameServerNetworkingMessages_SteamAPI_v002 },
        { "SteamInternal_CreateInterface", (FARPROC)SteamInternal_CreateInterface },
        { "SteamInternal_FindOrCreateUserInterface", (FARPROC)SteamInternal_FindOrCreateUserInterface },
        { "SteamInternal_SteamAPI_Init", (FARPROC)SteamInternal_SteamAPI_Init },
        { "SteamAPI_SteamUser_v022", (FARPROC)SteamAPI_SteamUser_v022 },
        { "SteamAPI_SteamUser_v023", (FARPROC)SteamAPI_SteamUser_v023 },
        { "SteamAPI_SteamUserStats_v013", (FARPROC)SteamAPI_SteamUserStats_v013 },

        // Flat ISteamNetworkingSockets APIs (Canonical LanCore / Offline Integration)
        { "SteamAPI_ISteamNetworkingSockets_CreateListenSocketIP", (FARPROC)SteamAPI_ISteamNetworkingSockets_CreateListenSocketIP },
        { "SteamAPI_ISteamNetworkingSockets_ConnectByIPAddress", (FARPROC)SteamAPI_ISteamNetworkingSockets_ConnectByIPAddress },
        { "SteamAPI_ISteamNetworkingSockets_CreateListenSocketP2P", (FARPROC)SteamAPI_ISteamNetworkingSockets_CreateListenSocketP2P },
        { "SteamAPI_ISteamNetworkingSockets_ConnectP2P", (FARPROC)SteamAPI_ISteamNetworkingSockets_ConnectP2P },
        { "SteamAPI_ISteamNetworkingSockets_AcceptConnection", (FARPROC)SteamAPI_ISteamNetworkingSockets_AcceptConnection },
        { "SteamAPI_ISteamNetworkingSockets_CloseConnection", (FARPROC)SteamAPI_ISteamNetworkingSockets_CloseConnection },
        { "SteamAPI_ISteamNetworkingSockets_CloseListenSocket", (FARPROC)SteamAPI_ISteamNetworkingSockets_CloseListenSocket },
        { "SteamAPI_ISteamNetworkingSockets_SetConnectionUserData", (FARPROC)SteamAPI_ISteamNetworkingSockets_SetConnectionUserData },
        { "SteamAPI_ISteamNetworkingSockets_GetConnectionUserData", (FARPROC)SteamAPI_ISteamNetworkingSockets_GetConnectionUserData },
        { "SteamAPI_ISteamNetworkingSockets_SetConnectionName", (FARPROC)SteamAPI_ISteamNetworkingSockets_SetConnectionName },
        { "SteamAPI_ISteamNetworkingSockets_GetConnectionName", (FARPROC)SteamAPI_ISteamNetworkingSockets_GetConnectionName },
        { "SteamAPI_ISteamNetworkingSockets_SendMessageToConnection", (FARPROC)SteamAPI_ISteamNetworkingSockets_SendMessageToConnection },
        { "SteamAPI_ISteamNetworkingSockets_SendMessages", (FARPROC)SteamAPI_ISteamNetworkingSockets_SendMessages },
        { "SteamAPI_ISteamNetworkingSockets_FlushMessagesOnConnection", (FARPROC)SteamAPI_ISteamNetworkingSockets_FlushMessagesOnConnection },
        { "SteamAPI_ISteamNetworkingSockets_ReceiveMessagesOnConnection", (FARPROC)SteamAPI_ISteamNetworkingSockets_ReceiveMessagesOnConnection },
        { "SteamAPI_ISteamNetworkingSockets_GetConnectionInfo", (FARPROC)SteamAPI_ISteamNetworkingSockets_GetConnectionInfo },
        { "SteamAPI_ISteamNetworkingSockets_GetConnectionRealTimeStatus", (FARPROC)SteamAPI_ISteamNetworkingSockets_GetConnectionRealTimeStatus },
        { "SteamAPI_ISteamNetworkingSockets_GetQuickConnectionStatus", (FARPROC)SteamAPI_ISteamNetworkingSockets_GetQuickConnectionStatus },
        { "SteamAPI_ISteamNetworkingSockets_GetDetailedConnectionStatus", (FARPROC)SteamAPI_ISteamNetworkingSockets_GetDetailedConnectionStatus },
        { "SteamAPI_ISteamNetworkingSockets_GetListenSocketAddress", (FARPROC)SteamAPI_ISteamNetworkingSockets_GetListenSocketAddress },
        { "SteamAPI_ISteamNetworkingSockets_CreateSocketPair", (FARPROC)SteamAPI_ISteamNetworkingSockets_CreateSocketPair },
        { "SteamAPI_ISteamNetworkingSockets_ConfigureConnectionLanes", (FARPROC)SteamAPI_ISteamNetworkingSockets_ConfigureConnectionLanes },
        { "SteamAPI_ISteamNetworkingSockets_GetIdentity", (FARPROC)SteamAPI_ISteamNetworkingSockets_GetIdentity },
        { "SteamAPI_ISteamNetworkingSockets_InitAuthentication", (FARPROC)SteamAPI_ISteamNetworkingSockets_InitAuthentication },
        { "SteamAPI_ISteamNetworkingSockets_GetAuthenticationStatus", (FARPROC)SteamAPI_ISteamNetworkingSockets_GetAuthenticationStatus },
        { "SteamAPI_ISteamNetworkingSockets_CreatePollGroup", (FARPROC)SteamAPI_ISteamNetworkingSockets_CreatePollGroup },
        { "SteamAPI_ISteamNetworkingSockets_DestroyPollGroup", (FARPROC)SteamAPI_ISteamNetworkingSockets_DestroyPollGroup },
        { "SteamAPI_ISteamNetworkingSockets_SetConnectionPollGroup", (FARPROC)SteamAPI_ISteamNetworkingSockets_SetConnectionPollGroup },
        { "SteamAPI_ISteamNetworkingSockets_ReceiveMessagesOnPollGroup", (FARPROC)SteamAPI_ISteamNetworkingSockets_ReceiveMessagesOnPollGroup },
        { "SteamAPI_ISteamNetworkingSockets_ReceivedRelayAuthTicket", (FARPROC)SteamAPI_ISteamNetworkingSockets_ReceivedRelayAuthTicket },
        { "SteamAPI_ISteamNetworkingSockets_FindRelayAuthTicketForServer", (FARPROC)SteamAPI_ISteamNetworkingSockets_FindRelayAuthTicketForServer },
        { "SteamAPI_ISteamNetworkingSockets_ConnectToHostedDedicatedServer", (FARPROC)SteamAPI_ISteamNetworkingSockets_ConnectToHostedDedicatedServer },
        { "SteamAPI_ISteamNetworkingSockets_GetHostedDedicatedServerPort", (FARPROC)SteamAPI_ISteamNetworkingSockets_GetHostedDedicatedServerPort },
        { "SteamAPI_ISteamNetworkingSockets_GetHostedDedicatedServerPOPID", (FARPROC)SteamAPI_ISteamNetworkingSockets_GetHostedDedicatedServerPOPID },
        { "SteamAPI_ISteamNetworkingSockets_GetHostedDedicatedServerAddress", (FARPROC)SteamAPI_ISteamNetworkingSockets_GetHostedDedicatedServerAddress },
        { "SteamAPI_ISteamNetworkingSockets_CreateHostedDedicatedServerListenSocket", (FARPROC)SteamAPI_ISteamNetworkingSockets_CreateHostedDedicatedServerListenSocket },
        { "SteamAPI_ISteamNetworkingSockets_GetGameCoordinatorServerLogin", (FARPROC)SteamAPI_ISteamNetworkingSockets_GetGameCoordinatorServerLogin },
        { "SteamAPI_ISteamNetworkingSockets_ConnectP2PCustomSignaling", (FARPROC)SteamAPI_ISteamNetworkingSockets_ConnectP2PCustomSignaling },
        { "SteamAPI_ISteamNetworkingSockets_ReceivedP2PCustomSignal", (FARPROC)SteamAPI_ISteamNetworkingSockets_ReceivedP2PCustomSignal },
        { "SteamAPI_ISteamNetworkingSockets_GetCertificateRequest", (FARPROC)SteamAPI_ISteamNetworkingSockets_GetCertificateRequest },
        { "SteamAPI_ISteamNetworkingSockets_SetCertificate", (FARPROC)SteamAPI_ISteamNetworkingSockets_SetCertificate },
        { "SteamAPI_ISteamNetworkingSockets_ResetIdentity", (FARPROC)SteamAPI_ISteamNetworkingSockets_ResetIdentity },
        { "SteamAPI_ISteamNetworkingSockets_RunCallbacks", (FARPROC)SteamAPI_ISteamNetworkingSockets_RunCallbacks },
        { "SteamAPI_ISteamNetworkingSockets_BeginAsyncRequestFakeIP", (FARPROC)SteamAPI_ISteamNetworkingSockets_BeginAsyncRequestFakeIP },
        { "SteamAPI_ISteamNetworkingSockets_GetFakeIP", (FARPROC)SteamAPI_ISteamNetworkingSockets_GetFakeIP },
        { "SteamAPI_ISteamNetworkingSockets_CreateListenSocketP2PFakeIP", (FARPROC)SteamAPI_ISteamNetworkingSockets_CreateListenSocketP2PFakeIP },
        { "SteamAPI_ISteamNetworkingSockets_GetRemoteFakeIPForConnection", (FARPROC)SteamAPI_ISteamNetworkingSockets_GetRemoteFakeIPForConnection },
        { "SteamAPI_ISteamNetworkingSockets_CreateFakeUDPPort", (FARPROC)SteamAPI_ISteamNetworkingSockets_CreateFakeUDPPort },
        // Flat ISteamNetworkingUtils APIs
        { "SteamAPI_ISteamNetworkingUtils_GetLocalTimestamp", (FARPROC)SteamAPI_ISteamNetworkingUtils_GetLocalTimestamp },
        { "SteamAPI_ISteamNetworkingUtils_SetDebugOutputFunction", (FARPROC)SteamAPI_ISteamNetworkingUtils_SetDebugOutputFunction },
        { "SteamAPI_ISteamNetworkingUtils_SetConfigValue", (FARPROC)SteamAPI_ISteamNetworkingUtils_SetConfigValue },
        { "SteamAPI_ISteamNetworkingUtils_GetConfigValue", (FARPROC)SteamAPI_ISteamNetworkingUtils_GetConfigValue },
        { "SteamAPI_ISteamNetworkingUtils_AllocateMessage", (FARPROC)SteamAPI_ISteamNetworkingUtils_AllocateMessage }
    };

    auto it = s_lanExports.find(name);
    if (it != s_lanExports.end()) {
        return it->second;
    }
    // Everything else calls the emulator's interface method (generated from steam_api_flat.h).
    if (FARPROC generated = ReFixFlatDispatchLookup(name)) {
        return generated;
    }
    return (FARPROC)SafeUnsupportedExportStub;
}

static void InitializeLanForwardTable() {
    for (int i = 0; i < STEAM_FORWARD_COUNT; i++) {
        const char* name = g_forwardNames[i];
        if (!name) continue;
        g_steamProcs[i] = LookupLanExport(name);
    }
    ReFixLog("InitializeLanForwardTable: LAN forward table ready (missing exports return safe defaults)");
}

// =============================================================================
// REFIX TEST HARNESS & DIAGNOSTIC EXPORTS
// =============================================================================
extern "C" {
    __declspec(dllexport) void ReFix_SetFaultDropRate(int packetClass, int percent) {
        ReFix::FaultInjector::Get().SetDropRate((ReFix::PacketClass)packetClass, percent);
    }
    __declspec(dllexport) void ReFix_SetFaultDropCount(int packetClass, int count) {
        ReFix::FaultInjector::Get().SetDropCount((ReFix::PacketClass)packetClass, count);
    }
    __declspec(dllexport) void ReFix_SetFaultDuplicateRate(int packetClass, int percent) {
        ReFix::FaultInjector::Get().SetDuplicateRate((ReFix::PacketClass)packetClass, percent);
    }
    __declspec(dllexport) void ReFix_SetFaultReorderRate(int packetClass, int percent) {
        ReFix::FaultInjector::Get().SetReorderRate((ReFix::PacketClass)packetClass, percent);
    }
    __declspec(dllexport) void ReFix_SetFaultDelay(int packetClass, int minMs, int maxMs) {
        ReFix::FaultInjector::Get().SetDelay((ReFix::PacketClass)packetClass, minMs, maxMs);
    }
    __declspec(dllexport) void ReFix_SetFaultDirection(int dir) {
        ReFix::FaultInjector::Get().SetDirectionFilter((ReFix::PacketDirection)dir);
    }
    __declspec(dllexport) void ReFix_SetFaultSeed(uint32_t seed) {
        ReFix::FaultInjector::Get().SetSeed(seed);
    }
    __declspec(dllexport) void ReFix_PrintFaultStats() {
        ReFix::FaultInjector::Get().PrintStats();
    }
    __declspec(dllexport) void ReFix_ResetFaultStats() {
        ReFix::FaultInjector::Get().ResetStats();
    }
    __declspec(dllexport) void ReFix_GetMessageTrackerStats(size_t* pAllocated, size_t* pReleased, size_t* pDoubleRelease, size_t* pActiveLeaks) {
        if (pAllocated) *pAllocated = ReFix::MessageTracker::Get().GetTotalAllocated();
        if (pReleased) *pReleased = ReFix::MessageTracker::Get().GetTotalReleased();
        if (pDoubleRelease) *pDoubleRelease = ReFix::MessageTracker::Get().GetDoubleReleaseCount();
        if (pActiveLeaks) *pActiveLeaks = ReFix::MessageTracker::Get().GetLeakCount();
    }
    __declspec(dllexport) void ReFix_ResetMessageTracker() {
        ReFix::MessageTracker::Get().Reset();
    }
    __declspec(dllexport) uint64_t ReFix_GetBlockedEgressCount() {
        return UnrealSteamEmu::GetBlockedEgressCount();
    }
    __declspec(dllexport) void ReFix_ResetBlockedEgressCount() {
        UnrealSteamEmu::ResetBlockedEgressCount();
    }
    __declspec(dllexport) void* ReFix_GetSteamProvider() {
        return ReFix::ProviderFactory::GetSteamProvider().get();
    }
    __declspec(dllexport) const char* ReFix_GetSteamProviderName() {
        return ReFix::ProviderFactory::GetSteamProvider()->GetName();
    }
    __declspec(dllexport) void ReFix_FlushHeldPackets() {
        ReFix::FaultInjector::Get().FlushHeldPackets();
    }
    __declspec(dllexport) void ReFix_SimulatePeerEndpoint(uint64_t steamId, const char* ipStr, uint16_t port) {
        UnrealSteamEmu::SimulatePeerEndpoint(steamId, ipStr, port);
    }
    __declspec(dllexport) void ReFix_SendTestLanPacket(uint64_t targetSteamId, uint8_t msgType, const void* data, size_t size, int packetDir) {
        UnrealSteamEmu::SendTestLanPacket(targetSteamId, msgType, data, size, packetDir);
    }
    __declspec(dllexport) void ReFix_RegisterCallback(void* pCallback, int iCallback) {
        UnrealSteamEmu::RegisterCallback((CCallbackBase*)pCallback, iCallback);
    }
    __declspec(dllexport) void ReFix_UnregisterCallback(void* pCallback) {
        UnrealSteamEmu::UnregisterCallback((CCallbackBase*)pCallback);
    }
    __declspec(dllexport) void ReFix_GetFaultClassStats(int packetClass, size_t* pSent, size_t* pDropped, size_t* pDuplicated, size_t* pDelayed, size_t* pReordered, size_t* pDelivered) {
        const auto& stats = ReFix::FaultInjector::Get().GetStats((ReFix::PacketClass)packetClass);
        if (pSent) *pSent = stats.sent;
        if (pDropped) *pDropped = stats.dropped;
        if (pDuplicated) *pDuplicated = stats.duplicated;
        if (pDelayed) *pDelayed = stats.delayed;
        if (pReordered) *pReordered = stats.reordered;
        if (pDelivered) *pDelivered = stats.delivered;
    }
    __declspec(dllexport) void ReFix_GetFaultDirStats(int packetClass, int dir, size_t* pSent, size_t* pDropped, size_t* pDuplicated, size_t* pDelayed, size_t* pReordered, size_t* pDelivered) {
        const auto& stats = ReFix::FaultInjector::Get().GetStats((ReFix::PacketClass)packetClass, (ReFix::PacketDirection)dir);
        if (pSent) *pSent = stats.sent;
        if (pDropped) *pDropped = stats.dropped;
        if (pDuplicated) *pDuplicated = stats.duplicated;
        if (pDelayed) *pDelayed = stats.delayed;
        if (pReordered) *pReordered = stats.reordered;
        if (pDelivered) *pDelivered = stats.delivered;
    }
    __declspec(dllexport) uint64_t ReFix_GetUnrealSteamEmuCallCount() {
        return UnrealSteamEmu::GetCallCount();
    }
    __declspec(dllexport) void ReFix_ResetUnrealSteamEmuCallCount() {
        UnrealSteamEmu::ResetCallCount();
    }
    __declspec(dllexport) void ReFix_SetNetworkMode(int mode) {
        ReFix::NetworkModeManager::SetMode((ReFix::ReFixNetworkMode)mode);
        if (!ReFix::NetworkModeManager::IsOnline()) {
            InitializeLanForwardTable();
        }
    }
    __declspec(dllexport) uint64_t ReFix_GetEnsureOriginalCallCount() {
        return g_ensureOriginalCallCount.load(std::memory_order_relaxed);
    }
    __declspec(dllexport) uint64_t ReFix_GetValveDllLoadCount() {
        return g_valveDllLoadCount.load(std::memory_order_relaxed);
    }
    __declspec(dllexport) void ReFix_ResetEnsureOriginalCallCount() {
        g_ensureOriginalCallCount.store(0, std::memory_order_relaxed);
        g_valveDllLoadCount.store(0, std::memory_order_relaxed);
    }
    __declspec(dllexport) bool ReFix_EnsureOriginalDll() {
        return EnsureOriginal();
    }
}

static void CustomInvalidParameterHandler(
    const wchar_t* expression,
    const wchar_t* function,
    const wchar_t* file,
    unsigned int line,
    uintptr_t pReserved)
{
    // Silently suppress CRT invalid parameter fast-fail (_invoke_watson 0xc0000409)
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD ul_reason_for_call, LPVOID lpReserved) {
    switch (ul_reason_for_call) {
        case DLL_PROCESS_ATTACH:
            if (IsHelperOrToolProcess()) return TRUE;
            // One emulator per process: a second ReFix copy only redirects its exports to the primary.
            if (ReFix_ModuleDedupeAttach(hModule)) return TRUE;
            ReFix_InstallCrashLog();
            _set_invalid_parameter_handler(CustomInvalidParameterHandler);
            _CrtSetReportMode(_CRT_ASSERT, 0);
            g_hSelfModule = hModule;
            DisableThreadLibraryCalls(hModule);
            ApplySteamEnv();
            InstallD3D9CompatHook();
            if (!ReFix::NetworkModeManager::IsOnline()) {
                InitializeLanForwardTable();
#if REFIX_LAN_EDITION
                ReFixOverlay::ArmEarly(); // environment switches only (keeps the Steam overlay out)
#endif
            }
            // Note: DO NOT call EnsureOriginal() or LoadLibrary in DllMain!
            // In LAN/offline mode, genuine Valve DLL must NEVER be loaded.
            // In Online mode, EnsureOriginal is explicitly invoked during normal initialization.
            break;
        case DLL_PROCESS_DETACH:
#if REFIX_LAN_EDITION && REFIX_STEAM_LINK
            refix::steamlink::ForceTerminateHelpersOnExit();
#endif
            if (ReFix_ModuleDedupeDetach(hModule, lpReserved != nullptr)) return TRUE;
            g_authDispatchRunning.store(false, std::memory_order_relaxed);
                    // Skip thread waits and MinHook teardown during process termination (OS loader lock).
            if (lpReserved == nullptr) {
                SteamP2PHook::Uninstall();
#if REFIX_LAN_EDITION
                refix::mods::ModHost::GetInstance().Shutdown();
#endif
            }
            // Note: DO NOT call ReFixNet::UnmapUPnPPort (COM initialization) or FreeLibrary
            // during DLL_PROCESS_DETACH. Calling COM/FreeLibrary in DllMain violates loader lock
            // and causes crashes on process exit. OS cleans up process memory safely.
            break;
    }
    return TRUE;
}
