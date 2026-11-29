// Exchanges an activation code for a licence bound to this PC. The request carries only the code and the device tag.
#pragma once
#include <string>

namespace refix::overlay::blu {

enum class Error { None, BadCode, UnknownCode, TransferLimit, TransferWait, Expired, Revoked, Network, Server };

bool BeginActivation(const std::string& code);   // runs on a worker thread; false while one is already running
bool Activating();
bool PollActivation(Error& out);                 // true once, when the running one finished

} // namespace refix::overlay::blu
