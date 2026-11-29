// ReFix BLU membership: what is members-only, and the offline check of the licence that unlocks it.
// A licence is "BLU1.<payload>.<signature>" (base64url), signed by the BLU server with ECDSA P-256; the payload is
// "1|<device tag>|<issued>|<expires>" (unix seconds). The device tag is a hash of this PC and the activation code,
// so the server learns nothing about the PC and two codes used on one PC cannot be linked.
// Limit: this code runs on the player's PC (and is open source), so it stops sharing and forging licences, not a
// player who patches or rebuilds the DLL.
#pragma once
#include "overlay_appearance.h"

#include <cstdint>
#include <string>

namespace refix::overlay::blu {

enum class Status { None, Active, Expired, WrongDevice, Invalid, ClockWrong };

constexpr long long kClockSlack = 2 * 24 * 60 * 60;   // a clock this far behind what was already seen is refused

// Canonical "BLU-XXXXX-XXXXX-XXXXX-XXXXX" from what the player typed or pasted ("" if it is not a code).
std::string NormalizeCode(const std::string& typed);
// 64 hex characters: SHA-256 of this PC's identifiers and the code. "" if the PC has no identifier.
std::string DeviceTag(const std::string& code);
// Pure check of a licence. `publicKey` is the 64-byte x||y point; `lastSeen` is the latest time already observed.
Status Verify(const std::string& token, const std::string& deviceTag, const uint8_t* publicKey, long long now,
              long long lastSeen, long long* expires = nullptr);

// ---- The licence of this Windows user (<dir>\blu.lic, shared by every game) -----------------------------------
void Init(const std::wstring& dir);
bool Save(const std::string& code, const std::string& token);   // stores it only if it verifies here
void Remove();
Status State();             // cached; re-checked every minute
bool Active();
long long Expires();        // 0 without a licence
std::string SavedCode();    // "" without a licence

// ---- What the membership unlocks --------------------------------------------------------------------------------
// Free: the Classic style with its own colours (opacity included), the default sound pack and the player's own packs.
bool StyleAllowed(int style, bool member);
bool PackAllowed(const std::string& packId, bool member);
ui::Appearance Gate(ui::Appearance wanted, bool member);          // what is actually drawn; the saved choice is kept
std::string GatePack(const std::string& wanted, bool member);     // what actually sounds

} // namespace refix::overlay::blu
