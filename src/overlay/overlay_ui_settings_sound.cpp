// See overlay_ui_settings_sound.h.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "overlay_ui_settings_sound.h"
#include "overlay_ui_blu.h"
#include "blu_license.h"
#include "overlay_i18n.h"
#include "overlay_sound_packs.h"
#include "overlay_theme.h"

#include <algorithm>
#include <cstdio>
#include <string>

namespace refix::overlay {
namespace {

namespace snd = sound;

constexpr float kRowPad = 14.0f;
constexpr float kRowGap = 6.0f;
constexpr float kTileW = 104.0f;
constexpr float kTileH = 90.0f;
constexpr float kTileGap = 8.0f;
constexpr float kTryD = 24.0f;      // the small play button on a tile
constexpr float kListenRowH = 40.0f;
constexpr float kCueRowH = 56.0f;
constexpr float kButtonH = 32.0f;
constexpr size_t kNameBuf = 64;

// A change made this frame is applied by the caller after we return: the confirming sound plays on the next one.
bool g_previewNext = false;
snd::Cue g_previewCue = snd::Cue::Select;
std::string g_status;   // last import error, shown under the pack name until the next action

void PlayPendingPreview() {
    if (!g_previewNext) return;
    g_previewNext = false;
    snd::Preview(g_previewCue);
}

void QueuePreview(snd::Cue cue) {
    g_previewNext = true;
    g_previewCue = cue;
}

const char* PackIcon(const snd::PackInfo& p) {
    static const struct { const char* id; const char* glyph; } kIcons[] = {
        { "click", ui::icon::Switch }, { "retro", ui::icon::Game }, { "scifi", ui::icon::Speed }, { "minimal", ui::icon::ChevronDown },
        { "airhorn", ui::icon::News }, { "boom", ui::icon::Volume }, { "hitmarker", ui::icon::Add }, { "rimshot", ui::icon::Chat },
        { "scratch", ui::icon::Refresh }, { "trap", ui::icon::Star }, { "coins", ui::icon::StarFill }, { "cartoon", ui::icon::People },
        { "dialup", ui::icon::Lan }, { "lofi", ui::icon::Cloud }, { "chaching", ui::icon::Store }, { "reggaeton", ui::icon::Globe } };
    if (p.custom) return ui::icon::Folder;
    for (const auto& i : kIcons)
        if (p.id == i.id) return i.glyph;
    return ui::icon::Bell;
}

// One round tile: icon bubble over the name. Selected = accent ring and a check. `demo` (nullable) adds the
// small play button in the corner: set to true when it was pressed; `demoOn` shows it as "stop".
bool PackTile(const char* id, const char* glyph, const std::string& name, bool selected, ImVec2 p0, const char* tip = nullptr,
              bool* demo = nullptr, bool demoOn = false) {
    const ui::Fonts& f = ui::F();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 size(ui::S(kTileW), ui::S(kTileH));
    const ImVec2 p1(p0.x + size.x, p0.y + size.y);
    ImGui::SetCursorScreenPos(p0);
    ImGui::PushID(id);
    if (demo) ImGui::SetNextItemAllowOverlap();   // the "try" button drawn on top must win the click
    const bool clicked = ui::NavButton("##tile", size);
    const bool hover = ImGui::IsItemHovered();
    if (hover && tip && *tip) ui::Tooltip(tip);
    if (hover) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    ui::DrawElement(dl, p0, p1, selected ? ui::color::AccentSoft : (hover ? ui::color::RowHover : ui::color::Row), ui::S(16));
    if (selected) dl->AddRect(p0, p1, ui::color::Accent, ui::S(16), 0, ui::S(2));
    const ImVec2 c(p0.x + size.x * 0.5f, p0.y + ui::S(32));
    dl->AddCircleFilled(c, ui::S(21), selected ? ui::color::Accent : ui::color::PanelRaised, 32);
    ui::GlyphCentered(dl, f.heading, f.heading->FontSize, c, selected ? ui::color::AccentInk : ui::color::Muted, glyph);
    if (selected) {
        const ImVec2 k(c.x - ui::S(36), c.y - ui::S(18));
        dl->AddCircleFilled(k, ui::S(8), ui::color::Accent, 20);
        dl->AddCircle(k, ui::S(8), ui::color::Panel, 20, ui::S(2));
        ui::GlyphCentered(dl, f.caption, f.caption->FontSize * 0.7f, k, ui::color::AccentInk, ui::icon::Check);
    }
    const std::string label = ui::Ellipsize(name, size.x - ui::S(10));
    const float tw = f.strong->CalcTextSizeA(f.strong->FontSize, FLT_MAX, 0, label.c_str()).x;
    dl->AddText(f.strong, f.strong->FontSize, ImVec2(c.x - tw * 0.5f, p0.y + ui::S(62)), selected ? ui::color::Accent : ui::color::Text,
                label.c_str());
    if (demo) {
        ImGui::SetCursorScreenPos(ImVec2(p1.x - ui::S(kTryD) - ui::S(4), p0.y + ui::S(4)));
        if (ui::IconButton("try", demoOn ? ui::icon::Close : ui::icon::Join, demoOn ? i18n::T("Stop", "Parar") : i18n::T("Try this pack", "Probar este paquete"),
                           ui::color::Accent, true, ui::S(kTryD)))
            *demo = true;
    }
    ImGui::PopID();
    return clicked;
}

const char* GroupTitle(snd::CueGroup g) {
    switch (g) {
    case snd::CueGroup::Open: return i18n::T("Open overlay", "Abrir el overlay");
    case snd::CueGroup::Close: return i18n::T("Close overlay", "Cerrar el overlay");
    case snd::CueGroup::Click: return i18n::T("Click", "Clic");
    case snd::CueGroup::Move: return i18n::T("Move selection", "Mover la selección");
    case snd::CueGroup::Notify: return i18n::T("Notification", "Notificación");
    default: return i18n::T("Achievement", "Logro");
    }
}

const char* ImportErrorText(snd::ImportError e) {
    switch (e) {
    case snd::ImportError::Unsupported:
        return i18n::T("Windows cannot read this audio format. Try a WAV, MP3, M4A, WMA or FLAC file.",
                       "Windows no puede leer este formato de audio. Prueba con un archivo WAV, MP3, M4A, WMA o FLAC.");
    case snd::ImportError::Unreadable: return i18n::T("The file could not be opened.", "No se pudo abrir el archivo.");
    case snd::ImportError::Silent: return i18n::T("The file is empty or silent.", "El archivo está vacío o en silencio.");
    case snd::ImportError::Disk: return i18n::T("The sound could not be saved. Does the pack still exist?", "No se pudo guardar el sonido. ¿Sigue existiendo el paquete?");
    default: return "";
    }
}

void PollImportResult() {
    snd::ImportResult r;
    if (!snd::PollImport(r)) return;
    g_status = ImportErrorText(r.error);
    if (r.error != snd::ImportError::None) return;
    snd::Reload();
    snd::Preview(snd::PreviewCue(r.group));
}

// Name of the custom pack (editable) and its delete button with a small confirmation.
bool DrawPackHeader(settings::Values& v) {
    static std::string s_id;
    static char s_name[kNameBuf] = {};
    static bool s_confirm = false;
    if (s_id != v.soundPack) {
        s_id = v.soundPack;
        s_confirm = false;
        for (const snd::PackInfo& p : snd::Packs())
            if (p.id == s_id) std::snprintf(s_name, kNameBuf, "%s", p.nameEn.c_str());
    }
    const float width = ImGui::GetContentRegionAvail().x;
    ImGui::SetNextItemWidth(std::min(width - ui::S(200), ui::S(300)));
    ImGui::InputTextWithHint("##packname", i18n::T("Pack name", "Nombre del paquete"), s_name, kNameBuf);
    if (ImGui::IsItemDeactivatedAfterEdit() && snd::RenamePack(s_id, s_name)) g_status.clear();
    ImGui::SameLine(0, ui::S(12));
    if (!s_confirm) {
        if (ui::DangerButton(i18n::T("Delete pack", "Eliminar paquete"), ImVec2(0, ui::S(kButtonH)))) s_confirm = true;
        return false;
    }
    bool deleted = false;
    ui::TextColored(ui::color::DangerMuted, i18n::T("Delete it?", "¿Eliminarlo?"));
    ImGui::SameLine(0, ui::S(10));
    if (ui::DangerButton(i18n::T("Yes, delete", "Sí, eliminar"), ImVec2(0, ui::S(kButtonH)))) {
        snd::DeletePack(s_id);
        v.soundPack = "soft";
        g_status.clear();
        QueuePreview(snd::Cue::Select);
        s_confirm = false;
        deleted = true;
    }
    ImGui::SameLine(0, ui::S(8));
    if (ui::SecondaryButton(i18n::T("Cancel", "Cancelar"), ImVec2(0, ui::S(kButtonH)))) s_confirm = false;
    return deleted;
}

// One cue group: name, chosen file, preview, choose, clear.
void DrawCueRow(const std::string& packId, snd::CueGroup g) {
    const ui::Fonts& f = ui::F();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float width = ImGui::GetContentRegionAvail().x, pad = ui::S(kRowPad), h = ui::S(kCueRowH);
    const ImVec2 p0 = ImGui::GetCursorScreenPos(), p1(p0.x + width, p0.y + h);
    ui::DrawElement(dl, p0, p1, ui::color::Row, ui::S(12));
    const std::string file = snd::CueFileName(packId, g);
    const float chooseW = ui::S(120), btn = ui::S(kButtonH);
    const float buttonsW = btn + chooseW + btn + ui::S(16);
    const float textW = width - pad * 2 - buttonsW;
    dl->AddText(f.strong, f.strong->FontSize, ImVec2(p0.x + pad, p0.y + ui::S(9)), ui::color::Text, GroupTitle(g));
    const std::string shown = file.empty() ? i18n::T("Default", "Predeterminado") : ui::Ellipsize(file, textW);
    dl->AddText(f.caption, f.caption->FontSize, ImVec2(p0.x + pad, p0.y + ui::S(9) + f.strong->FontSize + ui::S(3)),
                file.empty() ? ui::color::Faint : ui::color::Muted, shown.c_str());
    const float y = p0.y + (h - btn) * 0.5f;
    float x = p1.x - pad - buttonsW + ui::S(16);
    ImGui::PushID((int)g);
    ImGui::SetCursorScreenPos(ImVec2(p1.x - pad - buttonsW, y));
    if (ui::IconButton("play", ui::icon::Join, i18n::T("Preview", "Escuchar"), ui::color::Accent, true, btn))
        snd::Preview(snd::PreviewCue(g));
    ImGui::SetCursorScreenPos(ImVec2(x - ui::S(16) + btn + ui::S(8), y));
    if (ui::SecondaryButton(i18n::T("Choose...", "Elegir..."), ImVec2(chooseW, btn), !snd::ImportBusy())) {
        g_status.clear();
        snd::BeginImport(packId, g);
    }
    ImGui::SetCursorScreenPos(ImVec2(p1.x - pad - btn, y));
    if (ui::IconButton("clear", ui::icon::Close, i18n::T("Back to the default sound", "Volver al sonido predeterminado"), ui::color::Danger,
                       !file.empty(), btn)) {
        snd::ClearCue(packId, g);
        snd::Reload();
    }
    ImGui::PopID();
    ImGui::SetCursorScreenPos(ImVec2(p0.x, p1.y + ui::S(kRowGap)));
    ImGui::Dummy(ImVec2(0, 0));
}

const char* CueName(snd::Cue c) {
    switch (c) {
    case snd::Cue::Open: return i18n::T("Overlay opens", "Se abre el overlay");
    case snd::Cue::Close: return i18n::T("Overlay closes", "Se cierra el overlay");
    case snd::Cue::Select: return i18n::T("Click", "Clic");
    case snd::Cue::Move: return i18n::T("Move selection", "Mover la selección");
    case snd::Cue::Notify: return i18n::T("Notification", "Notificación");
    case snd::Cue::Denied: return i18n::T("Not possible", "No es posible");
    case snd::Cue::AchievementProgress: return i18n::T("Achievement progress", "Progreso de logro");
    case snd::Cue::AchievementCommon: return i18n::T("Achievement: common", "Logro: común");
    case snd::Cue::AchievementUncommon: return i18n::T("Achievement: uncommon", "Logro: poco común");
    case snd::Cue::AchievementRare: return i18n::T("Achievement: rare", "Logro: raro");
    case snd::Cue::AchievementVeryRare: return i18n::T("Achievement: very rare", "Logro: muy raro");
    default: return i18n::T("Achievement: ultra rare", "Logro: ultra raro");
    }
}

// "Listen to sounds": one play row per cue of the selected built-in pack.
void DrawListenList() {
    static bool s_open = false;
    if (ui::SecondaryButton(s_open ? i18n::T("Hide sounds", "Ocultar sonidos") : i18n::T("Listen to sounds", "Escuchar sonidos"),
                            ImVec2(0, ui::S(kButtonH))))
        s_open = !s_open;
    if (!s_open) return;
    ImGui::Dummy(ImVec2(0, ui::S(kRowGap)));
    const ui::Fonts& f = ui::F();
    for (int i = 0; i < snd::kCueCount; ++i) {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const float width = ImGui::GetContentRegionAvail().x, h = ui::S(kListenRowH), btn = ui::S(kButtonH);
        const ImVec2 p0 = ImGui::GetCursorScreenPos(), p1(p0.x + width, p0.y + h);
        ui::DrawElement(dl, p0, p1, ui::color::Row, ui::S(12));
        dl->AddText(f.strong, f.strong->FontSize, ImVec2(p0.x + ui::S(kRowPad), p0.y + (h - f.strong->FontSize) * 0.5f), ui::color::Text,
                    CueName((snd::Cue)i));
        ImGui::PushID(i);
        ImGui::SetCursorScreenPos(ImVec2(p1.x - ui::S(kRowPad) - btn, p0.y + (h - btn) * 0.5f));
        if (ui::IconButton("play", ui::icon::Join, i18n::T("Preview", "Escuchar"), ui::color::Accent, true, btn)) snd::Preview((snd::Cue)i);
        ImGui::PopID();
        ImGui::SetCursorScreenPos(ImVec2(p0.x, p1.y + ui::S(4)));
        ImGui::Dummy(ImVec2(0, 0));
    }
}

} // namespace

bool DrawSoundVolume(settings::Values& v) {
    PlayPendingPreview();
    static int s_draft = -1;   // while dragging: the volume is applied (buffers rebuilt) only when the slider is let go
    int value = s_draft >= 0 ? s_draft : v.soundVolume;
    const ui::SliderState st = ui::SliderRow("##volume", i18n::T("Volume", "Volumen"), value, 0, 100);
    if (st.active || st.changed) s_draft = value;
    bool changed = false;
    if (st.released || (st.changed && !st.active)) {
        v.soundVolume = value;
        s_draft = -1;
        QueuePreview(snd::Cue::Select);
        changed = true;
    }
    ImGui::Dummy(ImVec2(0, ui::S(kRowGap)));
    return changed;
}

bool DrawSoundPacks(settings::Values& v) {
    snd::TickDemo();
    const std::vector<snd::PackInfo>& packs = snd::Packs();
    const bool canAdd = (int)packs.size() < snd::BuiltinPackCount() + snd::kMaxCustomPacks;
    const int total = (int)packs.size() + (canAdd ? 1 : 0);
    const float tileW = ui::S(kTileW), tileH = ui::S(kTileH), gap = ui::S(kTileGap);
    const int perRow = std::max(1, (int)((ImGui::GetContentRegionAvail().x + gap) / (tileW + gap)));
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    bool changed = false;
    std::string pick;
    const bool member = blu::Active();
    const std::string shown = blu::GatePack(v.soundPack, member);
    for (int i = 0; i < total; ++i) {
        const ImVec2 pos(origin.x + (i % perRow) * (tileW + gap), origin.y + (i / perRow) * (tileH + gap));
        if (i < (int)packs.size()) {
            const snd::PackInfo& p = packs[i];
            bool demo = false;
            const std::string tip = i18n::T(p.descEn.c_str(), p.descEs.c_str());
            const bool allowed = blu::PackAllowed(p.id, member);
            if (PackTile(p.id.c_str(), PackIcon(p), i18n::T(p.nameEn.c_str(), p.nameEs.c_str()), shown == p.id, pos, tip.c_str(), &demo,
                         snd::DemoRunning(p.id)) && shown != p.id) {
                if (allowed) pick = p.id;
                else RequestBlu();
            }
            if (!allowed)   // bottom of the icon bubble: the corner above holds the "try" button
                DrawBluBadge(ImGui::GetWindowDrawList(), ImVec2(pos.x + tileW * 0.5f + ui::S(14), pos.y + ui::S(44)));
            if (demo) {
                if (snd::DemoRunning(p.id)) snd::StopDemo();
                else snd::PlayDemo(p.id);
            }
        } else if (PackTile("new", ui::icon::Add, i18n::T("+ New pack", "+ Nuevo paquete"), false, pos)) {
            const std::string name = std::string(i18n::T("Custom pack", "Paquete personalizado")) + " " + std::to_string(packs.size() - snd::BuiltinPackCount() + 1);
            pick = snd::CreatePack(name);
            g_status.clear();
        }
    }
    const int rows = (total + perRow - 1) / perRow;
    ImGui::SetCursorScreenPos(ImVec2(origin.x, origin.y + rows * (tileH + gap)));
    ImGui::Dummy(ImVec2(0, 0));
    if (shown != v.soundPack)   // the saved BLU pack is kept (profiles.ini) and comes back with BLU
        ui::TextColored(ui::color::Muted, i18n::T("Your saved sound pack is locked without BLU and returns when it is active.",
                                                  "Tu paquete de sonidos guardado está bloqueado sin BLU y vuelve cuando esté activo."));
    if (!pick.empty()) {
        v.soundPack = pick;
        QueuePreview(snd::Cue::Select);
        changed = true;
    }
    if (snd::IsBuiltinPackId(shown)) {
        ImGui::Dummy(ImVec2(0, ui::S(4)));
        DrawListenList();
    }
    return changed;
}

bool DrawSoundPackEditor(settings::Values& v) {
    if (!sound::IsCustomPackId(v.soundPack)) return false;
    PollImportResult();
    const bool deleted = DrawPackHeader(v);
    if (deleted) return true;
    if (!g_status.empty()) {
        ImGui::PushFont(ui::F().caption);
        ImGui::PushTextWrapPos(0.0f);
        ui::TextColored(ui::color::Danger, g_status.c_str());
        ImGui::PopTextWrapPos();
        ImGui::PopFont();
    } else if (snd::ImportBusy()) {
        ui::TextColored(ui::color::Muted, i18n::T("Choose a file in the window that opened...", "Elige un archivo en la ventana que se abrió..."));
    } else {
        ImGui::PushFont(ui::F().caption);
        ui::TextColored(ui::color::Muted, i18n::T("Empty slots use the Soft sound. WAV, MP3, M4A, WMA and FLAC work; the sound is copied into ReFix.",
                                                  "Los huecos vacíos usan el sonido Suave. Sirven WAV, MP3, M4A, WMA y FLAC; el sonido se copia dentro de ReFix."));
        ImGui::PopFont();
    }
    ImGui::Dummy(ImVec2(0, ui::S(8)));
    for (int g = 0; g < snd::kCueGroupCount; ++g) DrawCueRow(v.soundPack, (snd::CueGroup)g);
    return false;
}

} // namespace refix::overlay
