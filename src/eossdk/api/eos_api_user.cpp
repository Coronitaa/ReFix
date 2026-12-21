// ReFix EOS v3 - EOS_Auth_*, EOS_UserInfo_*, EOS_Friends_*, EOS_Presence_*.
//
// These interfaces describe *people*. Without an Epic account service behind us
// the honest answer to most Epic-account questions is "there is no such
// account", and saying so plainly is what keeps a title on the Connect path it
// can actually complete. Presence, by contrast, is fully modelled: Redpoint
// carries its "join this session" payload in the presence join info, so it has
// to round-trip exactly.
#include "../core/refix_common.h"
#include "../sdk/eos_auth.h"
#include "../sdk/eos_sanctions.h"
#include "../core/refix_log.h"
#include "../core/eos_handles.h"
#include "../core/eos_platform.h"
#include "../core/eos_ids.h"
#include "../core/eos_identity.h"
#include "../core/eos_dispatch.h"
#include "../eos_module.h"
#include "../net/steam_backend.h"
#include "../core/refix_config.h"
#include "../core/eos_jwt.h"

using namespace refix;

namespace {

// The friends a title can see are the player's Steam friends. Each one is named
// by the EpicAccountId *they* would derive for themselves, so the id a title
// stores here is the same id that comes back from the network when that friend
// actually shows up in a lobby.
struct FriendEntry {
    uint64_t          SteamId = 0;
    std::string       Name;
    std::string       Eaid;
    std::string       Puid;
};

std::mutex                g_friendsMutex;
std::vector<FriendEntry>  g_friends;

void RefreshFriends() {
    std::vector<FriendEntry> list;
    for (const auto& f : SteamBackend::Get().Friends()) {
        FriendEntry e;
        e.SteamId = f.SteamId;
        // Steam has not necessarily cached this person's persona name yet (it
        // has been asked for, and a later refresh will have it). Until then the
        // title still needs something to draw, or the friends list is a column
        // of blank rows.
        e.Name = f.PersonaName;
        if (e.Name.empty())
            e.Name = "Steam user " + std::to_string(f.SteamId & 0xFFFFFFFFull);
        const std::string external = std::to_string(f.SteamId);
        const UserRecord& peer =
            Identity::Get().RememberExternalAccount(external, EAT::EOS_EAT_STEAM, e.Name);
        e.Eaid = peer.Eaid;
        e.Puid = peer.Puid;
        IdRegistry::Get().Eaid(e.Eaid);
        IdRegistry::Get().Puid(e.Puid);
        list.push_back(std::move(e));
    }
    std::lock_guard<std::mutex> lock(g_friendsMutex);
    g_friends.swap(list);
}

const FriendEntry* FindFriendByEaid(EOS_EpicAccountId id) {
    const char* text = IdRegistry::ToString(id);
    if (!text) return nullptr;
    std::lock_guard<std::mutex> lock(g_friendsMutex);
    for (const auto& f : g_friends) if (f.Eaid == text) return &f;
    return nullptr;
}

} // namespace

// ===========================================================================
// Auth - Epic accounts
// ===========================================================================
namespace {
std::atomic<bool> g_authLoggedIn{ false };
} // namespace

EOS_DECLARE_FUNC(void) EOS_Auth_Login(EOS_HAuth Handle, const EOS_Auth_LoginOptions* Options, void* ClientData, const EOS_Auth_OnLoginCallback CompletionDelegate) {
    if (!Options) {
        if (!CompletionDelegate) return;
        Dispatcher::Get().Post([CompletionDelegate, ClientData]() {
            EOS_Auth_LoginCallbackInfo info{};
            info.ResultCode = ER::EOS_InvalidParameters;
            info.ClientData = ClientData;
            CompletionDelegate(&info);
        });
        return;
    }
    RFLOG(Auth, "EOS_Auth_Login: emulating local offline Epic Account login -> EOS_Success");
    EOS_EpicAccountId local = Identity::Get().LocalEaid();
    const bool wasLoggedIn = g_authLoggedIn.exchange(true);
    if (CompletionDelegate) {
        Dispatcher::Get().Post([CompletionDelegate, ClientData, local]() {
            EOS_Auth_LoginCallbackInfo info{};
            info.ResultCode        = ER::EOS_Success;
            info.ClientData        = ClientData;
            info.LocalUserId       = local;
            info.SelectedAccountId = local;
            CompletionDelegate(&info);
        });
    }
    if (!wasLoggedIn) {
        Dispatcher::Get().Broadcast<EOS_Auth_LoginStatusChangedCallbackInfo>(
            NotifyKind::AuthLoginStatusChanged,
            [local](void* clientData) {
                EOS_Auth_LoginStatusChangedCallbackInfo info{};
                info.ClientData    = clientData;
                info.LocalUserId   = local;
                info.PrevStatus    = ELS::EOS_LS_NotLoggedIn;
                info.CurrentStatus = ELS::EOS_LS_LoggedIn;
                return info;
            });
    }
}

EOS_DECLARE_FUNC(void) EOS_Auth_LinkAccount(EOS_HAuth Handle, const EOS_Auth_LinkAccountOptions* Options, void* ClientData, const EOS_Auth_OnLinkAccountCallback CompletionDelegate) {
    (void)Options;
    EOS_EpicAccountId local = Identity::Get().LocalEaid();
    const bool wasLoggedIn = g_authLoggedIn.exchange(true);
    if (CompletionDelegate) {
        Dispatcher::Get().Post([CompletionDelegate, ClientData, local]() {
            EOS_Auth_LinkAccountCallbackInfo info{};
            info.ResultCode        = ER::EOS_Success;
            info.ClientData        = ClientData;
            info.LocalUserId       = local;
            info.SelectedAccountId = local;
            CompletionDelegate(&info);
        });
    }
    if (!wasLoggedIn) {
        Dispatcher::Get().Broadcast<EOS_Auth_LoginStatusChangedCallbackInfo>(
            NotifyKind::AuthLoginStatusChanged,
            [local](void* clientData) {
                EOS_Auth_LoginStatusChangedCallbackInfo info{};
                info.ClientData    = clientData;
                info.LocalUserId   = local;
                info.PrevStatus    = ELS::EOS_LS_NotLoggedIn;
                info.CurrentStatus = ELS::EOS_LS_LoggedIn;
                return info;
            });
    }
}

EOS_DECLARE_FUNC(void) EOS_Auth_DeletePersistentAuth(EOS_HAuth Handle, const EOS_Auth_DeletePersistentAuthOptions* Options, void* ClientData, const EOS_Auth_OnDeletePersistentAuthCallback CompletionDelegate) {
    (void)Options;
    if (!CompletionDelegate) return;
    Dispatcher::Get().Post([CompletionDelegate, ClientData]() {
        EOS_Auth_DeletePersistentAuthCallbackInfo info{};
        info.ResultCode = ER::EOS_Success;
        info.ClientData = ClientData;
        CompletionDelegate(&info);
    });
}

EOS_DECLARE_FUNC(void) EOS_Auth_Logout(EOS_HAuth Handle, const EOS_Auth_LogoutOptions* Options, void* ClientData, const EOS_Auth_OnLogoutCallback CompletionDelegate) {
    EOS_EpicAccountId local = Options ? Options->LocalUserId : nullptr;
    const bool wasLoggedIn = g_authLoggedIn.exchange(false);
    if (CompletionDelegate) {
        Dispatcher::Get().Post([CompletionDelegate, ClientData, local]() {
            EOS_Auth_LogoutCallbackInfo info{};
            info.ResultCode  = ER::EOS_Success;
            info.ClientData  = ClientData;
            info.LocalUserId = local;
            CompletionDelegate(&info);
        });
    }
    if (wasLoggedIn) {
        EOS_EpicAccountId notifyId = local ? local : Identity::Get().LocalEaid();
        Dispatcher::Get().Broadcast<EOS_Auth_LoginStatusChangedCallbackInfo>(
            NotifyKind::AuthLoginStatusChanged,
            [notifyId](void* clientData) {
                EOS_Auth_LoginStatusChangedCallbackInfo info{};
                info.ClientData    = clientData;
                info.LocalUserId   = notifyId;
                info.PrevStatus    = ELS::EOS_LS_LoggedIn;
                info.CurrentStatus = ELS::EOS_LS_NotLoggedIn;
                return info;
            });
    }
}

EOS_DECLARE_FUNC(int32_t) EOS_Auth_GetLoggedInAccountsCount(EOS_HAuth Handle) {
    return Identity::Get().HasLocalUser() || Identity::Get().LocalEaid() != nullptr ? 1 : 0;
}

EOS_DECLARE_FUNC(EOS_EpicAccountId) EOS_Auth_GetLoggedInAccountByIndex(EOS_HAuth Handle, int32_t Index) {
    if (Index == 0) return Identity::Get().LocalEaid();
    return nullptr;
}

EOS_DECLARE_FUNC(EOS_ELoginStatus) EOS_Auth_GetLoginStatus(EOS_HAuth Handle, EOS_EpicAccountId LocalUserId) {
    // A null id is never logged in: titles probe with their still empty user id to decide whether to log in.
    if (!LocalUserId || !g_authLoggedIn.load()) return ELS::EOS_LS_NotLoggedIn;
    return LocalUserId == Identity::Get().LocalEaid() ? ELS::EOS_LS_LoggedIn : ELS::EOS_LS_NotLoggedIn;
}

EOS_DECLARE_FUNC(EOS_EResult) EOS_Auth_GetSelectedAccountId(EOS_HAuth Handle, const EOS_EpicAccountId LocalUserId, EOS_EpicAccountId* OutSelectedAccountId) {
    if (!OutSelectedAccountId) return ER::EOS_InvalidParameters;
    *OutSelectedAccountId = Identity::Get().LocalEaid();
    return ER::EOS_Success;
}

namespace {
struct AuthTokenBlock {
    EOS_Auth_Token Info;
    std::string App;
    std::string ClientId;
    std::string AccessToken;
    std::string ExpiresAt;
    std::string RefreshToken;
    std::string RefreshExpiresAt;
};
std::mutex g_authTokenMutex;
std::map<EOS_Auth_Token*, AuthTokenBlock*> g_authTokenBlocks;

struct IdTokenBlock {
    EOS_Auth_IdToken Info;
    std::string Jwt;
};
std::mutex g_idTokenMutex;
std::map<EOS_Auth_IdToken*, IdTokenBlock*> g_idTokenBlocks;
} // namespace

EOS_DECLARE_FUNC(EOS_EResult) EOS_Auth_CopyUserAuthToken(EOS_HAuth Handle, const EOS_Auth_CopyUserAuthTokenOptions* Options, EOS_EpicAccountId LocalUserId, EOS_Auth_Token** OutUserAuthToken) {
    if (!Options || !OutUserAuthToken) return ER::EOS_InvalidParameters;
    *OutUserAuthToken = nullptr;

    EOS_EpicAccountId localId = Identity::Get().LocalEaid();
    if (LocalUserId && LocalUserId != localId) {
        return ER::EOS_NotFound;
    }

    auto* block = new AuthTokenBlock();
    block->App = "ReFix";
    block->ClientId = "refix_local_client";
    block->AccessToken = "refix_offline_eas_access_token";
    block->ExpiresAt = "2099-01-01T00:00:00.000Z";
    block->RefreshToken = "refix_offline_eas_refresh_token";
    block->RefreshExpiresAt = "2099-01-01T00:00:00.000Z";

    std::memset(&block->Info, 0, sizeof(block->Info));
    block->Info.ApiVersion = EOS_AUTH_TOKEN_API_LATEST;
    block->Info.App = block->App.c_str();
    block->Info.ClientId = block->ClientId.c_str();
    block->Info.AccountId = localId;
    block->Info.AccessToken = block->AccessToken.c_str();
    block->Info.ExpiresIn = 86400.0 * 365.0;
    block->Info.ExpiresAt = block->ExpiresAt.c_str();
    block->Info.AuthType = EOS_EAuthTokenType::EOS_ATT_User;
    block->Info.RefreshToken = block->RefreshToken.c_str();
    block->Info.RefreshExpiresIn = 86400.0 * 365.0;
    block->Info.RefreshExpiresAt = block->RefreshExpiresAt.c_str();

    {
        std::lock_guard<std::mutex> lock(g_authTokenMutex);
        g_authTokenBlocks[&block->Info] = block;
    }
    *OutUserAuthToken = &block->Info;
    RFLOG(Auth, "EOS_Auth_CopyUserAuthToken -> synthetic offline token");
    return ER::EOS_Success;
}

EOS_DECLARE_FUNC(void) EOS_Auth_Token_Release(EOS_Auth_Token* AuthToken) {
    if (!AuthToken) return;
    AuthTokenBlock* block = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_authTokenMutex);
        auto it = g_authTokenBlocks.find(AuthToken);
        if (it == g_authTokenBlocks.end()) return;
        block = it->second;
        g_authTokenBlocks.erase(it);
    }
    delete block;
}

EOS_DECLARE_FUNC(EOS_EResult) EOS_Auth_CopyIdToken(EOS_HAuth Handle, const EOS_Auth_CopyIdTokenOptions* Options, EOS_Auth_IdToken** OutIdToken) {
    if (!Options || !OutIdToken) return ER::EOS_InvalidParameters;
    *OutIdToken = nullptr;

    EOS_EpicAccountId localId = Identity::Get().LocalEaid();
    if (Options->AccountId && Options->AccountId != localId) {
        return ER::EOS_NotFound;
    }

    auto* block = new IdTokenBlock();
    {
        // Same shape as a real Epic account ID token, so a title that decodes
        // the payload finds the subject and expiry it expects.
        PlatformImpl* platform = CurrentPlatform();
        const UserRecord& user = Identity::Get().LocalUser();
        jwt::Claims c;
        c.Issuer       = "https://api.epicgames.dev/epic/oauth/v1";
        c.Subject      = IdRegistry::ToString(localId) ? IdRegistry::ToString(localId) : user.Eaid;
        c.Audience     = platform ? platform->ClientId : std::string();
        c.ProductId    = platform ? platform->ProductId : std::string();
        c.SandboxId    = platform ? platform->SandboxId : std::string();
        c.DeploymentId = platform ? platform->DeploymentId : std::string();
        c.HasAccount   = user.External.Valid;
        if (c.HasAccount) {
            c.AccountType = jwt::ExternalAccountTypeClaim(user.External.Type);
            c.AccountId   = user.External.AccountId;
        }
        c.IssuedAt  = UnixSeconds();
        c.ExpiresAt = c.IssuedAt + 365LL * 24 * 3600;
        block->Jwt = jwt::Build(c);
    }
    std::memset(&block->Info, 0, sizeof(block->Info));
    block->Info.ApiVersion = EOS_AUTH_IDTOKEN_API_LATEST;
    block->Info.AccountId = localId;
    block->Info.JsonWebToken = block->Jwt.c_str();

    {
        std::lock_guard<std::mutex> lock(g_idTokenMutex);
        g_idTokenBlocks[&block->Info] = block;
    }
    *OutIdToken = &block->Info;
    RFLOG(Auth, "EOS_Auth_CopyIdToken -> synthetic offline JWT");
    return ER::EOS_Success;
}

EOS_DECLARE_FUNC(void) EOS_Auth_IdToken_Release(EOS_Auth_IdToken* IdToken) {
    if (!IdToken) return;
    IdTokenBlock* block = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_idTokenMutex);
        auto it = g_idTokenBlocks.find(IdToken);
        if (it == g_idTokenBlocks.end()) return;
        block = it->second;
        g_idTokenBlocks.erase(it);
    }
    delete block;
}

EOS_DECLARE_FUNC(void) EOS_Auth_VerifyUserAuth(EOS_HAuth Handle, const EOS_Auth_VerifyUserAuthOptions* Options, void* ClientData, const EOS_Auth_OnVerifyUserAuthCallback CompletionDelegate) {
    if (!CompletionDelegate) return;
    Dispatcher::Get().Post([CompletionDelegate, ClientData]() {
        EOS_Auth_VerifyUserAuthCallbackInfo info{};
        info.ResultCode = ER::EOS_Success;
        info.ClientData = ClientData;
        CompletionDelegate(&info);
    });
}

EOS_DECLARE_FUNC(EOS_NotificationId) EOS_Auth_AddNotifyLoginStatusChanged(EOS_HAuth Handle, const EOS_Auth_AddNotifyLoginStatusChangedOptions* Options, void* ClientData, const EOS_Auth_OnLoginStatusChangedCallback Notification) {
    if (!Notification) return EOS_INVALID_NOTIFICATIONID;
    return Dispatcher::Get().Register(NotifyKind::AuthLoginStatusChanged, (void*)Notification, ClientData);
}
EOS_DECLARE_FUNC(void) EOS_Auth_RemoveNotifyLoginStatusChanged(EOS_HAuth Handle, EOS_NotificationId InId) {
    Dispatcher::Get().Unregister(InId);
}

// ===========================================================================
// UserInfo
// ===========================================================================
EOS_DECLARE_FUNC(void) EOS_UserInfo_QueryUserInfo(EOS_HUserInfo Handle, const EOS_UserInfo_QueryUserInfoOptions* Options, void* ClientData, const EOS_UserInfo_OnQueryUserInfoCallback CompletionDelegate) {
    RefreshFriends();
    if (!CompletionDelegate) return;
    EOS_EpicAccountId local  = Options ? Options->LocalUserId  : nullptr;
    EOS_EpicAccountId target = Options ? Options->TargetUserId : nullptr;
    const bool known = target && (FindFriendByEaid(target) != nullptr ||
                                  target == Identity::Get().LocalEaid());
    Dispatcher::Get().Post([CompletionDelegate, ClientData, local, target, known]() {
        EOS_UserInfo_QueryUserInfoCallbackInfo info{};
        info.ResultCode   = known ? ER::EOS_Success : ER::EOS_NotFound;
        info.ClientData   = ClientData;
        info.LocalUserId  = local;
        info.TargetUserId = target;
        CompletionDelegate(&info);
    });
}

namespace {
// EOS_UserInfo owns its strings; keep them alive until the matching Release.
struct UserInfoBlock {
    EOS_UserInfo Info;
    std::string  DisplayName;
    std::string  Nickname;
    std::string  Country;
    std::string  Language;
};
std::mutex                                g_userInfoMutex;
std::map<EOS_UserInfo*, UserInfoBlock*>   g_userInfoBlocks;
} // namespace

EOS_DECLARE_FUNC(EOS_EResult) EOS_UserInfo_CopyUserInfo(EOS_HUserInfo Handle, const EOS_UserInfo_CopyUserInfoOptions* Options, EOS_UserInfo** OutUserInfo) {
    if (!Options || !OutUserInfo) return ER::EOS_InvalidParameters;
    *OutUserInfo = nullptr;

    std::string name;
    if (Options->TargetUserId == Identity::Get().LocalEaid()) {
        name = Identity::Get().LocalUser().DisplayName;
    } else if (const FriendEntry* f = FindFriendByEaid(Options->TargetUserId)) {
        name = f->Name;
    } else {
        return ER::EOS_NotFound;
    }

    auto* block = new UserInfoBlock();
    block->DisplayName = name;
    block->Nickname    = name;
    block->Language    = "en";
    std::memset(&block->Info, 0, sizeof(block->Info));
    block->Info.ApiVersion  = EOS_USERINFO_COPYUSERINFO_API_LATEST;
    block->Info.UserId      = Options->TargetUserId;
    block->Info.DisplayName = block->DisplayName.c_str();
    // Titles read whichever of these three they trust; leaving the sanitized
    // name null is what turns a friends list into a column of blank rows.
    block->Info.DisplayNameSanitized = block->DisplayName.c_str();
    block->Info.Nickname             = block->Nickname.c_str();
    block->Info.PreferredLanguage    = block->Language.c_str();
    RFLOG(Auth, "EOS_UserInfo_CopyUserInfo -> '%s'", block->DisplayName.c_str());
    {
        std::lock_guard<std::mutex> lock(g_userInfoMutex);
        g_userInfoBlocks[&block->Info] = block;
    }
    *OutUserInfo = &block->Info;
    return ER::EOS_Success;
}

EOS_DECLARE_FUNC(void) EOS_UserInfo_Release(EOS_UserInfo* UserInfo) {
    if (!UserInfo) return;
    UserInfoBlock* block = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_userInfoMutex);
        auto it = g_userInfoBlocks.find(UserInfo);
        if (it == g_userInfoBlocks.end()) return;
        block = it->second;
        g_userInfoBlocks.erase(it);
    }
    delete block;
}

namespace {
struct BestDisplayNameBlock {
    EOS_UserInfo_BestDisplayName Info;
    std::string DisplayName;
    std::string Nickname;
};
std::mutex                                             g_bestDisplayNameMutex;
std::map<EOS_UserInfo_BestDisplayName*, BestDisplayNameBlock*> g_bestDisplayNameBlocks;
} // namespace

EOS_DECLARE_FUNC(EOS_EResult) EOS_UserInfo_CopyBestDisplayName(EOS_HUserInfo Handle, const EOS_UserInfo_CopyBestDisplayNameOptions* Options, EOS_UserInfo_BestDisplayName** OutBestDisplayName) {
    if (!Options || !OutBestDisplayName) return ER::EOS_InvalidParameters;
    *OutBestDisplayName = nullptr;

    std::string name;
    if (Options->TargetUserId == Identity::Get().LocalEaid()) {
        name = Identity::Get().LocalUser().DisplayName;
    } else if (const FriendEntry* f = FindFriendByEaid(Options->TargetUserId)) {
        name = f->Name;
    } else {
        name = Identity::Get().LocalUser().DisplayName;
    }
    if (name.empty()) name = "Player";

    auto* block = new BestDisplayNameBlock();
    block->DisplayName = name;
    block->Nickname    = name;
    std::memset(&block->Info, 0, sizeof(block->Info));
    block->Info.ApiVersion           = EOS_USERINFO_BESTDISPLAYNAME_API_LATEST;
    block->Info.UserId               = Options->TargetUserId;
    block->Info.DisplayName          = block->DisplayName.c_str();
    block->Info.DisplayNameSanitized = block->DisplayName.c_str();
    block->Info.Nickname             = block->Nickname.c_str();
    block->Info.PlatformType         = EOS_OPT_Epic;

    RFLOG(Auth, "EOS_UserInfo_CopyBestDisplayName -> '%s'", block->DisplayName.c_str());
    {
        std::lock_guard<std::mutex> lock(g_bestDisplayNameMutex);
        g_bestDisplayNameBlocks[&block->Info] = block;
    }
    *OutBestDisplayName = &block->Info;
    return ER::EOS_Success;
}

EOS_DECLARE_FUNC(EOS_EResult) EOS_UserInfo_CopyBestDisplayNameWithPlatform(EOS_HUserInfo Handle, const EOS_UserInfo_CopyBestDisplayNameWithPlatformOptions* Options, EOS_UserInfo_BestDisplayName** OutBestDisplayName) {
    if (!Options || !OutBestDisplayName) return ER::EOS_InvalidParameters;
    *OutBestDisplayName = nullptr;

    std::string name;
    if (Options->TargetUserId == Identity::Get().LocalEaid()) {
        name = Identity::Get().LocalUser().DisplayName;
    } else if (const FriendEntry* f = FindFriendByEaid(Options->TargetUserId)) {
        name = f->Name;
    } else {
        name = Identity::Get().LocalUser().DisplayName;
    }
    if (name.empty()) name = "Player";

    auto* block = new BestDisplayNameBlock();
    block->DisplayName = name;
    block->Nickname    = name;
    std::memset(&block->Info, 0, sizeof(block->Info));
    block->Info.ApiVersion           = EOS_USERINFO_BESTDISPLAYNAME_API_LATEST;
    block->Info.UserId               = Options->TargetUserId;
    block->Info.DisplayName          = block->DisplayName.c_str();
    block->Info.DisplayNameSanitized = block->DisplayName.c_str();
    block->Info.Nickname             = block->Nickname.c_str();
    block->Info.PlatformType         = Options->TargetPlatformType;

    RFLOG(Auth, "EOS_UserInfo_CopyBestDisplayNameWithPlatform -> '%s'", block->DisplayName.c_str());
    {
        std::lock_guard<std::mutex> lock(g_bestDisplayNameMutex);
        g_bestDisplayNameBlocks[&block->Info] = block;
    }
    *OutBestDisplayName = &block->Info;
    return ER::EOS_Success;
}

EOS_DECLARE_FUNC(void) EOS_UserInfo_BestDisplayName_Release(EOS_UserInfo_BestDisplayName* BestDisplayName) {
    if (!BestDisplayName) return;
    BestDisplayNameBlock* block = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_bestDisplayNameMutex);
        auto it = g_bestDisplayNameBlocks.find(BestDisplayName);
        if (it == g_bestDisplayNameBlocks.end()) return;
        block = it->second;
        g_bestDisplayNameBlocks.erase(it);
    }
    delete block;
}

// ===========================================================================
// Friends
// ===========================================================================
EOS_DECLARE_FUNC(void) EOS_Friends_QueryFriends(EOS_HFriends Handle, const EOS_Friends_QueryFriendsOptions* Options, void* ClientData, const EOS_Friends_OnQueryFriendsCallback CompletionDelegate) {
    RefreshFriends();
    if (!CompletionDelegate) return;
    EOS_EpicAccountId local = Options ? Options->LocalUserId : nullptr;
    Dispatcher::Get().Post([CompletionDelegate, ClientData, local]() {
        EOS_Friends_QueryFriendsCallbackInfo info{};
        info.ResultCode  = ER::EOS_Success;
        info.ClientData  = ClientData;
        info.LocalUserId = local;
        CompletionDelegate(&info);
    });
}

EOS_DECLARE_FUNC(int32_t) EOS_Friends_GetFriendsCount(EOS_HFriends Handle, const EOS_Friends_GetFriendsCountOptions* Options) {
    std::lock_guard<std::mutex> lock(g_friendsMutex);
    RFLOG(Auth, "EOS_Friends_GetFriendsCount -> %zu", g_friends.size());
    return (int32_t)g_friends.size();
}

EOS_DECLARE_FUNC(EOS_EpicAccountId) EOS_Friends_GetFriendAtIndex(EOS_HFriends Handle, const EOS_Friends_GetFriendAtIndexOptions* Options) {
    if (!Options || Options->Index < 0) return nullptr;
    std::string eaid;
    {
        std::lock_guard<std::mutex> lock(g_friendsMutex);
        if ((size_t)Options->Index >= g_friends.size()) return nullptr;
        eaid = g_friends[Options->Index].Eaid;
    }
    return IdRegistry::Get().Eaid(eaid);
}

EOS_DECLARE_FUNC(EOS_EFriendsStatus) EOS_Friends_GetStatus(EOS_HFriends Handle, const EOS_Friends_GetStatusOptions* Options) {
    if (!Options) return EOS_EFriendsStatus::EOS_FS_NotFriends;
    return FindFriendByEaid(Options->TargetUserId) ? EOS_EFriendsStatus::EOS_FS_Friends
                                                   : EOS_EFriendsStatus::EOS_FS_NotFriends;
}
EOS_DECLARE_FUNC(int32_t) EOS_Friends_GetBlockedUsersCount(EOS_HFriends Handle, const EOS_Friends_GetBlockedUsersCountOptions* Options) { return 0; }
EOS_DECLARE_FUNC(EOS_EpicAccountId) EOS_Friends_GetBlockedUserAtIndex(EOS_HFriends Handle, const EOS_Friends_GetBlockedUserAtIndexOptions* Options) { return nullptr; }

EOS_DECLARE_FUNC(EOS_NotificationId) EOS_Friends_AddNotifyFriendsUpdate(EOS_HFriends Handle, const EOS_Friends_AddNotifyFriendsUpdateOptions* Options, void* ClientData, const EOS_Friends_OnFriendsUpdateCallback FriendsUpdateHandler) {
    return Dispatcher::Get().Register(NotifyKind::FriendsUpdate, (void*)FriendsUpdateHandler, ClientData);
}
EOS_DECLARE_FUNC(void) EOS_Friends_RemoveNotifyFriendsUpdate(EOS_HFriends Handle, EOS_NotificationId NotificationId) {
    Dispatcher::Get().Unregister(NotificationId);
}
EOS_DECLARE_FUNC(EOS_NotificationId) EOS_Friends_AddNotifyBlockedUsersUpdate(EOS_HFriends Handle, const EOS_Friends_AddNotifyBlockedUsersUpdateOptions* Options, void* ClientData, const EOS_Friends_OnBlockedUsersUpdateCallback BlockedUsersUpdateHandler) {
    return Dispatcher::Get().Register(NotifyKind::BlockedUsersUpdate, (void*)BlockedUsersUpdateHandler, ClientData);
}
EOS_DECLARE_FUNC(void) EOS_Friends_RemoveNotifyBlockedUsersUpdate(EOS_HFriends Handle, EOS_NotificationId NotificationId) {
    Dispatcher::Get().Unregister(NotificationId);
}

// ===========================================================================
// Sanctions
// ===========================================================================
// Nobody is banned on a LAN. Hosts check every joining player and drop them when the query
// fails, so an unanswered query kicked each client right after it connected.
EOS_DECLARE_FUNC(void) EOS_Sanctions_QueryActivePlayerSanctions(EOS_HSanctions Handle, const EOS_Sanctions_QueryActivePlayerSanctionsOptions* Options, void* ClientData, const EOS_Sanctions_OnQueryActivePlayerSanctionsCallback CompletionDelegate) {
    if (!CompletionDelegate) return;
    EOS_ProductUserId target = Options ? Options->TargetUserId : nullptr;
    EOS_ProductUserId local  = Options ? Options->LocalUserId : nullptr;
    Dispatcher::Get().Post([CompletionDelegate, ClientData, target, local]() {
        EOS_Sanctions_QueryActivePlayerSanctionsCallbackInfo info{};
        info.ResultCode   = ER::EOS_Success;
        info.ClientData   = ClientData;
        info.TargetUserId = target;
        info.LocalUserId  = local;
        CompletionDelegate(&info);
    });
}
EOS_DECLARE_FUNC(uint32_t) EOS_Sanctions_GetPlayerSanctionCount(EOS_HSanctions Handle, const EOS_Sanctions_GetPlayerSanctionCountOptions* Options) { return 0; }
EOS_DECLARE_FUNC(EOS_EResult) EOS_Sanctions_CopyPlayerSanctionByIndex(EOS_HSanctions Handle, const EOS_Sanctions_CopyPlayerSanctionByIndexOptions* Options, EOS_Sanctions_PlayerSanction** OutSanction) {
    if (OutSanction) *OutSanction = nullptr;
    return ER::EOS_NotFound;
}

namespace refix {

void RegisterAuthApi(Registrar& reg) {
    REFIX_BIND(reg, EOS_Auth_Login);
    REFIX_BIND(reg, EOS_Auth_LinkAccount);
    REFIX_BIND(reg, EOS_Auth_DeletePersistentAuth);
    REFIX_BIND(reg, EOS_Auth_Logout);
    REFIX_BIND(reg, EOS_Auth_GetLoggedInAccountsCount);
    REFIX_BIND(reg, EOS_Auth_GetLoggedInAccountByIndex);
    REFIX_BIND(reg, EOS_Auth_GetLoginStatus);
    REFIX_BIND(reg, EOS_Auth_GetSelectedAccountId);
    REFIX_BIND(reg, EOS_Auth_CopyUserAuthToken);
    REFIX_BIND(reg, EOS_Auth_Token_Release);
    REFIX_BIND(reg, EOS_Auth_CopyIdToken);
    REFIX_BIND(reg, EOS_Auth_IdToken_Release);
    REFIX_BIND(reg, EOS_Auth_VerifyUserAuth);
    REFIX_BIND(reg, EOS_Auth_AddNotifyLoginStatusChanged);
    REFIX_BIND(reg, EOS_Auth_RemoveNotifyLoginStatusChanged);
}

void RegisterUserApi(Registrar& reg) {
    REFIX_BIND(reg, EOS_UserInfo_QueryUserInfo);
    REFIX_BIND(reg, EOS_UserInfo_CopyUserInfo);
    REFIX_BIND(reg, EOS_UserInfo_Release);
    REFIX_BIND(reg, EOS_UserInfo_CopyBestDisplayName);
    REFIX_BIND(reg, EOS_UserInfo_CopyBestDisplayNameWithPlatform);
    REFIX_BIND(reg, EOS_UserInfo_BestDisplayName_Release);

    REFIX_BIND(reg, EOS_Friends_QueryFriends);
    REFIX_BIND(reg, EOS_Friends_GetFriendsCount);
    REFIX_BIND(reg, EOS_Friends_GetFriendAtIndex);
    REFIX_BIND(reg, EOS_Friends_GetStatus);
    REFIX_BIND(reg, EOS_Friends_GetBlockedUsersCount);
    REFIX_BIND(reg, EOS_Friends_GetBlockedUserAtIndex);
    REFIX_BIND(reg, EOS_Friends_AddNotifyFriendsUpdate);
    REFIX_BIND(reg, EOS_Friends_RemoveNotifyFriendsUpdate);
    REFIX_BIND(reg, EOS_Friends_AddNotifyBlockedUsersUpdate);
    REFIX_BIND(reg, EOS_Friends_RemoveNotifyBlockedUsersUpdate);

    REFIX_BIND(reg, EOS_Sanctions_QueryActivePlayerSanctions);
    REFIX_BIND(reg, EOS_Sanctions_GetPlayerSanctionCount);
    REFIX_BIND(reg, EOS_Sanctions_CopyPlayerSanctionByIndex);
}

} // namespace refix
