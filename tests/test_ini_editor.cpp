// Unit tests for comment-preserving ReFix.ini editor logic (no ImGui dependency).
#ifndef REFIX_INI_EDITOR_NO_UI
#define REFIX_INI_EDITOR_NO_UI
#endif
#include "overlay/overlay_ini_editor.h"

#include <windows.h>
#include <cassert>
#include <cstdio>
#include <string>

using namespace refix::overlay::ini_editor;

namespace {

std::wstring TempIniPath() {
    wchar_t root[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, root);
    return std::wstring(root) + L"refix_ini_editor_test_" + std::to_wstring(GetCurrentProcessId()) + L".ini";
}

void TestRoundTripAndCommentsAndAliases() {
    const std::string raw =
        "; Header banner\r\n"
        "[Network]\r\n"
        "; Network arbitration mode\r\n"
        "; auto or force_lan\r\n"
        "Mode = auto\r\n"
        "InternetAccess=allow\r\n"
        "\r\n"
        "[User]\r\n"
        "Name = Player1\r\n"
        "UserName = OldAlias\r\n"
        "IdentityMode = auto\r\n"
        "\r\n"
        "[Steam]\r\n"
        "PlayerName = LegacyAlias\r\n"
        "IdentityMode = fixed\r\n"
        "Language = english\r\n"
        "\r\n"
        "[Debug]\r\n"
        "EnableLog = false\r\n";

    IniEditorDoc doc;
    std::string err;
    assert(doc.LoadFromString(raw, &err));
    assert(doc.loaded);
    assert(doc.useCrlf);
    assert(!doc.HasChanges());

    size_t idxMode = SIZE_MAX, idxNetAccess = SIZE_MAX, idxEnableLog = SIZE_MAX;
    int hiddenCount = 0;
    for (size_t i = 0; i < doc.entries.size(); ++i) {
        const auto& e = doc.entries[i];
        if (e.hiddenAlias) hiddenCount++;
        if (e.sectionLower == "network" && e.keyLower == "mode") idxMode = i;
        if (e.sectionLower == "network" && e.keyLower == "internetaccess") idxNetAccess = i;
        if (e.sectionLower == "debug" && e.keyLower == "enablelog") idxEnableLog = i;
    }
    assert(idxMode != SIZE_MAX && idxNetAccess != SIZE_MAX && idxEnableLog != SIZE_MAX);
    assert(hiddenCount == 3); // User.UserName, Steam.PlayerName, Steam.IdentityMode
    assert(doc.entries[idxMode].comment.find("Network arbitration mode") != std::string::npos);

    // Unmodified serialize matches original verbatim
    assert(doc.Serialize() == raw);

    // Control classification
    assert(ClassifyField("network", "mode", "auto").kind == ControlKind::EnumCombo);
    assert(ClassifyField("debug", "enablelog", "false").kind == ControlKind::BoolToggle);
    assert(ClassifyField("steam", "language", "english").kind == ControlKind::EnumCombo);
    assert(ClassifyField("network", "custombroadcasts", "").kind == ControlKind::Text);
    assert(IsCommonSection("photon"));
    assert(!IsCommonSection("overlay"));

    // Modify values and verify comments + spacing style preserved
    doc.SetEntryValue(idxMode, "force_lan");
    doc.SetEntryValue(idxNetAccess, "block");
    doc.SetEntryValue(idxEnableLog, "true");
    assert(doc.HasChanges());
    const std::string out = doc.Serialize();
    assert(out.find("; Network arbitration mode\r\n; auto or force_lan\r\nMode = force_lan\r\n") != std::string::npos);
    assert(out.find("InternetAccess=block\r\n") != std::string::npos);
    assert(out.find("EnableLog = true\r\n") != std::string::npos);
    assert(out.find("PlayerName = LegacyAlias\r\n") != std::string::npos);
}

void TestLfPreservationAndOversizeAndMalformed() {
    IniEditorDoc doc;
    std::string err;
    assert(doc.LoadFromString("[Debug]\norphan_line_no_eq\nEnableLog = true\n", &err));
    assert(!doc.useCrlf);
    assert(doc.entries.size() == 1);
    assert(doc.Serialize().find("\r\n") == std::string::npos);

    // Empty input stays empty (no spurious CRLF)
    assert(doc.LoadFromString("", &err));
    assert(doc.Serialize().empty());

    // UTF-8 BOM preserved and first section still parsed
    const std::string bomRaw = "\xEF\xBB\xBF[Debug]\nEnableLog = false\n";
    assert(doc.LoadFromString(bomRaw, &err));
    assert(doc.hasUtf8Bom);
    assert(doc.entries.size() == 1 && doc.entries[0].keyLower == "enablelog");
    assert(doc.Serialize() == bomRaw);

    // Revert back to original clears dirty state
    doc.SetEntryValue(0, "true");
    assert(doc.HasChanges());
    doc.SetEntryValue(0, "false");
    assert(!doc.HasChanges());

    // Missing trailing newline preserved
    const std::string noEol = "[Debug]\nEnableLog = true";
    assert(doc.LoadFromString(noEol, &err));
    assert(doc.Serialize() == noEol);

    // Value >= 256 bytes marked read-only (no silent truncation)
    const std::string longVal(300, 'a');
    assert(doc.LoadFromString("[Network]\r\nCustomBroadcasts = " + longVal + "\r\n", &err));
    assert(doc.entries.size() == 1 && doc.entries[0].readOnlyTooLong);

    std::string huge(kMaxIniBytes + 16, 'x');
    assert(!doc.LoadFromString(huge, &err));
    assert(!err.empty());
}

void TestAtomicSaveAndReload() {
    const std::wstring path = TempIniPath();
    DeleteFileW(path.c_str());

    IniEditorDoc doc;
    std::string err;
    assert(doc.LoadFromString("[Photon]\r\nBackend = ReFixCloud\r\nDefaultRegion = sa\r\n", &err));
    assert(doc.SaveToFileAtomic(path, &err));
    assert(!doc.HasChanges());

    doc.SetEntryValue(1, "us");
    assert(doc.HasChanges());
    assert(doc.SaveToFileAtomic(path, &err));
    assert(!doc.HasChanges());

    IniEditorDoc reloaded;
    assert(reloaded.LoadFromFile(path, &err));
    assert(reloaded.entries.size() == 2);
    assert(reloaded.entries[1].value == "us");

    // Temp sibling file must not remain after atomic replace
    assert(GetFileAttributesW((path + L".tmp").c_str()) == INVALID_FILE_ATTRIBUTES);
    DeleteFileW(path.c_str());
}

} // namespace

int main() {
    TestRoundTripAndCommentsAndAliases();
    TestLfPreservationAndOversizeAndMalformed();
    TestAtomicSaveAndReload();
    std::printf("[PASS] test_ini_editor\n");
    return 0;
}
