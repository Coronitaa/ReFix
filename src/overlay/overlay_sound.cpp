// See overlay_sound.h. Played on the overlay's own WASAPI stream in its own audio session, so muting the game
// while the overlay is open never mutes the overlay's cues. The device is opened on the first cue. The volume is
// applied to the samples when a cue is built.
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
#include <audioclient.h>
#include <audiopolicy.h>
#include <combaseapi.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

namespace refix::overlay::sound {
namespace {

constexpr ULONGLONG kMoveGapMs = 45;
// The overlay's own audio session (and grouping id, which is how SetProcessAudioMute tells it from the game's).
constexpr GUID kSessionId = { 0x7c1f0a52, 0x9d3e, 0x4b8a, { 0xa1, 0x6f, 0x2e, 0x54, 0xc9, 0x80, 0x3b, 0x17 } };
constexpr REFERENCE_TIME kStreamLength = (REFERENCE_TIME)((kMaxCustomSeconds + 1.0f) * 10000000);   // holds any cue whole

std::mutex g_mu;                      // Play can come from the UI thread and from the settings screen
std::atomic<bool> g_enabled{true};
std::atomic<bool> g_forcedOff{false};
std::string g_pack = "soft";
int g_volume = 100;
std::array<std::vector<int16_t>, kCueCount> g_cache;   // only the active pack, filled cue by cue
std::array<bool, kCueCount> g_built{};
IAudioClient* g_client = nullptr;
IAudioRenderClient* g_render = nullptr;
std::wstring g_deviceId;   // the device the stream was opened on: a new default device reopens it
ULONGLONG g_lastMove = 0;

void StopStream() {
    if (!g_client) return;
    g_client->Stop();
    g_client->Reset();
}

void CloseDevice() {
    StopStream();
    if (g_render) { g_render->Release(); g_render = nullptr; }
    if (g_client) { g_client->Release(); g_client = nullptr; }
    g_deviceId.clear();
}

IMMDevice* DefaultDevice() {
    // Keeps a multithreaded apartment alive without joining it from the caller's thread (a game thread may need STA).
    static CO_MTA_USAGE_COOKIE mta = nullptr;
    if (!mta) CoIncrementMTAUsage(&mta);
    IMMDeviceEnumerator* enumerator = nullptr;
    IMMDevice* device = nullptr;
    if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), (void**)&enumerator))) {
        if (FAILED(enumerator->GetDefaultAudioEndpoint(eRender, eMultimedia, &device))) device = nullptr;
        enumerator->Release();
    }
    return device;
}

bool EnsureDevice() {
    IMMDevice* device = DefaultDevice();
    if (!device) { CloseDevice(); return false; }   // no audio device: stay silent
    LPWSTR raw = nullptr;
    const std::wstring id = SUCCEEDED(device->GetId(&raw)) ? raw : L"";
    CoTaskMemFree(raw);
    if (g_client && id == g_deviceId) { device->Release(); return true; }
    CloseDevice();
    WAVEFORMATEX fmt{};
    fmt.wFormatTag = WAVE_FORMAT_PCM;
    fmt.nChannels = 1;
    fmt.nSamplesPerSec = kRate;
    fmt.wBitsPerSample = 16;
    fmt.nBlockAlign = 2;
    fmt.nAvgBytesPerSec = kRate * 2;
    HRESULT hr = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&g_client);
    device->Release();
    if (SUCCEEDED(hr))
        hr = g_client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
                                  kStreamLength, 0, &fmt, &kSessionId);
    if (SUCCEEDED(hr)) hr = g_client->GetService(__uuidof(IAudioRenderClient), (void**)&g_render);
    if (FAILED(hr)) { CloseDevice(); return false; }
    IAudioSessionControl* session = nullptr;
    if (SUCCEEDED(g_client->GetService(__uuidof(IAudioSessionControl), (void**)&session))) {
        session->SetGroupingParam(&kSessionId, nullptr);
        session->SetDisplayName(L"ReFix Overlay", nullptr);
        session->Release();
    }
    g_deviceId = id;
    return true;
}

// Stops what is playing and frees every built buffer. Lock held.
void DropBuffers() {
    StopStream();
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

// Starts `pcm` on our stream (it is copied into it). Lock held.
void EmitPcm(const std::vector<int16_t>& pcm) {
    if (pcm.empty()) return;
    for (int attempt = 0; attempt < 2; ++attempt) {   // the second try is for a lost device
        if (!EnsureDevice()) return;
        // One cue at a time on our stream: the new one replaces whatever is still fading out.
        StopStream();
        UINT32 capacity = 0;
        BYTE* data = nullptr;
        if (SUCCEEDED(g_client->GetBufferSize(&capacity))) {
            const UINT32 frames = (UINT32)std::min<size_t>(pcm.size(), capacity);
            if (SUCCEEDED(g_render->GetBuffer(frames, &data))) {
                memcpy(data, pcm.data(), frames * sizeof(int16_t));
                if (SUCCEEDED(g_render->ReleaseBuffer(frames, 0)) && SUCCEEDED(g_client->Start())) return;
            }
        }
        CloseDevice();
    }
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

void StopDemoLocked() {
    if (g_demoPack.empty()) return;
    g_demoPack.clear();
    StopStream();
}

void DemoStepLocked() {
    const std::vector<int16_t> next = Build(g_demoPack, kDemoCues[g_demoStep]);
    const ULONGLONG ms = (ULONGLONG)next.size() * 1000 / kRate;
    StopStream();
    if (!g_forcedOff && g_volume > 0) EmitPcm(next);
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


bool SetProcessAudioMute(bool mute) {
    bool found = false;
    // Balanced: this can run on the game's own thread (from SteamAPI_Init). A COM apartment left behind there made
    // games that later ask that thread for an STA (Unreal's CoInitializeEx check at startup) quit at once.
    const HRESULT comInit = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    IMMDeviceEnumerator* enumerator = nullptr;
    HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), (void**)&enumerator);
    if (SUCCEEDED(hr) && enumerator) {
        const DWORD myPid = GetCurrentProcessId();
        for (ERole role : { eMultimedia, eConsole }) {
            IMMDevice* device = nullptr;
            hr = enumerator->GetDefaultAudioEndpoint(eRender, role, &device);
            if (FAILED(hr) || !device) continue;
            IAudioSessionManager2* sessionManager = nullptr;
            hr = device->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr, (void**)&sessionManager);
            if (SUCCEEDED(hr) && sessionManager) {
                IAudioSessionEnumerator* sessionList = nullptr;
                hr = sessionManager->GetSessionEnumerator(&sessionList);
                if (SUCCEEDED(hr) && sessionList) {
                    int count = 0;
                    sessionList->GetCount(&count);
                    for (int i = 0; i < count; ++i) {
                        IAudioSessionControl* session = nullptr;
                        if (SUCCEEDED(sessionList->GetSession(i, &session)) && session) {
                            IAudioSessionControl2* session2 = nullptr;
                            if (SUCCEEDED(session->QueryInterface(__uuidof(IAudioSessionControl2), (void**)&session2)) && session2) {
                                DWORD pid = 0;
                                GUID group{};
                                const bool ours = SUCCEEDED(session->GetGroupingParam(&group)) && IsEqualGUID(group, kSessionId);
                                if (!ours && SUCCEEDED(session2->GetProcessId(&pid)) && pid == myPid) {
                                    ISimpleAudioVolume* vol = nullptr;
                                    if (SUCCEEDED(session->QueryInterface(__uuidof(ISimpleAudioVolume), (void**)&vol)) && vol) {
                                        found = SUCCEEDED(vol->SetMute(mute ? TRUE : FALSE, nullptr)) || found;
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
    return found;
}

} // namespace refix::overlay::sound
