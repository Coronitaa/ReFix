// Draws the current style: the full-screen backdrop and every panel (shadow, fill, then the style's decor hook).
// The looks themselves live in styles/*.cpp; this file only resolves the LookCtx and keeps hooks inside their frame:
// decor is clipped to the panel rect (plus the style's bleed) intersected with the clip rect of the list it is
// drawn on, so it follows scrolled children and popups and is skipped when the panel is out of view.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "overlay_theme.h"
#include "overlay_appearance.h"
#include "styles/style_kit.h"
#include "../imgui/imgui_internal.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <utility>
#include <vector>

namespace refix::overlay::ui {
namespace {

constexpr float kShadowFullAlpha = 240.0f;   // fill alpha at which decor reaches full strength
constexpr int kMaxMotes = 28;                // ambient particles per big card
constexpr float kMoteCellPx = 80.0f;         // one mote per cell^2 of card area
constexpr float kMoteMinSide = 220.0f;       // cards smaller than this (at 100%) get none

LookCtx MakeLook(const StyleDef& d, const Palette& pal, uint32_t pri, uint32_t sec, float opacity, bool animate) {
    LookCtx l;
    l.time = animate ? ImGui::GetTime() : d.stillTime;
    l.primary = pri;
    l.secondary = sec;
    l.opacity = opacity;
    l.scale = S(1);
    l.animate = animate;
    l.pal = &pal;
    return l;
}

LookCtx CurrentLook() {
    const Appearance& a = Current();
    return MakeLook(CurrentStyle(), CurrentPalette(), color::Accent, color::Secondary, a.backdropOpacity / 100.0f, AnimationsOn());
}

void DefaultPanelDecor(ImDrawList* dl, ImVec2 mn, ImVec2 mx, float r, const LookCtx& ctx) { dl->AddRect(mn, mx, ctx.pal->border, r, 0, ctx.scale); }

bool Visible(ImDrawList* dl, ImVec2 mn, ImVec2 mx) {
    const ImVec4 c = dl->_ClipRectStack.Size ? dl->_ClipRectStack.back() : ImVec4(-1e9f, -1e9f, 1e9f, 1e9f);
    return mx.x >= c.x && mn.x <= c.z && mx.y >= c.y && mn.y <= c.w;
}

void Shadow(ImDrawList* dl, ImVec2 mn, ImVec2 mx, float r, float k, float u, const PanelMetrics& m) {
    if (m.hardShadow) {
        const float o = 5.0f * u;
        dl->AddRectFilled(ImVec2(mn.x + o, mn.y + o), ImVec2(mx.x + o, mx.y + o), Fade(IM_COL32(0, 0, 0, 255), 0.9f * k), 0);
        return;
    }
    if (m.shadow <= 0) return;
    for (int i = 3; i >= 1; --i) {
        const float o = S(3.0f * i);
        dl->AddRectFilled(ImVec2(mn.x - o * 0.3f, mn.y + o * 0.2f), ImVec2(mx.x + o * 0.3f, mx.y + o), IM_COL32(0, 0, 0, m.shadow), r + o);
    }
}

void Fill(ImDrawList* dl, ImVec2 mn, ImVec2 mx, ImU32 fill, float r, const PanelMetrics& m) {
    if (m.litFill > 0) GradientRect(dl, mn, mx, Lighten(fill, m.litFill), fill, r);
    else dl->AddRectFilled(mn, mx, fill, r);
}

// Drifting motes in the style's own colours inside a big translucent card: echoes the backdrop's motion where the
// card covers it. Pure function of the clock, so the still frame is stable.
void Motes(ImDrawList* dl, ImVec2 mn, ImVec2 mx, float r, const LookCtx& look) {
    const float w = mx.x - mn.x, h = mx.y - mn.y, u = look.scale;
    if (!look.animate || look.strength < 0.2f || std::min(w, h) < kMoteMinSide * u) return;
    const int n = kit::Count(mn, mx, kMoteCellPx * u, 6, kMaxMotes);
    const float t = (float)look.time, a = 0.55f * look.opacity * std::min(1.0f, look.strength);
    const uint32_t seed = (uint32_t)((int)mn.x * 73856093 ^ (int)mn.y * 19349663);
    dl->PushClipRect(ImVec2(mn.x + r * 0.3f, mn.y + r * 0.3f), ImVec2(mx.x - r * 0.3f, mx.y - r * 0.3f), true);
    for (int i = 0; i < n; ++i) {
        const float sp = 0.012f + 0.03f * kit::Unit(seed, i * 5 + 2), ph = kit::Unit(seed, i * 5 + 1);
        const float y = 1.0f - std::fmod(ph + t * sp, 1.0f);   // rises, wraps
        const float x = kit::Unit(seed, i * 5) + 0.02f * std::sin(t * 0.6f + i);
        const float env = std::sin(y * 3.14159f);
        const ImVec2 p(mn.x + w * x, mn.y + h * y);
        const ImU32 c = kit::Mix(look.primary, look.secondary, kit::Unit(seed, i * 5 + 3));
        const float s = (1.0f + 1.6f * kit::Unit(seed, i * 5 + 4)) * u;
        if (i % 6 == 0) kit::Glow(dl, p, s * 5.0f, kit::Soft(c, 0.22f * a * env));
        dl->AddCircleFilled(p, s, kit::Soft(kit::Mix(c, kit::kWhite, 0.35f), 0.8f * a * env), 6);
    }
    dl->PopClipRect();
}

void RunDecor(ImDrawList* dl, ImVec2 mn, ImVec2 mx, float r, LookCtx look, const StyleDef& d, bool toast) {
    if (!Visible(dl, mn, mx)) return;
    DrawPanelDecorFn fn = toast && d.hooks.toastDecor ? d.hooks.toastDecor : nullptr;
    if (!fn && look.element) fn = d.hooks.elementDecor;
    if (!fn) fn = d.hooks.panelDecor ? d.hooks.panelDecor : DefaultPanelDecor;
    look.seed = (uint32_t)((int)mn.x * 73856093 ^ (int)mn.y * 19349663);
    look.toast = toast;
    kit::RunPanelDecor(dl, fn, mn, mx, r, look, d.metrics.bleed);
}

void Paint(ImDrawList* dl, ImVec2 mn, ImVec2 mx, ImU32 fill, float r, bool card, bool window, float k, const StyleDef& d, LookCtx look,
           bool toast, bool element = false) {
    if (window && d.metrics.plainBorder) return;   // Classic popups keep ImGui's own border
    look.card = card;
    look.element = element;
    look.strength = k;
    if (!window) {
        if (card) Shadow(dl, mn, mx, r, k, look.scale, d.metrics);
        Fill(dl, mn, mx, fill, r, d.metrics);
        if (card && !toast && d.animated && d.metrics.panelAlpha != 1.0f && look.pal->panelAlpha < 1.0f) Motes(dl, mn, mx, r, look);
    }
    RunDecor(dl, mn, mx, r, look, d, toast);
}

void PaintWindow(bool toast) {
    ImGuiWindow* w = ImGui::GetCurrentWindow();
    Paint(w->DrawList, w->Pos, ImVec2(w->Pos.x + w->Size.x, w->Pos.y + w->Size.y), 0, w->WindowRounding, false, true, 1.0f, CurrentStyle(),
          CurrentLook(), toast);
}

} // namespace

void DrawPanel(ImDrawList* dl, ImVec2 mn, ImVec2 mx, ImU32 fill, float rounding, bool card) {
    float k = (float)(fill >> IM_COL32_A_SHIFT) / kShadowFullAlpha;
    const bool isCard = fill == color::Panel;   // the cards' own fill, card or flat (the top bar): anything else is an element
    if (isCard) k /= CurrentPalette().panelAlpha;   // translucent by design, not faded: decor keeps its strength
    k = std::clamp(k, 0.0f, 1.0f);
    Paint(dl, mn, mx, fill, rounding, card, false, k, CurrentStyle(), CurrentLook(), false, !isCard && !card);
}

void DrawElement(ImDrawList* dl, ImVec2 mn, ImVec2 mx, ImU32 fill, float rounding) {
    const StyleDef& d = CurrentStyle();
    const float r = std::min(rounding * RoundScale(), std::min(mx.x - mn.x, mx.y - mn.y) * 0.5f);
    if (d.metrics.plainBorder) {   // Classic: rows stay plain fills
        dl->AddRectFilled(mn, mx, fill, r);
        return;
    }
    const float k = std::clamp((float)(fill >> IM_COL32_A_SHIFT) / kShadowFullAlpha, 0.0f, 1.0f);
    Paint(dl, mn, mx, fill, r, false, false, k, d, CurrentLook(), false, true);
}

void DrawControl(ImDrawList* dl, ImVec2 mn, ImVec2 mx, ImU32 fill, float rounding) {
    const StyleDef& d = CurrentStyle();
    if (!d.hooks.elementDecor || d.metrics.plainBorder) {   // only styles with a dedicated element look decorate controls
        dl->AddRectFilled(mn, mx, fill, rounding);
        return;
    }
    const float k = std::clamp((float)(fill >> IM_COL32_A_SHIFT) / kShadowFullAlpha, 0.0f, 1.0f);
    Paint(dl, mn, mx, fill, std::min(rounding, std::min(mx.x - mn.x, mx.y - mn.y) * 0.5f), false, false, k, d, CurrentLook(), false, true);
}

void WindowDecor() { PaintWindow(false); }
void ToastDecor() { PaintWindow(true); }

void ToastCard(ImDrawList* dl, ImVec2 mn, ImVec2 mx, ImU32 fill, float rounding) {
    const float k = std::clamp((float)(fill >> IM_COL32_A_SHIFT) / kShadowFullAlpha, 0.0f, 1.0f);
    Paint(dl, mn, mx, fill, S(rounding) * RoundScale(), true, false, k, CurrentStyle(), CurrentLook(), true);
}

void DrawBackdrop(ImDrawList* dl, ImVec2 mn, ImVec2 mx, bool gameHidden) {
    LookCtx look = CurrentLook();
    look.solid = gameHidden;
    const StyleDef& d = CurrentStyle();
    if (d.hooks.backdrop) d.hooks.backdrop(dl, mn, mx, look);
    else dl->AddRectFilled(mn, mx, gameHidden ? look.pal->backdropSolid : look.pal->backdrop);
}

namespace {

// Copies the triangles of `src` into `dst`, cut to a convex outline (ImGui only clips to rectangles).
void AddClipped(ImDrawList* dst, const ImDrawList& src, const ImVector<ImVec2>& outline) {
    auto side = [&](ImVec2 p, int e) {   // >= 0: inside edge e (the outline runs clockwise on screen)
        const ImVec2 a = outline[e], b = outline[(e + 1) % outline.Size];
        return (b.x - a.x) * (p.y - a.y) - (b.y - a.y) * (p.x - a.x);
    };
    auto cut = [](const ImDrawVert& a, const ImDrawVert& b, float t) {
        const ImVec4 ca = ImGui::ColorConvertU32ToFloat4(a.col), cb = ImGui::ColorConvertU32ToFloat4(b.col);
        ImDrawVert v;
        v.pos = ImVec2(a.pos.x + (b.pos.x - a.pos.x) * t, a.pos.y + (b.pos.y - a.pos.y) * t);
        v.uv = ImVec2(a.uv.x + (b.uv.x - a.uv.x) * t, a.uv.y + (b.uv.y - a.uv.y) * t);
        v.col = ImGui::ColorConvertFloat4ToU32(ImVec4(ca.x + (cb.x - ca.x) * t, ca.y + (cb.y - ca.y) * t,
                                                      ca.z + (cb.z - ca.z) * t, ca.w + (cb.w - ca.w) * t));
        return v;
    };
    static ImVector<ImDrawVert> poly, next;
    for (const ImDrawCmd& cmd : src.CmdBuffer) {
        if (!cmd.ElemCount) continue;
        dst->PushClipRect(ImVec2(cmd.ClipRect.x, cmd.ClipRect.y), ImVec2(cmd.ClipRect.z, cmd.ClipRect.w), true);
        for (unsigned i = 0; i + 2 < cmd.ElemCount; i += 3) {
            poly.resize(0);
            for (int k = 0; k < 3; ++k) poly.push_back(src.VtxBuffer[cmd.VtxOffset + src.IdxBuffer[cmd.IdxOffset + i + k]]);
            for (int e = 0; e < outline.Size && poly.Size; ++e) {
                next.resize(0);
                for (int v = 0; v < poly.Size; ++v) {
                    const ImDrawVert &a = poly[v], &b = poly[(v + 1) % poly.Size];
                    const float da = side(a.pos, e), db = side(b.pos, e);
                    if (da >= 0) next.push_back(a);
                    if ((da >= 0) != (db >= 0)) next.push_back(cut(a, b, da / (da - db)));
                }
                poly.swap(next);
            }
            if (poly.Size < 3) continue;
            dst->PrimReserve((poly.Size - 2) * 3, poly.Size);
            const unsigned base = dst->_VtxCurrentIdx;
            for (int v = 2; v < poly.Size; ++v) {
                dst->PrimWriteIdx((ImDrawIdx)base);
                dst->PrimWriteIdx((ImDrawIdx)(base + v - 1));
                dst->PrimWriteIdx((ImDrawIdx)(base + v));
            }
            for (const ImDrawVert& v : poly) dst->PrimWriteVtx(v.pos, v.uv, v.col);
        }
        dst->PopClipRect();
    }
}

} // namespace

namespace {

// Clipped preview geometry, relative to the tile corner, replayed instead of re-running the style's
// backdrop/panel hooks and the per-triangle outline clip every frame for every tile. Animated
// previews are rebuilt at most every 100 ms (time is quantised to that bucket); still ones once.
struct PreviewCacheEntry {
    std::vector<ImDrawVert> verts;   // triangles, positions relative to the tile's min corner
};
struct PreviewCacheKey {
    int index;
    int w, h;                        // tile size in whole pixels
    ImU32 primary, secondary;
    int scaleMilli;
    int64_t timeBucket;              // 100 ms steps when animated, -1 when still
    uintptr_t fontTex;               // baked UVs are only valid for this atlas
    bool operator<(const PreviewCacheKey& o) const {
        return std::tie(index, w, h, primary, secondary, scaleMilli, timeBucket, fontTex) <
               std::tie(o.index, o.w, o.h, o.primary, o.secondary, o.scaleMilli, o.timeBucket, o.fontTex);
    }
};
std::map<PreviewCacheKey, PreviewCacheEntry>& PreviewCache() {
    static std::map<PreviewCacheKey, PreviewCacheEntry> cache;
    return cache;
}
void ReplayPreview(ImDrawList* dl, ImVec2 mn, const PreviewCacheEntry& e) {
    if (e.verts.empty()) return;
    dl->PrimReserve((int)e.verts.size(), (int)e.verts.size());
    const unsigned base = dl->_VtxCurrentIdx;
    for (size_t i = 0; i < e.verts.size(); ++i) dl->PrimWriteIdx((ImDrawIdx)(base + i));
    for (const ImDrawVert& v : e.verts) dl->PrimWriteVtx(ImVec2(mn.x + v.pos.x, mn.y + v.pos.y), v.uv, v.col);
}

} // namespace

// A miniature of style `index` with the given colours: its backdrop in the whole rect, a small panel on top.
void DrawStylePreview(ImDrawList* dl, ImVec2 mn, ImVec2 mx, int index, ImU32 primary, ImU32 secondary, bool animated) {
    const StyleDef& d = StyleAt(index);
    const bool animate = animated && d.animated;
    PreviewCacheKey key{ index, (int)std::lround(mx.x - mn.x), (int)std::lround(mx.y - mn.y), primary, secondary,
                         (int)std::lround(S(1) * 1000.0f),
                         animate ? (int64_t)(ImGui::GetTime() * 10.0) : (int64_t)-1,
                         (uintptr_t)ImGui::GetIO().Fonts->TexID };
    auto& cache = PreviewCache();
    auto cached = cache.find(key);
    if (cached != cache.end()) {
        ReplayPreview(dl, mn, cached->second);
        dl->AddRect(mn, mx, IM_COL32(255, 255, 255, 28), S(kPreviewRounding));
        return;
    }
    Appearance a;
    a.style = index;
    a.primary = primary;
    a.secondary = secondary;
    const Palette pal = MakePalette(a);
    LookCtx look = MakeLook(d, pal, primary, secondary, 1.0f, animate);
    if (animate) look.time = (double)key.timeBucket / 10.0;   // quantised: matches the cache bucket
    look.solid = true;
    // The whole miniature is drawn aside, then cut to the tile's rounded corners (backdrops and shadows reach them).
    // Reuse scratch draw lists per thread so the Appearance grid does not heap-allocate every frame.
    struct PreviewScratch {
        ImDrawList square;
        ImDrawList outline;
        explicit PreviewScratch(ImDrawListSharedData* data) : square(data), outline(data) {}
    };
    static thread_local PreviewScratch scratch(ImGui::GetDrawListSharedData());
    ImDrawList& square = scratch.square;
    square._Data = ImGui::GetDrawListSharedData();
    square._ResetForNewFrame();
    square.PushTextureID(ImGui::GetIO().Fonts->TexID);
    square.PushClipRect(mn, mx);
    if (d.hooks.backdrop) d.hooks.backdrop(&square, mn, mx, look);
    else square.AddRectFilled(mn, mx, pal.backdropSolid);
    const float u = S(1), inset = S(9);
    const ImVec2 p0(mn.x + inset, mn.y + inset * 0.8f), p1(mx.x - inset, mx.y - inset * 0.8f);
    const float r = std::min(S(10) * d.rounding / 14.0f, (p1.y - p0.y) * 0.5f);
    Paint(&square, p0, p1, (d.panel & ~IM_COL32_A_MASK) | IM_COL32_A_MASK, r, true, false, 1.0f, d, look, false);
    const float x = p0.x + S(8), w = p1.x - p0.x;
    square.AddRectFilled(ImVec2(x, p0.y + S(8)), ImVec2(x + w * 0.38f, p0.y + S(8) + 4 * u), d.text, 2 * u);
    square.AddRectFilled(ImVec2(x, p0.y + S(16)), ImVec2(x + w * 0.62f, p0.y + S(16) + 3 * u), d.muted, 2 * u);
    const float by = p1.y - S(8) - S(11);
    square.AddRectFilled(ImVec2(x, by), ImVec2(x + w * 0.34f, by + S(11)), primary, S(6));
    square.AddCircleFilled(ImVec2(p1.x - S(14), by + S(5.5f)), S(4), secondary, 12);
    const float corner = S(kPreviewRounding);
    ImDrawList& outline = scratch.outline;
    outline._Data = ImGui::GetDrawListSharedData();
    outline._ResetForNewFrame();
    outline.PathRect(mn, mx, corner);
    // Clip into a scratch list, keep the triangles for replay, then draw them here.
    struct ClipScratch {
        ImDrawList list;
        explicit ClipScratch(ImDrawListSharedData* data) : list(data) {}
    };
    static thread_local ClipScratch clipScratch(ImGui::GetDrawListSharedData());
    ImDrawList& clipped = clipScratch.list;
    clipped._Data = ImGui::GetDrawListSharedData();
    clipped._ResetForNewFrame();
    clipped.PushTextureID(ImGui::GetIO().Fonts->TexID);
    clipped.PushClipRect(mn, mx);
    AddClipped(&clipped, square, outline._Path);
    PreviewCacheEntry entry;
    entry.verts.reserve(clipped.IdxBuffer.Size);
    for (ImDrawIdx idx : clipped.IdxBuffer) {
        ImDrawVert v = clipped.VtxBuffer[idx];
        v.pos.x -= mn.x;
        v.pos.y -= mn.y;
        entry.verts.push_back(v);
    }
    if (cache.size() > 256) cache.clear();   // colour drags mint keys; keep the cache bounded
    auto inserted = cache.emplace(key, std::move(entry));
    ReplayPreview(dl, mn, inserted.first->second);
    dl->AddRect(mn, mx, IM_COL32(255, 255, 255, 28), corner);   // anti-aliases the cut edge
}

} // namespace refix::overlay::ui
