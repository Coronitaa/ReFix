#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "pa_services.h"
#include "pa_mod_context.h"
#include "pa_rooms.h"
#include "pa_state.h"
#include "refix_gql.h"
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <mutex>
#include <string>
#include <vector>

namespace pa::services {

namespace {

constexpr const char* kLocalServiceBase = "https://lambda.partyanimalsgame.com/";
constexpr const char* kDefaultGatewayRegion = "us-east-1";
constexpr size_t kMaxDisplayNameBytes = 64;
constexpr uint32_t kPartyAnimalsAppId = 1260320;

const char* const kServiceUrlFields[] = {
    "logicUrl", "friendUrl", "rewardUrl", "accountInfoUrl", "storeUrl", "mailUrl", "p2pUrl", "matchingUrl",
    "missionSystemUrl", "mysteryUrl", "homelandUrl", "gachaUrl", "miniGameUrl", "voteUrl", "weeklyRankUrl",
    "fishUrl", "mainCityUrl", "kartUrl", "ActivityUrl",
};

std::string LocalFakeId() {
    uint64_t steamId = Backend() ? Backend()->GetLocalSteamId() : 0;
    return "fake_" + std::to_string(steamId);
}

bool MatchesOp(const std::string& operation, const std::string& query, const char* name) {
    if (!operation.empty()) return operation == name;
    return query.find(name) != std::string::npos;
}

std::string ServeClientConfig(const std::string& body) {
    ClientConfig config = LocalClientConfig(ReFixGql::JsonStringMember(body, "region"));
    std::string json = "{\"code\":\"0\",\"envName\":\"PartyAnimals\",\"enabled\":true,\"gatewayRegion\":" +
                       ReFixGql::JsonString(config.gatewayRegion) + ",\"message\":\"\"";
    for (const auto& [field, url] : config.urls) {
        json += ",\"" + field + "\":" + ReFixGql::JsonString(url);
    }
    PaLog("[PA-Services] Client config served (gatewayRegion=%s)", config.gatewayRegion.c_str());
    return json + "}";
}

// Parses inputProductList: [["partitionId", "productId", "quantity", ...], ...] arrays,
// inputProductInfoList objects ({productId, quantity}), or scalar inputProductId/productId fallback.
std::vector<std::pair<std::string, int32_t>> ParseProductEntries(const std::string& query) {
    std::vector<std::pair<std::string, int32_t>> items;

    size_t listKey = query.find("inputProductList");
    if (listKey != std::string::npos) {
        size_t outerStart = query.find('[', listKey);
        if (outerStart != std::string::npos) {
            size_t p = outerStart + 1;
            int depth = 1;
            while (p < query.size() && depth > 0) {
                char ch = query[p];
                if (ch == ']') { --depth; ++p; continue; }
                if (ch == '[' && depth == 1) {
                    ++p;
                    std::vector<std::string> tuple;
                    while (p < query.size() && query[p] != ']') {
                        if (query[p] == '"') {
                            std::string s;
                            size_t qEnd = 0;
                            if (ReFixGql::ReadQuoted(query, p, s, &qEnd)) {
                                tuple.push_back(s);
                                p = qEnd + 1;
                                continue;
                            }
                        }
                        ++p;
                    }
                    if (tuple.size() >= 2 && !tuple[1].empty()) {
                        int32_t qty = (tuple.size() >= 3 && !tuple[2].empty()) ? atoi(tuple[2].c_str()) : 1;
                        items.emplace_back(tuple[1], qty > 0 ? qty : 1);
                    }
                    if (p < query.size() && query[p] == ']') ++p;
                    continue;
                }
                ++p;
            }
        }
    }

    size_t pos = 0;
    while (items.empty() && pos < query.size()) {
        size_t pidKey = query.find("productId", pos);
        if (pidKey == std::string::npos) break;
        size_t colon = query.find(':', pidKey + 9);
        if (colon == std::string::npos) break;
        size_t qStart = query.find('"', colon + 1);
        if (qStart == std::string::npos) break;
        std::string pid;
        size_t qEnd = 0;
        if (!ReFixGql::ReadQuoted(query, qStart, pid, &qEnd)) break;
        int32_t qty = 1;
        size_t qtyKey = query.find("quantity", qEnd);
        size_t nextPid = query.find("productId", qEnd);
        if (qtyKey != std::string::npos && (nextPid == std::string::npos || qtyKey < nextPid)) {
            size_t qColon = query.find(':', qtyKey + 8);
            if (qColon != std::string::npos) {
                size_t numStart = query.find_first_of("-0123456789", qColon + 1);
                if (numStart != std::string::npos && numStart < qColon + 24) {
                    int parsed = atoi(query.c_str() + numStart);
                    if (parsed > 0) qty = parsed;
                }
            }
        }
        if (!pid.empty()) items.emplace_back(pid, qty);
        pos = qEnd + 1;
    }

    if (items.empty()) {
        std::string pid = ReFixGql::StringArg(query, "inputProductId");
        if (pid.empty()) pid = ReFixGql::StringArg(query, "productId");
        std::string qtyStr = ReFixGql::ScalarArg(query, "inputQuantity");
        if (qtyStr.empty()) qtyStr = ReFixGql::ScalarArg(query, "quantity");
        int32_t qty = qtyStr.empty() ? 1 : atoi(qtyStr.c_str());
        if (!pid.empty()) items.emplace_back(pid, qty > 0 ? qty : 1);
    }
    return items;
}

std::string ExtractGraphqlListArg(const std::string& query, const char* key) {
    size_t kpos = query.find(key);
    if (kpos == std::string::npos) return {};
    size_t colon = query.find(':', kpos + strlen(key));
    if (colon == std::string::npos) return {};
    size_t lb = query.find('[', colon);
    if (lb == std::string::npos || lb > colon + 32) return {};
    int depth = 1;
    size_t p = lb + 1;
    bool inStr = false;
    while (p < query.size() && depth > 0) {
        char c = query[p++];
        if (c == '"' && (p < 2 || query[p - 2] != '\\')) inStr = !inStr;
        else if (!inStr) {
            if (c == '[') ++depth;
            else if (c == ']') --depth;
        }
    }
    return (depth == 0) ? query.substr(lb, p - lb) : std::string{};
}

void OnMicroTxnOverlayCallback(bool approved, void* userData) {
    uint64_t orderId = (uint64_t)(uintptr_t)userData;
    if (!orderId) return;
    if (approved) {
        std::string transId;
        pa::state::ConfirmOrder(orderId, transId);
        PaLog("[PA-Services] MicroTxn approved in overlay for orderId=%llu -> transId=%s",
              (unsigned long long)orderId, transId.c_str());
    } else {
        pa::state::CancelOrder(orderId);
        PaLog("[PA-Services] MicroTxn declined in overlay for orderId=%llu -> status=FAILED",
              (unsigned long long)orderId);
    }
    pa::state::EnqueueSteamMicroTxnAuth(orderId, approved);
}

std::string HandleCashPurchaseCreation(const std::string& operation, const std::string& query) {
    std::string pid = ReFixGql::StringArg(query, "inputProductId");
    if (pid.empty()) pid = ReFixGql::StringArg(query, "productId");
    std::string qtyStr = ReFixGql::ScalarArg(query, "inputQuantity");
    int32_t qty = qtyStr.empty() ? 1 : atoi(qtyStr.c_str());
    if (qty <= 0) qty = 1;

    pa::state::ProductMeta meta;
    bool hasMeta = !pid.empty() && pa::state::LookupProduct(pid, meta);

    int32_t grantNemo = 0;
    int32_t grantCur = 0;
    int32_t grantKart = 0;
    int32_t grantMini = 0;
    std::vector<std::pair<std::string, int32_t>> extraItems;

    if (operation == "createNemoBuckTxn") {
        grantNemo = hasMeta && meta.quantity > 0 ? meta.quantity * qty : 1000 * qty;
    } else if (operation == "createCurrencyTxn") {
        grantCur = hasMeta && meta.quantity > 0 ? meta.quantity * qty : 1000 * qty;
    } else if (operation == "createKartCoinTxn") {
        grantKart = hasMeta && meta.quantity > 0 ? meta.quantity * qty : 1000 * qty;
    } else if (operation == "createMiniGameCoinTxn") {
        grantMini = hasMeta && meta.quantity > 0 ? meta.quantity * qty : 1000 * qty;
    } else if (hasMeta && meta.itemType == 13 && !meta.bundleItems.empty()) {
        for (const auto& bi : meta.bundleItems) {
            if (!bi.first.empty()) {
                extraItems.emplace_back(bi.first, bi.second * qty);
            }
        }
    } else if (hasMeta && !meta.itemId.empty()) {
        extraItems.emplace_back(meta.itemId, meta.quantity * qty);
    }

    bool isOverlayCash = (operation == "createNemoBuckTxn" || operation == "createCashProductTxn");
    int32_t debitPriceType = (hasMeta && !isOverlayCash) ? meta.priceType : 0;
    int32_t debitCost = (hasMeta && !isOverlayCash && meta.price > 0) ? (meta.price * qty) : 0;
    uint64_t orderId = pa::state::CreatePendingCashOrder(
        isOverlayCash ? "Steam" : "Ordinary",
        pid.empty() ? operation : pid,
        grantNemo, grantCur, grantKart, grantMini, extraItems, debitPriceType, debitCost);

    if (isOverlayCash && Entitlements()) {
        std::string title = pid.empty() ? "Nemo Bucks Pack" : pid;
        std::string desc = "Party Animals Store Purchase (Order #" + std::to_string(orderId) + ")";
        Entitlements()->PromptMicroTxn(kPartyAnimalsAppId, orderId, title.c_str(), desc.c_str(),
                                       &OnMicroTxnOverlayCallback, (void*)(uintptr_t)orderId);
        PaLog("[PA-Services] %s prompted Steam MicroTxn orderId=%llu product=%s",
              operation.c_str(), (unsigned long long)orderId, pid.c_str());
    } else {
        // Non-Steam cash currency exchanges resolve immediately and notify PurchaseManager via WS push.
        std::string tx;
        pa::state::ConfirmOrder(orderId, tx);
        pa::state::EnqueuePurchaseForSelfWs(orderId);
        PaLog("[PA-Services] %s completed orderId=%llu product=%s",
              operation.c_str(), (unsigned long long)orderId, pid.c_str());
    }

    return ReFixGql::Success(operation,
        "{\"orderId\":" + ReFixGql::JsonString(std::to_string(orderId)) +
        ",\"finance\":" + pa::state::GetFinanceJson() + "}");
}

std::string HandleAccountQuery(const std::string& operation, const std::string& query) {
    uint64_t steamId = Backend() ? Backend()->GetLocalSteamId() : 0;
    std::string fid = "fake_" + std::to_string(steamId);
    std::string jfid = ReFixGql::JsonString(fid);
    std::string name = pa::state::StoredDisplayName();
    if (name.empty()) name = "Player";
    int64_t tutFinish = pa::state::GetTutorial1FinishTime();

    std::string avatarId = pa::state::GetAvatarId();
    std::string frameId = pa::state::GetAvatarFrameId();
    std::string bgId = pa::state::GetPlayerCardBgId();
    std::string equipped = pa::state::GetEquippedInfoJson();
    std::string ownItems = pa::state::GetOwnItemsJson();
    std::string emotes = pa::state::GetEmoteInfoJson();
    std::string nemojis = pa::state::GetNemojiInfoJson();
    std::string finance = pa::state::GetFinanceJson();

    std::string partMain =
        "\"accountMain\":[{\"accountId\":" + jfid +
        ",\"acctProp\":{\"isSteamShare\":false,\"isSteamFriendPass\":false}"
        ",\"displayName\":" + ReFixGql::JsonString(name) +
        ",\"phoneNumber\":\"\",\"isGm\":false,\"custId\":" + jfid + "}]";

    std::string partState =
        "\"accountState\":[{\"accountId\":" + jfid +
        ",\"initFlag\":{\"nameInit\":true,\"avatarInit\":true}"
        ",\"punishment\":{\"changeName\":{\"isActive\":false,\"endTime\":0},\"matchPunishmentTime\":0,\"amongAnimalsPunishmentTime\":0,\"shadowVoice\":{\"isActive\":false,\"endTime\":0},\"sensitiveNames\":{\"isActive\":false,\"endTime\":0},\"muteAccount\":{\"isActive\":false,\"endTime\":0,\"reportType\":0},\"tempShadowVoice\":{\"isActive\":false,\"battleId\":\"\"},\"changeRoomName\":{\"isActive\":false,\"endTime\":0}}"
        ",\"alert\":{\"autoAlert\":{\"insult\":0,\"inappropriateSpeech\":0,\"afk\":0,\"collectivePunishment\":0},\"gmAlert\":{\"insult\":0,\"inappropriateSpeech\":0,\"afk\":0,\"collectivePunishment\":0}}"
        ",\"playTime\":3600,\"gmeState\":{\"lastReason\":\"\",\"lastReceivedTs\":0,\"lastDurationMs\":0},\"rML\":false,\"tutorial1FinishTime\":" + std::to_string(tutFinish) + "}]";

    std::string partMatching = "\"accountMatching\":{\"mu\":1500}";
    std::string partMission =
        "\"accountMission\":[{\"accountId\":" + jfid +
        ",\"unlocked\":\"[]\""
        ",\"dlc\":{\"deluxePack\":{\"owned\":true,\"rewardTime\":0},\"preorderPack\":{\"owned\":true,\"rewardTime\":0}}}]";

    std::string partSetting =
        "\"accountSetting\":[{\"accountId\":" + jfid +
        ",\"avatarId\":" + ReFixGql::JsonString(avatarId) +
        ",\"avatarFrameId\":" + ReFixGql::JsonString(frameId) +
        ",\"playerCardBgId\":" + ReFixGql::JsonString(bgId) +
        ",\"playedMaps\":[],\"displayAchv\":[]"
        ",\"emoteInfo\":" + emotes +
        ",\"nemojiInfo\":" + nemojis + "}]";

    std::string partInventory =
        "\"accountInventory\":[{\"accountId\":" + jfid +
        ",\"equippedInfo\":" + ReFixGql::JsonString(equipped) +
        ",\"finance\":" + finance +
        ",\"lastEarnedInfo\":{\"nemoBuck\":0,\"level\":1,\"exp\":0,\"currency\":0,\"items\":[],\"itemsQty\":[]}"
        ",\"ownItems\":" + ReFixGql::JsonString(ownItems) +
        ",\"levelInfo\":{\"level\":1,\"exp\":0,\"nextExp\":100,\"battlePassLevel\":1,\"battlePassExp\":0}"
        ",\"factionLevelInfo\":{\"activeFactionBpId\":\"\",\"activeFactionEnum\":0,\"selectedBpEnum\":0,\"factionBp1Level\":0,\"factionBp1Exp\":0,\"factionBp2Level\":0,\"factionBp2Exp\":0}}]";

    bool isFull = (query.find("query accountFull") != std::string::npos);
    bool wantMain = isFull || query.find("accountMain") != std::string::npos;
    bool wantState = isFull || query.find("accountState") != std::string::npos;
    bool wantMatch = isFull || query.find("accountMatching") != std::string::npos;
    bool wantMission = isFull || query.find("accountMission") != std::string::npos;
    bool wantSetting = isFull || query.find("accountSetting") != std::string::npos;
    bool wantInventory = isFull || query.find("accountInventory") != std::string::npos;

    std::string payload = "{";
    bool first = true;
    auto add = [&](bool include, const std::string& fragment) {
        if (!include) return;
        if (!first) payload += ",";
        first = false;
        payload += fragment;
    };
    add(wantMain, partMain);
    add(wantState, partState);
    add(wantMatch, partMatching);
    add(wantMission, partMission);
    add(wantSetting, partSetting);
    add(wantInventory, partInventory);
    payload += "}";

    PaLog("[PA-Services] Served %s (main=%d inv=%d set=%d)",
          isFull ? "accountFull" : operation.c_str(), wantMain, wantInventory, wantSetting);
    return ReFixGql::Success("", payload);
}

std::string ExtractGraphQlArraySlice(const std::string& query, const char* argName) {
    size_t key = query.find(argName);
    size_t argLen = std::strlen(argName);
    while (key != std::string::npos) {
        bool leftOk = (key == 0 || (!std::isalnum((unsigned char)query[key - 1]) && query[key - 1] != '_'));
        size_t after = key + argLen;
        while (after < query.size() && (query[after] == ' ' || query[after] == '\t' || query[after] == '\n' || query[after] == '\r')) ++after;
        if (leftOk && after < query.size() && query[after] == ':') {
            size_t arrStart = after + 1;
            while (arrStart < query.size() && query[arrStart] != '[') ++arrStart;
            if (arrStart >= query.size()) return {};
            int depth = 0;
            bool inStr = false;
            for (size_t i = arrStart; i < query.size(); ++i) {
                char c = query[i];
                if (inStr) {
                    if (c == '\\' && i + 1 < query.size()) { ++i; continue; }
                    if (c == '"') inStr = false;
                    continue;
                }
                if (c == '"') { inStr = true; continue; }
                if (c == '[') ++depth;
                else if (c == ']' && --depth == 0) return query.substr(arrStart, i - arrStart + 1);
            }
            return {};
        }
        key = query.find(argName, key + 1);
    }
    return {};
}

std::vector<std::string> SplitGraphQlObjectArray(const std::string& arrSlice) {
    std::vector<std::string> objs;
    int depth = 0;
    size_t objStart = std::string::npos;
    bool inStr = false;
    for (size_t i = 0; i < arrSlice.size(); ++i) {
        char c = arrSlice[i];
        if (inStr) {
            if (c == '\\' && i + 1 < arrSlice.size()) { ++i; continue; }
            if (c == '"') inStr = false;
            continue;
        }
        if (c == '"') { inStr = true; continue; }
        if (c == '{') {
            if (depth == 0) objStart = i;
            ++depth;
        } else if (c == '}' && depth > 0) {
            if (--depth == 0 && objStart != std::string::npos) {
                objs.push_back(arrSlice.substr(objStart, i - objStart + 1));
                objStart = std::string::npos;
            }
        }
    }
    return objs;
}

std::vector<std::pair<std::string, std::vector<std::string>>> ParseEquippedBodyInfoListFromQuery(const std::string& query) {
    std::vector<std::pair<std::string, std::vector<std::string>>> out;
    std::string slice = ExtractGraphQlArraySlice(query, "equippedBodyInfoList");
    if (slice.empty()) return out;
    static const char* kCompFields[] = { "engineId", "liveryId", "nitroId", "steerId", "wheelId" };
    for (const auto& obj : SplitGraphQlObjectArray(slice)) {
        std::string bodyId = ReFixGql::StringArg(obj, "bodyId");
        if (bodyId.empty()) continue;
        std::vector<std::string> comps;
        for (const char* field : kCompFields) {
            std::string compId = ReFixGql::StringArg(obj, field);
            if (!compId.empty()) comps.push_back(std::move(compId));
        }
        out.emplace_back(std::move(bodyId), std::move(comps));
    }
    return out;
}

std::vector<std::pair<std::string, std::string>> ParseEquippedSeriesInfoListFromQuery(const std::string& query) {
    std::vector<std::pair<std::string, std::string>> out;
    std::string slice = ExtractGraphQlArraySlice(query, "equippedSeriesInfoList");
    if (slice.empty()) return out;
    for (const auto& obj : SplitGraphQlObjectArray(slice)) {
        std::string seriesId = ReFixGql::StringArg(obj, "seriesId");
        std::string bodyId = ReFixGql::StringArg(obj, "bodyId");
        if (!seriesId.empty() && !bodyId.empty()) {
            out.emplace_back(std::move(seriesId), std::move(bodyId));
        }
    }
    return out;
}

std::vector<std::pair<std::string, std::string>> ParsePickedResearchingCompFromQuery(const std::string& query) {
    std::vector<std::pair<std::string, std::string>> out;
    std::string slice = ExtractGraphQlArraySlice(query, "pickedResearchingCompList");
    if (slice.empty()) return out;
    for (const auto& obj : SplitGraphQlObjectArray(slice)) {
        std::string bodyId = ReFixGql::StringArg(obj, "bodyId");
        std::string compId = ReFixGql::StringArg(obj, "compId");
        if (!bodyId.empty() && !compId.empty()) {
            out.emplace_back(std::move(bodyId), std::move(compId));
        }
    }
    return out;
}

std::vector<std::string> ParseGraphQlStringList(const std::string& arrSlice) {
    std::vector<std::string> out;
    size_t i = 0;
    while (i < arrSlice.size()) {
        if (arrSlice[i] == '"') {
            std::string val;
            size_t end = i;
            if (ReFixGql::ReadQuoted(arrSlice, i, val, &end)) {
                out.push_back(val);
                i = end;
                continue;
            }
        }
        ++i;
    }
    return out;
}

std::string HandleOtherAccountsQuery(const std::string& query, bool byPlatformId) {
    std::vector<std::string> ids = ParseGraphQlStringList(ExtractGraphQlArraySlice(query, "ids"));
    pa::rooms::RecordKnownFriendSteamIds(ids);

    std::string platStr = ReFixGql::ScalarArg(query, "platformType");
    int platType = platStr.empty() ? 3 : atoi(platStr.c_str());
    const char* suffix = byPlatformId ? "ByPlatformId" : "";

    auto buildRows = [&](auto&& rowFn) {
        std::string arr = "[";
        bool first = true;
        for (const auto& raw : ids) {
            std::string sidStr = (raw.rfind("fake_", 0) == 0) ? raw.substr(5) : raw;
            if (sidStr.empty()) continue;
            std::string accId = (raw.rfind("fake_", 0) == 0) ? raw : ("fake_" + sidStr);
            uint64_t sid = strtoull(sidStr.c_str(), nullptr, 10);
            if (!first) arr += ',';
            first = false;
            arr += rowFn(accId, sidStr, sid);
        }
        arr += ']';
        return arr;
    };

    std::string payload = "{";
    bool firstField = true;
    auto addField = [&](const char* baseName, std::string&& jsonArr) {
        std::string field = std::string(baseName) + suffix;
        if (query.find(field) == std::string::npos) return;
        if (!firstField) payload += ',';
        firstField = false;
        payload += ReFixGql::JsonString(field) + ':' + jsonArr;
    };

    addField("accountMain", buildRows([&](const std::string& accId, const std::string& sidStr, uint64_t) {
        std::string tail = sidStr.size() > 4 ? sidStr.substr(sidStr.size() - 4) : sidStr;
        return "{\"accountId\":" + ReFixGql::JsonString(accId) +
               ",\"acctProp\":{\"isSteamShare\":false,\"isSteamFriendPass\":false}"
               ",\"displayName\":" + ReFixGql::JsonString("Player_" + tail) +
               ",\"platformId\":" + ReFixGql::JsonString(sidStr) +
               ",\"platformType\":" + std::to_string(platType) + "}";
    }));
    addField("accountState", buildRows([&](const std::string& accId, const std::string&, uint64_t sid) {
        std::string st = pa::rooms::GetFriendAccountStateString(sid);
        return "{\"accountId\":" + ReFixGql::JsonString(accId) +
               ",\"accountInfoState\":" + ReFixGql::JsonString(st) +
               ",\"psCommunicationRestrict\":false}";
    }));
    addField("accountSetting", buildRows([&](const std::string& accId, const std::string&, uint64_t) {
        return "{\"accountId\":" + ReFixGql::JsonString(accId) +
               ",\"avatarId\":\"AV0001@1.0\",\"avatarFrameId\":\"AF0001@1.0\""
               ",\"playerCardBgId\":\"CB0001@1.0\",\"displayAchv\":[]}";
    }));
    addField("accountMission", buildRows([&](const std::string& accId, const std::string&, uint64_t) {
        return "{\"accountId\":" + ReFixGql::JsonString(accId) + ",\"unlocked\":\"{}\"}";
    }));
    addField("accountInventory", buildRows([&](const std::string& accId, const std::string&, uint64_t) {
        return "{\"accountId\":" + ReFixGql::JsonString(accId) +
               ",\"levelInfo\":{\"level\":1,\"curExp\":0}}";
    }));
    payload += '}';

    PaLog("[PA-Services] Served %s (%zu ids)",
          byPlatformId ? "otherAccountsByPlatformIdV2" : "otherAccountsV2", ids.size());
    return ReFixGql::Success("", payload);
}

std::string BuildAccountKartInventoryObjectJson() {
    return pa::state::GetKartInventoryJson(LocalFakeId());
}

bool HandleHttp(const char* /*method*/, const char* /*host*/, const char* pathC,
                const char* bodyC, size_t bodyLen,
                refix::LocalHttpReplyFn reply, void* replyCtx, void* /*userData*/) {
    std::string path = pathC ? pathC : "/";
    std::string body = (bodyC && bodyLen > 0) ? std::string(bodyC, bodyLen) : std::string();

    auto send = [&](int status, const std::string& json) {
        if (reply) reply(status, json.data(), json.size(), replyCtx);
        return true;
    };

    if (path.find("/query-banned-user") != std::string::npos || path.find("/query-banned") != std::string::npos) {
        return send(200, "{\"banned\":false,\"reason\":\"\",\"expiresAt\":0}");
    }

    if (ReFixGql::JsonStringMember(body, "operation") == "request-config-for-client-v3") {
        return send(200, ServeClientConfig(body));
    }

    std::string query = ReFixGql::JsonStringMember(body, "Query");
    std::string operation = ReFixGql::Operation(query);
    if (operation.empty()) operation = ReFixGql::JsonStringMember(body, "operation");

    if (operation == "changeDisplayName") {
        std::string name = ReFixGql::StringArg(query, "newName");
        if (!name.empty() && name.size() <= kMaxDisplayNameBytes) {
            pa::state::SaveDisplayName(name);
            return send(200, ReFixGql::Success(operation,
                "{\"newName\":" + ReFixGql::JsonString(name) + ",\"finance\":" + pa::state::GetFinanceJson() + "}"));
        }
    }

    std::string roomData;
    if (pa::rooms::Handle(operation, query, roomData)) {
        return send(200, ReFixGql::Success(operation, roomData));
    }

    // Store & Catalog
    if (MatchesOp(operation, query, "productPartition")) {
        std::string partitions = pa::state::BuildProductPartitionsJson();
        PaLog("[PA-Services] Served productPartition (%zu bytes)", partitions.size());
        return send(200, ReFixGql::Success("productPartition", partitions));
    }
    if (MatchesOp(operation, query, "currencyType")) {
        return send(200, ReFixGql::Success("currencyType", "\"Usd\""));
    }

    // Cash & Currency Purchases (Steam MicroTxn / Coin Packs)
    if (MatchesOp(operation, query, "createNemoBuckTxn") ||
        MatchesOp(operation, query, "createCashProductTxn") ||
        MatchesOp(operation, query, "createCurrencyTxn") ||
        MatchesOp(operation, query, "createKartCoinTxn") ||
        MatchesOp(operation, query, "createMiniGameCoinTxn")) {
        return send(200, HandleCashPurchaseCreation(operation, query));
    }

    if (MatchesOp(operation, query, "createOrdinaryProductTxn") ||
        MatchesOp(operation, query, "createKartInvProductTxn")) {
        auto entries = ParseProductEntries(query);
        std::string financeJson;
        uint64_t orderId = pa::state::CreateOrdinaryOrder(entries, financeJson);
        std::string opName = MatchesOp(operation, query, "createKartInvProductTxn")
                                 ? "createKartInvProductTxn"
                                 : "createOrdinaryProductTxn";
        std::string dataJson =
            "{\"orderId\":" + ReFixGql::JsonString(std::to_string(orderId)) +
            ",\"receiver\":" + ReFixGql::JsonString(LocalFakeId()) +
            ",\"finance\":" + financeJson +
            ",\"ownItems\":" + ReFixGql::JsonString(pa::state::GetOwnItemsJson()) + "}";
        pa::state::EnqueuePurchaseForSelfWs(orderId);
        PaLog("[PA-Services] Served %s orderId=%llu (%zu item(s))",
              opName.c_str(), (unsigned long long)orderId, entries.size());
        return send(200, ReFixGql::Success(opName, dataJson));
    }

    if (MatchesOp(operation, query, "confirmCashTxn")) {
        std::string orderIdStr = ReFixGql::StringArg(query, "inputOrderId");
        if (orderIdStr.empty()) orderIdStr = ReFixGql::ScalarArg(query, "inputOrderId");
        uint64_t orderId = strtoull(orderIdStr.c_str(), nullptr, 10);
        std::string transId;
        if (!pa::state::ConfirmOrder(orderId, transId)) {
            transId = "refix_tx_" + orderIdStr;
        }
        pa::state::EnqueuePurchaseForSelfWs(orderId);
        PaLog("[PA-Services] Confirmed cash txn orderId=%s -> transId=%s", orderIdStr.c_str(), transId.c_str());
        return send(200, ReFixGql::Success("confirmCashTxn",
            "{\"orderId\":" + ReFixGql::JsonString(orderIdStr) + ",\"transId\":" + ReFixGql::JsonString(transId) + "}"));
    }

    if (MatchesOp(operation, query, "cancelTxn")) {
        std::string orderIdStr = ReFixGql::StringArg(query, "inputOrderId");
        if (orderIdStr.empty()) orderIdStr = ReFixGql::ScalarArg(query, "inputOrderId");
        uint64_t orderId = strtoull(orderIdStr.c_str(), nullptr, 10);
        pa::state::CancelOrder(orderId);
        return send(200, ReFixGql::Success("cancelTxn",
            "{\"orderId\":" + ReFixGql::JsonString(orderIdStr) + ",\"cancelTime\":" + std::to_string((uint64_t)time(nullptr)) + "}"));
    }

    if (MatchesOp(operation, query, "transactionInfo")) {
        std::string orderIdStr = ReFixGql::StringArg(query, "inputOrderId");
        if (orderIdStr.empty()) orderIdStr = ReFixGql::ScalarArg(query, "inputOrderId");
        uint64_t orderId = strtoull(orderIdStr.c_str(), nullptr, 10);
        pa::state::OrderRecord rec;
        std::string status = "SUCCEEDED";
        std::string productsJson = "{}";
        std::string itemsJson = "{}";
        if (pa::state::GetOrder(orderId, rec)) {
            status = rec.status;
            productsJson = rec.productsJson;
            itemsJson = rec.itemsJson;
        }
        PaLog("[PA-Services] transactionInfo orderId=%s -> %s", orderIdStr.c_str(), status.c_str());
        return send(200, ReFixGql::Success("transactionInfo",
            "{\"orderId\":" + ReFixGql::JsonString(orderIdStr) +
            ",\"transactionStatus\":" + ReFixGql::JsonString(status) +
            ",\"products\":" + ReFixGql::JsonString(productsJson) +
            ",\"items\":" + ReFixGql::JsonString(itemsJson) + "}"));
    }

    if (MatchesOp(operation, query, "purchaseForSelfMsg")) {
        std::string orderIdStr = ReFixGql::StringArg(query, "orderId");
        if (orderIdStr.empty()) orderIdStr = ReFixGql::ScalarArg(query, "orderId");
        if (orderIdStr.empty()) orderIdStr = ReFixGql::StringArg(query, "inputOrderId");
        if (orderIdStr.empty()) orderIdStr = ReFixGql::ScalarArg(query, "inputOrderId");
        uint64_t orderId = strtoull(orderIdStr.c_str(), nullptr, 10);
        std::string msgBody = pa::state::BuildPurchaseForSelfMsgBodyJson(orderId);
        PaLog("[PA-Services] Served purchaseForSelfMsg orderId=%s (%zu bytes)", orderIdStr.c_str(), msgBody.size());
        return send(200, ReFixGql::Success("purchaseForSelfMsg", "{\"msgBody\":" + ReFixGql::JsonString(msgBody) + "}"));
    }

    if (MatchesOp(operation, query, "getFriendInfo")) {
        return send(200, ReFixGql::Success("getFriendInfo", "[]"));
    }
    if (MatchesOp(operation, query, "getFriendRoomInfo")) {
        std::string fid = ReFixGql::StringArg(query, "friendId");
        return send(200, ReFixGql::Success("getFriendRoomInfo", pa::rooms::GetFriendRoomInfoJson(fid)));
    }
    if (MatchesOp(operation, query, "getFriendGameState")) {
        return send(200, ReFixGql::Success("getFriendGameState", pa::rooms::GetFriendGameStatesJson()));
    }
    if (MatchesOp(operation, query, "updateGameState")) {
        std::string st = ReFixGql::ScalarArg(query, "state");
        if (st.empty()) st = ReFixGql::StringArg(query, "state");
        std::string mt = ReFixGql::ScalarArg(query, "matchType");
        std::string gmt = ReFixGql::ScalarArg(query, "gameModeType");
        int curMap = atoi(ReFixGql::ScalarArg(query, "curMapId").c_str());
        int startT = atoi(ReFixGql::ScalarArg(query, "gameStartTime").c_str());
        pa::rooms::SetOwnGameState(st, mt, gmt, curMap, startT);
        return send(200, ReFixGql::Success("updateGameState", "{\"ok\":true}"));
    }

    if (query.find("otherAccountsByPlatformId") != std::string::npos ||
        query.find("otherAccountsV2") != std::string::npos) {
        return send(200, HandleOtherAccountsQuery(query, query.find("ByPlatformId") != std::string::npos));
    }

    // Account Full & Partial Account Queries
    if (MatchesOp(operation, query, "accountFull") ||
        MatchesOp(operation, query, "accountMain") ||
        MatchesOp(operation, query, "accountInventory") ||
        MatchesOp(operation, query, "accountSetting") ||
        MatchesOp(operation, query, "accountState")) {
        return send(200, HandleAccountQuery(operation, query));
    }

    // Inventory & Personalization Mutations
    if (MatchesOp(operation, query, "saveEquippedInfo")) {
        std::string hero = ReFixGql::StringArg(query, "hero");
        std::string occ = ReFixGql::StringArg(query, "occupation");
        std::string var = ReFixGql::StringArg(query, "variant");
        if (!hero.empty()) {
            pa::state::EquipForCharacter(hero, occ, var);
            // SaveEquippedInfo also selects the active hero.
            std::string cur = pa::state::GetEquippedInfoJson();
            std::string curSelected = ReFixGql::JsonStringMember(cur, "SelectedHero");
            if (curSelected != hero && !curSelected.empty()) {
                size_t pos = cur.find(ReFixGql::JsonString(curSelected));
                if (pos != std::string::npos) {
                    cur.replace(pos, ReFixGql::JsonString(curSelected).size(), ReFixGql::JsonString(hero));
                    pa::state::SaveEquippedInfoJson(cur);
                }
            }
            PaLog("[PA-Services] saveEquippedInfo hero=%s occ=%s var=%s", hero.c_str(), occ.c_str(), var.c_str());
        } else {
            std::string equipped = ReFixGql::StringArg(query, "equippedInfo");
            if (!equipped.empty()) pa::state::SaveEquippedInfoJson(equipped);
        }
        return send(200, ReFixGql::Success("saveEquippedInfo", "{\"ok\":true}"));
    }
    if (MatchesOp(operation, query, "equipForCharacter")) {
        std::string hero = ReFixGql::StringArg(query, "hero");
        std::string occ = ReFixGql::StringArg(query, "occupation");
        std::string var = ReFixGql::StringArg(query, "variant");
        if (!hero.empty()) {
            pa::state::EquipForCharacter(hero, occ, var);
            PaLog("[PA-Services] equipForCharacter hero=%s occ=%s var=%s", hero.c_str(), occ.c_str(), var.c_str());
        }
        return send(200, ReFixGql::Success("equipForCharacter", "{\"ok\":true}"));
    }
    if (MatchesOp(operation, query, "saveEmote")) {
        std::string emote = ExtractGraphqlListArg(query, "emoteInfo");
        if (emote.empty()) emote = ReFixGql::StringArg(query, "emoteInfo");
        if (!emote.empty()) pa::state::SaveEmoteInfoJson(emote);
        PaLog("[PA-Services] saveEmote (%zu bytes)", emote.size());
        return send(200, ReFixGql::Success("saveEmote", "{\"ok\":true}"));
    }
    if (MatchesOp(operation, query, "saveNemoji")) {
        std::string nemoji = ExtractGraphqlListArg(query, "nemojiInfo");
        if (nemoji.empty()) nemoji = ReFixGql::StringArg(query, "nemojiInfo");
        if (!nemoji.empty()) pa::state::SaveNemojiInfoJson(nemoji);
        PaLog("[PA-Services] saveNemoji (%zu bytes)", nemoji.size());
        return send(200, ReFixGql::Success("saveNemoji", "{\"ok\":true}"));
    }
    if (MatchesOp(operation, query, "changeAvatar")) {
        pa::state::SaveAvatar(
            ReFixGql::StringArg(query, "avatarId"),
            ReFixGql::StringArg(query, "avatarFrameId"),
            ReFixGql::StringArg(query, "playerCardBgId"));
        PaLog("[PA-Services] Updated avatar settings");
        return send(200, ReFixGql::Success("changeAvatar", "{\"isSucceed\":true}"));
    }

    // Kart Inventory & Customization
    if (MatchesOp(operation, query, "accountKartInventory")) {
        return send(200, ReFixGql::Success("accountKartInventory", "[" + BuildAccountKartInventoryObjectJson() + "]"));
    }
    if (MatchesOp(operation, query, "updateEquippedBodyInfo")) {
        auto updates = ParseEquippedBodyInfoListFromQuery(query);
        if (!updates.empty()) pa::state::MergeEquippedBodyInfo(updates);
        PaLog("[PA-Services] updateEquippedBodyInfo (%zu body update(s))", updates.size());
        return send(200, ReFixGql::Success("updateEquippedBodyInfo", BuildAccountKartInventoryObjectJson()));
    }
    if (MatchesOp(operation, query, "updateEquippedSeriesInfo")) {
        auto updates = ParseEquippedSeriesInfoListFromQuery(query);
        if (!updates.empty()) pa::state::MergeEquippedSeriesInfo(updates);
        PaLog("[PA-Services] updateEquippedSeriesInfo (%zu series update(s))", updates.size());
        return send(200, ReFixGql::Success("updateEquippedSeriesInfo", BuildAccountKartInventoryObjectJson()));
    }
    if (MatchesOp(operation, query, "updateLastEquippedSeriesId")) {
        std::string s = ReFixGql::StringArg(query, "lastEquippedSeriesId");
        pa::state::SaveLastEquippedSeriesId(s);
        return send(200, ReFixGql::Success("updateLastEquippedSeriesId", BuildAccountKartInventoryObjectJson()));
    }
    if (MatchesOp(operation, query, "accountKartLevelInfo")) {
        return send(200, ReFixGql::Success("accountKartLevelInfo",
            "[" + pa::state::GetKartLevelInfoJson(LocalFakeId()) + "]"));
    }
    if (MatchesOp(operation, query, "accountKartResearch")) {
        return send(200, ReFixGql::Success("accountKartResearch",
            "[" + pa::state::GetKartResearchJson(LocalFakeId()) + "]"));
    }
    if (MatchesOp(operation, query, "updatePickedResearchingBody")) {
        std::string bid = ReFixGql::StringArg(query, "pickedResearchingBody");
        return send(200, ReFixGql::Success("updatePickedResearchingBody",
            pa::state::UpdatePickedResearchingBody(LocalFakeId(), bid)));
    }
    if (MatchesOp(operation, query, "updatePickedResearchingComp")) {
        auto updates = ParsePickedResearchingCompFromQuery(query);
        return send(200, ReFixGql::Success("updatePickedResearchingComp",
            pa::state::UpdatePickedResearchingComp(LocalFakeId(), updates)));
    }
    if (MatchesOp(operation, query, "transferGeneralRP")) {
        std::string bid = ReFixGql::StringArg(query, "bodyId");
        int32_t rp = atoi(ReFixGql::ScalarArg(query, "generalRP").c_str());
        return send(200, ReFixGql::Success("transferGeneralRP",
            pa::state::TransferGeneralRP(LocalFakeId(), bid, rp)));
    }
    if (MatchesOp(operation, query, "accountKartLastEarnedInfo") ||
        MatchesOp(operation, query, "accountKartLevelLastEarnedInfo")) {
        std::string opName = MatchesOp(operation, query, "accountKartLastEarnedInfo")
                                 ? "accountKartLastEarnedInfo"
                                 : "accountKartLevelLastEarnedInfo";
        return send(200, ReFixGql::Success(opName, "{}"));
    }
    if (MatchesOp(operation, query, "unlockKartPaidLevel")) {
        std::string finJson;
        return send(200, ReFixGql::Success("unlockKartPaidLevel", pa::state::UnlockKartPaidLevel(finJson)));
    }
    if (MatchesOp(operation, query, "purchaseKartLevel")) {
        int32_t fromLvl = atoi(ReFixGql::ScalarArg(query, "fromLevel").c_str());
        int32_t targetLvl = atoi(ReFixGql::ScalarArg(query, "targetLevel").c_str());
        return send(200, ReFixGql::Success("purchaseKartLevel",
            pa::state::PurchaseKartLevel(LocalFakeId(), fromLvl, targetLvl)));
    }
    if (MatchesOp(operation, query, "claimKartLevelRewards")) {
        return send(200, ReFixGql::Success("claimKartLevelRewards",
            pa::state::ClaimKartLevelRewards(LocalFakeId())));
    }

    // Fishing & Seasonal / Events
    if (MatchesOp(operation, query, "getAnniv3Info")) {
        return send(200, ReFixGql::Success("getAnniv3Info",
            "{\"accountId\":" + ReFixGql::JsonString(LocalFakeId()) +
            ",\"anniv3ClaimRewardRecord\":\"\",\"anniv3PersonalContribution\":100,\"anniv3PersonalContributionDelta\":0,\"anniv3GlobalContribution\":1000000,\"timestamp\":" + std::to_string((uint64_t)time(nullptr)) + "}"));
    }
    if (MatchesOp(operation, query, "claimAnniv3Reward") || MatchesOp(operation, query, "compensateAnniv3Reward")) {
        bool isComp = MatchesOp(operation, query, "compensateAnniv3Reward");
        return send(200, ReFixGql::Success(isComp ? "compensateAnniv3Reward" : "claimAnniv3Reward",
            "{\"claimRes\":{\"getReward\":" + std::string(isComp ? "false" : "true") +
            ",\"newItems\":[],\"newItemQty\":[],\"finance\":" + pa::state::GetFinanceJson() +
            ",\"actInfo\":{\"accountId\":" + ReFixGql::JsonString(LocalFakeId()) +
            ",\"anniv3ClaimRewardRecord\":\"\",\"anniv3PersonalContribution\":100,\"anniv3PersonalContributionDelta\":0,\"anniv3GlobalContribution\":1000000,\"timestamp\":" + std::to_string((uint64_t)time(nullptr)) + "}}}"));
    }
    if (MatchesOp(operation, query, "accountFishBackpack") || MatchesOp(operation, query, "accountFishFull")) {
        std::string jfid = ReFixGql::JsonString(LocalFakeId());
        return send(200, ReFixGql::Success("",
            "{\"accountFishBackpack\":[{\"accountId\":" + jfid + ",\"content\":\"{}\",\"slots\":[],\"editTimeMs\":0,\"dbVersion\":1,\"capacity\":20,\"ownedCapItems\":[],\"currentPityFishingCount\":0,\"currentPityIncome\":0,\"currentSpeciesPityCount\":0,\"currentRarityPityCount\":0}]"
            ",\"accountFishingGearBackpack\":[{\"accountId\":" + jfid + ",\"content\":\"{}\",\"editTimeMs\":0,\"dbVersion\":1}]"
            ",\"accountFishCollection\":[{\"accountId\":" + jfid + ",\"fishCollection\":\"{}\",\"editTimeMs\":0,\"dbVersion\":1}]}"));
    }
    if (MatchesOp(operation, query, "seasonMission")) {
        int64_t startTime = (int64_t)time(nullptr) - 3600;
        return send(200, ReFixGql::Success("seasonMission",
            "[{\"partitionId\":\"DailyTask\",\"sortingOrder\":1,\"updatePeriod\":24,\"startTime\":" + std::to_string(startTime) + ",\"partitionType\":1,\"missionList\":[],\"rerollCount\":0}"
            ",{\"partitionId\":\"WeekTask\",\"sortingOrder\":2,\"updatePeriod\":168,\"startTime\":" + std::to_string(startTime) + ",\"partitionType\":1,\"missionList\":[],\"rerollCount\":0}]"));
    }
    if (MatchesOp(operation, query, "kartMission")) {
        std::string partId = ReFixGql::StringArg(query, "partitionId");
        if (partId.empty()) partId = "KartDaily";
        int period = (partId.find("Weekly") != std::string::npos) ? 168 : 24;
        return send(200, ReFixGql::Success("kartMission",
            "{\"partitionId\":" + ReFixGql::JsonString(partId) + ",\"sortingOrder\":1,\"updatePeriod\":" + std::to_string(period) +
            ",\"startTime\":" + std::to_string((int64_t)time(nullptr) - 3600) + ",\"partitionType\":1,\"missionList\":[],\"rerollCount\":0}"));
    }

    if (MatchesOp(operation, query, "lastLoginInfo")) {
        return send(200, ReFixGql::Success("lastLoginInfo",
            "{\"rgn\":\"us-east-1\",\"tsMs\":" + std::to_string((uint64_t)time(nullptr) * 1000ULL) + "}"));
    }
    if (MatchesOp(operation, query, "reportTutorial1Finished")) {
        int64_t ts = pa::state::RecordTutorial1Finished();
        return send(200, ReFixGql::Success("reportTutorial1Finished", "{\"tutorial1FinishTime\":" + std::to_string(ts) + "}"));
    }

    if (MatchesOp(operation, query, "expectation")) {
        std::string gachaId = ReFixGql::StringArg(query, "gachaId");
        return send(200, ReFixGql::Success("expectation", pa::state::GetGachaExpectationJson(gachaId)));
    }
    if (MatchesOp(operation, query, "setExpectation")) {
        std::string gachaId = ReFixGql::StringArg(query, "gachaId");
        std::string itemSn = ReFixGql::StringArg(query, "itemSn");
        return send(200, ReFixGql::Success("setExpectation", pa::state::SetGachaExpectationJson(gachaId, itemSn)));
    }
    if (MatchesOp(operation, query, "oneDraw") || MatchesOp(operation, query, "singleDraw") ||
        MatchesOp(operation, query, "tenDraw") ||
        MatchesOp(operation, query, "singDrawActivityGacha") || MatchesOp(operation, query, "multiDrawActivityGacha")) {
        std::string gachaId = ReFixGql::StringArg(query, "gachaId");
        bool isTen = MatchesOp(operation, query, "tenDraw") || MatchesOp(operation, query, "multiDrawActivityGacha");
        std::string opName = MatchesOp(operation, query, "singDrawActivityGacha") ? "singDrawActivityGacha"
                           : MatchesOp(operation, query, "multiDrawActivityGacha") ? "multiDrawActivityGacha"
                           : isTen ? "tenDraw"
                           : MatchesOp(operation, query, "singleDraw") ? "singleDraw" : "oneDraw";
        std::string res = pa::state::DrawGachaJson(gachaId, isTen ? 10 : 1, false);
        PaLog("[PA-Services] Gacha %s (%s) served", opName.c_str(), gachaId.c_str());
        return send(200, ReFixGql::Success(opName.c_str(), res));
    }

    // Lobby / Matchmaking / Party
    static std::mutex s_lobbyMutex;
    static std::string s_lastMatchPool = "None";
    static int s_lastMatchingMode = 486;
    static std::string s_trackingNumber;
    static uint32_t s_trackingSeq = 0;
    static uint32_t s_ticketSeq = 0;
    static bool s_matchmakingActive = false;
    static uint64_t s_matchmakingStartMs = 0;
    static std::string s_activeTicketId;
    static uint64_t s_lastLobbyQueryMs = 0;

    auto nextLobbyQueryMs = [&]() -> uint64_t {
        uint64_t nowMs = (uint64_t)time(nullptr) * 1000ULL;
        if (nowMs <= s_lastLobbyQueryMs) nowMs = s_lastLobbyQueryMs + 1;
        s_lastLobbyQueryMs = nowMs;
        return nowMs;
    };

    if (MatchesOp(operation, query, "createAndJoinLobby")) {
        std::string mp = ReFixGql::StringArg(query, "matchPool");
        std::string mm = ReFixGql::ScalarArg(query, "matchingMode");
        std::lock_guard<std::mutex> lock(s_lobbyMutex);
        if (!mp.empty()) s_lastMatchPool = mp;
        if (!mm.empty()) s_lastMatchingMode = atoi(mm.c_str());
        uint64_t steamId = Backend() ? Backend()->GetLocalSteamId() : 0;
        uint64_t nowSec = (uint64_t)time(nullptr);
        PaLog("[PA-Services] createAndJoinLobby matchPool=%s matchingMode=%d", s_lastMatchPool.c_str(), s_lastMatchingMode);
        return send(200, ReFixGql::Success("createAndJoinLobby",
            "{\"id\":" + ReFixGql::JsonString("refix_lobby_" + std::to_string(steamId)) +
            ",\"region\":\"us-east-1\",\"createTime\":" + std::to_string(nowSec) +
            ",\"psPlayerSessionId\":\"\",\"playerSessionId\":" + ReFixGql::JsonString("refix_ps_" + std::to_string(steamId)) +
            ",\"gameSessionId\":\"\",\"ip\":\"127.0.0.1\",\"port\":\"7777\",\"punishTimeLeft\":0}"));
    }
    if (MatchesOp(operation, query, "lobbyInfoByAccountId")) {
        uint64_t steamId = Backend() ? Backend()->GetLocalSteamId() : 0;
        std::string inner = "{\"Id\":" + ReFixGql::JsonString("refix_lobby_" + std::to_string(steamId)) + ",\"Region\":\"us-east-1\"}";
        return send(200, ReFixGql::Success("lobbyInfoByAccountId", "{\"data\":" + ReFixGql::JsonString(inner) + "}"));
    }
    if (MatchesOp(operation, query, "lobbyInfo")) {
        uint64_t steamId = Backend() ? Backend()->GetLocalSteamId() : 0;
        uint64_t nowSec = (uint64_t)time(nullptr);
        std::string fid = LocalFakeId();
        std::lock_guard<std::mutex> lock(s_lobbyMutex);
        uint64_t qMs = nextLobbyQueryMs();
        std::string inner =
            "{\"CreateTime\":" + std::to_string(nowSec) + ",\"Owner\":" + ReFixGql::JsonString(fid) +
            ",\"Members\":[" + ReFixGql::JsonString(fid) + "],\"GameState\":\"Idle\",\"Region\":\"us-east-1\""
            ",\"Id\":" + ReFixGql::JsonString("refix_lobby_" + std::to_string(steamId)) +
            ",\"TicketId\":" + ReFixGql::JsonString(s_matchmakingActive ? s_activeTicketId : "") +
            ",\"QueryTimestamp\":" + std::to_string(qMs) +
            ",\"IsXboxOnly\":0,\"IsPlayStationOnly\":0,\"FPInviters\":\"{}\",\"PSPlayerSessionId\":\"\""
            ",\"MatchPool\":" + ReFixGql::JsonString(s_lastMatchPool) +
            ",\"MatchingMode\":" + std::to_string(s_lastMatchingMode) + "}";
        PaLog("[PA-Services] lobbyInfo served (pool=%s mode=%d)", s_lastMatchPool.c_str(), s_lastMatchingMode);
        return send(200, ReFixGql::Success("lobbyInfo", "{\"data\":" + ReFixGql::JsonString(inner) + "}"));
    }
    if (MatchesOp(operation, query, "setLobbyData")) {
        std::string dataStr = ReFixGql::StringArg(query, "data");
        std::lock_guard<std::mutex> lock(s_lobbyMutex);
        std::string mm = ReFixGql::JsonScalarMember(dataStr, "MatchingMode");
        if (mm.empty()) mm = ReFixGql::JsonStringMember(dataStr, "MatchingMode");
        if (!mm.empty()) s_lastMatchingMode = atoi(mm.c_str());
        std::string mp = ReFixGql::JsonStringMember(dataStr, "MatchPool");
        if (!mp.empty()) s_lastMatchPool = mp;
        return send(200, ReFixGql::Success("setLobbyData", "{\"ok\":true}"));
    }
    if (MatchesOp(operation, query, "createPlayerTrackingNumber")) {
        uint64_t steamId = Backend() ? Backend()->GetLocalSteamId() : 0;
        std::lock_guard<std::mutex> lock(s_lobbyMutex);
        if (s_trackingNumber.empty()) {
            uint32_t codeVal = (uint32_t)((steamId ^ (++s_trackingSeq * 0x9e3779b9u)) & 0xFFFFFFu);
            char codeBuf[16] = {};
            snprintf(codeBuf, sizeof(codeBuf), "%06X", codeVal);
            s_trackingNumber = codeBuf;
        }
        PaLog("[PA-Services] createPlayerTrackingNumber -> %s", s_trackingNumber.c_str());
        return send(200, ReFixGql::Success("createPlayerTrackingNumber",
            "{\"playerTrackingNumber\":" + ReFixGql::JsonString(s_trackingNumber) + "}"));
    }
    if (MatchesOp(operation, query, "clearPlayerTrackingNumber")) {
        std::lock_guard<std::mutex> lock(s_lobbyMutex);
        s_trackingNumber.clear();
        return send(200, ReFixGql::Success("clearPlayerTrackingNumber", "{\"ok\":true}"));
    }
    if (MatchesOp(operation, query, "extractTrackingNumber")) {
        std::string tn = ReFixGql::StringArg(query, "playerTrackingNumber");
        std::lock_guard<std::mutex> lock(s_lobbyMutex);
        std::string matched = (!tn.empty() && tn == s_trackingNumber) ? LocalFakeId() : std::string();
        return send(200, ReFixGql::Success("extractTrackingNumber",
            "{\"accountId\":" + ReFixGql::JsonString(matched) + "}"));
    }
    if (MatchesOp(operation, query, "joinLobbyByTrackingNumber")) {
        std::string tn = ReFixGql::StringArg(query, "tn");
        std::lock_guard<std::mutex> lock(s_lobbyMutex);
        if (!tn.empty() && tn == s_trackingNumber) {
            return send(200, "{\"code\":2416,\"message\":\"Already in target lobby\",\"result\":null}");
        }
        return send(200, "{\"code\":2425,\"message\":\"Invalid player tracking number\",\"result\":null}");
    }
    if (MatchesOp(operation, query, "startLobbyMatchmakingV2")) {
        uint64_t steamId = Backend() ? Backend()->GetLocalSteamId() : 0;
        std::lock_guard<std::mutex> lock(s_lobbyMutex);
        s_activeTicketId = "refix_ticket_" + std::to_string(steamId) + "_" + std::to_string(++s_ticketSeq);
        s_matchmakingActive = true;
        s_matchmakingStartMs = GetTickCount64();
        std::string inner = "{\"matchmakingTicket\":{\"TicketId\":" + ReFixGql::JsonString(s_activeTicketId) + "}"
                            ",\"ticketId\":" + ReFixGql::JsonString(s_activeTicketId) +
                            ",\"status\":\"SEARCHING\",\"punishTimeLeft\":0}";
        PaLog("[PA-Services] startLobbyMatchmakingV2 ticket=%s", s_activeTicketId.c_str());
        return send(200, ReFixGql::Success("startLobbyMatchmakingV2", "{\"data\":" + ReFixGql::JsonString(inner) + "}"));
    }
    if (MatchesOp(operation, query, "describeLobbyMatchmaking")) {
        std::lock_guard<std::mutex> lock(s_lobbyMutex);
        std::string status = "CANCELLED";
        std::string reason;
        std::string message;
        if (s_matchmakingActive) {
            uint64_t elapsed = GetTickCount64() - s_matchmakingStartMs;
            if (elapsed < 10000ULL) {
                status = "SEARCHING";
            } else {
                s_matchmakingActive = false;
                status = "TIMED_OUT";
                reason = "NoServerAvailable";
                message = "Online matchmaking servers unavailable";
            }
        }
        std::string inner = "{\"ticketId\":" + ReFixGql::JsonString(s_activeTicketId) +
                            ",\"status\":" + ReFixGql::JsonString(status) +
                            ",\"statusReason\":" + ReFixGql::JsonString(reason) +
                            ",\"statusMessage\":" + ReFixGql::JsonString(message) + "}";
        return send(200, ReFixGql::Success("describeLobbyMatchmaking", "{\"data\":" + ReFixGql::JsonString(inner) + "}"));
    }
    if (MatchesOp(operation, query, "cancelLobbyMatchmaking")) {
        uint64_t steamId = Backend() ? Backend()->GetLocalSteamId() : 0;
        std::lock_guard<std::mutex> lock(s_lobbyMutex);
        s_matchmakingActive = false;
        return send(200, ReFixGql::Success("cancelLobbyMatchmaking",
            "{\"lobbyId\":" + ReFixGql::JsonString("refix_lobby_" + std::to_string(steamId)) +
            ",\"ticketId\":" + ReFixGql::JsonString(s_activeTicketId) +
            ",\"gameSessionConnectionInfo\":\"\",\"chosenSceneIds\":\"\"}"));
    }

    struct StaticOp { const char* name; const char* json; };
    static const StaticOp kStaticOps[] = {
        { "addDefaultFishingStuff", "{\"content\":\"{}\",\"dbVersion\":1,\"editTimeMs\":0}" },
        { "recordShutdown", "{\"totalTime\":3600}" },
        { "getAvoidList", "{\"avoidList\":[],\"nextRefreshTime\":4102444800000}" },
        { "getOrAssignClientRoutings", "[]" },
        { "availableQuestionnaires", "[]" },
        { "getBlacklist", "[]" },
        { "getFriendInvitation", "[]" },
        { "achievementProgressData", "[]" },
        { "achievementPercent", "[]" },
        { "payForChangeName", "{\"currency\":0,\"nemoBuck\":0}" },
        { "leaveExistingLobby", "{\"ok\":true}" },
        { "addLocalPlayer", "{\"ok\":true}" },
        { "removeLocalPlayer", "{\"ok\":true}" },
        { "removeLocalPlayers", "{\"ok\":true}" },
        { "disbandLobby", "{\"ok\":true}" },
        { "fakeMatch", "{\"ok\":true}" },
        { "pingLobby", "{\"ok\":true}" },
        { "getMessage", "{\"messages\":[]}" },
    };
    for (const auto& entry : kStaticOps) {
        if (MatchesOp(operation, query, entry.name)) {
            return send(200, ReFixGql::Success(entry.name, entry.json));
        }
    }

    std::string lowerPath = path;
    for (char& c : lowerPath) c = (char)std::tolower((unsigned char)c);
    std::string lowerOp = operation;
    for (char& c : lowerOp) c = (char)std::tolower((unsigned char)c);

    if (lowerPath.find("matching") != std::string::npos || lowerOp.find("team") != std::string::npos ||
        lowerOp.find("party") != std::string::npos) {
        uint64_t steamId = Backend() ? Backend()->GetLocalSteamId() : 0;
        std::string name = pa::state::StoredDisplayName();
        if (name.empty()) name = "Player";
        std::string fid = LocalFakeId();
        return send(200, ReFixGql::Success(operation.empty() ? "team" : operation,
            "{\"teamId\":\"" + std::to_string(steamId) + "\",\"partyId\":\"" + std::to_string(steamId) + "\""
            ",\"leaderId\":" + ReFixGql::JsonString(fid) + ",\"ownerId\":" + ReFixGql::JsonString(fid) +
            ",\"status\":0,\"isLeader\":true,\"maxMembers\":4"
            ",\"members\":[{\"accountId\":" + ReFixGql::JsonString(fid) + ",\"userId\":" + ReFixGql::JsonString(fid) +
            ",\"displayName\":" + ReFixGql::JsonString(name) + ",\"isLeader\":true,\"isReady\":true,\"seatIndex\":0}],\"code\":0,\"ok\":true}"));
    }

    PaLog("[PA-Services] Fallback success for op='%s' path='%s'", operation.c_str(), path.c_str());
    return send(200, ReFixGql::Success(operation.empty() ? "result" : operation, "{\"ok\":true,\"code\":0}"));
}

} // namespace

void Initialize() {
    if (Backend()) {
        Backend()->RegisterHttpHandler(&HandleHttp, nullptr);
    }
}

ClientConfig LocalClientConfig(const std::string& requestedRegion) {
    ClientConfig config;
    config.gatewayRegion = requestedRegion.empty() ? kDefaultGatewayRegion : requestedRegion;
    uint16_t port = Backend() ? Backend()->GetHttpPort() : 0;
    std::string base = port ? ("http://127.0.0.1:" + std::to_string(port) + "/lambda.partyanimalsgame.com/") : kLocalServiceBase;
    for (const char* field : kServiceUrlFields) {
        config.urls.emplace_back(field, base + field);
    }
    return config;
}

} // namespace pa::services
