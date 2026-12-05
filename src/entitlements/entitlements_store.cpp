#include "../unreal_steam_emu.h"
#include "entitlements_store.h"
#include "../overlay/refix_overlay.h"
#include <windows.h>
#include <shlobj.h>
#include <fstream>

namespace refix::entitlements {

EntitlementsStore& EntitlementsStore::Get() {
    static EntitlementsStore s_instance;
    return s_instance;
}

EntitlementsStore::EntitlementsStore() {
}

std::string EntitlementsStore::GetFilePath(uint64_t steam_id) const {
    char appdata[MAX_PATH];
    if (SUCCEEDED(SHGetFolderPathA(NULL, CSIDL_APPDATA, NULL, 0, appdata))) {
        char dir[MAX_PATH];
        snprintf(dir, sizeof(dir), "%s\\ReFix\\profiles\\%08llx", appdata, (unsigned long long)(steam_id & 0xFFFFFFFF));
        CreateDirectoryA(dir, NULL);
        char file[MAX_PATH];
        snprintf(file, sizeof(file), "%s\\entitlements.txt", dir);
        return file;
    }
    return "entitlements.txt";
}

bool EntitlementsStore::Load(uint64_t steam_id) {
    std::lock_guard<std::mutex> lock(m_mu);
    std::string path = GetFilePath(steam_id);
    std::ifstream f(path);
    if (!f.is_open()) return false;

    m_entitlements[steam_id].clear();
    uint32_t ent = 0;
    while (f >> ent) {
        m_entitlements[steam_id].insert(ent);
    }
    return true;
}

bool EntitlementsStore::Save(uint64_t steam_id) {
    std::lock_guard<std::mutex> lock(m_mu);
    std::string path = GetFilePath(steam_id);
    std::ofstream f(path, std::ios::trunc);
    if (!f.is_open()) return false;

    for (uint32_t ent : m_entitlements[steam_id]) {
        f << ent << "\n";
    }
    return true;
}

bool EntitlementsStore::HasEntitlement(uint64_t steam_id, uint32_t entitlement_id) {
    std::lock_guard<std::mutex> lock(m_mu);
    auto it = m_entitlements.find(steam_id);
    if (it != m_entitlements.end()) {
        return it->second.count(entitlement_id) > 0;
    }
    return false;
}

void EntitlementsStore::GrantEntitlement(uint64_t steam_id, uint32_t entitlement_id) {
    {
        std::lock_guard<std::mutex> lock(m_mu);
        m_entitlements[steam_id].insert(entitlement_id);
    }
    Save(steam_id);
}

void EntitlementsStore::PromptPurchase(uint32_t app_id, uint32_t item_id, const char* name, const char* description, bool requires_elevation, EntitlementCallbackFn callback) {
    std::string itemName = name ? name : "Item";
    std::string itemDesc = description ? description : "";
    ReFixOverlay::PromptPurchase(app_id, item_id, itemName, itemDesc, requires_elevation, [callback](bool approved) {
        if (callback) callback(approved);
    });
}

void EntitlementsStore::AuthorizeMicroTxn(uint64_t order_id, bool authorized) {
    UnrealSteamEmu::AuthorizeMicroTxn(UnrealSteamEmu::GetAppID(), order_id, authorized);
}

void EntitlementsStore::PromptMicroTxn(uint32_t app_id, uint64_t order_id, const char* name, const char* description, void (*callback)(bool approved, void* user_data), void* user_data) {
    uint32_t resolvedApp = app_id ? app_id : UnrealSteamEmu::GetAppID();
    std::string itemName = name ? name : "Item";
    std::string itemDesc = description ? description : "";
    ReFixOverlay::PromptPurchase(resolvedApp, order_id, itemName, itemDesc, true, [callback, user_data](bool approved) {
        if (callback) callback(approved, user_data);
    });
}

} // namespace refix::entitlements
