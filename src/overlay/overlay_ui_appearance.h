// The pieces of the Appearance section of the settings screen: style picker, colour swatches with a picker, and the
// opacity slider. Drawn between the section's SyncSection headers (overlay_ui_settings.cpp).
// Each returns true when `v` changed (the caller saves it and re-applies the look).
#pragma once
#include "overlay_settings.h"

namespace refix::overlay {

// Live mock of the overlay with the look under the cursor/focus (or the current one), plus two test buttons.
// Returns 0, 1 (test notification) or 2 (test Shift+Tab welcome hint). Draw it before the pickers it previews.
bool DrawStyleBubbles(settings::Values& v);
bool DrawAppearanceColors(settings::Values& v);
bool DrawOpacitySlider(settings::Values& v);

} // namespace refix::overlay
