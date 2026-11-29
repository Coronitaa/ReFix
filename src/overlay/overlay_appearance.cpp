#include "overlay_appearance.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace refix::overlay::ui {

// Style sets in registration order (styles/style_sets.inc); a style's index is its position across them.
#define REFIX_STYLE_SET(name) extern const StyleDef name[]; extern const int name##Count;
#include "styles/style_sets.inc"
#undef REFIX_STYLE_SET
#define REFIX_STYLE_SET(name) { name, name##Count },
static const StyleSet kSets[] = {
#include "styles/style_sets.inc"
};
#undef REFIX_STYLE_SET

namespace {

constexpr uint32_t kAlphaMask = 0xFF000000u;
constexpr float kAutoPanelAlpha = 0.76f;   // animated styles: the backdrop shows through the big cards
constexpr uint32_t kMinPopupAlpha = 224;   // popups and modals are read, not looked through
Appearance g_current;

Palette g_palette = MakePalette(Appearance());

float Channel(uint32_t c, int shift) { return ((c >> shift) & 0xFF) / 255.0f; }

float Luminance(uint32_t c) {
    auto lin = [](float v) { return v <= 0.03928f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f); };
    return 0.2126f * lin(Channel(c, 0)) + 0.7152f * lin(Channel(c, 8)) + 0.0722f * lin(Channel(c, 16));
}

float Contrast(uint32_t a, uint32_t b) {
    const float la = Luminance(a), lb = Luminance(b);
    return (std::max(la, lb) + 0.05f) / (std::min(la, lb) + 0.05f);
}

uint32_t WithAlpha(uint32_t c, uint32_t a) { return (c & ~kAlphaMask) | (std::min<uint32_t>(a, 255) << 24); }

uint32_t Scaled(uint32_t c, float k) { return WithAlpha(c, (uint32_t)((c >> 24) * k + 0.5f)); }

uint32_t AlphaByte(float a) { return (uint32_t)(std::clamp(a, 0.0f, 1.0f) * 255.0f + 0.5f); }

uint32_t Floored(uint32_t c) { return (c >> 24) >= kMinPopupAlpha ? c : WithAlpha(c, kMinPopupAlpha); }

uint32_t Mix(uint32_t a, uint32_t b, float t) {
    auto ch = [&](int shift) {
        return (uint32_t)(Channel(a, shift) * 255.0f + (Channel(b, shift) - Channel(a, shift)) * 255.0f * t + 0.5f);
    };
    return (a & kAlphaMask) | ch(0) | (ch(8) << 8) | (ch(16) << 16);
}

} // namespace

int StyleCount() {
    int n = 0;
    for (const StyleSet& s : kSets) n += s.count;
    return n;
}

const StyleDef& StyleAt(int index) {
    index = std::clamp(index, 0, StyleCount() - 1);
    for (const StyleSet& s : kSets) {
        if (index < s.count) return s.styles[index];
        index -= s.count;
    }
    return kSets[0].styles[0];
}

const char* StyleId(int index) { return StyleAt(index).id; }

int StyleIndexById(const char* id) {
    for (int i = 0, n = StyleCount(); id && i < n; ++i)
        if (std::strcmp(StyleAt(i).id, id) == 0) return i;
    return -1;
}

int StyleIndexFromSaved(const char* text) {
    if (!text || !*text) return -1;
    // Before ids were saved the setting was the position in this order; the order is frozen here.
    static const char* const kLegacy[] = { "classic", "glass", "liquid-glass", "liquid-glitter", "neon", "cyberpunk", "steampunk",
                                           "retro-wave", "space", "coffee", "brutalist", "aurora", "terminal" };
    char* end = nullptr;
    const long n = std::strtol(text, &end, 10);
    if (end != text && *end == 0) return n >= 0 && n < (long)(sizeof(kLegacy) / sizeof(kLegacy[0])) ? StyleIndexById(kLegacy[n]) : -1;
    return StyleIndexById(text);
}

Appearance Sanitize(Appearance a) {
    a.style = std::clamp(a.style, 0, StyleCount() - 1);
    a.backdropOpacity = std::clamp(a.backdropOpacity, kMinBackdropOpacity, 100);
    a.cardOpacity = std::clamp(a.cardOpacity, kMinCardOpacity, 100);
    if (a.primary) a.primary |= kAlphaMask;
    if (a.secondary) a.secondary |= kAlphaMask;
    return a;
}

uint32_t PrimaryOf(const Appearance& a) { return a.primary ? a.primary : StyleAt(a.style).primary; }
uint32_t SecondaryOf(const Appearance& a) { return a.secondary ? a.secondary : StyleAt(a.style).secondary; }

bool ParseHex(const std::string& text, uint32_t& rgba) {
    size_t i = !text.empty() && text[0] == '#' ? 1 : 0;
    if (text.size() - i != 6) return false;
    uint32_t v = 0;
    for (; i < text.size(); ++i) {
        const char ch = text[i];
        const int d = ch >= '0' && ch <= '9' ? ch - '0' : ch >= 'a' && ch <= 'f' ? ch - 'a' + 10 : ch >= 'A' && ch <= 'F' ? ch - 'A' + 10 : -1;
        if (d < 0) return false;
        v = v << 4 | (uint32_t)d;
    }
    rgba = Rgba((v >> 16) & 0xFF, (v >> 8) & 0xFF, v & 0xFF);
    return true;
}

std::string FormatHex(uint32_t c) {
    char buf[8];
    snprintf(buf, sizeof(buf), "%02X%02X%02X", c & 0xFF, (c >> 8) & 0xFF, (c >> 16) & 0xFF);
    return buf;
}

uint32_t InkFor(uint32_t bg) {
    const uint32_t dark = Rgba(10, 14, 18), light = Rgba(255, 255, 255);
    return Contrast(bg, dark) >= Contrast(bg, light) ? dark : light;
}

uint32_t Lighten(uint32_t col, float amount) { return Mix(col, Rgba(255, 255, 255), amount); }

float ResolvedPanelAlpha(const StyleDef& d) {
    const float a = d.metrics.panelAlpha;
    return a >= 0 ? a : d.animated ? kAutoPanelAlpha : 1.0f;
}

float OpacityAlpha(int percent, int defaultPercent, float atDefault) {
    const float s = std::clamp(percent, 0, 100) / 100.0f, d = std::clamp(defaultPercent, 1, 99) / 100.0f;
    return s <= d ? atDefault * s / d : atDefault + (1.0f - atDefault) * (s - d) / (1.0f - d);
}

Palette MakePalette(const Appearance& in) {
    const Appearance a = Sanitize(in);
    const StyleDef& d = StyleAt(a.style);
    const float elementAlpha = d.metrics.elementAlpha;
    const uint32_t accent = PrimaryOf(a);
    const bool shipped = accent == d.primary;
    Palette p{};
    // At the default percent each style looks as shipped (backdrop dimmed to 60% of its alpha); 100% is opaque.
    auto baseAlpha = [](uint32_t c) { return (c >> 24) / 255.0f; };
    const auto atBackdrop = [&](int pct) { return AlphaByte(OpacityAlpha(pct, kDefaultBackdropOpacity, baseAlpha(d.backdrop) * 0.6f)); };
    p.backdrop = WithAlpha(d.backdrop, atBackdrop(a.backdropOpacity));
    p.backdropSolid = WithAlpha(d.backdrop, 250);
    p.panelAlpha = ResolvedPanelAlpha(d);
    // containers let the backdrop through at the default; rows, modals and popups stay readable
    p.panel = WithAlpha(d.panel, AlphaByte(OpacityAlpha(a.cardOpacity, kDefaultCardOpacity, baseAlpha(d.panel) * p.panelAlpha)));
    p.raised = WithAlpha(d.raised, AlphaByte(OpacityAlpha(a.cardOpacity, kDefaultCardOpacity, std::max(baseAlpha(d.raised), kMinPopupAlpha / 255.0f))));
    p.panelModal = Floored(d.panel);
    p.popup = Floored(d.raised);
    p.row = Scaled(d.row, elementAlpha);
    p.rowHover = Scaled(d.rowHover, elementAlpha);
    p.frame = Scaled(d.frame, elementAlpha);
    p.chip = d.chip;
    p.switchOff = Mix(d.chip, d.text, 0.055f);
    p.border = d.border;
    p.text = d.text;
    p.muted = d.muted;
    p.faint = d.faint;
    p.accent = accent;
    p.accentHover = shipped && d.primaryHover ? d.primaryHover : Lighten(accent, 0.16f);
    p.accentInk = shipped && d.primaryInk ? d.primaryInk : InkFor(accent);
    p.accentSoft = WithAlpha(accent, 34);
    p.accentLine = WithAlpha(accent, 110);
    p.secondary = SecondaryOf(a);
    p.light = Luminance(d.panel) > 0.5f;
    p.inkStatus = p.light && (d.metrics.hardShadow || std::strcmp(d.id, "sakura") == 0);   // Brutalist and Sakura: status text on pale panels
    return p;
}

void SetCurrent(const Appearance& a) {
    g_current = Sanitize(a);
    g_palette = MakePalette(g_current);
}
const Appearance& Current() { return g_current; }
const StyleDef& CurrentStyle() { return StyleAt(g_current.style); }
const Palette& CurrentPalette() { return g_palette; }
bool AnimationsOn() { return g_current.animated && CurrentStyle().animated; }

} // namespace refix::overlay::ui
