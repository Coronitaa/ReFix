// Exchanges an activation code for a licence bound to this PC. The request carries only the code and the device tag.
#pragma once
#include <string>

namespace refix::overlay::blu {

enum class Error { None, BadCode, UnknownCode, SlotLost, Expired, Revoked, Network, Server };

bool BeginActivation(const std::string& code);   // runs on a worker thread; false while one is already running
void AutoRefresh();                              // at launch: renews the saved licence online (background, silent)
void Tick();                                     // each frame (cheap): renews again once an hour while the game runs
Error DropReason();                              // why the server removed the licence (Revoked/UnknownCode/Expired), else None
bool Activating();
bool PollActivation(Error& out);                 // true once, when the running one finished

} // namespace refix::overlay::blu
