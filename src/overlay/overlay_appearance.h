// Look chosen by the player (style, colours, opacity) and the palette it produces. Pure data and colour math,
// no ImGui: the drawing lives in overlay_decor.cpp, the colours reach the UI through ui::color (overlay_theme.h).
#pragma once
#include <cstdint>
#include <string>

struct ImDrawList;
struct ImVec2;

namespace refix::overlay::ui {

// Same packing as ImU32 (IM_COL32): 0xAABBGGRR.
constexpr uint32_t Rgba(int r, int g, int b, int a = 255) {
    return (uint32_t)r | ((uint32_t)g << 8) | ((uint32_t)b << 16) | ((uint32_t)a << 24);
}

// Every colour the UI paints with, resolved for one Appearance.
struct Palette {
    uint32_t backdrop, backdropSolid, panel, raised, panelModal, popup, row, rowHover, frame, chip, switchOff, border,
        text, muted, faint, accent, accentHover, accentInk, accentSoft, accentLine, secondary;
    float panelAlpha;   // resolved PanelMetrics::panelAlpha (already folded into panel)
    bool light;   // light panels: scrollbars darken instead of lighten
    bool inkStatus;   // light hard-ink panels: status colours (online, in game, star, danger) switch to dark twins
};

// What a hook gets to know about the look. Everything is resolved already: hooks never read globals.
struct LookCtx {
    double time = 0;          // seconds to draw at: the clock while animating, the style's still frame otherwise
    uint32_t primary = 0, secondary = 0;   // the player's colours, 0xAABBGGRR
    float opacity = 1;        // backdrop hooks: the backdrop slider; panel hooks: the card slider (0..1): scale glows and particles with it
    float scale = 1;          // one pixel at the current UI scale
    bool animate = false;     // false: skip motion-only extras (time is frozen already)
    bool card = false;        // panel decor: a floating card (else a flat surface or window)
    bool element = false;     // panel decor: an element inside a card (row, tile, button, bar). Cards, the top bar and windows: false
    bool toast = false;       // panel decor: an in-game notification
    bool solid = false;       // backdrop: the game is hidden behind, paint the opaque base
    float strength = 1;       // panel decor: 0..1, follows the fill's alpha
    uint32_t seed = 0;        // stable per panel
    const Palette* pal = nullptr;
};


// ---- Style framework -------------------------------------------------------------------------------------------
// A style = palette/metrics data + three optional draw hooks. New styles live in their own file under
// src/overlay/styles/: define a set with REFIX_STYLE_SET_BEGIN/END and add one line to styles/style_sets.inc.
// Hooks must be pure functions of (rect, LookCtx): same ctx.time -> same picture; no heap, no static state.
// Budget (one line): backdrop <= ~400 primitives per frame, panel/toast decor <= ~30 per panel, use hash-based particles
// whose count follows the rect area, and PushClipRect(.., true) anything that could leave the rect.
using DrawBackdropFn = void (*)(ImDrawList*, ImVec2 min, ImVec2 max, const LookCtx&);
using DrawPanelDecorFn = void (*)(ImDrawList*, ImVec2 min, ImVec2 max, float rounding, const LookCtx&);

struct StyleHooks {
    DrawBackdropFn backdrop = nullptr;        // full-screen layer behind the panels, the base fill included. null = flat dim
    DrawPanelDecorFn panelDecor = nullptr;    // border and ornaments over the panel fill. null = plain border
    DrawPanelDecorFn toastDecor = nullptr;    // in-game toasts (overlay closed, no backdrop). null = panelDecor
    DrawPanelDecorFn elementDecor = nullptr;  // rows/tiles/buttons/bars inside a card (LookCtx::element). null = panelDecor on rows, nothing on buttons
};

// What the panel fill and shadow look like before panelDecor runs.
struct PanelMetrics {
    float litFill = 0;        // > 0: the fill is lit from the top by this much (Lighten amount); 0 = flat
    int shadow = 22;          // alpha of the soft drop shadow of cards, 0 = none
    bool hardShadow = false;  // offset black block instead (brutalist)
    float bleed = 0;          // px (at 100%) the decor may paint outside the panel (glows)
    bool plainBorder = false; // popups keep ImGui's own border (Classic)
    float panelAlpha = -1;    // big panels' fill alpha multiplier so the backdrop reads through; < 0 = auto (0.76 animated, 1 static)
    float elementAlpha = 1;   // rows, tiles and input frames' fill alpha multiplier: < 1 lets the card's own animation show through them
};

struct StyleDef {
    const char* id;                    // stable, lower-case, unique: used by the Style Lab and for votes
    const char* nameEn;
    const char* nameEs;
    uint32_t backdrop, panel, raised, row, rowHover, frame, chip, border, text, muted, faint;
    uint32_t primary, secondary;       // colours the style ships with
    uint32_t primaryHover, primaryInk; // exact values for the shipped primary; 0 = derive
    float rounding;                    // window corner radius in px at 100% scale
    bool animated;                     // has motion (the player can still turn it off)
    StyleHooks hooks;
    PanelMetrics metrics;
    float stillTime = 3.7f;            // the "nice frame" (seconds) shown when animations are off
};

struct StyleSet { const StyleDef* styles; int count; };
#define REFIX_STYLE_SET_BEGIN(name) extern const StyleDef name[]; const StyleDef name[] = {
#define REFIX_STYLE_SET_END(name)     }; extern const int name##Count; const int name##Count = (int)(sizeof(name) / sizeof(name[0]));

// What the player picked. primary/secondary: 0 = the style's own colour, else 0xFFBBGGRR.
struct Appearance {
    int style = 0;
    bool animated = true;
    uint32_t primary = 0;
    uint32_t secondary = 0;
    int backdropOpacity = 70;    // percent, 0..100: the full-screen backdrop (100 = fully opaque)
    int cardOpacity = 85;        // percent, 0..100: the big cards (100 = fully opaque; modals and popups keep a readable floor)
};
constexpr int kMinBackdropOpacity = 0;
constexpr int kMinCardOpacity = 0;
constexpr int kDefaultBackdropOpacity = 70, kDefaultCardOpacity = 85;
constexpr int kOpacityScaleVersion = 2;   // saved as OpacityScale: 1 (absent) = old scale, 60/100 defaults and a 40 floor on cards
// Slider -> alpha (0..1): 0% is clear, 100% is opaque, the default percent gives `atDefault` (the style's own look),
// linear on each side of it.
float OpacityAlpha(int percent, int defaultPercent, float atDefault);

int StyleCount();
const StyleDef& StyleAt(int index);
int StyleIndexById(const char* id);   // -1 when unknown
const char* StyleId(int index);
// Saved value -> style index: a style id, or (older files) the old numeric position. -1 when unknown.
int StyleIndexFromSaved(const char* text);
Appearance Sanitize(Appearance a);
uint32_t PrimaryOf(const Appearance& a);
uint32_t SecondaryOf(const Appearance& a);
Palette MakePalette(const Appearance& a);

bool ParseHex(const std::string& text, uint32_t& rgba);   // "RRGGBB" or "#RRGGBB"
std::string FormatHex(uint32_t rgba);                     // "RRGGBB"
uint32_t InkFor(uint32_t background);                     // dark or white, whichever reads better on it
uint32_t Lighten(uint32_t col, float amount);

// The look in use (set by ui::ApplyAppearance).
void SetCurrent(const Appearance& a);
const Appearance& Current();
const StyleDef& CurrentStyle();
const Palette& CurrentPalette();   // MakePalette(Current()), cached
bool AnimationsOn();   // style is animated and the player left animations on

} // namespace refix::overlay::ui
