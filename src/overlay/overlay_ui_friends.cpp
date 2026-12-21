// Steam online services in the overlay (ReFix Online): the Steam button of the top bar and its confirmation,
// the profile sync button (ring = sync state) and the Steam friends card next to the LAN players.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "overlay_app.h"
#include "app_names.h"
#include "overlay_host.h"
#include "overlay_i18n.h"
#include "overlay_settings.h"
#include "overlay_text.h"
#include "overlay_sound.h"
#include "profile_sync.h"
#if REFIX_STEAM_LINK
#include "../steam_link/steam_link.h"
#endif
#include "../mods/mod_host.h"
#include "../photon/pn_p2p.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>

namespace refix::overlay {
namespace {

constexpr float kPillH = 36.0f;
constexpr float kRowH = 54.0f;
constexpr float kAvatarR = 17.0f;
constexpr float kPi = 3.14159265f;

using i18n::T;

// Rows scrolled out of their list (plus a margin) skip all widget/decor/text work.
bool RowVisible(ImVec2 p0, ImVec2 p1) {
    const float top = ImGui::GetWindowPos().y - ui::S(160.0f);
    const float bottom = ImGui::GetWindowPos().y + ImGui::GetWindowSize().y + ui::S(160.0f);
    return p1.y >= top && p0.y <= bottom;
}
#if REFIX_STEAM_LINK
using steamlink::State;

bool SteamInstalled() {   // registry lookup once per process, not every frame
    static const bool installed = steamlink::SteamInstalled();
    return installed;
}

float Pulse(float speed = 3.0f) { return 0.5f + 0.5f * std::sin((float)ImGui::GetTime() * speed); }

ImU32 StateColor(State s) {
    switch (s) {
    case State::Online: return ui::color::SyncOk;
    case State::Starting: return ui::color::SyncPending;
    case State::Failed: return ui::color::Danger;
    default: return ui::color::Faint;
    }
}

const char* StateLabel(State s) {
    switch (s) {
    case State::Online: return T("On", "Activado");
    case State::Starting:
        switch (steamlink::CurrentStep()) {
        case steamlink::Step::OpeningSteam: return T("Opening Steam...", "Abriendo Steam...");
        case steamlink::Step::SigningIn: return T("Sign in to Steam...", "Inicia sesión en Steam...");
        default: return T("Connecting...", "Conectando...");
        }
    case State::Failed: return T("Error", "Error");
    default: return T("LAN", "LAN");
    }
}

static inline bool IsSameGameAppId(uint32_t a, uint32_t b, const std::string& nameA = "", const std::string& nameB = "") {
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

// --- friends ------------------------------------------------------------------------------------------------
int Rank(const steamlink::Friend& f, uint32_t appId, const std::string& localGameName) {
    if (f.refix) return IsSameGameAppId(f.appId, appId, f.gameName, localGameName) ? 0 : 1;
    if (f.playing) return 2;
    return f.personaState ? 3 : 4;
}

ImU32 PersonaColor(const steamlink::Friend& f) {
    if (f.refix) return ui::color::Accent;
    if (f.playing) return ui::color::SteamInGame;
    if (f.personaState == 0) return ui::color::SteamOffline;
    return f.personaState == 3 || f.personaState == 4 ? ui::Fade(ui::color::SteamOnline, 0.65f) : ui::color::SteamOnline;
}

// The same words Steam uses, plus which game a ReFix friend plays.
std::string PersonaLabel(const steamlink::Friend& f, uint32_t appId, const std::string& localGameName) {
    if (f.refix) {
        if (IsSameGameAppId(f.appId, appId, f.gameName, localGameName)) return T("Playing this game with ReFix", "Jugando a este juego con ReFix");
        std::string game = f.gameName.empty() ? apps::Name(f.appId) : f.gameName;
        if (game.empty()) game = T("another game", "otro juego");
        return std::string(T("Playing ", "Jugando a ")) + game + T(" with ReFix", " con ReFix");
    }
    if (f.playing) {
        const std::string game = apps::Name(f.steamGameId);
        return game.empty() ? std::string(T("In-Game", "En partida")) : std::string(T("Playing ", "Jugando a ")) + game;
    }
    switch (f.personaState) {
    case 0: return T("Offline", "Desconectado");
    case 2: return T("Busy", "Ocupado");
    case 3: return T("Away", "Ausente");
    case 4: return T("Snooze", "Inactivo");
    default: return T("Online", "Conectado");
    }
}

const std::string& LocalGameNameUtf8(const std::wstring& title) {
    static std::wstring cachedTitle;
    static std::string cached;
    if (cachedTitle != title) {
        cachedTitle = title;
        cached = ToUtf8(title);
    }
    return cached;
}

ui::AvatarRef FriendAvatar(const steamlink::Friend& f) {
    ui::AvatarRef a;
    a.stock = (int)(f.steamId % (uint64_t)std::max(1, ui::StockCount()));
    if (f.avatar <= 0) return a;
    const std::string key = "sf:" + std::to_string(f.steamId) + ":" + std::to_string(f.avatar);
    if (host::HasTexture(key)) {
        a.texture = host::Texture(key, nullptr);
        return a;
    }
    image::Rgba img;   // only cached once Steam has the picture: a failed load would stick
    if (steamlink::AvatarRgba(f.avatar, img.width, img.height, img.pixels))
        a.texture = host::Texture(key, [&](image::Rgba& out) { out = std::move(img); return true; });
    return a;
}
#endif // REFIX_STEAM_LINK

// --- sync ring --------------------------------------------------------------------------------------------
ImU32 SyncColor(sync::State s) {
    switch (s) {
    case sync::State::Synced: return ui::color::SyncOk;
    case sync::State::Pending: return ui::color::SyncPending;
    case sync::State::Failed: return ui::color::Danger;
    case sync::State::Syncing: return ui::color::Accent;
    default: return ui::color::Faint;
    }
}

// sync errors are English; the ones a player can act on get their Spanish here.
std::string SyncError(const std::string& e) {
    static const struct { const char* en; const char* es; } kKnown[] = {
        { "Newer saves from another PC: restart the game to take them", "Hay partidas más nuevas de otro PC: reinicia el juego para traerlas" },
        { "Destination not available", "El destino no está disponible" },
        { "Could not write to the destination", "No se pudo escribir en el destino" },
        { "The saved package is damaged", "El archivo guardado está dañado" },
    };
    for (const auto& k : kKnown) if (e == k.en) return T(k.en, k.es);
    return e;
}

std::string SyncTooltip(const sync::Status& s) {
    std::string t;
    switch (s.state) {
    case sync::State::Synced: t = T("Saves synced.", "Partidas sincronizadas."); break;
    case sync::State::Pending: t = T("Changes ready to sync.", "Cambios listos para sincronizar."); break;
    case sync::State::Syncing: t = T("Syncing...", "Sincronizando..."); break;
    case sync::State::Failed:
        t = T("Sync failed: ", "La sincronización falló: ") + SyncError(s.error) + ".";
        break;
    default:
        t = s.destination.empty() ? T("Choose where to keep your saves in Settings (a cloud folder or a USB drive).",
                                      "Elige dónde guardar tus partidas en Ajustes (una carpeta en la nube o un USB).")
                                  : T("The sync folder is not available right now.", "La carpeta de sincronización no está disponible ahora.");
        break;
    }
    if (!s.destination.empty()) t += std::string("\n") + T("Destination: ", "Destino: ") + ToUtf8(s.destination);
    if (s.lastSync) {
        FILETIME ft{ (DWORD)s.lastSync, (DWORD)(s.lastSync >> 32) }, local;
        SYSTEMTIME st;
        FileTimeToLocalFileTime(&ft, &local);
        FileTimeToSystemTime(&local, &st);
        char when[64];
        snprintf(when, sizeof(when), "%02u/%02u %02u:%02u", st.wDay, st.wMonth, st.wHour, st.wMinute);
        t += std::string("\n") + T("Last sync: ", "Última sincronización: ") + when;
    }
    if (s.state == sync::State::Syncing) return t;
    if (s.destination.empty())
        return t + "\n" + T("Click to choose where to sync.", "Haz clic para elegir dónde sincronizar.");
    return t + "\n" + T("Click to sync now.", "Haz clic para sincronizar ahora.");
}

#if REFIX_STEAM_LINK
void Bullet(const char* text, ImU32 col = ui::color::Muted) {
    ImGui::PushTextWrapPos(0.0f);
    ui::TextColored(ui::color::Accent, "\xE2\x80\xA2");
    ImGui::SameLine();
    ui::TextColored(col, text);
    ImGui::PopTextWrapPos();
}
#endif

} // namespace

bool App::SteamPanelVisible() const {
#if REFIX_STEAM_LINK
    return SteamInstalled() && steamlink::SteamState() != State::Off;
#else
    return false;
#endif
}

// Top bar: ReFix Online emblem, "ReFix Online" and the live state; the dot pulses while connecting.
float App::DrawSteamButton(float right, float cy) {
#if !REFIX_STEAM_LINK
    (void)cy;
    return right;
#else
    const bool hasEosTunnel = settings::HasConfiguredEosTunnel();
    if (!SteamInstalled() && !hasEosTunnel) return right;
    const State st = steamlink::GetState();
    const ui::Fonts& f = ui::F();
    const std::string label = StateLabel(st);
    const char* title = "ReFix Online";
    const float nameW = f.strong->CalcTextSizeA(f.strong->FontSize, FLT_MAX, 0, title).x;
    const float stateW = f.caption->CalcTextSizeA(f.caption->FontSize, FLT_MAX, 0, label.c_str()).x;
    const float h = ui::S(kPillH), w = ui::S(8 + 24 + 10) + std::max(nameW, stateW) + ui::S(14 + 10 + 12);
    const ImVec2 p0(right - w, cy - h * 0.5f), p1(right, cy + h * 0.5f);
    ImGui::SetCursorScreenPos(p0);
    if (ui::Clicked(ui::NavButton("##refixonlinebtn", ImVec2(w, h)))) steamConfirm_ = true;
    const bool hover = ImGui::IsItemHovered();
    if (hover) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    ui::Tooltip(T("ReFix Online: play with friends over Steam or BYO EOS tunnels. Turn off for LAN-only mode.",
                  "ReFix Online: juega con amigos mediante Steam o túnel BYO EOS. Desactívalo para modo LAN."));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImU32 col = StateColor(st);
    const bool on = st == State::Online || st == State::Starting;
    dl->AddRectFilled(p0, p1, on ? ui::Fade(col, hover ? 0.22f : 0.14f) : (hover ? ui::color::RowHover : ui::color::PanelRaised), h * 0.5f);
    dl->AddRect(p0, p1, on ? ui::Fade(col, 0.7f) : ui::color::Border, h * 0.5f, 0, on ? ui::S(1.5f) : 1.0f);
    const ImVec2 logo(p0.x + ui::S(8 + 12), cy);
    ui::DrawRefixOnlineLogo(dl, logo, ui::S(12), on ? ui::color::Accent : ui::color::Muted, ui::color::PanelRaised);
    const float tx = p0.x + ui::S(8 + 24 + 10);
    dl->AddText(f.strong, f.strong->FontSize, ImVec2(tx, cy - f.strong->FontSize * 0.95f), on ? ui::color::Text : ui::color::Muted, title);
    dl->AddText(f.caption, f.caption->FontSize, ImVec2(tx, cy + ui::S(1)), col, label.c_str());
    // State dot; it breathes while connecting.
    const float dotR = ui::S(4.5f) * (st == State::Starting ? 0.75f + 0.5f * Pulse(6.0f) : 1.0f);
    dl->AddCircleFilled(ImVec2(p1.x - ui::S(14), cy), dotR, col, 16);
    if (st == State::Online) dl->AddCircle(ImVec2(p1.x - ui::S(14), cy), ui::S(4.5f) + ui::S(3) * Pulse(2.0f), ui::Fade(col, 0.35f), 16);
    return p0.x;
#endif
}

void App::DrawSteamConfirm() {
#if !REFIX_STEAM_LINK
    steamConfirm_ = false;
    return;
#else
    if (!steamConfirm_) return;
    if (!ui::BeginCenteredModal("##steamconfirm", 540)) return;
    const State st = steamlink::GetState();
    const bool turningOn = st == State::Off || st == State::Failed;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ui::DrawRefixOnlineLogo(dl, ImVec2(at.x + ui::S(16), at.y + ui::S(16)), ui::S(16), ui::color::Accent, ui::color::PanelRaised);
    ImGui::SetCursorScreenPos(ImVec2(at.x + ui::S(44), at.y + ui::S(3)));
    ImGui::PushFont(ui::F().heading);
    ImGui::TextUnformatted(turningOn ? T("Turn on ReFix Online?", "¿Activar ReFix Online?")
                                     : T("Turn off ReFix Online?", "¿Desactivar ReFix Online?"));
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(0, ui::S(10)));
    ImGui::PushFont(ui::F().body);
    if (turningOn) {
        if (st == State::Failed && !steamlink::LastError().empty())
            Bullet((std::string(T("Last try: ", "Último intento: ")) + steamlink::LastError()).c_str(), ui::color::Danger);
        Bullet(T("Connects using your active ReFix Online tunnel (Steam Bridge, BYO EOS Tunnel, or Hybrid).",
                 "Se conecta usando tu túnel activo de ReFix Online (puente de Steam, túnel BYO EOS o híbrido)."));
        Bullet(T("When Steam Bridge is active, your Steam friends list and invites work normally through Spacewar or your chosen bridge AppID.",
                 "Cuando el puente de Steam está activo, tus amigos e invitaciones de Steam funcionan normalmente mediante Spacewar o tu AppID puente."));
        Bullet(T("Crossplay is preserved across Steam, Epic, and Microsoft Store builds using the same mode.",
                 "Se mantiene el crossplay entre versiones de Steam, Epic y Microsoft Store que usen el mismo modo."));
        Bullet(T("If turned off or disconnected, the game stays in LAN mode.",
                 "Si se desactiva o desconecta, el juego queda en modo LAN."));
    } else {
        Bullet(T("You go back to playing on your LAN only.", "Vuelves a jugar solo en tu LAN."));
        Bullet(T("Remote friends connected through Steam or BYO EOS tunnels are disconnected.",
                 "Los amigos conectados mediante Steam o túnel BYO EOS se desconectarán."));
        Bullet(T("Your profiles and saves stay as they are.",
                 "Tus perfiles y partidas guardadas no cambian."));
    }
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(0, ui::S(12)));
    const float w = ImGui::GetContentRegionAvail().x;
    const ImVec2 bs((w - ui::S(10)) * 0.5f, ui::S(42));
    const bool confirm = turningOn ? ui::PrimaryButton(T("Turn on", "Activar"), bs)
                                   : ui::DangerButton(st == State::Starting ? T("Stop connecting", "Dejar de conectar") : T("Turn off", "Desactivar"), bs);
    ImGui::SameLine(0, ui::S(10));
    const bool cancel = ui::SecondaryButton(T("Cancel", "Cancelar"), bs) || ImGui::IsKeyPressed(ImGuiKey_Escape);
    if (confirm) {
        settings::SetSteamOnline(turningOn);
        if (turningOn) {
            steamlink::Disable();   // a failed attempt is retried from scratch
            const uint32_t selected = settings::EffectiveBridgeAppId(appId_);
            if (settings::IsOfficialServersActive() && appId_ != 0 && appId_ != 480) {
                steamlink::SetBridgeAppId(appId_);
                steamlink::SetMaskAppId(0);
            } else {
                steamlink::SetBridgeAppId(480);
                steamlink::SetMaskAppId((selected != 0 && selected != 480) ? selected : 0);
            }
            steamlink::SetLocalGame(appId_);
            steamlink::SetLocalGameName(ToUtf8(gameTitle_));
            steamlink::SetCrossplayBucket(settings::NormalizeCrossplayKey(ToUtf8(gameTitle_)));
            steamlink::Enable();
        } else {
            const bool wasOfficial = settings::IsOfficialServersActive();
            steamlink::SetMaskAppId(0);
            steamlink::Disable();
            if (wasOfficial) {
                langRestartPending_ = true;
                restartIsEmulation_ = true;
                restartToOfficial_ = false;
                langRestartLabel_ = T("ReFix Online turned off", "ReFix Online desactivado");
            }
        }
    }
    if (confirm || cancel) {
        steamConfirm_ = false;
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
#endif
}

// Top bar, left of the profile selector: a cloud for every profile (Steam or local), ringed in the sync
// state colour, with a small badge at its lower right: tick when synced, arrows while syncing or pending,
// warning on failure, cross when the destination is unavailable. Returns the new left edge.
float App::DrawSyncButton(float right, float cy) {
    const sync::Status s = sync::Get();
    if (s.state == sync::State::Off) return right;
    const float d = ui::S(kPillH);
    const ImVec2 c(right - d * 0.5f, cy);
    ImGui::SetCursorScreenPos(ImVec2(right - d, cy - d * 0.5f));
    const bool clicked = ui::Clicked(ui::NavButton("##syncbtn", ImVec2(d, d)));
    const bool hover = ImGui::IsItemHovered();
    const bool focused = ImGui::IsItemFocused();   // keyboard/gamepad navigation
    if (hover) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    const std::string tip = SyncTooltip(s);
    ui::Tooltip(tip.c_str());
    if (focused && !hover) {   // same words for keyboard/gamepad focus as for the mouse
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(ui::S(10), ui::S(6)));
        ImGui::PushFont(ui::F().caption);
        ImGui::SetTooltip("%s", tip.c_str());
        ImGui::PopFont();
        ImGui::PopStyleVar();
    }
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImU32 col = SyncColor(s.state);
    const float r = d * 0.5f;
    dl->AddCircleFilled(c, r, hover || focused ? ui::color::RowHover : ui::color::PanelRaised, 32);
    if (focused) dl->AddCircle(c, r - ui::S(0.5f), ui::color::Accent, 32, ui::S(2));
    if (s.state == sync::State::Syncing) {   // loading arc
        const float a0 = (float)ImGui::GetTime() * 5.0f;
        dl->PathArcTo(c, r - ui::S(2), a0, a0 + kPi * 1.3f, 24);
        dl->PathStroke(col, 0, ui::S(3));
        dl->AddCircle(c, r - ui::S(2), ui::Fade(col, 0.2f), 32, ui::S(3));
    } else {
        dl->AddCircle(c, r - ui::S(2), col, 32, ui::S(3));
    }
    const bool grey = s.state == sync::State::Unavailable;
    ui::GlyphCentered(dl, ui::F().glyph, ui::S(21), ImVec2(c.x, c.y - ui::S(1)),
                      grey ? ui::color::Muted : ui::color::Text, ui::icon::Cloud);
    const char* badge = nullptr;
    switch (s.state) {
    case sync::State::Synced: badge = ui::icon::Check; break;
    case sync::State::Syncing:
    case sync::State::Pending: badge = ui::icon::Refresh; break;
    case sync::State::Failed: badge = ui::icon::Warning; break;
    case sync::State::Unavailable: badge = ui::icon::Close; break;
    default: break;
    }
    if (badge) {
        const ImVec2 bc(c.x + r * 0.58f, c.y + r * 0.58f);
        dl->AddCircleFilled(bc, ui::S(8), ui::color::PanelRaised, 24);
        dl->AddCircle(bc, ui::S(8), col, 24, ui::S(1.5f));
        ui::GlyphCentered(dl, ui::F().glyph, ui::S(10), bc, grey ? ui::color::Muted : col, badge);
    }
    if (clicked) {
        if (s.destination.empty()) { settingsSection_ = kSettingsSync; settingsRequested_ = true; }   // Settings > Syncing
        else sync::SyncNow();
    }
    return right - d;
}

#if REFIX_STEAM_LINK
const PlayerRow* App::FriendRow(const steamlink::Friend& fr) const {
    if (!fr.refix) return nullptr;
    for (const PlayerRow& r : rows_) {
        if (r.p.steamId == fr.steamId) return &r;
    }
    for (const PlayerRow& r : rows_) {
        if (!r.p.name.empty() && _stricmp(r.p.name.c_str(), fr.name.c_str()) == 0) return &r;
    }
    return nullptr;
}

std::vector<const PlayerRow*> App::LinkedProfilesFor(const steamlink::Friend& fr) const {
    std::vector<const PlayerRow*> res;
    for (const PlayerRow& r : rows_) {
        if (r.p.steamId == fr.steamId) continue;
        if (!r.p.name.empty() && _stricmp(r.p.name.c_str(), fr.name.c_str()) == 0) continue;
        if (r.p.steamOnlineId != 0) {
            if (r.p.steamOnlineId == fr.steamId) res.push_back(&r);
            continue;
        }
        if (steamlink::IsVirtual(r.p.ip)) {
            uint64_t ownerSteamId = steamlink::SteamIdOf(r.p.ip);
            if (ownerSteamId == fr.steamId) res.push_back(&r);
        }
    }
    return res;
}

void App::DrawLinkedProfileRow(const steamlink::Friend* fr, const PlayerRow& row, float width, bool isSubList) {
    {
        const ImVec2 p0 = ImGui::GetCursorScreenPos();
        if (!RowVisible(p0, ImVec2(p0.x + width, p0.y + ui::S(kRowH)))) {
            ImGui::Dummy(ImVec2(width, ui::S(kRowH) + ui::S(4)));
            return;
        }
    }
    ImGui::PushID((int)(row.p.steamId & 0x7FFFFFFF));
    ImGui::PushID("sub_row");
    ImGui::PushID((int)row.p.port);

    const ui::Fonts& f = ui::F();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    const float indent = isSubList ? ui::S(18) : 0.0f;
    const float rowW = width - indent;
    const ImVec2 cardP0(p0.x + indent, p0.y);
    const ImVec2 cardP1(cardP0.x + rowW, cardP0.y + ui::S(kRowH));

    if (isSubList) {
        // Tree connector branch
        const float midY = cardP0.y + ui::S(kRowH) * 0.5f;
        const float branchX = p0.x + indent * 0.45f;
        dl->AddLine(ImVec2(branchX, p0.y - ui::S(6)), ImVec2(branchX, midY), ui::Fade(ui::color::SteamBlue, 0.45f), 1.5f);
        dl->AddLine(ImVec2(branchX, midY), ImVec2(cardP0.x - ui::S(4), midY), ui::Fade(ui::color::SteamBlue, 0.45f), 1.5f);
    }

    dl->AddRectFilled(cardP0, cardP1, ui::Fade(ui::color::PanelRaised, 0.70f), ui::S(10));
    dl->AddRect(cardP0, cardP1, ui::Fade(ui::color::SteamBlue, 0.30f), ui::S(10));
    const float cy = cardP0.y + ui::S(kRowH) * 0.5f;
    const ImVec2 ac(cardP0.x + ui::S(12) + ui::S(kAvatarR), cy);
    const ImU32 col = fr ? PersonaColor(*fr) : ui::color::SteamOnline;
    ui::DrawAvatar(dl, ac, ui::S(kAvatarR), PlayerAvatar(row.p));
    dl->AddCircle(ac, ui::S(kAvatarR) + ui::S(2), col, 32, ui::S(2));   // Steam's coloured frame

    float right = cardP1.x - ui::S(8);
    if (row.sameGame) {
        const float d = ui::S(36);
        right -= d;
        ImGui::SetCursorScreenPos(ImVec2(right, cy - d * 0.5f));
        switch (InviteStateFor(row)) {
        case InviteState::InLobby:
            ui::IconButton("inv", ui::icon::Check, T("Already in your lobby", "Ya está en tu sala"), ui::color::Accent, false, d);
            break;
        case InviteState::Fresh:
            ui::IconButton("inv", ui::icon::Check, T("Invite sent", "Invitación enviada"), ui::color::Accent, false, d);
            break;
        case InviteState::Pending:
            if (ui::IconButton("inv", ui::icon::Refresh, T("Invited, not here yet: invite again", "Invitado, todavía no se unió: reenviar"),
                               ui::color::Invite, true, d))
                Invite(row.p);
            break;
        case InviteState::NoLobby:
            ui::IconButton("inv", ui::icon::Invite, T("Create or join a lobby to invite", "Crea o únete a una sala para invitar"),
                           ui::color::Invite, false, d);
            break;
        case InviteState::Ready:
            if (ui::IconButton("inv", ui::icon::Invite, T("Invite to my lobby", "Invitar a mi sala"), ui::color::Invite, true, d))
                Invite(row.p);
            break;
        }
        if (CanJoin(row, localLobby_)) {
            right -= d + ui::S(6);
            ImGui::SetCursorScreenPos(ImVec2(right, cy - d * 0.5f));
            if (ui::IconButton("join", ui::icon::Join, T("Join their match", "Unirse a su partida"), ui::color::Accent, true, d))
                Join(row.p);
        }
        right -= ui::S(6);
    }

    const float textX = cardP0.x + ui::S(12 + 2 * kAvatarR + 14);
    const float textW = std::max(ui::S(40), right - textX);

    // Tunnel pill tag: [vía <FriendName>]
    std::string tag = std::string(T("via ", "vía ")) + (fr ? fr->name : "Steam");
    const ImVec2 tagSz = f.caption->CalcTextSizeA(f.caption->FontSize, FLT_MAX, 0, tag.c_str());
    const float pillPadH = ui::S(5), pillPadV = ui::S(2);
    const float pillW = tagSz.x + pillPadH * 2.0f;
    const float pillH = tagSz.y + pillPadV * 2.0f;
    const float maxNameW = std::max(ui::S(30), textW - pillW - ui::S(8));

    ImGui::PushFont(f.strong);
    const std::string name = ui::Ellipsize(row.p.name, maxNameW);
    const float actualNameW = f.strong->CalcTextSizeA(f.strong->FontSize, FLT_MAX, 0, name.c_str()).x;
    ImGui::PopFont();

    // Render name
    dl->AddText(f.strong, f.strong->FontSize, ImVec2(textX, cy - f.strong->FontSize), ui::color::Text, name.c_str());

    // Render tag pill immediately next to name
    const float pillX = textX + actualNameW + ui::S(6);
    const float pillY = cy - f.strong->FontSize + (f.strong->FontSize - pillH) * 0.5f;
    const ImVec2 pillMin(pillX, pillY);
    const ImVec2 pillMax(pillX + pillW, pillY + pillH);
    dl->AddRectFilled(pillMin, pillMax, ui::Fade(ui::color::SteamBlue, 0.18f), ui::S(4));
    dl->AddRect(pillMin, pillMax, ui::Fade(ui::color::SteamBlue, 0.50f), ui::S(4), 0, 1.0f);
    dl->AddText(f.caption, f.caption->FontSize, ImVec2(pillX + pillPadH, pillY + pillPadV), ui::color::SteamOnline, tag.c_str());

    // Game / Lobby status as subtitle (WITHOUT "via ..." tag inside it)
    std::string statusText;
    if (row.sameGame) {
        if (ReFixPhotonP2P::PeerInLocalRoom(row.p.steamId)) {
            statusText = T("In your lobby", "En tu sala");
        } else if (row.p.lobbyId != 0) {
            statusText = row.p.joinable ? T("In an open lobby", "En una sala abierta")
                                        : T("In a private lobby", "En una sala cerrada");
        } else {
            statusText = T("In this game", "En este juego");
        }
    } else if (!row.p.game.empty()) {
        statusText = std::string(T("Playing ", "Jugando a ")) + row.p.game;
    } else if (fr) {
        statusText = PersonaLabel(*fr, appId_, LocalGameNameUtf8(gameTitle_));
    } else {
        statusText = T("Playing with ReFix", "Jugando con ReFix");
    }

    ImGui::PushFont(f.caption);
    const std::string status = ui::Ellipsize(statusText, textW);
    ImGui::PopFont();
    dl->AddText(f.caption, f.caption->FontSize, ImVec2(textX, cy + ui::S(2)), ui::color::Muted, status.c_str());

    ImGui::PopID();
    ImGui::PopID();
    ImGui::PopID();

    ImGui::SetCursorScreenPos(ImVec2(p0.x, cardP1.y + ui::S(4)));
    ImGui::Dummy(ImVec2(width, 0));
}

void App::DrawFriendRow(const steamlink::Friend& fr, float width) {
    {
        const ImVec2 p0 = ImGui::GetCursorScreenPos();
        if (!RowVisible(p0, ImVec2(p0.x + width, p0.y + ui::S(kRowH)))) {
            ImGui::Dummy(ImVec2(width, ui::S(kRowH) + ui::S(6)));
            return;
        }
    }
    ImGui::PushID((int)(fr.steamId & 0x7FFFFFFF));
    ImGui::PushID("fr_row");

    const ui::Fonts& f = ui::F();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    const ImVec2 p1(p0.x + width, p0.y + ui::S(kRowH));
    ui::DrawElement(dl, p0, p1, fr.refix ? ui::Fade(ui::color::Accent, 0.08f) : ui::color::Row, ui::S(10));
    if (fr.refix) dl->AddRect(p0, p1, ui::Fade(ui::color::Accent, 0.35f), ui::S(10));
    const float cy = p0.y + ui::S(kRowH) * 0.5f;
    const ImVec2 ac(p0.x + ui::S(12) + ui::S(kAvatarR), cy);
    const ImU32 col = PersonaColor(fr);
    ui::DrawAvatar(dl, ac, ui::S(kAvatarR), FriendAvatar(fr));
    dl->AddCircle(ac, ui::S(kAvatarR) + ui::S(2), col, 32, ui::S(2));   // Steam's coloured frame

    const PlayerRow* row = FriendRow(fr);   // a ReFix friend in this game is also a LAN player (tunnel): invite from here
    // Same actions as a LAN player of this game: invite to my lobby, join theirs.
    float right = p1.x - ui::S(8);
    if (row && row->sameGame) {
        const float d = ui::S(36);
        right -= d;
        ImGui::SetCursorScreenPos(ImVec2(right, cy - d * 0.5f));
        switch (InviteStateFor(*row)) {
        case InviteState::InLobby:
            ui::IconButton("inv", ui::icon::Check, T("Already in your lobby", "Ya está en tu sala"), ui::color::Accent, false, d);
            break;
        case InviteState::Fresh:
            ui::IconButton("inv", ui::icon::Check, T("Invite sent", "Invitación enviada"), ui::color::Accent, false, d);
            break;
        case InviteState::Pending:
            if (ui::IconButton("inv", ui::icon::Refresh, T("Invited, not here yet: invite again", "Invitado, todavía no se unió: reenviar"),
                               ui::color::Invite, true, d))
                Invite(row->p);
            break;
        case InviteState::NoLobby:
            ui::IconButton("inv", ui::icon::Invite, T("Create or join a lobby to invite", "Crea o únete a una sala para invitar"),
                           ui::color::Invite, false, d);
            break;
        case InviteState::Ready:
            if (ui::IconButton("inv", ui::icon::Invite, T("Invite to my lobby", "Invitar a mi sala"), ui::color::Invite, true, d)) Invite(row->p);
            break;
        }
        if (CanJoin(*row, localLobby_)) {
            right -= d + ui::S(6);
            ImGui::SetCursorScreenPos(ImVec2(right, cy - d * 0.5f));
            if (ui::IconButton("join", ui::icon::Join, T("Join their match", "Unirse a su partida"), ui::color::Accent, true, d)) Join(row->p);
        }
        right -= ui::S(6);
    }
    const float textX = p0.x + ui::S(12 + 2 * kAvatarR + 14);
    const float textW = std::max(ui::S(40), right - textX);
    ImGui::PushFont(f.strong);
    const std::string name = ui::Ellipsize(fr.name, textW);
    ImGui::PopFont();
    // In ReFix per Steam, but no presence through the tunnel yet: say why there is no invite or join.
    std::string label = PersonaLabel(fr, appId_, LocalGameNameUtf8(gameTitle_));
    ImU32 statusCol = col;
    auto wait = friendWait_.find(fr.steamId);
    if (!row && wait != friendWait_.end()) {
        label = wait->second.late ? T("Can't be reached through Steam: no invite or join", "No se le alcanza por Steam: sin invitar ni unirse")
                                  : T("Connecting through Steam...", "Conectando por Steam...");
        statusCol = wait->second.late ? ui::color::Danger : ui::color::SyncPending;
        if (wait->second.late && ImGui::IsMouseHoveringRect(p0, p1)) {
            ImGui::BeginTooltip();
            ImGui::PushTextWrapPos(ui::S(420));
            ImGui::TextUnformatted(T("Steam says this friend plays this game with ReFix, but nothing has arrived from their game through "
                                      "Steam's network. Both of you need ReFix 2.4 or newer with ReFix Online on. "
                                      "If it stays like this, turn on [Debug] EnableLog in ReFix.ini on both PCs and send both ReFix.log files.",
                                      "Steam dice que este amigo juega a este juego con ReFix, pero no llega nada de su juego por la red "
                                      "de Steam. Los dos necesitáis ReFix 2.4 o posterior con ReFix Online activado. "
                                      "Si sigue así, activad [Debug] EnableLog en ReFix.ini en los dos PCs y enviad los dos ReFix.log."));
            ImGui::PopTextWrapPos();
            ImGui::EndTooltip();
        }
    }
    ImGui::PushFont(f.caption);
    const std::string status = ui::Ellipsize(label, textW);
    ImGui::PopFont();
    dl->AddText(f.strong, f.strong->FontSize, ImVec2(textX, cy - f.strong->FontSize), fr.personaState ? ui::color::Text : ui::color::Muted, name.c_str());
    dl->AddText(f.caption, f.caption->FontSize, ImVec2(textX, cy + ui::S(2)), statusCol, status.c_str());

    ImGui::PopID();
    ImGui::PopID();

    ImGui::SetCursorScreenPos(ImVec2(p0.x, p1.y + ui::S(6)));
    ImGui::Dummy(ImVec2(width, 0));
}

void App::DrawFriends(ImVec2 pos, ImVec2 size) {
    const State st = steamlink::SteamState();
    const std::string localGameName = ToUtf8(gameTitle_);
    std::vector<steamlink::Friend> friends = steamlink::Friends();
    std::sort(friends.begin(), friends.end(), [&](const steamlink::Friend& a, const steamlink::Friend& b) {
        const int ra = Rank(a, appId_, localGameName), rb = Rank(b, appId_, localGameName);
        if (ra != rb) return ra < rb;
        return _stricmp(a.name.c_str(), b.name.c_str()) < 0;
    });
    int online = (int)std::count_if(friends.begin(), friends.end(), [](const steamlink::Friend& x) { return x.personaState != 0; });
    // Linked profiles / own row per ReFix friend, computed once and reused by every pass below
    // (each LinkedProfilesFor scans all rows and allocates).
    std::map<uint64_t, std::vector<const PlayerRow*>> linkedByFriend;
    std::map<uint64_t, const PlayerRow*> rowByFriend;
    for (const auto& fr : friends) {
        if (fr.refix) {
            auto& linked = linkedByFriend[fr.steamId] = LinkedProfilesFor(fr);
            rowByFriend[fr.steamId] = FriendRow(fr);
            online += (int)linked.size();
        }
    }
    auto linkedFor = [&](const steamlink::Friend& fr) -> const std::vector<const PlayerRow*>& {
        static const std::vector<const PlayerRow*> kEmpty;
        auto it = linkedByFriend.find(fr.steamId);
        return it == linkedByFriend.end() ? kEmpty : it->second;
    };
    auto rowFor = [&](const steamlink::Friend& fr) -> const PlayerRow* {
        auto it = rowByFriend.find(fr.steamId);
        return it == rowByFriend.end() ? nullptr : it->second;
    };

    ui::BeginCard("##friends", pos, size);
    const ImVec2 hp = ImGui::GetCursorScreenPos();
    ui::DrawSteamLogo(ImGui::GetWindowDrawList(), ImVec2(hp.x + ui::S(11), hp.y + ui::S(13)), ui::S(11),
                      IM_COL32(240, 244, 248, 255), ui::color::SteamBlue);
    ImGui::SetCursorScreenPos(ImVec2(hp.x + ui::S(30), hp.y));
    ImGui::PushFont(ui::F().heading);
    ImGui::TextUnformatted(T("Steam friends", "Amigos de Steam"));
    ImGui::PopFont();
    if (st == State::Online) {
        ImGui::SameLine();
        ImGui::PushFont(ui::F().caption);
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + ui::S(5));
        char count[48];
        snprintf(count, sizeof(count), T("%d online", "%d conectados"), online);
        ui::TextColored(ui::color::Muted, count);
        ImGui::PopFont();
    }
    ImGui::Dummy(ImVec2(0, ui::S(4)));

    if (st != State::Online) {
        ImGui::PushFont(ui::F().caption);
        ImGui::PushTextWrapPos(0.0f);
        if (st == State::Starting) {
            const bool signIn = steamlink::CurrentStep() == steamlink::Step::SigningIn;
            ui::TextColored(ui::color::Muted, signIn ? T("Waiting for Steam to sign in. If Steam asks for your account or an update, finish it there.",
                                                         "Esperando a que Steam inicie sesión. Si Steam pide tu cuenta o una actualización, termínala allí.")
                                                     : T("Connecting to Steam (it opens by itself if it was closed)...",
                                                         "Conectando con Steam (se abre solo si estaba cerrado)..."));
        } else {
            ui::TextColored(ui::color::Danger, T("Could not connect to Steam.", "No se pudo conectar con Steam."));
            const std::string err = steamlink::LastError();
            if (!err.empty()) ui::TextColored(ui::color::Muted, err.c_str());
            ImGui::Dummy(ImVec2(0, ui::S(6)));
            if (ui::SecondaryButton(T("Try again", "Reintentar"))) {
                steamlink::Disable();
                steamlink::SetBridgeAppId(settings::EffectiveBridgeAppId(appId_));
                steamlink::SetLocalGame(appId_);
                steamlink::Enable();
            }
        }
        ImGui::PopTextWrapPos();
        ImGui::PopFont();
        ui::EndCard();
        return;
    }

    ImGui::BeginChild("##friendlist", ImVec2(0, 0), ImGuiChildFlags_NavFlattened, ImGuiWindowFlags_NoBackground);
    const float width = ImGui::GetContentRegionAvail().x;

    // Track which Steam friends have been rendered in "Online in ReFix"
    std::set<uint64_t> drawnFriends;

    // 1. Online in ReFix (Steam friends + LAN profiles linked through them)
    {
        std::set<uint64_t> drawnProfiles;

        int n = 0;
        for (const auto& fr : friends) {
            if (!fr.refix) continue;
            const PlayerRow* frRow = rowFor(fr);
            const auto& linked = linkedFor(fr);
            if (frRow != nullptr && !linked.empty()) {
                ++n; // parent fr
                n += (int)linked.size(); // children
            } else if (frRow != nullptr) {
                ++n; // fr alone
            } else if (!linked.empty()) {
                n += (int)linked.size(); // linked profiles alone
            } else {
                ++n; // fr waiting/connecting
            }
        }
        // Standalone virtual profiles whose Steam gateway friend is offline or not in refix
        for (const PlayerRow& r : rows_) {
            if (!steamlink::IsSteamVirtual(r.p.ip)) continue;
            uint64_t owner = steamlink::SteamIdOf(r.p.ip);
            const steamlink::Friend* ownerFr = nullptr;
            for (const auto& fr : friends) {
                if (fr.steamId == owner || fr.steamId == r.p.steamId) { ownerFr = &fr; break; }
            }
            if (ownerFr && (ownerFr->steamId == r.p.steamId || (!r.p.name.empty() && _stricmp(r.p.name.c_str(), ownerFr->name.c_str()) == 0))) {
                continue; // friend themselves
            }
            if (ownerFr && ownerFr->refix) continue; // covered by linked
            ++n;
        }

        if (n > 0) {
            ui::SectionLabel(T("Online in ReFix", "En línea en ReFix"), n);

            for (const auto& fr : friends) {
                if (!fr.refix) continue;
                const PlayerRow* frRow = rowFor(fr);
                const auto& linked = linkedFor(fr);

                if (frRow != nullptr && !linked.empty()) {
                    // Parent + children hierarchy ONLY when Steam profile is used AND other LAN profiles are active
                    DrawFriendRow(fr, width);
                    drawnFriends.insert(fr.steamId);
                    drawnProfiles.insert(fr.steamId);
                    drawnProfiles.insert(frRow->p.steamId);

                    for (const PlayerRow* lr : linked) {
                        if (drawnProfiles.insert(lr->p.steamId).second) {
                            DrawLinkedProfileRow(&fr, *lr, width, true); // true = sub-list branch
                        }
                    }
                } else if (frRow != nullptr) {
                    // Steam profile active alone
                    DrawFriendRow(fr, width);
                    drawnFriends.insert(fr.steamId);
                    drawnProfiles.insert(fr.steamId);
                    drawnProfiles.insert(frRow->p.steamId);
                } else if (!linked.empty()) {
                    // Steam profile NOT active in game, but other LAN profile(s) are: list normally with via tag
                    for (const PlayerRow* lr : linked) {
                        if (drawnProfiles.insert(lr->p.steamId).second) {
                            DrawLinkedProfileRow(&fr, *lr, width, false); // false = normal root-level row
                        }
                    }
                    // fr is not drawn here, will be displayed under its normal Steam status section below
                } else {
                    // ReFix active on Steam, waiting/connecting
                    DrawFriendRow(fr, width);
                    drawnFriends.insert(fr.steamId);
                    drawnProfiles.insert(fr.steamId);
                }
            }

            for (const PlayerRow& r : rows_) {
                if (!steamlink::IsSteamVirtual(r.p.ip)) continue;
                if (drawnProfiles.count(r.p.steamId)) continue;
                uint64_t owner = steamlink::SteamIdOf(r.p.ip);
                const steamlink::Friend* ownerFr = nullptr;
                for (const auto& fr : friends) {
                    if (fr.steamId == owner || fr.steamId == r.p.steamId) { ownerFr = &fr; break; }
                }
                if (ownerFr && (ownerFr->steamId == r.p.steamId || (!r.p.name.empty() && _stricmp(r.p.name.c_str(), ownerFr->name.c_str()) == 0))) {
                    continue; // friend themselves
                }
                DrawLinkedProfileRow(ownerFr, r, width, false);
                drawnProfiles.insert(r.p.steamId);
            }
            ImGui::Dummy(ImVec2(0, ui::S(6)));
        }
    }

    auto section = [&](const char* label, auto&& pick) {
        int n = 0;
        for (const auto& fr : friends) {
            if (drawnFriends.count(fr.steamId)) continue;
            n += pick(fr) ? 1 : 0;
        }
        if (!n) return;
        ui::SectionLabel(label, n);
        for (const auto& fr : friends) {
            if (drawnFriends.count(fr.steamId)) continue;
            if (pick(fr)) DrawFriendRow(fr, width);
        }
        ImGui::Dummy(ImVec2(0, ui::S(6)));
    };
    section(T("In-Game", "En partida"), [](const steamlink::Friend& x) { return x.playing; });
    section(T("Online", "Conectados"), [](const steamlink::Friend& x) { return !x.playing && x.personaState != 0; });
    section(T("Offline", "Desconectados"), [](const steamlink::Friend& x) { return x.personaState == 0; });
    if (friends.empty()) ui::TextColored(ui::color::Muted, T("Your Steam friends list is empty.", "Tu lista de amigos de Steam está vacía."));
    ImGui::EndChild();
    ui::EndCard();
}
#else
void App::DrawFriends(ImVec2, ImVec2) {}
#endif // REFIX_STEAM_LINK

} // namespace refix::overlay
