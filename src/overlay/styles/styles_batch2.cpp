// Doodle Color, Doodle Mono, Neo-Brutalism, Holographic, Vaporwave, Frost, Abyss and Sakura.
// Doodle Mono is black pencil ink on white paper (not chalk).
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

ImU32 Hsv(float h, float s, float v, float a = 1.0f) {
    float r, g, b;
    ImGui::ColorConvertHSVtoRGB(h - std::floor(h), s, v, r, g, b);
    return IM_COL32((int)(r * 255), (int)(g * 255), (int)(b * 255), (int)(a * 255));
}

// Quad with a colour per corner, any shape (a, b, c, d in order).
void GradQuad(ImDrawList* dl, ImVec2 a, ImVec2 b, ImVec2 c, ImVec2 d, ImU32 ca, ImU32 cb, ImU32 cc, ImU32 cd) {
    const ImVec2 uv = dl->_Data->TexUvWhitePixel;
    dl->PrimReserve(6, 4);
    const ImDrawIdx i0 = (ImDrawIdx)dl->_VtxCurrentIdx;
    dl->PrimWriteVtx(a, uv, ca);
    dl->PrimWriteVtx(b, uv, cb);
    dl->PrimWriteVtx(c, uv, cc);
    dl->PrimWriteVtx(d, uv, cd);
    const ImDrawIdx idx[6] = { 0, 1, 2, 0, 2, 3 };
    for (ImDrawIdx i : idx) dl->PrimWriteIdx((ImDrawIdx)(i0 + i));
}

// Disc filled with a vertical gradient (top colour to bottom colour), as a triangle fan.
void GradDisc(ImDrawList* dl, ImVec2 c, float r, ImU32 top, ImU32 bottom) {
    constexpr int kSegs = 40;
    const ImVec2 uv = dl->_Data->TexUvWhitePixel;
    dl->PrimReserve(kSegs * 3, kSegs + 1);
    const ImDrawIdx base = (ImDrawIdx)dl->_VtxCurrentIdx;
    dl->PrimWriteVtx(c, uv, Mix(top, bottom, 0.5f));
    for (int i = 0; i < kSegs; ++i) {
        const float a = kTwoPi * i / kSegs, s = std::sin(a);
        dl->PrimWriteVtx(ImVec2(c.x + std::cos(a) * r, c.y + s * r), uv, Mix(top, bottom, 0.5f + 0.5f * s));
    }
    for (int i = 0; i < kSegs; ++i) {
        dl->PrimWriteIdx(base);
        dl->PrimWriteIdx((ImDrawIdx)(base + 1 + i));
        dl->PrimWriteIdx((ImDrawIdx)(base + 1 + (i + 1) % kSegs));
    }
}

// Light that lies on a style's panels: a hand-ruled pixel offset shadow made of the two strips outside the rect.
void OffsetShadow(ImDrawList* dl, ImVec2 mn, ImVec2 mx, float o, ImU32 col) {
    dl->AddRectFilled(ImVec2(mx.x, mn.y + o), ImVec2(mx.x + o, mx.y + o), col);
    dl->AddRectFilled(ImVec2(mn.x + o, mx.y), ImVec2(mx.x, mx.y + o), col);
}

// ---- Hand-drawn strokes (Doodle Color / Doodle Mono) ------------------------------------------------------------

float Jt(uint32_t seed, uint32_t i, int step) { return Unit(Hash(seed ^ ((uint32_t)step * 2654435761u)), i) * 2.0f - 1.0f; }

struct Ink {
    ImDrawList* dl;
    ImU32 col;
    float th, amp;
    uint32_t seed;
    int step;   // changes ~6 times a second: the "boiling" of the lines
};

// One stroke through `pts` (jittered in place, jitter index continues from `j`).
void Stroke(const Ink& k, ImVec2* pts, int n, int& j, bool closed = false) {
    for (int i = 0; i < n; ++i, ++j) {
        pts[i].x += Jt(k.seed, (uint32_t)j * 2, k.step) * k.amp;
        pts[i].y += Jt(k.seed, (uint32_t)j * 2 + 1, k.step) * k.amp;
    }
    k.dl->AddPolyline(pts, n, k.col, closed ? ImDrawFlags_Closed : 0, k.th);
}

// A slightly bowed hand-drawn line a -> b.
void WobbleLine(const Ink& k, ImVec2 a, ImVec2 b, float u, int& j) {
    ImVec2 p[10];
    const float dx = b.x - a.x, dy = b.y - a.y, len = std::sqrt(dx * dx + dy * dy) + 0.001f;
    const int n = std::clamp((int)(len / (44.0f * u)) + 2, 2, 9);
    const float bow = Jt(k.seed, 900 + (uint32_t)j, k.step) * k.amp * 1.5f;
    for (int i = 0; i < n; ++i) {
        const float f = (float)i / (n - 1), side = std::sin(f * 3.1416f) * bow;
        p[i] = ImVec2(a.x + dx * f - dy / len * side, a.y + dy * f + dx / len * side);
    }
    Stroke(k, p, n, j);
}

// Four loose lines that overshoot the corners, like a rectangle drawn in one go.
void WobbleRect(const Ink& k, ImVec2 mn, ImVec2 mx, float over, float u, int salt = 0) {
    int j = salt * 64;
    WobbleLine(k, ImVec2(mn.x - over, mn.y), ImVec2(mx.x + over, mn.y + over * 0.3f), u, j);
    WobbleLine(k, ImVec2(mx.x, mn.y - over), ImVec2(mx.x - over * 0.3f, mx.y + over), u, j);
    WobbleLine(k, ImVec2(mx.x + over, mx.y), ImVec2(mn.x - over, mx.y - over * 0.3f), u, j);
    WobbleLine(k, ImVec2(mn.x, mx.y + over), ImVec2(mn.x + over * 0.3f, mn.y - over), u, j);
}

constexpr int kDoodleKinds = 9;

// One scribble of `kind` around c with radius R, rotated by rot.
void Doodle(const Ink& k, int kind, ImVec2 c, float R, float rot) {
    const float cs = std::cos(rot), sn = std::sin(rot);
    ImVec2 p[24];
    int n = 0, j = 0;
    auto add = [&](float x, float y) { p[n++] = ImVec2(c.x + x * cs - y * sn, c.y + x * sn + y * cs); };
    switch (kind % kDoodleKinds) {
    case 0:   // pentagram drawn in one stroke
        for (int i = 0; i <= 5; ++i) { const float a = -1.5708f + kTwoPi * ((i * 2) % 5) / 5.0f; add(std::cos(a) * R, std::sin(a) * R); }
        Stroke(k, p, n, j);
        break;
    case 1:   // spiral
        for (int i = 0; i < 24; ++i) { const float a = i * 0.55f, r = R * i / 23.0f; add(std::cos(a) * r, std::sin(a) * r); }
        Stroke(k, p, n, j);
        break;
    case 2:   // squiggle
        for (int i = 0; i < 12; ++i) add(-R + 2 * R * i / 11.0f, std::sin(i * 1.45f) * R * 0.38f);
        Stroke(k, p, n, j);
        break;
    case 3:   // arrow
        for (int i = 0; i < 6; ++i) { const float f = i / 5.0f; add(-R + 2 * R * f, R * 0.35f - std::sin(f * 3.1416f) * R * 0.7f - f * R * 0.2f); }
        Stroke(k, p, n, j);
        n = 0;
        add(R * 0.45f, -R * 0.62f); add(R, -R * 0.15f); add(R * 0.5f, R * 0.18f);
        Stroke(k, p, n, j);
        break;
    case 4:   // loop
        for (int i = 0; i < 20; ++i) { const float a = kTwoPi * 1.12f * i / 19.0f, r = R * (0.9f + 0.1f * i / 19.0f) * (1 + 0.06f * std::sin(a * 3)); add(std::cos(a) * r, std::sin(a) * r); }
        Stroke(k, p, n, j);
        break;
    case 5:   // lightning zigzag
        add(-R * 0.4f, -R); add(R * 0.25f, -R * 0.2f); add(-R * 0.2f, -R * 0.05f); add(R * 0.4f, R);
        Stroke(k, p, n, j);
        break;
    case 6:   // cross
        add(-R * 0.7f, -R * 0.7f); add(0, R * 0.05f); add(R * 0.7f, R * 0.7f);
        Stroke(k, p, n, j);
        n = 0;
        add(R * 0.7f, -R * 0.7f); add(0, -R * 0.05f); add(-R * 0.7f, R * 0.7f);
        Stroke(k, p, n, j);
        break;
    case 7:   // sun: ring and rays
        for (int i = 0; i < 14; ++i) { const float a = kTwoPi * 1.05f * i / 13.0f; add(std::cos(a) * R * 0.5f, std::sin(a) * R * 0.5f); }
        Stroke(k, p, n, j);
        for (int i = 0; i < 8; ++i) {
            const float a = kTwoPi * i / 8.0f;
            n = 0;
            add(std::cos(a) * R * 0.7f, std::sin(a) * R * 0.7f); add(std::cos(a) * R, std::sin(a) * R);
            Stroke(k, p, n, j);
        }
        break;
    default:  // heart
        for (int i = 0; i < 17; ++i) {
            const float a = kTwoPi * i / 16.0f, s = std::sin(a);
            add(R * 0.06f * 16 * s * s * s * 0.0625f * 16.0f * 0.062f * 16.0f, -R * 0.0625f * (13 * std::cos(a) - 5 * std::cos(2 * a) - 2 * std::cos(3 * a) - std::cos(4 * a)));
        }
        Stroke(k, p, n, j);
        break;
    }
}

// Grid slot i of n over the rect, jittered: where scribble i lives.
ImVec2 Slot(ImVec2 mn, float w, float h, int i, int n, uint32_t seed) {
    const int cols = std::max(1, (int)std::lround(std::sqrt((float)n * w / std::max(h, 1.0f)))), rows = (n + cols - 1) / cols;
    const float cw = w / cols, rh = h / rows;
    return ImVec2(mn.x + cw * (i % cols + 0.5f + 0.34f * (Unit(seed, i * 7) * 2 - 1)), mn.y + rh * (i / cols + 0.5f + 0.34f * (Unit(seed, i * 7 + 1) * 2 - 1)));
}

// ---- Doodle Color ----------------------------------------------------------------------------------------------

constexpr ImU32 kMarkers[] = { C(255, 84, 84), C(255, 150, 30), C(248, 188, 0), C(46, 190, 108), C(40, 140, 255), C(150, 92, 255), C(255, 92, 170) };

void DoodleColorBackdrop(ImDrawList* dl, ImVec2 mn, ImVec2 mx, const LookCtx& ctx) {
    FillBase(dl, mn, mx, ctx);
    dl->PushClipRect(mn, mx, true);
    const float w = mx.x - mn.x, h = mx.y - mn.y, u = ctx.scale, e = ctx.opacity;
    const int step = (int)(ctx.time * 6.0);
    // Graph-paper squares, very faint.
    const float cell = 40.0f * u;
    const ImU32 grid = Soft(C(90, 140, 220), 0.10f * e);
    for (float x = mn.x + cell; x < mx.x; x += cell) dl->AddLine(ImVec2(x, mn.y), ImVec2(x, mx.y), grid, u);
    for (float y = mn.y + cell; y < mx.y; y += cell) dl->AddLine(ImVec2(mn.x, y), ImVec2(mx.x, y), grid, u);
    const int n = Count(mn, mx, 330.0f * u, 6, 22);
    for (int i = 0; i < n; ++i) {
        const ImU32 base = i % 3 == 0 ? ctx.primary : i % 3 == 1 ? ctx.secondary : kMarkers[Hash(i * 31 + 5) % 7];
        const Ink k{ dl, Soft(base, 0.85f * e), 3.2f * u, 1.0f * u + 1.2f * u * Unit(5, i), 1000u + i, step };
        Doodle(k, (int)(Unit(7, i * 3) * kDoodleKinds), Slot(mn, w, h, i, n, 11), (26.0f + 34.0f * Unit(7, i * 3 + 1)) * u, (Unit(7, i * 3 + 2) * 2 - 1) * 0.8f);
    }
    dl->PopClipRect();
}

void DoodleColorPanel(ImDrawList* dl, ImVec2 mn, ImVec2 mx, float r, const LookCtx& ctx) {
    const Pn c = MakePn(dl, mn, mx, r, ctx);
    const int step = (int)(ctx.time * 6.0);
    if (ctx.card) OffsetShadow(dl, mn, mx, 6.0f * c.u, Soft(c.pri, 0.9f * c.k));
    const Ink a{ dl, Soft(c.border, c.k), 2.4f * c.u, 0.9f * c.u, c.seed, step };
    WobbleRect(a, ImVec2(mn.x + 1.5f * c.u, mn.y + 1.5f * c.u), ImVec2(mx.x - 1.5f * c.u, mx.y - 1.5f * c.u), 3.5f * c.u, c.u);
    const Ink b{ dl, Soft(c.border, 0.75f * c.k), 1.3f * c.u, 1.3f * c.u, c.seed + 77, step };
    WobbleRect(b, ImVec2(mn.x + 4.5f * c.u, mn.y + 4.0f * c.u), ImVec2(mx.x - 3.5f * c.u, mx.y - 4.5f * c.u), 2.5f * c.u, c.u, 1);
    if (!Big(c, 140, 70) || !ctx.card) return;
    // A strip of masking tape on top.
    const float tw = 54.0f * c.u, th = 14.0f * c.u, tx = mn.x + c.w * 0.5f, ty = mn.y;
    const ImU32 tape = Soft(c.sec, 0.62f * c.k);
    dl->AddQuadFilled(ImVec2(tx - tw, ty - th * 0.2f), ImVec2(tx + tw * 0.9f, ty - th * 0.75f), ImVec2(tx + tw, ty + th * 0.4f), ImVec2(tx - tw * 0.9f, ty + th * 0.95f), tape);
}

// ---- Doodle Mono -----------------------------------------------------------------------------------------------

// A patch of parallel pencil strokes (shading), `len` long, leaning up-right.
void Hatch(ImDrawList* dl, ImVec2 o, float len, float gap, int lines, ImU32 col, float px, uint32_t seed, int step, bool flip) {
    const float lean = flip ? -0.7f : 0.7f;
    for (int i = 0; i < lines; ++i) {
        const float jx = Jt(seed, i * 2, step) * px * 1.2f, jy = Jt(seed, i * 2 + 1, step) * px * 1.2f, l = len * (0.85f + 0.15f * Unit(seed, i));
        const ImVec2 a(o.x + i * gap + jx, o.y + jy);
        dl->AddLine(a, ImVec2(a.x + l * lean, a.y - l * 0.7f), col, px);
    }
}

void DoodleMonoBackdrop(ImDrawList* dl, ImVec2 mn, ImVec2 mx, const LookCtx& ctx) {
    FillBase(dl, mn, mx, ctx);
    dl->PushClipRect(mn, mx, true);
    const float w = mx.x - mn.x, h = mx.y - mn.y, u = ctx.scale, e = ctx.opacity;
    const int step = (int)(ctx.time * 6.0);
    const int n = Count(mn, mx, 380.0f * u, 6, 16);
    for (int i = 0; i < n; ++i) {
        const ImVec2 c = Slot(mn, w, h, i, n, 21);
        const float R = (26.0f + 32.0f * Unit(8, i * 3 + 1)) * u, rot = (Unit(8, i * 3 + 2) * 2 - 1) * 0.8f;
        const int kind = (int)(Unit(8, i * 3) * kDoodleKinds);
        const Ink a{ dl, Soft(i % 4 == 3 ? ctx.secondary : ctx.primary, 0.75f * e), 1.6f * u, 0.8f * u, 2000u + i, step };
        Doodle(a, kind, c, R, rot);
        const Ink b{ dl, Soft(ctx.primary, 0.4f * e), 1.0f * u, 1.5f * u, 3000u + i, step };
        Doodle(b, kind, c, R, rot);
        if (i % 2 == 0)   // shading patch near the scribble: hatch, sometimes cross-hatched
        {
            const ImVec2 o(c.x + R * 1.2f, c.y + R * 0.9f);
            Hatch(dl, o, R * 0.9f, 5.5f * u, 9, Soft(ctx.secondary, 0.5f * e), u, 4000u + i, step, false);
            if (i % 4 == 0) Hatch(dl, o, R * 0.9f, 5.5f * u, 9, Soft(ctx.secondary, 0.4f * e), u, 5000u + i, step, true);
        }
    }
    dl->PopClipRect();
}

void DoodleMonoPanel(ImDrawList* dl, ImVec2 mn, ImVec2 mx, float r, const LookCtx& ctx) {
    const Pn c = MakePn(dl, mn, mx, r, ctx);
    const int step = (int)(ctx.time * 6.0);
    // Three loose pencil passes.
    for (int i = 0; i < 3; ++i) {
        const Ink k{ dl, Soft(c.pri, (0.85f - 0.2f * i) * c.k), (1.6f - 0.3f * i) * c.u, (0.7f + 0.5f * i) * c.u, c.seed + 31u * i, step };
        const float in = (1.5f + 1.2f * i) * c.u;
        WobbleRect(k, ImVec2(mn.x + in, mn.y + in), ImVec2(mx.x - in, mx.y - in), (3.0f - i * 0.6f) * c.u, c.u, i);
    }
    if (!Big(c, 90, 60)) return;
    // Hatched shading along the bottom right corner.
    const int lines = Big(c, 220, 140) ? 10 : 6;
    const float gap = 5.0f * c.u;
    for (int i = 1; i <= lines; ++i) {
        const float d = i * gap, jx = Jt(c.seed, i, step) * c.u;
        dl->AddLine(ImVec2(mx.x - 4.0f * c.u - d + jx, mx.y - 4.0f * c.u), ImVec2(mx.x - 4.0f * c.u + jx, mx.y - 4.0f * c.u - d), Soft(c.sec, 0.55f * c.k), c.u);
    }
}

// ---- Neo-Brutalism ---------------------------------------------------------------------------------------------

constexpr ImU32 kNeo[] = { C(255, 105, 180), C(0, 208, 230), C(170, 230, 40), C(160, 120, 255), C(255, 150, 60), C(255, 255, 255) };

void NeoBackdrop(ImDrawList* dl, ImVec2 mn, ImVec2 mx, const LookCtx& ctx) {
    FillBase(dl, mn, mx, ctx);
    dl->PushClipRect(mn, mx, true);
    const float w = mx.x - mn.x, h = mx.y - mn.y, m = std::min(w, h), u = ctx.scale, t = (float)ctx.time, e = ctx.opacity;
    const int n = Count(mn, mx, 260.0f * u, 6, 12);
    for (int i = 0; i < n; ++i) {
        const float s = m * (0.055f + 0.07f * Unit(81, i * 5)), wrap = w + s * 4.0f, dir = Unit(81, i * 5 + 1) < 0.5f ? -1.0f : 1.0f;
        const float x = mn.x + std::fmod(Unit(81, i * 5 + 2) * wrap + dir * t * (5.0f + 8.0f * Unit(81, i * 5 + 3)) * u + wrap * 4.0f, wrap) - s * 2.0f;
        const float y = mn.y + h * (0.06f + 0.88f * Unit(81, i * 5 + 4)) + std::sin(t * 0.25f + i) * 6.0f * u;
        const ImU32 col = Soft(i % 4 == 0 ? ctx.primary : i % 4 == 1 ? ctx.secondary : kNeo[Hash(i * 13 + 3) % 6], e);
        const float o = 6.0f * u, b = 3.0f * u;
        const int kind = i % 5;
        auto fill = [&](float grow, float dx, float dy, ImU32 cc) {
            const ImVec2 p(x + dx, y + dy);
            const float g = grow;
            switch (kind) {
            case 0: dl->AddCircleFilled(p, s + g, cc, 24); break;
            case 1: dl->AddRectFilled(ImVec2(p.x - s - g, p.y - s - g), ImVec2(p.x + s + g, p.y + s + g), cc, 10.0f * u); break;
            case 2: dl->AddTriangleFilled(ImVec2(p.x, p.y - s * 1.2f - g * 1.6f), ImVec2(p.x + s * 1.2f + g * 1.6f, p.y + s * 0.9f + g), ImVec2(p.x - s * 1.2f - g * 1.6f, p.y + s * 0.9f + g), cc); break;
            case 3: dl->AddRectFilled(ImVec2(p.x - s * 1.6f - g, p.y - s * 0.55f - g), ImVec2(p.x + s * 1.6f + g, p.y + s * 0.55f + g), cc, (s * 0.55f + g)); break;
            default: dl->AddQuadFilled(ImVec2(p.x, p.y - s * 1.3f - g * 1.5f), ImVec2(p.x + s * 1.3f + g * 1.5f, p.y), ImVec2(p.x, p.y + s * 1.3f + g * 1.5f), ImVec2(p.x - s * 1.3f - g * 1.5f, p.y), cc); break;
            }
        };
        fill(b, o, o, kBlack);
        fill(b, 0, 0, kBlack);
        fill(0, 0, 0, col);
    }
    dl->PopClipRect();
}

void NeoPanel(ImDrawList* dl, ImVec2 mn, ImVec2 mx, float r, const LookCtx& ctx) {
    const Pn c = MakePn(dl, mn, mx, r, ctx);
    const float o = 6.0f * c.u, b = 3.0f * c.u;
    if (ctx.card) {
        // Hard shadow: the two strips outside the card, with the outer corner rounded like the card.
        const float rr = std::min(c.r, o + 1.0f);
        ImVec2 p[10];
        int n = 0;
        p[n++] = ImVec2(mx.x - 0.5f, mn.y + o);
        p[n++] = ImVec2(mx.x + o, mn.y + o);
        for (int i = 0; i <= 5; ++i) { const float a = 1.5708f * i / 5.0f; p[n++] = ImVec2(mx.x + o - rr + std::cos(a) * rr, mx.y + o - rr + std::sin(a) * rr); }
        p[n++] = ImVec2(mx.x - 0.5f, mx.y + o);
        dl->AddConvexPolyFilled(p, n, kBlack);
        dl->AddRectFilled(ImVec2(mn.x + o, mx.y - 0.5f), ImVec2(mx.x, mx.y + o), kBlack);
    }
    dl->AddRect(ImVec2(mn.x + b * 0.5f, mn.y + b * 0.5f), ImVec2(mx.x - b * 0.5f, mx.y - b * 0.5f), kBlack, std::max(0.0f, c.r - b * 0.5f), 0, b);
    if (!Big(c, 150, 60) || !ctx.card) return;
    // Window-chrome dots in the top right corner.
    const float rad = 4.5f * c.u, y = mn.y + 14.0f * c.u;
    const ImU32 dots[3] = { c.pri, c.sec, kNeo[2] };
    for (int i = 0; i < 3; ++i) {
        const ImVec2 p(mx.x - (14.0f + 15.0f * i) * c.u, y);
        dl->AddCircleFilled(p, rad + c.u * 1.5f, kBlack, 12);
        dl->AddCircleFilled(p, rad, dots[i], 12);
    }
}

// ---- Holographic -----------------------------------------------------------------------------------------------

// Foil colour at a point (0..1 across the rect) and a time.
ImU32 Foil(float fx, float fy, float t, const LookCtx& ctx, float sat, float val) {
    const float hue = 0.62f * (fx * 0.8f + fy * 0.55f) + 0.07f * std::sin(fx * 5.0f + t * 0.3f) + 0.05f * std::sin(fy * 6.0f - t * 0.25f) + t * 0.018f;
    const ImU32 rainbow = Hsv(hue, sat, val);
    return Mix(rainbow, Mix(ctx.primary, ctx.secondary, 0.5f + 0.5f * std::sin(fx * 3.0f + fy * 2.0f + t * 0.2f)), 0.2f);
}

void HoloBackdrop(ImDrawList* dl, ImVec2 mn, ImVec2 mx, const LookCtx& ctx) {
    FillBase(dl, mn, mx, ctx);
    dl->PushClipRect(mn, mx, true);
    const float w = mx.x - mn.x, h = mx.y - mn.y, t = (float)ctx.time, u = ctx.scale, e = ctx.opacity;
    constexpr int kNx = 20, kNy = 12;
    ImU32 grid[(kNx + 1) * (kNy + 1)];
    for (int y = 0; y <= kNy; ++y)
        for (int x = 0; x <= kNx; ++x) grid[y * (kNx + 1) + x] = Soft(Foil((float)x / kNx, (float)y / kNy, t, ctx, 0.62f, 0.68f), 0.95f * e);
    for (int y = 0; y < kNy; ++y)
        for (int x = 0; x < kNx; ++x) {
            const ImVec2 a(mn.x + w * x / kNx, mn.y + h * y / kNy), b(mn.x + w * (x + 1) / kNx, mn.y + h * (y + 1) / kNy);
            Quad(dl, a, b, grid[y * (kNx + 1) + x], grid[y * (kNx + 1) + x + 1], grid[(y + 1) * (kNx + 1) + x + 1], grid[(y + 1) * (kNx + 1) + x]);
        }
    // Slow diagonal sheen.
    const float s = (float)std::fmod(t * 0.045, 1.6) - 0.3f, sk = h * 0.55f, bw = w * 0.16f, x0 = mn.x + (w + sk) * s;
    const ImU32 hi = Soft(kWhite, 0.16f * e), lo = Soft(kWhite, 0.0f);
    GradQuad(dl, ImVec2(x0, mn.y), ImVec2(x0 + bw, mn.y), ImVec2(x0 + bw - sk, mx.y), ImVec2(x0 - sk, mx.y), lo, hi, hi, lo);
    GradQuad(dl, ImVec2(x0 + bw, mn.y), ImVec2(x0 + bw * 2, mn.y), ImVec2(x0 + bw * 2 - sk, mx.y), ImVec2(x0 + bw - sk, mx.y), hi, lo, lo, hi);
    const int n = Count(mn, mx, 150.0f * u, 6, 18);
    for (int i = 0; i < n; ++i) {
        const float tw = std::max(0.0f, std::sin(t * (0.6f + Unit(91, i * 3)) + Unit(91, i * 3 + 1) * kTwoPi));
        Sparkle(dl, ImVec2(mn.x + w * Unit(91, i * 3 + 2), mn.y + h * Unit(91, i * 3 + 1)), 7.0f * u, Soft(kWhite, 0.55f * tw * e), u);
    }
    dl->PopClipRect();
}

void HoloPanel(ImDrawList* dl, ImVec2 mn, ImVec2 mx, float r, const LookCtx& ctx) {
    const Pn c = MakePn(dl, mn, mx, r, ctx);
    const float t = (float)c.t, th = 2.0f * c.u, perim = 2.0f * (c.w + c.h);
    auto col = [&](float along) { return Soft(Foil(along, 1.0f - along, t, ctx, 0.5f, 0.98f), 0.95f * c.k); };
    const int sx = std::clamp((int)(c.w / (50.0f * c.u)), 2, 16), sy = std::clamp((int)(c.h / (50.0f * c.u)), 2, 10);
    for (int i = 0; i < sx; ++i) {   // top (left to right) and bottom (right to left)
        const float x0 = mn.x + c.w * i / sx, x1 = mn.x + c.w * (i + 1) / sx;
        const ImU32 a = col(c.w * i / sx / perim), b = col(c.w * (i + 1) / sx / perim);
        Quad(dl, ImVec2(x0, mn.y), ImVec2(x1, mn.y + th), a, b, b, a);
        const ImU32 d = col((c.w + c.h + c.w * (sx - i) / sx) / perim), e = col((c.w + c.h + c.w * (sx - i - 1) / sx) / perim);
        Quad(dl, ImVec2(x0, mx.y - th), ImVec2(x1, mx.y), d, e, e, d);
    }
    for (int i = 0; i < sy; ++i) {   // right (top to bottom) and left (bottom to top)
        const float y0 = mn.y + c.h * i / sy, y1 = mn.y + c.h * (i + 1) / sy;
        const ImU32 a = col((c.w + c.h * i / sy) / perim), b = col((c.w + c.h * (i + 1) / sy) / perim);
        Quad(dl, ImVec2(mx.x - th, y0), ImVec2(mx.x, y1), a, a, b, b);
        const ImU32 d = col((2 * c.w + c.h + c.h * (sy - i) / sy) / perim), e = col((2 * c.w + c.h + c.h * (sy - i - 1) / sy) / perim);
        Quad(dl, ImVec2(mn.x, y0), ImVec2(mn.x + th, y1), d, d, e, e);
    }
    InnerBorder(c, 3.5f, Soft(C(230, 236, 255), 0.22f * c.k));
    // Moving silver sheen: elements and the toast only, all in the same global phase and direction (no per-panel offset).
    if (ctx.element || ctx.toast) {
        const float s = (float)std::fmod(t * 0.12, 1.6) - 0.3f, sk = c.h * 0.6f, bw = c.w * 0.14f, x0 = mn.x + (c.w + sk) * s;
        RoundBand(c, x0 + bw, bw, -sk, Soft(kWhite, 0.09f * c.k));
    }
    if (!Big(c, 100, 60)) return;
    Sparkle(dl, ImVec2(mx.x - 12.0f * c.u, mn.y + 12.0f * c.u), 6.0f * c.u, Soft(kWhite, 0.75f * c.k), c.u);
}

// ---- Vaporwave -------------------------------------------------------------------------------------------------

ImU32 VaporSky(float f, const LookCtx& ctx) {   // f 0 (top) .. 1 (horizon)
    const ImU32 top = Mix(C(52, 30, 112), ctx.secondary, 0.25f), mid = Mix(C(168, 88, 200), ctx.primary, 0.3f), low = Mix(C(255, 150, 200), ctx.primary, 0.2f);
    return f < 0.55f ? Mix(top, mid, f / 0.55f) : Mix(mid, low, (f - 0.55f) / 0.45f);
}

void VaporBackdrop(ImDrawList* dl, ImVec2 mn, ImVec2 mx, const LookCtx& ctx) {
    FillBase(dl, mn, mx, ctx);
    dl->PushClipRect(mn, mx, true);
    const float w = mx.x - mn.x, h = mx.y - mn.y, t = (float)ctx.time, u = ctx.scale, e = ctx.opacity, hz = mn.y + h * 0.62f;
    // Sky in four bands, floor below the horizon.
    constexpr int kBands = 6;
    for (int i = 0; i < kBands; ++i) {
        const float f0 = (float)i / kBands, f1 = (float)(i + 1) / kBands;
        Quad(dl, ImVec2(mn.x, mn.y + (hz - mn.y) * f0), ImVec2(mx.x, mn.y + (hz - mn.y) * f1), Soft(VaporSky(f0, ctx), e), Soft(VaporSky(f0, ctx), e), Soft(VaporSky(f1, ctx), e), Soft(VaporSky(f1, ctx), e));
    }
    Quad(dl, ImVec2(mn.x, hz), mx, Soft(C(70, 24, 120), e), Soft(C(70, 24, 120), e), Soft(C(18, 8, 44), e), Soft(C(18, 8, 44), e));
    // Stars up high, then the sun with slats cut out of its lower half.
    const int ns = Count(mn, mx, 70.0f * u, 8, 40);
    for (int i = 0; i < ns; ++i) {
        const float y = mn.y + (hz - mn.y) * 0.45f * Unit(41, i * 3 + 1), tw = 0.5f + 0.5f * std::sin(t * 0.7f + Unit(41, i * 3 + 2) * kTwoPi);
        dl->AddRectFilled(ImVec2(mn.x + w * Unit(41, i * 3), y), ImVec2(mn.x + w * Unit(41, i * 3) + 1.6f * u, y + 1.6f * u), Soft(kWhite, 0.6f * tw * e));
    }
    const float sr = std::min(w, h) * 0.2f;
    const ImVec2 sc(mn.x + w * 0.5f, hz - sr * 0.78f + std::sin(t * 0.3f) * 3.0f * u);
    Glow(dl, sc, sr * 2.0f, Soft(ctx.primary, 0.22f * e));
    GradDisc(dl, sc, sr, Soft(C(255, 232, 130), e), Soft(Mix(C(255, 90, 170), ctx.primary, 0.3f), e));
    const float cut = (float)std::fmod(t * 0.03, 1.0);
    for (int i = 0; i < 6; ++i) {
        const float f = 0.5f + 0.1f * i + cut * 0.1f, th = sr * (0.015f + 0.014f * i), y = sc.y - sr + sr * 2.0f * f;
        if (y + th > sc.y + sr) continue;
        const float f0 = (y - mn.y) / (hz - mn.y), f1 = (y + th - mn.y) / (hz - mn.y);
        Quad(dl, ImVec2(sc.x - sr - 2.0f * u, y), ImVec2(sc.x + sr + 2.0f * u, y + th), Soft(VaporSky(f0, ctx), e), Soft(VaporSky(f0, ctx), e), Soft(VaporSky(f1, ctx), e), Soft(VaporSky(f1, ctx), e));
    }
    // Perspective grid scrolling toward the viewer.
    const ImU32 line = Soft(Mix(C(120, 235, 255), ctx.secondary, 0.3f), 0.5f * e);
    const float fh = mx.y - hz, ph = (float)std::fmod(t * 0.12, 1.0);
    for (int i = 0; i < 12; ++i) {
        const float f = (i + ph) / 12.0f, y = hz + fh * f * f;
        dl->AddLine(ImVec2(mn.x, y), ImVec2(mx.x, y), Soft(line, f), u);
    }
    for (int i = -14; i <= 14; ++i) dl->AddLine(ImVec2(mn.x + w * 0.5f, hz), ImVec2(mn.x + w * 0.5f + i * w * 0.09f, mx.y), Soft(line, 0.8f), u);
    dl->AddLine(ImVec2(mn.x, hz), ImVec2(mx.x, hz), Soft(C(255, 190, 235), 0.8f * e), 1.5f * u);
    dl->PopClipRect();
}

void VaporPanel(ImDrawList* dl, ImVec2 mn, ImVec2 mx, float r, const LookCtx& ctx) {
    const Pn c = MakePn(dl, mn, mx, r, ctx);
    const float b = 2.0f * c.u;
    const ImU32 hi = Soft(Mix(C(255, 190, 235), c.pri, 0.25f), c.k), lo = Soft(Mix(C(110, 230, 255), c.sec, 0.25f), c.k), in = Soft(kWhite, 0.18f * c.k);
    dl->AddRectFilled(mn, ImVec2(mx.x, mn.y + b), hi);
    dl->AddRectFilled(mn, ImVec2(mn.x + b, mx.y), hi);
    dl->AddRectFilled(ImVec2(mn.x, mx.y - b), mx, lo);
    dl->AddRectFilled(ImVec2(mx.x - b, mn.y), mx, lo);
    dl->AddRect(ImVec2(mn.x + b + c.u, mn.y + b + c.u), ImVec2(mx.x - b - c.u, mx.y - b - c.u), in, 0, 0, c.u);
    if (!Big(c, 120, 60)) return;
    BottomShade(c, C(20, 10, 50), 0.25f);
    dl->AddRectFilled(ImVec2(mn.x + b * 2, mn.y + b * 2), ImVec2(mx.x - b * 2, mn.y + b * 2 + 5.0f * c.u), Soft(Mix(c.pri, c.sec, 0.5f), 0.55f * c.k));
}

// ---- Frost -----------------------------------------------------------------------------------------------------

void FrostBackdrop(ImDrawList* dl, ImVec2 mn, ImVec2 mx, const LookCtx& ctx) {
    FillBase(dl, mn, mx, ctx);
    dl->PushClipRect(mn, mx, true);
    const float w = mx.x - mn.x, h = mx.y - mn.y, m = std::min(w, h), t = (float)ctx.time, u = ctx.scale, e = ctx.opacity;
    Quad(dl, mn, mx, Soft(Mix(C(40, 100, 170), ctx.primary, 0.25f), 0.65f * e), Soft(Mix(C(40, 100, 170), ctx.primary, 0.25f), 0.65f * e), Soft(C(226, 244, 255), 0.5f * e), Soft(C(226, 244, 255), 0.5f * e));
    Glow(dl, ImVec2(mn.x + w * 0.2f, mn.y + h * 0.15f), m * 0.8f, Soft(ctx.secondary, 0.18f * e));
    Glow(dl, ImVec2(mn.x + w * 0.85f, mn.y + h * 0.85f), m * 0.9f, Soft(kWhite, 0.25f * e));
    // Big faint ice crystals turning slowly.
    for (int i = 0; i < 3; ++i) {
        const ImVec2 c(mn.x + w * (0.15f + 0.35f * i + 0.1f * Unit(31, i)), mn.y + h * (0.3f + 0.4f * Unit(31, i + 5)));
        const float R = m * (0.18f + 0.1f * Unit(31, i + 9)), a0 = t * 0.03f * (i % 2 ? -1 : 1) + i;
        for (int k = 0; k < 3; ++k) {
            const float a = a0 + 3.1416f * k / 3.0f, ca = std::cos(a) * R, sa = std::sin(a) * R;
            dl->AddLine(ImVec2(c.x - ca, c.y - sa), ImVec2(c.x + ca, c.y + sa), Soft(kWhite, 0.16f * e), 2.0f * u);
            for (int s = -1; s <= 1; s += 2) {   // two pairs of barbs on each arm
                const float px = c.x + ca * 0.55f * s, py = c.y + sa * 0.55f * s, ba = a + 0.9f, bl = R * 0.22f;
                dl->AddLine(ImVec2(px - std::cos(ba) * bl, py - std::sin(ba) * bl), ImVec2(px + std::cos(ba) * bl, py + std::sin(ba) * bl), Soft(kWhite, 0.14f * e), u);
            }
        }
    }
    // Snow: nearer flakes fall faster, bigger and brighter.
    const int n = Count(mn, mx, 46.0f * u, 24, 110);
    for (int i = 0; i < n; ++i) {
        const float depth = 0.25f + 0.75f * Unit(32, i * 4), size = (1.0f + 2.6f * depth) * u;
        const float y = mn.y - 10.0f * u + std::fmod(Unit(32, i * 4 + 1) * (h + 20.0f * u) + t * (14.0f + 34.0f * depth) * u, h + 20.0f * u);
        const float x = mn.x + std::fmod(Unit(32, i * 4 + 2) * w + std::sin(t * 0.5f + i) * 16.0f * u * depth + w * 4.0f, w);
        const ImU32 col = Soft(kWhite, (0.35f + 0.55f * depth) * e);
        if (size < 2.0f * u) dl->AddRectFilled(ImVec2(x, y), ImVec2(x + size, y + size), col);
        else dl->AddCircleFilled(ImVec2(x, y), size * 0.7f, col, 8);
    }
    dl->PopClipRect();
}

// Ice crystal on a panel corner: three facets fanning out of the corner, each with barbs.
void Crystal(ImDrawList* dl, ImVec2 o, float sx, float sy, float L, ImU32 col, ImU32 fill, float px) {
    const float angs[3] = { 0.30f, 0.785f, 1.27f };
    dl->AddTriangleFilled(o, ImVec2(o.x + sx * L * 0.62f, o.y), ImVec2(o.x, o.y + sy * L * 0.62f), fill);
    for (int i = 0; i < 3; ++i) {
        const float ca = std::cos(angs[i]) * sx, sa = std::sin(angs[i]) * sy, l = L * (i == 1 ? 1.0f : 0.78f);
        const ImVec2 tip(o.x + ca * l, o.y + sa * l), mid(o.x + ca * l * 0.55f, o.y + sa * l * 0.55f);
        dl->AddLine(o, tip, col, px);
        dl->AddLine(mid, ImVec2(mid.x + (ca * 0.55f + sx * -sa * 0.45f) * l * 0.28f, mid.y + (sa * 0.55f + sy * ca * 0.45f * sx * sy) * l * 0.28f), col, px);
        dl->AddLine(mid, ImVec2(mid.x + (ca * 0.55f + sx * sa * 0.45f) * l * 0.28f, mid.y + (sa * 0.55f - sy * ca * 0.45f * sx * sy) * l * 0.28f), col, px);
    }
}

void FrostPanel(ImDrawList* dl, ImVec2 mn, ImVec2 mx, float r, const LookCtx& ctx) {
    const Pn c = MakePn(dl, mn, mx, r, ctx);
    dl->AddRect(mn, mx, Soft(C(120, 180, 225), 0.9f * c.k), c.r, 0, c.u);
    InnerBorder(c, 2.5f, Soft(kWhite, 0.8f * c.k));
    Sheen(c, 0.4f, 0.22f);
    Rim(c, 0.9f, 1.5f);
    if (!Big(c, 90, 60)) return;
    const float L = std::min(30.0f * c.u, std::min(c.w, c.h) * 0.3f), p = 3.0f * c.u;
    const ImU32 line = Soft(C(70, 150, 215), 0.85f * c.k), fill = Soft(kWhite, 0.45f * c.k);
    Crystal(dl, ImVec2(mn.x + p, mn.y + p), 1, 1, L, line, fill, c.u * 1.2f);
    Crystal(dl, ImVec2(mx.x - p, mn.y + p), -1, 1, L, line, fill, c.u * 1.2f);
    Crystal(dl, ImVec2(mn.x + p, mx.y - p), 1, -1, L, line, fill, c.u * 1.2f);
    Crystal(dl, ImVec2(mx.x - p, mx.y - p), -1, -1, L, line, fill, c.u * 1.2f);
    // Frost spikes along the top edge.
    const int ns = Count(ImVec2(0, 0), ImVec2(c.w, 60.0f * c.u), 38.0f * c.u, 3, 16);
    for (int i = 0; i < ns; ++i) {
        const float x = mn.x + L * 1.2f + (c.w - L * 2.4f) * Unit(c.seed, i * 2), l = (3.0f + 5.0f * Unit(c.seed, i * 2 + 1)) * c.u;
        dl->AddLine(ImVec2(x, mn.y + 2.0f * c.u), ImVec2(x + l * 0.3f, mn.y + 2.0f * c.u + l), Soft(kWhite, 0.8f * c.k), c.u);
    }
}

// ---- Abyss -----------------------------------------------------------------------------------------------------

void AbyssBackdrop(ImDrawList* dl, ImVec2 mn, ImVec2 mx, const LookCtx& ctx) {
    FillBase(dl, mn, mx, ctx);
    dl->PushClipRect(mn, mx, true);
    const float w = mx.x - mn.x, h = mx.y - mn.y, m = std::min(w, h), t = (float)ctx.time, u = ctx.scale, e = ctx.opacity;
    Quad(dl, mn, mx, Soft(Mix(C(10, 96, 150), ctx.secondary, 0.25f), 0.8f * e), Soft(Mix(C(10, 96, 150), ctx.secondary, 0.25f), 0.8f * e), Soft(C(1, 10, 28), 0.9f * e), Soft(C(1, 10, 28), 0.9f * e));
    // Light shafts from the surface.
    for (int i = 0; i < 5; ++i) {
        const float x = mn.x + w * (0.1f + 0.2f * i) + std::sin(t * 0.08f + i * 1.7f) * w * 0.04f, bw = w * (0.03f + 0.02f * Unit(51, i)), sk = h * 0.3f;
        const ImU32 hi = Soft(Mix(ctx.primary, kWhite, 0.4f), 0.12f * e), lo = Soft(ctx.primary, 0.0f);
        GradQuad(dl, ImVec2(x, mn.y), ImVec2(x + bw, mn.y), ImVec2(x + bw * 2.5f - sk, mx.y), ImVec2(x - bw * 1.5f - sk, mx.y), hi, hi, lo, lo);
    }
    // Caustics: soft bright ribbons wavering near the surface.
    constexpr int kCols = 30;
    for (int k = 0; k < 5; ++k) {
        ImVec2 c[kCols + 1];
        float half[kCols + 1];
        ImU32 col[kCols + 1];
        const float y0 = mn.y + h * (0.06f + 0.17f * k);
        for (int i = 0; i <= kCols; ++i) {
            const float f = (float)i / kCols;
            c[i] = ImVec2(mn.x + w * f, y0 + std::sin(f * 9.0f + t * 0.5f + k * 2.0f) * h * 0.03f + std::sin(f * 4.0f - t * 0.3f + k) * h * 0.025f);
            half[i] = (3.0f + 6.0f * std::max(0.0f, std::sin(f * 13.0f - t * 0.7f + k * 3.0f))) * u;
            col[i] = Soft(Mix(ctx.primary, kWhite, 0.45f), (0.20f - 0.03f * k) * e);
        }
        Band(dl, c, half, col, kCols);
    }
    // Bubbles rising and wobbling.
    const int n = Count(mn, mx, 80.0f * u, 10, 36);
    for (int i = 0; i < n; ++i) {
        const float sp = 0.025f + 0.04f * Unit(52, i * 4), ph = (float)std::fmod(t * sp + Unit(52, i * 4 + 1), 1.0), r = (2.0f + 5.0f * Unit(52, i * 4 + 2)) * u;
        const ImVec2 p(mn.x + w * Unit(52, i * 4 + 3) + std::sin(t * 0.8f + i * 1.3f) * 10.0f * u, mx.y + 10.0f * u - (h + 20.0f * u) * ph);
        dl->AddCircleFilled(p, r, Soft(ctx.primary, 0.12f * e), 10);
        dl->AddCircle(p, r, Soft(kWhite, 0.30f * e), 10, u);
        dl->AddRectFilled(ImVec2(p.x - r * 0.45f, p.y - r * 0.5f), ImVec2(p.x - r * 0.45f + u * 1.4f, p.y - r * 0.5f + u * 1.4f), Soft(kWhite, 0.6f * e));
    }
    Glow(dl, ImVec2(mn.x + w * 0.5f, mx.y + m * 0.1f), m * 1.1f, Soft(C(0, 0, 0), 0.4f));
    dl->PopClipRect();
}

void AbyssPanel(ImDrawList* dl, ImVec2 mn, ImVec2 mx, float r, const LookCtx& ctx) {
    const Pn c = MakePn(dl, mn, mx, r, ctx);
    dl->AddRect(mn, mx, Soft(Mix(c.pri, C(40, 120, 140), 0.4f), 0.75f * c.k), c.r, 0, c.u);
    InnerBorder(c, 3.0f, Soft(c.pri, 0.10f * c.k));
    Sheen(c, 0.3f, 0.07f);
    Rim(c, 0.30f, 1.0f);
    if (!Big(c, 120, 70)) return;
    PushInsetClip(c);
    const float t = (float)c.t;
    constexpr int kCols = 14;
    ImVec2 ctr[kCols + 1];
    float half[kCols + 1];
    ImU32 col[kCols + 1];
    for (int i = 0; i <= kCols; ++i) {
        const float f = (float)i / kCols;
        ctr[i] = ImVec2(mn.x + c.w * f, mn.y + c.h * 0.12f + std::sin(f * 7.0f + t * 0.6f) * 6.0f * c.u);
        half[i] = (3.0f + 4.0f * std::max(0.0f, std::sin(f * 9.0f - t * 0.8f))) * c.u;
        col[i] = Soft(Mix(c.pri, kWhite, 0.4f), 0.13f * c.k);
    }
    Band(dl, ctr, half, col, kCols);
    for (int i = 0; i < 4; ++i) {   // a few bubbles rising inside the glass
        const float ph = (float)std::fmod(t * (0.03f + 0.03f * Unit(c.seed, i * 3)) + Unit(c.seed, i * 3 + 1), 1.0), rr = (1.5f + 2.2f * Unit(c.seed, i * 3 + 2)) * c.u;
        dl->AddCircle(ImVec2(mn.x + c.w * (0.08f + 0.84f * Unit(c.seed, i * 3 + 2)), mx.y - c.h * ph), rr, Soft(kWhite, 0.30f * c.k * std::sin(ph * 3.1416f)), 8, c.u);
    }
    dl->PopClipRect();
}

// ---- Sakura ----------------------------------------------------------------------------------------------------

// Petal: a rounded leaf shape seen at angle `ang`, `flip` thins it as it turns over.
void Petal(ImDrawList* dl, ImVec2 c, float len, float wid, float ang, ImU32 col) {
    const float cs = std::cos(ang), sn = std::sin(ang);
    const float pts[5][2] = { { len, 0 }, { len * 0.3f, wid }, { -len * 0.8f, wid * 0.6f }, { -len * 0.8f, -wid * 0.6f }, { len * 0.3f, -wid } };
    ImVec2 p[5];
    for (int i = 0; i < 5; ++i) p[i] = ImVec2(c.x + pts[i][0] * cs - pts[i][1] * sn, c.y + pts[i][0] * sn + pts[i][1] * cs);
    dl->AddConvexPolyFilled(p, 5, col);
}

void Blossom(ImDrawList* dl, ImVec2 c, float R, float rot, ImU32 col, ImU32 centre) {
    for (int i = 0; i < 5; ++i) {
        const float a = rot + kTwoPi * i / 5.0f;
        dl->AddCircleFilled(ImVec2(c.x + std::cos(a) * R * 0.55f, c.y + std::sin(a) * R * 0.55f), R * 0.5f, col, 7);
    }
    dl->AddCircleFilled(c, R * 0.22f, centre, 6);
}

void SakuraBackdrop(ImDrawList* dl, ImVec2 mn, ImVec2 mx, const LookCtx& ctx) {
    FillBase(dl, mn, mx, ctx);
    dl->PushClipRect(mn, mx, true);
    const float w = mx.x - mn.x, h = mx.y - mn.y, m = std::min(w, h), t = (float)ctx.time, u = ctx.scale, e = ctx.opacity;
    const ImU32 top = Mix(C(96, 70, 146), ctx.secondary, 0.3f), mid = Mix(C(236, 132, 176), ctx.primary, 0.3f), low = C(255, 208, 190);
    Quad(dl, mn, ImVec2(mx.x, mn.y + h * 0.55f), Soft(top, e), Soft(top, e), Soft(mid, e), Soft(mid, e));
    Quad(dl, ImVec2(mn.x, mn.y + h * 0.55f), mx, Soft(mid, e), Soft(mid, e), Soft(low, e), Soft(low, e));
    Glow(dl, ImVec2(mn.x + w * 0.22f, mn.y + h * 0.78f), m * 0.9f, Soft(C(255, 236, 205), 0.4f * e));
    // Blossoming branch hanging in from the top right.
    const ImVec2 p0(mx.x + 10.0f * u, mn.y + h * 0.34f), p1(mx.x - w * 0.10f, mn.y + h * 0.20f), p2(mx.x - w * 0.22f, mn.y + h * 0.16f), p3(mx.x - w * 0.36f, mn.y - 6.0f * u);
    const ImU32 wood = Soft(C(70, 36, 60), 0.9f * e);
    dl->AddBezierCubic(p0, p1, p2, p3, wood, 5.0f * u, 18);
    for (int i = 0; i < 7; ++i) {
        const float f = 0.12f + 0.12f * i, g = 1.0f - f;
        const ImVec2 b(g * g * g * p0.x + 3 * g * g * f * p1.x + 3 * g * f * f * p2.x + f * f * f * p3.x, g * g * g * p0.y + 3 * g * g * f * p1.y + 3 * g * f * f * p2.y + f * f * f * p3.y);
        const float sway = std::sin(t * 0.5f + i * 1.3f) * 3.0f * u, dir = i % 2 ? 1.0f : -1.0f;
        const ImVec2 tip(b.x + dir * 22.0f * u * (1.0f + Unit(61, i)), b.y + (14.0f + 18.0f * Unit(61, i + 9)) * u + sway);
        dl->AddLine(b, tip, wood, 2.0f * u);
        Blossom(dl, tip, (8.0f + 4.0f * Unit(61, i + 3)) * u, i + t * 0.05f, Soft(C(255, 214, 228), 0.95f * e), Soft(C(236, 96, 140), e));
    }
    // Falling petals: drift left and down, tumbling.
    const int n = Count(mn, mx, 52.0f * u, 24, 70);
    for (int i = 0; i < n; ++i) {
        const float sp = 0.02f + 0.035f * Unit(62, i * 5), ph = (float)std::fmod(t * sp + Unit(62, i * 5 + 1), 1.0), sz = (4.0f + 6.0f * Unit(62, i * 5 + 2)) * u;
        const float span = w + 80.0f * u;
        const float x = mn.x - 40.0f * u + std::fmod(Unit(62, i * 5 + 3) * span - ph * w * 0.3f + std::sin(t * 0.7f + i) * 18.0f * u + span * 4.0f, span);
        const float y = mn.y - 12.0f * u + (h + 24.0f * u) * ph;
        const float flip = 0.35f + 0.65f * std::fabs(std::cos(t * (0.8f + Unit(62, i * 5 + 4)) + i)), ang = t * 0.4f * (Unit(62, i * 5 + 4) - 0.5f) * 2.0f + i;
        Petal(dl, ImVec2(x, y), sz, sz * 0.62f * flip, ang, Soft(Mix(C(255, 200, 218), kWhite, Unit(62, i * 5 + 2) * 0.6f), (0.55f + 0.35f * Unit(62, i * 5)) * e));
    }
    dl->PopClipRect();
}

void SakuraPanel(ImDrawList* dl, ImVec2 mn, ImVec2 mx, float r, const LookCtx& ctx) {
    const Pn c = MakePn(dl, mn, mx, r, ctx);
    dl->AddRect(mn, mx, Soft(Mix(c.pri, C(240, 150, 180), 0.5f), 0.85f * c.k), c.r, 0, 1.5f * c.u);
    InnerBorder(c, 3.0f, Soft(kWhite, 0.65f * c.k));
    Sheen(c, 0.35f, 0.18f);
    if (!Big(c, 120, 70)) return;
    // A small blossom and two petals in the top left corner.
    const float o = 16.0f * c.u;
    Blossom(dl, ImVec2(mn.x + o, mn.y + o), 7.0f * c.u, 0.4f, Soft(C(255, 192, 214), c.k), Soft(C(226, 80, 128), c.k));
    Petal(dl, ImVec2(mn.x + o * 2.1f, mn.y + o * 0.7f), 4.5f * c.u, 2.6f * c.u, 0.6f, Soft(C(255, 196, 216), 0.9f * c.k));
    Petal(dl, ImVec2(mn.x + o * 1.0f, mn.y + o * 2.1f), 4.0f * c.u, 2.3f * c.u, -0.9f, Soft(C(255, 205, 222), 0.8f * c.k));
}

} // namespace

REFIX_STYLE_SET_BEGIN(kStylesBatch2)
    { "doodle-color", "Doodle Color", "Garabatos color", C(250, 246, 234, 238), C(255, 252, 243, 248), C(255, 255, 255), C(244, 237, 220), C(255, 232, 160), C(238, 231, 214),
      C(255, 218, 130), C(32, 28, 44), C(32, 28, 44), C(96, 88, 108), C(150, 142, 152), C(40, 130, 255), C(255, 84, 150), 0, 0, 4, true,
      { DoodleColorBackdrop, DoodleColorPanel }, { 0, 0, false, 12, false, 0.9f } },
    { "doodle-mono", "Doodle Mono", "Garabatos B/N", C(252, 252, 250, 238), C(255, 255, 253, 248), C(255, 255, 255), C(242, 242, 238), C(228, 228, 222), C(236, 236, 232),
      C(214, 214, 208), C(40, 40, 44), C(26, 26, 30), C(86, 86, 92), C(140, 140, 146), C(30, 30, 36), C(120, 120, 130), 0, 0, 3, true,
      { DoodleMonoBackdrop, DoodleMonoPanel }, { 0, 0, false, 6, false, 0.9f } },
    { "neo-brutalism", "Neo-Brutalism", "Neo-Brutalismo", C(255, 226, 80, 240), C(255, 255, 255, 252), C(255, 255, 255), C(255, 245, 200), C(255, 224, 120), C(255, 240, 180),
      C(255, 214, 90), C(10, 10, 10), C(10, 10, 10), C(70, 64, 56), C(120, 114, 100), C(255, 92, 172), C(0, 200, 230), 0, 0, 10, true,
      { NeoBackdrop, NeoPanel }, { 0, 0, false, 10, false, 0.9f } },
    { "holographic", "Holographic", "Hologr\xC3\xA1" "fico", C(14, 16, 30, 236), C(18, 20, 36, 240), C(28, 31, 52), C(34, 38, 62), C(48, 54, 86), C(14, 16, 28),
      C(52, 58, 92), C(190, 200, 235, 90), C(240, 244, 255), C(172, 180, 210), C(112, 120, 150), C(120, 200, 255), C(255, 140, 220), 0, 0, 4, true,
      { HoloBackdrop, HoloPanel, nullptr, HoloPanel }, { 0.04f, 20, false, 2 } },
    { "vaporwave", "Vaporwave", "Vaporwave", C(40, 20, 80, 236), C(40, 24, 84, 242), C(54, 34, 108), C(62, 40, 120), C(86, 56, 150), C(30, 18, 64),
      C(96, 62, 160), C(255, 170, 225, 160), C(255, 236, 250), C(214, 186, 236), C(150, 124, 182), C(255, 113, 206), C(1, 205, 254), 0, 0, 2, true,
      { VaporBackdrop, VaporPanel }, { 0, 26 } },
    { "frost", "Frost", "Hielo", C(150, 196, 236, 236), C(232, 244, 255, 244), C(246, 251, 255), C(214, 232, 250), C(190, 220, 248), C(222, 238, 252),
      C(196, 222, 244), C(130, 184, 226, 220), C(22, 48, 86), C(78, 108, 148), C(132, 160, 192), C(40, 140, 230), C(120, 220, 255), 0, 0, 10, true,
      { FrostBackdrop, FrostPanel }, { 0.04f, 20 } },
    { "abyss", "Abyss", "Abismo", C(2, 16, 34, 238), C(6, 36, 50, 232), C(10, 50, 66), C(14, 62, 80), C(20, 80, 100), C(4, 28, 40),
      C(22, 86, 104), C(60, 180, 190, 110), C(214, 244, 248), C(140, 188, 198), C(86, 130, 142), C(60, 220, 220), C(40, 140, 230), 0, 0, 14, true,
      { AbyssBackdrop, AbyssPanel }, { 0.03f, 24 } },
    { "sakura", "Sakura", "Sakura", C(240, 160, 190, 236), C(255, 244, 247, 240), C(255, 251, 252), C(252, 230, 238), C(250, 214, 228), C(250, 234, 240),
      C(248, 214, 226), C(240, 160, 190, 200), C(50, 18, 42), C(100, 56, 86), C(136, 92, 116), C(226, 118, 156), C(150, 100, 200), 0, 0, 14, true,
      { SakuraBackdrop, SakuraPanel }, { 0.03f, 20 } },
REFIX_STYLE_SET_END(kStylesBatch2)

} // namespace refix::overlay::ui
