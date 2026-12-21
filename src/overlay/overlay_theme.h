// Look of the ReFix LAN overlay: fonts, colours, icons and the small widgets every screen shares.
#pragma once
#include "../imgui/imgui.h"
#include <cstdint>
#include <functional>
#include <string>

namespace refix::overlay::ui {

// Segoe Fluent Icons (Windows 11) / Segoe MDL2 Assets (Windows 10) code points. Wine/Proton have neither font:
// there ReFix uses its embedded copy (refix_icons_font.h, tools/gen_icon_font.py) with the same code points.
namespace icon {
constexpr const char* Close = "\xEE\x9C\x91";        // E711
constexpr const char* Back = "\xEE\x9C\xAB";         // E72B
constexpr const char* Star = "\xEE\x9C\xB4";         // E734
constexpr const char* StarFill = "\xEE\x9C\xB5";     // E735
constexpr const char* Join = "\xEE\x9D\xA8";         // E768 play
constexpr const char* Invite = "\xEE\x9C\xA4";       // E724 send
constexpr const char* People = "\xEE\x9C\x96";       // E716
constexpr const char* Store = "\xEE\x9C\x99";        // E719
constexpr const char* Chat = "\xEE\xA3\xB2";         // E8F2
constexpr const char* Guides = "\xEE\x9C\xB6";       // E736
constexpr const char* Workshop = "\xEE\xA4\x8F";     // E90F
constexpr const char* News = "\xEE\x9E\x89";         // E789
constexpr const char* Globe = "\xEE\x9D\xB4";        // E774
constexpr const char* Trophy = "\xEE\x9F\x81";       // E7C1 flag
constexpr const char* Add = "\xEE\x9C\x90";          // E710
constexpr const char* Edit = "\xEE\x9C\x8F";         // E70F
constexpr const char* Switch = "\xEE\xA2\xAB";       // E8AB
constexpr const char* Folder = "\xEE\xA2\xB7";       // E8B7
constexpr const char* Import = "\xEE\xA2\xB5";       // E8B5
constexpr const char* Check = "\xEE\x9C\xBE";        // E73E
constexpr const char* Info = "\xEE\xA5\x86";         // E946
constexpr const char* Warning = "\xEE\x9E\xBA";      // E7BA
constexpr const char* Lan = "\xEE\xA0\xB9";          // E839 ethernet
constexpr const char* Game = "\xEE\x9F\xBC";         // E7FC
constexpr const char* ChevronLeft = "\xEE\x9D\xAB";  // E76B
constexpr const char* ChevronRight = "\xEE\x9D\xAC"; // E76C
constexpr const char* ChevronDown = "\xEE\x9C\x8D";  // E70D
constexpr const char* Search = "\xEE\x9C\xA1";       // E721
constexpr const char* Delete = "\xEE\x9D\x8D";       // E74D trash
constexpr const char* Lock = "\xEE\x9C\xAE";         // E72E
constexpr const char* Language = "\xEE\x9D\xBD";     // E775 globe/keyboard
constexpr const char* Refresh = "\xEE\x9C\xAC";      // E72C
constexpr const char* OpenExternal = "\xEE\xA2\xA7"; // E8A7 open in new window
constexpr const char* Settings = "\xEE\x9C\x93";     // E713 gear
constexpr const char* Bell = "\xEE\xAA\x8F";         // EA8F ringer
constexpr const char* Volume = "\xEE\x9D\xA7";       // E767
constexpr const char* Speed = "\xEE\xB1\x8A";        // EC4A speed high
constexpr const char* Cloud = "\xEE\x9D\x93";        // E753
constexpr const char* Usb = "\xEE\xA2\x8E";          // E88E
} // namespace icon

// The Segoe icon font in Windows\Fonts (Fluent Icons, else MDL2 Assets); empty when neither is installed.
std::string SystemIconFontPath();
// GDI family name for drawing icons: the installed Segoe font, else ReFix's embedded icons registered for this
// process. *isMdl2 tells callers about MDL2's glyph differences.
const wchar_t* GdiIconFamily(bool* isMdl2);

namespace color {
// The `inline` ones follow the player's look (ApplyStyle rewrites them, UI thread only) and start as Classic.
// The status colours (Invite .. SyncPending) never change.
// Dark background scrims for overlay immersion without obstructing gameplay context
inline ImU32 Backdrop = IM_COL32(6, 9, 14, 235);
inline ImU32 BackdropSolid = IM_COL32(8, 11, 16, 250);
// Structural card and panel surfaces providing clear depth elevation
inline ImU32 Panel = IM_COL32(18, 22, 29, 242);
inline ImU32 PanelRaised = IM_COL32(26, 31, 40, 255);
// Table and list rows with deliberate interactive hover states
inline ImU32 Row = IM_COL32(28, 34, 44, 255);
inline ImU32 RowHover = IM_COL32(36, 43, 55, 255);
// Subtle border token separating visual layers without harsh contrast
inline ImU32 Border = IM_COL32(255, 255, 255, 22);
// High-legibility foreground text meeting WCAG AA standards (>7:1 on dark)
inline ImU32 Text = IM_COL32(232, 237, 244, 255);
// Secondary text for labels and non-critical descriptions (>4.5:1 ratio)
inline ImU32 Muted = IM_COL32(140, 150, 165, 255);
// Low-emphasis token reserved for disabled items and dividers
inline ImU32 Faint = IM_COL32(90, 100, 114, 255);
// Primary brand mint-green accent color for active interactive elements
inline ImU32 Accent = IM_COL32(43, 212, 164, 255);
inline ImU32 AccentHover = IM_COL32(72, 227, 182, 255);
inline ImU32 AccentInk = IM_COL32(6, 37, 28, 255);
inline ImU32 AccentSoft = IM_COL32(43, 212, 164, 34);    // selected item fill (settings sidebar, choices)
inline ImU32 AccentLine = IM_COL32(43, 212, 164, 110);   // its outline
// Contextual blue for invites and network discovery
constexpr ImU32 Invite = IM_COL32(90, 169, 255, 255);
// Gold accent for high-value items, passes, and achievements
inline ImU32 Star = IM_COL32(255, 192, 70, 255);
// High-visibility coral-red for destructive operations and warning modals
inline ImU32 Danger = IM_COL32(255, 107, 107, 255);
// WCAG AA compliant muted text against dark crimson backgrounds (>4.5:1 ratio)
constexpr ImU32 DangerMuted = IM_COL32(240, 185, 190, 255);
inline ImU32 Online = IM_COL32(43, 212, 164, 255);
inline ImU32 InGame = IM_COL32(90, 169, 255, 255);
// Steam's own friend colours, so the friends list reads like Steam's.
constexpr ImU32 SteamOnline = IM_COL32(87, 203, 222, 255);
constexpr ImU32 SteamInGame = IM_COL32(144, 186, 60, 255);
constexpr ImU32 SteamOffline = IM_COL32(137, 137, 137, 255);
constexpr ImU32 SteamBlue = IM_COL32(23, 29, 37, 255);
constexpr ImU32 SyncOk = IM_COL32(76, 201, 112, 255);
constexpr ImU32 SyncPending = IM_COL32(255, 159, 67, 255);
// More of the look: second accent, popups/modals (never thinner than ~88%), text fields, keycaps, switches.
inline ImU32 Secondary = IM_COL32(90, 169, 255, 255);
inline ImU32 PanelModal = IM_COL32(18, 22, 29, 242);
inline ImU32 Popup = IM_COL32(26, 31, 40, 255);
inline ImU32 Frame = IM_COL32(10, 13, 18, 255);
inline ImU32 Chip = IM_COL32(48, 56, 70, 255);
inline ImU32 SwitchOff = IM_COL32(58, 66, 80, 255);
} // namespace color

struct Fonts {
    ImFont* body = nullptr;      // 16 px
    ImFont* caption = nullptr;   // 15 px
    ImFont* strong = nullptr;    // 16 px semibold
    ImFont* heading = nullptr;   // 20 px semibold
    ImFont* title = nullptr;     // 28 px semibold
    ImFont* glyph = nullptr;     // 44 px icons only (stock avatars)
    float scale = 1.0f;
};

Fonts& F();
// DPI Scaling Convention:
// - ui::S(px) scales a point/pixel dimension by g_fonts.scale.
// - RULE: Either the caller scales, or the callee scales - NEVER both.
//   * BeginCard(id, pos, size, padding): 'padding' is unscaled points (e.g. 12.0f, 20.0f);
//     BeginCard calls ui::S(padding) internally. Do NOT pass ui::S(12.0f) to BeginCard.
//   * Widget sizes (ImVec2) passed to Button, Dummy, etc. must be scaled by caller via ui::S().
float S(float px);               // scaled pixels
void BuildFonts(float scale);    // rebuilds the atlas; call before NewFrame
// Applies the saved look (settings Appearance): ui::color, ImGui's style and the decorations. Call again after the
// player changes it, with F().scale.
void ApplyStyle(float scale);
struct Appearance;
void ApplyLook(const Appearance& look, float scale);   // same, for a look that is not saved (yet)
// Corner radius of the current style relative to Classic (1 = Classic, 0 = square).
float RoundScale();
// A panel background in the current style: shadow, fill, border and decoration. `card` = floating card (with
// shadow and the Classic light catch); otherwise a flat surface. `rounding` is already scaled.
void DrawPanel(ImDrawList* dl, ImVec2 min, ImVec2 max, ImU32 fill, float rounding, bool card);
// A row, tile or other element inside a card: fill plus the style's element decor (Classic: a plain fill). `rounding` is
// already scaled; the style's corner scale is applied here. Use it for every element fill that is not a button.
void DrawElement(ImDrawList* dl, ImVec2 min, ImVec2 max, ImU32 fill, float rounding);
// A control (button, input, progress bar): fill, decorated only by styles that define an element decor of their own.
void DrawControl(ImDrawList* dl, ImVec2 min, ImVec2 max, ImU32 fill, float rounding);
// Decorates the window being built (popup, modal) whose background ImGui already filled. Call right after Begin.
void WindowDecor();
// Same for an in-game toast (overlay closed): the style's toast decor, never a backdrop.
void ToastDecor();
// Card background of an in-game toast: like Card, with the style's toast decor.
void ToastCard(ImDrawList* dl, ImVec2 min, ImVec2 max, ImU32 fill, float rounding = 14.0f);
// The style's full-screen backdrop over [min, max]: draw it on the background list before the panels, only while the
// overlay is open. `gameHidden`: the game was minimised, paint the opaque base.
void DrawBackdrop(ImDrawList* dl, ImVec2 min, ImVec2 max, bool gameHidden);
constexpr float kPreviewRounding = 10.0f;   // corner radius of a style preview, before UI scale
// A miniature of style `index` (its backdrop plus a small panel) in the given colours (settings: the style picker).
void DrawStylePreview(ImDrawList* dl, ImVec2 min, ImVec2 max, int index, ImU32 primary, ImU32 secondary, bool animated);

// Avatar picture: a stock gradient badge or a texture.
struct AvatarRef {
    int stock = 0;
    ImTextureID texture = 0;     // custom picture when non-zero
    bool steam = false;          // profile of a Steam account: Steam badge at the bottom right
};
void DrawAvatar(ImDrawList* dl, ImVec2 center, float radius, const AvatarRef& a);
// Steam's mark (disc with the piston) drawn with ImGui shapes, `fg` on a `bg` disc.
void DrawSteamLogo(ImDrawList* dl, ImVec2 center, float radius, ImU32 fg, ImU32 bg);
// ReFix Online emblem: geometric "RF" monogram inside a circular network ring with 3 nodes.
void DrawRefixOnlineLogo(ImDrawList* dl, ImVec2 center, float radius, ImU32 fg, ImU32 bg);
int StockCount();

// Widgets. Ids are taken from the label/icon unless `id` is given.
bool PrimaryButton(const char* label, ImVec2 size = ImVec2(0, 0), bool enabled = true);
bool SecondaryButton(const char* label, ImVec2 size = ImVec2(0, 0), bool enabled = true);
bool DangerButton(const char* label, ImVec2 size = ImVec2(0, 0), bool enabled = true);
bool LinkButton(const char* label);
// Round icon button with a tooltip; `tint` colours the glyph when enabled.
bool IconButton(const char* id, const char* glyph, const char* tooltip, ImU32 tint, bool enabled = true,
                float diameter = 0.0f);
void Tooltip(const char* text);
// Settings row: label, value in % at the right and a slider with a visible track.
struct SliderState { bool changed = false, active = false, released = false; };   // released: let go after an edit
SliderState SliderRow(const char* id, const char* label, int& value, int lo, int hi);
// Pass-through for "was it clicked": plays the select sound when it was.
bool Clicked(bool clicked);
// Invisible button that keyboard/controller navigation can reach.
bool NavButton(const char* id, ImVec2 size);
// Tooltips of the next items open above them (the browser page, a separate window, covers anything below).
void SetTooltipsAbove(bool above);
void GlyphCentered(ImDrawList* dl, ImFont* font, float size, ImVec2 center, ImU32 col, const char* glyph);
void Keycap(const char* text);   // inline "Shift" / "Tab" chip
// Keycap drawn at `leftCenter` (left edge, vertical centre of the line); returns its width.
float KeycapAt(ImDrawList* dl, ImVec2 leftCenter, const char* text, float alpha = 1.0f);
float KeycapHeight();
// Card background for the current window region [min, max].
void Card(ImDrawList* dl, ImVec2 min, ImVec2 max, ImU32 fill = color::Panel, float rounding = 14.0f);
void TextColored(ImU32 col, const char* text);
// Child window drawn as a Card at screen `pos`; the content area is inset by `padding` (unscaled px).
void BeginCard(const char* id, ImVec2 pos, ImVec2 size, float padding = 20.0f);
void EndCard();
struct ModalAnim {
    static constexpr float kEnterMs = 155.0f;
    static constexpr float kExitMs = 125.0f;
    bool open = false;
    bool closing = false;
    float progress = 0.0f;
    uint64_t lastMs = 0;

    void Open();
    void BeginExit();
    void Reset() {
        open = false;
        closing = false;
        progress = 0.0f;
        lastMs = 0;
    }
    // Advances enter/exit progress. Returns true on the frame exit animation completes.
    bool Step(uint64_t now);
    float Ease() const;
    float Alpha() const { return 0.15f + 0.85f * Ease(); }
    float SlideY() const { return (1.0f - Ease()) * S(14.0f); }
    bool Animating() const { return open && ((closing && progress > 0.0f) || (!closing && progress < 1.0f)); }
};
ModalAnim& AnimFor(const char* id);
bool AnyModalAnimating();

bool BeginCenteredModal(const char* id, float width);
// Small upper-case muted heading, with an optional count ("FAVORITOS Â· 2").
void SectionLabel(const char* text, int count = -1);
ImU32 Fade(ImU32 col, float alpha);
// Rounded rectangle filled with a vertical (or horizontal) gradient, alpha included; unlike
// ImDrawList::AddRectFilledMultiColor it keeps the rounded corners.
void GradientRect(ImDrawList* dl, ImVec2 min, ImVec2 max, ImU32 from, ImU32 to, float rounding, bool horizontal = false);
std::string Ellipsize(const std::string& text, float maxWidth);

} // namespace refix::overlay::ui
