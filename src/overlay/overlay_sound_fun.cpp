// See overlay_sound_fun.h. A tiny additive toolkit (Note, Noise, drums, bell) mixes into a float buffer; Fin()
// then scales every cue to a loudness matching the Soft pack, caps the peak and fades the edges (no clicks).
#include "overlay_sound_fun.h"
#include "overlay_sound_wav.h"

#include <algorithm>
#include <cmath>

namespace refix::overlay::sound {
namespace {

using Buf = std::vector<float>;
constexpr float kTau = 6.2831853f;
constexpr float kBaseRmsDb = -38.5f;   // loudness of a Select cue, like Soft's

enum class W { Sine, Square, Saw, Tri };

struct Rng {
    uint32_t s;
    float Next() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return (float)(s & 0xFFFFFF) / 8388608.0f - 1.0f; }
};

float Wave(W w, float ph) {
    ph -= std::floor(ph);
    switch (w) {
    case W::Square: return ph < 0.5f ? 0.7f : -0.7f;
    case W::Saw: return (ph * 2 - 1) * 0.8f;
    case W::Tri: return (ph < 0.5f ? ph * 4 - 1 : 3 - ph * 4) * 0.9f;
    default: return std::sin(kTau * ph);
    }
}

struct Note {
    float t, d, f0, f1, g;       // start, length, glide start/end Hz (exponential), linear gain
    W w = W::Sine;
    float dec = 30;              // dB the level falls over the note's length
    float atk = 0.003f;
    float fmR = 0, fmI = 0;      // FM (sine only): modulator ratio and index (index follows the envelope)
    int voices = 1;              // detuned unison stack (max 6)
    float det = 0;               // cents between neighbouring voices
    float vib = 0, vibD = 0;     // vibrato Hz and depth (fraction of the pitch)
};

void Grow(Buf& b, float endSec) {
    const size_t n = (size_t)(endSec * kRate) + 1;
    if (b.size() < n) b.resize(n, 0.0f);
}

void Add(Buf& b, const Note& n) {
    Grow(b, n.t + n.d);
    const size_t first = (size_t)(n.t * kRate), len = (size_t)(n.d * kRate);
    const float k = n.dec / 20.0f * 2.302585f, ratio = n.f1 / n.f0;
    const int vs = std::clamp(n.voices, 1, 6);
    float ph[6] = {}, df[6];
    for (int v = 0; v < vs; ++v) df[v] = std::pow(2.0f, (v - (vs - 1) * 0.5f) * n.det / 1200.0f);
    const float vg = 1.0f / std::sqrt((float)vs);
    for (size_t i = 0; i < len; ++i) {
        const float s = (float)i / kRate, u = s / n.d;
        float f = n.f0 * (ratio == 1.0f ? 1.0f : std::pow(ratio, u));
        if (n.vibD > 0) f *= 1.0f + n.vibD * std::sin(kTau * n.vib * s);
        float env = std::exp(-k * u);
        if (s < n.atk) env *= s / n.atk;
        if (n.d - s < 0.006f) env *= (n.d - s) / 0.006f;
        float acc = 0;
        for (int v = 0; v < vs; ++v) {
            ph[v] += f * df[v] / kRate;
            ph[v] -= std::floor(ph[v]);
            acc += n.fmI > 0 ? std::sin(kTau * ph[v] + n.fmI * env * std::sin(kTau * n.fmR * ph[v])) : Wave(n.w, ph[v]);
        }
        b[first + i] += n.g * env * vg * acc;
    }
}

// Shorthand for the common case: one plain tone.
void Tone(Buf& b, float t, float d, float f0, float f1, float g, W w = W::Sine, float dec = 30) {
    Note n{ t, d, f0, f1, g };
    n.w = w;
    n.dec = dec;
    Add(b, n);
}

// lp/hp: one-pole coefficients (0 = off, 0.05 dark .. 0.9 open); hp subtracts a low-passed copy.
void Noise(Buf& b, float t, float d, float g, float dec, float lp = 0, float hp = 0, uint32_t seed = 7) {
    Grow(b, t + d);
    Rng r{ seed * 2654435761u + 12345u };
    const size_t first = (size_t)(t * kRate), len = (size_t)(d * kRate);
    const float k = dec / 20.0f * 2.302585f;
    float y1 = 0, y2 = 0;
    for (size_t i = 0; i < len; ++i) {
        const float s = (float)i / kRate;
        float x = r.Next();
        if (lp > 0) { y1 += lp * (x - y1); x = y1; }
        if (hp > 0) { y2 += hp * (x - y2); x -= y2; }
        float env = std::exp(-k * s / d);
        if (s < 0.001f) env *= s / 0.001f;
        if (d - s < 0.004f) env *= (d - s) / 0.004f;
        b[first + i] += g * env * x;
    }
}

float Hz(float midi) { return 440.0f * std::pow(2.0f, (midi - 69.0f) / 12.0f); }

void Kick(Buf& b, float t, float g, float f0 = 160, float f1 = 48, float d = 0.2f) {
    Tone(b, t, d, f0, f1, g, W::Sine, 40);
    Noise(b, t, 0.006f, g * 0.25f, 30, 0.5f);
}
void Snare(Buf& b, float t, float g) {
    Noise(b, t, 0.15f, g, 38, 0.7f, 0.05f, 11);
    Tone(b, t, 0.09f, 200, 150, g * 0.7f, W::Sine, 40);
}
void Hat(Buf& b, float t, float g, float d = 0.04f) { Noise(b, t, d, g, 45, 0.9f, 0.3f, 21 + (uint32_t)(t * 1000)); }
void Clap(Buf& b, float t, float g) {
    for (int i = 0; i < 3; ++i) Noise(b, t + 0.011f * i, 0.012f, g, 30, 0.6f, 0.1f, 31 + i);
    Noise(b, t + 0.033f, 0.14f, g, 40, 0.6f, 0.1f, 35);
}
void Bell(Buf& b, float t, float d, float f, float g) {
    Note n{ t, d, f, f, g };
    n.dec = 45;
    n.atk = 0.001f;
    n.fmR = 3.5f;
    n.fmI = 2.4f;
    Add(b, n);
}

int Tr(Cue c) { return c >= Cue::AchievementCommon ? (int)c - (int)Cue::AchievementCommon + 1 : 0; }

float RmsDb(Cue c) {
    switch (c) {
    case Cue::Move: return kBaseRmsDb - 4;
    case Cue::Select: return kBaseRmsDb;
    case Cue::AchievementProgress: return kBaseRmsDb - 2;
    case Cue::Open: case Cue::Close: return kBaseRmsDb + 1;
    case Cue::Notify: case Cue::Denied: return kBaseRmsDb + 2;
    default: return kBaseRmsDb + 2 + 1.2f * Tr(c);
    }
}

void Fade(std::vector<int16_t>& pcm) {
    const size_t n = pcm.size();
    const size_t in = std::min(n / 2, (size_t)(0.006f * kRate)), out = std::min(n / 2, (size_t)(0.012f * kRate));
    for (size_t i = 0; i < in; ++i) { const float r = (float)i / in; pcm[i] = (int16_t)(pcm[i] * r * r * r); }
    for (size_t i = 0; i < out; ++i) { const float r = (float)i / out; pcm[n - 1 - i] = (int16_t)(pcm[n - 1 - i] * r * r * r); }
}

// The same ramps on the float mix, before measuring: the loudness match then sees what is really played.
void FadeF(Buf& b) {
    const size_t n = b.size();
    const size_t in = std::min(n / 2, (size_t)(0.006f * kRate)), out = std::min(n / 2, (size_t)(0.012f * kRate));
    for (size_t i = 0; i < in; ++i) { const float r = (float)i / in; b[i] *= r * r * r; }
    for (size_t i = 0; i < out; ++i) { const float r = (float)i / out; b[n - 1 - i] *= r * r * r; }
}

// Optional lowpass/saturation, loudness match, peak cap, fade in/out, PCM16.
std::vector<int16_t> Fin(Buf& b, Cue cue, float lp = 0, float drive = 0) {
    if (lp > 0) { float y = 0; for (float& x : b) { y += lp * (x - y); x = y; } }
    if (drive > 0) for (float& x : b) x = std::tanh(drive * x) / drive;
    FadeF(b);
    double ss = 0;
    float peak = 0;
    for (float x : b) { ss += (double)x * x; peak = std::max(peak, std::fabs(x)); }
    if (b.empty() || peak < 1e-7f) return {};
    const float rms = (float)std::sqrt(ss / (double)b.size());
    float g = std::pow(10.0f, RmsDb(cue) / 20.0f) / rms;
    const float cap = cue >= Cue::AchievementProgress ? 0.35f : 0.25f;   // about -9 / -12 dBFS
    g = std::max(g, (cue == Cue::Move ? 0.021f : 0.04f) / peak);   // very short ticks have a high crest: keep them audible
    g = std::min(g, cap / peak);
    std::vector<int16_t> pcm(b.size());
    for (size_t i = 0; i < b.size(); ++i) pcm[i] = (int16_t)std::lround(std::clamp(b[i] * g, -1.0f, 1.0f) * 32767.0f);
    return pcm;
}

// ---- Airhorn: detuned saw stack, pitch drops at the end of each blast ----
void Horn(Buf& b, float t, float d, float f, float g, float drop = 0.93f) {
    Note a{ t, d, f, f * drop, g, W::Saw, 10, 0.012f };
    a.voices = 4;
    a.det = 22;
    Add(b, a);
    Note c{ t, d, f * 1.26f, f * 1.26f * drop, g * 0.6f, W::Saw, 10, 0.012f };
    c.voices = 2;
    c.det = 15;
    Add(b, c);
    Tone(b, t, d, f * 0.5f, f * 0.5f * drop, g * 0.5f, W::Square, 10);
}
std::vector<int16_t> Airhorn(Cue c) {
    Buf b;
    switch (c) {
    case Cue::Open: Horn(b, 0, 0.30f, 520, 0.1f); break;
    case Cue::Close: Horn(b, 0, 0.20f, 480, 0.1f, 0.8f); break;
    case Cue::Select: Horn(b, 0, 0.09f, 620, 0.1f, 0.97f); break;
    case Cue::Move: Horn(b, 0, 0.035f, 900, 0.1f, 1.0f); break;
    case Cue::Notify: Horn(b, 0, 0.14f, 560, 0.1f); Horn(b, 0.19f, 0.30f, 560, 0.1f); break;
    case Cue::Denied: Horn(b, 0, 0.35f, 230, 0.1f, 0.75f); break;
    case Cue::AchievementProgress: Horn(b, 0, 0.06f, 780, 0.1f, 1.0f); break;
    default: {
        const int tier = Tr(c), shots = std::min(tier, 3);
        for (int i = 0; i < shots; ++i) Horn(b, 0.17f * i, 0.12f, 500 * (1 + 0.06f * i), 0.1f, 0.98f);   // pu-pu-pu
        const float t = 0.17f * shots;
        Horn(b, t, 0.3f + 0.22f * tier, 560 + 20.0f * tier, 0.1f, 0.88f);
        if (tier >= 4) Horn(b, t, 0.3f + 0.22f * tier, 1120 + 40.0f * tier, 0.05f, 0.88f);
    }
    }
    return Fin(b, c, 0.4f);
}

// ---- Bass boom: sub sine with a pitch drop and a thump on top ----
void Boom(Buf& b, float t, float d, float f, float g) {
    Tone(b, t, d, f, f * 0.36f, g, W::Sine, 42);
    Tone(b, t, d * 0.5f, f * 2.4f, f * 0.9f, g * 0.45f, W::Sine, 40);   // so small speakers hear it
    Noise(b, t, 0.09f, g * 0.5f, 40, 0.08f);
}
std::vector<int16_t> BassBoom(Cue c) {
    Buf b;
    switch (c) {
    case Cue::Open: Boom(b, 0, 0.6f, 90, 0.2f); break;
    case Cue::Close: Boom(b, 0, 0.3f, 100, 0.2f); break;
    case Cue::Select: Boom(b, 0, 0.13f, 120, 0.2f); break;
    case Cue::Move: Boom(b, 0, 0.05f, 170, 0.2f); break;
    case Cue::Notify: Boom(b, 0, 0.2f, 110, 0.2f); Boom(b, 0.22f, 0.3f, 140, 0.2f); break;
    case Cue::Denied: Tone(b, 0, 0.4f, 90, 30, 0.2f, W::Saw, 30); break;
    case Cue::AchievementProgress: Boom(b, 0, 0.08f, 190, 0.15f); break;
    default: {
        const int tier = Tr(c);
        if (tier >= 2) Noise(b, 0, 0.3f, 0.06f, -6, 0.1f);   // short rising rumble before the hit
        const float t = tier >= 2 ? 0.3f : 0;
        Boom(b, t, 0.7f + 0.28f * tier, 95, 0.2f);
        if (tier >= 3) Boom(b, t + 0.35f, 0.6f + 0.1f * tier, 75, 0.14f);
        if (tier >= 4) Tone(b, t + 0.1f, 0.8f, 60, 40, 0.08f, W::Sine, 30);
    }
    }
    return Fin(b, c);
}

// ---- Hitmarker: crisp FPS ticks, combo + level-up for achievements ----
void Tick(Buf& b, float t, float f, float g) {
    Noise(b, t, 0.012f, g * 0.6f, 40, 0.9f, 0.2f, 41);
    Tone(b, t, 0.05f, f, f * 0.8f, g, W::Square, 40);
}
std::vector<int16_t> Hitmarker(Cue c) {
    Buf b;
    switch (c) {
    case Cue::Open: Tick(b, 0, 1500, 0.1f); Tick(b, 0.07f, 2000, 0.1f); break;
    case Cue::Close: Tick(b, 0, 2000, 0.1f); Tick(b, 0.07f, 1500, 0.1f); break;
    case Cue::Select: Tick(b, 0, 1800, 0.1f); break;
    case Cue::Move: Tick(b, 0, 2600, 0.05f); break;
    case Cue::Notify: for (int i = 0; i < 3; ++i) Tick(b, 0.09f * i, 1700, 0.1f); break;
    case Cue::Denied: Tone(b, 0, 0.25f, 150, 130, 0.08f, W::Square, 25); Noise(b, 0, 0.03f, 0.05f, 30, 0.3f); break;
    case Cue::AchievementProgress: Tick(b, 0, 2400, 0.06f); break;
    default: {
        const int tier = Tr(c);
        float t = 0;
        for (int i = 0; i < tier + 2; ++i, t += std::max(0.04f, 0.1f - 0.012f * i)) Tick(b, t, 1500 + 160.0f * i, 0.1f);   // combo
        t += 0.05f;
        const int notes = std::min(3 + tier, 8);   // level up: rising chiptune run
        static const int kDeg[] = { 0, 4, 7 };
        for (int i = 0; i < notes; ++i) {
            const float f = Hz(72.0f + kDeg[i % 3] + 12 * (i / 3));
            Tone(b, t + 0.075f * i, i == notes - 1 ? 0.45f : 0.08f, f, f, 0.07f, W::Square, i == notes - 1 ? 30.0f : 8.0f);
        }
    }
    }
    return Fin(b, c, 0.5f);
}

// ---- Rimshot: ba-dum-tss; denied = sad trombone ----
void Cymbal(Buf& b, float t, float d, float g) { Noise(b, t, d, g, 45, 0.85f, 0.35f, 51); }
void Tom(Buf& b, float t, float f, float g) { Tone(b, t, 0.16f, f, f * 0.7f, g, W::Sine, 38); }
std::vector<int16_t> Rimshot(Cue c) {
    Buf b;
    switch (c) {
    case Cue::Open: Tom(b, 0, 150, 0.2f); Snare(b, 0.11f, 0.2f); break;
    case Cue::Close: Snare(b, 0, 0.2f); Tom(b, 0.1f, 120, 0.2f); break;
    case Cue::Select: Snare(b, 0, 0.2f); break;
    case Cue::Move: Noise(b, 0, 0.012f, 0.1f, 30, 0.5f, 0.2f, 3); break;   // stick tick
    case Cue::Notify: Tom(b, 0, 150, 0.2f); Snare(b, 0.14f, 0.2f); Cymbal(b, 0.3f, 0.5f, 0.12f); break;
    case Cue::Denied: {
        static const float kMidi[] = { 63, 62, 61 };
        Note n{ 0, 0.14f, 0, 0, 0.1f, W::Saw, 6 };
        n.voices = 2;
        n.det = 12;
        for (int i = 0; i < 3; ++i) { n.t = 0.15f * i; n.f0 = n.f1 = Hz(kMidi[i]); Add(b, n); }
        n.t = 0.45f; n.d = 0.42f; n.f0 = Hz(60); n.f1 = Hz(58.5f); n.vib = 6; n.vibD = 0.025f;
        Add(b, n);
        return Fin(b, c, 0.14f);   // dull, like a muted brass bell
    }
    case Cue::AchievementProgress: Noise(b, 0, 0.02f, 0.1f, 30, 0.6f, 0.2f, 4); break;
    default: {
        const int tier = Tr(c);
        float t = 0;
        for (int i = 0; i < tier - 1; ++i, t += 0.1f) Tom(b, t, 220 - 25.0f * i, 0.16f);   // roll
        Tom(b, t, 140, 0.2f);
        Snare(b, t + 0.14f, 0.2f);
        Cymbal(b, t + 0.30f, 0.45f + 0.12f * tier, 0.12f);
    }
    }
    return Fin(b, c);
}

// ---- DJ scratch: pitch-modulated saw + noise ----
// rate0 -> rate1 is the speed of the back-and-forth in Hz; base0 -> base1 the pitch.
void Scratch(Buf& b, float t, float d, float g, float base0, float base1, float rate0, float rate1) {
    Grow(b, t + d);
    Rng r{ 99u + (uint32_t)(t * 777) };
    const size_t first = (size_t)(t * kRate), len = (size_t)(d * kRate);
    float ph = 0, mod = 0, y = 0;
    for (size_t i = 0; i < len; ++i) {
        const float s = (float)i / kRate, u = s / d;
        mod += (rate0 + (rate1 - rate0) * u) / kRate;
        const float sw = std::sin(kTau * mod);
        ph += (base0 + (base1 - base0) * u) * (1.0f + 0.9f * sw) / kRate;
        ph -= std::floor(ph);
        y += 0.35f * (r.Next() - y);
        float env = std::sqrt(std::fabs(sw)) * (1.0f - 0.5f * u);
        if (s < 0.004f) env *= s / 0.004f;
        if (d - s < 0.008f) env *= (d - s) / 0.008f;
        b[first + i] += g * env * (0.48f * (ph * 2 - 1) + 0.9f * y);
    }
}
std::vector<int16_t> DjScratch(Cue c) {
    Buf b;
    switch (c) {
    case Cue::Open: Scratch(b, 0, 0.5f, 0.15f, 600, 1800, 7, 30); break;   // rewind: wiki-wiki-wiki, faster and higher
    case Cue::Close: Scratch(b, 0, 0.35f, 0.15f, 1500, 500, 24, 7); break;
    case Cue::Select: Scratch(b, 0, 0.1f, 0.15f, 900, 1100, 9, 11); break;
    case Cue::Move: Scratch(b, 0, 0.035f, 0.12f, 1400, 1400, 14, 14); break;
    case Cue::Notify: Scratch(b, 0, 0.16f, 0.15f, 800, 1000, 8, 10); Scratch(b, 0.2f, 0.22f, 0.15f, 1000, 1500, 8, 12); break;
    case Cue::Denied: Tone(b, 0, 0.5f, 700, 60, 0.12f, W::Saw, 30); Noise(b, 0, 0.5f, 0.05f, 30, 0.4f); break;   // record stops
    case Cue::AchievementProgress: Scratch(b, 0, 0.06f, 0.12f, 1500, 1700, 12, 14); break;
    default: {
        const int tier = Tr(c);
        float t = 0;
        for (int i = 0; i < tier; ++i, t += 0.26f) Scratch(b, t, 0.22f, 0.15f, 700 + 120.0f * i, 900 + 160.0f * i, 7.0f + i, 11.0f + 2 * i);
        Kick(b, t, 0.25f);
        Tone(b, t, 0.5f + 0.1f * tier, 1568, 1568, 0.05f, W::Sine, 35);
    }
    }
    return Fin(b, c, 0.5f);
}

// ---- Trap 808: sliding 808s and rolling hats; achievements = build-up and drop ----
void Bass808(Buf& b, float t, float d, float f0, float f1, float g) {
    Tone(b, t, d, f0, f1, g, W::Sine, 38);
    Tone(b, t, d, f0 * 2, f1 * 2, g * 0.25f, W::Tri, 38);
}
void HatRoll(Buf& b, float t, int n, float g) {   // gets denser
    float at = t, gap = 0.07f;
    for (int i = 0; i < n; ++i, at += gap, gap = std::max(0.022f, gap * 0.82f)) Hat(b, at, g * (0.6f + 0.4f * i / std::max(1, n - 1)));
}
std::vector<int16_t> Trap(Cue c) {
    Buf b;
    switch (c) {
    case Cue::Open: Bass808(b, 0, 0.45f, 45, 80, 0.2f); HatRoll(b, 0.1f, 5, 0.1f); break;
    case Cue::Close: Bass808(b, 0, 0.35f, 80, 42, 0.2f); Hat(b, 0, 0.1f); break;
    case Cue::Select: Hat(b, 0, 0.12f); Kick(b, 0, 0.2f, 120, 50, 0.1f); break;
    case Cue::Move: Hat(b, 0, 0.1f, 0.02f); break;
    case Cue::Notify: Bass808(b, 0, 0.5f, 70, 70, 0.2f); Clap(b, 0.18f, 0.12f); Hat(b, 0.1f, 0.08f); Hat(b, 0.3f, 0.08f); break;
    case Cue::Denied: Bass808(b, 0, 0.45f, 110, 36, 0.2f); break;
    case Cue::AchievementProgress: Hat(b, 0, 0.1f, 0.02f); Hat(b, 0.045f, 0.1f, 0.02f); break;
    default: {
        const int tier = Tr(c);
        HatRoll(b, 0, 6 + 2 * tier, 0.1f);
        const float drop = 0.28f + 0.1f * tier;
        Bass808(b, drop, 0.9f + 0.15f * tier, 75, 40, 0.22f);
        Clap(b, drop, 0.14f);
        for (int i = 0; i < tier; ++i) Hat(b, drop + 0.15f * (i + 1), 0.08f);
        if (tier >= 4) Bass808(b, drop + 0.45f, 0.5f, 98, 49, 0.15f);
    }
    }
    return Fin(b, c, 0, 1.5f);
}

// ---- Arcade coins: square-wave coins, power-up and 1-up runs ----
void Chip(Buf& b, float t, float d, float f, float g = 0.08f, float dec = 8) { Tone(b, t, d, f, f, g, W::Square, dec); }
void Coin(Buf& b, float t, float g = 0.08f) { Chip(b, t, 0.05f, Hz(83), g, 0); Chip(b, t + 0.05f, 0.24f, Hz(88), g, 30); }
void Run(Buf& b, float t, int n, float step, float root, float g, bool up = true) {   // arpeggio over a major scale
    static const int sc[] = { 0, 4, 7, 12, 16, 19, 24 };
    for (int i = 0; i < n; ++i) {
        const int k = up ? i : n - 1 - i;
        Chip(b, t + step * i, i == n - 1 ? 0.25f : step * 1.1f, Hz(root + sc[k % 7] + 12.0f * (k / 7)), g, i == n - 1 ? 25.0f : 6.0f);
    }
}
std::vector<int16_t> Coins(Cue c) {
    Buf b;
    switch (c) {
    case Cue::Open: Run(b, 0, 4, 0.06f, 72, 0.08f); break;
    case Cue::Close: Run(b, 0, 4, 0.06f, 72, 0.08f, false); break;
    case Cue::Select: Chip(b, 0, 0.04f, Hz(83)); Chip(b, 0.04f, 0.14f, Hz(88), 0.08f, 30); Tone(b, 0.04f, 0.3f, Hz(88), Hz(88), 0.02f, W::Sine, 40); break;
    case Cue::Move: Chip(b, 0, 0.02f, Hz(91), 0.05f); break;
    case Cue::Notify: Coin(b, 0); Coin(b, 0.2f); break;
    case Cue::Denied: Chip(b, 0, 0.09f, 196, 0.08f); Chip(b, 0.09f, 0.18f, 131, 0.08f, 20); break;
    case Cue::AchievementProgress: Tone(b, 0, 0.07f, 1200, 2000, 0.05f, W::Square, 10); break;
    default: {
        const int tier = Tr(c);
        if (tier == 1) Coin(b, 0);
        else if (tier == 2) { Coin(b, 0); Coin(b, 0.17f); }
        else {
            Run(b, 0, 4 + 2 * tier, 0.065f, 67, 0.08f);   // power-up
            if (tier >= 4) Coin(b, 0.065f * (4 + 2 * tier) + 0.05f);
        }
        if (tier >= 5) Tone(b, 0.2f, 1.2f, Hz(91), Hz(91), 0.02f, W::Tri, 30);
    }
    }
    return Fin(b, c, 0.5f);
}

// ---- Cartoon: boing, slide whistle, pop ----
void Boing(Buf& b, float t, float d, float f, float g) {
    Note n{ t, d, f, f * 0.9f, g };
    n.dec = 35;
    n.vib = 24;
    n.vibD = 0.35f;
    n.fmR = 2;
    n.fmI = 1.2f;
    Add(b, n);
}
void Whistle(Buf& b, float t, float d, float f0, float f1, float g) {
    Note n{ t, d, f0, f1, g };
    n.dec = 12;
    n.atk = 0.02f;
    n.vib = 7;
    n.vibD = 0.015f;
    Add(b, n);
    Tone(b, t, d, f0 * 2, f1 * 2, g * 0.2f, W::Sine, 12);
}
void Pop(Buf& b, float t, float f, float g) { Tone(b, t, 0.06f, f, f * 0.35f, g, W::Sine, 40); Noise(b, t, 0.01f, g * 0.4f, 30, 0.3f); }
void Xylo(Buf& b, float t, float f, float g) { Tone(b, t, 0.22f, f, f, g, W::Sine, 40); Tone(b, t, 0.08f, f * 3.9f, f * 3.9f, g * 0.3f, W::Sine, 40); }
std::vector<int16_t> Cartoon(Cue c) {
    Buf b;
    switch (c) {
    case Cue::Open: Whistle(b, 0, 0.4f, 400, 1800, 0.1f); break;
    case Cue::Close: Whistle(b, 0, 0.32f, 1700, 380, 0.1f); break;
    case Cue::Select: Pop(b, 0, 700, 0.15f); break;
    case Cue::Move: Pop(b, 0, 1400, 0.1f); break;
    case Cue::Notify: Boing(b, 0, 0.5f, 260, 0.12f); Xylo(b, 0.35f, Hz(88), 0.1f); break;
    case Cue::Denied: Whistle(b, 0, 0.5f, 700, 140, 0.1f); Pop(b, 0.5f, 120, 0.15f); break;
    case Cue::AchievementProgress: Pop(b, 0, 1800, 0.08f); break;
    default: {
        const int tier = Tr(c);
        if (tier % 2) Boing(b, 0, 0.35f, 300, 0.12f); else Whistle(b, 0, 0.3f, 500, 1500, 0.1f);
        static const int kDeg[] = { 0, 4, 7 };
        const int notes = tier + 3;
        for (int i = 0; i < notes; ++i) Xylo(b, 0.3f + 0.09f * i, Hz(72.0f + kDeg[i % 3] + 12 * (i / 3)), 0.1f);
        if (tier >= 4) Pop(b, 0.3f + 0.09f * notes + 0.1f, 900, 0.15f);
    }
    }
    return Fin(b, c, 0.6f);
}

// ---- Dial-up: hopping modem tones, carrier hiss, busy tone ----
void Hops(Buf& b, float t, int n, float step, float g, uint32_t seed) {
    static const float kFreq[] = { 1200, 2400, 1800, 980, 2100, 1500, 2600, 1650 };
    Rng r{ seed * 2654435761u + 1u };
    for (int i = 0; i < n; ++i) {
        const float f = kFreq[(uint32_t)((r.Next() + 1) * 3.99f) & 7];
        Tone(b, t + step * i, step, f, f, g, W::Square, 3);
    }
}
std::vector<int16_t> Dialup(Cue c) {
    Buf b;
    switch (c) {
    case Cue::Open: Tone(b, 0, 0.1f, 2100, 2100, 0.07f, W::Sine, 3); Hops(b, 0.1f, 10, 0.032f, 0.06f, 3); Noise(b, 0.45f, 0.2f, 0.06f, 20, 0.5f, 0.05f); break;
    case Cue::Close: Tone(b, 0, 0.08f, 1650, 1650, 0.07f, W::Sine, 5); Hops(b, 0.08f, 5, 0.03f, 0.06f, 5); Noise(b, 0.24f, 0.05f, 0.1f, 30, 0.4f); break;
    case Cue::Select: Tone(b, 0, 0.022f, 1300, 1300, 0.08f, W::Square, 3); Tone(b, 0.026f, 0.03f, 2100, 2100, 0.08f, W::Square, 10); Tone(b, 0.026f, 0.3f, 2100, 2100, 0.015f, W::Sine, 40); break;
    case Cue::Move: Tone(b, 0, 0.012f, 2400, 2400, 0.05f, W::Square, 3); break;
    case Cue::Notify: Hops(b, 0, 4, 0.045f, 0.06f, 9); Tone(b, 0.2f, 0.25f, 1650, 1650, 0.06f, W::Sine, 20); break;
    case Cue::Denied:   // busy tone
        for (int i = 0; i < 2; ++i) { Tone(b, 0.2f * i, 0.14f, 480, 480, 0.07f, W::Sine, 5); Tone(b, 0.2f * i, 0.14f, 620, 620, 0.07f, W::Sine, 5); }
        break;
    case Cue::AchievementProgress: Hops(b, 0, 3, 0.02f, 0.05f, 4); break;
    default: {
        const int tier = Tr(c);
        Tone(b, 0, 0.12f, 2100, 2100, 0.07f, W::Sine, 3);
        const int n = 10 + 5 * tier;
        Hops(b, 0.12f, n, 0.03f, 0.06f, 20u + tier);
        const float t = 0.12f + 0.03f * n;
        Noise(b, t, 0.25f, 0.06f, 25, 0.5f, 0.05f);
        Tone(b, t + 0.25f, 0.45f + 0.06f * tier, 1200, 1200, 0.06f, W::Sine, 35);   // connected: clean two-tone ding
        Tone(b, t + 0.25f, 0.45f + 0.06f * tier, 2400, 2400, 0.04f, W::Sine, 35);
    }
    }
    return Fin(b, c, 0.55f);
}

// ---- Lo-fi: dusty electric-piano chords with vinyl crackle ----
void Epiano(Buf& b, float t, float d, float midi, float g) {
    const float f = Hz(midi);
    Note n{ t, d, f, f, g };
    n.dec = 30;
    n.atk = 0.006f;
    n.fmR = 1;
    n.fmI = 1.6f;
    Add(b, n);
    Tone(b, t, d * 0.3f, f * 4, f * 4, g * 0.08f, W::Sine, 40);   // tine
}
void Chord(Buf& b, float t, float d, float root, const int* iv, int n, float g, float strum = 0.025f) {
    for (int i = 0; i < n; ++i) Epiano(b, t + strum * i, d, root + iv[i], g);
}
std::vector<int16_t> Lofi(Cue c) {
    static const int maj7[] = { 0, 4, 7, 11, 14 }, min7[] = { 0, 3, 7, 10, 14 }, min9[] = { 0, 3, 7, 10, 14, 17 };
    Buf b;
    switch (c) {
    case Cue::Open: Chord(b, 0, 0.55f, 60, maj7, 4, 0.08f); break;
    case Cue::Close: Chord(b, 0, 0.4f, 57, min7, 4, 0.08f, 0.02f); break;
    case Cue::Select: Epiano(b, 0, 0.18f, 76, 0.1f); break;
    case Cue::Move: Epiano(b, 0, 0.05f, 88, 0.06f); break;
    case Cue::Notify: Epiano(b, 0, 0.3f, 71, 0.09f); Epiano(b, 0.14f, 0.5f, 76, 0.09f); Epiano(b, 0.14f, 0.5f, 83, 0.05f); break;
    case Cue::Denied: Epiano(b, 0, 0.2f, 55, 0.1f); Epiano(b, 0.14f, 0.3f, 51, 0.1f); break;
    case Cue::AchievementProgress: Epiano(b, 0, 0.1f, 88, 0.06f); break;
    default: {
        const int tier = Tr(c);
        Chord(b, 0, 1.0f + 0.2f * tier, 60, tier >= 4 ? min9 : maj7, tier >= 4 ? 6 : 4, 0.07f, 0.05f);
        for (int i = 0; i < tier; ++i) Epiano(b, 0.25f + 0.11f * i, 0.8f, 72.0f + maj7[i % 5] + 12 * (i / 5), 0.07f);   // runs up the chord
    }
    }
    std::vector<int16_t> out = Fin(b, c, 0.28f);
    if (out.empty()) return out;
    // Vinyl crackle goes on after the loudness match, so it is always a whisper under the notes.
    Rng r{ 77 };
    for (int16_t& s : out) {
        const float v = r.Next();
        if (std::fabs(v) > 0.9985f) s = (int16_t)std::clamp((int)s + (int)(v * 700), -32000, 32000);
    }
    Fade(out);
    return out;
}

// ---- Cha-ching: cash register drawer, bell and coin clinks ----
void Clink(Buf& b, float t, float f, float g) {
    Note n{ t, 0.12f, f, f, g };
    n.dec = 45;
    n.atk = 0.001f;
    n.fmR = 2.76f;
    n.fmI = 1.5f;
    Add(b, n);
}
void Ka(Buf& b, float t, float g) { Noise(b, t, 0.02f, g, 35, 0.6f, 0.1f, 61); Tone(b, t, 0.1f, 220, 90, g * 0.8f, W::Sine, 40); }
std::vector<int16_t> Chaching(Cue c) {
    Buf b;
    switch (c) {
    case Cue::Open: Ka(b, 0, 0.15f); Bell(b, 0.12f, 0.45f, 2637, 0.1f); break;
    case Cue::Close: Ka(b, 0, 0.2f); Noise(b, 0.07f, 0.03f, 0.1f, 30, 0.5f, 0.1f, 62); break;
    case Cue::Select: Clink(b, 0, 3520, 0.12f); break;
    case Cue::Move: Clink(b, 0, 4400, 0.06f); break;
    case Cue::Notify: Bell(b, 0, 0.4f, 2637, 0.1f); Bell(b, 0.2f, 0.6f, 2637, 0.1f); break;
    case Cue::Denied: Ka(b, 0, 0.2f); Tone(b, 0.05f, 0.25f, 150, 100, 0.1f, W::Saw, 30); break;
    case Cue::AchievementProgress: Clink(b, 0, 4000, 0.08f); break;
    default: {
        const int tier = Tr(c);
        Ka(b, 0, 0.15f);
        Bell(b, 0.1f, 0.6f + 0.15f * tier, 2637, 0.1f);
        Bell(b, 0.1f, 0.6f + 0.15f * tier, 3951, 0.05f);
        Rng r{ 13 };
        float t = 0.35f;
        for (int i = 0; i < 4 * tier; ++i, t += 0.045f + 0.02f * (r.Next() + 1)) Clink(b, t, 3000 + 1200 * (r.Next() + 1), 0.07f);   // coins pour out
    }
    }
    return Fin(b, c, 0.7f);
}

// ---- Reggaeton: dembow kick/snare pattern (step = a sixteenth at 100 BPM) ----
constexpr float kStep = 60.0f / 100.0f / 4.0f;
void Dembow(Buf& b, int steps, float g) {
    for (int s = 0; s < steps; ++s) {
        const int m = s % 16;
        if (m % 4 == 0) Kick(b, s * kStep, g, 150, 50, 0.16f);
        if (m == 3 || m == 6 || m == 11 || m == 14) Snare(b, s * kStep, g * 0.8f);
        if (m % 2 == 0) Hat(b, s * kStep, g * 0.3f, 0.03f);
    }
}
void Stab(Buf& b, float t, float d, float g) {
    static const int kIv[] = { 0, 3, 7 };
    for (int iv : kIv) {
        Note n{ t, d, Hz(57.0f + iv), Hz(57.0f + iv), g, W::Saw, 25 };
        n.voices = 2;
        n.det = 10;
        Add(b, n);
    }
}
std::vector<int16_t> Reggaeton(Cue c) {
    Buf b;
    switch (c) {
    case Cue::Open: Dembow(b, 4, 0.2f); break;
    case Cue::Close: Snare(b, 0, 0.2f); Kick(b, kStep * 1.5f, 0.2f, 120, 45, 0.2f); break;
    case Cue::Select: Kick(b, 0, 0.2f, 140, 55, 0.1f); Snare(b, kStep, 0.14f); break;
    case Cue::Move: Hat(b, 0, 0.1f, 0.02f); break;
    case Cue::Notify: Dembow(b, 5, 0.2f); Stab(b, 0, 0.3f, 0.05f); break;
    case Cue::Denied: Kick(b, 0, 0.25f, 100, 35, 0.35f); break;
    case Cue::AchievementProgress: Hat(b, 0, 0.1f, 0.02f); Hat(b, kStep, 0.1f, 0.02f); break;
    default: {
        const int tier = Tr(c), steps = 6 + 2 * tier;
        Dembow(b, steps, 0.2f);
        Stab(b, 0, 0.35f, 0.05f);
        Stab(b, 6 * kStep, 0.3f, 0.05f);
        if (tier >= 3) Stab(b, 11 * kStep, 0.3f, 0.05f);
        if (tier >= 5) Stab(b, 14 * kStep, 0.3f, 0.05f);
    }
    }
    return Fin(b, c, 0.5f);
}

} // namespace

bool SynthFunCue(const std::string& id, Cue cue, std::vector<int16_t>& out) {
    struct Entry { const char* id; std::vector<int16_t> (*fn)(Cue); };
    static const Entry kPacks[] = { { "airhorn", Airhorn }, { "boom", BassBoom }, { "hitmarker", Hitmarker }, { "rimshot", Rimshot },
                                    { "scratch", DjScratch }, { "trap", Trap }, { "coins", Coins }, { "cartoon", Cartoon },
                                    { "dialup", Dialup }, { "lofi", Lofi }, { "chaching", Chaching }, { "reggaeton", Reggaeton } };
    for (const Entry& e : kPacks)
        if (id == e.id) { out = e.fn(cue); return true; }
    return false;
}

} // namespace refix::overlay::sound
