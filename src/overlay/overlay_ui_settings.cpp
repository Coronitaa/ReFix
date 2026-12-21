// Settings modal of the overlay (gear in the top bar). A sidebar of sections (notifications, sound, language,
// performance, profile sync) and the chosen section on the right. Each row is one switch with a plain
// explanation; changes save at once (overlay_settings.cpp).
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "../lan_core/refix_vpn_discovery.h"
#include "../lan_core/refix_lan_core.h"
#include "overlay_app.h"
#include "nvidia_reflex_block.h"
#include "overlay_i18n.h"
#include "overlay_ini_editor.h"
#include "overlay_settings.h"
#include "overlay_settings_widgets.h"
#include "overlay_sound.h"
#include "overlay_sound_wav.h"
#include "overlay_ui_appearance.h"
#include "overlay_ui_blu.h"
#include "blu_keys.h"
#include "blu_license.h"
#include "overlay_ui_settings_sound.h"
#include "overlay_text.h"
#include "profile_sync.h"
#include "cloud_account.h"
#include "../unreal_steam_emu.h"

#include <algorithm>
#include <cmath>
#include <tuple>

namespace refix::overlay {
namespace {

constexpr float kWidth = 920.0f;
constexpr float kMaxHeight = 680.0f;
constexpr float kHeaderH = 64.0f;
constexpr float kSidebarW = 224.0f;
constexpr float kNavItemH = 40.0f;
constexpr float kMarginX = 56.0f;
constexpr float kMarginY = 40.0f;
constexpr float kRowPad = 14.0f;
constexpr float kRowGap = 6.0f;
constexpr float kSwitchW = 46.0f;
constexpr float kSwitchH = 26.0f;
constexpr float kKnobSpeed = 10.0f;   // switch animation, fraction per second
constexpr ULONGLONG kIntroMs = 180;

float EaseOut(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return 1 - (1 - t) * (1 - t) * (1 - t);
}

ImU32 Mix(ImU32 a, ImU32 b, float t) {
    const ImVec4 x = ImGui::ColorConvertU32ToFloat4(a), y = ImGui::ColorConvertU32ToFloat4(b);
    return ImGui::ColorConvertFloat4ToU32(ImVec4(x.x + (y.x - x.x) * t, x.y + (y.y - x.y) * t, x.z + (y.z - x.z) * t, x.w + (y.w - x.w) * t));
}

// Pill switch whose knob slides to its new side.
void Switch(ImDrawList* dl, ImGuiID id, ImVec2 rightCenter, bool on, bool enabled) {
    float* t = ImGui::GetStateStorage()->GetFloatRef(id, on ? 1.0f : 0.0f);
    const float step = ImGui::GetIO().DeltaTime * kKnobSpeed;
    *t = on ? std::min(1.0f, *t + step) : std::max(0.0f, *t - step);
    const float w = ui::S(kSwitchW), h = ui::S(kSwitchH), r = h * 0.5f;
    const ImVec2 p0(rightCenter.x - w, rightCenter.y - r), p1(rightCenter.x, rightCenter.y + r);
    const ImU32 offTrack = ui::color::SwitchOff;
    dl->AddRectFilled(p0, p1, enabled ? Mix(offTrack, ui::color::Accent, *t) : IM_COL32(40, 46, 56, 255), r);
    const float knobR = r - ui::S(3);
    const ImVec2 kc(p0.x + r + (w - h) * *t, rightCenter.y);
    dl->AddCircleFilled(kc, knobR, enabled ? IM_COL32(245, 248, 252, 255) : IM_COL32(120, 128, 140, 255), 24);
}

} // namespace

namespace settings_ui {

// One setting: glyph, title, explanation, switch. The whole row toggles (mouse, Enter, controller A).
bool SettingRow(const char* id, const char* title, const char* desc, bool* value, bool enabled, const char* note) {
    const ui::Fonts& f = ui::F();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float width = ImGui::GetContentRegionAvail().x;
    const float pad = ui::S(kRowPad);
    const float textW = std::max(ui::S(100.0f), width - pad * 3 - ui::S(kSwitchW));
    const char* safeTitle = title ? title : "";
    const char* safeDesc = desc ? desc : "";
    const ImVec2 descSize = safeDesc[0] ? f.caption->CalcTextSizeA(f.caption->FontSize, FLT_MAX, textW, safeDesc) : ImVec2(0, 0);
    const ImVec2 noteSize = (note && note[0]) ? f.caption->CalcTextSizeA(f.caption->FontSize, FLT_MAX, textW, note) : ImVec2(0, 0);
    const float h = pad * 2 + f.strong->FontSize + (safeDesc[0] ? ui::S(4) + descSize.y : 0.0f) + ((note && note[0]) ? ui::S(6) + noteSize.y : 0.0f);
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    const ImVec2 p1(p0.x + width, p0.y + h);
    bool changed = false;
    ImGui::PushID(id);
    if (ui::Clicked(ui::NavButton("##row", ImVec2(width, h))) && enabled) {
        *value = !*value;
        changed = true;
    }
    const bool hover = ImGui::IsItemHovered();
    const ImGuiID switchId = ImGui::GetID("##switch");
    ImGui::PopID();
    if (hover && enabled) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    ui::DrawElement(dl, p0, p1, hover && enabled ? ui::color::RowHover : ui::color::Row, ui::S(12));
    float y = p0.y + pad;
    ImGui::PushFont(f.strong);
    const std::string titleShown = ui::Ellipsize(safeTitle, textW);
    ImGui::PopFont();
    dl->AddText(f.strong, f.strong->FontSize, ImVec2(p0.x + pad, y), enabled ? ui::color::Text : ui::color::Muted, titleShown.c_str());
    if (safeDesc[0]) {
        y += f.strong->FontSize + ui::S(4);
        dl->AddText(f.caption, f.caption->FontSize, ImVec2(p0.x + pad, y), ui::color::Muted, safeDesc, nullptr, textW);
    }
    if (note && note[0]) {
        y += (safeDesc[0] ? descSize.y + ui::S(6) : f.strong->FontSize + ui::S(4));
        dl->AddText(f.caption, f.caption->FontSize, ImVec2(p0.x + pad, y), ui::color::Star, note, nullptr, textW);
    }
    Switch(dl, switchId, ImVec2(p1.x - pad, p0.y + h * 0.5f), *value, enabled);
    ImGui::SetCursorScreenPos(ImVec2(p0.x, p1.y + ui::S(kRowGap)));
    ImGui::Dummy(ImVec2(0, 0));
    return changed;
}

void SectionHeader(const char* title, const char* subtitle) {
    ImGui::PushFont(ui::F().heading);
    ImGui::TextUnformatted(title);
    ImGui::PopFont();
    ImGui::PushFont(ui::F().caption);
    ImGui::PushTextWrapPos(0.0f);
    ui::TextColored(ui::color::Muted, subtitle);
    ImGui::PopTextWrapPos();
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(0, ui::S(10)));
}

void SyncSection(const char* glyph, const char* text) {
    const ui::Fonts& f = ui::F();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImGui::Dummy(ImVec2(0, ui::S(10)));
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x;
    const float h = std::max(f.strong->FontSize, f.body->FontSize);
    const float cy = p0.y + h * 0.5f;
    ui::GlyphCentered(dl, f.body, f.body->FontSize, ImVec2(p0.x + ui::S(9), cy), ui::color::Accent, glyph);
    dl->AddText(f.strong, f.strong->FontSize, ImVec2(p0.x + ui::S(26), cy - f.strong->FontSize * 0.5f), ui::color::Text, text);
    const float tx = p0.x + ui::S(26) + f.strong->CalcTextSizeA(f.strong->FontSize, FLT_MAX, 0, text).x + ui::S(12);
    dl->AddLine(ImVec2(tx, cy), ImVec2(p0.x + w, cy), ui::color::Border);
    ImGui::Dummy(ImVec2(w, h + ui::S(8)));
}

bool ComboRow(const char* id, const char* title, const char* desc, const char* currentLabel,
              const std::vector<std::string>& items, int* selectedIndex) {
    if (items.empty() || !selectedIndex) return false;
    *selectedIndex = std::clamp(*selectedIndex, 0, (int)items.size() - 1);

    const ui::Fonts& f = ui::F();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float width = ImGui::GetContentRegionAvail().x;
    const float pad = ui::S(kRowPad);
    const float comboW = ui::S(220);
    const float textW = std::max(ui::S(100.0f), width - comboW - pad * 3);
    const char* safeTitle = title ? title : "";
    const char* safeDesc = desc ? desc : "";
    const ImVec2 descSize = safeDesc[0] ? f.caption->CalcTextSizeA(f.caption->FontSize, FLT_MAX, textW, safeDesc) : ImVec2(0, 0);
    const float textH = pad * 2 + f.strong->FontSize + (safeDesc[0] ? ui::S(4) + descSize.y : 0.0f);
    const float comboH = ui::S(36);
    const float h = std::max(textH, pad * 2 + comboH);
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    const ImVec2 p1(p0.x + width, p0.y + h);

    ui::DrawElement(dl, p0, p1, ui::color::Row, ui::S(12));
    float y = p0.y + pad;
    ImGui::PushFont(f.strong);
    const std::string titleShown = ui::Ellipsize(safeTitle, textW);
    ImGui::PopFont();
    dl->AddText(f.strong, f.strong->FontSize, ImVec2(p0.x + pad, y), ui::color::Text, titleShown.c_str());
    if (safeDesc[0]) {
        y += f.strong->FontSize + ui::S(4);
        dl->AddText(f.caption, f.caption->FontSize, ImVec2(p0.x + pad, y), ui::color::Muted, safeDesc, nullptr, textW);
    }

    bool changed = false;
    const float comboY = p0.y + (h - comboH) * 0.5f;
    ImGui::SetCursorScreenPos(ImVec2(p1.x - pad - comboW, comboY));
    ImGui::SetNextItemWidth(comboW);

    ImGui::PushID(id);
    ImGui::PushStyleColor(ImGuiCol_FrameBg, ui::color::PanelRaised);
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, ui::color::RowHover);
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, ui::color::AccentSoft);
    ImGui::PushStyleColor(ImGuiCol_PopupBg, ui::color::Popup);
    ImGui::PushStyleColor(ImGuiCol_Border, ui::color::Border);
    ImGui::PushStyleColor(ImGuiCol_Header, ui::color::AccentSoft);
    ImGui::PushStyleColor(ImGuiCol_HeaderHovered, ui::color::RowHover);
    ImGui::PushStyleColor(ImGuiCol_Text, ui::color::Text);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, ui::S(8));
    ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, ui::S(8));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(ui::S(12), ui::S(7)));

    if (ImGui::BeginCombo("##combo", currentLabel ? currentLabel : "")) {
        for (int i = 0; i < (int)items.size(); ++i) {
            const bool isSelected = (*selectedIndex == i);
            if (ImGui::Selectable(items[i].c_str(), isSelected)) {
                *selectedIndex = i;
                changed = true;
            }
            if (isSelected) ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }

    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor(8);
    ImGui::PopID();

    ImGui::SetCursorScreenPos(ImVec2(p0.x, p1.y + ui::S(kRowGap)));
    ImGui::Dummy(ImVec2(0, 0));
    return changed;
}

} // namespace settings_ui

namespace {

using settings_ui::SectionHeader;
using settings_ui::SyncSection;
using settings_ui::SettingRow;
using settings_ui::ComboRow;

// One option of a set (a radio row): the chosen one carries a check.
bool ChoiceRow(const char* id, const char* title, const char* desc, bool selected) {
    const ui::Fonts& f = ui::F();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float width = ImGui::GetContentRegionAvail().x, pad = ui::S(kRowPad);
    const float textW = width - pad * 3 - ui::S(24);
    const ImVec2 descSize = f.caption->CalcTextSizeA(f.caption->FontSize, FLT_MAX, textW, desc);
    const float h = pad * 2 + f.strong->FontSize + ui::S(4) + descSize.y;
    const ImVec2 p0 = ImGui::GetCursorScreenPos(), p1(p0.x + width, p0.y + h);
    ImGui::PushID(id);
    const bool clicked = ui::Clicked(ui::NavButton("##choice", ImVec2(width, h)));
    const bool hover = ImGui::IsItemHovered();
    ImGui::PopID();
    if (hover && !selected) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    ui::DrawElement(dl, p0, p1, selected ? ui::color::AccentSoft : (hover ? ui::color::RowHover : ui::color::Row), ui::S(12));
    if (selected) dl->AddRect(p0, p1, ui::color::Accent, ui::S(12), 0, ui::S(1.5f));
    dl->AddText(f.strong, f.strong->FontSize, ImVec2(p0.x + pad, p0.y + pad), selected ? ui::color::Accent : ui::color::Text, title);
    dl->AddText(f.caption, f.caption->FontSize, ImVec2(p0.x + pad, p0.y + pad + f.strong->FontSize + ui::S(4)), ui::color::Muted,
                desc, nullptr, textW);
    const ImVec2 c(p1.x - pad - ui::S(10), p0.y + h * 0.5f);
    dl->AddCircle(c, ui::S(10), selected ? ui::color::Accent : ui::color::Faint, 24, ui::S(2));
    if (selected) dl->AddCircleFilled(c, ui::S(5), ui::color::Accent, 24);
    ImGui::SetCursorScreenPos(ImVec2(p0.x, p1.y + ui::S(kRowGap)));
    ImGui::Dummy(ImVec2(0, 0));
    return clicked && !selected;
}

struct NavEntry { int id; const char* glyph; const char* en; const char* es; };
struct NavGroup { const char* en; const char* es; NavEntry items[4]; int count; };

// Sidebar entry: icon and label; the open section is tinted with the accent.
bool NavItem(const NavEntry& e, bool active, float width) {
    const ui::Fonts& f = ui::F();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float h = ui::S(kNavItemH);
    const ImVec2 p0 = ImGui::GetCursorScreenPos(), p1(p0.x + width, p0.y + h);
    ImGui::PushID(e.id);
    const bool clicked = ui::Clicked(ui::NavButton("##nav", ImVec2(width, h)));
    const bool hover = ImGui::IsItemHovered();
    ImGui::PopID();
    if (hover && !active) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    if (active) {
        dl->AddRectFilled(p0, p1, ui::color::AccentSoft, ui::S(10));
        dl->AddRect(p0, p1, ui::color::AccentLine, ui::S(10));
    } else if (hover) {
        ui::DrawElement(dl, p0, p1, ui::color::RowHover, ui::S(10));
    }
    const ImU32 ink = active ? ui::color::Accent : (hover ? ui::color::Text : ui::color::Muted);
    const float cy = p0.y + h * 0.5f;
    ui::GlyphCentered(dl, f.body, f.body->FontSize, ImVec2(p0.x + ui::S(22), cy), ink, e.glyph);
    dl->AddText(f.strong, f.strong->FontSize, ImVec2(p0.x + ui::S(42), cy - f.strong->FontSize * 0.5f),
                active ? ui::color::Accent : ui::color::Text, i18n::T(e.en, e.es));
    ImGui::SetCursorScreenPos(ImVec2(p0.x, p1.y + ui::S(4)));
    ImGui::Dummy(ImVec2(0, 0));
    return clicked;
}

enum class OverlayAction { None, Steam, DisableAll };
static OverlayAction g_pendingOverlayAction = OverlayAction::None;
static bool g_overlayWarn1Open = false;
static bool g_overlayWarn2Open = false;
static bool g_officialWarnOpen = false;
static bool g_restoreConfirmOpen = false;
static bool g_adapterRestartHint = false;
static bool g_iniDiscardConfirmOpen = false;
static int g_pendingSettingsTab = -1;
static bool g_pendingSettingsClose = false;
static float g_overlayHoldTime = 0.0f;

void DrawSpinner(ImDrawList* dl, ImVec2 c, float r, ImU32 col) {
    const float a0 = (float)ImGui::GetTime() * 5.2f;
    const float span = 4.4f;
    dl->PathClear();
    dl->PathArcTo(c, r, a0, a0 + span, 20);
    dl->PathStroke(col, ImDrawFlags_None, ui::S(2.0f));
}

void DrawFormattedNotice(const char* text, float wrapWidth = 0.0f) {
    const ui::Fonts& f = ui::F();
    if (wrapWidth <= 0.0f) {
        wrapWidth = ImGui::GetContentRegionAvail().x;
    }

    std::string str = text;
    size_t lineStart = 0;
    while (lineStart < str.size()) {
        size_t lineEnd = str.find('\n', lineStart);
        if (lineEnd == std::string::npos) lineEnd = str.size();
        std::string line = str.substr(lineStart, lineEnd - lineStart);
        lineStart = lineEnd + 1;

        if (line.empty()) {
            ImGui::Dummy(ImVec2(0, ui::S(6)));
            continue;
        }

        struct Fragment {
            std::string text;
            bool bold = false;
        };
        struct Cluster {
            std::vector<Fragment> frags;
            bool spaceAfter = false;
        };

        std::vector<Cluster> clusters;
        Cluster curCluster;
        Fragment curFrag;
        bool inBold = false;
        curFrag.bold = false;

        for (size_t i = 0; i < line.size(); ++i) {
            if (i + 1 < line.size() && line[i] == '*' && line[i + 1] == '*') {
                if (!curFrag.text.empty()) {
                    curCluster.frags.push_back(curFrag);
                    curFrag.text.clear();
                }
                inBold = !inBold;
                curFrag.bold = inBold;
                i++; // skip second '*'
                continue;
            }
            if (line[i] == ' ') {
                if (!curFrag.text.empty()) {
                    curCluster.frags.push_back(curFrag);
                    curFrag.text.clear();
                    curFrag.bold = inBold;
                }
                if (!curCluster.frags.empty()) {
                    curCluster.spaceAfter = true;
                    clusters.push_back(curCluster);
                    curCluster = Cluster();
                } else if (!clusters.empty()) {
                    clusters.back().spaceAfter = true;
                }
            } else {
                curFrag.text.push_back(line[i]);
            }
        }
        if (!curFrag.text.empty()) {
            curCluster.frags.push_back(curFrag);
        }
        if (!curCluster.frags.empty()) {
            clusters.push_back(curCluster);
        }

        float curX = 0.0f;
        bool isFirstInLine = true;

        for (const auto& c : clusters) {
            // Calculate total cluster width
            float clusterW = 0.0f;
            for (const auto& frag : c.frags) {
                ImFont* font = frag.bold ? f.strong : f.body;
                clusterW += font->CalcTextSizeA(font->FontSize, FLT_MAX, 0.0f, frag.text.c_str()).x;
            }

            // If cluster doesn't fit on this line, wrap to new line (unless it's the first word on line)
            if (!isFirstInLine && (curX + clusterW > wrapWidth)) {
                curX = 0.0f;
                isFirstInLine = true;
            }

            // Draw fragments of the cluster
            for (const auto& frag : c.frags) {
                ImFont* font = frag.bold ? f.strong : f.body;
                ImU32 color = frag.bold ? ui::color::Star : ui::color::Text;
                float fw = font->CalcTextSizeA(font->FontSize, FLT_MAX, 0.0f, frag.text.c_str()).x;

                if (!isFirstInLine) {
                    ImGui::SameLine(0, 0);
                }
                ImGui::PushFont(font);
                ui::TextColored(color, frag.text.c_str());
                ImGui::PopFont();
                curX += fw;
                isFirstInLine = false;
            }

            if (c.spaceAfter) {
                float spaceW = f.body->CalcTextSizeA(f.body->FontSize, FLT_MAX, 0.0f, " ").x;
                if (curX + spaceW <= wrapWidth) {
                    ImGui::SameLine(0, 0);
                    ImGui::PushFont(f.body);
                    ui::TextColored(ui::color::Text, " ");
                    ImGui::PopFont();
                    curX += spaceW;
                } else {
                    curX = 0.0f;
                    isFirstInLine = true;
                }
            }
        }
    }
}

} // namespace

static settings::DisplayMode g_draftDisplayMode = settings::DisplayMode::FullscreenWindowed;
static int g_draftWindowW = 1920;
static int g_draftWindowH = 1080;
static bool g_draftPerGameDisplay = false;

void DrawModalHeading(const char* glyph, ImU32 glyphCol, const char* title);

void App::DrawSettingsModal(ImVec2 viewport) {
    ui::ModalAnim& anim = ui::AnimFor("##settings");
    if (settingsRequested_) {
        settingsRequested_ = false;
        settingsOpen_ = true;
        anim.Reset();
        anim.Open();
        const settings::Values& cur = settings::Get();
        g_draftDisplayMode = cur.displayMode;
        g_draftWindowW = cur.windowWidth;
        g_draftWindowH = cur.windowHeight;
        g_draftPerGameDisplay = cur.perGameDisplay;
    }
    if (!settingsOpen_) {
        anim.Reset();
        return;
    }
    // Yield while a higher-priority sync modal is active so two modals never fight over OpenPopupStack[0].
    if (sync::HasConflict() || sync::HasCompareModal() || sync::HasCloudImportModal()) return;
    if (!ImGui::IsPopupOpen("##settings")) {
        if (ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)) return;
        ImGui::OpenPopup("##settings");
    }
    if (anim.Step(GetTickCount64())) {
        if (ImGui::IsPopupOpen("##settings")) {
            const ImVec2 size(std::min(ui::S(kWidth), viewport.x - 2 * ui::S(kMarginX)),
                              std::min(ui::S(kMaxHeight), viewport.y - 2 * ui::S(kMarginY)));
            ImGui::SetNextWindowPos(ImVec2(viewport.x * 0.5f, viewport.y * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
            ImGui::SetNextWindowSize(size);
            ImGui::PushStyleVar(ImGuiStyleVar_Alpha, 0.0f);
            const bool open = ImGui::BeginPopupModal("##settings", nullptr,
                                                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
            ImGui::PopStyleVar();
            if (open) {
                ImGui::CloseCurrentPopup();
                ImGui::EndPopup();
            }
        }
        anim.Reset();
        settingsOpen_ = false;
        g_restoreConfirmOpen = false;
        g_iniDiscardConfirmOpen = false;
        g_pendingSettingsTab = -1;
        g_pendingSettingsClose = false;
        ini_editor::IniEditor_Unload();
        return;
    }
    if (anim.Animating()) host::Wake();

    const ImVec2 size(std::min(ui::S(kWidth), viewport.x - 2 * ui::S(kMarginX)),
                      std::min(ui::S(kMaxHeight), viewport.y - 2 * ui::S(kMarginY)));
    ImGui::SetNextWindowPos(ImVec2(viewport.x * 0.5f, viewport.y * 0.5f + anim.SlideY()), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(size);
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, anim.Alpha());
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, ui::S(16));
    ImGui::PushStyleColor(ImGuiCol_PopupBg, ui::color::PanelModal);
    const bool open = ImGui::BeginPopupModal("##settings", nullptr,
                                             ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(3);
    if (!open) {
        settingsOpen_ = false;
        g_restoreConfirmOpen = false;
        g_iniDiscardConfirmOpen = false;
        g_pendingSettingsTab = -1;
        g_pendingSettingsClose = false;
        ini_editor::IniEditor_Unload();
        anim.Reset();
        return;
    }
    const bool disabledForExit = anim.closing;
    if (disabledForExit) {
        ImGui::BeginDisabled();
    }
    ui::WindowDecor();

    const ui::Fonts& f = ui::F();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 o = ImGui::GetCursorScreenPos();
    const ImVec2 full = ImGui::GetContentRegionAvail();
    const float headerH = ui::S(kHeaderH), sideW = ui::S(kSidebarW);
    bool close = false;
    bool closeImmediate = false;

    // Header: "<game> > Settings", close button on the right.
    {
        const std::string game = gameTitle_.empty() ? std::string(i18n::T("Game", "Juego")) : ToUtf8(gameTitle_);
        const float cy = o.y + headerH * 0.5f;
        ImGui::PushFont(f.heading);
        const std::string shown = ui::Ellipsize(game, full.x * 0.5f);
        ImGui::PopFont();
        float x = o.x + ui::S(24);
        dl->AddText(f.heading, f.heading->FontSize, ImVec2(x, cy - f.heading->FontSize * 0.55f), ui::color::Muted, shown.c_str());
        x += f.heading->CalcTextSizeA(f.heading->FontSize, FLT_MAX, 0, shown.c_str()).x + ui::S(12);
        dl->AddText(f.caption, f.caption->FontSize, ImVec2(x, cy - f.caption->FontSize * 0.5f), ui::color::Muted, ui::icon::ChevronRight);
        x += ui::S(24);
        dl->AddText(f.heading, f.heading->FontSize, ImVec2(x, cy - f.heading->FontSize * 0.55f), ui::color::Text,
                    i18n::T("Settings", "Ajustes"));
        const float btn = ui::S(36);
        ImGui::SetCursorScreenPos(ImVec2(o.x + full.x - ui::S(20) - btn, cy - btn * 0.5f));
        if (ui::IconButton("settingsclose", ui::icon::Close, i18n::T("Close (Esc)", "Cerrar (Esc)"), ui::color::Text, true, btn)) close = true;
        dl->AddLine(ImVec2(o.x, o.y + headerH), ImVec2(o.x + full.x, o.y + headerH), ui::color::Border);
        dl->AddLine(ImVec2(o.x + sideW, o.y + headerH), ImVec2(o.x + sideW, o.y + full.y), ui::color::Border);
    }

    // Sidebar.
    const settings::PlatformCapabilities& caps = settings::DetectPlatforms();
#if REFIX_STEAM_LINK
    const bool showEmulationTab = true;
#else
    const bool showEmulationTab = caps.hasEos || caps.hasMicrosoftStore;
#endif
    (void)caps; // caps only gates the tab in non-Steam-link builds
    static const NavGroup kGroups[] = {
        { "OVERLAY", "OVERLAY", { { kSettingsGeneral, ui::icon::Settings, "General", "General" },
                                  { kSettingsNotifications, ui::icon::Bell, "Notifications", "Notificaciones" } }, 2 },
        { "PERSONALIZATION", "PERSONALIZACIÓN", { { kSettingsAppearance, ui::icon::Edit, "Appearance", "Aspecto" },
                                                  { kSettingsSound, ui::icon::Volume, "Sound", "Sonido" },
                                                  { kSettingsBlu, ui::icon::StarFill, "BLU membership", "Membresía BLU" } }, 3 },
        { "GAME", "JUEGO", { { kSettingsEmulation, ui::icon::Switch, "Emulation", "Emulación" },
                             { kSettingsGameConfig, ui::icon::Edit, "Configuration", "Configuración" } }, 2 },
        { "PROFILES", "PERFILES", { { kSettingsSync, ui::icon::Refresh, "Syncing", "Sincronización" } }, 1 },
    };
    if (settingsSection_ < kSettingsGeneral || settingsSection_ > kSettingsSync ||
        (!showEmulationTab && settingsSection_ == kSettingsEmulation)) {
        settingsSection_ = kSettingsGeneral;
    }
    ImGui::SetCursorScreenPos(ImVec2(o.x, o.y + headerH));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(ui::S(16), ui::S(18)));
    ImGui::BeginChild("##settingsnav", ImVec2(sideW, full.y - headerH), ImGuiChildFlags_NavFlattened | ImGuiChildFlags_AlwaysUseWindowPadding,
                      ImGuiWindowFlags_NoBackground);
    ImGui::PopStyleVar();
    const float navW = ImGui::GetContentRegionAvail().x;
    for (const NavGroup& g : kGroups) {
        ImGui::PushFont(f.caption);
        ui::TextColored(ui::color::Muted, i18n::T(g.en, g.es));
        ImGui::PopFont();
        ImGui::Dummy(ImVec2(0, ui::S(2)));
        for (int i = 0; i < g.count; ++i) {
            // Emulation is runtime-gated (ReFix Online / EOS / MS Store caps);
            // Configuration (ReFix.ini editor) is always available.
            if (g.items[i].id == kSettingsEmulation && !showEmulationTab) continue;
            if (NavItem(g.items[i], settingsSection_ == g.items[i].id, navW)) {
                const int target = g.items[i].id;
                if (target != settingsSection_ && settingsSection_ == kSettingsGameConfig && ini_editor::IniEditor_IsDirty()) {
                    g_pendingSettingsTab = target;
                    g_pendingSettingsClose = false;
                    g_iniDiscardConfirmOpen = true;
                } else {
                    settingsSection_ = target;
                }
            }
        }
        ImGui::Dummy(ImVec2(0, ui::S(10)));
    }
    // Restore defaults sits at the bottom of the sidebar and asks for confirmation before resetting.
    const float linkH = f.body->FontSize + ui::S(8);
    if (ImGui::GetCursorPosY() < ImGui::GetWindowHeight() - linkH - ui::S(18))
        ImGui::SetCursorPosY(ImGui::GetWindowHeight() - linkH - ui::S(18));
    if (ui::LinkButton(i18n::T("Restore defaults", "Restablecer valores"))) {
        g_restoreConfirmOpen = true;
    }
    ImGui::EndChild();

    // Content of the chosen section.
    ImGui::SetCursorScreenPos(ImVec2(o.x + sideW + 1, o.y + headerH));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(ui::S(28), ui::S(22)));
    ImGui::BeginChild("##settingsbody", ImVec2(full.x - sideW - 1, full.y - headerH),
                      ImGuiChildFlags_NavFlattened | ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoBackground);
    ImGui::PopStyleVar();
    settings::Values v = settings::Get();
    bool changed = false;
    switch (settingsSection_) {
    case kSettingsGeneral: {
        SectionHeader(i18n::T("General", "General"),
                      i18n::T("Overlay shortcut, display mode, game behavior and options.",
                              "Atajo del overlay, modo de pantalla, comportamiento del juego y opciones."));

        SyncSection(ui::icon::Settings, i18n::T("Overlay Shortcut", "Atajo del Overlay"));
        static std::vector<std::string> scItems;
        static int scItemsLang = -1;
        if (scItemsLang != (int)i18n::Current()) {
            scItemsLang = (int)i18n::Current();
            scItems.clear();
            for (int i = 0; i <= (int)settings::OverlayShortcut::Insert; ++i) {
                auto info = settings::GetShortcutInfo((settings::OverlayShortcut)i);
                scItems.push_back(i18n::Current() == i18n::Lang::Es ? info.labelEs : info.label);
            }
        }
        int curSc = (int)v.shortcut;
        auto curInfo = settings::GetShortcutInfo(v.shortcut);
        const char* curScLabel = i18n::Current() == i18n::Lang::Es ? curInfo.labelEs : curInfo.label;
        if (ComboRow("sc_combo", i18n::T("Keyboard shortcut", "Combinación de teclas"),
                     i18n::T("Key combination used to open and close the overlay in-game.",
                             "Combinación de teclas para abrir y cerrar el overlay dentro del juego."),
                     curScLabel, scItems, &curSc)) {
            v.shortcut = static_cast<settings::OverlayShortcut>(curSc);
            changed = true;
        }

        SyncSection(ui::icon::Game, i18n::T("While Overlay is Open", "Mientras el overlay esté abierto"));
        std::vector<std::string> behItems = {
            i18n::T("Keep game active", "Mantener activo"),
            i18n::T("Mute game audio", "Silenciar audio"),
            i18n::T("Pause game", "Pausar juego")
        };
        int curBeh = (int)v.openBehavior;
        const char* behDesc = "";
        if (v.openBehavior == settings::GameOpenBehavior::KeepActive) {
            behDesc = i18n::T("The game keeps running and audio plays normally while the overlay is open.",
                              "El juego sigue corriendo y el audio sigue sonando normalmente mientras el overlay está abierto.");
        } else if (v.openBehavior == settings::GameOpenBehavior::Mute) {
            behDesc = i18n::T("The game keeps running in the background, but audio is muted while the overlay is open.",
                              "El juego sigue corriendo en segundo plano, pero el audio se silencia mientras el overlay está abierto.");
        } else {
            behDesc = i18n::T("Pauses singleplayer games and mutes audio while the overlay is open.",
                              "Pausa las partidas de un jugador y silencia el audio mientras el overlay está abierto.");
        }
        if (ComboRow("beh_combo", i18n::T("Open overlay behavior", "Comportamiento del juego"),
                     behDesc, behItems[curBeh].c_str(), behItems, &curBeh)) {
            v.openBehavior = static_cast<settings::GameOpenBehavior>(curBeh);
            changed = true;
        }

        SyncSection(ui::icon::OpenExternal, i18n::T("Screen Mode", "Modo de pantalla"));
        std::vector<std::string> dmItems = {
            i18n::T("Fullscreen Windowed (Default)", "Ventana sin bordes (Predet.)"),
            i18n::T("Fullscreen", "Pantalla completa"),
            i18n::T("Windowed", "Modo ventana")
        };
        int curDm = (int)g_draftDisplayMode;
        const char* dmDesc = "";
        if (g_draftDisplayMode == settings::DisplayMode::FullscreenWindowed) {
            dmDesc = i18n::T("Runs the game in a borderless window matching your display resolution.",
                             "Ejecuta el juego en una ventana sin bordes adaptada a la resolución del monitor.");
        } else if (g_draftDisplayMode == settings::DisplayMode::Fullscreen) {
            dmDesc = i18n::T("Runs the game in exclusive fullscreen mode.",
                             "Ejecuta el juego en modo de pantalla completa exclusiva.");
        } else {
            dmDesc = i18n::T("Runs the game in a bordered window with selectable resolution.",
                             "Ejecuta el juego en modo ventana permitiendo elegir la resolución deseada.");
        }
        if (ComboRow("dm_combo", i18n::T("Screen mode", "Modo de pantalla"),
                     dmDesc, dmItems[curDm].c_str(), dmItems, &curDm)) {
            g_draftDisplayMode = static_cast<settings::DisplayMode>(curDm);
        }

        if (g_draftDisplayMode == settings::DisplayMode::Windowed) {
            static std::vector<settings::ResolutionOption> s_resOptions;
            static HWND s_resHwnd = nullptr;
            const HWND curHwnd = host::CurrentGame().hwnd;
            if (s_resOptions.empty() || s_resHwnd != curHwnd) {
                s_resOptions = settings::GetSupportedResolutions(curHwnd);
                s_resHwnd = curHwnd;
            }
            if (!s_resOptions.empty()) {
                std::vector<std::string> resItems;
                resItems.reserve(s_resOptions.size());
                int curResIdx = (int)s_resOptions.size() - 1;
                bool resMatched = false;
                for (size_t i = 0; i < s_resOptions.size(); ++i) {
                    resItems.push_back(s_resOptions[i].label);
                    if (s_resOptions[i].width == g_draftWindowW && s_resOptions[i].height == g_draftWindowH) {
                        curResIdx = (int)i;
                        resMatched = true;
                    }
                }
                if (!resMatched) {
                    g_draftWindowW = s_resOptions[curResIdx].width;
                    g_draftWindowH = s_resOptions[curResIdx].height;
                }
                if (ComboRow("res_combo", i18n::T("Window resolution", "Resolución de ventana"),
                             i18n::T("Resolutions reported by your display; select one and click Apply.",
                                     "Resoluciones compatibles con tu pantalla; elige una y pulsa Aplicar."),
                             resItems[curResIdx].c_str(), resItems, &curResIdx)) {
                    g_draftWindowW = s_resOptions[curResIdx].width;
                    g_draftWindowH = s_resOptions[curResIdx].height;
                }
            }
        }

        {
            const bool displayDirty = (g_draftDisplayMode != v.displayMode) ||
                                      (g_draftPerGameDisplay != v.perGameDisplay) ||
                                      (g_draftDisplayMode == settings::DisplayMode::Windowed &&
                                       (g_draftWindowW != v.windowWidth || g_draftWindowH != v.windowHeight));
            const char* applyLabel = i18n::T("Apply display changes", "Aplicar cambios de pantalla");
            const float avail = ImGui::GetContentRegionAvail().x;
            const float btnW = std::min(avail, ui::S(240));
            const float btnH = ui::S(34);
            const float rowStartY = ImGui::GetCursorPosY();
            if (ui::PrimaryButton(applyLabel, ImVec2(btnW, btnH), displayDirty)) {
                settings::Values target = v;
                target.displayMode = g_draftDisplayMode;
                target.windowWidth = g_draftWindowW;
                target.windowHeight = g_draftWindowH;
                target.perGameDisplay = g_draftPerGameDisplay;
                ApplyDisplaySettingsWithConfirm(target);
                closeImmediate = true;
            }
            const float cbH = ImGui::GetFrameHeight();
            ImGui::SameLine(0, ui::S(14));
            if (btnH > cbH) ImGui::SetCursorPosY(rowStartY + (btnH - cbH) * 0.5f);
            ImGui::Checkbox(i18n::T("Keep only for this game##pergame_disp",
                                    "Solo para este juego##pergame_disp"),
                            &g_draftPerGameDisplay);
            ui::Tooltip(i18n::T("When ticked, screen mode and resolution are saved only for this game instead of globally.",
                                "Si se marca, el modo de pantalla y la resolución se guardan solo para este juego en lugar de usarse en todos."));
            ImGui::SetCursorPosY(std::max(ImGui::GetCursorPosY(), rowStartY + btnH + ui::S(4)));
        }

        SyncSection(ui::icon::Lan, i18n::T("Network Adapter", "Adaptador de Red"));
        {
            static std::vector<refix_vpn::EligibleInterface> s_ifaces;
            static ULONGLONG s_lastIfaceRefresh = 0;
            const ULONGLONG nowMs = GetTickCount64();
            if (s_lastIfaceRefresh == 0 || (nowMs - s_lastIfaceRefresh) > 3000) {
                s_ifaces = refix_vpn::EnumerateSelectableIpv4Adapters();
                s_lastIfaceRefresh = nowMs;
            }
            const std::string curPref = settings::PreferredNetworkAdapter();
            static std::vector<std::string> adLabels;
            static std::vector<std::string> adValues;
            static std::string adCachePref;
            static ULONGLONG adCacheRefresh = 0;
            static int adCacheLang = -1;
            static int adCacheIdx = 0;
            const bool adCacheHit = adCacheRefresh == s_lastIfaceRefresh && adCachePref == curPref &&
                                    adCacheLang == (int)i18n::Current() && !adLabels.empty();
            int curAdIdx = adCacheHit ? adCacheIdx : 0;
            if (!adCacheHit) {
            adLabels.clear();
            adValues.clear();
            adLabels.push_back(i18n::T("Automatic (Windows preferred)", "Automático (preferido de Windows)"));
            adValues.push_back("");

            for (const auto& iface : s_ifaces) {
                if (iface.friendlyName.empty() || iface.ipHostOrder == 0) continue;
                char ipBuf[32] = {};
                snprintf(ipBuf, sizeof(ipBuf), "%u.%u.%u.%u",
                         (iface.ipHostOrder >> 24) & 0xFF, (iface.ipHostOrder >> 16) & 0xFF,
                         (iface.ipHostOrder >> 8) & 0xFF, iface.ipHostOrder & 0xFF);
                std::string lbl = iface.friendlyName + " \xC2\xB7 " + ipBuf + "/" + std::to_string(iface.prefixLen);
                if (iface.linkSpeedBps >= 1000000000ULL) {
                    const uint64_t gbps = iface.linkSpeedBps / 1000000000ULL;
                    lbl += " (" + std::to_string(gbps) + " Gbps)";
                } else if (iface.linkSpeedBps >= 1000000ULL) {
                    const uint64_t mbps = iface.linkSpeedBps / 1000000ULL;
                    lbl += " (" + std::to_string(mbps) + " Mbps)";
                }
                if (iface.isWindowsBestRoute) {
                    lbl += i18n::T(" [Default]", " [Predet.]");
                }
                if (iface.isGamingVpn || iface.isLayer3TunVpn) {
                    lbl += " [VPN]";
                } else if (iface.isVirtual) {
                    lbl += " [Virtual]";
                }
                if (!iface.hasGateway) {
                    lbl += i18n::T(" [No Gateway]", " [Sin puerta]");
                }
                const bool matchPref = !curPref.empty() && (
                    _stricmp(curPref.c_str(), iface.friendlyName.c_str()) == 0 ||
                    (!iface.adapterGuid.empty() && _stricmp(curPref.c_str(), iface.adapterGuid.c_str()) == 0) ||
                    _stricmp(curPref.c_str(), ipBuf) == 0);
                if (matchPref && curAdIdx == 0) {
                    curAdIdx = static_cast<int>(adLabels.size());
                }
                adLabels.push_back(std::move(lbl));
                adValues.push_back(iface.friendlyName);
            }
            if (!curPref.empty() && curAdIdx == 0) {
                adLabels.push_back(curPref + i18n::T(" (Not connected)", " (Desconectado)"));
                adValues.push_back(curPref);
                curAdIdx = static_cast<int>(adLabels.size()) - 1;
            }
            adCachePref = curPref;
            adCacheRefresh = s_lastIfaceRefresh;
            adCacheLang = (int)i18n::Current();
            adCacheIdx = curAdIdx;
            }
            if (ComboRow("net_adapter_combo",
                         i18n::T("Preferred network adapter", "Adaptador de red preferido"),
                         i18n::T("Includes Ethernet, Wi-Fi, WireGuard/VPN and virtual switches. Leave Automatic for Windows' preferred route, or pin an adapter here.",
                                 "Incluye Ethernet, Wi-Fi, WireGuard/VPN y switches virtuales. En Automático sigue la ruta preferida de Windows, o puedes fijar uno aquí."),
                         adLabels[curAdIdx].c_str(), adLabels, &curAdIdx)) {
                settings::SetPreferredNetworkAdapter(adValues[curAdIdx]);
                g_adapterRestartHint = true;
            }

            std::string activeInfo;
            auto& lanTr = refix::lan::ILanCore::Get().Transport();
            if (lanTr.IsRunning()) {
                const uint32_t activeIp = lanTr.GetLocalDataEndpoint().ipv4;
                if (activeIp != 0) {
                    char activeIpBuf[32] = {};
                    snprintf(activeIpBuf, sizeof(activeIpBuf), "%u.%u.%u.%u",
                             (activeIp >> 24) & 0xFF, (activeIp >> 16) & 0xFF,
                             (activeIp >> 8) & 0xFF, activeIp & 0xFF);
                    std::string activeName;
                    for (const auto& iface : s_ifaces) {
                        if (iface.ipHostOrder == activeIp && !iface.friendlyName.empty()) {
                            activeName = iface.friendlyName;
                            break;
                        }
                    }
                    activeInfo = activeName.empty()
                        ? std::string(activeIpBuf)
                        : (activeName + " (" + activeIpBuf + ")");
                }
            }
            if (!activeInfo.empty()) {
                ImGui::PushFont(f.caption);
                ui::TextColored(ui::color::Muted,
                                (std::string(i18n::T("Active bound adapter: ", "Adaptador activo en uso: ")) + activeInfo).c_str());
                ImGui::PopFont();
            }
            if (g_adapterRestartHint) {
                ImGui::PushFont(f.caption);
                ui::TextColored(ui::color::Accent,
                                i18n::T("Saved. Restart the game to apply the selected adapter.",
                                        "Guardado. Reinicia el juego para aplicar el adaptador seleccionado."));
                ImGui::PopFont();
            }
            char envBuf[256] = {};
            const bool hasPerGameEnv =
                (GetEnvironmentVariableA("REFIX_LOCAL_IP", envBuf, sizeof(envBuf)) > 0 && envBuf[0]) ||
                (GetEnvironmentVariableA("REFIX_NETWORK_ADAPTER", envBuf, sizeof(envBuf)) > 0 && envBuf[0]);
            if (hasPerGameEnv) {
                ImGui::PushFont(f.caption);
                ui::TextColored(ui::color::Muted,
                                i18n::T("Note: LocalIP or NetworkAdapter in this game's ReFix.ini overrides this global setting.",
                                        "Nota: LocalIP o NetworkAdapter en el ReFix.ini de este juego tiene prioridad sobre este ajuste."));
                ImGui::PopFont();
            }
        }

        SyncSection(ui::icon::Globe, i18n::T("Language", "Idioma"));
        if (ChoiceRow("en", "English", i18n::T("Overlay in English.", "Overlay en inglés."), i18n::Current() == i18n::Lang::En))
            i18n::Set(i18n::Lang::En);
        if (ChoiceRow("es", "Español", i18n::T("Overlay in Spanish.", "Overlay en español."), i18n::Current() == i18n::Lang::Es))
            i18n::Set(i18n::Lang::Es);

        SyncSection(ui::icon::Speed, i18n::T("Performance", "Rendimiento"));
        {
            const bool armed = NvidiaReflexBlockArmed();
            const char* reflexNote = nullptr;
            if (v.blockReflex && !armed)
                reflexNote = i18n::T("Takes effect the next time you open the game.", "Se activa la próxima vez que abras el juego.");
            else if (!v.blockReflex && armed)
                reflexNote = i18n::T("Reflex comes back the next time you open the game.",
                                     "Reflex vuelve la próxima vez que abras el juego.");
            changed |= SettingRow(
                "reflex", i18n::T("Turn off NVIDIA Reflex", "Desactivar NVIDIA Reflex"),
                i18n::T("Reflex does not run in the game at all, so the overlay never flickers or turns see-through over it. "
                        "Games with a Reflex option see it as unavailable. Turn this off to let the game use Reflex.",
                        "Reflex no se ejecuta en el juego, así que el overlay nunca parpadea ni se ve transparente encima. "
                        "Los juegos con opción de Reflex la verán como no disponible. Desactiva esto para que el juego use Reflex."),
                &v.blockReflex, true, reflexNote);
        }

        SyncSection(ui::icon::Switch, i18n::T("Overlay Mode", "Modo del Overlay"));
        ImGui::PushFont(f.caption);
        ui::TextColored(ui::color::Muted,
                        i18n::T("Configure whether to use ReFix overlay, official Steam overlay, or disable in-game overlay entirely.",
                                "Configura si usar el overlay de ReFix, el oficial de Steam o desactivar el overlay por completo."));
        ImGui::PopFont();
        ImGui::Dummy(ImVec2(0, ui::S(8)));

        // Horizontally aligned action buttons
        const float availW = ImGui::GetContentRegionAvail().x;
        const float gap = ui::S(12);
        const float btnW = (availW - gap) * 0.5f;
        const float btnH = ui::S(40);

        if (ui::PrimaryButton(i18n::T("Replace with Steam Overlay", "Reemplazar por Overlay de Steam"), ImVec2(btnW, btnH))) {
            g_pendingOverlayAction = OverlayAction::Steam;
            g_overlayWarn1Open = true;
            closeImmediate = true;
        }
        ImGui::SameLine(0, gap);
        if (ui::DangerButton(i18n::T("Disable overlay completely", "Desactivar overlay completamente"), ImVec2(btnW, btnH))) {
            g_pendingOverlayAction = OverlayAction::DisableAll;
            g_overlayWarn1Open = true;
            closeImmediate = true;
        }
        break;
    }
    case kSettingsNotifications:
        SectionHeader(i18n::T("Notifications", "Notificaciones"),
                      i18n::T("What ReFix tells you while you play.", "Lo que ReFix te avisa mientras juegas."));
        changed |= SettingRow("ach", i18n::T("Unlocked achievements", "Logros desbloqueados"),
                              i18n::T("A notice in the corner with the achievement and how rare it is.",
                                      "Aviso en la esquina con el logro y su rareza."), &v.achievementToasts);
        changed |= SettingRow("progress", i18n::T("Achievement progress", "Progreso de logros"),
                              i18n::T("A notice when an achievement moves forward, like 3/10.",
                                      "Aviso cuando un logro avanza, por ejemplo 3/10."), &v.progressToasts);
        changed |= SettingRow("invite", i18n::T("Invitations", "Invitaciones"),
                              i18n::T("A notice with a Join button. The game receives the invitation either way.",
                                      "Aviso con el botón Unirse. El juego recibe la invitación igualmente."), &v.inviteToasts);
        changed |= SettingRow("welcome", i18n::T("Welcome when the game starts", "Bienvenida al abrir el juego"),
                              i18n::T("The reminder that Shift+Tab opens ReFix.", "El recordatorio de que Shift+Tab abre ReFix."),
                              &v.welcomeToast);
        changed |= SettingRow("other", i18n::T("Other notices", "Otros avisos"),
                              i18n::T("ReFix messages while you play (with the overlay closed).",
                                      "Mensajes de ReFix mientras juegas (con el overlay cerrado)."), &v.otherToasts);
        break;
    case kSettingsSound:
        SectionHeader(i18n::T("Sound", "Sonido"), i18n::T("Sounds of the overlay and its notices.", "Sonidos del overlay y de sus avisos."));
        changed |= SettingRow("uisound", i18n::T("Interface sounds", "Sonidos de la interfaz"),
                              i18n::T("Clicks and the sound of opening and closing the overlay.",
                                      "Los clics y el sonido al abrir y cerrar el overlay."), &v.uiSounds);
        changed |= SettingRow("achsound", i18n::T("Achievement sounds", "Sonido de los logros"),
                              i18n::T("A soft chime with achievement notices; rarer achievements sound richer.",
                                      "Una campanilla suave con los avisos de logros; los más raros suenan más especiales."),
                              &v.achievementSounds, v.achievementToasts || v.progressToasts,
                              v.achievementToasts || v.progressToasts ? nullptr
                                  : i18n::T("Turn on an achievement notice in Notifications to hear it.",
                                            "Activa un aviso de logros en Notificaciones para oírlo."));
        SyncSection(ui::icon::Volume, i18n::T("Volume", "Volumen"));
        changed |= DrawSoundVolume(v);
        SyncSection(ui::icon::Bell, i18n::T("Sound pack", "Paquete de sonidos"));
        changed |= DrawSoundPacks(v);
        if (sound::IsCustomPackId(v.soundPack)) {
            SyncSection(ui::icon::Folder, i18n::T("Your sounds", "Tus sonidos"));
            changed |= DrawSoundPackEditor(v);
        }
        break;
    case kSettingsAppearance: {
        SectionHeader(i18n::T("Appearance", "Aspecto"),
                      i18n::T("Style, colours and opacity of the overlay. Changes apply at once.",
                              "Estilo, colores y opacidad del overlay. Los cambios se aplican al momento."));
        SyncSection(ui::icon::Star, i18n::T("Style", "Estilo"));
        changed |= DrawStyleBubbles(v);
        const bool styleAnimates = ui::StyleAt(blu::Gate(v.appearance, blu::Active()).style).animated;
        SyncSection(ui::icon::Speed, i18n::T("Animations", "Animaciones"));
        changed |= SettingRow("animated", i18n::T("Animated effects", "Efectos animados"),
                              i18n::T("Moving light, glitter and glow on styles that have them. Off shows a still frame.",
                                      "Luz en movimiento, brillos y destellos en los estilos que los tienen. Apagado muestra una imagen fija."),
                              &v.appearance.animated, styleAnimates,
                              styleAnimates ? nullptr : i18n::T("This style has no animation.", "Este estilo no tiene animación."));
        SyncSection(ui::icon::Edit, i18n::T("Colours", "Colores"));
        changed |= DrawAppearanceColors(v);
        SyncSection(ui::icon::Settings, i18n::T("Opacity", "Opacidad"));
        changed |= DrawOpacitySlider(v);
        break;
    }
    case kSettingsBlu:
        SectionHeader("ReFix BLU", i18n::T("The membership that unlocks the look and the sounds.",
                                           "La membresía que desbloquea el aspecto y los sonidos."));
        if (DrawBluSection()) OpenUrl(blu::kStoreUrl);
        break;
    case kSettingsEmulation:
        DrawEmulationSettings();
        if (langRestartPending_ || g_officialWarnOpen) closeImmediate = true;
        break;
    case kSettingsGameConfig: {
        bool requestRestart = false;
        ini_editor::DrawIniEditorSection(&requestRestart);
        if (requestRestart) {
            closeImmediate = true;
            RestartGame();
        }
        break;
    }
    default:
        DrawSyncSettings();
        break;
    }
    ImGui::EndChild();
    if (TakeBluRequest()) {
        if (settingsSection_ == kSettingsGameConfig && ini_editor::IniEditor_IsDirty()) {
            g_pendingSettingsTab = kSettingsBlu;
            g_pendingSettingsClose = false;
            g_iniDiscardConfirmOpen = true;
        } else {
            settingsSection_ = kSettingsBlu;
        }
    }

    bool doRestore = false;
    if (g_restoreConfirmOpen) {
        if (!ImGui::IsPopupOpen("##confirm_restore_defaults")) {
            ui::AnimFor("##confirm_restore_defaults").Reset();
            ui::AnimFor("##confirm_restore_defaults").Open();
            ImGui::OpenPopup("##confirm_restore_defaults");
        }
    }
    {
        ui::ModalAnim& confirmAnim = ui::AnimFor("##confirm_restore_defaults");
        if (ImGui::IsPopupOpen("##confirm_restore_defaults")) {
            if (confirmAnim.Step(GetTickCount64())) {
                g_restoreConfirmOpen = false;
            }
            if (confirmAnim.Animating()) host::Wake();
            ImGui::SetNextWindowPos(ImVec2(viewport.x * 0.5f, viewport.y * 0.5f + confirmAnim.SlideY()), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
            ImGui::SetNextWindowSize(ImVec2(std::min(ui::S(480.0f), viewport.x - ui::S(24.0f)), 0));
            ImGui::PushStyleVar(ImGuiStyleVar_Alpha, g_restoreConfirmOpen ? confirmAnim.Alpha() : 0.0f);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(ui::S(24), ui::S(22)));
            if (ImGui::BeginPopupModal("##confirm_restore_defaults", nullptr,
                                       ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings)) {
                ui::WindowDecor();
                if (!g_restoreConfirmOpen) {
                    confirmAnim.Reset();
                    ImGui::CloseCurrentPopup();
                    ImGui::EndPopup();
                } else {
                    const bool disabledForExit = confirmAnim.closing;
                    if (disabledForExit) ImGui::BeginDisabled();
                    const float availW = ImGui::GetContentRegionAvail().x;
                    DrawModalHeading(ui::icon::Warning, ui::color::SyncPending,
                                     i18n::T("Restore default settings?", "¿Restaurar ajustes por defecto?"));
                    ImGui::Dummy(ImVec2(0, ui::S(8)));
                    ImGui::PushFont(f.body);
                    ImGui::PushTextWrapPos(0.0f);
                    ui::TextColored(ui::color::Muted,
                                    i18n::T("This resets shortcut, game behavior, screen mode, appearance, notifications, sound, "
                                            "language (English), NVIDIA Reflex, preferred network adapter and emulation bridge to defaults.\n\n"
                                            "Your profiles, saves and cloud sync stay untouched.",
                                            "Esto restablece atajo, comportamiento, modo de pantalla, aspecto, notificaciones, sonido, "
                                            "idioma (English), NVIDIA Reflex, adaptador de red y puente de emulación.\n\n"
                                            "Tus perfiles, partidas y sincronización en la nube no se modifican."));
                    ImGui::PopTextWrapPos();
                    ImGui::PopFont();
                    ImGui::Dummy(ImVec2(0, ui::S(16)));
                    const float gap = ui::S(10);
                    const float btnW = (availW - gap) * 0.5f;
                    const ImVec2 bs(btnW, ui::S(40));
                    if (ui::DangerButton(i18n::T("Restore defaults", "Restaurar valores"), bs)) {
                        doRestore = true;
                        confirmAnim.BeginExit();
                    }
                    ImGui::SameLine(0, gap);
                    if (ui::SecondaryButton(i18n::T("Cancel", "Cancelar"), bs) ||
                        ImGui::IsKeyPressed(ImGuiKey_Escape) ||
                        ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false)) {
                        confirmAnim.BeginExit();
                    }
                    if (disabledForExit) ImGui::EndDisabled();
                    ImGui::EndPopup();
                }
            }
            ImGui::PopStyleVar(2);
        }
    }

    if (doRestore) {
        sound::StopDemo();
        settings::MarkDisplayCustomized(false);
        v = settings::Values();
        g_draftDisplayMode = v.displayMode;
        g_draftWindowW = v.windowWidth;
        g_draftWindowH = v.windowHeight;
        g_draftPerGameDisplay = v.perGameDisplay;
        settings::Set(v);
        i18n::Set(i18n::Lang::En);
        ui::ApplyStyle(ui::F().scale);
        settings::SetPreferredNetworkAdapter("");
        g_adapterRestartHint = false;
        settings::SetBridgeSettings(settings::BridgeSettings{ settings::BridgeMode::Spacewar, 0 });
#if REFIX_STEAM_LINK
        steamlink::SetMaskAppId(0);
        if (steamlink::BridgeAppId() != 480) {
            steamlink::SetBridgeAppId(480);
            if (steamlink::GetState() != steamlink::State::Off) {
                steamlink::Disable();
                steamlink::SetLocalGame(appId_);
                steamlink::Enable();
            }
        }
#endif
        settings::MarkDisplayCustomized(false);
        settings::ApplyDisplayToWindow(host::CurrentGame().hwnd, v);
        changed = false;
        ShowInfo(i18n::T("Defaults restored", "Valores restaurados"),
                 i18n::T("Overlay settings were reset to their defaults.",
                         "Los ajustes del overlay se restauraron a sus valores por defecto."));
    }
    if (changed) {
        settings::Set(v);
        if (settingsSection_ == kSettingsAppearance) ui::ApplyStyle(ui::F().scale);
    }

    if (!g_restoreConfirmOpen && !g_iniDiscardConfirmOpen &&
        !ImGui::IsPopupOpen("##confirm_restore_defaults") && !ImGui::IsPopupOpen("##confirm_ini_discard") &&
        (ImGui::IsKeyPressed(ImGuiKey_Escape) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false))) {
        close = true;
    }
    if (close && !closeImmediate && settingsSection_ == kSettingsGameConfig && ini_editor::IniEditor_IsDirty()) {
        g_pendingSettingsTab = -1;
        g_pendingSettingsClose = true;
        g_iniDiscardConfirmOpen = true;
        close = false;
    }
    if (g_iniDiscardConfirmOpen) {
        if (!ImGui::IsPopupOpen("##confirm_ini_discard")) ImGui::OpenPopup("##confirm_ini_discard");
        ImGui::SetNextWindowPos(ImVec2(viewport.x * 0.5f, viewport.y * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSize(ImVec2(std::min(ui::S(460.0f), viewport.x - ui::S(24.0f)), 0));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(ui::S(24), ui::S(22)));
        if (ImGui::BeginPopupModal("##confirm_ini_discard", nullptr,
                                   ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings)) {
            ui::WindowDecor();
            DrawModalHeading(ui::icon::Warning, ui::color::SyncPending,
                             i18n::T("Unsaved ReFix.ini changes", "Cambios sin guardar en ReFix.ini"));
            ImGui::Dummy(ImVec2(0, ui::S(8)));
            ImGui::PushFont(f.body);
            ImGui::PushTextWrapPos(0.0f);
            ui::TextColored(ui::color::Muted,
                            i18n::T("You have unsaved changes in ReFix.ini. Discard them and leave this section?",
                                    "Tienes cambios sin guardar en ReFix.ini. ¿Descartarlos y salir de esta sección?"));
            ImGui::PopTextWrapPos();
            ImGui::PopFont();
            ImGui::Dummy(ImVec2(0, ui::S(16)));
            const float gap = ui::S(10);
            const float btnW = (ImGui::GetContentRegionAvail().x - gap) * 0.5f;
            const ImVec2 bs(btnW, ui::S(40));
            if (ui::DangerButton(i18n::T("Discard changes", "Descartar cambios"), bs)) {
                ini_editor::IniEditor_DiscardChanges();
                g_iniDiscardConfirmOpen = false;
                if (g_pendingSettingsClose) {
                    close = true;
                } else if (g_pendingSettingsTab >= 0) {
                    settingsSection_ = g_pendingSettingsTab;
                }
                g_pendingSettingsTab = -1;
                g_pendingSettingsClose = false;
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine(0, gap);
            if (ui::SecondaryButton(i18n::T("Keep editing", "Seguir editando"), bs) ||
                ImGui::IsKeyPressed(ImGuiKey_Escape) ||
                ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false)) {
                g_iniDiscardConfirmOpen = false;
                g_pendingSettingsTab = -1;
                g_pendingSettingsClose = false;
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
        ImGui::PopStyleVar();
    }
    if (disabledForExit) {
        ImGui::EndDisabled();
    }
    if (closeImmediate) {
        settingsOpen_ = false;
        g_iniDiscardConfirmOpen = false;
        g_pendingSettingsTab = -1;
        g_pendingSettingsClose = false;
        ini_editor::IniEditor_Unload();
        anim.Reset();
        ImGui::CloseCurrentPopup();
    } else if (!disabledForExit && close) {
        anim.BeginExit();
    }
    ImGui::EndPopup();
}

void DrawModalHeading(const char* glyph, ImU32 glyphCol, const char* title) {
    const ui::Fonts& f = ui::F();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    const float iconSize = f.heading->FontSize;
    const float textX = p0.x + ui::S(28);
    const float wrapW = std::max(ui::S(60), ImGui::GetContentRegionAvail().x - ui::S(28));
    const ImVec2 sz = f.heading->CalcTextSizeA(f.heading->FontSize, FLT_MAX, wrapW, title);
    const float lineH = f.heading->FontSize;
    ui::GlyphCentered(dl, f.body, iconSize, ImVec2(p0.x + ui::S(10), p0.y + lineH * 0.5f), glyphCol, glyph);
    dl->AddText(f.heading, f.heading->FontSize, ImVec2(textX, p0.y), ui::color::Text, title, nullptr, wrapW);
    ImGui::SetCursorScreenPos(p0);
    ImGui::Dummy(ImVec2(ImGui::GetContentRegionAvail().x, std::max(lineH, sz.y)));
}

void App::DrawOverlayCautionModals(ImVec2 viewport) {
    if (g_officialWarnOpen && ui::BeginCenteredModal("##official_warn", 520.0f)) {
        const float availW = ImGui::GetContentRegionAvail().x;
        DrawModalHeading(ui::icon::Warning, IM_COL32(245, 185, 66, 255),
                         i18n::T("Enable experimental official servers?",
                                 "¿Activar servidores oficiales (experimental)?"));
        ImGui::Dummy(ImVec2(0, ui::S(10)));

        DrawFormattedNotice(
            i18n::T("• This is an **experimental feature**.\n\n"
                    "• You will **not** be able to connect with players on the **ReFix network** or your **LAN**, "
                    "unless they also own the game on Steam.\n\n"
                    "• It is **impossible to play together with another instance on the same PC** while this option is enabled.",
                    "• Esta es una **función experimental**.\n\n"
                    "• **No podrás conectarte** con jugadores de la **red de ReFix** ni de tu **LAN**, "
                    "a menos que también tengan el juego comprado.\n\n"
                    "• Es **imposible jugar junto con otra instancia en la misma PC** mientras esta opción esté activa."),
            availW);

        ImGui::Dummy(ImVec2(0, ui::S(16)));
        const float gap = ui::S(10);
        const float btnW = (availW - gap) * 0.5f;
        const ImVec2 bs(btnW, ui::S(40));
        if (ui::PrimaryButton(i18n::T("Enable anyway", "Activar de todos modos"), bs)) {
            g_officialWarnOpen = false;
            ImGui::CloseCurrentPopup();
            settings::BridgeSettings bsNext = settings::GetBridgeSettings();
            bsNext.mode = settings::BridgeMode::CurrentGame;
            bsNext.officialServers = true;
            settings::SetBridgeSettings(bsNext);
            if (!settings::IsOfficialServersActive()) {
                langRestartPending_ = true;
                restartIsEmulation_ = true;
                restartToOfficial_ = true;
                langRestartLabel_ = i18n::T("Official servers selected", "Servidores oficiales seleccionados");
            }
        }
        ImGui::SameLine(0, gap);
        if (ui::SecondaryButton(i18n::T("Cancel", "Cancelar"), bs) ||
            ImGui::IsKeyPressed(ImGuiKey_Escape) ||
            ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false)) {
            g_officialWarnOpen = false;
            ImGui::CloseCurrentPopup();
            settingsRequested_ = true;
        }
        ImGui::EndPopup();
        return;
    }

    if (!g_overlayWarn1Open && !g_overlayWarn2Open && !ImGui::IsPopupOpen("##overlay_warn1") && !ImGui::IsPopupOpen("##overlay_warn2")) {
        return;
    }
    const ui::Fonts& f = ui::F();
    const ImVec2 vp = viewport;

    // Confirmation Warning 1 Modal
    ui::ModalAnim& w1Anim = ui::AnimFor("##overlay_warn1");
    if (g_overlayWarn1Open) {
        w1Anim.Reset();
        w1Anim.Open();
        ImGui::OpenPopup("##overlay_warn1");
        g_overlayWarn1Open = false;
    }
    w1Anim.Step(GetTickCount64());
    if (w1Anim.Animating()) host::Wake();
    ImGui::SetNextWindowPos(ImVec2(vp.x * 0.5f, vp.y * 0.5f + w1Anim.SlideY()), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(ui::S(540), 0));
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, w1Anim.Alpha());
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(ui::S(24), ui::S(20)));
    ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, ui::S(8));
    ImGui::PushStyleColor(ImGuiCol_PopupBg, ui::color::Popup);
    if (ImGui::BeginPopupModal("##overlay_warn1", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_AlwaysAutoResize)) {
        ui::WindowDecor();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const bool isSteam = (g_pendingOverlayAction == OverlayAction::Steam);
        const float availW = ImGui::GetContentRegionAvail().x;

        // Header
        ImGui::PushFont(f.heading);
        ui::TextColored(ui::color::Danger, ui::icon::Warning);
        ImGui::SameLine(0, ui::S(8));
        ui::TextColored(ui::color::Danger,
                        isSteam ? i18n::T("Replace with Steam Overlay?", "¿Reemplazar por Overlay de Steam?")
                                : i18n::T("Disable Overlay Completely?", "¿Desactivar Overlay Completamente?"));
        ImGui::PopFont();

        ImGui::PushFont(f.caption);
        ui::TextColored(ui::color::DangerMuted,
                        isSteam ? i18n::T("Step 1 of 2: Switch overlay provider", "Paso 1 de 2: Cambiar proveedor de overlay")
                                : i18n::T("Step 1 of 2: Disable overlay provider", "Paso 1 de 2: Desactivar proveedor de overlay"));
        ImGui::PopFont();

        ImGui::Dummy(ImVec2(0, ui::S(8)));
        dl->AddLine(ImGui::GetCursorScreenPos(), ImVec2(ImGui::GetCursorScreenPos().x + availW, ImGui::GetCursorScreenPos().y), ui::color::Border);
        ImGui::Dummy(ImVec2(0, ui::S(8)));

        // Warning card container
        const ImVec2 cardP0 = ImGui::GetCursorScreenPos();
        dl->ChannelsSplit(2);
        dl->ChannelsSetCurrent(1);
        ImGui::Dummy(ImVec2(0, ui::S(14)));
        ImGui::Indent(ui::S(16));
        const float cardInnerW = availW - ui::S(32);

        if (isSteam) {
            DrawFormattedNotice(
                i18n::T("Are you sure you want to **replace the ReFix overlay** with the **official Steam overlay**?\n\n"
                        "• The ReFix overlay will stop running and **Steam will take over**.\n"
                        "• You will be asked for a **final confirmation** in the next step.",
                        "¿Estás seguro de que deseas **reemplazar el overlay de ReFix** por el **oficial de Steam**?\n\n"
                        "• El overlay de ReFix dejará de funcionar para este juego y **Steam tomará el control**.\n"
                        "• Se te solicitará una **confirmación final** en el siguiente paso."),
                cardInnerW);
        } else {
            DrawFormattedNotice(
                i18n::T("Are you sure you want to **completely disable the overlay**?\n\n"
                        "• **Neither ReFix nor Steam overlay** will be displayed in this game.\n"
                        "• You will be asked for a **final confirmation** in the next step.",
                        "¿Estás seguro de que deseas **desactivar completamente el overlay**?\n\n"
                        "• **Ni el overlay de ReFix ni el de Steam** se mostrarán en este juego.\n"
                        "• Se te solicitará una **confirmación final** en el siguiente paso."),
                cardInnerW);
        }

        ImGui::Unindent(ui::S(16));
        ImGui::Dummy(ImVec2(0, ui::S(14)));
        const ImVec2 cardP1(cardP0.x + availW, ImGui::GetCursorScreenPos().y);
        dl->ChannelsSetCurrent(0);
        ui::DrawElement(dl, cardP0, cardP1, ui::color::Row, ui::S(8));
        dl->AddRect(cardP0, cardP1, ui::Fade(ui::color::Danger, 0.45f), ui::S(8), 0, ui::S(1.0f));
        dl->ChannelsMerge();

        ImGui::Dummy(ImVec2(0, ui::S(16)));

        const float gap = ui::S(12);
        const float btnW = (availW - gap) * 0.5f;
        const ImVec2 bs(btnW, ui::S(40));

        if (ui::DangerButton(i18n::T("Proceed to Step 2", "Proceder al Paso 2"), bs)) {
            ImGui::CloseCurrentPopup();
            g_overlayWarn2Open = true;
            g_overlayHoldTime = 0.0f;
        }
        ImGui::SameLine(0, gap);
        if (ui::SecondaryButton(i18n::T("Cancel", "Cancelar"), bs) || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            ImGui::CloseCurrentPopup();
            g_pendingOverlayAction = OverlayAction::None;
            settingsOpen_ = true;
            settingsRequested_ = true;
        }
        ImGui::EndPopup();
    }
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(3);

    // Confirmation Warning 2 Modal (Click and Hold to confirm with decremental charge)
    ui::ModalAnim& w2Anim = ui::AnimFor("##overlay_warn2");
    if (g_overlayWarn2Open) {
        w2Anim.Reset();
        w2Anim.Open();
        ImGui::OpenPopup("##overlay_warn2");
        g_overlayWarn2Open = false;
        g_overlayHoldTime = 0.0f;
    }
    w2Anim.Step(GetTickCount64());
    if (w2Anim.Animating()) host::Wake();
    ImGui::SetNextWindowPos(ImVec2(vp.x * 0.5f, vp.y * 0.5f + w2Anim.SlideY()), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(ui::S(540), 0));
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, w2Anim.Alpha());
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(ui::S(24), ui::S(20)));
    ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, ui::S(8));
    ImGui::PushStyleColor(ImGuiCol_PopupBg, ui::color::Popup);
    if (ImGui::BeginPopupModal("##overlay_warn2", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_AlwaysAutoResize)) {
        ui::WindowDecor();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const bool isSteam = (g_pendingOverlayAction == OverlayAction::Steam);
        const float availW = ImGui::GetContentRegionAvail().x;

        // Header
        ImGui::PushFont(f.heading);
        ui::TextColored(ui::color::Danger, ui::icon::Warning);
        ImGui::SameLine(0, ui::S(8));
        ui::TextColored(ui::color::Danger,
                        isSteam ? i18n::T("Important Confirmation: Steam Overlay", "Confirmación importante: Overlay de Steam")
                                : i18n::T("Important Confirmation: Disable Overlay", "Confirmación importante: Desactivar Overlay"));
        ImGui::PopFont();

        ImGui::PushFont(f.caption);
        ui::TextColored(ui::color::DangerMuted,
                        i18n::T("Step 2 of 2: Critical confirmation & automatic game restart",
                                "Paso 2 de 2: Confirmación crítica y reinicio automático del juego"));
        ImGui::PopFont();

        ImGui::Dummy(ImVec2(0, ui::S(8)));
        dl->AddLine(ImGui::GetCursorScreenPos(), ImVec2(ImGui::GetCursorScreenPos().x + availW, ImGui::GetCursorScreenPos().y), ui::color::Border);
        ImGui::Dummy(ImVec2(0, ui::S(8)));

        // Warning card container with ChannelsSplit
        const ImVec2 cardP0 = ImGui::GetCursorScreenPos();
        dl->ChannelsSplit(2);
        dl->ChannelsSetCurrent(1);
        ImGui::Dummy(ImVec2(0, ui::S(14)));
        ImGui::Indent(ui::S(16));
        const float cardInnerW = availW - ui::S(32);

        if (isSteam) {
            DrawFormattedNotice(
                i18n::T("CRITICAL NOTICE: This will write **Enabled=false** and **BlockSteamOverlay=false** in **ReFix.ini**.\n\n"
                        "• Once disabled, **it CANNOT be reactivated from the in-game interface**.\n"
                        "• You will ONLY be able to reactivate it by editing **ReFix.ini** manually in the game directory.\n"
                        "• The game **will restart automatically** immediately upon confirmation.",
                        "AVISO CRÍTICO: Esta acción escribirá **Enabled=false** y **BlockSteamOverlay=false** en **ReFix.ini**.\n\n"
                        "• Una vez desactivado, **NO se podrá reactivar desde la interfaz del juego**.\n"
                        "• ÚNICAMENTE podrás reactivarlo editando **ReFix.ini** manualmente en la carpeta del juego.\n"
                        "• El juego **se reiniciará automáticamente** de inmediato al confirmar."),
                cardInnerW);
        } else {
            DrawFormattedNotice(
                i18n::T("CRITICAL NOTICE: This will write **Enabled=false** and **BlockSteamOverlay=true** in **ReFix.ini**.\n\n"
                        "• Both overlays will be **completely disabled** in this game.\n"
                        "• You will ONLY be able to reactivate it by editing **ReFix.ini** manually in the game directory.\n"
                        "• The game **will restart automatically** immediately upon confirmation.",
                        "AVISO CRÍTICO: Esta acción escribirá **Enabled=false** y **BlockSteamOverlay=true** en **ReFix.ini**.\n\n"
                        "• Ambos overlays quedarán **completamente desactivados** en este juego.\n"
                        "• ÚNICAMENTE podrás reactivarlo editando **ReFix.ini** manualmente en la carpeta del juego.\n"
                        "• El juego **se reiniciará automáticamente** de inmediato al confirmar."),
                cardInnerW);
        }

        ImGui::Unindent(ui::S(16));
        ImGui::Dummy(ImVec2(0, ui::S(14)));
        const ImVec2 cardP1(cardP0.x + availW, ImGui::GetCursorScreenPos().y);
        dl->ChannelsSetCurrent(0);
        ui::DrawElement(dl, cardP0, cardP1, ui::color::Row, ui::S(8));
        dl->AddRect(cardP0, cardP1, ui::Fade(ui::color::Danger, 0.45f), ui::S(8), 0, ui::S(1.0f));
        dl->ChannelsMerge();

        ImGui::Dummy(ImVec2(0, ui::S(16)));

        // Action buttons: Hold to confirm on left, Cancel on right
        constexpr float kMaxHoldSeconds = 5.0f;
        const float dt = ImGui::GetIO().DeltaTime;
        const float cancelW = ui::S(110);
        const float gap = ui::S(12);
        const float holdW = availW - cancelW - gap;
        const float btnH = ui::S(40);

        const ImVec2 hp0 = ImGui::GetCursorScreenPos();
        const ImVec2 hp1(hp0.x + holdW, hp0.y + btnH);

        ImGui::InvisibleButton("##hold_btn", ImVec2(holdW, btnH));
        const bool isHolding = ImGui::IsItemActive();
        const bool isHovered = ImGui::IsItemHovered();
        const bool isFocused = ImGui::IsItemFocused();

        if (isHovered) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        }

        if (isHolding) {
            g_overlayHoldTime = std::min(kMaxHoldSeconds, g_overlayHoldTime + dt);
        } else {
            // Rapid discharge when released
            g_overlayHoldTime = std::max(0.0f, g_overlayHoldTime - dt * 8.0f);
        }

        // Decremental fill curve: p = 1.0 - (1.0 - (t / 5.0))^2.2
        const float u = std::clamp(g_overlayHoldTime / kMaxHoldSeconds, 0.0f, 1.0f);
        const float fillProgress = 1.0f - std::pow(1.0f - u, 2.2f);

        // Draw hold button base (reddish theme for both critical actions)
        const ImU32 baseBg = isHovered ? IM_COL32(52, 22, 26, 255) : IM_COL32(38, 16, 20, 255);
        const ImU32 borderColor = (isHovered || isFocused) ? ui::color::Danger : ui::Fade(ui::color::Danger, 0.6f);
        const ImU32 fillBg = IM_COL32(230, 50, 60, 240);

        dl->AddRectFilled(hp0, hp1, baseBg, ui::S(8));
        dl->AddRect(hp0, hp1, borderColor, ui::S(8), 0, ui::S(1.5f));

        if (isFocused && !isHolding) {
            dl->AddRect(ImVec2(hp0.x - ui::S(2), hp0.y - ui::S(2)),
                        ImVec2(hp1.x + ui::S(2), hp1.y + ui::S(2)),
                        ui::Fade(ui::color::Danger, 0.7f), ui::S(8), 0, ui::S(1.5f));
        }

        // Draw fill bar
        if (fillProgress > 0.002f) {
            dl->PushClipRect(hp0, ImVec2(hp0.x + holdW * fillProgress, hp1.y), true);
            dl->AddRectFilled(hp0, hp1, fillBg, ui::S(8));
            dl->PopClipRect();

            // Specular charging beam line at leading edge
            if (fillProgress < 0.998f) {
                const float leadX = hp0.x + holdW * fillProgress;
                dl->AddLine(ImVec2(leadX, hp0.y + ui::S(1)), ImVec2(leadX, hp1.y - ui::S(1)),
                            IM_COL32(255, 220, 220, 220), ui::S(2.0f));
            }
        }

        // Button label
        ImGui::PushFont(f.strong);
        char holdLabel[128];
        if (g_overlayHoldTime <= 0.05f) {
            snprintf(holdLabel, sizeof(holdLabel), "%s  %s",
                     isSteam ? ui::icon::Switch : ui::icon::Warning,
                     i18n::T("Hold to restart (5s)", "Mantén presionado para reiniciar (5s)"));
        } else {
            float rem = std::max(0.0f, kMaxHoldSeconds - g_overlayHoldTime);
            snprintf(holdLabel, sizeof(holdLabel), "%s  %s (%.1fs)",
                     ui::icon::Refresh,
                     i18n::T("Holding to restart...", "Manteniendo para reiniciar..."), rem);
        }
        const ImVec2 lsize = ImGui::CalcTextSize(holdLabel);
        dl->AddText(f.strong, f.strong->FontSize,
                    ImVec2(hp0.x + (holdW - lsize.x) * 0.5f + 1, hp0.y + (btnH - lsize.y) * 0.5f + 1),
                    IM_COL32(0, 0, 0, 160), holdLabel);
        dl->AddText(f.strong, f.strong->FontSize,
                    ImVec2(hp0.x + (holdW - lsize.x) * 0.5f, hp0.y + (btnH - lsize.y) * 0.5f),
                    ui::color::Text, holdLabel);
        ImGui::PopFont();

        // Cancel button
        ImGui::SameLine(0, gap);
        if (ui::SecondaryButton(i18n::T("Cancel", "Cancelar"), ImVec2(cancelW, btnH)) || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            g_overlayHoldTime = 0.0f;
            g_pendingOverlayAction = OverlayAction::None;
            ImGui::CloseCurrentPopup();
            settingsOpen_ = true;
            settingsRequested_ = true;
        }

        // Check if hold duration completed
        if (g_overlayHoldTime >= kMaxHoldSeconds) {
            g_overlayHoldTime = 0.0f;
            const auto action = g_pendingOverlayAction;
            g_pendingOverlayAction = OverlayAction::None;
            ImGui::CloseCurrentPopup();
            CloseOverlay();

            if (action == OverlayAction::Steam) {
                settings::ReplaceWithSteamOverlay();
            } else if (action == OverlayAction::DisableAll) {
                settings::DisableOverlayCompletely();
            }
            App::Get().RestartGame();
        }

        ImGui::EndPopup();
    }
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(3);
}

void App::DrawDisplayConfirmModal(ImVec2 viewport) {
    if (!displayConfirm_.active && !ImGui::IsPopupOpen("##display_confirm")) return;
    if (!ui::BeginCenteredModal("##display_confirm", 400.0f)) return;
    if (!displayConfirm_.active) {
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return;
    }

    const ui::Fonts& f = ui::F();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ULONGLONG now = GetTickCount64();
    const ULONGLONG remMs = (displayConfirm_.deadlineMs > now) ? (displayConfirm_.deadlineMs - now) : 0;
    const int remSec = (int)((remMs + 999) / 1000);
    const float frac = std::clamp((float)remMs / (float)DisplayConfirm::kTimeoutMs, 0.0f, 1.0f);

    ImGui::PushFont(f.heading);
    ui::TextColored(ui::color::Text, i18n::T("Keep display changes?", "¿Mantener cambios de pantalla?"));
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(0, ui::S(10)));

    // Framed notice card matching overlay theme tokens
    const ImVec2 cardMin = ImGui::GetCursorScreenPos();
    const float cardW = ImGui::GetContentRegionAvail().x;
    const float pad = ui::S(12);
    dl->ChannelsSplit(2);
    dl->ChannelsSetCurrent(1);
    ImGui::SetCursorScreenPos(ImVec2(cardMin.x + pad, cardMin.y + pad));
    ImGui::BeginGroup();
    ImGui::PushTextWrapPos(cardMin.x + cardW - pad);

    char modeBuf[128];
    if (displayConfirm_.pending.displayMode == settings::DisplayMode::Windowed) {
        snprintf(modeBuf, sizeof(modeBuf), "%s (%d x %d)",
                 i18n::T("Windowed", "Modo ventana"),
                 displayConfirm_.pending.windowWidth,
                 displayConfirm_.pending.windowHeight);
    } else if (displayConfirm_.pending.displayMode == settings::DisplayMode::Fullscreen) {
        snprintf(modeBuf, sizeof(modeBuf), "%s", i18n::T("Fullscreen", "Pantalla completa"));
    } else {
        snprintf(modeBuf, sizeof(modeBuf), "%s", i18n::T("Fullscreen Windowed", "Ventana sin bordes"));
    }

    ImGui::PushFont(f.strong);
    ui::TextColored(ui::color::Text, modeBuf);
    ImGui::PopFont();
    if (displayConfirm_.pending.perGameDisplay) {
        ImGui::Dummy(ImVec2(0, ui::S(2)));
        ImGui::PushFont(f.caption);
        ui::TextColored(ui::color::Accent, i18n::T("Saved only for this game", "Guardado solo para este juego"));
        ImGui::PopFont();
    }
    ImGui::Dummy(ImVec2(0, ui::S(6)));

    char timerBuf[128];
    snprintf(timerBuf, sizeof(timerBuf),
             i18n::T("Reverting automatically in %d s", "Revertiendo automáticamente en %d s"),
             remSec);
    ImGui::PushFont(f.caption);
    ui::TextColored(ui::color::Muted, timerBuf);
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(0, ui::S(8)));

    // Smooth countdown progress bar
    const ImVec2 barPos = ImGui::GetCursorScreenPos();
    const float barW = cardW - 2 * pad;
    const float barH = ui::S(5);
    dl->AddRectFilled(barPos, ImVec2(barPos.x + barW, barPos.y + barH),
                      ui::color::Border, ui::S(3));
    if (frac > 0.0f) {
        dl->AddRectFilled(barPos, ImVec2(barPos.x + barW * frac, barPos.y + barH),
                          ui::color::Accent, ui::S(3));
    }
    ImGui::Dummy(ImVec2(barW, barH));

    ImGui::PopTextWrapPos();
    ImGui::EndGroup();
    const ImVec2 cardMax(cardMin.x + cardW, ImGui::GetItemRectMax().y + pad);
    dl->ChannelsSetCurrent(0);
    ui::DrawElement(dl, cardMin, cardMax, ui::color::Row, ui::S(8));
    dl->AddRect(cardMin, cardMax, ui::color::Border, ui::S(8), 0, 1.0f);
    dl->ChannelsMerge();
    ImGui::SetCursorScreenPos(ImVec2(cardMin.x, cardMax.y));
    ImGui::Dummy(ImVec2(0, ui::S(14)));

    const float gap = ui::S(10);
    const float btnW = (ImGui::GetContentRegionAvail().x - gap) * 0.5f;
    const float btnH = ui::S(36);
    if (ui::PrimaryButton(i18n::T("Keep changes", "Mantener"), ImVec2(btnW, btnH))) {
        ConfirmDisplaySettings();
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine(0, gap);
    if (ui::SecondaryButton(i18n::T("Revert", "Revertir"), ImVec2(btnW, btnH)) ||
        ImGui::IsKeyPressed(ImGuiKey_Escape) ||
        ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false)) {
        RevertDisplaySettings();
        ImGui::CloseCurrentPopup();
    }

    ImGui::EndPopup();
}

void App::DrawLangRestartModal(ImVec2 viewport) {
    if (!langRestartPending_) return;
    if (!ui::BeginCenteredModal("##langrestart", 460.0f)) return;

    const ui::Fonts& f = ui::F();
    DrawModalHeading(restartIsEmulation_ ? ui::icon::Switch : ui::icon::Globe, ui::color::Accent,
                     restartIsEmulation_
                         ? i18n::T("Restart to apply emulation mode?", "¿Reiniciar para aplicar el modo de emulación?")
                         : i18n::T("Restart game to apply language?", "¿Reiniciar el juego para aplicar el idioma?"));

    ImGui::Dummy(ImVec2(0, ui::S(6)));
    if (!langRestartLabel_.empty()) {
        ImGui::PushFont(f.strong);
        ui::TextColored(ui::color::Text, langRestartLabel_.c_str());
        ImGui::PopFont();
        ImGui::Dummy(ImVec2(0, ui::S(4)));
    }
    ImGui::PushFont(f.body);
    ImGui::PushTextWrapPos(0.0f);
    ui::TextColored(ui::color::Muted,
                    restartIsEmulation_
                        ? i18n::T("Platform emulation, authentication, and network routing changes take effect when the game starts. Save your progress first.",
                                  "Los cambios de emulación de plataforma, autenticación y red se aplican al iniciar el juego. Guarda tu progreso primero.")
                        : i18n::T("Most games only read the Steam language at startup. Save your game before restarting.",
                                  "La mayoría de los juegos solo leen el idioma de Steam al iniciar. Guarda tu partida antes de reiniciar."));
    ImGui::PopTextWrapPos();
    ImGui::PopFont();

    ImGui::Dummy(ImVec2(0, ui::S(14)));
    const float gap = ui::S(10);
    const float btnW = (ImGui::GetContentRegionAvail().x - gap) * 0.5f;
    const ImVec2 bs(btnW, ui::S(40));
    if (ui::PrimaryButton(i18n::T("Restart now", "Reiniciar ahora"), bs)) {
        langRestartPending_ = false;
        ImGui::CloseCurrentPopup();
        RestartGame();
    }
    ImGui::SameLine(0, gap);
    if (ui::SecondaryButton(i18n::T("Later", "Más tarde"), bs) ||
        ImGui::IsKeyPressed(ImGuiKey_Escape) ||
        ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false)) {
        langRestartPending_ = false;
        ImGui::CloseCurrentPopup();
    }

    ImGui::EndPopup();
}

namespace {

std::string Clock(uint64_t filetime) {
    FILETIME ft{ (DWORD)filetime, (DWORD)(filetime >> 32) }, local;
    SYSTEMTIME st;
    FileTimeToLocalFileTime(&ft, &local);
    FileTimeToSystemTime(&local, &st);
    char buf[32];
    snprintf(buf, sizeof(buf), "%02u/%02u %02u:%02u", st.wDay, st.wMonth, st.wHour, st.wMinute);
    return buf;
}

// Live state of the sync, for the destination in use.
std::pair<std::string, ImU32> SyncLine() {
    const sync::Status s = sync::Get();
    if (s.checkingCloud || s.activity == sync::Activity::CheckingCloud) {
        return { i18n::T("Checking cloud profiles...", "Comprobando perfiles en la nube..."), ui::color::Accent };
    }
    if (s.activity == sync::Activity::Switching) {
        return { i18n::T("Connecting to provider...", "Conectando con el proveedor..."), ui::color::Accent };
    }
    if (s.activity == sync::Activity::Uploading) {
        return { i18n::T("Uploading to cloud...", "Subiendo a la nube..."), ui::color::Accent };
    }
    if (s.activity == sync::Activity::Downloading) {
        return { i18n::T("Downloading from cloud...", "Descargando de la nube..."), ui::color::Accent };
    }
    const std::string when = s.lastSync ? Clock(s.lastSync) : std::string();
    switch (s.state) {
    case sync::State::Synced:
        return { std::string(i18n::T("Synced", "Sincronizado")) + (when.empty() ? "" : " \xC2\xB7 " + when), ui::color::SyncOk };
    case sync::State::Syncing: return { i18n::T("Syncing now...", "Sincronizando..."), ui::color::Accent };
    case sync::State::Pending: return { i18n::T("Changes waiting to sync", "Cambios esperando para sincronizar"), ui::color::SyncPending };
    case sync::State::Failed: return { i18n::T("Last sync failed", "Falló la última sincronización"), ui::color::Danger };
    case sync::State::Unavailable: return { i18n::T("Not reachable right now", "No disponible ahora"), ui::color::SyncPending };
    default: return { i18n::T("This profile does not sync", "Este perfil no se sincroniza"), ui::color::Muted };
    }
}

bool IsSyncBusy(const sync::Status& s) {
    return s.checkingCloud || s.activity != sync::Activity::Idle || s.state == sync::State::Syncing;
}

// Service logos drawn with the draw list (no image files): Google Drive's three-colour triangle, OneDrive's cloud.
void DriveLogo(ImDrawList* dl, ImVec2 c, float size) {
    const float w = size, h = size * 0.87f;
    const ImVec2 o(c.x - w * 0.5f, c.y - h * 0.5f);
    auto P = [&](float x, float y) { return ImVec2(o.x + x * w, o.y + y * h); };
    auto quad = [&](ImVec2 a, ImVec2 b, ImVec2 c2, ImVec2 d, ImU32 col) { dl->AddQuadFilled(a, b, c2, d, col); };
    quad(P(0.34f, 0.00f), P(0.50f, 0.28f), P(0.17f, 0.86f), P(0.00f, 0.57f), IM_COL32(15, 157, 88, 255));    // green, left
    quad(P(0.34f, 0.00f), P(0.66f, 0.00f), P(1.00f, 0.57f), P(0.67f, 0.57f), IM_COL32(244, 180, 0, 255));    // yellow, right
    quad(P(0.17f, 0.86f), P(0.33f, 0.57f), P(1.00f, 0.57f), P(0.83f, 0.86f), IM_COL32(66, 133, 244, 255));   // blue, bottom
}

void OneDriveLogo(ImDrawList* dl, ImVec2 c, float size) {
    const ImU32 dark = IM_COL32(0, 120, 212, 255), light = IM_COL32(40, 168, 234, 255);
    const float u = size;
    auto at = [&](float x, float y) { return ImVec2(c.x + (x - 0.5f) * u, c.y + (y - 0.5f) * u); };
    dl->AddCircleFilled(at(0.36f, 0.56f), u * 0.20f, dark, 24);
    dl->AddCircleFilled(at(0.58f, 0.44f), u * 0.27f, light, 32);
    dl->AddCircleFilled(at(0.80f, 0.60f), u * 0.17f, light, 24);
    dl->AddRectFilled(at(0.18f, 0.58f), at(0.97f, 0.77f), light, u * 0.09f);
    dl->AddRectFilled(at(0.18f, 0.58f), at(0.45f, 0.77f), dark, u * 0.09f);
}

// Provider mark: the service's logo on a soft disc.
void ProviderBadge(ImDrawList* dl, ImVec2 c, float r, cloud::Provider p) {
    dl->AddCircleFilled(c, r, IM_COL32(255, 255, 255, 18), 32);
    dl->AddCircle(c, r, ui::color::Border, 32, ui::S(1));
    if (p == cloud::Provider::Google) DriveLogo(dl, ImVec2(c.x, c.y + r * 0.04f), r * 1.15f);
    else OneDriveLogo(dl, c, r * 1.3f);
}

// Card frame shared by the rows of the Syncing page; returns its top-left and leaves the cursor below it.
struct Card { ImVec2 p0, p1; float cy; };
Card BeginCard(float h, bool active) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    Card c;
    c.p0 = ImGui::GetCursorScreenPos();
    c.p1 = ImVec2(c.p0.x + ImGui::GetContentRegionAvail().x, c.p0.y + h);
    c.cy = c.p0.y + h * 0.5f;
    ui::DrawElement(dl, c.p0, c.p1, active ? ui::color::AccentSoft : ui::color::Row, ui::S(12));
    if (active) dl->AddRect(c.p0, c.p1, ui::color::AccentLine, ui::S(12));
    return c;
}
void EndCard(const Card& c) {
    ImGui::SetCursorScreenPos(ImVec2(c.p0.x, c.p1.y + ui::S(kRowGap)));
    ImGui::Dummy(ImVec2(0, 0));
}

} // namespace

// One card per cloud service. Signed in: the account (name, email), the live sync state when it is the
// destination, Use and Disconnect. Not signed in: what it does and Sign in. Only with ReFix's client IDs.
void App::DrawCloudAccounts(const std::wstring& chosen) {
    const ui::Fonts& f = ui::F();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const sync::Status syncStatus = sync::Get();
    const bool busy = IsSyncBusy(syncStatus);
    if (busy) host::Wake();
    const float h = ui::S(78), pad = ui::S(16), r = ui::S(20);
    for (cloud::Provider p : { cloud::Provider::Google, cloud::Provider::OneDrive }) {
        if (!cloud::Available(p)) continue;
        ImGui::PushID(cloud::Label(p));
        const bool connected = cloud::Connected(p), inUse = connected && chosen == cloud::Choice(p);
        const Card c = BeginCard(h, inUse);
        ProviderBadge(dl, ImVec2(c.p0.x + pad + r, c.cy), r, p);
        // Buttons, right to left.
        float x = c.p1.x - pad;
        const ImVec2 bs(ui::S(120), ui::S(34));
        auto place = [&](float w) { x -= w; ImGui::SetCursorScreenPos(ImVec2(x, c.cy - bs.y * 0.5f)); x -= ui::S(8); };
        if (connected) {
            place(bs.x);
            if (ui::DangerButton(i18n::T("Disconnect", "Desconectar"), bs)) {
                if (inUse) sync::SetFolder(L"");
                cloud::Disconnect(p);
            }
            if (!inUse) {
                place(bs.x);
                if (ui::PrimaryButton(i18n::T("Use", "Usar"), bs)) sync::SetFolder(cloud::Choice(p));
            }
        } else if (cloud::SigningIn(p)) {
            // Waiting for the browser: the player may have closed the tab, so this can always be undone.
            place(bs.x);
            if (ui::SecondaryButton(i18n::T("Cancel", "Cancelar"), bs)) cloud::CancelSignIn();
        } else {
            place(ui::S(150));
            if (ui::PrimaryButton(i18n::T("Sign in", "Iniciar sesión"), ImVec2(ui::S(150), bs.y), !cloud::SigningIn()))
                cloud::SignInAsync(p);
        }
        // Text.
        const float tx = c.p0.x + pad + 2 * r + ui::S(14), tw = std::max(ui::S(60), x - tx);
        std::string title = cloud::Label(p), sub, status;
        ImU32 statusCol = ui::color::Muted;
        if (connected) {
            const cloud::Account a = cloud::AccountOf(p);
            if (!a.name.empty()) title = a.name;
            sub = !a.email.empty() ? a.email : std::string(cloud::Label(p));
            if (inUse) std::tie(status, statusCol) = SyncLine();
            else status = i18n::T("Signed in, not in use", "Sesión iniciada, sin usar");
        } else if (cloud::SigningIn(p)) {
            sub = i18n::T("Finish signing in in your browser", "Termina de iniciar sesión en tu navegador");
            status = i18n::T("Waiting for the browser...", "Esperando al navegador...");
            statusCol = ui::color::SyncPending;
        } else {
            sub = i18n::T("Keeps your profiles in your account", "Guarda tus perfiles en tu cuenta");
        }
        ImGui::PushFont(f.strong);
        title = ui::Ellipsize(title, tw);
        ImGui::PopFont();
        ImGui::PushFont(f.caption);
        sub = ui::Ellipsize(sub, tw);
        status = ui::Ellipsize(status, tw - ui::S(18));
        ImGui::PopFont();
        const float lines = status.empty() ? 2.0f : 3.0f;
        float ty = c.cy - (f.strong->FontSize + (lines - 1) * (f.caption->FontSize + ui::S(2))) * 0.5f;
        dl->AddText(f.strong, f.strong->FontSize, ImVec2(tx, ty), ui::color::Text, title.c_str());
        ty += f.strong->FontSize + ui::S(2);
        dl->AddText(f.caption, f.caption->FontSize, ImVec2(tx, ty), ui::color::Muted, sub.c_str());
        if (!status.empty()) {
            ty += f.caption->FontSize + ui::S(2);
            const bool live = (inUse && busy) || cloud::SigningIn(p);
            if (live) {
                DrawSpinner(dl, ImVec2(tx + ui::S(5), ty + f.caption->FontSize * 0.52f), ui::S(4.5f), statusCol);
            } else {
                dl->AddCircleFilled(ImVec2(tx + ui::S(4), ty + f.caption->FontSize * 0.55f), ui::S(4), statusCol, 16);
            }
            dl->AddText(f.caption, f.caption->FontSize, ImVec2(tx + ui::S(16), ty), statusCol, status.c_str());
        }
        EndCard(c);
        ImGui::PopID();
    }
    const cloud::Msg err = cloud::LastError();
    if (err.en) {
        ImGui::PushFont(f.caption);
        ui::TextColored(ui::color::Danger, i18n::T(err.en, err.es));
        ImGui::PopFont();
    }
}

// Syncing: where each profile's file goes. In the cloud (accounts, cloud apps' folders), local (USB, any
// folder, only this PC), and a file to move by hand (export / import).
void App::DrawSyncSettings() {
    const ui::Fonts& f = ui::F();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImGui::PushFont(f.heading);
    ImGui::TextUnformatted(i18n::T("Profile sync", "Sincronización de perfiles"));
    ImGui::PopFont();
    ImGui::PushFont(f.caption);
    ImGui::PushTextWrapPos(0.0f);
    ui::TextColored(ui::color::Muted,
                    i18n::T("Saves, achievements, stats and items of each profile in one file, kept where you choose. "
                            "Your profiles always stay on this PC too. Nothing is sent to ReFix.",
                            "Partidas, logros, estadísticas e inventario de cada perfil en un archivo, guardado donde elijas. "
                            "Tus perfiles siempre se quedan también en este PC. Nada se envía a ReFix."));
    ImGui::PopTextWrapPos();
    ImGui::PopFont();

    const std::wstring chosen = sync::ChosenFolder(), effective = sync::EffectiveFolder();
    const bool localOnly = chosen == sync::kLocalOnly;
    const sync::Status liveSync = sync::Get();
    const bool syncBusy = IsSyncBusy(liveSync);
    if (syncBusy && !localOnly) host::Wake();

    cloud::Provider account;
    const bool isAccount = cloud::FromChoice(chosen, account);
    const float pad = ui::S(16);
    const ImVec2 bs(ui::S(120), ui::S(34));

    // A row: glyph, title, detail, one button on the right (selected rows show live status + check or spinner).
    auto choiceRow = [&](const char* id, const char* glyph, const std::string& title, const std::string& detail,
                         bool selected, const char* button) -> bool {
        ImGui::PushID(id);
        const Card c = BeginCard(ui::S(62), selected);
        ui::GlyphCentered(dl, f.heading, f.heading->FontSize, ImVec2(c.p0.x + pad + ui::S(10), c.cy),
                          selected ? ui::color::Accent : ui::color::Muted, glyph);
        bool clicked = false;
        float x = c.p1.x - pad;
        if (selected) {
            if (syncBusy && !localOnly) {
                const auto [msg, col] = SyncLine();
                const float w = f.caption->CalcTextSizeA(f.caption->FontSize, FLT_MAX, 0, msg.c_str()).x;
                dl->AddText(f.caption, f.caption->FontSize, ImVec2(x - w, c.cy - f.caption->FontSize * 0.5f), col, msg.c_str());
                x -= w + ui::S(10);
                DrawSpinner(dl, ImVec2(x - ui::S(6), c.cy), ui::S(6), col);
                x -= ui::S(20);
            } else {
                const char* inUse = i18n::T("In use", "En uso");
                const float w = f.caption->CalcTextSizeA(f.caption->FontSize, FLT_MAX, 0, inUse).x;
                dl->AddText(f.caption, f.caption->FontSize, ImVec2(x - w, c.cy - f.caption->FontSize * 0.5f), ui::color::Accent, inUse);
                x -= w + ui::S(8);
                ui::GlyphCentered(dl, f.body, f.body->FontSize, ImVec2(x - ui::S(7), c.cy), ui::color::Accent, ui::icon::Check);
                x -= ui::S(22);
            }
        } else if (button) {
            x -= bs.x;
            ImGui::SetCursorScreenPos(ImVec2(x, c.cy - bs.y * 0.5f));
            clicked = ui::SecondaryButton(button, bs);
            x -= ui::S(8);
        }
        const float tx = c.p0.x + pad + ui::S(38), tw = std::max(ui::S(60), x - tx);
        ImGui::PushFont(f.strong);
        const std::string t = ui::Ellipsize(title, tw);
        ImGui::PopFont();
        ImGui::PushFont(f.caption);
        const std::string d = ui::Ellipsize(detail, tw);
        ImGui::PopFont();
        const float th = f.strong->FontSize + (d.empty() ? 0 : ui::S(2) + f.caption->FontSize);
        dl->AddText(f.strong, f.strong->FontSize, ImVec2(tx, c.cy - th * 0.5f), ui::color::Text, t.c_str());
        if (!d.empty())
            dl->AddText(f.caption, f.caption->FontSize, ImVec2(tx, c.cy - th * 0.5f + f.strong->FontSize + ui::S(2)), ui::color::Muted, d.c_str());
        EndCard(c);
        ImGui::PopID();
        return clicked;
    };

    // In the cloud.
    SyncSection(ui::icon::Cloud, i18n::T("In the cloud", "En la nube"));
    DrawCloudAccounts(chosen);
    for (const sync::CloudFolder& c : sync::CloudFolders()) {
        const std::wstring folder = c.path + L"\\ReFix Sync";
        const std::string title = ToUtf8(c.label) + i18n::T(" (desktop app)", " (app de escritorio)");
        if (choiceRow(ToUtf8(c.path).c_str(), ui::icon::Cloud, title, ToUtf8(folder), folder == effective && !isAccount,
                      i18n::T("Use", "Usar")))
            sync::SetFolder(folder);
    }
    ImGui::PushFont(f.caption);
    ImGui::PushTextWrapPos(0.0f);
    ui::TextColored(ui::color::Muted,
                    i18n::T("ReFix only gets its own folder in your account: it cannot see your files. The sign-in stays on this PC, "
                            "encrypted for your Windows user.",
                            "ReFix solo obtiene su propia carpeta en tu cuenta: no puede ver tus archivos. La sesión queda en este PC, "
                            "cifrada para tu usuario de Windows."));
    ImGui::PopTextWrapPos();
    ImGui::PopFont();

    // Local.
    SyncSection(ui::icon::Folder, i18n::T("Local", "Local"));
    const bool customFolder = !chosen.empty() && !localOnly && !isAccount && effective == chosen &&
                              [&] { for (const sync::CloudFolder& c : sync::CloudFolders()) if (c.path + L"\\ReFix Sync" == chosen) return false; return true; }();
    if (choiceRow("folder", ui::icon::Usb, i18n::T("USB or other folder", "USB u otra carpeta"),
                  customFolder ? ToUtf8(chosen) : std::string(i18n::T("A USB drive, a NAS or any folder", "Un USB, un NAS o cualquier carpeta")),
                  false, customFolder ? i18n::T("Change...", "Cambiar...") : i18n::T("Choose...", "Elegir..."))) {
        const std::wstring picked = PickFolder(i18n::TW(L"Folder to keep your profiles in", L"Carpeta para guardar tus perfiles"), syncError_);
        if (!picked.empty()) sync::SetFolder(picked);
    }
    if (customFolder) {
        // The chosen folder is the one in use: say so under its row.
        ImGui::PushFont(f.caption);
        ui::TextColored(ui::color::Accent, (std::string(i18n::T("In use: ", "En uso: ")) + SyncLine().first).c_str());
        ImGui::PopFont();
    }
    if (choiceRow("local", ui::icon::Lock, i18n::T("Only on this PC", "Solo en este PC"),
                  i18n::T("No copy anywhere else", "Sin copia en ningún otro lugar"), localOnly, i18n::T("Use", "Usar")))
        sync::SetFolder(sync::kLocalOnly);
    if (!chosen.empty() && ui::LinkButton(i18n::T("Back to automatic", "Volver a automática")))
        sync::SetFolder(L"");
    if (active_ && !active_->guest && !effective.empty()) {
        ImGui::Dummy(ImVec2(0, ui::S(4)));
        if (ui::SecondaryButton(i18n::T("Compare local vs cloud", "Comparar local vs nube"), ImVec2(ui::S(240), ui::S(36)))) {
            sync::StartCompareActiveProfile();
        }
    }
    bool autoSync = sync::AutoSync();
    if (SettingRow("autosync", i18n::T("Autosync", "Autosincronizar"),
                   i18n::T("Syncs a few seconds after the game saves, at most once every 5 minutes.",
                           "Sincroniza unos segundos después de que el juego guarde, como mucho una vez cada 5 minutos."),
                   &autoSync))
        sync::SetAutoSync(autoSync);
    bool localProfiles = sync::SyncLocalProfiles();
    if (SettingRow("synclocal", i18n::T("Sync local profiles too", "Sincronizar también los perfiles locales"),
                   i18n::T("Profiles not linked to Steam stay on this PC unless you turn this on.",
                           "Los perfiles que no son de Steam se quedan en este PC salvo que actives esto."),
                   &localProfiles))
        sync::SetSyncLocalProfiles(localProfiles);

    // Export or import.
    SyncSection(ui::icon::Import, i18n::T("Export or import", "Exportar o importar"));
    const float half = (ImGui::GetContentRegionAvail().x - ui::S(8)) * 0.5f;
    if (ui::SecondaryButton(i18n::T("Export my profile...", "Exportar mi perfil..."), ImVec2(half, ui::S(40)), active_ && !active_->guest)) {
        const std::wstring file = PickProfileFile(true, i18n::TW(L"Export your profile", L"Exportar tu perfil"), active_->name + L".rfxp", syncError_);
        std::string err;
        if (!file.empty())
            ShowInfo(sync::ExportTo(*active_, file, err) ? i18n::T("Profile exported", "Perfil exportado") : i18n::T("Export failed", "Error al exportar"),
                     err.empty() ? ToUtf8(file) : err);
    }
    ImGui::SameLine(0, ui::S(8));
    if (ui::SecondaryButton(i18n::T("Import a profile file...", "Importar archivo de perfil..."), ImVec2(half, ui::S(40)))) {
        const std::wstring file = PickProfileFile(false, i18n::TW(L"Import a ReFix profile", L"Importar un perfil de ReFix"), L"", syncError_);
        std::string err;
        if (!file.empty()) {
            if (auto p = sync::ImportAsNewProfile(file, err)) {
                ReloadProfiles();
                ShowInfo(i18n::T("Profile imported", "Perfil importado"),
                         ToUtf8(p->name) + i18n::T(" is a new profile: switch to it from your profile menu. Nothing was replaced.",
                                                   " es un perfil nuevo: cámbiate a él desde el menú de tu perfil. No se reemplazó nada."));
            } else {
                ShowInfo(i18n::T("Import failed", "Error al importar"), err);
            }
        }
    }
    ImGui::PushFont(f.caption);
    ImGui::PushTextWrapPos(0.0f);
    ui::TextColored(ui::color::Muted, i18n::T("A .rfxp file to carry by hand. Importing always makes a new profile: nothing is replaced.",
                                              "Un archivo .rfxp para llevar a mano. Importar siempre crea un perfil nuevo: no se reemplaza nada."));
    if (!syncError_.empty()) ui::TextColored(ui::color::Danger, syncError_.c_str());
    ImGui::PopTextWrapPos();
    ImGui::PopFont();
}

void App::DrawEmulationSettings() {
    const ui::Fonts& f = ui::F();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    SectionHeader(i18n::T("Emulation", "Emulación"),
                  i18n::T("Configure ReFix Online tunnels and platform emulation modes while keeping crossplay active.",
                          "Configura los túneles de ReFix Online y los modos de emulación por plataforma manteniendo el crossplay."));

    const settings::PlatformCapabilities& caps = settings::DetectPlatforms();
#if !REFIX_STEAM_LINK
    if (!caps.hasEos && !caps.hasMicrosoftStore) {
        ImGui::PushFont(f.body);
        ui::TextColored(ui::color::Muted,
                        i18n::T("No configurable platform emulation was detected for this game.",
                                "No se detectó emulación de plataforma configurable para este juego."));
        ImGui::PopFont();
        return;
    }
#else
    if (!caps.hasSteam && !caps.hasEos && !caps.hasMicrosoftStore) {
        ImGui::PushFont(f.body);
        ui::TextColored(ui::color::Muted,
                        i18n::T("No configurable platform emulation was detected for this game.",
                                "No se detectó emulación de plataforma configurable para este juego."));
        ImGui::PopFont();
        return;
    }
#endif

    auto pushComboStyle = [&]() {
        ImGui::PushStyleColor(ImGuiCol_FrameBg, ui::color::PanelRaised);
        ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, ui::color::RowHover);
        ImGui::PushStyleColor(ImGuiCol_FrameBgActive, ui::color::AccentSoft);
        ImGui::PushStyleColor(ImGuiCol_PopupBg, ui::color::Popup);
        ImGui::PushStyleColor(ImGuiCol_Border, ui::color::Border);
        ImGui::PushStyleColor(ImGuiCol_Header, ui::color::AccentSoft);
        ImGui::PushStyleColor(ImGuiCol_HeaderHovered, ui::color::RowHover);
        ImGui::PushStyleColor(ImGuiCol_Text, ui::color::Text);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, ui::S(8));
        ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, ui::S(8));
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(ui::S(12), ui::S(7)));
    };
    auto popComboStyle = [&]() {
        ImGui::PopStyleVar(3);
        ImGui::PopStyleColor(8);
    };

    auto drawComboRow = [&](const char* id, const char* title, const char* desc, const char* preview,
                            float comboW, bool enabled, auto&& drawItems) {
        const float width = ImGui::GetContentRegionAvail().x;
        const float pad = ui::S(kRowPad);
        const float textW = std::max(ui::S(80), width - comboW - pad * 3);
        const ImVec2 descSize = f.caption->CalcTextSizeA(f.caption->FontSize, FLT_MAX, textW, desc);
        const float comboH = ui::S(36);
        const float h = std::max(pad * 2 + f.strong->FontSize + ui::S(4) + descSize.y, pad * 2 + comboH);
        const ImVec2 p0 = ImGui::GetCursorScreenPos();
        const ImVec2 p1(p0.x + width, p0.y + h);
        ui::DrawElement(dl, p0, p1, ui::color::Row, ui::S(12));
        dl->AddText(f.strong, f.strong->FontSize, ImVec2(p0.x + pad, p0.y + pad), ui::color::Text, title);
        dl->AddText(f.caption, f.caption->FontSize, ImVec2(p0.x + pad, p0.y + pad + f.strong->FontSize + ui::S(4)),
                    ui::color::Muted, desc, nullptr, textW);

        ImGui::SetCursorScreenPos(ImVec2(p1.x - pad - comboW, p0.y + (h - comboH) * 0.5f));
        ImGui::SetNextItemWidth(comboW);
        if (!enabled) ImGui::BeginDisabled(true);
        ImGui::PushID(id);
        pushComboStyle();
        if (ImGui::BeginCombo("##combo", preview)) {
            drawItems();
            ImGui::EndCombo();
        }
        popComboStyle();
        ImGui::PopID();
        if (!enabled) ImGui::EndDisabled();

        ImGui::SetCursorScreenPos(ImVec2(p0.x, p1.y));
        ImGui::Dummy(ImVec2(width, ui::S(kRowGap)));
    };

#if REFIX_STEAM_LINK
    // --- Section 1: ReFix Online Tunnel (Steam Bridge / BYO EOS / Hybrid) ---
    static std::wstring s_tunnelInitForGame;
    static settings::EosTunnelConfig s_eosTunnelDraft;
    static char s_eosProductId[128] = {};
    static char s_eosSandboxId[128] = {};
    static char s_eosDeploymentId[128] = {};
    static char s_eosClientId[128] = {};
    static char s_eosClientSecret[256] = {};
    static char s_eosSdkPath[512] = {};
    static char s_eosRoomCode[128] = {};
    static bool s_eosShowSecret = false;
    static bool s_eosTunnelDirty = false;
    static std::string s_eosSaveFeedback;
    static bool s_eosSaveError = false;

    auto wipeSecretDraft = [&]() {
        if (!s_eosTunnelDraft.clientSecret.empty()) {
            SecureZeroMemory(s_eosTunnelDraft.clientSecret.data(), s_eosTunnelDraft.clientSecret.size());
            s_eosTunnelDraft.clientSecret.clear();
        }
        SecureZeroMemory(s_eosClientSecret, sizeof(s_eosClientSecret));
    };

    auto loadTunnelBuffers = [&](settings::EosTunnelConfig cfg) {
        wipeSecretDraft();
        strncpy_s(s_eosProductId, sizeof(s_eosProductId), cfg.productId.c_str(), _TRUNCATE);
        strncpy_s(s_eosSandboxId, sizeof(s_eosSandboxId), cfg.sandboxId.c_str(), _TRUNCATE);
        strncpy_s(s_eosDeploymentId, sizeof(s_eosDeploymentId), cfg.deploymentId.c_str(), _TRUNCATE);
        strncpy_s(s_eosClientId, sizeof(s_eosClientId), cfg.clientId.c_str(), _TRUNCATE);
        strncpy_s(s_eosClientSecret, sizeof(s_eosClientSecret), cfg.clientSecret.c_str(), _TRUNCATE);
        strncpy_s(s_eosSdkPath, sizeof(s_eosSdkPath), cfg.sdkPath.c_str(), _TRUNCATE);
        strncpy_s(s_eosRoomCode, sizeof(s_eosRoomCode), cfg.roomCode.c_str(), _TRUNCATE);
        if (!cfg.clientSecret.empty()) {
            SecureZeroMemory(cfg.clientSecret.data(), cfg.clientSecret.size());
            cfg.clientSecret.clear();
        }
        s_eosTunnelDraft = std::move(cfg);
        s_eosTunnelDirty = false;
    };

    if (s_tunnelInitForGame != profiles::GameKey()) {
        s_tunnelInitForGame = profiles::GameKey();
        loadTunnelBuffers(settings::GetEosTunnelConfig());
        s_eosSaveFeedback.clear();
        s_eosSaveError = false;
    }

    auto restartRefixOnline = [&]() {
        if (steamlink::GetState() != steamlink::State::Off) {
            const std::string utf8Title = ToUtf8(gameTitle_);
            steamlink::Disable();
            const uint32_t selected = settings::EffectiveBridgeAppId(appId_);
            if (settings::IsOfficialServersActive() && appId_ != 0 && appId_ != 480) {
                steamlink::SetBridgeAppId(appId_);
                steamlink::SetMaskAppId(0);
            } else {
                steamlink::SetBridgeAppId(480);
                steamlink::SetMaskAppId((selected != 0 && selected != 480) ? selected : 0);
            }
            steamlink::SetLocalGame(appId_);
            if (!utf8Title.empty()) {
                steamlink::SetLocalGameName(utf8Title);
                steamlink::SetCrossplayBucket(settings::NormalizeCrossplayKey(utf8Title));
            }
            steamlink::Enable();
        }
    };

    SyncSection(ui::icon::Globe, i18n::T("ReFix Online Tunnel", "Túnel de ReFix Online"));

    const char* tunnelLabelSteam = i18n::T("Steam Bridge (Default)", "Puente de Steam (Predeterminado)");
    const char* tunnelLabelEos = i18n::T("BYO EOS Tunnel (No Steam required)", "Túnel BYO EOS (Sin Steam)");
    const char* tunnelLabelBoth = i18n::T("Hybrid (Steam + BYO EOS Crossplay)", "Híbrido (Steam + BYO EOS Crossplay)");
    const char* activeTunnelLabel = tunnelLabelSteam;
    if (s_eosTunnelDraft.tunnelMode == settings::OnlineTunnelMode::EosByo) activeTunnelLabel = tunnelLabelEos;
    else if (s_eosTunnelDraft.tunnelMode == settings::OnlineTunnelMode::Both) activeTunnelLabel = tunnelLabelBoth;

    drawComboRow("online_tunnel_combo",
                 i18n::T("Transport mode", "Modo de transporte"),
                 i18n::T("Choose how ReFix Online connects players over the internet. Turning ReFix Online off keeps the game in LAN mode.",
                         "Elige cómo ReFix Online conecta jugadores por internet. Al desactivar ReFix Online el juego queda en modo LAN."),
                 activeTunnelLabel, ui::S(270), true, [&]() {
                     auto pickTunnel = [&](settings::OnlineTunnelMode mode, const char* label) {
                         const bool sel = (s_eosTunnelDraft.tunnelMode == mode);
                         if (ImGui::Selectable(label, sel)) {
                             if (mode == settings::OnlineTunnelMode::Steam) {
                                 // Persist only tunnelMode on the saved config; never flush unsaved draft edits.
                                 settings::EosTunnelConfig saved = settings::GetEosTunnelConfig();
                                 saved.tunnelMode = settings::OnlineTunnelMode::Steam;
                                 settings::SetEosTunnelConfig(saved);
                                 if (!saved.clientSecret.empty()) {
                                     SecureZeroMemory(saved.clientSecret.data(), saved.clientSecret.size());
                                     saved.clientSecret.clear();
                                 }
                                 wipeSecretDraft();
                                 s_eosTunnelDraft.tunnelMode = mode;
                                 s_eosTunnelDirty = false;
                                 s_eosSaveError = false;
                                 s_eosSaveFeedback = i18n::T("Switched to Steam Bridge.", "Cambiado al puente de Steam.");
                                 restartRefixOnline();
                             } else {
                                 s_eosTunnelDraft.tunnelMode = mode;
                                 s_eosTunnelDirty = true;
                             }
                         }
                         if (sel) ImGui::SetItemDefaultFocus();
                     };
                     pickTunnel(settings::OnlineTunnelMode::Steam, tunnelLabelSteam);
                     pickTunnel(settings::OnlineTunnelMode::EosByo, tunnelLabelEos);
                     pickTunnel(settings::OnlineTunnelMode::Both, tunnelLabelBoth);
                 });

    if (s_eosTunnelDraft.tunnelMode == settings::OnlineTunnelMode::EosByo ||
        s_eosTunnelDraft.tunnelMode == settings::OnlineTunnelMode::Both) {
        const float w = ImGui::GetContentRegionAvail().x;
        const float pad = ui::S(kRowPad);
        const ImVec2 p0 = ImGui::GetCursorScreenPos();
        dl->ChannelsSplit(2);
        dl->ChannelsSetCurrent(1);
        ImGui::SetCursorScreenPos(ImVec2(p0.x + pad, p0.y + pad));
        ImGui::BeginGroup();

        ImGui::PushFont(f.strong);
        ui::TextColored(ui::color::Text, i18n::T("BYO EOS Tunnel credentials", "Credenciales del túnel BYO EOS"));
        ImGui::PopFont();
        ImGui::PushFont(f.caption);
        ImGui::PushTextWrapPos(p0.x + w - pad);
        ui::TextColored(ui::color::Muted,
                        i18n::T("ReFix does not ship EOS credentials. Enter your own Epic Dev Portal credentials. ClientSecret is encrypted with Windows DPAPI and never saved in the game folder.",
                                "ReFix no incluye credenciales de EOS. Ingresa tus propias credenciales de Epic Dev Portal. ClientSecret se cifra con Windows DPAPI y nunca se guarda en la carpeta del juego."));
        ImGui::PopTextWrapPos();
        ImGui::PopFont();
        ImGui::Dummy(ImVec2(0, ui::S(8)));

        const float innerW = w - pad * 2;
        const float halfGap = ui::S(10);
        const float colW = (innerW - halfGap) * 0.5f;
        const float labelGap = ui::S(2);

        auto inputField = [&](const char* fieldId, const char* label, char* buf, size_t bufSize, float widthPx,
                              const char* hint = nullptr, ImGuiInputTextFlags flags = 0) {
            ImGui::BeginGroup();
            ImGui::PushFont(f.caption);
            ui::TextColored(ui::color::Muted, label);
            ImGui::PopFont();
            ImGui::Dummy(ImVec2(0, labelGap));
            ImGui::SetNextItemWidth(widthPx);
            ImGui::PushStyleColor(ImGuiCol_FrameBg, ui::color::PanelRaised);
            ImGui::PushStyleColor(ImGuiCol_Border, ui::color::Border);
            ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, ui::S(8));
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(ui::S(10), ui::S(6)));
            const bool edited = hint
                ? ImGui::InputTextWithHint(fieldId, hint, buf, bufSize, flags)
                : ImGui::InputText(fieldId, buf, bufSize, flags);
            ImGui::PopStyleVar(2);
            ImGui::PopStyleColor(2);
            if (edited) s_eosTunnelDirty = true;
            ImGui::EndGroup();
        };

        inputField("##eos_product_id", "ProductId", s_eosProductId, sizeof(s_eosProductId), colW);
        ImGui::SameLine(0, halfGap);
        inputField("##eos_sandbox_id", "SandboxId", s_eosSandboxId, sizeof(s_eosSandboxId), colW);
        ImGui::Dummy(ImVec2(0, ui::S(6)));

        inputField("##eos_deployment_id", "DeploymentId", s_eosDeploymentId, sizeof(s_eosDeploymentId), colW);
        ImGui::SameLine(0, halfGap);
        inputField("##eos_client_id", "ClientId", s_eosClientId, sizeof(s_eosClientId), colW);
        ImGui::Dummy(ImVec2(0, ui::S(6)));

        const float toggleBtnW = ui::S(88);
        const float secretW = std::max(ui::S(120), innerW - toggleBtnW - ui::S(8));
        inputField("##eos_client_secret", "ClientSecret (DPAPI)", s_eosClientSecret, sizeof(s_eosClientSecret),
                   secretW, nullptr, s_eosShowSecret ? 0 : ImGuiInputTextFlags_Password);
        ImGui::SameLine(0, ui::S(8));
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + f.caption->FontSize + labelGap + ui::S(4));
        if (ui::SecondaryButton(s_eosShowSecret ? i18n::T("Hide", "Ocultar") : i18n::T("Show", "Mostrar"),
                                ImVec2(toggleBtnW, f.body->FontSize + ui::S(12)))) {
            s_eosShowSecret = !s_eosShowSecret;
        }
        ImGui::Dummy(ImVec2(0, ui::S(6)));

        const std::string sdkHint = caps.detectedEosSdkPath.empty()
            ? std::string(i18n::T("Optional path to genuine EOSSDK-Win64-Shipping.dll", "Ruta opcional al EOSSDK-Win64-Shipping.dll original"))
            : caps.detectedEosSdkPath;
        inputField("##eos_sdk_path", i18n::T("EOSSDK path (optional)", "Ruta de EOSSDK (opcional)"),
                   s_eosSdkPath, sizeof(s_eosSdkPath), innerW, sdkHint.c_str());
        ImGui::Dummy(ImVec2(0, ui::S(6)));

        inputField("##eos_room_code", i18n::T("Room code (optional)", "Código de sala (opcional)"),
                   s_eosRoomCode, sizeof(s_eosRoomCode), colW,
                   i18n::T("Defaults to game crossplay bucket", "Por defecto usa el grupo crossplay del juego"));
        ImGui::Dummy(ImVec2(0, ui::S(10)));

        // Live EOS tunnel status line
        const steamlink::State eosSt = steamlink::EosTunnelState();
        std::string stLine;
        ImU32 stCol = ui::color::Muted;
        switch (eosSt) {
        case steamlink::State::Online: {
            char buf[128];
            snprintf(buf, sizeof(buf),
                     i18n::T("EOS Tunnel: Connected (%u peers)", "Túnel EOS: Conectado (%u pares)"),
                     steamlink::EosTunnelPeerCount());
            stLine = buf;
            stCol = ui::color::Online;
            break;
        }
        case steamlink::State::Starting:
            stLine = i18n::T("EOS Tunnel: Connecting...", "Túnel EOS: Conectando...");
            stCol = ui::color::Accent;
            break;
        case steamlink::State::Failed: {
            const std::string err = steamlink::EosTunnelLastError();
            stLine = std::string(i18n::T("EOS Tunnel error: ", "Error del túnel EOS: ")) + (err.empty() ? "unknown" : err);
            stCol = ui::color::Danger;
            break;
        }
        default:
            stLine = i18n::T("EOS Tunnel: Inactive (turn on ReFix Online to connect)",
                             "Túnel EOS: Inactivo (activa ReFix Online para conectar)");
            break;
        }

        const float saveBtnW = ui::S(170);
        const float saveBtnH = ui::S(36);
        const float statusTop = ImGui::GetCursorScreenPos().y;
        ImGui::PushFont(f.caption);
        ImGui::PushTextWrapPos(p0.x + w - pad - saveBtnW - ui::S(12));
        ui::TextColored(stCol, stLine.c_str());
        if (!s_eosSaveFeedback.empty()) {
            ui::TextColored(s_eosSaveError ? ui::color::Danger : ui::color::Accent, s_eosSaveFeedback.c_str());
        }
        ImGui::PopTextWrapPos();
        ImGui::PopFont();
        const float textBottom = ImGui::GetItemRectMax().y;

        ImGui::SetCursorScreenPos(ImVec2(p0.x + w - pad - saveBtnW, statusTop));
        if (ui::PrimaryButton(i18n::T("Save & Apply", "Guardar y aplicar"), ImVec2(saveBtnW, saveBtnH))) {
            s_eosTunnelDraft.productId = s_eosProductId;
            s_eosTunnelDraft.sandboxId = s_eosSandboxId;
            s_eosTunnelDraft.deploymentId = s_eosDeploymentId;
            s_eosTunnelDraft.clientId = s_eosClientId;
            s_eosTunnelDraft.clientSecret = s_eosClientSecret;
            s_eosTunnelDraft.sdkPath = s_eosSdkPath;
            s_eosTunnelDraft.roomCode = s_eosRoomCode;

            const bool complete = !s_eosTunnelDraft.productId.empty() &&
                                  !s_eosTunnelDraft.sandboxId.empty() &&
                                  !s_eosTunnelDraft.deploymentId.empty() &&
                                  !s_eosTunnelDraft.clientId.empty() &&
                                  !s_eosTunnelDraft.clientSecret.empty();
            settings::SetEosTunnelConfig(s_eosTunnelDraft);
            if (!s_eosTunnelDraft.clientSecret.empty()) {
                SecureZeroMemory(s_eosTunnelDraft.clientSecret.data(), s_eosTunnelDraft.clientSecret.size());
                s_eosTunnelDraft.clientSecret.clear();
            }
            s_eosTunnelDirty = false;
            if (!complete) {
                s_eosSaveError = true;
                s_eosSaveFeedback = i18n::T("Saved, but fill all 5 required credentials before connecting.",
                                            "Guardado, pero completa las 5 credenciales requeridas antes de conectar.");
            } else {
                s_eosSaveError = false;
                s_eosSaveFeedback = i18n::T("Credentials saved securely (DPAPI).", "Credenciales guardadas de forma segura (DPAPI).");
                restartRefixOnline();
            }
        }
        const float footerBottom = std::max(textBottom, statusTop + saveBtnH);
        ImGui::SetCursorScreenPos(ImVec2(p0.x + pad, footerBottom));
        ImGui::Dummy(ImVec2(innerW, 0.0f));

        ImGui::EndGroup();
        const ImVec2 p1(p0.x + w, ImGui::GetItemRectMax().y + pad);
        dl->ChannelsSetCurrent(0);
        ui::DrawElement(dl, p0, p1, ui::color::Row, ui::S(12));
        dl->ChannelsMerge();
        ImGui::SetCursorScreenPos(ImVec2(p0.x, p1.y));
        ImGui::Dummy(ImVec2(w, ui::S(kRowGap)));
    }

    // --- Section 2: Steam Bridge (shown when Steam is detected) ---
    if (caps.hasSteam) {
        const settings::EosTunnelConfig savedTunnel = settings::GetEosTunnelConfig();
        const bool canProbeSteam = steamlink::SteamInstalled() &&
                                   savedTunnel.tunnelMode != settings::OnlineTunnelMode::EosByo;
        settings::BridgeSettings bs = settings::GetBridgeSettings();
        static bool s_customModeOpen = false;
        static char s_customInput[16] = {};
        static uint32_t s_customCheckTarget = 0;
        static std::wstring s_initForGame;
        if (s_initForGame != profiles::GameKey()) {
            s_initForGame = profiles::GameKey();
            s_customModeOpen = (bs.mode == settings::BridgeMode::Custom);
            s_customCheckTarget = 0;
            if (bs.customAppId != 0) snprintf(s_customInput, sizeof(s_customInput), "%u", bs.customAppId);
            else s_customInput[0] = '\0';
            if (canProbeSteam) steamlink::ProbeLicenses(appId_, bs.customAppId);
        }

        steamlink::LicenseProbe probe = steamlink::GetLicenseProbe();
        if (canProbeSteam && !probe.done && !probe.probing) {
            steamlink::ProbeLicenses(appId_, bs.customAppId);
            probe = steamlink::GetLicenseProbe();
        }

        // Active Steam account & license check banner
        SyncSection(ui::icon::People, i18n::T("Active Steam Account", "Cuenta de Steam activa"));
        {
            const float w = ImGui::GetContentRegionAvail().x;
            const float pad = ui::S(kRowPad);

            std::string accTitle;
            std::string accDesc;
            ImU32 accCol = ui::color::Text;
            if (!canProbeSteam) {
                accTitle = i18n::T("Steam probe paused in BYO EOS-only mode", "Comprobación de Steam pausada en modo solo BYO EOS");
                accDesc = i18n::T("Switch to Steam Bridge or Hybrid to verify Steam licenses and use Steam Friends.",
                                  "Cambia a puente de Steam o híbrido para verificar licencias y usar amigos de Steam.");
                accCol = ui::color::Muted;
            } else if (probe.probing) {
                accTitle = i18n::T("Checking Steam account and licenses...", "Comprobando cuenta de Steam y licencias...");
                accDesc = i18n::T("Querying your signed-in Steam client.", "Consultando tu cliente de Steam iniciado.");
                accCol = ui::color::Accent;
            } else if (probe.steamSignedIn) {
                std::string displayName = probe.steamName;
                if (displayName.empty() && probe.steamId != 0) {
                    static uint64_t s_cachedSid = 0;
                    static std::string s_cachedName;
                    if (s_cachedSid != probe.steamId) {
                        s_cachedSid = probe.steamId;
                        s_cachedName.clear();
                        std::wstring dummyErr;
                        if (auto sess = profiles::ReadSteamSession(dummyErr); sess && sess->steamId == probe.steamId && !sess->name.empty()) {
                            s_cachedName = ToUtf8(sess->name);
                        } else {
                            for (const auto& acc : profiles::ReadSteamAccounts()) {
                                if (acc.steamId == probe.steamId && !acc.name.empty()) {
                                    s_cachedName = ToUtf8(acc.name);
                                    break;
                                }
                            }
                        }
                    }
                    displayName = s_cachedName;
                }
                const std::string accLabel = displayName.empty()
                    ? std::to_string(probe.steamId)
                    : (displayName + " (" + std::to_string(probe.steamId) + ")");
                accTitle = std::string(i18n::T("Signed in to Steam: ", "Sesión activa en Steam: ")) + accLabel;
                accDesc = i18n::T("ReFix verifies licenses against this Steam account before connecting.",
                                  "ReFix verifica las licencias con esta cuenta de Steam antes de conectar.");
                accCol = ui::color::SteamOnline;
            } else {
                accTitle = i18n::T("No active Steam account detected", "No se detectó sesión activa de Steam");
                accDesc = i18n::T("Open Steam and sign in to verify game licenses. Spacewar (480) works anytime.",
                                  "Abre Steam e inicia sesión para verificar licencias. Spacewar (480) funciona siempre.");
                accCol = ui::color::Muted;
            }

            const char* refreshLbl = i18n::T("Refresh", "Actualizar");
            const float btnW = std::max(ui::S(104), f.strong->CalcTextSizeA(f.strong->FontSize, FLT_MAX, 0, refreshLbl).x + ui::S(28));
            const float btnH = ui::S(34);
            const float textW = std::max(ui::S(80), w - pad * 3 - btnW);
            const ImVec2 titleSize = f.strong->CalcTextSizeA(f.strong->FontSize, FLT_MAX, textW, accTitle.c_str());
            const ImVec2 descSize = f.caption->CalcTextSizeA(f.caption->FontSize, FLT_MAX, textW, accDesc.c_str());
            const float h = std::max(pad * 2 + titleSize.y + ui::S(4) + descSize.y, pad * 2 + btnH);
            const ImVec2 p0 = ImGui::GetCursorScreenPos();
            const ImVec2 p1(p0.x + w, p0.y + h);
            ui::DrawElement(dl, p0, p1, ui::color::Row, ui::S(12));

            dl->AddText(f.strong, f.strong->FontSize, ImVec2(p0.x + pad, p0.y + pad), accCol, accTitle.c_str(), nullptr, textW);
            dl->AddText(f.caption, f.caption->FontSize, ImVec2(p0.x + pad, p0.y + pad + titleSize.y + ui::S(4)),
                        ui::color::Muted, accDesc.c_str(), nullptr, textW);

            ImGui::SetCursorScreenPos(ImVec2(p1.x - pad - btnW, p0.y + (h - btnH) * 0.5f));
            if (ui::SecondaryButton(refreshLbl, ImVec2(btnW, btnH), canProbeSteam && !probe.probing)) {
                const uint32_t customQ = (uint32_t)strtoul(s_customInput, nullptr, 10);
                steamlink::ProbeLicenses(appId_, customQ ? customQ : bs.customAppId);
            }
            ImGui::SetCursorScreenPos(ImVec2(p0.x, p1.y));
            ImGui::Dummy(ImVec2(w, ui::S(kRowGap)));
        }

        // Bridge selection dropdown
        SyncSection(ui::icon::Switch, i18n::T("Steam Bridge", "Puente de Steam"));
        const bool bridgeOwner = settings::IsBridgeOwner();
        const bool officialAllowed = settings::IsOfficialServersAllowedForInstance();
        const bool hasCurrentGameOption = (appId_ != 0 && appId_ != 480);
        const bool curGameLicensed = hasCurrentGameOption && probe.done && probe.steamSignedIn &&
                                     probe.currentGameAppId == appId_ && probe.currentGameOwned;

        std::string curGameName = gameTitle_.empty() ? i18n::T("Current game", "Juego actual") : ToUtf8(gameTitle_);
        const std::string curGameLabel = curGameName + " (" + std::to_string(appId_) + ")";
        const std::string spacewarLabel = "Spacewar (480)";
        const std::string customMenuLabel = i18n::T("Custom AppID...", "AppID personalizado...");

        std::string activeComboLabel;
        if (!bridgeOwner) {
            activeComboLabel = spacewarLabel;
        } else if (s_customModeOpen || bs.mode == settings::BridgeMode::Custom) {
            if (bs.mode == settings::BridgeMode::Custom && bs.customAppId != 0) {
                activeComboLabel = std::string(i18n::T("Custom: ", "Personalizado: ")) + std::to_string(bs.customAppId);
            } else {
                activeComboLabel = customMenuLabel;
            }
        } else if (bs.mode == settings::BridgeMode::CurrentGame && hasCurrentGameOption) {
            activeComboLabel = curGameLabel;
        } else {
            activeComboLabel = spacewarLabel;
        }

        auto applyBridge = [&](settings::BridgeSettings nextBs) {
            if (!bridgeOwner) return;
            if (!officialAllowed) nextBs.officialServers = false;
            settings::SetBridgeSettings(nextBs);
            const uint32_t nextSelected = settings::EffectiveBridgeAppId(appId_);
            const bool wantOfficial = officialAllowed && hasCurrentGameOption &&
                                      nextBs.mode == settings::BridgeMode::CurrentGame &&
                                      nextBs.officialServers;
            if (wantOfficial != settings::IsOfficialServersActive()) {
                langRestartPending_ = true;
                restartIsEmulation_ = true;
                restartToOfficial_ = wantOfficial;
                langRestartLabel_ = wantOfficial
                    ? i18n::T("Official servers selected", "Servidores oficiales seleccionados")
                    : i18n::T("ReFix LAN emulation selected", "Emulación LAN de ReFix seleccionada");
                return;
            }
            const uint32_t prevMask = steamlink::MaskAppId();
            const uint32_t nextMask = (nextSelected != 0 && nextSelected != 480) ? nextSelected : 0;
            steamlink::SetBridgeAppId(settings::IsOfficialServersActive() && appId_ != 0 && appId_ != 480 ? appId_ : 480);
            steamlink::SetMaskAppId(nextMask);
            if (nextMask != prevMask && steamlink::GetState() != steamlink::State::Off) {
                ShowInfo(i18n::T("Steam mask updated", "Máscara de Steam actualizada"),
                         nextMask != 0
                             ? i18n::T("Spacewar remains active for networking while your selected game syncs achievements and presence.",
                                       "Spacewar sigue activo para la red mientras el juego seleccionado sincroniza logros y presencia.")
                             : i18n::T("Running on Spacewar (480) only.",
                                       "Ejecutando únicamente en Spacewar (480)."));
            }
        };

        drawComboRow("bridge_combo",
                     i18n::T("Bridge game", "Juego puente"),
                     i18n::T("AppID shown to Steam while ReFix Online uses Steam. Spacewar (480) works for everyone.",
                             "AppID que ve Steam cuando ReFix Online usa Steam. Spacewar (480) funciona para todos."),
                     activeComboLabel.c_str(), ui::S(240), bridgeOwner, [&]() {
                         const bool selSpacewar = (!s_customModeOpen && bs.mode == settings::BridgeMode::Spacewar);
                         if (ImGui::Selectable(spacewarLabel.c_str(), selSpacewar)) {
                             s_customModeOpen = false;
                             s_customCheckTarget = 0;
                             bs.mode = settings::BridgeMode::Spacewar;
                             applyBridge(bs);
                         }
                         if (selSpacewar) ImGui::SetItemDefaultFocus();

                         if (hasCurrentGameOption) {
                             const bool selCur = (!s_customModeOpen && bs.mode == settings::BridgeMode::CurrentGame);
                             if (!curGameLicensed) ImGui::BeginDisabled(true);
                             const std::string itemText = curGameLicensed ? curGameLabel : (std::string(ui::icon::Warning) + "  " + curGameLabel);
                             if (ImGui::Selectable(itemText.c_str(), selCur) && curGameLicensed) {
                                 s_customModeOpen = false;
                                 s_customCheckTarget = 0;
                                 bs.mode = settings::BridgeMode::CurrentGame;
                                 applyBridge(bs);
                             }
                             if (!curGameLicensed) {
                                 ImGui::EndDisabled();
                                 if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                                     ui::Tooltip(!probe.steamSignedIn
                                         ? i18n::T("No active Steam session detected to verify license.",
                                                   "No hay sesión activa en Steam para verificar la licencia.")
                                         : i18n::T("No license detected on the active Steam account for this game.",
                                                   "No se detectó licencia para este juego en la cuenta activa de Steam."));
                                 }
                             }
                         }

                         const bool selCustom = (s_customModeOpen || bs.mode == settings::BridgeMode::Custom);
                         if (ImGui::Selectable(customMenuLabel.c_str(), selCustom)) {
                             s_customModeOpen = true;
                         }
                     });

        if (s_customModeOpen || bs.mode == settings::BridgeMode::Custom) {
            const float w = ImGui::GetContentRegionAvail().x;
            const float pad = ui::S(kRowPad);
            const ImVec2 p0 = ImGui::GetCursorScreenPos();
            dl->ChannelsSplit(2);
            dl->ChannelsSetCurrent(1);
            ImGui::SetCursorScreenPos(ImVec2(p0.x + pad, p0.y + pad));
            ImGui::BeginGroup();

            ImGui::PushFont(f.strong);
            ui::TextColored(ui::color::Text, i18n::T("Custom Bridge AppID", "AppID puente personalizado"));
            ImGui::PopFont();
            ImGui::PushFont(f.caption);
            ui::TextColored(ui::color::Muted, i18n::T("Enter a Steam AppID owned by your active Steam account (e.g. 550 for Left 4 Dead 2).",
                                                      "Ingresa un AppID de Steam que posea tu cuenta activa (ej. 550 para Left 4 Dead 2)."));
            ImGui::PopFont();
            ImGui::Dummy(ImVec2(0, ui::S(6)));

            const float btnW = ui::S(170);
            const float ctrlH = f.body->FontSize + ui::S(14);
            const float inputW = std::min(ui::S(220), w - pad * 2 - btnW - ui::S(10));
            ImGui::SetNextItemWidth(inputW);
            ImGui::PushStyleColor(ImGuiCol_FrameBg, ui::color::PanelRaised);
            ImGui::PushStyleColor(ImGuiCol_Border, ui::color::Border);
            ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, ui::S(8));
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(ui::S(10), ui::S(7)));
            const bool enterPressed = ImGui::InputText("##custom_appid", s_customInput, sizeof(s_customInput),
                                                       ImGuiInputTextFlags_CharsDecimal | ImGuiInputTextFlags_EnterReturnsTrue);
            ImGui::PopStyleVar(2);
            ImGui::PopStyleColor(2);

            const uint32_t typedId = (uint32_t)strtoul(s_customInput, nullptr, 10);
            ImGui::SameLine(0, ui::S(10));
            if ((ui::PrimaryButton(i18n::T("Verify & Apply", "Verificar y aplicar"), ImVec2(btnW, ctrlH), canProbeSteam && typedId != 0 && !probe.probing) || enterPressed) && canProbeSteam && typedId != 0) {
                s_customCheckTarget = typedId;
                steamlink::ProbeLicenses(appId_, typedId);
            }

            if (s_customCheckTarget != 0 && probe.done && !probe.probing && probe.customAppId == s_customCheckTarget) {
                if (probe.steamSignedIn && probe.customAppOwned) {
                    if (bs.mode != settings::BridgeMode::Custom || bs.customAppId != s_customCheckTarget) {
                        bs.mode = settings::BridgeMode::Custom;
                        bs.customAppId = s_customCheckTarget;
                        applyBridge(bs);
                    }
                }
            }

            ImGui::PushFont(f.caption);
            ImGui::PushTextWrapPos(p0.x + w - pad);
            if (s_customCheckTarget != 0 && probe.probing && probe.customAppId == s_customCheckTarget) {
                ui::TextColored(ui::color::Accent, i18n::T("Verifying license on active Steam account...",
                                                           "Verificando licencia en la cuenta activa de Steam..."));
            } else if (s_customCheckTarget != 0 && probe.done && probe.customAppId == s_customCheckTarget) {
                if (!probe.steamSignedIn) {
                    ui::TextColored(ui::color::Danger,
                                    i18n::T("Steam is not signed in. Open Steam and sign in to verify whether your account owns this AppID.",
                                            "No hay sesión iniciada en Steam. Abre Steam e inicia sesión para verificar si tu cuenta posee este AppID."));
                } else if (!probe.customAppOwned) {
                    char msg[256];
                    snprintf(msg, sizeof(msg),
                             i18n::T("The active Steam account does not own a license for AppID %u. Spacewar (480) remains in use.",
                                     "La cuenta activa de Steam no tiene licencia para el AppID %u. Se mantiene Spacewar (480)."),
                             s_customCheckTarget);
                    ui::TextColored(ui::color::Danger, msg);
                } else {
                    char msg[256];
                    snprintf(msg, sizeof(msg),
                             i18n::T("License verified! Bridge configured to AppID %u.",
                                     "¡Licencia verificada! Puente configurado al AppID %u."),
                             s_customCheckTarget);
                    ui::TextColored(ui::color::Accent, msg);
                }
            } else if (bs.mode == settings::BridgeMode::Custom && bs.customAppId != 0) {
                char msg[256];
                snprintf(msg, sizeof(msg),
                         i18n::T("Currently configured: Custom AppID %u.", "Configurado actualmente: AppID personalizado %u."),
                         bs.customAppId);
                ui::TextColored(ui::color::Accent, msg);
            }
            ImGui::PopTextWrapPos();
            ImGui::PopFont();

            ImGui::EndGroup();
            const ImVec2 p1(p0.x + w, ImGui::GetItemRectMax().y + pad);
            dl->ChannelsSetCurrent(0);
            ui::DrawElement(dl, p0, p1, ui::color::Row, ui::S(12));
            dl->ChannelsMerge();
            ImGui::SetCursorScreenPos(ImVec2(p0.x, p1.y));
            ImGui::Dummy(ImVec2(w, ui::S(kRowGap)));
        }

        if (!bridgeOwner) {
            ui::TextColored(ui::color::Muted,
                            i18n::T("Another ReFix instance holds the bridge game slot; using Spacewar (480).",
                                    "Otra instancia de ReFix tiene el control del juego puente; usando Spacewar (480)."));
            ImGui::Dummy(ImVec2(0, ui::S(kRowGap)));
        }

        if (bridgeOwner && hasCurrentGameOption && bs.mode == settings::BridgeMode::CurrentGame) {
            bool official = officialAllowed ? bs.officialServers : false;
            if (SettingRow("official_servers",
                           i18n::T("Play on official servers", "Jugar en servidores oficiales"),
                           officialAllowed
                               ? i18n::T("Allows connecting to the game's official servers with your active Steam account.",
                                         "Permite conectarse a los servidores oficiales del juego con tu cuenta activa de Steam.")
                               : i18n::T("Disabled for promoted secondary instances (keeps Spacewar + selected game mask).",
                                         "Desactivado en instancias secundarias promovidas (mantiene Spacewar + máscara del juego)."),
                           &official, officialAllowed)) {
                if (official && !bs.officialServers) {
                    g_officialWarnOpen = true;
                } else {
                    bs.officialServers = official;
                    applyBridge(bs);
                }
            }
        }
    }
#endif

    // --- Section 3: Epic Online Services (EOS) ---
    if (caps.hasEos) {
        SyncSection(ui::icon::Cloud, i18n::T("Epic Online Services (EOS)", "Epic Online Services (EOS)"));
        settings::EosSettings eos = settings::GetEosSettings();
        const char* eosEmuLabel = i18n::T("ReFix Emulated (LAN / ReFix Online)", "Emulado por ReFix (LAN / ReFix Online)");
        const char* eosPassLabel = i18n::T("EOS Cloud (DeviceId - Crossplay)", "EOS Cloud (DeviceId - Crossplay)");
        const char* eosOffLabel = i18n::T("EOS Official (Epic Account)", "EOS Oficial (Cuenta Epic)");
        const char* curEosLabel = eosEmuLabel;
        if (eos.mode == settings::EosEmulationMode::PassthroughDeviceId) curEosLabel = eosPassLabel;
        else if (eos.mode == settings::EosEmulationMode::Official) curEosLabel = eosOffLabel;

        auto applyEos = [&](settings::EosSettings next, const char* label) {
            settings::SetEosSettings(next);
            langRestartPending_ = true;
            restartIsEmulation_ = true;
            langRestartLabel_ = label;
        };

        drawComboRow("eos_mode_combo",
                     i18n::T("EOS mode", "Modo EOS"),
                     i18n::T("Select whether the game's EOSSDK runs on ReFix emulation, DeviceId passthrough, or your official Epic account.",
                             "Elige si el EOSSDK del juego usa la emulación de ReFix, passthrough DeviceId o tu cuenta oficial de Epic."),
                     curEosLabel, ui::S(270), true, [&]() {
                         const bool selEmu = (eos.mode == settings::EosEmulationMode::Emulated);
                         if (ImGui::Selectable(eosEmuLabel, selEmu)) {
                             eos.mode = settings::EosEmulationMode::Emulated;
                             applyEos(eos, eosEmuLabel);
                         }
                         if (selEmu) ImGui::SetItemDefaultFocus();

                         const bool canPass = caps.hasGenuineEosSdk;
                         const bool selPass = (eos.mode == settings::EosEmulationMode::PassthroughDeviceId);
                         if (!canPass) ImGui::BeginDisabled(true);
                         if (ImGui::Selectable(eosPassLabel, selPass) && canPass) {
                             eos.mode = settings::EosEmulationMode::PassthroughDeviceId;
                             applyEos(eos, eosPassLabel);
                         }
                         if (!canPass) {
                             ImGui::EndDisabled();
                             if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                                 ui::Tooltip(i18n::T("Genuine EOSSDK_original.dll was not detected in the game folder.",
                                                     "No se detectó el EOSSDK_original.dll original en la carpeta del juego."));
                             }
                         }

                         const bool selOff = (eos.mode == settings::EosEmulationMode::Official);
                         if (!canPass) ImGui::BeginDisabled(true);
                         if (ImGui::Selectable(eosOffLabel, selOff) && canPass) {
                             eos.mode = settings::EosEmulationMode::Official;
                             applyEos(eos, eosOffLabel);
                         }
                         if (!canPass) {
                             ImGui::EndDisabled();
                             if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                                 ui::Tooltip(i18n::T("Genuine EOSSDK_original.dll was not detected in the game folder.",
                                                     "No se detectó el EOSSDK_original.dll original en la carpeta del juego."));
                             }
                         }
                     });

        if (eos.mode == settings::EosEmulationMode::PassthroughDeviceId) {
            bool cleanJwt = !eos.embedSteamIdInIdToken;
            if (SettingRow("eos_clean_jwt",
                           i18n::T("Clean RFC 7519 JWT", "JWT RFC 7519 limpio"),
                           i18n::T("Omits the synthetic SteamID claim from EOS ID tokens when a backend expects a standard JWT.",
                                   "Omite el claim sintético de SteamID en los tokens ID de EOS cuando un servidor exige un JWT estándar."),
                           &cleanJwt)) {
                eos.embedSteamIdInIdToken = !cleanJwt;
                applyEos(eos, i18n::T("EOS JWT setting updated", "Opción JWT de EOS actualizada"));
            }
            bool acFallback = eos.fallbackAntiCheatClient;
            if (SettingRow("eos_ac_fallback",
                           i18n::T("AntiCheatClient fallback", "Alternativa AntiCheatClient"),
                           i18n::T("Returns a safe local stub if the genuine EOS SDK rejects AntiCheatClient initialization without EAC.",
                                   "Devuelve un stub local seguro si el SDK original de EOS rechaza AntiCheatClient sin EAC."),
                           &acFallback)) {
                eos.fallbackAntiCheatClient = acFallback;
                applyEos(eos, i18n::T("EOS AntiCheat fallback updated", "Alternativa AntiCheat de EOS actualizada"));
            }
        }
    }

    // --- Section 4: Microsoft Store / GDK ---
    if (caps.hasMicrosoftStore) {
        SyncSection(ui::icon::Store, i18n::T("Microsoft Store / GDK", "Microsoft Store / GDK"));
        settings::MsStoreMode msMode = settings::GetMsStoreMode();
        const char* msEmuLabel = i18n::T("ReFix Emulated (DLC/License + ReFix Online)", "Emulado por ReFix (DLC/Licencia + ReFix Online)");
        const char* msOffLabel = i18n::T("Microsoft Store Official", "Microsoft Store Oficial");
        const char* curMsLabel = (msMode == settings::MsStoreMode::Official) ? msOffLabel : msEmuLabel;

        drawComboRow("msstore_mode_combo",
                     i18n::T("Microsoft Store mode", "Modo de Microsoft Store"),
                     i18n::T("Choose between ReFix Store emulation or untouched official Microsoft Store licensing.",
                             "Elige entre emulación de ReFix o licencias oficiales de Microsoft Store sin ganchos."),
                     curMsLabel, ui::S(270), true, [&]() {
                         const bool selEmu = (msMode == settings::MsStoreMode::Emulated);
                         if (ImGui::Selectable(msEmuLabel, selEmu)) {
                             settings::SetMsStoreMode(settings::MsStoreMode::Emulated);
                             langRestartPending_ = true;
                             restartIsEmulation_ = true;
                             langRestartLabel_ = msEmuLabel;
                         }
                         if (selEmu) ImGui::SetItemDefaultFocus();

                         const bool selOff = (msMode == settings::MsStoreMode::Official);
                         if (ImGui::Selectable(msOffLabel, selOff)) {
                             settings::SetMsStoreMode(settings::MsStoreMode::Official);
                             langRestartPending_ = true;
                             restartIsEmulation_ = true;
                             langRestartLabel_ = msOffLabel;
                         }
                     });
    }
}

} // namespace refix::overlay
