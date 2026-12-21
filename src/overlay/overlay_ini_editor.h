// Comment-preserving ReFix.ini editor for the in-game overlay.
#pragma once
#include <cstddef>
#include <string>
#include <vector>

namespace refix::overlay::ini_editor {

constexpr size_t kMaxIniBytes = 512 * 1024;
constexpr size_t kEditBufSize = 256;

enum class ControlKind {
    Text,
    BoolToggle,
    EnumCombo,
};

struct FieldSchema {
    ControlKind kind = ControlKind::Text;
    std::vector<std::string> options;
};

struct IniEntry {
    std::string section;
    std::string sectionLower;
    std::string key;
    std::string keyLower;
    std::string value;
    std::string origValue;
    std::string valueLower;
    std::string comment;
    std::string commentLower;
    size_t lineIndex = 0;
    bool hiddenAlias = false; // legacy duplicate (e.g. [Steam] PlayerName when [User] Name exists)
    bool modified = false;
    bool hadSpacesAroundEq = true;
    bool readOnlyTooLong = false;
    ControlKind cachedKind = ControlKind::Text;
    const std::vector<std::string>* cachedOptions = nullptr;
    int cachedComboIndex = -1;
    std::vector<std::string> customComboOpts; // only populated when current value isn't in static table
    char editBuf[kEditBufSize] = {};
};

struct IniImportReport {
    int imported = 0;        // values taken from the imported file
    int defaultsFilled = 0;  // known keys missing from the file, filled with their default
    int preserved = 0;       // game-specific keys of the current ini kept as they were
};

struct IniEditorDoc {
    std::vector<std::string> rawLines;
    std::vector<IniEntry> entries;
    bool useCrlf = true;
    bool hasUtf8Bom = false;
    bool hasTrailingNewline = true;
    bool loaded = false;
    std::string sourceContent;   // exact bytes last read from (or written to) disk, for lost-update checks
    bool hasSourceContent = false;

    void Clear();
    bool LoadFromString(const std::string& content, std::string* outError = nullptr);
    bool LoadFromFile(const std::wstring& path, std::string* outError = nullptr);
    std::string Serialize() const;
    bool SaveToFileAtomic(const std::wstring& path, std::string* outError = nullptr);
    bool HasChanges() const;
    void SetEntryValue(size_t index, const std::string& newVal);
    // Complete effective configuration (current values, unsaved edits included, known keys that are
    // missing filled with their defaults), ready to write to an export file.
    std::string ExportEffective() const;
    // Validates an imported ini (format, known sections/keys, types, enum values and ranges) and builds
    // the merged document: imported values win, missing known keys take their default, game-specific
    // keys of the current ini are preserved. On failure nothing is built and *outError says why.
    bool BuildImport(const std::string& content, IniEditorDoc& out, IniImportReport& report,
                     std::string* outError = nullptr) const;
    // SaveToFileAtomic plus: refuse when the file changed on disk since it was loaded (no lost update),
    // and keep the previous content at backupPath first.
    bool SaveToFileAtomicChecked(const std::wstring& path, const std::wstring& backupPath,
                                 std::string* outError = nullptr);
};

// Capped read and atomic write shared by the editor UI (import/export files) and the tests.
bool ReadIniFileCapped(const std::wstring& path, std::string& out, std::string* outError = nullptr);
bool WriteIniFileAtomic(const std::wstring& path, const std::string& data, std::string* outError = nullptr);

// Pure classification helper reused by both the overlay UI and unit tests.
FieldSchema ClassifyField(const std::string& sectionLower, const std::string& keyLower, const std::string& value);
bool IsCommonSection(const std::string& sectionLower);

#ifndef REFIX_INI_EDITOR_NO_UI
void DrawIniEditorSection(bool* outRequestRestart);
void IniEditor_Unload();
bool IniEditor_IsDirty();
void IniEditor_DiscardChanges();
#endif

} // namespace refix::overlay::ini_editor
