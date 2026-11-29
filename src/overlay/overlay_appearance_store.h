// Reads and writes the [Appearance] section of an ini file (profiles.ini in the game, a temp file in the tests).
#pragma once
#include "overlay_appearance.h"
#include <string>

namespace refix::overlay::ui {

// Missing or malformed keys give the defaults. Files from before the two opacity sliders only have "Opacity": it
// seeds both BackdropOpacity and CardOpacity while the new keys are absent. The result is sanitized.
Appearance LoadAppearance(const std::wstring& ini);
void SaveAppearance(const std::wstring& ini, const Appearance& a);

} // namespace refix::overlay::ui
