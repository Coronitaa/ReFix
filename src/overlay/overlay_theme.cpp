#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "overlay_theme.h"
#include "blu_license.h"
#include "overlay_appearance.h"
#include "overlay_settings.h"
#include "overlay_sound.h"
#include "refix_icons_font.h"
#include "../imgui/imgui_internal.h"
#ifdef REFIX_LAN_EDITION
#include "../unreal_steam_emu.h"
#endif

#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <unordered_map>

namespace refix::overlay::ui {

static bool g_tooltipsAbove = false;   // see SetTooltipsAbove
namespace {

Fonts g_fonts;

struct Stock {
    ImU32 from;
    ImU32 to;
    const char* glyph;
};
// Gradient badge + white glyph. Same order on every PC: only the index travels over the network.
const Stock kStock[] = {
    { IM_COL32(255, 107, 107, 255), IM_COL32(196, 69, 105, 255), "\xEE\x9F\xBC" },  // controller
    { IM_COL32(79, 172, 254, 255), IM_COL32(0, 200, 230, 255), "\xEE\xA6\x9A" },    // robot
    { IM_COL32(247, 151, 30, 255), IM_COL32(255, 210, 0, 255), "\xEE\xA5\x85" },    // bolt
    { IM_COL32(246, 180, 80, 255), IM_COL32(253, 120, 100, 255), "\xEE\x9C\x86" },  // sun
    { IM_COL32(102, 126, 234, 255), IM_COL32(118, 75, 162, 255), "\xEE\x9C\x88" },  // moon
    { IM_COL32(40, 200, 110, 255), IM_COL32(40, 210, 190, 255), "\xEE\xA4\x89" },   // world
    { IM_COL32(250, 112, 154, 255), IM_COL32(240, 190, 60, 255), "\xEE\xAA\x86" },  // puzzle
    { IM_COL32(48, 207, 208, 255), IM_COL32(51, 8, 103, 255), "\xEE\x9D\xAE" },     // smile
    { IM_COL32(161, 140, 209, 255), IM_COL32(230, 150, 210, 255), "\xEE\xA3\x96" }, // music
    { IM_COL32(255, 154, 68, 255), IM_COL32(252, 96, 118, 255), "\xEE\xB5\x96" },   // pizza
    { IM_COL32(220, 110, 250, 255), IM_COL32(245, 87, 108, 255), "\xEE\xAD\x91" },  // heart
    { IM_COL32(11, 163, 96, 255), IM_COL32(60, 186, 146, 255), "\xEE\xA3\xA1" },    // thumbs up
};
static_assert(sizeof(kStock) / sizeof(kStock[0]) == 12, "kStockAvatarCount in profile_store.h");

std::string FontPath(const char* file) {
    char dir[MAX_PATH] = {};
    GetWindowsDirectoryA(dir, MAX_PATH);
    return std::string(dir) + "\\Fonts\\" + file;
}

bool Exists(const std::string& p) { return GetFileAttributesA(p.c_str()) != INVALID_FILE_ATTRIBUTES; }

std::string TextFontPath(bool bold) {
    // Wine prefixes normally have Tahoma/Arial, but not Microsoft's Segoe UI.
    const char* regular[] = { "segoeui.ttf", "tahoma.ttf", "arial.ttf", "verdana.ttf" };
    const char* strong[] = { "seguisb.ttf", "segoeuib.ttf", "tahomabd.ttf", "arialbd.ttf", "verdanab.ttf" };
    if (bold) {
        for (const char* name : strong) if (Exists(FontPath(name))) return FontPath(name);
    }
    for (const char* name : regular) if (Exists(FontPath(name))) return FontPath(name);
    return {};
}

const ImWchar* TextRanges() {
    static const ImWchar ranges[] = {
        0x0020, 0x00FF, // Basic Latin + Latin-1 (á é í ó ú ñ ¿ ¡)
        0x0100, 0x024F, // Latin Extended-A/B (Polish, Turkish, etc.)
        0x0370, 0x03FF, // Greek
        0x0400, 0x052F, // Cyrillic + Cyrillic Supplement (Russian, Ukrainian)
        0x1E00, 0x1EFF, // Latin Extended Additional
        0x2000, 0x206F, // punctuation (…, –, ·)
        0x20AC, 0x20AC,
        0,
    };
    return ranges;
}

const char* ActiveGameLanguage() {
#ifdef REFIX_LAN_EDITION
    const char* lang = UnrealSteamEmu::GetGameLanguage();
    return (lang && lang[0]) ? lang : "english";
#else
    return "english";
#endif
}

std::string FirstExistingFont(std::initializer_list<const char*> candidates) {
    for (const char* name : candidates) {
        const std::string p = FontPath(name);
        if (Exists(p)) return p;
    }
    return {};
}

// Only merge CJK/Japanese/Korean/Thai glyph ranges when the active game language requires them,
// avoiding extra DX11 atlas VRAM and startup cost for Latin/Cyrillic languages.
void MergeMultilingualFonts(ImGuiIO& io, float px, bool bold) {
    const char* lang = ActiveGameLanguage();
    auto merge = [&](const std::string& path, const ImWchar* ranges) {
        if (path.empty() || !ranges) return;
        ImFontConfig mc;
        mc.MergeMode = true;
        mc.SizePixels = std::round(px);
        mc.OversampleH = 1;
        mc.OversampleV = 1;
        mc.PixelSnapH = true;
        io.Fonts->AddFontFromFileTTF(path.c_str(), mc.SizePixels, &mc, ranges);
    };

    if (_stricmp(lang, "schinese") == 0 || _stricmp(lang, "zh-cn") == 0 ||
        _stricmp(lang, "zh_cn") == 0 || _stricmp(lang, "chinese") == 0) {
        const std::string scFont = bold
            ? FirstExistingFont({ "msyhbd.ttc", "msyh.ttc", "simhei.ttf", "simsun.ttc" })
            : FirstExistingFont({ "msyh.ttc", "simhei.ttf", "simsun.ttc" });
        merge(scFont, io.Fonts->GetGlyphRangesChineseSimplifiedCommon());
    } else if (_stricmp(lang, "tchinese") == 0 || _stricmp(lang, "zh-tw") == 0 ||
               _stricmp(lang, "zh_tw") == 0) {
        const std::string tcFont = bold
            ? FirstExistingFont({ "msjhbd.ttc", "msjh.ttc", "msyhbd.ttc", "msyh.ttc" })
            : FirstExistingFont({ "msjh.ttc", "msyh.ttc", "mingliu.ttc" });
        merge(tcFont, io.Fonts->GetGlyphRangesChineseFull());
    } else if (_strnicmp(lang, "japanese", 8) == 0 || _stricmp(lang, "ja") == 0) {
        const std::string jpFont = bold
            ? FirstExistingFont({ "YuGothB.ttc", "meiryob.ttc", "YuGothR.ttc", "meiryo.ttc", "msgothic.ttc" })
            : FirstExistingFont({ "YuGothR.ttc", "meiryo.ttc", "msgothic.ttc" });
        merge(jpFont, io.Fonts->GetGlyphRangesJapanese());
    } else if (_strnicmp(lang, "korea", 5) == 0 || _stricmp(lang, "ko") == 0) {
        const std::string krFont = bold
            ? FirstExistingFont({ "malgunbd.ttf", "malgun.ttf", "gulim.ttc" })
            : FirstExistingFont({ "malgun.ttf", "gulim.ttc" });
        merge(krFont, io.Fonts->GetGlyphRangesKorean());
    } else if (_strnicmp(lang, "thai", 4) == 0 || _stricmp(lang, "th") == 0) {
        const std::string thFont = FirstExistingFont({ "leelawui.ttf", "tahoma.ttf", "cordia.ttf" });
        merge(thFont, io.Fonts->GetGlyphRangesThai());
    }
}

const ImWchar* IconRanges() {
    static const ImWchar ranges[] = { 0xE700, 0xF8FF, 0 };
    return ranges;
}

// Segoe icons from Windows\Fonts, or the embedded copy when the prefix has none (Wine/Proton showed "?").
ImFont* AddIconFont(const std::string& path, float px, ImFontConfig& cfg) {
    ImGuiIO& io = ImGui::GetIO();
    if (!path.empty()) return io.Fonts->AddFontFromFileTTF(path.c_str(), px, &cfg, IconRanges());
    cfg.FontDataOwnedByAtlas = false;  // static data, the atlas must not free it
    return io.Fonts->AddFontFromMemoryTTF(const_cast<unsigned char*>(kReFixIconsTtf), (int)sizeof(kReFixIconsTtf),
                                          px, &cfg, IconRanges());
}

ImFont* AddFont(const std::string& text, const std::string& icons, float px, float iconPx, bool bold = false) {
    ImGuiIO& io = ImGui::GetIO();
    ImFontConfig cfg;
    cfg.SizePixels = std::round(px);
    cfg.OversampleH = 3;
    cfg.OversampleV = 2;
    cfg.PixelSnapH = false;
    ImFont* f = !text.empty() ? io.Fonts->AddFontFromFileTTF(text.c_str(), cfg.SizePixels, &cfg, TextRanges()) : nullptr;
    // Preserve the requested size and hierarchy even in a minimal Wine prefix.
    if (!f) f = io.Fonts->AddFontDefault(&cfg);
    MergeMultilingualFonts(io, px, bold);
    ImFontConfig ic;
    ic.MergeMode = true;
    ic.PixelSnapH = true;
    ic.GlyphOffset = ImVec2(0, iconPx * 0.12f);
    ic.GlyphMinAdvanceX = iconPx;
    AddIconFont(icons, iconPx, ic);
    return f;
}

ImU32 Alpha(ImU32 c, float a) {
    const int alpha = (int)(((c >> IM_COL32_A_SHIFT) & 0xFF) * a);
    return (c & ~IM_COL32_A_MASK) | ((ImU32)alpha << IM_COL32_A_SHIFT);
}

ImU32 Darken(ImU32 c, float k) {
    const int r = (int)(((c >> IM_COL32_R_SHIFT) & 0xFF) * k), g = (int)(((c >> IM_COL32_G_SHIFT) & 0xFF) * k),
              b = (int)(((c >> IM_COL32_B_SHIFT) & 0xFF) * k);
    return IM_COL32(r, g, b, (c >> IM_COL32_A_SHIFT) & 0xFF);
}

// Buttons are drawn by hand so every state reads clearly: hover lifts the fill, pressing darkens it and
// nudges the label down a pixel, and disabled gets its own flat surface with readable grey text instead of
// ImGui's half-transparent fade (which made labels hard to read over a game). The keyboard/controller
// focus ring is ImGui's nav cursor (accent). Labels are always centred and shortened with "…" when needed.
bool StyledButton(const char* label, ImVec2 size, bool enabled, ImU32 fill, ImU32 hover, ImU32 ink, ImU32 border) {
    ImGui::PushFont(F().strong);
    const char* labelEnd = strstr(label, "##");
    std::string text(label, labelEnd ? (size_t)(labelEnd - label) : strlen(label));
    const ImVec2 natural = ImGui::CalcTextSize(text.c_str());
    const ImVec2 sz(size.x > 0 ? size.x : natural.x + S(36), size.y > 0 ? size.y : natural.y + S(20));
    const bool pressed = ImGui::InvisibleButton(label, sz, ImGuiButtonFlags_EnableNav) && enabled;
    const bool hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled);
    const bool held = enabled && ImGui::IsItemActive();
    if (enabled && hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    const ImVec2 mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float r = S(10);
    const ImU32 bg = !enabled ? color::Row : held ? Darken(hover, 0.82f) : hovered ? hover : fill;
    DrawControl(dl, mn, mx, bg, r);
    if (!enabled) dl->AddRect(mn, mx, Fade(color::Text, 0.06f), r);
    else if (border) dl->AddRect(mn, mx, hovered ? Alpha(color::Text, 0.22f) : border, r);
    const float maxW = (std::max)(0.0f, mx.x - mn.x - S(16));
    if (natural.x > maxW) text = Ellipsize(text, maxW);
    const ImVec2 ts = ImGui::CalcTextSize(text.c_str());
    const float nudge = held ? 1.0f : 0.0f;
    dl->AddText(ImVec2(std::round((mn.x + mx.x - ts.x) * 0.5f), std::round((mn.y + mx.y - ts.y) * 0.5f + nudge)),
                enabled ? ink : color::Muted, text.c_str());
    ImGui::PopFont();
    return Clicked(pressed);
}

} // namespace

std::string SystemIconFontPath() {
    for (const char* file : { "SegoeIcons.ttf", "segmdl2.ttf" }) {
        const std::string path = FontPath(file);
        if (Exists(path)) return path;
    }
    return {};
}

const wchar_t* GdiIconFamily(bool* isMdl2) {
    if (isMdl2) *isMdl2 = false;
    if (Exists(FontPath("SegoeIcons.ttf"))) return L"Segoe Fluent Icons";
    if (Exists(FontPath("segmdl2.ttf"))) {
        if (isMdl2) *isMdl2 = true;
        return L"Segoe MDL2 Assets";
    }
    static const bool registered = [] {
        DWORD count = 0;
        return AddFontMemResourceEx(const_cast<unsigned char*>(kReFixIconsTtf), (DWORD)sizeof(kReFixIconsTtf),
                                    nullptr, &count) != nullptr;
    }();
    return registered ? REFIX_ICONS_FAMILY : L"Segoe Fluent Icons";
}

Fonts& F() { return g_fonts; }
float S(float px) { return std::round(px * g_fonts.scale); }
int StockCount() { return (int)(sizeof(kStock) / sizeof(kStock[0])); }

void BuildFonts(float scale) {
    ImGuiIO& io = ImGui::GetIO();
    io.Fonts->Clear();
    g_fonts = Fonts{};
    g_fonts.scale = scale;
    const std::string regular = TextFontPath(false);
    const std::string semibold = TextFontPath(true);
    const std::string icons = SystemIconFontPath();
    g_fonts.body = AddFont(regular, icons, 16.0f * scale, 16.0f * scale, false);
    g_fonts.caption = AddFont(regular, icons, 15.0f * scale, 14.5f * scale, false);
    g_fonts.strong = AddFont(semibold, icons, 16.0f * scale, 16.0f * scale, true);
    g_fonts.heading = AddFont(semibold, icons, 20.0f * scale, 19.0f * scale, true);
    g_fonts.title = AddFont(semibold, icons, 28.0f * scale, 26.0f * scale, true);
    {
        ImFontConfig cfg;
        cfg.PixelSnapH = true;
        g_fonts.glyph = AddIconFont(icons, 44.0f * scale, cfg);
    }
    if (!g_fonts.glyph) g_fonts.glyph = g_fonts.title;
    io.FontDefault = g_fonts.body;
    io.Fonts->Build();
}

static void ApplyPalette(const Palette& p) {
    color::Backdrop = p.backdrop;
    color::BackdropSolid = p.backdropSolid;
    color::Panel = p.panel;
    color::PanelRaised = p.raised;
    color::PanelModal = p.panelModal;
    color::Popup = p.popup;
    color::Row = p.row;
    color::RowHover = p.rowHover;
    color::Frame = p.frame;
    color::Chip = p.chip;
    color::SwitchOff = p.switchOff;
    color::Border = p.border;
    color::Text = p.text;
    color::Muted = p.muted;
    color::Faint = p.faint;
    color::Accent = p.accent;
    color::AccentHover = p.accentHover;
    color::AccentInk = p.accentInk;
    color::AccentSoft = p.accentSoft;
    color::AccentLine = p.accentLine;
    color::Secondary = p.secondary;
    // Status colours are text on the panels: styles with hard-ink light panels (Brutalist) get darker twins that read on them.
    color::Star = p.inkStatus ? IM_COL32(140, 84, 0, 255) : IM_COL32(255, 192, 70, 255);
    color::Danger = p.inkStatus ? IM_COL32(190, 24, 24, 255) : IM_COL32(255, 107, 107, 255);
    color::Online = p.inkStatus ? IM_COL32(0, 112, 64, 255) : IM_COL32(43, 212, 164, 255);
    color::InGame = p.inkStatus ? IM_COL32(18, 70, 200, 255) : IM_COL32(90, 169, 255, 255);
}

float RoundScale() { return CurrentStyle().rounding / 14.0f; }

void ApplyStyle(float scale) {
    const Appearance saved = settings::Get().appearance;   // kept as chosen; drawn as the membership allows
    ApplyLook(blu::Gate(saved, blu::Active()), scale);
}

void ApplyLook(const Appearance& wanted, float scale) {
    const Appearance look = Sanitize(wanted);
    SetCurrent(look);
    const Palette pal = MakePalette(look);
    ApplyPalette(pal);
    const StyleDef& d = CurrentStyle();
    ImGuiStyle style;
    ImGui::StyleColorsDark(&style);
    const float r = d.rounding;
    style.WindowRounding = r;
    style.ChildRounding = r * 12.0f / 14.0f;
    style.FrameRounding = r * 10.0f / 14.0f;
    style.PopupRounding = r * 12.0f / 14.0f;
    style.GrabRounding = r * 8.0f / 14.0f;
    style.ScrollbarRounding = r * 8.0f / 14.0f;
    style.TabRounding = r * 8.0f / 14.0f;
    style.WindowBorderSize = 0.0f;
    style.ChildBorderSize = 0.0f;
    style.PopupBorderSize = d.metrics.plainBorder ? 1.0f : 0.0f;   // decorated styles draw their own border
    style.FrameBorderSize = 0.0f;
    style.WindowPadding = ImVec2(20, 20);
    style.FramePadding = ImVec2(12, 9);
    style.ItemSpacing = ImVec2(10, 10);
    style.ItemInnerSpacing = ImVec2(8, 6);
    style.ScrollbarSize = 10.0f;
    style.SeparatorTextBorderSize = 1.0f;
    ImVec4* c = style.Colors;
    auto v = [](ImU32 u) { return ImGui::ColorConvertU32ToFloat4(u); };
    c[ImGuiCol_Text] = v(color::Text);
    c[ImGuiCol_TextDisabled] = v(color::Faint);
    c[ImGuiCol_WindowBg] = v(color::Panel);
    c[ImGuiCol_ChildBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_PopupBg] = v(color::Popup);
    c[ImGuiCol_Border] = v(color::Border);
    c[ImGuiCol_FrameBg] = v(color::Frame);
    c[ImGuiCol_FrameBgHovered] = v(Lighten(color::Frame, 0.02f));
    c[ImGuiCol_FrameBgActive] = v(Lighten(color::Frame, 0.02f));
    c[ImGuiCol_Button] = v(color::Row);
    c[ImGuiCol_ButtonHovered] = v(color::RowHover);
    c[ImGuiCol_ButtonActive] = v(color::RowHover);
    c[ImGuiCol_Header] = v(color::Row);
    c[ImGuiCol_HeaderHovered] = v(color::RowHover);
    c[ImGuiCol_HeaderActive] = v(color::RowHover);
    c[ImGuiCol_CheckMark] = v(color::Accent);
    c[ImGuiCol_SliderGrab] = v(color::Accent);
    c[ImGuiCol_SliderGrabActive] = v(color::AccentHover);
    c[ImGuiCol_TextSelectedBg] = v(Alpha(color::Accent, 0.35f));
    c[ImGuiCol_NavCursor] = v(color::Accent);
    c[ImGuiCol_ScrollbarBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_ScrollbarGrab] = v(pal.light ? IM_COL32(0, 0, 0, 70) : IM_COL32(255, 255, 255, 40));
    c[ImGuiCol_ScrollbarGrabHovered] = v(pal.light ? IM_COL32(0, 0, 0, 110) : IM_COL32(255, 255, 255, 70));
    c[ImGuiCol_Separator] = v(color::Border);
    c[ImGuiCol_ModalWindowDimBg] = v(IM_COL32(0, 0, 0, 120));
    style.ScaleAllSizes(scale);
    ImGui::GetStyle() = style;
}

void DrawSteamLogo(ImDrawList* dl, ImVec2 c, float r, ImU32 fg, ImU32 bg) {
    dl->AddCircleFilled(c, r, bg, 32);
    // Piston: a wheel up right, a small knob down left, joined by a rod.
    const ImVec2 wheel(c.x + r * 0.30f, c.y - r * 0.22f), knob(c.x - r * 0.36f, c.y + r * 0.32f);
    dl->AddLine(knob, wheel, fg, r * 0.30f);
    dl->AddCircleFilled(wheel, r * 0.36f, fg, 24);
    dl->AddCircleFilled(wheel, r * 0.20f, bg, 20);
    dl->AddCircleFilled(wheel, r * 0.12f, fg, 16);
    dl->AddCircleFilled(knob, r * 0.21f, fg, 16);
    dl->AddCircleFilled(knob, r * 0.10f, bg, 12);
}

void DrawRefixOnlineLogo(ImDrawList* dl, ImVec2 c, float r, ImU32 fg, ImU32 bg) {
    dl->AddCircleFilled(c, r, bg, 32);
    const float ringR = r * 0.80f;
    const float stroke = (std::max)(1.0f, r * 0.11f);
    dl->AddCircle(c, ringR, Alpha(fg, 0.45f), 28, stroke);
    // 3 evenly spaced network nodes on the outer ring (-90, 30, 150 degrees).
    const float nodeR = (std::max)(1.2f, r * 0.14f);
    constexpr float kAngles[3] = { -1.5707963f, 0.5235988f, 2.6179939f };
    for (float a : kAngles) {
        const ImVec2 np(c.x + std::cos(a) * ringR, c.y + std::sin(a) * ringR);
        dl->AddCircleFilled(np, nodeR, fg, 12);
    }
    // Crisp geometric "RF" monogram centered inside the ring.
    const float lw = (std::max)(1.1f, r * 0.14f);
    const float top = c.y - r * 0.32f;
    const float bot = c.y + r * 0.34f;
    const float mid = c.y + r * 0.02f;
    // 'R'
    const float rL = c.x - r * 0.42f;
    const float rR = c.x - r * 0.08f;
    dl->AddLine(ImVec2(rL, top), ImVec2(rL, bot), fg, lw);
    dl->AddLine(ImVec2(rL, top), ImVec2(rR - r * 0.04f, top), fg, lw);
    dl->AddLine(ImVec2(rR - r * 0.04f, top), ImVec2(rR, (top + mid) * 0.5f), fg, lw);
    dl->AddLine(ImVec2(rR, (top + mid) * 0.5f), ImVec2(rR - r * 0.04f, mid), fg, lw);
    dl->AddLine(ImVec2(rL, mid), ImVec2(rR - r * 0.04f, mid), fg, lw);
    dl->AddLine(ImVec2(rL + r * 0.16f, mid), ImVec2(rR + r * 0.01f, bot), fg, lw);
    // 'F'
    const float fL = c.x + r * 0.10f;
    const float fR = c.x + r * 0.42f;
    dl->AddLine(ImVec2(fL, top), ImVec2(fL, bot), fg, lw);
    dl->AddLine(ImVec2(fL, top), ImVec2(fR, top), fg, lw);
    dl->AddLine(ImVec2(fL, mid), ImVec2(fR - r * 0.06f, mid), fg, lw);
}

static void DrawSteamBadge(ImDrawList* dl, ImVec2 c, float r) {
    const float br = (std::max)(r * 0.36f, S(7));
    const ImVec2 bc(c.x + r * 0.72f, c.y + r * 0.72f);
    dl->AddCircleFilled(bc, br + S(1.5f), color::Panel, 24);
    DrawSteamLogo(dl, bc, br, IM_COL32(235, 240, 245, 255), color::SteamBlue);
}

void DrawAvatar(ImDrawList* dl, ImVec2 c, float r, const AvatarRef& a) {
    if (a.texture) {
        dl->AddImageRounded(a.texture, ImVec2(c.x - r, c.y - r), ImVec2(c.x + r, c.y + r), ImVec2(0, 0), ImVec2(1, 1),
                            IM_COL32_WHITE, r);
        dl->AddCircle(c, r, IM_COL32(255, 255, 255, 30), 0, 1.0f);
        if (a.steam) DrawSteamBadge(dl, c, r);
        return;
    }
    const Stock& s = kStock[std::clamp(a.stock, 0, StockCount() - 1)];
    const int first = dl->VtxBuffer.Size;
    dl->AddCircleFilled(c, r, IM_COL32_WHITE, 48);
    ImGui::ShadeVertsLinearColorGradientKeepAlpha(dl, first, dl->VtxBuffer.Size, ImVec2(c.x - r, c.y - r),
                                                  ImVec2(c.x + r, c.y + r), s.from, s.to);
    GlyphCentered(dl, F().glyph, r * 1.05f, c, IM_COL32(255, 255, 255, 235), s.glyph);
    if (a.steam) DrawSteamBadge(dl, c, r);
}

bool PrimaryButton(const char* label, ImVec2 size, bool enabled) {
    return StyledButton(label, size, enabled, color::Accent, color::AccentHover, color::AccentInk, 0);
}

bool SecondaryButton(const char* label, ImVec2 size, bool enabled) {
    return StyledButton(label, size, enabled, color::Row, color::RowHover, color::Text, color::Border);
}

bool DangerButton(const char* label, ImVec2 size, bool enabled) {
    return StyledButton(label, size, enabled, color::Danger, IM_COL32(255, 135, 135, 255), IM_COL32(40, 8, 8, 255), 0);
}

bool LinkButton(const char* label) {
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(color::Muted));
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const ImVec2 size = ImGui::CalcTextSize(label);
    const bool clicked = NavButton(label, size);
    const bool hovered = ImGui::IsItemHovered();
    ImGui::GetWindowDrawList()->AddText(pos, hovered ? color::Text : color::Muted, label);
    if (hovered) {
        ImGui::GetWindowDrawList()->AddLine(ImVec2(pos.x, pos.y + size.y), ImVec2(pos.x + size.x, pos.y + size.y), color::Muted);
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    }
    ImGui::PopStyleColor();
    return Clicked(clicked);
}

void SetTooltipsAbove(bool above) { g_tooltipsAbove = above; }

// InvisibleButton is left out of keyboard/controller navigation unless asked (ImGui 1.91): every
// clickable surface of the overlay goes through here so the D-pad reaches it.
bool NavButton(const char* id, ImVec2 size) { return ImGui::InvisibleButton(id, size, ImGuiButtonFlags_EnableNav); }

bool Clicked(bool clicked) {
    if (clicked) sound::Play(sound::Cue::Select);
    return clicked;
}

// Centres a single glyph on its drawn box. CalcTextSize uses the line height of the font the icons are
// merged into, which put icons below and to the side of the centre.
void GlyphCentered(ImDrawList* dl, ImFont* font, float size, ImVec2 center, ImU32 col, const char* glyph) {
    unsigned int cp = 0;
    ImTextCharFromUtf8(&cp, glyph, nullptr);
    const ImFontGlyph* g = font->FindGlyphNoFallback((ImWchar)cp);
    if (!g) {
        const ImVec2 ts = font->CalcTextSizeA(size, FLT_MAX, 0.0f, glyph);
        dl->AddText(font, size, ImVec2(center.x - ts.x * 0.5f, center.y - ts.y * 0.5f), col, glyph);
        return;
    }
    const float k = size / font->FontSize;
    const ImVec2 mid((g->X0 + g->X1) * 0.5f * k, (g->Y0 + g->Y1) * 0.5f * k);
    dl->AddText(font, size, ImVec2(std::round(center.x - mid.x), std::round(center.y - mid.y)), col, glyph);
}

SliderState SliderRow(const char* id, const char* label, int& value, int lo, int hi) {
    const Fonts& f = F();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float width = ImGui::GetContentRegionAvail().x, pad = S(14), trackH = S(6), knobR = S(9);
    const float sliderH = knobR * 2 + S(4);
    const float h = pad * 2 + f.strong->FontSize + S(8) + sliderH;
    const ImVec2 p0 = ImGui::GetCursorScreenPos(), p1(p0.x + width, p0.y + h);
    DrawPanel(dl, p0, p1, color::Row, S(12), false);
    dl->AddText(f.strong, f.strong->FontSize, ImVec2(p0.x + pad, p0.y + pad), color::Text, label);
    const std::string pct = std::to_string(value) + "%";
    const float pw = f.strong->CalcTextSizeA(f.strong->FontSize, FLT_MAX, 0, pct.c_str()).x;
    dl->AddText(f.strong, f.strong->FontSize, ImVec2(p1.x - pad - pw, p0.y + pad), color::Accent, pct.c_str());

    // ImGui's slider does the input (mouse, keyboard, controller); it is drawn invisible and painted over.
    const ImVec2 s0(p0.x + pad, p0.y + pad + f.strong->FontSize + S(8));
    const float sw = width - pad * 2;
    ImGui::SetCursorScreenPos(s0);
    ImGui::SetNextItemWidth(sw);
    for (ImGuiCol c : { ImGuiCol_FrameBg, ImGuiCol_FrameBgHovered, ImGuiCol_FrameBgActive, ImGuiCol_SliderGrab,
                        ImGuiCol_SliderGrabActive })
        ImGui::PushStyleColor(c, IM_COL32(0, 0, 0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0, (sliderH - ImGui::GetFontSize()) * 0.5f));
    ImGui::PushStyleVar(ImGuiStyleVar_GrabMinSize, knobR * 2);
    SliderState st;
    st.changed = ImGui::SliderInt(id, &value, lo, hi, "", ImGuiSliderFlags_AlwaysClamp);
    st.active = ImGui::IsItemActive();
    st.released = ImGui::IsItemDeactivatedAfterEdit();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(5);
    const bool hot = st.active || ImGui::IsItemHovered() || ImGui::IsItemFocused();

    const float t = hi > lo ? (float)(value - lo) / (float)(hi - lo) : 0.0f;
    const float cy = s0.y + sliderH * 0.5f, x0 = s0.x + knobR, x1 = s0.x + sw - knobR, kx = x0 + (x1 - x0) * t;
    dl->AddRectFilled(ImVec2(x0, cy - trackH * 0.5f), ImVec2(x1, cy + trackH * 0.5f), Fade(color::Text, 0.14f), trackH);
    dl->AddRectFilled(ImVec2(x0, cy - trackH * 0.5f), ImVec2(kx, cy + trackH * 0.5f), color::Accent, trackH);
    if (hot) dl->AddCircleFilled(ImVec2(kx, cy), knobR + S(4), Fade(color::Accent, 0.22f), 32);
    dl->AddCircleFilled(ImVec2(kx, cy), knobR, color::Accent, 32);
    dl->AddCircleFilled(ImVec2(kx, cy), knobR * 0.42f, color::AccentInk, 24);

    ImGui::SetCursorScreenPos(ImVec2(p0.x, p1.y));
    ImGui::Dummy(ImVec2(0, 0));
    return st;
}

void Tooltip(const char* text) {
    if (!ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_DelayShort)) return;
    if (g_tooltipsAbove) {
        const ImVec2 mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax();
        ImGui::SetNextWindowPos(ImVec2((mn.x + mx.x) * 0.5f, mn.y - S(6)), ImGuiCond_Always, ImVec2(0.5f, 1.0f));
    }
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(10), S(6)));
    ImGui::PushFont(F().caption);
    ImGui::SetTooltip("%s", text);
    ImGui::PopFont();
    ImGui::PopStyleVar();
}

bool IconButton(const char* id, const char* glyph, const char* tooltip, ImU32 tint, bool enabled, float diameter) {
    const float d = diameter > 0 ? diameter : S(34);
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    ImGui::PushID(id);
    const bool clicked = NavButton("##icon", ImVec2(d, d)) && enabled;
    const bool hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled);
    const bool held = ImGui::IsItemActive();
    Tooltip(tooltip);
    ImGui::PopID();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 c(pos.x + d * 0.5f, pos.y + d * 0.5f);
    if (enabled) {
        dl->AddCircleFilled(c, d * 0.5f, hovered ? Alpha(tint, held ? 0.32f : 0.22f) : Alpha(tint, 0.10f), 32);
        if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    } else {
        dl->AddCircle(c, d * 0.5f - 0.5f, Fade(color::Text, 0.07f), 32, 1.0f);
    }
    GlyphCentered(dl, F().body, d * 0.48f, c, enabled ? tint : color::Faint, glyph);
    return Clicked(clicked);
}

void Keycap(const char* text) {
    ImGui::PushFont(F().caption);
    const ImVec2 ts = ImGui::CalcTextSize(text);
    const ImVec2 pad(S(7), S(2));
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const ImVec2 max(pos.x + ts.x + pad.x * 2, pos.y + ts.y + pad.y * 2);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(ImVec2(pos.x, pos.y + S(2)), ImVec2(max.x, max.y + S(2)), IM_COL32(0, 0, 0, 90), S(6));
    dl->AddRectFilled(pos, max, color::Chip, S(6));
    dl->AddRect(pos, max, Fade(color::Text, 0.12f), S(6));
    dl->AddText(ImVec2(pos.x + pad.x, pos.y + pad.y), color::Text, text);
    ImGui::Dummy(ImVec2(max.x - pos.x, max.y - pos.y + S(2)));
    ImGui::PopFont();
}

float KeycapHeight() { return F().caption->FontSize + S(4); }

float KeycapAt(ImDrawList* dl, ImVec2 leftCenter, const char* text, float alpha) {
    ImFont* font = F().caption;
    const ImVec2 ts = font->CalcTextSizeA(font->FontSize, FLT_MAX, 0, text);
    const float padX = S(7);
    const float h = KeycapHeight();
    const ImVec2 pos(leftCenter.x, leftCenter.y - h * 0.5f);
    const ImVec2 max(pos.x + ts.x + padX * 2, pos.y + h);
    dl->AddRectFilled(ImVec2(pos.x, pos.y + S(2)), ImVec2(max.x, max.y + S(2)), Fade(IM_COL32(0, 0, 0, 90), alpha), S(6));
    dl->AddRectFilled(pos, max, Fade(color::Chip, alpha), S(6));
    dl->AddRect(pos, max, Fade(Fade(color::Text, 0.12f), alpha), S(6));
    dl->AddText(font, font->FontSize, ImVec2(pos.x + padX, leftCenter.y - ts.y * 0.5f), Fade(color::Text, alpha), text);
    return max.x - pos.x;
}

void Card(ImDrawList* dl, ImVec2 min, ImVec2 max, ImU32 fill, float rounding) {
    DrawPanel(dl, min, max, fill, S(rounding) * RoundScale(), true);
}

void TextColored(ImU32 col, const char* text) {
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(col));
    ImGui::TextUnformatted(text);
    ImGui::PopStyleColor();
}

void BeginCard(const char* id, ImVec2 pos, ImVec2 size, float padding) {
    Card(ImGui::GetWindowDrawList(), pos, ImVec2(pos.x + size.x, pos.y + size.y));
    const float pad = S(padding);
    ImGui::SetCursorScreenPos(ImVec2(pos.x + pad, pos.y + pad));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::BeginChild(id, ImVec2(size.x - pad * 2, size.y - pad * 2), ImGuiChildFlags_NavFlattened,
                      ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar);
}

void EndCard() {
    ImGui::EndChild();
    ImGui::PopStyleVar();
}

void SectionLabel(const char* text, int count) {
    std::string label = text;
    for (char& c : label) c = (char)toupper((unsigned char)c);
    if (count >= 0) label += "  ·  " + std::to_string(count);
    ImGui::PushFont(F().caption);
    TextColored(color::Faint, label.c_str());
    ImGui::PopFont();
}

ImU32 Fade(ImU32 col, float alpha) { return Alpha(col, std::clamp(alpha, 0.0f, 1.0f)); }

void GradientRect(ImDrawList* dl, ImVec2 min, ImVec2 max, ImU32 from, ImU32 to, float rounding, bool horizontal) {
    const int first = dl->VtxBuffer.Size;
    dl->AddRectFilled(min, max, IM_COL32_WHITE, rounding);
    const float span = horizontal ? max.x - min.x : max.y - min.y;
    if (span <= 0.0f) return;
    const ImVec4 a = ImGui::ColorConvertU32ToFloat4(from), b = ImGui::ColorConvertU32ToFloat4(to);
    for (int i = first; i < dl->VtxBuffer.Size; ++i) {
        ImDrawVert& v = dl->VtxBuffer[i];
        const float t = std::clamp(((horizontal ? v.pos.x - min.x : v.pos.y - min.y)) / span, 0.0f, 1.0f);
        const float alpha = ((v.col >> IM_COL32_A_SHIFT) & 0xFF) / 255.0f;  // keeps the anti-aliased fringe
        v.col = ImGui::ColorConvertFloat4ToU32(ImVec4(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t,
                                                      (a.w + (b.w - a.w) * t) * alpha));
    }
}

std::string Ellipsize(const std::string& text, float maxWidth) {
    if (ImGui::CalcTextSize(text.c_str()).x <= maxWidth) return text;
    std::string s = text;
    const char* dots = "\xE2\x80\xA6";
    while (!s.empty()) {
        // Drop one UTF-8 code point.
        size_t cut = s.size() - 1;
        while (cut > 0 && ((unsigned char)s[cut] & 0xC0) == 0x80) --cut;
        s.resize(cut);
        if (ImGui::CalcTextSize((s + dots).c_str()).x <= maxWidth) break;
    }
    return s + dots;
}

void ModalAnim::Open() {
    const uint64_t now = GetTickCount64();
    if (!open || closing) {
        open = true;
        closing = false;
        lastMs = now;
    }
}

void ModalAnim::BeginExit() {
    if (open && !closing) {
        closing = true;
        lastMs = GetTickCount64();
    }
}

bool ModalAnim::Step(uint64_t now) {
    if (!open) return false;
    const float dt = lastMs ? (float)(std::min<uint64_t>(50, now > lastMs ? now - lastMs : 0)) : 16.0f;
    lastMs = now;
    if (closing) {
        progress = std::max(0.0f, progress - dt / kExitMs);
        if (progress <= 0.0f) {
            open = false;
            closing = false;
            return true;
        }
    } else {
        progress = std::min(1.0f, progress + dt / kEnterMs);
    }
    return false;
}

float ModalAnim::Ease() const {
    const float t = std::clamp(progress, 0.0f, 1.0f);
    return 1.0f - (1.0f - t) * (1.0f - t) * (1.0f - t);
}

static std::unordered_map<std::string, ModalAnim>& AnimMap() {
    static std::unordered_map<std::string, ModalAnim> map;
    return map;
}

ModalAnim& AnimFor(const char* id) {
    return AnimMap()[id ? id : ""];
}

bool AnyModalAnimating() {
    for (const auto& [k, a] : AnimMap()) {
        if (a.Animating()) return true;
    }
    return false;
}

bool BeginCenteredModal(const char* id, float width) {
    ModalAnim& anim = AnimFor(id);
    if (!ImGui::IsPopupOpen(id)) {
        if (ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)) return false;
        anim.Reset();
        anim.Open();
        ImGui::OpenPopup(id);
    }
    anim.Step(GetTickCount64());
    const ImVec2 vp = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowPos(ImVec2(vp.x * 0.5f, vp.y * 0.5f + anim.SlideY()), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(std::min(S(width), vp.x - S(24)), 0));
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, anim.Alpha());
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(24), S(22)));
    const bool open = ImGui::BeginPopupModal(id, nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                                                              ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
    ImGui::PopStyleVar(2);
    if (open) WindowDecor();
    return open;
}

} // namespace refix::overlay::ui
