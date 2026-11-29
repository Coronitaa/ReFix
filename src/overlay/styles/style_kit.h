// Helpers shared by style files: hashing, colour mixing and the few cheap shapes ImDrawList lacks (radial glow,
// sparkle, soft band). Header-only users include imgui.h; nothing here reads globals.
#pragma once
#include "../../imgui/imgui.h"
#include "../overlay_appearance.h"

#include <cmath>

namespace refix::overlay::ui::kit {

constexpr float kTwoPi = 6.2831853f;
constexpr ImU32 kWhite = IM_COL32(255, 255, 255, 255);
constexpr ImU32 kBlack = IM_COL32(0, 0, 0, 255);
constexpr ImU32 kClear = IM_COL32(255, 255, 255, 0);

uint32_t Hash(uint32_t x);
float Unit(uint32_t seed, uint32_t i);               // 0..1, deterministic
ImU32 Mix(ImU32 a, ImU32 b, float t);
ImU32 Soft(ImU32 c, float alpha);                    // same colour, alpha replaced (0..1)
ImU32 Clear(ImU32 c);                                // same colour, alpha 0: gradients fade to this
ImU32 Tint(ImU32 c, float k);                        // alpha multiplied by k
float Wave(double t, float speed, float phase = 0);  // 0..1 smooth oscillation

// The shared base of every backdrop: the palette's dim (opaque when the game is hidden behind).
void FillBase(ImDrawList* dl, ImVec2 mn, ImVec2 mx, const LookCtx& ctx);
// Radial glow: `col` at the centre fading to nothing at `radius` (14 triangles).
void Glow(ImDrawList* dl, ImVec2 center, float radius, ImU32 col);
// Soft wavy band: n+1 columns, each with a centre, a vertical half-thickness and a colour; fades out at both edges
// (n <= 48). One draw of 4 triangles per column.
void Band(ImDrawList* dl, const ImVec2* center, const float* half, const ImU32* col, int n);
// Four-point sparkle (3 primitives).
void Sparkle(ImDrawList* dl, ImVec2 c, float size, ImU32 col, float px);
// Rect with four corner colours (top-left, top-right, bottom-right, bottom-left).
void Quad(ImDrawList* dl, ImVec2 mn, ImVec2 mx, ImU32 tl, ImU32 tr, ImU32 br, ImU32 bl);
// How many particles an area carries: area / cell^2, clamped.
int Count(ImVec2 mn, ImVec2 mx, float cellPx, int lo, int hi);

// A panel's geometry and colours with the pixel unit folded in: what the panel decor of the original styles used.
struct Pn {
    ImDrawList* dl;
    ImVec2 mn, mx;
    float w, h, r, u, k;   // size, corner radius, one pixel, strength
    double t;
    bool anim;
    ImU32 pri, sec, border;
    uint32_t seed;
};
Pn MakePn(ImDrawList* dl, ImVec2 mn, ImVec2 mx, float rounding, const LookCtx& ctx);
bool Big(const Pn& c, float minW, float minH);   // at 100% scale
void Rim(const Pn& c, float alpha, float thickness);
void InnerBorder(const Pn& c, float inset, ImU32 col, float thickness = 1.0f);
void Sheen(const Pn& c, float fraction, float alpha);
void BottomShade(const Pn& c, ImU32 col, float alpha);

// ---- Fills that follow the card ---------------------------------------------------------------------------------
// Anything that paints area inside a card (gradients, sheens, sweeps, glows) goes through these: they clip the shape to
// the card's own rounded rect, so nothing sticks out of the corners or stops short of the edges. Never use
// AddRectFilledMultiColor / AddRectFilled with a smaller rect for card decor. `inset` shrinks the card by that many px
// (the radius shrinks with it) for fills that should stay inside a border.
// Rect [x0,y0]-[x1,y1] with a colour per corner (top-left, top-right, bottom-right, bottom-left), clipped to the card.
void RoundQuad(const Pn& c, float x0, float y0, float x1, float y1, ImU32 tl, ImU32 tr, ImU32 br, ImU32 bl, float inset = 0);
// The whole card with a vertical (or horizontal) gradient.
void RoundGradient(const Pn& c, ImU32 from, ImU32 to, bool horizontal = false, float inset = 0);
// Slanted band: peak colour on the line through (x, top) leaning `skew` px at the bottom, clear `halfW` px away on both sides.
void RoundBand(const Pn& c, float x, float halfW, float skew, ImU32 peak);
// Radial glow (an ellipse when rx != ry, rotated by `angle`): `col` at the centre fading to nothing; clipped to the card.
void RoundGlow(const Pn& c, ImVec2 center, float rx, float ry, float angle, ImU32 col);
// Soft light blob drifting over the card with organic, non-periodic motion (summed sines of unrelated periods).
void LightBlob(const Pn& c, ImU32 col, float alpha, uint32_t salt);
// Clip to the card inset so that particles and lines drawn inside cannot reach the rounded corner zone (pop with PopClipRect).
void PushInsetClip(const Pn& c, float extra = 0);
// Runs a panel hook clipped to the card plus the style's bleed (what the overlay does, shared with the tests).
void RunPanelDecor(ImDrawList* dl, DrawPanelDecorFn fn, ImVec2 mn, ImVec2 mx, float rounding, const LookCtx& ctx, float bleed);

} // namespace refix::overlay::ui::kit
