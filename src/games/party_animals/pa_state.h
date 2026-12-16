#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace pa::state {

struct ProductMeta {
    std::string productId;
    std::string itemId;
    int32_t itemType = 0;
    int32_t priceType = 0;
    int32_t price = 0;
    int32_t quantity = 1;
    int32_t thumbnailType = 0;
    int32_t rarity = 0;
    int32_t acquisitionType = -1;
    bool purchasable = false;
    bool presentable = true;
    bool isKart = false;
    bool hideIfNotOwned = false;
    bool hasValidName = true;
    bool bundleValid = false;
    bool bundleHasOutfit = false;
    bool bundleHasEmote = false;
    bool bundleHasNemoji = false;
    bool bundleHasKart = false;
    std::string thumbnailId;
    std::string thumbnailSize;
    std::string recommendThumbnailId;
    std::string ribbonContentId;
    std::string iconGroup;
    std::string iconAsset;
    std::vector<std::pair<std::string, int32_t>> bundleItems;
};

struct OrderRecord {
    uint64_t orderId = 0;
    std::string orderType = "Ordinary"; // Ordinary | Steam | ...
    std::string status = "PENDING";     // PENDING | SUCCEEDED | FAILED
    std::string productId;
    std::string productsJson = "{}";    // {"pid":{"ProductQuantity":1}}
    std::string itemsJson = "{}";
    int32_t priceType = 0;
    int32_t totalCost = 0;
    int32_t grantNemoBuck = 0;
    int32_t grantCurrency = 0;
    int32_t grantKartCoin = 0;
    int32_t grantMiniGameCoin = 0;
    std::vector<std::pair<std::string, int32_t>> grantItems;
    bool granted = false;
    bool isCash = false;
};

void Initialize();
void SyncRuntimeCatalogOnMainThread();
bool IsRuntimeCatalogReady();

// Profile identity & progression
std::string StoredDisplayName();
bool SaveDisplayName(const std::string& name);
int64_t GetTutorial1FinishTime();
int64_t RecordTutorial1Finished();

// Balances & finance JSON
std::string GetFinanceJson();
void SetBalances(int64_t currency, int64_t nemoBuck, int64_t kartCoin, int64_t miniGameCoin);

// Inventory, equipped loadouts, avatar, emotes, kart
std::string GetAvatarId();
std::string GetAvatarFrameId();
std::string GetPlayerCardBgId();
bool SaveAvatar(const std::string& avatarId, const std::string& frameId, const std::string& cardBgId);

std::string GetOwnItemsJson();
std::string GetOwnKartBodyJson();
std::string GetOwnKartCompJson();
std::string GetEquippedInfoJson();
bool GetEquippedAppearance(std::string& outHero, std::string& outOcc, std::string& outVar);
bool SaveEquippedInfoJson(const std::string& equippedJson);
bool EquipForCharacter(const std::string& heroId, const std::string& occupationId, const std::string& variantId);

std::string GetEmoteInfoJson();
bool SaveEmoteInfoJson(const std::string& emoteJson);
std::string GetNemojiInfoJson();
bool SaveNemojiInfoJson(const std::string& nemojiJson);

std::string GetEquippedBodyInfoJson();
bool SaveEquippedBodyInfoJson(const std::string& bodyJson);
bool MergeEquippedBodyInfo(const std::vector<std::pair<std::string, std::vector<std::string>>>& updates);
std::string GetEquippedSeriesInfoJson();
bool SaveEquippedSeriesInfoJson(const std::string& seriesJson);
bool MergeEquippedSeriesInfo(const std::vector<std::pair<std::string, std::string>>& updates);
std::string GetLastEquippedSeriesId();
bool SaveLastEquippedSeriesId(const std::string& seriesId);
std::string GetKartResearchJson(const std::string& fakeAccountId);
std::string UpdatePickedResearchingBody(const std::string& fakeAccountId, const std::string& bodyId);
std::string UpdatePickedResearchingComp(const std::string& fakeAccountId,
                                        const std::vector<std::pair<std::string, std::string>>& updates);
std::string TransferGeneralRP(const std::string& fakeAccountId, const std::string& bodyId, int32_t rp);
int64_t NextKartInventoryVersion();
std::string GetKartInventoryJson(const std::string& fakeAccountId);
std::string GetKartLevelInfoJson(const std::string& fakeAccountId);
std::string UnlockKartPaidLevel(std::string& outFinanceJson);
std::string PurchaseKartLevel(const std::string& fakeAccountId, int32_t fromLevel, int32_t targetLevel);
std::string ClaimKartLevelRewards(const std::string& fakeAccountId);

// Store catalog & products
bool LookupProduct(const std::string& productId, ProductMeta& out);
std::string BuildProductPartitionsJson();

// Gacha draws & expectation progress
std::string GetGachaExpectationJson(const std::string& gachaId);
std::string SetGachaExpectationJson(const std::string& gachaId, const std::string& itemSn);
std::string DrawGachaJson(const std::string& gachaId, int32_t drawCount, bool useTickets);

// Transactions / Steam MicroTxn / Orders
uint64_t CreatePendingCashOrder(const std::string& orderType,
                                const std::string& productId,
                                int32_t grantNemoBuck,
                                int32_t grantCurrency,
                                int32_t grantKartCoin,
                                int32_t grantMiniGameCoin,
                                const std::vector<std::pair<std::string, int32_t>>& extraItems = {},
                                int32_t priceType = 0,
                                int32_t totalCost = 0);
uint64_t CreateOrdinaryOrder(const std::vector<std::pair<std::string, int32_t>>& products,
                             std::string& outFinanceJson);
bool ConfirmOrder(uint64_t orderId, std::string& outTransId);
bool CancelOrder(uint64_t orderId);
bool GetOrder(uint64_t orderId, OrderRecord& out);

// Main-thread dispatch queues for purchase authorization & WebSocket completion
void EnqueueSteamMicroTxnAuth(uint64_t orderId, bool approved);
bool PopSteamMicroTxnAuth(uint64_t& outOrderId, bool& outApproved);
void EnqueuePurchaseForSelfWs(uint64_t orderId);
bool PopPurchaseForSelfWs(uint64_t& outOrderId);
std::string BuildPurchaseForSelfMsgBodyJson(uint64_t orderId);

} // namespace pa::state
