// Steampunk, Space, Coffee, Brutalist and Aurora: styles built around a scene behind the panels.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "style_kit.h"

#include <algorithm>

namespace refix::overlay::ui {
namespace {

using namespace kit;

constexpr uint32_t C(int r, int g, int b, int a = 255) { return Rgba(r, g, b, a); }

// Darkens the four corners: keeps the scene from fighting the panels at the edges.
void Vignette(ImDrawList* dl, ImVec2 mn, ImVec2 mx, float alpha) {
    const float r = std::min(mx.x - mn.x, mx.y - mn.y) * 0.8f;
    const ImU32 col = Soft(kBlack, alpha);
    Glow(dl, mn, r, col);
    Glow(dl, mx, r, col);
    Glow(dl, ImVec2(mx.x, mn.y), r, col);
    Glow(dl, ImVec2(mn.x, mx.y), r, col);
}

// ---- Steampunk -------------------------------------------------------------------------------------------------

void Rivet(const Pn& c, ImVec2 at) {
    const float rr = 2.4f * c.u;
    c.dl->AddCircleFilled(at, rr + c.u, Soft(kBlack, 0.5f * c.k), 12);
    c.dl->AddCircleFilled(at, rr, Soft(c.pri, c.k), 12);
    c.dl->AddCircleFilled(ImVec2(at.x - rr * 0.3f, at.y - rr * 0.3f), rr * 0.4f, Soft(Lighten(c.pri, 0.6f), c.k), 8);
}

void SteamPanel(ImDrawList* dl, ImVec2 mn, ImVec2 mx, float r, const LookCtx& ctx) {
    const Pn c = MakePn(dl, mn, mx, r, ctx);
    const float t = 2.5f * c.u;
    dl->AddRect(ImVec2(mn.x + t * 0.5f, mn.y + t * 0.5f), ImVec2(mx.x - t * 0.5f, mx.y - t * 0.5f), Soft(Mix(c.sec, kBlack, 0.25f), c.k),
                std::max(0.0f, c.r - t * 0.5f), 0, t);
    // Lit from the top left: brass on those two edges, copper elsewhere.
    dl->AddLine(ImVec2(mn.x + c.r, mn.y + t * 0.5f), ImVec2(mx.x - c.r, mn.y + t * 0.5f), Soft(c.pri, c.k), t);
    dl->AddLine(ImVec2(mn.x + t * 0.5f, mn.y + c.r), ImVec2(mn.x + t * 0.5f, mx.y - c.r), Soft(c.pri, c.k), t);
    InnerBorder(c, 5.0f, Soft(kBlack, 0.35f * c.k));
    Sheen(c, 0.35f, 0.05f);
    if (!Big(c, 120, 80)) return;
    const float e = 9.0f * c.u;
    Rivet(c, ImVec2(mn.x + e, mn.y + e));
    Rivet(c, ImVec2(mx.x - e, mn.y + e));
    Rivet(c, ImVec2(mx.x - e, mx.y - e));
    Rivet(c, ImVec2(mn.x + e, mx.y - e));
}

// Gear outline with `teeth` teeth, hub and four spokes: 7 primitives.
void Gear(ImDrawList* dl, ImVec2 c, float radius, int teeth, float angle, ImU32 col, float px) {
    constexpr int kMaxPts = 4 * 16;
    ImVec2 pts[kMaxPts];
    const int n = std::min(teeth, 16) * 4;
    for (int i = 0; i < n; ++i) {
        const float a = angle + kTwoPi * i / n, rr = (i % 4 == 1 || i % 4 == 2) ? radius * 1.12f : radius;
        pts[i] = ImVec2(c.x + std::cos(a) * rr, c.y + std::sin(a) * rr);
    }
    dl->AddPolyline(pts, n, col, ImDrawFlags_Closed, px);
    dl->AddCircle(c, radius * 0.28f, col, 16, px);
    for (int i = 0; i < 4; ++i) {
        const float a = angle + kTwoPi * i / 4;
        dl->AddLine(ImVec2(c.x + std::cos(a) * radius * 0.28f, c.y + std::sin(a) * radius * 0.28f),
                    ImVec2(c.x + std::cos(a) * radius * 0.88f, c.y + std::sin(a) * radius * 0.88f), col, px);
    }
}

void SteamBackdrop(ImDrawList* dl, ImVec2 mn, ImVec2 mx, const LookCtx& ctx) {
    FillBase(dl, mn, mx, ctx);
    dl->PushClipRect(mn, mx, true);
    const float w = mx.x - mn.x, h = mx.y - mn.y, m = std::min(w, h), t = (float)ctx.time, u = ctx.scale, e = ctx.opacity;
    Glow(dl, ImVec2(mn.x + w * 0.5f, mx.y), m * 1.1f, Soft(ctx.primary, 0.18f * e));   // furnace light from below
    // Meshing gears: neighbours turn opposite ways at the speed their sizes demand.
    struct G { float x, y, r; int teeth; };
    const G gears[] = { { 0.08f, 0.14f, 0.30f, 14 }, { 0.30f, 0.02f, 0.16f, 8 }, { 0.93f, 0.86f, 0.34f, 16 }, { 0.70f, 1.02f, 0.18f, 9 }, { 0.5f, 0.5f, 0.42f, 16 } };
    for (int i = 0; i < 5; ++i) {
        const float r = m * gears[i].r, dir = i % 2 ? -1.0f : 1.0f;
        const float a = dir * t * 0.35f * (0.3f / gears[i].r) * 0.5f;
        Gear(dl, ImVec2(mn.x + w * gears[i].x, mn.y + h * gears[i].y), r, gears[i].teeth, a,
             Soft(i % 2 ? ctx.secondary : ctx.primary, (i == 4 ? 0.07f : 0.20f) * e), (i == 4 ? 3.0f : 2.0f) * u);
    }
    // Steam puffs rising and thinning out.
    for (int i = 0; i < 7; ++i) {
        const float ph = (float)std::fmod(t * (0.04f + 0.03f * Unit(51, i)) + Unit(51, i + 9), 1.0);
        const ImVec2 p(mn.x + w * (0.1f + 0.8f * Unit(51, i + 20)) + std::sin(t * 0.4f + i) * 24.0f * u, mx.y - h * ph);
        Glow(dl, p, m * (0.10f + 0.16f * ph), Soft(C(235, 220, 195), 0.10f * (1.0f - ph) * e));
    }
    Vignette(dl, mn, mx, 0.5f);
    dl->PopClipRect();
}

// ---- Space -----------------------------------------------------------------------------------------------------

void PanelStars(const Pn& c) {
    const int n = Count(c.mn, c.mx, 80.0f * c.u, 4, 20);
    const float inset = std::max(c.r * 0.6f, 5.0f * c.u);
    const float w = std::max(1.0f, c.w - inset * 2), h = std::max(1.0f, c.h - inset * 2);
    for (int i = 0; i < n; ++i) {
        const uint32_t b = (uint32_t)i * 9;
        const float drift = (1.5f + Unit(c.seed, b + 2) * 2.5f) * c.u * (float)c.t;
        const float x = c.mn.x + inset + Unit(c.seed, b) * w;
        const float y = c.mn.y + inset + std::fmod(Unit(c.seed, b + 1) * h + drift, h);
        const float size = (0.6f + Unit(c.seed, b + 3) * 1.1f) * c.u;
        const float twinkle = 0.55f + 0.45f * std::sin((float)c.t * (0.5f + Unit(c.seed, b + 5) * 1.5f) + Unit(c.seed, b + 6) * kTwoPi);
        const ImU32 col = Soft(Unit(c.seed, b + 7) < 0.25f ? c.sec : kWhite, (0.3f + Unit(c.seed, b + 4) * 0.5f) * twinkle * c.k);
        c.dl->AddRectFilled(ImVec2(x, y), ImVec2(x + size, y + size), col);
    }
}

void SpacePanel(ImDrawList* dl, ImVec2 mn, ImVec2 mx, float r, const LookCtx& ctx) {
    const Pn c = MakePn(dl, mn, mx, r, ctx);
    dl->AddRect(mn, mx, c.border, c.r, 0, c.u);
    if (ctx.element) {
        // The lighting lives on the elements only: one diagonal gradient over the whole rounded element, so it ends at
        // the element's own edge and never in a hard cut inside it.
        RoundQuad(c, mn.x, mn.y, mx.x, mx.y, Clear(c.sec), Soft(c.pri, 0.05f * c.k), Soft(c.sec, 0.13f * c.k), Clear(c.sec), c.u);
    }
    PushInsetClip(c, c.u * 2);
    PanelStars(c);
    dl->PopClipRect();
}

void SpaceBackdrop(ImDrawList* dl, ImVec2 mn, ImVec2 mx, const LookCtx& ctx) {
    FillBase(dl, mn, mx, ctx);
    dl->PushClipRect(mn, mx, true);
    const float w = mx.x - mn.x, h = mx.y - mn.y, m = std::min(w, h), t = (float)ctx.time, u = ctx.scale, e = ctx.opacity;
    Glow(dl, ImVec2(mn.x + w * 0.2f, mn.y + h * 0.3f), m * 0.9f, Soft(ctx.secondary, 0.20f * e));   // nebulae
    Glow(dl, ImVec2(mn.x + w * 0.8f, mn.y + h * 0.65f), m * 0.8f, Soft(ctx.primary, 0.18f * e));
    Glow(dl, ImVec2(mn.x + w * 0.55f, mn.y + h * 0.1f), m * 0.5f, Soft(Mix(ctx.primary, ctx.secondary, 0.5f), 0.12f * e));
    // Stars in three depths: nearer ones drift faster and sparkle.
    const int n = Count(mn, mx, 26.0f * u, 16, 160);
    for (int i = 0; i < n; ++i) {
        const float depth = 0.3f + 0.7f * Unit(61, i * 4 + 2);
        const float x = mn.x + std::fmod(Unit(61, i * 4) * w + t * 5.0f * u * depth, w);
        const float y = mn.y + Unit(61, i * 4 + 1) * h;
        const float tw = 0.5f + 0.5f * std::sin(t * (0.6f + 1.6f * depth) + Unit(61, i * 4 + 3) * kTwoPi);
        const ImU32 col = Soft(Unit(61, i * 4 + 3) < 0.2f ? ctx.secondary : kWhite, (0.25f + 0.6f * depth) * tw * e);
        if (depth > 0.92f) Sparkle(dl, ImVec2(x, y), 4.0f * u, col, u);
        else dl->AddRectFilled(ImVec2(x, y), ImVec2(x + depth * 2.2f * u, y + depth * 2.2f * u), col);
    }
    // A planet with an atmosphere rim, and a shooting star every few seconds.
    const ImVec2 pc(mn.x + w * 0.9f, mx.y + m * 0.05f);
    const float pr = m * 0.36f;
    dl->AddCircleFilled(pc, pr, Soft(Mix(ctx.primary, kBlack, 0.7f), 0.95f * e), 48);
    dl->AddCircle(pc, pr, Soft(ctx.primary, 0.6f * e), 48, 2.0f * u);
    Glow(dl, ImVec2(pc.x - pr * 0.5f, pc.y - pr * 0.6f), pr * 0.9f, Soft(ctx.primary, 0.18f * e));
    const float cyc = (float)std::fmod(t, 7.0), k = cyc / 0.9f;
    if (k < 1.0f) {
        const int slot = (int)(t / 7.0);
        const ImVec2 a(mn.x + w * (0.15f + 0.6f * Unit(62, slot)) + k * w * 0.2f, mn.y + h * (0.05f + 0.3f * Unit(62, slot + 1)) + k * h * 0.2f);
        dl->AddLine(ImVec2(a.x - w * 0.06f, a.y - h * 0.06f), a, Soft(kWhite, 0.8f * (1.0f - k) * e), 1.5f * u);
    }
    dl->PopClipRect();
}

// ---- Coffee ----------------------------------------------------------------------------------------------------

void SoftPanel(ImDrawList* dl, ImVec2 mn, ImVec2 mx, float r, const LookCtx& ctx) {
    const Pn c = MakePn(dl, mn, mx, r, ctx);
    dl->AddRect(mn, mx, c.border, c.r, 0, c.u);
    Sheen(c, 0.4f, 0.05f);
    InnerBorder(c, 3.0f, Soft(c.sec, 0.12f * c.k));
    Rim(c, 0.18f, 1.0f);
}

void CoffeeBackdrop(ImDrawList* dl, ImVec2 mn, ImVec2 mx, const LookCtx& ctx) {
    FillBase(dl, mn, mx, ctx);
    dl->PushClipRect(mn, mx, true);
    const float w = mx.x - mn.x, h = mx.y - mn.y, m = std::min(w, h), t = (float)ctx.time, u = ctx.scale, e = ctx.opacity;
    Glow(dl, ImVec2(mn.x + w * 0.5f, mn.y + h * 1.05f), m * 1.2f, Soft(ctx.primary, 0.22f * e));   // lamp glow from below
    // Bokeh: warm discs drifting up and swaying.
    const int n = Count(mn, mx, 150.0f * u, 6, 20);
    for (int i = 0; i < n; ++i) {
        const float ph = (float)std::fmod(t * (0.012f + 0.02f * Unit(71, i * 3)) + Unit(71, i * 3 + 1), 1.0);
        const ImVec2 p(mn.x + w * Unit(71, i * 3 + 2) + std::sin(t * 0.3f + i) * 18.0f * u, mx.y + 40.0f * u - (h + 80.0f * u) * ph);
        const float r = m * (0.04f + 0.07f * Unit(71, i * 3 + 2)), fade = std::sin(ph * 3.1416f);
        Glow(dl, p, r, Soft(i % 2 ? ctx.secondary : ctx.primary, 0.20f * fade * e));
        dl->AddCircle(p, r * 0.55f, Soft(ctx.secondary, 0.10f * fade * e), 20, u);
    }
    // Steam wisps curling up from the lower third.
    constexpr int kPts = 18;
    for (int k = 0; k < 4; ++k) {
        ImVec2 pts[kPts];
        const float x0 = mn.x + w * (0.25f + 0.17f * k);
        for (int i = 0; i < kPts; ++i) {
            const float f = (float)i / (kPts - 1);
            pts[i] = ImVec2(x0 + std::sin(f * 6.0f + t * 0.8f + k * 1.7f) * (12.0f + 26.0f * f) * u, mx.y - h * 0.08f - f * h * 0.5f);
        }
        dl->AddPolyline(pts, kPts, Soft(C(255, 235, 210), 0.07f * e), 0, (3.0f + k) * u);
    }
    Vignette(dl, mn, mx, 0.4f);
    dl->PopClipRect();
}

// ---- Brutalist -------------------------------------------------------------------------------------------------

void BrutalPanel(ImDrawList* dl, ImVec2 mn, ImVec2 mx, float, const LookCtx& ctx) {
    const Pn c = MakePn(dl, mn, mx, 0, ctx);
    const float t = 3.0f * c.u;
    dl->AddRect(ImVec2(mn.x + t * 0.5f, mn.y + t * 0.5f), ImVec2(mx.x - t * 0.5f, mx.y - t * 0.5f), kBlack, 0, 0, t);
    if (c.h >= 60.0f * c.u) dl->AddRectFilled(ImVec2(mn.x + t, mn.y + t), ImVec2(mx.x - t, mn.y + t + 5.0f * c.u), c.pri);
}

void BrutalBackdrop(ImDrawList* dl, ImVec2 mn, ImVec2 mx, const LookCtx& ctx) {
    FillBase(dl, mn, mx, ctx);
    dl->PushClipRect(mn, mx, true);
    const float w = mx.x - mn.x, h = mx.y - mn.y, u = ctx.scale, e = ctx.opacity;
    // Raw diagonal stripes, then heavy offset blocks like cut paper.
    const float step = std::max(90.0f * u, w / 30.0f), lean = h * 0.6f, off = std::fmod((float)ctx.time * 8.0f * u, step);
    for (float x = mn.x - lean - step + off; x < mx.x; x += step)
        dl->AddQuadFilled(ImVec2(x, mx.y), ImVec2(x + step * 0.28f, mx.y), ImVec2(x + step * 0.28f + lean, mn.y), ImVec2(x + lean, mn.y), Soft(ctx.primary, 0.16f * e));
    const float bw = std::min(w, h) * 0.3f;
    const ImVec2 a(mn.x + w * 0.04f, mn.y + h * 0.72f), b(mx.x - w * 0.18f, mn.y + h * 0.06f);
    dl->AddRectFilled(ImVec2(a.x + 10 * u, a.y + 10 * u), ImVec2(a.x + bw + 10 * u, a.y + bw * 0.5f + 10 * u), kBlack);
    dl->AddRectFilled(a, ImVec2(a.x + bw, a.y + bw * 0.5f), Soft(ctx.secondary, 0.9f * e));
    dl->AddRect(a, ImVec2(a.x + bw, a.y + bw * 0.5f), kBlack, 0, 0, 4.0f * u);
    dl->AddRectFilled(ImVec2(b.x + 10 * u, b.y + 10 * u), ImVec2(b.x + bw * 0.6f + 10 * u, b.y + bw * 0.6f + 10 * u), kBlack);
    dl->AddRectFilled(b, ImVec2(b.x + bw * 0.6f, b.y + bw * 0.6f), Soft(C(255, 222, 89), 0.95f * e));
    dl->AddRect(b, ImVec2(b.x + bw * 0.6f, b.y + bw * 0.6f), kBlack, 0, 0, 4.0f * u);
    dl->PopClipRect();
}

// ---- Aurora ----------------------------------------------------------------------------------------------------

// Elements of an Aurora card do not move and are translucent (PanelMetrics::elementAlpha): the card's own curtains show
// through them.
void AuroraElement(ImDrawList* dl, ImVec2 mn, ImVec2 mx, float r, const LookCtx& ctx) {
    const Pn c = MakePn(dl, mn, mx, r, ctx);
    dl->AddRect(mn, mx, Soft(Mix(c.border, c.pri, 0.25f), c.k), c.r, 0, c.u);
}

// Curtains of light hanging from one edge of the card. Which edge, how many, how fast and how wavy come from the card's
// seed, so every card has its own pattern.
void AuroraPanel(ImDrawList* dl, ImVec2 mn, ImVec2 mx, float r, const LookCtx& ctx) {
    const Pn c = MakePn(dl, mn, mx, r, ctx);
    dl->AddRect(mn, mx, c.border, c.r, 0, c.u);
    constexpr int kSegs = 8;
    const uint32_t seed = Hash(c.seed);
    const int edge = (int)(seed & 3);   // 0 top, 1 bottom, 2 left, 3 right
    const float speed = 0.22f + 0.30f * Unit(seed, 1), wavy = 0.7f + 1.1f * Unit(seed, 2), phase = Unit(seed, 3) * kTwoPi;
    const int layers = 2 + (int)(Unit(seed, 4) * 2.0f);   // 2 or 3
    const bool side = edge >= 2;
    const float along0 = side ? mn.y : mn.x, span = side ? c.h : c.w, across = side ? c.w : c.h;
    for (int layer = 0; layer < layers; ++layer) {
        ImU32 col[kSegs + 1];
        for (int j = 0; j <= kSegs; ++j) {
            const float m = 0.5f + 0.5f * std::sin((float)c.t * speed + j * 0.9f * wavy + layer * 2.1f + phase);
            const float a = (0.19f - 0.04f * layer) * (0.65f + 0.35f * std::sin((float)c.t * (speed + 0.15f) + j * 1.7f * wavy + layer + phase)) * c.k;
            col[j] = Soft(Mix(c.pri, c.sec, layer % 2 ? 1.0f - m : m), a);
        }
        const float depth = across * (0.60f - 0.14f * layer) * (0.9f + 0.1f * std::sin((float)c.t * 0.4f + layer + phase));
        for (int j = 0; j < kSegs; ++j) {
            const float a0 = along0 + span * j / kSegs, a1 = along0 + span * (j + 1) / kSegs;
            const ImU32 n0 = Clear(col[j]), n1 = Clear(col[j + 1]);
            switch (edge) {
            case 0: RoundQuad(c, a0, mn.y, a1, mn.y + depth, col[j], col[j + 1], n1, n0); break;
            case 1: RoundQuad(c, a0, mx.y - depth, a1, mx.y, n0, n1, col[j + 1], col[j]); break;
            case 2: RoundQuad(c, mn.x, a0, mn.x + depth, a1, col[j], n0, n1, col[j + 1]); break;
            default: RoundQuad(c, mx.x - depth, a0, mx.x, a1, n0, col[j], col[j + 1], n1); break;
            }
        }
    }
    Rim(c, 0.25f, 1.0f);
}

void AuroraBackdrop(ImDrawList* dl, ImVec2 mn, ImVec2 mx, const LookCtx& ctx) {
    FillBase(dl, mn, mx, ctx);
    dl->PushClipRect(mn, mx, true);
    const float w = mx.x - mn.x, h = mx.y - mn.y, t = (float)ctx.time, u = ctx.scale, e = ctx.opacity;
    const int stars = Count(mn, mx, 40.0f * u, 10, 70);
    for (int i = 0; i < stars; ++i) {
        const float tw = 0.4f + 0.6f * Wave(t, 0.8f + Unit(81, i * 3 + 2), Unit(81, i * 3 + 1) * kTwoPi);
        const ImVec2 p(mn.x + Unit(81, i * 3) * w, mn.y + Unit(81, i * 3 + 1) * h * 0.7f);
        dl->AddRectFilled(p, ImVec2(p.x + 1.6f * u, p.y + 1.6f * u), Soft(kWhite, 0.6f * tw * e));
    }
    // Three curtains: ribbons whose vertical extent hangs from a swaying crest; colours drift between pri and sec.
    constexpr int kN = 32;
    ImVec2 pts[kN + 1];
    float half[kN + 1];
    ImU32 col[kN + 1];
    for (int layer = 0; layer < 3; ++layer) {
        for (int i = 0; i <= kN; ++i) {
            const float x = (float)i / kN;
            const float crest = 0.22f + 0.09f * layer + 0.09f * std::sin(x * (4.0f + layer) + t * (0.22f + 0.06f * layer) + layer * 1.9f) +
                                0.04f * std::sin(x * 13.0f - t * 0.5f);
            pts[i] = ImVec2(mn.x + w * x, mn.y + h * crest);
            half[i] = h * (0.20f + 0.10f * std::sin(x * 6.0f + t * 0.4f + layer * 2.3f));
            col[i] = Soft(Mix(ctx.primary, ctx.secondary, Wave(t, 0.25f, x * 3.0f + layer * 1.3f)),
                          (0.30f - 0.05f * layer) * (0.7f + 0.3f * std::sin(t * 0.6f + x * 8.0f + layer)) * e);
        }
        Band(dl, pts, half, col, kN);
    }
    Glow(dl, ImVec2(mn.x + w * 0.5f, mx.y + h * 0.1f), h * 0.9f, Soft(ctx.primary, 0.14f * e));
    dl->PopClipRect();
}

} // namespace

REFIX_STYLE_SET_BEGIN(kStylesScene)
    { "steampunk", "Steampunk", "Steampunk", C(14, 9, 5, 235), C(46, 34, 24, 246), C(58, 43, 30), C(70, 52, 36), C(88, 66, 44), C(28, 20, 14),
      C(96, 72, 48), C(176, 128, 58, 150), C(246, 232, 206), C(200, 174, 134), C(148, 126, 94), C(214, 160, 70), C(184, 104, 62), 0, 0, 8, true,
      { SteamBackdrop, SteamPanel }, { 0.05f, 22 } },
    { "space", "Space", "Espacio", C(2, 4, 14, 238), C(8, 12, 32, 244), C(14, 19, 46), C(20, 27, 60), C(30, 39, 82), C(4, 7, 20), C(40, 50, 96),
      C(150, 180, 255, 40), C(230, 236, 255), C(150, 162, 200), C(98, 110, 150), C(110, 160, 255), C(190, 140, 255), 0, 0, 14, true,
      { SpaceBackdrop, SpacePanel, nullptr, SpacePanel } },
    { "coffee", "Coffee", "Caf\xC3\xA9", C(16, 10, 6, 235), C(44, 30, 22, 246), C(56, 39, 28), C(68, 48, 35), C(86, 62, 45), C(28, 19, 14),
      C(96, 70, 52), C(255, 230, 200, 36), C(246, 234, 214), C(198, 172, 142), C(146, 124, 100), C(212, 148, 82), C(238, 200, 150), 0, 0, 20, true,
      { CoffeeBackdrop, SoftPanel } },
    { "brutalist", "Brutalist", "Brutalista", C(14, 14, 14, 232), C(255, 248, 224), C(255, 255, 255), C(255, 222, 89), C(255, 196, 52),
      C(255, 255, 255), C(255, 222, 89), C(10, 10, 10), C(10, 10, 10), C(52, 48, 40), C(86, 80, 66), C(255, 82, 48), C(46, 112, 255), 0, 0, 0,
      false, { BrutalBackdrop, BrutalPanel }, { 0, 0, true, 0, false, 1.0f } },
    { "aurora", "Aurora", "Aurora", C(4, 10, 16, 236), C(10, 20, 32, 244), C(16, 29, 44), C(22, 38, 58), C(32, 54, 80), C(6, 13, 22), C(44, 66, 96),
      C(160, 255, 220, 40), C(232, 246, 248), C(150, 178, 186), C(98, 124, 134), C(70, 230, 170), C(150, 110, 255), 0, 0, 16, true,
      { AuroraBackdrop, AuroraPanel, nullptr, AuroraElement }, { 0, 22, false, 0, false, -1, 0.42f }, 5.0f },
REFIX_STYLE_SET_END(kStylesScene)

} // namespace refix::overlay::ui
