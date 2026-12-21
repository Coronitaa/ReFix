// Shared Settings modal widgets implemented in overlay_ui_settings.cpp.
#pragma once
#include <string>
#include <vector>

namespace refix::overlay::settings_ui {

void SectionHeader(const char* title, const char* subtitle);
void SyncSection(const char* glyph, const char* text);
bool SettingRow(const char* id, const char* title, const char* desc, bool* value,
                bool enabled = true, const char* note = nullptr);
bool ComboRow(const char* id, const char* title, const char* desc, const char* currentLabel,
              const std::vector<std::string>& items, int* selectedIndex);

} // namespace refix::overlay::settings_ui
