// Matrix, Pixel 8-bit, Blueprint, Gold Luxury, Lava Lamp, Tactical HUD, Comic, Storm, Stained Glass and Desert.
// Every hook is a pure function of (rect, LookCtx); particles come from hashes of their index.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "style_kit.h"
#include "../../imgui/imgui_internal.h"

#include <algorithm>
#include <cstdio>

namespace refix::overlay::ui {
namespace {

using namespace kit;

constexpr uint32_t C(int r, int g, int b, int a = 255) { return Rgba(r, g, b, a); }
constexpr float kPi = 3.14159265f;

float Sm(float x) {
    x = std::clamp(x, 0.0f, 1.0f);
    return x * x * (3.0f - 2.0f * x);
}

void R(ImDrawList* dl, float x0, float y0, float x1, float y1, ImU32 col) { dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y1), col); }

ImVec2 Lerp(ImVec2 a, ImVec2 b, float t) { return ImVec2(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t); }

// Slanted vertical band that fades out at both sides (12 indices): light sweeps and shimmer.
void DiagBand(ImDrawList* dl, ImVec2 mn, ImVec2 mx, float x, float hw, float skew, ImU32 col) {
    const ImVec2 uv = dl->_Data->TexUvWhitePixel;
    const ImU32 e = Clear(col);
    dl->PrimReserve(12, 6);
    const ImDrawIdx b = (ImDrawIdx)dl->_VtxCurrentIdx;
    dl->PrimWriteVtx(ImVec2(x - hw, mn.y), uv, e);
    dl->PrimWriteVtx(ImVec2(x, mn.y), uv, col);
    dl->PrimWriteVtx(ImVec2(x + hw, mn.y), uv, e);
    dl->PrimWriteVtx(ImVec2(x - hw + skew, mx.y), uv, e);
    dl->PrimWriteVtx(ImVec2(x + skew, mx.y), uv, col);
    dl->PrimWriteVtx(ImVec2(x + hw + skew, mx.y), uv, e);
    const ImDrawIdx idx[12] = { b, (ImDrawIdx)(b + 1), (ImDrawIdx)(b + 4), b, (ImDrawIdx)(b + 4), (ImDrawIdx)(b + 3),
                                (ImDrawIdx)(b + 1), (ImDrawIdx)(b + 2), (ImDrawIdx)(b + 5), (ImDrawIdx)(b + 1), (ImDrawIdx)(b + 5), (ImDrawIdx)(b + 4) };
    for (ImDrawIdx i : idx) dl->PrimWriteIdx(i);
}

void Arc(ImDrawList* dl, ImVec2 c, float r, float a0, float a1, int segs, ImU32 col, float px) {
    dl->PathArcTo(c, r, a0, a1, segs);
    dl->PathStroke(col, 0, px);
}

// ---- Matrix ----------------------------------------------------------------------------------------------------

void MatrixBackdrop(ImDrawList* dl, ImVec2 mn, ImVec2 mx, const LookCtx& ctx) {
    FillBase(dl, mn, mx, ctx);
    dl->PushClipRect(mn, mx, true);
    const float w = mx.x - mn.x, h = mx.y - mn.y, t = (float)ctx.time, u = ctx.scale, e = ctx.opacity;
    const float cell = std::max(18.0f * u, w / 30.0f), gw = cell * 0.5f, gh = cell * 0.8f;
    const int cols = std::min((int)(w / cell) + 1, 28), trail = 10, rows = (int)(h / gh) + trail + 2;
    const ImU32 headCol = Mix(ctx.secondary, kWhite, 0.65f);
    for (int c = 0; c < cols; ++c) {
        const float x = mn.x + c * cell + cell * 0.2f, speed = 3.0f + 6.0f * Unit(101, c);
        const float headPos = std::fmod(t * speed + Unit(102, c) * rows, (float)rows);
        const int hr = (int)headPos;
        for (int k = 0; k < trail; ++k) {
            const int row = hr - k;
            if (row < 0) continue;
            const float y = mn.y + row * gh, fade = 1.0f - (float)k / trail;
            const uint32_t g = (uint32_t)(c * 977 + row * 13 + (row % 3 == 0 ? (int)(t * 3.0f) : 0));
            const float a = Unit(103, g), b = Unit(104, g);
            const ImU32 col = k == 0 ? Soft(headCol, 0.95f * e) : Soft(Mix(ctx.primary, ctx.secondary, 0.15f * k / trail), (0.85f * fade + 0.08f) * e);
            R(dl, x + gw * 0.1f, y, x + gw * 0.45f, y + gh * (0.55f + 0.4f * a), col);
            const float y2 = y + gh * (0.15f + 0.5f * a);
            R(dl, x + gw * (0.2f + 0.4f * b), y2, x + gw, y2 + gh * 0.28f, col);
        }
        Glow(dl, ImVec2(x + gw * 0.5f, mn.y + hr * gh), gh * 2.4f, Soft(ctx.primary, 0.18f * e));
    }
    dl->PopClipRect();
}

void MatrixPanel(ImDrawList* dl, ImVec2 mn, ImVec2 mx, float r, const LookCtx& ctx) {
    const Pn c = MakePn(dl, mn, mx, r, ctx);
    dl->AddRect(mn, mx, Soft(c.pri, 0.5f * c.k), c.r, 0, c.u);
    InnerBorder(c, 3.0f, Soft(c.pri, 0.12f * c.k));
    PushInsetClip(c);
    const float step = std::max(4.0f * c.u, c.h / 60.0f);
    for (float y = mn.y + step; y < mx.y; y += step) R(dl, mn.x, y, mx.x, y + c.u, Soft(kBlack, 0.12f * c.k));
    dl->PopClipRect();
    if (ctx.element) {   // the sweep runs over elements only
        const float bh = c.h * 0.22f, y = mn.y + (float)std::fmod(c.t * 0.16 + Unit(c.seed, 1), 1.0) * (c.h + bh) - bh;
        const ImU32 sweep = Soft(c.pri, 0.10f * c.k);
        RoundQuad(c, mn.x, y, mx.x, y + bh, Clear(c.pri), Clear(c.pri), sweep, sweep);
        RoundQuad(c, mn.x, y + bh, mx.x, y + bh + c.u, Soft(c.sec, 0.22f * c.k), Soft(c.sec, 0.22f * c.k), Soft(c.sec, 0.22f * c.k), Soft(c.sec, 0.22f * c.k));
    }
    if (!Big(c, 100, 60)) return;
    const float l = 10.0f * c.u, i = 3.0f * c.u;
    const ImU32 col = Soft(c.pri, 0.9f * c.k);
    const ImVec2 cs[4] = { ImVec2(mn.x + i, mn.y + i), ImVec2(mx.x - i, mn.y + i), ImVec2(mx.x - i, mx.y - i), ImVec2(mn.x + i, mx.y - i) };
    const float sx[4] = { 1, -1, -1, 1 }, sy[4] = { 1, 1, -1, -1 };
    for (int k = 0; k < 4; ++k) {
        dl->AddLine(cs[k], ImVec2(cs[k].x + sx[k] * l, cs[k].y), col, 1.5f * c.u);
        dl->AddLine(cs[k], ImVec2(cs[k].x, cs[k].y + sy[k] * l), col, 1.5f * c.u);
    }
}

// ---- Pixel 8-bit -----------------------------------------------------------------------------------------------

void PixelBackdrop(ImDrawList* dl, ImVec2 mn, ImVec2 mx, const LookCtx& ctx) {
    FillBase(dl, mn, mx, ctx);
    dl->PushClipRect(mn, mx, true);
    const float w = mx.x - mn.x, h = mx.y - mn.y, t = (float)ctx.time, u = ctx.scale, e = ctx.opacity;
    const float bs = std::max(14.0f * u, w / 64.0f);
    constexpr int kBands = 9;
    const ImU32 top = Mix(kBlack, ctx.secondary, 0.3f), bot = Mix(ctx.primary, kBlack, 0.4f);
    ImU32 band[kBands];
    for (int i = 0; i < kBands; ++i) band[i] = Soft(Mix(top, bot, (float)i / (kBands - 1)), 0.82f * e);
    const float bh = std::ceil(h / kBands / bs) * bs;
    for (int i = 0; i < kBands; ++i) R(dl, mn.x, mn.y + i * bh, mx.x, mn.y + (i + 1) * bh, band[i]);
    for (int i = 0; i + 1 < kBands; ++i) {   // checkerboard dither on each seam
        const float yb = mn.y + (i + 1) * bh;
        for (int xi = 0; xi * bs < w; ++xi) {
            const float x = mn.x + xi * bs;
            if (!(xi & 1)) R(dl, x, yb - bs, x + bs, yb, band[i + 1]);
            else R(dl, x, yb, x + bs, yb + bs, band[i]);
        }
    }
    const int stars = Count(mn, mx, 90.0f * u, 10, 40);
    for (int i = 0; i < stars; ++i) {
        if ((int)(t * 1.5f + Unit(141, i * 3 + 2) * 8.0f) % 3 == 0) continue;
        const float x = mn.x + std::floor(Unit(141, i * 3) * w / bs) * bs, y = mn.y + std::floor(Unit(141, i * 3 + 1) * h * 0.6f / bs) * bs;
        R(dl, x, y, x + bs * 0.4f, y + bs * 0.4f, Soft(kWhite, 0.85f * e));
    }
    for (int i = 0; i < 5; ++i) {   // stepped clouds drifting right
        const float b = bs * 1.5f, cw = b * 7.0f;
        const float x = mn.x + std::floor(std::fmod(Unit(142, i) * (w + cw * 2) + t * (6.0f + 4.0f * Unit(142, i + 9)) * u, w + cw * 2) / bs) * bs - cw;
        const float y = mn.y + std::floor(h * (0.08f + 0.45f * Unit(142, i + 20)) / bs) * bs;
        const ImU32 white = Soft(kWhite, 0.6f * e), shade = Soft(Mix(kWhite, ctx.secondary, 0.5f), 0.6f * e);
        R(dl, x + b * 2, y, x + b * 4, y + b, white);
        R(dl, x + b, y + b, x + b * 5, y + b * 2, white);
        R(dl, x, y + b * 2, x + b * 6, y + b * 3, white);
        R(dl, x, y + b * 3, x + b * 6, y + b * 3.5f, shade);
    }
    const ImU32 ground = Soft(Mix(ctx.primary, kBlack, 0.8f), 0.95f * e);   // stepped skyline
    const float cw2 = bs * 2;
    for (int i = 0; (float)i * cw2 < w; ++i) {
        const float hh = std::floor((1.0f + 3.0f * Unit(143, i / 2)) * bs);
        R(dl, mn.x + i * cw2, mx.y - hh, mn.x + (i + 1) * cw2, mx.y, ground);
    }
    dl->PopClipRect();
}

void PixelPanel(ImDrawList* dl, ImVec2 mn, ImVec2 mx, float, const LookCtx& ctx) {
    const Pn c = MakePn(dl, mn, mx, 0, ctx);
    const float p = 3.0f * c.u;
    const ImU32 bc = Soft(c.pri, 0.95f * c.k), dark = Soft(kBlack, 0.85f * c.k);
    R(dl, mn.x, mn.y, mx.x, mn.y + p, bc);
    R(dl, mn.x, mx.y - p, mx.x, mx.y, bc);
    R(dl, mn.x, mn.y, mn.x + p, mx.y, bc);
    R(dl, mx.x - p, mn.y, mx.x, mx.y, bc);
    R(dl, mn.x, mn.y, mn.x + p, mn.y + p, dark);   // notched corners
    R(dl, mx.x - p, mn.y, mx.x, mn.y + p, dark);
    R(dl, mx.x - p, mx.y - p, mx.x, mx.y, dark);
    R(dl, mn.x, mx.y - p, mn.x + p, mx.y, dark);
    R(dl, mn.x + p, mn.y + p, mn.x + 2 * p, mn.y + 2 * p, bc);   // inner steps
    R(dl, mx.x - 2 * p, mn.y + p, mx.x - p, mn.y + 2 * p, bc);
    R(dl, mx.x - 2 * p, mx.y - 2 * p, mx.x - p, mx.y - p, bc);
    R(dl, mn.x + p, mx.y - 2 * p, mn.x + 2 * p, mx.y - p, bc);
    R(dl, mn.x + 2 * p, mn.y + p, mx.x - 2 * p, mn.y + p * 1.5f, Soft(kWhite, 0.3f * c.k));   // bevel
    R(dl, mn.x + 2 * p, mx.y - p * 1.5f, mx.x - 2 * p, mx.y - p, Soft(kBlack, 0.3f * c.k));
}

// ---- Blueprint -------------------------------------------------------------------------------------------------

void BlueprintBackdrop(ImDrawList* dl, ImVec2 mn, ImVec2 mx, const LookCtx& ctx) {
    FillBase(dl, mn, mx, ctx);
    dl->PushClipRect(mn, mx, true);
    const float w = mx.x - mn.x, h = mx.y - mn.y, m = std::min(w, h), t = (float)ctx.time, u = ctx.scale, e = ctx.opacity;
    Glow(dl, ImVec2(mn.x + w * 0.5f, mn.y + h * 0.5f), m * 0.9f, Soft(kWhite, 0.07f * e));
    const float step = std::max(36.0f * u, w / 44.0f);
    int i = 0;
    for (float x = mn.x; x < mx.x; x += step, ++i) R(dl, x, mn.y, x + u, mx.y, Soft(kWhite, (i % 5 ? 0.10f : 0.22f) * e));
    i = 0;
    for (float y = mn.y; y < mx.y; y += step, ++i) R(dl, mn.x, y, mx.x, y + u, Soft(kWhite, (i % 5 ? 0.10f : 0.22f) * e));

    const float cyc = (float)std::fmod(t, 18.0f) / 18.0f, life = 1.0f - Sm((cyc - 0.9f) / 0.1f);
    auto prog = [&](float a, float b) { return Sm((cyc - a) / (b - a)); };
    const ImU32 line = Soft(kWhite, 0.8f * life * e), acc = Soft(ctx.secondary, 0.85f * life * e);
    const float px = 1.5f * u;
    const ImVec2 c(mn.x + w * 0.68f, mn.y + h * 0.48f);
    const float rad = m * 0.26f;
    if (float p = prog(0.0f, 0.35f); p > 0) Arc(dl, c, rad, -kPi * 0.5f, -kPi * 0.5f + kTwoPi * p, std::max(2, (int)(28 * p)), line, px);
    if (float p = prog(0.1f, 0.4f); p > 0) Arc(dl, c, rad * 0.55f, -kPi * 0.5f, -kPi * 0.5f + kTwoPi * p, std::max(2, (int)(20 * p)), line, px);
    if (float p = prog(0.05f, 0.2f); p > 0) {
        dl->AddLine(ImVec2(c.x - rad * 1.25f * p, c.y), ImVec2(c.x + rad * 1.25f * p, c.y), acc, u);
        dl->AddLine(ImVec2(c.x, c.y - rad * 1.25f * p), ImVec2(c.x, c.y + rad * 1.25f * p), acc, u);
    }
    if (float p = prog(0.2f, 0.55f); p > 0) {
        const ImVec2 a(mn.x + w * 0.1f, mn.y + h * 0.88f), b(mn.x + w * 0.5f, mn.y + h * 0.12f);
        dl->AddLine(a, Lerp(a, b, p), line, u);
    }
    if (float p = prog(0.3f, 0.65f); p > 0) {
        const ImVec2 q[4] = { ImVec2(mn.x + w * 0.1f, mn.y + h * 0.2f), ImVec2(mn.x + w * 0.4f, mn.y + h * 0.2f), ImVec2(mn.x + w * 0.4f, mn.y + h * 0.45f), ImVec2(mn.x + w * 0.1f, mn.y + h * 0.45f) };
        for (int k = 0; k < 4; ++k) {
            const float s = std::clamp(p * 4.0f - k, 0.0f, 1.0f);
            if (s > 0) dl->AddLine(q[k], Lerp(q[k], q[(k + 1) % 4], s), line, px);
        }
    }
    if (float p = prog(0.55f, 0.75f); p > 0) {   // dimension line with arrowheads under the rectangle
        const float y = mn.y + h * 0.52f, x0 = mn.x + w * 0.1f, x1 = mn.x + w * 0.4f, a = 7.0f * u;
        const float xe = x0 + (x1 - x0) * p;
        dl->AddLine(ImVec2(x0, y), ImVec2(xe, y), acc, u);
        dl->AddLine(ImVec2(x0, y - a), ImVec2(x0, y + a), acc, u);
        dl->AddTriangleFilled(ImVec2(x0, y), ImVec2(x0 + a * 1.6f, y - a * 0.5f), ImVec2(x0 + a * 1.6f, y + a * 0.5f), acc);
        if (p > 0.98f) {
            dl->AddLine(ImVec2(x1, y - a), ImVec2(x1, y + a), acc, u);
            dl->AddTriangleFilled(ImVec2(x1, y), ImVec2(x1 - a * 1.6f, y - a * 0.5f), ImVec2(x1 - a * 1.6f, y + a * 0.5f), acc);
            dl->AddRect(ImVec2((x0 + x1) * 0.5f - 18 * u, y - 5 * u), ImVec2((x0 + x1) * 0.5f + 18 * u, y + 5 * u), acc, 0, 0, u);
        }
    }
    if (float p = prog(0.5f, 0.7f); p > 0) {   // radius callout
        const float ang = -kPi / 6.0f;
        const ImVec2 q(c.x + std::cos(ang) * rad, c.y + std::sin(ang) * rad);
        dl->AddLine(c, Lerp(c, q, p), acc, u);
    }
    dl->PopClipRect();
}

void BlueprintPanel(ImDrawList* dl, ImVec2 mn, ImVec2 mx, float r, const LookCtx& ctx) {
    const Pn c = MakePn(dl, mn, mx, r, ctx);
    dl->AddRect(mn, mx, Soft(kWhite, 0.85f * c.k), c.r, 0, 1.5f * c.u);
    if (!Big(c, 90, 50)) return;
    const float l = 9.0f * c.u, i = 5.0f * c.u;
    const ImU32 col = Soft(kWhite, 0.9f * c.k);
    const ImVec2 cs[4] = { ImVec2(mn.x + i, mn.y + i), ImVec2(mx.x - i, mn.y + i), ImVec2(mx.x - i, mx.y - i), ImVec2(mn.x + i, mx.y - i) };
    const float sx[4] = { 1, -1, -1, 1 }, sy[4] = { 1, 1, -1, -1 };
    for (int k = 0; k < 4; ++k) {
        dl->AddLine(cs[k], ImVec2(cs[k].x + sx[k] * l, cs[k].y), col, 1.5f * c.u);
        dl->AddLine(cs[k], ImVec2(cs[k].x, cs[k].y + sy[k] * l), col, 1.5f * c.u);
    }
    const float mxm = (mn.x + mx.x) * 0.5f, mym = (mn.y + mx.y) * 0.5f, a = 4.0f * c.u;
    const ImU32 faint = Soft(kWhite, 0.5f * c.k);
    dl->AddLine(ImVec2(mxm, mn.y), ImVec2(mxm, mn.y + a), faint, c.u);
    dl->AddLine(ImVec2(mxm, mx.y), ImVec2(mxm, mx.y - a), faint, c.u);
    dl->AddLine(ImVec2(mn.x, mym), ImVec2(mn.x + a, mym), faint, c.u);
    dl->AddLine(ImVec2(mx.x, mym), ImVec2(mx.x - a, mym), faint, c.u);
}

// ---- Gold Luxury -----------------------------------------------------------------------------------------------

void GoldBackdrop(ImDrawList* dl, ImVec2 mn, ImVec2 mx, const LookCtx& ctx) {
    FillBase(dl, mn, mx, ctx);
    dl->PushClipRect(mn, mx, true);
    const float w = mx.x - mn.x, h = mx.y - mn.y, m = std::min(w, h), t = (float)ctx.time, u = ctx.scale, e = ctx.opacity;
    const ImVec2 c(mn.x + w * 0.5f, mx.y + h * 0.02f);
    const float big = std::sqrt(w * w + h * h);
    constexpr int kRays = 28;
    for (int i = 0; i < kRays; ++i) {   // sunburst: alternating wedges
        const float a0 = kPi + kPi * i / kRays, a1 = a0 + kPi / kRays * 0.55f;
        const float alpha = (i % 2 ? 0.16f : 0.07f) * (0.8f + 0.2f * std::sin(t * 0.5f + i * 0.7f));
        dl->AddTriangleFilled(c, ImVec2(c.x + std::cos(a0) * big, c.y + std::sin(a0) * big), ImVec2(c.x + std::cos(a1) * big, c.y + std::sin(a1) * big),
                              Soft(ctx.primary, alpha * e));
    }
    for (int k = 0; k < 4; ++k) Arc(dl, c, m * (0.20f + 0.16f * k), kPi, kTwoPi, 28, Soft(ctx.primary, (0.40f - 0.07f * k) * e), 1.2f * u);
    for (int k = 0; k < 2; ++k) {   // deco pillars on both sides
        const float x = w * (0.035f + 0.018f * k);
        R(dl, mn.x + x, mn.y, mn.x + x + u * (2 - k), mx.y, Soft(ctx.primary, 0.35f * e));
        R(dl, mx.x - x - u * (2 - k), mn.y, mx.x - x, mx.y, Soft(ctx.primary, 0.35f * e));
    }
    const int n = Count(mn, mx, 150.0f * u, 4, 12);
    for (int i = 0; i < n; ++i) {
        const float tw = Wave(t, 0.7f + Unit(151, i * 3 + 2), Unit(151, i * 3 + 1) * kTwoPi);
        Sparkle(dl, ImVec2(mn.x + Unit(151, i * 3) * w, mn.y + Unit(151, i * 3 + 1) * h * 0.8f), (2.0f + 3.0f * tw) * u, Soft(ctx.secondary, 0.5f * tw * e), u);
    }
    const float sweep = (float)std::fmod(t / 9.0, 1.0);
    DiagBand(dl, mn, mx, mn.x - w * 0.3f + sweep * w * 1.6f, w * 0.1f, -h * 0.4f, Soft(ctx.secondary, 0.12f * e));
    dl->PopClipRect();
}

void GoldPanel(ImDrawList* dl, ImVec2 mn, ImVec2 mx, float r, const LookCtx& ctx) {
    const Pn c = MakePn(dl, mn, mx, r, ctx);
    dl->AddRect(mn, mx, Soft(c.pri, 0.75f * c.k), c.r, 0, 1.5f * c.u);
    InnerBorder(c, 4.0f, Soft(c.pri, 0.35f * c.k));
    const float sw = (float)std::fmod(c.t / 9.0 + Unit(c.seed, 3), 1.0), len = c.w * 0.25f;   // shimmer along the top edge
    const float x = mn.x + sw * (c.w + len) - len, x0 = std::max(mn.x, x), x1 = std::min(mx.x, x + len), xm = std::clamp(x + len * 0.5f, x0, x1);
    RoundQuad(c, x0, mn.y, xm, mn.y + 2 * c.u, Clear(c.sec), Soft(c.sec, 0.9f * c.k), Soft(c.sec, 0.9f * c.k), Clear(c.sec));
    RoundQuad(c, xm, mn.y, x1, mn.y + 2 * c.u, Soft(c.sec, 0.9f * c.k), Clear(c.sec), Clear(c.sec), Soft(c.sec, 0.9f * c.k));
    if (!Big(c, 110, 70)) return;
    const float i = 6.0f * c.u;
    const ImVec2 cs[4] = { ImVec2(mn.x + i, mn.y + i), ImVec2(mx.x - i, mn.y + i), ImVec2(mx.x - i, mx.y - i), ImVec2(mn.x + i, mx.y - i) };
    const ImU32 col = Soft(c.sec, 0.7f * c.k);
    for (int k = 0; k < 4; ++k) {   // quarter fan: three arcs and three rays
        const float a0 = k * kPi * 0.5f, a1 = a0 + kPi * 0.5f;
        for (int j = 1; j <= 3; ++j) Arc(dl, cs[k], 7.0f * j * c.u, a0, a1, 6, j == 3 ? col : Soft(c.pri, 0.6f * c.k), c.u);
        for (int j = 1; j <= 3; ++j) {
            const float a = a0 + (a1 - a0) * j / 4.0f;
            dl->AddLine(cs[k], ImVec2(cs[k].x + std::cos(a) * 21.0f * c.u, cs[k].y + std::sin(a) * 21.0f * c.u), Soft(c.pri, 0.45f * c.k), c.u);
        }
    }
}

// ---- Lava Lamp -------------------------------------------------------------------------------------------------

void LavaBackdrop(ImDrawList* dl, ImVec2 mn, ImVec2 mx, const LookCtx& ctx) {
    FillBase(dl, mn, mx, ctx);
    dl->PushClipRect(mn, mx, true);
    const float w = mx.x - mn.x, h = mx.y - mn.y, m = std::min(w, h), t = (float)ctx.time, e = ctx.opacity;
    const ImU32 top = Soft(Mix(ctx.secondary, kBlack, 0.65f), 0.85f * e), bot = Soft(Mix(ctx.primary, kBlack, 0.4f), 0.85f * e);
    Quad(dl, mn, mx, top, top, bot, bot);
    for (int i = 0; i < 7; ++i) {
        const float ph = Unit(111, i * 6 + 1) * kTwoPi;
        const ImVec2 b(mn.x + w * (0.1f + 0.8f * Unit(111, i * 6)) + std::sin(t * 0.12f * (0.5f + Unit(111, i * 6 + 2)) + ph) * 0.05f * w,
                       mn.y + h * (0.5f + 0.5f * std::sin(t * (0.05f + 0.05f * Unit(111, i * 6 + 3)) + ph)));
        const float rad = m * (0.12f + 0.10f * Unit(111, i * 6 + 4)) * (1.0f + 0.1f * std::sin(t * 0.4f + i));
        const ImU32 col = Mix(ctx.primary, ctx.secondary, Unit(111, i * 6 + 5));
        Glow(dl, b, rad * 1.9f, Soft(col, 0.22f * e));
        Glow(dl, b, rad * 1.35f, Soft(col, 0.16f * e));
        for (int l = 0; l < 3; ++l) {
            const float ang = t * 0.15f * (l + 1) + i + l * 2.1f, off = rad * 0.35f;
            const ImVec2 lc(b.x + std::cos(ang) * off, b.y + std::sin(ang * 1.3f) * off * 1.3f);
            dl->AddCircleFilled(lc, rad * (0.75f - 0.1f * l) * (1.0f + 0.1f * std::sin(t * 0.5f + l * 2.0f + i)), Soft(Lighten(col, 0.1f * l), 0.42f * e), 18);
        }
    }
    dl->PopClipRect();
}

void LavaPanel(ImDrawList* dl, ImVec2 mn, ImVec2 mx, float r, const LookCtx& ctx) {
    const Pn c = MakePn(dl, mn, mx, r, ctx);
    dl->AddRect(mn, mx, Soft(kWhite, 0.16f * c.k), c.r, 0, c.u);
    Sheen(c, 0.45f, 0.09f);
    BottomShade(c, kBlack, 0.25f);
    RoundQuad(c, mn.x, mx.y - c.h * 0.3f, mx.x, mx.y, Clear(c.pri), Clear(c.pri), Soft(c.pri, 0.14f * c.k), Soft(c.pri, 0.14f * c.k));
    Rim(c, 0.35f, 1.0f);
}

// ---- Tactical HUD ----------------------------------------------------------------------------------------------

void Contours(ImDrawList* dl, ImVec2 c, float r0, float step, int rings, float seed, float t, ImU32 col, float px) {
    constexpr int kPts = 24;
    ImVec2 pts[kPts];
    for (int k = 0; k < rings; ++k) {
        for (int i = 0; i < kPts; ++i) {
            const float a = kTwoPi * i / kPts;
            const float rr = (r0 + step * k) * (1.0f + 0.14f * std::sin(3 * a + seed + k * 0.5f + t * 0.02f) + 0.07f * std::sin(5 * a - seed * 2 + k));
            pts[i] = ImVec2(c.x + std::cos(a) * rr, c.y + std::sin(a) * rr * 0.8f);
        }
        dl->AddPolyline(pts, kPts, col, ImDrawFlags_Closed, px);
    }
}

void HudBackdrop(ImDrawList* dl, ImVec2 mn, ImVec2 mx, const LookCtx& ctx) {
    FillBase(dl, mn, mx, ctx);
    dl->PushClipRect(mn, mx, true);
    const float w = mx.x - mn.x, h = mx.y - mn.y, m = std::min(w, h), t = (float)ctx.time, u = ctx.scale, e = ctx.opacity;
    const ImU32 topo = Soft(ctx.primary, 0.24f * e);
    Contours(dl, ImVec2(mn.x + w * 0.28f, mn.y + h * 0.62f), m * 0.12f, m * 0.11f, 4, 0.7f, t, topo, 1.2f * u);
    Contours(dl, ImVec2(mn.x + w * 0.78f, mn.y + h * 0.25f), m * 0.07f, m * 0.08f, 2, 3.1f, t, topo, 1.2f * u);
    const float step = std::max(40.0f * u, w / 48.0f);
    int i = 0;
    for (float x = mn.x; x < mx.x; x += step, ++i) R(dl, x, mn.y, x + u, mn.y + (i % 5 ? 4.0f : 9.0f) * u, Soft(ctx.primary, 0.35f * e));
    // Radar in the lower right corner.
    const float rr = m * 0.2f;
    const ImVec2 c(mx.x - rr * 1.15f, mx.y - rr * 1.15f);
    const ImU32 ring = Soft(ctx.primary, 0.30f * e);
    dl->AddCircle(c, rr, ring, 24, 1.2f * u);
    dl->AddCircle(c, rr * 0.5f, ring, 24, u);
    dl->AddLine(ImVec2(c.x - rr, c.y), ImVec2(c.x + rr, c.y), Soft(ctx.primary, 0.18f * e), u);
    dl->AddLine(ImVec2(c.x, c.y - rr), ImVec2(c.x, c.y + rr), Soft(ctx.primary, 0.18f * e), u);
    const float ang = t * 1.1f;
    for (int j = 0; j < 10; ++j) {
        const float a0 = ang - j * 0.09f, a1 = a0 - 0.09f;
        dl->AddTriangleFilled(c, ImVec2(c.x + std::cos(a0) * rr, c.y + std::sin(a0) * rr), ImVec2(c.x + std::cos(a1) * rr, c.y + std::sin(a1) * rr),
                              Soft(ctx.secondary, 0.22f * (1.0f - j / 10.0f) * e));
    }
    dl->AddLine(c, ImVec2(c.x + std::cos(ang) * rr, c.y + std::sin(ang) * rr), Soft(ctx.secondary, 0.8f * e), 1.5f * u);
    for (int k = 0; k < 4; ++k) {
        const float ba = Unit(161, k) * kTwoPi, br = rr * (0.2f + 0.7f * Unit(161, k + 8));
        const float since = std::fmod(ang - ba + kTwoPi * 8, kTwoPi), lit = 1.0f - since / 2.0f;
        if (lit > 0.05f) dl->AddCircleFilled(ImVec2(c.x + std::cos(ba) * br, c.y + std::sin(ba) * br), 3.0f * u, Soft(ctx.secondary, lit * e), 8);
    }
    dl->PopClipRect();
}

void HudPanel(ImDrawList* dl, ImVec2 mn, ImVec2 mx, float r, const LookCtx& ctx) {
    const Pn c = MakePn(dl, mn, mx, r, ctx);
    dl->AddRect(mn, mx, Soft(c.pri, 0.2f * c.k), c.r, 0, c.u);
    const float l = 12.0f * c.u, i = 2.0f * c.u;
    const ImU32 col = Soft(c.pri, 0.95f * c.k);
    const ImVec2 cs[4] = { ImVec2(mn.x + i, mn.y + i), ImVec2(mx.x - i, mn.y + i), ImVec2(mx.x - i, mx.y - i), ImVec2(mn.x + i, mx.y - i) };
    const float sx[4] = { 1, -1, -1, 1 }, sy[4] = { 1, 1, -1, -1 };
    for (int k = 0; k < 4; ++k) {
        dl->AddLine(cs[k], ImVec2(cs[k].x + sx[k] * l, cs[k].y), col, 2.0f * c.u);
        dl->AddLine(cs[k], ImVec2(cs[k].x, cs[k].y + sy[k] * l), col, 2.0f * c.u);
    }
    if (!Big(c, 140, 60)) return;
    const float step = 8.0f * c.u;
    int n = 0;
    for (float x = mn.x + l + 6 * c.u; x < mx.x - l - 6 * c.u && n < 40; x += step, ++n)
        R(dl, x, mn.y + 2 * c.u, x + c.u, mn.y + (n % 5 ? 4.0f : 7.0f) * c.u, Soft(c.pri, 0.4f * c.k));
    char a[16], b[16];
    std::snprintf(a, sizeof a, "SEC-%02u", (unsigned)(c.seed % 90 + 10));
    std::snprintf(b, sizeof b, "N%03u", (unsigned)(Hash(c.seed) % 360));
    const float fs = 9.0f * c.u;
    dl->AddText(nullptr, fs, ImVec2(mn.x + l + 4 * c.u, mx.y - fs - 3 * c.u), Soft(c.pri, 0.55f * c.k), a);
    dl->AddText(nullptr, fs, ImVec2(mx.x - l - 4 * c.u - fs * 2.6f, mx.y - fs - 3 * c.u), Soft(c.sec, 0.55f * c.k), b);
}

// ---- Comic -----------------------------------------------------------------------------------------------------

void ComicBackdrop(ImDrawList* dl, ImVec2 mn, ImVec2 mx, const LookCtx& ctx) {
    FillBase(dl, mn, mx, ctx);
    dl->PushClipRect(mn, mx, true);
    const float w = mx.x - mn.x, h = mx.y - mn.y, m = std::min(w, h), t = (float)ctx.time, u = ctx.scale, e = ctx.opacity;
    const ImVec2 mid(mn.x + w * 0.5f, mn.y + h * 0.5f);
    const float diag = std::sqrt(w * w + h * h);
    for (int i = 0; i < 32; i += 2) {   // action lines
        const float a = kTwoPi * i / 32 + t * 0.03f, da = 0.04f + 0.05f * Unit(171, i);
        const ImVec2 in(mid.x + std::cos(a) * m * 0.25f, mid.y + std::sin(a) * m * 0.25f);
        dl->AddTriangleFilled(in, ImVec2(mid.x + std::cos(a - da) * diag, mid.y + std::sin(a - da) * diag),
                              ImVec2(mid.x + std::cos(a + da) * diag, mid.y + std::sin(a + da) * diag), Soft(kWhite, 0.07f * e));
    }
    const float sp = std::max(36.0f * u, w / 34.0f), reach = diag * 0.33f;
    const ImDrawListFlags oldFlags = dl->Flags;
    dl->Flags &= ~ImDrawListFlags_AntiAliasedFill;   // hard-edged dots: a third of the indices
    const ImVec2 c1(mn.x, mx.y), c2(mx.x, mn.y);
    const ImU32 yellow = C(255, 214, 64);
    for (int ry = 0; ry * sp * 0.87f < h + sp; ++ry) {
        for (int cx = 0; cx * sp < w + sp; ++cx) {
            const ImVec2 p(mn.x + cx * sp + (ry & 1) * sp * 0.5f, mn.y + ry * sp * 0.87f);
            const float v1 = 1.0f - std::hypot(p.x - c1.x, p.y - c1.y) / reach, v2 = 1.0f - std::hypot(p.x - c2.x, p.y - c2.y) / reach;
            const float v = std::max(v1, v2);
            const float rr = sp * 0.5f * v * 0.95f * (1.0f + 0.08f * std::sin(t * 0.8f + (cx + ry) * 0.5f));
            if (rr < 2.0f * u) continue;
            dl->AddCircleFilled(p, rr, Soft(v1 >= v2 ? ctx.primary : (v2 > 0.5f ? ctx.secondary : yellow), 0.88f * e), 8);
        }
    }
    dl->Flags = oldFlags;
    dl->PopClipRect();
}

void ComicPanel(ImDrawList* dl, ImVec2 mn, ImVec2 mx, float r, const LookCtx& ctx) {
    const Pn c = MakePn(dl, mn, mx, r, ctx);
    const float t = 3.5f * c.u;
    dl->AddRect(ImVec2(mn.x + t * 0.5f, mn.y + t * 0.5f), ImVec2(mx.x - t * 0.5f, mx.y - t * 0.5f), IM_COL32(10, 10, 10, 255), std::max(0.0f, c.r - t * 0.5f), 0, t);
    if (!Big(c, 100, 50)) return;
    dl->PushClipRect(ImVec2(mn.x + t, mn.y + t), ImVec2(mx.x - t, mx.y - t), true);
    for (int j = 0; j < 3; ++j)   // halftone corner patch
        for (int i = 0; i < 5 - j; ++i)
            dl->AddCircleFilled(ImVec2(mx.x - t - (4.0f + 7.0f * i) * c.u, mn.y + t + (4.0f + 7.0f * j) * c.u), (3.2f - 0.5f * (i + j)) * c.u, Soft(c.pri, 0.75f * c.k), 6);
    dl->PopClipRect();
}

// ---- Storm -----------------------------------------------------------------------------------------------------

float Flash(double time) {
    const float cyc = (float)std::fmod(time, 7.0), x = cyc - 6.4f;
    return x < 0 ? 0.0f : std::exp(-x * 6.0f) * (0.65f + 0.35f * std::cos(x * 34.0f));
}

void StormBackdrop(ImDrawList* dl, ImVec2 mn, ImVec2 mx, const LookCtx& ctx) {
    FillBase(dl, mn, mx, ctx);
    dl->PushClipRect(mn, mx, true);
    const float w = mx.x - mn.x, h = mx.y - mn.y, m = std::min(w, h), t = (float)ctx.time, u = ctx.scale, e = ctx.opacity;
    Quad(dl, mn, mx, Soft(C(34, 46, 66), 0.6f * e), Soft(C(34, 46, 66), 0.6f * e), C(34, 46, 66, 0), C(34, 46, 66, 0));
    for (int i = 0; i < 4; ++i)
        Glow(dl, ImVec2(mn.x + std::fmod(w * (0.2f * i + 0.1f) + t * 6.0f * u, w * 1.2f) - w * 0.1f, mn.y + h * 0.02f), m * 0.7f, Soft(C(10, 14, 24), 0.55f * e));
    const int n = Count(mn, mx, 70.0f * u, 40, 110);
    for (int i = 0; i < n; ++i) {
        const float len = (14.0f + 16.0f * Unit(121, i * 3)) * u, sp = (700.0f + 500.0f * Unit(121, i * 3 + 1)) * u, hh = h + len * 2;
        const float y = std::fmod(Unit(121, i * 3 + 2) * hh + t * sp, hh) - len;
        const float x = mn.x + Unit(121, i * 5 + 7) * (w + h * 0.25f) - 0.22f * y;
        dl->AddLine(ImVec2(x, mn.y + y), ImVec2(x - len * 0.22f, mn.y + y + len), Soft(C(190, 210, 235), (0.15f + 0.2f * Unit(121, i * 3)) * e), 1.1f * u);
    }
    const float f = Flash(ctx.time), cyc = (float)std::fmod(t, 7.0f), x = cyc - 6.4f;
    if (f > 0) R(dl, mn.x, mn.y, mx.x, mx.y, Soft(C(190, 210, 255), 0.28f * f * e));
    if (x >= 0 && x < 0.35f) {
        const int slot = (int)(t / 7.0f);
        const float al = (1.0f - x / 0.35f) * e;
        constexpr int kSeg = 10;
        ImVec2 pts[kSeg + 1];
        float px = mn.x + w * (0.2f + 0.6f * Unit(122, slot));
        const float ph = h * (0.55f + 0.2f * Unit(122, slot + 50));
        for (int i = 0; i <= kSeg; ++i) {
            pts[i] = ImVec2(px, mn.y + ph * i / kSeg);
            px += (Unit(123, slot * 16 + i) - 0.5f) * w * 0.07f;
        }
        Glow(dl, pts[0], m * 0.5f, Soft(C(200, 220, 255), 0.35f * al));
        dl->AddPolyline(pts, kSeg + 1, Soft(C(150, 180, 255), 0.35f * al), 0, 6.0f * u);
        dl->AddPolyline(pts, kSeg + 1, Soft(kWhite, 0.95f * al), 0, 2.0f * u);
        ImVec2 br[3] = { pts[4], ImVec2(pts[4].x + w * 0.04f, pts[4].y + ph * 0.12f), ImVec2(pts[4].x + w * 0.02f, pts[4].y + ph * 0.25f) };
        dl->AddPolyline(br, 3, Soft(kWhite, 0.7f * al), 0, 1.5f * u);
    }
    dl->PopClipRect();
}

// Storm elements do not animate and are translucent (PanelMetrics::elementAlpha): the card's rain shows through them.
void StormElement(ImDrawList* dl, ImVec2 mn, ImVec2 mx, float r, const LookCtx& ctx) {
    const Pn c = MakePn(dl, mn, mx, r, ctx);
    dl->AddRect(mn, mx, Soft(Mix(c.border, c.pri, 0.2f), c.k), c.r, 0, c.u);
}

void StormPanel(ImDrawList* dl, ImVec2 mn, ImVec2 mx, float r, const LookCtx& ctx) {
    const Pn c = MakePn(dl, mn, mx, r, ctx);
    dl->AddRect(mn, mx, c.border, c.r, 0, c.u);
    Sheen(c, 0.3f, 0.04f);
    Rim(c, 0.18f, 1.0f);
    const float f = Flash(c.t);
    if (f > 0) dl->AddRect(mn, mx, Soft(Mix(c.pri, kWhite, 0.5f), f * 0.6f * c.k), c.r, 0, 1.5f * c.u);
    PushInsetClip(c);
    const int n = Count(mn, mx, 90.0f * c.u, 3, 10);
    for (int i = 0; i < n; ++i) {
        const float len = 12.0f * c.u, hh = c.h + len * 2, y = std::fmod(Unit(c.seed, i * 3) * hh + (float)c.t * 260.0f * c.u, hh) - len;
        const float x = mn.x + Unit(c.seed, i * 3 + 1) * (c.w + c.h * 0.25f) - 0.22f * y;
        dl->AddLine(ImVec2(x, mn.y + y), ImVec2(x - len * 0.22f, mn.y + y + len), Soft(kWhite, 0.07f * c.k), c.u);
    }
    dl->PopClipRect();
}

// ---- Stained Glass ---------------------------------------------------------------------------------------------

void GlassBackdrop(ImDrawList* dl, ImVec2 mn, ImVec2 mx, const LookCtx& ctx) {
    FillBase(dl, mn, mx, ctx);
    dl->PushClipRect(mn, mx, true);
    const float w = mx.x - mn.x, h = mx.y - mn.y, t = (float)ctx.time, u = ctx.scale, e = ctx.opacity;
    const int cols = std::clamp((int)(w / (150.0f * u)), 5, 11), rows = std::clamp((int)(h / (150.0f * u)), 3, std::min(7, 60 / cols));
    const float cw = w / cols, ch = h / rows;
    auto P = [&](int i, int j) {
        const float jx = (i == 0 || i == cols) ? 0.0f : (Unit(131, i * 17 + j) - 0.5f) * cw * 0.6f;
        const float jy = (j == 0 || j == rows) ? 0.0f : (Unit(132, i * 17 + j) - 0.5f) * ch * 0.6f;
        return ImVec2(mn.x + cw * i + jx, mn.y + ch * j + jy);
    };
    const ImU32 jewel[6] = { C(200, 30, 60), C(40, 90, 220), C(20, 160, 90), C(235, 170, 30), C(140, 60, 200), C(20, 170, 180) };
    const float band = -0.3f * w + std::fmod(t * 0.0625f, 1.0f) * (1.6f * w + 0.4f * h);
    for (int j = 0; j < rows; ++j)
        for (int i = 0; i < cols; ++i) {
            const ImVec2 a = P(i, j), b = P(i + 1, j), c = P(i + 1, j + 1), d = P(i, j + 1);
            const float s = (a.x + c.x) * 0.5f - mn.x + 0.4f * ((a.y + c.y) * 0.5f - mn.y), g = std::exp(-std::pow((s - band) / (w * 0.12f), 2.0f));
            const uint32_t hsh = Hash((uint32_t)(i * 31 + j * 7 + 133)) % 8;
            const ImU32 base = hsh == 0 ? ctx.primary : hsh == 1 ? ctx.secondary : jewel[hsh - 2];
            dl->AddQuadFilled(a, b, c, d, Soft(Mix(base, kWhite, g * 0.45f), (0.42f + 0.35f * g) * e));
        }
    const ImU32 lead = Soft(C(10, 8, 14), 0.92f * e);
    ImVec2 row[12];
    for (int j = 0; j <= rows; ++j) {
        for (int i = 0; i <= cols; ++i) row[i] = P(i, j);
        dl->AddPolyline(row, cols + 1, lead, 0, 3.0f * u);
    }
    for (int i = 1; i < cols; ++i)
        for (int j = 0; j < rows; ++j) dl->AddLine(P(i, j), P(i, j + 1), lead, 3.0f * u);
    dl->PopClipRect();
}

void GlassPanel(ImDrawList* dl, ImVec2 mn, ImVec2 mx, float r, const LookCtx& ctx) {
    const Pn c = MakePn(dl, mn, mx, r, ctx);
    const ImU32 jewel[6] = { C(200, 30, 60), C(40, 90, 220), C(20, 160, 90), C(235, 170, 30), C(140, 60, 200), C(20, 170, 180) };
    dl->AddRect(mn, mx, Soft(C(8, 6, 12), 0.95f * c.k), c.r, 0, 3.0f * c.u);
    const float i = 1.5f * c.u, rr = c.r;
    dl->AddLine(ImVec2(mn.x + rr, mn.y + i), ImVec2(mx.x - rr, mn.y + i), Soft(jewel[Hash(c.seed) % 6], 0.95f * c.k), 1.5f * c.u);
    dl->AddLine(ImVec2(mx.x - i, mn.y + rr), ImVec2(mx.x - i, mx.y - rr), Soft(jewel[Hash(c.seed + 1) % 6], 0.95f * c.k), 1.5f * c.u);
    dl->AddLine(ImVec2(mx.x - rr, mx.y - i), ImVec2(mn.x + rr, mx.y - i), Soft(jewel[Hash(c.seed + 2) % 6], 0.95f * c.k), 1.5f * c.u);
    dl->AddLine(ImVec2(mn.x + i, mx.y - rr), ImVec2(mn.x + i, mn.y + rr), Soft(jewel[Hash(c.seed + 3) % 6], 0.95f * c.k), 1.5f * c.u);
    if (!Big(c, 100, 60)) return;
    const float sw = (float)std::fmod(c.t / 8.0 + Unit(c.seed, 5), 1.0);
    RoundBand(c, mn.x - c.w * 0.2f + sw * c.w * 1.4f, c.w * 0.1f, -c.h * 0.4f, Soft(kWhite, 0.05f * c.k));
}

// ---- Desert ----------------------------------------------------------------------------------------------------

void DesertBackdrop(ImDrawList* dl, ImVec2 mn, ImVec2 mx, const LookCtx& ctx) {
    FillBase(dl, mn, mx, ctx);
    dl->PushClipRect(mn, mx, true);
    const float w = mx.x - mn.x, h = mx.y - mn.y, m = std::min(w, h), t = (float)ctx.time, u = ctx.scale, e = ctx.opacity;
    const ImU32 top = Soft(Mix(ctx.primary, C(70, 20, 60), 0.55f), 0.9f * e), bot = Soft(Mix(ctx.secondary, ctx.primary, 0.3f), 0.9f * e);
    Quad(dl, mn, mx, top, top, bot, bot);
    const ImVec2 sun(mn.x + w * 0.72f, mn.y + h * 0.36f);
    Glow(dl, sun, m * 0.6f, Soft(ctx.secondary, 0.35f * e));
    dl->AddCircleFilled(sun, m * 0.07f, Soft(Lighten(ctx.secondary, 0.4f), 0.85f * e), 28);
    const ImU32 haze = Mix(ctx.primary, ctx.secondary, 0.4f);
    const ImDrawListFlags oldFlags = dl->Flags;
    constexpr int kSeg = 64;
    for (int L = 0; L < 4; ++L) {
        const float base = 0.55f + 0.1f * L, amp = 0.05f - 0.008f * L, ph = Unit(181, L) * kTwoPi + t * 0.004f * L;
        const ImU32 col = Soft(Mix(haze, C(30, 12, 8), 0.2f + 0.2f * L), 0.97f);
        dl->Flags &= ~ImDrawListFlags_AntiAliasedFill;   // the dune slabs: a third of the indices
        float px = mn.x, py = 0;
        for (int i = 0; i <= kSeg; ++i) {
            const float xn = (float)i / kSeg;
            const float x = mn.x + w * xn, y = mn.y + h * (base + amp * (std::sin(xn * (3.0f + 0.8f * L) + ph) + 0.45f * std::sin(xn * (7.0f + L) + ph * 2.0f)));
            if (i > 0) dl->AddQuadFilled(ImVec2(px, py), ImVec2(x, y), ImVec2(x, mx.y), ImVec2(px, mx.y), col);
            px = x;
            py = y;
        }
        dl->Flags = oldFlags;
        if (L == 1) {   // heat haze shimmering over the far dunes
            constexpr int kN = 24;
            ImVec2 c[kN + 1];
            float half[kN + 1];
            ImU32 hc[kN + 1];
            for (int i = 0; i <= kN; ++i) {
                const float xn = (float)i / kN;
                c[i] = ImVec2(mn.x + w * xn, mn.y + h * 0.56f + std::sin(xn * 14.0f + t * 0.8f) * 3.0f * u);
                half[i] = h * 0.05f;
                hc[i] = Soft(kWhite, 0.10f * e);
            }
            Band(dl, c, half, hc, kN);
        }
    }
    const int n = Count(mn, mx, 90.0f * u, 10, 36);
    for (int i = 0; i < n; ++i) {
        const float x = mn.x + std::fmod(Unit(182, i * 3) * w + t * (20.0f + 30.0f * Unit(182, i * 3 + 1)) * u, w);
        const float y = mn.y + h * (0.55f + 0.4f * Unit(182, i * 3 + 2)) + std::sin(t * 0.8f + i) * 6.0f * u;
        R(dl, x, y, x + 1.4f * u, y + 1.4f * u, Soft(ctx.secondary, 0.4f * e));
    }
    dl->PopClipRect();
}

void DesertPanel(ImDrawList* dl, ImVec2 mn, ImVec2 mx, float r, const LookCtx& ctx) {
    const Pn c = MakePn(dl, mn, mx, r, ctx);
    dl->AddRect(mn, mx, c.border, c.r, 0, c.u);
    InnerBorder(c, 3.0f, Soft(c.sec, 0.14f * c.k));
    PushInsetClip(c);
    for (int i = 1; i <= 4; ++i) R(dl, mn.x, mn.y + c.h * (0.15f + 0.2f * i + 0.04f * Unit(c.seed, i)), mx.x, mn.y + c.h * (0.15f + 0.2f * i) + c.u * 1.5f, Soft(kBlack, 0.07f * c.k));
    dl->PopClipRect();
    BottomShade(c, kBlack, 0.2f);
    Rim(c, 0.22f, 1.0f);
}

} // namespace

REFIX_STYLE_SET_BEGIN(kStylesBatch3)
    { "matrix", "Matrix", "Matrix", C(0, 6, 2, 238), C(4, 22, 10, 236), C(8, 34, 16), C(10, 40, 19), C(16, 58, 28), C(2, 14, 6), C(14, 56, 26),
      C(0, 255, 90, 90), C(190, 255, 200), C(110, 190, 130), C(60, 120, 80), C(0, 230, 80), C(150, 255, 170), 0, 0, 4, true,
      { MatrixBackdrop, MatrixPanel, nullptr, MatrixPanel }, { 0.03f, 18 } },
    { "pixel-8bit", "Pixel 8-bit", "Pixel 8 bits", C(20, 12, 50, 236), C(34, 24, 78, 246), C(48, 36, 104), C(58, 44, 122), C(78, 60, 150), C(24, 16, 58),
      C(88, 70, 170), C(255, 255, 255, 60), C(255, 247, 230), C(190, 178, 230), C(130, 118, 180), C(255, 84, 140), C(70, 200, 255), 0, 0, 0, true,
      { PixelBackdrop, PixelPanel }, { 0, 0, true } },
    { "blueprint", "Blueprint", "Plano t\xC3\xA9" "cnico", C(10, 44, 102, 236), C(16, 64, 138, 238), C(24, 80, 162), C(28, 90, 176), C(40, 108, 196), C(10, 46, 106),
      C(48, 118, 206), C(255, 255, 255, 120), C(240, 248, 255), C(176, 208, 240), C(120, 160, 212), C(214, 236, 255), C(120, 210, 255), 0, 0, 2, true,
      { BlueprintBackdrop, BlueprintPanel }, { 0, 14 }, 12.0f },
    { "gold-luxury", "Gold Luxury", "Lujo dorado", C(4, 3, 2, 240), C(14, 12, 10, 248), C(24, 21, 16), C(30, 26, 19), C(44, 38, 26), C(8, 7, 5), C(60, 50, 28),
      C(212, 175, 55, 120), C(245, 232, 196), C(196, 176, 128), C(130, 116, 84), C(212, 175, 55), C(255, 226, 140), 0, 0, 2, true,
      { GoldBackdrop, GoldPanel }, { 0.03f, 24 } },
    { "lava-lamp", "Lava Lamp", "L\xC3\xA1" "mpara de lava", C(40, 6, 24, 236), C(26, 10, 20, 238), C(40, 16, 30), C(48, 20, 36), C(66, 28, 48), C(18, 6, 14),
      C(84, 36, 56), C(255, 170, 120, 60), C(255, 238, 228), C(222, 184, 172), C(160, 120, 116), C(255, 110, 60), C(255, 60, 150), 0, 0, 18, true,
      { LavaBackdrop, LavaPanel }, { 0.06f, 26 } },
    { "tactical-hud", "Tactical HUD", "HUD t\xC3\xA1" "ctico", C(10, 13, 6, 238), C(24, 28, 16, 242), C(34, 40, 24), C(40, 47, 29), C(56, 64, 40), C(16, 19, 10),
      C(70, 78, 48), C(164, 168, 100, 90), C(226, 224, 196), C(170, 170, 136), C(116, 118, 92), C(190, 200, 90), C(230, 170, 60), 0, 0, 2, true,
      { HudBackdrop, HudPanel }, { 0, 14 } },
    { "comic", "Comic", "C\xC3\xB3" "mic", C(34, 22, 88, 232), C(255, 255, 255, 252), C(255, 246, 214), C(255, 236, 170), C(255, 224, 120), C(255, 255, 255),
      C(255, 214, 64), C(10, 10, 10), C(16, 16, 24), C(70, 64, 88), C(124, 116, 140), C(236, 0, 110), C(0, 170, 255), 0, 0, 8, true,
      { ComicBackdrop, ComicPanel }, { 0, 0, true, 0, false, 0.9f } },
    { "storm", "Storm", "Tormenta", C(6, 10, 18, 238), C(24, 32, 44, 236), C(34, 44, 58), C(40, 52, 68), C(54, 68, 88), C(16, 22, 32), C(64, 80, 102),
      C(150, 180, 220, 60), C(228, 236, 246), C(160, 176, 198), C(108, 122, 142), C(120, 170, 255), C(190, 210, 255), 0, 0, 12, true,
      { StormBackdrop, StormPanel, nullptr, StormElement }, { 0.03f, 22, false, 0, false, -1, 0.5f } },
    { "stained-glass", "Stained Glass", "Vitral", C(8, 6, 14, 238), C(18, 14, 26, 244), C(28, 22, 40), C(34, 28, 48), C(48, 40, 66), C(12, 9, 18), C(60, 50, 84),
      C(120, 90, 160, 140), C(240, 234, 248), C(184, 172, 204), C(124, 114, 146), C(226, 60, 90), C(70, 130, 255), 0, 0, 6, true,
      { GlassBackdrop, GlassPanel }, { 0, 20 } },
    { "desert", "Desert", "Duna", C(60, 30, 16, 236), C(78, 52, 34, 244), C(98, 68, 44), C(110, 78, 50), C(132, 96, 62), C(54, 36, 24), C(150, 110, 72),
      C(230, 180, 110, 120), C(255, 240, 214), C(226, 196, 150), C(168, 140, 100), C(238, 150, 60), C(255, 208, 120), 0, 0, 10, true,
      { DesertBackdrop, DesertPanel }, { 0.04f, 20 } },
REFIX_STYLE_SET_END(kStylesBatch3)

} // namespace refix::overlay::ui
