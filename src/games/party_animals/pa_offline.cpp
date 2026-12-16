#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "pa_offline.h"
#include "pa_hooks.h"
#include "pa_mod_context.h"
#include "pa_services.h"
#include "pa_state.h"
#include <atomic>
#include <cstdint>
#include <ctime>
#include <string>

namespace pa::offline {

namespace {

// Recreate.StaticGameInfoAot.ModeType values (RecreateAot.dll)
constexpr int32_t kModeUnknown = 0;
constexpr int32_t kModeLan = 3;
constexpr int32_t kModeP2P = 4;
constexpr int32_t kModeDisabled = -1;
constexpr DWORD kMonitorWindowMs = 120000;

std::atomic<int32_t> g_targetMode{ kModeDisabled };
std::atomic<bool> g_initialized{ false };
std::atomic<bool> g_engaged{ false };
std::atomic<bool> g_finished{ false };
std::atomic<DWORD> g_engagedTick{ 0 };
std::atomic<bool> g_lanFlagApplied{ false };
std::atomic<bool> g_profileIdDone{ false };

std::string g_profileId;
std::string g_effectiveProfileId;
bool g_credentialsInstalled = false;
bool g_nameRestored = false;
bool g_gatewayConfigured = false;
bool g_configCompleted = false;
bool g_trailBlazerSucceeded = false;
std::atomic<bool> g_steamModeRestored{ false };
bool g_accountFetchTriggered = false;
bool g_storeFetchTriggered = false;
bool g_storeCatalogSyncedFetch = false;
std::atomic<bool> g_mainThreadDone{ false };
void* g_klassInjection = nullptr;
void* g_klassGameInfo = nullptr;
void* g_klassAccountManager = nullptr;

bool IsLoginFreeMode(int32_t mode) {
    return mode == kModeUnknown || mode == kModeLan || mode == kModeP2P;
}

std::string IniPath() {
    char dir[MAX_PATH] = {};
    if (Backend() && Backend()->GetExeDir(dir, sizeof(dir)) && dir[0]) {
        return std::string(dir) + "\\ReFix.ini";
    }
    return ".\\ReFix.ini";
}

int32_t ParseMode(const char* v) {
    if (_stricmp(v, "auto") == 0) return kModeP2P;
    if (_stricmp(v, "lan") == 0) return kModeLan;
    if (_stricmp(v, "p2p") == 0) return kModeP2P;
    if (_stricmp(v, "unknown") == 0) return kModeUnknown;
    return kModeDisabled;
}

void SeedStableFakeId() {
    if (g_profileIdDone.load()) return;
    auto* rt = Il2cpp();
    if (!rt) return;
    if (!g_klassAccountManager) {
        g_klassAccountManager = rt->FindClass("Network.Account", "AccountManager");
        if (!g_klassAccountManager) return;
    }
    std::string id = g_profileId;
    if (id.empty()) {
        uint64_t steamId = Backend() ? Backend()->GetLocalSteamId() : 0;
        if (!steamId) {
            char steamBuf[32] = {};
            if (!GetEnvironmentVariableA("REFIX_STEAM_ID", steamBuf, sizeof(steamBuf))) return;
            id = std::string("fake_") + steamBuf;
        } else {
            id = "fake_" + std::to_string(steamId);
        }
    }
    g_profileIdDone.store(true);

    void* existing = nullptr;
    rt->GetStaticField(g_klassAccountManager, "s_FakeId", &existing);
    if (existing) {
        char buf[128] = {};
        rt->StringToUtf8(existing, buf, sizeof(buf));
        PaLog("[PA-Offline] AccountManager.s_FakeId already generated (%s)", buf);
        g_effectiveProfileId = buf;
        return;
    }
    void* str = rt->NewPinnedString(id.c_str());
    bool ok = str && rt->SetStaticReference(g_klassAccountManager, "s_FakeId", str);
    void* readback = nullptr;
    rt->GetStaticField(g_klassAccountManager, "s_FakeId", &readback);
    ok = ok && readback == str;
    if (ok) g_effectiveProfileId = id;
    else if (readback) rt->SetStaticReference(g_klassAccountManager, "s_FakeId", nullptr);
    PaLog("[PA-Offline] Offline profile id %s -> %s", ok ? "set" : "FAILED", id.c_str());
}

bool ResolveClasses() {
    auto* rt = Il2cpp();
    if (!rt) return false;
    if (!g_klassInjection) g_klassInjection = rt->FindClass("Recreate.LoginFlow", "InjectionNode");
    if (!g_klassGameInfo) g_klassGameInfo = rt->FindClass("Recreate", "StaticGameInfoAot");
    return g_klassInjection && g_klassGameInfo;
}

void ApplyMode(int32_t current, int32_t target) {
    auto* rt = Il2cpp();
    if (!rt || !g_klassGameInfo) return;
    int32_t value = target;
    if (!rt->SetStaticField(g_klassGameInfo, "m_ModeType", &value)) {
        PaLog("[PA-Offline] Failed to write StaticGameInfoAot.m_ModeType");
        return;
    }
    int32_t check = -1;
    rt->GetStaticField(g_klassGameInfo, "m_ModeType", &check);
    PaLog("[PA-Offline] StaticGameInfoAot.modeType %d -> %d (readback %d)", current, target, check);
}

void ApplyLanFlag() {
    if (g_targetMode.load() == kModeUnknown || g_lanFlagApplied.load()) return;
    auto* rt = Il2cpp();
    if (!rt) return;
    void* klass = rt->FindClass("", "StaticGameInfo");
    if (!klass) return;

    if (g_targetMode.load() == kModeLan) {
        g_lanFlagApplied.store(true);
        bool applied = rt->InvokeStaticBoolSetter(klass, "set_isLanMode", true);
        bool readback = false;
        rt->InvokeStaticBoolGetter(klass, "get_isLanMode", &readback);
        PaLog("[PA-Offline] StaticGameInfo.set_isLanMode(true) %s (readback %d)", applied ? "ok" : "FAILED", readback);
        return;
    }

    void* lpdClass = rt->FindClass("Recreate", "LocalPlayerData");
    void* lpd = nullptr;
    if (lpdClass) rt->GetStaticField(lpdClass, "s_Singleton", &lpd);
    bool scopeReady = lpd && ReadBoolGetter(lpd, "IsPlayerScopeInitialized") == 1;
    bool curLan = false;
    rt->InvokeStaticBoolGetter(klass, "get_isLanMode", &curLan);
    if (!scopeReady) {
        if (!curLan) {
            rt->InvokeStaticBoolSetter(klass, "set_isLanMode", true);
            curLan = true;
            PaLog("[PA-Offline] Pulsed StaticGameInfo.set_isLanMode(true) for LocalPlayerData scope");
        }
        if (lpd) rt->CallObjectGetter(lpd, "Initialize");
        scopeReady = lpd && ReadBoolGetter(lpd, "IsPlayerScopeInitialized") == 1;
    }
    if (scopeReady) {
        if (curLan) rt->InvokeStaticBoolSetter(klass, "set_isLanMode", false);
        bool verifyLan = false;
        rt->InvokeStaticBoolGetter(klass, "get_isLanMode", &verifyLan);
        g_lanFlagApplied.store(true);
        PaLog("[PA-Offline] LocalPlayerData Player scope initialized; StaticGameInfo.isLanMode=%d", verifyLan ? 1 : 0);
    }
}

struct ProfileStep {
    const char* ns;
    const char* className;
    const char* markMethod;
    const char* doneGetter;
    bool done;
};

ProfileStep g_profileSteps[] = {
    { "Recreate.Service.Account", "AccountNameManager", "MarkDisplayNameChanged", "get_isDisplayNameChanged", false },
    { "Recreate.Service.Personalization", "AvatarSettingManager", "MarkPortraitChanged", "get_isPortraitChanged", false },
};

void SkipFirstLaunchProfileSteps() {
    auto* rt = Il2cpp();
    if (!rt) return;
    for (ProfileStep& step : g_profileSteps) {
        if (step.done) continue;
        void* manager = AutoSingleton(step.ns, step.className);
        if (!manager) continue;
        step.done = true;
        rt->CallObjectGetter(manager, step.markMethod);
        PaLog("[PA-Offline] %s.%s() -> %s=%d", step.className, step.markMethod, step.doneGetter + 4,
              ReadBoolGetter(manager, step.doneGetter));
    }
}

std::string PreferredPersonaName() {
    std::string stored = pa::state::StoredDisplayName();
    if (!stored.empty()) return stored;
    if (Backend()) {
        char buf[128] = {};
        if (Backend()->GetPersonaName(buf, sizeof(buf)) && buf[0]) return std::string(buf);
    }
    return {};
}

bool IsMachineOrDefaultName(const std::string& name) {
    if (name.empty() || name == "<null>" || name == "Player") return true;
    char comp[MAX_COMPUTERNAME_LENGTH + 1] = {};
    DWORD len = MAX_COMPUTERNAME_LENGTH + 1;
    if (GetComputerNameA(comp, &len) && _stricmp(name.c_str(), comp) == 0) return true;
    return false;
}

void RestoreStoredDisplayName() {
    auto* rt = Il2cpp();
    if (!rt) return;
    std::string target = PreferredPersonaName();
    if (target.empty()) return;
    void* names = AutoSingleton("Recreate.Service.Account", "AccountNameManager");
    if (!names) return;
    void* curObj = rt->CallObjectGetter(names, "get_displayName");
    char curBuf[128] = {};
    if (curObj) rt->StringToUtf8(curObj, curBuf, sizeof(curBuf));
    std::string cur(curBuf);
    if (g_nameRestored && !IsMachineOrDefaultName(cur)) return;
    if (cur == target && g_nameRestored) return;
    g_nameRestored = true;
    bool ok = rt->CallMethodWithObject(names, "set_displayName", rt->NewString(target.c_str()));
    rt->CallObjectGetter(names, "MarkDisplayNameChanged");
    PaLog("[PA-Offline] Applied display name '%s' (was '%s') %s", target.c_str(), cur.c_str(), ok ? "" : "(FAILED)");
}

std::string Base64Url(const std::string& in) {
    static const char* kAlphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    std::string out;
    size_t i = 0;
    for (; i + 2 < in.size(); i += 3) {
        uint32_t v = ((uint8_t)in[i] << 16) | ((uint8_t)in[i + 1] << 8) | (uint8_t)in[i + 2];
        out += kAlphabet[(v >> 18) & 63]; out += kAlphabet[(v >> 12) & 63];
        out += kAlphabet[(v >> 6) & 63];  out += kAlphabet[v & 63];
    }
    if (i + 1 == in.size()) {
        uint32_t v = (uint8_t)in[i] << 16;
        out += kAlphabet[(v >> 18) & 63]; out += kAlphabet[(v >> 12) & 63];
    } else if (i + 2 == in.size()) {
        uint32_t v = ((uint8_t)in[i] << 16) | ((uint8_t)in[i + 1] << 8);
        out += kAlphabet[(v >> 18) & 63]; out += kAlphabet[(v >> 12) & 63]; out += kAlphabet[(v >> 6) & 63];
    }
    return out;
}

std::string BuildLocalJwt(const std::string& accountId) {
    constexpr long long kExpiry = 4102444800LL;
    std::string header = "{\"alg\":\"none\",\"typ\":\"JWT\"}";
    std::string payload = "{\"accountId\":\"" + accountId + "\",\"iss\":\"refix-local\",\"exp\":" + std::to_string(kExpiry) + "}";
    return Base64Url(header) + "." + Base64Url(payload) + ".";
}

void TryCompleteLazyResult(void* obj, const char* fieldName, void* result) {
    auto* rt = Il2cpp();
    if (!rt || !obj) return;
    void* lazy = nullptr;
    if (!rt->GetField(obj, fieldName, &lazy) || !lazy) return;
    void* completion = nullptr;
    rt->GetField(lazy, "completionSource", &completion);
    if (completion) {
        rt->CallMethodWithObject(completion, "TrySetResult", result);
    }
}

void InstallLocalCredentials() {
    if (g_credentialsInstalled || g_effectiveProfileId.empty()) return;
    auto* rt = Il2cpp();
    if (!rt) return;
    void* login = AutoSingleton("Recreate.Scripts.Network.Account", "LoginManagerAsync");
    void* klassResult = rt->FindClass("Recreate.Scripts.Network.Account", "AccountLoginResult");
    if (!login || !klassResult) return;
    g_credentialsInstalled = true;

    void* result = rt->NewObject(klassResult);
    if (!result) return;
    uint64_t sidNum = Backend() ? Backend()->GetLocalSteamId() : 0;
    std::string steamIdStr = std::to_string(sidNum);
    int32_t code = 1;
    int64_t jwtVer = 1;
    double refreshDelay = 86400.0;
    int64_t nowSec = (int64_t)time(nullptr);
    int64_t prevSec = nowSec - 60;
    bool isReg = false;
    void* jwt = rt->NewString(BuildLocalJwt(g_effectiveProfileId).c_str());
    void* accountId = rt->NewString(g_effectiveProfileId.c_str());
    void* platformId = rt->NewString(steamIdStr.c_str());
    void* sessionId = rt->NewString("refix-local-session");
    void* loginSessionId = rt->NewString("refix-local-login");
    void* region = rt->NewString("us-east-1");
    bool ok = rt->SetField(result, "code", &code) &&
              rt->SetField(result, "jwtVer", &jwtVer) &&
              rt->SetField(result, "jwtRefreshDelay", &refreshDelay) &&
              rt->SetField(result, "now", &nowSec) &&
              rt->SetField(result, "prevLoginTimeSec", &prevSec) &&
              rt->SetField(result, "isRegister", &isReg) &&
              rt->SetFieldReference(result, "jwt", jwt) &&
              rt->SetFieldReference(result, "accountId", accountId) &&
              rt->SetFieldReference(result, "platformId", platformId) &&
              rt->SetFieldReference(result, "sessionId", sessionId) &&
              rt->SetFieldReference(result, "loginSessionId", loginSessionId) &&
              rt->SetFieldReference(result, "region", region) &&
              rt->SetFieldReference(login, "m_prevLoginResult", result);
    rt->SetFieldReference(login, "prevQueueSuccessResult", result);
    rt->CallObjectGetter(login, "InitStepAuth");
    rt->CallMethodWithObject(login, "InitStepPostAuth", nullptr);
    rt->CallMethodWithObject(login, "InitStepPostLogin", nullptr);
    TryCompleteLazyResult(login, "m_StepAuthLazy", result);
    TryCompleteLazyResult(login, "m_StepPostAuthLazy", result);
    TryCompleteLazyResult(login, "m_StepPostLoginLazy", result);
    rt->CallMethodWithObject(login, "OnLoginResult", result);
    void* jwtReadback = nullptr;
    rt->GetField(result, "jwt", &jwtReadback);
    ok = ok && jwtReadback == jwt;
    PaLog("[PA-Offline] Local login credentials %s (accountId=%s)", ok ? "installed" : "FAILED",
          g_effectiveProfileId.c_str());
}

void* BuildLocalConfigResult(void* klassResult) {
    auto* rt = Il2cpp();
    if (!rt) return nullptr;
    void* result = rt->NewObject(klassResult);
    if (!result) return nullptr;
    pa::services::ClientConfig config = pa::services::LocalClientConfig("");
    int32_t succeeded = 0;
    bool ok = rt->SetFieldReference(result, "code", rt->NewString("0")) &&
              rt->SetFieldReference(result, "envName", rt->NewString("PartyAnimals")) &&
              rt->SetFieldReference(result, "gatewayRegion", rt->NewString(config.gatewayRegion.c_str())) &&
              rt->SetField(result, "status", &succeeded);
    for (const auto& [field, url] : config.urls) {
        ok = rt->SetFieldReference(result, field.c_str(), rt->NewString(url.c_str())) && ok;
    }
    return ok ? result : nullptr;
}

void CompleteClientConfig() {
    if (g_configCompleted || !g_credentialsInstalled) return;
    auto* rt = Il2cpp();
    if (!rt) return;
    void* retriever = AutoSingleton("Recreate.Scripts.Network.Account", "ConfigAsyncRetriever");
    void* klassResult = rt->FindClass("Recreate.Scripts.Network.Account", "ConfigRetrieverResult");
    if (!retriever || !klassResult) return;

    void* lazy = nullptr;
    rt->GetField(retriever, "m_ConfigLazy", &lazy);
    if (!lazy) {
        rt->CallObjectGetter(retriever, "InitConfigAsyncRetriever");
        rt->GetField(retriever, "m_ConfigLazy", &lazy);
    }
    void* completion = nullptr;
    if (lazy) rt->GetField(lazy, "completionSource", &completion);
    void* result = completion ? BuildLocalConfigResult(klassResult) : nullptr;
    bool ok = result && rt->CallMethodWithObject(completion, "TrySetResult", result);
    if (ok) g_configCompleted = true;
    PaLog("[PA-Offline] Client config %s (lazy=%p completionSource=%p)",
          ok ? "completed locally" : "could NOT be completed", lazy, completion);
}

void ConfigureGatewayRegion() {
    auto* rt = Il2cpp();
    if (!rt) return;
    void* klass = rt->FindClass("Recreate.Scripts.Network.GatewayConfig", "GatewayRegionConfig");
    void* rgnCfg = nullptr;
    if (klass) rt->GetStaticField(klass, "s_Singleton", &rgnCfg);
    if (!rgnCfg) rgnCfg = AutoSingleton("Recreate.Scripts.Network.GatewayConfig", "GatewayRegionConfig");
    if (!rgnCfg) return;
    int32_t curActual = -1;
    rt->GetField(rgnCfg, "m_ActualRegion", &curActual);
    if (g_gatewayConfigured && curActual == 4) return;
    g_gatewayConfigured = true;
    int32_t usEast = 4;
    bool init = true;
    bool ok = rt->SetField(rgnCfg, "m_ActualRegion", &usEast) &&
              rt->SetField(rgnCfg, "m_ExpectedRegion", &usEast) &&
              rt->SetField(rgnCfg, "m_LastSuccessLoginRegion", &usEast);
    rt->SetField(rgnCfg, "<initialized>k__BackingField", &init);
    rt->SetFieldReference(rgnCfg, "m_PrevLoginEndpointName", rt->NewString("us-east-1"));
    PaLog("[PA-Offline] GatewayRegionConfig Global_UsEast (4, was %d) %s", curActual, ok ? "applied" : "FAILED");
}

void TriggerAccountAndStoreFetch() {
    if (!g_credentialsInstalled || !g_gatewayConfigured || !g_configCompleted || !g_lanFlagApplied.load()) return;
    auto* rt = Il2cpp();
    if (!rt) return;

    void* hub = AutoSingleton("Recreate.Service.Infrastructure", "AccountDataHub");
    if (!hub) return;
    bool fetched = ReadBoolGetter(hub, "get_isDataFetched") == 1;
    if (!g_accountFetchTriggered) {
        g_accountFetchTriggered = true;
        if (!fetched) {
            rt->CallObjectGetter(hub, "FetchDataOnLoginAsync");
            PaLog("[PA-Offline] Triggered AccountDataHub.FetchDataOnLoginAsync()");
        }
    }
    if (!fetched) return;

    void* store = AutoSingleton("", "StoreManager");
    if (store) {
        void* parts = rt->CallObjectGetter(store, "get_productPartitions");
        int32_t partCount = parts ? ReadIntGetter(parts, "get_Count") : 0;
        int32_t dataState = ReadIntGetter(store, "get_dataState"); // Receiving=1, Received=2, Outdated=3, Failed=4

        if (!g_storeFetchTriggered && pa::state::IsRuntimeCatalogReady()) {
            g_storeFetchTriggered = true;
            if (partCount <= 0 && dataState != 1) {
                int32_t outdated = 3;
                rt->SetField(store, "m_DataState", &outdated);
                rt->CallObjectGetter(store, "CheckAndRefreshProducts");
                PaLog("[PA-Offline] Triggered StoreManager.CheckAndRefreshProducts() with live catalog (was %d partitions, state=%d)",
                      partCount, dataState);
            }
            void* mission = AutoSingleton("Recreate.Service.Mission", "MissionManager");
            if (mission && ReadBoolGetter(mission, "get_isPrimaryDataPrepared") == 0) {
                rt->CallObjectGetter(mission, "RequestPrimaryData");
                PaLog("[PA-Offline] Triggered MissionManager.RequestPrimaryData()");
            }
        }
        // Re-check once StoreManager finishes receiving so empty pre-catalog responses don't leave Store empty.
        if (g_storeFetchTriggered && !g_storeCatalogSyncedFetch && pa::state::IsRuntimeCatalogReady() && dataState != 1) {
            if (partCount > 0) {
                g_storeCatalogSyncedFetch = true;
                PaLog("[PA-Offline] StoreManager populated (%d partitions)", partCount);
            } else {
                g_storeCatalogSyncedFetch = true;
                int32_t outdated = 3;
                rt->SetField(store, "m_DataState", &outdated);
                rt->CallObjectGetter(store, "CheckAndRefreshProducts");
                PaLog("[PA-Offline] Re-triggered StoreManager.CheckAndRefreshProducts() after empty fetch");
            }
            if (void* inv = AutoSingleton("Recreate", "InventoryManager")) {
                rt->CallObjectGetter(inv, "RefreshAsync");
                PaLog("[PA-Offline] Refreshed InventoryManager after starter hero/item seed");
            }
        }
    }
}

void UpdateTrailBlazerState() {
    if (g_trailBlazerSucceeded) return;
    void* tb = AutoSingleton("Recreate.Scripts.Network.Account", "TrailBlazer");
    if (tb && ReadBoolGetter(tb, "get_isSuccess") == 1) {
        g_trailBlazerSucceeded = true;
    }
}

bool ApplyModeIfNeeded(int32_t target, const char* resetTag) {
    if (g_steamModeRestored.load()) return true;
    if (!g_klassGameInfo) g_klassGameInfo = Il2cpp() ? Il2cpp()->FindClass("Recreate", "StaticGameInfoAot") : nullptr;
    if (!g_klassGameInfo) return false;
    int32_t current = -1;
    if (!Il2cpp()->GetStaticField(g_klassGameInfo, "m_ModeType", &current)) return false;

    if (!g_engaged.load()) {
        if (IsLoginFreeMode(current)) {
            PaLog("[PA-Offline] modeType already login-free (%d); nothing to change", current);
        } else {
            ApplyMode(current, target);
        }
        g_engagedTick.store(GetTickCount());
        g_engaged.store(true);
        return true;
    }

    if (current != target && !IsLoginFreeMode(current)) {
        if (resetTag) PaLog("[PA-Offline] modeType was %s (%d); applying", resetTag, current);
        ApplyMode(current, target);
    }
    return true;
}

} // namespace

void EnsureModeBeforeTrailBlazer() {
    if (!g_initialized.load()) return;
    int32_t target = g_targetMode.load();
    if (target == kModeDisabled) return;
    SeedStableFakeId();
    ApplyModeIfNeeded(target, "active before TrailBlazer");
}

void LogLoadingGate(void* menuSceneLoader) {
    auto* rt = Il2cpp();
    if (!rt) return;
    void* tb = AutoSingleton("Recreate.Scripts.Network.Account", "TrailBlazer");
    void* aa = AutoSingleton("", "AAInitializer");
    void* phase = AutoSingleton("Recreate", "LaunchUiPhase");
    int32_t mode = -1;
    if (g_klassGameInfo) rt->GetStaticField(g_klassGameInfo, "m_ModeType", &mode);
    PaLog("[PA-Offline] LoadingGate: modeType=%d | TrailBlazer(%p) world=%d ping=%d config=%d auth=%d aux=%d "
          "isSuccess=%d busy=%d | AAInitializer(%p) state=%d initialized=%d hotUpdateComplete=%d hotUpdateSuccess=%d "
          "| existInterruption=%d | uiPhase=%d",
          mode, tb, ReadIntGetter(tb, "get_worldResult"), ReadIntGetter(tb, "get_pingResult"),
          ReadIntGetter(tb, "get_configResult"), ReadIntGetter(tb, "get_authResult"), ReadIntGetter(tb, "get_auxResult"),
          ReadBoolGetter(tb, "get_isSuccess"), ReadBoolGetter(tb, "get_isBusy"),
          aa, ReadIntGetter(aa, "get_state"), ReadBoolGetter(aa, "get_initialized"),
          ReadBoolGetter(aa, "get_hotUpdateComplete"), ReadBoolGetter(aa, "get_hotUpdateSuccess"),
          ReadBoolGetter(menuSceneLoader, "get_existInterruption"), ReadIntGetter(phase, "get_uiPhase"));
}

void Initialize() {
    char val[32] = {};
    GetPrivateProfileStringA("P2P", "OfflineModeType", "p2p", val, sizeof(val), IniPath().c_str());
    int32_t mode = ParseMode(val);
    g_targetMode.store(mode);
    g_finished.store(mode == kModeDisabled);
    char profile[128] = {};
    GetPrivateProfileStringA("P2P", "OfflineProfileId", "", profile, sizeof(profile), IniPath().c_str());
    g_profileId = profile;
    g_initialized.store(true);
    PaLog("[PA-Offline] OfflineModeType=%s (%s), OfflineProfileId=%s", val,
          mode == kModeDisabled ? "disabled" : "enabled",
          g_profileId.empty() ? "<fake_SteamID64>" : g_profileId.c_str());
}

void Tick() {
    if (!g_initialized.load() || g_finished.load()) return;
    int32_t target = g_targetMode.load();
    SeedStableFakeId();
    if (!ResolveClasses()) return;

    void* getter = nullptr;
    if (!Il2cpp()->GetStaticField(g_klassInjection, "flowNodeGetter", &getter) || !getter) return;

    ApplyModeIfNeeded(target, "reset");
    if (GetTickCount() - g_engagedTick.load() > kMonitorWindowMs) g_finished.store(true);
}

void MainThreadTick() {
    if (!g_engaged.load() || !pa::hooks::IsHotUpdateFinished()) return;
    // Always let runtime catalog sync check ConfigDataManager & Shop tabs on main thread first
    pa::state::SyncRuntimeCatalogOnMainThread();
    if (g_mainThreadDone.load()) return;
    static DWORD s_lastStepTick = 0;
    DWORD now = GetTickCount();
    if (now - s_lastStepTick < 100) return;
    s_lastStepTick = now;
    RestoreStoredDisplayName();
    ConfigureGatewayRegion();
    ApplyLanFlag();
    SkipFirstLaunchProfileSteps();
    UpdateTrailBlazerState();
    if (!g_trailBlazerSucceeded) return;
    // Restore Steam modeType (6) once TrailBlazer succeeds so PurchaseManager registers MicroTxn & currency.
    if (!g_steamModeRestored.load()) {
        auto* rt = Il2cpp();
        if (rt) {
            void* kSgi = rt->FindClass("Recreate", "StaticGameInfoAot");
            if (!kSgi) kSgi = rt->FindClass("", "StaticGameInfoAot");
            if (!kSgi) kSgi = rt->FindClass("", "StaticGameInfo");
            int32_t steamMode = 6;
            bool ok = false;
            if (kSgi) {
                if (void* mSet = rt->FindMethod(kSgi, "set_modeType", 1)) {
                    void* args[1] = { &steamMode };
                    void* exc = nullptr;
                    rt->InvokeMethod(mSet, nullptr, args, &exc);
                    ok = (exc == nullptr);
                }
                if (!ok) ok = rt->SetStaticField(kSgi, "m_ModeType", &steamMode);
            }
            if (ok) {
                g_steamModeRestored.store(true);
                g_finished.store(true);
                PaLog("[PA-Offline] Restored modeType=6 (Steam) post-TrailBlazer for PurchaseManager/Steam");
            }
        }
    }
    InstallLocalCredentials();
    CompleteClientConfig();
    TriggerAccountAndStoreFetch();
    if (g_lanFlagApplied.load() && g_profileSteps[0].done && g_profileSteps[1].done &&
        g_nameRestored && g_gatewayConfigured && g_credentialsInstalled && g_configCompleted &&
        g_accountFetchTriggered && g_storeFetchTriggered && g_storeCatalogSyncedFetch) {
        g_mainThreadDone.store(true);
    }
}

bool IsEngaged() { return g_engaged.load(); }
bool IsFinished() { return g_finished.load(); }

} // namespace pa::offline
