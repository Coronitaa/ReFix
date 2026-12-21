#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "overlay_ui_appearance.h"
#include "overlay_ui_blu.h"
#include "blu_license.h"
#include "overlay_color_presets.h"
#include "overlay_i18n.h"
#include "overlay_theme.h"
#include "styles/style_kit.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>

namespace refix::overlay {
namespace {

constexpr float kTileMinW = 128.0f;
constexpr float kPreviewH = 64.0f;
constexpr float kTileGap = 12.0f;
constexpr float kSwatch = 28.0f;
constexpr float kSwatchGap = 10.0f;

constexpr uint32_t kPrimaryPresets[] = {
    ui::Rgba(43, 212, 164), ui::Rgba(66, 140, 255), ui::Rgba(150, 110, 255), ui::Rgba(255, 95, 160),
    ui::Rgba(255, 170, 40), ui::Rgba(150, 220, 50), ui::Rgba(236, 64, 80),   ui::Rgba(190, 225, 255),
};
constexpr uint32_t kSecondaryPresets[] = {
    ui::Rgba(255, 150, 60), ui::Rgba(0, 230, 255),  ui::Rgba(255, 60, 200), ui::Rgba(255, 205, 70),
    ui::Rgba(190, 150, 255), ui::Rgba(60, 220, 170), ui::Rgba(255, 120, 100), ui::Rgba(240, 225, 200),
};

ImVec2 Offset(ImVec2 p, float dx, float dy) { return ImVec2(p.x + dx, p.y + dy); }

void CheckBadge(ImDrawList* dl, ImVec2 center, float radius) {
    dl->AddCircleFilled(center, radius, ui::color::Accent, 24);
    ui::GlyphCentered(dl, ui::F().body, radius * 1.25f, center, ui::color::AccentInk, ui::icon::Check);
}

// One style tile: live miniature, name, and for the chosen one an accent ring with a check.
bool StyleTile(int index, ImVec2 p0, float width, bool selected, const ui::Appearance& a) {
    const ui::Fonts& f = ui::F();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float h = ui::S(kPreviewH), labelH = f.caption->FontSize + ui::S(10);
    ImGui::SetCursorScreenPos(p0);
    ImGui::PushID(index);
    const bool clicked = ui::Clicked(ui::NavButton("##style", ImVec2(width, h + labelH)));
    const bool hover = ImGui::IsItemHovered();
    ImGui::PopID();
    if (hover && !selected) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    const ImVec2 p1(p0.x + width, p0.y + h);
    if (!ImGui::IsRectVisible(p0, ImVec2(p1.x, p1.y + labelH))) return clicked && !selected;   // scrolled out: no preview work
    ui::DrawStylePreview(dl, p0, p1, index, ui::PrimaryOf(a), ui::SecondaryOf(a), a.animated);
    const float ring = ui::S(3), r = ui::S(ui::kPreviewRounding) + ring;
    if (selected) dl->AddRect(Offset(p0, -ring, -ring), Offset(p1, ring, ring), ui::color::Accent, r, 0, ui::S(2));
    else if (hover) dl->AddRect(Offset(p0, -ring, -ring), Offset(p1, ring, ring), ui::Fade(ui::color::Text, 0.35f), r, 0, ui::S(1.5f));
    const ui::StyleDef& d = ui::StyleAt(index);
    const char* name = i18n::T(d.nameEn, d.nameEs);
    const ImVec2 ts = f.caption->CalcTextSizeA(f.caption->FontSize, FLT_MAX, 0, name);
    dl->AddText(f.caption, f.caption->FontSize, ImVec2(p0.x + (width - ts.x) * 0.5f, p1.y + ui::S(8)),
                selected ? ui::color::Accent : (hover ? ui::color::Text : ui::color::Muted), name);
    if (selected) CheckBadge(dl, Offset(p1, -ui::S(6), ui::S(6) - h), ui::S(10));
    if (!blu::StyleAllowed(index, blu::Active())) DrawBluBadge(dl, ImVec2(p1.x - ui::S(5), p0.y + ui::S(5)));
    return clicked && !selected;
}

bool SameRgb(uint32_t a, uint32_t b) { return (a & 0xFFFFFF) == (b & 0xFFFFFF); }

// Colour picker popup: wheel plus a hex field, both live.
bool ColorPopup(const char* id, uint32_t* custom, uint32_t current) {
    bool changed = false;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(ui::S(14), ui::S(14)));
    const bool open = ImGui::BeginPopup(id);
    ImGui::PopStyleVar();
    if (!open) return false;
    static char hex[8] = {};
    ImVec4 c = ImGui::ColorConvertU32ToFloat4(current);
    float rgb[3] = { c.x, c.y, c.z };
    const ImGuiColorEditFlags flags = ImGuiColorEditFlags_NoSidePreview | ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_NoLabel |
                                      ImGuiColorEditFlags_NoAlpha;
    const bool picked = ImGui::ColorPicker3("##picker", rgb, flags);
    if (picked) {
        *custom = ImGui::ColorConvertFloat4ToU32(ImVec4(rgb[0], rgb[1], rgb[2], 1.0f));
        changed = true;
    }
    if (picked || ImGui::IsWindowAppearing()) snprintf(hex, sizeof(hex), "%s", ui::FormatHex(picked ? *custom : current).c_str());
    ui::TextColored(ui::color::Muted, "#");
    ImGui::SameLine(0, ui::S(4));
    ImGui::SetNextItemWidth(ui::S(110));
    if (ImGui::InputText("##hex", hex, sizeof(hex), ImGuiInputTextFlags_CharsHexadecimal | ImGuiInputTextFlags_CharsUppercase)) {
        uint32_t parsed = 0;
        if (ui::ParseHex(hex, parsed)) {
            *custom = parsed;
            changed = true;
        }
    }
    ImGui::EndPopup();
    return changed;
}

// Round swatch; `fill` 0 draws the "+" bubble (outline with a plus) instead.
bool Swatch(const char* id, uint32_t fill, bool selected) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float d = ui::S(kSwatch);
    const ImVec2 p = ImGui::GetCursorScreenPos(), c(p.x + d * 0.5f, p.y + d * 0.5f);
    ImGui::PushID(id);
    const bool clicked = ui::Clicked(ui::NavButton("##swatch", ImVec2(d, d)));
    const bool hover = ImGui::IsItemHovered();
    ImGui::PopID();
    if (hover) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    if (fill) {
        dl->AddCircleFilled(c, d * 0.5f, fill, 32);
        dl->AddCircle(c, d * 0.5f, ui::Fade(ui::color::Text, 0.25f), 32, ui::S(1));
        if (selected) ui::GlyphCentered(dl, ui::F().body, d * 0.5f, c, ui::InkFor(fill), ui::icon::Check);
    } else {
        dl->AddCircleFilled(c, d * 0.5f, hover ? ui::color::RowHover : ui::color::Row, 32);
        dl->AddCircle(c, d * 0.5f, ui::color::Faint, 32, ui::S(1.5f));
        ui::GlyphCentered(dl, ui::F().body, d * 0.5f, c, hover ? ui::color::Text : ui::color::Muted, ui::icon::Add);
    }
    if (selected) dl->AddCircle(c, d * 0.5f + ui::S(3.5f), ui::color::Accent, 32, ui::S(2));
    ImGui::SetCursorScreenPos(ImVec2(p.x + d + ui::S(kSwatchGap), p.y));
    return clicked;
}

// Round bubble for a colour pair: half/half, or one blended disc for gradient presets.
bool PairSwatch(int index, const ui::ColorPreset& p, ImVec2 at, bool selected) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float d = ui::S(kSwatch);
    const ImVec2 c(at.x + d * 0.5f, at.y + d * 0.5f);
    ImGui::SetCursorScreenPos(at);
    ImGui::PushID(index);
    const bool clicked = ui::Clicked(ui::NavButton("##pair", ImVec2(d, d)));
    const bool hover = ImGui::IsItemHovered();
    ImGui::PopID();
    if (hover) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        ImGui::SetTooltip("%s", i18n::T(p.nameEn, p.nameEs));
    }
    if (p.gradient) {
        const int first = dl->VtxBuffer.Size;
        dl->AddCircleFilled(c, d * 0.5f, IM_COL32_WHITE, 32);
        for (int i = first; i < dl->VtxBuffer.Size; ++i) {
            const float t = std::clamp((dl->VtxBuffer[i].pos.x - at.x + dl->VtxBuffer[i].pos.y - at.y) / (d * 2.0f), 0.0f, 1.0f);
            dl->VtxBuffer[i].col = ui::kit::Mix(p.primary, p.secondary, t);
        }
    } else {
        dl->PathArcTo(c, d * 0.5f, 0.75f * 3.14159265f, 1.75f * 3.14159265f, 16);
        dl->PathFillConvex(p.primary);
        dl->PathArcTo(c, d * 0.5f, -0.25f * 3.14159265f, 0.75f * 3.14159265f, 16);
        dl->PathFillConvex(p.secondary);
    }
    dl->AddCircle(c, d * 0.5f, ui::Fade(ui::color::Text, 0.25f), 32, ui::S(1));
    if (selected) dl->AddCircle(c, d * 0.5f + ui::S(3.5f), ui::color::Accent, 32, ui::S(2));
    return clicked;
}

// "Presets": ready-made primary + secondary pairs, one click sets both colours.
bool PresetRow(ui::Appearance& a, uint32_t curPrimary, uint32_t curSecondary) {
    ImGui::PushFont(ui::F().strong);
    ImGui::TextUnformatted(i18n::T("Presets", "Combinaciones"));
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(0, ui::S(2)));
    const float d = ui::S(kSwatch), step = d + ui::S(kSwatchGap), avail = ImGui::GetContentRegionAvail().x - ui::S(8);
    const int cols = std::max(1, (int)((avail + ui::S(kSwatchGap)) / step));
    const ImVec2 start = ImGui::GetCursorScreenPos();
    bool changed = false;
    for (int i = 0; i < ui::kColorPresetCount; ++i) {
        const ui::ColorPreset& p = ui::kColorPresets[i];
        const bool selected = SameRgb(curPrimary, p.primary) && SameRgb(curSecondary, p.secondary);
        const ImVec2 at(start.x + ui::S(4) + (i % cols) * step, start.y + ui::S(4) + (i / cols) * (d + ui::S(12)));
        if (PairSwatch(i, p, at, selected) && !selected) {
            a.primary = p.primary;
            a.secondary = p.secondary;
            changed = true;
        }
    }
    const int rowsUsed = (ui::kColorPresetCount + cols - 1) / cols;
    ImGui::SetCursorScreenPos(ImVec2(start.x, start.y + rowsUsed * (d + ui::S(12)) + ui::S(6)));
    ImGui::Dummy(ImVec2(0, 0));
    return changed;
}

bool ColorRow(const char* id, const char* title, uint32_t* custom, uint32_t styleDefault, const uint32_t* presets, int count) {
    const uint32_t current = *custom ? *custom : styleDefault;
    bool changed = false;
    const float x0 = ImGui::GetCursorScreenPos().x;
    ImGui::PushID(id);
    ImGui::PushFont(ui::F().strong);
    ImGui::TextUnformatted(title);
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(0, ui::S(2)));
    const float y = ImGui::GetCursorScreenPos().y;
    ImGui::SetCursorScreenPos(ImVec2(ImGui::GetCursorScreenPos().x + ui::S(4), y + ui::S(4)));
    bool onPreset = false;
    for (int i = 0; i < count; ++i) {
        const bool selected = SameRgb(current, presets[i]);
        onPreset |= selected;
        char swatchId[8];
        snprintf(swatchId, sizeof(swatchId), "%d", i);
        if (Swatch(swatchId, presets[i], selected) && !selected) {
            *custom = presets[i];
            changed = true;
        }
    }
    const ImVec2 plusAt = ImGui::GetCursorScreenPos();
    if (Swatch("custom", onPreset ? 0 : current, !onPreset)) ImGui::OpenPopup("##picker");
    ImGui::SetNextWindowPos(ImVec2(plusAt.x, plusAt.y + ui::S(kSwatch) + ui::S(8)), ImGuiCond_Appearing);
    changed |= ColorPopup("##picker", custom, current);
    ImGui::SetCursorScreenPos(ImVec2(x0, y + ui::S(kSwatch) + ui::S(14)));
    ImGui::Dummy(ImVec2(0, 0));
    ImGui::PopID();
    return changed;
}

} // namespace

bool DrawStyleBubbles(settings::Values& v) {
    const float gap = ui::S(kTileGap), avail = ImGui::GetContentRegionAvail().x;
    const int cols = std::max(2, (int)((avail + gap) / (ui::S(kTileMinW) + gap)));
    const float width = (avail - gap * (cols - 1)) / cols;
    const float rowH = ui::S(kPreviewH) + ui::F().caption->FontSize + ui::S(10) + gap;
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const int count = ui::StyleCount();
    bool changed = false;
    const bool member = blu::Active();
    const ui::Appearance shown = blu::Gate(v.appearance, member);
    ImGui::SetCursorScreenPos(ImVec2(origin.x, origin.y + ui::S(4)));
    const ImVec2 start = ImGui::GetCursorScreenPos();
    for (int i = 0; i < count; ++i) {
        const ImVec2 p0(start.x + (i % cols) * (width + gap), start.y + (i / cols) * rowH);
        if (StyleTile(i, p0, width, shown.style == i, shown)) {
            if (blu::StyleAllowed(i, member)) {
                v.appearance.style = i;
                changed = true;
            } else {
                RequestBlu();
            }
        }
    }
    ImGui::SetCursorScreenPos(ImVec2(origin.x, start.y + ((count + cols - 1) / cols) * rowH));
    ImGui::Dummy(ImVec2(avail, 0));
    if (shown.style != v.appearance.style) {   // the saved BLU choice is kept (profiles.ini) and comes back with BLU
        const ui::StyleDef& saved = ui::StyleAt(v.appearance.style);
        const std::string note = std::string(i18n::T("Your saved style, ", "Tu estilo guardado, ")) + i18n::T(saved.nameEn, saved.nameEs) +
                                 i18n::T(", is locked without BLU and returns when it is active.",
                                         ", está bloqueado sin BLU y vuelve cuando esté activo.");
        ui::TextColored(ui::color::Muted, note.c_str());
    }
    return changed;
}

bool DrawAppearanceColors(settings::Values& v) {
    if (!blu::Active()) {
        ui::TextColored(ui::color::Muted, i18n::T("Your own colours are part of ReFix BLU.",
                                                  "Elegir tus colores es parte de ReFix BLU."));
        if (v.appearance.primary || v.appearance.secondary)
            ui::TextColored(ui::color::Muted, i18n::T("Your saved colours are locked and return when BLU is active.",
                                                      "Tus colores guardados están bloqueados y vuelven cuando BLU esté activo."));
        if (ui::SecondaryButton(i18n::T("Unlock with BLU", "Desbloquear con BLU"))) RequestBlu();
        return false;
    }
    ui::Appearance& a = v.appearance;
    const ui::StyleDef& d = ui::StyleAt(a.style);
    bool changed = PresetRow(a, a.primary ? a.primary : d.primary, a.secondary ? a.secondary : d.secondary);
    changed |= ColorRow("primary", i18n::T("Primary colour", "Color principal"), &a.primary, d.primary, kPrimaryPresets,
                        (int)(sizeof(kPrimaryPresets) / sizeof(kPrimaryPresets[0])));
    changed |= ColorRow("secondary", i18n::T("Secondary colour", "Color secundario"), &a.secondary, d.secondary, kSecondaryPresets,
                        (int)(sizeof(kSecondaryPresets) / sizeof(kSecondaryPresets[0])));
    ImGui::Dummy(ImVec2(0, ui::S(4)));
    const bool custom = a.primary || a.secondary;
    const std::string reset = std::string(ui::icon::Refresh) + "  " + i18n::T("Reset colours", "Restablecer colores");
    if (ui::SecondaryButton(reset.c_str(), ImVec2(0, 0), custom)) {
        a.primary = 0;
        a.secondary = 0;
        changed = true;
    }
    ui::Tooltip(custom ? i18n::T("Back to this style's own colours", "Volver a los colores propios de este estilo")
                       : i18n::T("Already using this style's colours", "Ya usa los colores de este estilo"));
    return changed;
}

bool DrawOpacitySlider(settings::Values& v) {
    ImGui::PushFont(ui::F().caption);
    ImGui::PushTextWrapPos(0.0f);
    ui::TextColored(ui::color::Muted, i18n::T("The backdrop and the cards fade separately. Elements, windows and menus keep a readable minimum.",
                                              "El fondo y las tarjetas se atenúan por separado. Los elementos, ventanas y menús mantienen un mínimo legible."));
    ImGui::PopTextWrapPos();
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(0, ui::S(4)));
    ui::Appearance& a = v.appearance;
    bool changed = ui::SliderRow("##backdropOpacity", i18n::T("Backdrop opacity", "Opacidad del fondo"), a.backdropOpacity,
                                 ui::kMinBackdropOpacity, 100).changed;
    changed |= ui::SliderRow("##cardOpacity", i18n::T("Card opacity", "Opacidad de las tarjetas"), a.cardOpacity,
                             ui::kMinCardOpacity, 100).changed;
    return changed;
}

} // namespace refix::overlay
