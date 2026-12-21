// UE 5.x / EOS 1.17+ startup, IntegratedPlatform, P2P, UI, Auth, and Session lifecycle test.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>

#include "eossdk/sdk/eos_sdk.h"
#include "eossdk/sdk/eos_auth.h"
#include "eossdk/sdk/eos_connect.h"
#include "eossdk/sdk/eos_integratedplatform.h"
#include "eossdk/sdk/eos_lobby.h"
#include "eossdk/sdk/eos_metrics.h"
#include "eossdk/sdk/eos_p2p.h"
#include "eossdk/sdk/eos_sessions.h"
#include "eossdk/sdk/eos_ui.h"
#include "eossdk/sdk/eos_version.h"

namespace {

template <typename Fn>
Fn Req(HMODULE mod, const char* name) {
    FARPROC p = GetProcAddress(mod, name);
    if (!p) {
        std::printf("[FAIL] Missing export: %s\n", name);
        assert(false && "Missing export");
    }
    return reinterpret_cast<Fn>(p);
}

std::string SetupTempEosDir(const char* eosDllSrc) {
    char tempRoot[MAX_PATH] = {};
    GetTempPathA(MAX_PATH, tempRoot);
    char dir[MAX_PATH] = {};
    sprintf_s(dir, "%srefix_ue5_%lu", tempRoot, GetCurrentProcessId());
    CreateDirectoryA(dir, nullptr);

    std::string iniPath = std::string(dir) + "\\ReFix.ini";
    FILE* f = nullptr;
    fopen_s(&f, iniPath.c_str(), "w");
    assert(f != nullptr);
    fprintf(f,
        "[EOS]\n"
        "Mode = emulated\n"
        "[Online]\n"
        "Mode = goldberg\n"
        "[User]\n"
        "IdentityMode = fixed\n"
        "UserName = Ue5Tester\n"
        "SteamId = 76561198362393834\n"
        "[Debug]\n"
        "EnableLog = false\n");
    fclose(f);

    std::string dst = std::string(dir) + "\\EOSSDK-Win64-Shipping.dll";
    assert(CopyFileA(eosDllSrc, dst.c_str(), FALSE) == TRUE);
    return dir;
}

void CleanupTempDir(const std::string& dir) {
    DeleteFileA((dir + "\\ReFix.ini").c_str());
    DeleteFileA((dir + "\\EOSSDK-Win64-Shipping.dll").c_str());
    RemoveDirectoryA(dir.c_str());
}

struct State {
    int uiInitialCount = 0;
    int uiCancelledCount = 0;
    bool authLoginOk = false;
    bool authLinkOk = false;
    bool authDeleteOk = false;
    bool connectLoginOk = false;
    bool sessionCreated = false;
    bool sessionRejectOk = false;
    bool lobbyCreated = false;
    EOS_EpicAccountId eaid = nullptr;
    EOS_ProductUserId puid = nullptr;
};

EOS_EIntegratedPlatformPreLogoutAction EOS_CALL OnPreLogout(const EOS_IntegratedPlatform_UserPreLogoutCallbackInfo*) {
    return EOS_EIntegratedPlatformPreLogoutAction::EOS_IPLA_ProcessLogoutImmediately;
}

void EOS_CALL OnUiDisplayUpdated(const EOS_UI_OnDisplaySettingsUpdatedCallbackInfo* info) {
    auto* st = static_cast<State*>(info->ClientData);
    assert(info->bIsVisible == EOS_FALSE);
    assert(info->bIsExclusiveInput == EOS_FALSE);
    st->uiInitialCount++;
}

void EOS_CALL OnUiDisplayCancelled(const EOS_UI_OnDisplaySettingsUpdatedCallbackInfo* info) {
    auto* st = static_cast<State*>(info->ClientData);
    st->uiCancelledCount++;
}

void EOS_CALL OnAuthLogin(const EOS_Auth_LoginCallbackInfo* info) {
    auto* st = static_cast<State*>(info->ClientData);
    assert(info->ResultCode == EOS_EResult::EOS_Success);
    assert(info->LocalUserId != nullptr);
    assert(info->SelectedAccountId == info->LocalUserId);
    st->eaid = info->LocalUserId;
    st->authLoginOk = true;
}

void EOS_CALL OnAuthLink(const EOS_Auth_LinkAccountCallbackInfo* info) {
    auto* st = static_cast<State*>(info->ClientData);
    assert(info->ResultCode == EOS_EResult::EOS_Success);
    assert(info->LocalUserId != nullptr);
    assert(info->SelectedAccountId == info->LocalUserId);
    st->authLinkOk = true;
}

void EOS_CALL OnAuthDelete(const EOS_Auth_DeletePersistentAuthCallbackInfo* info) {
    auto* st = static_cast<State*>(info->ClientData);
    assert(info->ResultCode == EOS_EResult::EOS_Success);
    st->authDeleteOk = true;
}

void EOS_CALL OnConnectLogin(const EOS_Connect_LoginCallbackInfo* info) {
    auto* st = static_cast<State*>(info->ClientData);
    assert(info->ResultCode == EOS_EResult::EOS_Success);
    assert(info->LocalUserId != nullptr);
    st->puid = info->LocalUserId;
    st->connectLoginOk = true;
}

void EOS_CALL OnUpdateSession(const EOS_Sessions_UpdateSessionCallbackInfo* info) {
    auto* st = static_cast<State*>(info->ClientData);
    assert(info->ResultCode == EOS_EResult::EOS_Success);
    assert(info->SessionId != nullptr && info->SessionId[0] != '\0');
    st->sessionCreated = true;
}

void EOS_CALL OnRejectInvite(const EOS_Sessions_RejectInviteCallbackInfo* info) {
    auto* st = static_cast<State*>(info->ClientData);
    assert(info->ResultCode == EOS_EResult::EOS_Success);
    st->sessionRejectOk = true;
}

void EOS_CALL OnCreateLobby(const EOS_Lobby_CreateLobbyCallbackInfo* info) {
    auto* st = static_cast<State*>(info->ClientData);
    assert(info->ResultCode == EOS_EResult::EOS_Success);
    assert(info->LobbyId != nullptr && info->LobbyId[0] != '\0');
    st->lobbyCreated = true;
}

void EOS_CALL OnLeaveRequested(const EOS_Sessions_LeaveSessionRequestedCallbackInfo*) {}

void RunTests(const char* eosDllPath) {
    const std::string dir = SetupTempEosDir(eosDllPath);
    HMODULE mod = LoadLibraryA((dir + "\\EOSSDK-Win64-Shipping.dll").c_str());
    assert(mod != nullptr);

    auto fnInit = Req<decltype(&EOS_Initialize)>(mod, "EOS_Initialize");
    auto fnShutdown = Req<decltype(&EOS_Shutdown)>(mod, "EOS_Shutdown");
    auto fnCreatePlat = Req<decltype(&EOS_Platform_Create)>(mod, "EOS_Platform_Create");
    auto fnRelPlat = Req<decltype(&EOS_Platform_Release)>(mod, "EOS_Platform_Release");
    auto fnTick = Req<decltype(&EOS_Platform_Tick)>(mod, "EOS_Platform_Tick");
    auto fnGetVersion = Req<decltype(&EOS_GetVersion)>(mod, "EOS_GetVersion");

    auto fnGetIp = Req<decltype(&EOS_Platform_GetIntegratedPlatformInterface)>(mod, "EOS_Platform_GetIntegratedPlatformInterface");
    auto fnCreateContainer = Req<decltype(&EOS_IntegratedPlatform_CreateIntegratedPlatformOptionsContainer)>(mod, "EOS_IntegratedPlatform_CreateIntegratedPlatformOptionsContainer");
    auto fnAddContainer = Req<decltype(&EOS_IntegratedPlatformOptionsContainer_Add)>(mod, "EOS_IntegratedPlatformOptionsContainer_Add");
    auto fnRelContainer = Req<decltype(&EOS_IntegratedPlatformOptionsContainer_Release)>(mod, "EOS_IntegratedPlatformOptionsContainer_Release");
    auto fnSetPreLogout = Req<decltype(&EOS_IntegratedPlatform_SetUserPreLogoutCallback)>(mod, "EOS_IntegratedPlatform_SetUserPreLogoutCallback");
    auto fnClearPreLogout = Req<decltype(&EOS_IntegratedPlatform_ClearUserPreLogoutCallback)>(mod, "EOS_IntegratedPlatform_ClearUserPreLogoutCallback");
    auto fnSetUserStatus = Req<decltype(&EOS_IntegratedPlatform_SetUserLoginStatus)>(mod, "EOS_IntegratedPlatform_SetUserLoginStatus");
    auto fnFinalizeLogout = Req<decltype(&EOS_IntegratedPlatform_FinalizeDeferredUserLogout)>(mod, "EOS_IntegratedPlatform_FinalizeDeferredUserLogout");

    auto fnGetP2P = Req<decltype(&EOS_Platform_GetP2PInterface)>(mod, "EOS_Platform_GetP2PInterface");
    auto fnSetRelay = Req<decltype(&EOS_P2P_SetRelayControl)>(mod, "EOS_P2P_SetRelayControl");
    auto fnGetRelay = Req<decltype(&EOS_P2P_GetRelayControl)>(mod, "EOS_P2P_GetRelayControl");

    auto fnGetUi = Req<decltype(&EOS_Platform_GetUIInterface)>(mod, "EOS_Platform_GetUIInterface");
    auto fnSetFriendsBtn = Req<decltype(&EOS_UI_SetToggleFriendsButton)>(mod, "EOS_UI_SetToggleFriendsButton");
    auto fnGetFriendsBtn = Req<decltype(&EOS_UI_GetToggleFriendsButton)>(mod, "EOS_UI_GetToggleFriendsButton");
    auto fnAddDispNotify = Req<decltype(&EOS_UI_AddNotifyDisplaySettingsUpdated)>(mod, "EOS_UI_AddNotifyDisplaySettingsUpdated");
    auto fnRemDispNotify = Req<decltype(&EOS_UI_RemoveNotifyDisplaySettingsUpdated)>(mod, "EOS_UI_RemoveNotifyDisplaySettingsUpdated");

    auto fnGetAuth = Req<decltype(&EOS_Platform_GetAuthInterface)>(mod, "EOS_Platform_GetAuthInterface");
    auto fnAuthLogin = Req<decltype(&EOS_Auth_Login)>(mod, "EOS_Auth_Login");
    auto fnAuthLink = Req<decltype(&EOS_Auth_LinkAccount)>(mod, "EOS_Auth_LinkAccount");
    auto fnAuthDel = Req<decltype(&EOS_Auth_DeletePersistentAuth)>(mod, "EOS_Auth_DeletePersistentAuth");

    auto fnGetConnect = Req<decltype(&EOS_Platform_GetConnectInterface)>(mod, "EOS_Platform_GetConnectInterface");
    auto fnConnectLogin = Req<decltype(&EOS_Connect_Login)>(mod, "EOS_Connect_Login");

    auto fnGetSessions = Req<decltype(&EOS_Platform_GetSessionsInterface)>(mod, "EOS_Platform_GetSessionsInterface");
    auto fnCreateSessMod = Req<decltype(&EOS_Sessions_CreateSessionModification)>(mod, "EOS_Sessions_CreateSessionModification");
    auto fnUpdateSess = Req<decltype(&EOS_Sessions_UpdateSession)>(mod, "EOS_Sessions_UpdateSession");
    auto fnRelSessMod = Req<decltype(&EOS_SessionModification_Release)>(mod, "EOS_SessionModification_Release");
    auto fnRejectInv = Req<decltype(&EOS_Sessions_RejectInvite)>(mod, "EOS_Sessions_RejectInvite");
    auto fnAddLeaveReq = Req<decltype(&EOS_Sessions_AddNotifyLeaveSessionRequested)>(mod, "EOS_Sessions_AddNotifyLeaveSessionRequested");
    auto fnRemLeaveReq = Req<decltype(&EOS_Sessions_RemoveNotifyLeaveSessionRequested)>(mod, "EOS_Sessions_RemoveNotifyLeaveSessionRequested");

    auto fnGetLobby = Req<decltype(&EOS_Platform_GetLobbyInterface)>(mod, "EOS_Platform_GetLobbyInterface");
    auto fnCreateLobby = Req<decltype(&EOS_Lobby_CreateLobby)>(mod, "EOS_Lobby_CreateLobby");

    auto fnGetMetrics = Req<decltype(&EOS_Platform_GetMetricsInterface)>(mod, "EOS_Platform_GetMetricsInterface");
    auto fnBeginMetrics = Req<decltype(&EOS_Metrics_BeginPlayerSession)>(mod, "EOS_Metrics_BeginPlayerSession");
    auto fnEndMetrics = Req<decltype(&EOS_Metrics_EndPlayerSession)>(mod, "EOS_Metrics_EndPlayerSession");

    assert(fnGetVersion() != nullptr && fnGetVersion()[0] != '\0');

    EOS_InitializeOptions initOpts{};
    initOpts.ApiVersion = EOS_INITIALIZE_API_LATEST;
    initOpts.ProductName = "UE5Test";
    initOpts.ProductVersion = "1.0";
    assert(fnInit(&initOpts) == EOS_EResult::EOS_Success);

    // IntegratedPlatform options container + null/double-release safety
    EOS_IntegratedPlatform_CreateIntegratedPlatformOptionsContainerOptions cOpts{};
    cOpts.ApiVersion = EOS_INTEGRATEDPLATFORM_CREATEINTEGRATEDPLATFORMOPTIONSCONTAINER_API_LATEST;
    EOS_HIntegratedPlatformOptionsContainer container = nullptr;
    assert(fnCreateContainer(&cOpts, &container) == EOS_EResult::EOS_Success && container != nullptr);
    EOS_IntegratedPlatformOptionsContainer_AddOptions addOpts{};
    addOpts.ApiVersion = EOS_INTEGRATEDPLATFORMOPTIONSCONTAINER_ADD_API_LATEST;
    assert(fnAddContainer(container, &addOpts) == EOS_EResult::EOS_Success);
    fnRelContainer(container);
    fnRelContainer(container); // double-release must be a safe no-op
    fnRelContainer(nullptr);

    EOS_Platform_Options platOpts{};
    platOpts.ApiVersion = EOS_PLATFORM_OPTIONS_API_LATEST;
    platOpts.ProductId = "prod_ue5";
    platOpts.SandboxId = "sandbox_ue5";
    platOpts.DeploymentId = "deploy_ue5";
    EOS_HPlatform plat = fnCreatePlat(&platOpts);
    assert(plat != nullptr);

    EOS_HIntegratedPlatform ip = fnGetIp(plat);
    assert(ip != nullptr);
    EOS_IntegratedPlatform_SetUserPreLogoutCallbackOptions preOpts{};
    preOpts.ApiVersion = EOS_INTEGRATEDPLATFORM_SETUSERPRELOGOUTCALLBACK_API_LATEST;
    assert(fnSetPreLogout(ip, &preOpts, nullptr, OnPreLogout) == EOS_EResult::EOS_Success);
    assert(fnSetPreLogout(ip, &preOpts, nullptr, OnPreLogout) == EOS_EResult::EOS_AlreadyConfigured);
    EOS_IntegratedPlatform_ClearUserPreLogoutCallbackOptions clrOpts{};
    clrOpts.ApiVersion = EOS_INTEGRATEDPLATFORM_CLEARUSERPRELOGOUTCALLBACK_API_LATEST;
    fnClearPreLogout(ip, &clrOpts);
    assert(fnSetPreLogout(ip, &preOpts, nullptr, OnPreLogout) == EOS_EResult::EOS_Success);
    fnClearPreLogout(ip, &clrOpts);

    EOS_IntegratedPlatform_SetUserLoginStatusOptions ipStatus{};
    ipStatus.ApiVersion = EOS_INTEGRATEDPLATFORM_SETUSERLOGINSTATUS_API_LATEST;
    assert(fnSetUserStatus(ip, &ipStatus) == EOS_EResult::EOS_Success);
    EOS_IntegratedPlatform_FinalizeDeferredUserLogoutOptions finLogout{};
    finLogout.ApiVersion = EOS_INTEGRATEDPLATFORM_FINALIZEDEFERREDUSERLOGOUT_API_LATEST;
    assert(fnFinalizeLogout(ip, &finLogout) == EOS_EResult::EOS_Success);

    // P2P RelayControl getter/setter
    EOS_HP2P p2p = fnGetP2P(plat);
    EOS_P2P_SetRelayControlOptions setRelay{};
    setRelay.ApiVersion = EOS_P2P_SETRELAYCONTROL_API_LATEST;
    setRelay.RelayControl = EOS_ERelayControl::EOS_RC_ForceRelays;
    assert(fnSetRelay(p2p, &setRelay) == EOS_EResult::EOS_Success);
    EOS_P2P_GetRelayControlOptions getRelay{};
    getRelay.ApiVersion = EOS_P2P_GETRELAYCONTROL_API_LATEST;
    EOS_ERelayControl rc = EOS_ERelayControl::EOS_RC_NoRelays;
    assert(fnGetRelay(p2p, &getRelay, &rc) == EOS_EResult::EOS_Success);
    assert(rc == EOS_ERelayControl::EOS_RC_ForceRelays);

    // UI ToggleFriendsButton + DisplaySettingsUpdated next-tick contract
    State st;
    EOS_HUI ui = fnGetUi(plat);
    EOS_UI_SetToggleFriendsButtonOptions btnOpts{};
    btnOpts.ApiVersion = EOS_UI_SETTOGGLEFRIENDSBUTTON_API_LATEST;
    btnOpts.ButtonCombination = (EOS_UI_EInputStateButtonFlags)(
        (int32_t)EOS_UI_EInputStateButtonFlags::EOS_UISBF_LeftShoulder |
        (int32_t)EOS_UI_EInputStateButtonFlags::EOS_UISBF_Special_Right);
    assert(fnSetFriendsBtn(ui, &btnOpts) == EOS_EResult::EOS_Success);
    EOS_UI_GetToggleFriendsButtonOptions getBtnOpts{};
    getBtnOpts.ApiVersion = EOS_UI_GETTOGGLEFRIENDSBUTTON_API_LATEST;
    assert(fnGetFriendsBtn(ui, &getBtnOpts) == btnOpts.ButtonCombination);

    EOS_UI_AddNotifyDisplaySettingsUpdatedOptions dispOpts{};
    dispOpts.ApiVersion = EOS_UI_ADDNOTIFYDISPLAYSETTINGSUPDATED_API_LATEST;
    EOS_NotificationId dispId1 = fnAddDispNotify(ui, &dispOpts, &st, OnUiDisplayUpdated);
    EOS_NotificationId dispId2 = fnAddDispNotify(ui, &dispOpts, &st, OnUiDisplayCancelled);
    assert(dispId1 != EOS_INVALID_NOTIFICATIONID && dispId2 != EOS_INVALID_NOTIFICATIONID);
    fnRemDispNotify(ui, dispId2); // removed before next tick -> must NOT fire

    // Auth + Connect
    EOS_HAuth auth = fnGetAuth(plat);
    EOS_Auth_LoginOptions loginOpts{};
    loginOpts.ApiVersion = EOS_AUTH_LOGIN_API_LATEST;
    fnAuthLogin(auth, &loginOpts, &st, OnAuthLogin);
    EOS_Auth_LinkAccountOptions linkOpts{};
    linkOpts.ApiVersion = EOS_AUTH_LINKACCOUNT_API_LATEST;
    fnAuthLink(auth, &linkOpts, &st, OnAuthLink);
    EOS_Auth_DeletePersistentAuthOptions delOpts{};
    delOpts.ApiVersion = EOS_AUTH_DELETEPERSISTENTAUTH_API_LATEST;
    fnAuthDel(auth, &delOpts, &st, OnAuthDelete);

    EOS_HConnect connect = fnGetConnect(plat);
    EOS_Connect_Credentials cred{};
    cred.ApiVersion = EOS_CONNECT_CREDENTIALS_API_LATEST;
    cred.Type = EOS_EExternalCredentialType::EOS_ECT_STEAM_SESSION_TICKET;
    cred.Token = "dummy_ticket";
    EOS_Connect_LoginOptions connOpts{};
    connOpts.ApiVersion = EOS_CONNECT_LOGIN_API_LATEST;
    connOpts.Credentials = &cred;
    fnConnectLogin(connect, &connOpts, &st, OnConnectLogin);

    fnTick(plat);
    assert(st.uiInitialCount == 1);
    assert(st.uiCancelledCount == 0);
    assert(st.authLoginOk && st.authLinkOk && st.authDeleteOk && st.connectLoginOk);
    fnRemDispNotify(ui, dispId1);

    // Sessions + Lobby + Metrics
    EOS_HSessions sessions = fnGetSessions(plat);
    EOS_Sessions_AddNotifyLeaveSessionRequestedOptions leaveOpts{};
    leaveOpts.ApiVersion = EOS_SESSIONS_ADDNOTIFYLEAVESESSIONREQUESTED_API_LATEST;
    assert(fnAddLeaveReq(sessions, &leaveOpts, &st, nullptr) == EOS_INVALID_NOTIFICATIONID);
    EOS_NotificationId leaveId = fnAddLeaveReq(sessions, &leaveOpts, &st, OnLeaveRequested);
    assert(leaveId != EOS_INVALID_NOTIFICATIONID);
    EOS_Sessions_RejectInviteOptions rejOpts{};
    rejOpts.ApiVersion = EOS_SESSIONS_REJECTINVITE_API_LATEST;
    rejOpts.LocalUserId = st.puid;
    rejOpts.InviteId = "inv_1";
    fnRejectInv(sessions, &rejOpts, &st, OnRejectInvite);

    EOS_Sessions_CreateSessionModificationOptions smOpts{};
    smOpts.ApiVersion = EOS_SESSIONS_CREATESESSIONMODIFICATION_API_LATEST;
    smOpts.SessionName = "GameSession";
    smOpts.BucketId = "default";
    smOpts.MaxPlayers = 4;
    smOpts.LocalUserId = st.puid;
    EOS_HSessionModification sm = nullptr;
    assert(fnCreateSessMod(sessions, &smOpts, &sm) == EOS_EResult::EOS_Success && sm != nullptr);
    EOS_Sessions_UpdateSessionOptions updOpts{};
    updOpts.ApiVersion = EOS_SESSIONS_UPDATESESSION_API_LATEST;
    updOpts.SessionModificationHandle = sm;
    fnUpdateSess(sessions, &updOpts, &st, OnUpdateSession);
    fnRelSessMod(sm);

    EOS_HLobby lobby = fnGetLobby(plat);
    EOS_Lobby_CreateLobbyOptions lobOpts{};
    lobOpts.ApiVersion = EOS_LOBBY_CREATELOBBY_API_LATEST;
    lobOpts.LocalUserId = st.puid;
    lobOpts.MaxLobbyMembers = 4;
    lobOpts.PermissionLevel = EOS_ELobbyPermissionLevel::EOS_LPL_PUBLICADVERTISED;
    lobOpts.BucketId = "default";
    fnCreateLobby(lobby, &lobOpts, &st, OnCreateLobby);

    EOS_HMetrics metrics = fnGetMetrics(plat);
    EOS_Metrics_BeginPlayerSessionOptions bm{};
    bm.ApiVersion = EOS_METRICS_BEGINPLAYERSESSION_API_LATEST;
    EOS_Metrics_EndPlayerSessionOptions em{};
    em.ApiVersion = EOS_METRICS_ENDPLAYERSESSION_API_LATEST;
    assert(fnBeginMetrics(metrics, &bm) == EOS_EResult::EOS_Success);
    assert(fnEndMetrics(metrics, &em) == EOS_EResult::EOS_Success);

    fnTick(plat);
    assert(st.sessionCreated && st.sessionRejectOk && st.lobbyCreated);
    fnRemLeaveReq(sessions, leaveId);

    fnRelPlat(plat);
    assert(fnShutdown() == EOS_EResult::EOS_Success);
    FreeLibrary(mod);
    CleanupTempDir(dir);
}

} // namespace

int main(int argc, char** argv) {
    const char* dll = (argc > 1) ? argv[1] : "build\\EOSSDK-Win64-Shipping.dll";
    RunTests(dll);
    std::printf("[PASS] test_eos_ue5_session\n");
    return 0;
}
