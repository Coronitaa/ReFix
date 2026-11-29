// ReFix Style Lab: a normal window that shows every overlay style live (same theme/decor sources as the game),
// lets the designer tweak colours and vote on each style and colour preset. Votes go to style_lab_votes.ini next to the exe.
// No Steam, no network: i18n, settings and sound are stubbed below.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#include <d3d11.h>
#include <dxgi.h>

#include "../src/imgui/imgui.h"
#include "../src/imgui/imgui_impl_dx11.h"
#include "../src/imgui/imgui_impl_win32.h"
#include "../src/overlay/overlay_appearance.h"
#include "../src/overlay/overlay_color_presets.h"
#include "../src/overlay/overlay_i18n.h"
#include "../src/overlay/overlay_settings.h"
#include "../src/overlay/overlay_sound.h"
#include "../src/overlay/overlay_theme.h"
#include "../src/overlay/styles/style_kit.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

// ---- Stubs for what the overlay normally gets from the game host -------------------------------------------------
namespace refix::overlay {
namespace i18n {
namespace { Lang g_lang = Lang::Es; }
Lang Current() { return g_lang; }
void Set(Lang l) { g_lang = l; }
} // namespace i18n
namespace settings {
const Values& Get() { static Values v; return v; }
} // namespace settings
namespace sound {
void Play(Cue) {}
} // namespace sound
} // namespace refix::overlay

using namespace refix::overlay;

namespace {

constexpr int kMaxNote = 1024;
const char* T(const char* en, const char* es) { return i18n::T(en, es); }

// ---- Votes -------------------------------------------------------------------------------------------------------

enum class Vote { None, Like, No, Modify };
struct Entry { Vote vote = Vote::None; std::string note; };

std::vector<Entry> g_styleVotes, g_presetVotes;
std::wstring g_ini;

std::wstring Widen(const std::string& s) {
    if (s.empty()) return L"";
    std::wstring w((size_t)MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), (int)w.size());
    return w;
}

std::string Narrow(const std::wstring& w) {
    if (w.empty()) return "";
    std::string s((size_t)WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), (int)s.size(), nullptr, nullptr);
    return s;
}

const wchar_t* VoteKey(Vote v) {
    switch (v) {
    case Vote::Like: return L"like";
    case Vote::No: return L"no";
    case Vote::Modify: return L"modify";
    default: return L"";
    }
}

Vote VoteFromKey(const std::wstring& k) { return k == L"like" ? Vote::Like : k == L"no" ? Vote::No : k == L"modify" ? Vote::Modify : Vote::None; }

// Multi-line notes live on one ini line: "\n" -> "\\n", "\\" -> "\\\\".
std::wstring EscapeNote(const std::string& s) {
    std::wstring out;
    for (wchar_t c : Widen(s)) {
        if (c == L'\n') out += L"\\n";
        else if (c == L'\\') out += L"\\\\";
        else if (c != L'\r') out += c;
    }
    return out;
}

std::string UnescapeNote(const std::wstring& s) {
    std::wstring out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == L'\\' && i + 1 < s.size()) { out += s[i + 1] == L'n' ? L'\n' : s[i + 1]; ++i; }
        else out += s[i];
    }
    return Narrow(out);
}

// WritePrivateProfileStringW keeps Unicode only when the file already starts with a UTF-16 BOM (same as profile_store).
void EnsureUnicodeIni() {
    if (GetFileAttributesW(g_ini.c_str()) != INVALID_FILE_ATTRIBUTES) return;
    HANDLE h = CreateFileW(g_ini.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    const WORD bom = 0xFEFF;
    DWORD written = 0;
    WriteFile(h, &bom, sizeof(bom), &written, nullptr);
    CloseHandle(h);
}

std::wstring StyleSection(int i) { return Widen(ui::StyleId(i)); }
std::wstring PresetSection(int i) { return L"preset." + Widen(ui::kColorPresets[i].id); }

void SaveEntry(const std::wstring& section, const Entry& e) {
    EnsureUnicodeIni();
    WritePrivateProfileStringW(section.c_str(), L"Vote", VoteKey(e.vote), g_ini.c_str());
    WritePrivateProfileStringW(section.c_str(), L"Note", EscapeNote(e.note).c_str(), g_ini.c_str());
}

Entry LoadEntry(const std::wstring& section) {
    wchar_t vote[16] = {}, note[4096] = {};
    GetPrivateProfileStringW(section.c_str(), L"Vote", L"", vote, 16, g_ini.c_str());
    GetPrivateProfileStringW(section.c_str(), L"Note", L"", note, 4096, g_ini.c_str());
    Entry e;
    e.vote = VoteFromKey(vote);
    e.note = UnescapeNote(note);
    return e;
}

void LoadVotes() {
    wchar_t exe[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring dir = exe;
    dir.resize(dir.find_last_of(L'\\') + 1);
    g_ini = dir + L"style_lab_votes.ini";
    g_styleVotes.resize((size_t)ui::StyleCount());
    for (int i = 0; i < ui::StyleCount(); ++i) g_styleVotes[(size_t)i] = LoadEntry(StyleSection(i));
    g_presetVotes.resize((size_t)ui::kColorPresetCount);
    for (int i = 0; i < ui::kColorPresetCount; ++i) g_presetVotes[(size_t)i] = LoadEntry(PresetSection(i));
}

// ---- App state ---------------------------------------------------------------------------------------------------

struct Lab {
    int sel = 0;
    bool gallery = false, showModal = false, animated = true;
    int backdropOpacity = 100, cardOpacity = 100;
    uint32_t primary = 0, secondary = 0;   // 0 = the style's own
    int noteFor = -1;
    char note[kMaxNote] = {};
    float scale = 1.0f;
};
Lab g_lab;

ui::Appearance LookFor(int style) {
    ui::Appearance a;
    a.style = style;
    a.animated = g_lab.animated;
    a.backdropOpacity = g_lab.backdropOpacity;
    a.cardOpacity = g_lab.cardOpacity;
    a.primary = g_lab.primary;
    a.secondary = g_lab.secondary;
    return a;
}

ImU32 VoteColor(Vote v) {
    switch (v) {
    case Vote::Like: return ui::color::Online;
    case Vote::No: return ui::color::Danger;
    case Vote::Modify: return ui::color::Star;
    default: return ui::color::Faint;
    }
}

const char* VoteLabel(Vote v) {
    switch (v) {
    case Vote::Like: return T("Like", "Me gusta");
    case Vote::No: return T("No", "No");
    case Vote::Modify: return T("Modify", "Modificar");
    default: return T("Unvoted", "Sin votar");
    }
}

void CastStyleVote(int style, Vote v) {
    Entry& e = g_styleVotes[(size_t)style];
    e.vote = e.vote == v ? Vote::None : v;
    SaveEntry(StyleSection(style), e);
}

void SelectStyle(int i) { g_lab.sel = std::clamp(i, 0, ui::StyleCount() - 1); }

void Label(ImDrawList* dl, ImFont* font, ImVec2 pos, ImU32 col, const char* text) { dl->AddText(font, font->FontSize, pos, col, text); }

// Status chip: rounded pill with the vote name, right edge at `right`.
void VoteChip(ImDrawList* dl, ImVec2 right, Vote v) {
    ImFont* f = ui::F().caption;
    const char* text = VoteLabel(v);
    const ImVec2 ts = f->CalcTextSizeA(f->FontSize, FLT_MAX, 0, text);
    const float padX = ui::S(8), h = ts.y + ui::S(4);
    const ImVec2 p0(right.x - ts.x - padX * 2, right.y - h * 0.5f), p1(right.x, right.y + h * 0.5f);
    dl->AddRectFilled(p0, p1, ui::Fade(VoteColor(v), 0.18f), h * 0.5f);
    Label(dl, f, ImVec2(p0.x + padX, p0.y + ui::S(2)), VoteColor(v), text);
}

// ---- The mock overlay --------------------------------------------------------------------------------------------

constexpr float kMargin = 18.0f, kBarH = 52.0f;

void DrawTopBar(ImDrawList* dl, ImVec2 p0, ImVec2 p1) {
    const ui::Fonts& f = ui::F();
    ui::DrawPanel(dl, p0, p1, ui::color::Panel, ui::S(12) * ui::RoundScale(), false);
    const float cy = (p0.y + p1.y) * 0.5f;
    ui::GlyphCentered(dl, f.body, ui::S(22), ImVec2(p0.x + ui::S(30), cy), ui::color::Accent, ui::icon::Game);
    Label(dl, f.heading, ImVec2(p0.x + ui::S(54), cy - f.heading->FontSize * 0.5f), ui::color::Text, "Lethal Company");
    Label(dl, f.body, ImVec2(p0.x + ui::S(260), cy - f.body->FontSize * 0.5f), ui::color::Muted, "21:47");
    const char* name = T("Valen", "Valen");
    const ImVec2 ts = f.strong->CalcTextSizeA(f.strong->FontSize, FLT_MAX, 0, name);
    const float chipW = ts.x + ui::S(64), x0 = p1.x - chipW - ui::S(12);
    dl->AddRectFilled(ImVec2(x0, cy - ui::S(18)), ImVec2(x0 + chipW, cy + ui::S(18)), ui::color::Row, ui::S(18));
    ui::DrawAvatar(dl, ImVec2(x0 + ui::S(18), cy), ui::S(14), ui::AvatarRef{ 4 });
    Label(dl, f.strong, ImVec2(x0 + ui::S(40), cy - ts.y * 0.5f), ui::color::Text, name);
}

void DrawCommunityTile(ImDrawList* dl, ImVec2 p0, ImVec2 size, const char* glyph, const char* label, int id) {
    ImGui::SetCursorScreenPos(p0);
    ImGui::PushID(id);
    ui::NavButton("##tile", size);
    const bool hover = ImGui::IsItemHovered();
    ImGui::PopID();
    const ImVec2 p1(p0.x + size.x, p0.y + size.y);
    ui::DrawPanel(dl, p0, p1, hover ? ui::color::RowHover : ui::color::Row, ui::S(12) * ui::RoundScale(), false);
    ui::GlyphCentered(dl, ui::F().body, ui::S(20), ImVec2(p0.x + ui::S(24), p0.y + size.y * 0.5f), ui::color::Accent, glyph);
    Label(dl, ui::F().body, ImVec2(p0.x + ui::S(46), p0.y + (size.y - ui::F().body->FontSize) * 0.5f), ui::color::Text, label);
}

void DrawCommunityCard(ImVec2 pos, ImVec2 size) {
    ui::BeginCard("##comm", pos, size);
    ui::SectionLabel(T("Community hub", "Centro de la comunidad"));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const float gap = ui::S(10), w = (ImGui::GetContentRegionAvail().x - gap) * 0.5f, h = ui::S(46);
    const char* glyphs[] = { ui::icon::Chat, ui::icon::Guides, ui::icon::Workshop, ui::icon::News };
    const char* labels[] = { T("Discussions", "Debates"), T("Guides", "Guías"), "Workshop", T("News", "Noticias") };
    for (int i = 0; i < 4; ++i)
        DrawCommunityTile(dl, ImVec2(origin.x + (i % 2) * (w + gap), origin.y + ui::S(8) + (i / 2) * (h + gap)), ImVec2(w, h), glyphs[i], labels[i], i);
    ui::EndCard();
}

void DrawAchievementsCard(ImVec2 pos, ImVec2 size) {
    ui::BeginCard("##ach", pos, size);
    ui::SectionLabel(T("Achievements", "Logros"), 12);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ui::Fonts& f = ui::F();
    ImVec2 p = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x, barH = ui::S(10);
    p.y += ui::S(8);
    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + barH), ui::color::Frame, barH * 0.5f);
    dl->AddRectFilled(p, ImVec2(p.x + w * 0.4f, p.y + barH), ui::color::Accent, barH * 0.5f);
    Label(dl, f.caption, ImVec2(p.x, p.y + barH + ui::S(6)), ui::color::Muted, "12 / 30  (40%)");
    float y = p.y + barH + ui::S(34);
    const char* names[] = { T("First steps", "Primeros pasos"), T("Scrap collector", "Recolector de chatarra"), T("Survivor", "Superviviente") };
    for (int i = 0; i < 3 && y + ui::S(44) < ImGui::GetWindowPos().y + ImGui::GetWindowSize().y; ++i, y += ui::S(52)) {
        ui::DrawPanel(dl, ImVec2(p.x, y), ImVec2(p.x + w, y + ui::S(44)), ui::color::Row, ui::S(10) * ui::RoundScale(), false);
        ui::GlyphCentered(dl, f.body, ui::S(20), ImVec2(p.x + ui::S(24), y + ui::S(22)), i == 2 ? ui::color::Faint : ui::color::Star, ui::icon::Trophy);
        Label(dl, f.body, ImVec2(p.x + ui::S(46), y + ui::S(13)), i == 2 ? ui::color::Muted : ui::color::Text, names[i]);
    }
    ImGui::SetCursorScreenPos(ImVec2(p.x, std::max(y, p.y + ui::S(120))));
    ui::PrimaryButton(T("See all", "Ver todos"), ImVec2(ui::S(120), ui::S(34)));
    ui::EndCard();
}

void DrawPlayersCard(ImVec2 pos, ImVec2 size) {
    ui::BeginCard("##players", pos, size);
    ui::SectionLabel(T("Players on the LAN", "Jugadores en la LAN"), 4);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ui::Fonts& f = ui::F();
    const char* names[] = { "Marta", "Dani_92", "Lucía", "Pablo" };
    const char* status[] = { T("In game", "En partida"), T("Online", "En línea"), T("In game", "En partida"), T("Online", "En línea") };
    ImVec2 p = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x, rowH = ui::S(62);
    p.y += ui::S(8);
    for (int i = 0; i < 4; ++i) {
        const float y = p.y + i * (rowH + ui::S(8));
        ui::DrawPanel(dl, ImVec2(p.x, y), ImVec2(p.x + w, y + rowH), ui::color::Row, ui::S(12) * ui::RoundScale(), false);
        ui::DrawAvatar(dl, ImVec2(p.x + ui::S(32), y + rowH * 0.5f), ui::S(20), ui::AvatarRef{ i * 3 });
        Label(dl, f.strong, ImVec2(p.x + ui::S(64), y + ui::S(11)), ui::color::Text, names[i]);
        Label(dl, f.caption, ImVec2(p.x + ui::S(64), y + ui::S(34)), i % 2 ? ui::color::Online : ui::color::InGame, status[i]);
        ImGui::SetCursorScreenPos(ImVec2(p.x + w - ui::S(104), y + (rowH - ui::S(34)) * 0.5f));
        ImGui::PushID(i);
        if (i % 2 == 0) ui::PrimaryButton(T("Join", "Unirse"), ImVec2(ui::S(92), ui::S(34)));
        else ui::SecondaryButton(T("Invite", "Invitar"), ImVec2(ui::S(92), ui::S(34)));
        ImGui::PopID();
    }
    ui::EndCard();
}

// The achievement toast, in its own transparent child so it sits above the cards and its shadow is not cut.
void DrawToast(ImVec2 mx) {
    const float pad = ui::S(16), w = ui::S(330), h = ui::S(76);
    const ImVec2 pos(mx.x - ui::S(kMargin) - w - pad, mx.y - ui::S(kMargin) - h - pad);
    ImGui::SetCursorScreenPos(pos);
    ImGui::BeginChild("##toast", ImVec2(w + pad * 2, h + pad * 2), ImGuiChildFlags_None,
                      ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoInputs);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p0(pos.x + pad, pos.y + pad), p1(p0.x + w, p0.y + h);
    ui::ToastCard(dl, p0, p1, ui::color::PanelRaised);
    const ui::Fonts& f = ui::F();
    dl->AddCircleFilled(ImVec2(p0.x + ui::S(36), p0.y + h * 0.5f), ui::S(22), ui::Fade(ui::color::Star, 0.2f), 32);
    ui::GlyphCentered(dl, f.body, ui::S(26), ImVec2(p0.x + ui::S(36), p0.y + h * 0.5f), ui::color::Star, ui::icon::Trophy);
    Label(dl, f.strong, ImVec2(p0.x + ui::S(70), p0.y + ui::S(16)), ui::color::Text, T("Achievement unlocked", "Logro desbloqueado"));
    Label(dl, f.caption, ImVec2(p0.x + ui::S(70), p0.y + ui::S(42)), ui::color::Muted, T("Scrap collector", "Recolector de chatarra"));
    ImGui::EndChild();
}

void DrawModal(ImVec2 mn, ImVec2 mx) {
    ImGui::GetWindowDrawList()->AddRectFilled(mn, mx, IM_COL32(0, 0, 0, 130));
    const ImVec2 size(ui::S(400), ui::S(210)), pos((mn.x + mx.x - size.x) * 0.5f, (mn.y + mx.y - size.y) * 0.5f);
    ui::BeginCard("##modal", pos, size, 24.0f);
    ImGui::PushFont(ui::F().heading);
    ui::TextColored(ui::color::Text, T("Leave the room?", "¿Salir de la sala?"));
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(0, ui::S(6)));
    ImGui::PushTextWrapPos(0.0f);
    ui::TextColored(ui::color::Muted, T("Your friends will keep playing without you.", "Tus amigos seguirán jugando sin ti."));
    ImGui::PopTextWrapPos();
    ImGui::SetCursorScreenPos(ImVec2(pos.x + ui::S(24), pos.y + size.y - ui::S(24) - ui::S(38)));
    if (ui::PrimaryButton(T("Leave", "Salir"), ImVec2(ui::S(120), ui::S(38)))) g_lab.showModal = false;
    ImGui::SameLine();
    if (ui::SecondaryButton(T("Stay", "Quedarme"), ImVec2(ui::S(120), ui::S(38)))) g_lab.showModal = false;
    ui::EndCard();
}

// The whole overlay in the style currently applied, inside [mn, mx] (the window draw list must be the mock's).
void DrawMock(ImVec2 mn, ImVec2 mx) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ui::DrawBackdrop(dl, mn, mx, false);
    const float m = ui::S(kMargin), bar = ui::S(kBarH);
    DrawTopBar(dl, ImVec2(mn.x + m, mn.y + m), ImVec2(mx.x - m, mn.y + m + bar));
    const float top = mn.y + m + bar + ui::S(16), h = mx.y - m - top, gap = ui::S(16);
    const float leftW = std::clamp((mx.x - mn.x) * 0.34f, ui::S(260), ui::S(380));
    const float commH = ui::S(196);
    DrawCommunityCard(ImVec2(mn.x + m, top), ImVec2(leftW, commH));
    DrawAchievementsCard(ImVec2(mn.x + m, top + commH + gap), ImVec2(leftW, std::max(ui::S(160), h - commH - gap)));
    const float px = mn.x + m + leftW + gap;
    DrawPlayersCard(ImVec2(px, top), ImVec2(mx.x - m - px, h));
    DrawToast(mx);
    if (g_lab.showModal) DrawModal(mn, mx);
}

// Medium mock for the gallery: backdrop, one card with a bar and two buttons (drawn, not widgets), and a toast.
void DrawMiniMock(ImVec2 mn, ImVec2 mx) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ui::Fonts& f = ui::F();
    dl->PushClipRect(mn, mx, true);
    ui::DrawBackdrop(dl, mn, mx, false);
    const float m = ui::S(14), w = mx.x - mn.x, h = mx.y - mn.y;
    const ImVec2 c0(mn.x + m, mn.y + m), c1(mn.x + w * 0.62f, mx.y - m - h * 0.12f);
    ui::DrawPanel(dl, c0, c1, ui::color::Panel, ui::S(14) * ui::RoundScale(), true);
    Label(dl, f.strong, ImVec2(c0.x + ui::S(14), c0.y + ui::S(12)), ui::color::Text, T("Achievements", "Logros"));
    const float bw = c1.x - c0.x - ui::S(28), by = c0.y + ui::S(44);
    dl->AddRectFilled(ImVec2(c0.x + ui::S(14), by), ImVec2(c0.x + ui::S(14) + bw, by + ui::S(8)), ui::color::Frame, ui::S(4));
    dl->AddRectFilled(ImVec2(c0.x + ui::S(14), by), ImVec2(c0.x + ui::S(14) + bw * 0.4f, by + ui::S(8)), ui::color::Accent, ui::S(4));
    const float ry = by + ui::S(22);
    ui::DrawPanel(dl, ImVec2(c0.x + ui::S(14), ry), ImVec2(c1.x - ui::S(14), ry + ui::S(34)), ui::color::Row, ui::S(10) * ui::RoundScale(), false);
    const float y2 = c1.y - ui::S(14) - ui::S(28);
    dl->AddRectFilled(ImVec2(c0.x + ui::S(14), y2), ImVec2(c0.x + ui::S(104), y2 + ui::S(28)), ui::color::Accent, ui::S(14));
    dl->AddRectFilled(ImVec2(c0.x + ui::S(112), y2), ImVec2(c0.x + ui::S(202), y2 + ui::S(28)), ui::color::Row, ui::S(14));
    const ImVec2 t0(mx.x - m - ui::S(190), mx.y - m - ui::S(54)), t1(mx.x - m, mx.y - m);
    ui::ToastCard(dl, t0, t1, ui::color::PanelRaised);
    Label(dl, f.caption, ImVec2(t0.x + ui::S(14), t0.y + ui::S(10)), ui::color::Text, T("Achievement unlocked", "Logro desbloqueado"));
    Label(dl, f.caption, ImVec2(t0.x + ui::S(14), t0.y + ui::S(30)), ui::color::Muted, "Scrap collector");
    dl->PopClipRect();
}

// ---- Chrome: list, centre, controls ------------------------------------------------------------------------------

void DrawList(float w, float h) {
    ImGui::BeginChild("##list", ImVec2(w, h), ImGuiChildFlags_None, ImGuiWindowFlags_NoBackground);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImGui::PushFont(ui::F().heading);
    ui::TextColored(ui::color::Text, "ReFix Style Lab");
    ImGui::PopFont();
    ui::SectionLabel(T("Styles", "Estilos"), ui::StyleCount());
    ImGui::Dummy(ImVec2(0, ui::S(4)));
    const float rowH = ui::S(44), rw = ImGui::GetContentRegionAvail().x;
    for (int i = 0; i < ui::StyleCount(); ++i) {
        const ImVec2 p = ImGui::GetCursorScreenPos();
        ImGui::PushID(i);
        if (ui::NavButton("##row", ImVec2(rw, rowH))) SelectStyle(i);
        const bool hover = ImGui::IsItemHovered();
        ImGui::PopID();
        const bool sel = i == g_lab.sel;
        dl->AddRectFilled(p, ImVec2(p.x + rw, p.y + rowH), sel ? ui::color::AccentSoft : hover ? ui::color::RowHover : ui::color::Row, ui::S(10));
        if (sel) dl->AddRect(p, ImVec2(p.x + rw, p.y + rowH), ui::color::AccentLine, ui::S(10), 0, ui::S(1.5f));
        const ui::StyleDef& d = ui::StyleAt(i);
        Label(dl, ui::F().strong, ImVec2(p.x + ui::S(12), p.y + ui::S(5)), ui::color::Text, T(d.nameEn, d.nameEs));
        VoteChip(dl, ImVec2(p.x + rw - ui::S(10), p.y + rowH - ui::S(14)), g_styleVotes[(size_t)i].vote);
        ImGui::Dummy(ImVec2(0, ui::S(4)));
    }
    ImGui::EndChild();
}

void DrawCenter(ImVec2 pos, ImVec2 size) {
    ImGui::SetCursorScreenPos(pos);
    ImGui::BeginChild("##mock", size, ImGuiChildFlags_None, ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ui::ApplyLook(LookFor(g_lab.sel), g_lab.scale);
    DrawMock(pos, ImVec2(pos.x + size.x, pos.y + size.y));
    ImGui::EndChild();
}

void DrawGallery(ImVec2 pos, ImVec2 size) {
    ImGui::SetCursorScreenPos(pos);
    ImGui::BeginChild("##gallery", size, ImGuiChildFlags_None, ImGuiWindowFlags_NoBackground);
    const float gap = ui::S(12), cols = 3, tw = (size.x - gap * (cols + 1)) / cols, th = (size.y - gap * 3) * 0.5f;
    for (int i = 0; i < ui::StyleCount(); ++i) {
        const ImVec2 p(pos.x + gap + (i % 3) * (tw + gap), pos.y + gap + (i / 3) * (th + gap) - ImGui::GetScrollY());
        ImGui::SetCursorScreenPos(p);
        ImGui::PushID(i);
        const bool clicked = ImGui::InvisibleButton("##tile", ImVec2(tw, th));
        ImGui::PopID();
        if (p.y + th < pos.y || p.y > pos.y + size.y) continue;   // scrolled out of view: nothing to draw
        ui::ApplyLook(LookFor(i), g_lab.scale);
        DrawMiniMock(p, ImVec2(p.x + tw, p.y + th));
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ui::StyleDef& d = ui::StyleAt(i);
        dl->AddRectFilled(p, ImVec2(p.x + tw, p.y + ui::S(24)), IM_COL32(0, 0, 0, 150));
        Label(dl, ui::F().caption, ImVec2(p.x + ui::S(8), p.y + ui::S(3)), IM_COL32(255, 255, 255, 255), T(d.nameEn, d.nameEs));
        VoteChip(dl, ImVec2(p.x + tw - ui::S(8), p.y + ui::S(12)), g_styleVotes[(size_t)i].vote);
        if (i == g_lab.sel) dl->AddRect(p, ImVec2(p.x + tw, p.y + th), IM_COL32(255, 255, 255, 220), 0, 0, ui::S(2));
        if (clicked) { SelectStyle(i); g_lab.gallery = false; }
    }
    ImGui::SetCursorScreenPos(ImVec2(pos.x, pos.y + gap + ((ui::StyleCount() + 2) / 3) * (th + gap) - ImGui::GetScrollY()));
    ImGui::Dummy(ImVec2(1, 1));
    ImGui::EndChild();
}

bool VoteButton(const char* label, Vote v, Vote current, float w) {
    ImGui::PushID((int)v);
    const ImVec2 size(w, ui::S(40));
    const bool hit = v == current ? ui::PrimaryButton(label, size) : ui::SecondaryButton(label, size);
    ImGui::PopID();
    return hit;
}

void DrawVoting() {
    ui::SectionLabel(T("Vote", "Votación"));
    const float w = ImGui::GetContentRegionAvail().x, bw = (w - ui::S(16)) / 3;
    const Vote cur = g_styleVotes[(size_t)g_lab.sel].vote;
    const char* labels[] = { T("1  Like", "1  Me gusta"), T("2  No", "2  No"), T("3  Modify", "3  Modificar") };
    const Vote votes[] = { Vote::Like, Vote::No, Vote::Modify };
    for (int i = 0; i < 3; ++i) {
        if (i) ImGui::SameLine(0, ui::S(8));
        if (VoteButton(labels[i], votes[i], cur, bw)) CastStyleVote(g_lab.sel, votes[i]);
    }
    if (g_lab.noteFor != g_lab.sel) {
        snprintf(g_lab.note, sizeof(g_lab.note), "%s", g_styleVotes[(size_t)g_lab.sel].note.c_str());
        g_lab.noteFor = g_lab.sel;
    }
    ImGui::Dummy(ImVec2(0, ui::S(6)));
    ImGui::SetNextItemWidth(w);
    if (ImGui::InputTextMultiline("##note", g_lab.note, sizeof(g_lab.note), ImVec2(w, ui::S(110)))) {
        g_styleVotes[(size_t)g_lab.sel].note = g_lab.note;
        SaveEntry(StyleSection(g_lab.sel), g_styleVotes[(size_t)g_lab.sel]);
    }
    if (!g_lab.note[0] && !ImGui::IsItemActive()) {
        const ImVec2 r = ImGui::GetItemRectMin();
        ImGui::GetWindowDrawList()->AddText(ImVec2(r.x + ui::S(12), r.y + ui::S(9)), ui::color::Faint, T("What would you change?", "¿Qué cambiarías?"));
    }
}

// Two dots for a pair, a gradient chip for a gradient preset.
void PresetSwatch(ImDrawList* dl, ImVec2 p, const ui::ColorPreset& c) {
    const float d = ui::S(26);
    if (c.gradient) {
        const int first = dl->VtxBuffer.Size;
        dl->AddRectFilled(p, ImVec2(p.x + d * 1.6f, p.y + d), IM_COL32_WHITE, d * 0.5f);
        for (int i = first; i < dl->VtxBuffer.Size; ++i) {
            const float t = std::clamp((dl->VtxBuffer[i].pos.x - p.x) / (d * 1.6f), 0.0f, 1.0f);
            dl->VtxBuffer[i].col = ui::kit::Mix(c.primary, c.secondary, t);
        }
    } else {
        dl->AddCircleFilled(ImVec2(p.x + d * 0.5f, p.y + d * 0.5f), d * 0.5f, c.primary, 24);
        dl->AddCircleFilled(ImVec2(p.x + d * 1.1f, p.y + d * 0.5f), d * 0.5f, c.secondary, 24);
    }
}

void DrawPresets() {
    ui::SectionLabel(T("Colour presets", "Combinaciones de color"), ui::kColorPresetCount);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float w = ImGui::GetContentRegionAvail().x, rowH = ui::S(40);
    for (int i = 0; i < ui::kColorPresetCount; ++i) {
        const ui::ColorPreset& c = ui::kColorPresets[i];
        const ImVec2 p = ImGui::GetCursorScreenPos();
        ImGui::PushID(i);
        if (ui::NavButton("##preset", ImVec2(w - ui::S(112), rowH))) { g_lab.primary = c.primary; g_lab.secondary = c.secondary; }
        const bool hover = ImGui::IsItemHovered();
        PresetSwatch(dl, ImVec2(p.x + ui::S(6), p.y + ui::S(7)), c);
        Label(dl, ui::F().caption, ImVec2(p.x + ui::S(70), p.y + (rowH - ui::F().caption->FontSize) * 0.5f), hover ? ui::color::Text : ui::color::Muted, T(c.nameEn, c.nameEs));
        Entry& e = g_presetVotes[(size_t)i];
        const char* glyphs[] = { ui::icon::Check, ui::icon::Close, ui::icon::Edit };
        const Vote votes[] = { Vote::Like, Vote::No, Vote::Modify };
        for (int k = 0; k < 3; ++k) {
            ImGui::SetCursorScreenPos(ImVec2(p.x + w - ui::S(108) + k * ui::S(36), p.y + (rowH - ui::S(32)) * 0.5f));
            const ImU32 tint = e.vote == votes[k] ? VoteColor(votes[k]) : ui::color::Faint;
            if (ui::IconButton(VoteLabel(votes[k]), glyphs[k], VoteLabel(votes[k]), tint, true, ui::S(32))) {
                e.vote = e.vote == votes[k] ? Vote::None : votes[k];
                SaveEntry(PresetSection(i), e);
            }
        }
        ImGui::PopID();
        ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + rowH + ui::S(2)));
    }
}

bool ColorPick(const char* id, const char* label, uint32_t* custom, uint32_t shipped) {
    ImVec4 c = ImGui::ColorConvertU32ToFloat4(*custom ? *custom : shipped);
    float rgb[3] = { c.x, c.y, c.z };
    ui::TextColored(ui::color::Muted, label);
    ImGui::SameLine(ui::S(150));
    if (!ImGui::ColorEdit3(id, rgb, ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_NoLabel)) return false;
    *custom = ImGui::ColorConvertFloat4ToU32(ImVec4(rgb[0], rgb[1], rgb[2], 1.0f)) | 0xFF000000u;
    return true;
}

void DrawControls(float w, float h) {
    ImGui::BeginChild("##controls", ImVec2(w, h), ImGuiChildFlags_None, ImGuiWindowFlags_NoBackground);
    const ui::StyleDef& d = ui::StyleAt(g_lab.sel);
    ImGui::PushFont(ui::F().heading);
    ui::TextColored(ui::color::Text, T(d.nameEn, d.nameEs));
    ImGui::PopFont();
    ImGui::SameLine(w - ui::S(150));
    if (ui::SecondaryButton(i18n::Spanish() ? "ES -> EN" : "EN -> ES", ImVec2(ui::S(80), ui::S(30)))) i18n::Set(i18n::Spanish() ? i18n::Lang::En : i18n::Lang::Es);
    ImGui::Dummy(ImVec2(0, ui::S(8)));
    DrawVoting();
    ImGui::Dummy(ImVec2(0, ui::S(12)));
    ui::SectionLabel(T("Preview", "Vista previa"));
    ImGui::Checkbox(T("Animated effects", "Efectos animados"), &g_lab.animated);
    ImGui::Checkbox(T("Show modal", "Mostrar modal"), &g_lab.showModal);
    if (ImGui::Checkbox(T("Gallery (G)", "Galería (G)"), &g_lab.gallery)) {}
    ui::SliderRow("##backdropOpacity", T("Backdrop opacity", "Opacidad del fondo"), g_lab.backdropOpacity, ui::kMinBackdropOpacity, 100);
    ui::SliderRow("##cardOpacity", T("Card opacity", "Opacidad de las tarjetas"), g_lab.cardOpacity, ui::kMinCardOpacity, 100);
    ColorPick("##pri", T("Primary", "Principal"), &g_lab.primary, d.primary);
    ColorPick("##sec", T("Secondary", "Secundario"), &g_lab.secondary, d.secondary);
    if (g_lab.primary || g_lab.secondary) {
        if (ui::LinkButton(T("Use style colours", "Usar colores del estilo"))) g_lab.primary = g_lab.secondary = 0;
    }
    ImGui::Dummy(ImVec2(0, ui::S(10)));
    DrawPresets();
    ImGui::EndChild();
}

void HandleKeys() {
    if (ImGui::GetIO().WantTextInput) return;
    if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) SelectStyle(g_lab.sel - 1);
    if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) SelectStyle(g_lab.sel + 1);
    if (ImGui::IsKeyPressed(ImGuiKey_1, false)) CastStyleVote(g_lab.sel, Vote::Like);
    if (ImGui::IsKeyPressed(ImGuiKey_2, false)) CastStyleVote(g_lab.sel, Vote::No);
    if (ImGui::IsKeyPressed(ImGuiKey_3, false)) CastStyleVote(g_lab.sel, Vote::Modify);
    if (ImGui::IsKeyPressed(ImGuiKey_G, false)) g_lab.gallery = !g_lab.gallery;
}

void DrawLab(ImVec2 display) {
    ImGui::GetBackgroundDrawList()->AddRectFilled(ImVec2(0, 0), display, IM_COL32(13, 16, 21, 255));
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(display);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::Begin("##lab", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground);
    ImGui::PopStyleVar();
    const float listW = ui::S(270), ctrlW = ui::S(360), pad = ui::S(12);
    const float centerW = std::max(display.x - listW - ctrlW, 200.0f);
    ui::ApplyLook(ui::Appearance(), g_lab.scale);   // chrome stays Classic whatever style is being judged
    ImGui::SetCursorScreenPos(ImVec2(pad, pad));
    DrawList(listW - pad * 2, display.y - pad * 2);
    ImGui::SetCursorScreenPos(ImVec2(display.x - ctrlW + pad, pad));
    DrawControls(ctrlW - pad * 2, display.y - pad * 2);
    HandleKeys();
    if (g_lab.gallery) DrawGallery(ImVec2(listW, 0), ImVec2(centerW, display.y));
    else DrawCenter(ImVec2(listW, 0), ImVec2(centerW, display.y));
    ImGui::End();
}

// ---- Win32 + DX11 ------------------------------------------------------------------------------------------------

ID3D11Device* g_dev = nullptr;
ID3D11DeviceContext* g_ctx = nullptr;
IDXGISwapChain* g_swap = nullptr;
ID3D11RenderTargetView* g_rtv = nullptr;

void MakeTarget() {
    ID3D11Texture2D* back = nullptr;
    g_swap->GetBuffer(0, IID_PPV_ARGS(&back));
    if (!back) return;
    g_dev->CreateRenderTargetView(back, nullptr, &g_rtv);
    back->Release();
}

void DropTarget() {
    if (g_rtv) { g_rtv->Release(); g_rtv = nullptr; }
}

bool CreateDevice(HWND hwnd) {
    DXGI_SWAP_CHAIN_DESC sd = {};
    sd.BufferCount = 2;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hwnd;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
    const D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0 };
    D3D_FEATURE_LEVEL got;
    HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, levels, 2, D3D11_SDK_VERSION, &sd, &g_swap, &g_dev, &got, &g_ctx);
    if (FAILED(hr))
        hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, levels, 2, D3D11_SDK_VERSION, &sd, &g_swap, &g_dev, &got, &g_ctx);
    if (FAILED(hr)) return false;
    MakeTarget();
    return true;
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (ImGui::GetCurrentContext() && ImGui_ImplWin32_WndProcHandler(hwnd, msg, wp, lp)) return 1;
    if (msg == WM_SIZE && g_swap && wp != SIZE_MINIMIZED) {
        DropTarget();
        g_swap->ResizeBuffers(0, LOWORD(lp), HIWORD(lp), DXGI_FORMAT_UNKNOWN, 0);
        MakeTarget();
        return 0;
    }
    if (msg == WM_DESTROY) { PostQuitMessage(0); return 0; }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void Frame(HWND hwnd) {
    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();
    DrawLab(ImGui::GetIO().DisplaySize);
    ImGui::Render();
    const float clear[4] = { 0.05f, 0.06f, 0.08f, 1.0f };
    g_ctx->OMSetRenderTargets(1, &g_rtv, nullptr);
    g_ctx->ClearRenderTargetView(g_rtv, clear);
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    g_swap->Present(1, 0);
    (void)hwnd;
}

} // namespace

// Optional "--style N" and "--gallery" so a style can be opened straight away (screenshots, scripts).
static void ApplyCommandLine() {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    for (int i = 1; argv && i < argc; ++i) {
        if (std::wstring(argv[i]) == L"--style" && i + 1 < argc) SelectStyle(_wtoi(argv[++i]));
        else if (std::wstring(argv[i]) == L"--gallery") g_lab.gallery = true;
        else if (std::wstring(argv[i]) == L"--modal") g_lab.showModal = true;
    }
    if (argv) LocalFree(argv);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int) {
    ImGui_ImplWin32_EnableDpiAwareness();
    WNDCLASSEXW wc = { sizeof(wc), CS_CLASSDC, WndProc, 0, 0, inst, nullptr, LoadCursor(nullptr, IDC_ARROW), nullptr, nullptr, L"ReFixStyleLab", nullptr };
    RegisterClassExW(&wc);
    HWND hwnd = CreateWindowW(wc.lpszClassName, L"ReFix Style Lab", WS_OVERLAPPEDWINDOW, 100, 60, 1600, 900, nullptr, nullptr, inst, nullptr);
    if (!hwnd || !CreateDevice(hwnd)) return 1;
    ShowWindow(hwnd, SW_SHOWDEFAULT);
    UpdateWindow(hwnd);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    ImGui_ImplWin32_Init(hwnd);
    ImGui_ImplDX11_Init(g_dev, g_ctx);
    g_lab.scale = ImGui_ImplWin32_GetDpiScaleForHwnd(hwnd);
    ui::BuildFonts(g_lab.scale);
    ui::ApplyLook(ui::Appearance(), g_lab.scale);
    LoadVotes();
    ApplyCommandLine();

    MSG msg = {};
    while (msg.message != WM_QUIT) {
        if (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
            continue;
        }
        if (IsIconic(hwnd)) { Sleep(50); continue; }
        Frame(hwnd);
    }
    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    DropTarget();
    return 0;
}
