// State and screens of the ReFix LAN overlay. Everything here runs on the host thread except Post()
// and the dialog wait, which the game threads use.
#pragma once
#include "achievements.h"
#include "overlay_host.h"
#include "overlay_settings.h"
#include "overlay_theme.h"
#include "presence_net.h"
#include "profile_store.h"
#if REFIX_STEAM_LINK
#include "../steam_link/steam_link.h"
#endif

#include <windows.h>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace refix::overlay {

constexpr ULONGLONG kToastFadeMs = 260;
constexpr float kToastWidth = 410.0f;
constexpr float kToastGap = 10.0f;

// Temporary avatar of the profile editor and the serial that refreshes its preview (overlay_ui_profile.cpp).
std::wstring EditorTempAvatarPath();
int NextEditorImageSerial();

// Restores the identity variables the emulator exported (refix_overlay.cpp), for the profile restart.
void RestoreLaunchEnvironment();
std::wstring PickFolder(const wchar_t* title, std::string& error);   // "" when cancelled (overlay_ui_import.cpp)
std::wstring PickProfileFile(bool save, const wchar_t* title, const std::wstring& suggested, std::string& error);

enum class DialogKind { None, FirstRun, Picker };

enum SettingsTab {
    kSettingsGeneral = 0,
    kSettingsNotifications,
    kSettingsAppearance,
    kSettingsSound,
    kSettingsBlu,
    kSettingsEmulation,
    kSettingsGameConfig,
    kSettingsSync,
};

struct EditorState {
    bool open = false;
    bool creating = true;
    bool firstRun = false;
    char name[kMaxNameChars * 4 + 1] = {};
    int stock = 0;
    bool custom = false;
    std::wstring imagePath;          // converted PNG to use as the avatar
    int imageVersion = 0;            // bumps the preview texture
    uint64_t steamId = 0;            // imported (Steam or another ReFix game), 0 = generate
    bool steamIdFromSteam = false;   // the SteamID came from the Steam account
    bool offerNative = false;        // first profile on this PC: may keep the existing saves
    bool native = false;
    std::string error;
    std::string info;
    std::wstring savedId;            // profile written by the last successful save
};

struct Toast {
    enum class Kind { Welcome, Invite, Info, Achievement } kind = Kind::Info;
    std::string title;
    std::string body;
    net::Invite invite;
    ach::Event achievement;          // Kind::Achievement: unlocked, or a progress update
    ULONGLONG born = 0;
    ULONGLONG life = 0;
    bool closing = false;
    ULONGLONG closingAt = 0;
};

inline float ToastHeight(Toast::Kind kind) {
    return ui::S(kind == Toast::Kind::Invite ? 128.0f : kind == Toast::Kind::Achievement ? 92.0f : 84.0f);
}
float ToastHeight(const Toast& t);

// Invitation sent to a player: to which lobby (or connect string) and when.
struct SentInvite {
    ULONGLONG at = 0;
    uint64_t lobby = 0;
    std::string connect;
};

// What the invite button of a player shows.
enum class InviteState {
    Ready,      // can be invited
    Fresh,      // invited a moment ago: "Sent"
    Pending,    // invited, not here yet: can be invited again
    InLobby,    // already in the lobby the invite would be for
    NoLobby,    // nothing to invite to (no lobby, no connect string)
};

struct PlayerRow {
    net::RemotePlayer p;
    bool favorite = false;
    bool sameGame = false;
};

// The player plays this game in a lobby or server this player can join (overlay_ui_main.cpp).
bool CanJoin(const PlayerRow& r, uint64_t localLobby);

class App : public host::Client {
public:
    static App& Get();

    // ---- any thread ----
    void Post(std::function<void()> fn);
    // Blocks the calling (game) thread on the profile window. Returns the chosen profile, or none for guest.
    std::optional<Profile> RunDialog(DialogKind kind);
    void Begin(uint32_t appId, std::optional<Profile> active, bool allowWelcome = true);   // after SteamAPI init
    void SetAppId(uint32_t appId);
    bool Started() const { return started_; }

    // ---- host::Client ----
    host::Mode DesiredMode() override;
    ImVec2 ToastSize() override;
    ImVec2 DialogSize() override;
    void Frame(const host::GameWindow& game, ImVec2 viewport) override;
    void OnHotkey() override;
    void OnModeChanged(host::Mode from, host::Mode to) override;
    void OnCloseRequested() override;

    // ---- host thread: actions used by the screens ----
    void OpenOverlay(bool inviteOnly = false, uint64_t inviteLobby = 0, const std::string& connect = {});
    void CloseOverlay();
    void Join(const net::RemotePlayer& p);
    void Invite(const net::RemotePlayer& p);
    void ToggleFavorite(const net::RemotePlayer& p);
    void OpenUrl(const std::wstring& url);   // system browser; closes the overlay
    void OpenWeb(const std::wstring& url);   // page inside the overlay (system browser as fallback)
    void CloseWeb();
    void RestartWithProfile(const std::wstring& id, bool flushStats = true);
    void RestartGame();
    void DeferProfile(const std::wstring& id);
    void AcceptInvite(const net::Invite& inv);
    bool DeleteProfile(const std::wstring& id);   // false when it is in use somewhere
    void ReloadProfiles();
    void ShowInfo(const std::string& title, const std::string& body);
    void HandleSteamAccountChanged(uint64_t newSteamId);
    void FlushPlaytime();
    bool IsOverlayOpen() const { return overlayOpen_; }
    bool IsInMultiplayerRoom() const;

    // Data for the screens.
    uint32_t appId_ = 0;
    std::optional<Profile> active_;
    std::vector<Profile> profiles_;      // the profiles of this game
    std::vector<Profile> allProfiles_;   // every profile on the PC (unique SteamIDs, import from another game)
    std::vector<PlayerRow> rows_;
    std::map<uint64_t, SentInvite> invitedAt_;
    // ReFix friends in this game with no presence through the Steam tunnel yet (so no row): since when.
    struct FriendWait { ULONGLONG since = 0; bool late = false; };   // late: past the grace, logged once
    std::map<uint64_t, FriendWait> friendWait_;
    uint64_t localLobby_ = 0;
    std::string localConnect_;
    std::wstring gameTitle_;
    uint64_t highlight_ = 0;
    bool inviteOnly_ = false;
    uint64_t inviteLobby_ = 0;
    std::string inviteConnect_;
    EditorState editor_;
    std::wstring pendingSwitch_;     // profile id waiting for the restart confirmation
    std::wstring pendingDelete_;     // profile id waiting for the delete confirmation
    bool deleteUnderstood_ = false;  // "I understand" box of that confirmation
    char filter_[64] = {};
    ImVec2 chipMin_{}, chipMax_{};
    bool popupOpenLastFrame_ = false;   // profile chip in the top bar (anchors its menu)

    struct PendingPurchase {
        bool active = false;
        uint32_t appId = 0;
        uint64_t orderId = 0;
        std::string itemName;
        std::string itemDesc;
        bool isMicroTxn = false;
        std::function<void(bool)> onComplete;
    };
    PendingPurchase pendingPurchase_;
    void OpenPurchasePrompt(uint32_t appId, uint64_t orderId, const std::string& itemName, const std::string& itemDesc, bool isMicroTxn, std::function<void(bool)> onComplete = nullptr);
    void DrawPurchaseModal(ImVec2 viewport);

    struct DisplayConfirm {
        bool active = false;
        settings::Values previous{};
        bool previousCustomized = false;
        settings::Values pending{};
        ULONGLONG deadlineMs = 0;
        static constexpr ULONGLONG kTimeoutMs = 15000;
    };
    DisplayConfirm displayConfirm_;
    HWND appliedDisplayHwnd_ = nullptr;
    ULONGLONG appliedDisplayStartMs_ = 0;
    bool appliedDisplayInitial_ = false;
    bool appliedDisplayDone_ = false;
    void ApplyDisplaySettingsWithConfirm(const settings::Values& newVals);
    void ConfirmDisplaySettings();
    void RevertDisplaySettings();
    void DrawDisplayConfirmModal(ImVec2 viewport);
    bool langRestartPending_ = false;
    bool restartIsEmulation_ = false;
    bool restartToOfficial_ = false;
    std::string langRestartLabel_;
    void DrawLangRestartModal(ImVec2 viewport);
    void ExecutePurchase(bool authorized);

    ui::AvatarRef ProfileAvatar(const Profile& p);
    ui::AvatarRef PlayerAvatar(const net::RemotePlayer& p);
    ui::AvatarRef EditorAvatar();
    std::string LocalName() const;
    const net::RemotePlayer* FindPlayer(uint64_t steamId) const;
    InviteState InviteStateFor(const PlayerRow& row) const;

    // Achievements of this game and profile (overlay_ui_achievements.cpp).
    std::vector<ach::Entry> achievements_;
    uint64_t achVersion_ = 0;
    bool achModalOpen_ = false;
    bool achModalRequested_ = false;
    bool settingsOpen_ = false;
    bool settingsRequested_ = false;
    ULONGLONG settingsOpenedAt_ = 0;
    int settingsSection_ = 0;        // sidebar section open in Settings
    ULONGLONG achModalOpenedAt_ = 0;

private:
    App() = default;
    void DrainPosts();
    void Refresh(const host::GameWindow& game);
    void PublishPresence();
    void PollInvites();
    void PostOverlayActivated(bool active);
    void FinishDialog(std::optional<Profile> result);

    // Screens (overlay_ui_main.cpp / overlay_ui_profile.cpp).
    void DrawOverlay(ImVec2 viewport);
    void DrawTopBar(ImVec2 viewport);
    void DrawCommunity(ImVec2 pos, float width);
    void DrawPlayers(ImVec2 pos, ImVec2 size, bool pickerStyle);
    void DrawPlayerRow(const PlayerRow& row, float width, bool pickerStyle);
    void DrawInvitePicker(ImVec2 viewport);
    void DrawToasts(ImVec2 viewport, bool ownWindow);
    void PollAchievements();
    void DrawAchievementsCard(ImVec2 pos, ImVec2 size);
    void DrawAchievementsModal(ImVec2 viewport);
    void DrawSettingsModal(ImVec2 viewport);   // overlay_ui_settings.cpp
    void DrawOverlayCautionModals(ImVec2 viewport);
    // overlay_ui_friends.cpp: Steam online services switch and the Steam friends card
    bool SteamPanelVisible() const;
    float DrawSteamButton(float right, float cy);   // top bar; returns the new left edge
    float DrawSyncButton(float right, float cy);
    void DrawSteamConfirm();
    void DrawEmulationSettings();
    void DrawSyncSettings();
    void DrawCloudAccounts(const std::wstring& chosen);                      // overlay_ui_settings.cpp
    std::string syncError_;
    bool steamConfirm_ = false;
    void DrawFriends(ImVec2 pos, ImVec2 size);
#if REFIX_STEAM_LINK
    void DrawFriendRow(const steamlink::Friend& fr, float width);
    std::vector<const PlayerRow*> LinkedProfilesFor(const steamlink::Friend& fr) const;
    void DrawLinkedProfileRow(const steamlink::Friend* fr, const PlayerRow& row, float width, bool isSubList);
    const PlayerRow* FriendRow(const steamlink::Friend& fr) const;   // its tunnel presence, if any
#endif
    int DrawWaitingFriends(float width);   // invite picker: ReFix friends in this game not reached yet
    void DrawAchievementToast(ImDrawList* dl, const Toast& t, ImVec2 p0, ImVec2 p1, float alpha);
    ImTextureID AchievementIcon(const ach::Entry& e);
    void DrawProfileMenu();
    void DrawSwitchConfirm();
    void DrawDeleteConfirm();
    void DrawSyncConflictModal();
    void DrawSyncCompareModal();
    void DrawCloudImportModal();
    void DrawLanguageSwitch(ImVec2 rightEdgeCenter);
    void DrawEditorModal();
    void DrawWebModal(ImVec2 viewport);
    bool DrawEditorBody(bool firstRun);   // true when the editor finished (saved or cancelled)
    void DrawDialog(ImVec2 viewport);
    void DrawPicker();
    void BeginEditor(bool creating, bool firstRun = false);
    bool ShouldShowWelcome() const;
    bool SaveEditor();
    void ImportImage();
    void ImportFromSteam();
    void ImportProfile(const std::wstring& id);   // a profile of another game, into this one
    void DrawImportPopup();
    void DrawSteamImportPopup();

    std::mutex postMu_;
    std::vector<std::function<void()>> posts_;
    bool started_ = false;
    bool allowWelcome_ = true;
    bool overlayOpen_ = false;
    float overlayAnim_ = 0.0f;
    ULONGLONG overlayAnimMs_ = 0;
    DialogKind dialog_ = DialogKind::None;
    bool dialogEditing_ = false;
    HANDLE dialogDone_ = nullptr;
    std::optional<Profile> dialogResult_;
    std::deque<Toast> toasts_;
    bool welcomed_ = false;
    ULONGLONG lastNvidiaCheck_ = 0;
    ULONGLONG startedAt_ = 0;
    ULONGLONG lastAudioRestore_ = 0;
    bool audioRestored_ = false;   // the game's audio session was unmuted once after start
    ULONGLONG lastRegAccCheck_ = 0;
    uint32_t lastRegAccount_ = 0;
    bool regAccInit_ = false;
    ULONGLONG lastToastTick_ = 0;    // last frame, to pause notification timers while they cannot be seen
    ULONGLONG lastRefresh_ = 0;
    ULONGLONG lastPlaytimeTick_ = 0;
    uint32_t avatarKey_ = 0;
    std::wstring avatarKeyFor_;
    int profileVersion_ = 0;
    std::wstring webUrl_;            // page of the browser modal
    bool webOpen_ = false;
    bool webOpenRequested_ = false;  // (re)open the modal popup on the next overlay frame
    bool webDrawn_ = false;
    bool focusOverlay_ = false;
    bool importRequested_ = false;      // open "Import from another game" next frame
    bool steamImportRequested_ = false; // open "Import from Steam" next frame
    bool gameNamed_ = false;            // the window title was recorded as this game's name
};

} // namespace refix::overlay
