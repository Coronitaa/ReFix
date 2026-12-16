#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "pa_state.h"
#include "pa_mod_context.h"
#include "refix_gql.h"
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <deque>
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

struct GachaItemMeta {
    std::string itemSn;
    std::string itemId;
    std::string gachaId;
    int32_t qty = 1;
    int32_t refundAmount = 100;
};

struct OwnItemEntry {
    int32_t quantity = 1;
    int64_t ownTime = 0;
};

struct EquippedHeroEntry {
    std::string selectedOcc;
    std::map<std::string, std::string> selectedVarByOcc;
    std::map<std::string, std::set<std::string>> varsByOcc;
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
struct KartBodyDefaults {
    std::string seriesId;
    std::vector<std::string> compIds;
};

std::map<std::string, OwnItemEntry> g_ownItems;
std::map<std::string, std::string> g_varToOcc;
std::map<std::string, std::string> g_occToHero;
std::map<std::string, KartBodyDefaults> g_kartBodyDefaults;
std::set<std::string> g_knownKartBodies;
std::set<std::string> g_knownKartComps;
std::string g_pickedResearchBody;
std::map<std::string, std::string> g_pickedResearchComp;
std::map<std::string, int32_t> g_kartBodyResearchRP;
int32_t g_kartPassLevel = 1;
int32_t g_kartPassExp = 0;
bool g_kartPassPaid = false;
int64_t g_kartPassVersion = 1;
std::set<int32_t> g_kartPassFreeClaimed;
std::set<int32_t> g_kartPassPaidClaimed;
std::atomic<int64_t> g_kartInventoryVersion{ 1 };
std::atomic<int64_t> g_kartResearchVersion{ 1 };

struct KartLevelRewardMeta {
    std::string itemId;
    int32_t qty = 1;
};
struct KartLevelEntryMeta {
    int32_t level = 1;
    int32_t exp = 0;
    std::vector<KartLevelRewardMeta> freeRewards;
    std::vector<KartLevelRewardMeta> paidRewards;
};

// Live runtime catalog from IL2CPP ConfigDataManager & Shop
std::mutex g_catalogMutex;
std::atomic<bool> g_catalogReady{ false };
std::atomic<bool> g_shopPrefixesReady{ false };
std::atomic<bool> g_defaultsSeeded{ false };
std::atomic<bool> g_kartDefaultsSynced{ false };
std::atomic<bool> g_kartLevelsSynced{ false };
std::atomic<bool> g_locValidated{ false };
std::atomic<DWORD> g_lastCatalogSyncMs{ 0 };
std::map<int32_t, KartLevelEntryMeta> g_kartLevelEntries;
std::map<int32_t, std::string> g_tabPrefixes;
std::vector<ProductMeta> g_productList;
std::map<std::string, ProductMeta> g_productById;
std::vector<HeroSeed> g_heroes;
std::set<std::string> g_defaultItemIds;
std::map<std::string, std::vector<GachaItemMeta>> g_gachaPools;
std::map<std::string, std::pair<std::string, int32_t>> g_gachaExpectation;
std::atomic<int64_t> g_lastFinanceTs{ 0 };

int64_t NextMonotonicTs() {
    int64_t nowSec = (int64_t)time(nullptr);
    int64_t prev = g_lastFinanceTs.load();
    int64_t next = (nowSec > prev) ? nowSec : (prev + 1);
    while (!g_lastFinanceTs.compare_exchange_weak(prev, next)) {
        next = (nowSec > prev) ? nowSec : (prev + 1);
    }
    return next;
}

std::string ReadIl2cppString(void* strObj);
std::string ReadStringPropOrField(void* obj, const char* getter, const char* fieldName);

// Transaction ledger & main-thread dispatch queues
std::mutex g_orderMutex;
uint64_t g_nextOrderId = 0;
std::map<uint64_t, OrderRecord> g_orders;
std::mutex g_queueMutex;
std::deque<std::pair<uint64_t, bool>> g_steamAuthQueue;
std::deque<uint64_t> g_wsPurchaseQueue;

// Time-sliced runtime catalog scan state (main thread only)
std::vector<void*> g_stagedProdObjs;
std::vector<ProductMeta> g_stagedProducts;
std::map<std::string, ProductMeta> g_stagedProductById;
size_t g_stagedProdCursor = 0;
bool g_stagedProdCollected = false;
constexpr size_t kCatalogProductsPerTick = 80;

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

std::string SerializeOwnKartItemsLocked(bool bodies) {
    std::string out = "{";
    bool first = true;
    for (const auto& [itemId, entry] : g_ownItems) {
        if (itemId.empty() || entry.quantity <= 0) continue;
        bool isBody = g_knownKartBodies.count(itemId) != 0 || (itemId.rfind("KB", 0) == 0);
        bool isComp = !isBody && (g_knownKartComps.count(itemId) != 0 ||
                                  itemId.rfind("KL", 0) == 0 || itemId.rfind("KW", 0) == 0 ||
                                  itemId.rfind("KE", 0) == 0 || itemId.rfind("KR", 0) == 0 ||
                                  itemId.rfind("KN", 0) == 0);
        if (bodies ? !isBody : !isComp) continue;
        if (!first) out += ",";
        first = false;
        out += ReFixGql::JsonString(itemId) + ":{\"OwnTime\":" + std::to_string(entry.ownTime) + "}";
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

static std::string JoinIntSetCsv(const std::set<int32_t>& s) {
    std::string out;
    for (int32_t v : s) {
        if (!out.empty()) out += ',';
        out += std::to_string(v);
    }
    return out;
}

static std::set<int32_t> ParseIntSetCsv(const char* raw) {
    std::set<int32_t> out;
    if (!raw || !raw[0]) return out;
    const char* p = raw;
    while (*p) {
        while (*p && !std::isdigit((unsigned char)*p) && *p != '-') ++p;
        if (!*p) break;
        int32_t v = (int32_t)strtol(p, const_cast<char**>(&p), 10);
        if (v > 0) out.insert(v);
    }
    return out;
}

static std::string SerializeClaimedRewardsJsonMap(const std::set<int32_t>& s) {
    std::string out = "{";
    bool first = true;
    for (int32_t lvl : s) {
        if (!first) out += ',';
        first = false;
        out += "\"" + std::to_string(lvl) + "\":1";
    }
    return out + "}";
}

static std::string SerializeStringMapCsv(const std::map<std::string, std::string>& m) {
    std::string out;
    for (const auto& [k, v] : m) {
        if (k.empty() || v.empty()) continue;
        if (!out.empty()) out += ';';
        out += k + '=' + v;
    }
    return out;
}

static std::map<std::string, std::string> ParseStringMapCsv(const char* raw) {
    std::map<std::string, std::string> out;
    if (!raw || !raw[0]) return out;
    std::string s(raw);
    size_t pos = 0;
    while (pos < s.size()) {
        size_t semi = s.find(';', pos);
        std::string entry = (semi == std::string::npos) ? s.substr(pos) : s.substr(pos, semi - pos);
        size_t eq = entry.find('=');
        if (eq != std::string::npos && eq > 0 && eq + 1 < entry.size()) {
            out[entry.substr(0, eq)] = entry.substr(eq + 1);
        }
        if (semi == std::string::npos) break;
        pos = semi + 1;
    }
    return out;
}

static std::string SerializeIntMapCsv(const std::map<std::string, int32_t>& m) {
    std::string out;
    for (const auto& [k, v] : m) {
        if (k.empty() || v <= 0) continue;
        if (!out.empty()) out += ';';
        out += k + '=' + std::to_string(v);
    }
    return out;
}

static std::map<std::string, int32_t> ParseIntMapCsv(const char* raw) {
    std::map<std::string, int32_t> out;
    for (const auto& [k, v] : ParseStringMapCsv(raw)) {
        int32_t n = atoi(v.c_str());
        if (n > 0) out[k] = n;
    }
    return out;
}

static int32_t TotalGeneralRpLocked() {
    int64_t total = 0;
    for (const auto& [id, e] : g_ownItems) {
        if (id.rfind("CU0003@", 0) == 0 && e.quantity > 0) {
            total += e.quantity;
        }
    }
    return (total > INT32_MAX) ? INT32_MAX : static_cast<int32_t>(total);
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
    WritePrivateProfileStringA("Kart", "PickedResearchBody", g_pickedResearchBody.c_str(), ini.c_str());
    WritePrivateProfileStringA("Kart", "PickedResearchComp", SerializeStringMapCsv(g_pickedResearchComp).c_str(), ini.c_str());
    WritePrivateProfileStringA("Kart", "BodyResearchRP", SerializeIntMapCsv(g_kartBodyResearchRP).c_str(), ini.c_str());
    WritePrivateProfileStringA("KartPass", "Level", std::to_string(g_kartPassLevel).c_str(), ini.c_str());
    WritePrivateProfileStringA("KartPass", "Exp", std::to_string(g_kartPassExp).c_str(), ini.c_str());
    WritePrivateProfileStringA("KartPass", "HasPaidTicket", g_kartPassPaid ? "1" : "0", ini.c_str());
    WritePrivateProfileStringA("KartPass", "FreeClaimed", JoinIntSetCsv(g_kartPassFreeClaimed).c_str(), ini.c_str());
    WritePrivateProfileStringA("KartPass", "PaidClaimed", JoinIntSetCsv(g_kartPassPaidClaimed).c_str(), ini.c_str());
    WritePrivateProfileStringA("KartPass", "Version", std::to_string(g_kartPassVersion).c_str(), ini.c_str());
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
    GetPrivateProfileStringA("Kart", "PickedResearchBody", "", buf, sizeof(buf), ini.c_str());
    g_pickedResearchBody = buf;
    char rcBuf[4096] = {};
    GetPrivateProfileStringA("Kart", "PickedResearchComp", "", rcBuf, sizeof(rcBuf), ini.c_str());
    g_pickedResearchComp = ParseStringMapCsv(rcBuf);
    rcBuf[0] = '\0';
    GetPrivateProfileStringA("Kart", "BodyResearchRP", "", rcBuf, sizeof(rcBuf), ini.c_str());
    g_kartBodyResearchRP = ParseIntMapCsv(rcBuf);
    g_kartPassLevel = (std::max<int32_t>)(1, (int32_t)readInt64("KartPass", "Level", 1));
    g_kartPassExp = (std::max<int32_t>)(0, (int32_t)readInt64("KartPass", "Exp", 0));
    g_kartPassPaid = readInt64("KartPass", "HasPaidTicket", 0) != 0;
    g_kartPassVersion = (std::max<int64_t>)(1, readInt64("KartPass", "Version", 1));
    char kpBuf[2048] = {};
    GetPrivateProfileStringA("KartPass", "FreeClaimed", "", kpBuf, sizeof(kpBuf), ini.c_str());
    g_kartPassFreeClaimed = ParseIntSetCsv(kpBuf);
    kpBuf[0] = '\0';
    GetPrivateProfileStringA("KartPass", "PaidClaimed", "", kpBuf, sizeof(kpBuf), ini.c_str());
    g_kartPassPaidClaimed = ParseIntSetCsv(kpBuf);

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

void GrantSingleItemLocked(const std::string& itemId, int32_t qty, int64_t ownTime) {
    auto it = g_ownItems.find(itemId);
    if (it != g_ownItems.end()) {
        it->second.quantity += qty;
    } else {
        g_ownItems[itemId] = { qty, ownTime };
    }
}

void EnsureItemParentsLocked(const std::string& itemId, int64_t ownTime, size_t* outAdded) {
    std::string occId;
    auto vo = g_varToOcc.find(itemId);
    if (vo != g_varToOcc.end() && !vo->second.empty()) {
        occId = vo->second;
        if (g_ownItems.find(occId) == g_ownItems.end()) {
            g_ownItems[occId] = { 1, ownTime };
            if (outAdded) ++(*outAdded);
        }
    } else if (g_occToHero.find(itemId) != g_occToHero.end()) {
        occId = itemId;
    }
    if (!occId.empty()) {
        auto oh = g_occToHero.find(occId);
        if (oh != g_occToHero.end() && !oh->second.empty() && g_ownItems.find(oh->second) == g_ownItems.end()) {
            g_ownItems[oh->second] = { 1, ownTime };
            if (outAdded) ++(*outAdded);
        }
    }
    auto kd = g_kartBodyDefaults.find(itemId);
    if (kd != g_kartBodyDefaults.end()) {
        const auto& info = kd->second;
        if (!info.seriesId.empty() && g_ownItems.find(info.seriesId) == g_ownItems.end()) {
            g_ownItems[info.seriesId] = { 1, ownTime };
            if (outAdded) ++(*outAdded);
        }
        for (const auto& compId : info.compIds) {
            if (!compId.empty() && g_ownItems.find(compId) == g_ownItems.end()) {
                g_ownItems[compId] = { 1, ownTime };
                if (outAdded) ++(*outAdded);
            }
        }
    }
}

void AddItemLocked(const std::string& itemId, int32_t qty) {
    if (itemId.empty() || qty <= 0) return;
    int64_t nowSec = (int64_t)time(nullptr);
    GrantSingleItemLocked(itemId, qty, nowSec);
    // InventoryManager.FillCostumeSet drops any Variant/Occupation whose parent Occupation/Hero is absent from ownItems.
    EnsureItemParentsLocked(itemId, nowSec, nullptr);
}

std::string FinanceJsonLocked() {
    int64_t ts = NextMonotonicTs();
    return "{\"currency\":" + std::to_string(g_currency) +
           ",\"nemoBuck\":" + std::to_string(g_nemoBuck) +
           ",\"kartCoin\":" + std::to_string(g_kartCoin) +
           ",\"miniGameCoin\":" + std::to_string(g_miniGameCoin) +
           ",\"timestamp\":" + std::to_string(ts) + "}";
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

int InferCardSizeFromProduct(const ProductMeta& pm) {
    const std::string& tid = pm.thumbnailId;
    if (tid.find("Size5x2") != std::string::npos || tid.find("Size5x1") != std::string::npos) return 5;
    if (tid.find("Size4x2") != std::string::npos || tid.find("Size4x1") != std::string::npos) return 4;
    if (tid.find("Size3x2") != std::string::npos || tid.find("Size3x1") != std::string::npos) return 3;
    if (tid.find("Size2x2") != std::string::npos) return 2;
    if (tid.find("Size2x1") != std::string::npos) return 6;
    if (tid.find("Size1x2") != std::string::npos) return 1;
    if (pm.itemType == 13 && !tid.empty()) return 2; // Banner bundle fallback: 2x2
    return 0; // Size1x1
}

void CardDimensionsForSize(int cardSize, int& outCols, int& outRows) {
    switch (cardSize) {
    case 1: outCols = 1; outRows = 2; break;
    case 2: outCols = 2; outRows = 2; break;
    case 3: outCols = 3; outRows = 2; break;
    case 4: outCols = 4; outRows = 2; break;
    case 5: outCols = 5; outRows = 2; break;
    case 6: outCols = 2; outRows = 1; break;
    default: outCols = 1; outRows = 1; break;
    }
}

struct ShopCardEntry {
    std::string productId;
    int cardSize = 0;
};

std::string MakePartitionJson(const std::string& partitionId,
                              const std::string& name,
                              const std::string& localizeName,
                              int sortingOrder,
                              const std::vector<ShopCardEntry>& entries,
                              bool isHidden = false,
                              int32_t roundTimeSec = 0) {
    int64_t endSec = 1893456000LL; // 2030-01-01
    bool showRoundTime = (roundTimeSec > 0);

    std::string pList = "[[";
    std::string aList = "[[";
    int group = 0;
    bool grid[kGroupRows][kGridColumns] = {};

    auto resetGrid = [&]() {
        for (int r = 0; r < kGroupRows; ++r) {
            for (int c = 0; c < kGridColumns; ++c) grid[r][c] = false;
        }
    };
    auto fitsAt = [&](int r, int c, int w, int h) -> bool {
        if (r + h > kGroupRows || c + w > kGridColumns) return false;
        for (int dr = 0; dr < h; ++dr) {
            for (int dc = 0; dc < w; ++dc) {
                if (grid[r + dr][c + dc]) return false;
            }
        }
        return true;
    };
    auto occupyAt = [&](int r, int c, int w, int h) {
        for (int dr = 0; dr < h; ++dr) {
            for (int dc = 0; dc < w; ++dc) grid[r + dr][c + dc] = true;
        }
    };

    for (size_t i = 0; i < entries.size(); ++i) {
        int size = entries[i].cardSize;
        int w = 1, h = 1;
        CardDimensionsForSize(size, w, h);

        int placedRow = -1, placedCol = -1;
        for (int pass = 0; pass < 2 && placedRow < 0; ++pass) {
            for (int r = 0; r < kGroupRows && placedRow < 0; ++r) {
                for (int c = 0; c < kGridColumns; ++c) {
                    if (fitsAt(r, c, w, h)) {
                        placedRow = r;
                        placedCol = c;
                        break;
                    }
                }
            }
            if (placedRow < 0) {
                ++group;
                resetGrid();
            }
        }
        if (placedRow < 0) {
            placedRow = 0;
            placedCol = 0;
            size = 0;
            w = 1;
            h = 1;
        }
        occupyAt(placedRow, placedCol, w, h);

        if (i > 0) {
            pList += ",";
            aList += ",";
        }
        pList += ReFixGql::JsonString(entries[i].productId);
        aList += "\"" + std::to_string(group) + "|" + std::to_string(placedRow) + "|" +
                 std::to_string(placedCol) + "|" + std::to_string(size) + "\"";
    }
    pList += "]]";
    aList += "]]";

    return "{\"partitionId\":" + ReFixGql::JsonString(partitionId) +
           ",\"roundStartTime\":0"
           ",\"roundEndTime\":" + std::to_string(endSec) +
           ",\"roundTime\":" + std::to_string(roundTimeSec) +
           ",\"showRoundTime\":" + std::string(showRoundTime ? "true" : "false") +
           ",\"isHidden\":" + std::string(isHidden ? "true" : "false") +
           ",\"name\":" + ReFixGql::JsonString(name) +
           ",\"sortingOrder\":" + std::to_string(sortingOrder) +
           ",\"productList\":" + pList +
           ",\"layoutAxisList\":" + aList +
           ",\"featuredList\":[],\"daysAheadToShowRoundEndTime\":0,\"localizeName\":" +
           ReFixGql::JsonString(localizeName) + "}";
}

bool GrantOrderInternalLocked(OrderRecord& rec) {
    if (rec.granted) return false;
    rec.granted = true;
    rec.status = "SUCCEEDED";
    {
        std::lock_guard<std::mutex> lock(g_stateMutex);
        LoadLocked();
        if (rec.totalCost > 0) {
            if (rec.priceType == 0) g_currency = (std::max<int64_t>)(0, g_currency - rec.totalCost);
            else if (rec.priceType == 1) g_nemoBuck = (std::max<int64_t>)(0, g_nemoBuck - rec.totalCost);
            else if (rec.priceType == 4) g_kartCoin = (std::max<int64_t>)(0, g_kartCoin - rec.totalCost);
            else if (rec.priceType == 5) g_miniGameCoin = (std::max<int64_t>)(0, g_miniGameCoin - rec.totalCost);
        }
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

std::string TranslateI2Term(const std::string& term) {
    auto* rt = Il2cpp();
    if (!rt || term.empty()) return {};
    static void* s_mGetTrans = nullptr;
    static bool s_resolved = false;
    if (!s_resolved) {
        s_resolved = true;
        if (void* kLoc = rt->FindClass("I2.Loc", "LocalizationManager")) {
            s_mGetTrans = rt->FindMethod(kLoc, "GetTranslation", 7);
        }
    }
    if (!s_mGetTrans) return {};
    bool fix = true, ignRtl = true, appParam = false;
    int maxSec = 0;
    void* tArgs[7] = { rt->NewString(term.c_str()), &fix, &maxSec, &ignRtl, &appParam, nullptr, nullptr };
    void* tExc = nullptr;
    void* tRes = tArgs[0] ? rt->InvokeMethod(s_mGetTrans, nullptr, tArgs, &tExc) : nullptr;
    return (!tExc && tRes) ? ReadIl2cppString(tRes) : std::string();
}

void ValidateCatalogLocalizationOnMainThread(void* cfgMgr) {
    if (g_locValidated.load()) return;
    static DWORD s_lastCheckMs = 0;
    DWORD now = GetTickCount();
    if (now - s_lastCheckMs < 500) return;
    s_lastCheckMs = now;

    // Wait until I2Languages AssetBundle has populated LocalizationManager terms.
    if (TranslateI2Term("Shop/Category/Featured").empty()) return;

    auto* rt = Il2cpp();
    void* mDispTerm = nullptr;
    if (rt) {
        if (void* kLocInv = rt->FindClass("HeoUi", "Loc+Inventory")) {
            mDispTerm = rt->FindMethod(kLocInv, "GetDisplayNameTerm", 2);
        }
    }
    std::vector<ProductMeta> copy;
    {
        std::lock_guard<std::mutex> lock(g_catalogMutex);
        copy = g_productList;
    }
    int validCount = 0;
    for (auto& pm : copy) {
        if (pm.itemId.empty()) continue;
        std::string term = "Inventory/zItem_" + pm.itemId + "_DisplayName";
        if (rt && mDispTerm) {
            void* dArgs[2] = { rt->NewString(pm.itemId.c_str()), nullptr };
            void* dExc = nullptr;
            void* dRes = dArgs[0] ? rt->InvokeMethod(mDispTerm, nullptr, dArgs, &dExc) : nullptr;
            if (!dExc && dRes) {
                std::string customTerm = ReadIl2cppString(dRes);
                if (!customTerm.empty()) term = customTerm;
            }
        }
        auto hasItemI2Term = [](const std::string& itemId) -> bool {
            if (itemId.empty()) return false;
            if (!TranslateI2Term("Inventory/zItem_" + itemId + "_DisplayName").empty()) return true;
            size_t atPos = itemId.find('@');
            if (atPos != std::string::npos) {
                std::string baseTerm = "Inventory/zItem_" + itemId.substr(0, atPos) + "_DisplayName";
                if (!TranslateI2Term(baseTerm).empty()) return true;
            }
            return false;
        };
        pm.hasValidName = !TranslateI2Term(term).empty() || hasItemI2Term(pm.itemId);
        if (pm.hasValidName) ++validCount;
    }
    {
        std::lock_guard<std::mutex> lock(g_catalogMutex);
        g_productList = std::move(copy);
        for (const auto& pm : g_productList) {
            g_productById[pm.productId] = pm;
        }
        g_locValidated.store(true);
    }
    PaLog("[PA-State] Validated catalog localization: %d/%zu localized", validCount, g_productList.size());
}

void SyncKartDefaultsOnMainThread() {
    if (g_kartDefaultsSynced.load()) return;
    auto* rt = Il2cpp();
    if (!rt) return;

    void* kMgr = AutoSingleton("Recreate.Service.Kart", "KartServiceConfigManager");
    if (!kMgr) return;
    bool readDone = false;
    if (!rt->CallBoolGetter(kMgr, "get_isReadDone", &readDone) || !readDone) return;

    std::map<std::string, KartBodyDefaults> defaultsMap;
    std::set<std::string> bodies;
    std::set<std::string> comps;

    if (void* bodyCol = rt->CallObjectGetter(kMgr, "GetAllKartBodyConfig")) {
        IterateEnumerable(bodyCol, [&](void* kb) {
            std::string bodyId = ReadStringPropOrField(kb, "get_itemId", "itemId");
            if (bodyId.empty()) return;
            bodies.insert(bodyId);
            KartBodyDefaults def;
            if (void* ser = rt->CallObjectGetter(kb, "get_seriesConfig")) {
                def.seriesId = ReadStringPropOrField(ser, "get_itemId", "itemId");
            }
            static const char* kDefGetters[] = {
                "get_defaultEngineConfig", "get_defaultLiveryConfig",
                "get_defaultNitroConfig", "get_defaultSteerConfig", "get_defaultWheelConfig"
            };
            for (const char* g : kDefGetters) {
                if (void* c = rt->CallObjectGetter(kb, g)) {
                    std::string cid = ReadStringPropOrField(c, "get_itemId", "itemId");
                    if (!cid.empty()) {
                        def.compIds.push_back(cid);
                        comps.insert(cid);
                    }
                }
            }
            defaultsMap[bodyId] = std::move(def);
        });
    }

    static const char* kCompColGetters[] = {
        "GetAllKartEngineConfig", "GetAllKartLiveryConfig",
        "GetAllKartNitroConfig", "GetAllKartSteerConfig", "GetAllKartWheelConfig"
    };
    for (const char* getter : kCompColGetters) {
        if (void* col = rt->CallObjectGetter(kMgr, getter)) {
            IterateEnumerable(col, [&](void* c) {
                std::string cid = ReadStringPropOrField(c, "get_itemId", "itemId");
                if (!cid.empty()) comps.insert(cid);
            });
        }
    }

    if (defaultsMap.empty() && comps.empty()) return;

    size_t backfilled = 0;
    {
        std::lock_guard<std::mutex> lock(g_stateMutex);
        LoadLocked();
        g_kartBodyDefaults = std::move(defaultsMap);
        g_knownKartBodies = std::move(bodies);
        g_knownKartComps = std::move(comps);
        std::vector<std::string> ownedBodies;
        for (const auto& [iid, _] : g_ownItems) {
            if (g_kartBodyDefaults.find(iid) != g_kartBodyDefaults.end()) {
                ownedBodies.push_back(iid);
            }
        }
        int64_t nowSec = (int64_t)time(nullptr);
        for (const auto& bid : ownedBodies) {
            EnsureItemParentsLocked(bid, nowSec, &backfilled);
        }
        if (backfilled > 0) SaveOwnItemsLocked();
    }
    g_kartDefaultsSynced.store(true);
    PaLog("[PA-State] Synced KartServiceConfigManager: %zu bodies, %zu comps (backfilled %zu Tier-1 item(s))",
          g_knownKartBodies.size(), g_knownKartComps.size(), backfilled);
}

void SyncKartLevelConfigOnMainThread() {
    if (g_kartLevelsSynced.load()) return;
    auto* rt = Il2cpp();
    if (!rt) return;

    void* kLevelCfg = rt->FindClass("Recreate.Service.Kart", "KartLevelConfig");
    if (!kLevelCfg) return;
    void* mGet = rt->FindMethod(kLevelCfg, "get_singleton", 0);
    void* exc = nullptr;
    void* cfgObj = mGet ? rt->InvokeMethod(mGet, nullptr, nullptr, &exc) : nullptr;
    if (exc || !cfgObj) return;

    void* entriesCol = rt->CallObjectGetter(cfgObj, "get_entryList");
    if (!entriesCol) return;

    std::map<int32_t, KartLevelEntryMeta> parsed;
    auto readRewards = [&](void* rewardCol, std::vector<KartLevelRewardMeta>& dst) {
        if (!rewardCol) return;
        IterateEnumerable(rewardCol, [&](void* rw) {
            std::string iid = ReadStringPropOrField(rw, "get_itemId", "m_ItemId");
            if (iid.empty()) return;
            int32_t qty = ReadIntPropOrField(rw, "get_qty", "m_Qty", 1);
            if (qty <= 0) qty = 1;
            dst.push_back({ std::move(iid), qty });
        });
    };

    IterateEnumerable(entriesCol, [&](void* entry) {
        int32_t lvl = ReadIntPropOrField(entry, "get_level", "m_Level", 0);
        if (lvl <= 0) return;
        KartLevelEntryMeta meta;
        meta.level = lvl;
        meta.exp = ReadIntPropOrField(entry, "get_exp", "m_Exp", 0);
        readRewards(rt->CallObjectGetter(entry, "get_freeRewardList"), meta.freeRewards);
        readRewards(rt->CallObjectGetter(entry, "get_paidRewardList"), meta.paidRewards);
        parsed[lvl] = std::move(meta);
    });

    if (parsed.empty()) return;
    {
        std::lock_guard<std::mutex> lock(g_catalogMutex);
        g_kartLevelEntries = std::move(parsed);
    }
    g_kartLevelsSynced.store(true);
    PaLog("[PA-State] Synced KartLevelConfig: %zu level entry(s)", g_kartLevelEntries.size());
}

void SyncRuntimeCatalogOnMainThread() {
    if (g_catalogReady.load() && g_defaultsSeeded.load() && g_shopPrefixesReady.load() &&
        g_locValidated.load() && g_kartDefaultsSynced.load() && g_kartLevelsSynced.load()) {
        return;
    }

    auto* rt = Il2cpp();
    if (!rt || !rt->IsAvailable()) return;

    DWORD now = GetTickCount();
    if (!g_shopPrefixesReady.load()) {
        static DWORD s_lastShopCheckMs = 0;
        if (now - s_lastShopCheckMs >= 1000) {
            s_lastShopCheckMs = now;
            if (rt->FindClass("", "Shop")) {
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
        }
    }

    if (g_catalogReady.load() && g_defaultsSeeded.load()) {
        SyncKartDefaultsOnMainThread();
        SyncKartLevelConfigOnMainThread();
        ValidateCatalogLocalizationOnMainThread(GetConfigDataManagerInstance());
        return;
    }

    void* cfgMgr = GetConfigDataManagerInstance();
    if (!cfgMgr) return;
    bool readDone = true;
    if (rt->CallBoolGetter(cfgMgr, "get_isReadDone", &readDone) && !readDone) return;
    static bool s_loggedCfgFound = false;
    if (!s_loggedCfgFound) {
        s_loggedCfgFound = true;
        PaLog("[PA-State] ConfigDataManager ready (%p)", cfgMgr);
    }

    void* kCfgMgr = rt->GetObjectClass(cfgMgr);
    void* mGetItemBy = kCfgMgr ? rt->FindMethod(kCfgMgr, "GetItemBy", 1) : nullptr;
    void* mGetBundleBy = kCfgMgr ? rt->FindMethod(kCfgMgr, "GetItemBundleBy", 1) : nullptr;
    void* mGetAcqBy = kCfgMgr ? rt->FindMethod(kCfgMgr, "GetItemAcquisitionSourceBy", 1) : nullptr;
    void* mIsKartType = nullptr;
    if (void* kItemCls = rt->FindClass("ConfigData", "Item")) {
        mIsKartType = rt->FindMethod(kItemCls, "IsKartItemType", 1);
    }

    if (!g_stagedProdCollected) {
        g_stagedProdObjs.clear();
        g_stagedProducts.clear();
        g_stagedProductById.clear();
        g_stagedProdCursor = 0;
        if (void* prodCol = rt->CallObjectGetter(cfgMgr, "GetAllProduct")) {
            IterateEnumerable(prodCol, [&](void* item) {
                g_stagedProdObjs.push_back(item);
            });
            g_stagedProducts.reserve(g_stagedProdObjs.size());
        }
        g_stagedProdCollected = true;
        return; // spread work so the initial frame remains light
    }

    if (g_stagedProdCursor < g_stagedProdObjs.size()) {
        size_t endIdx = (std::min)(g_stagedProdObjs.size(), g_stagedProdCursor + kCatalogProductsPerTick);
        for (; g_stagedProdCursor < endIdx; ++g_stagedProdCursor) {
            void* item = g_stagedProdObjs[g_stagedProdCursor];
            ProductMeta pm;
            pm.productId = ReadStringPropOrField(item, "get_productId", "productId");
            if (pm.productId.empty()) continue;
            pm.itemId = ReadStringPropOrField(item, "get_itemId", "itemId");
            pm.priceType = ReadIntPropOrField(item, "get_priceType", "priceType", 0);
            int32_t disc = ReadIntPropOrField(item, "get_discountPrice", "discountPrice", 0);
            int32_t basePrice = ReadIntPropOrField(item, "get_price", "price", 0);
            pm.price = disc > 0 ? disc : basePrice;
            pm.quantity = ReadIntPropOrField(item, "get_quantity", "quantity", 1);
            if (pm.quantity <= 0) pm.quantity = 1;
            pm.purchasable = ReadBoolPropOrField(item, "get_purchasable", "purchasable", true);
            pm.presentable = ReadBoolPropOrField(item, "get_presentable", "presentable", true);
            pm.thumbnailId = ReadStringPropOrField(item, "get_thumbnailId", "thumbnailId");
            pm.thumbnailSize = ReadStringPropOrField(item, "get_thumbnailSize", "thumbnailSize");
            pm.recommendThumbnailId = ReadStringPropOrField(item, "get_recommendThumbnailId", "recommendThumbnailId");
            pm.ribbonContentId = ReadStringPropOrField(item, "get_ribbonContentId", "ribbonContentId");
            pm.thumbnailType = ReadIntPropOrField(item, "GetThumbnailType", nullptr, 0);

            if (mGetItemBy && !pm.itemId.empty()) {
                void* arg = rt->NewString(pm.itemId.c_str());
                void* exc = nullptr;
                void* itemObj = arg ? rt->InvokeMethod(mGetItemBy, cfgMgr, &arg, &exc) : nullptr;
                if (!exc && itemObj) {
                    int32_t it = 0;
                    if (!rt->CallInt32Getter(itemObj, "GetItemType", &it)) {
                        it = ReadIntPropOrField(itemObj, "get_itemType", "itemType", 0);
                    }
                    pm.itemType = it;
                    pm.hideIfNotOwned = ReadBoolPropOrField(itemObj, "get_hideIfNotOwned", "hideIfNotOwned", false);
                    pm.rarity = ReadIntPropOrField(itemObj, "GetRarity", nullptr, 0);
                    pm.iconGroup = ReadStringPropOrField(itemObj, "get_iconAssetGroupName", nullptr);
                    pm.iconAsset = ReadStringPropOrField(itemObj, "get_iconAssetName", nullptr);
                    if (mIsKartType) {
                        void* kArg = &it;
                        void* kExc = nullptr;
                        void* kRet = rt->InvokeMethod(mIsKartType, nullptr, &kArg, &kExc);
                        if (!kExc && kRet) pm.isKart = UnboxBool(kRet);
                    }
                    if (mGetAcqBy) {
                        void* aArg = rt->NewString(pm.itemId.c_str());
                        void* aExc = nullptr;
                        void* acqObj = aArg ? rt->InvokeMethod(mGetAcqBy, cfgMgr, &aArg, &aExc) : nullptr;
                        if (!aExc && acqObj) {
                            pm.acquisitionType = ReadIntPropOrField(acqObj, "get_acquisitionType", "acquisitionType", -1);
                        }
                    }
                } else {
                    // Item missing from ConfigData: ShopUiBase treats null itemConf as invalid.
                    pm.isKart = true;
                }
            }
            g_stagedProducts.push_back(pm);
            g_stagedProductById[pm.productId] = pm;
        }
        return;
    }

    // Resolve bundle child products, gacha pools, and defaults cleanly after staged slice finishes
    if (mGetBundleBy) {
        for (auto& pm : g_stagedProducts) {
            if (pm.itemType != 13 || pm.itemId.empty()) continue;
            void* arg = rt->NewString(pm.itemId.c_str());
            void* exc = nullptr;
            void* bundleObj = arg ? rt->InvokeMethod(mGetBundleBy, cfgMgr, &arg, &exc) : nullptr;
            if (exc || !bundleObj) continue;
            void* childList = rt->CallObjectGetter(bundleObj, "get_productList");
            if (!childList) continue;
            bool allValid = true;
            bool hasOutfit = false;
            bool hasEmote = false;
            bool hasNemoji = false;
            bool hasKart = false;
            IterateEnumerable(childList, [&](void* strObj) {
                std::string childPid = ReadIl2cppString(strObj);
                auto it = g_stagedProductById.find(childPid);
                if (it == g_stagedProductById.end() || it->second.itemId.empty()) {
                    allValid = false;
                } else {
                    int32_t ct = it->second.itemType;
                    if (ct == 7) hasOutfit = true;
                    if (ct == 8) hasEmote = true;
                    if (ct == 3) hasNemoji = true;
                    if (ct == 18 || (ct >= 33 && ct <= 37)) hasKart = true;
                    pm.bundleItems.emplace_back(it->second.itemId, it->second.quantity);
                }
            });
            pm.bundleValid = allValid && !pm.bundleItems.empty();
            pm.bundleHasOutfit = hasOutfit;
            pm.bundleHasEmote = hasEmote;
            pm.bundleHasNemoji = hasNemoji;
            pm.bundleHasKart = hasKart;
            g_stagedProductById[pm.productId] = pm;
        }
    }

    std::map<std::string, std::vector<GachaItemMeta>> gachaPools;
    if (void* gachaCol = rt->CallObjectGetter(cfgMgr, "GetAllGachaItem")) {
        IterateEnumerable(gachaCol, [&](void* gi) {
            GachaItemMeta gm;
            gm.itemSn = ReadStringPropOrField(gi, "get_itemSn", "itemSn");
            gm.itemId = ReadStringPropOrField(gi, "get_itemId", "itemId");
            gm.gachaId = ReadStringPropOrField(gi, "get_belongedGachaId", "belongedGachaId");
            gm.qty = ReadIntPropOrField(gi, "get_itemQuantity", "itemQuantity", 1);
            if (gm.qty <= 0) gm.qty = 1;
            gm.refundAmount = ReadIntPropOrField(gi, "get_itemRefundAmount", "itemRefundAmount", 100);
            if (gm.refundAmount <= 0) gm.refundAmount = 100;
            if (!gm.itemSn.empty() && !gm.gachaId.empty()) {
                gachaPools[gm.gachaId].push_back(std::move(gm));
            }
        });
    }

    std::vector<HeroSeed> heroes;
    std::set<std::string> defaults;
    std::map<std::string, std::string> varToOcc;
    std::map<std::string, std::string> occToHero;
    if (void* heroCol = rt->CallObjectGetter(cfgMgr, "GetAllHero")) {
        void* mGetOcc = kCfgMgr ? rt->FindMethod(kCfgMgr, "GetOccupationBy", 1) : nullptr;
        IterateEnumerable(heroCol, [&](void* hItem) {
            HeroSeed hs;
            hs.heroId = ReadStringPropOrField(hItem, "get_itemId", "itemId");
            hs.occId = ReadStringPropOrField(hItem, "get_defaultOccupationItemId", "defaultOccupationItemId");
            hs.sortingOrder = ReadIntPropOrField(hItem, "get_sortingOrder", "sortingOrder", 0);
            if (mGetOcc) {
                if (void* occIds = rt->CallObjectGetter(hItem, "get_occupationItemIds")) {
                    IterateEnumerable(occIds, [&](void* occStrObj) {
                        std::string oid = ReadIl2cppString(occStrObj);
                        if (oid.empty()) return;
                        if (!hs.heroId.empty()) occToHero[oid] = hs.heroId;
                        void* args[1] = { rt->NewString(oid.c_str()) };
                        void* exc = nullptr;
                        void* occObj = args[0] ? rt->InvokeMethod(mGetOcc, cfgMgr, args, &exc) : nullptr;
                        if (!exc && occObj) {
                            if (oid == hs.occId && hs.varId.empty()) {
                                hs.varId = ReadStringPropOrField(occObj, "get_defaultVariantItemId", "defaultVariantItemId");
                            }
                            if (void* varIds = rt->CallObjectGetter(occObj, "get_variantItemIds")) {
                                IterateEnumerable(varIds, [&](void* varStrObj) {
                                    std::string vid = ReadIl2cppString(varStrObj);
                                    if (!vid.empty()) varToOcc[vid] = oid;
                                });
                            }
                        }
                    });
                } else if (!hs.occId.empty()) {
                    occToHero[hs.occId] = hs.heroId;
                    void* args[1] = { rt->NewString(hs.occId.c_str()) };
                    void* exc = nullptr;
                    void* occObj = args[0] ? rt->InvokeMethod(mGetOcc, cfgMgr, args, &exc) : nullptr;
                    if (!exc && occObj) {
                        hs.varId = ReadStringPropOrField(occObj, "get_defaultVariantItemId", "defaultVariantItemId");
                        if (!hs.varId.empty()) varToOcc[hs.varId] = hs.occId;
                    }
                }
            }
            if (!hs.heroId.empty()) heroes.push_back(hs);
        });
    }
    if (!varToOcc.empty() || !occToHero.empty()) {
        std::lock_guard<std::mutex> lock(g_stateMutex);
        LoadLocked();
        for (const auto& [v, o] : varToOcc) g_varToOcc[v] = o;
        for (const auto& [o, h] : occToHero) g_occToHero[o] = h;
        std::vector<std::string> existingIds;
        existingIds.reserve(g_ownItems.size());
        for (const auto& [iid, _] : g_ownItems) existingIds.push_back(iid);
        size_t backfilled = 0;
        int64_t nowSec = (int64_t)time(nullptr);
        for (const auto& iid : existingIds) {
            EnsureItemParentsLocked(iid, nowSec, &backfilled);
        }
        if (backfilled > 0) {
            SaveOwnItemsLocked();
            PaLog("[PA-State] Backfilled %zu parent Occupation/Hero item(s) for owned skins", backfilled);
        }
    }
    if (!g_defaultsSeeded.load()) {
        if (void* defCol = rt->CallObjectGetter(cfgMgr, "GetAllDefaultConfig")) {
            IterateEnumerable(defCol, [&](void* dItem) {
                std::string id = ReadStringPropOrField(dItem, "get_itemId", "itemId");
                if (!id.empty()) defaults.insert(id);
            });
        }
        if (!heroes.empty() || !defaults.empty()) {
            SeedStarterInventoryFromConfig(heroes, defaults);
            g_defaultsSeeded.store(true);
        }
    }

    if (!g_stagedProducts.empty()) {
        {
            std::lock_guard<std::mutex> lock(g_catalogMutex);
            g_productList = std::move(g_stagedProducts);
            g_productById = std::move(g_stagedProductById);
            g_heroes = std::move(heroes);
            g_defaultItemIds = std::move(defaults);
            if (!gachaPools.empty()) g_gachaPools = std::move(gachaPools);
            g_catalogReady.store(true);
        }
        g_stagedProdObjs.clear();
        g_stagedProdObjs.shrink_to_fit();
        std::map<int, int> eligibleByAcq;
        std::map<int, int> excludedByAcq;
        for (const auto& pm : g_productList) {
            if (pm.productId.empty() || pm.itemId.empty()) continue;
            bool okType = (pm.itemType == 7 || pm.itemType == 3 || pm.itemType == 35 || pm.itemType == 18 ||
                           (pm.itemType == 13 && pm.bundleValid && (pm.bundleHasOutfit || pm.bundleHasNemoji || pm.bundleHasKart)));
            if (!okType) continue;
            if (pm.price <= 0) {
                excludedByAcq[pm.acquisitionType]++;
                continue;
            }
            eligibleByAcq[pm.acquisitionType]++;
        }
        auto fmtMap = [](const std::map<int, int>& m) {
            std::string s;
            for (const auto& [k, v] : m) {
                if (!s.empty()) s += ",";
                s += std::to_string(k) + ":" + std::to_string(v);
            }
            return s;
        };
        PaLog("[PA-State] Loaded runtime catalog: %zu products, %zu heroes, %zu defaults, %zu gacha pools | acq ok=[%s] skip=[%s]",
              g_productList.size(), g_heroes.size(), g_defaultItemIds.size(), g_gachaPools.size(),
              fmtMap(eligibleByAcq).c_str(), fmtMap(excludedByAcq).c_str());
        ValidateCatalogLocalizationOnMainThread(cfgMgr);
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

std::string GetOwnKartBodyJson() {
    std::lock_guard<std::mutex> lock(g_stateMutex);
    LoadLocked();
    return SerializeOwnKartItemsLocked(true);
}

std::string GetOwnKartCompJson() {
    std::lock_guard<std::mutex> lock(g_stateMutex);
    LoadLocked();
    return SerializeOwnKartItemsLocked(false);
}

std::string GetEquippedInfoJson() {
    std::lock_guard<std::mutex> lock(g_stateMutex);
    LoadLocked();
    return g_equippedInfoJson;
}

bool GetEquippedAppearance(std::string& outHero, std::string& outOcc, std::string& outVar) {
    std::lock_guard<std::mutex> lock(g_stateMutex);
    LoadLocked();
    outHero = ReFixGql::JsonStringMember(g_equippedInfoJson, "SelectedHero");
    if (outHero.empty()) return false;
    std::string needle = ReFixGql::JsonString(outHero) + ":";
    size_t heroPos = g_equippedInfoJson.find(needle);
    if (heroPos != std::string::npos) {
        std::string tail = g_equippedInfoJson.substr(heroPos);
        outOcc = ReFixGql::JsonStringMember(tail, "SelectedOccupation");
        if (!outOcc.empty()) {
            size_t occPos = tail.find(ReFixGql::JsonString(outOcc) + ":");
            if (occPos != std::string::npos) {
                outVar = ReFixGql::JsonStringMember(tail.substr(occPos), "SelectedVariant");
            }
        }
    }
    if (outOcc.empty()) outOcc = outHero + "_Default";
    if (outVar.empty()) outVar = outOcc;
    return true;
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

    // Preserve SelectedHero and other heroes already inside g_equippedInfoJson while updating target hero.
    std::string selectedHero = ReFixGql::JsonStringMember(g_equippedInfoJson, "SelectedHero");
    if (selectedHero.empty()) selectedHero = heroId;

    std::string heroEntry = ReFixGql::JsonString(heroId) + ":{\"SelectedOccupation\":" +
        ReFixGql::JsonString(occ) + ",\"Occupation\":{" + ReFixGql::JsonString(occ) +
        ":{\"SelectedVariant\":" + ReFixGql::JsonString(var) + ",\"Variant\":{" +
        ReFixGql::JsonString(var) + ":{}}}}}";

    std::string rebuiltHeroes = "{";
    size_t heroObjPos = g_equippedInfoJson.find("\"Hero\":{");
    bool appendedTarget = false;
    if (heroObjPos != std::string::npos) {
        size_t p = heroObjPos + 8;
        int depth = 1;
        while (p < g_equippedInfoJson.size() && depth > 0) {
            while (p < g_equippedInfoJson.size() && (g_equippedInfoJson[p] == ',' || g_equippedInfoJson[p] == ' ')) ++p;
            if (p >= g_equippedInfoJson.size() || g_equippedInfoJson[p] == '}') break;
            if (g_equippedInfoJson[p] != '"') break;
            std::string hKey;
            size_t kEnd = 0;
            if (!ReFixGql::ReadQuoted(g_equippedInfoJson, p, hKey, &kEnd)) break;
            size_t valStart = g_equippedInfoJson.find('{', kEnd);
            if (valStart == std::string::npos) break;
            int d = 1;
            size_t q = valStart + 1;
            bool inStr = false;
            while (q < g_equippedInfoJson.size() && d > 0) {
                char c = g_equippedInfoJson[q++];
                if (c == '"' && (q < 2 || g_equippedInfoJson[q - 2] != '\\')) inStr = !inStr;
                else if (!inStr) {
                    if (c == '{') ++d;
                    else if (c == '}') --d;
                }
            }
            if (d != 0) break;
            if (rebuiltHeroes.size() > 1) rebuiltHeroes += ",";
            if (hKey == heroId) {
                rebuiltHeroes += heroEntry;
                appendedTarget = true;
            } else {
                rebuiltHeroes += ReFixGql::JsonString(hKey) + ":" + g_equippedInfoJson.substr(valStart, q - valStart);
            }
            p = q;
        }
    }
    if (!appendedTarget) {
        if (rebuiltHeroes.size() > 1) rebuiltHeroes += ",";
        rebuiltHeroes += heroEntry;
    }
    rebuiltHeroes += "}";

    g_equippedInfoJson = "{\"SelectedHero\":" + ReFixGql::JsonString(selectedHero) + ",\"Hero\":" + rebuiltHeroes + "}";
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

static std::map<std::string, std::string> ParseFlatJsonObjectMap(const std::string& json) {
    std::map<std::string, std::string> out;
    size_t i = json.find('{');
    if (i == std::string::npos) return out;
    ++i;
    while (i < json.size()) {
        while (i < json.size() && (json[i] == ',' || json[i] == ' ' || json[i] == '\t' || json[i] == '\r' || json[i] == '\n')) ++i;
        if (i >= json.size() || json[i] == '}') break;
        if (json[i] != '"') { ++i; continue; }
        std::string key;
        size_t kEnd = 0;
        if (!ReFixGql::ReadQuoted(json, i, key, &kEnd)) break;
        size_t colon = json.find(':', kEnd);
        if (colon == std::string::npos) break;
        size_t valStart = colon + 1;
        while (valStart < json.size() && (json[valStart] == ' ' || json[valStart] == '\t')) ++valStart;
        if (valStart >= json.size()) break;
        if (json[valStart] == '"') {
            std::string val;
            size_t vEnd = 0;
            if (!ReFixGql::ReadQuoted(json, valStart, val, &vEnd)) break;
            out[key] = ReFixGql::JsonString(val);
            i = vEnd + 1;
        } else if (json[valStart] == '{') {
            int depth = 1;
            size_t q = valStart + 1;
            bool inStr = false;
            while (q < json.size() && depth > 0) {
                char c = json[q++];
                if (c == '"' && (q < 2 || json[q - 2] != '\\')) inStr = !inStr;
                else if (!inStr) {
                    if (c == '{') ++depth;
                    else if (c == '}') --depth;
                }
            }
            if (depth != 0) break;
            out[key] = json.substr(valStart, q - valStart);
            i = q;
        } else {
            size_t comma = json.find_first_of(",}", valStart);
            if (comma == std::string::npos) break;
            out[key] = json.substr(valStart, comma - valStart);
            i = comma;
        }
    }
    return out;
}

static std::string SerializeJsonObjectMap(const std::map<std::string, std::string>& m) {
    std::string out = "{";
    bool first = true;
    for (const auto& [k, rawVal] : m) {
        if (!first) out += ',';
        first = false;
        out += ReFixGql::JsonString(k) + ':' + rawVal;
    }
    return out + '}';
}

bool MergeEquippedBodyInfo(const std::vector<std::pair<std::string, std::vector<std::string>>>& updates) {
    if (updates.empty()) return false;
    std::lock_guard<std::mutex> lock(g_stateMutex);
    LoadLocked();
    auto existing = ParseFlatJsonObjectMap(g_equippedBodyInfoJson);
    for (const auto& [bodyId, compIds] : updates) {
        if (bodyId.empty()) continue;
        std::string entry = "{";
        bool first = true;
        for (const auto& cid : compIds) {
            if (cid.empty()) continue;
            if (!first) entry += ',';
            first = false;
            entry += ReFixGql::JsonString(cid) + ":1";
        }
        entry += "}";
        existing[bodyId] = entry;
    }
    g_equippedBodyInfoJson = SerializeJsonObjectMap(existing);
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

bool MergeEquippedSeriesInfo(const std::vector<std::pair<std::string, std::string>>& updates) {
    if (updates.empty()) return false;
    std::lock_guard<std::mutex> lock(g_stateMutex);
    LoadLocked();
    auto existing = ParseFlatJsonObjectMap(g_equippedSeriesInfoJson);
    for (const auto& [seriesId, bodyId] : updates) {
        if (!seriesId.empty() && !bodyId.empty()) {
            existing[seriesId] = ReFixGql::JsonString(bodyId);
        }
    }
    g_equippedSeriesInfoJson = SerializeJsonObjectMap(existing);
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

static std::string BuildKartResearchLocked(const std::string& fakeAccountId) {
    int64_t ver = g_kartResearchVersion.fetch_add(1, std::memory_order_relaxed);
    std::string compMap = "{";
    bool first = true;
    for (const auto& [bid, cid] : g_pickedResearchComp) {
        if (bid.empty() || cid.empty()) continue;
        if (!first) compMap += ',';
        first = false;
        compMap += ReFixGql::JsonString(bid) + ':' + ReFixGql::JsonString(cid);
    }
    compMap += "}";
    std::string bodyRpMap = "{";
    first = true;
    for (const auto& [bid, rp] : g_kartBodyResearchRP) {
        if (bid.empty() || rp <= 0) continue;
        if (!first) bodyRpMap += ',';
        first = false;
        bodyRpMap += ReFixGql::JsonString(bid) + ":{\"rp\":" + std::to_string(rp) + "}";
    }
    bodyRpMap += '}';
    return "{\"accountId\":" + ReFixGql::JsonString(fakeAccountId) +
           ",\"pickedResearchingBody\":" + ReFixGql::JsonString(g_pickedResearchBody) +
           ",\"researchingBody\":" + ReFixGql::JsonString(bodyRpMap) +
           ",\"pickedResearchingComp\":" + ReFixGql::JsonString(compMap) +
           ",\"researchingComp\":\"{}\",\"generalRP\":" + std::to_string(TotalGeneralRpLocked()) +
           ",\"version\":" + std::to_string(ver) + "}";
}

std::string GetKartResearchJson(const std::string& fakeAccountId) {
    std::lock_guard<std::mutex> lock(g_stateMutex);
    LoadLocked();
    return BuildKartResearchLocked(fakeAccountId);
}

std::string UpdatePickedResearchingBody(const std::string& fakeAccountId, const std::string& bodyId) {
    std::lock_guard<std::mutex> lock(g_stateMutex);
    LoadLocked();
    g_pickedResearchBody = bodyId;
    SaveMetaLocked();
    return BuildKartResearchLocked(fakeAccountId);
}

std::string UpdatePickedResearchingComp(const std::string& fakeAccountId,
                                        const std::vector<std::pair<std::string, std::string>>& updates) {
    std::lock_guard<std::mutex> lock(g_stateMutex);
    LoadLocked();
    for (const auto& [bid, cid] : updates) {
        if (!bid.empty() && !cid.empty()) g_pickedResearchComp[bid] = cid;
    }
    SaveMetaLocked();
    return BuildKartResearchLocked(fakeAccountId);
}

std::string TransferGeneralRP(const std::string& fakeAccountId, const std::string& bodyId, int32_t rp) {
    std::lock_guard<std::mutex> lock(g_stateMutex);
    LoadLocked();
    if (!bodyId.empty() && rp > 0) {
        g_kartBodyResearchRP[bodyId] += rp;
        int32_t remaining = rp;
        for (auto& [id, e] : g_ownItems) {
            if (remaining <= 0) break;
            if (id.rfind("CU0003@", 0) == 0 && e.quantity > 0) {
                int32_t take = (std::min)(remaining, e.quantity);
                e.quantity -= take;
                remaining -= take;
            }
        }
        SaveOwnItemsLocked();
        SaveMetaLocked();
    }
    std::string researchJson = BuildKartResearchLocked(fakeAccountId);
    std::string financeJson = FinanceJsonLocked();
    return "{\"research\":" + researchJson + ",\"finance\":" + financeJson + "}";
}

int64_t NextKartInventoryVersion() {
    return g_kartInventoryVersion.fetch_add(1, std::memory_order_relaxed);
}

static std::string BuildKartInventoryJsonLocked(const std::string& fakeAccountId) {
    int64_t ver = NextKartInventoryVersion();
    return "{\"accountId\":" + ReFixGql::JsonString(fakeAccountId) +
           ",\"ownKartBody\":" + ReFixGql::JsonString(SerializeOwnKartItemsLocked(true)) +
           ",\"ownKartComp\":" + ReFixGql::JsonString(SerializeOwnKartItemsLocked(false)) +
           ",\"equippedBodyInfo\":" + ReFixGql::JsonString(g_equippedBodyInfoJson) +
           ",\"equippedSeriesInfo\":" + ReFixGql::JsonString(g_equippedSeriesInfoJson) +
           ",\"lastEquippedSeriesId\":" + ReFixGql::JsonString(g_lastEquippedSeriesId) +
           ",\"copyTimestamp\":0,\"version\":" + std::to_string(ver) + "}";
}

std::string GetKartInventoryJson(const std::string& fakeAccountId) {
    std::lock_guard<std::mutex> lock(g_stateMutex);
    LoadLocked();
    return BuildKartInventoryJsonLocked(fakeAccountId);
}

static std::string BuildKartLevelInfoJsonLocked(const std::string& fakeAccountId, int32_t nextExp) {
    return "{\"accountId\":" + ReFixGql::JsonString(fakeAccountId) +
           ",\"level\":" + std::to_string(g_kartPassLevel) +
           ",\"exp\":" + std::to_string(g_kartPassExp) +
           ",\"nextExp\":" + std::to_string(nextExp) +
           ",\"hasPaidTicket\":" + std::string(g_kartPassPaid ? "true" : "false") +
           ",\"collectedFreeRewards\":" + ReFixGql::JsonString(SerializeClaimedRewardsJsonMap(g_kartPassFreeClaimed)) +
           ",\"collectedPaidRewards\":" + ReFixGql::JsonString(SerializeClaimedRewardsJsonMap(g_kartPassPaidClaimed)) +
           ",\"version\":" + std::to_string(g_kartPassVersion) + "}";
}

static int32_t LookupNextKartExp(int32_t currentLevel, int32_t* outLevelExp = nullptr, int32_t* outMaxLevel = nullptr) {
    std::lock_guard<std::mutex> lock(g_catalogMutex);
    if (outMaxLevel) {
        *outMaxLevel = g_kartLevelEntries.empty() ? 100 : g_kartLevelEntries.rbegin()->first;
    }
    if (outLevelExp) {
        auto itCur = g_kartLevelEntries.find(currentLevel);
        *outLevelExp = (itCur != g_kartLevelEntries.end()) ? itCur->second.exp : ((currentLevel - 1) * 100);
    }
    auto itNext = g_kartLevelEntries.find(currentLevel + 1);
    if (itNext != g_kartLevelEntries.end()) return itNext->second.exp;
    auto itCur = g_kartLevelEntries.find(currentLevel);
    return (itCur != g_kartLevelEntries.end()) ? itCur->second.exp : (currentLevel * 100);
}

std::string GetKartLevelInfoJson(const std::string& fakeAccountId) {
    int32_t nextExp = LookupNextKartExp(1);
    std::lock_guard<std::mutex> lock(g_stateMutex);
    LoadLocked();
    int32_t lvl = g_kartPassLevel;
    nextExp = LookupNextKartExp(lvl);
    return BuildKartLevelInfoJsonLocked(fakeAccountId, nextExp);
}

std::string UnlockKartPaidLevel(std::string& outFinanceJson) {
    std::lock_guard<std::mutex> lock(g_stateMutex);
    LoadLocked();
    g_kartPassPaid = true;
    ++g_kartPassVersion;
    SaveMetaLocked();
    outFinanceJson = FinanceJsonLocked();
    return "{\"finance\":" + outFinanceJson + "}";
}

std::string PurchaseKartLevel(const std::string& fakeAccountId, int32_t fromLevel, int32_t targetLevel) {
    std::lock_guard<std::mutex> lock(g_stateMutex);
    LoadLocked();
    int32_t maxLevel = 100;
    LookupNextKartExp(g_kartPassLevel, nullptr, &maxLevel);
    if (targetLevel < fromLevel) targetLevel = fromLevel;
    if (targetLevel < g_kartPassLevel) targetLevel = g_kartPassLevel;
    if (targetLevel > maxLevel) targetLevel = maxLevel;
    int32_t delta = (std::max<int32_t>)(0, targetLevel - g_kartPassLevel);
    g_kartPassLevel = targetLevel;
    int32_t levelExp = 0;
    int32_t nextExp = LookupNextKartExp(g_kartPassLevel, &levelExp);
    if (g_kartPassExp < levelExp) g_kartPassExp = levelExp;
    g_nemoBuck = (std::max<int64_t>)(0, g_nemoBuck - (int64_t)delta * 150);
    ++g_kartPassVersion;
    SaveMetaLocked();
    return "{\"finance\":" + FinanceJsonLocked() +
           ",\"kartLevelInfo\":" + BuildKartLevelInfoJsonLocked(fakeAccountId, nextExp) + "}";
}

std::string ClaimKartLevelRewards(const std::string& fakeAccountId) {
    std::map<int32_t, KartLevelEntryMeta> entries;
    {
        std::lock_guard<std::mutex> lock(g_catalogMutex);
        entries = g_kartLevelEntries;
    }

    std::lock_guard<std::mutex> lock(g_stateMutex);
    LoadLocked();

    std::vector<std::pair<std::string, int32_t>> granted;
    auto grantReward = [&](const KartLevelRewardMeta& r) {
        if (r.itemId.empty() || r.qty <= 0) return;
        if (r.itemId.rfind("CU0000@", 0) == 0) {
            g_currency += r.qty;
        } else if (r.itemId.rfind("CU0001@", 0) == 0 || r.itemId.rfind("NB", 0) == 0) {
            g_nemoBuck += r.qty;
        } else if (r.itemId.rfind("CU0004@", 0) == 0) {
            g_kartCoin += r.qty;
        } else if (r.itemId.rfind("CU0005@", 0) == 0) {
            g_miniGameCoin += r.qty;
        } else {
            AddItemLocked(r.itemId, r.qty);
        }
        granted.emplace_back(r.itemId, r.qty);
    };

    for (const auto& [lvl, meta] : entries) {
        if (lvl > g_kartPassLevel) break;
        if (!meta.freeRewards.empty() && g_kartPassFreeClaimed.find(lvl) == g_kartPassFreeClaimed.end()) {
            for (const auto& r : meta.freeRewards) grantReward(r);
            g_kartPassFreeClaimed.insert(lvl);
        }
        if (g_kartPassPaid && !meta.paidRewards.empty() && g_kartPassPaidClaimed.find(lvl) == g_kartPassPaidClaimed.end()) {
            for (const auto& r : meta.paidRewards) grantReward(r);
            g_kartPassPaidClaimed.insert(lvl);
        }
    }

    bool gotAny = !granted.empty();
    if (gotAny) {
        ++g_kartPassVersion;
        SaveMetaLocked();
        SaveOwnItemsLocked();
    }

    int32_t nextExp = 100;
    auto itNext = entries.find(g_kartPassLevel + 1);
    if (itNext != entries.end()) nextExp = itNext->second.exp;
    else if (entries.count(g_kartPassLevel)) nextExp = entries[g_kartPassLevel].exp;

    std::string newItemsJson = "[";
    std::string newQtyJson = "[";
    for (size_t i = 0; i < granted.size(); ++i) {
        if (i > 0) { newItemsJson += ","; newQtyJson += ","; }
        newItemsJson += ReFixGql::JsonString(granted[i].first);
        newQtyJson += std::to_string(granted[i].second);
    }
    newItemsJson += "]";
    newQtyJson += "]";

    return "{\"kartLevelInfo\":" + BuildKartLevelInfoJsonLocked(fakeAccountId, nextExp) +
           ",\"kartInventory\":" + BuildKartInventoryJsonLocked(fakeAccountId) +
           ",\"kartResearch\":" + BuildKartResearchLocked(fakeAccountId) +
           ",\"finance\":" + FinanceJsonLocked() +
           ",\"ownItems\":" + ReFixGql::JsonString(SerializeOwnItemsLocked()) +
           ",\"equippedInfo\":" + ReFixGql::JsonString(g_equippedInfoJson) +
           ",\"getReward\":" + std::string(gotAny ? "true" : "false") +
           ",\"newItems\":" + newItemsJson +
           ",\"newItemQty\":" + newQtyJson +
           ",\"existUnclaimedExceedOwnCapItem\":false}";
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

    auto prefixFor = [&](int32_t tab, const char* defPfx) -> std::string {
        auto it = prefixes.find(tab);
        return (it != prefixes.end() && !it->second.empty()) ? it->second : std::string(defPfx);
    };
    const std::string pfxFeatured = prefixFor(0, "Featured_");
    const std::string pfxVariant = prefixFor(1, "Variant_");
    const std::string pfxKart = prefixFor(2, "KartLivery_");
    const std::string pfxNemoji = prefixFor(4, "Nemoji_");

    // ItemType: 3=Nemoji (dances), 4=Avatar, 5=Currency, 7=Variant, 8=WheelEmote (free bubbles),
    // 13=Bundle, 18=KartLivery, 35=KartBody. PriceType: 0=Currency, 1=NemoBuck, 2=Cash, 4=KartCoin.
    auto parseVerScore = [](const std::string& id) -> int64_t {
        size_t at = id.find('@');
        if (at == std::string::npos) return 0;
        int maj = 0, min = 0;
        if (sscanf_s(id.c_str() + at + 1, "%d.%d", &maj, &min) >= 1) {
            return (int64_t)maj * 10000LL + min;
        }
        return 0;
    };
    auto isBetterProduct = [&](const ProductMeta& a, const ProductMeta& b) -> bool {
        if (a.purchasable != b.purchasable) return a.purchasable;
        int64_t va = parseVerScore(a.productId), vb = parseVerScore(b.productId);
        if (va != vb) return va > vb;
        if (a.price != b.price) return a.price > b.price;
        if (a.recommendThumbnailId.empty() != b.recommendThumbnailId.empty()) {
            return !a.recommendThumbnailId.empty();
        }
        return a.productId > b.productId;
    };

    std::vector<ShopCardEntry> featuredBanners;
    std::vector<ShopCardEntry> featuredDlcAndSets;
    std::vector<std::pair<int32_t, std::string>> featuredHighItems;
    std::vector<ShopCardEntry> weeklyEntries;
    std::vector<ShopCardEntry> dailyEntries;
    std::vector<ShopCardEntry> extraOutfitEntries;
    std::vector<ShopCardEntry> gestureBanners;
    std::vector<ShopCardEntry> gestureItems;
    std::vector<ShopCardEntry> hiddenAll;

    std::vector<ShopCardEntry> kartPlusBodies;
    std::vector<ShopCardEntry> kartCoinBodies;
    std::vector<ShopCardEntry> kartBundles;
    std::vector<ShopCardEntry> kartLiveries;
    std::vector<ShopCardEntry> kartHiddenAll;

    std::map<std::string, ProductMeta> canonicalByItem;
    std::map<std::string, ProductMeta> canonicalBundleByContents;
    auto bundleContentKey = [](const ProductMeta& pm) -> std::string {
        std::vector<std::string> parts;
        parts.reserve(pm.bundleItems.size());
        for (const auto& [iid, qty] : pm.bundleItems) {
            parts.push_back(iid + ":" + std::to_string(qty));
        }
        std::sort(parts.begin(), parts.end());
        std::string key;
        for (const auto& p : parts) {
            if (!key.empty()) key += '|';
            key += p;
        }
        return key;
    };
    bool locValidated = g_locValidated.load();

    for (const auto& pm : products) {
        if (pm.productId.empty() || pm.itemId.empty()) continue;

        bool isMainCosmetic = !pm.isKart &&
            (pm.itemType == 7 || pm.itemType == 3 ||
             (pm.itemType == 13 && pm.bundleValid && (pm.bundleHasOutfit || pm.bundleHasNemoji)));
        bool isKartShopItem = (pm.itemType == 35 || pm.itemType == 18 ||
                               (pm.itemType == 13 && pm.bundleValid && pm.bundleHasKart));

        if (!isMainCosmetic && !isKartShopItem) {
            if (pm.purchasable && !pm.isKart && pm.itemType != 5 && pm.itemType != 14) {
                hiddenAll.push_back({ pm.productId, 0 });
            }
            continue;
        }

        bool nameOk = !locValidated || pm.hasValidName;
        bool isBundleOrDlc = (pm.itemType == 13 || pm.priceType == 2);
        bool hasVisual = !pm.iconAsset.empty() || isBundleOrDlc;
        // Include temporary/seasonal cosmetics (hideIfNotOwned or event acquisitionType) whenever priced and localized.
        bool visibleInStore = nameOk && hasVisual && pm.price > 0 && (pm.purchasable || pm.acquisitionType >= 0);

        if (isKartShopItem) {
            kartHiddenAll.push_back({ pm.productId, 0 });
        } else {
            hiddenAll.push_back({ pm.productId, 0 });
        }
        if (!visibleInStore) continue;

        auto it = canonicalByItem.find(pm.itemId);
        if (it == canonicalByItem.end() || isBetterProduct(pm, it->second)) {
            canonicalByItem[pm.itemId] = pm;
        }
        if (pm.itemType == 13 && pm.bundleHasKart) {
            std::string bKey = bundleContentKey(pm);
            if (!bKey.empty()) {
                auto bit = canonicalBundleByContents.find(bKey);
                if (bit == canonicalBundleByContents.end() || isBetterProduct(pm, bit->second)) {
                    canonicalBundleByContents[bKey] = pm;
                }
            }
        }
    }

    size_t skippedDupBundles = 0;
    for (const auto& pm : products) {
        if (pm.productId.empty() || pm.itemId.empty()) continue;
        auto it = canonicalByItem.find(pm.itemId);
        if (it == canonicalByItem.end() || it->second.productId != pm.productId) continue;

        int cardSz = InferCardSizeFromProduct(pm);
        bool isKartBundle = (pm.itemType == 13 && pm.bundleHasKart);
        if (pm.itemType == 35) {
            if (pm.priceType == 1) {
                kartPlusBodies.push_back({ pm.productId, cardSz });
            } else {
                kartCoinBodies.push_back({ pm.productId, cardSz });
            }
            continue;
        }
        if (isKartBundle) {
            std::string bKey = bundleContentKey(pm);
            auto bit = canonicalBundleByContents.find(bKey);
            if (bit != canonicalBundleByContents.end() && bit->second.productId != pm.productId) {
                ++skippedDupBundles;
                continue;
            }
            if (pm.bundleItems.size() == 1 && canonicalByItem.count(pm.bundleItems[0].first) != 0) {
                ++skippedDupBundles;
                continue;
            }
            kartBundles.push_back({ pm.productId, cardSz });
            continue;
        }
        if (pm.itemType == 18) {
            kartLiveries.push_back({ pm.productId, cardSz });
            continue;
        }

        if (pm.itemType == 13) {
            if (pm.bundleHasNemoji && !pm.bundleHasOutfit) {
                int bSz = cardSz > 0 ? cardSz : 2;
                gestureBanners.push_back({ pm.productId, bSz });
                featuredBanners.push_back({ pm.productId, bSz });
            } else if (cardSz > 0) {
                featuredBanners.push_back({ pm.productId, cardSz });
                weeklyEntries.push_back({ pm.productId, cardSz });
            } else {
                featuredDlcAndSets.push_back({ pm.productId, 0 });
                weeklyEntries.push_back({ pm.productId, 0 });
            }
            continue;
        }

        if (pm.itemType == 3) {
            gestureItems.push_back({ pm.productId, 0 });
            continue;
        }

        if (pm.itemType == 7) {
            bool isTempOrSpecial = pm.hideIfNotOwned || pm.priceType == 2 ||
                                   (pm.acquisitionType != 1 && pm.acquisitionType != 2);
            if (!pm.recommendThumbnailId.empty() && (pm.rarity >= 400 || pm.price >= 12000 || pm.hideIfNotOwned)) {
                featuredHighItems.push_back({ pm.rarity * 10 + (pm.price >= 12000 ? 5000 : 0), pm.productId });
            }
            if (pm.priceType == 2) {
                if (cardSz > 0) featuredBanners.push_back({ pm.productId, cardSz });
                else featuredDlcAndSets.push_back({ pm.productId, 0 });
                weeklyEntries.push_back({ pm.productId, cardSz });
            } else if (isTempOrSpecial && pm.rarity > 200) {
                weeklyEntries.push_back({ pm.productId, 0 });
            }
            if (pm.rarity <= 200) {
                dailyEntries.push_back({ pm.productId, 0 });
            } else {
                extraOutfitEntries.push_back({ pm.productId, 0 });
            }
        }
    }

    std::stable_sort(featuredHighItems.begin(), featuredHighItems.end(),
                     [](const auto& a, const auto& b) { return a.first > b.first; });
    std::vector<ShopCardEntry> featuredItems;
    for (size_t i = 0; i < featuredHighItems.size() && i < 30; ++i) {
        featuredItems.push_back({ featuredHighItems[i].second, 0 });
    }

    size_t featuredBannerCount = featuredBanners.size();
    std::vector<ShopCardEntry> featuredEntries = std::move(featuredBanners);
    featuredEntries.insert(featuredEntries.end(), featuredDlcAndSets.begin(), featuredDlcAndSets.end());
    featuredEntries.insert(featuredEntries.end(), featuredItems.begin(), featuredItems.end());
    if (featuredEntries.empty()) {
        featuredEntries = weeklyEntries;
    }

    std::vector<ShopCardEntry> gestureEntries = std::move(gestureBanners);
    gestureEntries.insert(gestureEntries.end(), gestureItems.begin(), gestureItems.end());

    std::vector<ShopCardEntry> kartModelEntries = std::move(kartPlusBodies);
    kartModelEntries.insert(kartModelEntries.end(), kartCoinBodies.begin(), kartCoinBodies.end());

    size_t kartBundleCount = kartBundles.size();
    size_t kartLiveryCount = kartLiveries.size();
    std::vector<ShopCardEntry> kartSetEntries = std::move(kartBundles);
    kartSetEntries.insert(kartSetEntries.end(), kartLiveries.begin(), kartLiveries.end());

    int sortOrder = 1;
    std::vector<std::string> partJsons;
    if (!featuredEntries.empty()) {
        partJsons.push_back(MakePartitionJson(pfxFeatured + "ReFix_1", "Featured", "Featured", sortOrder++, featuredEntries, false, 0));
    }
    if (!weeklyEntries.empty()) {
        partJsons.push_back(MakePartitionJson(pfxVariant + "Weekly", "Weekly", "Weekly", sortOrder++, weeklyEntries, false, 604800));
    }
    if (!dailyEntries.empty()) {
        partJsons.push_back(MakePartitionJson(pfxVariant + "Daily", "Daily", "Daily", sortOrder++, dailyEntries, false, 86400));
    }
    if (!extraOutfitEntries.empty()) {
        partJsons.push_back(MakePartitionJson(pfxVariant + "More", "Outfits", "FancyOutfits", sortOrder++, extraOutfitEntries, false, 0));
    }
    if (!gestureEntries.empty()) {
        partJsons.push_back(MakePartitionJson(pfxNemoji + "Gesture_1", "Gesture", "Gesture", sortOrder++, gestureEntries, false, 0));
    }
    if (!kartModelEntries.empty()) {
        partJsons.push_back(MakePartitionJson(pfxKart + "ProPicks", "KartModels", "Kart", sortOrder++, kartModelEntries, false, 0));
    }
    if (!kartSetEntries.empty()) {
        partJsons.push_back(MakePartitionJson(pfxKart + "Sets", "KartLiveries", "KartLivery", sortOrder++, kartSetEntries, false, 0));
    }
    if (!hiddenAll.empty()) {
        partJsons.push_back(MakePartitionJson(pfxVariant + "AllHidden", "AllCatalog", "Daily", 99, hiddenAll, true, 0));
    }
    if (!kartHiddenAll.empty()) {
        partJsons.push_back(MakePartitionJson("HiddenKartCatalog", "AllKartCatalog", "KartLivery", 100, kartHiddenAll, true, 0));
    }

    PaLog("[PA-State] Store partitions: featured=%zu (banners=%zu dlcSets=%zu items=%zu) weekly=%zu daily=%zu more=%zu gesture=%zu kartModels=%zu kartSets=%zu (bundles=%zu liveries=%zu skippedDupBundles=%zu) hidden=%zu",
          featuredEntries.size(), featuredBannerCount, featuredDlcAndSets.size(), featuredItems.size(),
          weeklyEntries.size(), dailyEntries.size(), extraOutfitEntries.size(), gestureEntries.size(),
          kartModelEntries.size(), kartSetEntries.size(), kartBundleCount, kartLiveryCount, skippedDupBundles, hiddenAll.size());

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
                                const std::vector<std::pair<std::string, int32_t>>& extraItems,
                                int32_t priceType,
                                int32_t totalCost) {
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
    rec.priceType = priceType;
    rec.totalCost = totalCost;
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
            if (pm.itemType == 13 && !pm.bundleItems.empty()) {
                for (const auto& bi : pm.bundleItems) {
                    rec.grantItems.emplace_back(bi.first, bi.second * qty);
                }
            } else if (!pm.itemId.empty()) {
                rec.grantItems.emplace_back(pm.itemId, pm.quantity * qty);
            }
            int64_t totalPrice = (int64_t)pm.price * qty;
            // AccountFinanceManager.GetFinance: 0=Currency(Cookies), 1=NemoBuck, 4=KartCoin, 5=MiniGameCoin.
            if (pm.priceType == 0) costCurrency += totalPrice;
            else if (pm.priceType == 1) costNemoBuck += totalPrice;
            else if (pm.priceType == 4) costKart += totalPrice;
            else if (pm.priceType == 5) costMiniGame += totalPrice;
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

void EnqueueSteamMicroTxnAuth(uint64_t orderId, bool approved) {
    if (!orderId) return;
    std::lock_guard<std::mutex> lock(g_queueMutex);
    g_steamAuthQueue.emplace_back(orderId, approved);
}

bool PopSteamMicroTxnAuth(uint64_t& outOrderId, bool& outApproved) {
    std::lock_guard<std::mutex> lock(g_queueMutex);
    if (g_steamAuthQueue.empty()) return false;
    outOrderId = g_steamAuthQueue.front().first;
    outApproved = g_steamAuthQueue.front().second;
    g_steamAuthQueue.pop_front();
    return true;
}

void EnqueuePurchaseForSelfWs(uint64_t orderId) {
    if (!orderId) return;
    std::lock_guard<std::mutex> lock(g_queueMutex);
    g_wsPurchaseQueue.push_back(orderId);
}

bool PopPurchaseForSelfWs(uint64_t& outOrderId) {
    std::lock_guard<std::mutex> lock(g_queueMutex);
    if (g_wsPurchaseQueue.empty()) return false;
    outOrderId = g_wsPurchaseQueue.front();
    g_wsPurchaseQueue.pop_front();
    return true;
}

std::string BuildPurchaseForSelfMsgBodyJson(uint64_t orderId) {
    OrderRecord rec;
    bool hasOrder = GetOrder(orderId, rec);
    std::string products = hasOrder && !rec.productsJson.empty() ? rec.productsJson : "{}";
    std::string newItems = "[";
    if (hasOrder) {
        for (size_t i = 0; i < rec.grantItems.size(); ++i) {
            if (i > 0) newItems += ",";
            newItems += ReFixGql::JsonString(rec.grantItems[i].first);
        }
    }
    newItems += "]";
    return "{\"ownItems\":" + ReFixGql::JsonString(GetOwnItemsJson()) +
           ",\"equippedInfo\":" + ReFixGql::JsonString(GetEquippedInfoJson()) +
           ",\"finance\":" + GetFinanceJson() +
           ",\"purchasedProducts\":" + products +
           ",\"newItems\":" + newItems + "}";
}

std::string GetGachaExpectationJson(const std::string& gachaId) {
    std::lock_guard<std::mutex> lock(g_catalogMutex);
    auto it = g_gachaExpectation.find(gachaId);
    std::string itemSn = (it != g_gachaExpectation.end()) ? it->second.first : "";
    int32_t prog = (it != g_gachaExpectation.end()) ? it->second.second : 0;
    return "{\"gachaId\":" + ReFixGql::JsonString(gachaId) +
           ",\"itemSn\":" + ReFixGql::JsonString(itemSn) +
           ",\"progress\":" + std::to_string(prog) +
           ",\"total\":80}";
}

std::string SetGachaExpectationJson(const std::string& gachaId, const std::string& itemSn) {
    std::lock_guard<std::mutex> lock(g_catalogMutex);
    g_gachaExpectation[gachaId] = { itemSn, 0 };
    return "{\"gachaId\":" + ReFixGql::JsonString(gachaId) +
           ",\"itemSn\":" + ReFixGql::JsonString(itemSn) +
           ",\"progress\":0,\"total\":80}";
}

std::string DrawGachaJson(const std::string& gachaId, int32_t drawCount, bool /*useTickets*/) {
    if (drawCount <= 0) drawCount = 1;
    if (drawCount > 10) drawCount = 10;

    std::vector<GachaItemMeta> pool;
    std::string expSn;
    int32_t expProg = 0;
    {
        std::lock_guard<std::mutex> lock(g_catalogMutex);
        auto it = g_gachaPools.find(gachaId);
        if (it != g_gachaPools.end()) pool = it->second;
        else if (!g_gachaPools.empty()) pool = g_gachaPools.begin()->second;
        auto eit = g_gachaExpectation.find(gachaId);
        if (eit != g_gachaExpectation.end()) {
            expSn = eit->second.first;
            expProg = eit->second.second;
        }
    }

    std::vector<GachaItemMeta> drawn;
    bool expReset = false;
    static std::atomic<uint32_t> s_rngSeq{ 1 };
    uint32_t seed = (uint32_t)GetTickCount64() ^ (s_rngSeq.fetch_add(1) * 2654435761U);
    auto nextRand = [&]() -> uint32_t {
        seed ^= seed << 13;
        seed ^= seed >> 17;
        seed ^= seed << 5;
        return seed;
    };

    for (int32_t i = 0; i < drawCount && !pool.empty(); ++i) {
        if (!expSn.empty() && expProg + 1 >= 80) {
            auto found = std::find_if(pool.begin(), pool.end(), [&](const GachaItemMeta& g) { return g.itemSn == expSn; });
            if (found != pool.end()) {
                drawn.push_back(*found);
                expProg = 0;
                expReset = true;
                continue;
            }
        }
        drawn.push_back(pool[nextRand() % pool.size()]);
        if (!expSn.empty()) ++expProg;
    }
    if (!expSn.empty()) {
        std::lock_guard<std::mutex> lock(g_catalogMutex);
        g_gachaExpectation[gachaId] = { expSn, expProg };
    }

    std::string itemDataJson = "[";
    std::string ownJson;
    std::string equippedJson;
    std::string financeJson;
    {
        std::lock_guard<std::mutex> lock(g_stateMutex);
        LoadLocked();
        for (size_t i = 0; i < drawn.size(); ++i) {
            const auto& d = drawn[i];
            if (i > 0) itemDataJson += ",";
            bool alreadyOwned = !d.itemId.empty() && g_ownItems.find(d.itemId) != g_ownItems.end();
            if (alreadyOwned) {
                g_currency += d.refundAmount;
                itemDataJson += "{\"itemSn\":" + ReFixGql::JsonString(d.itemSn) +
                                ",\"convertedToItemId\":\"CU0000@1.0\",\"convertedToItemQuantity\":" +
                                std::to_string(d.refundAmount) + "}";
            } else {
                AddItemLocked(d.itemId, d.qty);
                itemDataJson += "{\"itemSn\":" + ReFixGql::JsonString(d.itemSn) +
                                ",\"convertedToItemId\":\"\",\"convertedToItemQuantity\":0}";
            }
        }
        SaveMetaLocked();
        SaveOwnItemsLocked();
        ownJson = SerializeOwnItemsLocked();
        equippedJson = g_equippedInfoJson;
        financeJson = FinanceJsonLocked();
    }
    itemDataJson += "]";

    return "{\"gachaId\":" + ReFixGql::JsonString(gachaId) +
           ",\"ownItems\":" + ReFixGql::JsonString(ownJson) +
           ",\"equippedInfo\":" + ReFixGql::JsonString(equippedJson) +
           ",\"finance\":" + financeJson +
           ",\"itemData\":" + itemDataJson +
           ",\"expectation\":{\"gachaId\":" + ReFixGql::JsonString(gachaId) +
           ",\"itemSn\":" + ReFixGql::JsonString(expSn) +
           ",\"progress\":" + std::to_string(expProg) + ",\"total\":80}" +
           ",\"isExpectationReset\":" + std::string(expReset ? "true" : "false") + "}";
}

} // namespace pa::state
