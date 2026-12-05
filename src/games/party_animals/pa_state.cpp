#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "pa_state.h"
#include "pa_mod_context.h"
#include "refix_gql.h"
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <sstream>

namespace pa::state {

namespace {

constexpr const char* kStateSubdir = "\\PA_ModState";
constexpr int64_t kDefaultBalance = 10000;
constexpr int kGroupRows = 2;
constexpr int kGridColumns = 5;
constexpr int kCardsPerGroup = kGroupRows * kGridColumns;

struct HeroSeed {
    std::string heroId;
    std::string occId;
    std::string varId;
    int32_t sortingOrder = 0;
};

struct OwnItemEntry {
    int32_t quantity = 1;
    int64_t ownTime = 0;
};

std::mutex g_stateMutex;
std::string g_stateDir;
bool g_loaded = false;

std::string g_displayName;
int64_t g_tutorial1FinishTime = 0;
int64_t g_currency = kDefaultBalance;
int64_t g_nemoBuck = kDefaultBalance;
int64_t g_kartCoin = kDefaultBalance;
int64_t g_miniGameCoin = kDefaultBalance;

std::string g_avatarId;
std::string g_avatarFrameId;
std::string g_playerCardBgId;
std::string g_equippedInfoJson = "{\"SelectedHero\":\"\",\"Hero\":{}}";
std::string g_emoteInfoJson = "[]";
std::string g_nemojiInfoJson = "[]";
std::string g_equippedBodyInfoJson = "{}";
std::string g_equippedSeriesInfoJson = "{}";
std::string g_lastEquippedSeriesId;
std::map<std::string, OwnItemEntry> g_ownItems;

// Live runtime catalog from IL2CPP ConfigDataManager & Shop
std::mutex g_catalogMutex;
std::atomic<bool> g_catalogReady{ false };
std::atomic<bool> g_shopPrefixesReady{ false };
std::atomic<bool> g_defaultsSeeded{ false };
std::atomic<DWORD> g_lastCatalogSyncMs{ 0 };
std::map<int32_t, std::string> g_tabPrefixes;
std::vector<ProductMeta> g_productList;
std::map<std::string, ProductMeta> g_productById;
std::vector<HeroSeed> g_heroes;
std::set<std::string> g_defaultItemIds;

// Transaction ledger
std::mutex g_orderMutex;
uint64_t g_nextOrderId = 0;
std::map<uint64_t, OrderRecord> g_orders;

std::string ReadWholeFile(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return {};
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

void WriteWholeFile(const std::string& path, const std::string& content) {
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (f) f.write(content.data(), (std::streamsize)content.size());
}

std::string EnsureStateDir() {
    if (!g_stateDir.empty()) return g_stateDir;
    char dir[MAX_PATH] = {};
    if (Backend() && Backend()->GetProfileDir(dir, sizeof(dir)) && dir[0]) {
        CreateDirectoryA(dir, nullptr);
        g_stateDir = std::string(dir) + kStateSubdir;
        CreateDirectoryA(g_stateDir.c_str(), nullptr);
        return g_stateDir;
    }
    if (Backend() && Backend()->GetExeDir(dir, sizeof(dir)) && dir[0]) {
        g_stateDir = std::string(dir) + kStateSubdir;
        CreateDirectoryA(g_stateDir.c_str(), nullptr);
        return g_stateDir;
    }
    g_stateDir = ".";
    return g_stateDir;
}

std::string IniFile() {
    return EnsureStateDir() + "\\state.ini";
}

std::string SerializeOwnItemsLocked() {
    std::string out = "{";
    bool first = true;
    for (const auto& [itemId, entry] : g_ownItems) {
        if (itemId.empty() || entry.quantity <= 0) continue;
        if (!first) out += ",";
        first = false;
        out += ReFixGql::JsonString(itemId) + ":{\"Quantity\":" + std::to_string(entry.quantity) +
               ",\"OwnTime\":" + std::to_string(entry.ownTime) + "}";
    }
    return out + "}";
}

void ParseOwnItemsLocked(const std::string& json) {
    g_ownItems.clear();
    size_t pos = 0;
    while (pos < json.size()) {
        size_t q = json.find('"', pos);
        if (q == std::string::npos) break;
        std::string key;
        size_t qEnd = 0;
        if (!ReFixGql::ReadQuoted(json, q, key, &qEnd)) break;
        size_t colon = json.find(':', qEnd);
        if (colon == std::string::npos) break;
        size_t braceStart = json.find('{', colon);
        size_t braceEnd = braceStart != std::string::npos ? json.find('}', braceStart) : std::string::npos;
        if (braceStart == std::string::npos || braceEnd == std::string::npos) break;
        std::string obj = json.substr(braceStart, braceEnd - braceStart + 1);
        std::string qStr = ReFixGql::JsonScalarMember(obj, "Quantity");
        std::string tStr = ReFixGql::JsonScalarMember(obj, "OwnTime");
        int32_t qty = qStr.empty() ? 1 : atoi(qStr.c_str());
        int64_t ownTime = tStr.empty() ? (int64_t)time(nullptr) : _atoi64(tStr.c_str());
        if (!key.empty() && qty > 0) g_ownItems[key] = { qty, ownTime };
        pos = braceEnd + 1;
    }
}

void SaveMetaLocked() {
    std::string ini = IniFile();
    WritePrivateProfileStringA("Profile", "DisplayName", g_displayName.c_str(), ini.c_str());
    WritePrivateProfileStringA("Profile", "Tutorial1FinishTime", std::to_string(g_tutorial1FinishTime).c_str(), ini.c_str());
    WritePrivateProfileStringA("Balances", "Currency", std::to_string(g_currency).c_str(), ini.c_str());
    WritePrivateProfileStringA("Balances", "NemoBuck", std::to_string(g_nemoBuck).c_str(), ini.c_str());
    WritePrivateProfileStringA("Balances", "KartCoin", std::to_string(g_kartCoin).c_str(), ini.c_str());
    WritePrivateProfileStringA("Balances", "MiniGameCoin", std::to_string(g_miniGameCoin).c_str(), ini.c_str());
    WritePrivateProfileStringA("Personalization", "AvatarId", g_avatarId.c_str(), ini.c_str());
    WritePrivateProfileStringA("Personalization", "AvatarFrameId", g_avatarFrameId.c_str(), ini.c_str());
    WritePrivateProfileStringA("Personalization", "PlayerCardBgId", g_playerCardBgId.c_str(), ini.c_str());
    WritePrivateProfileStringA("Kart", "LastEquippedSeriesId", g_lastEquippedSeriesId.c_str(), ini.c_str());
}

void SaveOwnItemsLocked() {
    WriteWholeFile(EnsureStateDir() + "\\own_items.json", SerializeOwnItemsLocked());
}

void LoadLocked() {
    if (g_loaded) return;
    g_loaded = true;
    std::string dir = EnsureStateDir();
    std::string ini = IniFile();

    char buf[256] = {};
    GetPrivateProfileStringA("Profile", "DisplayName", "", buf, sizeof(buf), ini.c_str());
    g_displayName = buf;
    if (g_displayName.empty() && Backend()) {
        char exe[MAX_PATH] = {};
        if (Backend()->GetExeDir(exe, sizeof(exe))) {
            std::string legacy = std::string(exe) + "\\ReFix_Profile.ini";
            char lbuf[256] = {};
            GetPrivateProfileStringA("Profile", "DisplayName", "", lbuf, sizeof(lbuf), legacy.c_str());
            g_displayName = lbuf;
            char tbuf[32] = {};
            GetPrivateProfileStringA("Profile", "Tutorial1FinishTime", "0", tbuf, sizeof(tbuf), legacy.c_str());
            g_tutorial1FinishTime = _atoi64(tbuf);
        }
    } else {
        GetPrivateProfileStringA("Profile", "Tutorial1FinishTime", "0", buf, sizeof(buf), ini.c_str());
        g_tutorial1FinishTime = _atoi64(buf);
    }

    auto readInt64 = [&](const char* sec, const char* key, int64_t def) -> int64_t {
        char b[64] = {};
        GetPrivateProfileStringA(sec, key, "", b, sizeof(b), ini.c_str());
        return b[0] ? _atoi64(b) : def;
    };
    g_currency = readInt64("Balances", "Currency", kDefaultBalance);
    g_nemoBuck = readInt64("Balances", "NemoBuck", kDefaultBalance);
    g_kartCoin = readInt64("Balances", "KartCoin", kDefaultBalance);
    g_miniGameCoin = readInt64("Balances", "MiniGameCoin", kDefaultBalance);

    GetPrivateProfileStringA("Personalization", "AvatarId", "", buf, sizeof(buf), ini.c_str());
    g_avatarId = buf;
    GetPrivateProfileStringA("Personalization", "AvatarFrameId", "", buf, sizeof(buf), ini.c_str());
    g_avatarFrameId = buf;
    GetPrivateProfileStringA("Personalization", "PlayerCardBgId", "", buf, sizeof(buf), ini.c_str());
    g_playerCardBgId = buf;
    GetPrivateProfileStringA("Kart", "LastEquippedSeriesId", "", buf, sizeof(buf), ini.c_str());
    g_lastEquippedSeriesId = buf;

    std::string s = ReadWholeFile(dir + "\\own_items.json");
    if (!s.empty()) ParseOwnItemsLocked(s);
    s = ReadWholeFile(dir + "\\equipped.json");
    if (!s.empty()) g_equippedInfoJson = s;
    s = ReadWholeFile(dir + "\\emotes.json");
    if (!s.empty()) g_emoteInfoJson = s;
    s = ReadWholeFile(dir + "\\nemojis.json");
    if (!s.empty()) g_nemojiInfoJson = s;
    s = ReadWholeFile(dir + "\\kart_body.json");
    if (!s.empty()) g_equippedBodyInfoJson = s;
    s = ReadWholeFile(dir + "\\kart_series.json");
    if (!s.empty()) g_equippedSeriesInfoJson = s;

    PaLog("[PA-State] Loaded profile state from %s (%zu owned items, displayName='%s')",
          dir.c_str(), g_ownItems.size(), g_displayName.c_str());
}

void AddItemLocked(const std::string& itemId, int32_t qty) {
    if (itemId.empty() || qty <= 0) return;
    auto it = g_ownItems.find(itemId);
    if (it != g_ownItems.end()) {
        it->second.quantity += qty;
    } else {
        g_ownItems[itemId] = { qty, (int64_t)time(nullptr) };
    }
}

std::string FinanceJsonLocked() {
    uint64_t nowSec = (uint64_t)time(nullptr);
    return "{\"currency\":" + std::to_string(g_currency) +
           ",\"nemoBuck\":" + std::to_string(g_nemoBuck) +
           ",\"kartCoin\":" + std::to_string(g_kartCoin) +
           ",\"miniGameCoin\":" + std::to_string(g_miniGameCoin) +
           ",\"timestamp\":" + std::to_string(nowSec) + "}";
}

// IL2CPP runtime reflection helpers (main thread only)

std::string ReadIl2cppString(void* strObj) {
    auto* rt = Il2cpp();
    if (!rt || !strObj) return {};
    char buf[512] = {};
    if (rt->StringToUtf8(strObj, buf, sizeof(buf))) return std::string(buf);
    return {};
}

std::string ReadStringPropOrField(void* obj, const char* getter, const char* fieldName) {
    auto* rt = Il2cpp();
    if (!rt || !obj) return {};
    if (getter) {
        void* s = rt->CallObjectGetter(obj, getter);
        if (s) {
            std::string val = ReadIl2cppString(s);
            if (!val.empty()) return val;
        }
    }
    if (fieldName) {
        void* s = nullptr;
        if (rt->GetField(obj, fieldName, &s) && s) return ReadIl2cppString(s);
    }
    return {};
}

bool ReadBoolPropOrField(void* obj, const char* getter, const char* fieldName, bool defVal) {
    auto* rt = Il2cpp();
    if (!rt || !obj) return defVal;
    bool val = false;
    if (getter && rt->CallBoolGetter(obj, getter, &val)) return val;
    if (fieldName && rt->GetField(obj, fieldName, &val)) return val;
    return defVal;
}

int32_t ReadIntPropOrField(void* obj, const char* getter, const char* fieldName, int32_t defVal) {
    auto* rt = Il2cpp();
    if (!rt || !obj) return defVal;
    int32_t val = 0;
    if (getter && rt->CallInt32Getter(obj, getter, &val)) return val;
    if (fieldName && rt->GetField(obj, fieldName, &val)) return val;
    return defVal;
}

bool UnboxBool(void* boxed) {
    if (!boxed) return false;
    return *(const uint8_t*)((uintptr_t)boxed + sizeof(void*) * 2) != 0;
}

template <typename Fn>
void IterateEnumerable(void* collection, Fn&& visitor) {
    auto* rt = Il2cpp();
    if (!rt || !collection) return;

    // Unwrap Dictionary<K, V> to its ValueCollection so items are V rather than KeyValuePair.
    if (void* values = rt->CallObjectGetter(collection, "get_Values")) {
        collection = values;
    }

    // Fast path 1: raw object array (T[])
    std::vector<void*> rawItems(4096, nullptr);
    size_t rawCount = 0;
    if (rt->ReadObjectArray(collection, rawItems.data(), rawItems.size(), &rawCount) && rawCount > 0) {
        for (size_t i = 0; i < rawCount; ++i) {
            if (rawItems[i]) visitor(rawItems[i]);
        }
        return;
    }

    // Fast path 2: System.Collections.ArrayList -> AddRange(ICollection) -> ToArray() -> ReadObjectArray
    // Reference class only: zero ValueType enumerator boxing/unboxing, zero generic CreateInstance overloads.
    void* kArrList = rt->FindClass("System.Collections", "ArrayList");
    void* listObj = kArrList ? rt->NewObject(kArrList) : nullptr;
    void* mAddRange = kArrList ? rt->FindMethod(kArrList, "AddRange", 1) : nullptr;
    void* mToArray = kArrList ? rt->FindMethod(kArrList, "ToArray", 0) : nullptr;
    if (listObj && mAddRange && mToArray) {
        void* addArgs[1] = { collection };
        void* excAdd = nullptr;
        rt->InvokeMethod(mAddRange, listObj, addArgs, &excAdd);
        if (!excAdd) {
            void* excArr = nullptr;
            void* arr = rt->InvokeMethod(mToArray, listObj, nullptr, &excArr);
            if (!excArr && arr) {
                int32_t count = 0;
                rt->CallInt32Getter(listObj, "get_Count", &count);
                if (count > 0) {
                    std::vector<void*> buf((size_t)count + 16, nullptr);
                    size_t got = 0;
                    if (rt->ReadObjectArray(arr, buf.data(), buf.size(), &got)) {
                        for (size_t i = 0; i < got; ++i) {
                            if (buf[i]) visitor(buf[i]);
                        }
                        return;
                    }
                }
                return;
            }
        } else {
            PaLog("[PA-State] ArrayList.AddRange exc=%p", excAdd);
        }
    }

    // Fast path 3: IList indexer fallback (get_Count + get_Item(int))
    int32_t count = 0;
    if (rt->CallInt32Getter(collection, "get_Count", &count) && count > 0) {
        void* kColl = rt->GetObjectClass(collection);
        void* mItem = kColl ? rt->FindMethod(kColl, "get_Item", 1) : nullptr;
        if (mItem) {
            for (int32_t idx = 0; idx < count && idx < 16384; ++idx) {
                void* idxArgs[1] = { &idx };
                void* excItem = nullptr;
                void* obj = rt->InvokeMethod(mItem, collection, idxArgs, &excItem);
                if (!excItem && obj) visitor(obj);
            }
            return;
        }
    }
    rt->LogObjectClass("IterateEnumerable unsupported collection", collection);
}

void ReadShopTabPrefixes(std::map<int32_t, std::string>& outPrefixes) {
    auto* rt = Il2cpp();
    if (!rt) return;
    void* klassShop = rt->FindClass("", "Shop");
    if (!klassShop) {
        static bool s_loggedNoShop = false;
        if (!s_loggedNoShop) {
            s_loggedNoShop = true;
            PaLog("[PA-State] ReadShopTabPrefixes: Shop class not found yet (using Store prefix constants)");
        }
        return;
    }
    void* dict = nullptr;
    if (!rt->GetStaticField(klassShop, "tabToPartitionIdPrefixDict", &dict) || !dict) {
        void* m = rt->FindMethod(klassShop, "get_Owned", 0);
        if (m) {
            void* exc = nullptr;
            rt->InvokeMethod(m, nullptr, nullptr, &exc);
        }
        rt->GetStaticField(klassShop, "tabToPartitionIdPrefixDict", &dict);
    }
    if (!dict) {
        static bool s_loggedNoDict = false;
        if (!s_loggedNoDict) {
            s_loggedNoDict = true;
            PaLog("[PA-State] ReadShopTabPrefixes: klass=%p dict=null", klassShop);
        }
        return;
    }

    void* dictKlass = rt->GetObjectClass(dict);
    void* mContains = dictKlass ? rt->FindMethod(dictKlass, "ContainsKey", 1) : nullptr;
    void* mGetItem = dictKlass ? rt->FindMethod(dictKlass, "get_Item", 1) : nullptr;
    static bool s_loggedShopDict = false;
    if (!s_loggedShopDict) {
        s_loggedShopDict = true;
        PaLog("[PA-State] ReadShopTabPrefixes: dict=%p klass=%p ContainsKey=%p get_Item=%p",
              dict, dictKlass, mContains, mGetItem);
    }
    if (!mContains || !mGetItem) return;

    for (int32_t tab = 0; tab <= 12; ++tab) {
        void* args[1] = { &tab };
        void* exc = nullptr;
        void* has = rt->InvokeMethod(mContains, dict, args, &exc);
        if (exc || !UnboxBool(has)) continue;
        void* exc2 = nullptr;
        void* prefixObj = rt->InvokeMethod(mGetItem, dict, args, &exc2);
        if (!exc2 && prefixObj) {
            std::string prefix = ReadIl2cppString(prefixObj);
            if (!prefix.empty()) outPrefixes[tab] = prefix;
        }
    }
}

void* GetConfigDataManagerInstance() {
    if (void* inst = AutoSingleton("", "ConfigDataManager")) return inst;
    if (void* inst = AutoSingleton("Recreate.ConfigData", "ConfigDataManager")) return inst;
    if (void* inst = AutoSingleton("ConfigData", "ConfigDataManager")) return inst;
    auto* rt = Il2cpp();
    if (!rt) return nullptr;
    for (const char* ns : { "", "Recreate.ConfigData", "ConfigData" }) {
        void* klass = rt->FindClass(ns, "ConfigDataManager");
        if (!klass) continue;
        void* inst = nullptr;
        if (rt->GetStaticField(klass, "singleton", &inst) && inst) return inst;
        if (rt->GetStaticField(klass, "m_Instance", &inst) && inst) return inst;
        void* mGet = rt->FindMethod(klass, "get_singleton", 0);
        if (!mGet) mGet = rt->FindMethod(klass, "get_Instance", 0);
        if (mGet) {
            void* exc = nullptr;
            inst = rt->InvokeMethod(mGet, nullptr, nullptr, &exc);
            if (!exc && inst) return inst;
        }
    }
    return nullptr;
}

void SeedStarterInventoryFromConfig(const std::vector<HeroSeed>& heroes, const std::set<std::string>& defaults) {
    std::lock_guard<std::mutex> lock(g_stateMutex);
    LoadLocked();

    bool addedAny = false;
    for (const auto& defId : defaults) {
        if (!defId.empty() && g_ownItems.find(defId) == g_ownItems.end()) {
            AddItemLocked(defId, 1);
            addedAny = true;
        }
    }

    // Check if the player currently owns at least one hero so InventoryManager.<FillCostumeSet> has characters.
    bool hasHero = false;
    for (const auto& h : heroes) {
        if (g_ownItems.find(h.heroId) != g_ownItems.end()) {
            hasHero = true;
            break;
        }
    }
    if (!hasHero && !heroes.empty()) {
        std::vector<HeroSeed> sorted = heroes;
        std::sort(sorted.begin(), sorted.end(), [](const HeroSeed& a, const HeroSeed& b) {
            return a.sortingOrder < b.sortingOrder;
        });
        size_t seedCount = (std::min<size_t>)(sorted.size(), 8);
        for (size_t i = 0; i < seedCount; ++i) {
            const auto& h = sorted[i];
            AddItemLocked(h.heroId, 1);
            AddItemLocked(h.occId, 1);
            AddItemLocked(h.varId, 1);
        }
        addedAny = true;
    }

    if (!heroes.empty() && (g_equippedInfoJson.empty() || g_equippedInfoJson == "{\"SelectedHero\":\"\",\"Hero\":{}}")) {
        std::vector<HeroSeed> sorted = heroes;
        std::sort(sorted.begin(), sorted.end(), [](const HeroSeed& a, const HeroSeed& b) {
            return a.sortingOrder < b.sortingOrder;
        });
        std::string selectedHero;
        std::string heroEntries = "{";
        bool firstHero = true;
        for (const auto& h : sorted) {
            if (g_ownItems.find(h.heroId) == g_ownItems.end() || h.occId.empty() || h.varId.empty()) continue;
            AddItemLocked(h.occId, 1);
            AddItemLocked(h.varId, 1);
            if (selectedHero.empty()) selectedHero = h.heroId;
            if (!firstHero) heroEntries += ",";
            firstHero = false;
            heroEntries += ReFixGql::JsonString(h.heroId) + ":{\"SelectedOccupation\":" +
                           ReFixGql::JsonString(h.occId) + ",\"Occupation\":{" + ReFixGql::JsonString(h.occId) +
                           ":{\"SelectedVariant\":" + ReFixGql::JsonString(h.varId) + ",\"Variant\":{" +
                           ReFixGql::JsonString(h.varId) + ":{}}}}}";
        }
        heroEntries += "}";
        if (!selectedHero.empty()) {
            g_equippedInfoJson = "{\"SelectedHero\":" + ReFixGql::JsonString(selectedHero) + ",\"Hero\":" + heroEntries + "}";
            WriteWholeFile(EnsureStateDir() + "\\equipped.json", g_equippedInfoJson);
            addedAny = true;
        }
    }

    if (addedAny) {
        SaveOwnItemsLocked();
        PaLog("[PA-State] Seeded %zu default items and starter heroes into profile inventory (total=%zu)",
              defaults.size(), g_ownItems.size());
    }
}

std::string MakePartitionJson(const std::string& partitionId,
                              const std::string& name,
                              int sortingOrder,
                              const std::vector<std::string>& productIds) {
    int64_t nowSec = (int64_t)time(nullptr);
    int64_t startSec = nowSec - 3600;
    int64_t endSec = nowSec + 30LL * 86400LL;
    int64_t roundSec = 30LL * 86400LL;

    std::string pList = "[[";
    std::string aList = "[[";
    for (size_t i = 0; i < productIds.size(); ++i) {
        if (i > 0) {
            pList += ",";
            aList += ",";
        }
        int group = (int)(i / kCardsPerGroup);
        int inGroup = (int)(i % kCardsPerGroup);
        int row = inGroup / kGridColumns;
        int col = inGroup % kGridColumns;
        pList += ReFixGql::JsonString(productIds[i]);
        // group|row|col|size (CardSize.Size1x1 = 0)
        aList += "\"" + std::to_string(group) + "|" + std::to_string(row) + "|" + std::to_string(col) + "|0\"";
    }
    pList += "]]";
    aList += "]]";

    return "{\"partitionId\":" + ReFixGql::JsonString(partitionId) +
           ",\"roundStartTime\":" + std::to_string(startSec) +
           ",\"roundEndTime\":" + std::to_string(endSec) +
           ",\"roundTime\":" + std::to_string(roundSec) +
           ",\"showRoundTime\":false"
           ",\"isHidden\":false"
           ",\"name\":" + ReFixGql::JsonString(name) +
           ",\"sortingOrder\":" + std::to_string(sortingOrder) +
           ",\"productList\":" + pList +
           ",\"layoutAxisList\":" + aList +
           ",\"featuredList\":[],\"daysAheadToShowRoundEndTime\":0,\"localizeName\":\"\"}";
}

bool GrantOrderInternalLocked(OrderRecord& rec) {
    if (rec.granted) return false;
    rec.granted = true;
    rec.status = "SUCCEEDED";
    {
        std::lock_guard<std::mutex> lock(g_stateMutex);
        LoadLocked();
        g_nemoBuck += rec.grantNemoBuck;
        g_currency += rec.grantCurrency;
        g_kartCoin += rec.grantKartCoin;
        g_miniGameCoin += rec.grantMiniGameCoin;
        for (const auto& [itemId, qty] : rec.grantItems) {
            AddItemLocked(itemId, qty);
        }
        SaveMetaLocked();
        if (!rec.grantItems.empty()) SaveOwnItemsLocked();
    }
    return true;
}

} // namespace

void Initialize() {
    std::lock_guard<std::mutex> lock(g_stateMutex);
    LoadLocked();
    std::lock_guard<std::mutex> oLock(g_orderMutex);
    if (g_nextOrderId == 0) {
        g_nextOrderId = (uint64_t)time(nullptr) * 1000ULL + 100ULL;
    }
}

void SyncRuntimeCatalogOnMainThread() {
    if (g_catalogReady.load() && g_defaultsSeeded.load() && g_shopPrefixesReady.load()) return;
    DWORD now = GetTickCount();
    DWORD prev = g_lastCatalogSyncMs.load();
    if (now - prev < 1000) return;
    g_lastCatalogSyncMs.store(now);

    auto* rt = Il2cpp();
    if (!rt || !rt->IsAvailable()) return;

    if (!g_shopPrefixesReady.load()) {
        std::map<int32_t, std::string> prefixes;
        ReadShopTabPrefixes(prefixes);
        if (!prefixes.empty()) {
            std::string prefixSummary;
            {
                std::lock_guard<std::mutex> lock(g_catalogMutex);
                g_tabPrefixes = prefixes;
            }
            for (const auto& [tab, pfx] : prefixes) {
                if (!prefixSummary.empty()) prefixSummary += ", ";
                prefixSummary += std::to_string(tab) + "='" + pfx + "'";
            }
            g_shopPrefixesReady.store(true);
            PaLog("[PA-State] Loaded Shop tab prefixes (%zu): %s", prefixes.size(), prefixSummary.c_str());
        }
    }

    if (g_catalogReady.load() && g_defaultsSeeded.load()) return;

    void* cfgMgr = GetConfigDataManagerInstance();
    if (!cfgMgr) return;
    bool readDone = true;
    if (rt->CallBoolGetter(cfgMgr, "get_isReadDone", &readDone) && !readDone) return;
    static bool s_loggedCfgFound = false;
    if (!s_loggedCfgFound) {
        s_loggedCfgFound = true;
        PaLog("[PA-State] ConfigDataManager ready (%p)", cfgMgr);
    }

    // Read all ConfigData.Product
    std::vector<ProductMeta> products;
    std::map<std::string, ProductMeta> productById;
    void* prodCol = rt->CallObjectGetter(cfgMgr, "GetAllProduct");
    if (prodCol) {
        IterateEnumerable(prodCol, [&](void* item) {
            ProductMeta pm;
            pm.productId = ReadStringPropOrField(item, "get_productId", "productId");
            if (pm.productId.empty()) return;
            pm.itemId = ReadStringPropOrField(item, "get_itemId", "itemId");
            pm.priceType = ReadIntPropOrField(item, "get_priceType", "priceType", 0);
            pm.price = ReadIntPropOrField(item, "get_price", "price", 0);
            pm.quantity = ReadIntPropOrField(item, "get_quantity", "quantity", 1);
            if (pm.quantity <= 0) pm.quantity = 1;
            pm.purchasable = ReadBoolPropOrField(item, "get_purchasable", "purchasable", true);
            pm.presentable = ReadBoolPropOrField(item, "get_presentable", "presentable", true);
            products.push_back(pm);
            productById[pm.productId] = pm;
        });
    }

    // Read heroes and defaults (once per profile session)
    std::vector<HeroSeed> heroes;
    std::set<std::string> defaults;
    if (!g_defaultsSeeded.load()) {
        if (void* defCol = rt->CallObjectGetter(cfgMgr, "GetAllDefaultConfig")) {
            IterateEnumerable(defCol, [&](void* dItem) {
                std::string id = ReadStringPropOrField(dItem, "get_itemId", "itemId");
                if (!id.empty()) defaults.insert(id);
            });
        }
        if (void* heroCol = rt->CallObjectGetter(cfgMgr, "GetAllHero")) {
            void* kCfgMgr = rt->GetObjectClass(cfgMgr);
            void* mGetOcc = kCfgMgr ? rt->FindMethod(kCfgMgr, "GetOccupationBy", 1) : nullptr;
            IterateEnumerable(heroCol, [&](void* hItem) {
                HeroSeed hs;
                hs.heroId = ReadStringPropOrField(hItem, "get_itemId", "itemId");
                hs.occId = ReadStringPropOrField(hItem, "get_defaultOccupationItemId", "defaultOccupationItemId");
                hs.sortingOrder = ReadIntPropOrField(hItem, "get_sortingOrder", "sortingOrder", 0);
                if (mGetOcc && !hs.occId.empty()) {
                    void* args[1] = { rt->NewString(hs.occId.c_str()) };
                    void* exc = nullptr;
                    void* occObj = args[0] ? rt->InvokeMethod(mGetOcc, cfgMgr, args, &exc) : nullptr;
                    if (!exc && occObj) {
                        hs.varId = ReadStringPropOrField(occObj, "get_defaultVariantItemId", "defaultVariantItemId");
                    }
                }
                if (!hs.heroId.empty()) heroes.push_back(hs);
            });
        }
        if (!heroes.empty() || !defaults.empty()) {
            SeedStarterInventoryFromConfig(heroes, defaults);
            g_defaultsSeeded.store(true);
        }
    }

    if (!products.empty()) {
        std::lock_guard<std::mutex> lock(g_catalogMutex);
        g_productList = std::move(products);
        g_productById = std::move(productById);
        g_heroes = std::move(heroes);
        g_defaultItemIds = std::move(defaults);
        g_catalogReady.store(true);
        PaLog("[PA-State] Loaded runtime catalog: %zu products, %zu heroes, %zu defaults",
              g_productList.size(), g_heroes.size(), g_defaultItemIds.size());
    }
}

bool IsRuntimeCatalogReady() {
    return g_catalogReady.load();
}

std::string StoredDisplayName() {
    std::lock_guard<std::mutex> lock(g_stateMutex);
    LoadLocked();
    if (!g_displayName.empty()) return g_displayName;
    if (Backend()) {
        char buf[128] = {};
        if (Backend()->GetPersonaName(buf, sizeof(buf)) && buf[0]) return std::string(buf);
    }
    return {};
}

bool SaveDisplayName(const std::string& name) {
    std::lock_guard<std::mutex> lock(g_stateMutex);
    LoadLocked();
    g_displayName = name;
    SaveMetaLocked();
    return true;
}

int64_t GetTutorial1FinishTime() {
    std::lock_guard<std::mutex> lock(g_stateMutex);
    LoadLocked();
    return g_tutorial1FinishTime;
}

int64_t RecordTutorial1Finished() {
    std::lock_guard<std::mutex> lock(g_stateMutex);
    LoadLocked();
    g_tutorial1FinishTime = (int64_t)time(nullptr);
    SaveMetaLocked();
    return g_tutorial1FinishTime;
}

std::string GetFinanceJson() {
    std::lock_guard<std::mutex> lock(g_stateMutex);
    LoadLocked();
    return FinanceJsonLocked();
}

void SetBalances(int64_t currency, int64_t nemoBuck, int64_t kartCoin, int64_t miniGameCoin) {
    std::lock_guard<std::mutex> lock(g_stateMutex);
    LoadLocked();
    g_currency = currency;
    g_nemoBuck = nemoBuck;
    g_kartCoin = kartCoin;
    g_miniGameCoin = miniGameCoin;
    SaveMetaLocked();
}

std::string GetAvatarId() { std::lock_guard<std::mutex> l(g_stateMutex); LoadLocked(); return g_avatarId; }
std::string GetAvatarFrameId() { std::lock_guard<std::mutex> l(g_stateMutex); LoadLocked(); return g_avatarFrameId; }
std::string GetPlayerCardBgId() { std::lock_guard<std::mutex> l(g_stateMutex); LoadLocked(); return g_playerCardBgId; }

bool SaveAvatar(const std::string& avatarId, const std::string& frameId, const std::string& cardBgId) {
    std::lock_guard<std::mutex> lock(g_stateMutex);
    LoadLocked();
    if (!avatarId.empty()) g_avatarId = avatarId;
    if (!frameId.empty()) g_avatarFrameId = frameId;
    if (!cardBgId.empty()) g_playerCardBgId = cardBgId;
    SaveMetaLocked();
    return true;
}

std::string GetOwnItemsJson() {
    std::lock_guard<std::mutex> lock(g_stateMutex);
    LoadLocked();
    return SerializeOwnItemsLocked();
}

std::string GetEquippedInfoJson() {
    std::lock_guard<std::mutex> lock(g_stateMutex);
    LoadLocked();
    return g_equippedInfoJson;
}

bool SaveEquippedInfoJson(const std::string& equippedJson) {
    if (equippedJson.empty()) return false;
    std::lock_guard<std::mutex> lock(g_stateMutex);
    LoadLocked();
    g_equippedInfoJson = equippedJson;
    WriteWholeFile(EnsureStateDir() + "\\equipped.json", g_equippedInfoJson);
    return true;
}

bool EquipForCharacter(const std::string& heroId, const std::string& occupationId, const std::string& variantId) {
    if (heroId.empty()) return false;
    std::lock_guard<std::mutex> lock(g_stateMutex);
    LoadLocked();
    std::string occ = occupationId.empty() ? (heroId + "_Default") : occupationId;
    std::string var = variantId.empty() ? occ : variantId;
    g_equippedInfoJson =
        "{\"SelectedHero\":" + ReFixGql::JsonString(heroId) +
        ",\"Hero\":{" + ReFixGql::JsonString(heroId) + ":{\"SelectedOccupation\":" +
        ReFixGql::JsonString(occ) + ",\"Occupation\":{" + ReFixGql::JsonString(occ) +
        ":{\"SelectedVariant\":" + ReFixGql::JsonString(var) + ",\"Variant\":{" +
        ReFixGql::JsonString(var) + ":{}}}}}}}";
    WriteWholeFile(EnsureStateDir() + "\\equipped.json", g_equippedInfoJson);
    return true;
}

std::string GetEmoteInfoJson() { std::lock_guard<std::mutex> l(g_stateMutex); LoadLocked(); return g_emoteInfoJson; }
bool SaveEmoteInfoJson(const std::string& emoteJson) {
    std::lock_guard<std::mutex> lock(g_stateMutex);
    LoadLocked();
    g_emoteInfoJson = emoteJson.empty() ? "[]" : emoteJson;
    WriteWholeFile(EnsureStateDir() + "\\emotes.json", g_emoteInfoJson);
    return true;
}

std::string GetNemojiInfoJson() { std::lock_guard<std::mutex> l(g_stateMutex); LoadLocked(); return g_nemojiInfoJson; }
bool SaveNemojiInfoJson(const std::string& nemojiJson) {
    std::lock_guard<std::mutex> lock(g_stateMutex);
    LoadLocked();
    g_nemojiInfoJson = nemojiJson.empty() ? "[]" : nemojiJson;
    WriteWholeFile(EnsureStateDir() + "\\nemojis.json", g_nemojiInfoJson);
    return true;
}

std::string GetEquippedBodyInfoJson() { std::lock_guard<std::mutex> l(g_stateMutex); LoadLocked(); return g_equippedBodyInfoJson; }
bool SaveEquippedBodyInfoJson(const std::string& bodyJson) {
    std::lock_guard<std::mutex> lock(g_stateMutex);
    LoadLocked();
    g_equippedBodyInfoJson = bodyJson.empty() ? "{}" : bodyJson;
    WriteWholeFile(EnsureStateDir() + "\\kart_body.json", g_equippedBodyInfoJson);
    return true;
}

std::string GetEquippedSeriesInfoJson() { std::lock_guard<std::mutex> l(g_stateMutex); LoadLocked(); return g_equippedSeriesInfoJson; }
bool SaveEquippedSeriesInfoJson(const std::string& seriesJson) {
    std::lock_guard<std::mutex> lock(g_stateMutex);
    LoadLocked();
    g_equippedSeriesInfoJson = seriesJson.empty() ? "{}" : seriesJson;
    WriteWholeFile(EnsureStateDir() + "\\kart_series.json", g_equippedSeriesInfoJson);
    return true;
}

std::string GetLastEquippedSeriesId() { std::lock_guard<std::mutex> l(g_stateMutex); LoadLocked(); return g_lastEquippedSeriesId; }
bool SaveLastEquippedSeriesId(const std::string& seriesId) {
    std::lock_guard<std::mutex> lock(g_stateMutex);
    LoadLocked();
    g_lastEquippedSeriesId = seriesId;
    SaveMetaLocked();
    return true;
}

bool LookupProduct(const std::string& productId, ProductMeta& out) {
    std::lock_guard<std::mutex> lock(g_catalogMutex);
    auto it = g_productById.find(productId);
    if (it == g_productById.end()) return false;
    out = it->second;
    return true;
}

std::string BuildProductPartitionsJson() {
    std::map<int32_t, std::string> prefixes;
    std::vector<ProductMeta> products;
    {
        std::lock_guard<std::mutex> lock(g_catalogMutex);
        prefixes = g_tabPrefixes;
        products = g_productList;
    }
    if (products.empty()) return "[]";

    // Partition purchasable products cleanly across every discovered ShopTab prefix so all store tabs
    // show valid catalog items with proper "group|row|col|size" layout axes.
    std::vector<std::string> generalIds;
    std::vector<std::string> variantIds;
    std::vector<std::string> nemojiIds;
    std::vector<std::string> cashIds;
    std::vector<std::string> kartIds;
    std::vector<std::string> fragmentIds;
    for (const auto& pm : products) {
        if (!pm.purchasable) continue;
        std::string lowPid = pm.productId;
        for (char& c : lowPid) c = (char)std::tolower((unsigned char)c);
        std::string lowIid = pm.itemId;
        for (char& c : lowIid) c = (char)std::tolower((unsigned char)c);
        if (lowPid.find("nemobuck") != std::string::npos || lowPid.find("cash") != std::string::npos || pm.priceType == 0) {
            cashIds.push_back(pm.productId);
        } else if (lowPid.find("fragment") != std::string::npos || lowIid.find("fragment") != std::string::npos) {
            fragmentIds.push_back(pm.productId);
        } else if (lowPid.find("kart") != std::string::npos || lowIid.find("kart") != std::string::npos) {
            kartIds.push_back(pm.productId);
        } else if (lowIid.find("nemoji") != std::string::npos || lowIid.find("emote") != std::string::npos ||
                   lowPid.find("nemoji") != std::string::npos || lowPid.find("emote") != std::string::npos) {
            nemojiIds.push_back(pm.productId);
        } else if (lowIid.find("variant") != std::string::npos || lowIid.find("skin") != std::string::npos ||
                   variantIds.size() < 20) {
            variantIds.push_back(pm.productId);
        } else {
            generalIds.push_back(pm.productId);
        }
    }
    if (generalIds.empty() && !variantIds.empty()) generalIds = variantIds;
    if (nemojiIds.empty()) nemojiIds = generalIds;
    if (kartIds.empty()) kartIds = generalIds;
    if (fragmentIds.empty()) fragmentIds = variantIds.empty() ? generalIds : variantIds;

    constexpr size_t kMaxPerPartition = 20;
    auto cap = [&](std::vector<std::string>& v) { if (v.size() > kMaxPerPartition) v.resize(kMaxPerPartition); };
    cap(generalIds); cap(variantIds); cap(nemojiIds); cap(cashIds); cap(kartIds); cap(fragmentIds);

    std::vector<std::string> partJsons;
    std::set<std::string> usedPrefixes;
    int sortOrder = 1;

    auto emitForPrefix = [&](const std::string& pfx, const std::string& suffix, const std::string& title, const std::vector<std::string>& ids) {
        if (pfx.empty() || ids.empty() || !usedPrefixes.insert(pfx).second) return;
        partJsons.push_back(MakePartitionJson(pfx + suffix, title, sortOrder++, ids));
    };

    if (!prefixes.empty()) {
        for (const auto& [tab, pfx] : prefixes) {
            std::string lowPfx = pfx;
            for (char& c : lowPfx) c = (char)std::tolower((unsigned char)c);
            const std::vector<std::string>* chosen = &generalIds;
            if ((lowPfx.find("cash") != std::string::npos || lowPfx.find("nemo") != std::string::npos) && !cashIds.empty()) {
                chosen = &cashIds;
            } else if (lowPfx.find("nemoji") != std::string::npos) {
                chosen = &nemojiIds;
            } else if (lowPfx.find("variant") != std::string::npos || tab == 1) {
                chosen = &variantIds;
            } else if (lowPfx.find("kart") != std::string::npos) {
                chosen = &kartIds;
            }
            if (chosen->empty()) chosen = &generalIds;
            emitForPrefix(pfx, "ReFix_1", "Store Tab " + std::to_string(tab), *chosen);
        }
    }

    // Ensure all canonical Store partition prefixes from PartyAnimals.Service.Store are always present
    emitForPrefix("Featured_", "ReFix_1", "Featured", generalIds);
    emitForPrefix("Variant_", "ReFix_1", "Outfits", variantIds.empty() ? generalIds : variantIds);
    emitForPrefix("Nemoji_", "ReFix_1", "Nemoji", nemojiIds.empty() ? cashIds : nemojiIds);
    emitForPrefix("KartLivery_", "ReFix_1", "Kart Livery", kartIds);
    emitForPrefix("FragmentShop_", "ReFix_1", "Fragment Shop", fragmentIds);

    std::string out = "[";
    for (size_t i = 0; i < partJsons.size(); ++i) {
        if (i > 0) out += ",";
        out += partJsons[i];
    }
    return out + "]";
}

uint64_t CreatePendingCashOrder(const std::string& orderType,
                                const std::string& productId,
                                int32_t grantNemoBuck,
                                int32_t grantCurrency,
                                int32_t grantKartCoin,
                                int32_t grantMiniGameCoin,
                                const std::vector<std::pair<std::string, int32_t>>& extraItems) {
    std::lock_guard<std::mutex> lock(g_orderMutex);
    if (g_nextOrderId == 0) g_nextOrderId = (uint64_t)time(nullptr) * 1000ULL + 100ULL;
    uint64_t id = g_nextOrderId++;

    OrderRecord rec;
    rec.orderId = id;
    rec.orderType = orderType.empty() ? "Steam" : orderType;
    rec.status = "PENDING";
    rec.productId = productId;
    rec.productsJson = productId.empty() ? "{}" : ("{" + ReFixGql::JsonString(productId) + ":{\"ProductQuantity\":1}}");
    rec.itemsJson = "{}";
    rec.grantNemoBuck = grantNemoBuck;
    rec.grantCurrency = grantCurrency;
    rec.grantKartCoin = grantKartCoin;
    rec.grantMiniGameCoin = grantMiniGameCoin;
    rec.grantItems = extraItems;
    rec.isCash = true;
    g_orders[id] = rec;
    return id;
}

uint64_t CreateOrdinaryOrder(const std::vector<std::pair<std::string, int32_t>>& products,
                             std::string& outFinanceJson) {
    uint64_t id = 0;
    OrderRecord rec;
    {
        std::lock_guard<std::mutex> lock(g_orderMutex);
        if (g_nextOrderId == 0) g_nextOrderId = (uint64_t)time(nullptr) * 1000ULL + 100ULL;
        id = g_nextOrderId++;
    }

    rec.orderId = id;
    rec.orderType = "Ordinary";
    rec.status = "SUCCEEDED";
    rec.isCash = false;

    std::string pJson = "{";
    bool first = true;
    int64_t costCurrency = 0;
    int64_t costNemoBuck = 0;
    int64_t costKart = 0;
    int64_t costMiniGame = 0;

    for (const auto& [pid, qty] : products) {
        if (pid.empty() || qty <= 0) continue;
        if (!first) pJson += ",";
        first = false;
        pJson += ReFixGql::JsonString(pid) + ":{\"ProductQuantity\":" + std::to_string(qty) + "}";

        ProductMeta pm;
        if (LookupProduct(pid, pm)) {
            if (!pm.itemId.empty()) rec.grantItems.emplace_back(pm.itemId, pm.quantity * qty);
            int64_t totalPrice = (int64_t)pm.price * qty;
            // PriceType: typically 1=Currency(Cookies), 2=NemoBuck, 3=KartCoin, 4=MiniGameCoin (best-effort deduct without underflow)
            if (pm.priceType == 1) costCurrency += totalPrice;
            else if (pm.priceType == 2) costNemoBuck += totalPrice;
            else if (pm.priceType == 3) costKart += totalPrice;
            else if (pm.priceType == 4) costMiniGame += totalPrice;
        } else {
            rec.grantItems.emplace_back(pid, qty);
        }
    }
    rec.productsJson = pJson + "}";

    {
        std::lock_guard<std::mutex> lock(g_stateMutex);
        LoadLocked();
        g_currency = (std::max<int64_t>)(0, g_currency - costCurrency);
        g_nemoBuck = (std::max<int64_t>)(0, g_nemoBuck - costNemoBuck);
        g_kartCoin = (std::max<int64_t>)(0, g_kartCoin - costKart);
        g_miniGameCoin = (std::max<int64_t>)(0, g_miniGameCoin - costMiniGame);
        for (const auto& [itemId, qty] : rec.grantItems) {
            AddItemLocked(itemId, qty);
        }
        rec.granted = true;
        SaveMetaLocked();
        SaveOwnItemsLocked();
        outFinanceJson = FinanceJsonLocked();
    }

    std::lock_guard<std::mutex> lock(g_orderMutex);
    g_orders[id] = rec;
    return id;
}

bool ConfirmOrder(uint64_t orderId, std::string& outTransId) {
    std::lock_guard<std::mutex> lock(g_orderMutex);
    auto it = g_orders.find(orderId);
    if (it == g_orders.end()) return false;
    GrantOrderInternalLocked(it->second);
    outTransId = "refix_tx_" + std::to_string(orderId);
    return true;
}

bool CancelOrder(uint64_t orderId) {
    std::lock_guard<std::mutex> lock(g_orderMutex);
    auto it = g_orders.find(orderId);
    if (it == g_orders.end()) return false;
    if (!it->second.granted) it->second.status = "FAILED";
    return true;
}

bool GetOrder(uint64_t orderId, OrderRecord& out) {
    std::lock_guard<std::mutex> lock(g_orderMutex);
    auto it = g_orders.find(orderId);
    if (it == g_orders.end()) return false;
    out = it->second;
    return true;
}

} // namespace pa::state
