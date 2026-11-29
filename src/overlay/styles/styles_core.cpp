// Classic (the original look of the overlay), Glass, Liquid Glass and Liquid Glitter.
// Glass family: frosted panels over a backdrop of slow light; the liquid ones flow, Glitter adds sparkles.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "style_kit.h"

#include <algorithm>

namespace refix::overlay::ui {
namespace {

using namespace kit;

constexpr uint32_t C(int r, int g, int b, int a = 255) { return Rgba(r, g, b, a); }

// ---- Panel decor -----------------------------------------------------------------------------------------------

void ClassicPanel(ImDrawList* dl, ImVec2 mn, ImVec2 mx, float r, const LookCtx& ctx) {
    dl->AddRect(mn, mx, ctx.pal->border, r, 0, 1.0f);
    if (ctx.card) dl->AddLine(ImVec2(mn.x + r, mn.y + 0.5f), ImVec2(mx.x - r, mn.y + 0.5f), IM_COL32(255, 255, 255, 18));
}

void GlassPanel(ImDrawList* dl, ImVec2 mn, ImVec2 mx, float r, const LookCtx& ctx) {
    const Pn c = MakePn(dl, mn, mx, r, ctx);
    dl->AddRect(mn, mx, c.border, c.r, 0, c.u);
    Sheen(c, 0.5f, 0.10f);
    BottomShade(c, kBlack, 0.12f);
    InnerBorder(c, 2.0f, Soft(kWhite, 0.07f * c.k));
    Rim(c, 0.6f, 1.5f);
}

void PanelGlitter(const Pn& c) {
    const int n = Count(c.mn, c.mx, 80.0f * c.u, 3, 7);
    const float inset = std::max(c.r * 0.7f, 8.0f * c.u);
    for (int i = 0; i < n; ++i) {
        const float x = c.mn.x + inset + Unit(c.seed, i * 5) * std::max(1.0f, c.w - inset * 2);
        const float y = c.mn.y + inset + Unit(c.seed, i * 5 + 1) * std::max(1.0f, c.h - inset * 2);
        const float speed = 0.7f + Unit(c.seed, i * 5 + 2) * 1.3f, phase = Unit(c.seed, i * 5 + 3) * kTwoPi;
        const float s = std::sin((float)c.t * speed + phase);
        const float twinkle = s > 0 ? std::pow(s, 5.0f) : 0.0f;
        if (twinkle < 0.05f) continue;
        const float size = (2.0f + Unit(c.seed, i * 5 + 4) * 3.0f) * c.u * (0.5f + 0.5f * twinkle);
        Sparkle(c.dl, ImVec2(x, y), size, Soft(i % 3 == 0 ? c.sec : kWhite, 0.9f * twinkle * c.k), c.u);
    }
}

void LiquidPanelBase(ImDrawList* dl, ImVec2 mn, ImVec2 mx, float r, const LookCtx& ctx, bool glitter) {
    const Pn c = MakePn(dl, mn, mx, r, ctx);
    dl->AddRect(mn, mx, c.border, c.r, 0, c.u * 1.5f);
    Sheen(c, 0.55f, 0.15f);
    BottomShade(c, c.sec, 0.14f);
    InnerBorder(c, 3.0f, Soft(kWhite, 0.16f * c.k), 1.5f);
    // Two soft blobs of light drifting with organic motion (no sweeping band): a pale one and one in the player's colour.
    LightBlob(c, kWhite, 0.16f, 11);
    LightBlob(c, glitter ? Mix(c.pri, kWhite, 0.4f) : c.sec, 0.12f, 29);
    if (glitter) {
        PushInsetClip(c);
        PanelGlitter(c);
        dl->PopClipRect();
    }
    Rim(c, 0.9f, 2.2f);
}

void LiquidPanel(ImDrawList* dl, ImVec2 mn, ImVec2 mx, float r, const LookCtx& ctx) {
    LiquidPanelBase(dl, mn, mx, r, ctx, false);
    // Apple-like thick bright rim: a second light line hugging the left edge and a bright lower lip.
    const Pn c = MakePn(dl, mn, mx, r, ctx);
    if (c.r <= 0) return;
    dl->AddRectFilledMultiColor(ImVec2(mn.x + c.u, mn.y + c.r), ImVec2(mn.x + 4.0f * c.u, mx.y - c.r), Soft(kWhite, 0.16f * c.k), kClear, kClear, Soft(kWhite, 0.16f * c.k));
    dl->AddLine(ImVec2(mn.x + c.r, mx.y - c.u * 1.5f), ImVec2(mx.x - c.r, mx.y - c.u * 1.5f), Soft(kWhite, 0.2f * c.k), 1.5f * c.u);
}

void GlitterPanel(ImDrawList* dl, ImVec2 mn, ImVec2 mx, float r, const LookCtx& ctx) {
    LiquidPanelBase(dl, mn, mx, r, ctx, true);
    const Pn c = MakePn(dl, mn, mx, r, ctx);
    if (c.r <= 0) return;
    // Faint iridescent edge along the bottom and the top rim.
    const ImU32 g = C(255, 210, 110);
    const float x0 = mn.x + c.r, x1 = mx.x - c.r, xm = (x0 + x1) * 0.5f, y = mx.y - c.u * 1.2f;
    dl->AddRectFilledMultiColor(ImVec2(x0, y), ImVec2(xm, y + c.u), Soft(c.pri, 0.f), Soft(g, 0.55f * c.k), Soft(g, 0.55f * c.k), Soft(c.pri, 0.f));
    dl->AddRectFilledMultiColor(ImVec2(xm, y), ImVec2(x1, y + c.u), Soft(g, 0.55f * c.k), Soft(c.sec, 0.f), Soft(c.sec, 0.f), Soft(g, 0.55f * c.k));
}

// ---- Backdrops -------------------------------------------------------------------------------------------------

// pri -> sec -> third -> pri as p goes 0..1 (wraps): the iridescent sweep of the liquid styles.
ImU32 Iri(ImU32 a, ImU32 b, ImU32 c, float p) {
    p = p - std::floor(p);
    const float s = p * 3.0f;
    if (s < 1.0f) return Mix(a, b, s);
    if (s < 2.0f) return Mix(b, c, s - 1.0f);
    return Mix(c, a, s - 2.0f);
}

// Drifting colour pools: the body of every liquid backdrop. Positions are Lissajous curves of time.
void Pools(ImDrawList* dl, ImVec2 mn, ImVec2 mx, const LookCtx& ctx, int n, float alpha, ImU32 third) {
    const float w = mx.x - mn.x, h = mx.y - mn.y, m = std::min(w, h), t = (float)ctx.time;
    for (int i = 0; i < n; ++i) {
        const float sx = 0.05f + Unit(7, i * 4) * 0.08f, sy = 0.04f + Unit(7, i * 4 + 1) * 0.08f, ph = Unit(7, i * 4 + 2) * kTwoPi;
        const ImVec2 c(mn.x + w * (0.5f + 0.46f * std::sin(t * sx * kTwoPi + ph)), mn.y + h * (0.5f + 0.46f * std::sin(t * sy * kTwoPi + ph * 1.7f)));
        const float r = m * (0.42f + 0.28f * Unit(7, i * 4 + 3));
        Glow(dl, c, r, Soft(Iri(ctx.primary, ctx.secondary, third, (float)i / n + t * 0.02f), alpha * ctx.opacity));
    }
}

// Two flowing ribbons with a specular line along their crest.
void Ribbons(ImDrawList* dl, ImVec2 mn, ImVec2 mx, const LookCtx& ctx, ImU32 third, float alpha) {
    constexpr int kN = 28;
    const float w = mx.x - mn.x, h = mx.y - mn.y, t = (float)ctx.time;
    ImVec2 pts[kN + 1];
    float half[kN + 1];
    ImU32 col[kN + 1];
    for (int layer = 0; layer < 2; ++layer) {
        for (int i = 0; i <= kN; ++i) {
            const float u = (float)i / kN;
            const float y = (layer ? 0.68f : 0.32f) + 0.10f * std::sin(u * 5.0f + t * (0.30f + layer * 0.12f) + layer * 2.0f) +
                            0.05f * std::sin(u * 11.0f - t * 0.45f + layer);
            pts[i] = ImVec2(mn.x + w * u, mn.y + h * y);
            half[i] = h * (0.10f + 0.04f * std::sin(u * 7.0f + t * 0.5f + layer * 3.0f));
            col[i] = Soft(Iri(ctx.primary, ctx.secondary, third, u * 0.8f + t * 0.03f + layer * 0.4f), alpha * ctx.opacity);
        }
        Band(dl, pts, half, col, kN);
        dl->AddPolyline(pts, kN + 1, Soft(kWhite, 0.16f * ctx.opacity), 0, 1.5f * ctx.scale);
    }
}

void LiquidGlassBackdrop(ImDrawList* dl, ImVec2 mn, ImVec2 mx, const LookCtx& ctx) {
    FillBase(dl, mn, mx, ctx);
    dl->PushClipRect(mn, mx, true);
    const ImU32 third = Mix(ctx.primary, kWhite, 0.45f);
    Pools(dl, mn, mx, ctx, 5, 0.34f, third);
    Ribbons(dl, mn, mx, ctx, third, 0.26f);
    dl->PopClipRect();
}

// Plain Glass: big faint out-of-focus discs drifting over two soft pools of light.
void GlassBackdrop(ImDrawList* dl, ImVec2 mn, ImVec2 mx, const LookCtx& ctx) {
    FillBase(dl, mn, mx, ctx);
    dl->PushClipRect(mn, mx, true);
    const float w = mx.x - mn.x, h = mx.y - mn.y, m = std::min(w, h), t = (float)ctx.time, o = ctx.opacity;
    Glow(dl, ImVec2(mn.x + w * (0.22f + 0.05f * std::sin(t * 0.21f)), mn.y + h * (0.25f + 0.05f * std::sin(t * 0.17f))), m * 0.7f, Soft(ctx.primary, 0.26f * o));
    Glow(dl, ImVec2(mn.x + w * (0.8f + 0.05f * std::sin(t * 0.19f + 1)), mn.y + h * (0.78f + 0.05f * std::sin(t * 0.23f))), m * 0.8f, Soft(ctx.secondary, 0.22f * o));
    for (int i = 0; i < 9; ++i) {
        const float sx = 0.02f + 0.03f * Unit(5, i * 5), ph = Unit(5, i * 5 + 1) * kTwoPi;
        const ImVec2 c(mn.x + w * (0.5f + 0.5f * std::sin(t * sx + ph)), mn.y + h * (0.5f + 0.5f * std::sin(t * sx * 0.8f + ph * 2.1f)));
        const float r = m * (0.06f + 0.14f * Unit(5, i * 5 + 2));
        const ImU32 col = Mix(ctx.primary, ctx.secondary, Unit(5, i * 5 + 3));
        const float a = (0.07f + 0.08f * Unit(5, i * 5 + 4)) * o;
        dl->AddCircleFilled(c, r, Soft(col, a), 20);
        dl->AddCircle(c, r, Soft(Mix(col, kWhite, 0.5f), a * 1.5f), 20, ctx.scale);
    }
    dl->PopClipRect();
}

// Holographic liquid metal: layered iridescent ribbons flowing over deep violet, with drifting twinkling glitter.
void LiquidGlitterBackdrop(ImDrawList* dl, ImVec2 mn, ImVec2 mx, const LookCtx& ctx) {
    FillBase(dl, mn, mx, ctx);
    dl->PushClipRect(mn, mx, true);
    const float w = mx.x - mn.x, h = mx.y - mn.y, t = (float)ctx.time, u = ctx.scale, o = ctx.opacity;
    const ImU32 violet = Mix(C(120, 70, 255), ctx.secondary, 0.2f), magenta = Mix(C(255, 60, 200), ctx.primary, 0.5f);
    const ImU32 gold = C(255, 200, 90), cyan = Mix(C(70, 220, 255), ctx.secondary, 0.5f);
    // Soft colour pools underneath.
    Glow(dl, ImVec2(mn.x + w * (0.25f + 0.1f * std::sin(t * 0.11f)), mn.y + h * 0.3f), h * 0.9f, Soft(violet, 0.30f * o));
    Glow(dl, ImVec2(mn.x + w * (0.75f + 0.1f * std::sin(t * 0.09f + 1)), mn.y + h * 0.7f), h * 0.9f, Soft(magenta, 0.24f * o));
    constexpr int kN = 24, kLayers = 6;
    ImVec2 pts[kN + 1];
    float half[kN + 1];
    ImU32 col[kN + 1];
    for (int layer = 0; layer < kLayers; ++layer) {
        const float lf = (float)layer / (kLayers - 1), sp = 0.16f + 0.05f * layer, dir = layer % 2 ? -1.0f : 1.0f;
        for (int i = 0; i <= kN; ++i) {
            const float x = (float)i / kN;
            const float y = 0.12f + 0.76f * lf + 0.11f * std::sin(x * (3.0f + layer * 0.7f) + t * sp * dir + layer * 1.9f) +
                            0.05f * std::sin(x * 8.0f - t * 0.35f * dir + layer * 0.8f);
            pts[i] = ImVec2(mn.x + w * x, mn.y + h * y);
            half[i] = h * (0.13f + 0.05f * std::sin(x * 5.0f + t * 0.3f + layer * 2.3f));
            const float p = x * 0.9f + t * 0.03f * dir + lf;
            const float q = p - std::floor(p), s = q * 4.0f;
            const ImU32 c = s < 1 ? Mix(violet, magenta, s) : s < 2 ? Mix(magenta, gold, s - 1) : s < 3 ? Mix(gold, cyan, s - 2) : Mix(cyan, violet, s - 3);
            col[i] = Soft(c, 0.34f * o);
        }
        Band(dl, pts, half, col, kN);
        // Thin specular crest on every other ribbon.
        if (layer % 2 == 0) dl->AddPolyline(pts, kN + 1, Soft(kWhite, 0.10f * o), 0, 1.2f * u);
    }
    // Glitter: drifts with the flow and twinkles; one in four is a full sparkle.
    const int n = Count(mn, mx, 48.0f * u, 20, 80);
    for (int i = 0; i < n; ++i) {
        const float s = std::sin(t * (0.7f + Unit(11, i * 6 + 2) * 1.8f) + Unit(11, i * 6 + 3) * kTwoPi);
        const float tw = s > 0 ? s * s * s * s : 0.0f;
        if (tw < 0.05f) continue;
        const ImVec2 p(mn.x + std::fmod(Unit(11, i * 6) * w + t * (4.0f + 8.0f * Unit(11, i * 6 + 5)) * u + w, w),
                       mn.y + Unit(11, i * 6 + 1) * h + std::sin(t * 0.3f + (float)i) * 10.0f * u);
        const float hue = Unit(11, i * 6 + 4);
        const ImU32 base = hue < 0.33f ? gold : hue < 0.66f ? cyan : magenta;
        const ImU32 c = Soft(i % 2 ? kWhite : Mix(base, kWhite, 0.4f), 0.95f * tw * o);
        if (i % 4 == 0) {
            Glow(dl, p, 9.0f * u * tw, Soft(base, 0.25f * tw * o));
            Sparkle(dl, p, (3.5f + 6.0f * hue) * u * (0.4f + 0.6f * tw), c, u);
        } else {
            dl->AddRectFilled(p, ImVec2(p.x + 1.8f * u, p.y + 1.8f * u), c);
        }
    }
    dl->PopClipRect();
}

} // namespace

REFIX_STYLE_SET_BEGIN(kStylesCore)
    { "classic", "Classic", "Cl\xC3\xA1sico", C(6, 9, 14, 235), C(18, 22, 29, 242), C(26, 31, 40), C(28, 34, 44), C(36, 43, 55), C(10, 13, 18),
      C(48, 56, 70), C(255, 255, 255, 22), C(232, 237, 244), C(140, 150, 165), C(90, 100, 114), C(43, 212, 164), C(90, 169, 255),
      C(72, 227, 182), C(6, 37, 28), 14, false, { nullptr, ClassicPanel }, { 0, 22, false, 0, true } },
    { "glass", "Glass", "Cristal", C(8, 12, 22, 225), C(30, 42, 64, 238), C(38, 52, 78, 248), C(255, 255, 255, 22), C(255, 255, 255, 42),
      C(10, 16, 28, 200), C(74, 92, 124), C(255, 255, 255, 60), C(240, 245, 252), C(172, 184, 202), C(122, 134, 152), C(120, 190, 255),
      C(190, 160, 255), 0, 0, 18, true, { GlassBackdrop, GlassPanel }, { 0.08f, 32, false, 0, false, 0.58f } },
    { "liquid-glass", "Liquid Glass", "Cristal l\xC3\xADquido", C(8, 8, 22, 225), C(44, 46, 86, 238), C(54, 56, 100, 248), C(255, 255, 255, 26),
      C(255, 255, 255, 46), C(18, 18, 44, 210), C(88, 90, 144), C(255, 255, 255, 80), C(247, 247, 255), C(192, 194, 228),
      C(138, 140, 180), C(64, 156, 255), C(200, 150, 255), 0, 0, 26, true, { LiquidGlassBackdrop, LiquidPanel }, { 0.08f, 32, false, 0, false, 0.58f } },
    { "liquid-glitter", "Liquid Glitter", "Brillo l\xC3\xADquido", C(14, 8, 24, 225), C(54, 40, 90, 238), C(64, 48, 104, 248), C(255, 255, 255, 26),
      C(255, 255, 255, 46), C(26, 16, 46, 210), C(100, 80, 150), C(255, 255, 255, 84), C(252, 246, 255), C(206, 190, 232),
      C(150, 132, 184), C(255, 150, 220), C(150, 220, 255), 0, 0, 26, true, { LiquidGlitterBackdrop, GlitterPanel }, { 0.08f, 32, false, 0, false, 0.58f }, 6.2f },
REFIX_STYLE_SET_END(kStylesCore)

} // namespace refix::overlay::ui
