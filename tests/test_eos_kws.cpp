// Unit tests for ReFix EOS v3 KWS interface (all 11 EOS_KWS_* functions).
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>

#include "eossdk/sdk/eos_sdk.h"
#include "eossdk/sdk/eos_kws.h"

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
    sprintf_s(dir, "%srefix_kws_%lu", tempRoot, GetCurrentProcessId());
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
        "UserName = KwsTester\n"
        "SteamId = 76561198362393833\n"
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

void RunKwsTests(const char* eosDllPath) {
    const std::string dir = SetupTempEosDir(eosDllPath);
    HMODULE mod = LoadLibraryA((dir + "\\EOSSDK-Win64-Shipping.dll").c_str());
    assert(mod != nullptr);

    auto fnInit       = Req<decltype(&EOS_Initialize)>(mod, "EOS_Initialize");
    auto fnShutdown   = Req<decltype(&EOS_Shutdown)>(mod, "EOS_Shutdown");
    auto fnCreatePlat = Req<decltype(&EOS_Platform_Create)>(mod, "EOS_Platform_Create");
    auto fnRelPlat    = Req<decltype(&EOS_Platform_Release)>(mod, "EOS_Platform_Release");
    auto fnTick       = Req<decltype(&EOS_Platform_Tick)>(mod, "EOS_Platform_Tick");
    auto fnGetKws     = Req<decltype(&EOS_Platform_GetKWSInterface)>(mod, "EOS_Platform_GetKWSInterface");

    auto fnQueryAgeGate   = Req<decltype(&EOS_KWS_QueryAgeGate)>(mod, "EOS_KWS_QueryAgeGate");
    auto fnCreateUser     = Req<decltype(&EOS_KWS_CreateUser)>(mod, "EOS_KWS_CreateUser");
    auto fnQueryPerms     = Req<decltype(&EOS_KWS_QueryPermissions)>(mod, "EOS_KWS_QueryPermissions");
    auto fnUpdateEmail    = Req<decltype(&EOS_KWS_UpdateParentEmail)>(mod, "EOS_KWS_UpdateParentEmail");
    auto fnReqPerms       = Req<decltype(&EOS_KWS_RequestPermissions)>(mod, "EOS_KWS_RequestPermissions");
    auto fnGetPermsCount  = Req<decltype(&EOS_KWS_GetPermissionsCount)>(mod, "EOS_KWS_GetPermissionsCount");
    auto fnCopyPermIdx    = Req<decltype(&EOS_KWS_CopyPermissionByIndex)>(mod, "EOS_KWS_CopyPermissionByIndex");
    auto fnRelPermStatus  = Req<decltype(&EOS_KWS_PermissionStatus_Release)>(mod, "EOS_KWS_PermissionStatus_Release");
    auto fnGetPermKey     = Req<decltype(&EOS_KWS_GetPermissionByKey)>(mod, "EOS_KWS_GetPermissionByKey");
    auto fnAddNotify      = Req<decltype(&EOS_KWS_AddNotifyPermissionsUpdateReceived)>(mod, "EOS_KWS_AddNotifyPermissionsUpdateReceived");
    auto fnRemNotify      = Req<decltype(&EOS_KWS_RemoveNotifyPermissionsUpdateReceived)>(mod, "EOS_KWS_RemoveNotifyPermissionsUpdateReceived");

    EOS_InitializeOptions initOpts{};
    initOpts.ApiVersion = EOS_INITIALIZE_API_LATEST;
    initOpts.ProductName = "KwsTestTitle";
    initOpts.ProductVersion = "1.0.0";
    assert(fnInit(&initOpts) == EOS_EResult::EOS_Success);

    EOS_Platform_Options platOpts{};
    platOpts.ApiVersion = EOS_PLATFORM_OPTIONS_API_LATEST;
    platOpts.ProductId = "18e843476bba47f0bd0546453633ee81";
    platOpts.SandboxId = "sandbox_test";
    platOpts.DeploymentId = "deployment_test";
    platOpts.ClientCredentials.ClientId = "client_test";
    platOpts.ClientCredentials.ClientSecret = "secret_test";
    EOS_HPlatform plat = fnCreatePlat(&platOpts);
    assert(plat != nullptr);

    EOS_HKWS kws = fnGetKws(plat);
    assert(kws != nullptr);

    struct AgeGateState {
        bool done = false;
        EOS_EResult result = EOS_EResult::EOS_NotFound;
        std::string country;
        uint32_t ageOfConsent = 0;
    } ageState;
    EOS_KWS_QueryAgeGateOptions ageOpts{ EOS_KWS_QUERYAGEGATE_API_LATEST };
    fnQueryAgeGate(kws, &ageOpts, &ageState, [](const EOS_KWS_QueryAgeGateCallbackInfo* info) {
        auto* s = static_cast<AgeGateState*>(info->ClientData);
        s->done = true;
        s->result = info->ResultCode;
        s->country = info->CountryCode ? info->CountryCode : "";
        s->ageOfConsent = info->AgeOfConsent;
    });
    for (int i = 0; i < 20 && !ageState.done; ++i) fnTick(plat);
    assert(ageState.done);
    assert(ageState.result == EOS_EResult::EOS_Success);
    assert(ageState.country == "US");
    assert(ageState.ageOfConsent == 13);

    struct CreateState {
        bool done = false;
        EOS_EResult result = EOS_EResult::EOS_NotFound;
        EOS_ProductUserId localUser = nullptr;
        std::string kwsUserId;
        EOS_Bool isMinor = EOS_TRUE;
    } createState;
    EOS_KWS_CreateUserOptions cuOpts{};
    cuOpts.ApiVersion = EOS_KWS_CREATEUSER_API_LATEST;
    cuOpts.LocalUserId = nullptr;
    cuOpts.DateOfBirth = "1996-05-10";
    cuOpts.ParentEmail = "";
    fnCreateUser(kws, &cuOpts, &createState, [](const EOS_KWS_CreateUserCallbackInfo* info) {
        auto* s = static_cast<CreateState*>(info->ClientData);
        s->done = true;
        s->result = info->ResultCode;
        s->localUser = info->LocalUserId;
        s->kwsUserId = info->KWSUserId ? info->KWSUserId : "";
        s->isMinor = info->bIsMinor;
    });
    for (int i = 0; i < 20 && !createState.done; ++i) fnTick(plat);
    assert(createState.done);
    assert(createState.result == EOS_EResult::EOS_Success);
    assert(createState.localUser != nullptr);
    assert(!createState.kwsUserId.empty());
    assert(createState.isMinor == EOS_FALSE);

    struct QueryPermState {
        bool done = false;
        EOS_EResult result = EOS_EResult::EOS_NotFound;
        std::string dob;
        EOS_Bool isMinor = EOS_TRUE;
    } qpState;
    EOS_KWS_QueryPermissionsOptions qpOpts{ EOS_KWS_QUERYPERMISSIONS_API_LATEST, createState.localUser };
    fnQueryPerms(kws, &qpOpts, &qpState, [](const EOS_KWS_QueryPermissionsCallbackInfo* info) {
        auto* s = static_cast<QueryPermState*>(info->ClientData);
        s->done = true;
        s->result = info->ResultCode;
        s->dob = info->DateOfBirth ? info->DateOfBirth : "";
        s->isMinor = info->bIsMinor;
    });
    for (int i = 0; i < 20 && !qpState.done; ++i) fnTick(plat);
    assert(qpState.done);
    assert(qpState.result == EOS_EResult::EOS_Success);
    assert(qpState.dob == "1996-05-10");
    assert(qpState.isMinor == EOS_FALSE);

    int notifyCount = 0;
    EOS_KWS_AddNotifyPermissionsUpdateReceivedOptions notifyOpts{ EOS_KWS_ADDNOTIFYPERMISSIONSUPDATERECEIVED_API_LATEST };
    EOS_NotificationId notifyId = fnAddNotify(kws, &notifyOpts, &notifyCount,
        [](const EOS_KWS_PermissionsUpdateReceivedCallbackInfo* info) {
            auto* cnt = static_cast<int*>(info->ClientData);
            if (info->LocalUserId && info->KWSUserId && info->bIsMinor == EOS_FALSE) {
                (*cnt)++;
            }
        });
    assert(notifyId != EOS_INVALID_NOTIFICATIONID);

    struct ReqPermState {
        bool done = false;
        EOS_EResult result = EOS_EResult::EOS_NotFound;
    } rpState;
    const char* keys[2] = { "voice_chat", "text_chat" };
    EOS_KWS_RequestPermissionsOptions rpOpts{};
    rpOpts.ApiVersion = EOS_KWS_REQUESTPERMISSIONS_API_LATEST;
    rpOpts.LocalUserId = createState.localUser;
    rpOpts.PermissionKeyCount = 2;
    rpOpts.PermissionKeys = keys;
    fnReqPerms(kws, &rpOpts, &rpState, [](const EOS_KWS_RequestPermissionsCallbackInfo* info) {
        auto* s = static_cast<ReqPermState*>(info->ClientData);
        s->done = true;
        s->result = info->ResultCode;
    });
    for (int i = 0; i < 20 && (!rpState.done || notifyCount == 0); ++i) fnTick(plat);
    assert(rpState.done && rpState.result == EOS_EResult::EOS_Success);
    assert(notifyCount == 1);

    EOS_KWS_GetPermissionsCountOptions cntOpts{ EOS_KWS_GETPERMISSIONSCOUNT_API_LATEST, createState.localUser };
    assert(fnGetPermsCount(kws, &cntOpts) == 2);

    for (uint32_t idx = 0; idx < 2; ++idx) {
        EOS_KWS_PermissionStatus* permOut = nullptr;
        EOS_KWS_CopyPermissionByIndexOptions cpOpts{ EOS_KWS_COPYPERMISSIONBYINDEX_API_LATEST, createState.localUser, idx };
        assert(fnCopyPermIdx(kws, &cpOpts, &permOut) == EOS_EResult::EOS_Success);
        assert(permOut != nullptr);
        assert(permOut->Name && std::string(permOut->Name) == keys[idx]);
        assert(permOut->Status == EOS_EKWSPermissionStatus::EOS_KPS_GRANTED);
        fnRelPermStatus(permOut);
    }
    EOS_KWS_PermissionStatus* permOob = nullptr;
    EOS_KWS_CopyPermissionByIndexOptions cpOob{ EOS_KWS_COPYPERMISSIONBYINDEX_API_LATEST, createState.localUser, 2 };
    assert(fnCopyPermIdx(kws, &cpOob, &permOob) == EOS_EResult::EOS_NotFound && permOob == nullptr);

    EOS_EKWSPermissionStatus byKeyStatus = EOS_EKWSPermissionStatus::EOS_KPS_REJECTED;
    EOS_KWS_GetPermissionByKeyOptions gkOpts1{ EOS_KWS_GETPERMISSIONBYKEY_API_LATEST, createState.localUser, "voice_chat" };
    assert(fnGetPermKey(kws, &gkOpts1, &byKeyStatus) == EOS_EResult::EOS_Success);
    assert(byKeyStatus == EOS_EKWSPermissionStatus::EOS_KPS_GRANTED);

    byKeyStatus = EOS_EKWSPermissionStatus::EOS_KPS_REJECTED;
    EOS_KWS_GetPermissionByKeyOptions gkOpts2{ EOS_KWS_GETPERMISSIONBYKEY_API_LATEST, createState.localUser, "moderation" };
    assert(fnGetPermKey(kws, &gkOpts2, &byKeyStatus) == EOS_EResult::EOS_Success);
    assert(byKeyStatus == EOS_EKWSPermissionStatus::EOS_KPS_GRANTED);

    struct EmailState {
        bool done = false;
        EOS_EResult result = EOS_EResult::EOS_NotFound;
    } emailState;
    EOS_KWS_UpdateParentEmailOptions upOpts{ EOS_KWS_UPDATEPARENTEMAIL_API_LATEST, createState.localUser, "parent@example.invalid" };
    fnUpdateEmail(kws, &upOpts, &emailState, [](const EOS_KWS_UpdateParentEmailCallbackInfo* info) {
        auto* s = static_cast<EmailState*>(info->ClientData);
        s->done = true;
        s->result = info->ResultCode;
    });
    for (int i = 0; i < 20 && !emailState.done; ++i) fnTick(plat);
    assert(emailState.done && emailState.result == EOS_EResult::EOS_Success);

    fnRemNotify(kws, notifyId);
    fnRelPlat(plat);
    fnShutdown();
    FreeLibrary(mod);
    CleanupTempDir(dir);
}

} // namespace

int main(int argc, char** argv) {
    const char* eosDll = (argc >= 2) ? argv[1] : "build\\EOSSDK-Win64-Shipping.dll";
    RunKwsTests(eosDll);
    std::printf("[PASS] test_eos_kws (all 11 EOS_KWS_* exports verified)\n");
    return 0;
}
