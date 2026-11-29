// BLU licences: a token signed by the server code (blu_fixture.h, throwaway key) must verify only for its PC,
// within its year, untouched; and the members-only gate must keep the free choices.
#include "overlay/blu_license.h"
#include "blu_fixture.h"

#include <windows.h>
#include <cassert>
#include <cstdio>
#include <fstream>
#include <string>

using namespace refix::overlay::blu;

int main() {
    const std::string dev(64, 'a'), token = kToken;
    const long long iat = 1800000000, tokExp = iat + 7 * 86400, memExp = iat + 100 * 86400, day = 86400;
    Info t;
    assert(Verify(token, dev, kTestKey, iat + day, 0, &t) == Status::Active);
    assert(t.issued == iat && t.tokenExp == tokExp && t.memberExp == memExp);
    assert(Verify(token, std::string(64, 'b'), kTestKey, iat + day, 0) == Status::WrongDevice);
    assert(Verify(token, "", kTestKey, iat + day, 0) == Status::WrongDevice);
    assert(Verify(token, dev, kTestKey, tokExp - 1, 0) == Status::Active);                   // offline grace until token_exp
    assert(Verify(token, dev, kTestKey, tokExp, 0, &t) == Status::Expired && t.memberExp == memExp);   // membership left, token over
    assert(Verify(kShortToken, dev, kTestKey, iat + 3 * day, 0) == Status::Expired);
    assert(Verify(token, dev, kTestKey, iat - 30 * day, 0) == Status::ClockWrong);          // clock set back before the activation
    assert(Verify(token, dev, kTestKey, iat + day, iat + 100 * day) == Status::ClockWrong); // behind what was already seen
    assert(Verify(token, dev, kTestKey, iat + 400 * day, 0) == Status::Expired);
    assert(Verify(token, dev, kTestKey, tokExp - day, tokExp + 1) == Status::Expired);       // already seen past the end
    // The old BLU1 format is gone.
    std::string old = token;
    old[3] = '1';
    assert(Verify(old, dev, kTestKey, iat + day, 0) == Status::Invalid);

    // Days left: rounded up, never negative.
    assert(DaysLeft(memExp - 1, memExp) == 1 && DaysLeft(memExp - day, memExp) == 1 && DaysLeft(memExp - day - 1, memExp) == 2);
    assert(DaysLeft(memExp, memExp) == 0 && DaysLeft(memExp + day, memExp) == 0 && DaysLeft(iat, memExp) == 100);
    // Refresh: on the first check of a session, then hourly (and again if the clock went back).
    assert(NeedsRefresh(iat, 0) && !NeedsRefresh(iat + 3599, iat) && NeedsRefresh(iat + 3600, iat) && NeedsRefresh(iat - 5, iat));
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
    for (const char* junk : { "", "BLU2.", "BLU2..", "BLU2.abc", "nonsense", "BLU2.!!.??" })
        assert(Verify(junk, dev, kTestKey, iat, 0) == Status::Invalid);

    assert(NormalizeCode(" blu-abcd efgh-jkmn-pqrs\n") == "BLU-ABCD-EFGH-JKMN-PQRS");
    assert(NormalizeCode("BLU-OOOO-IIII-LLLL-0000") == "BLU-0000-1111-1111-0000");
    assert(NormalizeCode("BLU-ABCD").empty() && NormalizeCode("XYZ-ABCD-EFGH-JKMN-PQRS").empty());
    assert(NormalizeCode("BLU-ABCD-EFGH-JKMN-PQRU").empty() && NormalizeCode("BLU-ABCD-EFGH-JKMN-PQR\"").empty());

    // This PC has a stable tag that differs per code, so two purchases cannot be linked.
    const std::string t1 = DeviceTag("BLU-0000-0000-0000-0000"), t2 = DeviceTag("BLU-0000-0000-0000-0001");
    assert(t1.size() == 64 && t1 == DeviceTag("BLU-0000-0000-0000-0000") && t1 != t2);

    // Manual activation sends no refresh flag; the automatic renewal does.
    assert(ActivationBody("BLU-0000-0000-0000-0000", "ab", false) == "{\"code\":\"BLU-0000-0000-0000-0000\",\"device\":\"ab\"}");
    assert(ActivationBody("BLU-0000-0000-0000-0000", "ab", true) == "{\"code\":\"BLU-0000-0000-0000-0000\",\"device\":\"ab\",\"refresh\":true}");

    // slot_lost on a renewal: the stored licence stays (code and token untouched) and only gets the flag.
    {
        const std::wstring dir = L"test_blu_tmp";
        CreateDirectoryW(dir.c_str(), nullptr);
        {
            std::ofstream lic(dir + L"\\blu.lic", std::ios::binary | std::ios::trunc);
            lic << "BLU-0000-0000-0000-0000\n" << token << "\n5\n2\n";
        }
        Init(dir);
        assert(!SlotLost() && SlotsUsed() == 2);
        MarkSlotLost();
        assert(SlotLost() && SlotsUsed() == 2);   // the saved licence is kept, only flagged
        Remove();
        RemoveDirectoryW(dir.c_str());
    }
    // Without a stored licence nothing is unlocked.
    assert(!Active() && State() == Status::None);   // the temp dir above is gone

    refix::overlay::ui::Appearance a;
    a.style = 5; a.primary = 0xFF112233; a.secondary = 0xFF445566; a.backdropOpacity = 33; a.cardOpacity = 77;
    const auto free = Gate(a, false);
    assert(free.style == 0 && free.primary == 0 && free.secondary == 0 && free.backdropOpacity == 33 && free.cardOpacity == 77);
    assert(Gate(a, true).style == 5 && Gate(a, true).primary == a.primary);
    assert(GatePack("trap", false) == "soft" && GatePack("c_0011aabb", false) == "c_0011aabb" && GatePack("soft", false) == "soft");
    assert(GatePack("trap", true) == "trap" && StyleAllowed(0, false) && !StyleAllowed(1, false));
    // Revoked or expired: every members-only style falls back to Classic with Classic's colours, whatever was saved,
    // and the same input gives the same output; the saved value itself is never touched.
    for (int style = 0; style < 40; ++style) {
        auto s = a;
        s.style = style;
        const auto g = Gate(s, false);
        assert(g.style == 0 && g.primary == 0 && g.secondary == 0 && g.animated == s.animated);
        assert(Gate(g, false).style == 0 && s.style == style && s.primary == a.primary);   // idempotent, input kept
        assert(StyleAllowed(style, true) && StyleAllowed(style, false) == (style == 0));
        assert(Gate(s, true).style == style);
    }
    assert(Gate(a, false).primary == 0 && Gate(Gate(a, false), true).style == 0);   // the gated copy is not the saved choice
    for (const char* pack : {"trap", "meme", "neon", "arcade"}) assert(GatePack(pack, false) == "soft" && GatePack(pack, true) == pack);
    assert(GatePack("", false) == "soft" && PackAllowed("c_ab12", false));   // own packs are always free
    std::puts("test_blu: ok");
    return 0;
}
