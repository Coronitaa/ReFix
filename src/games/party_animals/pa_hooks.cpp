#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "pa_hooks.h"
#include "pa_mod_context.h"
#include "pa_offline.h"
#include "pa_p2p_sync.h"
#include "pa_rooms.h"
#include "pa_services.h"
#include "pa_state.h"
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <set>
#include <string>

namespace pa::hooks {

namespace {

constexpr DWORD kPostTransitionProbeDelaysMs[] = { 500, 3000, 8000, 15000, 30000, 45000, 60000 };
constexpr int kPostTransitionProbeCount = sizeof(kPostTransitionProbeDelaysMs) / sizeof(kPostTransitionProbeDelaysMs[0]);
constexpr int kFirstScreenCameraSafeguardProbe = 2;
constexpr DWORD kWatcherPollMs = 10;
constexpr DWORD kWatchdogDelayMs = 25000;
constexpr uintptr_t kWorldSelectInterruption = 9;
constexpr int kTrivialBodyMaxBytes = 8;

std::atomic<bool> g_running{ false };
HANDLE g_hWatcherThread = nullptr;

std::atomic<void*> g_pMenuSceneLoaderInstance{ nullptr };
std::atomic<void*> g_pSelectServerPaneUiInstance{ nullptr };
std::atomic<void*> g_pWallBreakerInstance{ nullptr };
std::atomic<void*> g_pSoundManagerInstance{ nullptr };
std::atomic<bool> s_hasTransitioned{ false };
std::atomic<bool> s_interruptionSeen{ false };
std::atomic<DWORD> s_interruptionTime{ 0 };
std::atomic<bool> s_pendingMainThreadTransition{ false };
std::atomic<bool> s_selectServerViewSeen{ false };
std::atomic<DWORD> s_transitionTick{ 0 };
std::atomic<int> s_nextPostTransitionProbe{ 0 };
std::atomic<bool> s_probeCameraSafeguard{ false };
std::atomic<bool> s_offlineProbesArmed{ false };

typedef void (*fn_SelectServer_OnApplyButtonClick_t)(void* self, void* method);
fn_SelectServer_OnApplyButtonClick_t g_orig_SelectServer_OnApplyButtonClick = nullptr;

typedef void (*fn_SelectServer_OnCellViewSelect_t)(void* self, void* cellView, int dataIndex, void* method);
fn_SelectServer_OnCellViewSelect_t g_orig_SelectServer_OnCellViewSelect = nullptr;

typedef void (*fn_SoundManager_FixedUpdate_t)(void* self, void* method);
fn_SoundManager_FixedUpdate_t g_orig_SoundManager_FixedUpdate = nullptr;

typedef void (*fn_MenuSceneLoader_Awake_t)(void* self, void* method);
fn_MenuSceneLoader_Awake_t g_orig_MenuSceneLoader_Awake = nullptr;

typedef void (*fn_MenuSceneLoader_RequestInterruption_t)(void* self, void* interruption, void* arg2, void* method);
fn_MenuSceneLoader_RequestInterruption_t g_orig_MenuSceneLoader_RequestInterruption = nullptr;

typedef bool (*fn_P2PRoomUtils_IsP2PMode_t)(void* method);
fn_P2PRoomUtils_IsP2PMode_t g_orig_P2PRoomUtils_IsP2PMode = nullptr;

typedef void (*fn_WallBreaker_Awake_t)(void* self, void* method);
fn_WallBreaker_Awake_t g_orig_WallBreaker_Awake = nullptr;

typedef bool (*fn_Bridge_GetBool_t)(void* selfOrMethod, void* method);
fn_Bridge_GetBool_t g_orig_Bridge_IsLaunchAnimationDone = nullptr;

typedef void (*fn_TrailBlazer_Start_t)(void* self, void* a1, void* a2, void* a3, void* a4, void* method);
fn_TrailBlazer_Start_t g_orig_TrailBlazer_Start = nullptr;

typedef void (*fn_ConnectRoomHelper_InvokeOnCreateRoomFinished_t)(void* self, void* statusObj, void* method);
fn_ConnectRoomHelper_InvokeOnCreateRoomFinished_t g_orig_ConnectRoomHelper_InvokeOnCreateRoomFinished = nullptr;

typedef void (*fn_MapsLoopController_StartGame_t)(void* self, void* method);
fn_MapsLoopController_StartGame_t g_orig_MapsLoopController_StartGame = nullptr;

typedef void (*fn_MapsLoopController_LoadNextMapActionImpl_t)(void* self, void* method);
fn_MapsLoopController_LoadNextMapActionImpl_t g_orig_MapsLoopController_LoadNextMapActionImpl = nullptr;

typedef void (*fn_CharacterListManager_AddControlledCharacter_t)(void* self, void* mainController, void* method);
fn_CharacterListManager_AddControlledCharacter_t g_orig_CharacterListManager_AddControlledCharacter = nullptr;

typedef void (*fn_ClientSlideOutController_SetIsReady_t)(void* self, uint8_t value, void* method);
fn_ClientSlideOutController_SetIsReady_t g_orig_ClientSlideOutController_SetIsReady = nullptr;

typedef void (*fn_BaseGameController_SetNewAdded_t)(void* self, void* method);
fn_BaseGameController_SetNewAdded_t g_orig_BaseGameController_SetNewAddedMainControllersState_LocalGame = nullptr;

typedef void (*fn_EventSender_SendClientToServerEvent_t)(int32_t eventId, void* msgStr, void* method);
fn_EventSender_SendClientToServerEvent_t g_orig_EventSender_SendClientToServerEvent = nullptr;

std::atomic<bool> s_pendingLocalGameUiShow{ false };
std::atomic<bool> s_localGameUiShown{ false };
void TryShowLocalGameUiOnMainThread();
void LaunchLocalRoomFromCreateRoom();
void* GetLocalGameUiSingleton();
void* GetConfigDataManager();
void* FindLoopControllerMethod(void* self, const char* name, int argc);
void TickLocalScheduleJob();

bool ReadIniBool(const char* section, const char* key, bool defaultValue) {
    char dir[MAX_PATH] = {};
    if (!Backend() || !Backend()->GetExeDir(dir, sizeof(dir))) return defaultValue;
    std::string ini = std::string(dir) + "\\ReFix.ini";
    char val[32] = {};
    GetPrivateProfileStringA(section, key, defaultValue ? "true" : "false", val, sizeof(val), ini.c_str());
    return (_stricmp(val, "true") == 0 || strcmp(val, "1") == 0 || _stricmp(val, "yes") == 0);
}

void ArmPostTransitionProbes(bool cameraSafeguard) {
    s_probeCameraSafeguard.store(cameraSafeguard);
    s_nextPostTransitionProbe.store(0);
    s_transitionTick.store(GetTickCount() | 1);
}

void* GetMenuSceneLoaderInstance() {
    void* inst = g_pMenuSceneLoaderInstance.load();
    if (inst) return inst;
    auto* rt = Il2cpp();
    if (!rt) return nullptr;
    inst = rt->FindFirstObjectOfType("", "MenuSceneLoader");
    if (!inst) inst = rt->FindFirstObjectOfType("Recreate", "MenuSceneLoader");
    if (inst) g_pMenuSceneLoaderInstance.store(inst);
    return inst;
}

void* GetWallBreakerInstance() {
    void* inst = g_pWallBreakerInstance.load();
    if (inst) return inst;
    auto* rt = Il2cpp();
    if (!rt) return nullptr;
    void* klass = rt->FindClass("HeoUi.Launch", "WallBreaker");
    if (klass && rt->GetStaticField(klass, "s_Singleton", &inst) && inst) {
        g_pWallBreakerInstance.store(inst);
        return inst;
    }
    inst = rt->FindFirstObjectOfType("HeoUi.Launch", "WallBreaker");
    if (inst) g_pWallBreakerInstance.store(inst);
    return inst;
}

void* GetNavigatorBridgeInstance() {
    auto* rt = Il2cpp();
    if (!rt) return nullptr;
    void* klassNav = rt->FindClass("Recreate", "NemoLandNavigatorBridge");
    if (!klassNav) return nullptr;
    void* mGet = rt->FindMethod(klassNav, "get_bridge", 0);
    if (!mGet || !rt->GetMethodCodeFromMethod(mGet)) return nullptr;
    void* exc = nullptr;
    void* res = rt->InvokeMethod(mGet, nullptr, nullptr, &exc);
    return exc ? nullptr : res;
}

void* ResolveBridgeMethod(void* bridgeInst, const char* methodName) {
    auto* rt = Il2cpp();
    if (!rt || !bridgeInst) return nullptr;
    void* klassIface = rt->FindClass("Recreate", "INemoLandNavigatorBridge");
    void* intfMethod = klassIface ? rt->FindMethod(klassIface, methodName, 0) : nullptr;
    void* resolved = rt->ResolveConcreteMethod(bridgeInst, intfMethod, nullptr, methodName);
    if (resolved && rt->GetMethodCodeFromMethod(resolved)) return resolved;
    void* kConc = rt->GetObjectClass(bridgeInst);
    if (!kConc) return nullptr;
    std::string explicitName = std::string("Recreate.INemoLandNavigatorBridge.") + methodName;
    void* m = rt->FindMethod(kConc, explicitName.c_str(), 0);
    return (m && rt->GetMethodCodeFromMethod(m)) ? m : nullptr;
}

bool InvokeBridgeMethod(void* bridgeInst, const char* methodName) {
    auto* rt = Il2cpp();
    void* m = ResolveBridgeMethod(bridgeInst, methodName);
    if (!rt || !m) return false;
    void* exc = nullptr;
    rt->InvokeMethod(m, bridgeInst, nullptr, &exc);
    if (!exc) PaLog("[PA-Hooks] NemoLandNavigatorBridge.%s() executed", methodName);
    return !exc;
}

void LogNavigatorBridgeState(const char* label) {
    auto* rt = Il2cpp();
    void* bridgeInst = GetNavigatorBridgeInstance();
    PaLog("[PA-Hooks] NemoLand bridge state (%s): instance=%p", label, bridgeInst);
    if (!rt || !bridgeInst) return;
    rt->LogObjectClass("  bridge class", bridgeInst);
    for (const char* getter : { "get_isLoaded", "get_isLaunchAnimationDone", "get_isTravelStateInProgress", "get_isTravelStateCompleted" }) {
        void* m = ResolveBridgeMethod(bridgeInst, getter);
        if (!m) continue;
        void* exc = nullptr;
        void* boxed = rt->InvokeMethod(m, bridgeInst, nullptr, &exc);
        if (!exc && boxed) {
            bool v = *(bool*)((uint8_t*)boxed + sizeof(void*) * 2);
            PaLog("[PA-Hooks]   bridge.%s = %s", getter, v ? "true" : "false");
        }
    }
}

bool ActivateP2PModeInternal() {
    auto* rt = Il2cpp();
    if (!rt) return false;
    void* attached = rt->ThreadAttach();

    void* klassUtils = rt->FindClass("Recreate.Scripts.Network.P2PRoom", "P2PRoomUtils");
    if (!klassUtils) {
        rt->ThreadDetach(attached);
        return false;
    }

    bool success = false;
    void* methodOpenP2P = rt->FindMethod(klassUtils, "OpenP2PMode", 0);
    if (methodOpenP2P) {
        void* exc = nullptr;
        rt->InvokeMethod(methodOpenP2P, nullptr, nullptr, &exc);
        if (!exc) {
            PaLog("[PA-Hooks] P2PRoomUtils.OpenP2PMode() executed successfully");
            success = true;
        }
    }

    bool useFakeData = (Backend() ? Backend()->GetHttpPort() == 0 : true);
    if (rt->SetStaticField(klassUtils, "useFakeData", &useFakeData)) {
        PaLog("[PA-Hooks] P2PRoomUtils.useFakeData set to %s", useFakeData ? "true" : "false");
    }

    bool isP2P = false;
    if (rt->InvokeStaticBoolGetter(klassUtils, "IsP2PMode", &isP2P)) {
        PaLog("[PA-Hooks] P2PRoomUtils.IsP2PMode() status: %s", isP2P ? "TRUE" : "FALSE");
    }

    rt->ThreadDetach(attached);
    return success;
}

static std::atomic<bool> s_hotUpdateLoadFinished{ false };
static std::atomic<DWORD> s_hotUpdateGateWaitStart{ 0 };
static std::atomic<bool> s_enteredGateApplied{ false };

typedef void (*fn_HotUpdateAssemblyGate_MarkLoadFinished_t)(void* method);
static fn_HotUpdateAssemblyGate_MarkLoadFinished_t g_orig_HotUpdateAssemblyGate_MarkLoadFinished = nullptr;

typedef uint8_t (*fn_HotUpdateNode_Predicate_t)(void* self, void* method);
static fn_HotUpdateNode_Predicate_t g_orig_HotUpdateNode_Predicate = nullptr;

void Hooked_HotUpdateAssemblyGate_MarkLoadFinished(void* method) {
    if (g_orig_HotUpdateAssemblyGate_MarkLoadFinished) {
        g_orig_HotUpdateAssemblyGate_MarkLoadFinished(method);
    }
    s_hotUpdateLoadFinished.store(true);
    PaLog("[PA-Hooks] HotUpdateAssemblyGate.MarkLoadFinished -> all hot-update assemblies ready");
}

uint8_t Hooked_HotUpdateNode_WaitPredicate(void* self, void* method) {
    uint8_t ready = g_orig_HotUpdateNode_Predicate ? g_orig_HotUpdateNode_Predicate(self, method) : 1;
    if (!ready) return 0;
    if (s_hotUpdateLoadFinished.load()) return 1;

    // Allow immediate exit if HotUpdateManager hit a terminal failure phase (8).
    if (void* mgr = AutoSingleton("Recreate", "HotUpdateManager")) {
        if (ReadIntGetter(mgr, "get_phase") == 8) {
            s_hotUpdateLoadFinished.store(true);
            return 1;
        }
    }

    DWORD now = GetTickCount();
    if (now == 0) now = 1;
    DWORD expected = 0;
    s_hotUpdateGateWaitStart.compare_exchange_strong(expected, now);
    if (now - s_hotUpdateGateWaitStart.load() < 20000) {
        return 0;
    }
    PaLog("[PA-Hooks] HotUpdateNode gate timeout (20s); releasing login flow");
    s_hotUpdateLoadFinished.store(true);
    return 1;
}

bool SetCanEnterNemoLandOnInstance(void* instance, bool canEnter) {
    if (canEnter && !s_hotUpdateLoadFinished.load()) return false;
    auto* rt = Il2cpp();
    if (!rt || !instance) return false;
    void* attached = rt->ThreadAttach();
    void* klassLoader = rt->FindClass("", "MenuSceneLoader");
    if (!klassLoader) klassLoader = rt->FindClass("Recreate", "MenuSceneLoader");
    if (!klassLoader) {
        rt->ThreadDetach(attached);
        return false;
    }
    auto callBoolSetter = [&](const char* name, bool val) {
        void* m = rt->FindMethod(klassLoader, name, 1);
        if (!m) return;
        void* args[1] = { &val };
        void* exc = nullptr;
        rt->InvokeMethod(m, instance, args, &exc);
    };
    callBoolSetter("set_canEnterNemoLand", canEnter);
    callBoolSetter("set_platformInitSuccess", true);
    callBoolSetter("set_isAwakeComplete", true);
    callBoolSetter("set_existInterruption", false);
    rt->ThreadDetach(attached);
    return true;
}

void DispatchUiPhaseToObject(void* obj, int32_t phase) {
    auto* rt = Il2cpp();
    if (!rt || !obj) return;
    void* m = rt->ResolveConcreteMethod(obj, nullptr, nullptr, "OnUiPhaseChanged");
    if (!m || !rt->GetMethodCodeFromMethod(m)) return;
    void* args[1] = { &phase };
    void* exc = nullptr;
    rt->InvokeMethod(m, obj, args, &exc);
}

void DispatchUiPhaseToAllCallbacks(int phase) {
    auto* rt = Il2cpp();
    if (!rt) return;
    if (void* wb = GetWallBreakerInstance()) DispatchUiPhaseToObject(wb, phase);
    if (void* ss = g_pSelectServerPaneUiInstance.load()) DispatchUiPhaseToObject(ss, phase);
    if (void* dep = rt->FindFirstObjectOfType("HeoUi.Launch.Departure", "DeparturePaneUi")) DispatchUiPhaseToObject(dep, phase);
    if (void* launch = rt->FindFirstObjectOfType("HeoUi.Launch", "LaunchUi")) DispatchUiPhaseToObject(launch, phase);
    if (void* prog = rt->FindFirstObjectOfType("HeoUi.Launch.TextProgress", "TextProgressPaneUi")) DispatchUiPhaseToObject(prog, phase);
}

void TransitionWallBreaker(void* wbInst) {
    auto* rt = Il2cpp();
    if (!rt || !wbInst) return;
    DispatchUiPhaseToObject(wbInst, 10);
    DispatchUiPhaseToObject(wbInst, 5);
    DispatchUiPhaseToObject(wbInst, 12);
    DispatchUiPhaseToObject(wbInst, 6);
    rt->CallObjectGetter(wbInst, "PlayEnterAnimationAsync");
    for (const char* field : { "uiBackgroundGo", "groundGo", "castMemberStayColliderGo", "cam" }) {
        void* go = nullptr;
        if (rt->GetField(wbInst, field, &go) && go) {
            rt->SetObjectActive(go, false);
        }
    }
    rt->SetObjectActive(wbInst, false);
}

void CompleteLoginFlowTree(void* loaderInst) {
    auto* rt = Il2cpp();
    if (!rt || !loaderInst) return;
    void* treeInst = nullptr;
    if (!rt->GetField(loaderInst, "m_LoginFlowTree", &treeInst) || !treeInst) return;
    void* klassTree = rt->FindClass("Recreate.LoginFlow", "LoginFlowTree");
    void* mComp = klassTree ? rt->FindMethod(klassTree, "OnTreeCompleted", 1) : nullptr;
    if (mComp && rt->GetMethodCodeFromMethod(mComp)) {
        int state = 5;
        void* args[1] = { &state };
        void* exc = nullptr;
        rt->InvokeMethod(mComp, treeInst, args, &exc);
    }
}

bool TransitionToMainMenuInternal() {
    auto* rt = Il2cpp();
    if (!rt) return false;
    void* attached = rt->ThreadAttach();
    bool anySuccess = false;

    void* loaderInst = GetMenuSceneLoaderInstance();
    rt->LogCameraInventory("pre-transition");
    LogNavigatorBridgeState("pre-transition");

    if (loaderInst) {
        SetCanEnterNemoLandOnInstance(loaderInst, true);
        CompleteLoginFlowTree(loaderInst);
    }

    DispatchUiPhaseToAllCallbacks(10);
    DispatchUiPhaseToAllCallbacks(5);
    DispatchUiPhaseToAllCallbacks(12);
    DispatchUiPhaseToAllCallbacks(6);

    if (void* wb = GetWallBreakerInstance()) {
        TransitionWallBreaker(wb);
        anySuccess = true;
    }

    const std::pair<const char*, const char*> launchViews[] = {
        { "HeoUi.Launch.Departure.View", "DeparturePaneUiView" },
        { "HeoUi.Launch.Splash.View", "SplashUiView" },
        { "HeoUi.Launch.SelectServer.View", "SelectServerPaneUiView" },
        { "HeoUi.Launch.TextProgress.View", "TextProgressPaneUiView" },
        { "HeoUi.Launch.View", "LaunchUiView" },
    };
    for (const auto& [ns, cls] : launchViews) {
        if (void* view = rt->FindFirstObjectOfType(ns, cls)) rt->SetObjectActive(view, false);
    }

    if (void* bridge = GetNavigatorBridgeInstance()) {
        if (InvokeBridgeMethod(bridge, "LoadHallScene")) anySuccess = true;
        if (InvokeBridgeMethod(bridge, "GoToRootZone")) anySuccess = true;
    }

    void* klassSound = rt->FindClass("", "SoundManager");
    if (!klassSound) klassSound = rt->FindClass("Recreate", "SoundManager");
    if (klassSound) {
        void* mPlayHall = rt->FindMethod(klassSound, "PlayHallOrRoomMusic", 0);
        if (mPlayHall && rt->GetMethodCodeFromMethod(mPlayHall)) {
            void* exc = nullptr;
            rt->InvokeMethod(mPlayHall, nullptr, nullptr, &exc);
        }
        if (void* soundInst = g_pSoundManagerInstance.load()) {
            rt->CallObjectGetter(soundInst, "EnterHall");
        }
    }

    DispatchUiPhaseToAllCallbacks(14);
    DispatchUiPhaseToAllCallbacks(7);
    ArmPostTransitionProbes(true);
    rt->ThreadDetach(attached);
    return anySuccess;
}

void ConnectToP2PAndEnterMainMenu(void* selectServerSelf) {
    if (s_hasTransitioned.exchange(true)) return;
    PaLog("[PA-Hooks] Transition Triggered: Configuring P2P & Entering MainMenu");
    ActivateP2PModeInternal();
    if (selectServerSelf && Il2cpp()) {
        Il2cpp()->CallObjectGetter(selectServerSelf, "Hide");
        void* viewInst = nullptr;
        if (Il2cpp()->GetField(selectServerSelf, "m_View", &viewInst) && viewInst) {
            Il2cpp()->SetObjectActive(viewInst, false);
        }
    }
    TransitionToMainMenuInternal();
}

void RunPostTransitionProbes() {
    static bool s_verboseHooks = ReadIniBool("P2P", "VerboseHooks", false);
    if (!s_verboseHooks) return;
    DWORD start = s_transitionTick.load();
    if (!start) return;
    int idx = s_nextPostTransitionProbe.load();
    if (idx >= kPostTransitionProbeCount) return;
    DWORD delay = kPostTransitionProbeDelaysMs[idx];
    if (GetTickCount() - start < delay) return;
    if (!s_nextPostTransitionProbe.compare_exchange_strong(idx, idx + 1)) return;

    char tag[64];
    snprintf(tag, sizeof(tag), "post-transition +%lums", delay);
    LogNavigatorBridgeState(tag);
    pa::offline::LogLoadingGate(GetMenuSceneLoaderInstance());
    if (Il2cpp()) {
        Il2cpp()->LogCameraInventory(tag);
        if (s_probeCameraSafeguard.load() && idx >= kFirstScreenCameraSafeguardProbe && !Il2cpp()->EnsureScreenCamera()) {
            PaLog("[PA-Hooks] Screen camera safeguard (%s): no camera activated", tag);
        }
    }
}

bool IsTrivialBody(const void* code) {
    const uint8_t* p = static_cast<const uint8_t*>(code);
    for (int i = 0; i < kTrivialBodyMaxBytes; ++i) {
        if (p[i] == 0xC3 || p[i] == 0xC2 || p[i] == 0xE9 || p[i] == 0xEB) return true;
    }
    return false;
}

bool Hooked_Bridge_IsLaunchAnimationDone(void* selfOrMethod, void* method) {
    if (g_orig_Bridge_IsLaunchAnimationDone) g_orig_Bridge_IsLaunchAnimationDone(selfOrMethod, method);
    return true;
}

bool Hooked_P2PRoomUtils_IsP2PMode(void* /*method*/) {
    return true;
}

void DrainPurchaseQueuesOnMainThread() {
    auto* rt = Il2cpp();
    if (!rt) return;

    uint64_t authOrderId = 0;
    bool authApproved = false;
    while (pa::state::PopSteamMicroTxnAuth(authOrderId, authApproved)) {
        void* pm = AutoSingleton("Recreate.Service.Store", "PurchaseManager");
        if (!pm) pm = AutoSingleton("", "PurchaseManager");
        if (!pm) {
            PaLog("[PA-Hooks] SteamMicroTxn queue: PurchaseManager singleton unavailable for orderId=%llu",
                  (unsigned long long)authOrderId);
            continue;
        }
        std::string oid = std::to_string(authOrderId);
        void* sArg = rt->NewString(oid.c_str());
        if (!sArg) continue;
        const char* methodName = authApproved ? "ConfirmSteamTransaction" : "CancelSteamTransaction";
        bool called = rt->CallMethodWithObject(pm, methodName, sArg);
        PaLog("[PA-Hooks] Dispatched PurchaseManager.%s(%s) -> %d", methodName, oid.c_str(), called ? 1 : 0);
    }

    uint64_t wsOrderId = 0;
    while (pa::state::PopPurchaseForSelfWs(wsOrderId)) {
        void* ws = AutoSingleton("Recreate.Service.Infrastructure", "WebsocketManager");
        if (!ws) ws = AutoSingleton("", "WebsocketManager");
        void* kWsMsg = rt->FindClass("Recreate.Service.Infrastructure", "WSMessage");
        if (!ws || !kWsMsg) {
            PaLog("[PA-Hooks] WS PurchaseForSelf queue unavailable (ws=%p kWsMsg=%p)", ws, kWsMsg);
            continue;
        }
        bool needCache = false;
        if (rt->GetField(ws, "m_NeedCacheMessage", &needCache) && needCache) {
            rt->CallObjectGetter(ws, "ReadyToReceiveMessage");
        }
        void* msg = rt->NewObject(kWsMsg);
        if (!msg) continue;
        if (void* mCtor = rt->FindMethod(kWsMsg, ".ctor", 0)) {
            void* exc = nullptr;
            rt->InvokeMethod(mCtor, msg, nullptr, &exc);
        }
        int32_t purchaseForSelfType = 34; // WSMessage.Type.PurchaseForSelf
        int64_t ts = (int64_t)time(nullptr);
        std::string payload = "{\"orderId\":" + std::string("\"") + std::to_string(wsOrderId) + "\"}";
        rt->SetField(msg, "type", &purchaseForSelfType);
        rt->SetField(msg, "timestamp", &ts);
        rt->SetFieldReference(msg, "data", rt->NewString(payload.c_str()));
        bool ok = rt->CallMethodWithObject(ws, "CallWSMessageReceivedCallbacks", msg);
        PaLog("[PA-Hooks] Pushed WS PurchaseForSelf orderId=%llu -> %d",
              (unsigned long long)wsOrderId, ok ? 1 : 0);
    }
}

void SyncNetworkStateCheckerOnMainThread() {
    static DWORD s_lastCheckMs = 0;
    DWORD now = GetTickCount();
    if (now - s_lastCheckMs < 500) return;
    s_lastCheckMs = now;

    auto* rt = Il2cpp();
    if (!rt || !rt->IsAvailable() || !pa::offline::IsFinished()) return;

    void* kNsc = rt->FindClass("Recreate.Scripts.Network.Utilities", "NetworkStateChecker");
    if (!kNsc) return;
    void* mGet = rt->FindMethod(kNsc, "get_singleton", 0);
    void* exc = nullptr;
    void* nsc = mGet ? rt->InvokeMethod(mGet, nullptr, nullptr, &exc) : nullptr;
    if (exc || !nsc) return;

    bool authed = false;
    int32_t state = 2; // NetworkState.Unknown
    rt->GetField(nsc, "m_Authed", &authed);
    rt->GetField(nsc, "m_State", &state);
    if (!authed || state != 0) {
        if (void* mConn = rt->FindMethod(kNsc, "Connected", 0)) {
            void* exc2 = nullptr;
            rt->InvokeMethod(mConn, nsc, nullptr, &exc2);
            PaLog("[PA-Hooks] NetworkStateChecker.Connected() called (was authed=%d state=%d exc=%p)",
                  authed ? 1 : 0, state, exc2);
        }
    }
}

void Hooked_SoundManager_FixedUpdate(void* self, void* method) {
    if (self) g_pSoundManagerInstance.store(self);
    if (g_orig_SoundManager_FixedUpdate) g_orig_SoundManager_FixedUpdate(self, method);
    if (s_hotUpdateLoadFinished.load() && !s_enteredGateApplied.exchange(true)) {
        if (void* loader = GetMenuSceneLoaderInstance()) {
            SetCanEnterNemoLandOnInstance(loader, true);
        }
    }
    if (s_pendingMainThreadTransition.exchange(false)) {
        ConnectToP2PAndEnterMainMenu(g_pSelectServerPaneUiInstance.load());
    }
    if (!pa::offline::IsFinished()) pa::offline::Tick();
    pa::offline::MainThreadTick();
    SyncNetworkStateCheckerOnMainThread();
    DrainPurchaseQueuesOnMainThread();
    TryShowLocalGameUiOnMainThread();
    TickLocalScheduleJob();
    RunPostTransitionProbes();
}

void Hooked_WallBreaker_Awake(void* self, void* method) {
    if (self) g_pWallBreakerInstance.store(self);
    if (g_orig_WallBreaker_Awake) g_orig_WallBreaker_Awake(self, method);
}

void Hooked_MenuSceneLoader_Awake(void* self, void* method) {
    if (self) g_pMenuSceneLoaderInstance.store(self);
    if (g_orig_MenuSceneLoader_Awake) g_orig_MenuSceneLoader_Awake(self, method);
    SetCanEnterNemoLandOnInstance(self, true);
}

void Hooked_MenuSceneLoader_RequestInterruption(void* self, void* interruption, void* arg2, void* method) {
    if (self) g_pMenuSceneLoaderInstance.store(self);
    if ((uintptr_t)interruption == kWorldSelectInterruption && !s_interruptionSeen.load()) {
        s_interruptionTime.store(GetTickCount());
        s_interruptionSeen.store(true);
    }
    if (g_orig_MenuSceneLoader_RequestInterruption) {
        g_orig_MenuSceneLoader_RequestInterruption(self, interruption, arg2, method);
    }
}

void Hooked_SelectServer_OnApplyButtonClick(void* self, void* method) {
    if (self) g_pSelectServerPaneUiInstance.store(self);
    if (pa::offline::IsEngaged() && g_orig_SelectServer_OnApplyButtonClick) {
        g_orig_SelectServer_OnApplyButtonClick(self, method);
        return;
    }
    ConnectToP2PAndEnterMainMenu(self);
}

void Hooked_SelectServer_OnCellViewSelect(void* self, void* cellView, int dataIndex, void* method) {
    if (self) g_pSelectServerPaneUiInstance.store(self);
    if (g_orig_SelectServer_OnCellViewSelect) {
        g_orig_SelectServer_OnCellViewSelect(self, cellView, dataIndex, method);
    }
}

void Hooked_TrailBlazer_Start(void* self, void* a1, void* a2, void* a3, void* a4, void* method) {
    pa::offline::EnsureModeBeforeTrailBlazer();
    if (g_orig_TrailBlazer_Start) g_orig_TrailBlazer_Start(self, a1, a2, a3, a4, method);
}

bool RunTransitionWatchdog() {
    if (s_hasTransitioned.load() || !s_interruptionSeen.load()) return s_hasTransitioned.load();
    DWORD elapsed = GetTickCount() - s_interruptionTime.load();
    if (elapsed <= kWatchdogDelayMs) return false;
    PaLog("[PA-Hooks] Auto-transition watchdog triggered (%lu ms)", elapsed);
    s_pendingMainThreadTransition.store(true);
    return true;
}

DWORD WINAPI PaWatcherThreadProc(LPVOID) {
    bool watchdogDone = false;
    while (g_running.load()) {
        bool engaged = pa::offline::IsEngaged();
        Sleep(engaged ? 200 : kWatcherPollMs);
        if (!g_running.load()) break;
        if (engaged && !s_offlineProbesArmed.exchange(true)) {
            ArmPostTransitionProbes(false);
        }
        bool selectServerStuck = g_pSelectServerPaneUiInstance.load() != nullptr || s_selectServerViewSeen.load();
        if ((!engaged || selectServerStuck) && !watchdogDone) watchdogDone = RunTransitionWatchdog();
        if (pa::offline::IsFinished() && ((engaged && !selectServerStuck) || watchdogDone)) break;
    }
    return 0;
}

void HookBridgeLaunchAnimationDone() {
    auto* rt = Il2cpp();
    void* klass = rt ? rt->FindClass("Recreate", "NemoLandNavigatorBridge") : nullptr;
    void* m = klass ? rt->FindMethod(klass, "get_isLaunchAnimationDone", 0) : nullptr;
    void* pCode = m ? rt->GetMethodCodeFromMethod(m) : nullptr;
    if (!pCode || !rt->IsCodeUniqueInClass(klass, m) || IsTrivialBody(pCode)) return;
    if (rt->QueueHook(pCode, (void*)&Hooked_Bridge_IsLaunchAnimationDone, (void**)&g_orig_Bridge_IsLaunchAnimationDone)) {
        PaLog("[PA-Hooks] Queued NemoLandNavigatorBridge.get_isLaunchAnimationDone hook at %p", pCode);
    }
}

void SyncRoomInfoMapsForLocalRoom() {
    auto* rt = Il2cpp();
    if (!rt) return;
    void* kSgi = rt->FindClass("", "StaticGameInfo");
    void* mGetRoom = kSgi ? rt->FindMethod(kSgi, "get_currentRoomInfo", 0) : nullptr;
    void* exc = nullptr;
    void* roomInfo = mGetRoom ? rt->InvokeMethod(mGetRoom, nullptr, nullptr, &exc) : nullptr;
    if (!roomInfo && kSgi) {
        void* kRoomInfo = rt->FindClass("", "RoomInfo");
        void* mCtor = kRoomInfo ? rt->FindMethod(kRoomInfo, ".ctor", 0) : nullptr;
        roomInfo = (kRoomInfo && mCtor) ? rt->NewObject(kRoomInfo) : nullptr;
        if (roomInfo) {
            void* eCtor = nullptr;
            rt->InvokeMethod(mCtor, roomInfo, nullptr, &eCtor);
            void* mSetRoom = rt->FindMethod(kSgi, "set_currentRoomInfo", 1);
            bool setOk = false;
            if (mSetRoom) {
                void* args[1] = { roomInfo };
                void* eSet = nullptr;
                rt->InvokeMethod(mSetRoom, nullptr, args, &eSet);
                setOk = (eSet == nullptr);
            }
            if (!setOk) setOk = rt->SetStaticReference(kSgi, "currentRoomInfo", roomInfo);
            if (!setOk) setOk = rt->SetStaticReference(kSgi, "m_CurrentRoomInfo", roomInfo);
            if (!setOk) setOk = rt->SetStaticReference(kSgi, "<currentRoomInfo>k__BackingField", roomInfo);
            void* readback = mGetRoom ? rt->InvokeMethod(mGetRoom, nullptr, nullptr, &exc) : nullptr;
            if (!readback) rt->GetStaticField(kSgi, "currentRoomInfo", &readback);
            PaLog("[PA-Hooks] Initialized StaticGameInfo.currentRoomInfo=%p (setOk=%d mSet=%p readback=%p)",
                  roomInfo, setOk ? 1 : 0, mSetRoom, readback);
        }
    }
    if (!roomInfo) {
        PaLog("[PA-Hooks] StaticGameInfo.get_currentRoomInfo still null (exc=%p)", exc);
        return;
    }

    auto readStrField = [&](const char* name) -> std::string {
        void* sObj = nullptr;
        if (!rt->GetField(roomInfo, name, &sObj) || !sObj) return {};
        char buf[256] = {};
        rt->StringToUtf8(sObj, buf, sizeof(buf));
        return std::string(buf);
    };

    std::string mapStr = readStrField("m_MapIndexListStr");
    std::string dispStr = readStrField("m_MapIndexListStrForDisplay");
    std::string cfgMode, cfgMaps, cfgRoomName;
    bool hasOwnRoom = pa::rooms::GetOwnRoomConfig(cfgMode, cfgMaps, cfgRoomName);
    PaLog("[PA-Hooks] currentRoomInfo(%p) maps='%s' displayMaps='%s' ownRoom=%d mode='%s' cfgMaps='%s'",
          roomInfo, mapStr.c_str(), dispStr.c_str(), hasOwnRoom ? 1 : 0, cfgMode.c_str(), cfgMaps.c_str());

    std::string targetMaps = !cfgMaps.empty() ? cfgMaps : (!mapStr.empty() ? mapStr : (!dispStr.empty() ? dispStr : "29"));
    if (!cfgMaps.empty() || mapStr.empty() || dispStr.empty()) {
        void* sMaps = rt->NewString(targetMaps.c_str());
        rt->CallMethodWithObject(roomInfo, "SetMapIndexListStr", sMaps);
        rt->CallMethodWithObject(roomInfo, "SetMapIndexListStrForDisplay", sMaps);
    }

    int32_t mapCount = 1;
    if (!targetMaps.empty()) {
        mapCount = 0;
        size_t pos = 0;
        while (pos < targetMaps.size()) {
            size_t sep = targetMaps.find(';', pos);
            std::string tok = (sep == std::string::npos) ? targetMaps.substr(pos) : targetMaps.substr(pos, sep - pos);
            if (!tok.empty()) ++mapCount;
            if (sep == std::string::npos) break;
            pos = sep + 1;
        }
        if (mapCount <= 0) mapCount = 1;
    }

    void* mTotal = rt->FindMethod(rt->GetObjectClass(roomInfo), "set_totalMapCount", 1);
    if (mTotal) {
        void* tArgs[1] = { &mapCount };
        void* tExc = nullptr;
        rt->InvokeMethod(mTotal, roomInfo, tArgs, &tExc);
    }
    if (!cfgRoomName.empty()) {
        rt->CallMethodWithObject(roomInfo, "set_roomName", rt->NewString(cfgRoomName.c_str()));
    }

    void* modeObj = nullptr;
    if (!cfgMode.empty()) {
        void* sMode = rt->NewString(cfgMode.c_str());
        if (void* kHu = rt->FindClass("", "HelperUtil")) {
            if (void* mGetBy = rt->FindMethod(kHu, "GetGameModeBy", 1)) {
                void* args[1] = { sMode };
                void* e = nullptr;
                modeObj = rt->InvokeMethod(mGetBy, nullptr, args, &e);
            }
        }
        if (!modeObj) {
            if (void* cfg = GetConfigDataManager()) {
                if (void* mGetBy = rt->FindMethod(rt->GetObjectClass(cfg), "GetGameModeBy", 1)) {
                    void* args[1] = { sMode };
                    void* e = nullptr;
                    modeObj = rt->InvokeMethod(mGetBy, cfg, args, &e);
                }
            }
        }
    }
    if (!modeObj && kSgi) {
        void* mGetMode = rt->FindMethod(kSgi, "get_accountSetGameMode", 0);
        modeObj = mGetMode ? rt->InvokeMethod(mGetMode, nullptr, nullptr, &exc) : nullptr;
        if (!modeObj) {
            void* kHu = rt->FindClass("", "HelperUtil");
            modeObj = kHu ? rt->CallObjectGetter(kHu, "get_defaultGameMode") : nullptr;
        }
    }
    if (modeObj && kSgi) {
        if (void* mSetMode = rt->FindMethod(kSgi, "set_accountSetGameMode", 1)) {
            void* args[1] = { modeObj };
            void* eMode = nullptr;
            rt->InvokeMethod(mSetMode, nullptr, args, &eMode);
            PaLog("[PA-Hooks] Set StaticGameInfo.accountSetGameMode=%p mode='%s' maps=%d (exc=%p)",
                  modeObj, cfgMode.c_str(), mapCount, eMode);
        }
    }
}

void* GetLocalGameUiSingleton() {
    auto* rt = Il2cpp();
    if (!rt) return nullptr;
    if (void* ui = AutoSingleton("HeoUi.LocalGame", "LocalGameUi")) return ui;
    void* kLocal = rt->FindClass("HeoUi.LocalGame", "LocalGameUi");
    void* mGet = kLocal ? rt->FindMethod(kLocal, "get_singleton", 0) : nullptr;
    if (!mGet && kLocal) {
        void* parent = rt->GetParentClass(kLocal);
        mGet = parent ? rt->FindMethod(parent, "get_singleton", 0) : nullptr;
    }
    if (!mGet) return nullptr;
    void* exc = nullptr;
    return rt->InvokeMethod(mGet, nullptr, nullptr, &exc);
}

void CopyStructProp(void* dst, void* src, const char* getter, const char* setter) {
    auto* rt = Il2cpp();
    if (!rt || !dst || !src) return;
    void* k = rt->GetObjectClass(src);
    void* mGet = k ? rt->FindMethod(k, getter, 0) : nullptr;
    void* mSet = k ? rt->FindMethod(k, setter, 1) : nullptr;
    if (!mGet || !mSet) return;
    void* exc = nullptr;
    void* boxed = rt->InvokeMethod(mGet, src, nullptr, &exc);
    if (!boxed || exc) return;
    void* arg[1] = { reinterpret_cast<uint8_t*>(boxed) + 16 };
    rt->InvokeMethod(mSet, dst, arg, &exc);
}

void* GetOrCreateLocalGamePanelData(void* kDirector, void* panelDict) {
    auto* rt = Il2cpp();
    if (!rt || !kDirector || !panelDict) return nullptr;
    void* kDict = rt->GetObjectClass(panelDict);
    void* mContains = kDict ? rt->FindMethod(kDict, "ContainsKey", 1) : nullptr;
    void* mGetItem = kDict ? rt->FindMethod(kDict, "get_Item", 1) : nullptr;
    void* mAdd = kDict ? rt->FindMethod(kDict, "Add", 2) : nullptr;
    if (!mContains || !mGetItem || !mAdd) return nullptr;

    int32_t localZone = 5;
    void* exc = nullptr;
    void* hasArgs[1] = { &localZone };
    void* hasBox = rt->InvokeMethod(mContains, panelDict, hasArgs, &exc);
    if (hasBox && !exc && (*reinterpret_cast<const uint8_t*>(reinterpret_cast<const char*>(hasBox) + 16) != 0)) {
        return rt->InvokeMethod(mGetItem, panelDict, hasArgs, &exc);
    }

    int32_t candidates[] = { 3, 2, 1 };
    void* sampleData = nullptr;
    for (int32_t z : candidates) {
        exc = nullptr;
        void* sArgs[1] = { &z };
        sampleData = rt->InvokeMethod(mGetItem, panelDict, sArgs, &exc);
        if (sampleData && !exc) break;
        sampleData = nullptr;
    }
    if (!sampleData) return nullptr;

    void* sRect = nullptr;
    void* sNav = nullptr;
    void* sCg = nullptr;
    rt->GetField(sampleData, "rectTransform", &sRect);
    rt->GetField(sampleData, "autoNavigatePanel", &sNav);
    rt->GetField(sampleData, "canvasGroup", &sCg);
    if (!sRect || !sNav || !sCg) return nullptr;

    void* parentTf = rt->CallObjectGetter(sRect, "get_parent");
    void* kGo = rt->FindClass("UnityEngine", "GameObject");
    void* mGoCtor = kGo ? rt->FindMethod(kGo, ".ctor", 1) : nullptr;
    void* mAddComp = kGo ? rt->FindMethod(kGo, "AddComponent", 1) : nullptr;
    void* go = (kGo && mGoCtor && mAddComp) ? rt->NewObject(kGo) : nullptr;
    if (!go) return nullptr;
    void* nameArg[1] = { rt->NewString("5.LocalGame") };
    rt->InvokeMethod(mGoCtor, go, nameArg, &exc);
    if (exc) return nullptr;

    void* tRect = rt->CallObjectGetter(sRect, "GetType");
    void* tNav = rt->CallObjectGetter(sNav, "GetType");
    void* tCg = rt->CallObjectGetter(sCg, "GetType");
    void* rectArg[1] = { tRect };
    void* navArg[1] = { tNav };
    void* cgArg[1] = { tCg };
    void* rect = tRect ? rt->InvokeMethod(mAddComp, go, rectArg, &exc) : nullptr;
    void* nav = tNav ? rt->InvokeMethod(mAddComp, go, navArg, &exc) : nullptr;
    void* cg = tCg ? rt->InvokeMethod(mAddComp, go, cgArg, &exc) : nullptr;
    if (!rect || !nav || !cg) return nullptr;

    if (void* mSetParent = rt->FindMethod(rt->GetObjectClass(rect), "SetParent", 2)) {
        bool worldPosStays = false;
        void* pArgs[2] = { parentTf, &worldPosStays };
        rt->InvokeMethod(mSetParent, rect, pArgs, &exc);
    }
    CopyStructProp(rect, sRect, "get_sizeDelta", "set_sizeDelta");
    CopyStructProp(rect, sRect, "get_localPosition", "set_localPosition");
    CopyStructProp(rect, sRect, "get_localEulerAngles", "set_localEulerAngles");
    CopyStructProp(rect, sRect, "get_localScale", "set_localScale");

    bool bTrue = true, bFalse = false;
    float zeroF = 0.0f;
    rt->SetField(nav, "navigateInEnabled", &bTrue);
    rt->SetField(nav, "canBeAttached", &bTrue);
    if (void* mFst = rt->FindMethod(rt->GetObjectClass(nav), "SetForceSelectTarget", 1)) {
        void* a[1] = { &bFalse };
        rt->InvokeMethod(mFst, nav, a, &exc);
    }
    if (void* mAst = rt->FindMethod(rt->GetObjectClass(nav), "SetAlwaysSelectTarget", 1)) {
        void* a[1] = { &bFalse };
        rt->InvokeMethod(mAst, nav, a, &exc);
    }
    if (void* mEn = rt->FindMethod(rt->GetObjectClass(nav), "set_enabled", 1)) {
        void* a[1] = { &bFalse };
        rt->InvokeMethod(mEn, nav, a, &exc);
    }
    void* kCg = rt->GetObjectClass(cg);
    if (void* mA = rt->FindMethod(kCg, "set_alpha", 1)) {
        void* a[1] = { &zeroF };
        rt->InvokeMethod(mA, cg, a, &exc);
    }
    if (void* mBr = rt->FindMethod(kCg, "set_blocksRaycasts", 1)) {
        void* a[1] = { &bFalse };
        rt->InvokeMethod(mBr, cg, a, &exc);
    }
    if (void* mInt = rt->FindMethod(kCg, "set_interactable", 1)) {
        void* a[1] = { &bFalse };
        rt->InvokeMethod(mInt, cg, a, &exc);
    }

    void* kData = rt->GetObjectClass(sampleData);
    void* newData = kData ? rt->NewObject(kData) : nullptr;
    if (!newData) return nullptr;
    rt->SetFieldReference(newData, "rectTransform", rect);
    rt->SetFieldReference(newData, "autoNavigatePanel", nav);
    rt->SetFieldReference(newData, "canvasGroup", cg);
    void* addArgs[2] = { &localZone, newData };
    rt->InvokeMethod(mAdd, panelDict, addArgs, &exc);
    PaLog("[PA-Hooks] Created 5.LocalGame panel container in UiPanelDirector (exc=%p)", exc);
    return newData;
}

void EnsureLocalGamePanelLoaded() {
    auto* rt = Il2cpp();
    if (!rt) return;
    void* kDirector = rt->FindClass("HeoUi.NemoLand", "UiPanelDirector");
    void* director = nullptr;
    void* panelDict = nullptr;
    if (!kDirector || !rt->GetStaticField(kDirector, "s_SingletonMonoBehaviour", &director) ||
        !rt->GetStaticField(kDirector, "s_PanelContainerDict", &panelDict) || !director || !panelDict) {
        PaLog("[PA-Hooks] UiPanelDirector state unavailable (k=%p dir=%p dict=%p)", kDirector, director, panelDict);
        return;
    }

    void* panelData = GetOrCreateLocalGamePanelData(kDirector, panelDict);
    void* localUi = GetLocalGameUiSingleton();
    if (!panelData || !localUi) {
        PaLog("[PA-Hooks] LocalGame panel prepare failed (data=%p ui=%p)", panelData, localUi);
        return;
    }

    s_localGameUiShown.store(false);
    s_pendingLocalGameUiShow.store(true);
    if (ReadBoolGetter(localUi, "get_isLoadingOrVisible") == 1) return;

    void* mGetCfg = rt->FindMethod(kDirector, "GetUiPanelTransformConfig", 2);
    void* rectCfgs = nullptr;
    void* exc = nullptr;
    if (mGetCfg) {
        int32_t z5 = 5, id1 = 1;
        void* args1[2] = { &z5, &id1 };
        rectCfgs = rt->InvokeMethod(mGetCfg, director, args1, &exc);
        if (!rectCfgs || exc) {
            exc = nullptr;
            int32_t z3 = 3, id3 = 3;
            void* args3[2] = { &z3, &id3 };
            rectCfgs = rt->InvokeMethod(mGetCfg, director, args3, &exc);
        }
    }

    void* rect = nullptr;
    void* nav = nullptr;
    rt->GetField(panelData, "rectTransform", &rect);
    rt->GetField(panelData, "autoNavigatePanel", &nav);
    void* mLoad = rt->FindMethod(rt->GetObjectClass(localUi), "LoadAsync", 3);
    if (mLoad && rect && rectCfgs) {
        void* args[3] = { rect, rectCfgs, nav };
        rt->InvokeMethod(mLoad, localUi, args, &exc);
        PaLog("[PA-Hooks] LocalGameUi.LoadAsync started (cfgs=%p exc=%p)", rectCfgs, exc);
    } else {
        PaLog("[PA-Hooks] LocalGameUi.LoadAsync skipped (mLoad=%p rect=%p cfgs=%p)", mLoad, rect, rectCfgs);
    }
}

void TryShowLocalGameUiOnMainThread() {
    auto* rt = Il2cpp();
    if (!rt) return;

    bool pending = s_pendingLocalGameUiShow.load();
    bool shown = s_localGameUiShown.load();
    if (!pending && !shown) return;

    void* kNav = rt->FindClass("HeoUi", "NemoLandNavigator");
    int32_t currZone = -1;
    if (kNav) rt->GetStaticField(kNav, "s_CurrZoneConnected", &currZone);
    void* kSgiAot = rt->FindClass("Recreate", "StaticGameInfoAot");
    void* mScene = kSgiAot ? rt->FindMethod(kSgiAot, "get_currentActiveScene", 0) : nullptr;
    void* exc = nullptr;
    void* sceneObj = mScene ? rt->InvokeMethod(mScene, nullptr, nullptr, &exc) : nullptr;
    char sceneBuf[64] = {};
    if (sceneObj) rt->StringToUtf8(sceneObj, sceneBuf, sizeof(sceneBuf));

    void* localUi = GetLocalGameUiSingleton();
    if (shown && (currZone != 5 || strcmp(sceneBuf, "RoomScene") != 0)) {
        s_localGameUiShown.store(false);
        if (localUi) {
            rt->CallObjectGetter(localUi, "OnHideStart");
            rt->CallObjectGetter(localUi, "OnHideComplete");
            void* view = nullptr;
            if (rt->GetField(localUi, "m_View", &view) && view) {
                rt->SetObjectActive(view, false);
            }
        }
        return;
    }

    if (!pending || currZone != 5 || strcmp(sceneBuf, "RoomScene") != 0) return;
    if (!localUi || ReadBoolGetter(localUi, "get_isLoaded") != 1) return;

    s_pendingLocalGameUiShow.store(false);
    s_localGameUiShown.store(true);

    void* view = nullptr;
    if (rt->GetField(localUi, "m_View", &view) && view) {
        rt->SetObjectActive(view, true);
    }
    rt->CallObjectGetter(localUi, "OnReset");
    rt->CallMethodWithObject(localUi, "OnShowStart", nullptr);
    rt->CallObjectGetter(localUi, "OnShowComplete");

    void* kDirector = rt->FindClass("HeoUi.NemoLand", "UiPanelDirector");
    void* panelDict = nullptr;
    if (kDirector && rt->GetStaticField(kDirector, "s_PanelContainerDict", &panelDict) && panelDict) {
        void* mGetItem = rt->FindMethod(rt->GetObjectClass(panelDict), "get_Item", 1);
        int32_t localZone = 5;
        void* args[1] = { &localZone };
        void* localData = mGetItem ? rt->InvokeMethod(mGetItem, panelDict, args, &exc) : nullptr;
        void* mToggle = rt->FindMethod(kDirector, "ToggleEnabled", 2);
        if (localData && mToggle) {
            bool on = true;
            void* tArgs[2] = { localData, &on };
            rt->InvokeMethod(mToggle, nullptr, tArgs, &exc);
        }
    }
    PaLog("[PA-Hooks] LocalGameUi shown cleanly in RoomScene (view=%p)", view);
}

void EnsureLocalGameZoneRegistered() {
    auto* rt = Il2cpp();
    if (!rt) return;
    void* kNav = rt->FindClass("HeoUi", "NemoLandNavigator");
    void* dict = nullptr;
    bool gotDict = kNav && rt->GetStaticField(kNav, "s_ZoneConfigDict", &dict);
    if (!kNav || !gotDict || !dict) {
        PaLog("[PA-Hooks] EnsureLocalGameZoneRegistered skipped: kNav=%p gotDict=%d dict=%p", kNav, gotDict ? 1 : 0, dict);
        return;
    }
    void* kDict = rt->GetObjectClass(dict);
    void* mContains = kDict ? rt->FindMethod(kDict, "ContainsKey", 1) : nullptr;
    void* mGetItem = kDict ? rt->FindMethod(kDict, "get_Item", 1) : nullptr;
    void* mAdd = kDict ? rt->FindMethod(kDict, "Add", 2) : nullptr;
    if (!mContains || !mGetItem || !mAdd) return;

    int32_t localZone = 5; // UiZone.LocalGame
    void* hasArgs[1] = { &localZone };
    void* exc = nullptr;
    void* hasBox = rt->InvokeMethod(mContains, dict, hasArgs, &exc);
    bool exists = hasBox && !exc && (*reinterpret_cast<const uint8_t*>(reinterpret_cast<const char*>(hasBox) + 16) != 0);
    if (exists) return;

    int32_t roomListZone = 2; // UiZone.RoomList
    int32_t roomInsideZone = 3; // UiZone.RoomInside
    int32_t homeZone = 1; // UiZone.HomeMenu
    void* excItem = nullptr;
    void* parentArgs[1] = { &roomListZone };
    void* parentCfg = rt->InvokeMethod(mGetItem, dict, parentArgs, &excItem);
    if (!parentCfg || excItem) {
        excItem = nullptr;
        void* homeArgs[1] = { &homeZone };
        parentCfg = rt->InvokeMethod(mGetItem, dict, homeArgs, &excItem);
    }
    void* sampleArgs[1] = { &roomInsideZone };
    void* sampleCfg = rt->InvokeMethod(mGetItem, dict, sampleArgs, &excItem);
    if (!sampleCfg) sampleCfg = parentCfg;
    void* kZc = sampleCfg ? rt->GetObjectClass(sampleCfg) : nullptr;
    void* mCtor = kZc ? rt->FindMethod(kZc, ".ctor", 0) : nullptr;
    if (!kZc || !mCtor) return;

    void* localCfg = rt->NewObject(kZc);
    if (!localCfg) return;
    rt->InvokeMethod(mCtor, localCfg, nullptr, &exc);
    int32_t connConnected = 0; // ConnectType.Connected
    rt->SetField(localCfg, "uiZone", &localZone);
    rt->SetField(localCfg, "connectType", &connConnected);
    if (parentCfg) {
        rt->SetFieldReference(localCfg, "parentZoneConfig", parentCfg);
        void* childList = nullptr;
        if (rt->GetField(parentCfg, "childZoneConfigList", &childList) && childList) {
            rt->CallMethodWithObject(childList, "Add", localCfg);
        }
    }
    void* addArgs[2] = { &localZone, localCfg };
    rt->InvokeMethod(mAdd, dict, addArgs, &exc);
    PaLog("[PA-Hooks] Registered UiZone.LocalGame in NemoLandNavigator.s_ZoneConfigDict (exc=%p)", exc);
}

void LaunchLocalRoomFromCreateRoom() {
    auto* rt = Il2cpp();
    if (!rt) return;

    EnsureLocalGameZoneRegistered();
    EnsureLocalGamePanelLoaded();
    SyncRoomInfoMapsForLocalRoom();

    void* roomList = AutoSingleton("HeoUi.RoomList", "RoomListUi");
    if (!roomList) roomList = rt->FindFirstObjectOfType("HeoUi.RoomList", "RoomListUi");
    if (roomList) {
        void* kRl = rt->GetObjectClass(roomList);
        void* mHide = kRl ? rt->FindMethod(kRl, "HideLoadingBox", 1) : nullptr;
        if (mHide) {
            int32_t uiTransition = 1;
            void* args[1] = { &uiTransition };
            void* exc = nullptr;
            rt->InvokeMethod(mHide, roomList, args, &exc);
            PaLog("[PA-Hooks] RoomListUi.HideLoadingBox(1) exc=%p", exc);
        }
    }

    void* offline = rt->FindFirstObjectOfType("", "OfflineManager");
    if (!offline) {
        void* kType = rt->FindClass("System", "Type");
        void* mGetType = kType ? rt->FindMethod(kType, "GetType", 1) : nullptr;
        void* excType = nullptr;
        void* typeArg[1] = { rt->NewString("OfflineManager, Recreate.PartyAnimals") };
        void* offlineType = (mGetType && typeArg[0]) ? rt->InvokeMethod(mGetType, nullptr, typeArg, &excType) : nullptr;

        void* kGo = rt->FindClass("UnityEngine", "GameObject");
        void* mGoCtor = kGo ? rt->FindMethod(kGo, ".ctor", 1) : nullptr;
        void* mAddComp = kGo ? rt->FindMethod(kGo, "AddComponent", 1) : nullptr;
        void* go = (kGo && mGoCtor && mAddComp && offlineType) ? rt->NewObject(kGo) : nullptr;
        if (go) {
            void* excCtor = nullptr;
            void* nameArg[1] = { rt->NewString("OfflineManager") };
            rt->InvokeMethod(mGoCtor, go, nameArg, &excCtor);
            void* kUnityObj = rt->FindClass("UnityEngine", "Object");
            void* mDontDestroy = kUnityObj ? rt->FindMethod(kUnityObj, "DontDestroyOnLoad", 1) : nullptr;
            void* excDdol = nullptr;
            if (!excCtor && mDontDestroy) {
                void* ddolArg[1] = { go };
                rt->InvokeMethod(mDontDestroy, nullptr, ddolArg, &excDdol);
            }
            void* excComp = nullptr;
            void* compArg[1] = { offlineType };
            offline = excCtor ? nullptr : rt->InvokeMethod(mAddComp, go, compArg, &excComp);
            PaLog("[PA-Hooks] Spawned OfflineManager=%p (type=%p excCtor=%p excDdol=%p excComp=%p)",
                  offline, offlineType, excCtor, excDdol, excComp);
        } else {
            PaLog("[PA-Hooks] Failed to prepare OfflineManager spawn (kGo=%p type=%p exc=%p)",
                  kGo, offlineType, excType);
        }
    } else {
        PaLog("[PA-Hooks] OfflineManager already active at %p", offline);
    }

    void* ls = AutoSingleton("", "LoadingScene");
    if (!ls) ls = rt->FindFirstObjectOfType("", "LoadingScene");
    void* kLs = ls ? rt->GetObjectClass(ls) : nullptr;
    void* mShow = kLs ? rt->FindMethod(kLs, "ShowLoadingSceneUi", 3) : nullptr;
    if (ls && mShow) {
        rt->CallMethodWithObject(ls, "set_nextSceneName", rt->NewString("RoomScene"));
        bool showMask = false;
        void* args[3] = { rt->NewString("RoomScene"), &showMask, nullptr };
        void* exc = nullptr;
        rt->InvokeMethod(mShow, ls, args, &exc);
        if (void* mMigrate = rt->FindMethod(kLs, "set_isMigrateReadyGo", 1)) {
            bool ready = true;
            void* migrateArgs[1] = { &ready };
            void* excMig = nullptr;
            rt->InvokeMethod(mMigrate, ls, migrateArgs, &excMig);
        }
        PaLog("[PA-Hooks] LoadingScene.ShowLoadingSceneUi(RoomScene) invoked (exc=%p)", exc);
    } else {
        PaLog("[PA-Hooks] LoadingScene unavailable (ls=%p mShow=%p)", ls, mShow);
    }

    void* aa = AutoSingleton("", "AALoader");
    if (!aa) aa = rt->FindFirstObjectOfType("", "AALoader");
    void* kAa = aa ? rt->GetObjectClass(aa) : nullptr;
    void* mLoadScene = kAa ? rt->FindMethod(kAa, "LoadSceneAsyncV", 5) : nullptr;
    if (aa && mLoadScene) {
        bool additive = false;
        bool activateOnLoad = true;
        void* args[5] = {
            rt->NewString("scene"),
            rt->NewString("RoomScene"),
            &additive,
            &activateOnLoad,
            nullptr
        };
        void* exc = nullptr;
        rt->InvokeMethod(mLoadScene, aa, args, &exc);
        PaLog("[PA-Hooks] AALoader.LoadSceneAsyncV(scene, RoomScene) invoked (exc=%p)", exc);
    } else {
        PaLog("[PA-Hooks] AALoader unavailable (aa=%p mLoadScene=%p)", aa, mLoadScene);
    }
}

bool IsPlayingLocalGame() {
    auto* rt = Il2cpp();
    void* kSgi = rt ? rt->FindClass("", "StaticGameInfo") : nullptr;
    void* mGetLocal = kSgi ? rt->FindMethod(kSgi, "get_isPlayingLocalGame", 0) : nullptr;
    if (!mGetLocal) return false;
    void* exc = nullptr;
    void* box = rt->InvokeMethod(mGetLocal, nullptr, nullptr, &exc);
    return (box && !exc && *reinterpret_cast<const uint8_t*>(reinterpret_cast<const char*>(box) + 16) != 0);
}

void* FindLoopControllerMethod(void* self, const char* name, int argc) {
    auto* rt = Il2cpp();
    void* klass = (rt && self) ? rt->GetObjectClass(self) : nullptr;
    while (klass) {
        if (void* m = rt->FindMethod(klass, name, argc)) return m;
        klass = rt->GetParentClass(klass);
    }
    return nullptr;
}

void* GetConfigDataManager() {
    auto* rt = Il2cpp();
    if (!rt) return nullptr;
    for (const char* ns : { "", "Recreate.ConfigData", "ConfigData" }) {
        void* klass = rt->FindClass(ns, "ConfigDataManager");
        while (klass) {
            void* inst = nullptr;
            for (const char* f : { "s_Singleton", "singleton", "m_Instance", "s_Instance" }) {
                if (rt->GetStaticField(klass, f, &inst) && inst) return inst;
            }
            for (const char* g : { "get_singleton", "get_Instance" }) {
                if (void* m = rt->FindMethod(klass, g, 0)) {
                    void* exc = nullptr;
                    inst = rt->InvokeMethod(m, nullptr, nullptr, &exc);
                    if (!exc && inst) return inst;
                }
            }
            klass = rt->GetParentClass(klass);
        }
    }
    return nullptr;
}

void LoadNextLocalMapScene(void* mlc) {
    auto* rt = Il2cpp();
    if (!rt || !mlc) return;

    void* mNext = FindLoopControllerMethod(mlc, "GetNextSceneName", 0);
    if (!mNext) return;
    void* excNext = nullptr;
    void* nextStr = rt->InvokeMethod(mNext, mlc, nullptr, &excNext);
    char nextBuf[128] = {};
    if (nextStr && !excNext) rt->StringToUtf8(nextStr, nextBuf, sizeof(nextBuf));
    if (!nextBuf[0]) return;

    void* ls = AutoSingleton("", "LoadingScene");
    if (!ls) ls = rt->FindFirstObjectOfType("", "LoadingScene");
    if (ls) {
        rt->CallMethodWithObject(ls, "set_nextSceneName", nextStr);
    }

    void* cfg = GetConfigDataManager();
    void* selScene = nullptr;
    void* bundleStr = nullptr;
    if (cfg) {
        void* kCfg = rt->GetObjectClass(cfg);
        if (void* mByName = kCfg ? rt->FindMethod(kCfg, "GetSelectableSceneBySceneName", 1) : nullptr) {
            void* argsByName[1] = { nextStr };
            void* excByName = nullptr;
            selScene = rt->InvokeMethod(mByName, cfg, argsByName, &excByName);
        }
        if (!selScene) {
            int nextIdx = ReadIntGetter(mlc, "get_nextSceneIndex");
            void* mGetMap = FindLoopControllerMethod(mlc, "GetMapIndex", 1);
            void* mById = kCfg ? rt->FindMethod(kCfg, "GetSelectableSceneBy", 1) : nullptr;
            if (mGetMap && mById && nextIdx > 0) {
                int32_t listIdx = nextIdx - 1;
                void* mapArgs[1] = { &listIdx };
                void* excMap = nullptr;
                if (void* boxId = rt->InvokeMethod(mGetMap, mlc, mapArgs, &excMap)) {
                    int32_t sceneId = *reinterpret_cast<const int32_t*>(reinterpret_cast<const char*>(boxId) + 16);
                    void* idArgs[1] = { &sceneId };
                    void* excId = nullptr;
                    selScene = rt->InvokeMethod(mById, cfg, idArgs, &excId);
                }
            }
        }
        if (selScene) {
            bundleStr = rt->CallObjectGetter(selScene, "get_bundleName");
            if (void* kSgi = rt->FindClass("", "StaticGameInfo")) {
                if (void* mSetSel = rt->FindMethod(kSgi, "set_currentSelectableScene", 1)) {
                    void* sArgs[1] = { selScene };
                    void* excSel = nullptr;
                    rt->InvokeMethod(mSetSel, nullptr, sArgs, &excSel);
                }
                int32_t sceneId = ReadIntGetter(selScene, "get_sceneId");
                if (sceneId > 0) {
                    if (void* mSetNewIdx = rt->FindMethod(kSgi, "SetNewMapIndex", 1)) {
                        void* idxArgs[1] = { &sceneId };
                        void* excIdx = nullptr;
                        rt->InvokeMethod(mSetNewIdx, nullptr, idxArgs, &excIdx);
                        PaLog("[PA-Hooks] Local match SetNewMapIndex(%d) exc=%p", sceneId, excIdx);
                    }
                }
            }
        }
    }
    char bundleBuf[128] = {};
    if (bundleStr) rt->StringToUtf8(bundleStr, bundleBuf, sizeof(bundleBuf));
    if (!bundleBuf[0]) {
        bundleStr = rt->NewString("scene");
        strcpy_s(bundleBuf, "scene");
    }
    PaLog("[PA-Hooks] Local match cfg=%p selScene=%p bundle='%s' next='%s'", cfg, selScene, bundleBuf, nextBuf);

    void* aa = AutoSingleton("", "AALoader");
    if (!aa) aa = rt->FindFirstObjectOfType("", "AALoader");
    void* kAa = aa ? rt->GetObjectClass(aa) : nullptr;
    if (aa && kAa) {
        if (void* mLoadV = rt->FindMethod(kAa, "LoadSceneAsyncV", 5)) {
            bool additive = false;
            bool activateOnLoad = true;
            void* args[5] = { bundleStr, nextStr, &additive, &activateOnLoad, nullptr };
            void* excLoad = nullptr;
            rt->InvokeMethod(mLoadV, aa, args, &excLoad);
            PaLog("[PA-Hooks] Local match LoadSceneAsyncV('%s', '%s') exc=%p", bundleBuf, nextBuf, excLoad);
        }
    }
}

void Hooked_MapsLoopController_LoadNextMapActionImpl(void* self, void* method) {
    if (g_orig_MapsLoopController_LoadNextMapActionImpl) {
        g_orig_MapsLoopController_LoadNextMapActionImpl(self, method);
    }
    if (!self) return;
    if (!IsPlayingLocalGame()) {
        pa::p2p::HandleMapsLoopChangeScene(self);
        return;
    }
    LoadNextLocalMapScene(self);
}

void Hooked_MapsLoopController_StartGame(void* self, void* method) {
    if (g_orig_MapsLoopController_StartGame) {
        g_orig_MapsLoopController_StartGame(self, method);
    }
    auto* rt = Il2cpp();
    if (!rt || !self) return;
    if (!IsPlayingLocalGame()) {
        pa::p2p::HandleMapsLoopStartGame(self);
        return;
    }

    char sceneBuf[64] = {};
    if (void* kSgiAot = rt->FindClass("Recreate", "StaticGameInfoAot")) {
        if (void* mScene = rt->FindMethod(kSgiAot, "get_currentActiveScene", 0)) {
            void* exc = nullptr;
            if (void* sObj = rt->InvokeMethod(mScene, nullptr, nullptr, &exc)) {
                rt->StringToUtf8(sObj, sceneBuf, sizeof(sceneBuf));
            }
        }
    }
    if (strcmp(sceneBuf, "RoomScene") != 0) return;

    void* mEnter = FindLoopControllerMethod(self, "EnterNextMapAsync", 3);
    if (mEnter) {
        bool setLoadAction = true;
        void* args[3] = { nullptr, nullptr, &setLoadAction };
        void* exc = nullptr;
        rt->InvokeMethod(mEnter, self, args, &exc);
        PaLog("[PA-Hooks] Local match StartGame -> EnterNextMapAsync(null, null, true) exc=%p", exc);
    }
    LoadNextLocalMapScene(self);
}

std::string GetCurrentActiveSceneName() {
    auto* rt = Il2cpp();
    if (!rt) return {};
    void* kSgiAot = rt->FindClass("Recreate", "StaticGameInfoAot");
    void* mScene = kSgiAot ? rt->FindMethod(kSgiAot, "get_currentActiveScene", 0) : nullptr;
    void* exc = nullptr;
    void* sObj = mScene ? rt->InvokeMethod(mScene, nullptr, nullptr, &exc) : nullptr;
    char buf[128] = {};
    if (sObj && !exc) rt->StringToUtf8(sObj, buf, sizeof(buf));
    return std::string(buf);
}

void* GetGameStateManagerInstance() {
    auto* rt = Il2cpp();
    if (!rt) return nullptr;
    if (void* gsm = AutoSingleton("", "GameStateManager")) return gsm;
    if (void* kGsm = rt->FindClass("", "GameStateManager")) {
        for (const char* getter : { "get_singleton", "get_Instance" }) {
            if (void* mg = rt->FindMethod(kGsm, getter, 0)) {
                void* exc = nullptr;
                if (void* gsm = rt->InvokeMethod(mg, nullptr, nullptr, &exc)) return gsm;
            }
        }
        void* gsm = nullptr;
        if (rt->GetStaticField(kGsm, "singleton", &gsm) && gsm) return gsm;
    }
    return rt->FindFirstObjectOfType("", "GameStateManager");
}

void PrepareLocalControlledCharacter(void* mainController, bool unlockReadyInMatch) {
    auto* rt = Il2cpp();
    if (!rt || !mainController) return;
    void* kMc = rt->GetObjectClass(mainController);
    if (!kMc) return;

    int skinSrc = ReadIntGetter(mainController, "get_skinSource");
    if (skinSrc <= 0) {
        if (void* mSetSkinSrc = rt->FindMethod(kMc, "set_skinSource", 1)) {
            int32_t newSkin = 1; // SkinSourceType.NewSkin
            void* args[1] = { &newSkin };
            void* exc = nullptr;
            rt->InvokeMethod(mSetSkinSrc, mainController, args, &exc);
        }
    }

    auto readMcStr = [&](const char* getter) -> std::string {
        void* sObj = rt->CallObjectGetter(mainController, getter);
        char buf[128] = {};
        if (sObj) rt->StringToUtf8(sObj, buf, sizeof(buf));
        return std::string(buf);
    };
    std::string curHero = readMcStr("GetCurrentHeroItemId");
    std::string curVar = readMcStr("GetCurrentVariantItemId");
    if (curHero.empty() || curVar.empty()) {
        std::string hero, occ, var;
        if (pa::state::GetEquippedAppearance(hero, occ, var)) {
            void* list = rt->CallObjectGetter(mainController, "get_syncedAppearanceDataList");
            if (list) {
                void* kList = rt->GetObjectClass(list);
                if (void* mClr = kList ? rt->FindMethod(kList, "Clear", 0) : nullptr) {
                    void* e = nullptr;
                    rt->InvokeMethod(mClr, list, nullptr, &e);
                }
                rt->CallMethodWithObject(list, "Add", rt->NewString(hero.c_str()));
                rt->CallMethodWithObject(list, "Add", rt->NewString(occ.c_str()));
                rt->CallMethodWithObject(list, "Add", rt->NewString(var.c_str()));
                rt->CallMethodWithObject(mainController, "ChangeAppearanceAsync", list);
            }
        }
    }

    int synced = ReadBoolGetter(mainController, "get_isAppearanceDataSynced");
    if (synced != 1) {
        if (void* mSetSynced = rt->FindMethod(kMc, "set_isAppearanceDataSynced", 1)) {
            bool s = true;
            void* args[1] = { &s };
            void* exc = nullptr;
            rt->InvokeMethod(mSetSynced, mainController, args, &exc);
        }
    }

    bool inMatchLobby = (GetCurrentActiveSceneName() != "RoomScene");
    void* gsm = GetGameStateManagerInstance();
    int curState = gsm ? ReadIntGetter(gsm, "get_currentGameState") : 0;
    int ready = ReadBoolGetter(mainController, "get_readyToPlay");
    if (unlockReadyInMatch && inMatchLobby && curState < 4 && ready == 1) {
        if (void* mSetReady = rt->FindMethod(kMc, "set_readyToPlay", 1)) {
            bool r = false;
            void* args[1] = { &r };
            void* exc = nullptr;
            rt->InvokeMethod(mSetReady, mainController, args, &exc);
        }
    }

    PaLog("[PA-Hooks] Local controlled %p scene='%s' state=%d skinSrc=%d->%d synced=%d ready=%d->%d hero='%s'",
          mainController, GetCurrentActiveSceneName().c_str(), curState,
          skinSrc, ReadIntGetter(mainController, "get_skinSource"),
          ReadBoolGetter(mainController, "get_isAppearanceDataSynced"),
          ready, ReadBoolGetter(mainController, "get_readyToPlay"),
          readMcStr("GetCurrentHeroItemId").c_str());
}

static float GetFixedDeltaTime(decltype(Il2cpp()) rt) {
    static void* mGetDt = nullptr;
    typedef float (*fn_GetFloat_t)(void* method);
    static fn_GetFloat_t fnGetDt = nullptr;
    if (!fnGetDt && rt) {
        void* kTime = rt->FindClass("UnityEngine", "Time");
        mGetDt = kTime ? rt->FindMethod(kTime, "get_fixedDeltaTime", 0) : nullptr;
        if (mGetDt) fnGetDt = reinterpret_cast<fn_GetFloat_t>(rt->GetMethodCodeFromMethod(mGetDt));
    }
    return fnGetDt ? fnGetDt(mGetDt) : 0.02f;
}

// Advance BaseGameController.m_ScheduleJob in local games where Bolt server isn't ticking it.
void TickLocalScheduleJob() {
    static void* s_cachedBgc = nullptr;
    if (!IsPlayingLocalGame()) {
        s_cachedBgc = nullptr;
        return;
    }
    auto* rt = Il2cpp();
    if (!rt) return;

    typedef void* (*fn_GetSingleton_t)(void* method);
    static void* mGetBgcSingleton = nullptr;
    static fn_GetSingleton_t fnGetBgcSingleton = nullptr;
    static bool s_singletonChecked = false;
    if (!s_singletonChecked) {
        s_singletonChecked = true;
        void* kBgc = rt->FindClass("", "BaseGameController");
        for (int d = 0; kBgc && d < 6; ++d, kBgc = rt->GetParentClass(kBgc)) {
            if (void* m = rt->FindMethod(kBgc, "get_singleton", 0)) {
                if (void* pCode = rt->GetMethodCodeFromMethod(m)) {
                    mGetBgcSingleton = m;
                    fnGetBgcSingleton = reinterpret_cast<fn_GetSingleton_t>(pCode);
                    break;
                }
            }
        }
    }

    void* bgc = fnGetBgcSingleton ? fnGetBgcSingleton(mGetBgcSingleton) : nullptr;
    if (!bgc) {
        // Unity zeros MonoBehaviour m_CachedPtr (+0x10) on Destroy; avoid dereferencing a destroyed object.
        if (s_cachedBgc && *reinterpret_cast<void**>(reinterpret_cast<uintptr_t>(s_cachedBgc) + 0x10) == nullptr) {
            s_cachedBgc = nullptr;
        }
        bgc = s_cachedBgc;
        if (!bgc) {
            static uint32_t s_findCounter = 0;
            if ((++s_findCounter % 25) == 1) {
                bgc = AutoSingleton("", "BaseGameController");
                if (!bgc) bgc = rt->FindFirstObjectOfType("", "BaseGameController");
                if (bgc) s_cachedBgc = bgc;
            }
            if (!bgc) return;
        }
    }
    if (*reinterpret_cast<void**>(reinterpret_cast<uintptr_t>(bgc) + 0x10) == nullptr) {
        s_cachedBgc = nullptr;
        return;
    }
    void* sched = *reinterpret_cast<void**>(reinterpret_cast<uintptr_t>(bgc) + 0x108);
    if (!sched) return;

    static void* s_lastSched = nullptr;
    static float s_lastSchedTime = -1.0f;
    float curTime = *reinterpret_cast<float*>(reinterpret_cast<uintptr_t>(sched) + 0x10);
    if (sched == s_lastSched) {
        float delta = curTime - s_lastSchedTime;
        if (delta < 0.0f) delta = -delta;
        if (delta > 1e-5f) {
            s_lastSchedTime = curTime;
            return;
        }
    }

    static void* mRun = nullptr;
    typedef void (*fn_RunJobSchedules_t)(void* self, float deltaTime, void* method);
    static fn_RunJobSchedules_t fnRun = nullptr;
    if (!fnRun) {
        void* kSched = rt->FindClass("Recreate.Utilities.ScheduleJob", "ScheduleJob");
        if (!kSched) kSched = *reinterpret_cast<void**>(sched);
        mRun = kSched ? rt->FindMethod(kSched, "RunJobSchedules", 1) : nullptr;
        if (mRun) fnRun = reinterpret_cast<fn_RunJobSchedules_t>(rt->GetMethodCodeFromMethod(mRun));
    }
    if (!fnRun) return;

    fnRun(sched, GetFixedDeltaTime(rt), mRun);
    s_lastSched = sched;
    s_lastSchedTime = *reinterpret_cast<float*>(reinterpret_cast<uintptr_t>(sched) + 0x10);
}

void StartLocalMatchFlow() {
    auto* rt = Il2cpp();
    if (!rt) return;
    void* gsm = GetGameStateManagerInstance();
    if (!gsm) {
        PaLog("[PA-Hooks] StartLocalMatchFlow: GameStateManager not found");
        return;
    }

    int curState = ReadIntGetter(gsm, "get_currentGameState");
    if (curState < 0 || curState >= 4) return;

    if (void* kGsm = rt->GetObjectClass(gsm)) {
        if (void* mSetState = rt->FindMethod(kGsm, "set_currentGameState", 1)) {
            int32_t countingDown5 = 4;
            void* args[1] = { &countingDown5 };
            void* exc = nullptr;
            rt->InvokeMethod(mSetState, gsm, args, &exc);
            PaLog("[PA-Hooks] StartLocalMatchFlow -> set_currentGameState(4) newState=%d exc=%p",
                  ReadIntGetter(gsm, "get_currentGameState"), exc);
        }
    }

    void* bgc = AutoSingleton("", "BaseGameController");
    if (!bgc) bgc = rt->FindFirstObjectOfType("", "BaseGameController");
    if (bgc) {
        if (void* mStart = FindLoopControllerMethod(bgc, "StartGame", 0)) {
            void* exc = nullptr;
            rt->InvokeMethod(mStart, bgc, nullptr, &exc);
            PaLog("[PA-Hooks] StartLocalMatchFlow -> BaseGameController.StartGame() exc=%p", exc);
        } else if (void* mChanged = FindLoopControllerMethod(bgc, "OnGameStateChangedImpl", 1)) {
            int32_t countingDown5 = 4;
            void* args[1] = { &countingDown5 };
            void* exc = nullptr;
            rt->InvokeMethod(mChanged, bgc, args, &exc);
            PaLog("[PA-Hooks] StartLocalMatchFlow -> BaseGameController.OnGameStateChangedImpl(4) exc=%p", exc);
        }
    } else {
        PaLog("[PA-Hooks] StartLocalMatchFlow: BaseGameController not found");
    }
}

void Hooked_CharacterListManager_AddControlledCharacter(void* self, void* mainController, void* method) {
    if (g_orig_CharacterListManager_AddControlledCharacter) {
        g_orig_CharacterListManager_AddControlledCharacter(self, mainController, method);
    }
    if (!mainController || !IsPlayingLocalGame()) return;
    PrepareLocalControlledCharacter(mainController, true);
}

void Hooked_BaseGameController_SetNewAddedMainControllersState_LocalGame(void* self, void* method) {
    if (g_orig_BaseGameController_SetNewAddedMainControllersState_LocalGame) {
        g_orig_BaseGameController_SetNewAddedMainControllersState_LocalGame(self, method);
    }
    auto* rt = Il2cpp();
    if (!rt || !IsPlayingLocalGame()) return;
    void* clm = AutoSingleton("", "CharacterListManager");
    if (!clm) clm = rt->FindFirstObjectOfType("", "CharacterListManager");
    void* list = clm ? rt->CallObjectGetter(clm, "get_allControlledCharacters") : nullptr;
    if (!list) return;
    int count = ReadIntGetter(list, "get_Count");
    void* mItem = rt->FindMethod(rt->GetObjectClass(list), "get_Item", 1);
    if (!mItem) return;
    for (int32_t i = 0; i < count; ++i) {
        void* args[1] = { &i };
        void* exc = nullptr;
        void* mc = rt->InvokeMethod(mItem, list, args, &exc);
        if (mc && !exc) PrepareLocalControlledCharacter(mc, true);
    }
}

void Hooked_EventSender_SendClientToServerEvent(int32_t eventId, void* msgStr, void* method) {
    auto* rt = Il2cpp();
    if (rt && eventId == 0 && IsPlayingLocalGame()) {
        char buf[512] = {};
        if (msgStr) rt->StringToUtf8(msgStr, buf, sizeof(buf));
        std::string msg(buf);
        bool isReady = (msg.find("\"isReady\":true") != std::string::npos);
        bool isAllReady = (msg.find("\"isAllReady\":true") != std::string::npos);
        int32_t targetIdx = 1;
        size_t idxPos = msg.find("\"localIndex\":");
        if (idxPos != std::string::npos) {
            targetIdx = atoi(msg.c_str() + idxPos + 13);
        }

        void* clm = AutoSingleton("", "CharacterListManager");
        if (!clm) clm = rt->FindFirstObjectOfType("", "CharacterListManager");
        void* list = clm ? rt->CallObjectGetter(clm, "get_allControlledCharacters") : nullptr;
        if (clm && list) {
            int count = ReadIntGetter(list, "get_Count");
            void* mItem = rt->FindMethod(rt->GetObjectClass(list), "get_Item", 1);
            for (int32_t i = 0; mItem && i < count; ++i) {
                void* args[1] = { &i };
                void* exc = nullptr;
                void* mc = rt->InvokeMethod(mItem, list, args, &exc);
                if (!mc || exc) continue;
                int mcIdx = ReadIntGetter(mc, "get_localIndex");
                if (isAllReady || mcIdx == targetIdx || count == 1) {
                    if (void* mSetReady = rt->FindMethod(rt->GetObjectClass(mc), "set_readyToPlay", 1)) {
                        bool r = isReady;
                        void* rArgs[1] = { &r };
                        void* rExc = nullptr;
                        rt->InvokeMethod(mSetReady, mc, rArgs, &rExc);
                    }
                }
            }
            if (void* mRecalc = rt->FindMethod(rt->GetObjectClass(clm), "RecalculateIsAllControlledCharactersReadyToPlay", 0)) {
                void* exc = nullptr;
                rt->InvokeMethod(mRecalc, clm, nullptr, &exc);
            }
        }
        bool allReady = isAllReady || (clm && ReadBoolGetter(clm, "IsAllControlledCharactersReadyToPlay") == 1);
        PaLog("[PA-Hooks] Local ReadyToPlayEvent msg='%s' isReady=%d allReady=%d", buf, isReady ? 1 : 0, allReady ? 1 : 0);
        if (allReady) StartLocalMatchFlow();
    }
    if (g_orig_EventSender_SendClientToServerEvent) {
        g_orig_EventSender_SendClientToServerEvent(eventId, msgStr, method);
    }
}

void Hooked_ClientSlideOutController_SetIsReady(void* self, uint8_t value, void* method) {
    if (g_orig_ClientSlideOutController_SetIsReady) {
        g_orig_ClientSlideOutController_SetIsReady(self, value, method);
    }
    if (!value || !IsPlayingLocalGame()) return;
    PaLog("[PA-Hooks] ClientSlideOutController.set_isReady(true) in local game");
    StartLocalMatchFlow();
}

void Hooked_ConnectRoomHelper_InvokeOnCreateRoomFinished(void* self, void* statusObj, void* method) {
    if (g_orig_ConnectRoomHelper_InvokeOnCreateRoomFinished) {
        g_orig_ConnectRoomHelper_InvokeOnCreateRoomFinished(self, statusObj, method);
    }
    auto* rt = Il2cpp();
    if (!rt || !statusObj) return;
    int32_t status = -1;
    void* roomProp = nullptr;
    rt->GetField(statusObj, "status", &status);
    rt->GetField(statusObj, "roomProperty", &roomProp);
    PaLog("[PA-Hooks] ConnectRoomHelper.InvokeOnCreateRoomFinished(status=%d, roomProperty=%p)", status, roomProp);
    if (status == 1 && roomProp == nullptr && !pa::p2p::IsHybridP2PEnabled()) {
        LaunchLocalRoomFromCreateRoom();
    }
}

void InstallHooks() {
    auto* rt = Il2cpp();
    if (!rt) return;

    auto queue = [&](const char* ns, const char* cls, const char* method, int argc, void* detour, void** orig) {
        void* k = rt->FindClass(ns, cls);
        if (!k) return;
        void* code = rt->GetMethodCode(k, method, argc);
        if (code && rt->QueueHook(code, detour, orig)) {
            PaLog("[PA-Hooks] Hooked %s.%s.%s at %p", ns[0] ? ns : "<global>", cls, method, code);
        }
    };

    queue("Recreate.Scripts.Network.P2PRoom", "P2PRoomUtils", "IsP2PMode", 0, (void*)&Hooked_P2PRoomUtils_IsP2PMode, (void**)&g_orig_P2PRoomUtils_IsP2PMode);
    queue("", "MenuSceneLoader", "Awake", 0, (void*)&Hooked_MenuSceneLoader_Awake, (void**)&g_orig_MenuSceneLoader_Awake);
    queue("Recreate", "MenuSceneLoader", "Awake", 0, (void*)&Hooked_MenuSceneLoader_Awake, (void**)&g_orig_MenuSceneLoader_Awake);
    queue("", "MenuSceneLoader", "RequestInterruption", 2, (void*)&Hooked_MenuSceneLoader_RequestInterruption, (void**)&g_orig_MenuSceneLoader_RequestInterruption);
    queue("", "MenuSceneLoader", "RequestInterruption", 1, (void*)&Hooked_MenuSceneLoader_RequestInterruption, (void**)&g_orig_MenuSceneLoader_RequestInterruption);
    queue("HeoUi.Launch", "WallBreaker", "Awake", 0, (void*)&Hooked_WallBreaker_Awake, (void**)&g_orig_WallBreaker_Awake);
    queue("HeoUi.Launch.SelectServer", "SelectServerPaneUi", "OnApplyButtonClick", 0, (void*)&Hooked_SelectServer_OnApplyButtonClick, (void**)&g_orig_SelectServer_OnApplyButtonClick);
    queue("HeoUi.Launch.SelectServer", "SelectServerPaneUi", "OnCellViewSelect", 2, (void*)&Hooked_SelectServer_OnCellViewSelect, (void**)&g_orig_SelectServer_OnCellViewSelect);
    queue("Recreate.Scripts.Network.Account", "TrailBlazer", "Start", 4, (void*)&Hooked_TrailBlazer_Start, (void**)&g_orig_TrailBlazer_Start);
    queue("", "SoundManager", "FixedUpdate", 0, (void*)&Hooked_SoundManager_FixedUpdate, (void**)&g_orig_SoundManager_FixedUpdate);
    queue("Recreate", "SoundManager", "FixedUpdate", 0, (void*)&Hooked_SoundManager_FixedUpdate, (void**)&g_orig_SoundManager_FixedUpdate);
    queue("Network", "ConnectRoomHelper", "InvokeOnCreateRoomFinished", 1,
          (void*)&Hooked_ConnectRoomHelper_InvokeOnCreateRoomFinished,
          (void**)&g_orig_ConnectRoomHelper_InvokeOnCreateRoomFinished);
    queue("", "MapsLoopController", "StartGame", 0,
          (void*)&Hooked_MapsLoopController_StartGame,
          (void**)&g_orig_MapsLoopController_StartGame);
    queue("", "MapsLoopController", "LoadNextMapActionImpl", 0,
          (void*)&Hooked_MapsLoopController_LoadNextMapActionImpl,
          (void**)&g_orig_MapsLoopController_LoadNextMapActionImpl);
    queue("", "CharacterListManager", "AddControlledCharacter", 1,
          (void*)&Hooked_CharacterListManager_AddControlledCharacter,
          (void**)&g_orig_CharacterListManager_AddControlledCharacter);
    queue("", "BaseGameController", "SetNewAddedMainControllersState_LocalGame", 0,
          (void*)&Hooked_BaseGameController_SetNewAddedMainControllersState_LocalGame,
          (void**)&g_orig_BaseGameController_SetNewAddedMainControllersState_LocalGame);
    queue("Network", "EventSender", "SendClientToServerEvent", 2,
          (void*)&Hooked_EventSender_SendClientToServerEvent,
          (void**)&g_orig_EventSender_SendClientToServerEvent);
    queue("", "ClientSlideOutController", "set_isReady", 1,
          (void*)&Hooked_ClientSlideOutController_SetIsReady,
          (void**)&g_orig_ClientSlideOutController_SetIsReady);

    pa::p2p::InstallHooks();
    HookBridgeLaunchAnimationDone();

    if (void* kGate = rt->FindClass("Recreate", "HotUpdateAssemblyGate")) {
        if (void* cGate = rt->GetMethodCode(kGate, "MarkLoadFinished", 0)) {
            if (rt->QueueHook(cGate, (void*)&Hooked_HotUpdateAssemblyGate_MarkLoadFinished,
                              (void**)&g_orig_HotUpdateAssemblyGate_MarkLoadFinished)) {
                PaLog("[PA-Hooks] Hooked Recreate.HotUpdateAssemblyGate.MarkLoadFinished at %p", cGate);
                queue("Recreate.LoginFlow", "HotUpdateNode/<>c", "<Execute>b__3_0", 0,
                      (void*)&Hooked_HotUpdateNode_WaitPredicate,
                      (void**)&g_orig_HotUpdateNode_Predicate);
            }
        }
    }
    if (!g_orig_HotUpdateAssemblyGate_MarkLoadFinished) {
        s_hotUpdateLoadFinished.store(true);
    }

    if (ReadIniBool("P2P", "ForwardGameLog", false)) {
        rt->InstallLogForward("Recreate", "RecreateLogger");
    }

    rt->ApplyQueuedHooks();
    if (s_hotUpdateLoadFinished.load()) {
        if (void* loader = GetMenuSceneLoaderInstance()) {
            SetCanEnterNemoLandOnInstance(loader, true);
        }
    }
}

} // namespace

bool IsHotUpdateFinished() {
    return s_hotUpdateLoadFinished.load();
}

void OnIl2CppReady() {
    auto* rt = Il2cpp();
    auto* b = Backend();
    if (!rt || !b) return;

    PaLog("[PA-Hooks] IL2CPP ready -> initializing Party Animals mod subsystems");
    pa::state::Initialize();
    pa::rooms::Initialize();
    pa::offline::Initialize();
    pa::services::Initialize();

    // Start generic loopback HTTP backend & URI rewriting for Party Animals domains
    if (ReadIniBool("P2P", "LocalBackend", true)) {
        uint16_t httpPort = b->StartHttpServer();
        b->AddHttpHostFilter("partyanimalsgame.com");
        b->AddHttpHostFilter("recreategames.com");
        b->SetRewriteEmptyUrls(true);
        b->InstallUriHook("", "UriHelper", "NewUri");
        b->InstallUriHook("Recreate.Scripts.Network.Utilities", "UriHelper", "NewUri");
        b->InstallUriHook("", "UriHelperForAot", "newUri");
        b->InstallUriHook("Recreate.Scripts.Network", "UriHelperForAot", "newUri");
        b->InstallUriHook("Recreate.Scripts.Network", "UriHelperForAot", "newUriString");
        b->InstallUnityWebRequestHooks();
        PaLog("[PA-Hooks] Local HTTP backend enabled on port %u", httpPort);
    }

    if (ReadIniBool("P2P", "LocalRelay", true)) {
        b->StartP2PRelay(27100, 7);
    }

    ActivateP2PModeInternal();
    InstallHooks();

    if (!g_running.exchange(true)) {
        g_hWatcherThread = CreateThread(nullptr, 0, PaWatcherThreadProc, nullptr, 0, nullptr);
    }
}

void Shutdown() {
    g_running.store(false);
    if (g_hWatcherThread) {
        WaitForSingleObject(g_hWatcherThread, 1000);
        CloseHandle(g_hWatcherThread);
        g_hWatcherThread = nullptr;
    }
}

} // namespace pa::hooks
