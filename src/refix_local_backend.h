#pragma once
#include "include/refix_services.h"

namespace refix {

// Generic HTTP/1.1 loopback backend, Unity URI / WebRequest rewriter, P2P relay wrapper,
// profile/Steam identity queries, and Steam Rich Presence bridge implementing ILocalBackend.
ILocalBackend& GetLocalBackend();

} // namespace refix
