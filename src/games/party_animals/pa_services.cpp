#include "pa_services.h"
#include "pa_mod_context.h"
#include "pa_rooms.h"
#include "pa_state.h"
#include "refix_gql.h"
#include <cctype>
#include <ctime>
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
    return operation == name || query.find(name) != std::string::npos;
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

// Parses inputProductInfoList / products arrays from CreateOrdinaryProductTxn or CreateKartInvProductTxn.
// Falls back to inputProductId / productId scalar arguments when only a single item is passed.
std::vector<std::pair<std::string, int32_t>> ParseProductEntries(const std::string& query) {
    std::vector<std::pair<std::string, int32_t>> items;
    size_t pos = 0;
    while (pos < query.size()) {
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
    } else if (hasMeta && !meta.itemId.empty()) {
        extraItems.emplace_back(meta.itemId, meta.quantity * qty);
    }

    bool isOverlayCash = (operation == "createNemoBuckTxn" || operation == "createCashProductTxn");
    uint64_t orderId = pa::state::CreatePendingCashOrder(
        isOverlayCash ? "Steam" : "Ordinary",
        pid.empty() ? operation : pid,
        grantNemo, grantCur, grantKart, grantMini, extraItems);

    if (isOverlayCash && Entitlements()) {
        std::string title = pid.empty() ? "Nemo Bucks Pack" : pid;
        std::string desc = "Party Animals Store Purchase (Order #" + std::to_string(orderId) + ")";
        Entitlements()->PromptMicroTxn(kPartyAnimalsAppId, orderId, title.c_str(), desc.c_str(),
                                       &OnMicroTxnOverlayCallback, (void*)(uintptr_t)orderId);
        PaLog("[PA-Services] %s prompted Steam MicroTxn orderId=%llu product=%s",
              operation.c_str(), (unsigned long long)orderId, pid.c_str());
    } else {
        // Non-Steam cash currency exchanges resolve immediately.
        std::string tx;
        pa::state::ConfirmOrder(orderId, tx);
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
        return send(200, ReFixGql::Success("purchaseForSelfMsg", "{\"msgBody\":\"ok\"}"));
    }

    // Account Full & Partial Account Queries
    if (query.find("accountFull") != std::string::npos ||
        query.find("accountMain") != std::string::npos ||
        query.find("accountInventory") != std::string::npos ||
        query.find("accountSetting") != std::string::npos ||
        query.find("accountState") != std::string::npos) {
        return send(200, HandleAccountQuery(operation, query));
    }

    // Inventory & Personalization Mutations
    if (MatchesOp(operation, query, "saveEquippedInfo")) {
        std::string equipped = ReFixGql::StringArg(query, "equippedInfo");
        if (!equipped.empty()) pa::state::SaveEquippedInfoJson(equipped);
        PaLog("[PA-Services] Saved equippedInfo (%zu bytes)", equipped.size());
        return send(200, ReFixGql::Success("saveEquippedInfo", "{\"ok\":true}"));
    }
    if (MatchesOp(operation, query, "equipForCharacter")) {
        std::string fullEquipped = ReFixGql::StringArg(query, "equippedInfo");
        if (!fullEquipped.empty()) {
            pa::state::SaveEquippedInfoJson(fullEquipped);
        } else {
            pa::state::EquipForCharacter(
                ReFixGql::StringArg(query, "hero"),
                ReFixGql::StringArg(query, "occupation"),
                ReFixGql::StringArg(query, "variant"));
        }
        return send(200, ReFixGql::Success("equipForCharacter", "{\"ok\":true}"));
    }
    if (MatchesOp(operation, query, "saveEmote")) {
        std::string emote = ReFixGql::StringArg(query, "emoteInfo");
        if (!emote.empty()) pa::state::SaveEmoteInfoJson(emote);
        return send(200, ReFixGql::Success("saveEmote", "{\"ok\":true}"));
    }
    if (MatchesOp(operation, query, "saveNemoji")) {
        std::string nemoji = ReFixGql::StringArg(query, "nemojiInfo");
        if (!nemoji.empty()) pa::state::SaveNemojiInfoJson(nemoji);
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
        std::string kartInv =
            "[{\"accountId\":" + ReFixGql::JsonString(LocalFakeId()) +
            ",\"ownKartBody\":\"{}\",\"ownKartComp\":\"{}\""
            ",\"equippedBodyInfo\":" + ReFixGql::JsonString(pa::state::GetEquippedBodyInfoJson()) +
            ",\"equippedSeriesInfo\":" + ReFixGql::JsonString(pa::state::GetEquippedSeriesInfoJson()) +
            ",\"lastEquippedSeriesId\":" + ReFixGql::JsonString(pa::state::GetLastEquippedSeriesId()) +
            ",\"copyTimestamp\":0,\"version\":1}]";
        return send(200, ReFixGql::Success("accountKartInventory", kartInv));
    }
    if (MatchesOp(operation, query, "updateEquippedBodyInfo")) {
        std::string s = ReFixGql::StringArg(query, "equippedBodyInfoList");
        if (!s.empty()) pa::state::SaveEquippedBodyInfoJson(s);
        return send(200, ReFixGql::Success("updateEquippedBodyInfo", "{\"ok\":true}"));
    }
    if (MatchesOp(operation, query, "updateEquippedSeriesInfo")) {
        std::string s = ReFixGql::StringArg(query, "equippedSeriesInfoList");
        if (!s.empty()) pa::state::SaveEquippedSeriesInfoJson(s);
        return send(200, ReFixGql::Success("updateEquippedSeriesInfo", "{\"ok\":true}"));
    }
    if (MatchesOp(operation, query, "updateLastEquippedSeriesId")) {
        std::string s = ReFixGql::StringArg(query, "lastEquippedSeriesId");
        pa::state::SaveLastEquippedSeriesId(s);
        return send(200, ReFixGql::Success("updateLastEquippedSeriesId", "{\"ok\":true}"));
    }
    if (MatchesOp(operation, query, "accountKartLevelInfo")) {
        return send(200, ReFixGql::Success("accountKartLevelInfo",
            "[{\"accountId\":" + ReFixGql::JsonString(LocalFakeId()) +
            ",\"level\":1,\"exp\":0,\"nextExp\":100,\"hasPaidTicket\":false,\"collectedFreeRewards\":\"\",\"collectedPaidRewards\":\"\",\"version\":1}]"));
    }
    if (MatchesOp(operation, query, "accountKartResearch")) {
        return send(200, ReFixGql::Success("accountKartResearch",
            "[{\"accountId\":" + ReFixGql::JsonString(LocalFakeId()) +
            ",\"pickedResearchingBody\":\"\",\"researchingBody\":\"{}\",\"pickedResearchingComp\":\"\",\"researchingComp\":\"{}\",\"generalRP\":0,\"version\":1}]"));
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

    // Lobby / Matchmaking / Party
    if (MatchesOp(operation, query, "createAndJoinLobby")) {
        uint64_t steamId = Backend() ? Backend()->GetLocalSteamId() : 0;
        uint64_t nowSec = (uint64_t)time(nullptr);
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
        std::string inner =
            "{\"CreateTime\":" + std::to_string(nowSec) + ",\"Owner\":" + ReFixGql::JsonString(fid) +
            ",\"Members\":[" + ReFixGql::JsonString(fid) + "],\"GameState\":\"Idle\",\"Region\":\"us-east-1\""
            ",\"Id\":" + ReFixGql::JsonString("refix_lobby_" + std::to_string(steamId)) +
            ",\"TicketId\":\"\",\"QueryTimestamp\":" + std::to_string(nowSec * 1000ULL) +
            ",\"IsXboxOnly\":false,\"IsPlayStationOnly\":false,\"FPInviters\":\"{}\",\"PSPlayerSessionId\":\"\",\"MatchPool\":\"None\",\"MatchingMode\":486}";
        return send(200, ReFixGql::Success("lobbyInfo", "{\"data\":" + ReFixGql::JsonString(inner) + "}"));
    }
    if (MatchesOp(operation, query, "startLobbyMatchmakingV2") || MatchesOp(operation, query, "describeLobbyMatchmaking")) {
        uint64_t steamId = Backend() ? Backend()->GetLocalSteamId() : 0;
        return send(200, ReFixGql::Success(operation.c_str(),
            "{\"ticketId\":" + ReFixGql::JsonString("refix_ticket_" + std::to_string(steamId)) + ",\"status\":\"SEARCHING\"}"));
    }

    struct StaticOp { const char* name; const char* json; };
    static const StaticOp kStaticOps[] = {
        { "addDefaultFishingStuff", "{\"content\":\"{}\",\"dbVersion\":1,\"editTimeMs\":0}" },
        { "recordShutdown", "{\"totalTime\":3600}" },
        { "getAvoidList", "{\"avoidList\":[],\"nextRefreshTime\":4102444800000}" },
        { "getOrAssignClientRoutings", "[]" },
        { "achievementProgressData", "[]" },
        { "achievementPercent", "[]" },
        { "payForChangeName", "{\"currency\":0,\"nemoBuck\":0}" },
        { "leaveExistingLobby", "{\"ok\":true}" },
        { "addLocalPlayer", "{\"ok\":true}" },
        { "removeLocalPlayer", "{\"ok\":true}" },
        { "removeLocalPlayers", "{\"ok\":true}" },
        { "setLobbyData", "{\"ok\":true}" },
        { "disbandLobby", "{\"ok\":true}" },
        { "cancelLobbyMatchmaking", "{\"ok\":true}" },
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
