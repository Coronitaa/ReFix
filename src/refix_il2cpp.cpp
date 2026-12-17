#include "refix_il2cpp.h"
#include "refix_il2cpp_scene.h"
#include "refix_crash_log.h"
#include "refix_pa_offline.h"
#include "refix_il2cpp_logfwd.h"
#include "refix_pa_backend.h"
#include "refix_pa_relay.h"
#include "minhook/MinHook.h"
#include "minhook/hde/hde64.h"
#include "overlay/overlay_settings.h"
#include "overlay/overlay_text.h"
#include "overlay/save_swap.h"
#include "overlay/refix_overlay.h"
#include "photon/pn_p2p.h"
#include "unreal_steam_emu.h"
#include <cstdio>
#include <atomic>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <mutex>

extern void ReFixLog(const char* fmt, ...);

namespace ReFixIL2CPP {

// IL2CPP C API function pointer types
typedef void* (*fn_il2cpp_domain_get)();
typedef void* (*fn_il2cpp_thread_current)();
typedef void* (*fn_il2cpp_thread_attach)(void* domain);
typedef void (*fn_il2cpp_thread_detach)(void* thread);
typedef void** (*fn_il2cpp_domain_get_assemblies)(void* domain, size_t* size);
typedef void* (*fn_il2cpp_assembly_get_image)(void* assembly);
typedef const char* (*fn_il2cpp_image_get_name)(void* image);
typedef void* (*fn_il2cpp_class_from_name)(void* image, const char* namespaze, const char* name);
typedef void* (*fn_il2cpp_class_get_method_from_name)(void* klass, const char* name, int argsCount);
typedef void* (*fn_il2cpp_runtime_invoke)(void* method, void* obj, void** params, void** exc);
typedef void* (*fn_il2cpp_class_get_type)(void* klass);
typedef void* (*fn_il2cpp_type_get_object)(void* type);
typedef void* (*fn_il2cpp_class_get_field_from_name)(void* klass, const char* name);
typedef void (*fn_il2cpp_field_static_get_value)(void* field, void* value);
typedef void (*fn_il2cpp_field_static_set_value)(void* field, void* value);
typedef void (*fn_il2cpp_field_get_value)(void* obj, void* field, void* value);
typedef void (*fn_il2cpp_field_set_value)(void* obj, void* field, void* value);
typedef int (*fn_il2cpp_field_get_offset)(void* field);
typedef void* (*fn_il2cpp_object_get_class)(void* obj);
typedef void (*fn_il2cpp_runtime_class_init)(void* klass);
typedef bool (*fn_il2cpp_class_is_assignable_from)(void* targetClass, void* fromClass);
typedef void (*fn_il2cpp_format_exception)(void* exc, char* message, int message_size);
typedef void* (*fn_il2cpp_string_new)(const char* str);

typedef void* (*fn_il2cpp_object_get_virtual_method)(void* obj, void* method);
typedef void* (*fn_il2cpp_class_get_methods)(void* klass, void** iter);
typedef const char* (*fn_il2cpp_method_get_name)(void* method);

// Resolved function pointers
static fn_il2cpp_domain_get g_pfn_domain_get = nullptr;
static fn_il2cpp_thread_current g_pfn_thread_current = nullptr;
static fn_il2cpp_thread_attach g_pfn_thread_attach = nullptr;
static fn_il2cpp_thread_detach g_pfn_thread_detach = nullptr;
static fn_il2cpp_domain_get_assemblies g_pfn_domain_get_assemblies = nullptr;
static fn_il2cpp_assembly_get_image g_pfn_assembly_get_image = nullptr;
static fn_il2cpp_image_get_name g_pfn_image_get_name = nullptr;
static fn_il2cpp_class_from_name g_pfn_class_from_name = nullptr;
static fn_il2cpp_class_get_method_from_name g_pfn_class_get_method_from_name = nullptr;
static fn_il2cpp_runtime_invoke g_pfn_runtime_invoke = nullptr;
static fn_il2cpp_class_get_type g_pfn_class_get_type = nullptr;
static fn_il2cpp_type_get_object g_pfn_type_get_object = nullptr;
static fn_il2cpp_class_get_field_from_name g_pfn_class_get_field_from_name = nullptr;
static fn_il2cpp_field_static_get_value g_pfn_field_static_get_value = nullptr;
static fn_il2cpp_field_static_set_value g_pfn_field_static_set_value = nullptr;
static fn_il2cpp_field_get_value g_pfn_field_get_value = nullptr;
static fn_il2cpp_field_set_value g_pfn_field_set_value = nullptr;
static fn_il2cpp_field_get_offset g_pfn_field_get_offset = nullptr;
static fn_il2cpp_object_get_class g_pfn_object_get_class = nullptr;
static fn_il2cpp_runtime_class_init g_pfn_runtime_class_init = nullptr;
static fn_il2cpp_class_is_assignable_from g_pfn_class_is_assignable_from = nullptr;
static fn_il2cpp_format_exception g_pfn_format_exception = nullptr;
static fn_il2cpp_string_new g_pfn_string_new = nullptr;
static fn_il2cpp_object_get_virtual_method g_pfn_object_get_virtual_method = nullptr;
static fn_il2cpp_class_get_methods g_pfn_class_get_methods = nullptr;
static fn_il2cpp_method_get_name g_pfn_method_get_name = nullptr;
typedef void* (*fn_il2cpp_class_get_nested_types)(void* klass, void** iter);
typedef const char* (*fn_il2cpp_class_get_name)(void* klass);
static fn_il2cpp_class_get_nested_types g_pfn_class_get_nested_types = nullptr;
static fn_il2cpp_class_get_name g_pfn_class_get_name = nullptr;

static std::atomic<bool> g_initialized{ false };
static std::atomic<bool> g_watcherRunning{ false };
static HANDLE g_hWatcherThread = nullptr;
static void* g_il2cppDomain = nullptr;

// Captured instances and state
static std::atomic<void*> g_pMenuSceneLoaderInstance{ nullptr };
static std::atomic<void*> g_pSelectServerPaneUiInstance{ nullptr };
static std::atomic<void*> g_pWallBreakerInstance{ nullptr };
static std::atomic<bool> s_hasTransitioned{ false };
static std::atomic<bool> s_interruptionSeen{ false };
static std::atomic<DWORD> s_interruptionTime{ 0 };
static std::atomic<bool> s_pendingMainThreadTransition{ false };
static HANDLE s_hIL2CPPMasterMutex = nullptr;

// Original function pointers for hooks
typedef void (*fn_SelectServer_OnApplyButtonClick_t)(void* self, void* method);
static fn_SelectServer_OnApplyButtonClick_t g_orig_SelectServer_OnApplyButtonClick = nullptr;

typedef void (*fn_SelectServer_OnCellViewSelect_t)(void* self, void* cellView, int dataIndex, void* method);
static fn_SelectServer_OnCellViewSelect_t g_orig_SelectServer_OnCellViewSelect = nullptr;

typedef void (*fn_SoundManager_FixedUpdate_t)(void* self, void* method);
static fn_SoundManager_FixedUpdate_t g_orig_SoundManager_FixedUpdate = nullptr;
static std::atomic<void*> g_pSoundManagerInstance{ nullptr };

typedef void (*fn_MenuSceneLoader_Awake_t)(void* self, void* method);
static fn_MenuSceneLoader_Awake_t g_orig_MenuSceneLoader_Awake = nullptr;

typedef void (*fn_MenuSceneLoader_RequestInterruption_t)(void* self, void* interruption, void* arg2, void* method);
static fn_MenuSceneLoader_RequestInterruption_t g_orig_MenuSceneLoader_RequestInterruption = nullptr;

typedef bool (*fn_P2PRoomUtils_IsP2PMode_t)(void* method);
static fn_P2PRoomUtils_IsP2PMode_t g_orig_P2PRoomUtils_IsP2PMode = nullptr;

typedef void (*fn_WallBreaker_Awake_t)(void* self, void* method);
static fn_WallBreaker_Awake_t g_orig_WallBreaker_Awake = nullptr;

typedef void* (*fn_Application_get_persistentDataPath_t)(void* method);
static fn_Application_get_persistentDataPath_t g_orig_Application_get_persistentDataPath = nullptr;

typedef void* (*fn_Application_get_persistentDataPath_icall_t)();
static fn_Application_get_persistentDataPath_icall_t g_orig_Application_get_persistentDataPath_icall = nullptr;

static std::string s_lastProfileId;
static std::string s_isolatedDataPath;
static std::mutex s_isolatedDataPathMutex;

static std::string GetIsolatedPathUtf8() {
    std::lock_guard<std::mutex> lock(s_isolatedDataPathMutex);
    std::wstring currentProfile = ReFixOverlay::ActiveProfileId();
    std::string curId = refix::overlay::ToUtf8(currentProfile);
    if (!s_isolatedDataPath.empty() && curId == s_lastProfileId) {
        return s_isolatedDataPath;
    }
    s_lastProfileId = curId;
    std::wstring wpath = refix::overlay::saves::GetActiveSaveDir();
    if (!wpath.empty()) {
        s_isolatedDataPath = refix::overlay::ToUtf8(wpath);
        ReFixLog("[IL2CPP] Redirecting Application.persistentDataPath for profile '%s' -> %s", curId.c_str(), s_isolatedDataPath.c_str());
    }
    return s_isolatedDataPath;
}

typedef void* (*fn_GenericLocalStorageSystem_GetPathForSave_t)(void* self, void* saveName, void* method);
static fn_GenericLocalStorageSystem_GetPathForSave_t g_orig_GetPathForSave = nullptr;

static void* Hooked_GenericLocalStorageSystem_GetPathForSave(void* self, void* saveName, void* method) {
    std::string iso = GetIsolatedPathUtf8();
    if (!iso.empty() && saveName && g_pfn_string_new) {
        std::string steamDir = iso + "\\Steam";
        std::wstring wSteam = refix::overlay::FromUtf8(steamDir);
        CreateDirectoryW(wSteam.c_str(), nullptr);
        std::string name = ReFixIL2CPPScene::StringToUtf8(saveName);
        std::string fullPath = steamDir + "\\" + name;
        if (fullPath.size() < 5 || fullPath.substr(fullPath.size() - 5) != ".data") {
            fullPath += ".data";
        }
        return g_pfn_string_new(fullPath.c_str());
    }
    return g_orig_GetPathForSave ? g_orig_GetPathForSave(self, saveName, method) : nullptr;
}

static void* Hooked_Application_get_persistentDataPath(void* method) {
    std::string path = GetIsolatedPathUtf8();
    if (!path.empty() && g_pfn_string_new) {
        return g_pfn_string_new(path.c_str());
    }
    return g_orig_Application_get_persistentDataPath ? g_orig_Application_get_persistentDataPath(method) : nullptr;
}

static void* Hooked_Application_get_persistentDataPath_icall() {
    std::string path = GetIsolatedPathUtf8();
    if (!path.empty() && g_pfn_string_new) {
        return g_pfn_string_new(path.c_str());
    }
    return g_orig_Application_get_persistentDataPath_icall ? g_orig_Application_get_persistentDataPath_icall() : nullptr;
}

// Same register layout works for static (method) and instance (self, method) getters on x64.
typedef bool (*fn_Bridge_GetBool_t)(void* selfOrMethod, void* method);
static fn_Bridge_GetBool_t g_orig_Bridge_IsLaunchAnimationDone = nullptr;

// Post-transition diagnostics/safeguards run on the Unity main thread at these offsets.
static const DWORD kPostTransitionProbeDelaysMs[] = { 500, 3000, 8000, 15000, 30000, 45000, 60000 };
static const int kPostTransitionProbeCount = sizeof(kPostTransitionProbeDelaysMs) / sizeof(kPostTransitionProbeDelaysMs[0]);
static const int kFirstScreenCameraSafeguardProbe = 2; // give async hall loading ~8s before forcing a camera
static std::atomic<DWORD> s_transitionTick{ 0 };
static std::atomic<int> s_nextPostTransitionProbe{ 0 };
static std::atomic<bool> s_probeCameraSafeguard{ false };
static std::atomic<bool> s_offlineProbesArmed{ false };

static const DWORD kWatcherPollMs = 10;
static const DWORD kWatchdogDelayMs = 25000;
// MenuSceneLoader interruption id of the TrailBlazer world (server selection) modal
static const uintptr_t kWorldSelectInterruption = 9;

// Internal helpers: attaches only when the calling OS thread is not already registered with IL2CPP
// and detaches on scope exit so background threads do not block il2cpp_shutdown() on process exit.
struct ScopedThreadAttach {
    void* attachedThread = nullptr;

    ScopedThreadAttach() {
        if (!g_pfn_thread_attach || !g_il2cppDomain) return;
        if (g_pfn_thread_current && g_pfn_thread_current()) return;
        attachedThread = g_pfn_thread_attach(g_il2cppDomain);
    }

    ~ScopedThreadAttach() {
        if (attachedThread && g_pfn_thread_detach) {
            g_pfn_thread_detach(attachedThread);
        }
    }
};

// Manual attach/detach for functions that use __try (MSVC forbids C++ destructors + SEH in one scope).
static void* ManualThreadAttach() {
    if (!g_pfn_thread_attach || !g_il2cppDomain) return nullptr;
    if (g_pfn_thread_current && g_pfn_thread_current()) return nullptr;
    return g_pfn_thread_attach(g_il2cppDomain);
}

static void ManualThreadDetach(void* attached) {
    if (attached && g_pfn_thread_detach) g_pfn_thread_detach(attached);
}

static std::unordered_map<std::string, void*> s_classCache;
static std::mutex s_classCacheMutex;

// Dynamically searches all loaded assemblies in the IL2CPP domain for a class with thread-safe caching
static void* FindClassAcrossImages(const char* namespaze, const char* name) {
    if (!g_il2cppDomain || !g_pfn_domain_get_assemblies || !g_pfn_assembly_get_image || !g_pfn_class_from_name) {
        return nullptr;
    }
    std::string key = std::string(namespaze ? namespaze : "") + "." + (name ? name : "");
    {
        std::lock_guard<std::mutex> lock(s_classCacheMutex);
        auto it = s_classCache.find(key);
        if (it != s_classCache.end()) return it->second;
    }

    size_t count = 0;
    void** assemblies = g_pfn_domain_get_assemblies(g_il2cppDomain, &count);
    if (!assemblies || count == 0) return nullptr;

    for (size_t i = 0; i < count; i++) {
        void* img = g_pfn_assembly_get_image(assemblies[i]);
        if (!img) continue;
        void* klass = g_pfn_class_from_name(img, namespaze, name);
        if (klass) {
            std::lock_guard<std::mutex> lock(s_classCacheMutex);
            s_classCache[key] = klass;
            return klass;
        }
    }
    return nullptr;
}

static void* FindLiveObjectInScene(const char* namespaze, const char* className) {
    void* attached = ManualThreadAttach();
    void* result = nullptr;
    void* klass = FindClassAcrossImages(namespaze, className);
    if (!klass || !g_pfn_class_get_type || !g_pfn_type_get_object) goto done;
    {
        void* klassUnityObj = FindClassAcrossImages("UnityEngine", "Object");
        if (!klassUnityObj) goto done;
        if (g_pfn_class_is_assignable_from && !g_pfn_class_is_assignable_from(klassUnityObj, klass)) goto done;

        void* type = g_pfn_class_get_type(klass);
        if (!type) goto done;
        void* typeObj = g_pfn_type_get_object(type);
        if (!typeObj) goto done;

        void* methodFind = g_pfn_class_get_method_from_name(klassUnityObj, "FindObjectOfType", 1);
        if (methodFind) {
            void* args[1] = { typeObj };
            void* exc = nullptr;
            __try {
                void* res = g_pfn_runtime_invoke(methodFind, nullptr, args, &exc);
                if (!exc && res) { result = res; goto done; }
            } __except (EXCEPTION_EXECUTE_HANDLER) {}
        }

        void* methodFind2 = g_pfn_class_get_method_from_name(klassUnityObj, "FindObjectOfType", 2);
        if (methodFind2) {
            bool includeInactive = true;
            void* args2[2] = { typeObj, &includeInactive };
            void* exc2 = nullptr;
            __try {
                void* res2 = g_pfn_runtime_invoke(methodFind2, nullptr, args2, &exc2);
                if (!exc2 && res2) { result = res2; goto done; }
            } __except (EXCEPTION_EXECUTE_HANDLER) {}
        }
    }
done:
    ManualThreadDetach(attached);
    return result;
}

static bool SetObjectActive(void* unityComponentOrGameObject, bool active) {
    if (!unityComponentOrGameObject) return false;
    void* attached = ManualThreadAttach();
    bool success = false;

    void* klassGO = FindClassAcrossImages("UnityEngine", "GameObject");
    void* klassComp = FindClassAcrossImages("UnityEngine", "Component");
    if (!klassGO || !klassComp) goto setactive_done;
    {
        void* gameObject = unityComponentOrGameObject;
        void* methodGetGO = g_pfn_class_get_method_from_name(klassComp, "get_gameObject", 0);
        if (methodGetGO) {
            void* exc = nullptr;
            __try {
                void* go = g_pfn_runtime_invoke(methodGetGO, unityComponentOrGameObject, nullptr, &exc);
                if (!exc && go) gameObject = go;
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                goto setactive_done;
            }
        }

        void* methodSetActive = g_pfn_class_get_method_from_name(klassGO, "SetActive", 1);
        if (methodSetActive) {
            void* args[1] = { &active };
            void* exc = nullptr;
            __try {
                g_pfn_runtime_invoke(methodSetActive, gameObject, args, &exc);
                success = (!exc);
            } __except (EXCEPTION_EXECUTE_HANDLER) {}
        }
    }
setactive_done:
    ManualThreadDetach(attached);
    return success;
}

static void* GetMenuSceneLoaderInstance() {
    void* inst = g_pMenuSceneLoaderInstance.load();
    if (inst) return inst;

    inst = FindLiveObjectInScene("", "MenuSceneLoader");
    if (!inst) inst = FindLiveObjectInScene("Recreate", "MenuSceneLoader");
    if (inst) {
        g_pMenuSceneLoaderInstance.store(inst);
        ReFixLog("[IL2CPP] Successfully discovered MenuSceneLoader instance via FindObjectOfType: %p", inst);
        return inst;
    }
    return nullptr;
}

static void* GetWallBreakerInstance() {
    void* inst = g_pWallBreakerInstance.load();
    if (inst) return inst;

    void* klassWallBreaker = FindClassAcrossImages("HeoUi.Launch", "WallBreaker");
    if (klassWallBreaker) {
        if (g_pfn_runtime_class_init) g_pfn_runtime_class_init(klassWallBreaker);
        if (g_pfn_class_get_field_from_name && g_pfn_field_static_get_value) {
            void* fieldSingleton = g_pfn_class_get_field_from_name(klassWallBreaker, "s_Singleton");
            if (fieldSingleton) {
                void* singletonInst = nullptr;
                g_pfn_field_static_get_value(fieldSingleton, &singletonInst);
                if (singletonInst) {
                    g_pWallBreakerInstance.store(singletonInst);
                    ReFixLog("[IL2CPP] Discovered WallBreaker via s_Singleton: %p", singletonInst);
                    return singletonInst;
                }
            }
        }
    }

    inst = FindLiveObjectInScene("HeoUi.Launch", "WallBreaker");
    if (inst) {
        g_pWallBreakerInstance.store(inst);
        ReFixLog("[IL2CPP] Discovered WallBreaker via FindLiveObjectInScene: %p", inst);
        return inst;
    }

    return nullptr;
}

static void* ResolveRealCodePointer(void* pCode) {
    if (!pCode) return nullptr;
    uint8_t* p = (uint8_t*)pCode;
    for (int i = 0; i < 32; i++) {
        if (p[i] != 0xCC && p[i] != 0x90 && p[i] != 0xFA) {
            if (i > 0) {
                ReFixLog("[IL2CPP] Advanced code pointer from %p to %p (+%d bytes padding skipped)", pCode, p + i, i);
            }
            return (void*)(p + i);
        }
    }
    return pCode;
}

static std::unordered_set<void*> g_hookedIl2CppAddrs;
static std::mutex g_hookedIl2CppMutex;
static std::wstring g_il2cppProbeFile;
static std::wstring g_il2cppFallbackFile;

static bool IsSafeHookPrologue(void* pCode) {
    if (!pCode) return false;
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(pCode, &mbi, sizeof(mbi)) == 0 || mbi.State != MEM_COMMIT) return false;
    const DWORD execMask = PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
    if ((mbi.Protect & execMask) == 0 || (mbi.Protect & PAGE_GUARD) != 0) return false;

    const uint8_t* code = reinterpret_cast<const uint8_t*>(pCode);
    __try {
        unsigned int offset = 0;
        while (offset < 5) {
            hde64s hs{};
            const unsigned int len = hde64_disasm(code + offset, &hs);
            if (len == 0 || (hs.flags & F_ERROR) != 0) return false;
            // Reject functions whose body terminates before MinHook's 5-byte jump fits.
            if (hs.opcode == 0xC3 || hs.opcode == 0xC2 || hs.opcode == 0xCB || hs.opcode == 0xCA ||
                hs.opcode == 0xCC || hs.opcode == 0xF4) {
                return false;
            }
            offset += len;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    return true;
}

static bool IsCodeUniqueInClass(void* klass, void* targetMethod, void* targetCode) {
    if (!klass || !targetCode || !g_pfn_class_get_methods) return true;
    void* iter = nullptr;
    void* m = nullptr;
    while ((m = g_pfn_class_get_methods(klass, &iter)) != nullptr) {
        if (m == targetMethod) continue;
        void* raw = *reinterpret_cast<void**>(m);
        if (!raw) continue;
        if (ResolveRealCodePointer(raw) == targetCode) return false;
    }
    return true;
}

static bool TryQueueIl2CppCodeHook(void* klass, void* method, void* pCode, void* detour, void** orig,
                                   const char* logTag, bool checkIcf) {
    if (!pCode || !detour || !orig) return false;
    if (!IsSafeHookPrologue(pCode)) {
        ReFixLog("[IL2CPP] Skipping unsafe/short prologue for %s at %p", logTag, pCode);
        return false;
    }
    if (checkIcf && klass && method && !IsCodeUniqueInClass(klass, method, pCode)) {
        ReFixLog("[IL2CPP] Skipping ICF-folded method %s at %p", logTag, pCode);
        return false;
    }
    std::lock_guard<std::mutex> lock(g_hookedIl2CppMutex);
    if (g_hookedIl2CppAddrs.count(pCode) != 0) {
        ReFixLog("[IL2CPP] Skipping duplicate hook target for %s at %p", logTag, pCode);
        return false;
    }
    if (MH_CreateHook(pCode, detour, orig) != MH_OK) return false;
    MH_QueueEnableHook(pCode);
    g_hookedIl2CppAddrs.insert(pCode);
    return true;
}

static bool TryQueueIl2CppHook(void* klass, const char* methodName, int argCount,
                               void* detour, void** orig, const char* logTag, bool checkIcf = true) {
    if (!klass || !methodName || !g_pfn_class_get_method_from_name) return false;
    void* method = g_pfn_class_get_method_from_name(klass, methodName, argCount);
    if (!method) return false;
    void* pCode = ResolveRealCodePointer(*reinterpret_cast<void**>(method));
    return TryQueueIl2CppCodeHook(klass, method, pCode, detour, orig, logTag, checkIcf);
}

static void* ResolveConcreteMethod(void* obj, void* intfMethod, void* fallbackKlass, const char* methodName) {
    if (obj && intfMethod && g_pfn_object_get_virtual_method) {
        void* virt = g_pfn_object_get_virtual_method(obj, intfMethod);
        if (virt) return virt;
    }

    void* objKlass = (obj && g_pfn_object_get_class) ? g_pfn_object_get_class(obj) : nullptr;
    void* targetKlasses[2] = { objKlass, fallbackKlass };

    for (int k = 0; k < 2; k++) {
        void* klass = targetKlasses[k];
        if (!klass) continue;

        if (g_pfn_class_get_methods && g_pfn_method_get_name) {
            void* iter = nullptr;
            void* m = nullptr;
            while ((m = g_pfn_class_get_methods(klass, &iter)) != nullptr) {
                const char* name = g_pfn_method_get_name(m);
                if (name && (strcmp(name, methodName) == 0 || strstr(name, methodName) != nullptr)) {
                    return m;
                }
            }
        }
    }

    return intfMethod;
}

static void* FindClassMethod(void* klass, const char* methodName) {
    if (!klass || !methodName) return nullptr;
    if (g_pfn_class_get_methods && g_pfn_method_get_name) {
        void* iter = nullptr;
        void* m = nullptr;
        while ((m = g_pfn_class_get_methods(klass, &iter)) != nullptr) {
            const char* name = g_pfn_method_get_name(m);
            if (name && strcmp(name, methodName) == 0) {
                return m;
            }
        }
    }
    for (int args = 0; args <= 4; args++) {
        void* m = g_pfn_class_get_method_from_name(klass, methodName, args);
        if (m) return m;
    }
    return nullptr;
}

static bool ReadIniBool(const char* section, const char* key, bool defaultValue);

static bool ActivateP2PModeInternal() {
    ScopedThreadAttach il2cppAttach;

    void* klassUtils = FindClassAcrossImages("Recreate.Scripts.Network.P2PRoom", "P2PRoomUtils");
    if (!klassUtils) return false;

    bool success = false;

    // OpenP2PMode (param_count = 0, static)
    void* methodOpenP2P = g_pfn_class_get_method_from_name(klassUtils, "OpenP2PMode", 0);
    if (methodOpenP2P) {
        void* exc = nullptr;
        g_pfn_runtime_invoke(methodOpenP2P, nullptr, nullptr, &exc);
        if (!exc) {
            ReFixLog("[IL2CPP] P2PRoomUtils.OpenP2PMode() executed successfully");
            success = true;
        } else {
            ReFixLog("[IL2CPP] P2PRoomUtils.OpenP2PMode() exception %p", exc);
        }
    }

    // The game's built-in fake room data is only needed when no local backend serves the room operations
    // (createRoom/describeRoom/listRoom). Set the field directly: SwitchP2PFakeData() toggles, so calling
    // it on every activation (startup + transition) would flip it back.
    bool useFakeData = (ReFixPABackend::Port() == 0);
    if (ReFixIL2CPPScene::SetStaticFieldValue(klassUtils, "useFakeData", &useFakeData)) {
        ReFixLog("[IL2CPP] P2PRoomUtils.useFakeData set to %s", useFakeData ? "true" : "false");
    }

    // Verify IsP2PMode()
    void* methodIsP2P = g_pfn_class_get_method_from_name(klassUtils, "IsP2PMode", 0);
    if (methodIsP2P) {
        void* exc = nullptr;
        void* resObj = g_pfn_runtime_invoke(methodIsP2P, nullptr, nullptr, &exc);
        if (!exc && resObj) {
            bool isP2P = *(bool*)((uint8_t*)resObj + sizeof(void*) * 2);
            ReFixLog("[IL2CPP] P2PRoomUtils.IsP2PMode() status: %s", isP2P ? "TRUE" : "FALSE");
        }
    }

    return success;
}

static bool SetCanEnterNemoLandOnInstance(void* instance, bool canEnter) {
    if (!instance) return false;
    void* attached = ManualThreadAttach();

    void* klassLoader = FindClassAcrossImages("", "MenuSceneLoader");
    if (!klassLoader) klassLoader = FindClassAcrossImages("Recreate", "MenuSceneLoader");
    if (!klassLoader) { ManualThreadDetach(attached); return false; }
    if (g_pfn_runtime_class_init) g_pfn_runtime_class_init(klassLoader);

    // 1. set_canEnterNemoLand (param_count = 1, instance)
    void* methodSetCanEnter = g_pfn_class_get_method_from_name(klassLoader, "set_canEnterNemoLand", 1);
    if (methodSetCanEnter) {
        void* args[1] = { &canEnter };
        void* exc = nullptr;
        __try {
            g_pfn_runtime_invoke(methodSetCanEnter, instance, args, &exc);
            if (!exc) {
                ReFixLog("[IL2CPP] MenuSceneLoader.set_canEnterNemoLand(%s) executed on instance %p", canEnter ? "true" : "false", instance);
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            ReFixLog("[IL2CPP] Exception absorbed in MenuSceneLoader.set_canEnterNemoLand");
        }
    }

    // 2. set_platformInitSuccess (param_count = 1, instance)
    void* methodSetPlat = g_pfn_class_get_method_from_name(klassLoader, "set_platformInitSuccess", 1);
    if (methodSetPlat) {
        bool val = true;
        void* args[1] = { &val };
        void* exc = nullptr;
        __try {
            g_pfn_runtime_invoke(methodSetPlat, instance, args, &exc);
            if (!exc) {
                ReFixLog("[IL2CPP] MenuSceneLoader.set_platformInitSuccess(true) executed on instance %p", instance);
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            ReFixLog("[IL2CPP] Exception absorbed in MenuSceneLoader.set_platformInitSuccess");
        }
    }

    // 3. set_isAwakeComplete (param_count = 1, instance)
    void* methodSetAwake = g_pfn_class_get_method_from_name(klassLoader, "set_isAwakeComplete", 1);
    if (methodSetAwake) {
        bool val = true;
        void* args[1] = { &val };
        void* exc = nullptr;
        __try {
            g_pfn_runtime_invoke(methodSetAwake, instance, args, &exc);
            if (!exc) {
                ReFixLog("[IL2CPP] MenuSceneLoader.set_isAwakeComplete(true) executed on instance %p", instance);
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            ReFixLog("[IL2CPP] Exception absorbed in MenuSceneLoader.set_isAwakeComplete");
        }
    }

    // 4. set_existInterruption(false) -> Clears modal interruption state on loader
    void* methodSetInterr = g_pfn_class_get_method_from_name(klassLoader, "set_existInterruption", 1);
    if (methodSetInterr) {
        bool val = false;
        void* args[1] = { &val };
        void* exc = nullptr;
        __try {
            g_pfn_runtime_invoke(methodSetInterr, instance, args, &exc);
            if (!exc) {
                ReFixLog("[IL2CPP] MenuSceneLoader.set_existInterruption(false) executed on instance %p", instance);
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            ReFixLog("[IL2CPP] Exception absorbed in MenuSceneLoader.set_existInterruption");
        }
    }

    ManualThreadDetach(attached);
    return true;
}

static bool IsMethodCallable(void* method) {
    if (!method) return false;
    void* pCode = *(void**)method;
    return pCode != nullptr;
}

static void DispatchUiPhaseToObject(void* obj, int phase) {
    if (!obj) return;
    void* klassObj = g_pfn_object_get_class ? g_pfn_object_get_class(obj) : nullptr;
    if (!klassObj) return;

    void* targetMethod = nullptr;
    if (g_pfn_class_get_methods && g_pfn_method_get_name) {
        void* iter = nullptr;
        void* m = nullptr;
        while ((m = g_pfn_class_get_methods(klassObj, &iter)) != nullptr) {
            const char* name = g_pfn_method_get_name(m);
            if (name && strstr(name, "OnUiPhaseChanged") != nullptr) {
                targetMethod = m;
                break;
            }
        }
    }
    if (!targetMethod && g_pfn_class_get_method_from_name) {
        targetMethod = g_pfn_class_get_method_from_name(klassObj, "OnUiPhaseChanged", 1);
        if (!targetMethod) targetMethod = g_pfn_class_get_method_from_name(klassObj, "Recreate.LaunchUiPhase.IUiPhaseCallback.OnUiPhaseChanged", 1);
    }

    if (IsMethodCallable(targetMethod)) {
        void* args[1] = { &phase };
        void* exc = nullptr;
        __try {
            g_pfn_runtime_invoke(targetMethod, obj, args, &exc);
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
}

static void DispatchUiPhaseToAllCallbacks(int phase) {
    __try {
        // Dispatch directly to known active launch instances with safety checks
        void* wb = GetWallBreakerInstance();
        if (wb) DispatchUiPhaseToObject(wb, phase);

        void* ss = g_pSelectServerPaneUiInstance.load();
        if (ss) DispatchUiPhaseToObject(ss, phase);

        void* dep = FindLiveObjectInScene("HeoUi.Launch.Departure", "DeparturePaneUi");
        if (dep) DispatchUiPhaseToObject(dep, phase);

        void* launch = FindLiveObjectInScene("HeoUi.Launch", "LaunchUi");
        if (launch) DispatchUiPhaseToObject(launch, phase);

        void* prog = FindLiveObjectInScene("HeoUi.Launch.TextProgress", "TextProgressPaneUi");
        if (prog) DispatchUiPhaseToObject(prog, phase);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ReFixLog("[IL2CPP] Exception absorbed in DispatchUiPhaseToAllCallbacks(%d)", phase);
    }
}

static void TransitionWallBreaker(void* wallBreakerInst) {
    if (!wallBreakerInst) return;
    ReFixLog("[IL2CPP] TransitionWallBreaker executing on %p", wallBreakerInst);

    void* klassWallBreaker = FindClassAcrossImages("HeoUi.Launch", "WallBreaker");
    if (!klassWallBreaker && g_pfn_object_get_class) klassWallBreaker = g_pfn_object_get_class(wallBreakerInst);

    // 1. Dispatch Departure (10 / 5) and EnterNemoLand (12 / 6)
    DispatchUiPhaseToObject(wallBreakerInst, 10);
    DispatchUiPhaseToObject(wallBreakerInst, 5);
    DispatchUiPhaseToObject(wallBreakerInst, 12);
    DispatchUiPhaseToObject(wallBreakerInst, 6);

    // 2. Invoke PlayEnterAnimationAsync (param_count = 0)
    if (klassWallBreaker) {
        void* methodEnter = g_pfn_class_get_method_from_name(klassWallBreaker, "PlayEnterAnimationAsync", 0);
        if (IsMethodCallable(methodEnter)) {
            void* exc = nullptr;
            __try {
                g_pfn_runtime_invoke(methodEnter, wallBreakerInst, nullptr, &exc);
                ReFixLog("[IL2CPP] WallBreaker.PlayEnterAnimationAsync() invoked (exc=%p)", exc);
            } __except (EXCEPTION_EXECUTE_HANDLER) {}
        }

        // 3. Deactivate uiBackgroundGo (white background quad)
        if (g_pfn_class_get_field_from_name && g_pfn_field_get_value) {
            void* fBg = g_pfn_class_get_field_from_name(klassWallBreaker, "uiBackgroundGo");
            if (fBg) {
                void* bgGo = nullptr;
                g_pfn_field_get_value(wallBreakerInst, fBg, &bgGo);
                if (bgGo) {
                    SetObjectActive(bgGo, false);
                    ReFixLog("[IL2CPP] WallBreaker.uiBackgroundGo set inactive");
                }
            }

            // 4. Deactivate groundGo
            void* fGround = g_pfn_class_get_field_from_name(klassWallBreaker, "groundGo");
            if (fGround) {
                void* groundGo = nullptr;
                g_pfn_field_get_value(wallBreakerInst, fGround, &groundGo);
                if (groundGo) {
                    SetObjectActive(groundGo, false);
                    ReFixLog("[IL2CPP] WallBreaker.groundGo set inactive");
                }
            }

            // 5. Deactivate castMemberStayColliderGo
            void* fCol = g_pfn_class_get_field_from_name(klassWallBreaker, "castMemberStayColliderGo");
            if (fCol) {
                void* colGo = nullptr;
                g_pfn_field_get_value(wallBreakerInst, fCol, &colGo);
                if (colGo) {
                    SetObjectActive(colGo, false);
                    ReFixLog("[IL2CPP] WallBreaker.castMemberStayColliderGo set inactive");
                }
            }

            // 6. Deactivate launch camera (cam)
            void* fCam = g_pfn_class_get_field_from_name(klassWallBreaker, "cam");
            if (fCam) {
                void* camInst = nullptr;
                g_pfn_field_get_value(wallBreakerInst, fCam, &camInst);
                if (camInst) {
                    SetObjectActive(camInst, false);
                    ReFixLog("[IL2CPP] WallBreaker.cam set inactive");
                }
            }
        }
    }

    // 7. Deactivate the WallBreaker GameObject itself so the 3D NemoLand menu is unobstructed
    SetObjectActive(wallBreakerInst, false);
    ReFixLog("[IL2CPP] WallBreaker GameObject set inactive");
}

static void CompleteLoginFlowTree(void* loaderInst) {
    if (!loaderInst) return;
    void* klassLoader = FindClassAcrossImages("", "MenuSceneLoader");
    if (!klassLoader) klassLoader = FindClassAcrossImages("Recreate", "MenuSceneLoader");
    if (!klassLoader) return;

    if (g_pfn_class_get_field_from_name && g_pfn_field_get_value) {
        void* fTree = g_pfn_class_get_field_from_name(klassLoader, "m_LoginFlowTree");
        if (fTree) {
            void* treeInst = nullptr;
            g_pfn_field_get_value(loaderInst, fTree, &treeInst);
            if (treeInst) {
                ReFixLog("[IL2CPP] Found LoginFlowTree instance %p on MenuSceneLoader", treeInst);
                void* klassTree = FindClassAcrossImages("Recreate.LoginFlow", "LoginFlowTree");
                if (klassTree) {
                    void* methodOnTreeComp = g_pfn_class_get_method_from_name(klassTree, "OnTreeCompleted", 1);
                    if (IsMethodCallable(methodOnTreeComp)) {
                        int state = 5; // TaskStatus.RanToCompletion
                        void* args[1] = { &state };
                        void* exc = nullptr;
                        __try {
                            g_pfn_runtime_invoke(methodOnTreeComp, treeInst, args, &exc);
                            ReFixLog("[IL2CPP] LoginFlowTree.OnTreeCompleted(5) invoked (exc=%p)", exc);
                        } __except (EXCEPTION_EXECUTE_HANDLER) {}
                    }
                }
            }
        }
    }
}

// HybridCLR hot-update DLLs register the NemoLand login subtree through the static
// InjectionNode.flowNodeGetter (set by Recreate.LoadingJit.LoadingUtils.InjectLoadingNode).
static void LogHotUpdateInjectionState() {
    ReFixIL2CPPScene::LogManagedAssemblies();
    ReFixIL2CPPScene::LogClassPresence("Recreate.LoadingJit", "LoadingUtils");
    ReFixIL2CPPScene::LogStaticReference("Recreate.LoginFlow", "InjectionNode", "flowNodeGetter");
}

static void LogLoginFlowState(void* loaderInst, const char* label) {
    if (!loaderInst || !g_pfn_class_get_field_from_name || !g_pfn_field_get_value || !g_pfn_object_get_class) return;
    void* fTree = g_pfn_class_get_field_from_name(g_pfn_object_get_class(loaderInst), "m_LoginFlowTree");
    if (!fTree) return;
    void* treeInst = nullptr;
    g_pfn_field_get_value(loaderInst, fTree, &treeInst);
    if (!treeInst) return;
    void* fRoot = g_pfn_class_get_field_from_name(g_pfn_object_get_class(treeInst), "m_Root");
    if (!fRoot) return;
    void* rootNode = nullptr;
    g_pfn_field_get_value(treeInst, fRoot, &rootNode);
    ReFixIL2CPPScene::LogFlowNodeTree(label, rootNode);
}

static void* GetNavigatorBridgeInstance() {
    void* klassNav = FindClassAcrossImages("Recreate", "NemoLandNavigatorBridge");
    if (!klassNav) return nullptr;
    if (g_pfn_runtime_class_init) g_pfn_runtime_class_init(klassNav);
    void* methodGetBridge = g_pfn_class_get_method_from_name(klassNav, "get_bridge", 0);
    if (!IsMethodCallable(methodGetBridge)) return nullptr;
    void* exc = nullptr;
    void* bridgeInst = nullptr;
    __try {
        bridgeInst = g_pfn_runtime_invoke(methodGetBridge, nullptr, nullptr, &exc);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ReFixLog("[IL2CPP] Exception calling NemoLandNavigatorBridge.get_bridge");
        return nullptr;
    }
    return exc ? nullptr : bridgeInst;
}

// Resolves a parameterless INemoLandNavigatorBridge member on the live bridge object. The concrete
// implementation may live in a HybridCLR hot-update assembly, so dispatch through the interface vtable
// first, then fall back to the concrete class (implicit or explicit interface implementation).
static void* ResolveBridgeMethod(void* bridgeInst, const char* methodName) {
    void* klassIface = FindClassAcrossImages("Recreate", "INemoLandNavigatorBridge");
    void* ifaceMethod = klassIface ? g_pfn_class_get_method_from_name(klassIface, methodName, 0) : nullptr;
    if (ifaceMethod && g_pfn_object_get_virtual_method) {
        void* impl = g_pfn_object_get_virtual_method(bridgeInst, ifaceMethod);
        if (IsMethodCallable(impl)) return impl;
    }
    void* klassConcrete = g_pfn_object_get_class ? g_pfn_object_get_class(bridgeInst) : nullptr;
    if (!klassConcrete) return nullptr;
    void* m = g_pfn_class_get_method_from_name(klassConcrete, methodName, 0);
    if (IsMethodCallable(m)) return m;
    std::string explicitName = std::string("Recreate.INemoLandNavigatorBridge.") + methodName;
    m = g_pfn_class_get_method_from_name(klassConcrete, explicitName.c_str(), 0);
    return IsMethodCallable(m) ? m : nullptr;
}

static void LogIl2CppException(const char* context, void* exc) {
    char msg[512] = { 0 };
    if (exc && g_pfn_format_exception) {
        __try {
            g_pfn_format_exception(exc, msg, sizeof(msg) - 1);
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
    ReFixLog("[IL2CPP] %s threw exception %p: %s", context, exc, msg[0] ? msg : "<unformatted>");
}

static void* InvokeResolvedMethod(void* method, void* obj, const char* context, bool* ok) {
    *ok = false;
    void* exc = nullptr;
    void* res = nullptr;
    __try {
        res = g_pfn_runtime_invoke(method, obj, nullptr, &exc);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ReFixLog("[IL2CPP] SEH exception invoking %s", context);
        return nullptr;
    }
    if (exc) {
        LogIl2CppException(context, exc);
        return nullptr;
    }
    *ok = true;
    return res;
}

static bool InvokeBridgeMethod(void* bridgeInst, const char* methodName) {
    void* method = ResolveBridgeMethod(bridgeInst, methodName);
    if (!method) {
        ReFixLog("[IL2CPP] NemoLandNavigatorBridge.%s() could not be resolved to callable code", methodName);
        return false;
    }
    bool ok = false;
    InvokeResolvedMethod(method, bridgeInst, methodName, &ok);
    if (ok) ReFixLog("[IL2CPP] NemoLandNavigatorBridge.%s() executed successfully", methodName);
    return ok;
}

static void LogBridgeBool(void* bridgeInst, const char* getter) {
    void* method = ResolveBridgeMethod(bridgeInst, getter);
    if (!method) return;
    bool ok = false;
    void* boxed = InvokeResolvedMethod(method, bridgeInst, getter, &ok);
    if (!ok || !boxed) return;
    bool value = *(bool*)((uint8_t*)boxed + sizeof(void*) * 2);
    ReFixLog("[IL2CPP]   bridge.%s = %s", getter, value ? "true" : "false");
}

static void LogBridgeString(void* bridgeInst, const char* getter) {
    void* method = ResolveBridgeMethod(bridgeInst, getter);
    if (!method) return;
    bool ok = false;
    void* str = InvokeResolvedMethod(method, bridgeInst, getter, &ok);
    if (ok) ReFixLog("[IL2CPP]   bridge.%s = '%s'", getter, ReFixIL2CPPScene::StringToUtf8(str).c_str());
}

static void LogNavigatorBridgeState(const char* label) {
    void* bridgeInst = GetNavigatorBridgeInstance();
    ReFixLog("[IL2CPP] NemoLand bridge state (%s): instance=%p", label, bridgeInst);
    if (!bridgeInst) return;
    ReFixIL2CPPScene::LogObjectClass("  bridge class", bridgeInst);
    LogBridgeBool(bridgeInst, "get_isLoaded");
    LogBridgeBool(bridgeInst, "get_isLaunchAnimationDone");
    LogBridgeBool(bridgeInst, "get_isTravelStateInProgress");
    LogBridgeBool(bridgeInst, "get_isTravelStateCompleted");
    LogBridgeString(bridgeInst, "get_currZoneString");
    LogBridgeString(bridgeInst, "get_nextZoneString");
}

static void ArmPostTransitionProbes(bool cameraSafeguard) {
    s_probeCameraSafeguard.store(cameraSafeguard);
    s_nextPostTransitionProbe.store(0);
    s_transitionTick.store(GetTickCount() | 1); // never 0: 0 means "not armed"
}

static bool TransitionToMainMenuInternal() {
    void* attached = ManualThreadAttach();

    bool anySuccess = false;

    void* loaderInst = g_pMenuSceneLoaderInstance.load();
    if (!loaderInst) {
        loaderInst = GetMenuSceneLoaderInstance();
    }

    // 0. Snapshot runtime state so black-screen / stalled-login issues can be diagnosed from ReFix.log
    LogHotUpdateInjectionState();
    ReFixIL2CPPScene::LogCameraInventory("pre-transition");
    LogLoginFlowState(loaderInst, "LoginFlowTree.m_Root (pre-transition)");
    LogNavigatorBridgeState("pre-transition");

    // 1. Setup MenuSceneLoader flags & complete login flow tree
    if (loaderInst) {
        ReFixLog("[IL2CPP] Transition: Configuring MenuSceneLoader flags on %p", loaderInst);
        SetCanEnterNemoLandOnInstance(loaderInst, true);
        CompleteLoginFlowTree(loaderInst);
    }

    // 2. Dispatch UiPhase Departure (10 / 5) and EnterNemoLand (12 / 6) to all registered callbacks
    ReFixLog("[IL2CPP] Transition: Dispatching UiPhase Departure (10/5) and EnterNemoLand (12/6)...");
    DispatchUiPhaseToAllCallbacks(10);
    DispatchUiPhaseToAllCallbacks(5);
    DispatchUiPhaseToAllCallbacks(12);
    DispatchUiPhaseToAllCallbacks(6);

    // 3. Handle WallBreaker (PlayEnterAnimationAsync, disable camera, disable white background)
    void* wbInst = GetWallBreakerInstance();
    if (wbInst) {
        TransitionWallBreaker(wbInst);
        anySuccess = true;
    }

    // 4. Cleanly deactivate all launch UI canvas overlays so 3D scene is unobstructed
    __try {
        void* depView = FindLiveObjectInScene("HeoUi.Launch.Departure.View", "DeparturePaneUiView");
        if (depView) {
            SetObjectActive(depView, false);
            ReFixLog("[IL2CPP] DeparturePaneUiView set inactive");
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}

    __try {
        void* splashView = FindLiveObjectInScene("HeoUi.Launch.Splash.View", "SplashUiView");
        if (splashView) {
            SetObjectActive(splashView, false);
            ReFixLog("[IL2CPP] SplashUiView set inactive");
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}

    __try {
        void* srvView = FindLiveObjectInScene("HeoUi.Launch.SelectServer.View", "SelectServerPaneUiView");
        if (srvView) {
            SetObjectActive(srvView, false);
            ReFixLog("[IL2CPP] SelectServerPaneUiView set inactive");
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}

    __try {
        void* progView = FindLiveObjectInScene("HeoUi.Launch.TextProgress.View", "TextProgressPaneUiView");
        if (progView) {
            SetObjectActive(progView, false);
            ReFixLog("[IL2CPP] TextProgressPaneUiView set inactive");
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}

    __try {
        void* launchView = FindLiveObjectInScene("HeoUi.Launch.View", "LaunchUiView");
        if (launchView) {
            SetObjectActive(launchView, false);
            ReFixLog("[IL2CPP] LaunchUiView set inactive");
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}

    // 5. Load the NemoLand Hall scene and navigate to the root zone through the live navigator bridge
    ReFixLog("[IL2CPP] Transition: Resolving NemoLandNavigatorBridge.get_bridge()...");
    void* bridgeInst = GetNavigatorBridgeInstance();
    if (bridgeInst) {
        ReFixLog("[IL2CPP] NemoLandNavigatorBridge.get_bridge() returned instance %p", bridgeInst);
        ReFixIL2CPPScene::LogObjectClass("NemoLandNavigatorBridge.bridge", bridgeInst);
        if (InvokeBridgeMethod(bridgeInst, "LoadHallScene")) anySuccess = true;
        if (InvokeBridgeMethod(bridgeInst, "GoToRootZone")) anySuccess = true;
    } else {
        ReFixLog("[IL2CPP] NemoLandNavigatorBridge.get_bridge() returned null (hot-update bridge not injected yet?)");
    }

    // 6. Switch music to Hall via SoundManager
    ReFixLog("[IL2CPP] Transition: Switching SoundManager to Hall...");
    void* soundInst = g_pSoundManagerInstance.load();
    void* klassSound = FindClassAcrossImages("", "SoundManager");
    if (!klassSound) klassSound = FindClassAcrossImages("Recreate", "SoundManager");
    if (klassSound) {
        void* methodPlayHall = g_pfn_class_get_method_from_name(klassSound, "PlayHallOrRoomMusic", 0);
        if (IsMethodCallable(methodPlayHall)) {
            void* exc = nullptr;
            __try {
                g_pfn_runtime_invoke(methodPlayHall, nullptr, nullptr, &exc);
                ReFixLog("[IL2CPP] SoundManager.PlayHallOrRoomMusic() executed");
            } __except (EXCEPTION_EXECUTE_HANDLER) {}
        }

        if (soundInst) {
            void* methodEnterHall = g_pfn_class_get_method_from_name(klassSound, "EnterHall", 0);
            if (IsMethodCallable(methodEnterHall)) {
                void* exc = nullptr;
                __try {
                    g_pfn_runtime_invoke(methodEnterHall, soundInst, nullptr, &exc);
                    ReFixLog("[IL2CPP] SoundManager.EnterHall() executed on instance %p", soundInst);
                } __except (EXCEPTION_EXECUTE_HANDLER) {}
            }
        }
    }

    // 7. Cleanly dismiss modal progress overlay and launch UI canvas so the 3D NemoLand Hall is rendered
    __try {
        void* progView = FindLiveObjectInScene("HeoUi.Launch.TextProgress.View", "TextProgressPaneUiView");
        if (progView) {
            SetObjectActive(progView, false);
            ReFixLog("[IL2CPP] TextProgressPaneUiView set inactive");
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}

    __try {
        void* launchView = FindLiveObjectInScene("HeoUi.Launch.View", "LaunchUiView");
        if (launchView) {
            SetObjectActive(launchView, false);
            ReFixLog("[IL2CPP] LaunchUiView set inactive");
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}

    // 8. Final UiPhase Destroy (14 / 7) dispatch
    DispatchUiPhaseToAllCallbacks(14);
    DispatchUiPhaseToAllCallbacks(7);

    ArmPostTransitionProbes(true);
    ReFixLog("[IL2CPP] TransitionToMainMenuInternal completed (anySuccess=%s)", anySuccess ? "true" : "false");
    ManualThreadDetach(attached);
    return anySuccess;
}

// Master connection function: called on server confirm/apply or depart
static void ConnectToP2PAndEnterMainMenu(void* selectServerSelf) {
    if (s_hasTransitioned.exchange(true)) return; // Prevent double transition

    ReFixLog("[IL2CPP] ===================================================================");
    ReFixLog("[IL2CPP] Master Connection Triggered: Bypassing AWS cloud -> Steam P2P SDR");
    ReFixLog("[IL2CPP] ===================================================================");

    // 1. Enable local P2P mode & fake data
    ActivateP2PModeInternal();

    // 2. Close SelectServerPaneUi cleanly
    if (selectServerSelf) {
        void* klassSelectServer = FindClassAcrossImages("HeoUi.Launch.SelectServer", "SelectServerPaneUi");
        if (klassSelectServer) {
            void* methodHide = g_pfn_class_get_method_from_name(klassSelectServer, "Hide", 0);
            if (methodHide) {
                void* excH = nullptr;
                __try {
                    g_pfn_runtime_invoke(methodHide, selectServerSelf, nullptr, &excH);
                    ReFixLog("[IL2CPP] SelectServerPaneUi.Hide() executed");
                } __except (EXCEPTION_EXECUTE_HANDLER) {}
            }

            if (g_pfn_class_get_field_from_name && g_pfn_field_get_value) {
                void* fieldView = g_pfn_class_get_field_from_name(klassSelectServer, "m_View");
                if (fieldView) {
                    void* viewInst = nullptr;
                    g_pfn_field_get_value(selectServerSelf, fieldView, &viewInst);
                    if (viewInst) {
                        SetObjectActive(viewInst, false);
                        ReFixLog("[IL2CPP] SelectServerPaneUi.m_View set inactive");
                    }
                }
            }
        }
    }

    // 3. Transition to main menu
    TransitionToMainMenuInternal();
}

// Runs staged camera/bridge/login diagnostics after the transition and, once the hall had time to load,
// guarantees a camera renders to the backbuffer so the screen cannot stay permanently black.
static void RunPostTransitionProbes() {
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
    ReFixPAOffline::LogLoadingGate(g_pMenuSceneLoaderInstance.load());
    ReFixIL2CPPScene::LogCameraInventory(tag);
    if (s_probeCameraSafeguard.load() && idx >= kFirstScreenCameraSafeguardProbe && !ReFixIL2CPPScene::EnsureScreenCamera()) {
        ReFixLog("[IL2CPP] Screen camera safeguard (%s): no camera could be activated", tag);
    }
    if (idx == kFirstScreenCameraSafeguardProbe) {
        LogHotUpdateInjectionState();
        LogLoginFlowState(g_pMenuSceneLoaderInstance.load(), tag);
    }
}

// Hooked NemoLandNavigatorBridge.get_isLaunchAnimationDone - once ReFix has driven the launch transition
// the WallBreaker launch animation is skipped, so report it as done to release the hall camera director.
static bool Hooked_Bridge_IsLaunchAnimationDone(void* selfOrMethod, void* method) {
    if (s_hasTransitioned.load()) return true;
    if (!g_orig_Bridge_IsLaunchAnimationDone) return false;
    return g_orig_Bridge_IsLaunchAnimationDone(selfOrMethod, method);
}

// ICF guard: identical-code-folded methods share one body; hooking it would change unrelated methods.
static bool IsCodeUniqueInClass(void* klass, void* method) {
    if (!klass || !method || !g_pfn_class_get_methods) return false;
    void* code = *(void**)method;
    void* iter = nullptr;
    void* m = nullptr;
    while ((m = g_pfn_class_get_methods(klass, &iter)) != nullptr) {
        if (m != method && *(void**)m == code) return false;
    }
    return true;
}

// Trivial bodies (e.g. "movzx eax, byte [rcx+X]; ret") are folded across unrelated classes by the linker,
// so a 'ret' within the first few bytes means hooking would also hijack other types' getters.
static const int kTrivialBodyMaxBytes = 8;
static bool IsTrivialBody(const void* code) {
    const uint8_t* p = (const uint8_t*)code;
    for (int i = 0; i < kTrivialBodyMaxBytes; i++) {
        if (p[i] == 0xC3) return true;
    }
    return false;
}

static void HookBridgeLaunchAnimationDone() {
    void* klassNav = FindClassAcrossImages("Recreate", "NemoLandNavigatorBridge");
    void* method = klassNav ? g_pfn_class_get_method_from_name(klassNav, "get_isLaunchAnimationDone", 0) : nullptr;
    if (!IsMethodCallable(method)) return;
    void* pCode = ResolveRealCodePointer(*(void**)method);
    if (!IsCodeUniqueInClass(klassNav, method) || IsTrivialBody(pCode)) {
        ReFixLog("[IL2CPP] Skipping NemoLandNavigatorBridge.get_isLaunchAnimationDone hook: body may be shared (ICF)");
        return;
    }
    if (pCode && MH_CreateHook(pCode, (void*)Hooked_Bridge_IsLaunchAnimationDone, (void**)&g_orig_Bridge_IsLaunchAnimationDone) == MH_OK) {
        MH_EnableHook(pCode);
        ReFixLog("[IL2CPP] Hooked NemoLandNavigatorBridge.get_isLaunchAnimationDone at %p", pCode);
    }
}

// Hooked SoundManager.FixedUpdate - executes queued transition on Unity main thread
static void Hooked_SoundManager_FixedUpdate(void* self, void* method) {
    if (self) g_pSoundManagerInstance.store(self);

    if (g_orig_SoundManager_FixedUpdate) {
        __try {
            g_orig_SoundManager_FixedUpdate(self, method);
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }

    if (s_pendingMainThreadTransition.exchange(false)) {
        ReFixLog("[IL2CPP] Executing queued P2P transition on Unity main thread (via SoundManager.FixedUpdate)...");
        ConnectToP2PAndEnterMainMenu(g_pSelectServerPaneUiInstance.load());
    }
    ReFixPAOffline::MainThreadTick();
    RunPostTransitionProbes();
}

// Hooked WallBreaker.Awake - captures active WallBreaker instance
static void Hooked_WallBreaker_Awake(void* self, void* method) {
    if (self) {
        g_pWallBreakerInstance.store(self);
        ReFixLog("[IL2CPP] >>> WallBreaker.Awake: Captured instance %p <<<", self);
    }
    if (g_orig_WallBreaker_Awake) {
        __try {
            g_orig_WallBreaker_Awake(self, method);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            ReFixLog("[IL2CPP] Exception absorbed in WallBreaker.Awake");
        }
    }
}

// Hooked MenuSceneLoader.Awake - captures active loader instance
static void Hooked_MenuSceneLoader_Awake(void* self, void* method) {
    if (self) g_pMenuSceneLoaderInstance.store(self);
    ReFixLog("[IL2CPP] >>> MenuSceneLoader.Awake: Captured instance %p <<<", self);

    if (g_orig_MenuSceneLoader_Awake) {
        __try {
            g_orig_MenuSceneLoader_Awake(self, method);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            ReFixLog("[IL2CPP] Exception absorbed in MenuSceneLoader.Awake");
        }
    }

    // Ensure flags on the instance
    SetCanEnterNemoLandOnInstance(self, true);
}

// Hooked MenuSceneLoader.RequestInterruption - captures instance and forwards to game UI
static void Hooked_MenuSceneLoader_RequestInterruption(void* self, void* interruption, void* arg2, void* method) {
    if (self) g_pMenuSceneLoaderInstance.store(self);
    // Only the server-selection modal arms the watchdog; earlier interruptions (platform init, hot update)
    // must not trigger a transition before the hot-update assemblies are loaded.
    if ((uintptr_t)interruption == kWorldSelectInterruption && !s_interruptionSeen.load()) {
        s_interruptionTime.store(GetTickCount());
        s_interruptionSeen.store(true);
    }
    ReFixLog("[IL2CPP] MenuSceneLoader.RequestInterruption called on instance %p (interruption=%p) -> dispatching to game UI", self, interruption);
    if (g_orig_MenuSceneLoader_RequestInterruption) {
        __try {
            g_orig_MenuSceneLoader_RequestInterruption(self, interruption, arg2, method);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            ReFixLog("[IL2CPP] Exception absorbed in MenuSceneLoader.RequestInterruption");
        }
    }
}

// Hooked P2PRoomUtils.IsP2PMode - always true
static bool Hooked_P2PRoomUtils_IsP2PMode(void* method) {
    return true;
}

// Hooked PlayerReportingService - bypass ban check HTTP calls for PlaySide / generic games
typedef bool (*fn_PlayerReporting_ShouldSkipReportingHttp_t)(void* settings, void* method);
static fn_PlayerReporting_ShouldSkipReportingHttp_t g_orig_PlayerReporting_ShouldSkipReportingHttp = nullptr;
static bool Hooked_PlayerReporting_ShouldSkipReportingHttp(void* settings, void* method) {
    ReFixLog("[IL2CPP] PlayerReportingService.ShouldSkipReportingHttp intercepted -> returning true (bypassing ban check HTTP)");
    return true;
}

typedef bool (*fn_PlayerReporting_CanUseReportingApi_t)(void* method);
static fn_PlayerReporting_CanUseReportingApi_t g_orig_PlayerReporting_CanUseReportingApi = nullptr;
static bool Hooked_PlayerReporting_CanUseReportingApi(void* method) {
    ReFixLog("[IL2CPP] PlayerReportingService.CanUseReportingApi intercepted -> returning false");
    return false;
}

// Hooked SelectServerPaneUi.OnApplyButtonClick
// When user clicks Confirmar/Apply, DO NOT call official AWS connection. Route straight to P2P!

typedef void* (*fn_NetworkRunner_StartGame_t)(void* self, void* args, void* method);
static fn_NetworkRunner_StartGame_t g_orig_NetworkRunner_StartGame = nullptr;

static void* Hooked_NetworkRunner_StartGame(void* self, void* args, void* method) {
    if (args) {
        int32_t* pGameMode = reinterpret_cast<int32_t*>(args);
        int32_t originalMode = *pGameMode;

        if (ReadIniBool("Fusion", "ForceHost", false)) {
            bool isLobbyOwner = true;
            uint64_t activeLobby = UnrealSteamEmu::GetActiveLobbyID();
            if (activeLobby != 0) {
                uint64_t owner = UnrealSteamEmu::Matchmaking_GetLobbyOwner(activeLobby);
                uint64_t selfId = UnrealSteamEmu::GetLocalSteamID();
                isLobbyOwner = (owner == 0 || owner == selfId);
            }
            if (isLobbyOwner) {
                *pGameMode = 4; // Host
                ReFixLog("[Fusion IL2CPP] Overriding StartGameArgs.GameMode from %d to Host (4)", originalMode);
            } else {
                *pGameMode = 5; // Client
                ReFixLog("[Fusion IL2CPP] Overriding StartGameArgs.GameMode from %d to Client (5)", originalMode);
            }
        } else {
            ReFixLog("[Fusion IL2CPP] NetworkRunner.StartGame invoked with GameMode %d", originalMode);
        }
    }
    return g_orig_NetworkRunner_StartGame ? g_orig_NetworkRunner_StartGame(self, args, method) : nullptr;
}

typedef void (*fn_AuthenticationValues_set_AuthType_t)(void* self, uint8_t value, void* method);
typedef void (*fn_AuthenticationValues_AddAuthParameter_t)(void* self, void* key, void* value, void* method);

static fn_AuthenticationValues_set_AuthType_t g_orig_PrAuth_set_AuthType = nullptr;
static fn_AuthenticationValues_set_AuthType_t g_orig_FusionAuth_set_AuthType = nullptr;
static fn_AuthenticationValues_AddAuthParameter_t g_orig_PrAuth_AddAuthParameter = nullptr;
static fn_AuthenticationValues_AddAuthParameter_t g_orig_FusionAuth_AddAuthParameter = nullptr;

static uint8_t SanitizeAuthType(uint8_t value) {
    if (!refix::overlay::settings::IsOfficialServersActive() && ReadIniBool("Photon", "ForceAnonymous", true)) {
        return 255; // CustomAuthenticationType.None
    }
    return value;
}

static void DispatchSafeAddAuthParameter(fn_AuthenticationValues_AddAuthParameter_t orig, const char* tag,
                                         void* self, void* key, void* value, void* method) {
    if (!orig) return;
    if (!key) {
        static std::atomic<bool> s_loggedNullKey{ false };
        if (!s_loggedNullKey.exchange(true)) {
            ReFixLog("[Photon IL2CPP] %s.AddAuthParameter: skipping null key", tag);
        }
        return;
    }
    if (!value) {
        static std::atomic<bool> s_loggedNullVal{ false };
        if (!s_loggedNullVal.exchange(true)) {
            ReFixLog("[Photon IL2CPP] %s.AddAuthParameter: substituting empty string for null value to prevent Uri.EscapeDataString ArgumentNullException",
                     tag);
        }
        if (g_pfn_string_new) {
            value = g_pfn_string_new("");
        }
        if (!value) return;
    }
    orig(self, key, value, method);
}

static void Hooked_PrAuth_set_AuthType(void* self, uint8_t value, void* method) {
    value = SanitizeAuthType(value);
    if (g_orig_PrAuth_set_AuthType) {
        g_orig_PrAuth_set_AuthType(self, value, method);
    }
}

static void Hooked_FusionAuth_set_AuthType(void* self, uint8_t value, void* method) {
    value = SanitizeAuthType(value);
    if (g_orig_FusionAuth_set_AuthType) {
        g_orig_FusionAuth_set_AuthType(self, value, method);
    }
}

static void Hooked_PrAuth_AddAuthParameter(void* self, void* key, void* value, void* method) {
    DispatchSafeAddAuthParameter(g_orig_PrAuth_AddAuthParameter, "Photon.Realtime", self, key, value, method);
}

static void Hooked_FusionAuth_AddAuthParameter(void* self, void* key, void* value, void* method) {
    DispatchSafeAddAuthParameter(g_orig_FusionAuth_AddAuthParameter, "Fusion.Photon.Realtime", self, key, value, method);
}

typedef void (*fn_ApplyAuthenticationTicketParameters_t)(void* self, void* arg1, void* arg2, void* method);
static fn_ApplyAuthenticationTicketParameters_t g_orig_ApplyAuthenticationTicketParameters = nullptr;

static void Hooked_ApplyAuthenticationTicketParameters(void* self, void* arg1, void* arg2, void* method) {
    if (!refix::overlay::settings::IsOfficialServersActive() && ReadIniBool("Photon", "BypassTicket", true)) {
        ReFixLog("[Photon IL2CPP] Bypassing ApplyAuthenticationTicketParameters for anonymous LAN handshake");
        return;
    }
    if (g_orig_ApplyAuthenticationTicketParameters) {
        g_orig_ApplyAuthenticationTicketParameters(self, arg1, arg2, method);
    }
}

// Photon / Fusion Custom Authentication HTTP Checker Bypass
typedef void* (*fn_CheckAuthenticationViaHTTP_t)(void* self, void* auth, void* method);
static fn_CheckAuthenticationViaHTTP_t g_orig_CheckAuthenticationViaHTTP = nullptr;

typedef bool (*fn_CheckAuthCoroutine_MoveNext_t)(void* self, void* method);
static fn_CheckAuthCoroutine_MoveNext_t g_orig_CheckAuthCoroutine_MoveNext = nullptr;

static int g_offset_Status_PhotonAuth = 0;

static bool Hooked_CheckAuthCoroutine_MoveNext(void* self, void* method) {
    if (!refix::overlay::settings::IsOfficialServersActive() &&
        (ReadIniBool("Photon", "BypassCustomAuth", true) || ReadIniBool("Photon", "ForceAnonymous", true))) {
        if (self) {
            void* parent = *(void**)((char*)self + 0x20);
            if (parent && g_offset_Status_PhotonAuth > 0) {
                *(int32_t*)((char*)parent + g_offset_Status_PhotonAuth) = 2; // Success
                ReFixLog("[Photon IL2CPP] Coroutine MoveNext: forced Status_PhotonAuthentication = 2 (Success)");
            }
            void* authObj = *(void**)((char*)self + 0x28);
            if (authObj && g_pfn_string_new) {
                void* dummyToken = g_pfn_string_new("refix_photon_token");
                *(void**)((char*)authObj + 0x20) = dummyToken;
            }
        }
        return false;
    }
    return g_orig_CheckAuthCoroutine_MoveNext ? g_orig_CheckAuthCoroutine_MoveNext(self, method) : false;
}

static void* Hooked_CheckAuthenticationViaHTTP(void* self, void* auth, void* method) {
    const bool bypass = !refix::overlay::settings::IsOfficialServersActive() &&
                        (ReadIniBool("Photon", "BypassCustomAuth", true) || ReadIniBool("Photon", "ForceAnonymous", true));
    if (bypass) {
        ReFixLog("[Photon IL2CPP] CheckAuthenticationViaHTTP called, forcing Status = 2 (Success)");
        if (self && g_offset_Status_PhotonAuth > 0) {
            *(int32_t*)((char*)self + g_offset_Status_PhotonAuth) = 2;
        }
        if (auth && g_pfn_string_new) {
            void* dummyToken = g_pfn_string_new("refix_photon_token");
            *(void**)((char*)auth + 0x20) = dummyToken;
        }
    }
    void* coro = g_orig_CheckAuthenticationViaHTTP ? g_orig_CheckAuthenticationViaHTTP(self, auth, method) : nullptr;
    if (coro && bypass) {
        // IL2CPP IEnumerator state is stored at offset 0x10; -1 indicates finished/disposed.
        *(int32_t*)((char*)coro + 0x10) = -1;
        ReFixLog("[Photon IL2CPP] Marked coroutine %p as completed (state = -1)", coro);
    }
    return coro;
}

typedef bool (*fn_Platform_InternetCheck_t)(void* self, void* method);
static fn_Platform_InternetCheck_t g_orig_Platform_InternetCheck = nullptr;

static bool Hooked_Platform_InternetCheck(void* self, void* method) {
    static bool s_logged = false;
    if (!s_logged) {
        s_logged = true;
        ReFixLog("[IL2CPP] Platform InternetCheck called -> returning true (connected) [further calls throttled]");
    }
    return true;
}

typedef void* (*fn_AirlockPeer_PhotonAuth_t)(void* self, void* args, bool requireAuthentication, void* photonAuth, void* method);
static fn_AirlockPeer_PhotonAuth_t g_orig_AirlockPeer_PhotonAuth = nullptr;

static void* Hooked_AirlockPeer_PhotonAuth(void* self, void* args, bool requireAuthentication, void* photonAuth, void* method) {
    ReFixLog("[Photon IL2CPP] AirlockPeer.PhotonAuth called (requireAuthentication=%d)", (int)requireAuthentication);
    if (!refix::overlay::settings::IsOfficialServersActive() &&
        (ReadIniBool("Photon", "BypassCustomAuth", true) || ReadIniBool("Photon", "ForceAnonymous", true))) {
        requireAuthentication = false;
        ReFixLog("[Photon IL2CPP] AirlockPeer.PhotonAuth: Overriding requireAuthentication to false for LAN/Offline host/join");
    }
    if (g_orig_AirlockPeer_PhotonAuth) {
        return g_orig_AirlockPeer_PhotonAuth(self, args, requireAuthentication, photonAuth, method);
    }
    return nullptr;
}

typedef void (*fn_InternetCheckFailed_t)(void* self, bool fatal, void* message, bool retry, void* method);
static fn_InternetCheckFailed_t g_orig_InternetCheckFailed = nullptr;

static void Hooked_InternetCheckFailed(void* self, bool fatal, void* message, bool retry, void* method) {
    ReFixLog("[IL2CPP] CheckInternetConnection.InternetCheckFailed called! fatal=%d, retry=%d", fatal, retry);
    if (!refix::overlay::settings::IsOfficialServersActive() &&
        (ReadIniBool("Photon", "BypassCustomAuth", true) || ReadIniBool("Photon", "ForceAnonymous", true))) {
        if (self && g_offset_Status_PhotonAuth > 0) {
            *(int32_t*)((char*)self + g_offset_Status_PhotonAuth) = 2; // Force success
        }
        ReFixLog("[IL2CPP] Suppressed InternetCheckFailed, forced Status_PhotonAuthentication = 2");
        return;
    }
    if (g_orig_InternetCheckFailed) {
        g_orig_InternetCheckFailed(self, fatal, message, retry, method);
    }
}

// Inventory and Item Data Bypass (generic for IL2CPP titles with online cosmetic/inventory checks)
typedef void* (*fn_InventoryManager_Initialize_t)(void* self, void* arg1, void* arg2);
static fn_InventoryManager_Initialize_t g_orig_InventoryManager_Initialize = nullptr;

typedef void* (*fn_InventoryManager_UpdateItemData_t)(void* self, void* method);
static fn_InventoryManager_UpdateItemData_t g_orig_InventoryManager_UpdateItemData = nullptr;

typedef bool (*fn_InventoryManager_IsPurchased_t)(void* self, void* itemKey, void* method);
static fn_InventoryManager_IsPurchased_t g_orig_InventoryManager_IsPurchased = nullptr;

typedef bool (*fn_UpdateItemData_MoveNext_t)(void* self, void* method);
static fn_UpdateItemData_MoveNext_t g_orig_UpdateItemData_MoveNext = nullptr;

static int g_offset_UpdateItemDataStatus = 0;
static int g_offset_UpdateItemData_This = 0x20;

static void ForceInventorySuccess(void* invMgr) {
    if (!invMgr) return;
    if (g_offset_UpdateItemDataStatus > 0) {
        *(int32_t*)((char*)invMgr + g_offset_UpdateItemDataStatus) = 2; // Succeeded
    }
}

static void* Hooked_InventoryManager_Initialize(void* self, void* arg1, void* arg2) {
    void* task = nullptr;
    if (g_orig_InventoryManager_Initialize) {
        task = g_orig_InventoryManager_Initialize(self, arg1, arg2);
    }
    if (self && ReadIniBool("Inventory", "BypassOnlineInventory", true)) {
        ForceInventorySuccess(self);
        ReFixLog("[Inventory IL2CPP] InventoryManager.Initialize: pre-set Status = 2 (Succeeded)");
    }
    return task;
}

static void* Hooked_InventoryManager_UpdateItemData(void* self, void* method) {
    void* coro = nullptr;
    if (g_orig_InventoryManager_UpdateItemData) {
        coro = g_orig_InventoryManager_UpdateItemData(self, method);
    }
    if (self && ReadIniBool("Inventory", "BypassOnlineInventory", true)) {
        ForceInventorySuccess(self);
        ReFixLog("[Inventory IL2CPP] InventoryManager.UpdateItemData: pre-set Status = 2 (Succeeded)");
    }
    return coro;
}

static bool Hooked_InventoryManager_IsPurchased(void* self, void* itemKey, void* method) {
    if (ReadIniBool("Inventory", "UnlockAll", true)) {
        return true;
    }
    return g_orig_InventoryManager_IsPurchased ? g_orig_InventoryManager_IsPurchased(self, itemKey, method) : false;
}

static bool Hooked_UpdateItemData_MoveNext(void* self, void* method) {
    if (ReadIniBool("Inventory", "BypassOnlineInventory", true)) {
        if (self) {
            void* parent = *(void**)((char*)self + g_offset_UpdateItemData_This);
            if (parent) {
                ForceInventorySuccess(parent);
                ReFixLog("[Inventory IL2CPP] Coroutine UpdateItemData MoveNext: forced Status = 2 (Succeeded)");
            }
        }
        return false;
    }
    return g_orig_UpdateItemData_MoveNext ? g_orig_UpdateItemData_MoveNext(self, method) : false;
}

typedef void (*fn_MenuManager_GotoDefaultMenu_t)(void* self, void* method);
static fn_MenuManager_GotoDefaultMenu_t g_pfn_MenuManager_GotoDefaultMenu = nullptr;

typedef void (*fn_MenuManager_GotoNextMenu_t)(void* self, void* nextMenu, void* method);
static fn_MenuManager_GotoNextMenu_t g_orig_MenuManager_GotoNextMenu = nullptr;

enum class SkipFtueEosLogin { Unavailable, Ready, Pending, Finished };
static std::atomic<SkipFtueEosLogin> g_skipFtueEosLogin{SkipFtueEosLogin::Unavailable};

using EosPlayerLoopUpdate = void (*)(void* self, void* method);
static EosPlayerLoopUpdate g_orig_EosPlayerLoopUpdate = nullptr;
static void* g_eosShouldAttemptLogin = nullptr;
static void* g_eosStartCoroutine = nullptr;
static void* g_eosInitialized = nullptr;
static void* g_eosShutdown = nullptr;
static void* g_eosPlatform = nullptr;
static void* g_eosAttemptingLogin = nullptr;
static void* g_eosLoggedIn = nullptr;
static void* g_eosLoginCoroutine = nullptr;

static void Hooked_EosPlayerLoopUpdate(void* self, void* method) {
    g_orig_EosPlayerLoopUpdate(self, method);
    if (!self || g_skipFtueEosLogin.load() != SkipFtueEosLogin::Pending) return;

    // The game owns this instance and calls its player loop on the Unity main thread.
    // Waiting here works whether InitializeEOS ran before or after the menu bypass.
    bool initialized = false, shutdown = false;
    void* platform = nullptr;
    g_pfn_field_get_value(self, g_eosInitialized, &initialized);
    g_pfn_field_get_value(self, g_eosShutdown, &shutdown);
    g_pfn_field_get_value(self, g_eosPlatform, &platform);
    if (!initialized || shutdown || !platform) return;

    bool attempting = false, loggedIn = false;
    void* loginCoroutine = nullptr;
    g_pfn_field_get_value(self, g_eosAttemptingLogin, &attempting);
    g_pfn_field_get_value(self, g_eosLoggedIn, &loggedIn);
    g_pfn_field_get_value(self, g_eosLoginCoroutine, &loginCoroutine);
    g_skipFtueEosLogin.store(SkipFtueEosLogin::Finished);
    if (attempting || loggedIn || loginCoroutine) {
        ReFixLog("[IL2CPP] SkipFTUE: EOS Connect login already started");
        return;
    }

    // This IEnumerator starts EOSLogin and preserves the game's completion callbacks.
    void* exception = nullptr;
    void* enumerator = g_pfn_runtime_invoke(g_eosShouldAttemptLogin, self, nullptr, &exception);
    if (!enumerator || exception) {
        ReFixLog("[IL2CPP] SkipFTUE: could not create EOS Connect login coroutine (exception=%p)", exception);
        return;
    }
    void* args[] = {enumerator};
    void* coroutine = g_pfn_runtime_invoke(g_eosStartCoroutine, self, args, &exception);
    if (!coroutine || exception) {
        ReFixLog("[IL2CPP] SkipFTUE: could not schedule EOS Connect login (exception=%p)", exception);
        return;
    }
    ReFixLog("[IL2CPP] SkipFTUE: scheduled EOS Connect login on the Unity main thread");
}

static void InstallSkipFtueEosLoginHook(HMODULE gameAssembly) {
    if (!g_pfn_runtime_invoke || !g_pfn_field_get_value || !g_pfn_class_get_field_from_name ||
        !g_pfn_class_is_assignable_from) return;

    void* manager = FindClassAcrossImages("SG.EosSDK", "EOSManager");
    void* playerLoop = FindClassAcrossImages("SG.PlayerLoops", "CustomPlayerLoop");
    if (!manager || !playerLoop || !g_pfn_class_is_assignable_from(playerLoop, manager)) return;

    g_eosShouldAttemptLogin = g_pfn_class_get_method_from_name(manager, "ShouldAttemptEOSLogin", 0);
    g_eosStartCoroutine = g_pfn_class_get_method_from_name(playerLoop, "StartCoroutine", 1);
    void* update = g_pfn_class_get_method_from_name(manager, "PlayerLoopUpdate", 0);
    g_eosInitialized = g_pfn_class_get_field_from_name(manager, "_initialized");
    g_eosShutdown = g_pfn_class_get_field_from_name(manager, "_isShutdown");
    g_eosPlatform = g_pfn_class_get_field_from_name(manager, "_eosPlatform");
    g_eosAttemptingLogin = g_pfn_class_get_field_from_name(manager, "_attemptingLogin");
    g_eosLoggedIn = g_pfn_class_get_field_from_name(manager, "_isLoggedIn");
    g_eosLoginCoroutine = g_pfn_class_get_field_from_name(manager, "_attemptEOSCoroutine");
    using MethodGetClass = void* (*)(void*);
    auto methodGetClass = (MethodGetClass)GetProcAddress(gameAssembly, "il2cpp_method_get_class");
    if (!g_eosShouldAttemptLogin || !g_eosStartCoroutine || !update || !g_eosInitialized ||
        !g_eosShutdown || !g_eosPlatform || !g_eosAttemptingLogin || !g_eosLoggedIn || !g_eosLoginCoroutine ||
        !methodGetClass || methodGetClass(update) != manager) {
        ReFixLog("[IL2CPP] SkipFTUE: EOS Connect login hook unavailable for this game version");
        return;
    }

    void* code = ResolveRealCodePointer(*(void**)update);
    if (code && MH_CreateHook(code, (void*)Hooked_EosPlayerLoopUpdate, (void**)&g_orig_EosPlayerLoopUpdate) == MH_OK &&
        MH_EnableHook(code) == MH_OK) {
        g_skipFtueEosLogin.store(SkipFtueEosLogin::Ready);
    } else {
        ReFixLog("[IL2CPP] SkipFTUE: could not hook EOSManager.PlayerLoopUpdate");
    }
}

static void Hooked_MenuManager_GotoNextMenu(void* self, void* nextMenu, void* method) {
    if (self && g_pfn_MenuManager_GotoDefaultMenu && ReadIniBool("Inventory", "SkipFTUE", true)) {
        auto expected = SkipFtueEosLogin::Ready;
        if (!nextMenu && g_skipFtueEosLogin.compare_exchange_strong(expected, SkipFtueEosLogin::Pending)) {
            ReFixLog("[IL2CPP] SkipFTUE: queued EOS Connect login for the initialized EOSManager");
        }
        ReFixLog("[IL2CPP] MenuManager.GotoNextMenu -> redirecting directly to GotoDefaultMenu() (MainMenu)");
        g_pfn_MenuManager_GotoDefaultMenu(self, nullptr);
        return;
    }
    if (g_orig_MenuManager_GotoNextMenu) {
        g_orig_MenuManager_GotoNextMenu(self, nextMenu, method);
    }
}

static void Hooked_SelectServer_OnApplyButtonClick(void* self, void* method) {
    if (self) g_pSelectServerPaneUiInstance.store(self);
    ReFixLog("[IL2CPP] >>> SelectServerPaneUi.OnApplyButtonClick (Confirm) clicked! <<<");
    if (ReFixPAOffline::IsEngaged() && g_orig_SelectServer_OnApplyButtonClick) {
        // Login-free mode: the game's own TrailBlazer flow handles the selection and enters NemoLand.
        g_orig_SelectServer_OnApplyButtonClick(self, method);
        return;
    }
    ConnectToP2PAndEnterMainMenu(self);
}

// Hooked SelectServerPaneUi.OnCellViewSelect
// When user clicks/selects ANY server row in the list, update visual selection (selection highlight / radio button)
static void Hooked_SelectServer_OnCellViewSelect(void* self, void* cellView, int dataIndex, void* method) {
    if (self) g_pSelectServerPaneUiInstance.store(self);
    ReFixLog("[IL2CPP] >>> SelectServerPaneUi.OnCellViewSelect: row %d selected <<<", dataIndex);

    // Call original first to let the UI update its selection highlight
    if (g_orig_SelectServer_OnCellViewSelect) {
        __try {
            g_orig_SelectServer_OnCellViewSelect(self, cellView, dataIndex, method);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            ReFixLog("[IL2CPP] Handled exception in SelectServerPaneUi.OnCellViewSelect");
        }
    }
}


static std::string ResolveReFixIniPath() {
    auto dirOf = [](HMODULE mod) -> std::string {
        char buf[MAX_PATH] = {};
        if (!GetModuleFileNameA(mod, buf, MAX_PATH)) return {};
        std::string s(buf);
        size_t pos = s.find_last_of("\\/");
        return pos != std::string::npos ? s.substr(0, pos + 1) : std::string();
    };
    const std::string exeDir = dirOf(nullptr);
    HMODULE selfMod = nullptr;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCSTR>(&ResolveReFixIniPath), &selfMod);
    const std::string dllDir = dirOf(selfMod);
    if (!dllDir.empty() && GetFileAttributesA((dllDir + "ReFix.ini").c_str()) != INVALID_FILE_ATTRIBUTES) {
        return dllDir + "ReFix.ini";
    }
    std::string up;
    for (int i = 0; i < 6 && !exeDir.empty(); ++i, up += "..\\") {
        const std::string cand = exeDir + up + "ReFix.ini";
        if (GetFileAttributesA(cand.c_str()) != INVALID_FILE_ATTRIBUTES) return cand;
    }
    return (!exeDir.empty() ? exeDir : ".\\") + std::string("ReFix.ini");
}

static std::string ReadIniString(const char* section, const char* key, const char* defaultValue) {
    const std::string ini = ResolveReFixIniPath();
    char val[128] = { 0 };
    GetPrivateProfileStringA(section, key, defaultValue ? defaultValue : "", val, sizeof(val), ini.c_str());
    return std::string(val);
}

static bool ReadIniBool(const char* section, const char* key, bool defaultValue) {
    std::string val = ReadIniString(section, key, defaultValue ? "true" : "false");
    return (_stricmp(val.c_str(), "true") == 0 || val == "1" || _stricmp(val.c_str(), "yes") == 0 ||
            _stricmp(val.c_str(), "on") == 0);
}

// If the server-selection modal stays unattended, transition automatically so automated tests /
// idle users advance. Returns true once the watchdog has fired (or a transition already happened).
static bool RunTransitionWatchdog() {
    if (s_hasTransitioned.load()) return true;
    if (!s_interruptionSeen.load()) return false;
    DWORD elapsed = GetTickCount() - s_interruptionTime.load();
    if (elapsed <= kWatchdogDelayMs) return false;

    ReFixLog("[IL2CPP] Auto-transition watchdog triggered (elapsed=%lu ms) -> queueing main-thread NemoLand entrance", elapsed);
    s_pendingMainThreadTransition.store(true);

    // Wait up to 2 seconds for FixedUpdate to execute the transition on the main thread
    for (int w = 0; w < 8 && !s_hasTransitioned.load(); w++) {
        Sleep(250);
    }

    // If still not executed (e.g. SoundManager not running FixedUpdate yet), fallback to direct call
    if (!s_hasTransitioned.load()) {
        ReFixLog("[IL2CPP] Watchdog fallback: executing direct transition from watcher thread...");
        ConnectToP2PAndEnterMainMenu(g_pSelectServerPaneUiInstance.load());
    }
    return true;
}

typedef bool (*fn_IL2CPP_ConnectUsingSettings_t)(void* self, void* appSettings, void* method);
typedef bool (*fn_IL2CPP_CallConnect_t)(void* self, int serverType, void* method);
typedef bool (*fn_IL2CPP_ConnectNoArg_t)(void* self, void* method);
typedef bool (*fn_IL2CPP_ConnectStrArg_t)(void* self, void* strArg, void* method);

static fn_IL2CPP_ConnectUsingSettings_t g_orig_Il2cppLbcConnectUsingSettings = nullptr;
static fn_IL2CPP_ConnectUsingSettings_t g_orig_Il2cppRtConnectUsingSettings = nullptr;
static fn_IL2CPP_CallConnect_t g_orig_Il2cppLbcCallConnect = nullptr;
static fn_IL2CPP_CallConnect_t g_orig_Il2cppRtCallConnect = nullptr;
static fn_IL2CPP_ConnectNoArg_t g_orig_Il2cppLbcConnectToNameServer = nullptr;
static fn_IL2CPP_ConnectNoArg_t g_orig_Il2cppLbcConnectToMasterServer = nullptr;
static fn_IL2CPP_ConnectStrArg_t g_orig_Il2cppLbcConnectToRegionMaster = nullptr;
static fn_IL2CPP_ConnectNoArg_t g_orig_Il2cppLbcCallConnect0 = nullptr;

static fn_IL2CPP_ConnectUsingSettings_t g_orig_FusionLbcConnectUsingSettings = nullptr;
static fn_IL2CPP_ConnectUsingSettings_t g_orig_FusionRtConnectUsingSettings = nullptr;
static fn_IL2CPP_CallConnect_t g_orig_FusionLbcCallConnect = nullptr;
static fn_IL2CPP_CallConnect_t g_orig_FusionRtCallConnect = nullptr;
static fn_IL2CPP_ConnectNoArg_t g_orig_FusionLbcConnectToNameServer = nullptr;
static fn_IL2CPP_ConnectNoArg_t g_orig_FusionLbcConnectToMasterServer = nullptr;
static fn_IL2CPP_ConnectStrArg_t g_orig_FusionLbcConnectToRegionMaster = nullptr;
static fn_IL2CPP_ConnectNoArg_t g_orig_FusionLbcCallConnect0 = nullptr;

static void ForceIl2cppPhotonAppSettingsUdp(void* appSettings, const char* sourceTag) {
    if (!appSettings || !ReFixPhotonP2P::IsActive()) return;
    if (!g_pfn_object_get_class || !g_pfn_class_get_field_from_name || !g_pfn_field_get_value || !g_pfn_field_set_value) return;
    void* klass = g_pfn_object_get_class(appSettings);
    if (!klass) return;

    bool changed = false;
    uint32_t origProto = 999, origPort = 0;
    int32_t origAuth = -1;
    if (void* fProto = g_pfn_class_get_field_from_name(klass, "Protocol")) {
        uint32_t proto = 0;
        g_pfn_field_get_value(appSettings, fProto, &proto);
        origProto = proto & 0xFFu;
        if (origProto == 4u || origProto == 5u) { // WebSocket (4) or WebSocketSecure (5) -> Udp (0)
            uint32_t udp = 0;
            g_pfn_field_set_value(appSettings, fProto, &udp);
            changed = true;
        }
    }
    if (void* fAuth = g_pfn_class_get_field_from_name(klass, "AuthMode")) {
        int32_t auth = 0;
        g_pfn_field_get_value(appSettings, fAuth, &auth);
        origAuth = auth;
        if (auth == 2) { // AuthOnceWss (2) -> AuthOnce (1)
            int32_t authOnce = 1;
            g_pfn_field_set_value(appSettings, fAuth, &authOnce);
            changed = true;
        }
    }
    if (void* fPort = g_pfn_class_get_field_from_name(klass, "Port")) {
        uint32_t port = 0;
        g_pfn_field_get_value(appSettings, fPort, &port);
        origPort = port & 0xFFFFu;
        if (origPort == 19093 || origPort == 9093 || origPort == 443 || origPort == 80) {
            uint32_t zeroPort = 0;
            g_pfn_field_set_value(appSettings, fPort, &zeroPort);
            changed = true;
        }
    }
    void* fFallback = g_pfn_class_get_field_from_name(klass, "EnableProtocolFallback");
    void* fProxy = g_pfn_class_get_field_from_name(klass, "ProxyServer");
    void* curProxy = nullptr;
    if (fProxy) {
        g_pfn_field_get_value(appSettings, fProxy, &curProxy);
    }
    const bool needsUdpRewrite = changed || origProto == 4u || origProto == 5u || origAuth == 2 ||
                                 origPort == 19093u || origPort == 9093u || origPort == 443u || origPort == 80u ||
                                 curProxy != nullptr;
    if (needsUdpRewrite) {
        if (fFallback) {
            uint8_t fb = 1;
            g_pfn_field_set_value(appSettings, fFallback, &fb);
        }
        if (fProxy && curProxy != nullptr) {
            // Reference-type fields take the object pointer itself (nullptr), never &ptr.
            g_pfn_field_set_value(appSettings, fProxy, nullptr);
            changed = true;
        }
    }
    ReFixLog("[IL2CPP-Photon] %s: AppSettings(proto=%u, auth=%d, port=%u) changed=%d",
             sourceTag, origProto, origAuth, origPort, changed ? 1 : 0);
}

static void ForceIl2cppClientUdp(void* clientObj, const char* sourceTag) {
    if (!clientObj || !ReFixPhotonP2P::IsActive() || !g_pfn_object_get_class ||
        !g_pfn_class_get_field_from_name || !g_pfn_field_get_value || !g_pfn_field_set_value) return;
    void* klass = g_pfn_object_get_class(clientObj);
    if (!klass) return;
    for (const char* fname : { "<AppSettings>k__BackingField", "AppSettings", "appSettings" }) {
        if (void* fSettings = g_pfn_class_get_field_from_name(klass, fname)) {
            void* appSettings = nullptr;
            g_pfn_field_get_value(clientObj, fSettings, &appSettings);
            if (appSettings) ForceIl2cppPhotonAppSettingsUdp(appSettings, sourceTag);
        }
    }
    for (const char* peerField : { "<LoadBalancingPeer>k__BackingField", "LoadBalancingPeer", "loadBalancingPeer" }) {
        if (void* fPeer = g_pfn_class_get_field_from_name(klass, peerField)) {
            void* peerObj = nullptr;
            g_pfn_field_get_value(clientObj, fPeer, &peerObj);
            void* peerKlass = peerObj ? g_pfn_object_get_class(peerObj) : nullptr;
            if (peerKlass) {
                for (const char* tpField : { "<TransportProtocol>k__BackingField", "TransportProtocol", "transportProtocol" }) {
                    if (void* fTp = g_pfn_class_get_field_from_name(peerKlass, tpField)) {
                        uint32_t tp = 0;
                        g_pfn_field_get_value(peerObj, fTp, &tp);
                        uint32_t low = tp & 0xFFu;
                        if (low == 4u || low == 5u) {
                            uint32_t udp = 0;
                            g_pfn_field_set_value(peerObj, fTp, &udp);
                            ReFixLog("[IL2CPP-Photon] %s: forced LoadBalancingPeer TransportProtocol %u -> UDP", sourceTag, low);
                        }
                    }
                }
            }
        }
    }
}

static bool Hooked_Il2cppLbcConnectUsingSettings(void* self, void* appSettings, void* method) {
    ForceIl2cppPhotonAppSettingsUdp(appSettings, "LoadBalancingClient.ConnectUsingSettings");
    return g_orig_Il2cppLbcConnectUsingSettings ? g_orig_Il2cppLbcConnectUsingSettings(self, appSettings, method) : false;
}

static bool Hooked_Il2cppRtConnectUsingSettings(void* self, void* appSettings, void* method) {
    ForceIl2cppPhotonAppSettingsUdp(appSettings, "RealtimeClient.ConnectUsingSettings");
    return g_orig_Il2cppRtConnectUsingSettings ? g_orig_Il2cppRtConnectUsingSettings(self, appSettings, method) : false;
}

static bool Hooked_Il2cppLbcCallConnect(void* self, int serverType, void* method) {
    ForceIl2cppClientUdp(self, "LoadBalancingClient.CallConnect");
    return g_orig_Il2cppLbcCallConnect ? g_orig_Il2cppLbcCallConnect(self, serverType, method) : false;
}

static bool Hooked_Il2cppRtCallConnect(void* self, int serverType, void* method) {
    ForceIl2cppClientUdp(self, "RealtimeClient.CallConnect");
    return g_orig_Il2cppRtCallConnect ? g_orig_Il2cppRtCallConnect(self, serverType, method) : false;
}

static bool Hooked_Il2cppLbcConnectToNameServer(void* self, void* method) {
    ForceIl2cppClientUdp(self, "LoadBalancingClient.ConnectToNameServer");
    return g_orig_Il2cppLbcConnectToNameServer ? g_orig_Il2cppLbcConnectToNameServer(self, method) : false;
}

static bool Hooked_Il2cppLbcConnectToMasterServer(void* self, void* method) {
    ForceIl2cppClientUdp(self, "LoadBalancingClient.ConnectToMasterServer");
    return g_orig_Il2cppLbcConnectToMasterServer ? g_orig_Il2cppLbcConnectToMasterServer(self, method) : false;
}

static bool Hooked_Il2cppLbcConnectToRegionMaster(void* self, void* region, void* method) {
    ForceIl2cppClientUdp(self, "LoadBalancingClient.ConnectToRegionMaster");
    return g_orig_Il2cppLbcConnectToRegionMaster ? g_orig_Il2cppLbcConnectToRegionMaster(self, region, method) : false;
}

static bool Hooked_Il2cppLbcCallConnect0(void* self, void* method) {
    ForceIl2cppClientUdp(self, "LoadBalancingClient.CallConnect()");
    return g_orig_Il2cppLbcCallConnect0 ? g_orig_Il2cppLbcCallConnect0(self, method) : false;
}

static bool Hooked_FusionLbcConnectUsingSettings(void* self, void* appSettings, void* method) {
    ForceIl2cppPhotonAppSettingsUdp(appSettings, "Fusion.LoadBalancingClient.ConnectUsingSettings");
    return g_orig_FusionLbcConnectUsingSettings ? g_orig_FusionLbcConnectUsingSettings(self, appSettings, method) : false;
}

static bool Hooked_FusionRtConnectUsingSettings(void* self, void* appSettings, void* method) {
    ForceIl2cppPhotonAppSettingsUdp(appSettings, "Fusion.RealtimeClient.ConnectUsingSettings");
    return g_orig_FusionRtConnectUsingSettings ? g_orig_FusionRtConnectUsingSettings(self, appSettings, method) : false;
}

static bool Hooked_FusionLbcCallConnect(void* self, int serverType, void* method) {
    ForceIl2cppClientUdp(self, "Fusion.LoadBalancingClient.CallConnect");
    return g_orig_FusionLbcCallConnect ? g_orig_FusionLbcCallConnect(self, serverType, method) : false;
}

static bool Hooked_FusionRtCallConnect(void* self, int serverType, void* method) {
    ForceIl2cppClientUdp(self, "Fusion.RealtimeClient.CallConnect");
    return g_orig_FusionRtCallConnect ? g_orig_FusionRtCallConnect(self, serverType, method) : false;
}

static bool Hooked_FusionLbcConnectToNameServer(void* self, void* method) {
    ForceIl2cppClientUdp(self, "Fusion.LoadBalancingClient.ConnectToNameServer");
    return g_orig_FusionLbcConnectToNameServer ? g_orig_FusionLbcConnectToNameServer(self, method) : false;
}

static bool Hooked_FusionLbcConnectToMasterServer(void* self, void* method) {
    ForceIl2cppClientUdp(self, "Fusion.LoadBalancingClient.ConnectToMasterServer");
    return g_orig_FusionLbcConnectToMasterServer ? g_orig_FusionLbcConnectToMasterServer(self, method) : false;
}

static bool Hooked_FusionLbcConnectToRegionMaster(void* self, void* region, void* method) {
    ForceIl2cppClientUdp(self, "Fusion.LoadBalancingClient.ConnectToRegionMaster");
    return g_orig_FusionLbcConnectToRegionMaster ? g_orig_FusionLbcConnectToRegionMaster(self, region, method) : false;
}

static bool Hooked_FusionLbcCallConnect0(void* self, void* method) {
    ForceIl2cppClientUdp(self, "Fusion.LoadBalancingClient.CallConnect()");
    return g_orig_FusionLbcCallConnect0 ? g_orig_FusionLbcCallConnect0(self, method) : false;
}

static void PatchPhotonClientClass(const char* nsName, const char* className,
                                   fn_IL2CPP_ConnectUsingSettings_t* outConnOrig, void* hookConn,
                                   fn_IL2CPP_CallConnect_t* outCallOrig, void* hookCall,
                                   fn_IL2CPP_ConnectNoArg_t* outNsOrig, void* hookNs,
                                   fn_IL2CPP_ConnectNoArg_t* outCall0Orig, void* hookCall0,
                                   fn_IL2CPP_ConnectNoArg_t* outMasterOrig, void* hookMaster,
                                   fn_IL2CPP_ConnectStrArg_t* outRegionOrig, void* hookRegion) {
    void* klass = FindClassAcrossImages(nsName, className);
    if (!klass) return;
    const bool patchAll = ReadIniBool("Photon", "PatchIl2CppConnectAll", true);
    if (outConnOrig && hookConn &&
        TryQueueIl2CppHook(klass, "ConnectUsingSettings", 1, hookConn, (void**)outConnOrig, "Photon.ConnectUsingSettings")) {
        ReFixLog("[IL2CPP-Photon] Hooked %s.%s.ConnectUsingSettings", nsName, className);
    }
    if (patchAll && outCallOrig && hookCall &&
        TryQueueIl2CppHook(klass, "CallConnect", 1, hookCall, (void**)outCallOrig, "Photon.CallConnect(1)")) {
        ReFixLog("[IL2CPP-Photon] Hooked %s.%s.CallConnect", nsName, className);
    }
    if (patchAll && strcmp(className, "LoadBalancingClient") == 0) {
        if (outCall0Orig && hookCall0 &&
            TryQueueIl2CppHook(klass, "CallConnect", 0, hookCall0, (void**)outCall0Orig, "Photon.CallConnect(0)")) {
            ReFixLog("[IL2CPP-Photon] Hooked %s.%s.CallConnect()", nsName, className);
        }
        if (outMasterOrig && hookMaster &&
            TryQueueIl2CppHook(klass, "ConnectToMasterServer", 0, hookMaster, (void**)outMasterOrig, "Photon.ConnectToMasterServer")) {
            ReFixLog("[IL2CPP-Photon] Hooked %s.%s.ConnectToMasterServer", nsName, className);
        }
        if (outRegionOrig && hookRegion &&
            TryQueueIl2CppHook(klass, "ConnectToRegionMaster", 1, hookRegion, (void**)outRegionOrig, "Photon.ConnectToRegionMaster")) {
            ReFixLog("[IL2CPP-Photon] Hooked %s.%s.ConnectToRegionMaster", nsName, className);
        }
    }
    if (patchAll && outNsOrig && hookNs &&
        TryQueueIl2CppHook(klass, "ConnectToNameServer", 0, hookNs, (void**)outNsOrig, "Photon.ConnectToNameServer")) {
        ReFixLog("[IL2CPP-Photon] Hooked %s.%s.ConnectToNameServer", nsName, className);
    }
}

// UnityEngine.PlayerPrefs per-profile registry isolation hooks.
typedef int32_t (*fn_PlayerPrefs_GetInt2_t)(void* key, int32_t defaultValue, void* method);
typedef int32_t (*fn_PlayerPrefs_GetInt1_t)(void* key, void* method);
typedef float (*fn_PlayerPrefs_GetFloat2_t)(void* key, float defaultValue, void* method);
typedef float (*fn_PlayerPrefs_GetFloat1_t)(void* key, void* method);
typedef void* (*fn_PlayerPrefs_GetString2_t)(void* key, void* defaultValue, void* method);
typedef void* (*fn_PlayerPrefs_GetString1_t)(void* key, void* method);
typedef uint8_t (*fn_PlayerPrefs_SetInt_t)(void* key, int32_t value, void* method);
typedef void (*fn_PlayerPrefs_SetIntVoid_t)(void* key, int32_t value, void* method);
typedef uint8_t (*fn_PlayerPrefs_SetFloat_t)(void* key, float value, void* method);
typedef void (*fn_PlayerPrefs_SetFloatVoid_t)(void* key, float value, void* method);
typedef uint8_t (*fn_PlayerPrefs_SetString_t)(void* key, void* value, void* method);
typedef void (*fn_PlayerPrefs_SetStringVoid_t)(void* key, void* value, void* method);
typedef uint8_t (*fn_PlayerPrefs_HasKey_t)(void* key, void* method);
typedef void (*fn_PlayerPrefs_DeleteKey_t)(void* key, void* method);
typedef void (*fn_PlayerPrefs_NoArgVoid_t)(void* method);

static fn_PlayerPrefs_GetInt2_t g_orig_PP_GetInt2 = nullptr;
static fn_PlayerPrefs_GetInt1_t g_orig_PP_GetInt1 = nullptr;
static fn_PlayerPrefs_GetFloat2_t g_orig_PP_GetFloat2 = nullptr;
static fn_PlayerPrefs_GetFloat1_t g_orig_PP_GetFloat1 = nullptr;
static fn_PlayerPrefs_GetString2_t g_orig_PP_GetString2 = nullptr;
static fn_PlayerPrefs_GetString1_t g_orig_PP_GetString1 = nullptr;
static fn_PlayerPrefs_SetInt_t g_orig_PP_TrySetInt = nullptr;
static fn_PlayerPrefs_SetIntVoid_t g_orig_PP_SetInt = nullptr;
static fn_PlayerPrefs_SetFloat_t g_orig_PP_TrySetFloat = nullptr;
static fn_PlayerPrefs_SetFloatVoid_t g_orig_PP_SetFloat = nullptr;
static fn_PlayerPrefs_SetString_t g_orig_PP_TrySetString = nullptr;
static fn_PlayerPrefs_SetStringVoid_t g_orig_PP_SetString = nullptr;
static fn_PlayerPrefs_HasKey_t g_orig_PP_HasKey = nullptr;
static fn_PlayerPrefs_DeleteKey_t g_orig_PP_DeleteKey = nullptr;
static fn_PlayerPrefs_NoArgVoid_t g_orig_PP_DeleteAll = nullptr;
static fn_PlayerPrefs_NoArgVoid_t g_orig_PP_Save = nullptr;

static int32_t Hooked_PP_GetInt2(void* key, int32_t defaultValue, void* method) {
    if (!key) return g_orig_PP_GetInt2 ? g_orig_PP_GetInt2(key, defaultValue, method) : defaultValue;
    return refix::overlay::saves::UnityPrefGetInt(ReFixIL2CPPScene::StringToUtf8(key).c_str(), defaultValue);
}
static int32_t Hooked_PP_GetInt1(void* key, void* method) {
    if (!key) return g_orig_PP_GetInt1 ? g_orig_PP_GetInt1(key, method) : 0;
    return refix::overlay::saves::UnityPrefGetInt(ReFixIL2CPPScene::StringToUtf8(key).c_str(), 0);
}
static float Hooked_PP_GetFloat2(void* key, float defaultValue, void* method) {
    if (!key) return g_orig_PP_GetFloat2 ? g_orig_PP_GetFloat2(key, defaultValue, method) : defaultValue;
    return refix::overlay::saves::UnityPrefGetFloat(ReFixIL2CPPScene::StringToUtf8(key).c_str(), defaultValue);
}
static float Hooked_PP_GetFloat1(void* key, void* method) {
    if (!key) return g_orig_PP_GetFloat1 ? g_orig_PP_GetFloat1(key, method) : 0.0f;
    return refix::overlay::saves::UnityPrefGetFloat(ReFixIL2CPPScene::StringToUtf8(key).c_str(), 0.0f);
}
static void* Hooked_PP_GetString2(void* key, void* defaultValue, void* method) {
    if (!key || !g_pfn_string_new) return g_orig_PP_GetString2 ? g_orig_PP_GetString2(key, defaultValue, method) : defaultValue;
    std::string def = defaultValue ? ReFixIL2CPPScene::StringToUtf8(defaultValue) : "";
    std::string val = refix::overlay::saves::UnityPrefGetString(ReFixIL2CPPScene::StringToUtf8(key).c_str(), def.c_str());
    return g_pfn_string_new(val.c_str());
}
static void* Hooked_PP_GetString1(void* key, void* method) {
    if (!key || !g_pfn_string_new) return g_orig_PP_GetString1 ? g_orig_PP_GetString1(key, method) : nullptr;
    std::string val = refix::overlay::saves::UnityPrefGetString(ReFixIL2CPPScene::StringToUtf8(key).c_str(), "");
    return g_pfn_string_new(val.c_str());
}
static uint8_t Hooked_PP_TrySetInt(void* key, int32_t value, void* method) {
    if (!key) return g_orig_PP_TrySetInt ? g_orig_PP_TrySetInt(key, value, method) : 0;
    return refix::overlay::saves::UnityPrefSetInt(ReFixIL2CPPScene::StringToUtf8(key).c_str(), value) ? 1 : 0;
}
static void Hooked_PP_SetInt(void* key, int32_t value, void* method) {
    if (!key) { if (g_orig_PP_SetInt) g_orig_PP_SetInt(key, value, method); return; }
    refix::overlay::saves::UnityPrefSetInt(ReFixIL2CPPScene::StringToUtf8(key).c_str(), value);
}
static uint8_t Hooked_PP_TrySetFloat(void* key, float value, void* method) {
    if (!key) return g_orig_PP_TrySetFloat ? g_orig_PP_TrySetFloat(key, value, method) : 0;
    return refix::overlay::saves::UnityPrefSetFloat(ReFixIL2CPPScene::StringToUtf8(key).c_str(), value) ? 1 : 0;
}
static void Hooked_PP_SetFloat(void* key, float value, void* method) {
    if (!key) { if (g_orig_PP_SetFloat) g_orig_PP_SetFloat(key, value, method); return; }
    refix::overlay::saves::UnityPrefSetFloat(ReFixIL2CPPScene::StringToUtf8(key).c_str(), value);
}
static uint8_t Hooked_PP_TrySetString(void* key, void* value, void* method) {
    if (!key) return g_orig_PP_TrySetString ? g_orig_PP_TrySetString(key, value, method) : 0;
    std::string v = value ? ReFixIL2CPPScene::StringToUtf8(value) : "";
    return refix::overlay::saves::UnityPrefSetString(ReFixIL2CPPScene::StringToUtf8(key).c_str(), v.c_str()) ? 1 : 0;
}
static void Hooked_PP_SetString(void* key, void* value, void* method) {
    if (!key) { if (g_orig_PP_SetString) g_orig_PP_SetString(key, value, method); return; }
    std::string v = value ? ReFixIL2CPPScene::StringToUtf8(value) : "";
    refix::overlay::saves::UnityPrefSetString(ReFixIL2CPPScene::StringToUtf8(key).c_str(), v.c_str());
}
static uint8_t Hooked_PP_HasKey(void* key, void* method) {
    if (!key) return g_orig_PP_HasKey ? g_orig_PP_HasKey(key, method) : 0;
    return refix::overlay::saves::UnityPrefHasKey(ReFixIL2CPPScene::StringToUtf8(key).c_str()) ? 1 : 0;
}
static void Hooked_PP_DeleteKey(void* key, void* method) {
    if (!key) { if (g_orig_PP_DeleteKey) g_orig_PP_DeleteKey(key, method); return; }
    refix::overlay::saves::UnityPrefDeleteKey(ReFixIL2CPPScene::StringToUtf8(key).c_str());
}
static void Hooked_PP_DeleteAll(void* method) {
    (void)method;
    refix::overlay::saves::UnityPrefDeleteAll();
}
static void Hooked_PP_Save(void* method) {
    (void)method;
    refix::overlay::saves::UnityPrefSave();
}

static void HookUnityPlayerPrefs() {
    void* klassPP = FindClassAcrossImages("UnityEngine", "PlayerPrefs");
    if (!klassPP) return;
    int hooked = 0;
    auto tryHook = [&](const char* name, int args, void* detour, void** orig) -> bool {
        if (TryQueueIl2CppHook(klassPP, name, args, detour, orig, name)) {
            ++hooked;
            return true;
        }
        return false;
    };
    const bool gi2 = tryHook("GetInt", 2, (void*)Hooked_PP_GetInt2, (void**)&g_orig_PP_GetInt2);
    const bool gi1 = tryHook("GetInt", 1, (void*)Hooked_PP_GetInt1, (void**)&g_orig_PP_GetInt1);
    const bool gf2 = tryHook("GetFloat", 2, (void*)Hooked_PP_GetFloat2, (void**)&g_orig_PP_GetFloat2);
    const bool gf1 = tryHook("GetFloat", 1, (void*)Hooked_PP_GetFloat1, (void**)&g_orig_PP_GetFloat1);
    const bool gs2 = tryHook("GetString", 2, (void*)Hooked_PP_GetString2, (void**)&g_orig_PP_GetString2);
    const bool gs1 = tryHook("GetString", 1, (void*)Hooked_PP_GetString1, (void**)&g_orig_PP_GetString1);
    const bool si = tryHook("TrySetInt", 2, (void*)Hooked_PP_TrySetInt, (void**)&g_orig_PP_TrySetInt) ||
                    tryHook("SetInt", 2, (void*)Hooked_PP_SetInt, (void**)&g_orig_PP_SetInt);
    const bool sf = tryHook("TrySetFloat", 2, (void*)Hooked_PP_TrySetFloat, (void**)&g_orig_PP_TrySetFloat) ||
                    tryHook("SetFloat", 2, (void*)Hooked_PP_SetFloat, (void**)&g_orig_PP_SetFloat);
    const bool ss = tryHook("TrySetString", 2, (void*)Hooked_PP_TrySetString, (void**)&g_orig_PP_TrySetString) ||
                    tryHook("SetString", 2, (void*)Hooked_PP_SetString, (void**)&g_orig_PP_SetString);
    const bool hk = tryHook("HasKey", 1, (void*)Hooked_PP_HasKey, (void**)&g_orig_PP_HasKey);
    tryHook("DeleteKey", 1, (void*)Hooked_PP_DeleteKey, (void**)&g_orig_PP_DeleteKey);
    tryHook("DeleteAll", 0, (void*)Hooked_PP_DeleteAll, (void**)&g_orig_PP_DeleteAll);
    tryHook("Save", 0, (void*)Hooked_PP_Save, (void**)&g_orig_PP_Save);
    if (hooked > 0) {
        ReFixLog("[IL2CPP-PlayerPrefs] Hooked %d PlayerPrefs methods (gi=%d/%d gf=%d/%d gs=%d/%d set=%d/%d/%d has=%d)",
                 hooked, gi2, gi1, gf2, gf1, gs2, gs1, si, sf, ss, hk);
    }
}

static bool PrepareIl2CppCrashFallback(bool& outFallbackActive) {
    outFallbackActive = false;
    const uint32_t appId = UnrealSteamEmu::GetAppID();
    if (appId == 0) return false;
    wchar_t appData[MAX_PATH] = {};
    if (GetEnvironmentVariableW(L"APPDATA", appData, MAX_PATH) == 0) return false;
    std::wstring base = std::wstring(appData) + L"\\ReFix";
    CreateDirectoryW(base.c_str(), nullptr);
    g_il2cppProbeFile = base + L"\\il2cpp_probe_" + std::to_wstring(appId) + L".tmp";
    g_il2cppFallbackFile = base + L"\\il2cpp_fallback_" + std::to_wstring(appId) + L".flag";
    const bool ignore = ReadIniBool("P2P", "IgnoreIl2CppCrashFallback", false);
    if (!ignore && GetFileAttributesW(g_il2cppFallbackFile.c_str()) != INVALID_FILE_ATTRIBUTES) {
        outFallbackActive = true;
        ReFixLog("[IL2CPP] Per-AppID crash fallback active for AppID %u; skipping optional generic IL2CPP hooks", appId);
        return true;
    }
    HANDLE h = CreateFileW(g_il2cppProbeFile.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        CloseHandle(h);
        ReFix_SetIl2CppProbePaths(g_il2cppProbeFile.c_str(), g_il2cppFallbackFile.c_str());
    }
    return true;
}

static DWORD WINAPI WatcherThreadProc(LPVOID) {
    ReFixLog("[IL2CPP] Watcher thread started, scanning for GameAssembly.dll and IL2CPP runtime...");

    HMODULE hGA = nullptr;
    for (int i = 0; i < 200 && g_watcherRunning.load(); i++) {
        hGA = GetModuleHandleA("GameAssembly.dll");
        if (hGA) break;
        Sleep(50);
    }

    if (!hGA) {
        ReFixLog("[IL2CPP] GameAssembly.dll not found; skipping IL2CPP hook injection (generic mode).");
        return 0;
    }

    g_pfn_domain_get = (fn_il2cpp_domain_get)GetProcAddress(hGA, "il2cpp_domain_get");
    g_pfn_thread_current = (fn_il2cpp_thread_current)GetProcAddress(hGA, "il2cpp_thread_current");
    g_pfn_thread_attach = (fn_il2cpp_thread_attach)GetProcAddress(hGA, "il2cpp_thread_attach");
    g_pfn_thread_detach = (fn_il2cpp_thread_detach)GetProcAddress(hGA, "il2cpp_thread_detach");
    g_pfn_domain_get_assemblies = (fn_il2cpp_domain_get_assemblies)GetProcAddress(hGA, "il2cpp_domain_get_assemblies");
    g_pfn_assembly_get_image = (fn_il2cpp_assembly_get_image)GetProcAddress(hGA, "il2cpp_assembly_get_image");
    g_pfn_image_get_name = (fn_il2cpp_image_get_name)GetProcAddress(hGA, "il2cpp_image_get_name");
    g_pfn_class_from_name = (fn_il2cpp_class_from_name)GetProcAddress(hGA, "il2cpp_class_from_name");
    g_pfn_class_get_method_from_name = (fn_il2cpp_class_get_method_from_name)GetProcAddress(hGA, "il2cpp_class_get_method_from_name");
    g_pfn_runtime_invoke = (fn_il2cpp_runtime_invoke)GetProcAddress(hGA, "il2cpp_runtime_invoke");
    g_pfn_class_get_type = (fn_il2cpp_class_get_type)GetProcAddress(hGA, "il2cpp_class_get_type");
    g_pfn_type_get_object = (fn_il2cpp_type_get_object)GetProcAddress(hGA, "il2cpp_type_get_object");
    g_pfn_class_get_field_from_name = (fn_il2cpp_class_get_field_from_name)GetProcAddress(hGA, "il2cpp_class_get_field_from_name");
    g_pfn_field_static_get_value = (fn_il2cpp_field_static_get_value)GetProcAddress(hGA, "il2cpp_field_static_get_value");
    g_pfn_field_static_set_value = (fn_il2cpp_field_static_set_value)GetProcAddress(hGA, "il2cpp_field_static_set_value");
    g_pfn_field_get_value = (fn_il2cpp_field_get_value)GetProcAddress(hGA, "il2cpp_field_get_value");
    g_pfn_field_set_value = (fn_il2cpp_field_set_value)GetProcAddress(hGA, "il2cpp_field_set_value");
    g_pfn_field_get_offset = (fn_il2cpp_field_get_offset)GetProcAddress(hGA, "il2cpp_field_get_offset");
    g_pfn_object_get_class = (fn_il2cpp_object_get_class)GetProcAddress(hGA, "il2cpp_object_get_class");
    g_pfn_runtime_class_init = (fn_il2cpp_runtime_class_init)GetProcAddress(hGA, "il2cpp_runtime_class_init");
    g_pfn_class_is_assignable_from = (fn_il2cpp_class_is_assignable_from)GetProcAddress(hGA, "il2cpp_class_is_assignable_from");
    g_pfn_format_exception = (fn_il2cpp_format_exception)GetProcAddress(hGA, "il2cpp_format_exception");
    g_pfn_string_new = (fn_il2cpp_string_new)GetProcAddress(hGA, "il2cpp_string_new");
    g_pfn_object_get_virtual_method = (fn_il2cpp_object_get_virtual_method)GetProcAddress(hGA, "il2cpp_object_get_virtual_method");
    g_pfn_class_get_methods = (fn_il2cpp_class_get_methods)GetProcAddress(hGA, "il2cpp_class_get_methods");
    g_pfn_method_get_name = (fn_il2cpp_method_get_name)GetProcAddress(hGA, "il2cpp_method_get_name");
    g_pfn_class_get_nested_types = (fn_il2cpp_class_get_nested_types)GetProcAddress(hGA, "il2cpp_class_get_nested_types");
    g_pfn_class_get_name = (fn_il2cpp_class_get_name)GetProcAddress(hGA, "il2cpp_class_get_name");

    if (!g_pfn_domain_get || !g_pfn_thread_attach || !g_pfn_domain_get_assemblies ||
        !g_pfn_assembly_get_image || !g_pfn_class_from_name || !g_pfn_class_get_method_from_name) {
        ReFixLog("[IL2CPP] Could not resolve required IL2CPP exports from GameAssembly.dll");
        return 0;
    }

    // Wait for the IL2CPP domain to initialize
    void* domain = nullptr;
    for (int i = 0; i < 200 && g_watcherRunning.load(); i++) {
        domain = g_pfn_domain_get();
        if (domain) break;
        Sleep(50);
    }

    if (!domain) {
        ReFixLog("[IL2CPP] IL2CPP domain initialization timed out");
        return 0;
    }

    g_il2cppDomain = domain;
    void* watcherThread = g_pfn_thread_attach(domain);
    ReFixLog("[IL2CPP] Successfully attached to IL2CPP domain %p", domain);

    // Wait until assemblies are loaded
    bool hasAssemblies = false;
    for (int attempt = 0; attempt < 50 && g_watcherRunning.load(); attempt++) {
        size_t count = 0;
        void** assemblies = g_pfn_domain_get_assemblies(domain, &count);
        if (assemblies && count > 0) {
            hasAssemblies = true;
            break;
        }
        Sleep(100);
    }

    if (!hasAssemblies) {
        ReFixLog("[IL2CPP] No assemblies loaded in domain");
        if (watcherThread && g_pfn_thread_detach) g_pfn_thread_detach(watcherThread);
        return 0;
    }

    // Initialize MinHook before creating any hooks
    MH_STATUS mhInit = MH_Initialize();
    ReFixLog("[IL2CPP] MinHook initialization status: %d (0=MH_OK, 1=ALREADY_INIT)", (int)mhInit);

    // 1. Immediately activate native P2P mode at startup
    ActivateP2PModeInternal();

    bool il2cppCrashFallback = false;
    PrepareIl2CppCrashFallback(il2cppCrashFallback);

    const bool isolateSaves = refix::overlay::saves::IsIsolateSavesEnabled();
    if (isolateSaves && !il2cppCrashFallback) {
        // Hook UnityEngine.Application.get_persistentDataPath for save data isolation
        void* klassApp = FindClassAcrossImages("UnityEngine", "Application");
        if (klassApp && TryQueueIl2CppHook(klassApp, "get_persistentDataPath", 0,
                                           (void*)Hooked_Application_get_persistentDataPath,
                                           (void**)&g_orig_Application_get_persistentDataPath,
                                           "Application.get_persistentDataPath", false)) {
            ReFixLog("[IL2CPP] Hooked UnityEngine.Application.get_persistentDataPath");
        }

        typedef void* (*fn_il2cpp_resolve_icall)(const char* name);
        auto pfn_resolve_icall = (fn_il2cpp_resolve_icall)GetProcAddress(hGA, "il2cpp_resolve_icall");
        if (pfn_resolve_icall) {
            void* pIcall = pfn_resolve_icall("UnityEngine.Application::get_persistentDataPath");
            if (pIcall) {
                void* pReal = ResolveRealCodePointer(pIcall);
                if (TryQueueIl2CppCodeHook(nullptr, nullptr, pReal,
                                           (void*)Hooked_Application_get_persistentDataPath_icall,
                                           (void**)&g_orig_Application_get_persistentDataPath_icall,
                                           "icall.get_persistentDataPath", false)) {
                    ReFixLog("[IL2CPP] Hooked icall get_persistentDataPath at %p", pReal);
                }
            }
        }

        const std::string ppMode = ReadIniString("Saves", "Il2CppPlayerPrefsHook", "auto");
        const bool regRedirectActive = refix::overlay::saves::IsUnityRegistryRedirectActive();
        if (_stricmp(ppMode.c_str(), "false") == 0 || ppMode == "0" || _stricmp(ppMode.c_str(), "off") == 0) {
            ReFixLog("[IL2CPP-PlayerPrefs] Disabled by [Saves] Il2CppPlayerPrefsHook=%s", ppMode.c_str());
        } else if (_stricmp(ppMode.c_str(), "auto") == 0 && regRedirectActive) {
            ReFixLog("[IL2CPP-PlayerPrefs] Periphery Win32 HKCU registry redirection active; skipping IL2CPP PlayerPrefs hooks");
        } else {
            HookUnityPlayerPrefs();
        }

        // Hook GenericLocalStorageSystem for Dumb Ways to Build save isolation
        void* klassGenSave = FindClassAcrossImages("Unity.PlatformToolkit", "GenericLocalStorageSystem");
        if (!klassGenSave) klassGenSave = FindClassAcrossImages("", "GenericLocalStorageSystem");
        if (klassGenSave && TryQueueIl2CppHook(klassGenSave, "GetPathForSave", 1,
                                               (void*)Hooked_GenericLocalStorageSystem_GetPathForSave,
                                               (void**)&g_orig_GetPathForSave,
                                               "GenericLocalStorageSystem.GetPathForSave")) {
            ReFixLog("[IL2CPP] Hooked GenericLocalStorageSystem.GetPathForSave");
        }
    } else if (!isolateSaves) {
        ReFixLog("[IL2CPP] IsolateSaves=false; skipping IL2CPP persistentDataPath and PlayerPrefs hooks");
    }

    // Hook PlayerReportingService for PlaySide / generic ban check bypass
    void* klassReporting = FindClassAcrossImages("PlaySide.Platform", "PlayerReportingService");
    if (!klassReporting) klassReporting = FindClassAcrossImages("", "PlayerReportingService");
    if (klassReporting) {
        void* methodShouldSkip = g_pfn_class_get_method_from_name(klassReporting, "ShouldSkipReportingHttp", 1);
        if (methodShouldSkip) {
            void* pCode = ResolveRealCodePointer(*(void**)methodShouldSkip);
            if (pCode && MH_CreateHook(pCode, (void*)Hooked_PlayerReporting_ShouldSkipReportingHttp, (void**)&g_orig_PlayerReporting_ShouldSkipReportingHttp) == MH_OK) {
                MH_EnableHook(pCode);
                ReFixLog("[IL2CPP] Hooked PlayerReportingService.ShouldSkipReportingHttp at %p", pCode);
            }
        }
        void* methodCanUse = g_pfn_class_get_method_from_name(klassReporting, "CanUseReportingApi", 0);
        if (methodCanUse) {
            void* pCode = ResolveRealCodePointer(*(void**)methodCanUse);
            if (pCode && MH_CreateHook(pCode, (void*)Hooked_PlayerReporting_CanUseReportingApi, (void**)&g_orig_PlayerReporting_CanUseReportingApi) == MH_OK) {
                MH_EnableHook(pCode);
                ReFixLog("[IL2CPP] Hooked PlayerReportingService.CanUseReportingApi at %p", pCode);
            }
        }
    }

    // Hook Fusion NetworkRunner.StartGame for optional generic HostMode forcing
    void* klassRunner = FindClassAcrossImages("Fusion", "NetworkRunner");
    if (klassRunner) {
        void* mStartGame = g_pfn_class_get_method_from_name(klassRunner, "StartGame", 1);
        if (mStartGame) {
            void* pCode = ResolveRealCodePointer(*(void**)mStartGame);
            if (pCode && MH_CreateHook(pCode, (void*)Hooked_NetworkRunner_StartGame, (void**)&g_orig_NetworkRunner_StartGame) == MH_OK) {
                MH_EnableHook(pCode);
                ReFixLog("[IL2CPP] Hooked Fusion.NetworkRunner.StartGame at %p", pCode);
            }
        }
    }

    // Hook Photon.Realtime and Fusion.Photon.Realtime AuthenticationValues.set_AuthType & AddAuthParameter
    {
        auto hookMethodUnique = [](void* klass, const char* ns, const char* methodName, int argCount,
                                   void* detour, void** orig) {
            void* m = g_pfn_class_get_method_from_name(klass, methodName, argCount);
            if (!m) return;
            void* pCode = ResolveRealCodePointer(*(void**)m);
            if (!pCode) return;
            std::lock_guard<std::mutex> lock(g_hookedIl2CppMutex);
            if (g_hookedIl2CppAddrs.count(pCode) != 0) {
                ReFixLog("[IL2CPP] Skipped folded duplicate %s.AuthenticationValues.%s at %p", ns, methodName, pCode);
                return;
            }
            if (MH_CreateHook(pCode, detour, orig) == MH_OK) {
                MH_EnableHook(pCode);
                g_hookedIl2CppAddrs.insert(pCode);
                ReFixLog("[IL2CPP] Hooked %s.AuthenticationValues.%s at %p", ns, methodName, pCode);
            }
        };

        struct AuthNsTarget {
            const char* ns;
            fn_AuthenticationValues_set_AuthType_t* origSetAuth;
            void* hookSetAuth;
            fn_AuthenticationValues_AddAuthParameter_t* origAddParam;
            void* hookAddParam;
        } authTargets[] = {
            { "Photon.Realtime", &g_orig_PrAuth_set_AuthType, (void*)Hooked_PrAuth_set_AuthType,
              &g_orig_PrAuth_AddAuthParameter, (void*)Hooked_PrAuth_AddAuthParameter },
            { "Fusion.Photon.Realtime", &g_orig_FusionAuth_set_AuthType, (void*)Hooked_FusionAuth_set_AuthType,
              &g_orig_FusionAuth_AddAuthParameter, (void*)Hooked_FusionAuth_AddAuthParameter },
        };

        for (const auto& t : authTargets) {
            void* klassAuth = FindClassAcrossImages(t.ns, "AuthenticationValues");
            if (!klassAuth) continue;
            hookMethodUnique(klassAuth, t.ns, "set_AuthType", 1, t.hookSetAuth, (void**)t.origSetAuth);
            hookMethodUnique(klassAuth, t.ns, "AddAuthParameter", 2, t.hookAddParam, (void**)t.origAddParam);
        }
    }

    // Hook ApplyAuthenticationTicketParameters if present in game assembly
    void* klassNetService = FindClassAcrossImages("FS.Network", "NetworkService");
    if (klassNetService) {
        void* mApplyTicket = g_pfn_class_get_method_from_name(klassNetService, "ApplyAuthenticationTicketParameters", 2);
        if (!mApplyTicket) mApplyTicket = g_pfn_class_get_method_from_name(klassNetService, "ApplyAuthenticationTicketParameters", 1);
        if (mApplyTicket) {
            void* pCode = ResolveRealCodePointer(*(void**)mApplyTicket);
            if (pCode && MH_CreateHook(pCode, (void*)Hooked_ApplyAuthenticationTicketParameters, (void**)&g_orig_ApplyAuthenticationTicketParameters) == MH_OK) {
                MH_EnableHook(pCode);
                ReFixLog("[IL2CPP] Hooked NetworkService.ApplyAuthenticationTicketParameters at %p", pCode);
            }
        }
    }

    // Hook Photon custom authentication checkers (e.g. CheckInternetConnection.CheckAuthenticationViaHTTP)
    void* klassCIC = FindClassAcrossImages("SG.Airlock.UI.TitleScreen", "CheckInternetConnection");
    if (!klassCIC) klassCIC = FindClassAcrossImages("", "CheckInternetConnection");
    if (klassCIC) {
        void* fldStatus = g_pfn_class_get_field_from_name(klassCIC, "Status_PhotonAuthentication");
        if (!fldStatus) fldStatus = g_pfn_class_get_field_from_name(klassCIC, "m_statusPhotonAuthentication");
        if (!fldStatus) fldStatus = g_pfn_class_get_field_from_name(klassCIC, "status_PhotonAuthentication");
        if (fldStatus && g_pfn_field_get_offset) {
            g_offset_Status_PhotonAuth = g_pfn_field_get_offset(fldStatus);
            ReFixLog("[IL2CPP] Found Status_PhotonAuthentication offset: 0x%x", g_offset_Status_PhotonAuth);
        } else {
            g_offset_Status_PhotonAuth = 0x4d0;
        }

        void* mCheckAuth = g_pfn_class_get_method_from_name(klassCIC, "CheckAuthenticationViaHTTP", 1);
        if (!mCheckAuth) mCheckAuth = g_pfn_class_get_method_from_name(klassCIC, "CheckAuthenticationViaHTTP", 0);
        if (!mCheckAuth) mCheckAuth = g_pfn_class_get_method_from_name(klassCIC, "CheckAuthenticationViaHTTP", 2);
        if (mCheckAuth) {
            void* pCode = ResolveRealCodePointer(*(void**)mCheckAuth);
            if (pCode && MH_CreateHook(pCode, (void*)Hooked_CheckAuthenticationViaHTTP, (void**)&g_orig_CheckAuthenticationViaHTTP) == MH_OK) {
                MH_EnableHook(pCode);
                ReFixLog("[IL2CPP] Hooked CheckAuthenticationViaHTTP at %p", pCode);
            }
        }

        void* mCheckFailed = g_pfn_class_get_method_from_name(klassCIC, "InternetCheckFailed", 3);
        if (mCheckFailed) {
            void* pCode = ResolveRealCodePointer(*(void**)mCheckFailed);
            if (pCode && MH_CreateHook(pCode, (void*)Hooked_InternetCheckFailed, (void**)&g_orig_InternetCheckFailed) == MH_OK) {
                MH_EnableHook(pCode);
                ReFixLog("[IL2CPP] Hooked InternetCheckFailed at %p", pCode);
            }
        }

        // Search nested types on CheckInternetConnection for coroutines
        if (g_pfn_class_get_nested_types && g_pfn_class_get_name) {
            void* iterNested = nullptr;
            void* nestedKlass = nullptr;
            while ((nestedKlass = g_pfn_class_get_nested_types(klassCIC, &iterNested)) != nullptr) {
                const char* nName = g_pfn_class_get_name(nestedKlass);
                if (nName && strstr(nName, "CheckAuthenticationViaHTTP")) {
                    void* mMoveNext = g_pfn_class_get_method_from_name(nestedKlass, "MoveNext", 0);
                    if (mMoveNext) {
                        void* pCode = ResolveRealCodePointer(*(void**)mMoveNext);
                        if (pCode && MH_CreateHook(pCode, (void*)Hooked_CheckAuthCoroutine_MoveNext, (void**)&g_orig_CheckAuthCoroutine_MoveNext) == MH_OK) {
                            MH_EnableHook(pCode);
                            ReFixLog("[IL2CPP] Hooked nested %s.MoveNext at %p", nName, pCode);
                        }
                    }
                }
            }
        }

        void* klassAuthCoro = FindClassAcrossImages("SG.Airlock.UI.TitleScreen", "<CheckAuthenticationViaHTTP>d__201");
        if (!klassAuthCoro) klassAuthCoro = FindClassAcrossImages("", "<CheckAuthenticationViaHTTP>d__201");
        if (klassAuthCoro) {
            void* mMoveNext = g_pfn_class_get_method_from_name(klassAuthCoro, "MoveNext", 0);
            if (mMoveNext) {
                void* pCode = ResolveRealCodePointer(*(void**)mMoveNext);
                if (pCode && MH_CreateHook(pCode, (void*)Hooked_CheckAuthCoroutine_MoveNext, (void**)&g_orig_CheckAuthCoroutine_MoveNext) == MH_OK) {
                    MH_EnableHook(pCode);
                    ReFixLog("[IL2CPP] Hooked <CheckAuthenticationViaHTTP>d__201.MoveNext at %p", pCode);
                }
            }
        }
    }

    // Hook Photon custom authentication in peer/runner (e.g. SG.Airlock.Network.AirlockPeer.PhotonAuth)
    void* klassAirlockPeer = FindClassAcrossImages("SG.Airlock.Network", "AirlockPeer");
    if (!klassAirlockPeer) klassAirlockPeer = FindClassAcrossImages("", "AirlockPeer");
    if (klassAirlockPeer) {
        void* mPhotonAuth = FindClassMethod(klassAirlockPeer, "PhotonAuth");
        if (mPhotonAuth) {
            void* pCode = ResolveRealCodePointer(*(void**)mPhotonAuth);
            if (pCode && MH_CreateHook(pCode, (void*)Hooked_AirlockPeer_PhotonAuth, (void**)&g_orig_AirlockPeer_PhotonAuth) == MH_OK) {
                MH_EnableHook(pCode);
                ReFixLog("[IL2CPP] Hooked AirlockPeer.PhotonAuth at %p", pCode);
            }
        }
    }

    // Generic platform InternetCheck hooks (e.g. SteamUser, User, etc.)
    const char* userClasses[] = { "SteamUser", "User", "PlatformUser", "NetworkUser" };
    const char* userNamespaces[] = { "SG.Platform.Steam", "SG.Platform", "Platform", "" };
    for (const char* ns : userNamespaces) {
        for (const char* cls : userClasses) {
            void* klassUser = FindClassAcrossImages(ns, cls);
            if (klassUser) {
                void* mCheck = g_pfn_class_get_method_from_name(klassUser, "InternetCheck", 0);
                if (mCheck) {
                    void* pCode = ResolveRealCodePointer(*(void**)mCheck);
                    if (pCode && MH_CreateHook(pCode, (void*)Hooked_Platform_InternetCheck, (void**)&g_orig_Platform_InternetCheck) == MH_OK) {
                        MH_EnableHook(pCode);
                        ReFixLog("[IL2CPP] Hooked %s.%s.InternetCheck at %p", ns, cls, pCode);
                    }
                }
            }
        }
    }

    // Generic inventory and item data bypass for titles requiring backend cosmetic checks
    const char* invClasses[] = { "InventoryManager", "EOSInventoryManager", "ItemManager", "CosmeticManager" };
    const char* invNamespaces[] = { "SG.EosSDK", "SG.Platform", "Platform", "EosSDK", "" };
    for (const char* ns : invNamespaces) {
        for (const char* cls : invClasses) {
            void* klassInv = FindClassAcrossImages(ns, cls);
            if (klassInv) {
                if (g_pfn_class_get_field_from_name && g_pfn_field_get_offset) {
                    void* fldStatus = g_pfn_class_get_field_from_name(klassInv, "UpdateItemDataStatus");
                    if (fldStatus) {
                        g_offset_UpdateItemDataStatus = g_pfn_field_get_offset(fldStatus);
                        ReFixLog("[IL2CPP] Found %s.%s.UpdateItemDataStatus offset: 0x%x", ns, cls, g_offset_UpdateItemDataStatus);
                    }
                }
                if (g_offset_UpdateItemDataStatus == 0) g_offset_UpdateItemDataStatus = 0xcc;

                void* mInit = FindClassMethod(klassInv, "Initialize");
                if (mInit) {
                    void* pCode = ResolveRealCodePointer(*(void**)mInit);
                    if (pCode && MH_CreateHook(pCode, (void*)Hooked_InventoryManager_Initialize, (void**)&g_orig_InventoryManager_Initialize) == MH_OK) {
                        MH_EnableHook(pCode);
                        ReFixLog("[IL2CPP] Hooked %s.%s.Initialize at %p", ns, cls, pCode);
                    }
                }

                void* mUpdate = FindClassMethod(klassInv, "UpdateItemData");
                if (mUpdate) {
                    void* pCode = ResolveRealCodePointer(*(void**)mUpdate);
                    if (pCode && MH_CreateHook(pCode, (void*)Hooked_InventoryManager_UpdateItemData, (void**)&g_orig_InventoryManager_UpdateItemData) == MH_OK) {
                        MH_EnableHook(pCode);
                        ReFixLog("[IL2CPP] Hooked %s.%s.UpdateItemData at %p", ns, cls, pCode);
                    }
                }

                void* mIsPurchased = FindClassMethod(klassInv, "IsPurchased");
                if (mIsPurchased) {
                    void* pCode = ResolveRealCodePointer(*(void**)mIsPurchased);
                    if (pCode && MH_CreateHook(pCode, (void*)Hooked_InventoryManager_IsPurchased, (void**)&g_orig_InventoryManager_IsPurchased) == MH_OK) {
                        MH_EnableHook(pCode);
                        ReFixLog("[IL2CPP] Hooked %s.%s.IsPurchased at %p", ns, cls, pCode);
                    }
                }

                if (g_pfn_class_get_nested_types && g_pfn_class_get_name) {
                    void* iterNested = nullptr;
                    void* nestedKlass = nullptr;
                    while ((nestedKlass = g_pfn_class_get_nested_types(klassInv, &iterNested)) != nullptr) {
                        const char* nName = g_pfn_class_get_name(nestedKlass);
                        if (nName && strstr(nName, "UpdateItemData")) {
                            if (g_pfn_class_get_field_from_name && g_pfn_field_get_offset) {
                                void* fldThis = g_pfn_class_get_field_from_name(nestedKlass, "<>4__this");
                                if (fldThis) {
                                    g_offset_UpdateItemData_This = g_pfn_field_get_offset(fldThis);
                                }
                            }
                            void* mMoveNext = FindClassMethod(nestedKlass, "MoveNext");
                            if (mMoveNext) {
                                void* pCode = ResolveRealCodePointer(*(void**)mMoveNext);
                                if (pCode && MH_CreateHook(pCode, (void*)Hooked_UpdateItemData_MoveNext, (void**)&g_orig_UpdateItemData_MoveNext) == MH_OK) {
                                    MH_EnableHook(pCode);
                                    ReFixLog("[IL2CPP] Hooked nested %s.MoveNext at %p (offset_this=0x%x)", nName, pCode, g_offset_UpdateItemData_This);
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    void* klassUpdateCoro = FindClassAcrossImages("", "<UpdateItemData>d__74");
    if (!klassUpdateCoro) klassUpdateCoro = FindClassAcrossImages("SG.EosSDK", "<UpdateItemData>d__74");
    if (klassUpdateCoro) {
        if (g_pfn_class_get_field_from_name && g_pfn_field_get_offset) {
            void* fldThis = g_pfn_class_get_field_from_name(klassUpdateCoro, "<>4__this");
            if (fldThis) {
                g_offset_UpdateItemData_This = g_pfn_field_get_offset(fldThis);
            }
        }
        void* mMoveNext = FindClassMethod(klassUpdateCoro, "MoveNext");
        if (mMoveNext) {
            void* pCode = ResolveRealCodePointer(*(void**)mMoveNext);
            if (pCode && MH_CreateHook(pCode, (void*)Hooked_UpdateItemData_MoveNext, (void**)&g_orig_UpdateItemData_MoveNext) == MH_OK) {
                MH_EnableHook(pCode);
                ReFixLog("[IL2CPP] Hooked <UpdateItemData>d__74.MoveNext directly at %p", pCode);
            }
        }
    }

    // MenuManager FTUE bypass -> Direct MainMenu
    {
        void* klassMenuMgr = FindClassAcrossImages("SG.Airlock.UI.TitleScreen", "MenuManager");
        if (klassMenuMgr) {
            InstallSkipFtueEosLoginHook(hGA);
            void* mDefault = g_pfn_class_get_method_from_name(klassMenuMgr, "GotoDefaultMenu", 0);
            if (mDefault) {
                g_pfn_MenuManager_GotoDefaultMenu = (fn_MenuManager_GotoDefaultMenu_t)ResolveRealCodePointer(*(void**)mDefault);
                ReFixLog("[IL2CPP] Found MenuManager.GotoDefaultMenu at %p", g_pfn_MenuManager_GotoDefaultMenu);
            }
            void* mNext = g_pfn_class_get_method_from_name(klassMenuMgr, "GotoNextMenu", 1);
            if (mNext) {
                void* pCode = ResolveRealCodePointer(*(void**)mNext);
                if (pCode && MH_CreateHook(pCode, (void*)Hooked_MenuManager_GotoNextMenu, (void**)&g_orig_MenuManager_GotoNextMenu) == MH_OK) {
                    MH_EnableHook(pCode);
                    ReFixLog("[IL2CPP] Hooked MenuManager.GotoNextMenu at %p", pCode);
                }
            }
        }
    }

    // 2. Hook P2PRoomUtils.IsP2PMode (param_count = 0)
    void* klassUtils = FindClassAcrossImages("Recreate.Scripts.Network.P2PRoom", "P2PRoomUtils");
    if (klassUtils) {
        void* methodIsP2P = g_pfn_class_get_method_from_name(klassUtils, "IsP2PMode", 0);
        if (methodIsP2P) {
            void* pCode = *(void**)methodIsP2P;
            if (pCode) {
                if (MH_CreateHook(pCode, (void*)Hooked_P2PRoomUtils_IsP2PMode, (void**)&g_orig_P2PRoomUtils_IsP2PMode) == MH_OK) {
                    MH_EnableHook(pCode);
                    ReFixLog("[IL2CPP] Hooked P2PRoomUtils.IsP2PMode at %p", pCode);
                }
            }
        }
    }

    // 3. Hook MenuSceneLoader methods
    void* klassLoader = FindClassAcrossImages("", "MenuSceneLoader");
    if (!klassLoader) klassLoader = FindClassAcrossImages("Recreate", "MenuSceneLoader");
    if (klassLoader) {
        // Awake (param_count = 0)
        void* methodAwake = g_pfn_class_get_method_from_name(klassLoader, "Awake", 0);
        if (methodAwake) {
            void* pCode = ResolveRealCodePointer(*(void**)methodAwake);
            if (pCode && MH_CreateHook(pCode, (void*)Hooked_MenuSceneLoader_Awake, (void**)&g_orig_MenuSceneLoader_Awake) == MH_OK) {
                MH_EnableHook(pCode);
                ReFixLog("[IL2CPP] Hooked MenuSceneLoader.Awake at %p", pCode);
            }
        }

        // RequestInterruption (try 2 args, fallback to 1)
        void* methodReqInterr = g_pfn_class_get_method_from_name(klassLoader, "RequestInterruption", 2);
        if (!methodReqInterr) methodReqInterr = g_pfn_class_get_method_from_name(klassLoader, "RequestInterruption", 1);
        if (methodReqInterr) {
            void* pCode = ResolveRealCodePointer(*(void**)methodReqInterr);
            if (pCode && MH_CreateHook(pCode, (void*)Hooked_MenuSceneLoader_RequestInterruption, (void**)&g_orig_MenuSceneLoader_RequestInterruption) == MH_OK) {
                MH_EnableHook(pCode);
                ReFixLog("[IL2CPP] Hooked MenuSceneLoader.RequestInterruption at %p", pCode);
            }
        }
    }

    // 4. Hook WallBreaker.Awake (param_count = 0)
    void* klassWallBreaker = FindClassAcrossImages("HeoUi.Launch", "WallBreaker");
    if (klassWallBreaker) {
        void* methodWbAwake = g_pfn_class_get_method_from_name(klassWallBreaker, "Awake", 0);
        if (methodWbAwake) {
            void* pCode = ResolveRealCodePointer(*(void**)methodWbAwake);
            if (pCode && MH_CreateHook(pCode, (void*)Hooked_WallBreaker_Awake, (void**)&g_orig_WallBreaker_Awake) == MH_OK) {
                MH_EnableHook(pCode);
                ReFixLog("[IL2CPP] Hooked WallBreaker.Awake at %p", pCode);
            }
        }
    }

    // 5. Hook SelectServerPaneUi.OnApplyButtonClick (param_count = 0)
    void* klassSelectServer = FindClassAcrossImages("HeoUi.Launch.SelectServer", "SelectServerPaneUi");
    if (klassSelectServer) {
        void* methodApply = g_pfn_class_get_method_from_name(klassSelectServer, "OnApplyButtonClick", 0);
        if (methodApply) {
            void* pCode = ResolveRealCodePointer(*(void**)methodApply);
            if (pCode) {
                if (MH_CreateHook(pCode, (void*)Hooked_SelectServer_OnApplyButtonClick, (void**)&g_orig_SelectServer_OnApplyButtonClick) == MH_OK) {
                    MH_EnableHook(pCode);
                    ReFixLog("[IL2CPP] Hooked SelectServerPaneUi.OnApplyButtonClick at %p", pCode);
                }
            }
        }

        // Hook SelectServerPaneUi.OnCellViewSelect (param_count = 2)
        void* methodCellSelect = g_pfn_class_get_method_from_name(klassSelectServer, "OnCellViewSelect", 2);
        if (methodCellSelect) {
            void* pCode = ResolveRealCodePointer(*(void**)methodCellSelect);
            if (pCode) {
                if (MH_CreateHook(pCode, (void*)Hooked_SelectServer_OnCellViewSelect, (void**)&g_orig_SelectServer_OnCellViewSelect) == MH_OK) {
                    MH_EnableHook(pCode);
                    ReFixLog("[IL2CPP] Hooked SelectServerPaneUi.OnCellViewSelect at %p", pCode);
                }
            }
        }
    }

    // 6. Hook SoundManager.FixedUpdate (param_count = 0) to drive main-thread updates
    void* klassSound = FindClassAcrossImages("", "SoundManager");
    if (!klassSound) klassSound = FindClassAcrossImages("Recreate", "SoundManager");
    if (klassSound) {
        void* methodFixed = g_pfn_class_get_method_from_name(klassSound, "FixedUpdate", 0);
        if (methodFixed) {
            void* pCode = ResolveRealCodePointer(*(void**)methodFixed);
            if (pCode) {
                if (MH_CreateHook(pCode, (void*)Hooked_SoundManager_FixedUpdate, (void**)&g_orig_SoundManager_FixedUpdate) == MH_OK) {
                    MH_EnableHook(pCode);
                    ReFixLog("[IL2CPP] Hooked SoundManager.FixedUpdate at %p", pCode);
                }
            }
        }
    }

    // 7. Hook NemoLandNavigatorBridge.get_isLaunchAnimationDone (guarded against ICF-shared bodies)
    HookBridgeLaunchAnimationDone();

    // 8. Optionally mirror the game's own (encrypted) RecreateLogger output into ReFix.log
    if (ReadIniBool("P2P", "ForwardGameLog", false)) {
        ReFixIL2CPPLogForward::Install("Recreate", "RecreateLogger");
    }

    // 9. Loopback backend answering the game's AWS Lambda requests in login-free mode
    ReFixPABackend::Initialize();

    // 10. ServerlessP2P relay stand-in bridging custom-game rooms over Steam Datagram Relay
    ReFixPARelay::Initialize();

    // Generic Photon Realtime / Fusion / PUN2 WSS->UDP patch for IL2CPP titles when emulator is active
    if (ReFixPhotonP2P::IsActive() && !il2cppCrashFallback) {
        PatchPhotonClientClass("Photon.Realtime", "LoadBalancingClient",
                               &g_orig_Il2cppLbcConnectUsingSettings, (void*)Hooked_Il2cppLbcConnectUsingSettings,
                               &g_orig_Il2cppLbcCallConnect, (void*)Hooked_Il2cppLbcCallConnect,
                               &g_orig_Il2cppLbcConnectToNameServer, (void*)Hooked_Il2cppLbcConnectToNameServer,
                               &g_orig_Il2cppLbcCallConnect0, (void*)Hooked_Il2cppLbcCallConnect0,
                               &g_orig_Il2cppLbcConnectToMasterServer, (void*)Hooked_Il2cppLbcConnectToMasterServer,
                               &g_orig_Il2cppLbcConnectToRegionMaster, (void*)Hooked_Il2cppLbcConnectToRegionMaster);
        PatchPhotonClientClass("Photon.Realtime", "RealtimeClient",
                               &g_orig_Il2cppRtConnectUsingSettings, (void*)Hooked_Il2cppRtConnectUsingSettings,
                               &g_orig_Il2cppRtCallConnect, (void*)Hooked_Il2cppRtCallConnect,
                               nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr);
        PatchPhotonClientClass("Fusion.Photon.Realtime", "LoadBalancingClient",
                               &g_orig_FusionLbcConnectUsingSettings, (void*)Hooked_FusionLbcConnectUsingSettings,
                               &g_orig_FusionLbcCallConnect, (void*)Hooked_FusionLbcCallConnect,
                               &g_orig_FusionLbcConnectToNameServer, (void*)Hooked_FusionLbcConnectToNameServer,
                               &g_orig_FusionLbcCallConnect0, (void*)Hooked_FusionLbcCallConnect0,
                               &g_orig_FusionLbcConnectToMasterServer, (void*)Hooked_FusionLbcConnectToMasterServer,
                               &g_orig_FusionLbcConnectToRegionMaster, (void*)Hooked_FusionLbcConnectToRegionMaster);
        PatchPhotonClientClass("Fusion.Photon.Realtime", "RealtimeClient",
                               &g_orig_FusionRtConnectUsingSettings, (void*)Hooked_FusionRtConnectUsingSettings,
                               &g_orig_FusionRtCallConnect, (void*)Hooked_FusionRtCallConnect,
                               nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr);
    }

    MH_ApplyQueued();
    g_initialized.store(true);
    ReFixLog("[IL2CPP] Initialization and hook installation completed successfully.");

    bool hasRecreateFlow =
        FindClassAcrossImages("Recreate", "StaticGameInfoAot") != nullptr ||
        FindClassAcrossImages("Network.Account", "AccountManager") != nullptr ||
        FindClassAcrossImages("", "MenuSceneLoader") != nullptr ||
        FindClassAcrossImages("Recreate", "MenuSceneLoader") != nullptr;

    // Detach immediately so no sleeping background thread remains registered with IL2CPP,
    // otherwise il2cpp_shutdown() deadlocks waiting for attached foreground threads on exit.
    if (watcherThread && g_pfn_thread_detach) {
        g_pfn_thread_detach(watcherThread);
        watcherThread = nullptr;
    }

    if (!hasRecreateFlow) {
        ReFixLog("[IL2CPP] Standard IL2CPP title detected; watcher thread exiting cleanly.");
        return 0;
    }

    ReFixPAOffline::Initialize();

    // Drives the offline-login mode switch and, while the game is not on its login-free path, the
    // auto-transition watchdog for an unattended server-selection modal.
    bool watchdogDone = false;
    while (g_watcherRunning.load()) {
        Sleep(kWatcherPollMs);
        if (!g_watcherRunning.load()) break;
        ScopedThreadAttach tickAttach;
        ReFixPAOffline::Tick();
        bool engaged = ReFixPAOffline::IsEngaged();
        if (engaged && !s_offlineProbesArmed.exchange(true)) {
            ArmPostTransitionProbes(false); // diagnostics only: the game loads the hall itself
        }
        if (!engaged && !watchdogDone) watchdogDone = RunTransitionWatchdog();
        if (ReFixPAOffline::IsFinished() && (engaged || watchdogDone)) break;
    }

    return 0;
}

static bool GetEnableIL2CPPBridgeConfig() {
    return ReadIniBool("P2P", "EnableIL2CPPBridge", true);
}

void Initialize() {
    if (!GetEnableIL2CPPBridgeConfig()) {
        ReFixLog("[IL2CPP] EnableIL2CPPBridge is disabled in ReFix.ini; skipping watcher thread.");
        return;
    }

    // Process-wide single instance guard: ensure only ONE steam_api64.dll instance manages IL2CPP hooks
    char mutexName[64];
    snprintf(mutexName, sizeof(mutexName), "Local\\ReFix_IL2CPP_Master_%lu", GetCurrentProcessId());
    s_hIL2CPPMasterMutex = CreateMutexA(NULL, TRUE, mutexName);
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        ReFixLog("[IL2CPP] Secondary DLL instance in PID %lu detected; skipping duplicate IL2CPP initialization.", GetCurrentProcessId());
        return;
    }

    if (g_watcherRunning.exchange(true)) return;
    g_hWatcherThread = CreateThread(NULL, 0, WatcherThreadProc, NULL, 0, NULL);
}

void Shutdown() {
    g_watcherRunning.store(false);
    ReFix_SetIl2CppProbePaths(nullptr, nullptr);
    if (!g_il2cppProbeFile.empty()) {
        DeleteFileW(g_il2cppProbeFile.c_str());
    }
    if (g_hWatcherThread) {
        WaitForSingleObject(g_hWatcherThread, 1000);
        CloseHandle(g_hWatcherThread);
        g_hWatcherThread = nullptr;
    }
    if (s_hIL2CPPMasterMutex) {
        CloseHandle(s_hIL2CPPMasterMutex);
        s_hIL2CPPMasterMutex = nullptr;
    }
}

void Update() {
    if (s_pendingMainThreadTransition.exchange(false)) {
        ReFixLog("[IL2CPP] Executing queued P2P transition on Unity main thread (via Update)...");
        ConnectToP2PAndEnterMainMenu(g_pSelectServerPaneUiInstance.load());
    }
    ReFixPAOffline::MainThreadTick();
    RunPostTransitionProbes();
}

bool IsAvailable() {
    return g_initialized.load();
}

bool ActivateP2PMode() {
    return ActivateP2PModeInternal();
}

bool TransitionToMainMenu() {
    return TransitionToMainMenuInternal();
}

} // namespace ReFixIL2CPP
