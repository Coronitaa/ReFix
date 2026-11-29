// Colour pairs offered by the Style Lab (and later the settings): primary + secondary, shown as two dots or,
// when `gradient`, as one gradient chip. To add presets edit only the array in overlay_color_presets.cpp.
#pragma once
#include "overlay_appearance.h"

namespace refix::overlay::ui {

struct ColorPreset {
    const char* id;       // stable, unique: votes are stored under it
    const char* nameEn;
    const char* nameEs;
    uint32_t primary, secondary;   // 0xAABBGGRR, opaque
    bool gradient;
};

extern const ColorPreset kColorPresets[];
extern const int kColorPresetCount;

} // namespace refix::overlay::ui
