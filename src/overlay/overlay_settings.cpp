#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "overlay_settings.h"
#include "blu_activation.h"
#include "blu_license.h"
#include "overlay_appearance_store.h"
#include "overlay_sound.h"
#include "overlay_sound_wav.h"
#include "overlay_text.h"
#include "profile_store.h"
#include "../pe_export_probe.h"

#include <windows.h>
#include <wincrypt.h>
#include <algorithm>
#include <atomic>
#include <cctype>
#include <fstream>
#include <mutex>
#include <string>
#include <vector>

#pragma comment(lib, "crypt32.lib")

namespace refix::overlay::settings {
namespace {

constexpr const wchar_t* kSection = L"Overlay";

struct Key {
    const wchar_t* name;
    bool Values::*field;
};
const Key kKeys[] = {
    { L"AchievementToasts", &Values::achievementToasts },
    { L"ProgressToasts", &Values::progressToasts },
    { L"AchievementSounds", &Values::achievementSounds },
    { L"InviteToasts", &Values::inviteToasts },
    { L"WelcomeToast", &Values::welcomeToast },
    { L"OtherToasts", &Values::otherToasts },
    { L"Sounds", &Values::uiSounds },
    { L"BlockNvidiaReflex", &Values::blockReflex },
};

const ShortcutInfo kShortcuts[] = {
    { OverlayShortcut::ShiftTab, MOD_SHIFT, VK_TAB, "Shift + Tab", "Shift + Tab" },
    { OverlayShortcut::CtrlTab, MOD_CONTROL, VK_TAB, "Ctrl + Tab", "Ctrl + Tab" },
    { OverlayShortcut::ShiftF1, MOD_SHIFT, VK_F1, "Shift + F1", "Shift + F1" },
    { OverlayShortcut::ShiftF2, MOD_SHIFT, VK_F2, "Shift + F2", "Shift + F2" },
    { OverlayShortcut::F11, 0, VK_F11, "F11", "F11" },
    { OverlayShortcut::F12, 0, VK_F12, "F12", "F12" },
    { OverlayShortcut::Home, 0, VK_HOME, "Home", "Inicio (Home)" },
    { OverlayShortcut::Insert, 0, VK_INSERT, "Insert", "Insert (Insertar)" },
};

Values g_values;
bool g_loaded = false;
bool g_displayCustomized = false;

std::wstring Ini() { return profiles::RootDir() + L"\\profiles.ini"; }

std::wstring DisplaySectionForGame() {
    const std::wstring gk = profiles::GameKey();
    if (gk.empty()) return kSection;
    return std::wstring(L"OverlayDisplay.") + gk;
}

// -1 = not set by the player.
int ReadBool(const std::wstring& ini, const wchar_t* sec, const wchar_t* key) {
    wchar_t buf[8] = {};
    GetPrivateProfileStringW(sec, key, L"", buf, 8, ini.c_str());
    if (!buf[0]) return -1;
    return (buf[0] == L'1' || _wcsicmp(buf, L"true") == 0) ? 1 : 0;
}

int ReadInt(const std::wstring& ini, const wchar_t* sec, const wchar_t* key, int def) {
    return (int)GetPrivateProfileIntW(sec, key, def, ini.c_str());
}

// Sound pack and volume: the file only ever holds a valid id and a 0..100 volume; anything else loads as the default.
void LoadSoundValues(const std::wstring& ini) {
    wchar_t buf[32] = {};
    GetPrivateProfileStringW(kSection, L"SoundPack", L"soft", buf, 32, ini.c_str());
    std::string id;
    for (const wchar_t* c = buf; *c && *c < 128; ++c) id += (char)*c;
    g_values.soundPack = sound::IsValidPackId(id) ? id : "soft";
    g_values.soundVolume = std::clamp(ReadInt(ini, kSection, L"SoundVolume", 100), 0, 100);
    sound::SetPack(blu::GatePack(g_values.soundPack, blu::Active()));
    sound::SetVolume(g_values.soundVolume);
}

void SaveSoundValues(const std::wstring& ini) {
    const std::string& id = g_values.soundPack;
    WritePrivateProfileStringW(kSection, L"SoundPack", std::wstring(id.begin(), id.end()).c_str(), ini.c_str());
    WritePrivateProfileStringW(kSection, L"SoundVolume", std::to_wstring(std::clamp(g_values.soundVolume, 0, 100)).c_str(), ini.c_str());
}

void LoadAppearanceValues(const std::wstring& ini) { g_values.appearance = ui::LoadAppearance(ini); }
void SaveAppearanceValues(const std::wstring& ini) { ui::SaveAppearance(ini, g_values.appearance); }

} // namespace

std::wstring FindReFixIniPath(); static std::string FindReFixIni(); std::wstring FindReFixIniPath() {
    wchar_t exe[MAX_PATH] = {};
    const DWORD exeLen = GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring dir = (exeLen > 0) ? std::wstring(exe, exeLen) : L"";
    const size_t sep = dir.find_last_of(L"\\/");
    dir = (sep != std::wstring::npos) ? dir.substr(0, sep + 1) : L".\\";
    std::wstring up;
    for (int i = 0; i < 5; ++i, up += L"..\\") {
        const std::wstring cand = dir + up + L"ReFix.ini";
        if (GetFileAttributesW(cand.c_str()) != INVALID_FILE_ATTRIBUTES) return cand;
    }
    HMODULE hm = nullptr;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCWSTR)&FindReFixIniPath, &hm) && hm) {
        wchar_t dllBuf[MAX_PATH] = {};
        const DWORD dllLen = GetModuleFileNameW(hm, dllBuf, MAX_PATH);
        if (dllLen > 0) {
            std::wstring dllDir(dllBuf, dllLen);
            const size_t dpos = dllDir.find_last_of(L"\\/");
            if (dpos != std::wstring::npos) {
                const std::wstring cand = dllDir.substr(0, dpos + 1) + L"ReFix.ini";
                if (GetFileAttributesW(cand.c_str()) != INVALID_FILE_ATTRIBUTES) return cand;
            }
        }
    }
    if (GetFileAttributesW(L".\\ReFix.ini") != INVALID_FILE_ATTRIBUTES) return L".\\ReFix.ini";
    return dir + L"ReFix.ini";
}

const Values& Get() {
    if (!g_loaded) {
        g_loaded = true;
        const std::wstring ini = Ini();
        for (const Key& k : kKeys) {
            const int v = ReadBool(ini, kSection, k.name);
            if (v >= 0) g_values.*k.field = v == 1;
        }
        blu::Init(profiles::RootDir());
        blu::AutoRefresh();
        LoadSoundValues(ini);
        LoadAppearanceValues(ini);
        int beh = ReadInt(ini, kSection, L"OpenBehavior", (int)GameOpenBehavior::KeepActive);
        if (beh >= 0 && beh <= 2) g_values.openBehavior = static_cast<GameOpenBehavior>(beh);
        int sc = ReadInt(ini, kSection, L"Shortcut", (int)OverlayShortcut::ShiftTab);
        if (sc >= 0 && sc <= (int)OverlayShortcut::Insert) g_values.shortcut = static_cast<OverlayShortcut>(sc);
        int dm = ReadInt(ini, kSection, L"DisplayMode", (int)DisplayMode::FullscreenWindowed);
        if (dm >= 0 && dm <= 2) g_values.displayMode = static_cast<DisplayMode>(dm);
        g_values.windowWidth = ReadInt(ini, kSection, L"WindowWidth", 1920);
        if (g_values.windowWidth <= 0) g_values.windowWidth = 1920;
        g_values.windowHeight = ReadInt(ini, kSection, L"WindowHeight", 1080);
        if (g_values.windowHeight <= 0) g_values.windowHeight = 1080;
        if (g_values.displayMode != DisplayMode::Windowed && g_values.windowWidth <= 800 && g_values.windowHeight <= 600) {
            g_values.windowWidth = 1920;
            g_values.windowHeight = 1080;
        }
        const int customDisp = ReadBool(ini, kSection, L"DisplayCustomized");
        g_displayCustomized = (customDisp == 1) ||
            (g_values.displayMode != DisplayMode::FullscreenWindowed && customDisp != 0);

        const std::wstring gameSec = DisplaySectionForGame();
        if (gameSec != kSection && ReadBool(ini, gameSec.c_str(), L"PerGame") == 1) {
            g_values.perGameDisplay = true;
            const int gdm = ReadInt(ini, gameSec.c_str(), L"DisplayMode", (int)g_values.displayMode);
            if (gdm >= 0 && gdm <= 2) g_values.displayMode = static_cast<DisplayMode>(gdm);
            const int gw = ReadInt(ini, gameSec.c_str(), L"WindowWidth", g_values.windowWidth);
            if (gw > 0) g_values.windowWidth = gw;
            const int gh = ReadInt(ini, gameSec.c_str(), L"WindowHeight", g_values.windowHeight);
            if (gh > 0) g_values.windowHeight = gh;
            if (g_values.displayMode != DisplayMode::Windowed && g_values.windowWidth <= 800 && g_values.windowHeight <= 600) {
                g_values.windowWidth = 1920;
                g_values.windowHeight = 1080;
            }
            const int gCustom = ReadBool(ini, gameSec.c_str(), L"DisplayCustomized");
            g_displayCustomized = (gCustom >= 0) ? (gCustom == 1) : true;
        }
    }
    return g_values;
}

bool HasSavedDisplay() {
    Get();
    return g_displayCustomized;
}

void MarkDisplayCustomized(bool customized) {
    Get();
    g_displayCustomized = customized;
    CreateDirectoryW(profiles::RootDir().c_str(), nullptr);
    const std::wstring ini = Ini();
    const std::wstring sec = g_values.perGameDisplay ? DisplaySectionForGame() : kSection;
    WritePrivateProfileStringW(sec.c_str(), L"DisplayCustomized", customized ? L"1" : L"0", ini.c_str());
}

void Set(const Values& v) {
    Get();
    g_values = v;
    CreateDirectoryW(profiles::RootDir().c_str(), nullptr);
    const std::wstring ini = Ini();
    for (const Key& k : kKeys) WritePrivateProfileStringW(kSection, k.name, (v.*k.field) ? L"1" : L"0", ini.c_str());
    SaveSoundValues(ini);
    SaveAppearanceValues(ini);
    WritePrivateProfileStringW(kSection, L"OpenBehavior", std::to_wstring((int)v.openBehavior).c_str(), ini.c_str());
    WritePrivateProfileStringW(kSection, L"Shortcut", std::to_wstring((int)v.shortcut).c_str(), ini.c_str());
    const std::wstring gameSec = DisplaySectionForGame();
    if (gameSec != kSection) {
        WritePrivateProfileStringW(gameSec.c_str(), L"PerGame", v.perGameDisplay ? L"1" : L"0", ini.c_str());
    }
    const std::wstring dispSec = (v.perGameDisplay && gameSec != kSection) ? gameSec : kSection;
    int saveW = v.windowWidth;
    int saveH = v.windowHeight;
    if (v.displayMode != DisplayMode::Windowed && saveW <= 800 && saveH <= 600) {
        saveW = 1920;
        saveH = 1080;
        g_values.windowWidth = saveW;
        g_values.windowHeight = saveH;
    }
    WritePrivateProfileStringW(dispSec.c_str(), L"DisplayMode", std::to_wstring((int)v.displayMode).c_str(), ini.c_str());
    WritePrivateProfileStringW(dispSec.c_str(), L"WindowWidth", std::to_wstring(saveW).c_str(), ini.c_str());
    WritePrivateProfileStringW(dispSec.c_str(), L"WindowHeight", std::to_wstring(saveH).c_str(), ini.c_str());
    sound::SetEnabled(v.uiSounds);
    ApplyEntitlements();
    sound::SetVolume(v.soundVolume);
}

void ApplyEntitlements() {   // the saved pack is kept; without BLU a members-only one is not played
    sound::SetPack(blu::GatePack(Get().soundPack, blu::Active()));
}

bool ShouldAutoApplyDisplay(HWND gameHwnd, DisplayMode targetMode) {
    if (!gameHwnd || !IsWindow(gameHwnd) || IsHungAppWindow(gameHwnd)) return false;
    // DirectDraw / legacy fixed-resolution titles switch display modes exclusively or blit fixed-size surfaces;
    // stretching or restyling them into borderless fullscreen causes mode-fight flicker or corner rendering.
    if (GetModuleHandleW(L"ddraw.dll") != nullptr) return false;
    const LONG_PTR style = GetWindowLongPtrW(gameHwnd, GWL_STYLE);
    if (targetMode == DisplayMode::Windowed) {
        return (style & (WS_THICKFRAME | WS_MAXIMIZEBOX | WS_POPUP)) != 0;
    }
    if ((style & (WS_THICKFRAME | WS_MAXIMIZEBOX)) == 0) return false;
    return true;
}

bool ApplyDisplayToWindow(HWND gameHwnd, const Values& v) {
    if (!gameHwnd || !IsWindow(gameHwnd) || IsHungAppWindow(gameHwnd)) return false;

    HMONITOR mon = MonitorFromWindow(gameHwnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi = { sizeof(mi) };
    if (!GetMonitorInfoW(mon, &mi)) return false;

    if (IsIconic(gameHwnd) || (v.displayMode == DisplayMode::Windowed && IsZoomed(gameHwnd))) {
        ShowWindowAsync(gameHwnd, SW_RESTORE);
    }

    const LONG_PTR curStyle = GetWindowLongPtrW(gameHwnd, GWL_STYLE);
    const LONG_PTR curExStyle = GetWindowLongPtrW(gameHwnd, GWL_EXSTYLE);
    const UINT swpFlags = SWP_FRAMECHANGED | SWP_NOACTIVATE | SWP_NOZORDER | SWP_ASYNCWINDOWPOS;

    if (v.displayMode == DisplayMode::Windowed) {
        const LONG_PTR newStyle = (curStyle & ~(WS_POPUP | WS_MAXIMIZE)) | WS_OVERLAPPEDWINDOW | WS_VISIBLE;
        const LONG_PTR newExStyle = curExStyle | WS_EX_WINDOWEDGE;
        SetWindowLongPtrW(gameHwnd, GWL_STYLE, newStyle);
        SetWindowLongPtrW(gameHwnd, GWL_EXSTYLE, newExStyle);

        int reqW = (v.windowWidth >= 320) ? v.windowWidth : 1280;
        int reqH = (v.windowHeight >= 240) ? v.windowHeight : 720;
        RECT rc = { 0, 0, reqW, reqH };
        AdjustWindowRectEx(&rc, (DWORD)newStyle, FALSE, (DWORD)newExStyle);

        int winW = rc.right - rc.left;
        int winH = rc.bottom - rc.top;
        const int workW = mi.rcWork.right - mi.rcWork.left;
        const int workH = mi.rcWork.bottom - mi.rcWork.top;
        if (winW > workW) winW = workW;
        if (winH > workH) winH = workH;

        const int x = mi.rcWork.left + (workW - winW) / 2;
        const int y = mi.rcWork.top + (workH - winH) / 2;
        SetWindowPos(gameHwnd, nullptr, x, y, winW, winH, swpFlags);
    } else {
        const LONG_PTR newStyle = (curStyle & ~(WS_CAPTION | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_SYSMENU)) | WS_POPUP | WS_VISIBLE;
        const LONG_PTR newExStyle = curExStyle & ~(WS_EX_DLGMODALFRAME | WS_EX_WINDOWEDGE | WS_EX_CLIENTEDGE | WS_EX_STATICEDGE);
        SetWindowLongPtrW(gameHwnd, GWL_STYLE, newStyle);
        SetWindowLongPtrW(gameHwnd, GWL_EXSTYLE, newExStyle);

        const int monW = mi.rcMonitor.right - mi.rcMonitor.left;
        const int monH = mi.rcMonitor.bottom - mi.rcMonitor.top;
        SetWindowPos(gameHwnd, nullptr, mi.rcMonitor.left, mi.rcMonitor.top, monW, monH, swpFlags);
    }
    return true;
}

bool WindowMatchesDisplay(HWND gameHwnd, const Values& v) {
    if (!gameHwnd || !IsWindow(gameHwnd) || IsHungAppWindow(gameHwnd)) return true;

    HMONITOR mon = MonitorFromWindow(gameHwnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi = { sizeof(mi) };
    if (!GetMonitorInfoW(mon, &mi)) return true;

    RECT wr{};
    if (!GetWindowRect(gameHwnd, &wr)) return true;
    const int curW = wr.right - wr.left;
    const int curH = wr.bottom - wr.top;
    const LONG_PTR style = GetWindowLongPtrW(gameHwnd, GWL_STYLE);

    if (v.displayMode == DisplayMode::Windowed) {
        if ((style & WS_CAPTION) == 0 || (style & WS_POPUP) != 0) return false;
        const int reqW = (v.windowWidth >= 320) ? v.windowWidth : 1280;
        const int reqH = (v.windowHeight >= 240) ? v.windowHeight : 720;
        RECT rc = { 0, 0, reqW, reqH };
        const LONG_PTR exStyle = GetWindowLongPtrW(gameHwnd, GWL_EXSTYLE);
        AdjustWindowRectEx(&rc, (DWORD)style, FALSE, (DWORD)exStyle);
        const int expW = std::min<int>(rc.right - rc.left, mi.rcWork.right - mi.rcWork.left);
        const int expH = std::min<int>(rc.bottom - rc.top, mi.rcWork.bottom - mi.rcWork.top);
        return (curW >= expW - 8 && curW <= expW + 8) && (curH >= expH - 8 && curH <= expH + 8);
    }

    if ((style & WS_CAPTION) != 0) return false;
    const int monW = mi.rcMonitor.right - mi.rcMonitor.left;
    const int monH = mi.rcMonitor.bottom - mi.rcMonitor.top;
    return (curW >= monW - 4 && curW <= monW + 4) && (curH >= monH - 4 && curH <= monH + 4);
}

std::vector<ResolutionOption> GetSupportedResolutions(HWND gameHwnd) {
    struct Pair { int w; int h; };
    std::vector<Pair> modes;
    auto addUnique = [&](int w, int h) {
        if (w < 640 || h < 480) return;
        for (const auto& m : modes) {
            if (m.w == w && m.h == h) return;
        }
        modes.push_back({ w, h });
    };

#if defined(_WIN32)
    // Enumerate OS display modes (on Linux under Wine/Proton, EnumDisplaySettingsW exposes XRandR/Wayland modes)
    HMONITOR mon = (gameHwnd && IsWindow(gameHwnd))
        ? MonitorFromWindow(gameHwnd, MONITOR_DEFAULTTONEAREST)
        : MonitorFromPoint(POINT{ 0, 0 }, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFOEXW mi = {};
    mi.cbSize = sizeof(mi);
    const wchar_t* device = nullptr;
    if (GetMonitorInfoW(mon, &mi)) {
        device = mi.szDevice;
    }

    DEVMODEW curDm = {};
    curDm.dmSize = sizeof(curDm);
    if (EnumDisplaySettingsW(device, ENUM_CURRENT_SETTINGS, &curDm)) {
        addUnique((int)curDm.dmPelsWidth, (int)curDm.dmPelsHeight);
    }

    DEVMODEW dm = {};
    dm.dmSize = sizeof(dm);
    for (DWORD i = 0; EnumDisplaySettingsW(device, i, &dm); ++i) {
        if (dm.dmBitsPerPel == 0 || dm.dmBitsPerPel >= 24) {
            addUnique((int)dm.dmPelsWidth, (int)dm.dmPelsHeight);
        }
        dm.dmSize = sizeof(dm);
    }
#endif

    if (modes.empty()) {
        const int maxW = GetSystemMetrics(SM_CXSCREEN);
        const int maxH = GetSystemMetrics(SM_CYSCREEN);
        static const Pair kFallback[] = {
            { 800, 600 }, { 1024, 768 }, { 1280, 720 }, { 1366, 768 },
            { 1600, 900 }, { 1920, 1080 }, { 2560, 1440 }, { 3840, 2160 }
        };
        for (const auto& f : kFallback) {
            if ((maxW <= 0 || f.w <= maxW) && (maxH <= 0 || f.h <= maxH)) {
                addUnique(f.w, f.h);
            }
        }
        if (maxW >= 640 && maxH >= 480) addUnique(maxW, maxH);
    }

    std::sort(modes.begin(), modes.end(), [](const Pair& a, const Pair& b) {
        if (a.w != b.w) return a.w < b.w;
        return a.h < b.h;
    });

    std::vector<ResolutionOption> out;
    out.reserve(modes.size());
    for (const auto& m : modes) {
        char buf[32];
        snprintf(buf, sizeof(buf), "%d x %d", m.w, m.h);
        out.push_back({ m.w, m.h, buf });
    }
    return out;
}

ShortcutInfo GetShortcutInfo(OverlayShortcut sc) {
    int idx = static_cast<int>(sc);
    if (idx >= 0 && idx < (int)(sizeof(kShortcuts) / sizeof(kShortcuts[0]))) {
        return kShortcuts[idx];
    }
    return kShortcuts[0];
}

const char* GetShortcutName(OverlayShortcut sc) {
    return GetShortcutInfo(sc).label;
}

const char* GetShortcutNameEs(OverlayShortcut sc) {
    return GetShortcutInfo(sc).labelEs;
}

SteamOnline SteamOnlineChoice() {
#if !REFIX_STEAM_LINK
    return SteamOnline::Off;
#else
    const int v = ReadBool(Ini(), kSection, L"SteamOnline");
    return v < 0 ? SteamOnline::Auto : v == 1 ? SteamOnline::On : SteamOnline::Off;
#endif
}

void SetSteamOnline(bool on) {
#if !REFIX_STEAM_LINK
    (void)on;
    return;
#else
    CreateDirectoryW(profiles::RootDir().c_str(), nullptr);
    WritePrivateProfileStringW(kSection, L"SteamOnline", on ? L"1" : L"0", Ini().c_str());
#endif
}

namespace {

// The Emulation/General tabs read these from ini files (plus a DPAPI decrypt for the tunnel
// secret) on every frame. Cache each for half a second; setters invalidate their slot at once,
// so a change made in the overlay is never masked, and an external ini edit shows within 500 ms.
constexpr ULONGLONG kIniCacheMs = 500;
std::mutex g_iniCacheMutex;
template <typename T>
struct IniCacheSlot {
    T value{};
    ULONGLONG at = 0;
    bool valid = false;
};
template <typename T, typename Load>
T CachedIni(IniCacheSlot<T>& slot, Load&& load) {
    const ULONGLONG now = GetTickCount64();
    {
        std::lock_guard<std::mutex> lock(g_iniCacheMutex);
        if (slot.valid && now - slot.at < kIniCacheMs) return slot.value;
    }
    T fresh = load();
    std::lock_guard<std::mutex> lock(g_iniCacheMutex);
    slot.value = fresh;
    slot.at = now;
    slot.valid = true;
    return fresh;
}
template <typename T>
void InvalidateIni(IniCacheSlot<T>& slot) {
    std::lock_guard<std::mutex> lock(g_iniCacheMutex);
    slot.valid = false;
}
IniCacheSlot<BridgeSettings> g_bridgeCache;
IniCacheSlot<std::string> g_adapterCache;
IniCacheSlot<EosSettings> g_eosCache;
IniCacheSlot<MsStoreMode> g_msStoreCache;
IniCacheSlot<EosTunnelConfig> g_eosTunnelCache;

} // namespace

namespace {

std::wstring BridgeSectionForGame() {
    const std::wstring gk = profiles::GameKey();
    return gk.empty() ? std::wstring(L"SteamBridge") : (std::wstring(L"SteamBridge.") + gk);
}

std::atomic<bool> g_officialServersActive{ false };
std::mutex g_bridgeMutexLock;
HANDLE g_bridgeOwnerMutex = nullptr;
std::atomic<bool> g_bridgeOwned{ false };
std::atomic<bool> g_wasNonOwner{ false };
std::atomic<bool> g_officialAllowedForInstance{ true };

} // namespace

BridgeSettings GetBridgeSettings() {
    return CachedIni(g_bridgeCache, [] {
    const std::wstring ini = Ini();
    const std::wstring sec = BridgeSectionForGame();
    BridgeSettings b;
    int m = ReadInt(ini, sec.c_str(), L"Mode", (int)BridgeMode::Spacewar);
    if (m >= (int)BridgeMode::Spacewar && m <= (int)BridgeMode::Custom) {
        b.mode = static_cast<BridgeMode>(m);
    }
    b.customAppId = (uint32_t)ReadInt(ini, sec.c_str(), L"CustomAppId", 0);
    const int off = ReadBool(ini, sec.c_str(), L"OfficialServers");
    b.officialServers = (off == 1);
    return b;
    });
}

void SetBridgeSettings(const BridgeSettings& b) {
    CreateDirectoryW(profiles::RootDir().c_str(), nullptr);
    const std::wstring ini = Ini();
    const std::wstring sec = BridgeSectionForGame();
    WritePrivateProfileStringW(sec.c_str(), L"Mode", std::to_wstring((int)b.mode).c_str(), ini.c_str());
    WritePrivateProfileStringW(sec.c_str(), L"CustomAppId", std::to_wstring(b.customAppId).c_str(), ini.c_str());
    WritePrivateProfileStringW(sec.c_str(), L"OfficialServers", b.officialServers ? L"1" : L"0", ini.c_str());
    InvalidateIni(g_bridgeCache);
}

bool IsOfficialServersActive() {
    return g_officialServersActive.load(std::memory_order_acquire);
}

void SetOfficialServersActive(bool active) {
    g_officialServersActive.store(active, std::memory_order_release);
}

uint32_t EffectiveBridgeAppId(uint32_t currentGameAppId) {
    const BridgeSettings b = GetBridgeSettings();
    if (b.mode == BridgeMode::CurrentGame && currentGameAppId != 0) return currentGameAppId;
    if (b.mode == BridgeMode::Custom && b.customAppId != 0) return b.customAppId;
    return 480;
}

bool TryClaimBridgeOwnership(bool* outPromotedFromWait) {
    if (outPromotedFromWait) *outPromotedFromWait = false;
    if (g_bridgeOwned.load(std::memory_order_acquire)) return true;

    std::lock_guard<std::mutex> lock(g_bridgeMutexLock);
    if (g_bridgeOwned.load(std::memory_order_relaxed)) return true;
    if (!g_bridgeOwnerMutex) {
        g_bridgeOwnerMutex = CreateMutexW(nullptr, FALSE, L"Local\\ReFix_BridgeOwner_Mutex");
    }
    if (!g_bridgeOwnerMutex) {
        // Fallback: if OS mutex creation fails, do not block primary bridge behavior.
        g_bridgeOwned.store(true, std::memory_order_release);
        return true;
    }
    const DWORD wr = WaitForSingleObject(g_bridgeOwnerMutex, 0);
    if (wr == WAIT_OBJECT_0 || wr == WAIT_ABANDONED) {
        const bool promoted = g_wasNonOwner.load(std::memory_order_acquire);
        if (promoted) {
            g_officialAllowedForInstance.store(false, std::memory_order_release);
        }
        g_bridgeOwned.store(true, std::memory_order_release);
        if (outPromotedFromWait) *outPromotedFromWait = promoted;
        return true;
    }
    g_wasNonOwner.store(true, std::memory_order_release);
    g_officialAllowedForInstance.store(false, std::memory_order_release);
    return false;
}

bool IsBridgeOwner() {
    return g_bridgeOwned.load(std::memory_order_acquire);
}

bool IsOfficialServersAllowedForInstance() {
    return g_bridgeOwned.load(std::memory_order_acquire) &&
           g_officialAllowedForInstance.load(std::memory_order_acquire);
}

void ReleaseBridgeOwnership() {
    std::lock_guard<std::mutex> lock(g_bridgeMutexLock);
    if (g_bridgeOwnerMutex) {
        if (g_bridgeOwned.exchange(false, std::memory_order_acq_rel)) {
            ReleaseMutex(g_bridgeOwnerMutex);
        }
        CloseHandle(g_bridgeOwnerMutex);
        g_bridgeOwnerMutex = nullptr;
    }
}

bool BlockReflexEarly(bool iniDefault) {
    wchar_t appdata[MAX_PATH] = {};
    if (!GetEnvironmentVariableW(L"APPDATA", appdata, MAX_PATH)) return iniDefault;
    const int v = ReadBool(std::wstring(appdata) + L"\\ReFix\\profiles.ini", kSection, L"BlockNvidiaReflex");
    return v < 0 ? iniDefault : v == 1;
}

bool ReplaceWithSteamOverlay() {
    const std::wstring ini = FindReFixIniPath();
    WritePrivateProfileStringW(L"Overlay", L"Enabled", L"false", ini.c_str());
    WritePrivateProfileStringW(L"Overlay", L"BlockSteamOverlay", L"false", ini.c_str());
    return true;
}

bool DisableOverlayCompletely() {
    const std::wstring ini = FindReFixIniPath();
    WritePrivateProfileStringW(L"Overlay", L"Enabled", L"false", ini.c_str());
    WritePrivateProfileStringW(L"Overlay", L"BlockSteamOverlay", L"true", ini.c_str());
    return true;
}

std::string PreferredNetworkAdapter() {
    return CachedIni(g_adapterCache, [] {
        wchar_t buf[256] = {};
        GetPrivateProfileStringW(L"Network", L"PreferredAdapter", L"", buf, 256, Ini().c_str());
        return ToUtf8(Trim(buf));
    });
}

void SetPreferredNetworkAdapter(const std::string& adapter) {
    CreateDirectoryW(profiles::RootDir().c_str(), nullptr);
    const std::wstring wval = FromUtf8(adapter);
    WritePrivateProfileStringW(L"Network", L"PreferredAdapter", wval.empty() ? nullptr : wval.c_str(), Ini().c_str());
    WritePrivateProfileStringW(nullptr, nullptr, nullptr, Ini().c_str());
    InvalidateIni(g_adapterCache);
}

namespace {

constexpr char kEosTunnelEntropy[] = "ReFix.EosTunnel.v1";

bool FileExistsA(const std::string& path) {
    if (path.empty()) return false;
    DWORD attr = GetFileAttributesA(path.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
}

std::string ExeDirA() {
    char buf[MAX_PATH] = {};
    DWORD n = GetModuleFileNameA(nullptr, buf, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return ".\\";
    std::string s(buf, n);
    size_t pos = s.find_last_of("\\/");
    return (pos != std::string::npos) ? s.substr(0, pos + 1) : ".\\";
}

std::string DllDirA() {
    HMODULE hm = nullptr;
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCSTR)&DllDirA, &hm) && hm) {
        char buf[MAX_PATH] = {};
        DWORD n = GetModuleFileNameA(hm, buf, MAX_PATH);
        if (n > 0 && n < MAX_PATH) {
            std::string s(buf, n);
            size_t pos = s.find_last_of("\\/");
            if (pos != std::string::npos) return s.substr(0, pos + 1);
        }
    }
    return ExeDirA();
}

std::string ReadIniStrA(const std::string& path, const char* sec, const char* key, const char* def = "") {
    char buf[1024] = {};
    GetPrivateProfileStringA(sec, key, def, buf, sizeof(buf), path.c_str());
    return std::string(buf);
}

std::string ReadIniStrWAsUtf8(const std::wstring& path, const wchar_t* sec, const wchar_t* key, const wchar_t* def = L"") {
    wchar_t buf[1024] = {};
    GetPrivateProfileStringW(sec, key, def, buf, 1024, path.c_str());
    return ToUtf8(buf);
}

std::wstring EosSecretFile() {
    return profiles::RootDir() + L"\\Cloud\\eos_tunnel.bin";
}

std::vector<std::string> BuildEosSdkCandidates(const std::string& explicitPath) {
    std::vector<std::string> list;
    if (!explicitPath.empty()) list.push_back(explicitPath);

    const std::string exeDir = ExeDirA();
    const std::string dllDir = DllDirA();
    list.push_back(dllDir + "EOSSDK_original.dll");
    list.push_back(dllDir + "EOSSDK-Win64-Shipping_original.dll");
    list.push_back(exeDir + "EOSSDK_original.dll");
    list.push_back(exeDir + "EOSSDK-Win64-Shipping_original.dll");
    list.push_back(exeDir + "RedpointEOS\\EOSSDK_original.dll");
    list.push_back(exeDir + "RedpointEOS\\EOSSDK-Win64-Shipping.dll");
    list.push_back(dllDir + "RedpointEOS\\EOSSDK_original.dll");
    list.push_back(dllDir + "RedpointEOS\\EOSSDK-Win64-Shipping.dll");

    // Unity Plugins\x86_64 layout relative to executable
    std::string up = exeDir;
    for (int i = 0; i < 3; ++i) {
        list.push_back(up + "EOSSDK_original.dll");
        list.push_back(up + "EOSSDK-Win64-Shipping_original.dll");
        up += "..\\";
    }

    char appdata[MAX_PATH] = {};
    if (GetEnvironmentVariableA("APPDATA", appdata, MAX_PATH) > 0) {
        list.push_back(std::string(appdata) + "\\ReFix\\EOSSDK-Win64-Shipping.dll");
        list.push_back(std::string(appdata) + "\\ReFix\\EOSSDK_original.dll");
    }
    return list;
}

bool HasAnyFileInHierarchy(const std::string& baseDir, std::initializer_list<const char*> names) {
    std::string dir = baseDir;
    for (int depth = 0; depth < 4; ++depth) {
        for (const char* name : names) {
            if (FileExistsA(dir + name)) return true;
        }
        dir += "..\\";
    }
    return false;
}

} // namespace

bool ProtectSecretDpapi(const std::string& plaintext, std::string& outBlob) {
    outBlob.clear();
    if (plaintext.empty()) return true;
    DATA_BLOB in = { (DWORD)plaintext.size(), (BYTE*)const_cast<char*>(plaintext.data()) };
    DATA_BLOB ent = { sizeof(kEosTunnelEntropy) - 1, (BYTE*)const_cast<char*>(kEosTunnelEntropy) };
    DATA_BLOB out = {};
    if (!CryptProtectData(&in, L"ReFix.EosTunnel", &ent, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) {
        return false;
    }
    outBlob.assign(reinterpret_cast<const char*>(out.pbData), out.cbData);
    SecureZeroMemory(out.pbData, out.cbData);
    LocalFree(out.pbData);
    return true;
}

bool UnprotectSecretDpapi(const std::string& blob, std::string& outPlaintext) {
    outPlaintext.clear();
    if (blob.empty()) return false;
    DATA_BLOB in = { (DWORD)blob.size(), (BYTE*)const_cast<char*>(blob.data()) };
    DATA_BLOB ent = { sizeof(kEosTunnelEntropy) - 1, (BYTE*)const_cast<char*>(kEosTunnelEntropy) };
    DATA_BLOB out = {};
    if (!CryptUnprotectData(&in, nullptr, &ent, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) {
        return false;
    }
    outPlaintext.assign(reinterpret_cast<const char*>(out.pbData), out.cbData);
    SecureZeroMemory(out.pbData, out.cbData);
    LocalFree(out.pbData);
    return !outPlaintext.empty();
}

std::string NormalizeCrossplayKey(const std::string& gameName) {
    std::string out;
    out.reserve(gameName.size());
    for (unsigned char c : gameName) {
        if (std::isalnum(c)) {
            out.push_back(static_cast<char>(std::tolower(c)));
        }
    }
    // Ignore generic placeholder names to avoid colliding unrelated games.
    if (out == "game" || out == "defaultgame" || out == "runtimeclient" || out == "client" || out == "shipping") {
        return "";
    }
    return out;
}

const PlatformCapabilities& DetectPlatforms() {
    static const PlatformCapabilities s_caps = [] {
        PlatformCapabilities c;
        const std::string exeDir = ExeDirA();
        const std::string dllDir = DllDirA();

        c.hasSteam = (GetModuleHandleA("steam_api64.dll") != nullptr) ||
                     (GetModuleHandleA("steam_api.dll") != nullptr) ||
                     HasAnyFileInHierarchy(exeDir, { "steam_api64.dll", "steam_api.dll", "steam_api64_o.dll", "steam_api_o.dll" }) ||
                     FileExistsA(dllDir + "steam_api64.dll") ||
                     FileExistsA(dllDir + "steam_api.dll");

        c.hasEos = (GetModuleHandleA("EOSSDK-Win64-Shipping.dll") != nullptr) ||
                   (GetModuleHandleA("EOSSDK-Win32-Shipping.dll") != nullptr) ||
                   (GetModuleHandleA("RedboneEOS.dll") != nullptr) ||
                   HasAnyFileInHierarchy(exeDir, {
                       "EOSSDK-Win64-Shipping.dll",
                       "EOSSDK-Win32-Shipping.dll",
                       "EOSSDK_original.dll",
                       "EOSSDK-Win64-Shipping_original.dll",
                       "RedpointEOS\\EOSSDK-Win64-Shipping.dll",
                       "RedpointEOS\\EOSSDK_original.dll"
                   }) ||
                   FileExistsA(dllDir + "EOSSDK-Win64-Shipping.dll") ||
                   FileExistsA(dllDir + "EOSSDK_original.dll");

        for (const std::string& cand : BuildEosSdkCandidates("")) {
            if (FileExistsA(cand) && pe::IsGenuineEosSdkA(cand.c_str())) {
                c.hasGenuineEosSdk = true;
                c.detectedEosSdkPath = cand;
                c.hasEos = true;
                break;
            }
        }

        c.hasMicrosoftStore = (GetModuleHandleA("XGamingRuntimeThunks.dll") != nullptr) ||
                              (GetModuleHandleA("XGamingRuntime.dll") != nullptr) ||
                              (GetModuleHandleA("XGameRuntime.dll") != nullptr) ||
                              (GetModuleHandleA("xgameruntime.dll") != nullptr) ||
                              HasAnyFileInHierarchy(exeDir, {
                                  "XGamingRuntimeThunks.dll",
                                  "XGamingRuntime.dll",
                                  "XGameRuntime.dll",
                                  "XGameRuntime_o.dll",
                                  "xstore_unlocker.ini",
                                  "MicrosoftGame.Config",
                                  "appxmanifest.xml"
                              }) ||
                              FileExistsA(dllDir + "XGameRuntime_o.dll");
        return c;
    }();
    return s_caps;
}

EosSettings GetEosSettings() {
    return CachedIni(g_eosCache, [] {
    EosSettings s;
    const std::string ini = FindReFixIni();
    std::string mode = ReadIniStrA(ini, "EOS", "Mode", "emulated");
    for (char& ch : mode) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    if (mode == "official") {
        s.mode = EosEmulationMode::Official;
    } else if (mode == "passthrough" || mode == "auto") {
        s.mode = (mode == "passthrough") ? EosEmulationMode::PassthroughDeviceId : EosEmulationMode::Emulated;
    } else {
        s.mode = EosEmulationMode::Emulated;
    }
    auto readBoolA = [&](const char* key, bool def) {
        std::string v = ReadIniStrA(ini, "EOS", key, "");
        if (v.empty()) return def;
        return _stricmp(v.c_str(), "true") == 0 || v == "1" || _stricmp(v.c_str(), "yes") == 0 || _stricmp(v.c_str(), "on") == 0;
    };
    s.embedSteamIdInIdToken = readBoolA("EmbedSteamIdInIdToken", true);
    s.fallbackAntiCheatClient = readBoolA("FallbackAntiCheatClient", false);
    return s;
    });
}

void SetEosSettings(const EosSettings& s) {
    const std::string ini = FindReFixIni();
    if (s.mode == EosEmulationMode::Official) {
        WritePrivateProfileStringA("EOS", "Mode", "official", ini.c_str());
        WritePrivateProfileStringA("EOS", "DeviceIdAuth", "false", ini.c_str());
        WritePrivateProfileStringA("EOS", "EmbedSteamIdInIdToken", "false", ini.c_str());
        WritePrivateProfileStringA("EOS", "FallbackAntiCheatClient", "false", ini.c_str());
        WritePrivateProfileStringA("P2P", "FastCloudFail", "false", ini.c_str());
        WritePrivateProfileStringA("Network", "InternetAccess", "allow", ini.c_str());
    } else if (s.mode == EosEmulationMode::PassthroughDeviceId) {
        WritePrivateProfileStringA("EOS", "Mode", "passthrough", ini.c_str());
        WritePrivateProfileStringA("EOS", "DeviceIdAuth", "true", ini.c_str());
        WritePrivateProfileStringA("EOS", "EmbedSteamIdInIdToken", s.embedSteamIdInIdToken ? "true" : "false", ini.c_str());
        WritePrivateProfileStringA("EOS", "FallbackAntiCheatClient", s.fallbackAntiCheatClient ? "true" : "false", ini.c_str());
        WritePrivateProfileStringA("P2P", "FastCloudFail", "false", ini.c_str());
        WritePrivateProfileStringA("Network", "InternetAccess", "allow", ini.c_str());
    } else {
        WritePrivateProfileStringA("EOS", "Mode", "emulated", ini.c_str());
        WritePrivateProfileStringA("EOS", "DeviceIdAuth", "false", ini.c_str());
        WritePrivateProfileStringA("EOS", "EmbedSteamIdInIdToken", s.embedSteamIdInIdToken ? "true" : "false", ini.c_str());
        WritePrivateProfileStringA("EOS", "FallbackAntiCheatClient", s.fallbackAntiCheatClient ? "true" : "false", ini.c_str());
    }
    WritePrivateProfileStringA(nullptr, nullptr, nullptr, ini.c_str());
    InvalidateIni(g_eosCache);
}

MsStoreMode GetMsStoreMode() {
    return CachedIni(g_msStoreCache, [] {
        const std::string ini = FindReFixIni();
        std::string mode = ReadIniStrA(ini, "MicrosoftStore", "Mode", "emulated");
        return (_stricmp(mode.c_str(), "official") == 0) ? MsStoreMode::Official : MsStoreMode::Emulated;
    });
}

void SetMsStoreMode(MsStoreMode mode) {
    const std::string ini = FindReFixIni();
    WritePrivateProfileStringA("MicrosoftStore", "Mode", mode == MsStoreMode::Official ? "official" : "emulated", ini.c_str());
    WritePrivateProfileStringA(nullptr, nullptr, nullptr, ini.c_str());
    InvalidateIni(g_msStoreCache);
}

EosTunnelConfig GetEosTunnelConfig() {
    return CachedIni(g_eosTunnelCache, [] {
    EosTunnelConfig cfg;
    const std::wstring pIni = Ini();
    const int tm = ReadInt(pIni, L"EosTunnel", L"TunnelMode", (int)OnlineTunnelMode::Steam);
    if (tm >= (int)OnlineTunnelMode::Steam && tm <= (int)OnlineTunnelMode::Both) {
        cfg.tunnelMode = static_cast<OnlineTunnelMode>(tm);
    }
    cfg.productId = ReadIniStrWAsUtf8(pIni, L"EosTunnel", L"ProductId");
    cfg.sandboxId = ReadIniStrWAsUtf8(pIni, L"EosTunnel", L"SandboxId");
    cfg.deploymentId = ReadIniStrWAsUtf8(pIni, L"EosTunnel", L"DeploymentId");
    cfg.clientId = ReadIniStrWAsUtf8(pIni, L"EosTunnel", L"ClientId");
    cfg.sdkPath = ReadIniStrWAsUtf8(pIni, L"EosTunnel", L"SdkPath");
    cfg.roomCode = ReadIniStrWAsUtf8(pIni, L"EosTunnel", L"RoomCode");

    // Load DPAPI-protected ClientSecret from %APPDATA%\ReFix\Cloud\eos_tunnel.bin
    {
        std::ifstream f(EosSecretFile(), std::ios::binary);
        if (f) {
            std::string blob((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
            UnprotectSecretDpapi(blob, cfg.clientSecret);
        }
    }

    // Optional manual per-game override from ReFix.ini (read-only; UI never writes secrets there).
    const std::string gIni = FindReFixIni();
    auto ov = [&](std::string& dst, const char* key) {
        std::string v = ReadIniStrA(gIni, "EosTunnel", key, "");
        if (!v.empty()) dst = v;
    };
    ov(cfg.productId, "ProductId");
    ov(cfg.sandboxId, "SandboxId");
    ov(cfg.deploymentId, "DeploymentId");
    ov(cfg.clientId, "ClientId");
    ov(cfg.clientSecret, "ClientSecret");
    ov(cfg.sdkPath, "SdkPath");
    ov(cfg.roomCode, "RoomCode");
    std::string gMode = ReadIniStrA(gIni, "EosTunnel", "TunnelMode", "");
    if (!gMode.empty()) {
        if (_stricmp(gMode.c_str(), "eos") == 0 || _stricmp(gMode.c_str(), "eosbyo") == 0) cfg.tunnelMode = OnlineTunnelMode::EosByo;
        else if (_stricmp(gMode.c_str(), "both") == 0 || _stricmp(gMode.c_str(), "hybrid") == 0) cfg.tunnelMode = OnlineTunnelMode::Both;
        else if (_stricmp(gMode.c_str(), "steam") == 0) cfg.tunnelMode = OnlineTunnelMode::Steam;
    }
    return cfg;
    });
}

namespace {
std::atomic<bool> g_hasEosTunnelCache{ false };
std::atomic<bool> g_hasEosTunnelValid{ false };
std::atomic<ULONGLONG> g_hasEosTunnelTick{ 0 };
} // namespace

void SetEosTunnelConfig(const EosTunnelConfig& cfg) {
    InvalidateIni(g_eosTunnelCache);
    g_hasEosTunnelValid.store(false, std::memory_order_release);
    CreateDirectoryW(profiles::RootDir().c_str(), nullptr);
    const std::wstring pIni = Ini();
    WritePrivateProfileStringW(L"EosTunnel", L"TunnelMode", std::to_wstring((int)cfg.tunnelMode).c_str(), pIni.c_str());
    WritePrivateProfileStringW(L"EosTunnel", L"ProductId", FromUtf8(cfg.productId).c_str(), pIni.c_str());
    WritePrivateProfileStringW(L"EosTunnel", L"SandboxId", FromUtf8(cfg.sandboxId).c_str(), pIni.c_str());
    WritePrivateProfileStringW(L"EosTunnel", L"DeploymentId", FromUtf8(cfg.deploymentId).c_str(), pIni.c_str());
    WritePrivateProfileStringW(L"EosTunnel", L"ClientId", FromUtf8(cfg.clientId).c_str(), pIni.c_str());
    WritePrivateProfileStringW(L"EosTunnel", L"SdkPath", FromUtf8(cfg.sdkPath).c_str(), pIni.c_str());
    WritePrivateProfileStringW(L"EosTunnel", L"RoomCode", FromUtf8(cfg.roomCode).c_str(), pIni.c_str());
    WritePrivateProfileStringW(nullptr, nullptr, nullptr, pIni.c_str());

    const std::wstring cloudDir = profiles::RootDir() + L"\\Cloud";
    CreateDirectoryW(cloudDir.c_str(), nullptr);
    if (cfg.clientSecret.empty()) {
        DeleteFileW(EosSecretFile().c_str());
    } else {
        std::string blob;
        if (ProtectSecretDpapi(cfg.clientSecret, blob)) {
            std::ofstream f(EosSecretFile(), std::ios::binary | std::ios::trunc);
            if (f) f.write(blob.data(), (std::streamsize)blob.size());
        }
    }
}

std::string ResolveEosTunnelSdkPath(const EosTunnelConfig& cfg) {
    for (const std::string& cand : BuildEosSdkCandidates(cfg.sdkPath)) {
        if (FileExistsA(cand) && pe::IsGenuineEosSdkA(cand.c_str())) {
            return cand;
        }
    }
    return "";
}

bool HasConfiguredEosTunnel() {
    const ULONGLONG now = GetTickCount64();
    if (g_hasEosTunnelValid.load(std::memory_order_acquire) &&
        (now - g_hasEosTunnelTick.load(std::memory_order_acquire)) < 3000) {
        return g_hasEosTunnelCache.load(std::memory_order_acquire);
    }
    EosTunnelConfig cfg = GetEosTunnelConfig();
    bool ok = cfg.tunnelMode != OnlineTunnelMode::Steam &&
              !cfg.productId.empty() && !cfg.sandboxId.empty() &&
              !cfg.deploymentId.empty() && !cfg.clientId.empty() &&
              !cfg.clientSecret.empty() &&
              !ResolveEosTunnelSdkPath(cfg).empty();
    if (!cfg.clientSecret.empty()) SecureZeroMemory(cfg.clientSecret.data(), cfg.clientSecret.size());
    g_hasEosTunnelCache.store(ok, std::memory_order_release);
    g_hasEosTunnelTick.store(now, std::memory_order_release);
    g_hasEosTunnelValid.store(true, std::memory_order_release);
    return ok;
}

static std::string FindReFixIni() { std::wstring w = FindReFixIniPath(); return std::string(w.begin(), w.end()); }
} // namespace refix::overlay::settings

