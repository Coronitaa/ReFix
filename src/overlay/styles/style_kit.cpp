#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "style_kit.h"
#include "../../imgui/imgui_internal.h"

#include <algorithm>

namespace refix::overlay::ui::kit {

uint32_t Hash(uint32_t x) {
    x ^= x >> 16;
    x *= 0x7feb352dU;
    x ^= x >> 15;
    x *= 0x846ca68bU;
    x ^= x >> 16;
    return x;
}

float Unit(uint32_t seed, uint32_t i) { return (Hash(seed * 0x9E3779B1U + i * 0x85EBCA6BU) >> 8) * (1.0f / 16777216.0f); }

ImU32 Mix(ImU32 a, ImU32 b, float t) {
    auto ch = [&](int shift) {
        const float x = (float)((a >> shift) & 0xFF), y = (float)((b >> shift) & 0xFF);
        return (ImU32)std::clamp(x + (y - x) * t + 0.5f, 0.0f, 255.0f) << shift;
    };
    return ch(0) | ch(8) | ch(16) | ch(24);
}

ImU32 Soft(ImU32 c, float alpha) { return (c & ~IM_COL32_A_MASK) | ((ImU32)(std::clamp(alpha, 0.0f, 1.0f) * 255.0f + 0.5f) << IM_COL32_A_SHIFT); }
ImU32 Clear(ImU32 c) { return c & ~IM_COL32_A_MASK; }
ImU32 Tint(ImU32 c, float k) { return Soft(c, ((c >> IM_COL32_A_SHIFT) & 0xFF) / 255.0f * k); }
float Wave(double t, float speed, float phase) { return 0.5f + 0.5f * std::sin((float)t * speed + phase); }

void FillBase(ImDrawList* dl, ImVec2 mn, ImVec2 mx, const LookCtx& ctx) {
    dl->AddRectFilled(mn, mx, ctx.solid ? ctx.pal->backdropSolid : ctx.pal->backdrop);
}

void Glow(ImDrawList* dl, ImVec2 c, float radius, ImU32 col) {
    constexpr int kSegs = 14;
    if (radius < 1.0f || (col >> IM_COL32_A_SHIFT) == 0) return;
    const ImVec2 uv = dl->_Data->TexUvWhitePixel;
    const ImU32 edge = Clear(col);
    dl->PrimReserve(kSegs * 3, kSegs + 1);
    const ImDrawIdx base = (ImDrawIdx)dl->_VtxCurrentIdx;
    dl->PrimWriteVtx(c, uv, col);
    for (int i = 0; i < kSegs; ++i) {
        const float a = kTwoPi * i / kSegs;
        dl->PrimWriteVtx(ImVec2(c.x + std::cos(a) * radius, c.y + std::sin(a) * radius), uv, edge);
    }
    for (int i = 0; i < kSegs; ++i) {
        dl->PrimWriteIdx(base);
        dl->PrimWriteIdx((ImDrawIdx)(base + 1 + i));
        dl->PrimWriteIdx((ImDrawIdx)(base + 1 + (i + 1) % kSegs));
    }
}

void Band(ImDrawList* dl, const ImVec2* center, const float* half, const ImU32* col, int n) {
    if (n < 1) return;
    const ImVec2 uv = dl->_Data->TexUvWhitePixel;
    dl->PrimReserve(n * 12, (n + 1) * 3);
    const ImDrawIdx base = (ImDrawIdx)dl->_VtxCurrentIdx;
    for (int i = 0; i <= n; ++i) {
        dl->PrimWriteVtx(ImVec2(center[i].x, center[i].y - half[i]), uv, Clear(col[i]));
        dl->PrimWriteVtx(center[i], uv, col[i]);
        dl->PrimWriteVtx(ImVec2(center[i].x, center[i].y + half[i]), uv, Clear(col[i]));
    }
    for (int i = 0; i < n; ++i) {
        const ImDrawIdx a = (ImDrawIdx)(base + i * 3), b = (ImDrawIdx)(a + 3);
        const ImDrawIdx quad[12] = { a, (ImDrawIdx)(a + 1), b, b, (ImDrawIdx)(a + 1), (ImDrawIdx)(b + 1),
                                     (ImDrawIdx)(a + 1), (ImDrawIdx)(a + 2), (ImDrawIdx)(b + 1), (ImDrawIdx)(b + 1), (ImDrawIdx)(a + 2), (ImDrawIdx)(b + 2) };
        for (ImDrawIdx idx : quad) dl->PrimWriteIdx(idx);
    }
}

void Sparkle(ImDrawList* dl, ImVec2 c, float size, ImU32 col, float px) {
    dl->AddLine(ImVec2(c.x - size, c.y), ImVec2(c.x + size, c.y), col, px);
    dl->AddLine(ImVec2(c.x, c.y - size), ImVec2(c.x, c.y + size), col, px);
    dl->AddCircleFilled(c, px * 1.1f, col, 6);
}

void Quad(ImDrawList* dl, ImVec2 mn, ImVec2 mx, ImU32 tl, ImU32 tr, ImU32 br, ImU32 bl) {
    dl->AddRectFilledMultiColor(mn, mx, tl, tr, br, bl);
}

int Count(ImVec2 mn, ImVec2 mx, float cellPx, int lo, int hi) {
    return std::clamp((int)((mx.x - mn.x) * (mx.y - mn.y) / (cellPx * cellPx)), lo, hi);
}

Pn MakePn(ImDrawList* dl, ImVec2 mn, ImVec2 mx, float rounding, const LookCtx& ctx) {
    const float w = mx.x - mn.x, h = mx.y - mn.y;
    return Pn{ dl, mn, mx, w, h, std::min(rounding, std::min(w, h) * 0.5f), ctx.scale, ctx.strength, ctx.time, ctx.animate,
               ctx.primary, ctx.secondary, ctx.pal->border, ctx.seed };
}

bool Big(const Pn& c, float minW, float minH) { return c.w >= c.u * minW && c.h >= c.u * minH; }

// Bright line along the top edge: the specular rim of glass.
void Rim(const Pn& c, float alpha, float thickness) {
    if (c.r <= 0) return;
    const float y = c.mn.y + thickness * c.u * 0.5f + 0.5f;
    c.dl->AddLine(ImVec2(c.mn.x + c.r * 0.8f, y), ImVec2(c.mx.x - c.r * 0.8f, y), Soft(kWhite, alpha * c.k), thickness * c.u);
}

void InnerBorder(const Pn& c, float inset, ImU32 col, float thickness) {
    const float i = inset * c.u;
    c.dl->AddRect(ImVec2(c.mn.x + i, c.mn.y + i), ImVec2(c.mx.x - i, c.mx.y - i), col, std::max(0.0f, c.r - i), 0, thickness * c.u);
}

void Sheen(const Pn& c, float fraction, float alpha) {
    const ImU32 hi = Soft(kWhite, alpha * c.k);
    RoundQuad(c, c.mn.x, c.mn.y, c.mx.x, c.mn.y + c.h * fraction, hi, hi, kClear, kClear);
}

void BottomShade(const Pn& c, ImU32 col, float alpha) {
    const ImU32 lo = Soft(col, alpha * c.k), none = Clear(col);
    RoundQuad(c, c.mn.x, c.mn.y + c.h * 0.65f, c.mx.x, c.mx.y, none, none, lo, lo);
}

namespace {

constexpr int kMaxShape = 64, kMaxClipped = kMaxShape + 4;

// The card's outline as ImGui builds it for AddRectFilled (so fills line up with the card's own fill), clockwise on screen.
struct Shape {
    ImVec2 p[kMaxShape];
    int n = 0;
};

Shape MakeShape(const Pn& c, float inset) {
    Shape s;
    const ImVec2 a(c.mn.x + inset, c.mn.y + inset), b(c.mx.x - inset, c.mx.y - inset);
    if (b.x <= a.x || b.y <= a.y) return s;
    c.dl->PathRect(a, b, std::max(0.0f, c.r - inset));
    s.n = std::min(c.dl->_Path.Size, kMaxShape);
    for (int i = 0; i < s.n; ++i) s.p[i] = c.dl->_Path.Data[i];
    c.dl->_Path.Size = 0;
    return s;
}

struct Vtx {
    ImVec2 p;
    float w[3];   // barycentric weights in the source triangle
};

// Keeps the part of a convex polygon on the left of the directed edge e0 -> e1 (the inside of a clockwise outline in y-down space).
int ClipEdge(const Vtx* in, int n, Vtx* out, ImVec2 e0, ImVec2 e1) {
    const float dx = e1.x - e0.x, dy = e1.y - e0.y;
    auto side = [&](ImVec2 q) { return dx * (q.y - e0.y) - dy * (q.x - e0.x); };   // >= 0: inside
    int m = 0;
    for (int i = 0; i < n; ++i) {
        const Vtx &a = in[i], &b = in[(i + 1) % n];
        const float sa = side(a.p), sb = side(b.p);
        if (sa >= 0) out[m++] = a;
        if ((sa >= 0) != (sb >= 0)) {
            const float t = sa / (sa - sb);
            Vtx v;
            v.p = ImVec2(a.p.x + (b.p.x - a.p.x) * t, a.p.y + (b.p.y - a.p.y) * t);
            for (int k = 0; k < 3; ++k) v.w[k] = a.w[k] + (b.w[k] - a.w[k]) * t;
            out[m++] = v;
        }
    }
    return m;
}

ImU32 Blend3(const float* w, ImU32 a, ImU32 b, ImU32 c) {
    auto ch = [&](int shift) {
        const float v = w[0] * ((a >> shift) & 0xFF) + w[1] * ((b >> shift) & 0xFF) + w[2] * ((c >> shift) & 0xFF);
        return (ImU32)std::clamp(v + 0.5f, 0.0f, 255.0f) << shift;
    };
    return ch(0) | ch(8) | ch(16) | ch(24);
}

// Triangle (a, b, c) with a colour per vertex, clipped to the shape; drawn without anti-aliasing (the edge of the card
// is the card's own, and these fills are translucent light).
void FillTriangle(ImDrawList* dl, const Shape& s, ImVec2 a, ImVec2 b, ImVec2 c, ImU32 ca, ImU32 cb, ImU32 cc) {
    if (s.n < 3 || ((ca | cb | cc) >> IM_COL32_A_SHIFT) == 0) return;
    Vtx buf[2][kMaxClipped] = {};
    buf[0][0] = { a, { 1, 0, 0 } };
    buf[0][1] = { b, { 0, 1, 0 } };
    buf[0][2] = { c, { 0, 0, 1 } };
    int n = 3, cur = 0;
    for (int i = 0; i < s.n && n >= 3; ++i) {
        n = ClipEdge(buf[cur], n, buf[cur ^ 1], s.p[i], s.p[(i + 1) % s.n]);
        cur ^= 1;
    }
    if (n < 3) return;
    const ImVec2 uv = dl->_Data->TexUvWhitePixel;
    dl->PrimReserve((n - 2) * 3, n);
    const ImDrawIdx base = (ImDrawIdx)dl->_VtxCurrentIdx;
    for (int i = 0; i < n; ++i) dl->PrimWriteVtx(buf[cur][i].p, uv, Blend3(buf[cur][i].w, ca, cb, cc));
    for (int i = 1; i + 1 < n; ++i) {
        dl->PrimWriteIdx(base);
        dl->PrimWriteIdx((ImDrawIdx)(base + i));
        dl->PrimWriteIdx((ImDrawIdx)(base + i + 1));
    }
}

void FillQuad(ImDrawList* dl, const Shape& s, ImVec2 a, ImVec2 b, ImVec2 c, ImVec2 d, ImU32 ca, ImU32 cb, ImU32 cc, ImU32 cd) {
    FillTriangle(dl, s, a, b, c, ca, cb, cc);
    FillTriangle(dl, s, a, c, d, ca, cc, cd);
}

float Slow(double t, float period, float phase) { return std::sin((float)(t * kTwoPi / period) + phase); }

} // namespace

void RoundQuad(const Pn& c, float x0, float y0, float x1, float y1, ImU32 tl, ImU32 tr, ImU32 br, ImU32 bl, float inset) {
    if (x1 <= x0 || y1 <= y0) return;
    const Shape s = MakeShape(c, inset);
    FillQuad(c.dl, s, ImVec2(x0, y0), ImVec2(x1, y0), ImVec2(x1, y1), ImVec2(x0, y1), tl, tr, br, bl);
}

void RoundGradient(const Pn& c, ImU32 from, ImU32 to, bool horizontal, float inset) {
    if (horizontal) RoundQuad(c, c.mn.x, c.mn.y, c.mx.x, c.mx.y, from, to, to, from, inset);
    else RoundQuad(c, c.mn.x, c.mn.y, c.mx.x, c.mx.y, from, from, to, to, inset);
}

void RoundBand(const Pn& c, float x, float halfW, float skew, ImU32 peak) {
    const Shape s = MakeShape(c, 0);
    const ImU32 e = Clear(peak);
    const float y0 = c.mn.y, y1 = c.mx.y;
    const ImVec2 t0(x - halfW, y0), t1(x, y0), t2(x + halfW, y0), b0(x - halfW + skew, y1), b1(x + skew, y1), b2(x + halfW + skew, y1);
    FillQuad(c.dl, s, t0, t1, b1, b0, e, peak, peak, e);
    FillQuad(c.dl, s, t1, t2, b2, b1, peak, e, e, peak);
}

void RoundGlow(const Pn& c, ImVec2 center, float rx, float ry, float angle, ImU32 col) {
    constexpr int kSegs = 16;
    if (rx < 1.0f || ry < 1.0f || (col >> IM_COL32_A_SHIFT) == 0) return;
    const Shape s = MakeShape(c, 0);
    const ImU32 edge = Clear(col);
    const float ca = std::cos(angle), sa = std::sin(angle);
    ImVec2 ring[kSegs];
    for (int i = 0; i < kSegs; ++i) {
        const float a = kTwoPi * i / kSegs, x = std::cos(a) * rx, y = std::sin(a) * ry;
        ring[i] = ImVec2(center.x + x * ca - y * sa, center.y + x * sa + y * ca);
    }
    for (int i = 0; i < kSegs; ++i) FillTriangle(c.dl, s, center, ring[i], ring[(i + 1) % kSegs], col, edge, edge);
}

void LightBlob(const Pn& c, ImU32 col, float alpha, uint32_t salt) {
    const double t = c.anim ? c.t : 3.7;   // still frame: a pleasant fixed pose
    const float ph = Unit(salt, 1) * kTwoPi, ph2 = Unit(salt, 2) * kTwoPi, ph3 = Unit(salt, 3) * kTwoPi;
    // Three sines whose periods share no common factor: the path never visibly repeats.
    auto mix = [&](float p0, float p1, float p2) { return 0.5f * Slow(t, p0, ph) + 0.3f * Slow(t, p1, ph2) + 0.2f * Slow(t, p2, ph3); };
    const float fx = 0.5f + 0.42f * mix(13.7f, 21.3f, 34.9f), fy = 0.5f + 0.42f * mix(17.9f, 11.3f, 29.3f);
    const float m = std::min(c.w, c.h), breathe = 1.0f + 0.12f * Slow(t, 9.7f, ph2);
    const float rx = std::max(m * 0.62f, c.w * 0.16f) * breathe, ry = rx * (0.42f + 0.1f * Slow(t, 15.1f, ph3));
    const float angle = 0.55f * Slow(t, 23.3f, ph) - 0.35f;
    const float fade = 0.85f + 0.15f * Slow(t, 7.9f, ph3);
    RoundGlow(c, ImVec2(c.mn.x + c.w * fx, c.mn.y + c.h * fy), rx, ry, angle, Soft(col, alpha * fade * c.k));
}

void PushInsetClip(const Pn& c, float extra) {
    const float d = c.r * 0.30f + extra;   // 0.293 r keeps the clip corner inside the arc
    c.dl->PushClipRect(ImVec2(c.mn.x + d, c.mn.y + d), ImVec2(c.mx.x - d, c.mx.y - d), true);
}

void RunPanelDecor(ImDrawList* dl, DrawPanelDecorFn fn, ImVec2 mn, ImVec2 mx, float rounding, const LookCtx& ctx, float bleed) {
    const float b = bleed * ctx.scale;
    dl->PushClipRect(ImVec2(mn.x - b, mn.y - b), ImVec2(mx.x + b, mx.y + b), true);
    fn(dl, mn, mx, std::min(rounding, std::min(mx.x - mn.x, mx.y - mn.y) * 0.5f), ctx);
    dl->PopClipRect();
}

} // namespace refix::overlay::ui::kit
