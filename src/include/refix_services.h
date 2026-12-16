// Versioned ReFix Mod Services Interface (ABI)
// Exposes generic host capabilities to official native and sandboxed mods.
#pragma once

#include <cstdint>
#include <cstddef>
#include <functional>
#include <string>
#include <vector>

namespace refix {

// ---------------------------------------------------------------------------
// 1. IGcCore: Valve GameCoordinator routing, SOCache, and multi-peer relay
// ---------------------------------------------------------------------------
typedef std::function<void(const uint8_t* payload, size_t size, bool is_protobuf)> GcMessageHandlerFn;

struct IGcCore {
    virtual ~IGcCore() = default;
    virtual void RegisterClientHandler(uint32_t msg_type, GcMessageHandlerFn fn) = 0;
    virtual void RegisterServerHandler(uint32_t msg_type, GcMessageHandlerFn fn) = 0;
    virtual void SendClient(uint32_t msg_type, const void* data, size_t size, bool is_protobuf) = 0;
    virtual void SendServer(uint32_t msg_type, const void* data, size_t size, bool is_protobuf) = 0;
    virtual void SendSOCacheSubscribed(uint64_t target_steam_id, const void* items, size_t count) = 0;
    virtual void SendSingleObject(uint64_t steam_id, int type_id, const void* data, size_t size) = 0;
    virtual uint64_t GetActiveSteamID() = 0;
    virtual uint32_t GetActiveAppID() = 0;
    virtual void RelayCacheToServer(uint64_t remote_steam_id) = 0;
    virtual void BroadcastEquippedUpdate(uint64_t itemId, uint32_t newClass, uint32_t newSlot, const void* data, size_t size) = 0;
    virtual void BroadcastMatchmakingReserve(const void* data, size_t size) = 0;
};

// ---------------------------------------------------------------------------
// 2. IEconSchema: Generic schema definition, paint kits, qualities, loot
// ---------------------------------------------------------------------------
struct EconItemDefinition {
    uint32_t defIndex = 0;
    std::string name;
    std::string itemType;
    std::string itemTypeName;
    std::string category;
    uint32_t rarity = 0;
    uint32_t quality = 4;
    uint32_t paintKit = 0;
    float wear = 0.001f;
    uint32_t seed = 1;
};

struct IEconSchema {
    virtual ~IEconSchema() = default;
    virtual bool LoadSchema(const char* items_game_path) = 0;
    virtual const EconItemDefinition* FindItemDef(uint32_t def_index) = 0;
    virtual const std::vector<EconItemDefinition>& GetAllItems() = 0;
    virtual const std::vector<std::string>& GetCategories() = 0;
    virtual std::vector<EconItemDefinition> GetItemsByCategory(const char* category) = 0;
    virtual uint32_t RollLoot(const char* loot_list_name, float* out_wear, uint32_t* out_seed, uint32_t* out_paint_kit) = 0;
};

// ---------------------------------------------------------------------------
// 3. IInventoryStore: Inventory JSON persistence, IDs, equipment
// ---------------------------------------------------------------------------
struct EquippedState {
    uint32_t team = 0;
    uint32_t slot = 0;
};

struct InventoryItem {
    uint64_t id = 0;
    uint32_t defIndex = 0;
    uint32_t level = 1;
    uint32_t quality = 4;
    uint32_t rarity = 0;
    uint32_t paintKit = 0;
    float wear = 0.0f;
    uint32_t seed = 0;
    std::string customName;
    std::vector<EquippedState> equipped;
};

struct IInventoryStore {
    virtual ~IInventoryStore() = default;
    virtual bool Load(uint64_t steam_id) = 0;
    virtual bool Save(uint64_t steam_id) = 0;
    virtual std::vector<InventoryItem> GetItems(uint64_t steam_id) = 0;
    virtual uint64_t GrantItem(uint64_t steam_id, uint32_t defIndex, uint32_t level, uint32_t quality, uint32_t rarity, uint32_t paintKit, float wear, uint32_t seed, const char* customName = nullptr) = 0;
    virtual bool SetEquipped(uint64_t steam_id, uint64_t item_id, uint32_t team, uint32_t slot) = 0;
    virtual uint64_t AllocateItemId(uint64_t steam_id) = 0;
};

// ---------------------------------------------------------------------------
// 4. ISourceEngine: Safe command execution (R5) and engine interface access
// ---------------------------------------------------------------------------
struct ISourceEngine {
    virtual ~ISourceEngine() = default;
    virtual void EnqueueCommand(const char* command) = 0;
    virtual void* FindInterface(const char* module_name, const char* interface_name) = 0;
};

// ---------------------------------------------------------------------------
// 5. IPanorama: Script hook injection and custom XML/JS UI integration
// ---------------------------------------------------------------------------
typedef std::function<void()> PanoramaScriptHookFn;

struct IPanorama {
    virtual ~IPanorama() = default;
    virtual void RegisterScriptInjection(const char* target_script, const char* injected_code) = 0;
    virtual void RegisterOnScriptRun(PanoramaScriptHookFn fn) = 0;
    virtual void RunScript(const char* script) = 0;
};

// ---------------------------------------------------------------------------
// 6. IOverlayActions: Mod overlay cards, modals, and navigation
// ---------------------------------------------------------------------------
typedef std::function<void(float width, float height)> OverlayRenderFn;

struct IOverlayActions {
    virtual ~IOverlayActions() = default;
    virtual void RegisterCard(const char* id, const char* title, const char* subtitle, OverlayRenderFn render_fn) = 0;
    virtual void RegisterModal(const char* id, OverlayRenderFn render_fn) = 0;
    virtual void OpenOverlay() = 0;
    virtual void CloseOverlay() = 0;
    virtual void ToggleOverlay() = 0;
    virtual void OpenModal(const char* id) = 0;
    virtual void CloseModal(const char* id) = 0;
};

// ---------------------------------------------------------------------------
// 7. IEntitlements: Game entitlements (Prime, passes, DLC) and purchase prompts
// ---------------------------------------------------------------------------
typedef std::function<void(bool approved)> EntitlementCallbackFn;

struct IEntitlements {
    virtual ~IEntitlements() = default;
    virtual bool HasEntitlement(uint64_t steam_id, uint32_t entitlement_id) = 0;
    virtual void GrantEntitlement(uint64_t steam_id, uint32_t entitlement_id) = 0;
    virtual void PromptPurchase(uint32_t app_id, uint32_t item_id, const char* name, const char* description, bool requires_elevation, EntitlementCallbackFn callback) = 0;
    virtual void AuthorizeMicroTxn(uint64_t order_id, bool authorized) = 0;
    virtual void PromptMicroTxn(uint32_t app_id, uint64_t order_id, const char* name, const char* description, void (*callback)(bool approved, void* user_data), void* user_data) = 0;
};

// ---------------------------------------------------------------------------
// 8. IIl2CppRuntime: Generic Unity/IL2CPP reflection, scene & hook API (C-ABI)
// ---------------------------------------------------------------------------
using Il2CppEventCallbackFn = void (*)(void* user_data);

struct IIl2CppRuntime {
    virtual ~IIl2CppRuntime() = default;
    virtual bool IsAvailable() = 0;
    virtual void* FindClass(const char* ns, const char* className) = 0;
    virtual void* FindMethod(void* klass, const char* methodName, int argc) = 0;
    virtual void* GetMethodCode(void* klass, const char* methodName, int argc) = 0;
    virtual void* GetMethodCodeFromMethod(void* method) = 0;
    virtual void* ResolveConcreteMethod(void* obj, void* intfMethod, void* fallbackKlass, const char* methodName) = 0;
    virtual bool IsCodeUniqueInClass(void* klass, void* method) = 0;
    virtual void* GetParentClass(void* klass) = 0;
    virtual void* GetObjectClass(void* obj) = 0;
    virtual bool GetStaticField(void* klass, const char* fieldName, void* outVal) = 0;
    virtual bool SetStaticField(void* klass, const char* fieldName, void* valPtr) = 0;
    virtual bool SetStaticReference(void* klass, const char* fieldName, void* obj) = 0;
    virtual bool GetField(void* obj, const char* fieldName, void* outVal) = 0;
    virtual bool SetField(void* obj, const char* fieldName, void* valPtr) = 0;
    virtual bool SetFieldReference(void* obj, const char* fieldName, void* refObj) = 0;
    virtual void* NewObject(void* klass) = 0;
    virtual void* NewString(const char* utf8) = 0;
    virtual void* NewPinnedString(const char* utf8) = 0;
    virtual bool StringToUtf8(void* il2cppString, char* outBuf, size_t maxLen) = 0;
    virtual bool ObjectToDisplayString(void* obj, char* outBuf, size_t maxLen) = 0;
    virtual void* CallObjectGetter(void* obj, const char* getter) = 0;
    virtual bool CallBoolGetter(void* obj, const char* getter, bool* out) = 0;
    virtual bool CallInt32Getter(void* obj, const char* getter, int32_t* out) = 0;
    virtual bool CallMethodWithObject(void* obj, const char* methodName, void* arg) = 0;
    virtual void* InvokeMethod(void* method, void* obj, void** params, void** exc) = 0;
    virtual bool InvokeStaticBoolSetter(void* klass, const char* methodName, bool value) = 0;
    virtual bool InvokeStaticBoolGetter(void* klass, const char* methodName, bool* out) = 0;
    virtual void* FindFirstObjectOfType(const char* ns, const char* className) = 0;
    virtual bool SetObjectActive(void* unityObj, bool active) = 0;
    virtual bool ReadObjectArray(void* arr, void** outItems, size_t maxItems, size_t* outCount) = 0;
    virtual bool EnsureScreenCamera() = 0;
    virtual void LogCameraInventory(const char* tag) = 0;
    virtual void LogFlowNodeTree(const char* label, void* rootNode) = 0;
    virtual void LogObjectClass(const char* label, void* obj) = 0;
    virtual void LogLoadedAssemblies() = 0;
    virtual bool CreateHook(void* targetCode, void* detourFn, void** origFnOut) = 0;
    virtual bool QueueHook(void* targetCode, void* detourFn, void** origFnOut) = 0;
    virtual void ApplyQueuedHooks() = 0;
    virtual int InstallLogForward(const char* ns, const char* className) = 0;
    virtual void RegisterReadyCallback(Il2CppEventCallbackFn cb, void* user_data) = 0;
    virtual void RegisterTickCallback(Il2CppEventCallbackFn cb, void* user_data) = 0;
    virtual bool RegisterMainUpdateHook(const char* ns, const char* className, const char* methodName) = 0;
    virtual void* ThreadAttach() = 0;
    virtual void ThreadDetach(void* threadHandle) = 0;
    virtual uint32_t GcHandleNew(void* obj, bool pinned) = 0;
    virtual void* AllocObject(void* klass) = 0;
    virtual void* GetMethodReturnClass(void* method) = 0;
    virtual uint32_t GetClassValueSize(void* klass) = 0;
    virtual void* UnboxObject(void* boxedObj) = 0;
    virtual void* FindMethodBySuffix(void* klass, const char* methodSuffix, int argc) = 0;
    virtual bool HookMethodSlot(void* klass, void* method, void* detourFn, void** origFnOut) = 0;
};

// ---------------------------------------------------------------------------
// 9. ILocalBackend: Generic HTTP loopback, URI rewrite, Steam P2P relay & RP
// ---------------------------------------------------------------------------
using LocalHttpReplyFn = void (*)(int status, const char* body, size_t len, void* replyCtx);
using LocalHttpHandlerFn = bool (*)(const char* method, const char* host, const char* path,
                                    const char* body, size_t bodyLen,
                                    LocalHttpReplyFn reply, void* replyCtx, void* userData);
using RichPresenceEnumFn = void (*)(uint64_t steamId, const char* value, void* userData);
using P2PRelayLocalUdpFn = void (*)(const uint8_t* data, size_t len, uint32_t srcIpHost, uint16_t srcPortHost, void* userData);
using P2PRelayPeerPacketFn = void (*)(uint64_t fromSteamId, const uint8_t* data, size_t len, void* userData);

struct ILocalBackend {
    virtual ~ILocalBackend() = default;
    virtual uint16_t StartHttpServer() = 0;
    virtual uint16_t GetHttpPort() = 0;
    virtual void AddHttpHostFilter(const char* hostSubstring) = 0;
    virtual void SetRewriteEmptyUrls(bool enable) = 0;
    virtual bool InstallUriHook(const char* ns, const char* className, const char* methodName) = 0;
    virtual bool InstallUnityWebRequestHooks() = 0;
    virtual void RegisterHttpHandler(LocalHttpHandlerFn handler, void* userData) = 0;
    virtual uint16_t StartP2PRelay(uint16_t preferredPort, int steamChannel) = 0;
    virtual uint16_t GetP2PRelayPort() = 0;
    virtual uint64_t GetLocalSteamId() = 0;
    virtual uint32_t GetAppId() = 0;
    virtual bool GetPersonaName(char* outBuf, size_t maxLen) = 0;
    virtual bool GetExeDir(char* outBuf, size_t maxLen) = 0;
    virtual bool GetProfileDir(char* outBuf, size_t maxLen) = 0;
    virtual bool SetRichPresence(const char* key, const char* value) = 0;
    virtual bool GetFriendRichPresence(uint64_t steamId, const char* key, char* outBuf, size_t maxLen) = 0;
    virtual void EnumerateFriendsWithRichPresence(const char* key, RichPresenceEnumFn cb, void* userData) = 0;
    virtual void AddServerBrowserPresenceKey(const char* key) = 0;
    virtual bool GetP2PRelayBindIp(char* outBuf, size_t maxLen) = 0;
    virtual void SetP2PRelayHandler(P2PRelayLocalUdpFn onLocalUdp, P2PRelayPeerPacketFn onPeerPacket, void* userData) = 0;
    virtual bool SendP2PRelayToLocalUdp(const void* data, size_t len, uint32_t targetIpHostOrder, uint16_t targetPort) = 0;
    virtual bool SendP2PRelayToPeer(uint64_t steamId, const void* data, size_t len, bool reliable) = 0;
};

// ---------------------------------------------------------------------------
// Host Services Container
// ---------------------------------------------------------------------------
struct IRefixServices {
    uint32_t version = 2;
    IGcCore* gc = nullptr;
    IEconSchema* econ = nullptr;
    IInventoryStore* inventory = nullptr;
    ISourceEngine* engine = nullptr;
    IPanorama* panorama = nullptr;
    IOverlayActions* overlay = nullptr;
    IEntitlements* entitlements = nullptr;
    void (*Log)(const char* fmt, ...) = nullptr;
    void* imgui_context = nullptr;
    // Native mods link their own ImGui copy and CRT heap: they must use the host's allocator with the shared context.
    void* (*imgui_alloc)(size_t sz, void* user_data) = nullptr;
    void (*imgui_free)(void* ptr, void* user_data) = nullptr;
    void* imgui_alloc_user_data = nullptr;
    IIl2CppRuntime* il2cpp = nullptr;
    ILocalBackend* backend = nullptr;
};

// Singleton host access
IRefixServices& GetRefixServices();

} // namespace refix
