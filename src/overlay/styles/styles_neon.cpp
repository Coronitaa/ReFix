// Neon, Cyberpunk, Retro Wave and Terminal: hard-edged, glowing styles on near-black.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "style_kit.h"

#include <algorithm>

namespace refix::overlay::ui {
namespace {

using namespace kit;

constexpr uint32_t C(int r, int g, int b, int a = 255) { return Rgba(r, g, b, a); }

// ---- Neon ------------------------------------------------------------------------------------------------------

void NeonPanel(ImDrawList* dl, ImVec2 mn, ImVec2 mx, float r, const LookCtx& ctx) {
    const Pn c = MakePn(dl, mn, mx, r, ctx);
    const float pulse = c.anim ? 0.82f + 0.18f * std::sin((float)c.t * 1.7f) : 1.0f;
    for (int i = 3; i >= 1; --i) {
        const float o = i * 1.6f * c.u;
        dl->AddRect(ImVec2(mn.x - o, mn.y - o), ImVec2(mx.x + o, mx.y + o), Soft(c.pri, 0.06f * (4 - i) * pulse * c.k), c.r + o, 0, 1.6f * c.u);
    }
    dl->AddRect(mn, mx, Soft(c.pri, 0.95f * pulse * c.k), c.r, 0, 1.5f * c.u);
    InnerBorder(c, 4.0f, Soft(c.sec, 0.55f * pulse * c.k));
}

void NeonBackdrop(ImDrawList* dl, ImVec2 mn, ImVec2 mx, const LookCtx& ctx) {
    FillBase(dl, mn, mx, ctx);
    dl->PushClipRect(mn, mx, true);
    const float w = mx.x - mn.x, h = mx.y - mn.y, m = std::min(w, h), t = (float)ctx.time, u = ctx.scale, e = ctx.opacity;
    // Perspective-free grid, faint: the room the tubes hang in.
    const float cell = std::max(48.0f * u, m / 12.0f);
    const int cols = std::min(48, (int)(w / cell) + 1), rows = std::min(30, (int)(h / cell) + 1);
    const ImU32 grid = Soft(ctx.secondary, 0.05f * e);
    for (int i = 0; i <= cols; ++i) dl->AddLine(ImVec2(mn.x + i * cell, mn.y), ImVec2(mn.x + i * cell, mx.y), grid, u);
    for (int j = 0; j <= rows; ++j) dl->AddLine(ImVec2(mn.x, mn.y + j * cell), ImVec2(mx.x, mn.y + j * cell), grid, u);
    // Four tubes of light breathing in the corners and a slow lap of the screen.
    const float pulse = 0.7f + 0.3f * std::sin(t * 1.3f);
    Glow(dl, ImVec2(mn.x, mn.y), m * 0.75f, Soft(ctx.primary, 0.34f * pulse * e));
    Glow(dl, ImVec2(mx.x, mx.y), m * 0.75f, Soft(ctx.secondary, 0.34f * pulse * e));
    Glow(dl, ImVec2(mx.x, mn.y), m * 0.45f, Soft(ctx.secondary, 0.16f * e));
    Glow(dl, ImVec2(mn.x, mx.y), m * 0.45f, Soft(ctx.primary, 0.16f * e));
    const float lap = (float)std::fmod(t / 14.0, 1.0) * 2.0f * (w + h);
    for (int k = 0; k < 6; ++k) {   // comet tail along the perimeter
        const float d = std::fmod(lap - k * 26.0f * u + 2.0f * (w + h), 2.0f * (w + h));
        ImVec2 p = d < w ? ImVec2(mn.x + d, mn.y) : d < w + h ? ImVec2(mx.x, mn.y + d - w) : d < 2 * w + h ? ImVec2(mx.x - (d - w - h), mx.y) : ImVec2(mn.x, mx.y - (d - 2 * w - h));
        Glow(dl, p, (46.0f - k * 6.0f) * u, Soft(k % 2 ? ctx.secondary : ctx.primary, (0.55f - k * 0.08f) * e));
    }
    dl->PopClipRect();
}

// ---- Cyberpunk -------------------------------------------------------------------------------------------------

void Bracket(const Pn& c, ImVec2 corner, float sx, float sy, ImU32 col) {
    const float n = 14.0f * c.u, t = 2.0f * c.u;
    c.dl->AddLine(corner, ImVec2(corner.x + sx * n, corner.y), col, t);
    c.dl->AddLine(corner, ImVec2(corner.x, corner.y + sy * n), col, t);
}

void CyberPanel(ImDrawList* dl, ImVec2 mn, ImVec2 mx, float r, const LookCtx& ctx) {
    const Pn c = MakePn(dl, mn, mx, r, ctx);
    dl->AddRect(mn, mx, c.border, c.r, 0, c.u);
    const float i = c.u;
    const ImU32 p = Soft(c.pri, c.k), s = Soft(c.sec, c.k);
    Bracket(c, ImVec2(mn.x + i, mn.y + i), 1, 1, p);
    Bracket(c, ImVec2(mx.x - i, mn.y + i), -1, 1, s);
    Bracket(c, ImVec2(mx.x - i, mx.y - i), -1, -1, p);
    Bracket(c, ImVec2(mn.x + i, mx.y - i), 1, -1, s);
    // The vertical scan belongs to the cards; elements stay still.
    const double cycle = std::fmod(c.t, 8.0);
    if (!c.anim || ctx.element || cycle > 1.8) return;
    const float band = 22.0f * c.u;
    const float y = mn.y - band + (c.h + band) * (float)(cycle / 1.8);
    const ImU32 glow = Soft(c.sec, 0.10f * c.k);
    RoundQuad(c, mn.x, y, mx.x, y + band * 0.5f, Clear(glow), Clear(glow), glow, glow);
    RoundQuad(c, mn.x, y + band * 0.5f, mx.x, y + band, glow, glow, Clear(glow), Clear(glow));
}

void CyberBackdrop(ImDrawList* dl, ImVec2 mn, ImVec2 mx, const LookCtx& ctx) {
    FillBase(dl, mn, mx, ctx);
    dl->PushClipRect(mn, mx, true);
    const float w = mx.x - mn.x, h = mx.y - mn.y, m = std::min(w, h), t = (float)ctx.time, u = ctx.scale, e = ctx.opacity;
    // Hazard stripes sliding along the bottom edge.
    const float sh = std::min(30.0f * u, h * 0.1f), step = 34.0f * u, off = std::fmod(t * 14.0f * u, step);
    for (float x = mn.x - step * 2 + off; x < mx.x; x += step)
        dl->AddQuadFilled(ImVec2(x, mx.y), ImVec2(x + step * 0.5f, mx.y), ImVec2(x + step * 0.5f + sh, mx.y - sh), ImVec2(x + sh, mx.y - sh), Soft(ctx.primary, 0.20f * e));
    // Data rain: short cyan streaks falling at their own speed.
    const int n = Count(mn, mx, 46.0f * u, 6, 60);
    for (int i = 0; i < n; ++i) {
        const float x = mn.x + Unit(21, i * 3) * w, len = (30.0f + 90.0f * Unit(21, i * 3 + 1)) * u;
        const float sp = (50.0f + 120.0f * Unit(21, i * 3 + 2)) * u;
        const float y = mn.y - len + std::fmod(t * sp + Unit(21, i * 3 + 1) * h, h + len);
        const ImU32 head = Soft(ctx.secondary, 0.55f * e);
        dl->AddRectFilledMultiColor(ImVec2(x, y - len), ImVec2(x + 1.5f * u, y), Clear(head), Clear(head), head, head);
    }
    // Two flares and a slow vertical scan.
    Glow(dl, ImVec2(mn.x + w * 0.1f, mn.y + h * 0.9f), m * 0.6f, Soft(ctx.primary, 0.20f * e));
    Glow(dl, ImVec2(mn.x + w * 0.92f, mn.y + h * 0.1f), m * 0.5f, Soft(ctx.secondary, 0.18f * e));
    const float sx = mn.x + w * (float)std::fmod(t / 11.0, 1.0);
    dl->AddRectFilledMultiColor(ImVec2(sx - 60.0f * u, mn.y), ImVec2(sx, mx.y), kClear, Soft(ctx.secondary, 0.06f * e), Soft(ctx.secondary, 0.06f * e), kClear);
    dl->PopClipRect();
}

// ---- Retro Wave ------------------------------------------------------------------------------------------------
// The horizon lines live on the full-screen backdrop only; the panels keep just the gradient strip on top.

void RetroPanel(ImDrawList* dl, ImVec2 mn, ImVec2 mx, float r, const LookCtx& ctx) {
    const Pn c = MakePn(dl, mn, mx, r, ctx);
    dl->AddRect(mn, mx, c.border, c.r, 0, c.u);
    if (Big(c, 120, 60)) {
        const float x0 = mn.x + c.r, x1 = mx.x - c.r, xm = (x0 + x1) * 0.5f, y0 = mn.y + 2.0f * c.u, y1 = y0 + 3.0f * c.u;
        const ImU32 a = Soft(c.pri, c.k), m = Soft(Mix(c.pri, c.sec, 0.5f), c.k), b = Soft(c.sec, c.k);
        dl->AddRectFilledMultiColor(ImVec2(x0, y0), ImVec2(xm, y1), a, m, m, a);
        dl->AddRectFilledMultiColor(ImVec2(xm, y0), ImVec2(x1, y1), m, b, b, m);
    }
}

void RetroBackdrop(ImDrawList* dl, ImVec2 mn, ImVec2 mx, const LookCtx& ctx) {
    FillBase(dl, mn, mx, ctx);
    dl->PushClipRect(mn, mx, true);
    const float w = mx.x - mn.x, h = mx.y - mn.y, m = std::min(w, h), t = (float)ctx.time, u = ctx.scale, e = ctx.opacity;
    const float horizon = mn.y + h * 0.62f, cx = mn.x + w * 0.5f;
    // Sky: warm haze rising from the horizon.
    dl->AddRectFilledMultiColor(ImVec2(mn.x, mn.y + h * 0.25f), ImVec2(mx.x, horizon), kClear, kClear, Soft(ctx.primary, 0.30f * e), Soft(ctx.primary, 0.30f * e));
    // Sun: a disc sliced by bands that widen toward the bottom, sec at the top fading to pri.
    const float sr = m * 0.26f, sy = horizon - sr * 0.15f;
    constexpr int kBars = 16;
    for (int i = 0; i < kBars; ++i) {
        const float f = (float)i / kBars, y0 = sy - sr + f * sr * 1.45f, gap = f * f * 0.7f;
        const float bh = sr * 1.45f / kBars * (1.0f - gap * 0.9f);
        const float dy = std::fabs(y0 + bh * 0.5f - sy);
        if (dy >= sr || y0 > horizon) continue;
        const float half = std::sqrt(sr * sr - dy * dy);
        dl->AddRectFilled(ImVec2(cx - half, y0), ImVec2(cx + half, std::min(y0 + bh, horizon)), Soft(Mix(ctx.secondary, ctx.primary, f), 0.9f * e));
    }
    Glow(dl, ImVec2(cx, sy), sr * 1.8f, Soft(ctx.secondary, 0.22f * e));
    // Floor: the grid scrolls toward the viewer.
    dl->AddRectFilled(ImVec2(mn.x, horizon), ImVec2(mx.x, mx.y), Soft(kBlack, 0.35f * e));
    constexpr int kLines = 14;
    for (int i = 0; i < kLines; ++i) {
        const float z = (float)std::fmod((float)i / kLines + t * 0.05, 1.0), y = horizon + (mx.y - horizon) * z * z;
        dl->AddLine(ImVec2(mn.x, y), ImVec2(mx.x, y), Soft(ctx.primary, (0.15f + 0.5f * z) * e), (1.0f + z) * u);
    }
    for (int i = -12; i <= 12; ++i) dl->AddLine(ImVec2(cx + i * w * 0.012f, horizon), ImVec2(cx + i * w * 0.14f, mx.y), Soft(ctx.primary, 0.4f * e), u);
    dl->AddLine(ImVec2(mn.x, horizon), ImVec2(mx.x, horizon), Soft(ctx.secondary, 0.8f * e), 2.0f * u);
    const int stars = Count(mn, ImVec2(mx.x, horizon), 60.0f * u, 4, 40);
    for (int i = 0; i < stars; ++i) {
        const float tw = 0.4f + 0.6f * Wave(t, 1.0f + Unit(31, i * 3 + 2), Unit(31, i * 3 + 1) * kTwoPi);
        const ImVec2 p(mn.x + Unit(31, i * 3) * w, mn.y + Unit(31, i * 3 + 1) * (horizon - mn.y) * 0.8f);
        dl->AddRectFilled(p, ImVec2(p.x + 1.6f * u, p.y + 1.6f * u), Soft(kWhite, 0.7f * tw * e));
    }
    dl->PopClipRect();
}

// ---- Terminal --------------------------------------------------------------------------------------------------

void TerminalPanel(ImDrawList* dl, ImVec2 mn, ImVec2 mx, float r, const LookCtx& ctx) {
    const Pn c = MakePn(dl, mn, mx, r, ctx);
    dl->AddRect(mn, mx, c.border, c.r, 0, c.u);
    PushInsetClip(c, std::max(0.0f, c.u * 2 - c.r * 0.3f));
    const float step = std::max(4.0f * c.u, c.h / 40.0f);   // at most ~40 lines per panel
    const ImU32 line = Soft(kBlack, 0.22f * c.k);
    for (float y = mn.y + step; y < mx.y; y += step) dl->AddRectFilled(ImVec2(mn.x, y), ImVec2(mx.x, y + c.u), line);
    dl->PopClipRect();
    if (c.anim && ctx.element) {   // the scan line runs over elements only
        const float band = 36.0f * c.u;
        const float y = mn.y - band + std::fmod((float)c.t * 40.0f * c.u, c.h + band);
        const ImU32 glow = Soft(c.pri, 0.05f * c.k);
        RoundQuad(c, mn.x, y, mx.x, y + band * 0.5f, Clear(glow), Clear(glow), glow, glow);
        RoundQuad(c, mn.x, y + band * 0.5f, mx.x, y + band, glow, glow, Clear(glow), Clear(glow));
    }
}

void TerminalBackdrop(ImDrawList* dl, ImVec2 mn, ImVec2 mx, const LookCtx& ctx) {
    FillBase(dl, mn, mx, ctx);
    dl->PushClipRect(mn, mx, true);
    const float w = mx.x - mn.x, h = mx.y - mn.y, t = (float)ctx.time, u = ctx.scale, e = ctx.opacity;
    // Falling code: columns of bright head + fading tail, made of 3 glyph-sized cells each.
    const float colW = 18.0f * u, cell = 16.0f * u;
    const int cols = std::min(100, (int)(w / colW));
    for (int i = 0; i < cols; ++i) {
        if (Unit(41, i * 4) < 0.35f) continue;
        const float len = (6 + (int)(Unit(41, i * 4 + 1) * 10)) * cell, sp = (40.0f + 110.0f * Unit(41, i * 4 + 2)) * u;
        const float head = mn.y - len + std::fmod(t * sp + Unit(41, i * 4 + 3) * h, h + len * 2.0f);
        const float x = mn.x + i * colW + 3.0f * u;
        const ImU32 tail = Soft(ctx.primary, 0.30f * e);
        dl->AddRectFilledMultiColor(ImVec2(x, head - len), ImVec2(x + 8.0f * u, head), Clear(tail), Clear(tail), tail, tail);
        dl->AddRectFilled(ImVec2(x, head), ImVec2(x + 8.0f * u, head + cell * 0.7f), Soft(Mix(ctx.primary, kWhite, 0.6f), 0.85f * e));
    }
    // CRT: scanlines (at most ~90), a rolling bar and a vignette.
    const float step = std::max(3.0f * u, h / 90.0f);
    for (float y = mn.y; y < mx.y; y += step) dl->AddRectFilled(ImVec2(mn.x, y), ImVec2(mx.x, y + u), Soft(kBlack, 0.20f));
    const float band = 90.0f * u, by = mn.y - band + std::fmod(t * 60.0f * u, h + band);
    const ImU32 glow = Soft(ctx.primary, 0.07f * e);
    dl->AddRectFilledMultiColor(ImVec2(mn.x, by), ImVec2(mx.x, by + band * 0.5f), Clear(glow), Clear(glow), glow, glow);
    dl->AddRectFilledMultiColor(ImVec2(mn.x, by + band * 0.5f), ImVec2(mx.x, by + band), glow, glow, Clear(glow), Clear(glow));
    const float v = std::min(w, h) * 0.35f;
    dl->AddRectFilledMultiColor(ImVec2(mn.x, mn.y), ImVec2(mn.x + v, mx.y), Soft(kBlack, 0.5f), kClear, kClear, Soft(kBlack, 0.5f));
    dl->AddRectFilledMultiColor(ImVec2(mx.x - v, mn.y), ImVec2(mx.x, mx.y), kClear, Soft(kBlack, 0.5f), Soft(kBlack, 0.5f), kClear);
    dl->PopClipRect();
}

} // namespace

REFIX_STYLE_SET_BEGIN(kStylesNeon)
    { "neon", "Neon", "Ne\xC3\xB3n", C(3, 3, 10, 235), C(10, 10, 20, 244), C(16, 16, 30), C(20, 20, 38), C(30, 30, 56), C(6, 6, 14), C(40, 40, 70),
      C(255, 255, 255, 26), C(238, 240, 255), C(150, 154, 190), C(96, 100, 135), C(255, 40, 200), C(0, 220, 255), 0, 0, 12, true,
      { NeonBackdrop, NeonPanel }, { 0, 22, false, 6 }, 2.4f },
    { "cyberpunk", "Cyberpunk", "Cyberpunk", C(4, 3, 10, 238), C(14, 12, 22, 244), C(22, 19, 34), C(30, 26, 46), C(44, 38, 66), C(8, 7, 14),
      C(52, 46, 78), C(252, 238, 10, 70), C(240, 242, 250), C(160, 156, 190), C(106, 102, 134), C(252, 238, 10), C(0, 240, 255), 0, 0, 3, true,
      { CyberBackdrop, CyberPanel } },
    { "retro-wave", "Retro Wave", "Retro Wave", C(10, 4, 22, 238), C(28, 12, 50, 246), C(38, 18, 66), C(50, 26, 86), C(68, 36, 112), C(16, 6, 32),
      C(80, 46, 128), C(255, 70, 190, 90), C(255, 236, 248), C(206, 164, 220), C(144, 106, 164), C(255, 60, 170), C(255, 176, 64), 0, 0, 10, true,
      { RetroBackdrop, RetroPanel } },
    { "terminal", "Terminal", "Terminal", C(0, 6, 2, 240), C(4, 12, 7, 248), C(8, 20, 12), C(10, 26, 15), C(16, 40, 24), C(2, 8, 4), C(20, 52, 30),
      C(60, 255, 110, 90), C(150, 255, 170), C(80, 190, 105), C(46, 120, 66), C(60, 255, 110), C(255, 190, 50), 0, 0, 2, true,
      { TerminalBackdrop, TerminalPanel, nullptr, TerminalPanel } },
REFIX_STYLE_SET_END(kStylesNeon)

} // namespace refix::overlay::ui
