#include "refix_il2cpp.h"
#include "refix_il2cpp_scene.h"
#include "refix_il2cpp_logfwd.h"
#include "include/refix_services.h"
#include "minhook/MinHook.h"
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
#include <mutex>
#include <set>
#include <vector>

extern void ReFixLog(const char* fmt, ...);

namespace ReFixIL2CPP {

// IL2CPP C API function pointer types
typedef void* (*fn_il2cpp_domain_get)();
typedef void* (*fn_il2cpp_thread_attach)(void* domain);
typedef void (*fn_il2cpp_thread_detach)(void* thread);
typedef void** (*fn_il2cpp_domain_get_assemblies)(void* domain, size_t* size);
typedef void* (*fn_il2cpp_assembly_get_image)(void* assembly);
typedef void* (*fn_il2cpp_class_from_name)(void* image, const char* namespaze, const char* name);
typedef void* (*fn_il2cpp_class_get_method_from_name)(void* klass, const char* name, int argsCount);
typedef void* (*fn_il2cpp_class_get_field_from_name)(void* klass, const char* name);
typedef void (*fn_il2cpp_field_get_value)(void* obj, void* field, void* value);
typedef void (*fn_il2cpp_field_set_value)(void* obj, void* field, void* value);
typedef int (*fn_il2cpp_field_get_offset)(void* field);
typedef void* (*fn_il2cpp_object_get_class)(void* obj);
typedef void* (*fn_il2cpp_string_new)(const char* str);
typedef void* (*fn_il2cpp_class_get_methods)(void* klass, void** iter);
typedef const char* (*fn_il2cpp_method_get_name)(void* method);
typedef void* (*fn_il2cpp_class_get_nested_types)(void* klass, void** iter);
typedef const char* (*fn_il2cpp_class_get_name)(void* klass);

static fn_il2cpp_domain_get g_pfn_domain_get = nullptr;
static fn_il2cpp_thread_attach g_pfn_thread_attach = nullptr;
static fn_il2cpp_thread_detach g_pfn_thread_detach = nullptr;
static fn_il2cpp_domain_get_assemblies g_pfn_domain_get_assemblies = nullptr;
static fn_il2cpp_assembly_get_image g_pfn_assembly_get_image = nullptr;
static fn_il2cpp_class_from_name g_pfn_class_from_name = nullptr;
static fn_il2cpp_class_get_method_from_name g_pfn_class_get_method_from_name = nullptr;
static fn_il2cpp_class_get_field_from_name g_pfn_class_get_field_from_name = nullptr;
static fn_il2cpp_field_get_value g_pfn_field_get_value = nullptr;
static fn_il2cpp_field_set_value g_pfn_field_set_value = nullptr;
static fn_il2cpp_field_get_offset g_pfn_field_get_offset = nullptr;
static fn_il2cpp_object_get_class g_pfn_object_get_class = nullptr;
static fn_il2cpp_string_new g_pfn_string_new = nullptr;
static fn_il2cpp_class_get_methods g_pfn_class_get_methods = nullptr;
static fn_il2cpp_method_get_name g_pfn_method_get_name = nullptr;
static fn_il2cpp_class_get_nested_types g_pfn_class_get_nested_types = nullptr;
static fn_il2cpp_class_get_name g_pfn_class_get_name = nullptr;

static std::atomic<bool> g_initialized{ false };
static std::atomic<bool> g_watcherRunning{ false };
static HANDLE g_hWatcherThread = nullptr;
static void* g_il2cppDomain = nullptr;
static HANDLE s_hIL2CPPMasterMutex = nullptr;

typedef void* (*fn_Application_get_persistentDataPath_t)(void* method);
static fn_Application_get_persistentDataPath_t g_orig_Application_get_persistentDataPath = nullptr;

typedef void (*fn_Application_get_persistentDataPath_Injected_t)(void** outString);
static fn_Application_get_persistentDataPath_Injected_t g_orig_Application_get_persistentDataPath_Injected = nullptr;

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

static void Hooked_Application_get_persistentDataPath_Injected(void** outString) {
    std::string path = GetIsolatedPathUtf8();
    if (!path.empty() && g_pfn_string_new && outString) {
        *outString = g_pfn_string_new(path.c_str());
        return;
    }
    if (g_orig_Application_get_persistentDataPath_Injected) {
        g_orig_Application_get_persistentDataPath_Injected(outString);
    }
}

static void* Hooked_Application_get_persistentDataPath_icall() {
    std::string path = GetIsolatedPathUtf8();
    if (!path.empty() && g_pfn_string_new) {
        return g_pfn_string_new(path.c_str());
    }
    return g_orig_Application_get_persistentDataPath_icall ? g_orig_Application_get_persistentDataPath_icall() : nullptr;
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
static fn_AuthenticationValues_set_AuthType_t g_orig_AuthenticationValues_set_AuthType = nullptr;

static void Hooked_AuthenticationValues_set_AuthType(void* self, uint8_t value, void* method) {
    if (!refix::overlay::settings::IsOfficialServersActive() && ReadIniBool("Photon", "ForceAnonymous", true)) {
        value = 255; // CustomAuthenticationType.None
    }
    if (g_orig_AuthenticationValues_set_AuthType) {
        g_orig_AuthenticationValues_set_AuthType(self, value, method);
    }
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

static void Hooked_MenuManager_GotoNextMenu(void* self, void* nextMenu, void* method) {
    if (self && g_pfn_MenuManager_GotoDefaultMenu && ReadIniBool("Inventory", "SkipFTUE", true)) {
        ReFixLog("[IL2CPP] MenuManager.GotoNextMenu -> redirecting directly to GotoDefaultMenu() (MainMenu)");
        g_pfn_MenuManager_GotoDefaultMenu(self, nullptr);
        return;
    }
    if (g_orig_MenuManager_GotoNextMenu) {
        g_orig_MenuManager_GotoNextMenu(self, nextMenu, method);
    }
}

static bool ReadIniBool(const char* section, const char* key, bool defaultValue) {
    char buf[MAX_PATH] = { 0 };
    GetModuleFileNameA(NULL, buf, MAX_PATH);
    std::string p(buf);
    size_t pos = p.find_last_of("\\/");
    std::string ini = (pos != std::string::npos ? p.substr(0, pos + 1) : ".\\") + "ReFix.ini";
    char val[32] = { 0 };
    GetPrivateProfileStringA(section, key, defaultValue ? "true" : "false", val, sizeof(val), ini.c_str());
    return (_stricmp(val, "true") == 0 || strcmp(val, "1") == 0 || _stricmp(val, "yes") == 0);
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
    if (void* fFallback = g_pfn_class_get_field_from_name(klass, "EnableProtocolFallback")) {
        uint8_t fb = 1;
        g_pfn_field_set_value(appSettings, fFallback, &fb);
    }
    if (void* fProxy = g_pfn_class_get_field_from_name(klass, "ProxyServer")) {
        void* nullPtr = nullptr;
        g_pfn_field_set_value(appSettings, fProxy, &nullPtr);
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

static void PatchPhotonClientClass(const char* className,
                                   fn_IL2CPP_ConnectUsingSettings_t* outConnOrig, void* hookConn,
                                   fn_IL2CPP_CallConnect_t* outCallOrig, void* hookCall,
                                   fn_IL2CPP_ConnectNoArg_t* outNsOrig, void* hookNs) {
    void* klass = FindClassAcrossImages("Photon.Realtime", className);
    if (!klass) return;
    if (outConnOrig && hookConn) {
        if (void* mConn = g_pfn_class_get_method_from_name(klass, "ConnectUsingSettings", 1)) {
            void* pCode = ResolveRealCodePointer(*(void**)mConn);
            if (pCode && MH_CreateHook(pCode, hookConn, (void**)outConnOrig) == MH_OK) {
                MH_QueueEnableHook(pCode);
                ReFixLog("[IL2CPP-Photon] Hooked Photon.Realtime.%s.ConnectUsingSettings at %p", className, pCode);
            }
        }
    }
    if (outCallOrig && hookCall) {
        if (void* mCall = g_pfn_class_get_method_from_name(klass, "CallConnect", 1)) {
            void* pCode = ResolveRealCodePointer(*(void**)mCall);
            if (pCode && MH_CreateHook(pCode, hookCall, (void**)outCallOrig) == MH_OK) {
                MH_QueueEnableHook(pCode);
                ReFixLog("[IL2CPP-Photon] Hooked Photon.Realtime.%s.CallConnect at %p", className, pCode);
            }
        }
    }
    if (strcmp(className, "LoadBalancingClient") == 0) {
        if (void* mCall0 = g_pfn_class_get_method_from_name(klass, "CallConnect", 0)) {
            void* pCode = ResolveRealCodePointer(*(void**)mCall0);
            if (pCode && MH_CreateHook(pCode, (void*)Hooked_Il2cppLbcCallConnect0, (void**)&g_orig_Il2cppLbcCallConnect0) == MH_OK) {
                MH_QueueEnableHook(pCode);
                ReFixLog("[IL2CPP-Photon] Hooked Photon.Realtime.%s.CallConnect() at %p", className, pCode);
            }
        }
        if (void* mMs = g_pfn_class_get_method_from_name(klass, "ConnectToMasterServer", 0)) {
            void* pCode = ResolveRealCodePointer(*(void**)mMs);
            if (pCode && MH_CreateHook(pCode, (void*)Hooked_Il2cppLbcConnectToMasterServer, (void**)&g_orig_Il2cppLbcConnectToMasterServer) == MH_OK) {
                MH_QueueEnableHook(pCode);
                ReFixLog("[IL2CPP-Photon] Hooked Photon.Realtime.%s.ConnectToMasterServer at %p", className, pCode);
            }
        }
        if (void* mRm = g_pfn_class_get_method_from_name(klass, "ConnectToRegionMaster", 1)) {
            void* pCode = ResolveRealCodePointer(*(void**)mRm);
            if (pCode && MH_CreateHook(pCode, (void*)Hooked_Il2cppLbcConnectToRegionMaster, (void**)&g_orig_Il2cppLbcConnectToRegionMaster) == MH_OK) {
                MH_QueueEnableHook(pCode);
                ReFixLog("[IL2CPP-Photon] Hooked Photon.Realtime.%s.ConnectToRegionMaster at %p", className, pCode);
            }
        }
    }
    if (outNsOrig && hookNs) {
        if (void* mNs = g_pfn_class_get_method_from_name(klass, "ConnectToNameServer", 0)) {
            void* pCode = ResolveRealCodePointer(*(void**)mNs);
            if (pCode && MH_CreateHook(pCode, hookNs, (void**)outNsOrig) == MH_OK) {
                MH_QueueEnableHook(pCode);
                ReFixLog("[IL2CPP-Photon] Hooked Photon.Realtime.%s.ConnectToNameServer at %p", className, pCode);
            }
        }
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
        void* m = g_pfn_class_get_method_from_name(klassPP, name, args);
        if (!m) return false;
        void* pCode = ResolveRealCodePointer(*(void**)m);
        if (pCode && MH_CreateHook(pCode, detour, orig) == MH_OK) {
            MH_QueueEnableHook(pCode);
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

struct Il2CppCallbackEntry {
    refix::Il2CppEventCallbackFn fn = nullptr;
    void* userData = nullptr;
};

static std::mutex g_callbackMutex;
static std::vector<Il2CppCallbackEntry> g_readyCallbacks;
static std::vector<Il2CppCallbackEntry> g_tickCallbacks;
static std::set<void*> g_mainUpdateHookedCodes;

typedef void (*fn_MainUpdate_t)(void* self, void* method);
constexpr size_t kMaxMainUpdateHooks = 4;
static fn_MainUpdate_t g_origMainUpdate[kMaxMainUpdateHooks] = {};
static size_t g_mainUpdateHookCount = 0;

static void NotifyReadyCallbacks() {
    std::vector<Il2CppCallbackEntry> list;
    {
        std::lock_guard<std::mutex> lock(g_callbackMutex);
        list = g_readyCallbacks;
    }
    for (const auto& entry : list) {
        if (entry.fn) entry.fn(entry.userData);
    }
}

static void NotifyTickCallbacks() {
    std::vector<Il2CppCallbackEntry> list;
    {
        std::lock_guard<std::mutex> lock(g_callbackMutex);
        list = g_tickCallbacks;
    }
    for (const auto& entry : list) {
        if (entry.fn) entry.fn(entry.userData);
    }
}

template <size_t Slot>
static void Hooked_MainUpdateSlot(void* self, void* method) {
    if (g_origMainUpdate[Slot]) g_origMainUpdate[Slot](self, method);
    NotifyTickCallbacks();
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
    g_pfn_thread_attach = (fn_il2cpp_thread_attach)GetProcAddress(hGA, "il2cpp_thread_attach");
    g_pfn_thread_detach = (fn_il2cpp_thread_detach)GetProcAddress(hGA, "il2cpp_thread_detach");
    g_pfn_domain_get_assemblies = (fn_il2cpp_domain_get_assemblies)GetProcAddress(hGA, "il2cpp_domain_get_assemblies");
    g_pfn_assembly_get_image = (fn_il2cpp_assembly_get_image)GetProcAddress(hGA, "il2cpp_assembly_get_image");
    g_pfn_class_from_name = (fn_il2cpp_class_from_name)GetProcAddress(hGA, "il2cpp_class_from_name");
    g_pfn_class_get_method_from_name = (fn_il2cpp_class_get_method_from_name)GetProcAddress(hGA, "il2cpp_class_get_method_from_name");
    g_pfn_class_get_field_from_name = (fn_il2cpp_class_get_field_from_name)GetProcAddress(hGA, "il2cpp_class_get_field_from_name");
    g_pfn_field_get_value = (fn_il2cpp_field_get_value)GetProcAddress(hGA, "il2cpp_field_get_value");
    g_pfn_field_set_value = (fn_il2cpp_field_set_value)GetProcAddress(hGA, "il2cpp_field_set_value");
    g_pfn_field_get_offset = (fn_il2cpp_field_get_offset)GetProcAddress(hGA, "il2cpp_field_get_offset");
    g_pfn_object_get_class = (fn_il2cpp_object_get_class)GetProcAddress(hGA, "il2cpp_object_get_class");
    g_pfn_string_new = (fn_il2cpp_string_new)GetProcAddress(hGA, "il2cpp_string_new");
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

    // Hook UnityEngine.Application.get_persistentDataPath for save data isolation
    void* klassApp = FindClassAcrossImages("UnityEngine", "Application");
    if (klassApp) {
        void* methodPDP = g_pfn_class_get_method_from_name(klassApp, "get_persistentDataPath", 0);
        if (methodPDP) {
            void* pCode = ResolveRealCodePointer(*(void**)methodPDP);
            if (pCode && MH_CreateHook(pCode, (void*)Hooked_Application_get_persistentDataPath, (void**)&g_orig_Application_get_persistentDataPath) == MH_OK) {
                MH_QueueEnableHook(pCode);
                ReFixLog("[IL2CPP] Hooked UnityEngine.Application.get_persistentDataPath at %p", pCode);
            }
        }
    }

    typedef void* (*fn_il2cpp_resolve_icall)(const char* name);
    auto pfn_resolve_icall = (fn_il2cpp_resolve_icall)GetProcAddress(hGA, "il2cpp_resolve_icall");
    if (pfn_resolve_icall) {
        void* pIcallInjected = pfn_resolve_icall("UnityEngine.Application::get_persistentDataPath_Injected");
        if (pIcallInjected) {
            void* pReal = ResolveRealCodePointer(pIcallInjected);
            if (pReal && MH_CreateHook(pReal, (void*)Hooked_Application_get_persistentDataPath_Injected, (void**)&g_orig_Application_get_persistentDataPath_Injected) == MH_OK) {
                MH_QueueEnableHook(pReal);
                ReFixLog("[IL2CPP] Hooked icall get_persistentDataPath_Injected at %p", pReal);
            }
        }
        void* pIcall = pfn_resolve_icall("UnityEngine.Application::get_persistentDataPath");
        if (pIcall) {
            void* pReal = ResolveRealCodePointer(pIcall);
            if (pReal && MH_CreateHook(pReal, (void*)Hooked_Application_get_persistentDataPath_icall, (void**)&g_orig_Application_get_persistentDataPath_icall) == MH_OK) {
                MH_QueueEnableHook(pReal);
                ReFixLog("[IL2CPP] Hooked icall get_persistentDataPath at %p", pReal);
            }
        }
    }

    // Hook UnityEngine.PlayerPrefs for per-profile HKCU isolation even when steam_api64 loads after UnityMain
    HookUnityPlayerPrefs();

    // Hook GenericLocalStorageSystem for Dumb Ways to Build save isolation
    void* klassGenSave = FindClassAcrossImages("Unity.PlatformToolkit", "GenericLocalStorageSystem");
    if (!klassGenSave) klassGenSave = FindClassAcrossImages("", "GenericLocalStorageSystem");
    if (klassGenSave) {
        void* mGetPath = g_pfn_class_get_method_from_name(klassGenSave, "GetPathForSave", 1);
        if (mGetPath) {
            void* pCode = ResolveRealCodePointer(*(void**)mGetPath);
            if (pCode && MH_CreateHook(pCode, (void*)Hooked_GenericLocalStorageSystem_GetPathForSave, (void**)&g_orig_GetPathForSave) == MH_OK) {
                MH_QueueEnableHook(pCode);
                ReFixLog("[IL2CPP] Hooked GenericLocalStorageSystem.GetPathForSave at %p", pCode);
            }
        }
    }

    // Hook PlayerReportingService for PlaySide / generic ban check bypass
    void* klassReporting = FindClassAcrossImages("PlaySide.Platform", "PlayerReportingService");
    if (!klassReporting) klassReporting = FindClassAcrossImages("", "PlayerReportingService");
    if (klassReporting) {
        void* methodShouldSkip = g_pfn_class_get_method_from_name(klassReporting, "ShouldSkipReportingHttp", 1);
        if (methodShouldSkip) {
            void* pCode = ResolveRealCodePointer(*(void**)methodShouldSkip);
            if (pCode && MH_CreateHook(pCode, (void*)Hooked_PlayerReporting_ShouldSkipReportingHttp, (void**)&g_orig_PlayerReporting_ShouldSkipReportingHttp) == MH_OK) {
                MH_QueueEnableHook(pCode);
                ReFixLog("[IL2CPP] Hooked PlayerReportingService.ShouldSkipReportingHttp at %p", pCode);
            }
        }
        void* methodCanUse = g_pfn_class_get_method_from_name(klassReporting, "CanUseReportingApi", 0);
        if (methodCanUse) {
            void* pCode = ResolveRealCodePointer(*(void**)methodCanUse);
            if (pCode && MH_CreateHook(pCode, (void*)Hooked_PlayerReporting_CanUseReportingApi, (void**)&g_orig_PlayerReporting_CanUseReportingApi) == MH_OK) {
                MH_QueueEnableHook(pCode);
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
                MH_QueueEnableHook(pCode);
                ReFixLog("[IL2CPP] Hooked Fusion.NetworkRunner.StartGame at %p", pCode);
            }
        }
    }

    // Hook Photon / Fusion AuthenticationValues.set_AuthType for anonymous auth
    void* klassAuth = FindClassAcrossImages("Photon.Realtime", "AuthenticationValues");
    if (!klassAuth) klassAuth = FindClassAcrossImages("Fusion.Photon.Realtime", "AuthenticationValues");
    if (klassAuth) {
        void* mSetAuth = g_pfn_class_get_method_from_name(klassAuth, "set_AuthType", 1);
        if (mSetAuth) {
            void* pCode = ResolveRealCodePointer(*(void**)mSetAuth);
            if (pCode && MH_CreateHook(pCode, (void*)Hooked_AuthenticationValues_set_AuthType, (void**)&g_orig_AuthenticationValues_set_AuthType) == MH_OK) {
                MH_QueueEnableHook(pCode);
                ReFixLog("[IL2CPP] Hooked AuthenticationValues.set_AuthType at %p", pCode);
            }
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
                MH_QueueEnableHook(pCode);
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
                MH_QueueEnableHook(pCode);
                ReFixLog("[IL2CPP] Hooked CheckAuthenticationViaHTTP at %p", pCode);
            }
        }

        void* mCheckFailed = g_pfn_class_get_method_from_name(klassCIC, "InternetCheckFailed", 3);
        if (mCheckFailed) {
            void* pCode = ResolveRealCodePointer(*(void**)mCheckFailed);
            if (pCode && MH_CreateHook(pCode, (void*)Hooked_InternetCheckFailed, (void**)&g_orig_InternetCheckFailed) == MH_OK) {
                MH_QueueEnableHook(pCode);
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
                            MH_QueueEnableHook(pCode);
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
                    MH_QueueEnableHook(pCode);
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
                MH_QueueEnableHook(pCode);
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
                        MH_QueueEnableHook(pCode);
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
                        MH_QueueEnableHook(pCode);
                        ReFixLog("[IL2CPP] Hooked %s.%s.Initialize at %p", ns, cls, pCode);
                    }
                }

                void* mUpdate = FindClassMethod(klassInv, "UpdateItemData");
                if (mUpdate) {
                    void* pCode = ResolveRealCodePointer(*(void**)mUpdate);
                    if (pCode && MH_CreateHook(pCode, (void*)Hooked_InventoryManager_UpdateItemData, (void**)&g_orig_InventoryManager_UpdateItemData) == MH_OK) {
                        MH_QueueEnableHook(pCode);
                        ReFixLog("[IL2CPP] Hooked %s.%s.UpdateItemData at %p", ns, cls, pCode);
                    }
                }

                void* mIsPurchased = FindClassMethod(klassInv, "IsPurchased");
                if (mIsPurchased) {
                    void* pCode = ResolveRealCodePointer(*(void**)mIsPurchased);
                    if (pCode && MH_CreateHook(pCode, (void*)Hooked_InventoryManager_IsPurchased, (void**)&g_orig_InventoryManager_IsPurchased) == MH_OK) {
                        MH_QueueEnableHook(pCode);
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
                                    MH_QueueEnableHook(pCode);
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
                MH_QueueEnableHook(pCode);
                ReFixLog("[IL2CPP] Hooked <UpdateItemData>d__74.MoveNext directly at %p", pCode);
            }
        }
    }

    // MenuManager FTUE bypass -> Direct MainMenu
    {
        void* klassMenuMgr = FindClassAcrossImages("SG.Airlock.UI.TitleScreen", "MenuManager");
        if (klassMenuMgr) {
            void* mDefault = FindClassMethod(klassMenuMgr, "GotoDefaultMenu");
            if (mDefault) {
                g_pfn_MenuManager_GotoDefaultMenu = (fn_MenuManager_GotoDefaultMenu_t)ResolveRealCodePointer(*(void**)mDefault);
                ReFixLog("[IL2CPP] Found MenuManager.GotoDefaultMenu at %p", g_pfn_MenuManager_GotoDefaultMenu);
            }
            void* mNext = FindClassMethod(klassMenuMgr, "GotoNextMenu");
            if (mNext) {
                void* pCode = ResolveRealCodePointer(*(void**)mNext);
                if (pCode && MH_CreateHook(pCode, (void*)Hooked_MenuManager_GotoNextMenu, (void**)&g_orig_MenuManager_GotoNextMenu) == MH_OK) {
                    MH_QueueEnableHook(pCode);
                    ReFixLog("[IL2CPP] Hooked MenuManager.GotoNextMenu at %p", pCode);
                }
            }
        }
    }

    // Generic Photon Realtime / PUN2 WSS->UDP patch for IL2CPP titles when emulator is active
    if (ReFixPhotonP2P::IsActive()) {
        PatchPhotonClientClass("LoadBalancingClient",
                               &g_orig_Il2cppLbcConnectUsingSettings, (void*)Hooked_Il2cppLbcConnectUsingSettings,
                               &g_orig_Il2cppLbcCallConnect, (void*)Hooked_Il2cppLbcCallConnect,
                               &g_orig_Il2cppLbcConnectToNameServer, (void*)Hooked_Il2cppLbcConnectToNameServer);
        PatchPhotonClientClass("RealtimeClient",
                               &g_orig_Il2cppRtConnectUsingSettings, (void*)Hooked_Il2cppRtConnectUsingSettings,
                               &g_orig_Il2cppRtCallConnect, (void*)Hooked_Il2cppRtCallConnect,
                               nullptr, nullptr);
    }

    MH_ApplyQueued();
    g_initialized.store(true);
    ReFixLog("[IL2CPP] Initialization and generic hook installation completed successfully.");

    // Detach immediately so no sleeping background thread remains registered with IL2CPP,
    // otherwise il2cpp_shutdown() deadlocks waiting for attached foreground threads on exit.
    if (watcherThread && g_pfn_thread_detach) {
        g_pfn_thread_detach(watcherThread);
        watcherThread = nullptr;
    }

    NotifyReadyCallbacks();
    return 0;
}

static bool CopyUtf8ToBuf(const std::string& src, char* outBuf, size_t maxLen) {
    if (!outBuf || maxLen == 0) return false;
    if (src.size() >= maxLen) {
        memcpy(outBuf, src.data(), maxLen - 1);
        outBuf[maxLen - 1] = '\0';
    } else {
        memcpy(outBuf, src.data(), src.size());
        outBuf[src.size()] = '\0';
    }
    return true;
}

class Il2CppRuntimeImpl final : public refix::IIl2CppRuntime {
public:
    bool IsAvailable() override { return g_initialized.load(); }
    void* FindClass(const char* ns, const char* className) override {
        return ReFixIL2CPPScene::FindClassByName(ns ? ns : "", className ? className : "");
    }
    void* FindMethod(void* klass, const char* methodName, int argc) override {
        return ReFixIL2CPPScene::FindMethod(klass, methodName, argc);
    }
    void* GetMethodCode(void* klass, const char* methodName, int argc) override {
        return ReFixIL2CPPScene::GetMethodCode(klass, methodName, argc);
    }
    void* GetMethodCodeFromMethod(void* method) override {
        return ReFixIL2CPPScene::GetMethodCodeFromMethod(method);
    }
    void* ResolveConcreteMethod(void* obj, void* intfMethod, void* fallbackKlass, const char* methodName) override {
        return ReFixIL2CPPScene::ResolveConcreteMethod(obj, intfMethod, fallbackKlass, methodName);
    }
    bool IsCodeUniqueInClass(void* klass, void* method) override {
        return ReFixIL2CPPScene::IsCodeUniqueInClass(klass, method);
    }
    void* GetParentClass(void* klass) override {
        return ReFixIL2CPPScene::GetParentClass(klass);
    }
    void* GetObjectClass(void* obj) override {
        return ReFixIL2CPPScene::GetObjectClass(obj);
    }
    bool GetStaticField(void* klass, const char* fieldName, void* outVal) override {
        return ReFixIL2CPPScene::GetStaticFieldValue(klass, fieldName, outVal);
    }
    bool SetStaticField(void* klass, const char* fieldName, void* valPtr) override {
        return ReFixIL2CPPScene::SetStaticFieldValue(klass, fieldName, valPtr);
    }
    bool SetStaticReference(void* klass, const char* fieldName, void* obj) override {
        return ReFixIL2CPPScene::SetStaticReference(klass, fieldName, obj);
    }
    bool GetField(void* obj, const char* fieldName, void* outVal) override {
        return ReFixIL2CPPScene::GetFieldValue(obj, fieldName, outVal);
    }
    bool SetField(void* obj, const char* fieldName, void* valPtr) override {
        return ReFixIL2CPPScene::SetFieldValue(obj, fieldName, valPtr);
    }
    bool SetFieldReference(void* obj, const char* fieldName, void* refObj) override {
        return ReFixIL2CPPScene::SetFieldReference(obj, fieldName, refObj);
    }
    void* NewObject(void* klass) override {
        return ReFixIL2CPPScene::NewObject(klass);
    }
    void* NewString(const char* utf8) override {
        return ReFixIL2CPPScene::NewString(utf8);
    }
    void* NewPinnedString(const char* utf8) override {
        return ReFixIL2CPPScene::NewPinnedString(utf8);
    }
    bool StringToUtf8(void* il2cppString, char* outBuf, size_t maxLen) override {
        if (!il2cppString) {
            if (outBuf && maxLen) outBuf[0] = '\0';
            return false;
        }
        return CopyUtf8ToBuf(ReFixIL2CPPScene::StringToUtf8(il2cppString), outBuf, maxLen);
    }
    bool ObjectToDisplayString(void* obj, char* outBuf, size_t maxLen) override {
        return CopyUtf8ToBuf(ReFixIL2CPPScene::ObjectToDisplayString(obj), outBuf, maxLen);
    }
    void* CallObjectGetter(void* obj, const char* getter) override {
        return ReFixIL2CPPScene::CallObjectGetter(obj, getter);
    }
    bool CallBoolGetter(void* obj, const char* getter, bool* out) override {
        return ReFixIL2CPPScene::CallBoolGetter(obj, getter, out);
    }
    bool CallInt32Getter(void* obj, const char* getter, int32_t* out) override {
        return ReFixIL2CPPScene::CallInt32Getter(obj, getter, out);
    }
    bool CallMethodWithObject(void* obj, const char* methodName, void* arg) override {
        return ReFixIL2CPPScene::CallMethodWithObject(obj, methodName, arg);
    }
    void* InvokeMethod(void* method, void* obj, void** params, void** exc) override {
        return ReFixIL2CPPScene::InvokeMethod(method, obj, params, exc);
    }
    bool InvokeStaticBoolSetter(void* klass, const char* methodName, bool value) override {
        return ReFixIL2CPPScene::InvokeStaticBoolSetter(klass, methodName, value);
    }
    bool InvokeStaticBoolGetter(void* klass, const char* methodName, bool* out) override {
        return ReFixIL2CPPScene::InvokeStaticBoolGetter(klass, methodName, out);
    }
    void* FindFirstObjectOfType(const char* ns, const char* className) override {
        return ReFixIL2CPPScene::FindFirstObjectOfType(ns, className);
    }
    bool SetObjectActive(void* unityObj, bool active) override {
        return ReFixIL2CPPScene::SetObjectActive(unityObj, active);
    }
    bool ReadObjectArray(void* arr, void** outItems, size_t maxItems, size_t* outCount) override {
        return ReFixIL2CPPScene::ReadArrayObjects(arr, outItems, maxItems, outCount);
    }
    bool EnsureScreenCamera() override {
        return ReFixIL2CPPScene::EnsureScreenCamera();
    }
    void LogCameraInventory(const char* tag) override {
        ReFixIL2CPPScene::LogCameraInventory(tag);
    }
    void LogFlowNodeTree(const char* label, void* rootNode) override {
        ReFixIL2CPPScene::LogFlowNodeTree(label, rootNode);
    }
    void LogObjectClass(const char* label, void* obj) override {
        ReFixIL2CPPScene::LogObjectClass(label, obj);
    }
    void LogLoadedAssemblies() override {
        ReFixIL2CPPScene::LogLoadedAssemblies();
    }
    static bool IsHookableCodeTarget(const void* code) {
        const uint8_t* p = static_cast<const uint8_t*>(code);
        for (int hops = 0; hops < 4; ++hops) {
            if (!p) return false;
            MEMORY_BASIC_INFORMATION mbi{};
            if (VirtualQuery(p, &mbi, sizeof(mbi)) == 0 || mbi.State != MEM_COMMIT) return false;
            constexpr DWORD kExecFlags = PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
            if ((mbi.Protect & kExecFlags) == 0) return false;
            uintptr_t remain = (reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize) - reinterpret_cast<uintptr_t>(p);
            if (remain < 5) return false;

            if (p[0] == 0xC3 || p[0] == 0xC2 || p[0] == 0xCC) return false;
            if ((p[0] == 0x33 || p[0] == 0x31) && p[1] == 0xC0 && (p[2] == 0xC3 || p[2] == 0xC2)) return false;
            if (p[0] == 0x32 && p[1] == 0xC0 && (p[2] == 0xC3 || p[2] == 0xC2)) return false;
            if ((p[0] == 0xB0 || p[0] == 0x3C) && (p[2] == 0xC3 || p[2] == 0xC2)) return false;
            if ((p[0] == 0x48 || p[0] == 0x66) && (p[1] == 0x33 || p[1] == 0x31) && p[2] == 0xC0 &&
                (p[3] == 0xC3 || p[3] == 0xC2)) {
                return false;
            }
            if (p[0] == 0xE9) {
                int32_t rel = 0;
                memcpy(&rel, p + 1, sizeof(rel));
                p = p + 5 + rel;
                continue;
            }
            return true;
        }
        return true;
    }

    bool CreateHook(void* targetCode, void* detourFn, void** origFnOut) override {
        if (!targetCode || !detourFn) return false;
        if (!IsHookableCodeTarget(targetCode)) {
            ReFixLog("[IL2CPP] Refusing CreateHook on tiny ICF stub %p", targetCode);
            return false;
        }
        MH_Initialize();
        return MH_CreateHook(targetCode, detourFn, origFnOut) == MH_OK && MH_EnableHook(targetCode) == MH_OK;
    }
    bool QueueHook(void* targetCode, void* detourFn, void** origFnOut) override {
        if (!targetCode || !detourFn) return false;
        if (!IsHookableCodeTarget(targetCode)) {
            ReFixLog("[IL2CPP] Refusing QueueHook on tiny ICF stub %p", targetCode);
            return false;
        }
        MH_Initialize();
        return MH_CreateHook(targetCode, detourFn, origFnOut) == MH_OK && MH_QueueEnableHook(targetCode) == MH_OK;
    }
    void ApplyQueuedHooks() override {
        MH_ApplyQueued();
    }
    int InstallLogForward(const char* ns, const char* className) override {
        return ReFixIL2CPPLogForward::Install(ns ? ns : "", className ? className : "");
    }
    void RegisterReadyCallback(refix::Il2CppEventCallbackFn cb, void* user_data) override {
        if (!cb) return;
        {
            std::lock_guard<std::mutex> lock(g_callbackMutex);
            for (const auto& entry : g_readyCallbacks) {
                if (entry.fn == cb && entry.userData == user_data) return;
            }
            g_readyCallbacks.push_back({ cb, user_data });
        }
        if (g_initialized.load()) cb(user_data);
    }
    void RegisterTickCallback(refix::Il2CppEventCallbackFn cb, void* user_data) override {
        if (!cb) return;
        std::lock_guard<std::mutex> lock(g_callbackMutex);
        for (const auto& entry : g_tickCallbacks) {
            if (entry.fn == cb && entry.userData == user_data) return;
        }
        g_tickCallbacks.push_back({ cb, user_data });
    }
    bool RegisterMainUpdateHook(const char* ns, const char* className, const char* methodName) override {
        static void* const kDetours[kMaxMainUpdateHooks] = {
            (void*)&Hooked_MainUpdateSlot<0>, (void*)&Hooked_MainUpdateSlot<1>,
            (void*)&Hooked_MainUpdateSlot<2>, (void*)&Hooked_MainUpdateSlot<3>,
        };
        if (!className || !className[0] || !methodName || !methodName[0]) return false;
        void* klass = FindClass(ns ? ns : "", className);
        if (!klass) return false;
        void* code = GetMethodCode(klass, methodName, 0);
        if (!code) return false;

        std::lock_guard<std::mutex> lock(g_callbackMutex);
        if (!g_mainUpdateHookedCodes.insert(code).second) return true;
        if (g_mainUpdateHookCount >= kMaxMainUpdateHooks) return false;
        size_t slot = g_mainUpdateHookCount;
        MH_Initialize();
        if (MH_CreateHook(code, kDetours[slot], (void**)&g_origMainUpdate[slot]) == MH_OK &&
            MH_EnableHook(code) == MH_OK) {
            ++g_mainUpdateHookCount;
            ReFixLog("[IL2CPP] Hooked main update %s.%s.%s at %p", (ns && ns[0]) ? ns : "<global>", className, methodName, code);
            return true;
        }
        return false;
    }
    void* ThreadAttach() override { return ReFixIL2CPPScene::ThreadAttach(); }
    void ThreadDetach(void* threadHandle) override { ReFixIL2CPPScene::ThreadDetach(threadHandle); }
    uint32_t GcHandleNew(void* obj, bool pinned) override { return ReFixIL2CPPScene::GcHandleNew(obj, pinned); }
    void* AllocObject(void* klass) override { return ReFixIL2CPPScene::AllocObject(klass); }
    void* GetMethodReturnClass(void* method) override { return ReFixIL2CPPScene::GetMethodReturnClass(method); }
    uint32_t GetClassValueSize(void* klass) override { return ReFixIL2CPPScene::GetClassValueSize(klass); }
    void* UnboxObject(void* boxedObj) override { return ReFixIL2CPPScene::UnboxObject(boxedObj); }
    void* FindMethodBySuffix(void* klass, const char* methodSuffix, int argc) override {
        return ReFixIL2CPPScene::FindMethodBySuffix(klass, methodSuffix, argc);
    }
    bool HookMethodSlot(void* klass, void* method, void* detourFn, void** origFnOut) override {
        return ReFixIL2CPPScene::HookMethodSlot(klass, method, detourFn, origFnOut);
    }
};

static Il2CppRuntimeImpl g_runtimeImpl;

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
    NotifyTickCallbacks();
}

bool IsAvailable() {
    return g_initialized.load();
}

refix::IIl2CppRuntime& GetRuntime() {
    return g_runtimeImpl;
}

} // namespace ReFixIL2CPP
