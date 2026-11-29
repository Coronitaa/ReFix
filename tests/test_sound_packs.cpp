// Sound pack tests (pure parts): volume scaling, WAV round-trip, conforming, built-in packs, safe ids and names.
#include "overlay/overlay_sound_synth.h"
#include "overlay/overlay_sound_wav.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>

using namespace refix::overlay::sound;

static void TestVolume() {
    assert(VolumeGain(100) == 1.0f && VolumeGain(0) == 0.0f);
    assert(VolumeGain(-5) == 0.0f && VolumeGain(500) == 1.0f);   // clamped
    assert(std::fabs(VolumeGain(50) - 0.25f) < 1e-6f);
    std::vector<int16_t> p = { 32767, -32768, 1000, -1000, 0 };
    ScalePcm16(p, 0.5f);
    assert(p[0] == 16384 || p[0] == 16383);
    assert(p[2] == 500 && p[3] == -500 && p[4] == 0);
    p = { 32767, -32768, 20000 };
    ScalePcm16(p, 16.0f);   // would overflow: must clamp, not wrap
    assert(p[0] == 32767 && p[1] == -32767 && p[2] == 32767);
    ScalePcm16(p, 0.0f);
    assert(p[0] == 0 && p[1] == 0);
}

static void TestWav() {
    std::vector<int16_t> pcm;
    for (int i = 0; i < 1000; ++i) pcm.push_back((int16_t)(i * 30 - 15000));
    const std::vector<uint8_t> wav = WriteWav(pcm, kRate);
    assert(wav.size() == 44 + pcm.size() * 2);
    Pcm out;
    assert(ParseWav(wav.data(), wav.size(), out));
    assert(out.rate == kRate && out.mono == pcm);
    assert(!ParseWav(wav.data(), 20, out));                 // truncated header
    std::vector<uint8_t> junk(100, 7);
    assert(!ParseWav(junk.data(), junk.size(), out));
    std::vector<uint8_t> cut(wav.begin(), wav.begin() + 44 + 100);   // data chunk longer than the file: read what is there
    assert(ParseWav(cut.data(), cut.size(), out) && out.mono.size() == 50);
}

static void TestConform() {
    Pcm p;
    p.rate = 22050;
    for (int i = 0; i < 22050 * 5; ++i) p.mono.push_back((int16_t)(std::sin(i * 0.05) * 3000));
    assert(Conform(p));
    assert(p.rate == kRate && p.mono.size() == (size_t)(kMaxCustomSeconds * kRate));   // cut to 3 s
    int peak = 0;
    for (int16_t s : p.mono) peak = std::max(peak, std::abs((int)s));
    assert(peak > 24000 && peak <= 32767);                  // normalised, no overflow
    assert(std::abs((int)p.mono.back()) < 100);             // faded out
    Pcm silent;
    silent.mono.assign(1000, 0);
    assert(!Conform(silent));
    Pcm empty;
    assert(!Conform(empty));
}

static const char* kCueNames[kCueCount] = { "Open", "Close", "Select", "Move", "Notify", "Denied", "AchProgress",
                                            "AchCommon", "AchUncommon", "AchRare", "AchVeryRare", "AchUltraRare" };

// Longest a cue may last, in ms.
static int MaxMs(Cue c) {
    switch (c) {
    case Cue::Open: case Cue::Close: return 700;
    case Cue::Select: case Cue::Move: case Cue::AchievementProgress: return 400;
    case Cue::Notify: case Cue::Denied: return 900;
    default: return 2500;
    }
}

struct Stats { double peakDb, rmsDb; int ms; int peak; };

static Stats Measure(const std::vector<int16_t>& pcm) {
    double ss = 0;
    int peak = 0;
    for (int16_t s : pcm) { ss += (double)s * s; peak = std::max(peak, std::abs((int)s)); }
    Stats st{};
    st.peak = peak;
    st.peakDb = peak ? 20 * std::log10(peak / 32768.0) : -999;
    st.rmsDb = ss > 0 ? 20 * std::log10(std::sqrt(ss / pcm.size()) / 32768.0) : -999;
    st.ms = (int)((long long)pcm.size() * 1000 / kRate);
    return st;
}

static void WriteFile(const std::string& path, const std::vector<uint8_t>& bytes) {
    std::FILE* f = nullptr;
    const errno_t err = fopen_s(&f, path.c_str(), "wb");
    assert(err == 0 && f);
    (void)err;
    std::fwrite(bytes.data(), 1, bytes.size(), f);
    std::fclose(f);
}

// Renders every cue of every built-in pack, checks it objectively and (with exportDir) dumps WAVs + prints a table.
static void TestBuiltinPacks(const char* exportDir) {
    const int count = BuiltinPackCount();
    assert(count >= 17);
    const Stats softSelect = Measure(SynthCue("soft", Cue::Select));
    double minPeak = 0, maxPeak = -999, minRms = 0, maxRms = -999;
    int failures = 0;
    if (exportDir) std::printf("%-10s %-13s %6s %8s %8s\n", "pack", "cue", "ms", "peak", "rms");
    for (int p = 0; p < count; ++p) {
        const std::string id = BuiltinPacks()[p].id;
        assert(IsBuiltinPackId(id) && BuiltinPacks()[p].nameEn[0] && BuiltinPacks()[p].nameEs[0] && BuiltinPacks()[p].descEn[0]);
        for (int c = 0; c < kCueCount; ++c) {
            const Cue cue = (Cue)c;
            const std::vector<int16_t> pcm = SynthCue(id, cue);
            const bool silentByDesign = id == "minimal" && (cue == Cue::Select || cue == Cue::Move || cue == Cue::Denied);
            auto fail = [&](const char* why) { std::printf("FAIL %s/%s: %s\n", id.c_str(), kCueNames[c], why); ++failures; };
            if (pcm.empty() != silentByDesign) { fail("silence mismatch"); continue; }
            if (pcm.empty()) continue;
            const Stats st = Measure(pcm);
            if (exportDir) {
                std::printf("%-10s %-13s %6d %8.1f %8.1f\n", id.c_str(), kCueNames[c], st.ms, st.peakDb, st.rmsDb);
                WriteFile(std::string(exportDir) + "\\" + id + "_" + kCueNames[c] + ".wav", WriteWav(pcm, kRate));
            }
            minPeak = std::min(minPeak, st.peakDb); maxPeak = std::max(maxPeak, st.peakDb);
            minRms = std::min(minRms, st.rmsDb); maxRms = std::max(maxRms, st.rmsDb);
            // New packs: > -30 dBFS (Move and AchProgress are meant to be tiny: -36). The five original packs were never this loud: -45.
            const double floorDb = p < 5 ? -45.0 : (cue == Cue::Move || cue == Cue::AchievementProgress) ? -36.0 : -30.0;
            if (st.peakDb <= floorDb) fail("too quiet");
            if (st.peak >= 32767 || st.peakDb > -0.5) fail("clipping");
            if (st.ms > MaxMs(cue) || st.ms < 10) fail("duration out of bounds");
            const size_t edge = (size_t)(kRate * 2 / 1000);   // 2 ms: no click at either end
            for (size_t i = 0; i < edge; ++i)
                if (std::abs((int)pcm[i]) > 328 || std::abs((int)pcm[pcm.size() - 1 - i]) > 328) { fail("click at the start/end"); break; }
            if (cue == Cue::Select && std::fabs(st.rmsDb - softSelect.rmsDb) > 6.0) fail("Select loudness differs from Soft by more than 6 dB");
            const std::vector<uint8_t> wav = WriteWav(pcm, kRate);
            Pcm back;
            if (!(wav.size() == 44 + pcm.size() * 2 && std::memcmp(wav.data(), "RIFF", 4) == 0 && std::memcmp(wav.data() + 8, "WAVEfmt ", 8) == 0 &&
                  ParseWav(wav.data(), wav.size(), back) && back.mono == pcm))
                fail("bad WAV");
        }
    }
    std::printf("built-in packs: %d, cues each: %d, peak %.1f..%.1f dBFS, rms %.1f..%.1f dBFS, soft Select rms %.1f, failures %d\n", count, kCueCount,
                minPeak, maxPeak, minRms, maxRms, softSelect.rmsDb, failures);
    assert(failures == 0);
    assert(SynthCue("nonsense", Cue::Open) == SynthCue("soft", Cue::Open));
    assert(SynthCue("click", Cue::Open) != SynthCue("soft", Cue::Open));
    assert(SynthCue("airhorn", Cue::Open) != SynthCue("boom", Cue::Open));
    // Achievements grow with rarity: the ultra rare chime is never shorter than the common one.
    for (int p = 5; p < count; ++p) {
        const std::string id = BuiltinPacks()[p].id;
        assert(SynthCue(id, Cue::AchievementUltraRare).size() >= SynthCue(id, Cue::AchievementCommon).size());
    }
    assert(GroupOf(Cue::Denied) == CueGroup::Notify && GroupOf(Cue::AchievementUltraRare) == CueGroup::Achievement);
}

static void TestIdsAndNames() {
    assert(MakePackId(0xABCDEF01u) == "c_abcdef01");
    assert(IsValidPackId("soft") && IsValidPackId("c_00ff12ab") && IsCustomPackId(MakePackId(12345)));
    const char* bad[] = { "", "..", "../x", "c_..\\x\\y", "c_ABCDEF01", "c_abcdef0", "c_abcdef012", "C:\\x", "soft/", "c_abcdefg1" };
    for (const char* b : bad) assert(!IsValidPackId(b));
    assert(SanitizePackName(L"  My: pack/..\\x*?  ") == L"My pack..x");
    assert(SanitizePackName(L"a\tb\x01") == L"ab");
    assert(SanitizePackName(L"   ").empty());
    assert(SanitizePackName(L"|||").empty());
    assert(SanitizePackName(std::wstring(100, L'x')).size() == 24);
    assert(SanitizePackName(L"Mi paquete \u00F1").size() == 12);   // Unicode kept
}

int main(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    TestVolume();
    TestWav();
    TestConform();
    TestBuiltinPacks(argc > 2 && std::strcmp(argv[1], "--export") == 0 ? argv[2] : nullptr);   // --export <folder>: also dump WAVs and print the table
    TestIdsAndNames();
    std::puts("test_sound_packs: all passed");
    return 0;
}
