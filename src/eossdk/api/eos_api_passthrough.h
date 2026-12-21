// ReFix EOS v3 - Dynamic Passthrough Architecture to genuine EOSSDK_original.dll
#pragma once
#include "../core/refix_common.h"
#include "../eos_module.h"

namespace refix {

// Checks whether genuine EOSSDK_original.dll (or equivalent) is present on disk.
bool HasOriginalSdk();

// Initializes passthrough mode: loads genuine SDK, populates g_eosProcs for all exports.
// When officialOnly is true, forwards directly to the genuine SDK with zero Connect/IdToken/
// ExternalAccount/AntiCheatClient interception.
bool InitialisePassthrough(Registrar& reg, bool officialOnly = false);

} // namespace refix
