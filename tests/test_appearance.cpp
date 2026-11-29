// Self-check of the overlay look: hex colours, sanitizing of loaded values, readable ink, the style registry and the
// draw hooks of every style (rendered headless into an ImGui draw list to check they stay inside their budget).
#include "overlay/overlay_appearance.h"
#include "overlay/overlay_appearance_store.h"
#include "overlay/styles/style_kit.h"
#include "imgui/imgui.h"
#include "imgui/imgui_internal.h"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <algorithm>
#include <cassert>
#include <cstring>
#include <set>
#include <string>
#include <cmath>
#include <cstdio>
#include <vector>
#include "overlay/overlay_settings.h"
#include "overlay/overlay_sound.h"
#include "overlay/overlay_theme.h"
#include "overlay/blu_license.h"

// overlay_theme.cpp reaches for the saved settings and the click sound: stand-ins, as in the Style Lab.
namespace refix::overlay::settings { const Values& Get() { static Values v; return v; } }
namespace refix::overlay::sound { void Play(Cue) {} }

using namespace refix::overlay::ui;
namespace kit = refix::overlay::ui::kit;

// ~400 backdrop primitives / ~30 per panel, in indices (a thick AA line is 18, a glow 42, a rounded rect 100+).
static constexpr int kBackdropIdxBudget = 24000, kPanelIdxBudget = 4000;

static int Alpha(uint32_t c) { return (int)(c >> 24); }

// Ids are unique and stable keys; names exist in both languages; every non-Classic style paints its own backdrop and panel.
static void CheckRegistry() {
    std::set<std::string> ids;
    for (int i = 0; i < StyleCount(); ++i) {
        const StyleDef& d = StyleAt(i);
        assert(d.id && d.id[0] && ids.insert(d.id).second);
        assert(d.nameEn && d.nameEn[0] && d.nameEs && d.nameEs[0]);
        assert(StyleIndexById(d.id) == i && std::strcmp(StyleId(i), d.id) == 0);
        assert(d.stillTime > 0);
        if (i > 0) assert(d.hooks.backdrop && d.hooks.panelDecor);   // null hooks fall back to a flat dim / plain border
    }
    assert(StyleIndexById("nope") == -1 && StyleIndexById(nullptr) == -1 && StyleAt(0).hooks.panelDecor);
}

// Renders every hook headless: nothing may crash, and the geometry stays within the documented budget.
static void CheckHooks() {
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(1920, 1080);
    unsigned char* px = nullptr;
    int w = 0, h = 0;
    io.Fonts->GetTexDataAsRGBA32(&px, &w, &h);
    ImGui::NewFrame();
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const double times[] = { 0.0, 3.7, 123.456 };
    for (int i = 0; i < StyleCount(); ++i) {
        const StyleDef& d = StyleAt(i);
        const Palette pal = MakePalette([&] { Appearance a; a.style = i; return a; }());
        for (double t : times) {
            LookCtx ctx;
            ctx.time = t;
            ctx.primary = d.primary;
            ctx.secondary = d.secondary;
            ctx.animate = d.animated;
            ctx.pal = &pal;
            ctx.card = true;
            const int before = dl->IdxBuffer.Size;
            if (d.hooks.backdrop) d.hooks.backdrop(dl, ImVec2(0, 0), ImVec2(1920, 1080), ctx);
            const int back = dl->IdxBuffer.Size - before;
            const int mid = dl->IdxBuffer.Size;
            d.hooks.panelDecor(dl, ImVec2(100, 100), ImVec2(500, 400), d.rounding, ctx);
            const int panel = dl->IdxBuffer.Size - mid;
            if (t == 3.7) std::printf("  %-15s backdrop idx %6d  panel idx %5d\n", d.id, back, panel);
            assert(back <= kBackdropIdxBudget && panel <= kPanelIdxBudget);
            // Same time, same picture.
            const int again = dl->IdxBuffer.Size;
            if (d.hooks.backdrop) d.hooks.backdrop(dl, ImVec2(0, 0), ImVec2(1920, 1080), ctx);
            assert(dl->IdxBuffer.Size - again == back);
            // Tiny rects must not blow up either.
            d.hooks.panelDecor(dl, ImVec2(0, 0), ImVec2(6, 4), 2, ctx);
            if (d.hooks.backdrop) d.hooks.backdrop(dl, ImVec2(0, 0), ImVec2(40, 30), ctx);
        }
    }
    ImGui::EndFrame();
    ImGui::DestroyContext();
}

// Translucent cards must stay readable over the worst frame of the backdrop: body text vs the row on top of the card,
// and vs the bare card, both blended over the brightest colour the backdrop can reach (its glows and the style colours).
static uint32_t Over(uint32_t top, uint32_t bottom) {
    const float a = Alpha(top) / 255.0f;
    uint32_t out = 0xFF000000u;
    for (int sh = 0; sh <= 16; sh += 8) out |= (uint32_t)(((top >> sh) & 0xFF) * a + ((bottom >> sh) & 0xFF) * (1 - a) + 0.5f) << sh;
    return out;
}
static double Lum(uint32_t c) {
    auto lin = [](double v) { return v <= 0.03928 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); };
    return 0.2126 * lin((c & 0xFF) / 255.0) + 0.7152 * lin(((c >> 8) & 0xFF) / 255.0) + 0.0722 * lin(((c >> 16) & 0xFF) / 255.0);
}
static double Ratio(uint32_t a, uint32_t b) { return (std::max(Lum(a), Lum(b)) + 0.05) / (std::min(Lum(a), Lum(b)) + 0.05); }

static void CheckTranslucentReadable() {
    for (int i = 0; i < StyleCount(); ++i) {
        const StyleDef& d = StyleAt(i);
        const Palette p = MakePalette([&] { Appearance a; a.style = i; return a; }());
        if (i == 0) { assert(p.panelAlpha == 1.0f); continue; }   // Classic keeps its look
        assert(p.panelAlpha >= 0.5f && p.panelAlpha <= 1.0f);
        const uint32_t worst = Over(Rgba(255, 255, 255, 40), Over(Rgba(d.primary & 0xFF, (d.primary >> 8) & 0xFF, (d.primary >> 16) & 0xFF, 150), d.backdrop | 0xFF000000u));   // glow peak + glitter
        const uint32_t card = Over(p.panel, worst);
        const uint32_t row = Over(p.row, card);   // translucent rows (Aurora, Storm) are checked as they are drawn
        std::printf("  %-15s panelAlpha %.2f  text/card %.1f  text/row %.1f\n", d.id, p.panelAlpha, Ratio(d.text, card), Ratio(d.text, row));
        std::fflush(stdout);
        assert(Ratio(d.text, card) >= 4.5 && Ratio(d.text, row) >= 4.5);
        assert(d.metrics.elementAlpha == 1.0f ? p.row == d.row : (p.row >> 24) < (d.row >> 24));
    }
}

// ---- Decor stays inside the card -------------------------------------------------------------------------------------
// Every style's panel decor (card, element and toast variants) is rendered into a draw list the way the overlay runs it
// (clipped to the card plus the style's bleed), then rasterised: no visible pixel may lie outside the card's rounded
// shape plus the declared bleed. That catches fills, sheens and sweeps drawn as plain rectangles over rounded corners.
static constexpr float kEdgeTolerance = 3.0f;   // px: a 3 px border is centred on the edge, plus its anti-aliasing fringe

static float RoundedDistance(ImVec2 p, ImVec2 mn, ImVec2 mx, float r) {
    const float cx = (mn.x + mx.x) * 0.5f, cy = (mn.y + mx.y) * 0.5f;
    const float qx = std::fabs(p.x - cx) - ((mx.x - mn.x) * 0.5f - r), qy = std::fabs(p.y - cy) - ((mx.y - mn.y) * 0.5f - r);
    return std::hypot(std::max(qx, 0.0f), std::max(qy, 0.0f)) + std::min(std::max(qx, qy), 0.0f) - r;
}

// Visible pixels (alpha above 5%) of the list at the given probe points, honouring each command's clip rect.
static int CountCovered(const ImDrawList& dl, const std::vector<ImVec2>& probes) {
    int hits = 0;
    for (const ImDrawCmd& cmd : dl.CmdBuffer) {
        for (unsigned i = 0; i + 2 < cmd.ElemCount; i += 3) {
            const ImDrawVert* v[3];
            for (int k = 0; k < 3; ++k) v[k] = &dl.VtxBuffer.Data[cmd.VtxOffset + dl.IdxBuffer.Data[cmd.IdxOffset + i + k]];
            const float minx = std::min({ v[0]->pos.x, v[1]->pos.x, v[2]->pos.x }), maxx = std::max({ v[0]->pos.x, v[1]->pos.x, v[2]->pos.x });
            const float miny = std::min({ v[0]->pos.y, v[1]->pos.y, v[2]->pos.y }), maxy = std::max({ v[0]->pos.y, v[1]->pos.y, v[2]->pos.y });
            const float den = (v[1]->pos.y - v[2]->pos.y) * (v[0]->pos.x - v[2]->pos.x) + (v[2]->pos.x - v[1]->pos.x) * (v[0]->pos.y - v[2]->pos.y);
            if (std::fabs(den) < 1e-6f) continue;
            for (const ImVec2& p : probes) {
                if (p.x < minx || p.x > maxx || p.y < miny || p.y > maxy) continue;
                if (p.x < cmd.ClipRect.x || p.x >= cmd.ClipRect.z || p.y < cmd.ClipRect.y || p.y >= cmd.ClipRect.w) continue;
                const float a = ((v[1]->pos.y - v[2]->pos.y) * (p.x - v[2]->pos.x) + (v[2]->pos.x - v[1]->pos.x) * (p.y - v[2]->pos.y)) / den;
                const float b = ((v[2]->pos.y - v[0]->pos.y) * (p.x - v[2]->pos.x) + (v[0]->pos.x - v[2]->pos.x) * (p.y - v[2]->pos.y)) / den;
                const float c = 1.0f - a - b;
                if (a < 0 || b < 0 || c < 0) continue;
                const float alpha = (a * (v[0]->col >> 24) + b * (v[1]->col >> 24) + c * (v[2]->col >> 24)) / 255.0f;
                if (alpha > 0.05f) ++hits;
            }
        }
    }
    return hits;
}

enum class Kind { Card, Element, Toast };

static DrawPanelDecorFn HookFor(const StyleDef& d, Kind k) {   // what overlay_decor.cpp runs
    DrawPanelDecorFn fn = k == Kind::Toast ? d.hooks.toastDecor : nullptr;
    if (!fn && k == Kind::Element) fn = d.hooks.elementDecor;
    return fn ? fn : d.hooks.panelDecor;
}

static LookCtx MakeLook(const StyleDef& d, const Palette& pal, Kind k, double t, uint32_t seed, bool animate) {
    LookCtx ctx;
    ctx.time = t;
    ctx.primary = d.primary;
    ctx.secondary = d.secondary;
    ctx.animate = animate;
    ctx.pal = &pal;
    ctx.card = k != Kind::Element;
    ctx.element = k == Kind::Element;
    ctx.toast = k == Kind::Toast;
    ctx.seed = seed;
    return ctx;
}

static void Render(ImDrawList& dl, const StyleDef& d, const Palette& pal, Kind k, ImVec2 mn, ImVec2 mx, double t, uint32_t seed, bool animate) {
    dl._ResetForNewFrame();
    dl.PushClipRectFullScreen();
    const LookCtx ctx = MakeLook(d, pal, k, t, seed, animate);
    kit::RunPanelDecor(&dl, HookFor(d, k), mn, mx, d.rounding, ctx, d.metrics.bleed);
}

static uint64_t Digest(const ImDrawList& dl) {
    uint64_t h = 1469598103934665603ull;
    auto mix = [&](const void* p, size_t n) {
        for (size_t i = 0; i < n; ++i) h = (h ^ ((const unsigned char*)p)[i]) * 1099511628211ull;
    };
    for (int i = 0; i < dl.VtxBuffer.Size; ++i) {
        mix(&dl.VtxBuffer.Data[i].pos, sizeof(ImVec2));
        mix(&dl.VtxBuffer.Data[i].col, sizeof(ImU32));
    }
    return h;
}

static void StartFrame() {
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(1920, 1080);
    unsigned char* px = nullptr;
    int w = 0, h = 0;
    io.Fonts->GetTexDataAsRGBA32(&px, &w, &h);
    ImGui::NewFrame();
}

static void CheckShapes() {
    StartFrame();
    ImDrawList dl(ImGui::GetDrawListSharedData());
    const ImVec2 sizes[] = { ImVec2(400, 300), ImVec2(320, 56), ImVec2(120, 36) };
    const double times[] = { 0.0, 3.7, 41.9 };
    const uint32_t seeds[] = { 0, 12345 };
    int failures = 0;
    for (int i = 0; i < StyleCount(); ++i) {
        const StyleDef& d = StyleAt(i);
        const Palette pal = MakePalette([&] { Appearance a; a.style = i; return a; }());
        for (const ImVec2& size : sizes) {
            const ImVec2 mn(100, 100), mx(100 + size.x, 100 + size.y);
            const float r = std::min(d.rounding, std::min(size.x, size.y) * 0.5f), bleed = d.metrics.bleed;
            std::vector<ImVec2> probes;   // pixel centres inside the clip (card + bleed) but outside the allowed shape
            for (float y = mn.y - bleed; y < mx.y + bleed; y += 1.0f)
                for (float x = mn.x - bleed; x < mx.x + bleed; x += 1.0f)
                    if (RoundedDistance(ImVec2(x + 0.5f, y + 0.5f), mn, mx, r) > bleed + kEdgeTolerance) probes.push_back(ImVec2(x + 0.5f, y + 0.5f));
            for (Kind k : { Kind::Card, Kind::Element, Kind::Toast })
                for (double t : times)
                    for (uint32_t seed : seeds) {
                        Render(dl, d, pal, k, mn, mx, t, seed, d.animated);
                        const int hits = CountCovered(dl, probes);
                        if (hits) {
                            std::printf("  %-15s kind %d size %gx%g t %.1f: %d pixels outside the rounded card\n", d.id, (int)k, size.x, size.y, t, hits);
                            ++failures;
                        }
                    }
        }
    }
    ImGui::EndFrame();
    ImGui::DestroyContext();
    assert(failures == 0);
}

static int g_lastVerts = 0;
static int LastVertexCount() { return g_lastVerts; }

// Which effects live where: the scope of every animated effect on cards, elements and toasts.
static uint64_t DigestOf(const char* id, Kind k, double t, uint32_t seed, ImVec2 size = ImVec2(400, 300)) {
    static ImDrawList* dl = new ImDrawList(ImGui::GetDrawListSharedData());
    const int index = StyleIndexById(id);
    assert(index >= 0);
    const StyleDef& d = StyleAt(index);
    const Palette pal = MakePalette([&] { Appearance a; a.style = index; return a; }());
    Render(*dl, d, pal, k, ImVec2(100, 100), ImVec2(100 + size.x, 100 + size.y), t, seed, true);
    g_lastVerts = dl->VtxBuffer.Size;
    return Digest(*dl);
}

static void CheckScopes() {
    StartFrame();
    const ImVec2 row(320, 56), card(400, 300), toast(330, 76);
    auto still = [&](const char* id, Kind k, ImVec2 size) { return DigestOf(id, k, 0.5, 7, size) == DigestOf(id, k, 0.9, 7, size); };
    // Sweeps: Cyberpunk on cards only, Terminal and Matrix on elements only, Holographic on elements and toasts only.
    assert(!still("cyberpunk", Kind::Card, card) && still("cyberpunk", Kind::Element, row));
    assert(still("terminal", Kind::Card, card) && !still("terminal", Kind::Element, row));
    assert(still("matrix", Kind::Card, card) && !still("matrix", Kind::Element, row));
    {   // the foil border always shifts; the sweep is the extra geometry elements and toasts carry
        auto verts = [&](Kind k, ImVec2 size) { DigestOf("holographic", k, 0.9, 7, size); return LastVertexCount(); };
        const int cardVerts = verts(Kind::Card, row);
        assert(verts(Kind::Element, row) > cardVerts && verts(Kind::Toast, row) > cardVerts);
    }
    // Holographic's sweep is global: the same phase whatever the panel's seed.
    assert(DigestOf("holographic", Kind::Element, 5.0, 1, row) == DigestOf("holographic", Kind::Element, 5.0, 99, row));
    // Retro Wave cards carry no horizon lines (nothing moves on them); Space lights its elements only.
    assert(still("retro-wave", Kind::Card, card));
    assert(DigestOf("space", Kind::Card, 3.0, 7, card) != DigestOf("space", Kind::Element, 3.0, 7, card));
    // Aurora and Storm elements do not animate and are translucent; each Aurora card has its own pattern.
    assert(still("aurora", Kind::Element, row) && still("storm", Kind::Element, row));
    assert(!still("aurora", Kind::Card, card));
    for (const char* id : { "aurora", "storm" }) assert(StyleAt(StyleIndexById(id)).metrics.elementAlpha < 0.7f);
    assert(DigestOf("aurora", Kind::Card, 3.0, 1) != DigestOf("aurora", Kind::Card, 3.0, 2) &&
           DigestOf("aurora", Kind::Card, 3.0, 2) != DigestOf("aurora", Kind::Card, 3.0, 3) &&
           DigestOf("aurora", Kind::Card, 3.0, 1) != DigestOf("aurora", Kind::Card, 3.0, 3));
    // The liquid styles no longer sweep a stretched band: the light moves, and the path never repeats.
    for (const char* id : { "liquid-glass", "liquid-glitter" }) {
        assert(!still(id, Kind::Card, card));
        assert(DigestOf(id, Kind::Card, 1.0, 7, card) != DigestOf(id, Kind::Card, 1.0 + 13.7 * 21.3, 7, card));
    }
    ImGui::EndFrame();
    ImGui::DestroyContext();
}

// ---- Settings on disk ------------------------------------------------------------------------------------------------
static std::wstring TempIni(const wchar_t* name) {
    wchar_t dir[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, dir);
    const std::wstring path = std::wstring(dir) + name;
    DeleteFileW(path.c_str());
    return path;
}

// The style tiles of the picker are rounded: no backdrop triangle may reach into the square corners.
static void CheckPreviewCorners() {
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(1920, 1080);
    unsigned char* px = nullptr;
    int w = 0, h = 0;
    io.Fonts->GetTexDataAsRGBA32(&px, &w, &h);
    ImGui::NewFrame();
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const ImVec2 mn(100, 100), mx(260, 190);
    const float r = S(kPreviewRounding);
    for (int i = 0; i < StyleCount(); ++i) {
        const int before = dl->IdxBuffer.Size;
        DrawStylePreview(dl, mn, mx, i, StyleAt(i).primary, StyleAt(i).secondary, true);
        assert(dl->IdxBuffer.Size > before);
        for (const ImDrawCmd& cmd : dl->CmdBuffer)
            for (unsigned k = 0; k < cmd.ElemCount; ++k) {
                if ((int)(cmd.IdxOffset + k) < before) continue;
                const ImVec2 p = dl->VtxBuffer[cmd.VtxOffset + dl->IdxBuffer[cmd.IdxOffset + k]].pos;
                const float dx = std::max({ mn.x + r - p.x, p.x - (mx.x - r), 0.0f });
                const float dy = std::max({ mn.y + r - p.y, p.y - (mx.y - r), 0.0f });
                assert(std::sqrt(dx * dx + dy * dy) <= r + 1.25f);   // 1px of anti-aliasing fringe
            }
    }
    ImGui::EndFrame();
    ImGui::DestroyContext();
}

static void CheckStore() {
    // No file: defaults.
    std::wstring ini = TempIni(L"refix_test_appearance_a.ini");
    Appearance a = LoadAppearance(ini);
    assert(a.style == 0 && a.animated && a.backdropOpacity == 70 && a.cardOpacity == 85 && a.primary == 0 && a.secondary == 0);

    // Round trip, and the old single key is gone afterwards.
    Appearance want;
    want.style = StyleIndexById("aurora");
    want.animated = false;
    want.backdropOpacity = 30;
    want.cardOpacity = 70;
    want.primary = Rgba(1, 2, 3);
    want.secondary = Rgba(250, 251, 252);
    WritePrivateProfileStringW(L"Appearance", L"Opacity", L"55", ini.c_str());
    SaveAppearance(ini, want);
    a = LoadAppearance(ini);
    assert(a.style == want.style && !a.animated && a.backdropOpacity == 30 && a.cardOpacity == 70 && a.primary == want.primary && a.secondary == want.secondary);
    assert((int)GetPrivateProfileIntW(L"Appearance", L"Opacity", -1, ini.c_str()) == -1);
    DeleteFileW(ini.c_str());

    // Out-of-range values are clamped to 0..100 (the card slider keeps its readable floor).
    ini = TempIni(L"refix_test_appearance_b.ini");
    WritePrivateProfileStringW(L"Appearance", L"BackdropOpacity", L"250", ini.c_str());
    WritePrivateProfileStringW(L"Appearance", L"CardOpacity", L"-5", ini.c_str());
    a = LoadAppearance(ini);
    assert(a.backdropOpacity == 100 && a.cardOpacity == kMinCardOpacity);
    WritePrivateProfileStringW(L"Appearance", L"BackdropOpacity", L"-30", ini.c_str());
    assert(LoadAppearance(ini).backdropOpacity == 0);
    DeleteFileW(ini.c_str());

    // Migration: the old "Opacity" seeds both sliders while the new keys are absent, and never overrides a new key.
    ini = TempIni(L"refix_test_appearance_c.ini");
    WritePrivateProfileStringW(L"Appearance", L"Opacity", L"55", ini.c_str());
    a = LoadAppearance(ini);
    assert(a.backdropOpacity == 64 && a.cardOpacity == 47);   // old scale (60/100 defaults) moved to the new one
    WritePrivateProfileStringW(L"Appearance", L"Opacity", L"10", ini.c_str());
    a = LoadAppearance(ini);
    assert(a.backdropOpacity == 12 && a.cardOpacity == 9);
    WritePrivateProfileStringW(L"Appearance", L"BackdropOpacity", L"20", ini.c_str());
    WritePrivateProfileStringW(L"Appearance", L"Opacity", L"80", ini.c_str());
    a = LoadAppearance(ini);
    assert(a.backdropOpacity == 23 && a.cardOpacity == 68);
    // A file saved with the current scale is taken as is.
    WritePrivateProfileStringW(L"Appearance", L"OpacityScale", L"2", ini.c_str());
    a = LoadAppearance(ini);
    assert(a.backdropOpacity == 20 && a.cardOpacity == 80);
    DeleteFileW(ini.c_str());
}

int main() {
    CheckTranslucentReadable();
    uint32_t c = 0;
    assert(ParseHex("2BD4A4", c) && c == Rgba(0x2B, 0xD4, 0xA4));
    assert(ParseHex("#ff8000", c) && FormatHex(c) == "FF8000");
    assert(!ParseHex("12345", c) && !ParseHex("GGGGGG", c) && !ParseHex("", c) && !ParseHex("#1234567", c));
    for (int i = 0; i < StyleCount(); ++i) {
        uint32_t back = 0;
        assert(ParseHex(FormatHex(StyleAt(i).primary), back) && back == (StyleAt(i).primary | 0xFF000000u));
    }

    Appearance wild;
    wild.style = 99;
    wild.backdropOpacity = 500;
    wild.cardOpacity = 500;
    wild.primary = 0x00123456;
    Appearance s = Sanitize(wild);
    assert(s.style == StyleCount() - 1 && s.backdropOpacity == 100 && s.cardOpacity == 100 && Alpha(s.primary) == 255 && s.secondary == 0);
    wild.style = -4;
    wild.backdropOpacity = -9;
    wild.cardOpacity = -9;
    s = Sanitize(wild);
    assert(s.style == 0 && s.backdropOpacity == kMinBackdropOpacity && s.cardOpacity == kMinCardOpacity);

    assert(InkFor(Rgba(255, 255, 255)) == Rgba(10, 14, 18));
    assert(InkFor(Rgba(10, 20, 90)) == Rgba(255, 255, 255));
    assert(InkFor(Rgba(43, 212, 164)) == Rgba(10, 14, 18));

    // Classic is the overlay's original look and the default.
    assert(Appearance().style == 0 && !StyleAt(0).hooks.backdrop && StyleAt(0).metrics.plainBorder && !StyleAt(0).animated);
    Appearance full;   // the defaults: the shipped look (backdrop dimmed to 60% of its alpha)
    const Palette classic = MakePalette(full);
    assert(classic.accent == Rgba(43, 212, 164) && classic.panel == Rgba(18, 22, 29, 242) && classic.backdrop == Rgba(6, 9, 14, 141));
    assert(classic.accentHover == Rgba(72, 227, 182) && classic.accentInk == Rgba(6, 37, 28) && classic.switchOff == Rgba(58, 66, 80));

    int animated = 0;
    for (int i = 0; i < StyleCount(); ++i) {
        const StyleDef& d = StyleAt(i);
        assert(d.nameEn && d.nameEs && d.rounding >= 0);
        const uint32_t all[] = { d.backdrop, d.panel, d.raised, d.row, d.rowHover, d.frame, d.chip, d.border, d.text, d.muted, d.faint, d.primary, d.secondary };
        for (uint32_t col : all) assert(col != 0);
        assert(Alpha(d.primary) == 255 && Alpha(d.secondary) == 255 && d.primary != d.secondary);
        Appearance a;
        a.style = i;
        assert(PrimaryOf(a) == d.primary && SecondaryOf(a) == d.secondary);
        const Palette p = MakePalette(a);
        assert(Alpha(p.panelModal) >= 224 && Alpha(p.popup) >= 224);
        // Readable text: body copy and the accent's ink stay legible on the panel and the accent.
        assert(p.text != p.panel && p.accentInk != p.accent);
        animated += d.animated ? 1 : 0;
        // A custom colour wins over the style's, and 0 gives the style's back.
        a.primary = Rgba(1, 2, 3);
        a.secondary = Rgba(4, 5, 6);
        assert(PrimaryOf(a) == Rgba(1, 2, 3) && SecondaryOf(a) == Rgba(4, 5, 6));
    }
    // Static styles: Classic and Brutalist. The rest animates.
    assert(animated == StyleCount() - 2);

    // The card slider thins the cards but never the modals; the backdrop slider only the backdrop.
    Appearance half = full;
    half.cardOpacity = 50;
    const Palette h = MakePalette(half);
    assert(Alpha(h.panel) < Alpha(classic.panel) && Alpha(h.panel) > 100 && h.panelModal == classic.panelModal && h.backdrop == classic.backdrop);
    assert(Alpha(h.popup) >= 224 && Alpha(h.raised) < Alpha(classic.raised) && h.row == classic.row);
    Appearance dim;
    dim.backdropOpacity = 50;
    const Palette hb = MakePalette(dim);
    assert(Alpha(hb.backdrop) < Alpha(classic.backdrop) && hb.panel == classic.panel);

    // Sliders: 100% is opaque, 0% clear, the defaults keep each style's look, linear between.
    assert(Appearance().backdropOpacity == kDefaultBackdropOpacity && Appearance().cardOpacity == kDefaultCardOpacity);
    assert(OpacityAlpha(0, 70, 0.5f) == 0.0f && OpacityAlpha(100, 70, 0.5f) == 1.0f && std::fabs(OpacityAlpha(70, 70, 0.5f) - 0.5f) < 1e-6f);
    assert(std::fabs(OpacityAlpha(35, 70, 0.5f) - 0.25f) < 1e-6f && std::fabs(OpacityAlpha(85, 70, 0.5f) - 0.75f) < 1e-6f);
    for (int i = 0; i < StyleCount(); ++i) {
        Appearance o;
        o.style = i;
        o.backdropOpacity = o.cardOpacity = 100;
        const Palette on = MakePalette(o);
        assert(Alpha(on.backdrop) == 255 && Alpha(on.panel) == 255 && Alpha(on.raised) == 255);
        o.backdropOpacity = o.cardOpacity = 0;
        const Palette off = MakePalette(o);
        assert(Alpha(off.backdrop) == 0 && Alpha(off.panel) == 0 && Alpha(off.raised) == 0);
        int lastB = 0, lastP = 0;
        for (int pct = 0; pct <= 100; pct += 5) {
            o.backdropOpacity = o.cardOpacity = pct;
            const Palette m = MakePalette(o);
            assert(Alpha(m.backdrop) >= lastB && Alpha(m.panel) >= lastP);
            lastB = Alpha(m.backdrop);
            lastP = Alpha(m.panel);
        }
        const StyleDef& d = StyleAt(i);
        Appearance dflt;
        dflt.style = i;
        assert(Alpha(MakePalette(dflt).backdrop) == (int)((Alpha(d.backdrop) / 255.0f * 0.6f) * 255.0f + 0.5f));
    }

    // Without BLU every style draws as Classic with Classic's colours, same palette as the defaults; BLU on keeps the choice.
    for (int i = 1; i < StyleCount(); ++i) {
        Appearance pick;
        pick.style = i;
        pick.primary = Rgba(200, 40, 40);
        pick.secondary = Rgba(40, 40, 200);
        const Palette lockedLook = MakePalette(refix::overlay::blu::Gate(pick, false));
        const Palette base = MakePalette(Appearance());
        assert(lockedLook.accent == base.accent && lockedLook.secondary == base.secondary && lockedLook.panel == base.panel);
        assert(MakePalette(refix::overlay::blu::Gate(pick, true)).accent == Rgba(200, 40, 40));
    }

    // Animation switches: a static style never animates; an animated one follows the player's choice.
    Appearance st;
    st.style = 0;
    SetCurrent(st);
    assert(!AnimationsOn());
    Appearance an;
    an.style = 2;
    SetCurrent(an);
    assert(AnimationsOn());
    an.animated = false;
    SetCurrent(an);
    assert(!AnimationsOn());

    // Saved style: by id, with the old numeric positions still understood.
    for (int i = 0; i < StyleCount(); ++i) assert(StyleIndexFromSaved(StyleId(i)) == i);
    assert(StyleIndexFromSaved("0") == StyleIndexById("classic") && StyleIndexFromSaved("4") == StyleIndexById("neon"));
    assert(StyleIndexFromSaved("6") == StyleIndexById("steampunk") && StyleIndexFromSaved("12") == StyleIndexById("terminal"));
    assert(StyleIndexFromSaved("13") == -1 && StyleIndexFromSaved("-1") == -1 && StyleIndexFromSaved("nope") == -1 && StyleIndexFromSaved("") == -1);

    CheckRegistry();
    CheckHooks();
    CheckPreviewCorners();
    CheckShapes();
    CheckScopes();
    CheckStore();
    std::puts("test_appearance: ok");
    return 0;
}
