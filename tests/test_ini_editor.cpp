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


void TestExportCompleteAndImportRoundTrip() {
    IniEditorDoc doc;
    std::string err;
    // Current ini: one known key changed, one game-specific key, most known keys missing.
    assert(doc.LoadFromString("[Network]\r\nMode = force_lan\r\n[Game]\r\nCustomThing = keepme\r\n", &err));
    const std::string exported = doc.ExportEffective();
    assert(exported.find("Mode = force_lan") != std::string::npos);        // current value wins
    assert(exported.find("CustomThing = keepme") != std::string::npos);    // game-specific kept
    assert(exported.find("[Photon]") != std::string::npos);                 // missing sections filled
    assert(exported.find("Backend = ReFixP2P") != std::string::npos);       // with defaults
    assert(exported.find("[Debug]") != std::string::npos);
    assert(exported.find("EnableLog = true") != std::string::npos);

    // The export imports cleanly back into the same game (which knows its game-specific key).
    IniEditorDoc other;
    assert(other.LoadFromString("[Network]\r\nMode = auto\r\n[Game]\r\nCustomThing = other\r\n", &err));
    IniEditorDoc merged;
    IniImportReport report;
    assert(other.BuildImport(exported, merged, report, &err));
    assert(report.imported > 80);
    bool sawMode = false, sawCustom = false;
    for (const auto& e : merged.entries) {
        if (e.sectionLower == "network" && e.keyLower == "mode") sawMode = e.value == "force_lan";
        if (e.keyLower == "customthing") sawCustom = e.value == "keepme";
    }
    assert(sawMode && sawCustom);
    assert(!merged.HasChanges());
}

void TestImportDefaultsPreservedAndNormalisation() {
    IniEditorDoc doc;
    std::string err;
    assert(doc.LoadFromString(
        "[Network]\r\nMode = force_lan\r\nDiscoveryPort = 1111\r\n[Game]\r\nCustomThing = keepme\r\n", &err));
    IniEditorDoc merged;
    IniImportReport report;
    // Partial import: enum case normalised, bool 1 normalised, missing known keys take defaults
    // (not the current values), game-specific key preserved.
    assert(doc.BuildImport("[network]\nmode = FORCE_P2P\n[Debug]\nEnableLog = 1\n", merged, report, &err));
    assert(report.imported == 2);
    assert(report.defaultsFilled > 50);
    assert(report.preserved == 1);
    bool mode = false, port = false, log = false, custom = false;
    for (const auto& e : merged.entries) {
        if (e.keyLower == "mode" && e.sectionLower == "network") mode = e.value == "force_p2p";
        if (e.keyLower == "discoveryport") port = e.value == "47584";   // default, not current 1111
        if (e.keyLower == "enablelog") log = e.value == "true";
        if (e.keyLower == "customthing") custom = e.value == "keepme";
    }
    assert(mode && port && log && custom);
}

void TestImportRejectsInvalid() {
    IniEditorDoc doc;
    std::string err;
    assert(doc.LoadFromString("[Network]\r\nMode = auto\r\n", &err));
    IniEditorDoc merged;
    IniImportReport report;
    const char* bad[] = {
        "[Nope]\nMode = auto\n",                                  // unknown section
        "[Network]\nNope = 1\n",                                  // unknown key
        "[Network]\nMode = sideways\n",                           // bad enum
        "[Network]\nMode = auto\nMode = offline\n",              // duplicate
        "Mode = auto\n",                                           // key outside section
        "[Network]\njust some words\n",                           // malformed line
        "[Network\nMode = auto\n",                                // malformed header
        "[Network]\nDiscoveryPort = 70000\n",                     // port range
        "[Network]\nDiscoveryPort = abc\n",                       // not a number
        "[Network]\nDiscoveryGroup = 999.1.1.1\n",                // bad IPv4
        "[Debug]\nEnableLog = maybe\n",                           // bad bool
        "[User]\nName = \n",                                      // required value empty
        "[Steam]\nDLCs = 123,abc\n",                              // bad DLC list
        "",                                                         // empty
        "; only a comment\n",                                      // no settings
    };
    for (const char* content : bad) {
        err.clear();
        assert(!doc.BuildImport(content, merged, report, &err));
        assert(!err.empty());
    }
    // Valid DLC forms and a big SteamId pass.
    assert(doc.BuildImport("[Steam]\nDLCs = 123456, 234567\n[User]\nSteamId = 76561198000000000\n",
                           merged, report, &err));
}

void TestImportCheckedSaveBackupAndLostUpdate() {
    const std::wstring path = TempIniPath();
    const std::wstring backup = path + L".bak";
    DeleteFileW(path.c_str());
    DeleteFileW(backup.c_str());
    std::string err;
    assert(WriteIniFileAtomic(path, "[Network]\r\nMode = auto\r\n", &err));

    IniEditorDoc doc;
    assert(doc.LoadFromFile(path, &err));
    IniEditorDoc merged;
    IniImportReport report;
    assert(doc.BuildImport("[Network]\nMode = offline\n", merged, report, &err));
    assert(merged.SaveToFileAtomicChecked(path, backup, &err));
    std::string bak, now;
    assert(ReadIniFileCapped(backup, bak, &err));
    assert(bak.find("Mode = auto") != std::string::npos);           // previous content backed up
    assert(ReadIniFileCapped(path, now, &err));
    assert(now.find("Mode = offline") != std::string::npos);

    // File changed on disk after load: checked save refuses and leaves the disk file alone.
    IniEditorDoc stale;
    assert(stale.LoadFromFile(path, &err));
    assert(WriteIniFileAtomic(path, "[Network]\r\nMode = force_lan\r\n", &err));
    IniEditorDoc merged2;
    assert(stale.BuildImport("[Network]\nMode = auto\n", merged2, report, &err));
    err.clear();
    assert(!merged2.SaveToFileAtomicChecked(path, backup, &err));
    assert(err.find("changed on disk") != std::string::npos);
    assert(ReadIniFileCapped(path, now, &err));
    assert(now.find("force_lan") != std::string::npos);
    DeleteFileW(path.c_str());
    DeleteFileW(backup.c_str());
}

} // namespace

int main() {
    TestRoundTripAndCommentsAndAliases();
    TestLfPreservationAndOversizeAndMalformed();
    TestAtomicSaveAndReload();
    TestExportCompleteAndImportRoundTrip();
    TestImportDefaultsPreservedAndNormalisation();
    TestImportRejectsInvalid();
    TestImportCheckedSaveBackupAndLostUpdate();
    std::printf("[PASS] test_ini_editor\n");
    return 0;
}
