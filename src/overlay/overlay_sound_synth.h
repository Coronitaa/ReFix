// The built-in sound packs, synthesised in memory (no files). Pure C++, unit-tested.
#pragma once
#include "overlay_sound.h"

#include <cstdint>
#include <string>
#include <vector>

namespace refix::overlay::sound {

// Mono PCM16 at kRate for `cue` in the built-in pack `packId` (unknown id = "soft"). Empty = that pack stays
// silent for the cue ("minimal" only speaks for open, close, notices and achievements).
std::vector<int16_t> SynthCue(const std::string& packId, Cue cue);

} // namespace refix::overlay::sound
