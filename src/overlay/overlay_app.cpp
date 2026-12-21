#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include "overlay_app.h"
#include "game_actions/overlay_actions.h"
#include "avatar_image.h"
#include "overlay_i18n.h"
#include "overlay_text.h"
#include "overlay_web.h"
#include "overlay_sound.h"
#include "overlay_ui_mods.h"
#include "../imgui/imgui_internal.h"
#include "save_swap.h"
#include "refix_overlay.h"
#include "overlay_settings.h"
#include "nvidia_reflex_block.h"
#include "../source_main_thread_queue.h"

#include "../include/steam/steam_api.h"
#include "../unreal_steam_emu.h"
#include "../steam_p2p_hook.h"
#if REFIX_STEAM_LINK
#include "../steam_link/steam_link.h"
#endif
#include "../lan_core/refix_lan_core.h"
#include "../mods/mod_host.h"
#include "../gc/lan_rooms.h"
#include "../photon/pn_p2p.h"

#include <shellapi.h>
#include <algorithm>

extern void ReFixLog(const char* fmt, ...);

namespace refix::overlay {
namespace {

void CopyToClipboardUtf8(const std::string& utf8) {
    if (utf8.empty()) return;
    const int wlen = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, nullptr, 0);
    if (wlen <= 0) return;
    if (!OpenClipboard(nullptr)) return;
    EmptyClipboard();
    HGLOBAL hg = GlobalAlloc(GMEM_MOVEABLE, (size_t)wlen * sizeof(wchar_t));
    if (hg) {
        if (wchar_t* dst = static_cast<wchar_t*>(GlobalLock(hg))) {
            MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, dst, wlen);
            GlobalUnlock(hg);
            SetClipboardData(CF_UNICODETEXT, hg);
        } else {
            GlobalFree(hg);
        }
    }
    CloseClipboard();
}

std::string ExtractInviteRoomCode(const std::string& connect) {
    if (connect.empty()) return {};
    size_t start = 0;
    while (start < connect.size() && (connect[start] == ' ' || connect[start] == '\t')) ++start;
    size_t end = connect.size();
    while (end > start && (connect[end - 1] == ' ' || connect[end - 1] == '\t')) --end;
    const std::string trimmed = connect.substr(start, end - start);
    if (trimmed.empty()) return {};

    auto startsWithNoCase = [&](const char* prefix, std::string& rest) -> bool {
        const size_t plen = std::strlen(prefix);
        if (trimmed.size() <= plen) return false;
        for (size_t i = 0; i < plen; ++i) {
            if (std::tolower((unsigned char)trimmed[i]) != std::tolower((unsigned char)prefix[i])) return false;
        }
        rest = trimmed.substr(plen);
        return !rest.empty();
    };

    std::string rest;
    if (startsWithNoCase("refix_photon:", rest) ||
        startsWithNoCase("refix_room:", rest) ||
        startsWithNoCase("room:", rest) ||
        startsWithNoCase("code:", rest)) {
        return rest;
    }

    if (trimmed.size() >= 4 && trimmed.size() <= 16 && trimmed[0] != '-' && trimmed[0] != '+') {
        bool validCode = true;
        for (unsigned char c : trimmed) {
            if (!(std::isalnum(c) || c == '-' || c == '_')) {
                validCode = false;
                break;
            }
        }
        if (validCode) return trimmed;
    }
    return {};
}

std::wstring ApplyDisplayModeToCommandLine(const std::wstring& originalCmd) {
    const auto& s = settings::Get();
    std::wstring cmd = originalCmd;
    auto stripArg = [&](const std::wstring& arg, bool hasValue) {
        size_t pos = 0;
        std::wstring lower = cmd;
        for (wchar_t& c : lower) c = (wchar_t)towlower(c);
        std::wstring larg = arg;
        for (wchar_t& c : larg) c = (wchar_t)towlower(c);
        while ((pos = lower.find(larg, pos)) != std::wstring::npos) {
            if ((pos == 0 || lower[pos - 1] == L' ') &&
                (pos + larg.size() == lower.size() || lower[pos + larg.size()] == L' ')) {
                size_t end = pos + larg.size();
                if (hasValue && end < lower.size() && lower[end] == L' ') {
                    while (end < lower.size() && lower[end] == L' ') end++;
                    while (end < lower.size() && lower[end] != L' ') end++;
                }
                while (end < lower.size() && lower[end] == L' ') end++;
                cmd.erase(pos, end - pos);
                lower = cmd;
                for (wchar_t& c : lower) c = (wchar_t)towlower(c);
            } else {
                pos += larg.size();
            }
        }
    };

    stripArg(L"-fullscreen", false);
    stripArg(L"-full", false);
    stripArg(L"-windowed", false);
    stripArg(L"-window", false);
    stripArg(L"-sw", false);
    stripArg(L"-noborder", false);
    stripArg(L"-w", true);
    stripArg(L"-h", true);
    stripArg(L"-screen-fullscreen", true);
    stripArg(L"-screen-width", true);
    stripArg(L"-screen-height", true);
    stripArg(L"-popupwindow", false);
    stripArg(L"-borderless", false);

    if (s.displayMode == settings::DisplayMode::Fullscreen) {
        cmd += L" -fullscreen -screen-fullscreen 1";
    } else if (s.displayMode == settings::DisplayMode::FullscreenWindowed) {
        cmd += L" -windowed -noborder -popupwindow -screen-fullscreen 0 -borderless";
    } else if (s.displayMode == settings::DisplayMode::Windowed) {
        cmd += L" -windowed -w " + std::to_wstring(s.windowWidth) + L" -h " + std::to_wstring(s.windowHeight);
        cmd += L" -screen-fullscreen 0 -screen-width " + std::to_wstring(s.windowWidth) + L" -screen-height " + std::to_wstring(s.windowHeight);
        cmd += L" -ResX=" + std::to_wstring(s.windowWidth) + L" -ResY=" + std::to_wstring(s.windowHeight);
    }
    return cmd;
}

constexpr ULONGLONG kRefreshMs = 300;
constexpr ULONGLONG kTunnelGraceMs = 15000;   // presence every 2 s; a new Steam P2P session takes a few seconds
constexpr ULONGLONG kNvidiaCheckMs = 200;
constexpr ULONGLONG kWelcomeMs = 6500;
constexpr ULONGLONG kInviteToastMs = 20000;
constexpr ULONGLONG kInfoToastMs = 4500;
constexpr ULONGLONG kInviteFreshMs = 8000;      // "Sent", then the invite can be sent again
constexpr ULONGLONG kInvitePendingMs = 60000;   // after this a player who did not come counts as not invited

std::string Lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return (char)tolower(c); });
    return s;
}

bool IsSameGame(uint32_t a, const std::string& nameA, uint32_t b, const std::string& nameB) {
    if (a != 0 && a != 480 && b != 0 && b != 480) {
        if (a == b) return true;
        const auto& ids = refix::mods::GameAppIds();
        bool hasA = std::find(ids.begin(), ids.end(), a) != ids.end();
        bool hasB = std::find(ids.begin(), ids.end(), b) != ids.end();
        return hasA && hasB;
    }
    const std::string ka = settings::NormalizeCrossplayKey(nameA);
    const std::string kb = settings::NormalizeCrossplayKey(nameB);
    return !ka.empty() && !kb.empty() && ka == kb;
}

} // namespace

App& App::Get() {
    static App app;
    return app;
}

void App::Post(std::function<void()> fn) {
    {
        std::lock_guard<std::mutex> lock(postMu_);
        posts_.push_back(std::move(fn));
    }
    host::Wake();
}

void App::DrainPosts() {
    std::vector<std::function<void()>> todo;
    {
        std::lock_guard<std::mutex> lock(postMu_);
        todo.swap(posts_);
    }
    for (auto& fn : todo) fn();
}

std::optional<Profile> App::RunDialog(DialogKind kind) {
    dialogDone_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    Post([this, kind] {
        ReloadProfiles();
        dialog_ = kind;
        dialogEditing_ = kind == DialogKind::FirstRun;
        if (dialogEditing_) BeginEditor(true);
    });
    if (!host::Start(this)) {
        CloseHandle(dialogDone_);
        dialogDone_ = nullptr;
        return std::nullopt;
    }
    host::Wake();
    while (true) {
        DWORD waitRes = MsgWaitForMultipleObjectsEx(1, &dialogDone_, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        if (waitRes == WAIT_OBJECT_0) {
            break;
        }
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                PostQuitMessage((int)msg.wParam);
                break;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    CloseHandle(dialogDone_);
    dialogDone_ = nullptr;
    return dialogResult_;
}

void App::FinishDialog(std::optional<Profile> result) {
    dialogResult_ = std::move(result);
    dialog_ = DialogKind::None;
    dialogEditing_ = false;
    editor_.open = false;
    if (dialogDone_) SetEvent(dialogDone_);
}

void App::Begin(uint32_t appId, std::optional<Profile> active, bool allowWelcome) {
    // Ensure a previous muted exit/restart never leaves the Windows Audio session muted.
    sound::SetProcessAudioMute(false);
    lastPlaytimeTick_ = GetTickCount64();
    startedAt_ = lastPlaytimeTick_;
#if REFIX_STEAM_LINK
    steamlink::SetAccountChangedCallback([](uint64_t newSteamId) {
        App::Get().HandleSteamAccountChanged(newSteamId);
    });
    const auto tCfg = settings::GetEosTunnelConfig();
    if (steamlink::SteamInstalled() && tCfg.tunnelMode != settings::OnlineTunnelMode::EosByo) {
        steamlink::ProbeLicenses(appId, settings::GetBridgeSettings().customAppId);
    }
#endif
    Post([this, appId, active, allowWelcome] {
        appId_ = appId;
        active_ = active;
        allowWelcome_ = allowWelcome;
        ReloadProfiles();
        if (!settings::Get().uiSounds) sound::SetEnabled(false);   // the player muted them in the settings
        started_ = true;
    });
    if (!host::Start(this)) return;
    host::EnableHotkey();
    net::Start();
}

void App::SetAppId(uint32_t appId) {
    Post([this, appId] {
        if (appId_ != appId) {
            appId_ = appId;
            PublishPresence();
        }
    });
}

host::Mode App::DesiredMode() {
    if (dialog_ != DialogKind::None) return host::Mode::Dialog;
    if (!started_) return host::Mode::Hidden;
    if (overlayOpen_ || overlayAnim_ > 0.005f) return host::Mode::Overlay;
    if (AnyModHudOpen()) return host::Mode::Overlay;
    const host::GameWindow gw = host::CurrentGame();
    if (!toasts_.empty() && gw.foreground) return host::Mode::Toast;
    return host::Mode::Hidden;
}

ImVec2 App::ToastSize() {
    float h = 0;
    for (const Toast& t : toasts_) h += ToastHeight(t) + ui::S(kToastGap);
    return ImVec2(ui::S(kToastWidth) + ui::S(16), std::max(h, ui::S(kToastGap)) + ui::S(12));
}

ImVec2 App::DialogSize() {
    if (dialog_ == DialogKind::Picker && !dialogEditing_) return ImVec2(ui::S(620), ui::S(660));
    return ImVec2(ui::S(540), ui::S(720));
}

void App::OnHotkey() {
    if (dialog_ != DialogKind::None || !started_) return;
    if (overlayOpen_) CloseOverlay();
    else OpenOverlay();
}

bool App::IsInMultiplayerRoom() const {
    if (UnrealSteamEmu::Overlay_LocalLobby().lobbyId != 0 || UnrealSteamEmu::GetActiveLobbyID() != 0) return true;
    if (refix::rooms::Current() != 0) return true;
    if (ReFixPhotonP2P::InRoom()) return true;
    return false;
}

void App::OnModeChanged(host::Mode from, host::Mode to) {
    const auto& s = settings::Get();
    if (to == host::Mode::Overlay) {
        const bool inRoom = IsInMultiplayerRoom();
        if (s.openBehavior == settings::GameOpenBehavior::KeepActive) {
            sound::SetProcessAudioMute(false);
            host::SetGamePaused(false);
        } else if (s.openBehavior == settings::GameOpenBehavior::Mute) {
            sound::SetProcessAudioMute(true);
            host::SetGamePaused(false);
        } else if (s.openBehavior == settings::GameOpenBehavior::Pause) {
            if (!inRoom) {
                sound::SetProcessAudioMute(true);
                PostOverlayActivated(true);
                const host::GameWindow gw = host::CurrentGame();
                if (gw.hwnd) PostMessageW(gw.hwnd, WM_ACTIVATEAPP, FALSE, (LPARAM)GetCurrentThreadId());
                host::SetGamePaused(true);
            } else {
                sound::SetProcessAudioMute(false);
                host::SetGamePaused(false);
            }
        }
    } else if (from == host::Mode::Overlay) {
        sound::SetProcessAudioMute(false);
        host::SetGamePaused(false);
        if (s.openBehavior == settings::GameOpenBehavior::Pause) {
            PostOverlayActivated(false);
            const host::GameWindow gw = host::CurrentGame();
            if (gw.hwnd) PostMessageW(gw.hwnd, WM_ACTIVATEAPP, TRUE, (LPARAM)GetCurrentThreadId());
        }
    }
}

void App::OnCloseRequested() {
    if (dialog_ != DialogKind::None) FinishDialog(std::nullopt);
    else CloseOverlay();
}

void App::PostOverlayActivated(bool active) {
    GameOverlayActivated_t cb = {};
    cb.m_bActive = active ? 1 : 0;
    cb.m_bUserInitiated = true;
    cb.m_nAppID = appId_;
    cb.m_dwOverlayPID = GetCurrentProcessId();
    UnrealSteamEmu::PostCallback(GameOverlayActivated_t::k_iCallback, &cb, sizeof(cb));
}

bool App::ShouldShowWelcome() const {
    if (!allowWelcome_ || inviteOnly_ || pendingPurchase_.active || settingsOpen_ || editor_.open || !pendingSwitch_.empty())
        return false;
    if (active_ && !active_->guest) return false;
    if (!profiles_.empty()) return false;
    return !profiles::IsWelcomeDismissed(profiles::GameKey());
}

void App::OpenOverlay(bool inviteOnly, uint64_t inviteLobby, const std::string& connect) {
    if (!started_) return;
    if (!overlayOpen_) {
        focusOverlay_ = true;
        sound::Play(sound::Cue::Open);
        ReloadProfiles();   // another ReFix game may have created or changed profiles meanwhile
    }
    overlayOpen_ = true;
    overlayAnimMs_ = GetTickCount64();
    inviteOnly_ = inviteOnly;
    inviteLobby_ = inviteLobby;
    inviteConnect_ = connect;
    filter_[0] = '\0';
    if (editor_.open && editor_.firstRun && !profiles_.empty()) {
        editor_.open = false;
    }
    if (ShouldShowWelcome()) {
        BeginEditor(true, true);
    }
    host::Wake();
}

void App::CloseOverlay() {
    if (overlayOpen_) {
        sound::Play(sound::Cue::Close);
        // Release audio mute and game pause immediately when closing so gameplay resumes at once during fade-out.
        sound::SetProcessAudioMute(false);
        host::SetGamePaused(false);
    }
    if (webOpen_) webOpenRequested_ = true;   // the page is still there when the overlay reopens
    overlayOpen_ = false;
    overlayAnimMs_ = GetTickCount64();
    inviteOnly_ = false;
    highlight_ = 0;
    host::Wake();
}

std::string App::LocalName() const {
    const char* n = UnrealSteamEmu::GetPersonaName();
    return n ? n : "";
}

const net::RemotePlayer* App::FindPlayer(uint64_t steamId) const {
    for (const PlayerRow& r : rows_) {
        if (r.p.steamId == steamId) return &r.p;
    }
    return nullptr;
}

void App::Refresh(const host::GameWindow& game) {
    const ULONGLONG now = GetTickCount64();
    if (now - lastRefresh_ < kRefreshMs) return;
    lastRefresh_ = now;
    if (active_ && !active_->guest && lastPlaytimeTick_ != 0 && now - lastPlaytimeTick_ >= 60000) {
        const uint64_t deltaSec = (now - lastPlaytimeTick_) / 1000;
        lastPlaytimeTick_ += deltaSec * 1000;
        const std::wstring gKey = profiles::GameKey();
        profiles::AddPlaytime(active_->id, deltaSec, gKey);
        active_->playtimeSeconds += deltaSec;
        for (auto& g : active_->games) {
            if (_wcsicmp(g.key.c_str(), gKey.c_str()) == 0) { g.playtimeSeconds += deltaSec; break; }
        }
    }
    if (!game.title.empty() && game.title != gameTitle_) {
        gameTitle_ = game.title;
        const std::string utf8Title = ToUtf8(gameTitle_);
        const std::string crossplayKey = settings::NormalizeCrossplayKey(utf8Title);
        refix::lan::ILanCore::Get().SetCrossplayKey(crossplayKey);
#if REFIX_STEAM_LINK
        steamlink::SetLocalGameName(utf8Title);   // friends see which game you play
        steamlink::SetCrossplayBucket(crossplayKey);
#endif
    }
    // The window title names this game better than its exe ("Left 4 Dead" for left4dead.exe).
    if (!gameNamed_ && active_ && !active_->guest && !gameTitle_.empty()) {
        gameNamed_ = true;
        Profile p = *active_;
        if (profiles::AddGame(p, profiles::GameKey(), gameTitle_) && profiles::Save(p)) {
            active_ = p;
            ReloadProfiles();
        }
    }
    const UnrealSteamEmu::OverlayLobbyInfo lobby = UnrealSteamEmu::Overlay_LocalLobby();
    localLobby_ = lobby.lobbyId;
    localConnect_ = UnrealSteamEmu::Overlay_ConnectString();

    std::vector<PlayerRow> rows;
    const std::string localGameName = ToUtf8(gameTitle_);
    for (net::RemotePlayer& p : net::Players()) {
        PlayerRow r;
        r.sameGame = IsSameGame(p.appId, p.game, appId_, localGameName);
        r.favorite = active_ && std::find(active_->favorites.begin(), active_->favorites.end(), p.steamId) !=
                                    active_->favorites.end();
        r.p = std::move(p);
        rows.push_back(std::move(r));
    }
    std::sort(rows.begin(), rows.end(), [](const PlayerRow& a, const PlayerRow& b) {
        if (a.favorite != b.favorite) return a.favorite;
        if (a.sameGame != b.sameGame) return a.sameGame;
        return Lower(a.p.name) < Lower(b.p.name);
    });
    rows_ = std::move(rows);

    // Steam shows these friends in ReFix (rich presence), but invite and join need their presence through the tunnel.
    std::map<uint64_t, FriendWait> waiting;
#if REFIX_STEAM_LINK
    for (const steamlink::Friend& f : steamlink::Friends()) {
        if (!f.refix || !IsSameGame(f.appId, f.gameName, appId_, localGameName) || FriendRow(f)) continue;
        auto it = friendWait_.find(f.steamId);
        FriendWait w = it != friendWait_.end() ? it->second : FriendWait{ now, false };
        if (!w.late && now - w.since >= kTunnelGraceMs) {
            w.late = true;
            ReFixLog("[Overlay] Steam friend %llu plays this game with ReFix, but nothing came from them through the Steam tunnel in %llu s",
                     (unsigned long long)f.steamId, (unsigned long long)((now - w.since) / 1000));
        }
        waiting[f.steamId] = w;
    }
#endif
    friendWait_ = std::move(waiting);
    PublishPresence();
}

void App::PublishPresence() {
    net::Presence p;
    p.steamId = UnrealSteamEmu::GetLocalSteamID();
    p.appId = appId_;
    p.name = LocalName();
    p.game = ToUtf8(gameTitle_);
    p.avatarKind = net::AvatarKind::Stock;
    p.avatarKey = active_ ? (uint32_t)active_->stockAvatar : 0;
    if (active_ && active_->customAvatar) {
        const std::wstring stamp = active_->id + L":" + std::to_wstring(profileVersion_);
        if (avatarKeyFor_ != stamp) {
            avatarKeyFor_ = stamp;
            avatarKey_ = 0;
            std::vector<uint8_t> jpeg;
            if (image::EncodeJpeg(profiles::AvatarPath(active_->id), image::kNetAvatarSize, jpeg)) {
                avatarKey_ = net::Crc32(jpeg.data(), jpeg.size());
                net::SetLocalAvatar(avatarKey_, std::move(jpeg));
            }
        }
        if (avatarKey_) {
            p.avatarKind = net::AvatarKind::Custom;
            p.avatarKey = avatarKey_;
        }
    }
    const UnrealSteamEmu::OverlayLobbyInfo lobby = UnrealSteamEmu::Overlay_LocalLobby();
    p.lobbyId = lobby.lobbyId;
    p.joinable = lobby.joinable;
    p.members = (uint8_t)std::min<uint32_t>(lobby.members, 255);
    p.maxMembers = (uint8_t)std::min<uint32_t>(lobby.maxMembers, 255);
    p.connect = localConnect_;
#if REFIX_STEAM_LINK
    p.steamOnlineId = (steamlink::SteamState() == steamlink::State::Online) ? steamlink::LocalSteamId() : 0;
#endif
    net::SetLocal(p);
}

void App::PollInvites() {
    const std::string localGameName = ToUtf8(gameTitle_);
    for (const net::Invite& inv : net::TakeInvites()) {
        const net::RemotePlayer* from = FindPlayer(inv.from);
        const std::string who = from ? from->name : i18n::T("A player", "Un jugador");
        const std::string invGame = !inv.gameName.empty() ? inv.gameName : (from ? from->game : std::string());
        const bool showToast = settings::Get().inviteToasts;   // the game gets the invite either way
        if (!IsSameGame(inv.appId, invGame, appId_, localGameName)) {
            ShowInfo(who + i18n::T(" invited you", " te invita"), i18n::T("to a match of another game.", "a una partida de otro juego."));
            continue;
        }
        if (from && from->ip != 0) {
            SteamP2PHook::RegisterOverlayEndpoint(inv.from, from->ip, from->port);
        }
        if (inv.lobbyId) {
            UnrealSteamEmu::PreseedInviteLobby(inv.lobbyId, inv.from, inv.connect);
            LobbyInvite_t cb = {};
            cb.m_ulSteamIDUser = inv.from;
            cb.m_ulSteamIDLobby = inv.lobbyId;
            cb.m_ulGameID = appId_;
            UnrealSteamEmu::PostCallback(LobbyInvite_t::k_iCallback, &cb, sizeof(cb));
        }
        if (!showToast) continue;
        Toast t;
        t.kind = Toast::Kind::Invite;
        t.title = who;
        t.body = i18n::T("invited you to their match", "te invita a su partida");
        t.invite = inv;
        t.born = GetTickCount64();
        t.life = kInviteToastMs;
        toasts_.push_back(std::move(t));
        sound::Play(sound::Cue::Notify);
        ReFixLog("[Overlay] Invite from %llu (lobby %llu)", (unsigned long long)inv.from, (unsigned long long)inv.lobbyId);
    }
}

void App::ShowInfo(const std::string& title, const std::string& body) {
    // Feedback to something done in the open overlay always shows; notices while playing follow the setting.
    if (!overlayOpen_ && !settings::Get().otherToasts) return;
    Toast t;
    t.kind = Toast::Kind::Info;
    t.title = title;
    t.body = body;
    t.born = GetTickCount64();
    t.life = kInfoToastMs;
    toasts_.push_back(std::move(t));
}

void App::HandleSteamAccountChanged(uint64_t newSteamId) {
#if REFIX_STEAM_LINK
    const uint32_t curApp = appId_;
    if (newSteamId == 0) {
        const bool wasOfficial = settings::IsOfficialServersActive();
        settings::SetSteamOnline(false);
        settings::SetOfficialServersActive(false);
        steamlink::SetMaskAppId(0);
        Post([wasOfficial] {
            if (wasOfficial) {
                App::Get().langRestartPending_ = true;
                App::Get().restartIsEmulation_ = true;
                App::Get().restartToOfficial_ = false;
                App::Get().langRestartLabel_ = i18n::T("Steam signed out", "Sesión de Steam cerrada");
            }
            App::Get().ShowInfo(
                i18n::T("Steam signed out", "Sesión de Steam cerrada"),
                i18n::T("ReFix Online (Steam bridge) stopped because no Steam account is signed in.",
                        "ReFix Online (puente de Steam) se detuvo porque no hay sesión iniciada en Steam."));
        });
        return;
    }

    settings::BridgeSettings bs = settings::GetBridgeSettings();
    uint32_t targetBridge = settings::EffectiveBridgeAppId(curApp);
    steamlink::LicenseProbe probe;
    steamlink::ProbeLicensesSync(curApp, bs.customAppId, probe);
    const std::string accDisplay = probe.steamName.empty()
        ? std::to_string(newSteamId)
        : (probe.steamName + " (" + std::to_string(newSteamId) + ")");

    if (targetBridge != 480) {
        const bool owned = probe.steamSignedIn &&
                           ((targetBridge == curApp && probe.currentGameOwned) ||
                            (targetBridge == bs.customAppId && probe.customAppOwned));
        if (!owned) {
            const uint32_t oldBridge = targetBridge;
            bs.mode = settings::BridgeMode::Spacewar;
            settings::SetBridgeSettings(bs);
            settings::SetOfficialServersActive(false);
            targetBridge = 480;
            Post([oldBridge, accDisplay] {
                const std::string en = "Account " + accDisplay + " has no license for AppID " + std::to_string(oldBridge) +
                                       ". Switched bridge to Spacewar (480) and restarted.";
                const std::string es = "La cuenta " + accDisplay + " no tiene licencia para AppID " + std::to_string(oldBridge) +
                                       ". Se cambió el puente a Spacewar (480) y se reinició.";
                App::Get().ShowInfo(
                    i18n::T("Steam account changed", "Cuenta de Steam cambiada"),
                    i18n::T(en.c_str(), es.c_str()));
            });
        } else {
            Post([accDisplay] {
                const std::string en = "Active account " + accDisplay + ": license verified. ReFix Online restarted.";
                const std::string es = "Cuenta activa " + accDisplay + ": licencia verificada. ReFix Online reiniciado.";
                App::Get().ShowInfo(
                    i18n::T("Steam account changed", "Cuenta de Steam cambiada"),
                    i18n::T(en.c_str(), es.c_str()));
            });
        }
    } else {
        Post([] {
            App::Get().ShowInfo(
                i18n::T("Steam account changed", "Cuenta de Steam cambiada"),
                i18n::T("ReFix Online restarted on the new Steam account.",
                        "ReFix Online reiniciado en la nueva cuenta de Steam."));
        });
    }

    const bool useOfficial = (curApp != 0 && curApp != 480 && targetBridge == curApp &&
                              bs.mode == settings::BridgeMode::CurrentGame && bs.officialServers &&
                              settings::IsOfficialServersActive());
    steamlink::SetBridgeAppId(useOfficial ? curApp : 480);
    steamlink::SetMaskAppId((!useOfficial && targetBridge != 480) ? targetBridge : 0);
    steamlink::SetLocalGame(curApp);
    steamlink::Enable();
#else
    (void)newSteamId;
#endif
}

void App::Frame(const host::GameWindow& game, ImVec2 viewport) {
    // The web view is a child window: it shows only while last frame drew the browser modal.
    web::SetVisible(webDrawn_);
    webDrawn_ = false;
    DrainPosts();
    const ULONGLONG now = GetTickCount64();
    // NVIDIA App's overlay (its "Alt+Z" notice at game start, stats, Reflex indicator) stays off while this game or
    // ours is in front ("foreground" covers both: the ReFix overlay is a window of the game process). From the first
    // frame, not only once the game started Steam: the notice comes with the game's window.
    if (now - lastNvidiaCheck_ >= kNvidiaCheckMs) {
        lastNvidiaCheck_ = now;
        SetNvidiaOverlayHidden(settings::Get().blockReflex && game.foreground);
        // Windows remembers a mute: a game closed while muted starts muted, and audio engines like FMOD/Vivox
        // can register additional sessions seconds after startup. Keep unmuting while closed for the first 25s.
        if (!overlayOpen_ && (!audioRestored_ || (startedAt_ && now - startedAt_ < 25000 && now - lastAudioRestore_ >= 1000))) {
            lastAudioRestore_ = now;
            if (sound::SetProcessAudioMute(false)) audioRestored_ = true;
        }
    }
    if (started_) {
        Refresh(game);
        PollInvites();
        PollAchievements();
        PollNvidiaReflexHooks();
        if (overlayOpen_) {
            const auto& beh = settings::Get();
            if (beh.openBehavior == settings::GameOpenBehavior::KeepActive) {
                sound::SetProcessAudioMute(false);
                host::SetGamePaused(false);
            } else if (beh.openBehavior == settings::GameOpenBehavior::Mute) {
                sound::SetProcessAudioMute(true);
                host::SetGamePaused(false);
            } else if (beh.openBehavior == settings::GameOpenBehavior::Pause) {
                const bool shouldPause = !IsInMultiplayerRoom();
                sound::SetProcessAudioMute(shouldPause);
                host::SetGamePaused(shouldPause);
            }
        }
#if REFIX_STEAM_LINK
        if (now - lastRegAccCheck_ >= 2500) {
            lastRegAccCheck_ = now;
            const uint32_t curAcc = steamlink::ActiveRegistryAccountId();
            if (!regAccInit_) {
                regAccInit_ = true;
                lastRegAccount_ = curAcc;
            } else if (curAcc != lastRegAccount_) {
                lastRegAccount_ = curAcc;
                if (steamlink::GetState() == steamlink::State::Off) {
                    const settings::BridgeSettings bs = settings::GetBridgeSettings();
                    steamlink::ProbeLicenses(appId_, bs.customAppId);
                }
            }
            if (!settings::IsBridgeOwner()) {
                bool promoted = false;
                if (settings::TryClaimBridgeOwnership(&promoted) && promoted) {
                    const settings::BridgeSettings bs = settings::GetBridgeSettings();
                    const uint32_t selected = settings::EffectiveBridgeAppId(appId_);
                    const steamlink::LicenseProbe probe = steamlink::GetLicenseProbe();
                    const bool owned = (selected == 480) ||
                        (probe.done && !probe.probing && probe.steamSignedIn &&
                         ((selected == appId_ && probe.currentGameOwned) ||
                          (selected == bs.customAppId && probe.customAppOwned)));
                    const uint32_t nextMask = (owned && selected != 0 && selected != 480) ? selected : 0;
                    settings::SetOfficialServersActive(false);
                    steamlink::SetBridgeAppId(480);
                    steamlink::SetMaskAppId(nextMask);
                    ReFixLog("[Overlay] Bridge ownership promoted to this instance (mask=%u, official=off)",
                             nextMask);
                    if (nextMask != 0) {
                        ShowInfo(
                            i18n::T("Bridge slot acquired", "Control de puente adquirido"),
                            i18n::T("Spacewar (480) + selected game mask active. Official servers stay disabled for promoted instances.",
                                    "Spacewar (480) + máscara del juego activa. Los servidores oficiales quedan desactivados en instancias promovidas."));
                    }
                }
            }
            const settings::BridgeSettings bs = settings::GetBridgeSettings();
            const uint32_t curBridge = settings::IsBridgeOwner() ? settings::EffectiveBridgeAppId(appId_) : 480u;
            if (curBridge != 480) {
                const steamlink::LicenseProbe probe = steamlink::GetLicenseProbe();
                if (probe.done && !probe.probing && probe.steamSignedIn) {
                    const bool owned = (curBridge == appId_ && probe.currentGameOwned) ||
                                       (curBridge == bs.customAppId && probe.customAppOwned);
                    if (!owned) {
                        settings::BridgeSettings fallback = bs;
                        fallback.mode = settings::BridgeMode::Spacewar;
                        settings::SetBridgeSettings(fallback);
                        steamlink::SetMaskAppId(0);
                        steamlink::SetBridgeAppId(480);
                        ShowInfo(
                            i18n::T("Steam account changed", "Cuenta de Steam cambiada"),
                            i18n::T("No license detected for the configured bridge AppID. Reverted to Spacewar (480).",
                                    "No se detectó licencia para el AppID puente configurado. Se volvió a Spacewar (480)."));
                    }
                }
            }
        }
#endif
        constexpr ULONGLONG kDisplayInitDelayMs = 4500;
        constexpr ULONGLONG kDisplayLateCheckMs = 10000;
        if (dialog_ == DialogKind::None && game.hwnd && !game.minimized &&
            !displayConfirm_.active &&
            (game.client.right - game.client.left) >= 320 &&
            (game.client.bottom - game.client.top) >= 240 &&
            settings::HasSavedDisplay()) {
            if (game.hwnd != appliedDisplayHwnd_) {
                appliedDisplayHwnd_ = game.hwnd;
                appliedDisplayStartMs_ = now;
                appliedDisplayInitial_ = false;
                appliedDisplayDone_ = false;
            } else if (!appliedDisplayInitial_ && now - appliedDisplayStartMs_ >= kDisplayInitDelayMs) {
                appliedDisplayInitial_ = true;
                const settings::Values& disp = settings::Get();
                if (settings::ShouldAutoApplyDisplay(game.hwnd, disp.displayMode) &&
                    !settings::WindowMatchesDisplay(game.hwnd, disp) &&
                    settings::ApplyDisplayToWindow(game.hwnd, disp)) {
                    ReFixLog("[Overlay] Applied overlay display mode=%d (%dx%d) after startup delay to HWND %p",
                             (int)disp.displayMode, disp.windowWidth, disp.windowHeight, (void*)game.hwnd);
                }
            } else if (appliedDisplayInitial_ && !appliedDisplayDone_ &&
                       now - appliedDisplayStartMs_ >= kDisplayLateCheckMs) {
                appliedDisplayDone_ = true;
                const settings::Values& disp = settings::Get();
                if (settings::ShouldAutoApplyDisplay(game.hwnd, disp.displayMode) &&
                    !settings::WindowMatchesDisplay(game.hwnd, disp) &&
                    settings::ApplyDisplayToWindow(game.hwnd, disp)) {
                    ReFixLog("[Overlay] Applied overlay display mode=%d (%dx%d) on late init check to HWND %p",
                             (int)disp.displayMode, disp.windowWidth, disp.windowHeight, (void*)game.hwnd);
                }
            }
        }
        if (!welcomed_ && game.hwnd && game.foreground) {
            welcomed_ = true;
            if (settings::Get().welcomeToast) {
                Toast t;
                t.kind = Toast::Kind::Welcome;
                t.born = now;
                t.life = kWelcomeMs;
                toasts_.push_back(std::move(t));
            }
        }
    }
    // A notification's time only runs while it can be seen (game in front or overlay open): one that arrives
    // while the game is in the background still gets its full time on screen.
    const bool toastsVisible = overlayOpen_ || game.foreground;
    if (!toastsVisible && lastToastTick_ && now > lastToastTick_) {
        for (Toast& t : toasts_) {
            if (!t.closing) t.born += now - lastToastTick_;
        }
    }
    lastToastTick_ = now;
    for (Toast& t : toasts_) {
        // Notifications posted later in this frame have born > now: unsigned "now - born" would wrap and close them.
        if (!t.closing && now > t.born && now - t.born > t.life) { t.closing = true; t.closingAt = now; }
    }
    while (!toasts_.empty() && toasts_.front().closing && now - toasts_.front().closingAt > kToastFadeMs)
        toasts_.pop_front();
    toasts_.erase(std::remove_if(toasts_.begin(), toasts_.end(),
                                 [&](const Toast& t) { return t.closing && now - t.closingAt > kToastFadeMs; }),
                  toasts_.end());

    if (displayConfirm_.active && now >= displayConfirm_.deadlineMs) {
        RevertDisplaySettings();
    }

    {
        refix::IRefixServices& svc = refix::GetRefixServices();
        ImGui::GetAllocatorFunctions(&svc.imgui_alloc, &svc.imgui_free, &svc.imgui_alloc_user_data);
        svc.imgui_context = ImGui::GetCurrentContext();
    }
    if (viewport.x <= 0 || viewport.y <= 0) return;
    const float animDt = overlayAnimMs_ ? (float)(std::min<ULONGLONG>(50, now > overlayAnimMs_ ? now - overlayAnimMs_ : 0)) : 16.0f;
    overlayAnimMs_ = now;
    if (overlayOpen_) {
        overlayAnim_ = std::min(1.0f, overlayAnim_ + animDt / 150.0f);
        if (overlayAnim_ < 1.0f) host::Wake();
    } else if (overlayAnim_ > 0.0f) {
        overlayAnim_ = std::max(0.0f, overlayAnim_ - animDt / 120.0f);
        if (overlayAnim_ > 0.0f) host::Wake();
    }
    if (dialog_ != DialogKind::None) DrawDialog(viewport);
    else if (overlayOpen_ || overlayAnim_ > 0.005f) DrawOverlay(viewport);
    else DrawToasts(viewport, true);
    if (ui::AnyModalAnimating()) host::Wake();

    DrawModHuds(viewport);
    for (const auto& modal : refix::overlay::OverlayActionsRegistry::Get().GetModals()) {
        modal.renderFn(viewport.x, viewport.y);
    }
    // Keyboard/controller focus moved to another item this frame (never set by the mouse).
    if (ImGui::GetCurrentContext()->NavJustMovedToId != 0 && (overlayOpen_ || dialog_ != DialogKind::None))
        sound::Play(sound::Cue::Move);
}

void App::Join(const net::RemotePlayer& p) {
    if (p.ip != 0) {
        SteamP2PHook::RegisterOverlayEndpoint(p.steamId, p.ip, p.port);
    }

    if (refix::rooms::OwnsRoom(p.steamId)) {
        refix::rooms::Join(p.steamId);
        ShowInfo(i18n::T("Joined room", "Te uniste a la sala"), p.name);
        CloseOverlay();
        return;
    }
    uint64_t peerR = refix::rooms::PeerRoom(p.steamId);
    if (peerR != 0) {
        refix::rooms::Join(peerR);
        ShowInfo(i18n::T("Joined room", "Te uniste a la sala"), p.name);
        CloseOverlay();
        return;
    }

    uint64_t targetLobbyId = p.lobbyId;
    if (targetLobbyId == 0) {
        // Search in LanCore for an active lobby owned by p.steamId
        auto allLobbies = refix::lan::ILanCore::Get().Lobby().GetAllKnownLobbies();
        for (const auto& l : allLobbies) {
            auto pInfo = refix::lan::ILanCore::Get().Peers().FindByPeerId(l.ownerPeerId);
            if (pInfo && pInfo->externalId.numericId == p.steamId) {
                targetLobbyId = UnrealSteamEmu::EnsureSteamLobbyID(l.lobbyId);
                if (targetLobbyId != 0) {
                    ReFixLog("[Overlay] Join: Resolved lobby %llu (coreId='%s') from LanCore for owner %llu",
                             targetLobbyId, l.lobbyId.c_str(), p.steamId);
                    break;
                }
            }
        }
    }

    const std::string eosLobbyId = (targetLobbyId != 0)
        ? UnrealSteamEmu::GetSyntheticEosBridgeLobbyId(targetLobbyId)
        : std::string();
    const bool hasNativeSteamLobby = (targetLobbyId != 0 && eosLobbyId.empty());
    bool dispatchRichPresence = false;
    if (hasNativeSteamLobby) {
        UnrealSteamEmu::ResetResidualLobbyState(targetLobbyId);
        UnrealSteamEmu::PreseedInviteLobby(targetLobbyId, p.steamId, p.connect);
        GameLobbyJoinRequested_t cb = {};
        cb.m_steamIDLobby = CSteamID(targetLobbyId);
        cb.m_steamIDFriend = CSteamID(p.steamId);
        UnrealSteamEmu::PostCallback(GameLobbyJoinRequested_t::k_iCallback, &cb, sizeof(cb));
        const bool hasJoinReq = UnrealSteamEmu::HasClientCallback(GameLobbyJoinRequested_t::k_iCallback);
        const bool hasLobbyEnter = UnrealSteamEmu::HasClientCallback(LobbyEnter_t::k_iCallback);
        if (!hasJoinReq && hasLobbyEnter) {
            UnrealSteamEmu::Matchmaking_JoinLobby(targetLobbyId);
        } else if (!hasJoinReq && !hasLobbyEnter) {
            if (!p.connect.empty()) {
                dispatchRichPresence = true;
            } else {
                ShowInfo(i18n::T("Join in-game", "Únete desde el juego"),
                         i18n::T("Select the room in the game lobby list.",
                                 "Elige la sala en la lista del juego."));
            }
        }
    } else if (!p.connect.empty() || (!eosLobbyId.empty() && eosLobbyId != "__eos_bridge__")) {
        dispatchRichPresence = true;
    }

    if (dispatchRichPresence) {
        const std::string effectiveConnect = !p.connect.empty() ? p.connect : eosLobbyId;
        constexpr const char* kPhotonPrefix = "refix_photon:";
        const std::string roomCode = ExtractInviteRoomCode(effectiveConnect);
        if (effectiveConnect.rfind(kPhotonPrefix, 0) == 0 && !roomCode.empty()) {
            ReFixPhotonP2P::RegisterRoomHost(roomCode, p.steamId);
        }
        const std::string& connectPayload = roomCode.empty() ? effectiveConnect : roomCode;
        GameRichPresenceJoinRequested_t cb = {};
        cb.m_steamIDFriend = CSteamID(p.steamId);
        strncpy_s(cb.m_rgchConnect, connectPayload.c_str(), _TRUNCATE);
        UnrealSteamEmu::PostCallback(GameRichPresenceJoinRequested_t::k_iCallback, &cb, sizeof(cb));
        if (!roomCode.empty()) {
            CopyToClipboardUtf8(roomCode);
            ShowInfo(i18n::T("Room code copied", "Código de sala copiado"),
                     std::string(i18n::T("Paste it in Join Room: ", "Pégalo en Unirse a sala: ")) + roomCode);
        }
    } else if (!hasNativeSteamLobby && p.ip != 0) {
        // Direct IP connect without rich presence connect string: queue to main thread (satisfies R5)
        char ipBuf[64];
        snprintf(ipBuf, sizeof(ipBuf), "connect %u.%u.%u.%u:%u",
                 (p.ip >> 24) & 0xFF, (p.ip >> 16) & 0xFF, (p.ip >> 8) & 0xFF, p.ip & 0xFF,
                 p.port != 0 ? p.port : 27015);
        std::string cmd = ipBuf;
        refix::source::MainThreadQueue::Enqueue([cmd]() {
            ExecuteEngineClientCommand(cmd.c_str());
        });
    }
    ReFixLog("[Overlay] Join requested: player %llu lobby %llu (resolved %llu) connect='%s'",
             (unsigned long long)p.steamId, (unsigned long long)p.lobbyId, (unsigned long long)targetLobbyId, p.connect.c_str());
    CloseOverlay();
}

InviteState App::InviteStateFor(const PlayerRow& row) const {
    if (ReFixPhotonP2P::PeerInLocalRoom(row.p.steamId)) return InviteState::InLobby;
    const uint64_t room = refix::rooms::Current();
    if (room != 0) {
        if (refix::rooms::PeerRoom(row.p.steamId) == room) return InviteState::InLobby;
        auto it = invitedAt_.find(row.p.steamId);
        if (it != invitedAt_.end() && it->second.lobby == room) {
            const ULONGLONG age = GetTickCount64() - it->second.at;
            if (age < kInviteFreshMs) return InviteState::Fresh;
            return age < kInvitePendingMs ? InviteState::Pending : InviteState::Ready;
        }
        return InviteState::Ready;
    }
    const uint64_t lobby = inviteOnly_ && inviteLobby_ ? inviteLobby_ : localLobby_;
    const std::string& connect = inviteOnly_ && !inviteConnect_.empty() ? inviteConnect_ : localConnect_;
    if (lobby != 0 && row.p.lobbyId == lobby) return InviteState::InLobby;
    if (lobby == 0 && connect.empty()) return InviteState::NoLobby;
    auto it = invitedAt_.find(row.p.steamId);
    // An invite to an earlier lobby does not count for this one.
    if (it == invitedAt_.end() || it->second.lobby != lobby || it->second.connect != connect) return InviteState::Ready;
    const ULONGLONG age = GetTickCount64() - it->second.at;
    if (age < kInviteFreshMs) return InviteState::Fresh;
    return age < kInvitePendingMs ? InviteState::Pending : InviteState::Ready;
}

void App::Invite(const net::RemotePlayer& p) {
    const uint64_t room = refix::rooms::Current();
    if (room != 0) {
        if (refix::rooms::PeerRoom(p.steamId) == room) return;
        if (net::SendInvite(p.steamId, room, "refix:room")) {
            invitedAt_[p.steamId] = SentInvite{ GetTickCount64(), room, "refix:room" };
            sound::Play(sound::Cue::Notify);
        } else {
            sound::Play(sound::Cue::Denied);
            ShowInfo(i18n::T("Could not send the invite", "No se pudo enviar la invitación"),
                     i18n::T("The player is no longer reachable.", "El jugador ya no está accesible."));
        }
        return;
    }
    const std::string connect = inviteOnly_ && !inviteConnect_.empty() ? inviteConnect_ : localConnect_;
    uint64_t lobby = inviteOnly_ && inviteLobby_ ? inviteLobby_ : localLobby_;
    if (lobby == 0 && connect.empty()) {
        lobby = UnrealSteamEmu::Matchmaking_CreateLobby(1 /* k_ELobbyTypePublic */, 5);
        localLobby_ = lobby;
    }
    if (lobby == 0 && connect.empty()) return;
    if (lobby != 0 && p.lobbyId == lobby) return;   // already there
    if (net::SendInvite(p.steamId, lobby, connect)) {
        invitedAt_[p.steamId] = SentInvite{ GetTickCount64(), lobby, connect };
    } else {
        sound::Play(sound::Cue::Denied);
        ShowInfo(i18n::T("Could not send the invite", "No se pudo enviar la invitación"),
                 i18n::T("The player is no longer on the LAN.", "El jugador ya no está en la LAN."));
    }
}

void App::ToggleFavorite(const net::RemotePlayer& p) {
    if (!active_ || active_->guest) {
        ShowInfo(i18n::T("Create a profile", "Crea un perfil"),
                 i18n::T("to keep favourite players.", "para guardar jugadores favoritos."));
        return;
    }
    auto& fav = active_->favorites;
    auto it = std::find(fav.begin(), fav.end(), p.steamId);
    if (it != fav.end()) fav.erase(it);
    else fav.push_back(p.steamId);
    profiles::Save(*active_);
    lastRefresh_ = 0;
}

void App::OpenWeb(const std::wstring& url) {
    if (url.rfind(L"https://", 0) != 0 && url.rfind(L"http://", 0) != 0) return;
    if (!web::Open(host::Window(), url)) {
        OpenUrl(url);
        return;
    }
    if (!overlayOpen_) OpenOverlay();
    webUrl_ = url;
    webOpen_ = true;
    webOpenRequested_ = true;
}

void App::CloseWeb() {
    webOpen_ = false;
    webOpenRequested_ = false;
    web::Close();
}

void App::OpenUrl(const std::wstring& url) {
    if (url.rfind(L"https://", 0) != 0 && url.rfind(L"http://", 0) != 0) return;
    ShellExecuteW(nullptr, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    CloseOverlay();
}

void App::DeferProfile(const std::wstring& id) {
    profiles::SetLastProfileId(id, profiles::GameKey());
    pendingSwitch_.clear();
    ShowInfo(i18n::T("Profile saved", "Perfil guardado"),
             i18n::T("It will be used the next time you open the game.", "Se usará la próxima vez que abras el juego."));
}

void App::FlushPlaytime() {
    if (!active_ || active_->guest || lastPlaytimeTick_ == 0) return;
    const ULONGLONG now = GetTickCount64();
    if (now <= lastPlaytimeTick_) return;
    const uint64_t deltaSec = (now - lastPlaytimeTick_) / 1000;
    if (deltaSec > 0) {
        lastPlaytimeTick_ = now;
        const std::wstring gKey = profiles::GameKey();
        profiles::AddPlaytime(active_->id, deltaSec, gKey);
        active_->playtimeSeconds += deltaSec;
        for (auto& g : active_->games) {
            if (_wcsicmp(g.key.c_str(), gKey.c_str()) == 0) { g.playtimeSeconds += deltaSec; break; }
        }
    }
}

void App::RestartWithProfile(const std::wstring& id, bool flushStats) {
    host::SetGamePaused(false);
    sound::SetProcessAudioMute(false);
    FlushPlaytime();
    profiles::SetLastProfileId(id, profiles::GameKey());
    RestoreLaunchEnvironment();
    // Clear identity overrides so the newly chosen profile takes effect even if a proxy DLL populated them earlier.
    for (const wchar_t* key : { L"REFIX_STEAM_ID", L"REFIX_STEAMID", L"SteamID", L"SteamId",
                                L"REFIX_STEAM_PERSONA_NAME", L"SteamPersonaName", L"REFIX_USERNAME", L"REFIX_USER_NAME" }) {
        SetEnvironmentVariableW(key, nullptr);
    }
    SetEnvironmentVariableW(L"REFIX_PROFILE_ID", id.c_str());
    SetEnvironmentVariableW(L"REFIX_RESTART_PID", std::to_wstring(GetCurrentProcessId()).c_str());
    wchar_t exe[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring cmd = ApplyDisplayModeToCommandLine(GetCommandLineW());
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessW(exe, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        ShowInfo(i18n::T("Could not restart", "No se pudo reiniciar"),
                 i18n::T("Close and open the game to use the profile.", "Cierra y abre el juego para usar el perfil."));
        return;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    ReFixLog("[Overlay] Restarting with profile %s", ToUtf8(id).c_str());
    if (flushStats) UnrealSteamEmu::FlushUserStats();
    TerminateProcess(GetCurrentProcess(), 0);
}

void App::RestartGame() {
    host::SetGamePaused(false);
    sound::SetProcessAudioMute(false);
    FlushPlaytime();
    RestoreLaunchEnvironment();
    SetEnvironmentVariableW(L"REFIX_RESTART_PID", std::to_wstring(GetCurrentProcessId()).c_str());
    wchar_t exe[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring cmd = ApplyDisplayModeToCommandLine(GetCommandLineW());
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessW(exe, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        ShowInfo(i18n::T("Could not restart", "No se pudo reiniciar"),
                 i18n::T("Please restart the game manually.", "Por favor reinicia el juego manualmente."));
        return;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    ReFixLog("[Overlay] Restarting game for overlay settings change");
    UnrealSteamEmu::FlushUserStats();
    TerminateProcess(GetCurrentProcess(), 0);
}

void App::ApplyDisplaySettingsWithConfirm(const settings::Values& newVals) {
    displayConfirm_.previous = settings::Get();
    displayConfirm_.previousCustomized = settings::HasSavedDisplay();
    displayConfirm_.pending = newVals;
    const HWND gw = host::CurrentGame().hwnd;
    if (settings::ApplyDisplayToWindow(gw, newVals)) {
        ReFixLog("[Overlay] Applied display mode=%d (%dx%d, perGame=%d) to HWND %p; awaiting confirmation",
                 (int)newVals.displayMode, newVals.windowWidth, newVals.windowHeight,
                 newVals.perGameDisplay ? 1 : 0, (void*)gw);
    }
    displayConfirm_.active = true;
    displayConfirm_.deadlineMs = GetTickCount64() + DisplayConfirm::kTimeoutMs;
    host::Wake();
}

void App::ConfirmDisplaySettings() {
    if (!displayConfirm_.active) return;
    settings::Set(displayConfirm_.pending);
    settings::MarkDisplayCustomized(true);
    appliedDisplayHwnd_ = host::CurrentGame().hwnd;
    appliedDisplayInitial_ = true;
    appliedDisplayDone_ = true;
    displayConfirm_.active = false;
    ReFixLog("[Overlay] Display settings confirmed by user (perGame=%d, custom=1)",
             displayConfirm_.pending.perGameDisplay ? 1 : 0);
}

void App::RevertDisplaySettings() {
    if (!displayConfirm_.active) return;
    const HWND gw = host::CurrentGame().hwnd;
    settings::ApplyDisplayToWindow(gw, displayConfirm_.previous);
    settings::Set(displayConfirm_.previous);
    settings::MarkDisplayCustomized(displayConfirm_.previousCustomized);
    displayConfirm_.active = false;
    ReFixLog("[Overlay] Reverted display settings to previous mode=%d (%dx%d)",
             (int)displayConfirm_.previous.displayMode,
             displayConfirm_.previous.windowWidth,
             displayConfirm_.previous.windowHeight);
}

bool App::DeleteProfile(const std::wstring& id) {
    if ((active_ && active_->id == id) || !profiles::Remove(id)) {
        sound::Play(sound::Cue::Denied);
        ShowInfo(i18n::T("Could not delete the profile", "No se pudo eliminar el perfil"),
                 i18n::T("It is in use in a game right now.", "Ahora mismo se está usando en un juego."));
        return false;
    }
    saves::ForgetOwner(id);
    ReloadProfiles();
    ++profileVersion_;
    return true;
}

void App::AcceptInvite(const net::Invite& inv) {
    if (inv.connect == "refix:room" || (inv.lobbyId != 0 && refix::rooms::OwnsRoom(inv.lobbyId))) {
        uint64_t targetRoom = inv.lobbyId != 0 ? inv.lobbyId : inv.from;
        refix::rooms::Join(targetRoom);
        const net::RemotePlayer* from = FindPlayer(inv.from);
        std::string who = from ? from->name : i18n::T("A player", "Un jugador");
        ShowInfo(i18n::T("Joined room", "Te uniste a la sala"), who);
        CloseOverlay();
        return;
    }
    if (inv.lobbyId != 0) {
        UnrealSteamEmu::PreseedInviteLobby(inv.lobbyId, inv.from, inv.connect);
    }
    const net::RemotePlayer* from = FindPlayer(inv.from);
    net::RemotePlayer p;
    if (from) {
        p = *from;
    } else {
        p.steamId = inv.from;
        p.lobbyId = inv.lobbyId;
        p.connect = inv.connect;
    }
    if (inv.lobbyId != 0) p.lobbyId = inv.lobbyId;
    if (!inv.connect.empty()) p.connect = inv.connect;
    Join(p);
}

void App::ReloadProfiles() {
    allProfiles_ = profiles::LoadAll();
    profiles_ = profiles::ForGame(allProfiles_, profiles::GameKey());
}

void App::ImportProfile(const std::wstring& id) {
    auto it = std::find_if(allProfiles_.begin(), allProfiles_.end(), [&](const Profile& p) { return p.id == id; });
    if (it == allProfiles_.end()) return;
    Profile p = *it;
    profiles::AddGame(p, profiles::GameKey(), gameTitle_.empty() ? profiles::DefaultGameName() : gameTitle_);
    if (!profiles::Save(p)) {
        sound::Play(sound::Cue::Denied);
        ShowInfo(i18n::T("Could not import the profile", "No se pudo importar el perfil"),
                 i18n::T("Its folder in %APPDATA%\\ReFix could not be written.", "No se pudo escribir su carpeta en %APPDATA%\\ReFix."));
        return;
    }
    if (profiles::IsSteamProfile(p)) profiles::ClearSteamProfileDeleted(p.steamId);
    ReFixLog("[Overlay] Profile %s imported from another game", ToUtf8(p.id).c_str());
    ReFixOverlay::InvalidateAvatar(p.steamId);
    ReloadProfiles();
    editor_.open = false;
    if (dialog_ != DialogKind::None) {
        dialogEditing_ = false;
        if (profiles::TryLock(p.id)) FinishDialog(p);   // play with it right away
    } else {
        pendingSwitch_ = p.id;                          // restart into it, after the confirmation
    }
}

ui::AvatarRef App::ProfileAvatar(const Profile& p) {
    ui::AvatarRef a;
    a.stock = p.stockAvatar;
    a.steam = profiles::IsSteamProfile(p);
    if (!p.customAvatar) return a;
    const std::string key = "p:" + ToUtf8(p.id) + ":" + std::to_string(profileVersion_);
    const std::wstring path = profiles::AvatarPath(p.id);
    a.texture = host::Texture(key, [&](image::Rgba& img) { return image::LoadFile(path, img); });
    return a;
}

ui::AvatarRef App::PlayerAvatar(const net::RemotePlayer& p) {
    ui::AvatarRef a;
#if REFIX_STEAM_LINK
    uint64_t sid = p.steamOnlineId != 0 ? p.steamOnlineId : p.steamId;
    if (sid == 0 && steamlink::IsVirtual(p.ip)) {
        sid = steamlink::SteamIdOf(p.ip);
    }
    const steamlink::Friend* matchedFr = nullptr;
    for (const auto& fr : steamlink::Friends()) {
        if ((sid != 0 && fr.steamId == sid) || (!p.name.empty() && _stricmp(fr.name.c_str(), p.name.c_str()) == 0)) {
            matchedFr = &fr;
            break;
        }
    }
    if (matchedFr && matchedFr->avatar > 0) {
        const std::string key = "sf:" + std::to_string(matchedFr->steamId) + ":" + std::to_string(matchedFr->avatar);
        if (host::HasTexture(key)) {
            a.texture = host::Texture(key, nullptr);
            return a;
        }
        image::Rgba img;
        if (steamlink::AvatarRgba(matchedFr->avatar, img.width, img.height, img.pixels)) {
            a.texture = host::Texture(key, [&](image::Rgba& out) { out = std::move(img); return true; });
            return a;
        }
    }
#endif
    if (p.avatarKind == net::AvatarKind::Stock) {
        a.stock = (int)(p.avatarKey % (uint32_t)ui::StockCount());
        return a;
    }
    a.stock = (int)(p.steamId % (uint64_t)ui::StockCount());
    const std::string key = "r:" + std::to_string(p.steamId) + ":" + std::to_string(p.avatarKey);
    if (host::HasTexture(key)) {
        a.texture = host::Texture(key, nullptr);
        return a;
    }
    std::vector<uint8_t> jpeg;
    if (net::FetchAvatar(p.steamId, p.avatarKey, jpeg)) {
        a.texture = host::Texture(key, [&](image::Rgba& img) { return image::DecodeMemory(jpeg.data(), jpeg.size(), img); });
    }
    return a;
}

ui::AvatarRef App::EditorAvatar() {
    ui::AvatarRef a;
    a.stock = editor_.stock;
    if (editor_.custom && !editor_.imagePath.empty()) {
        const std::string key = "e:" + std::to_string(editor_.imageVersion);
        const std::wstring path = editor_.imagePath;
        a.texture = host::Texture(key, [&](image::Rgba& img) { return image::LoadFile(path, img); });
    }
    return a;
}

} // namespace refix::overlay
