// See overlay_sound_wav.h.
#include "overlay_sound_wav.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace refix::overlay::sound {
namespace {

constexpr float kNormalizePeak = 0.8f;
constexpr size_t kMaxNameChars = 24;
constexpr float kFadeOutSeconds = 0.02f;

uint32_t Rd32(const uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }
uint16_t Rd16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }
void Put32(std::vector<uint8_t>& v, uint32_t x) { for (int i = 0; i < 4; ++i) v.push_back((uint8_t)(x >> (8 * i))); }
void Put16(std::vector<uint8_t>& v, uint16_t x) { v.push_back((uint8_t)x); v.push_back((uint8_t)(x >> 8)); }
void PutTag(std::vector<uint8_t>& v, const char* t) { v.insert(v.end(), t, t + 4); }

int16_t ToInt16(float s) { return (int16_t)std::lrintf(std::clamp(s, -1.0f, 1.0f) * 32767.0f); }

// One sample of one channel as -1..1; false for an unsupported format.
bool ReadSample(const uint8_t* p, int bits, bool isFloat, float& s) {
    if (isFloat) {
        if (bits != 32) return false;
        std::memcpy(&s, p, 4);
        return true;
    }
    switch (bits) {
    case 8: s = ((int)p[0] - 128) / 128.0f; return true;
    case 16: s = (int16_t)Rd16(p) / 32768.0f; return true;
    case 24: s = (int32_t)(((uint32_t)p[0] << 8) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 24)) / 2147483648.0f; return true;
    case 32: s = (int32_t)Rd32(p) / 2147483648.0f; return true;
    }
    return false;
}

} // namespace

float VolumeGain(int percent) {
    const float v = std::clamp(percent, 0, 100) / 100.0f;
    return v * v;
}

void ScalePcm16(std::vector<int16_t>& pcm, float gain) {
    gain = std::clamp(gain, 0.0f, 16.0f);
    for (int16_t& s : pcm) s = ToInt16((float)s * gain / 32767.0f);
}

std::vector<uint8_t> WriteWav(const std::vector<int16_t>& mono, int rate) {
    const uint32_t bytes = (uint32_t)(mono.size() * 2);
    std::vector<uint8_t> w;
    w.reserve(44 + bytes);
    PutTag(w, "RIFF"); Put32(w, 36 + bytes); PutTag(w, "WAVE");
    PutTag(w, "fmt "); Put32(w, 16); Put16(w, 1); Put16(w, 1); Put32(w, (uint32_t)rate); Put32(w, (uint32_t)rate * 2);
    Put16(w, 2); Put16(w, 16);
    PutTag(w, "data"); Put32(w, bytes);
    for (int16_t s : mono) Put16(w, (uint16_t)s);
    return w;
}

bool ParseWav(const uint8_t* d, size_t size, Pcm& out) {
    if (size < 12 || std::memcmp(d, "RIFF", 4) != 0 || std::memcmp(d + 8, "WAVE", 4) != 0) return false;
    int channels = 0, bits = 0, rate = 0;
    bool isFloat = false, haveFmt = false;
    for (size_t pos = 12; pos + 8 <= size;) {
        const uint32_t len = Rd32(d + pos + 4);
        const uint8_t* body = d + pos + 8;
        const size_t avail = size - (pos + 8);
        if (std::memcmp(d + pos, "fmt ", 4) == 0 && len >= 16 && avail >= 16) {
            const uint16_t tag = Rd16(body);
            channels = Rd16(body + 2); rate = (int)Rd32(body + 4); bits = Rd16(body + 14);
            isFloat = tag == 3;
            if (tag == 0xFFFE && len >= 26 && avail >= 26) isFloat = Rd16(body + 24) == 3;   // WAVE_FORMAT_EXTENSIBLE
            else if (tag != 1 && tag != 3) return false;
            haveFmt = true;
        } else if (std::memcmp(d + pos, "data", 4) == 0 && haveFmt) {
            const size_t n = std::min<size_t>(len, avail);
            const int step = bits / 8;
            if (channels < 1 || channels > 8 || rate < 1000 || rate > 384000 || step < 1 || step > 4) return false;
            const size_t frames = n / ((size_t)step * channels);
            out.rate = rate;
            out.mono.assign(frames, 0);
            for (size_t i = 0; i < frames; ++i) {
                float sum = 0;
                for (int c = 0; c < channels; ++c) {
                    float s = 0;
                    if (!ReadSample(body + (i * channels + c) * step, bits, isFloat, s)) return false;
                    sum += s;
                }
                out.mono[i] = ToInt16(sum / channels);
            }
            return true;
        }
        pos += 8 + (size_t)len + (len & 1);
    }
    return false;
}

bool Conform(Pcm& pcm) {
    if (pcm.mono.empty() || pcm.rate < 1000) return false;
    std::vector<int16_t>& in = pcm.mono;
    if (pcm.rate != kRate) {
        const size_t n = (size_t)((double)in.size() * kRate / pcm.rate);
        std::vector<int16_t> out(n);
        for (size_t i = 0; i < n; ++i) {
            const double src = (double)i * pcm.rate / kRate;
            const size_t a = std::min(in.size() - 1, (size_t)src), b = std::min(in.size() - 1, a + 1);
            const double t = src - (double)a;
            out[i] = (int16_t)std::lrint(in[a] + (in[b] - in[a]) * t);
        }
        in.swap(out);
        pcm.rate = kRate;
    }
    const size_t maxN = (size_t)(kMaxCustomSeconds * kRate);
    if (in.size() > maxN) {
        in.resize(maxN);
        const size_t fade = (size_t)(kFadeOutSeconds * kRate);
        for (size_t i = 0; i < fade; ++i) in[maxN - 1 - i] = (int16_t)(in[maxN - 1 - i] * ((float)i / fade));
    }
    int peak = 0;
    for (int16_t s : in) peak = std::max(peak, std::abs((int)s));
    if (peak < 16) return false;   // silence
    ScalePcm16(in, kNormalizePeak * 32767.0f / peak);
    return true;
}

std::string MakePackId(uint32_t seed) {
    static const char* hex = "0123456789abcdef";
    std::string id = "c_";
    for (int i = 7; i >= 0; --i) id += hex[(seed >> (4 * i)) & 15];
    return id;
}

const BuiltinPack* BuiltinPacks() {
    static const BuiltinPack kPacks[] = {
        { "soft", "Soft", "Suave", "Gentle sine bells. The default.", "Campanillas suaves. El predeterminado." },
        { "click", "Click", "Clic", "Crisp little ticks.", "Clics secos y breves." },
        { "retro", "Retro 8-bit", "Retro 8-bit", "Chiptune arpeggios.", "Arpegios de consola antigua." },
        { "scifi", "Sci-Fi", "Sci-Fi", "Sweeps and blips.", "Barridos y pitidos futuristas." },
        { "minimal", "Minimal", "Mínimo", "Almost silent: only open, close and notices.", "Casi mudo: solo abrir, cerrar y avisos." },
        { "airhorn", "Airhorn", "Bocina", "Party airhorn blasts; rarer achievements get longer blasts.", "Bocinazos de fiesta; los logros raros suenan más largos." },
        { "boom", "Bass Boom", "Boom de bajos", "Deep cinematic sub booms.", "Bombos graves de película." },
        { "hitmarker", "Hitmarker", "Hitmarker", "Shooter hit ticks; achievements end in a level-up.", "Ticks de impacto; los logros acaban con subida de nivel." },
        { "rimshot", "Rimshot", "Redoble cómico", "Ba-dum-tss drums and a sad trombone for errors.", "Batería ba-dum-tss y trombón triste en los errores." },
        { "scratch", "DJ Scratch", "Scratch de DJ", "Vinyl scratches and rewinds.", "Scratches y rebobinados de vinilo." },
        { "trap", "Trap 808", "Trap 808", "808 slides and rolling hi-hats; achievements drop.", "Bajos 808 y hi-hats; los logros hacen el drop." },
        { "coins", "Arcade Coins", "Monedas arcade", "8-bit coins, power-ups and extra-life runs.", "Monedas, power-ups y vidas extra en 8 bits." },
        { "cartoon", "Cartoon", "Dibujos animados", "Boings, slide whistles and pops.", "Boings, silbatos de émbolo y pops." },
        { "dialup", "Dial-up", "Módem retro", "Old modem chirps and data blips.", "Chirridos de módem antiguo y pitidos de datos." },
        { "lofi", "Lo-fi", "Lo-fi", "Dusty electric-piano chords with vinyl crackle.", "Acordes de piano eléctrico con crepitar de vinilo." },
        { "chaching", "Cha-ching", "Caja registradora", "Cash register bells and coin clinks.", "Campanas de caja y monedas tintineando." },
        { "reggaeton", "Reggaeton", "Reguetón", "Dembow beat stingers.", "Golpes de ritmo dembow." },
    };
    return kPacks;
}
int BuiltinPackCount() { return 17; }

bool IsBuiltinPackId(const std::string& id) {
    for (int i = 0; i < BuiltinPackCount(); ++i)
        if (id == BuiltinPacks()[i].id) return true;
    return false;
}

bool IsCustomPackId(const std::string& id) {
    if (id.size() != 10 || id.compare(0, 2, "c_") != 0) return false;
    return std::all_of(id.begin() + 2, id.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

bool IsValidPackId(const std::string& id) { return IsBuiltinPackId(id) || IsCustomPackId(id); }

std::wstring SanitizePackName(const std::wstring& name) {
    std::wstring out;
    for (wchar_t c : name) {
        if (c < 32 || c == 127 || std::wstring(L"\\/:*?\"<>|").find(c) != std::wstring::npos) continue;
        out += c;
    }
    const size_t a = out.find_first_not_of(L' ');
    if (a == std::wstring::npos) return L"";
    out = out.substr(a, out.find_last_not_of(L' ') - a + 1);
    if (out.size() > kMaxNameChars) {
        out.resize(kMaxNameChars);
        const size_t e = out.find_last_not_of(L' ');
        out.resize(e == std::wstring::npos ? 0 : e + 1);
    }
    return out;
}

} // namespace refix::overlay::sound
