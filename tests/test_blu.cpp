// BLU licences: a token signed by the server code (blu_fixture.h, throwaway key) must verify only for its PC,
// within its year, untouched; and the members-only gate must keep the free choices.
#include "overlay/blu_license.h"
#include "blu_fixture.h"

#include <cassert>
#include <cstdio>
#include <string>

using namespace refix::overlay::blu;

int main() {
    const std::string dev(64, 'a'), token = kToken;
    const long long iat = 1800000000, exp = iat + 31536000, day = 86400;
    long long until = 0;
    assert(Verify(token, dev, kTestKey, iat + day, 0, &until) == Status::Active && until == exp);
    assert(Verify(token, std::string(64, 'b'), kTestKey, iat + day, 0) == Status::WrongDevice);
    assert(Verify(token, "", kTestKey, iat + day, 0) == Status::WrongDevice);
    assert(Verify(token, dev, kTestKey, exp, 0) == Status::Expired);
    assert(Verify(token, dev, kTestKey, iat - 30 * day, 0) == Status::ClockWrong);          // clock set back before the purchase
    assert(Verify(token, dev, kTestKey, iat + day, iat + 100 * day) == Status::ClockWrong); // behind what was already seen
    assert(Verify(token, dev, kTestKey, iat + 400 * day, 0) == Status::Expired);
    assert(Verify(token, dev, kTestKey, exp - day, exp + 1) == Status::Expired);            // already seen past the end
    // Any edit breaks the signature.
    for (size_t at : { (size_t)7, token.size() - 5 }) {
        std::string bad = token;
        bad[at] = bad[at] == 'A' ? 'B' : 'A';
        assert(Verify(bad, dev, kTestKey, iat + day, 0) == Status::Invalid);
    }
    uint8_t other[64];
    for (int i = 0; i < 64; ++i) other[i] = kTestKey[i];
    other[3] ^= 1;
    assert(Verify(token, dev, other, iat + day, 0) == Status::Invalid);
    for (const char* junk : { "", "BLU1.", "BLU1..", "BLU1.abc", "nonsense", "BLU1.!!.??" })
        assert(Verify(junk, dev, kTestKey, iat, 0) == Status::Invalid);

    assert(NormalizeCode(" blu-abcde fghjk-mnpqr-stvwx\n") == "BLU-ABCDE-FGHJK-MNPQR-STVWX");
    assert(NormalizeCode("BLU-OOOOO-IIIII-LLLLL-00000") == "BLU-00000-11111-11111-00000");
    assert(NormalizeCode("BLU-ABCDE").empty() && NormalizeCode("XYZ-ABCDE-FGHJK-MNPQR-STVWX").empty());
    assert(NormalizeCode("BLU-ABCDE-FGHJK-MNPQR-STVWU").empty() && NormalizeCode("BLU-ABCDE-FGHJK-MNPQR-STVW\"").empty());

    // This PC has a stable tag that differs per code, so two purchases cannot be linked.
    const std::string t1 = DeviceTag("BLU-00000-00000-00000-00000"), t2 = DeviceTag("BLU-00000-00000-00000-00001");
    assert(t1.size() == 64 && t1 == DeviceTag("BLU-00000-00000-00000-00000") && t1 != t2);

    // Without a stored licence nothing is unlocked.
    assert(!Active() && State() == Status::None);

    refix::overlay::ui::Appearance a;
    a.style = 5; a.primary = 0xFF112233; a.secondary = 0xFF445566; a.backdropOpacity = 33; a.cardOpacity = 77;
    const auto free = Gate(a, false);
    assert(free.style == 0 && free.primary == 0 && free.secondary == 0 && free.backdropOpacity == 33 && free.cardOpacity == 77);
    assert(Gate(a, true).style == 5 && Gate(a, true).primary == a.primary);
    assert(GatePack("trap", false) == "soft" && GatePack("c_0011aabb", false) == "c_0011aabb" && GatePack("soft", false) == "soft");
    assert(GatePack("trap", true) == "trap" && StyleAllowed(0, false) && !StyleAllowed(1, false));
    std::puts("test_blu: ok");
    return 0;
}
