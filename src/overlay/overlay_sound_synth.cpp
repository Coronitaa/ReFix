// See overlay_sound_synth.h. Every cue is a few Tones mixed together; the packs differ in wave shape, envelope
// and the notes they play. All stay quiet (mostly under -20 dBFS) so they sit under the game's own audio.
#include "overlay_sound_synth.h"
#include "overlay_sound_wav.h"
#include "overlay_sound_fun.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace refix::overlay::sound {
namespace {

constexpr float kPi = 3.14159265f;
constexpr float kAttack = 0.004f;    // seconds
constexpr float kRelease = 0.003f;   // fade to silence at the end, no click

enum class Wave { Sine, Square, Saw, Noise };

struct Tone {
    float startSec;
    float durSec;
    float freq;
    float freqEnd;   // glide target (same as freq for none)
    float gain;      // linear, 0.1 ~ -20 dBFS
    Wave wave = Wave::Sine;
    float decayDb = 50;   // fall over the tone's length; ~0 holds the level (chiptune)
};
using Tones = std::vector<Tone>;

float Oscillate(Wave w, float phase) {
    switch (w) {
    case Wave::Square: return std::sin(phase) >= 0 ? 0.6f : -0.6f;
    case Wave::Saw: return 0.9f * (std::fmod(phase / (2 * kPi), 1.0f) * 2 - 1);
    case Wave::Noise: return std::sin(phase * 12.9898f) * 43758.5453f - std::floor(std::sin(phase * 12.9898f) * 43758.5453f) - 0.5f;
    default: break;
    }
    // A little second harmonic makes the sine sound less like a test tone.
    return std::sin(phase) + 0.12f * std::sin(2 * phase);
}

// lowpass 0 = off; else a one-pole filter (0.05 dark .. 0.9 almost open) softens harsh waves.
std::vector<int16_t> Render(const Tones& tones, float lowpass = 0) {
    float total = 0;
    for (const Tone& t : tones) total = std::max(total, t.startSec + t.durSec);
    std::vector<float> mix((size_t)(total * kRate) + 1, 0.0f);
    for (const Tone& t : tones) {
        const size_t first = (size_t)(t.startSec * kRate);
        const size_t n = (size_t)(t.durSec * kRate);
        const float decay = std::log(std::pow(10.0f, t.decayDb / 20.0f)) / t.durSec;
        float phase = 0;
        for (size_t i = 0; i < n && first + i < mix.size(); ++i) {
            const float s = (float)i / kRate;
            const float f = t.freq + (t.freqEnd - t.freq) * (s / t.durSec);
            phase += 2 * kPi * f / kRate;
            float env = std::exp(-decay * s);
            if (s < kAttack) env *= s / kAttack;
            if (t.durSec - s < kRelease) env *= (t.durSec - s) / kRelease;
            mix[first + i] += t.gain * env * Oscillate(t.wave, phase);
        }
    }
    if (lowpass > 0) {
        float y = 0;
        for (float& x : mix) { y += lowpass * (x - y); x = y; }
    }
    std::vector<int16_t> pcm(mix.size());
    for (size_t i = 0; i < mix.size(); ++i) pcm[i] = (int16_t)(std::clamp(mix[i], -1.0f, 1.0f) * 32767.0f);
    return pcm;
}

// How many notes an achievement chime gets: grows with the rarity.
int Tier(Cue c) { return c >= Cue::AchievementCommon ? (int)c - (int)Cue::AchievementCommon + 2 : 1; }

// ---- Soft: sine bells, gentle (the default) ----
std::vector<int16_t> Soft(Cue cue) {
    switch (cue) {
    case Cue::Open: return Render({ { 0.00f, 0.16f, 660, 660, 0.10f }, { 0.06f, 0.22f, 990, 990, 0.08f } });
    case Cue::Close: return Render({ { 0.00f, 0.12f, 880, 880, 0.08f }, { 0.05f, 0.16f, 587, 587, 0.07f } });
    case Cue::Select: return Render({ { 0.00f, 0.05f, 1046, 880, 0.06f } });
    case Cue::Move: return Render({ { 0.00f, 0.025f, 1568, 1568, 0.025f } });
    case Cue::Notify: return Render({ { 0.00f, 0.35f, 784, 784, 0.09f }, { 0.09f, 0.45f, 1175, 1175, 0.07f } });
    case Cue::Denied: return Render({ { 0.00f, 0.14f, 330, 294, 0.08f } });
    // Achievements: notes of one major chord (C E G), soft attack, long bell-like tails; each tier adds a note.
    case Cue::AchievementProgress: return Render({ { 0.00f, 0.14f, 1318, 1318, 0.035f }, { 0.05f, 0.16f, 1976, 1976, 0.02f } });
    case Cue::AchievementCommon: return Render({ { 0.00f, 0.38f, 784, 784, 0.055f }, { 0.09f, 0.50f, 1046, 1046, 0.05f } });
    case Cue::AchievementUncommon: return Render({ { 0.00f, 0.38f, 784, 784, 0.05f }, { 0.08f, 0.45f, 1046, 1046, 0.05f },
                                                   { 0.16f, 0.60f, 1318, 1318, 0.045f } });
    case Cue::AchievementRare: return Render({ { 0.00f, 0.40f, 659, 659, 0.05f }, { 0.08f, 0.45f, 784, 784, 0.05f },
                                               { 0.16f, 0.50f, 1046, 1046, 0.045f }, { 0.24f, 0.75f, 1318, 1318, 0.045f } });
    case Cue::AchievementVeryRare: return Render({ { 0.00f, 0.45f, 523, 523, 0.05f }, { 0.08f, 0.50f, 659, 659, 0.045f },
                                                   { 0.16f, 0.55f, 784, 784, 0.045f }, { 0.24f, 0.60f, 1046, 1046, 0.045f },
                                                   { 0.34f, 0.90f, 1568, 1568, 0.035f } });
    case Cue::AchievementUltraRare: return Render({ { 0.00f, 0.50f, 523, 523, 0.05f }, { 0.07f, 0.55f, 659, 659, 0.045f },
                                                    { 0.14f, 0.60f, 784, 784, 0.045f }, { 0.21f, 0.65f, 1046, 1046, 0.045f },
                                                    { 0.30f, 0.80f, 1318, 1318, 0.04f }, { 0.40f, 1.10f, 2093, 2093, 0.025f },
                                                    { 0.40f, 1.10f, 1568, 1568, 0.03f } });
    }
    return {};
}

// ---- Click: crisp noise ticks over a short high sine ----
Tones Tick(float at, float pitch, float gain) {
    return { { at, 0.018f, pitch, pitch, gain * 0.9f, Wave::Noise, 60 }, { at, 0.030f, pitch, pitch * 0.8f, gain, Wave::Sine, 55 } };
}
Tones Join(Tones a, const Tones& b) { a.insert(a.end(), b.begin(), b.end()); return a; }

std::vector<int16_t> Click(Cue cue) {
    switch (cue) {
    case Cue::Open: return Render(Join(Tick(0.00f, 1800, 0.08f), Tick(0.055f, 2400, 0.08f)));
    case Cue::Close: return Render(Join(Tick(0.00f, 2400, 0.08f), Tick(0.055f, 1800, 0.08f)));
    case Cue::Select: return Render(Tick(0, 2200, 0.09f));
    case Cue::Move: return Render(Tick(0, 3000, 0.03f));
    case Cue::Notify: return Render(Join(Tick(0.00f, 2600, 0.08f), Tick(0.09f, 3100, 0.08f)));
    case Cue::Denied: return Render(Join(Tick(0.00f, 900, 0.09f), Tick(0.07f, 750, 0.09f)));
    case Cue::AchievementProgress: return Render(Tick(0, 2800, 0.04f));
    default: break;
    }
    Tones t;
    for (int i = 0; i < Tier(cue) + 1; ++i) t = Join(t, Tick(0.065f * i, 2000.0f + 280.0f * i, 0.07f));
    return Render(t);
}

// ---- Retro 8-bit: square-wave arpeggios, held notes ----
Tone Chip(float at, float dur, float freq, float gain = 0.03f) { return { at, dur, freq, freq, gain, Wave::Square, 6 }; }

std::vector<int16_t> Retro(Cue cue) {
    static const float scale[] = { 523, 659, 784, 1046, 1318, 1568, 2093 };   // C major
    switch (cue) {
    case Cue::Open: return Render({ Chip(0, 0.06f, 523), Chip(0.06f, 0.06f, 659), Chip(0.12f, 0.10f, 784) });
    case Cue::Close: return Render({ Chip(0, 0.06f, 784), Chip(0.06f, 0.06f, 659), Chip(0.12f, 0.10f, 523) });
    case Cue::Select: return Render({ Chip(0, 0.03f, 988), Chip(0.03f, 0.05f, 1318) });
    case Cue::Move: return Render({ Chip(0, 0.02f, 1568, 0.025f) });
    case Cue::Notify: return Render({ Chip(0, 0.07f, 880), Chip(0.08f, 0.07f, 1175), Chip(0.16f, 0.07f, 880), Chip(0.24f, 0.12f, 1175) });
    case Cue::Denied: return Render({ Chip(0, 0.10f, 196), Chip(0.10f, 0.14f, 147) });
    case Cue::AchievementProgress: return Render({ Chip(0, 0.05f, 1318, 0.03f) });
    default: break;
    }
    Tones t;
    const int notes = std::min(Tier(cue) + 2, 7);
    for (int i = 0; i < notes; ++i) t.push_back(Chip(0.07f * i, i == notes - 1 ? 0.25f : 0.07f, scale[i]));
    return Render(t);
}

// ---- Sci-Fi: sweeps and blips, softened by a low-pass ----
Tone Sweep(float at, float dur, float from, float to, float gain = 0.07f) { return { at, dur, from, to, gain, Wave::Saw, 40 }; }

std::vector<int16_t> SciFi(Cue cue) {
    constexpr float kLp = 0.22f;
    switch (cue) {
    case Cue::Open: return Render({ Sweep(0, 0.26f, 300, 1200), { 0.0f, 0.26f, 600, 2400, 0.03f } }, kLp);
    case Cue::Close: return Render({ Sweep(0, 0.22f, 1200, 300), { 0.0f, 0.22f, 2400, 600, 0.03f } }, kLp);
    case Cue::Select: return Render({ { 0, 0.06f, 1800, 2400, 0.06f, Wave::Sine, 40 } });
    case Cue::Move: return Render({ { 0, 0.02f, 2600, 2600, 0.025f, Wave::Sine, 40 } });
    case Cue::Notify: return Render({ Sweep(0, 0.15f, 900, 1400), Sweep(0.18f, 0.2f, 1400, 900) }, kLp);
    case Cue::Denied: return Render({ Sweep(0, 0.2f, 400, 150, 0.08f) }, kLp);
    case Cue::AchievementProgress: return Render({ { 0, 0.08f, 1600, 2000, 0.03f, Wave::Sine, 40 } });
    default: break;
    }
    Tones t;
    for (int i = 0; i < Tier(cue); ++i) t.push_back(Sweep(0.08f * i, 0.30f, 500.0f + 220.0f * i, 1100.0f + 400.0f * i, 0.05f));
    t.push_back({ 0.08f * Tier(cue), 0.5f, 2400, 3200, 0.02f, Wave::Sine, 45 });
    return Render(t, kLp);
}

// ---- Minimal: very quiet single ticks, only for open, close, notices and achievements ----
std::vector<int16_t> Minimal(Cue cue) {
    switch (cue) {
    case Cue::Open: return Render({ { 0, 0.045f, 1000, 1000, 0.03f } });
    case Cue::Close: return Render({ { 0, 0.045f, 800, 800, 0.03f } });
    case Cue::Notify: return Render({ { 0, 0.07f, 1200, 1200, 0.04f } });
    case Cue::Select: case Cue::Move: case Cue::Denied: return {};
    default: return Render({ { 0, 0.06f, 1100, 1100, 0.035f } });
    }
}

// A cubic ramp over the first 6 ms and the last 12 ms: no click whatever the first/last sample was.
void FadeEdges(std::vector<int16_t>& pcm) {
    const size_t n = pcm.size();
    const size_t in = std::min(n / 2, (size_t)(0.006f * kRate)), out = std::min(n / 2, (size_t)(0.012f * kRate));
    for (size_t i = 0; i < in; ++i) { const float r = (float)i / in; pcm[i] = (int16_t)(pcm[i] * r * r * r); }
    for (size_t i = 0; i < out; ++i) { const float r = (float)i / out; pcm[n - 1 - i] = (int16_t)(pcm[n - 1 - i] * r * r * r); }
}

} // namespace

std::vector<int16_t> SynthCue(const std::string& packId, Cue cue) {
    std::vector<int16_t> pcm;
    if (SynthFunCue(packId, cue, pcm)) return pcm;   // already shaped
    if (packId == "click") pcm = Click(cue);
    else if (packId == "retro") pcm = Retro(cue);
    else if (packId == "scifi") pcm = SciFi(cue);
    else if (packId == "minimal") pcm = Minimal(cue);
    else pcm = Soft(cue);
    FadeEdges(pcm);
    return pcm;
}

} // namespace refix::overlay::sound

namespace refix::overlay::sound {

CueGroup GroupOf(Cue cue) {
    switch (cue) {
    case Cue::Open: return CueGroup::Open;
    case Cue::Close: return CueGroup::Close;
    case Cue::Select: return CueGroup::Click;
    case Cue::Move: return CueGroup::Move;
    case Cue::Notify: case Cue::Denied: return CueGroup::Notify;
    default: return CueGroup::Achievement;
    }
}

Cue PreviewCue(CueGroup group) {
    switch (group) {
    case CueGroup::Open: return Cue::Open;
    case CueGroup::Close: return Cue::Close;
    case CueGroup::Click: return Cue::Select;
    case CueGroup::Move: return Cue::Move;
    case CueGroup::Notify: return Cue::Notify;
    default: return Cue::AchievementRare;
    }
}

} // namespace refix::overlay::sound
