// Black Glass, Inferno (Doom-like) and Underworld (Hades-like).
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "style_kit.h"
#include "../../imgui/imgui_internal.h"

#include <algorithm>

namespace refix::overlay::ui {
namespace {

using namespace kit;

constexpr uint32_t C(int r, int g, int b, int a = 255) { return Rgba(r, g, b, a); }

float Fract(float x) { return x - std::floor(x); }

// Vertical fade: `top` colour at the top edge of [y0,y1], `bot` at the bottom (full width).
void VFade(ImDrawList* dl, ImVec2 mn, ImVec2 mx, float y0, float y1, ImU32 top, ImU32 bot) {
    dl->AddRectFilledMultiColor(ImVec2(mn.x, y0), ImVec2(mx.x, y1), top, top, bot, bot);
}

// ---- Black Glass -----------------------------------------------------------------------------------------------

void BlackGlassBackdrop(ImDrawList* dl, ImVec2 mn, ImVec2 mx, const LookCtx& ctx) {
    FillBase(dl, mn, mx, ctx);
    dl->PushClipRect(mn, mx, true);
    const float w = mx.x - mn.x, h = mx.y - mn.y, m = std::min(w, h), t = (float)ctx.time, o = ctx.opacity;
    // Two warm spots that breathe out of phase; the second one is much fainter.
    const float b1 = 0.75f + 0.25f * std::sin(t * 0.35f), b2 = 0.7f + 0.3f * std::sin(t * 0.27f + 2.0f);
    const ImU32 warm = Mix(ctx.primary, C(255, 120, 40), 0.25f);
    Glow(dl, ImVec2(mn.x + w * 0.82f, mn.y + h * 0.10f), m * 0.95f * b1, Soft(warm, 0.38f * b1 * o));
    Glow(dl, ImVec2(mn.x + w * 0.82f, mn.y + h * 0.10f), m * 0.38f * b1, Soft(ctx.primary, 0.22f * b1 * o));
    Glow(dl, ImVec2(mn.x + w * 0.10f, mn.y + h * 0.95f), m * 0.85f * b2, Soft(ctx.secondary, 0.16f * b2 * o));
    Glow(dl, ImVec2(mn.x + w * 0.18f, mn.y + h * 0.88f), m * 0.45f * b2, Soft(warm, 0.10f * b2 * o));
    // Vertical vignette: black bleeding in from both edges.
    const ImU32 dark = Soft(kBlack, 0.78f * o), none = Clear(kBlack);
    VFade(dl, mn, mx, mn.y, mn.y + h * 0.28f, dark, none);
    VFade(dl, mn, mx, mx.y - h * 0.36f, mx.y, none, dark);
    dl->PopClipRect();
}

void BlackGlassPanel(ImDrawList* dl, ImVec2 mn, ImVec2 mx, float r, const LookCtx& ctx) {
    const Pn c = MakePn(dl, mn, mx, r, ctx);
    const float k = c.k;
    // Smoked depth: faint light falling from the top, darkness pooling at the bottom.
    RoundQuad(c, mn.x, mn.y, mx.x, mn.y + c.h * 0.55f, Soft(kWhite, 0.045f * k), Soft(kWhite, 0.045f * k), kClear, kClear);
    BottomShade(c, kBlack, 0.35f);
    // Amber spotlight washing the top-right corner.
    if (Big(c, 90, 60)) {
        const float rad = std::min(c.w, c.h * 2.2f) * 0.75f;
        const float br = c.anim ? 0.8f + 0.2f * std::sin((float)c.t * 0.5f + (float)(c.seed & 7)) : 1.0f;
        RoundGlow(c, ImVec2(mx.x - c.r * 0.4f, mn.y + c.r * 0.4f), rad, rad, 0, Soft(c.pri, 0.26f * k * br));
    }
    // Hairline: dim all round, brighter along the top.
    dl->AddRect(mn, mx, Soft(Mix(kWhite, c.sec, 0.15f), 0.13f * k), c.r, 0, c.u);
    if (c.r > 0) {
        const float y = mn.y + c.u * 0.5f + 0.5f, x0 = mn.x + c.r * 0.7f, x1 = mx.x - c.r * 0.7f, xm = (x0 + x1) * 0.5f;
        const ImU32 hi = Soft(kWhite, 0.50f * k), lo = Soft(kWhite, 0.06f * k);
        dl->AddRectFilledMultiColor(ImVec2(x0, y - c.u * 0.5f), ImVec2(xm, y + c.u * 0.5f), lo, hi, hi, lo);
        dl->AddRectFilledMultiColor(ImVec2(xm, y - c.u * 0.5f), ImVec2(x1, y + c.u * 0.5f), hi, Soft(c.pri, 0.38f * k), Soft(c.pri, 0.38f * k), hi);
    }
}

// ---- Inferno ---------------------------------------------------------------------------------------------------

void InfernoBackdrop(ImDrawList* dl, ImVec2 mn, ImVec2 mx, const LookCtx& ctx) {
    FillBase(dl, mn, mx, ctx);
    dl->PushClipRect(mn, mx, true);
    const float w = mx.x - mn.x, h = mx.y - mn.y, t = (float)ctx.time, u = ctx.scale, o = ctx.opacity;
    const ImU32 hot = Mix(ctx.primary, C(255, 90, 20), 0.35f), fire = ctx.secondary;
    const float flick = 0.9f + 0.1f * std::sin(t * 7.0f) * std::sin(t * 3.1f);
    // Furnace light climbing from the floor.
    VFade(dl, mn, mx, mx.y - h * 0.62f, mx.y, Clear(hot), Soft(hot, 0.42f * flick * o));
    VFade(dl, mn, mx, mx.y - h * 0.22f, mx.y, Clear(fire), Soft(fire, 0.30f * flick * o));
    Glow(dl, ImVec2(mn.x + w * (0.5f + 0.18f * std::sin(t * 0.13f)), mx.y + h * 0.04f), std::max(w, h) * 0.55f, Soft(hot, 0.28f * flick * o));
    // Heat shimmer: two wavy translucent bands.
    constexpr int kN = 30;
    ImVec2 pts[kN + 1];
    float half[kN + 1];
    ImU32 col[kN + 1];
    for (int layer = 0; layer < 2; ++layer) {
        for (int i = 0; i <= kN; ++i) {
            const float x = (float)i / kN;
            pts[i] = ImVec2(mn.x + w * x, mn.y + h * (0.74f + layer * 0.1f + 0.025f * std::sin(x * 9.0f + t * (0.8f + layer * 0.5f)) + 0.012f * std::sin(x * 23.0f - t * 1.7f)));
            half[i] = h * 0.05f;
            col[i] = Soft(Mix(fire, kWhite, 0.25f), 0.08f * o);
        }
        Band(dl, pts, half, col, kN);
    }
    // Glowing cracks in the floor: jagged veins that pulse on their own clock.
    for (int i = 0; i < 5; ++i) {
        ImVec2 p[7];
        float x = mn.x + w * (0.06f + 0.9f * Unit(41, i * 3)), y = mx.y - h * (0.02f + 0.07f * Unit(41, i * 3 + 1));
        const float dir = Unit(41, i * 3 + 2) < 0.5f ? -1.0f : 1.0f;
        for (int s = 0; s < 7; ++s) {
            p[s] = ImVec2(x, y);
            x += dir * (14.0f + 26.0f * Unit(43, i * 7 + s)) * u * (1.0f + w / 1920.0f);
            y -= (4.0f + 22.0f * Unit(47, i * 7 + s)) * u * (s % 2 ? -0.3f : 1.0f) * (1.0f + h / 1080.0f);
        }
        const float pulse = 0.45f + 0.55f * Wave(t, 0.8f + Unit(41, i), (float)i * 1.9f);
        dl->AddPolyline(p, 7, Soft(hot, 0.55f * pulse * o), 0, 2.0f * u);
        dl->AddPolyline(p, 7, Soft(C(255, 220, 150), 0.7f * pulse * o), 0, 0.8f * u);
    }
    // Embers climbing, swaying and flickering out.
    const int n = Count(mn, mx, 34.0f * u, 20, 50);
    for (int i = 0; i < n; ++i) {
        const float sp = 0.035f + 0.07f * Unit(53, i * 5), life = Fract(t * sp + Unit(53, i * 5 + 1));
        const float x = mn.x + w * Unit(53, i * 5 + 2) + std::sin(t * (0.8f + Unit(53, i * 5 + 3)) + i) * 22.0f * u * life;
        const float y = mx.y - h * 1.0f * life;
        const float fl = 0.55f + 0.45f * std::sin(t * (6.0f + 6.0f * Unit(53, i * 5 + 4)) + (float)i * 3.0f);
        const float a = (1.0f - life) * std::min(1.0f, life * 14.0f) * fl * o;
        const float sz = (1.0f + 2.2f * Unit(53, i * 5 + 4)) * u * (1.0f - life * 0.5f);
        const ImU32 c = Mix(C(255, 230, 140), hot, life);
        if (i % 3 == 0) Glow(dl, ImVec2(x, y), sz * 4.0f, Soft(hot, 0.25f * a));
        dl->AddCircleFilled(ImVec2(x, y), sz, Soft(c, 0.95f * a), 6);
    }
    // Soot closing in from the top keeps panels readable.
    VFade(dl, mn, mx, mn.y, mn.y + h * 0.3f, Soft(kBlack, 0.6f * o), Clear(kBlack));
    dl->PopClipRect();
}

void Bolt(const Pn& c, ImVec2 at) {
    const float rr = 2.3f * c.u;
    c.dl->AddCircleFilled(ImVec2(at.x, at.y + c.u * 0.7f), rr + c.u * 0.6f, Soft(kBlack, 0.7f * c.k), 10);
    c.dl->AddCircleFilled(at, rr, Soft(Mix(c.border, kWhite, 0.18f), c.k), 10);
    c.dl->AddCircleFilled(ImVec2(at.x - rr * 0.3f, at.y - rr * 0.3f), rr * 0.45f, Soft(kWhite, 0.45f * c.k), 6);
}

void InfernoPanel(ImDrawList* dl, ImVec2 mn, ImVec2 mx, float r, const LookCtx& ctx) {
    const Pn c = MakePn(dl, mn, mx, r, ctx);
    const float k = c.k, u = c.u;
    const float flick = c.anim ? 0.85f + 0.15f * std::sin((float)c.t * 5.0f + (float)(c.seed & 15)) : 1.0f;
    // Charred metal: brushed top light, soot in the middle, heat pooling at the bottom.
    RoundQuad(c, mn.x, mn.y, mx.x, mn.y + c.h * 0.3f, Soft(kWhite, 0.05f * k), Soft(kWhite, 0.02f * k), kClear, kClear);
    const float heat = std::min(c.h * 0.55f, 80.0f * u), lip = std::min(c.h * 0.2f, 22.0f * u);
    RoundQuad(c, mn.x, mx.y - heat, mx.x, mx.y, Clear(c.pri), Clear(c.pri), Soft(c.pri, 0.34f * k * flick), Soft(c.pri, 0.34f * k * flick));
    RoundQuad(c, mn.x, mx.y - lip, mx.x, mx.y, Clear(c.sec), Clear(c.sec), Soft(c.sec, 0.38f * k * flick), Soft(c.sec, 0.38f * k * flick));
    dl->AddRect(mn, mx, Soft(Mix(c.border, c.pri, 0.35f), k), c.r, 0, u * 1.5f);
    // Red-hot bottom edge, white-hot at the core.
    if (c.h > 10.0f * u) {
        const float y = mx.y - u, x0 = mn.x + c.r, x1 = mx.x - c.r, xm = (x0 + x1) * 0.5f;
        const ImU32 edge = Soft(c.sec, 0.0f), glow = Soft(c.sec, 0.95f * k * flick);
        dl->AddRectFilledMultiColor(ImVec2(x0 - c.r * 0.5f, y - 2.0f * u), ImVec2(xm, y + u), edge, glow, glow, edge);
        dl->AddRectFilledMultiColor(ImVec2(xm, y - 2.0f * u), ImVec2(x1 + c.r * 0.5f, y + u), glow, edge, edge, glow);
        dl->AddLine(ImVec2(xm - c.w * 0.3f, y - 0.5f * u), ImVec2(xm + c.w * 0.3f, y - 0.5f * u), Soft(C(255, 235, 170), 0.8f * k * flick), u);
    }
    InnerBorder(c, 3.0f, Soft(kBlack, 0.55f * k));
    if (!Big(c, 90, 56)) return;
    // Angular corner plates (steel wedges) with bolts.
    const float a = 14.0f * u, e = 7.0f * u;
    const ImU32 plate = Soft(Mix(c.border, kBlack, 0.2f), k), edge = Soft(c.pri, 0.8f * k);
    const ImVec2 cs[4] = { mn, ImVec2(mx.x, mn.y), mx, ImVec2(mn.x, mx.y) };
    const float sx[4] = { 1, -1, -1, 1 }, sy[4] = { 1, 1, -1, -1 };
    for (int i = 0; i < 4; ++i) {
        const ImVec2 p = cs[i];
        dl->AddTriangleFilled(p, ImVec2(p.x + sx[i] * a, p.y), ImVec2(p.x, p.y + sy[i] * a), plate);
        dl->AddLine(ImVec2(p.x + sx[i] * a, p.y + sy[i] * 0.5f * u), ImVec2(p.x + sx[i] * 0.5f * u, p.y + sy[i] * a), edge, u * 1.2f);
        Bolt(c, ImVec2(p.x + sx[i] * e * 0.9f, p.y + sy[i] * e * 0.9f));
    }
}

// ---- Underworld ------------------------------------------------------------------------------------------------

// Teardrop of ghost fire: wide at the base, tapering to a swaying tip (5 vertices, 9 indices).
void Tongue(ImDrawList* dl, float x, float y0, float wd, float ht, float sway, ImU32 col) {
    const ImVec2 uv = dl->_Data->TexUvWhitePixel;
    const ImU32 mid = Tint(col, 0.65f), none = Clear(col);
    dl->PrimReserve(9, 5);
    const ImDrawIdx b = (ImDrawIdx)dl->_VtxCurrentIdx;
    dl->PrimWriteVtx(ImVec2(x - wd, y0), uv, col);
    dl->PrimWriteVtx(ImVec2(x + wd, y0), uv, col);
    dl->PrimWriteVtx(ImVec2(x - wd * 0.7f + sway * 0.4f, y0 - ht * 0.45f), uv, mid);
    dl->PrimWriteVtx(ImVec2(x + wd * 0.7f + sway * 0.4f, y0 - ht * 0.45f), uv, mid);
    dl->PrimWriteVtx(ImVec2(x + sway, y0 - ht), uv, none);
    const ImDrawIdx idx[9] = { b, (ImDrawIdx)(b + 1), (ImDrawIdx)(b + 3), b, (ImDrawIdx)(b + 3), (ImDrawIdx)(b + 2), (ImDrawIdx)(b + 2), (ImDrawIdx)(b + 3), (ImDrawIdx)(b + 4) };
    for (ImDrawIdx i : idx) dl->PrimWriteIdx(i);
}

void UnderworldBackdrop(ImDrawList* dl, ImVec2 mn, ImVec2 mx, const LookCtx& ctx) {
    FillBase(dl, mn, mx, ctx);
    dl->PushClipRect(mn, mx, true);
    const float w = mx.x - mn.x, h = mx.y - mn.y, t = (float)ctx.time, u = ctx.scale, o = ctx.opacity;
    const ImU32 vio = ctx.secondary, ghost = Mix(C(70, 255, 170), vio, 0.35f), gold = ctx.primary;
    // Violet dusk: lighter just above the flames, black at the ceiling.
    VFade(dl, mn, mx, mn.y + h * 0.25f, mx.y, Clear(vio), Soft(Mix(vio, kBlack, 0.35f), 0.55f * o));
    Glow(dl, ImVec2(mn.x + w * 0.5f, mx.y), std::max(w * 0.6f, h * 0.7f), Soft(vio, 0.28f * o));
    Glow(dl, ImVec2(mn.x + w * (0.5f + 0.2f * std::sin(t * 0.07f)), mn.y + h * 0.08f), std::min(w, h) * 0.6f, Soft(gold, 0.05f * o));
    // Ghost flames along the floor: three overlapping rows, back to front, each with its own sway clock.
    const int per = std::clamp((int)(w / (46.0f * u)), 8, 26);
    for (int layer = 0; layer < 3; ++layer) {
        const float lh = h * (0.34f - layer * 0.08f);
        const ImU32 base = layer == 0 ? Mix(vio, kBlack, 0.1f) : layer == 1 ? Mix(vio, ghost, 0.5f) : Mix(ghost, kWhite, 0.25f);
        const float alpha = (layer == 0 ? 0.42f : layer == 1 ? 0.36f : 0.32f) * o;
        for (int i = 0; i < per; ++i) {
            const uint32_t sd = (uint32_t)(layer * 100 + i);
            const float xc = mn.x + w * (((float)i + 0.5f + (Unit(61, sd) - 0.5f) * 0.9f) / per);
            const float ht = lh * (0.55f + 0.7f * Wave(t, 0.7f + Unit(62, sd) * 0.9f, Unit(63, sd) * kTwoPi)) * (0.7f + 0.5f * Unit(64, sd));
            const float sway = std::sin(t * (0.5f + Unit(65, sd)) + Unit(66, sd) * kTwoPi) * 18.0f * u;
            Tongue(dl, xc, mx.y + 4.0f * u, w / per * (0.85f - layer * 0.12f), ht, sway, Soft(base, alpha));
        }
    }
    // Soul motes: tiny pale lights drifting up from the fire.
    const int n = Count(mn, mx, 80.0f * u, 10, 28);
    for (int i = 0; i < n; ++i) {
        const float life = Fract(t * (0.02f + 0.03f * Unit(71, i * 4)) + Unit(71, i * 4 + 1));
        const float x = mn.x + w * Unit(71, i * 4 + 2) + std::sin(t * 0.6f + i * 1.7f) * 26.0f * u;
        const float y = mx.y - h * (0.05f + 0.85f * life);
        const float a = std::sin(life * 3.1416f) * (0.6f + 0.4f * Wave(t, 2.0f + Unit(71, i), (float)i)) * o;
        const ImU32 c = i % 3 == 0 ? gold : ghost;
        if (i % 2 == 0) Glow(dl, ImVec2(x, y), (4.0f + 5.0f * Unit(71, i * 4 + 3)) * u, Soft(c, 0.45f * a));
        dl->AddCircleFilled(ImVec2(x, y), 1.3f * u, Soft(Mix(c, kWhite, 0.5f), 0.9f * a), 6);
    }
    dl->PopClipRect();
}

// One corner flourish. (sx, sy) point into the panel; local units are pixels at the current scale.
void Filigree(ImDrawList* dl, ImVec2 o, float sx, float sy, float u, ImU32 col, float k) {
    auto P = [&](float a, float b) { return ImVec2(o.x + sx * a * u * 0.6f, o.y + sy * b * u * 0.6f); };
    const float th = 1.3f * u;
    dl->AddBezierCubic(P(7, 34), P(7, 16), P(16, 7), P(34, 7), col, th, 4);                               // the corner arc
    dl->AddBezierCubic(P(13, 26), P(13, 17), P(18, 13), P(27, 13), Tint(col, 0.75f), th * 0.85f, 4);      // inner arc
    dl->AddBezierCubic(P(27, 13), P(33, 12), P(34, 19), P(29, 20), col, th * 0.85f, 4);                    // curl along the top
    dl->AddBezierCubic(P(13, 26), P(12, 33), P(19, 34), P(20, 29), col, th * 0.85f, 4);                    // curl down the side
    dl->AddQuadFilled(P(7, 3), P(11, 7), P(7, 11), P(3, 7), Soft(kWhite, 0.8f * k));                    // corner jewel
    dl->AddQuadFilled(P(7, 4.5f), P(9.5f, 7), P(7, 9.5f), P(4.5f, 7), col);
    dl->AddCircleFilled(P(52, 7), 1.6f * u, col, 6);
    dl->AddCircleFilled(P(7, 52), 1.6f * u, col, 6);
}

void UnderworldPanel(ImDrawList* dl, ImVec2 mn, ImVec2 mx, float r, const LookCtx& ctx) {
    const Pn c = MakePn(dl, mn, mx, r, ctx);
    const float k = c.k, u = c.u;
    const ImU32 gold = Soft(Mix(c.pri, C(255, 236, 170), 0.15f), k);
    const float glowH = std::min(c.h * 0.5f, 90.0f * u);
    RoundQuad(c, mn.x, mx.y - glowH, mx.x, mx.y, Clear(c.sec), Clear(c.sec), Soft(c.sec, 0.26f * k), Soft(c.sec, 0.26f * k));
    RoundQuad(c, mn.x, mn.y, mx.x, mn.y + c.h * 0.25f, Soft(c.pri, 0.06f * k), Soft(c.pri, 0.06f * k), kClear, kClear);
    // Thin double gold border.
    dl->AddRect(ImVec2(mn.x + u, mn.y + u), ImVec2(mx.x - u, mx.y - u), Tint(gold, 0.85f), std::max(0.0f, c.r - u), 0, 1.5f * u);
    InnerBorder(c, 5.0f, Tint(gold, 0.38f), 1.0f);
    if (!Big(c, 130, 90)) return;
    const float in = 3.0f * u;
    Filigree(dl, ImVec2(mn.x + in, mn.y + in), 1, 1, u, gold, k);
    Filigree(dl, ImVec2(mx.x - in, mn.y + in), -1, 1, u, gold, k);
    Filigree(dl, ImVec2(mx.x - in, mx.y - in), -1, -1, u, gold, k);
    Filigree(dl, ImVec2(mn.x + in, mx.y - in), 1, -1, u, gold, k);
}

} // namespace

REFIX_STYLE_SET_BEGIN(kStylesBatch1)
    { "black-glass", "Black Glass", "Cristal negro", C(5, 5, 7, 238), C(17, 17, 21, 236), C(25, 25, 31, 246), C(255, 255, 255, 12), C(255, 255, 255, 26),
      C(9, 9, 12, 215), C(54, 54, 62), C(255, 255, 255, 36), C(238, 238, 242), C(152, 154, 164), C(102, 104, 114), C(245, 181, 61),
      C(122, 140, 164), 0, 0, 22, true, { BlackGlassBackdrop, BlackGlassPanel }, { 0.03f, 44, false, 0, false, 0.6f }, 4.2f },
    { "inferno", "Inferno", "Infierno", C(9, 3, 3, 238), C(21, 15, 15, 244), C(31, 22, 21, 250), C(255, 255, 255, 12), C(255, 120, 60, 30),
      C(10, 6, 6, 220), C(66, 44, 40), C(104, 40, 30), C(246, 234, 226), C(180, 154, 144), C(122, 98, 92), C(222, 40, 24),
      C(255, 140, 30), 0, 0, 5, true, { InfernoBackdrop, InfernoPanel }, { 0.03f, 40, false, 0 }, 5.3f },
    { "underworld", "Underworld", "Inframundo", C(8, 4, 16, 238), C(17, 11, 28, 244), C(27, 19, 42, 250), C(255, 255, 255, 13), C(214, 170, 255, 30),
      C(9, 5, 16, 220), C(66, 48, 98), C(150, 118, 54, 150), C(242, 234, 216), C(174, 160, 182), C(118, 104, 132), C(226, 180, 68),
      C(126, 76, 206), 0, 0, 10, true, { UnderworldBackdrop, UnderworldPanel }, { 0.03f, 40 }, 5.0f },
REFIX_STYLE_SET_END(kStylesBatch1)

} // namespace refix::overlay::ui
