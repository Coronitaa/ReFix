// The pieces of the Sound section of the settings screen that go beyond a switch: volume, the sound pack tiles and
// the editor of a custom pack. Drawn between the section's SyncSection headers (overlay_ui_settings.cpp).
// Each returns true when `v` changed (the caller saves it).
#pragma once
#include "overlay_settings.h"

namespace refix::overlay {

bool DrawSoundVolume(settings::Values& v);
bool DrawSoundPacks(settings::Values& v);
bool DrawSoundPackEditor(settings::Values& v);   // nothing unless a custom pack is selected

} // namespace refix::overlay
