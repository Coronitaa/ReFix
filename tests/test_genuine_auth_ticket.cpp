// Routing rules for genuine Steam auth tickets (issue #78: a backend that
// validates the ticket against Steam rejects the emulated one, so in Mixed
// mode the ticket must come from a helper running as the game itself).
#include "../src/steam_link/auth_ticket_routing.h"

#include <cstdio>

namespace {
int g_fails = 0;
void Check(bool cond, const char* msg) {
    std::printf("[%s] %s\n", cond ? "PASS" : "FAIL", msg);
    if (!cond) ++g_fails;
}
using refix::steamlink::AuthTicketSource;
using refix::steamlink::DecideAuthTicketSource;
}  // namespace

int main() {
    const uint32_t kGame = 3788110;
    Check(DecideAuthTicketSource(kGame, kGame, 0, 0, false, 0, true) == AuthTicketSource::Primary,
          "official bridge serves its own game");
    Check(DecideAuthTicketSource(kGame, 480, kGame, kGame, true, 0, true) == AuthTicketSource::Mask,
          "online mask serves the game in Mixed");
    Check(DecideAuthTicketSource(kGame, 480, 0, 0, false, 0, true) == AuthTicketSource::ClaimMask,
          "Mixed with no mask claims one on demand");
    Check(DecideAuthTicketSource(kGame, 480, kGame, 0, false, 0, true) == AuthTicketSource::ClaimMask,
          "selected mask still starting is awaited");
    Check(DecideAuthTicketSource(kGame, 480, 0, 0, false, kGame, true) == AuthTicketSource::None,
          "mask failure (no license) is cached, no retry wait");
    Check(DecideAuthTicketSource(kGame, 480, kGame, 0, false, kGame, true) == AuthTicketSource::None,
          "failed selected mask falls back at once");
    Check(DecideAuthTicketSource(kGame, 480, 550, 550, true, 0, true) == AuthTicketSource::None,
          "player-selected custom mask is never overridden");
    Check(DecideAuthTicketSource(kGame, 480, 0, 0, false, 0, false) == AuthTicketSource::None,
          "secondary instance never claims the mask");
    Check(DecideAuthTicketSource(480, 480, 0, 0, false, 0, true) == AuthTicketSource::None,
          "Spacewar itself needs no genuine ticket");
    Check(DecideAuthTicketSource(0, 480, 0, 0, false, 0, true) == AuthTicketSource::None,
          "unknown AppID falls back");
    Check(DecideAuthTicketSource(kGame, 550, 0, 0, false, 0, true) == AuthTicketSource::None,
          "custom bridge for another game cannot serve this one");
    Check(DecideAuthTicketSource(kGame, 480, kGame, 550, true, 0, true) == AuthTicketSource::ClaimMask,
          "mask switch in flight waits for the game helper, never the previous one");
    std::printf(g_fails ? "%d FAILURES\n" : "ALL PASS\n", g_fails);
    return g_fails ? 1 : 0;
}
