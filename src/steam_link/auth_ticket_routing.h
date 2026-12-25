// Which Steam helper can issue a genuine auth ticket for a game AppID.
// A ticket is only valid for the AppID the issuing helper runs as, so the
// Spacewar (480) bridge can never serve a game's own backend auth.
#pragma once
#include <cstdint>

namespace refix::steamlink {

enum class AuthTicketSource {
    None,       // no helper can issue for this AppID; caller falls back to the emulated ticket
    Primary,    // primary helper already runs as the game (official servers)
    Mask,       // companion mask helper already runs as the game
    ClaimMask,  // no mask selected yet: start the mask helper as the game on demand
};

inline AuthTicketSource DecideAuthTicketSource(uint32_t gameAppId, uint32_t bridgeAppId,
                                               uint32_t maskAppId, uint32_t runningMaskAppId, bool maskOnline,
                                               uint32_t maskFailedAppId, bool claimAllowed) {
    if (gameAppId == 0 || gameAppId == 480) return AuthTicketSource::None;
    if (bridgeAppId == gameAppId) return AuthTicketSource::Primary;
    if (bridgeAppId != 480) return AuthTicketSource::None;
    if (maskAppId == gameAppId) {
        // Only the helper actually running as the game may serve it; during a mask
        // switch the online helper can still be the previous selection.
        if (maskOnline && runningMaskAppId == gameAppId) return AuthTicketSource::Mask;
        return maskFailedAppId == gameAppId ? AuthTicketSource::None : AuthTicketSource::ClaimMask;
    }
    if (maskAppId != 0) return AuthTicketSource::None;  // player picked another mask; never override it
    if (maskFailedAppId == gameAppId) return AuthTicketSource::None;
    return claimAllowed ? AuthTicketSource::ClaimMask : AuthTicketSource::None;
}

}  // namespace refix::steamlink
