// ReFix EOS v3 - EOS_KWS_* (Kids Web Services / age gate and permissions).
//
// Models a local non-minor adult account (CountryCode = "US", AgeOfConsent = 13,
// bIsMinor = EOS_FALSE) with permissions granted (EOS_KPS_GRANTED), so titles
// checking EOS KWS age gate or voice/chat permissions proceed cleanly offline/LAN.
#include "../core/refix_common.h"
#include "../core/refix_log.h"
#include "../core/eos_ids.h"
#include "../core/eos_identity.h"
#include "../core/eos_dispatch.h"
#include "../eos_module.h"

#include <utility>

using namespace refix;
using KPS = EOS_EKWSPermissionStatus;

namespace {

struct KwsUserRecord {
    std::string KwsUserId;
    std::string DateOfBirth = "1995-01-01";
    std::string ParentEmail;
    EOS_Bool    IsMinor = EOS_FALSE;
    std::vector<std::pair<std::string, KPS>> Permissions;
};

struct KwsPermissionBlock {
    EOS_KWS_PermissionStatus Info{};
    std::string              Name;
};

std::mutex                                          g_kwsMutex;
std::map<std::string, KwsUserRecord>                g_kwsUsers;
std::map<EOS_KWS_PermissionStatus*, KwsPermissionBlock*> g_kwsPermBlocks;

std::string ResolvePuidKey(EOS_ProductUserId userId) {
    if (const char* s = IdRegistry::ToString(userId)) {
        if (*s) return std::string(s);
    }
    return Identity::Get().LocalUser().Puid;
}

KwsUserRecord& EnsureUserRecordLocked(const std::string& puidKey) {
    auto it = g_kwsUsers.find(puidKey);
    if (it == g_kwsUsers.end()) {
        KwsUserRecord rec;
        rec.KwsUserId = "kws_" + puidKey;
        it = g_kwsUsers.emplace(puidKey, std::move(rec)).first;
    }
    return it->second;
}

template <typename CallbackFn, typename MakeInfo>
void PostKwsCompletion(CallbackFn delegate, MakeInfo makeInfo) {
    if (!delegate) return;
    Dispatcher::Get().Post([delegate, makeInfo]() {
        auto info = makeInfo();
        delegate(&info);
    });
}

} // namespace

EOS_DECLARE_FUNC(void) EOS_KWS_QueryAgeGate(
    EOS_HKWS, const EOS_KWS_QueryAgeGateOptions* Options,
    void* ClientData, const EOS_KWS_OnQueryAgeGateCallback CompletionDelegate) {
    const ER result = Options ? ER::EOS_Success : ER::EOS_InvalidParameters;
    RFLOG(User, "EOS_KWS_QueryAgeGate -> %s", result == ER::EOS_Success ? "US/13" : "InvalidParameters");
    PostKwsCompletion(CompletionDelegate, [result, ClientData]() {
        EOS_KWS_QueryAgeGateCallbackInfo info{};
        info.ResultCode   = result;
        info.ClientData   = ClientData;
        info.CountryCode  = "US";
        info.AgeOfConsent = 13;
        return info;
    });
}

EOS_DECLARE_FUNC(void) EOS_KWS_CreateUser(
    EOS_HKWS, const EOS_KWS_CreateUserOptions* Options,
    void* ClientData, const EOS_KWS_OnCreateUserCallback CompletionDelegate) {
    if (!Options) {
        PostKwsCompletion(CompletionDelegate, [ClientData]() {
            EOS_KWS_CreateUserCallbackInfo info{};
            info.ResultCode = ER::EOS_InvalidParameters;
            info.ClientData = ClientData;
            return info;
        });
        return;
    }

    const std::string puidKey = ResolvePuidKey(Options->LocalUserId);
    EOS_ProductUserId resolvedId = IdRegistry::Get().Puid(puidKey);
    std::string kwsUserId;
    EOS_Bool isMinor = EOS_FALSE;

    {
        std::lock_guard<std::mutex> lock(g_kwsMutex);
        KwsUserRecord& rec = EnsureUserRecordLocked(puidKey);
        if (Options->DateOfBirth && *Options->DateOfBirth) {
            rec.DateOfBirth = Options->DateOfBirth;
        }
        if (Options->ParentEmail) {
            rec.ParentEmail = Options->ParentEmail;
        }
        rec.IsMinor = EOS_FALSE;
        kwsUserId = rec.KwsUserId;
        isMinor = rec.IsMinor;
    }

    RFLOG(User, "EOS_KWS_CreateUser: puid=%s kwsId=%s", puidKey.c_str(), kwsUserId.c_str());
    PostKwsCompletion(CompletionDelegate, [ClientData, resolvedId, kwsUserId, isMinor]() {
        EOS_KWS_CreateUserCallbackInfo info{};
        info.ResultCode  = ER::EOS_Success;
        info.ClientData  = ClientData;
        info.LocalUserId = resolvedId;
        info.KWSUserId   = kwsUserId.c_str();
        info.bIsMinor    = isMinor;
        return info;
    });
}

EOS_DECLARE_FUNC(void) EOS_KWS_QueryPermissions(
    EOS_HKWS, const EOS_KWS_QueryPermissionsOptions* Options,
    void* ClientData, const EOS_KWS_OnQueryPermissionsCallback CompletionDelegate) {
    if (!Options) {
        PostKwsCompletion(CompletionDelegate, [ClientData]() {
            EOS_KWS_QueryPermissionsCallbackInfo info{};
            info.ResultCode = ER::EOS_InvalidParameters;
            info.ClientData = ClientData;
            return info;
        });
        return;
    }

    const std::string puidKey = ResolvePuidKey(Options->LocalUserId);
    EOS_ProductUserId resolvedId = IdRegistry::Get().Puid(puidKey);
    std::string kwsUserId, dob, parentEmail;
    EOS_Bool isMinor = EOS_FALSE;

    {
        std::lock_guard<std::mutex> lock(g_kwsMutex);
        const KwsUserRecord& rec = EnsureUserRecordLocked(puidKey);
        kwsUserId   = rec.KwsUserId;
        dob         = rec.DateOfBirth;
        parentEmail = rec.ParentEmail;
        isMinor     = rec.IsMinor;
    }

    PostKwsCompletion(CompletionDelegate, [ClientData, resolvedId, kwsUserId, dob, isMinor, parentEmail]() {
        EOS_KWS_QueryPermissionsCallbackInfo info{};
        info.ResultCode  = ER::EOS_Success;
        info.ClientData  = ClientData;
        info.LocalUserId = resolvedId;
        info.KWSUserId   = kwsUserId.c_str();
        info.DateOfBirth = dob.c_str();
        info.bIsMinor    = isMinor;
        info.ParentEmail = parentEmail.c_str();
        return info;
    });
}

EOS_DECLARE_FUNC(void) EOS_KWS_UpdateParentEmail(
    EOS_HKWS, const EOS_KWS_UpdateParentEmailOptions* Options,
    void* ClientData, const EOS_KWS_OnUpdateParentEmailCallback CompletionDelegate) {
    if (!Options) {
        PostKwsCompletion(CompletionDelegate, [ClientData]() {
            EOS_KWS_UpdateParentEmailCallbackInfo info{};
            info.ResultCode = ER::EOS_InvalidParameters;
            info.ClientData = ClientData;
            return info;
        });
        return;
    }

    const std::string puidKey = ResolvePuidKey(Options->LocalUserId);
    EOS_ProductUserId resolvedId = IdRegistry::Get().Puid(puidKey);

    {
        std::lock_guard<std::mutex> lock(g_kwsMutex);
        KwsUserRecord& rec = EnsureUserRecordLocked(puidKey);
        if (Options->ParentEmail) rec.ParentEmail = Options->ParentEmail;
    }

    PostKwsCompletion(CompletionDelegate, [ClientData, resolvedId]() {
        EOS_KWS_UpdateParentEmailCallbackInfo info{};
        info.ResultCode  = ER::EOS_Success;
        info.ClientData  = ClientData;
        info.LocalUserId = resolvedId;
        return info;
    });
}

EOS_DECLARE_FUNC(void) EOS_KWS_RequestPermissions(
    EOS_HKWS, const EOS_KWS_RequestPermissionsOptions* Options,
    void* ClientData, const EOS_KWS_OnRequestPermissionsCallback CompletionDelegate) {
    if (!Options || Options->PermissionKeyCount > EOS_KWS_MAX_PERMISSIONS ||
        (Options->PermissionKeyCount > 0 && !Options->PermissionKeys)) {
        PostKwsCompletion(CompletionDelegate, [ClientData]() {
            EOS_KWS_RequestPermissionsCallbackInfo info{};
            info.ResultCode = ER::EOS_InvalidParameters;
            info.ClientData = ClientData;
            return info;
        });
        return;
    }

    const std::string puidKey = ResolvePuidKey(Options->LocalUserId);
    EOS_ProductUserId resolvedId = IdRegistry::Get().Puid(puidKey);
    std::string kwsUserId, dob, parentEmail;
    EOS_Bool isMinor = EOS_FALSE;

    {
        std::lock_guard<std::mutex> lock(g_kwsMutex);
        KwsUserRecord& rec = EnsureUserRecordLocked(puidKey);
        for (uint32_t i = 0; i < Options->PermissionKeyCount; ++i) {
            const char* key = Options->PermissionKeys[i];
            if (!key || !*key) continue;
            bool updated = false;
            for (auto& kv : rec.Permissions) {
                if (kv.first == key) {
                    kv.second = KPS::EOS_KPS_GRANTED;
                    updated = true;
                    break;
                }
            }
            if (!updated) {
                rec.Permissions.emplace_back(std::string(key), KPS::EOS_KPS_GRANTED);
            }
        }
        kwsUserId   = rec.KwsUserId;
        dob         = rec.DateOfBirth;
        parentEmail = rec.ParentEmail;
        isMinor     = rec.IsMinor;
    }

    PostKwsCompletion(CompletionDelegate, [ClientData, resolvedId]() {
        EOS_KWS_RequestPermissionsCallbackInfo info{};
        info.ResultCode  = ER::EOS_Success;
        info.ClientData  = ClientData;
        info.LocalUserId = resolvedId;
        return info;
    });

    Dispatcher::Get().Broadcast<EOS_KWS_PermissionsUpdateReceivedCallbackInfo>(
        NotifyKind::KwsPermissionsUpdateReceived,
        [resolvedId, kwsUserId, dob, isMinor, parentEmail](void* notifyClientData) {
            EOS_KWS_PermissionsUpdateReceivedCallbackInfo info{};
            info.ClientData  = notifyClientData;
            info.LocalUserId = resolvedId;
            info.KWSUserId   = kwsUserId.c_str();
            info.DateOfBirth = dob.c_str();
            info.bIsMinor    = isMinor;
            info.ParentEmail = parentEmail.c_str();
            return info;
        });
}

EOS_DECLARE_FUNC(int32_t) EOS_KWS_GetPermissionsCount(
    EOS_HKWS, const EOS_KWS_GetPermissionsCountOptions* Options) {
    if (!Options) return 0;
    const std::string puidKey = ResolvePuidKey(Options->LocalUserId);
    std::lock_guard<std::mutex> lock(g_kwsMutex);
    const KwsUserRecord& rec = EnsureUserRecordLocked(puidKey);
    return (int32_t)rec.Permissions.size();
}

EOS_DECLARE_FUNC(EOS_EResult) EOS_KWS_CopyPermissionByIndex(
    EOS_HKWS, const EOS_KWS_CopyPermissionByIndexOptions* Options,
    EOS_KWS_PermissionStatus** OutPermission) {
    if (OutPermission) *OutPermission = nullptr;
    if (!Options || !OutPermission) return ER::EOS_InvalidParameters;

    const std::string puidKey = ResolvePuidKey(Options->LocalUserId);
    std::lock_guard<std::mutex> lock(g_kwsMutex);
    const KwsUserRecord& rec = EnsureUserRecordLocked(puidKey);
    if (Options->Index >= rec.Permissions.size()) return ER::EOS_NotFound;

    const auto& perm = rec.Permissions[Options->Index];
    auto* block = new KwsPermissionBlock();
    block->Name = perm.first;
    block->Info.ApiVersion = EOS_KWS_PERMISSIONSTATUS_API_LATEST;
    block->Info.Name       = block->Name.c_str();
    block->Info.Status     = perm.second;
    g_kwsPermBlocks[&block->Info] = block;
    *OutPermission = &block->Info;
    return ER::EOS_Success;
}

EOS_DECLARE_FUNC(void) EOS_KWS_PermissionStatus_Release(EOS_KWS_PermissionStatus* PermissionStatus) {
    if (!PermissionStatus) return;
    std::lock_guard<std::mutex> lock(g_kwsMutex);
    auto it = g_kwsPermBlocks.find(PermissionStatus);
    if (it != g_kwsPermBlocks.end()) {
        delete it->second;
        g_kwsPermBlocks.erase(it);
    }
}

EOS_DECLARE_FUNC(EOS_EResult) EOS_KWS_GetPermissionByKey(
    EOS_HKWS, const EOS_KWS_GetPermissionByKeyOptions* Options,
    EOS_EKWSPermissionStatus* OutPermission) {
    if (!Options || !Options->Key || !Options->Key[0] || !OutPermission) {
        return ER::EOS_InvalidParameters;
    }
    const std::string puidKey = ResolvePuidKey(Options->LocalUserId);
    std::lock_guard<std::mutex> lock(g_kwsMutex);
    const KwsUserRecord& rec = EnsureUserRecordLocked(puidKey);
    for (const auto& kv : rec.Permissions) {
        if (kv.first == Options->Key) {
            *OutPermission = kv.second;
            return ER::EOS_Success;
        }
    }
    // Non-minor adult default: any queried permission not explicitly set defaults to granted.
    *OutPermission = KPS::EOS_KPS_GRANTED;
    return ER::EOS_Success;
}

EOS_DECLARE_FUNC(EOS_NotificationId) EOS_KWS_AddNotifyPermissionsUpdateReceived(
    EOS_HKWS, const EOS_KWS_AddNotifyPermissionsUpdateReceivedOptions*,
    void* ClientData, const EOS_KWS_OnPermissionsUpdateReceivedCallback NotificationFn) {
    if (!NotificationFn) return EOS_INVALID_NOTIFICATIONID;
    return Dispatcher::Get().Register(NotifyKind::KwsPermissionsUpdateReceived, (void*)NotificationFn, ClientData);
}

EOS_DECLARE_FUNC(void) EOS_KWS_RemoveNotifyPermissionsUpdateReceived(
    EOS_HKWS, EOS_NotificationId InId) {
    Dispatcher::Get().Unregister(InId);
}

namespace refix {

void RegisterKwsApi(Registrar& reg) {
    REFIX_BIND(reg, EOS_KWS_QueryAgeGate);
    REFIX_BIND(reg, EOS_KWS_CreateUser);
    REFIX_BIND(reg, EOS_KWS_QueryPermissions);
    REFIX_BIND(reg, EOS_KWS_UpdateParentEmail);
    REFIX_BIND(reg, EOS_KWS_RequestPermissions);
    REFIX_BIND(reg, EOS_KWS_GetPermissionsCount);
    REFIX_BIND(reg, EOS_KWS_CopyPermissionByIndex);
    REFIX_BIND(reg, EOS_KWS_PermissionStatus_Release);
    REFIX_BIND(reg, EOS_KWS_GetPermissionByKey);
    REFIX_BIND(reg, EOS_KWS_AddNotifyPermissionsUpdateReceived);
    REFIX_BIND(reg, EOS_KWS_RemoveNotifyPermissionsUpdateReceived);
}

} // namespace refix
