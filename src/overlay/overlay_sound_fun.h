// The "fun" built-in sound packs (airhorn, boom, hitmarker, rimshot, scratch, trap, coins, cartoon, dial-up, lo-fi,
// cha-ching, reggaeton). Everything is generated from oscillators, noise, envelopes and filters: no recordings.
#pragma once
#include "overlay_sound.h"

#include <cstdint>
#include <string>
#include <vector>

namespace refix::overlay::sound {

// True (and `out` filled; empty = silent cue) when `packId` is one of the fun packs.
bool SynthFunCue(const std::string& packId, Cue cue, std::vector<int16_t>& out);

} // namespace refix::overlay::sound
