// See overlay_sound.h. Played on the overlay's own waveOut stream (not PlaySound, which is one sound per process
// and would cut a game's PlaySound). The device is opened on the first cue. PlaySound/waveOut have no volume,
// so the volume is applied to the samples when a cue is built.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "overlay_sound.h"
#include "overlay_sound_packs.h"
#include "overlay_sound_synth.h"
#include "overlay_sound_wav.h"

#include <windows.h>
#include <mmsystem.h>
#include <mmdeviceapi.h>
#include <audiopolicy.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <mutex>
#include <vector>

namespace refix::overlay::sound {
namespace {

constexpr ULONGLONG kMoveGapMs = 45;

std::mutex g_mu;                      // Play can come from the UI thread and from the settings screen
std::atomic<bool> g_enabled{true};
std::atomic<bool> g_forcedOff{false};
std::string g_pack = "soft";
int g_volume = 100;
std::array<std::vector<int16_t>, kCueCount> g_cache;   // only the active pack, filled cue by cue
std::array<bool, kCueCount> g_built{};
HWAVEOUT g_out = nullptr;
bool g_openFailed = false;
WAVEHDR g_hdr{};
bool g_hdrPrepared = false;
ULONGLONG g_lastMove = 0;

bool EnsureDevice() {
    if (g_out) return true;
    if (g_openFailed) return false;
    WAVEFORMATEX fmt{};
    fmt.wFormatTag = WAVE_FORMAT_PCM;
    fmt.nChannels = 1;
    fmt.nSamplesPerSec = kRate;
    fmt.wBitsPerSample = 16;
    fmt.nBlockAlign = 2;
    fmt.nAvgBytesPerSec = kRate * 2;
    if (waveOutOpen(&g_out, WAVE_MAPPER, &fmt, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) {
        g_out = nullptr;
        g_openFailed = true;   // no audio device: stay silent
        return false;
    }
    return true;
}

// Stops what is playing and frees every built buffer (the stream points into them). Lock held.
void DropBuffers() {
    if (g_out) {
        waveOutReset(g_out);
        if (g_hdrPrepared) waveOutUnprepareHeader(g_out, &g_hdr, sizeof(g_hdr));
        g_hdrPrepared = false;
    }
    for (std::vector<int16_t>& b : g_cache) std::vector<int16_t>().swap(b);
    g_built.fill(false);
}

std::vector<int16_t> Build(const std::string& pack, Cue cue) {
    std::vector<int16_t> pcm;
    const bool custom = IsCustomPackId(pack);
    if (!custom || !LoadCustomCue(pack, GroupOf(cue), pcm)) pcm = SynthCue(custom ? "soft" : pack, cue);   // empty slots fall back to Soft
    ScalePcm16(pcm, VolumeGain(g_volume));
    return pcm;
}

const std::vector<int16_t>& Buffer(Cue cue) {
    const int i = (int)cue;
    if (!g_built[i]) {
        g_built[i] = true;
        g_cache[i] = Build(g_pack, cue);
    }
    return g_cache[i];
}

// Starts `pcm` on our stream (it must stay alive until the next call). Lock held.
void EmitPcm(const std::vector<int16_t>& pcm) {
    if (pcm.empty() || !EnsureDevice()) return;
    // One cue at a time on our stream: the new one replaces whatever is still fading out.
    waveOutReset(g_out);
    if (g_hdrPrepared) waveOutUnprepareHeader(g_out, &g_hdr, sizeof(g_hdr));
    g_hdr = WAVEHDR{};
    g_hdr.lpData = (LPSTR)pcm.data();
    g_hdr.dwBufferLength = (DWORD)(pcm.size() * sizeof(int16_t));
    g_hdrPrepared = waveOutPrepareHeader(g_out, &g_hdr, sizeof(g_hdr)) == MMSYSERR_NOERROR;
    if (g_hdrPrepared) waveOutWrite(g_out, &g_hdr, sizeof(g_hdr));
}

void Emit(Cue cue) {
    if (g_forcedOff || g_volume <= 0) return;
    if (cue == Cue::Move) {
        const ULONGLONG now = GetTickCount64();
        if (now - g_lastMove < kMoveGapMs) return;   // holding a direction must not buzz
        g_lastMove = now;
    }
    EmitPcm(Buffer(cue));
}

// ---- Demo sequencer ----
constexpr Cue kDemoCues[] = { Cue::Open, Cue::Select, Cue::Move, Cue::Notify, Cue::AchievementRare };
constexpr int kDemoSteps = (int)(sizeof(kDemoCues) / sizeof(kDemoCues[0]));
constexpr ULONGLONG kDemoMinGapMs = 350, kDemoStallMs = 1500;
std::string g_demoPack;
int g_demoStep = 0;
ULONGLONG g_demoNext = 0;
std::vector<int16_t> g_demoPcm;   // the stream points into it until the next step replaces it

void StopDemoLocked() {
    if (g_demoPack.empty()) return;
    g_demoPack.clear();
    if (g_out) {
        waveOutReset(g_out);
        if (g_hdrPrepared) waveOutUnprepareHeader(g_out, &g_hdr, sizeof(g_hdr));
        g_hdrPrepared = false;
    }
    std::vector<int16_t>().swap(g_demoPcm);   // RAM back
}

void DemoStepLocked() {
    std::vector<int16_t> next = Build(g_demoPack, kDemoCues[g_demoStep]);
    const ULONGLONG ms = (ULONGLONG)next.size() * 1000 / kRate;
    if (g_out) {
        waveOutReset(g_out);
        if (g_hdrPrepared) waveOutUnprepareHeader(g_out, &g_hdr, sizeof(g_hdr));
        g_hdrPrepared = false;
    }
    g_demoPcm = std::move(next);
    if (!g_forcedOff && g_volume > 0) EmitPcm(g_demoPcm);
    g_demoNext = GetTickCount64() + std::max(kDemoMinGapMs, ms + 120);   // let a cue finish before the next
    if (++g_demoStep >= kDemoSteps) g_demoStep = -1;   // -1: the last one is playing, then stop
}

} // namespace

void SetEnabled(bool enabled) { g_enabled = enabled; }
void ForceOff() { g_forcedOff = true; }

const std::string& ActivePack() { return g_pack; }

void SetPack(const std::string& packId) {
    const std::string id = (IsBuiltinPackId(packId) || (IsCustomPackId(packId) && PackExists(packId))) ? packId : "soft";
    std::lock_guard<std::mutex> lock(g_mu);
    if (id == g_pack) return;
    g_pack = id;
    StopDemoLocked();
    DropBuffers();
}

void SetVolume(int percent) {
    percent = std::clamp(percent, 0, 100);
    std::lock_guard<std::mutex> lock(g_mu);
    if (percent == g_volume) return;
    g_volume = percent;
    DropBuffers();
}

void Reload() {
    std::lock_guard<std::mutex> lock(g_mu);
    DropBuffers();
}

void Play(Cue cue) {
    // Achievement chimes have their own setting (checked by the caller); the rest follow the interface sounds.
    const bool achievement = cue >= Cue::AchievementProgress;
    if (!g_enabled && !achievement) return;
    std::lock_guard<std::mutex> lock(g_mu);
    Emit(cue);
}

void Preview(Cue cue) {
    std::lock_guard<std::mutex> lock(g_mu);
    StopDemoLocked();
    Emit(cue);
}

void PlayDemo(const std::string& packId) {
    if (!IsValidPackId(packId) || (IsCustomPackId(packId) && !PackExists(packId))) return;
    std::lock_guard<std::mutex> lock(g_mu);
    g_demoPack = packId;
    g_demoStep = 0;
    DemoStepLocked();
}

void StopDemo() {
    std::lock_guard<std::mutex> lock(g_mu);
    StopDemoLocked();
}

bool DemoRunning(const std::string& packId) {
    std::lock_guard<std::mutex> lock(g_mu);
    return !g_demoPack.empty() && (packId.empty() || packId == g_demoPack);
}

void TickDemo() {
    std::lock_guard<std::mutex> lock(g_mu);
    if (g_demoPack.empty()) return;
    const ULONGLONG now = GetTickCount64();
    if (now < g_demoNext) return;
    if (g_demoStep < 0 || now - g_demoNext > kDemoStallMs) StopDemoLocked();   // finished, or the UI stopped ticking
    else DemoStepLocked();
}


void SetProcessAudioMute(bool mute) {
    // Balanced: this can run on the game's own thread (from SteamAPI_Init). A COM apartment left behind there made
    // games that later ask that thread for an STA (Unreal's CoInitializeEx check at startup) quit at once.
    const HRESULT comInit = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    IMMDeviceEnumerator* enumerator = nullptr;
    HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), (void**)&enumerator);
    if (SUCCEEDED(hr) && enumerator) {
        IMMDevice* device = nullptr;
        hr = enumerator->GetDefaultAudioEndpoint(eRender, eMultimedia, &device);
        if (SUCCEEDED(hr) && device) {
            IAudioSessionManager2* sessionManager = nullptr;
            hr = device->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr, (void**)&sessionManager);
            if (SUCCEEDED(hr) && sessionManager) {
                IAudioSessionEnumerator* sessionList = nullptr;
                hr = sessionManager->GetSessionEnumerator(&sessionList);
                if (SUCCEEDED(hr) && sessionList) {
                    int count = 0;
                    sessionList->GetCount(&count);
                    DWORD myPid = GetCurrentProcessId();
                    for (int i = 0; i < count; ++i) {
                        IAudioSessionControl* session = nullptr;
                        if (SUCCEEDED(sessionList->GetSession(i, &session)) && session) {
                            IAudioSessionControl2* session2 = nullptr;
                            if (SUCCEEDED(session->QueryInterface(__uuidof(IAudioSessionControl2), (void**)&session2)) && session2) {
                                DWORD pid = 0;
                                if (SUCCEEDED(session2->GetProcessId(&pid)) && pid == myPid) {
                                    ISimpleAudioVolume* vol = nullptr;
                                    if (SUCCEEDED(session->QueryInterface(__uuidof(ISimpleAudioVolume), (void**)&vol)) && vol) {
                                        vol->SetMute(mute ? TRUE : FALSE, nullptr);
                                        vol->Release();
                                    }
                                }
                                session2->Release();
                            }
                            session->Release();
                        }
                    }
                    sessionList->Release();
                }
                sessionManager->Release();
            }
            device->Release();
        }
        enumerator->Release();
    }
    if (SUCCEEDED(comInit)) CoUninitialize();
}

} // namespace refix::overlay::sound
