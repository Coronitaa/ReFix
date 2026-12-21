// Comment-preserving ReFix.ini editor for the in-game overlay.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "overlay_ini_editor.h"

#include <windows.h>
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>

#ifndef REFIX_INI_EDITOR_NO_UI
#include "overlay_i18n.h"
#include "overlay_settings.h"
#include "overlay_settings_widgets.h"
#include "overlay_theme.h"
#include "../imgui/imgui.h"
#endif

namespace refix::overlay::ini_editor {
namespace {

std::string Trim(const std::string& s) {
    size_t a = 0;
    while (a < s.size() && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    size_t b = s.size();
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    return s.substr(a, b - a);
}

std::string ToLowerAscii(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    }
    return s;
}

void CopyToEditBuf(IniEntry& e) {
    std::memset(e.editBuf, 0, sizeof(e.editBuf));
    if (e.value.size() >= sizeof(e.editBuf)) {
        e.readOnlyTooLong = true;
        return;
    }
    e.readOnlyTooLong = false;
    if (!e.value.empty()) std::memcpy(e.editBuf, e.value.data(), e.value.size());
}

const std::vector<std::string>* LookupStaticOptions(const std::string& secLow, const std::string& keyLow) {
    static const std::vector<std::string> kSteamLang = {
        "english", "spanish", "latam", "brazilian", "portuguese", "french", "german", "italian",
        "russian", "schinese", "tchinese", "japanese", "koreana", "polish", "turkish", "thai", "ukrainian"
    };
    static const std::vector<std::string> kNetMode = { "auto", "force_p2p", "force_relay", "force_lan", "offline" };
    static const std::vector<std::string> kInternet = { "allow", "block" };
    static const std::vector<std::string> kOnlineServices = { "auto", "on", "off" };
    static const std::vector<std::string> kDlcs = { "all", "none", "custom" };
    static const std::vector<std::string> kIdentity = { "auto", "fixed" };
    static const std::vector<std::string> kOnlineMode = { "goldberg", "valve", "photon" };
    static const std::vector<std::string> kEosMode = { "emulated", "passthrough", "auto" };
    static const std::vector<std::string> kPhotonBackend = { "ReFixCloud", "OfficialPhoton", "CustomPhoton" };
    static const std::vector<std::string> kPhotonRegionMode = { "dynamic", "auto", "fixed" };
    static const std::vector<std::string> kPhotonRegion = {
        "sa", "us", "usw", "use", "eu", "asia", "jp", "ru", "au", "cae", "kr", "in", "za", "tr", "uae", "hk"
    };
    static const std::vector<std::string> kPlayFabBackend = { "auto", "ReFixPlayFab", "OfficialPlayFab" };
    static const std::vector<std::string> kVoiceBackend = { "PhotonVoice", "EOSRTC", "SteamVoice", "Disabled" };
    static const std::vector<std::string> kLobbyDist = { "close", "default", "far", "worldwide" };
    static const std::vector<std::string> kZeroToTwo = { "0", "1", "2" };
    static const std::vector<std::string> kZeroToSeven = { "0", "1", "2", "3", "4", "5", "6", "7" };

    if (secLow == "steam") {
        if (keyLow == "language") return &kSteamLang;
        if (keyLow == "onlineservices") return &kOnlineServices;
        if (keyLow == "dlcs") return &kDlcs;
        if (keyLow == "identitymode") return &kIdentity;
    } else if (secLow == "network") {
        if (keyLow == "mode") return &kNetMode;
        if (keyLow == "internetaccess") return &kInternet;
        if (keyLow == "onlineservices") return &kOnlineServices;
    } else if (secLow == "dlc" && keyLow == "dlcmode") {
        return &kDlcs;
    } else if (secLow == "user" && keyLow == "identitymode") {
        return &kIdentity;
    } else if (secLow == "online" && keyLow == "mode") {
        return &kOnlineMode;
    } else if (secLow == "eos" && keyLow == "mode") {
        return &kEosMode;
    } else if (secLow == "photon") {
        if (keyLow == "backend") return &kPhotonBackend;
        if (keyLow == "regionmode") return &kPhotonRegionMode;
        if (keyLow == "defaultregion") return &kPhotonRegion;
    } else if (secLow == "playfab" && keyLow == "backend") {
        return &kPlayFabBackend;
    } else if (secLow == "voice" && keyLow == "backend") {
        return &kVoiceBackend;
    } else if (secLow == "matchmaking" && keyLow == "lobbydistancefilter") {
        return &kLobbyDist;
    } else if (secLow == "overlay") {
        if (keyLow == "displaymode" || keyLow == "openbehavior") return &kZeroToTwo;
        if (keyLow == "shortcut") return &kZeroToSeven;
    }
    return nullptr;
}

void UpdateComboCache(IniEntry& e) {
    e.cachedComboIndex = -1;
    e.customComboOpts.clear();
    if (e.cachedKind != ControlKind::EnumCombo || !e.cachedOptions) return;

    const auto& base = *e.cachedOptions;
    for (int i = 0; i < (int)base.size(); ++i) {
        if (ToLowerAscii(base[i]) == e.valueLower) {
            e.cachedComboIndex = i;
            return;
        }
    }
    e.customComboOpts = base;
    e.cachedComboIndex = (int)e.customComboOpts.size();
    e.customComboOpts.push_back(e.value);
}

void PopulateEntryCache(IniEntry& e) {
    e.valueLower = ToLowerAscii(e.value);
    if (const auto* opts = LookupStaticOptions(e.sectionLower, e.keyLower)) {
        e.cachedKind = ControlKind::EnumCombo;
        e.cachedOptions = opts;
        UpdateComboCache(e);
    } else if (e.valueLower == "true" || e.valueLower == "false") {
        e.cachedKind = ControlKind::BoolToggle;
        e.cachedOptions = nullptr;
        e.customComboOpts.clear();
        e.cachedComboIndex = -1;
    } else {
        e.cachedKind = ControlKind::Text;
        e.cachedOptions = nullptr;
        e.customComboOpts.clear();
        e.cachedComboIndex = -1;
    }
}

bool HasCanonicalKey(const std::vector<IniEntry>& entries, const char* secLow, const char* keyLow) {
    for (const auto& e : entries) {
        if (e.sectionLower == secLow && e.keyLower == keyLow) return true;
    }
    return false;
}

void MarkLegacyAliases(std::vector<IniEntry>& entries) {
    const bool hasUserName = HasCanonicalKey(entries, "user", "name");
    const bool hasUserIdentity = HasCanonicalKey(entries, "user", "identitymode");
    const bool hasSteamOnline = HasCanonicalKey(entries, "steam", "onlineservices");
    const bool hasSteamDlcs = HasCanonicalKey(entries, "steam", "dlcs");

    for (auto& e : entries) {
        e.hiddenAlias = false;
        if (e.sectionLower == "user" && e.keyLower == "username" && hasUserName) e.hiddenAlias = true;
        if (e.sectionLower == "steam" && e.keyLower == "playername" && hasUserName) e.hiddenAlias = true;
        if (e.sectionLower == "steam" && e.keyLower == "identitymode" && hasUserIdentity) e.hiddenAlias = true;
        if (e.sectionLower == "network" && e.keyLower == "onlineservices" && hasSteamOnline) e.hiddenAlias = true;
        if (e.sectionLower == "dlc" && e.keyLower == "dlcmode" && hasSteamDlcs) e.hiddenAlias = true;
    }
}

bool ReadFileCapped(const std::wstring& path, std::string& out, std::string* outError) {
    out.clear();
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        if (outError) *outError = "ReFix.ini not found or unreadable.";
        return false;
    }
    LARGE_INTEGER sz{};
    if (!GetFileSizeEx(h, &sz) || sz.QuadPart < 0) {
        CloseHandle(h);
        if (outError) *outError = "Could not determine ReFix.ini size.";
        return false;
    }
    if ((uint64_t)sz.QuadPart > kMaxIniBytes) {
        CloseHandle(h);
        if (outError) *outError = "ReFix.ini exceeds the 512 KB editor limit.";
        return false;
    }
    out.resize((size_t)sz.QuadPart);
    size_t total = 0;
    bool ok = true;
    while (total < out.size()) {
        DWORD read = 0;
        if (!ReadFile(h, out.data() + total, (DWORD)(out.size() - total), &read, nullptr)) {
            ok = false;
            break;
        }
        if (read == 0) {
            break;
        }
        total += read;
    }
    CloseHandle(h);
    if (!ok || total != (size_t)sz.QuadPart) {
        out.clear();
        if (outError) *outError = "Failed while reading ReFix.ini (file may be locked or modified).";
        return false;
    }
    return true;
}

} // namespace

void IniEditorDoc::Clear() {
    rawLines.clear();
    entries.clear();
    useCrlf = true;
    hasUtf8Bom = false;
    hasTrailingNewline = true;
    loaded = false;
}

bool IniEditorDoc::LoadFromString(const std::string& content, std::string* outError) {
    Clear();
    if (content.size() > kMaxIniBytes) {
        if (outError) *outError = "ReFix.ini exceeds the 512 KB editor limit.";
        return false;
    }

    std::string_view view(content);
    if (view.size() >= 3 &&
        (unsigned char)view[0] == 0xEF &&
        (unsigned char)view[1] == 0xBB &&
        (unsigned char)view[2] == 0xBF) {
        hasUtf8Bom = true;
        view.remove_prefix(3);
    }

    if (view.empty()) {
        hasTrailingNewline = false;
        loaded = true;
        return true;
    }

    useCrlf = (view.find("\r\n") != std::string_view::npos) || (view.find('\n') == std::string_view::npos);
    hasTrailingNewline = (view.back() == '\n');

    size_t start = 0;
    std::string curSec, curSecLow, pendingComment;
    while (start <= view.size()) {
        size_t nl = view.find('\n', start);
        std::string line(nl == std::string_view::npos
            ? view.substr(start)
            : view.substr(start, nl - start));
        if (!line.empty() && line.back() == '\r') line.pop_back();

        const size_t idx = rawLines.size();
        const bool isTrailingEmpty = (nl == std::string_view::npos && line.empty() && start > 0 && hasTrailingNewline);
        if (isTrailingEmpty) break;
        rawLines.push_back(line);

        const std::string t = Trim(line);
        if (t.empty()) {
            pendingComment.clear();
        } else if (t[0] == ';' || t[0] == '#') {
            std::string c = Trim(t.substr(1));
            if (!c.empty() && c.find("====") == std::string::npos && c.find("----") == std::string::npos) {
                if (!pendingComment.empty()) pendingComment += " ";
                pendingComment += c;
            }
        } else if (t.front() == '[' && t.back() == ']' && t.size() >= 3) {
            curSec = Trim(t.substr(1, t.size() - 2));
            curSecLow = ToLowerAscii(curSec);
            pendingComment.clear();
        } else {
            const size_t eq = line.find('=');
            if (eq != std::string::npos && !curSec.empty()) {
                IniEntry e;
                e.section = curSec;
                e.sectionLower = curSecLow;
                e.key = Trim(line.substr(0, eq));
                e.keyLower = ToLowerAscii(e.key);
                e.value = Trim(line.substr(eq + 1));
                e.origValue = e.value;
                e.hadSpacesAroundEq = (eq > 0 && line[eq - 1] == ' ') || (eq + 1 < line.size() && line[eq + 1] == ' ');
                e.comment = pendingComment;
                e.commentLower = ToLowerAscii(pendingComment);
                e.lineIndex = idx;
                CopyToEditBuf(e);
                PopulateEntryCache(e);
                if (!e.key.empty()) {
                    entries.push_back(std::move(e));
                }
            }
            pendingComment.clear();
        }

        if (nl == std::string_view::npos) break;
        start = nl + 1;
    }

    MarkLegacyAliases(entries);
    loaded = true;
    return true;
}

bool IniEditorDoc::LoadFromFile(const std::wstring& path, std::string* outError) {
    std::string content;
    if (!ReadFileCapped(path, content, outError)) return false;
    return LoadFromString(content, outError);
}

std::string IniEditorDoc::Serialize() const {
    if (rawLines.empty()) {
        return hasUtf8Bom ? std::string("\xEF\xBB\xBF", 3) : std::string();
    }
    std::vector<std::string> lines = rawLines;
    for (const auto& e : entries) {
        if (e.modified && e.lineIndex < lines.size()) {
            lines[e.lineIndex] = e.hadSpacesAroundEq
                ? (e.key + " = " + e.value)
                : (e.key + "=" + e.value);
        }
    }
    const char* eol = useCrlf ? "\r\n" : "\n";
    std::string out;
    size_t reserve = hasUtf8Bom ? 3 : 0;
    for (const auto& l : lines) reserve += l.size() + 2;
    out.reserve(reserve);
    if (hasUtf8Bom) out.append("\xEF\xBB\xBF", 3);
    for (size_t i = 0; i < lines.size(); ++i) {
        out += lines[i];
        if (i + 1 < lines.size() || hasTrailingNewline) {
            out += eol;
        }
    }
    return out;
}

bool IniEditorDoc::SaveToFileAtomic(const std::wstring& path, std::string* outError) {
    if (!loaded) {
        if (outError) *outError = "No configuration loaded.";
        return false;
    }
    const std::string data = Serialize();
    const std::wstring tmpPath = path + L"." + std::to_wstring(GetCurrentProcessId()) +
                                 L"." + std::to_wstring(GetTickCount64()) + L".tmp";
    HANDLE h = CreateFileW(tmpPath.c_str(), GENERIC_WRITE, 0, nullptr,
                           CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        if (outError) *outError = "Could not write temporary file (folder may be read-only).";
        return false;
    }
    size_t writtenTotal = 0;
    bool ok = true;
    while (writtenTotal < data.size()) {
        DWORD written = 0;
        if (!WriteFile(h, data.data() + writtenTotal, (DWORD)(data.size() - writtenTotal), &written, nullptr) || written == 0) {
            ok = false;
            break;
        }
        writtenTotal += written;
    }
    if (ok) ok = (FlushFileBuffers(h) != FALSE);
    CloseHandle(h);
    if (!ok) {
        DeleteFileW(tmpPath.c_str());
        if (outError) *outError = "Failed while flushing ReFix.ini.";
        return false;
    }
    if (!MoveFileExW(tmpPath.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tmpPath.c_str());
        if (outError) *outError = "Could not replace ReFix.ini (permission denied or file in use).";
        return false;
    }
    for (auto& e : entries) {
        if (e.modified && e.lineIndex < rawLines.size()) {
            rawLines[e.lineIndex] = e.hadSpacesAroundEq
                ? (e.key + " = " + e.value)
                : (e.key + "=" + e.value);
            e.origValue = e.value;
            e.modified = false;
        }
    }
    return true;
}

bool IniEditorDoc::HasChanges() const {
    for (const auto& e : entries) {
        if (e.modified) return true;
    }
    return false;
}

void IniEditorDoc::SetEntryValue(size_t index, const std::string& newVal) {
    if (index >= entries.size()) return;
    IniEntry& e = entries[index];
    if (e.value == newVal) return;
    e.value = newVal;
    e.valueLower = ToLowerAscii(newVal);
    e.modified = (e.value != e.origValue);
    CopyToEditBuf(e);
    if (e.cachedKind == ControlKind::EnumCombo) {
        UpdateComboCache(e);
    }
}

bool IsCommonSection(const std::string& secLow) {
    return secLow == "network" || secLow == "p2p" || secLow == "photon" ||
           secLow == "eos" || secLow == "playfab" || secLow == "voice" ||
           secLow == "steam" || secLow == "debug";
}

FieldSchema ClassifyField(const std::string& secLow, const std::string& keyLow, const std::string& value) {
    FieldSchema s;
    if (const auto* opts = LookupStaticOptions(secLow, keyLow)) {
        s.kind = ControlKind::EnumCombo;
        s.options = *opts;
        return s;
    }
    const std::string vLow = ToLowerAscii(value);
    if (vLow == "true" || vLow == "false") {
        s.kind = ControlKind::BoolToggle;
        return s;
    }
    s.kind = ControlKind::Text;
    return s;
}

#ifndef REFIX_INI_EDITOR_NO_UI

namespace {

struct EditorState {
    IniEditorDoc doc;
    std::wstring path;
    std::string errorMsg;
    std::string statusMsg;
    char searchBuf[128] = {};
    char lastSearchBuf[128] = {};
    bool showAllSections = false;
    bool lastShowAll = false;
    bool filterDirty = true;
    bool savedOnce = false;
    std::vector<size_t> filteredIndices;
    // Measured row heights (incl. the gap below) parallel to filteredIndices, for virtualisation:
    // rows outside the visible band are skipped with one Dummy instead of drawing every widget.
    std::vector<float> rowHeights;
    std::vector<char> rowHeightModified;   // bool rows grow by the "Modified" note
    float rowHeightWidth = 0.0f;
    float rowHeightScale = 0.0f;
    int rowHeightLang = -1;
};

EditorState& State() {
    static EditorState s;
    return s;
}

void EnsureLoaded(EditorState& st) {
    if (st.doc.loaded || !st.errorMsg.empty()) return;
    st.path = settings::FindReFixIniPath();
    std::string err;
    if (!st.doc.LoadFromFile(st.path, &err)) {
        st.errorMsg = err.empty() ? "Could not load ReFix.ini." : err;
    }
    st.filterDirty = true;
}

void ClearSavedNoticeIfDirty(EditorState& st) {
    if (st.savedOnce && st.doc.HasChanges()) {
        st.savedOnce = false;
        st.statusMsg.clear();
    }
}

void RebuildFilter(EditorState& st) {
    st.filteredIndices.clear();
    const std::string q = ToLowerAscii(Trim(st.searchBuf));
    for (size_t i = 0; i < st.doc.entries.size(); ++i) {
        const IniEntry& e = st.doc.entries[i];
        if (e.hiddenAlias) continue;
        if (!st.showAllSections && q.empty() && !IsCommonSection(e.sectionLower)) continue;
        if (!q.empty()) {
            const bool hit = e.sectionLower.find(q) != std::string::npos ||
                             e.keyLower.find(q) != std::string::npos ||
                             e.valueLower.find(q) != std::string::npos ||
                             e.commentLower.find(q) != std::string::npos;
            if (!hit) continue;
        }
        st.filteredIndices.push_back(i);
    }
    st.rowHeights.clear();   // positions now mean different entries
    st.rowHeightModified.clear();
    std::memcpy(st.lastSearchBuf, st.searchBuf, sizeof(st.searchBuf));
    st.lastShowAll = st.showAllSections;
    st.filterDirty = false;
}

// Height a row will occupy (incl. gap), mirroring SettingRow/ComboRow/DrawTextEntryRow layout.
float RowHeight(const IniEntry& e, float width) {
    const ui::Fonts& f = ui::F();
    const float pad = ui::S(14.0f);
    const char* desc = e.readOnlyTooLong
        ? i18n::T("Value exceeds 255 bytes; edit in ReFix.ini directly.",
                  "El valor supera 255 bytes; edítalo directamente en ReFix.ini.")
        : e.comment.c_str();
    float textW, h;
    if (e.cachedKind == ControlKind::BoolToggle) {
        textW = std::max(ui::S(100.0f), width - pad * 3 - ui::S(46.0f));
        const float descH = desc[0] ? ui::S(4) + f.caption->CalcTextSizeA(f.caption->FontSize, FLT_MAX, textW, desc).y : 0.0f;
        const float noteH = e.modified ? ui::S(6) + f.caption->CalcTextSizeA(f.caption->FontSize, FLT_MAX, textW, "Modified").y : 0.0f;
        h = pad * 2 + f.strong->FontSize + descH + noteH;
    } else if (e.cachedKind == ControlKind::EnumCombo && e.cachedOptions) {
        textW = std::max(ui::S(100.0f), width - ui::S(220.0f) - pad * 3);
        const float descH = desc[0] ? ui::S(4) + f.caption->CalcTextSizeA(f.caption->FontSize, FLT_MAX, textW, desc).y : 0.0f;
        h = std::max(pad * 2 + f.strong->FontSize + descH, pad * 2 + ui::S(36.0f));
    } else {
        textW = std::max(ui::S(120.0f), width - ui::S(240.0f) - pad * 3);
        const float descH = desc[0] ? ui::S(4) + f.caption->CalcTextSizeA(f.caption->FontSize, FLT_MAX, textW, desc).y : 0.0f;
        h = std::max(pad * 2 + f.strong->FontSize + descH, pad * 2 + ui::S(34.0f));
    }
    return h + ui::S(6.0f) + ImGui::GetStyle().ItemSpacing.y;   // Dummy(0,0) after each row
}

float SectionHeaderHeight() {   // SyncSection: dummy + line + dummy
    const ui::Fonts& f = ui::F();
    return ui::S(10.0f) + std::max(f.strong->FontSize, f.body->FontSize) + ui::S(8.0f) +
           2.0f * ImGui::GetStyle().ItemSpacing.y;   // its two Dummies
}

void DrawTextEntryRow(EditorState& st, IniEntry& e) {
    const ui::Fonts& f = ui::F();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float width = ImGui::GetContentRegionAvail().x;
    const float pad = ui::S(14.0f);
    const float inputW = ui::S(240.0f);
    const float textW = std::max(ui::S(120.0f), width - inputW - pad * 3);
    const char* desc = e.readOnlyTooLong
        ? i18n::T("Value exceeds 255 bytes; edit in ReFix.ini directly.",
                  "El valor supera 255 bytes; edítalo directamente en ReFix.ini.")
        : (e.comment.empty() ? "" : e.comment.c_str());
    const ImVec2 descSize = desc[0] ? f.caption->CalcTextSizeA(f.caption->FontSize, FLT_MAX, textW, desc) : ImVec2(0, 0);
    const float inputH = ui::S(34.0f);
    const float textH = pad * 2 + f.strong->FontSize + (desc[0] ? ui::S(4) + descSize.y : 0.0f);
    const float h = std::max(textH, pad * 2 + inputH);
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    const ImVec2 p1(p0.x + width, p0.y + h);

    ui::DrawElement(dl, p0, p1, ui::color::Row, ui::S(12));
    float y = p0.y + pad;
    ImGui::PushFont(f.strong);
    const std::string keyShown = ui::Ellipsize(e.key, textW);
    ImGui::PopFont();
    dl->AddText(f.strong, f.strong->FontSize, ImVec2(p0.x + pad, y),
                e.modified ? ui::color::Accent : ui::color::Text, keyShown.c_str());
    if (desc[0]) {
        y += f.strong->FontSize + ui::S(4);
        dl->AddText(f.caption, f.caption->FontSize, ImVec2(p0.x + pad, y),
                    e.readOnlyTooLong ? ui::color::SyncPending : ui::color::Muted, desc, nullptr, textW);
    }

    ImGui::SetCursorScreenPos(ImVec2(p1.x - pad - inputW, p0.y + (h - inputH) * 0.5f));
    ImGui::SetNextItemWidth(inputW);
    ImGui::PushID((int)e.lineIndex);
    ImGui::PushStyleColor(ImGuiCol_FrameBg, ui::color::PanelRaised);
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, ui::color::RowHover);
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, ui::color::AccentSoft);
    ImGui::PushStyleColor(ImGuiCol_Text, e.readOnlyTooLong ? ui::color::Muted : ui::color::Text);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, ui::S(8));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(ui::S(10), ui::S(6)));
    if (e.readOnlyTooLong) {
        ImGui::BeginDisabled();
        static char kTruncLabel[32] = "(>255 bytes)";
        ImGui::InputText("##val", kTruncLabel, sizeof(kTruncLabel), ImGuiInputTextFlags_ReadOnly);
        ImGui::EndDisabled();
    } else if (ImGui::InputText("##val", e.editBuf, sizeof(e.editBuf))) {
        const std::string nv = e.editBuf;
        if (nv != e.value) {
            e.value = nv;
            e.valueLower = ToLowerAscii(nv);
            e.modified = (e.value != e.origValue);
            ClearSavedNoticeIfDirty(st);
        }
    }
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(4);
    ImGui::PopID();

    ImGui::SetCursorScreenPos(ImVec2(p0.x, p1.y + ui::S(6.0f)));
    ImGui::Dummy(ImVec2(0, 0));
}

} // namespace

void IniEditor_Unload() {
    EditorState& st = State();
    st.doc.Clear();
    st.errorMsg.clear();
    st.statusMsg.clear();
    st.searchBuf[0] = '\0';
    st.lastSearchBuf[0] = '\0';
    st.showAllSections = false;
    st.lastShowAll = false;
    st.filterDirty = true;
    st.savedOnce = false;
    st.filteredIndices.clear();
    st.rowHeights.clear();
    st.rowHeightModified.clear();
    st.rowHeightWidth = 0.0f;
}

bool IniEditor_IsDirty() {
    return State().doc.HasChanges();
}

void IniEditor_DiscardChanges() {
    EditorState& st = State();
    st.doc.Clear();
    st.errorMsg.clear();
    st.statusMsg.clear();
    st.savedOnce = false;
    st.filterDirty = true;
    EnsureLoaded(st);
}

void DrawIniEditorSection(bool* outRequestRestart) {
    if (outRequestRestart) *outRequestRestart = false;
    EditorState& st = State();
    EnsureLoaded(st);

    settings_ui::SectionHeader(
        i18n::T("Configuration (ReFix.ini)", "Configuración (ReFix.ini)"),
        i18n::T("Edit game network and protocol settings directly. Untouched comments and lines are preserved on save.",
                "Edita los ajustes de red y protocolo del juego directamente. Los comentarios y líneas sin cambios se conservan al guardar."));

    if (!st.errorMsg.empty() && !st.doc.loaded) {
        ImGui::PushFont(ui::F().body);
        ImGui::PushTextWrapPos(0.0f);
        ui::TextColored(ui::color::Danger, st.errorMsg.c_str());
        ImGui::PopTextWrapPos();
        ImGui::PopFont();
        ImGui::Dummy(ImVec2(0, ui::S(10)));
        if (ui::SecondaryButton(i18n::T("Retry", "Reintentar"), ImVec2(ui::S(140), ui::S(36)))) {
            st.errorMsg.clear();
            EnsureLoaded(st);
        }
        return;
    }

    if (!st.doc.loaded) {
        ImGui::PushFont(ui::F().body);
        ui::TextColored(ui::color::Muted, i18n::T("Loading ReFix.ini...", "Cargando ReFix.ini..."));
        ImGui::PopFont();
        return;
    }

    const float availW = ImGui::GetContentRegionAvail().x;
    const float btnW = ui::S(120);
    const float gap = ui::S(8);
    const float filterW = std::max(ui::S(160), availW - btnW * 2 - gap * 2);

    ImGui::SetNextItemWidth(filterW);
    ImGui::PushStyleColor(ImGuiCol_FrameBg, ui::color::PanelRaised);
    ImGui::PushStyleColor(ImGuiCol_Text, ui::color::Text);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, ui::S(8));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(ui::S(10), ui::S(7)));
    ImGui::InputTextWithHint("##ini_search",
                             i18n::T("Filter keys or sections...", "Filtrar claves o secciones..."),
                             st.searchBuf, sizeof(st.searchBuf));
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(2);

    const bool dirty = st.doc.HasChanges();
    ImGui::SameLine(0, gap);
    if (!dirty) ImGui::BeginDisabled();
    if (ui::SecondaryButton(i18n::T("Discard", "Descartar"), ImVec2(btnW, ui::S(34)))) {
        IniEditor_DiscardChanges();
    }
    ImGui::SameLine(0, gap);
    if (ui::PrimaryButton(i18n::T("Save", "Guardar"), ImVec2(btnW, ui::S(34)))) {
        std::string saveErr;
        if (st.doc.SaveToFileAtomic(st.path, &saveErr)) {
            st.errorMsg.clear();
            st.savedOnce = true;
            st.statusMsg = i18n::T("Saved. Restart the game to apply startup settings.",
                                   "Guardado. Reinicia el juego para aplicar los ajustes de inicio.");
        } else {
            st.errorMsg = saveErr;
        }
    }
    if (!dirty) ImGui::EndDisabled();

    if (ImGui::Checkbox(i18n::T("Show all INI sections (including [Overlay], [Storage], [Matchmaking])",
                                "Mostrar todas las secciones (incluye [Overlay], [Storage], [Matchmaking])"),
                        &st.showAllSections)) {
        st.filterDirty = true;
    }

    if (st.showAllSections) {
        ImGui::PushFont(ui::F().caption);
        ImGui::PushTextWrapPos(0.0f);
        ui::TextColored(ui::color::SyncPending,
                        i18n::T("Note: Overlay UI options in %APPDATA%\\ReFix\\profiles.ini override ReFix.ini [Overlay] defaults.",
                                "Nota: Las opciones del overlay en %APPDATA%\\ReFix\\profiles.ini tienen prioridad sobre [Overlay] en ReFix.ini."));
        ImGui::PopTextWrapPos();
        ImGui::PopFont();
    }

    if (!st.errorMsg.empty()) {
        ImGui::Dummy(ImVec2(0, ui::S(4)));
        ImGui::PushFont(ui::F().caption);
        ImGui::PushTextWrapPos(0.0f);
        ui::TextColored(ui::color::Danger, st.errorMsg.c_str());
        ImGui::PopTextWrapPos();
        ImGui::PopFont();
    } else if (!st.statusMsg.empty()) {
        ImGui::Dummy(ImVec2(0, ui::S(4)));
        ImGui::PushFont(ui::F().caption);
        ImGui::PushTextWrapPos(0.0f);
        ui::TextColored(ui::color::Accent, st.statusMsg.c_str());
        ImGui::PopTextWrapPos();
        ImGui::PopFont();
        if (st.savedOnce) {
            ImGui::SameLine(0, ui::S(12));
            if (ui::LinkButton(i18n::T("Restart game", "Reiniciar juego"))) {
                if (outRequestRestart) *outRequestRestart = true;
            }
        }
    }

    if (st.filterDirty || st.lastShowAll != st.showAllSections || std::strcmp(st.lastSearchBuf, st.searchBuf) != 0) {
        RebuildFilter(st);
    }

    if (st.filteredIndices.empty()) {
        ImGui::Dummy(ImVec2(0, ui::S(16)));
        ImGui::PushFont(ui::F().body);
        ui::TextColored(ui::color::Muted,
                        i18n::T("No matching keys found in ReFix.ini.",
                                "No se encontraron claves que coincidan en ReFix.ini."));
        ImGui::PopFont();
        return;
    }

    // Virtualised list: only rows in (or near) the visible band get widgets; the rest advance
    // the cursor by their cached height in one Dummy, so a big ini costs ~a screenful per frame.
    const float listWidth = ImGui::GetContentRegionAvail().x;
    if (st.rowHeights.size() != st.filteredIndices.size() || st.rowHeightWidth != listWidth ||
        st.rowHeightScale != ui::S(1.0f) || st.rowHeightLang != (int)i18n::Current()) {
        st.rowHeights.assign(st.filteredIndices.size(), 0.0f);
        st.rowHeightModified.assign(st.filteredIndices.size(), 0);
        st.rowHeightWidth = listWidth;
        st.rowHeightScale = ui::S(1.0f);
        st.rowHeightLang = (int)i18n::Current();
    }
    const float bandTop = ImGui::GetWindowPos().y - ui::S(240.0f);
    const float bandBottom = ImGui::GetWindowPos().y + ImGui::GetWindowSize().y + ui::S(240.0f);
    const float sectionH = SectionHeaderHeight();
    std::string lastSec;
    char rowId[32] = {};
    float skipped = 0.0f;
    auto flushSkipped = [&] {
        if (skipped > 0.0f) {
            ImGui::Dummy(ImVec2(0, std::max(0.0f, skipped - ImGui::GetStyle().ItemSpacing.y)));
            skipped = 0.0f;
        }
    };
    for (size_t pos = 0; pos < st.filteredIndices.size(); ++pos) {
        const size_t idx = st.filteredIndices[pos];
        IniEntry& e = st.doc.entries[idx];
        const bool newSection = e.sectionLower != lastSec;
        if (newSection) lastSec = e.sectionLower;
        if (st.rowHeights[pos] <= 0.0f || st.rowHeightModified[pos] != (char)e.modified) {
            st.rowHeights[pos] = RowHeight(e, listWidth);
            st.rowHeightModified[pos] = (char)e.modified;
        }
        const float rowTop = ImGui::GetCursorScreenPos().y + skipped + (newSection ? sectionH : 0.0f);
        if (rowTop + st.rowHeights[pos] < bandTop || rowTop > bandBottom) {
            skipped += (newSection ? sectionH : 0.0f) + st.rowHeights[pos];
            continue;
        }
        flushSkipped();
        if (newSection) settings_ui::SyncSection(ui::icon::Settings, e.section.c_str());
        if (e.cachedKind == ControlKind::BoolToggle) {
            bool b = (e.valueLower == "true");
            snprintf(rowId, sizeof(rowId), "ini_%zu", e.lineIndex);
            const char* note = e.modified ? i18n::T("Modified", "Modificado") : nullptr;
            if (settings_ui::SettingRow(rowId, e.key.c_str(), e.comment.c_str(), &b, true, note)) {
                st.doc.SetEntryValue(idx, b ? "true" : "false");
                ClearSavedNoticeIfDirty(st);
            }
        } else if (e.cachedKind == ControlKind::EnumCombo && e.cachedOptions) {
            const auto& opts = e.customComboOpts.empty() ? *e.cachedOptions : e.customComboOpts;
            int cur = std::clamp(e.cachedComboIndex, 0, (int)opts.size() - 1);
            snprintf(rowId, sizeof(rowId), "ini_%zu", e.lineIndex);
            if (settings_ui::ComboRow(rowId, e.key.c_str(), e.comment.c_str(),
                                      opts[cur].c_str(), opts, &cur)) {
                st.doc.SetEntryValue(idx, opts[cur]);
                ClearSavedNoticeIfDirty(st);
            }
        } else {
            DrawTextEntryRow(st, e);
        }
    }
    flushSkipped();
}

#endif // REFIX_INI_EDITOR_NO_UI

} // namespace refix::overlay::ini_editor
