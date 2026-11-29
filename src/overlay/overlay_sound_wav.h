// Pure helpers (no Windows APIs) for the overlay sound packs: PCM16 volume scaling, WAV read/write, conforming
// any decoded audio to the pack format, and safe pack ids/names. Unit-tested in tests/test_sound_packs.cpp.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace refix::overlay::sound {

constexpr int kRate = 44100;                 // every cue, built-in or custom, is mono PCM16 at this rate
constexpr float kMaxCustomSeconds = 3.0f;    // longer files are cut (with a short fade-out)

struct Pcm {
    std::vector<int16_t> mono;
    int rate = kRate;
};

// Perceptual volume: 0..100 % (clamped) -> linear gain (squared, so the middle of the slider sounds like half).
float VolumeGain(int percent);
// Scales in place, rounding and clamping to int16 (never wraps).
void ScalePcm16(std::vector<int16_t>& pcm, float gain);

std::vector<uint8_t> WriteWav(const std::vector<int16_t>& mono, int rate);
// PCM 8/16/24/32-bit and float32 WAV, any channel count (mixed down to mono). False for anything else.
bool ParseWav(const uint8_t* data, size_t size, Pcm& out);
// Resamples to kRate, cuts to kMaxCustomSeconds (fade-out), peak-normalises to a comfortable level.
// False when the input is empty or silent.
bool Conform(Pcm& pcm);

// Pack ids are generated ("c_" + 8 hex), never derived from the name, so a name can never reach the file system.
std::string MakePackId(uint32_t seed);
// The built-in packs in display order (id, names and one-line description in both languages).
struct BuiltinPack { const char* id; const char* nameEn; const char* nameEs; const char* descEn; const char* descEs; };
const BuiltinPack* BuiltinPacks();
int BuiltinPackCount();
bool IsBuiltinPackId(const std::string& id);
bool IsCustomPackId(const std::string& id);
bool IsValidPackId(const std::string& id);
// Display name: control characters and \ / : * ? " < > | removed, trimmed, at most 24 characters.
std::wstring SanitizePackName(const std::wstring& name);

} // namespace refix::overlay::sound
