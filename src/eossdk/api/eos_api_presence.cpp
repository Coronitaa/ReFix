// ReFix EOS v3 - EOS_Presence_* and EOS_PresenceModification_*.
//
// Exposes local and peer presence derived from local modifications,
// Steam friend game state, and active LobbyDirectory memberships so titles that
// build "Friends Playing Now" or Presence join UI see consistent online peers.
#include "../core/refix_common.h"
#include "../core/refix_log.h"
#include "../core/eos_handles.h"
#include "../core/eos_platform.h"
#include "../core/eos_ids.h"
#include "../core/eos_identity.h"
#include "../core/eos_dispatch.h"
#include "../core/eos_online.h"
#include "../net/lobby_directory.h"
#include "../net/steam_backend.h"
#include "../eos_module.h"
#include "../sdk/eos_presence.h"

#include <cstdlib>
#include <cstring>

using namespace refix;

struct EOS_PresenceModificationHandle {
    uint32_t                           Magic = 0;
    std::string                        LocalEaid;
    bool                               HasStatus = false;
    EOS_Presence_EStatus               Status = EOS_Presence_EStatus::EOS_PS_Online;
    bool                               HasRichText = false;
    std::string                        RichText;
    bool                               HasJoinInfo = false;
    std::string                        JoinInfo;
    std::map<std::string, std::string> SetData;
    std::vector<std::string>           DeleteKeys;
};

namespace {

struct PresenceRecordState {
    EOS_Presence_EStatus               Status = EOS_Presence_EStatus::EOS_PS_Online;
    std::string                        ProductId;
    std::string                        ProductVersion = "1.0";
    std::string                        ProductName;
    std::string                        Platform = "WIN";
    std::string                        IntegratedPlatform = "STEAM";
    std::string                        RichText;
    std::string                        JoinInfo;
    std::map<std::string, std::string> Data;
};

struct PresenceInfoBlock {
    EOS_Presence_Info                          Info{};
    std::string                                ProductId;
    std::string                                ProductVersion;
    std::string                                Platform;
    std::string                                RichText;
    std::string                                ProductName;
    std::string                                IntegratedPlatform;
    std::vector<std::pair<std::string, std::string>> RecordKv;
    std::vector<EOS_Presence_DataRecord>       Records;
};

std::mutex                                          g_presenceMutex;
PresenceRecordState                                 g_localPresence;
std::map<std::string, PresenceRecordState>          g_cachedPresence; // keyed by EAID string
std::map<EOS_Presence_Info*, PresenceInfoBlock*>    g_presenceBlocks;

EOS_PresenceModificationHandle* AsPresenceMod(EOS_HPresenceModification h) {
    auto* m = (EOS_PresenceModificationHandle*)h;
    return (m && m->Magic == kMagicPresenceModification) ? m : nullptr;
}

std::string LocalProductId() {
    PlatformImpl* p = CurrentPlatform();
    if (p && !p->ProductId.empty()) return p->ProductId;
    return "ReFix";
}

bool TryResolvePeerPresence(const std::string& eaidStr, PresenceRecordState& out) {
    if (eaidStr.empty()) return false;
    if (eaidStr == Identity::Get().LocalUser().Eaid) {
        std::lock_guard<std::mutex> lock(g_presenceMutex);
        out = g_localPresence;
        if (out.ProductId.empty()) out.ProductId = LocalProductId();
        if (out.ProductName.empty()) out.ProductName = out.ProductId;
        return true;
    }

    const UserRecord* rec = Identity::Get().FindByEaid(eaidStr);
    uint64_t steamId = 0;
    std::string puid;
    if (rec) {
        puid = rec->Puid;
        if (rec->External.Valid && rec->External.Type == EAT::EOS_EAT_STEAM && !rec->External.AccountId.empty()) {
            steamId = std::strtoull(rec->External.AccountId.c_str(), nullptr, 10);
        }
    }

    bool knownFriend = false;
    bool inSameGame = false;
    uint64_t steamLobby = 0;
    if (steamId != 0 && SteamBackend::Get().Available()) {
        for (const auto& f : SteamBackend::Get().Friends()) {
            if (f.SteamId == steamId) {
                knownFriend = true;
                inSameGame = f.InSameGame;
                steamLobby = f.LobbyId;
                break;
            }
        }
    }

    LobbyRecord matchedLobby;
    bool inLobby = false;
    for (const auto& lob : LobbyDirectory::Get().Snapshot()) {
        if ((!puid.empty() && (lob.OwnerPuid == puid || lob.FindMember(puid) != nullptr)) ||
            (steamId != 0 && lob.OwnerSteamId == steamId)) {
            matchedLobby = lob;
            inLobby = true;
            break;
        }
        if (steamId != 0) {
            for (const auto& m : lob.Members) {
                if (m.SteamId == steamId) {
                    matchedLobby = lob;
                    inLobby = true;
                    break;
                }
            }
        }
        if (inLobby) break;
        if (steamLobby != 0 && lob.SteamLobbyId == steamLobby) {
            matchedLobby = lob;
            inLobby = true;
            break;
        }
    }

    if (!knownFriend && !inLobby) return false;

    out = PresenceRecordState{};
    out.Status = EOS_Presence_EStatus::EOS_PS_Online;
    if (inLobby || inSameGame) {
        out.ProductId = LocalProductId();
        out.ProductName = out.ProductId;
        out.RichText = inLobby ? "In Lobby" : "In Game";
        if (inLobby) out.JoinInfo = matchedLobby.LobbyId;
    } else {
        out.RichText = "Online";
    }
    return true;
}

EOS_Presence_Info* AllocPresenceInfo(EOS_EpicAccountId userId, const PresenceRecordState& state) {
    auto* block = new PresenceInfoBlock();
    block->ProductId          = state.ProductId;
    block->ProductVersion     = state.ProductVersion;
    block->Platform           = state.Platform;
    block->RichText           = state.RichText;
    block->ProductName        = state.ProductName;
    block->IntegratedPlatform = state.IntegratedPlatform;

    for (const auto& kv : state.Data) {
        block->RecordKv.emplace_back(kv.first, kv.second);
    }
    block->Records.resize(block->RecordKv.size());
    for (size_t i = 0; i < block->RecordKv.size(); i++) {
        std::memset(&block->Records[i], 0, sizeof(EOS_Presence_DataRecord));
        block->Records[i].ApiVersion = EOS_PRESENCE_DATARECORD_API_LATEST;
        block->Records[i].Key        = block->RecordKv[i].first.c_str();
        block->Records[i].Value      = block->RecordKv[i].second.c_str();
    }

    std::memset(&block->Info, 0, sizeof(block->Info));
    block->Info.ApiVersion         = EOS_PRESENCE_INFO_API_LATEST;
    block->Info.Status             = state.Status;
    block->Info.UserId             = userId;
    block->Info.ProductId          = block->ProductId.empty() ? nullptr : block->ProductId.c_str();
    block->Info.ProductVersion     = block->ProductVersion.empty() ? nullptr : block->ProductVersion.c_str();
    block->Info.Platform           = block->Platform.empty() ? nullptr : block->Platform.c_str();
    block->Info.RichText           = block->RichText.empty() ? nullptr : block->RichText.c_str();
    block->Info.RecordsCount       = (int32_t)block->Records.size();
    block->Info.Records            = block->Records.empty() ? nullptr : block->Records.data();
    block->Info.ProductName        = block->ProductName.empty() ? nullptr : block->ProductName.c_str();
    block->Info.IntegratedPlatform = block->IntegratedPlatform.empty() ? nullptr : block->IntegratedPlatform.c_str();

    std::lock_guard<std::mutex> lock(g_presenceMutex);
    g_presenceBlocks[&block->Info] = block;
    return &block->Info;
}

} // namespace

EOS_DECLARE_FUNC(void) EOS_Presence_QueryPresence(EOS_HPresence Handle, const EOS_Presence_QueryPresenceOptions* Options, void* ClientData, const EOS_Presence_OnQueryPresenceCompleteCallback CompletionDelegate) {
    EOS_EpicAccountId local  = Options ? Options->LocalUserId : Identity::Get().LocalEaid();
    EOS_EpicAccountId target = Options ? Options->TargetUserId : nullptr;
    const char* targetStr    = IdRegistry::ToString(target);

    if (!Options || !IdRegistry::IsValidEaid(target) || !targetStr) {
        if (!CompletionDelegate) return;
        Dispatcher::Get().Post([CompletionDelegate, ClientData, local, target]() {
            EOS_Presence_QueryPresenceCallbackInfo info{};
            info.ResultCode   = ER::EOS_InvalidParameters;
            info.ClientData   = ClientData;
            info.LocalUserId  = local;
            info.TargetUserId = target;
            CompletionDelegate(&info);
        });
        return;
    }

    EnsureOnline();
    PresenceRecordState state;
    const bool immediate = TryResolvePeerPresence(targetStr, state);
    if (immediate) {
        {
            std::lock_guard<std::mutex> lock(g_presenceMutex);
            g_cachedPresence[targetStr] = state;
        }
        RFLOG(Auth, "EOS_Presence_QueryPresence(%s) -> 0 (status=%d, prod='%s', join='%s')",
              targetStr, (int)state.Status, state.ProductId.c_str(), state.JoinInfo.c_str());
        if (!CompletionDelegate) return;
        Dispatcher::Get().Post([CompletionDelegate, ClientData, local, target]() {
            EOS_Presence_QueryPresenceCallbackInfo info{};
            info.ResultCode   = ER::EOS_Success;
            info.ClientData   = ClientData;
            info.LocalUserId  = local;
            info.TargetUserId = target;
            CompletionDelegate(&info);
        });
        return;
    }

    LobbyDirectory::Get().RequestSearch();
    std::string targetKey(targetStr);
    Dispatcher::Get().PostAfter(350, [CompletionDelegate, ClientData, local, target, targetKey]() {
        PresenceRecordState delayedState;
        ER result = ER::EOS_NotFound;
        if (TryResolvePeerPresence(targetKey, delayedState)) {
            std::lock_guard<std::mutex> lock(g_presenceMutex);
            g_cachedPresence[targetKey] = delayedState;
            result = ER::EOS_Success;
        }
        RFLOG(Auth, "EOS_Presence_QueryPresence(%s) -> %d (status=%d, prod='%s', join='%s')",
              targetKey.c_str(), (int)result, (int)delayedState.Status,
              delayedState.ProductId.c_str(), delayedState.JoinInfo.c_str());
        if (!CompletionDelegate) return;
        EOS_Presence_QueryPresenceCallbackInfo info{};
        info.ResultCode   = result;
        info.ClientData   = ClientData;
        info.LocalUserId  = local;
        info.TargetUserId = target;
        CompletionDelegate(&info);
    });
}

EOS_DECLARE_FUNC(EOS_Bool) EOS_Presence_HasPresence(EOS_HPresence Handle, const EOS_Presence_HasPresenceOptions* Options) {
    if (!Options || !IdRegistry::IsValidEaid(Options->TargetUserId)) return EOS_FALSE;
    const char* targetStr = IdRegistry::ToString(Options->TargetUserId);
    if (!targetStr) return EOS_FALSE;
    {
        std::lock_guard<std::mutex> lock(g_presenceMutex);
        if (g_cachedPresence.count(targetStr)) return EOS_TRUE;
    }
    PresenceRecordState state;
    if (TryResolvePeerPresence(targetStr, state)) {
        std::lock_guard<std::mutex> lock(g_presenceMutex);
        g_cachedPresence[targetStr] = state;
        return EOS_TRUE;
    }
    return EOS_FALSE;
}

EOS_DECLARE_FUNC(EOS_EResult) EOS_Presence_CopyPresence(EOS_HPresence Handle, const EOS_Presence_CopyPresenceOptions* Options, EOS_Presence_Info** OutPresence) {
    if (!Options || !OutPresence || !IdRegistry::IsValidEaid(Options->TargetUserId)) return ER::EOS_InvalidParameters;
    *OutPresence = nullptr;
    const char* targetStr = IdRegistry::ToString(Options->TargetUserId);
    if (!targetStr) return ER::EOS_NotFound;

    PresenceRecordState state;
    if (!TryResolvePeerPresence(targetStr, state)) {
        std::lock_guard<std::mutex> lock(g_presenceMutex);
        auto it = g_cachedPresence.find(targetStr);
        if (it == g_cachedPresence.end()) return ER::EOS_NotFound;
        state = it->second;
    } else {
        std::lock_guard<std::mutex> lock(g_presenceMutex);
        g_cachedPresence[targetStr] = state;
    }

    *OutPresence = AllocPresenceInfo(Options->TargetUserId, state);
    return ER::EOS_Success;
}

EOS_DECLARE_FUNC(EOS_EResult) EOS_Presence_GetJoinInfo(EOS_HPresence Handle, const EOS_Presence_GetJoinInfoOptions* Options, char* OutBuffer, int32_t* InOutBufferLength) {
    if (!Options || !InOutBufferLength || !IdRegistry::IsValidEaid(Options->TargetUserId)) return ER::EOS_InvalidParameters;
    const char* targetStr = IdRegistry::ToString(Options->TargetUserId);
    if (!targetStr) return ER::EOS_NotFound;

    PresenceRecordState state;
    if (!TryResolvePeerPresence(targetStr, state)) {
        std::lock_guard<std::mutex> lock(g_presenceMutex);
        auto it = g_cachedPresence.find(targetStr);
        if (it == g_cachedPresence.end()) return ER::EOS_NotFound;
        state = it->second;
    }
    if (state.JoinInfo.empty()) return ER::EOS_NotFound;
    int32_t needed = (int32_t)state.JoinInfo.size() + 1;
    if (!OutBuffer || *InOutBufferLength < needed) {
        *InOutBufferLength = needed;
        return ER::EOS_LimitExceeded;
    }
    std::memcpy(OutBuffer, state.JoinInfo.c_str(), needed);
    *InOutBufferLength = needed;
    return ER::EOS_Success;
}

EOS_DECLARE_FUNC(void) EOS_Presence_Info_Release(EOS_Presence_Info* PresenceInfo) {
    if (!PresenceInfo) return;
    PresenceInfoBlock* block = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_presenceMutex);
        auto it = g_presenceBlocks.find(PresenceInfo);
        if (it == g_presenceBlocks.end()) return;
        block = it->second;
        g_presenceBlocks.erase(it);
    }
    delete block;
}

EOS_DECLARE_FUNC(EOS_EResult) EOS_Presence_CreatePresenceModification(EOS_HPresence Handle, const EOS_Presence_CreatePresenceModificationOptions* Options, EOS_HPresenceModification* OutPresenceModificationHandle) {
    if (!Options || !OutPresenceModificationHandle) return ER::EOS_InvalidParameters;
    *OutPresenceModificationHandle = nullptr;
    const char* localStr = IdRegistry::ToString(Options->LocalUserId);
    auto* mod = new EOS_PresenceModificationHandle();
    mod->Magic = kMagicPresenceModification;
    mod->LocalEaid = localStr ? localStr : Identity::Get().LocalUser().Eaid;
    *OutPresenceModificationHandle = (EOS_HPresenceModification)mod;
    return ER::EOS_Success;
}

EOS_DECLARE_FUNC(void) EOS_PresenceModification_Release(EOS_HPresenceModification PresenceModificationHandle) {
    auto* mod = AsPresenceMod(PresenceModificationHandle);
    if (!mod) return;
    mod->Magic = 0;
    delete mod;
}

EOS_DECLARE_FUNC(EOS_EResult) EOS_PresenceModification_SetStatus(EOS_HPresenceModification Handle, const EOS_PresenceModification_SetStatusOptions* Options) {
    auto* mod = AsPresenceMod(Handle);
    if (!mod || !Options) return ER::EOS_InvalidParameters;
    mod->HasStatus = true;
    mod->Status = Options->Status;
    return ER::EOS_Success;
}

EOS_DECLARE_FUNC(EOS_EResult) EOS_PresenceModification_SetTemplateId(EOS_HPresenceModification Handle, const EOS_PresenceModification_SetTemplateIdOptions* Options) {
    auto* mod = AsPresenceMod(Handle);
    if (!mod || !Options) return ER::EOS_InvalidParameters;
    return ER::EOS_Success;
}

EOS_DECLARE_FUNC(EOS_EResult) EOS_PresenceModification_SetTemplateData(EOS_HPresenceModification Handle, const EOS_PresenceModification_SetTemplateDataOptions* Options) {
    auto* mod = AsPresenceMod(Handle);
    if (!mod || !Options) return ER::EOS_InvalidParameters;
    return ER::EOS_Success;
}

EOS_DECLARE_FUNC(EOS_EResult) EOS_PresenceModification_SetRawRichText(EOS_HPresenceModification Handle, const EOS_PresenceModification_SetRawRichTextOptions* Options) {
    auto* mod = AsPresenceMod(Handle);
    if (!mod || !Options) return ER::EOS_InvalidParameters;
    mod->HasRichText = true;
    mod->RichText = Options->RichText ? Options->RichText : "";
    return ER::EOS_Success;
}

EOS_DECLARE_FUNC(EOS_EResult) EOS_PresenceModification_SetData(EOS_HPresenceModification Handle, const EOS_PresenceModification_SetDataOptions* Options) {
    auto* mod = AsPresenceMod(Handle);
    if (!mod || !Options || (Options->RecordsCount > 0 && !Options->Records)) return ER::EOS_InvalidParameters;
    for (int32_t i = 0; i < Options->RecordsCount; i++) {
        const auto& r = Options->Records[i];
        if (!r.Key || !*r.Key) continue;
        mod->SetData[r.Key] = r.Value ? r.Value : "";
    }
    return ER::EOS_Success;
}

EOS_DECLARE_FUNC(EOS_EResult) EOS_PresenceModification_DeleteData(EOS_HPresenceModification Handle, const EOS_PresenceModification_DeleteDataOptions* Options) {
    auto* mod = AsPresenceMod(Handle);
    if (!mod || !Options || (Options->RecordsCount > 0 && !Options->Records)) return ER::EOS_InvalidParameters;
    for (int32_t i = 0; i < Options->RecordsCount; i++) {
        if (Options->Records[i].Key && *Options->Records[i].Key) {
            mod->DeleteKeys.push_back(Options->Records[i].Key);
        }
    }
    return ER::EOS_Success;
}

EOS_DECLARE_FUNC(EOS_EResult) EOS_PresenceModification_SetJoinInfo(EOS_HPresenceModification Handle, const EOS_PresenceModification_SetJoinInfoOptions* Options) {
    auto* mod = AsPresenceMod(Handle);
    if (!mod || !Options) return ER::EOS_InvalidParameters;
    mod->HasJoinInfo = true;
    mod->JoinInfo = Options->JoinInfo ? Options->JoinInfo : "";
    return ER::EOS_Success;
}

EOS_DECLARE_FUNC(void) EOS_Presence_SetPresence(EOS_HPresence Handle, const EOS_Presence_SetPresenceOptions* Options, void* ClientData, const EOS_Presence_SetPresenceCompleteCallback CompletionDelegate) {
    EOS_EpicAccountId local = (Options && Options->LocalUserId) ? Options->LocalUserId : Identity::Get().LocalEaid();
    auto* mod = Options ? AsPresenceMod(Options->PresenceModificationHandle) : nullptr;
    ER result = mod ? ER::EOS_Success : ER::EOS_InvalidParameters;
    if (mod) {
        std::lock_guard<std::mutex> lock(g_presenceMutex);
        if (g_localPresence.ProductId.empty()) {
            g_localPresence.ProductId = LocalProductId();
            g_localPresence.ProductName = g_localPresence.ProductId;
        }
        if (mod->HasStatus)   g_localPresence.Status = mod->Status;
        if (mod->HasRichText) g_localPresence.RichText = mod->RichText;
        if (mod->HasJoinInfo) g_localPresence.JoinInfo = mod->JoinInfo;
        for (const auto& k : mod->DeleteKeys) {
            g_localPresence.Data.erase(k);
        }
        for (const auto& kv : mod->SetData) {
            g_localPresence.Data[kv.first] = kv.second;
        }
        g_cachedPresence[Identity::Get().LocalUser().Eaid] = g_localPresence;

        Dispatcher::Get().Broadcast<EOS_Presence_PresenceChangedCallbackInfo>(
            NotifyKind::PresenceChanged, [local](void* cd) {
                EOS_Presence_PresenceChangedCallbackInfo ev{};
                ev.ClientData     = cd;
                ev.LocalUserId    = local;
                ev.PresenceUserId = local;
                return ev;
            });
    }
    if (!CompletionDelegate) return;
    Dispatcher::Get().Post([CompletionDelegate, ClientData, result, local]() {
        EOS_Presence_SetPresenceCallbackInfo info{};
        info.ResultCode             = result;
        info.ClientData             = ClientData;
        info.LocalUserId            = local;
        info.RichPresenceResultCode = result;
        CompletionDelegate(&info);
    });
}

EOS_DECLARE_FUNC(EOS_NotificationId) EOS_Presence_AddNotifyOnPresenceChanged(EOS_HPresence Handle, const EOS_Presence_AddNotifyOnPresenceChangedOptions* Options, void* ClientData, const EOS_Presence_OnPresenceChangedCallback NotificationHandler) {
    return Dispatcher::Get().Register(NotifyKind::PresenceChanged, (void*)NotificationHandler, ClientData);
}

EOS_DECLARE_FUNC(void) EOS_Presence_RemoveNotifyOnPresenceChanged(EOS_HPresence Handle, EOS_NotificationId NotificationId) {
    Dispatcher::Get().Unregister(NotificationId);
}

EOS_DECLARE_FUNC(EOS_NotificationId) EOS_Presence_AddNotifyJoinGameAccepted(EOS_HPresence Handle, const EOS_Presence_AddNotifyJoinGameAcceptedOptions* Options, void* ClientData, const EOS_Presence_OnJoinGameAcceptedCallback NotificationFn) {
    return Dispatcher::Get().Register(NotifyKind::PresenceJoinGameAccepted, (void*)NotificationFn, ClientData);
}

EOS_DECLARE_FUNC(void) EOS_Presence_RemoveNotifyJoinGameAccepted(EOS_HPresence Handle, EOS_NotificationId InId) {
    Dispatcher::Get().Unregister(InId);
}

namespace refix {

void RegisterPresenceApi(Registrar& reg) {
    REFIX_BIND(reg, EOS_Presence_QueryPresence);
    REFIX_BIND(reg, EOS_Presence_HasPresence);
    REFIX_BIND(reg, EOS_Presence_CopyPresence);
    REFIX_BIND(reg, EOS_Presence_GetJoinInfo);
    REFIX_BIND(reg, EOS_Presence_Info_Release);
    REFIX_BIND(reg, EOS_Presence_CreatePresenceModification);
    REFIX_BIND(reg, EOS_Presence_SetPresence);
    REFIX_BIND(reg, EOS_Presence_AddNotifyOnPresenceChanged);
    REFIX_BIND(reg, EOS_Presence_RemoveNotifyOnPresenceChanged);
    REFIX_BIND(reg, EOS_Presence_AddNotifyJoinGameAccepted);
    REFIX_BIND(reg, EOS_Presence_RemoveNotifyJoinGameAccepted);

    REFIX_BIND(reg, EOS_PresenceModification_Release);
    REFIX_BIND(reg, EOS_PresenceModification_SetStatus);
    REFIX_BIND(reg, EOS_PresenceModification_SetTemplateId);
    REFIX_BIND(reg, EOS_PresenceModification_SetTemplateData);
    REFIX_BIND(reg, EOS_PresenceModification_SetRawRichText);
    REFIX_BIND(reg, EOS_PresenceModification_SetData);
    REFIX_BIND(reg, EOS_PresenceModification_DeleteData);
    REFIX_BIND(reg, EOS_PresenceModification_SetJoinInfo);
}

} // namespace refix
