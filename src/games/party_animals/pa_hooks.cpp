#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "pa_hooks.h"
#include "pa_mod_context.h"
#include "pa_offline.h"
#include "pa_rooms.h"
#include "pa_services.h"
#include "pa_state.h"
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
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

bool SetCanEnterNemoLandOnInstance(void* instance, bool canEnter) {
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

void Hooked_SoundManager_FixedUpdate(void* self, void* method) {
    if (self) g_pSoundManagerInstance.store(self);
    if (g_orig_SoundManager_FixedUpdate) g_orig_SoundManager_FixedUpdate(self, method);
    if (s_pendingMainThreadTransition.exchange(false)) {
        ConnectToP2PAndEnterMainMenu(g_pSelectServerPaneUiInstance.load());
    }
    pa::offline::MainThreadTick();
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
    auto* rt = Il2cpp();
    if (!rt) return 0;

    bool watchdogDone = false;
    while (g_running.load()) {
        bool engaged = pa::offline::IsEngaged();
        Sleep(engaged ? 200 : kWatcherPollMs);
        if (!g_running.load()) break;
        if (!pa::offline::IsFinished()) {
            void* attached = rt->ThreadAttach();
            pa::offline::Tick();
            rt->ThreadDetach(attached);
            engaged = pa::offline::IsEngaged();
        }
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

    HookBridgeLaunchAnimationDone();

    if (ReadIniBool("P2P", "ForwardGameLog", false)) {
        rt->InstallLogForward("Recreate", "RecreateLogger");
    }

    rt->ApplyQueuedHooks();
    if (void* loader = GetMenuSceneLoaderInstance()) {
        SetCanEnterNemoLandOnInstance(loader, true);
    }
}

} // namespace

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
