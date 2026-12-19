// ReFix Manager: standalone native Win32 + DX11 + Dear ImGui desktop hub for scanning,
// deploying, visually editing ReFix.ini, uninstalling, and launching ReFix-managed games.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <windows.h>
#include <commdlg.h>
#include <shlobj.h>
#include <shellapi.h>
#include <dwmapi.h>
#include <d3d11.h>
#include <dxgi.h>

#include "../src/imgui/imgui.h"
#include "../src/imgui/imgui_impl_dx11.h"
#include "../src/imgui/imgui_impl_win32.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "comdlg32.lib")

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace fs = std::filesystem;

namespace {

// ---- Exact ReFix palette tokens from src/overlay/overlay_theme.h ----
constexpr ImU32 kColBackdrop    = IM_COL32(8, 11, 16, 255);
constexpr ImU32 kColPanel       = IM_COL32(18, 22, 29, 255);
constexpr ImU32 kColRaised      = IM_COL32(26, 31, 40, 255);
constexpr ImU32 kColRow         = IM_COL32(28, 34, 44, 255);
constexpr ImU32 kColRowHover    = IM_COL32(36, 43, 55, 255);
constexpr ImU32 kColFrame       = IM_COL32(10, 13, 18, 255);
constexpr ImU32 kColBorder      = IM_COL32(255, 255, 255, 24);
constexpr ImU32 kColBorderHi    = IM_COL32(255, 255, 255, 44);
constexpr ImU32 kColText        = IM_COL32(232, 237, 244, 255);
constexpr ImU32 kColMuted       = IM_COL32(140, 150, 165, 255);
constexpr ImU32 kColFaint       = IM_COL32(90, 100, 114, 255);
constexpr ImU32 kColAccent      = IM_COL32(43, 212, 164, 255);
constexpr ImU32 kColAccentHover = IM_COL32(72, 227, 182, 255);
constexpr ImU32 kColAccentInk   = IM_COL32(6, 37, 28, 255);
constexpr ImU32 kColAccentSoft  = IM_COL32(43, 212, 164, 36);
constexpr ImU32 kColAccentLine  = IM_COL32(43, 212, 164, 115);
constexpr ImU32 kColSecondary   = IM_COL32(90, 169, 255, 255);
constexpr ImU32 kColSecondSoft  = IM_COL32(90, 169, 255, 36);
constexpr ImU32 kColStar        = IM_COL32(255, 192, 70, 255);
constexpr ImU32 kColDanger      = IM_COL32(255, 107, 107, 255);
constexpr ImU32 kColDangerSoft  = IM_COL32(255, 107, 107, 36);
constexpr ImU32 kColSwitchOff   = IM_COL32(58, 66, 80, 255);

inline ImVec4 U32ToV4(ImU32 c) { return ImGui::ColorConvertU32ToFloat4(c); }

// ---- UTF-8 / UTF-16 helpers ----
std::wstring Widen(const std::string& s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    if (n <= 0) return L"";
    std::wstring w((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
}

std::string Narrow(const std::wstring& w) {
    if (w.empty()) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return "";
    std::string s((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}

std::string ToLowerAscii(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    }
    return s;
}

std::string Trim(const std::string& s) {
    size_t a = 0;
    while (a < s.size() && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    size_t b = s.size();
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    return s.substr(a, b - a);
}

// ---- i18n (EN default, ES for upstream compliance, ZH for user) ----
enum class UiLang { En = 0, Es = 1, Zh = 2 };
UiLang g_uiLang = UiLang::En;

const char* Tr(const char* en, const char* es, const char* zh) {
    if (g_uiLang == UiLang::Es) return es;
    if (g_uiLang == UiLang::Zh) return zh;
    return en;
}

const char* kSteamLangs[] = {
    "english", "schinese", "tchinese", "japanese", "koreana", "spanish",
    "french", "german", "italian", "russian", "brazilian", "portuguese",
    "polish", "turkish", "thai", "ukrainian"
};
constexpr int kSteamLangCount = (int)(sizeof(kSteamLangs) / sizeof(kSteamLangs[0]));

const char* kModeKeys[] = { "lan_mixed", "lan_offline", "valve", "photon" };
constexpr int kModeCount = 4;

const char* ModeDisplay(const std::string& key) {
    if (key == "lan_mixed" || key == "goldberg" || key == "mixed")
        return Tr("ReFix LAN (Mixed)", "ReFix LAN (Mixto)", "ReFix LAN (Mixed)");
    if (key == "lan_offline" || key == "lanoffline")
        return Tr("ReFix LAN (Pure Offline)", "ReFix LAN (Solo LAN)", "ReFix LAN (Pure Offline)");
    if (key == "valve")
        return Tr("ReFix Online (Steam / 480)", "ReFix Online (Steam / 480)", "ReFix Online (Steam / 480)");
    if (key == "photon")
        return Tr("ReFix Photon Proxy", "ReFix Photon Proxy", "ReFix Photon Proxy");
    return Tr("Not deployed (Original game files)", "Sin configurar (Archivos originales)", "未部署 (原版游戏文件)");
}

// ---- Data Models ----
struct IniConfig {
    std::string mode = "goldberg";
    std::string onlineServices = "off";
    std::string customBroadcasts;
    std::string realAppId = "480";
    std::string maskAppId = "480";
    std::string language = "english";
    std::string playerName = "Player";
    std::string identityMode = "auto";
    std::string steamId;
    bool overlayEnabled = true;
    bool blockSteamOverlay = true;
    int displayMode = 2;
    std::string dlcMode = "all";
    std::string eosMode = "auto";
    bool modsDevMode = false;
};

struct IniEntry {
    std::string section;
    std::string sectionLower;
    std::string key;
    std::string keyLower;
    std::string value;
    std::string comment;
    size_t lineIndex = 0;
};

struct DynamicIniDoc {
    std::vector<std::string> rawLines;
    std::vector<std::string> sectionOrder;
    std::vector<IniEntry> entries;
};

struct GlobalPreset {
    std::string mode = "lan_mixed";
    std::string language = "english";
    std::string playerName = "Player";
    std::string identityMode = "auto";
    std::string steamId;
    std::string overlayMode = "refix";
    std::string dlcMode = "all";
    bool firewall = true;
    std::string onlineServices = "auto";      // auto / on / off
    std::string customBroadcasts;
    std::string missingAppIdPolicy = "ask";   // ask / fallback_480
    // Advanced preset options (matching AutoDeploy.preset.example.bat)
    std::string lanPort = "47584";
    std::string arbitrationMode = "auto";     // auto / force_p2p / force_relay / force_lan / offline
    std::string internetAccess = "allow";     // allow / block
    std::string localIp;
    std::string networkAdapter;
    std::string defaultRegion = "sa";         // sa / us / eu / asia / jp / ru
    bool isolateSaves = true;
    bool firstRunDialog = true;
    bool overlaySounds = true;
    int overlayShortcut = 0;                  // 0=Shift+Tab .. 7=Insert
    int overlayOpenBehavior = 0;              // 0=Keep running, 1=Mute, 2=Pause
    bool enableIl2cppBridge = true;
    bool portableRuntime = true;
};

struct GameEntry {
    std::string name;
    std::string folder;
    std::string engine;
    std::string appId;
    std::string exeRel;
    std::vector<std::string> candidateExes;
    bool configured = false;
    std::string iniPath;
    std::string modeKey;
    IniConfig ini;
    ID3D11ShaderResourceView* iconSrv = nullptr;
    int iconW = 0;
    int iconH = 0;
    ImU32 badgeA = kColAccent;
    ImU32 badgeB = kColSecondary;
};

// ---- App State ----
ID3D11Device* g_dev = nullptr;
ID3D11DeviceContext* g_ctx = nullptr;
IDXGISwapChain* g_swap = nullptr;
ID3D11RenderTargetView* g_rtv = nullptr;
HWND g_hwnd = nullptr;
float g_dpiScale = 1.0f;
float g_fontScale = 1.0f;
bool g_fontRebuildNeeded = false;
ImFont* g_fontBody = nullptr;
ImFont* g_fontTitle = nullptr;
ImFont* g_fontHeading = nullptr;

std::wstring g_appDir;
std::wstring g_refixRoot;
std::wstring g_configPath;

bool g_onboarding = true;
int g_onboardingStep = 1; // 1 Welcome, 2 Roots, 3 Preset, 4 Scan
std::vector<std::string> g_roots;
std::map<std::string, std::string> g_exeOverrides;
std::map<std::string, std::string> g_appIdOverrides;
bool g_showAppIdPrompt = false;
bool g_showAdvancedPreset = false;
bool g_appIdPromptDeployAfter = false;
char g_appIdEditBuf[64] = {};
GlobalPreset g_preset;
std::vector<GameEntry> g_games;
int g_selectedIdx = -1;
int g_filter = 0; // 0 All, 1 Configured, 2 Unconfigured
char g_searchBuf[128] = {};
char g_newRootBuf[512] = {};

// Modals
bool g_showSettings = false;
bool g_showIniModal = false;
int g_iniTab = 0; // 0 Visual, 1 Raw
IniConfig g_iniDraft;
DynamicIniDoc g_iniDoc;
bool g_showIniAdvanced = false;
char g_iniSearchBuf[128] = {};
std::string g_iniRawCache;

bool g_showManualModal = false;
int g_manualModeIdx = 0;
int g_manualLangIdx = 0;
int g_manualOverlayIdx = 0;
int g_manualDlcIdx = 1;
char g_manualAppId[32] = {};

bool g_showRemoveConfirm = false;
bool g_showAddGameModal = false;
char g_addGameDirBuf[512] = {};

// Background task runner (deploy / uninstall)
struct BgTask {
    std::mutex mu;
    std::atomic<bool> running{ false };
    std::atomic<bool> finished{ false };
    bool visible = false;
    int exitCode = 0;
    std::string title;
    std::string log;
    std::thread worker;
} g_task;

// Toast message
std::string g_toastText;
double g_toastUntil = 0.0;
ImU32 g_toastCol = kColAccent;

void ShowToast(const std::string& msg, ImU32 col = kColAccent) {
    g_toastText = msg;
    g_toastCol = col;
    g_toastUntil = ImGui::GetTime() + 3.0;
}

// ---- Path & ReFix Tool Discovery ----
void InitAppPaths() {
    wchar_t buf[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, buf, MAX_PATH);
    fs::path exePath(buf);
    g_appDir = exePath.parent_path().wstring();
    g_configPath = (exePath.parent_path() / L"ReFixManager.ini").wstring();

    // Locate ReFix root containing bin\deploy_helper.ps1
    fs::path cur = exePath.parent_path();
    if (fs::exists(cur / L"bin" / L"deploy_helper.ps1")) {
        g_refixRoot = cur.wstring();
    } else if (fs::exists(cur.parent_path() / L"bin" / L"deploy_helper.ps1")) {
        g_refixRoot = cur.parent_path().wstring();
    } else {
        g_refixRoot = cur.wstring();
    }
}

// ---- Native Windows Folder & File Pickers ----
std::string BrowseForFolder(HWND owner, const wchar_t* title) {
    std::string result;
    IFileOpenDialog* pfd = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&pfd));
    if (SUCCEEDED(hr) && pfd) {
        DWORD opts = 0;
        pfd->GetOptions(&opts);
        pfd->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
        if (title) pfd->SetTitle(title);
        if (SUCCEEDED(pfd->Show(owner))) {
            IShellItem* psi = nullptr;
            if (SUCCEEDED(pfd->GetResult(&psi)) && psi) {
                PWSTR path = nullptr;
                if (SUCCEEDED(psi->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path) {
                    result = Narrow(path);
                    CoTaskMemFree(path);
                }
                psi->Release();
            }
        }
        pfd->Release();
    }
    return result;
}

std::string BrowseForExe(HWND owner, const std::string& initialDir) {
    wchar_t fileBuf[MAX_PATH] = {};
    std::wstring initW = Widen(initialDir);
    OPENFILENAMEW ofn = {};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = L"Executables (*.exe)\0*.exe\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = fileBuf;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrInitialDir = initW.empty() ? nullptr : initW.c_str();
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameW(&ofn)) return Narrow(fileBuf);
    return "";
}

// ---- Extract real Windows .exe icon into DX11 SRV ----
ID3D11ShaderResourceView* LoadExeIconTexture(const std::wstring& exePath, int& outW, int& outH) {
    if (!g_dev || exePath.empty()) return nullptr;
    SHFILEINFOW sfi = {};
    if (!SHGetFileInfoW(exePath.c_str(), 0, &sfi, sizeof(sfi), SHGFI_ICON | SHGFI_LARGEICON) || !sfi.hIcon) {
        return nullptr;
    }

    ICONINFO ii = {};
    if (!GetIconInfo(sfi.hIcon, &ii)) {
        DestroyIcon(sfi.hIcon);
        return nullptr;
    }

    BITMAP bm = {};
    GetObjectW(ii.hbmColor ? ii.hbmColor : ii.hbmMask, sizeof(bm), &bm);
    const int w = bm.bmWidth > 0 ? bm.bmWidth : 32;
    const int h = bm.bmHeight > 0 ? (ii.hbmColor ? bm.bmHeight : bm.bmHeight / 2) : 32;

    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h; // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    std::vector<uint8_t> pixels((size_t)w * (size_t)h * 4, 0);
    HDC hdc = GetDC(nullptr);
    HDC memdc = CreateCompatibleDC(hdc);
    void* bits = nullptr;
    HBITMAP dib = CreateDIBSection(memdc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (dib && bits) {
        HGDIOBJ old = SelectObject(memdc, dib);
        memset(bits, 0, (size_t)w * (size_t)h * 4);
        DrawIconEx(memdc, 0, 0, sfi.hIcon, w, h, 0, nullptr, DI_NORMAL);
        memcpy(pixels.data(), bits, pixels.size());
        SelectObject(memdc, old);
        DeleteObject(dib);
    }
    DeleteDC(memdc);
    ReleaseDC(nullptr, hdc);
    if (ii.hbmColor) DeleteObject(ii.hbmColor);
    if (ii.hbmMask) DeleteObject(ii.hbmMask);
    DestroyIcon(sfi.hIcon);

    // Convert BGRA -> RGBA and fix icons whose alpha channel is all zero
    bool anyAlpha = false;
    for (size_t i = 0; i < pixels.size(); i += 4) {
        std::swap(pixels[i], pixels[i + 2]);
        if (pixels[i + 3] != 0) anyAlpha = true;
    }
    if (!anyAlpha) {
        for (size_t i = 0; i < pixels.size(); i += 4) {
            if (pixels[i] || pixels[i + 1] || pixels[i + 2]) pixels[i + 3] = 255;
        }
    }

    D3D11_TEXTURE2D_DESC td = {};
    td.Width = (UINT)w;
    td.Height = (UINT)h;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_IMMUTABLE;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;

    D3D11_SUBRESOURCE_DATA sd = {};
    sd.pSysMem = pixels.data();
    sd.SysMemPitch = (UINT)(w * 4);

    ID3D11Texture2D* tex = nullptr;
    ID3D11ShaderResourceView* srv = nullptr;
    if (SUCCEEDED(g_dev->CreateTexture2D(&td, &sd, &tex)) && tex) {
        D3D11_SHADER_RESOURCE_VIEW_DESC srvd = {};
        srvd.Format = td.Format;
        srvd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        srvd.Texture2D.MipLevels = 1;
        g_dev->CreateShaderResourceView(tex, &srvd, &srv);
        tex->Release();
    }
    outW = w;
    outH = h;
    return srv;
}

void ReleaseGameIcons() {
    for (auto& g : g_games) {
        if (g.iconSrv) {
            g.iconSrv->Release();
            g.iconSrv = nullptr;
        }
    }
}

// ---- INI Read / Write (preserves untouched sections & comments) ----
IniConfig ParseReFixIni(const std::wstring& path) {
    IniConfig cfg;
    std::ifstream f(fs::path(path), std::ios::binary);
    if (!f) return cfg;
    std::string line, section;
    while (std::getline(f, line)) {
        std::string t = Trim(line);
        if (t.empty() || t[0] == ';' || t[0] == '#') continue;
        if (t.front() == '[' && t.back() == ']') {
            section = ToLowerAscii(Trim(t.substr(1, t.size() - 2)));
            continue;
        }
        size_t eq = t.find('=');
        if (eq == std::string::npos) continue;
        std::string k = ToLowerAscii(Trim(t.substr(0, eq)));
        std::string v = Trim(t.substr(eq + 1));
        if (section == "online") {
            if (k == "mode") cfg.mode = v;
        } else if (section == "network") {
            if (k == "mode" && cfg.mode == "goldberg") { /* network arbitration mode */ }
            else if (k == "onlineservices") cfg.onlineServices = v;
            else if (k == "custombroadcasts") cfg.customBroadcasts = v;
        } else if (section == "steam") {
            if (k == "realappid") cfg.realAppId = v;
            else if (k == "maskappid") cfg.maskAppId = v;
            else if (k == "language") cfg.language = v;
            else if (k == "playername") cfg.playerName = v;
            else if (k == "identitymode") cfg.identityMode = v;
            else if (k == "steamid") cfg.steamId = v;
            else if (k == "dlcs") cfg.dlcMode = v;
            else if (k == "onlineservices") cfg.onlineServices = v;
        } else if (section == "user") {
            if (k == "name" && !v.empty()) cfg.playerName = v;
            else if (k == "identitymode" && !v.empty()) cfg.identityMode = v;
            else if (k == "steamid") cfg.steamId = v;
        } else if (section == "overlay") {
            if (k == "enabled") cfg.overlayEnabled = (ToLowerAscii(v) == "true" || v == "1");
            else if (k == "blocksteamoverlay") cfg.blockSteamOverlay = (ToLowerAscii(v) == "true" || v == "1");
            else if (k == "displaymode") cfg.displayMode = std::clamp(atoi(v.c_str()), 0, 2);
        } else if (section == "dlc") {
            if (k == "dlcmode") cfg.dlcMode = v;
        } else if (section == "eos") {
            if (k == "mode") cfg.eosMode = v;
        } else if (section == "mods") {
            if (k == "devmode") cfg.modsDevMode = (ToLowerAscii(v) == "true" || v == "1");
        }
    }
    return cfg;
}

DynamicIniDoc LoadDynamicIni(const std::wstring& path) {
    DynamicIniDoc doc;
    std::ifstream f(fs::path(path), std::ios::binary);
    if (!f) return doc;
    std::string line, curSec, curSecLow, pendingComment;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        size_t idx = doc.rawLines.size();
        doc.rawLines.push_back(line);

        std::string t = Trim(line);
        if (t.empty()) {
            pendingComment.clear();
            continue;
        }
        if (t[0] == ';' || t[0] == '#') {
            std::string c = Trim(t.substr(1));
            if (!c.empty() && c.find("====") == std::string::npos) {
                if (!pendingComment.empty()) pendingComment += "\n";
                pendingComment += c;
            }
            continue;
        }
        if (t.front() == '[' && t.back() == ']') {
            curSec = Trim(t.substr(1, t.size() - 2));
            curSecLow = ToLowerAscii(curSec);
            pendingComment.clear();
            if (std::find(doc.sectionOrder.begin(), doc.sectionOrder.end(), curSec) == doc.sectionOrder.end()) {
                doc.sectionOrder.push_back(curSec);
            }
            continue;
        }
        size_t eq = t.find('=');
        if (eq == std::string::npos) {
            pendingComment.clear();
            continue;
        }
        IniEntry e;
        e.section = curSec;
        e.sectionLower = curSecLow;
        e.key = Trim(t.substr(0, eq));
        e.keyLower = ToLowerAscii(e.key);
        e.value = Trim(t.substr(eq + 1));
        e.comment = pendingComment;
        e.lineIndex = idx;
        doc.entries.push_back(std::move(e));
        pendingComment.clear();
    }
    return doc;
}

std::string SerializeDynamicIni(const DynamicIniDoc& doc) {
    std::vector<std::string> lines = doc.rawLines;
    for (const auto& e : doc.entries) {
        if (e.lineIndex < lines.size()) {
            lines[e.lineIndex] = e.key + " = " + e.value;
        }
    }
    std::string out;
    for (const auto& l : lines) {
        out += l;
        out += "\r\n";
    }
    return out;
}

bool WriteDynamicIni(const std::wstring& path, const DynamicIniDoc& doc) {
    std::string merged = SerializeDynamicIni(doc);
    std::ofstream out(fs::path(path), std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out.write(merged.data(), (std::streamsize)merged.size());
    return out.good();
}

std::string MergeReFixIniText(const std::wstring& existingPath, const IniConfig& cfg) {
    std::map<std::string, std::map<std::string, std::pair<std::string, std::string>>> updates;
    updates["network"]["onlineservices"]   = { "OnlineServices", cfg.onlineServices };
    updates["network"]["custombroadcasts"] = { "CustomBroadcasts", cfg.customBroadcasts };
    updates["steam"]["realappid"]          = { "RealAppId", cfg.realAppId };
    updates["steam"]["maskappid"]          = { "MaskAppId", cfg.maskAppId };
    updates["steam"]["language"]           = { "Language", cfg.language };
    updates["steam"]["playername"]         = { "PlayerName", cfg.playerName };
    updates["steam"]["identitymode"]       = { "IdentityMode", cfg.identityMode };
    updates["steam"]["steamid"]            = { "SteamId", cfg.steamId };
    updates["overlay"]["enabled"]          = { "Enabled", cfg.overlayEnabled ? "true" : "false" };
    updates["overlay"]["blocksteamoverlay"]= { "BlockSteamOverlay", cfg.blockSteamOverlay ? "true" : "false" };
    updates["overlay"]["displaymode"]      = { "DisplayMode", std::to_string(cfg.displayMode) };
    updates["dlc"]["dlcmode"]              = { "DLCMode", cfg.dlcMode };
    updates["eos"]["mode"]                 = { "Mode", cfg.eosMode };
    updates["mods"]["devmode"]             = { "DevMode", cfg.modsDevMode ? "true" : "false" };

    std::map<std::string, std::map<std::string, bool>> written;
    std::vector<std::string> outLines;

    std::ifstream in(fs::path(existingPath), std::ios::binary);
    std::string line, curSec;
    auto flushSection = [&](const std::string& sec) {
        auto it = updates.find(sec);
        if (it == updates.end()) return;
        for (const auto& kv : it->second) {
            if (!written[sec][kv.first]) {
                outLines.push_back(kv.second.first + " = " + kv.second.second);
                written[sec][kv.first] = true;
            }
        }
    };

    if (in) {
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            std::string t = Trim(line);
            if (!t.empty() && t.front() == '[' && t.back() == ']') {
                if (!curSec.empty()) flushSection(curSec);
                curSec = ToLowerAscii(Trim(t.substr(1, t.size() - 2)));
                outLines.push_back(line);
                continue;
            }
            if (!t.empty() && t[0] != ';' && t[0] != '#') {
                size_t eq = t.find('=');
                if (eq != std::string::npos) {
                    std::string kl = ToLowerAscii(Trim(t.substr(0, eq)));
                    auto sit = updates.find(curSec);
                    if (sit != updates.end()) {
                        auto kit = sit->second.find(kl);
                        if (kit != sit->second.end()) {
                            outLines.push_back(kit->second.first + " = " + kit->second.second);
                            written[curSec][kl] = true;
                            continue;
                        }
                    }
                }
            }
            outLines.push_back(line);
        }
        if (!curSec.empty()) flushSection(curSec);
    }

    const std::pair<std::string, std::string> secOrder[] = {
        { "network", "Network" }, { "steam", "Steam" }, { "overlay", "Overlay" },
        { "dlc", "DLC" }, { "eos", "EOS" }, { "mods", "Mods" }
    };
    for (const auto& sp : secOrder) {
        bool needHeader = false;
        for (const auto& kv : updates[sp.first]) {
            if (!written[sp.first][kv.first]) { needHeader = true; break; }
        }
        if (needHeader) {
            if (!outLines.empty() && !outLines.back().empty()) outLines.push_back("");
            outLines.push_back("[" + sp.second + "]");
            flushSection(sp.first);
        }
    }

    std::ostringstream oss;
    for (const auto& l : outLines) oss << l << "\r\n";
    return oss.str();
}

bool WriteReFixIni(const std::wstring& path, const IniConfig& cfg) {
    std::string content = MergeReFixIniText(path, cfg);
    std::ofstream out(fs::path(path), std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out.write(content.data(), (std::streamsize)content.size());
    return out.good();
}

// ---- Manager Persistent Settings (ReFixManager.ini) ----
void SaveManagerConfig() {
    std::ofstream f(fs::path(g_configPath), std::ios::binary | std::ios::trunc);
    if (!f) return;
    f << "[Manager]\r\n";
    f << "OnboardingDone=" << (g_onboarding ? "0" : "1") << "\r\n";
    f << "UiLang=" << (g_uiLang == UiLang::Es ? "es" : g_uiLang == UiLang::Zh ? "zh" : "en") << "\r\n";
    f << "FontScale=" << g_fontScale << "\r\n";
    f << "Roots=";
    for (size_t i = 0; i < g_roots.size(); ++i) {
        if (i) f << "|";
        f << g_roots[i];
    }
    f << "\r\n\r\n[Preset]\r\n";
    f << "Mode=" << g_preset.mode << "\r\n";
    f << "Language=" << g_preset.language << "\r\n";
    f << "PlayerName=" << g_preset.playerName << "\r\n";
    f << "IdentityMode=" << g_preset.identityMode << "\r\n";
    f << "SteamId=" << g_preset.steamId << "\r\n";
    f << "OverlayMode=" << g_preset.overlayMode << "\r\n";
    f << "DLCMode=" << g_preset.dlcMode << "\r\n";
    f << "Firewall=" << (g_preset.firewall ? "1" : "0") << "\r\n";
    f << "OnlineServices=" << g_preset.onlineServices << "\r\n";
    f << "CustomBroadcasts=" << g_preset.customBroadcasts << "\r\n";
    f << "MissingAppIdPolicy=" << g_preset.missingAppIdPolicy << "\r\n";
    f << "LanPort=" << g_preset.lanPort << "\r\n";
    f << "ArbitrationMode=" << g_preset.arbitrationMode << "\r\n";
    f << "InternetAccess=" << g_preset.internetAccess << "\r\n";
    f << "LocalIP=" << g_preset.localIp << "\r\n";
    f << "NetworkAdapter=" << g_preset.networkAdapter << "\r\n";
    f << "DefaultRegion=" << g_preset.defaultRegion << "\r\n";
    f << "IsolateSaves=" << (g_preset.isolateSaves ? "1" : "0") << "\r\n";
    f << "FirstRunDialog=" << (g_preset.firstRunDialog ? "1" : "0") << "\r\n";
    f << "OverlaySounds=" << (g_preset.overlaySounds ? "1" : "0") << "\r\n";
    f << "OverlayShortcut=" << g_preset.overlayShortcut << "\r\n";
    f << "OverlayOpenBehavior=" << g_preset.overlayOpenBehavior << "\r\n";
    f << "EnableIL2CPPBridge=" << (g_preset.enableIl2cppBridge ? "1" : "0") << "\r\n";
    f << "PortableRuntime=" << (g_preset.portableRuntime ? "1" : "0") << "\r\n";
    if (!g_exeOverrides.empty()) {
        f << "\r\n[ExeOverrides]\r\n";
        for (const auto& kv : g_exeOverrides) f << kv.first << "=" << kv.second << "\r\n";
    }
    if (!g_appIdOverrides.empty()) {
        f << "\r\n[AppIdOverrides]\r\n";
        for (const auto& kv : g_appIdOverrides) f << kv.first << "=" << kv.second << "\r\n";
    }
}

void LoadManagerConfig() {
    std::ifstream f(fs::path(g_configPath), std::ios::binary);
    if (!f) {
        g_onboarding = true;
        g_onboardingStep = 1;
        return;
    }
    std::string line, sec;
    while (std::getline(f, line)) {
        std::string t = Trim(line);
        if (t.empty() || t[0] == ';') continue;
        if (t.front() == '[' && t.back() == ']') {
            sec = ToLowerAscii(Trim(t.substr(1, t.size() - 2)));
            continue;
        }
        size_t eq = t.find('=');
        if (eq == std::string::npos) continue;
        std::string k = Trim(t.substr(0, eq));
        std::string kl = ToLowerAscii(k);
        std::string v = Trim(t.substr(eq + 1));
        if (sec == "manager") {
            if (kl == "onboardingdone") g_onboarding = (v != "1");
            else if (kl == "uilang") g_uiLang = (v == "es") ? UiLang::Es : (v == "zh") ? UiLang::Zh : UiLang::En;
            else if (kl == "fontscale") {
                float fsVal = (float)atof(v.c_str());
                if (fsVal >= 0.8f && fsVal <= 1.5f) g_fontScale = fsVal;
            }
            else if (kl == "roots") {
                g_roots.clear();
                std::stringstream ss(v);
                std::string item;
                while (std::getline(ss, item, '|')) {
                    std::string tr = Trim(item);
                    if (!tr.empty()) g_roots.push_back(tr);
                }
            }
        } else if (sec == "preset") {
            if (kl == "mode") g_preset.mode = v;
            else if (kl == "language") g_preset.language = v;
            else if (kl == "playername") g_preset.playerName = v;
            else if (kl == "identitymode") g_preset.identityMode = v;
            else if (kl == "steamid") g_preset.steamId = v;
            else if (kl == "overlaymode") g_preset.overlayMode = v;
            else if (kl == "dlcmode") g_preset.dlcMode = v;
            else if (kl == "firewall") g_preset.firewall = (v == "1" || ToLowerAscii(v) == "true");
            else if (kl == "onlineservices") g_preset.onlineServices = v;
            else if (kl == "custombroadcasts") g_preset.customBroadcasts = v;
            else if (kl == "missingappidpolicy") g_preset.missingAppIdPolicy = (v == "fallback_480") ? "fallback_480" : "ask";
            else if (kl == "lanport" && !v.empty()) g_preset.lanPort = v;
            else if (kl == "arbitrationmode" && !v.empty()) g_preset.arbitrationMode = v;
            else if (kl == "internetaccess" && !v.empty()) g_preset.internetAccess = v;
            else if (kl == "localip") g_preset.localIp = v;
            else if (kl == "networkadapter") g_preset.networkAdapter = v;
            else if (kl == "defaultregion" && !v.empty()) g_preset.defaultRegion = v;
            else if (kl == "isolatesaves") g_preset.isolateSaves = (v == "1" || ToLowerAscii(v) == "true");
            else if (kl == "firstrundialog") g_preset.firstRunDialog = (v == "1" || ToLowerAscii(v) == "true");
            else if (kl == "overlaysounds") g_preset.overlaySounds = (v == "1" || ToLowerAscii(v) == "true");
            else if (kl == "overlayshortcut") g_preset.overlayShortcut = std::clamp(atoi(v.c_str()), 0, 7);
            else if (kl == "overlayopenbehavior") g_preset.overlayOpenBehavior = std::clamp(atoi(v.c_str()), 0, 2);
            else if (kl == "enableil2cppbridge") g_preset.enableIl2cppBridge = (v == "1" || ToLowerAscii(v) == "true");
            else if (kl == "portableruntime") g_preset.portableRuntime = (v == "1" || ToLowerAscii(v) == "true" || ToLowerAscii(v) == "y");
        } else if (sec == "exeoverrides") {
            g_exeOverrides[k] = v;
        } else if (sec == "appidoverrides") {
            g_appIdOverrides[k] = v;
        }
    }
}

// ---- Real Game Directory Scanner ----
bool IsNoiseExe(const std::string& lowerName) {
    const char* bad[] = {
        "unitycrashhandler", "crashreport", "unins", "setup", "redist",
        "vcredist", "dxsetup", "ueprereq", "easyanticheat", "refix", "start_protected_game"
    };
    for (const char* b : bad) {
        if (lowerName.find(b) != std::string::npos) return true;
    }
    return false;
}

std::string DetectEngine(const fs::path& dir) {
    std::error_code ec;
    if (fs::exists(dir / L"UnityPlayer.dll", ec)) return "Unity";
    if (fs::exists(dir / L"Engine" / L"Binaries", ec)) return "Unreal Engine";
    for (const auto& entry : fs::directory_iterator(dir, ec)) {
        if (entry.is_directory(ec)) {
            std::string n = Narrow(entry.path().filename().wstring());
            if (n.size() > 5 && ToLowerAscii(n.substr(n.size() - 5)) == "_data" &&
                fs::exists(entry.path() / L"Managed", ec)) {
                return "Unity";
            }
        } else if (entry.is_regular_file(ec)) {
            std::string ext = ToLowerAscii(Narrow(entry.path().extension().wstring()));
            if (ext == ".pck") return "Godot";
        }
    }
    return "Native";
}

std::string FindReFixIniInGame(const fs::path& gameDir, const fs::path& exeFull) {
    std::error_code ec;
    if (!exeFull.empty() && fs::exists(exeFull.parent_path() / L"ReFix.ini", ec)) {
        return Narrow((exeFull.parent_path() / L"ReFix.ini").wstring());
    }
    if (fs::exists(gameDir / L"ReFix.ini", ec)) {
        return Narrow((gameDir / L"ReFix.ini").wstring());
    }
    // Check 2 levels deep (Unreal Binaries/Win64)
    for (const auto& e1 : fs::directory_iterator(gameDir, ec)) {
        if (!e1.is_directory(ec)) continue;
        fs::path cand = e1.path() / L"Binaries" / L"Win64" / L"ReFix.ini";
        if (fs::exists(cand, ec)) return Narrow(cand.wstring());
    }
    return "";
}

bool IsAllDigits(const std::string& s) {
    if (s.empty()) return false;
    for (unsigned char c : s) {
        if (c < '0' || c > '9') return false;
    }
    return true;
}

std::string UrlEncodeQuery(const std::string& s) {
    std::string out;
    const char* hex = "0123456789ABCDEF";
    for (unsigned char c : s) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.') {
            out.push_back((char)c);
        } else if (c == ' ') {
            out.push_back('+');
        } else {
            out.push_back('%');
            out.push_back(hex[(c >> 4) & 0xF]);
            out.push_back(hex[c & 0xF]);
        }
    }
    return out;
}

std::string ExtractAcfValue(const std::string& line, const char* keyLower) {
    // Matches lines like:    "appid"    "268910"
    size_t q1 = line.find('"');
    if (q1 == std::string::npos) return "";
    size_t q2 = line.find('"', q1 + 1);
    if (q2 == std::string::npos) return "";
    std::string k = ToLowerAscii(line.substr(q1 + 1, q2 - q1 - 1));
    if (k != keyLower) return "";
    size_t q3 = line.find('"', q2 + 1);
    if (q3 == std::string::npos) return "";
    size_t q4 = line.find('"', q3 + 1);
    if (q4 == std::string::npos) return "";
    return Trim(line.substr(q3 + 1, q4 - q3 - 1));
}

std::map<std::string, std::string> BuildSteamManifestAppIdMap(const fs::path& rootPath) {
    std::map<std::string, std::string> out;
    std::error_code ec;
    std::vector<fs::path> searchDirs;
    if (rootPath.has_parent_path()) searchDirs.push_back(rootPath.parent_path());
    searchDirs.push_back(rootPath);

    for (const auto& dir : searchDirs) {
        if (!fs::exists(dir, ec) || !fs::is_directory(dir, ec)) continue;
        for (const auto& entry : fs::directory_iterator(dir, ec)) {
            if (!entry.is_regular_file(ec)) continue;
            std::string fn = ToLowerAscii(Narrow(entry.path().filename().wstring()));
            if (fn.rfind("appmanifest_", 0) != 0 || fn.size() < 17 || fn.substr(fn.size() - 4) != ".acf") continue;
            std::ifstream f(entry.path(), std::ios::binary);
            if (!f) continue;
            std::string line, appId, installDir;
            while (std::getline(f, line)) {
                if (appId.empty()) appId = ExtractAcfValue(line, "appid");
                if (installDir.empty()) installDir = ExtractAcfValue(line, "installdir");
                if (!appId.empty() && !installDir.empty()) break;
            }
            if (IsAllDigits(appId) && !installDir.empty()) {
                out[ToLowerAscii(installDir)] = appId;
            }
        }
    }
    return out;
}

std::string ReadSteamAppIdTxt(const fs::path& gameDir, const fs::path& exeFull) {
    std::error_code ec;
    fs::path exeDir = exeFull.empty() ? fs::path() : exeFull.parent_path();
    fs::path cands[] = {
        exeDir.empty() ? fs::path() : (exeDir / L"steam_appid.txt"),
        gameDir / L"steam_appid.txt",
        exeDir.empty() ? fs::path() : (exeDir / L"steam_settings" / L"steam_appid.txt"),
        gameDir / L"steam_settings" / L"steam_appid.txt"
    };
    for (const auto& p : cands) {
        if (p.empty() || !fs::exists(p, ec)) continue;
        std::ifstream f(p);
        std::string s;
        if (std::getline(f, s)) {
            s = Trim(s);
            if (IsAllDigits(s)) return s;
        }
    }
    // Check steam_emu.ini if present
    fs::path emuCands[] = {
        exeDir.empty() ? fs::path() : (exeDir / L"steam_emu.ini"),
        gameDir / L"steam_emu.ini"
    };
    for (const auto& p : emuCands) {
        if (p.empty() || !fs::exists(p, ec)) continue;
        std::ifstream f(p);
        std::string line;
        while (std::getline(f, line)) {
            std::string t = Trim(line);
            size_t eq = t.find('=');
            if (eq == std::string::npos) continue;
            if (ToLowerAscii(Trim(t.substr(0, eq))) == "appid") {
                std::string val = Trim(t.substr(eq + 1));
                if (IsAllDigits(val)) return val;
            }
        }
    }
    return "";
}

GameEntry ScanSingleGameFolder(const fs::path& folder, const std::map<std::string, std::string>& manifestMap) {
    GameEntry g;
    g.name = Narrow(folder.filename().wstring());
    g.folder = Narrow(folder.wstring());
    g.engine = DetectEngine(folder);

    static const ImU32 kGradPairs[][2] = {
        { IM_COL32(43, 212, 164, 255), IM_COL32(27, 138, 107, 255) },
        { IM_COL32(255, 107, 107, 255), IM_COL32(196, 69, 105, 255) },
        { IM_COL32(90, 169, 255, 255), IM_COL32(56, 103, 214, 255) },
        { IM_COL32(247, 151, 30, 255), IM_COL32(192, 57, 43, 255) },
        { IM_COL32(161, 140, 209, 255), IM_COL32(108, 92, 231, 255) }
    };
    size_t h = 0;
    for (char c : g.name) h = h * 31 + (unsigned char)c;
    g.badgeA = kGradPairs[h % 5][0];
    g.badgeB = kGradPairs[h % 5][1];

    struct ExeCand { std::string rel; uint64_t size; int score; };
    std::vector<ExeCand> cands;
    std::error_code ec;

    auto considerExe = [&](const fs::path& p, int bonus) {
        if (!fs::is_regular_file(p, ec)) return;
        std::string ext = ToLowerAscii(Narrow(p.extension().wstring()));
        if (ext != ".exe") return;
        std::string fn = ToLowerAscii(Narrow(p.filename().wstring()));
        std::string rel = Narrow(fs::relative(p, folder, ec).wstring());
        uint64_t sz = fs::file_size(p, ec);
        int sc = bonus;
        if (IsNoiseExe(fn)) sc -= 100;
        if (fn.find("shipping") != std::string::npos) sc += 40;
        cands.push_back({ rel, sz, sc });
    };

    for (const auto& entry : fs::directory_iterator(folder, ec)) {
        if (entry.is_regular_file(ec)) {
            considerExe(entry.path(), 10);
        } else if (entry.is_directory(ec)) {
            fs::path win64 = entry.path() / L"Binaries" / L"Win64";
            if (fs::exists(win64, ec)) {
                for (const auto& sub : fs::directory_iterator(win64, ec)) considerExe(sub.path(), 30);
            }
        }
    }

    std::sort(cands.begin(), cands.end(), [](const ExeCand& a, const ExeCand& b) {
        if (a.score != b.score) return a.score > b.score;
        return a.size > b.size;
    });

    for (const auto& c : cands) g.candidateExes.push_back(c.rel);
    auto ov = g_exeOverrides.find(g.folder);
    if (ov != g_exeOverrides.end() && !ov->second.empty()) {
        g.exeRel = ov->second;
        if (std::find(g.candidateExes.begin(), g.candidateExes.end(), g.exeRel) == g.candidateExes.end()) {
            g.candidateExes.insert(g.candidateExes.begin(), g.exeRel);
        }
    } else if (!g.candidateExes.empty()) {
        g.exeRel = g.candidateExes.front();
    }

    fs::path exeFull = g.exeRel.empty() ? fs::path() : (folder / Widen(g.exeRel));
    if (!exeFull.empty() && fs::exists(exeFull, ec)) {
        g.iconSrv = LoadExeIconTexture(exeFull.wstring(), g.iconW, g.iconH);
    }

    g.iniPath = FindReFixIniInGame(folder, exeFull);
    if (!g.iniPath.empty()) {
        g.configured = true;
        g.ini = ParseReFixIni(Widen(g.iniPath));
        g.appId = g.ini.realAppId.empty() ? "480" : g.ini.realAppId;
        if (g.ini.mode == "valve") g.modeKey = "valve";
        else if (g.ini.mode == "photon") g.modeKey = "photon";
        else g.modeKey = (ToLowerAscii(g.ini.onlineServices) == "off" && ToLowerAscii(g.ini.eosMode) == "offline") ? "lan_offline" : "lan_mixed";
    } else {
        auto ovId = g_appIdOverrides.find(g.folder);
        if (ovId != g_appIdOverrides.end() && IsAllDigits(ovId->second)) {
            g.appId = ovId->second;
        } else {
            auto mfIt = manifestMap.find(ToLowerAscii(g.name));
            if (mfIt != manifestMap.end()) {
                g.appId = mfIt->second;
            } else {
                std::string txtId = ReadSteamAppIdTxt(folder, exeFull);
                if (!txtId.empty()) g.appId = txtId;
            }
        }
    }

    return g;
}

void ScanAllGames(bool preserveSelection = true) {
    std::string prevFolder = (preserveSelection && g_selectedIdx >= 0 && g_selectedIdx < (int)g_games.size())
        ? g_games[g_selectedIdx].folder : "";

    ReleaseGameIcons();
    g_games.clear();

    std::error_code ec;
    for (const auto& rootStr : g_roots) {
        fs::path rootPath(Widen(rootStr));
        if (!fs::exists(rootPath, ec) || !fs::is_directory(rootPath, ec)) continue;
        std::map<std::string, std::string> manifestMap = BuildSteamManifestAppIdMap(rootPath);
        for (const auto& entry : fs::directory_iterator(rootPath, ec)) {
            if (!entry.is_directory(ec)) continue;
            std::string fn = Narrow(entry.path().filename().wstring());
            if (fn.empty() || fn[0] == '.') continue;
            GameEntry g = ScanSingleGameFolder(entry.path(), manifestMap);
            if (!g.candidateExes.empty() || g.configured) {
                g_games.push_back(std::move(g));
            }
        }
    }

    std::sort(g_games.begin(), g_games.end(), [](const GameEntry& a, const GameEntry& b) {
        return ToLowerAscii(a.name) < ToLowerAscii(b.name);
    });

    g_selectedIdx = -1;
    if (!prevFolder.empty()) {
        for (int i = 0; i < (int)g_games.size(); ++i) {
            if (g_games[i].folder == prevFolder) { g_selectedIdx = i; break; }
        }
    }
}

// ---- Background Process Runner (deploy_helper.ps1 / Uninstall_ReFix.bat) ----
void StartBackgroundCommand(const std::string& title, const std::wstring& cmdLine,
                            const std::map<std::wstring, std::wstring>& extraEnv) {
    if (g_task.running.load()) return;
    if (g_task.worker.joinable()) g_task.worker.join();

    {
        std::lock_guard<std::mutex> lk(g_task.mu);
        g_task.title = title;
        g_task.log.clear();
        g_task.exitCode = 0;
        g_task.visible = true;
    }
    g_task.running.store(true);
    g_task.finished.store(false);

    g_task.worker = std::thread([cmdLine, extraEnv]() {
        // Build environment block inheriting current process env + extraEnv
        std::map<std::wstring, std::wstring> envMap;
        LPWCH envStrings = GetEnvironmentStringsW();
        if (envStrings) {
            for (LPWCH p = envStrings; *p; p += wcslen(p) + 1) {
                std::wstring entry(p);
                size_t eq = entry.find(L'=');
                if (eq != std::wstring::npos && eq > 0) {
                    envMap[entry.substr(0, eq)] = entry.substr(eq + 1);
                }
            }
            FreeEnvironmentStringsW(envStrings);
        }
        for (const auto& kv : extraEnv) envMap[kv.first] = kv.second;

        std::wstring envBlock;
        for (const auto& kv : envMap) {
            envBlock += kv.first + L"=" + kv.second;
            envBlock.push_back(L'\0');
        }
        envBlock.push_back(L'\0');

        SECURITY_ATTRIBUTES sa = { sizeof(sa), nullptr, TRUE };
        HANDLE hRead = nullptr, hWrite = nullptr;
        CreatePipe(&hRead, &hWrite, &sa, 0);
        SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);

        STARTUPINFOW si = {};
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
        si.hStdOutput = hWrite;
        si.hStdError = hWrite;
        si.wShowWindow = SW_HIDE;

        PROCESS_INFORMATION pi = {};
        std::wstring mutableCmd = cmdLine;
        BOOL ok = CreateProcessW(
            nullptr, mutableCmd.data(), nullptr, nullptr, TRUE,
            CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT,
            envBlock.data(), g_refixRoot.c_str(), &si, &pi);
        CloseHandle(hWrite);

        if (!ok) {
            std::lock_guard<std::mutex> lk(g_task.mu);
            g_task.log += "[ERROR] Failed to launch process.\n";
            g_task.exitCode = -1;
            CloseHandle(hRead);
            g_task.running.store(false);
            g_task.finished.store(true);
            return;
        }

        char buf[1024];
        DWORD readBytes = 0;
        while (ReadFile(hRead, buf, sizeof(buf) - 1, &readBytes, nullptr) && readBytes > 0) {
            buf[readBytes] = '\0';
            std::lock_guard<std::mutex> lk(g_task.mu);
            g_task.log.append(buf, readBytes);
        }
        CloseHandle(hRead);
        WaitForSingleObject(pi.hProcess, INFINITE);
        DWORD code = 0;
        GetExitCodeProcess(pi.hProcess, &code);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);

        {
            std::lock_guard<std::mutex> lk(g_task.mu);
            g_task.exitCode = (int)code;
        }
        g_task.running.store(false);
        g_task.finished.store(true);
    });
}

void RunDeployForGame(const GameEntry& game, const std::string& mode, const std::string& appId,
                      const std::string& lang, const std::string& overlayMode, const std::string& dlcMode) {
    fs::path helper = fs::path(g_refixRoot) / L"bin" / L"deploy_helper.ps1";
    if (!fs::exists(helper)) {
        ShowToast(Tr("bin/deploy_helper.ps1 not found next to ReFixManager.exe",
                     "No se encontro bin/deploy_helper.ps1",
                     "未找到 bin/deploy_helper.ps1，请将 ReFixManager.exe 放在 ReFix 根目录"), kColDanger);
        return;
    }

    // Map UI mode key to canonical deploy_helper.ps1 -OnlineMode value
    std::string helperMode = "goldberg";
    if (mode == "lan_offline" || mode == "lanoffline") helperMode = "lanoffline";
    else if (mode == "valve") helperMode = "valve";
    else if (mode == "photon") helperMode = "photon";
    else helperMode = "goldberg"; // lan_mixed / goldberg / mixed

    std::string finalAppId = appId.empty() ? "480" : appId;
    fs::path exeFull = game.exeRel.empty() ? fs::path(Widen(game.folder)) : (fs::path(Widen(game.folder)) / Widen(game.exeRel));
    std::wstring exeDir = game.exeRel.empty() ? Widen(game.folder) : exeFull.parent_path().wstring();

    std::wstring cmd = L"powershell.exe -NoProfile -ExecutionPolicy Bypass -File \"" + helper.wstring() + L"\""
        + L" -TargetDir \"" + Widen(game.folder) + L"\""
        + L" -BinDir \"" + (fs::path(g_refixRoot) / L"bin").wstring() + L"\""
        + L" -ExeDir \"" + exeDir + L"\""
        + L" -OnlineMode \"" + Widen(helperMode) + L"\""
        + L" -GameName \"" + Widen(game.name) + L"\""
        + L" -UserName \"" + Widen(g_preset.playerName) + L"\""
        + L" -RealAppId \"" + Widen(finalAppId) + L"\""
        + L" -Language \"" + Widen(lang) + L"\""
        + L" -OverlayMode \"" + Widen(overlayMode) + L"\""
        + L" -DLCMode \"" + Widen(dlcMode) + L"\"";
    if (g_preset.identityMode == "fixed" && !g_preset.steamId.empty())
        cmd += L" -SteamId \"" + Widen(g_preset.steamId) + L"\"";
    if (!g_preset.customBroadcasts.empty())
        cmd += L" -CustomBroadcasts \"" + Widen(g_preset.customBroadcasts) + L"\"";
    if (!g_preset.lanPort.empty())
        cmd += L" -ListenPort \"" + Widen(g_preset.lanPort) + L"\"";
    if (!g_preset.arbitrationMode.empty())
        cmd += L" -ArbitrationMode \"" + Widen(g_preset.arbitrationMode) + L"\"";
    if (!g_preset.defaultRegion.empty())
        cmd += L" -DefaultRegion \"" + Widen(g_preset.defaultRegion) + L"\"";
    cmd += L" -PortableRuntime \"" + std::wstring(g_preset.portableRuntime ? L"Y" : L"N") + L"\"";
    if (!g_preset.networkAdapter.empty())
        cmd += L" -NetworkAdapter \"" + Widen(g_preset.networkAdapter) + L"\"";

    std::map<std::wstring, std::wstring> env;
    env[L"REFIX_NON_INTERACTIVE"] = L"1";
    env[L"REFIX_ONLINE_MODE"] = Widen(helperMode);
    env[L"REFIX_LANGUAGE"] = Widen(lang);
    env[L"REFIX_REAL_APPID"] = Widen(finalAppId);
    env[L"REFIX_OVERLAY_MODE"] = Widen(overlayMode);
    env[L"REFIX_DLC_MODE"] = Widen(dlcMode);
    env[L"REFIX_FIREWALL"] = g_preset.firewall ? L"Y" : L"N";
    env[L"REFIX_USERNAME"] = Widen(g_preset.playerName);
    env[L"REFIX_IDENTITY_MODE"] = Widen(g_preset.identityMode);
    if (g_preset.identityMode == "fixed" && !g_preset.steamId.empty()) {
        env[L"REFIX_STEAM_ID"] = Widen(g_preset.steamId);
        env[L"REFIX_STEAMID"] = Widen(g_preset.steamId);
    }
    if (!g_preset.customBroadcasts.empty()) env[L"REFIX_CUSTOM_BROADCASTS"] = Widen(g_preset.customBroadcasts);
    env[L"REFIX_LISTEN_PORT"] = Widen(g_preset.lanPort.empty() ? "47584" : g_preset.lanPort);
    env[L"REFIX_LAN_PORT"] = env[L"REFIX_LISTEN_PORT"];
    env[L"REFIX_ARBITRATION_MODE"] = Widen(g_preset.arbitrationMode);
    env[L"REFIX_DEFAULT_REGION"] = Widen(g_preset.defaultRegion);
    env[L"REFIX_PORTABLE_RUNTIME"] = g_preset.portableRuntime ? L"Y" : L"N";
    env[L"REFIX_ISOLATE_SAVES"] = g_preset.isolateSaves ? L"true" : L"false";
    env[L"REFIX_INTERNET_ACCESS"] = Widen(g_preset.internetAccess);
    if (!g_preset.localIp.empty()) env[L"REFIX_LOCAL_IP"] = Widen(g_preset.localIp);
    if (!g_preset.networkAdapter.empty()) env[L"REFIX_DEPLOY_NETWORK_ADAPTER"] = Widen(g_preset.networkAdapter);
    env[L"REFIX_FIRST_RUN_DIALOG"] = g_preset.firstRunDialog ? L"true" : L"false";
    env[L"REFIX_OVERLAY_SOUNDS"] = g_preset.overlaySounds ? L"true" : L"false";
    env[L"REFIX_OVERLAY_SHORTCUT"] = std::to_wstring(g_preset.overlayShortcut);
    env[L"REFIX_OVERLAY_OPEN_BEHAVIOR"] = std::to_wstring(g_preset.overlayOpenBehavior);
    env[L"REFIX_ENABLE_IL2CPP_BRIDGE"] = g_preset.enableIl2cppBridge ? L"true" : L"false";
    env[L"REFIX_ONLINE_SERVICES"] = Widen(g_preset.onlineServices);

    StartBackgroundCommand(
        std::string(Tr("Deploying ReFix: ", "Instalando ReFix: ", "正在部署 ReFix: ")) + game.name,
        cmd, env);
}

void RunUninstallForGame(const GameEntry& game) {
    fs::path uninst = fs::path(g_refixRoot) / L"Uninstall_ReFix.bat";
    if (!fs::exists(uninst)) {
        ShowToast(Tr("Uninstall_ReFix.bat not found", "No se encontro Uninstall_ReFix.bat", "未找到 Uninstall_ReFix.bat"), kColDanger);
        return;
    }
    std::wstring cmd = L"cmd.exe /c \"\"" + uninst.wstring() + L"\" \"" + Widen(game.folder) + L"\"\"";
    std::map<std::wstring, std::wstring> env;
    env[L"REFIX_NON_INTERACTIVE"] = L"1";
    StartBackgroundCommand(
        std::string(Tr("Removing ReFix: ", "Desinstalando ReFix: ", "正在卸载 ReFix: ")) + game.name,
        cmd, env);
}

// ---- Reusable ImGui Widgets (ReFix Dark Mint-Green Style) ----
void ApplyReFixImGuiStyle(float scale) {
    ImGuiStyle& st = ImGui::GetStyle();
    st = ImGuiStyle();
    st.WindowPadding = ImVec2(14, 14);
    st.FramePadding = ImVec2(10, 7);
    st.ItemSpacing = ImVec2(10, 8);
    st.WindowRounding = 12.0f;
    st.ChildRounding = 10.0f;
    st.FrameRounding = 8.0f;
    st.PopupRounding = 10.0f;
    st.ScrollbarRounding = 9.0f;
    st.ScrollbarSize = 11.0f;
    st.GrabRounding = 8.0f;
    st.WindowBorderSize = 1.0f;
    st.ChildBorderSize = 1.0f;
    st.FrameBorderSize = 1.0f;

    ImVec4* c = st.Colors;
    c[ImGuiCol_Text]                 = U32ToV4(kColText);
    c[ImGuiCol_TextDisabled]         = U32ToV4(kColMuted);
    c[ImGuiCol_WindowBg]             = U32ToV4(kColPanel);
    c[ImGuiCol_ChildBg]              = U32ToV4(kColRaised);
    c[ImGuiCol_PopupBg]              = U32ToV4(kColRaised);
    c[ImGuiCol_Border]               = U32ToV4(kColBorder);
    c[ImGuiCol_FrameBg]              = U32ToV4(kColFrame);
    c[ImGuiCol_FrameBgHovered]       = U32ToV4(kColRow);
    c[ImGuiCol_FrameBgActive]        = U32ToV4(kColRowHover);
    c[ImGuiCol_TitleBg]              = U32ToV4(kColBackdrop);
    c[ImGuiCol_TitleBgActive]        = U32ToV4(kColPanel);
    c[ImGuiCol_Button]               = U32ToV4(kColRow);
    c[ImGuiCol_ButtonHovered]        = U32ToV4(kColRowHover);
    c[ImGuiCol_ButtonActive]         = U32ToV4(kColAccentSoft);
    c[ImGuiCol_Header]               = U32ToV4(kColAccentSoft);
    c[ImGuiCol_HeaderHovered]        = U32ToV4(kColRowHover);
    c[ImGuiCol_HeaderActive]         = U32ToV4(kColAccentSoft);
    c[ImGuiCol_ScrollbarBg]          = ImVec4(0.04f, 0.05f, 0.07f, 0.55f);
    c[ImGuiCol_ScrollbarGrab]        = ImVec4(0.55f, 0.59f, 0.65f, 0.35f);
    c[ImGuiCol_ScrollbarGrabHovered] = U32ToV4(kColAccentLine);
    c[ImGuiCol_ScrollbarGrabActive]  = U32ToV4(kColAccent);
    c[ImGuiCol_CheckMark]            = U32ToV4(kColAccent);
    c[ImGuiCol_Separator]            = U32ToV4(kColBorder);
    c[ImGuiCol_ModalWindowDimBg]     = ImVec4(0.02f, 0.03f, 0.05f, 0.78f);

    st.ScaleAllSizes(scale);
}

bool AccentButton(const char* label, ImVec2 size = ImVec2(0, 0)) {
    ImGui::PushStyleColor(ImGuiCol_Button, U32ToV4(kColAccent));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, U32ToV4(kColAccentHover));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, U32ToV4(kColAccent));
    ImGui::PushStyleColor(ImGuiCol_Text, U32ToV4(kColAccentInk));
    ImGui::PushStyleColor(ImGuiCol_Border, U32ToV4(kColAccent));
    bool clicked = ImGui::Button(label, size);
    ImGui::PopStyleColor(5);
    return clicked;
}

bool DangerButton(const char* label, ImVec2 size = ImVec2(0, 0)) {
    ImGui::PushStyleColor(ImGuiCol_Button, U32ToV4(kColDangerSoft));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(1.0f, 0.42f, 0.42f, 0.28f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(1.0f, 0.42f, 0.42f, 0.42f));
    ImGui::PushStyleColor(ImGuiCol_Text, U32ToV4(kColDanger));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(1.0f, 0.42f, 0.42f, 0.45f));
    bool clicked = ImGui::Button(label, size);
    ImGui::PopStyleColor(5);
    return clicked;
}

bool ToggleSwitch(const char* id, bool* v) {
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float h = 22.0f * g_dpiScale;
    const float w = 42.0f * g_dpiScale;
    const float r = h * 0.5f;
    ImGui::InvisibleButton(id, ImVec2(w, h));
    bool changed = false;
    if (ImGui::IsItemClicked()) { *v = !*v; changed = true; }
    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), *v ? kColAccent : kColSwitchOff, r);
    const float knobX = *v ? (p.x + w - r) : (p.x + r);
    dl->AddCircleFilled(ImVec2(knobX, p.y + r), r - 2.5f * g_dpiScale, *v ? kColAccentInk : kColText);
    return changed;
}

bool SegmentedChoice(const char* id, std::string& val, const std::vector<std::pair<std::string, const char*>>& opts) {
    bool changed = false;
    ImGui::PushID(id);
    for (size_t i = 0; i < opts.size(); ++i) {
        if (i > 0) ImGui::SameLine(0, 6.0f * g_dpiScale);
        const bool active = (val == opts[i].first);
        if (active) {
            ImGui::PushStyleColor(ImGuiCol_Button, U32ToV4(kColAccentSoft));
            ImGui::PushStyleColor(ImGuiCol_Text, U32ToV4(kColAccent));
            ImGui::PushStyleColor(ImGuiCol_Border, U32ToV4(kColAccentLine));
        }
        if (ImGui::Button(opts[i].second)) {
            val = opts[i].first;
            changed = true;
        }
        if (active) ImGui::PopStyleColor(3);
    }
    ImGui::PopID();
    return changed;
}

void DrawGameBadge(const GameEntry& g, ImVec2 pos, float sz, float rounding) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (g.iconSrv) {
        dl->AddRectFilled(pos, ImVec2(pos.x + sz, pos.y + sz), kColFrame, rounding);
        const float pad = 4.0f * g_dpiScale;
        dl->AddImage((ImTextureID)(uintptr_t)g.iconSrv,
                     ImVec2(pos.x + pad, pos.y + pad),
                     ImVec2(pos.x + sz - pad, pos.y + sz - pad));
        dl->AddRect(pos, ImVec2(pos.x + sz, pos.y + sz), kColBorder, rounding);
    } else {
        dl->AddRectFilledMultiColor(pos, ImVec2(pos.x + sz, pos.y + sz), g.badgeA, g.badgeB, g.badgeB, g.badgeA);
        std::string init = g.name.empty() ? "G" : g.name.substr(0, 1);
        ImVec2 ts = ImGui::CalcTextSize(init.c_str());
        dl->AddText(ImVec2(pos.x + (sz - ts.x) * 0.5f, pos.y + (sz - ts.y) * 0.5f), IM_COL32(255, 255, 255, 255), init.c_str());
    }
}

// ---- Onboarding Wizard (Yuzu-style 4 steps) ----
void DrawOnboarding(ImVec2 disp) {
    const float s = g_dpiScale;
    const float colW = std::min(740.0f * s, disp.x - 48.0f * s);
    const float colX = std::max(24.0f * s, (disp.x - colW) * 0.5f);
    const float headerH = 44.0f * s;
    const float footerH = 60.0f * s;
    const float targetCardH = (g_onboardingStep == 1) ? 340.0f * s : 460.0f * s;
    const float cardH = std::clamp(targetCardH, 280.0f * s, std::max(280.0f * s, disp.y - headerH - footerH - 72.0f * s));
    const float totalH = headerH + cardH + footerH;
    const float topY = std::max(28.0f * s, (disp.y - totalH) * 0.45f);

    // Centered header bar
    ImGui::SetCursorPos(ImVec2(colX, topY));
    if (g_fontHeading) ImGui::PushFont(g_fontHeading);
    ImGui::TextColored(U32ToV4(kColAccent), "ReFix Manager");
    if (g_fontHeading) ImGui::PopFont();
    ImGui::SameLine();
    ImGui::SetCursorPosY(topY + 3.0f * s);
    ImGui::TextColored(U32ToV4(kColMuted), "  |  Step %d / 3", std::min(g_onboardingStep, 3));

    // Step indicator dots on the right of the centered header
    {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        ImVec2 wp = ImGui::GetWindowPos();
        const float dotY = wp.y + topY + 13.0f * s;
        for (int step = 1; step <= 3; ++step) {
            const float dotX = wp.x + colX + colW - (3 - step) * 20.0f * s - 6.0f * s;
            const bool active = (step == g_onboardingStep);
            const bool done = (step < g_onboardingStep);
            dl->AddCircleFilled(ImVec2(dotX, dotY), active ? 5.0f * s : 3.5f * s,
                                (active || done) ? kColAccent : kColBorderHi, 16);
        }
    }

    // Centered rounded dark card with generous internal padding
    ImGui::SetCursorPos(ImVec2(colX, topY + headerH));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, U32ToV4(kColPanel));
    ImGui::PushStyleColor(ImGuiCol_Border, U32ToV4(kColBorder));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 12.0f * s);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 1.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(28.0f * s, 24.0f * s));
    ImGui::BeginChild("##ob_body", ImVec2(colW, cardH),
                      ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor(2);

    if (g_onboardingStep == 1) {
        ImGui::Dummy(ImVec2(0, 18.0f * s));
        if (g_fontTitle) ImGui::PushFont(g_fontTitle);
        ImGui::Text("%s", Tr("Welcome to ReFix Manager", "Bienvenido a ReFix Manager", "欢迎使用 ReFix Manager"));
        if (g_fontTitle) ImGui::PopFont();
        ImGui::Dummy(ImVec2(0, 8.0f * s));
        ImGui::PushStyleColor(ImGuiCol_Text, U32ToV4(kColMuted));
        ImGui::TextWrapped("%s", Tr(
            "Manage all your ReFix-patched games in one native Dear ImGui window: auto-scan game folders, deploy with One-Click Presets or Manual Setup, visually edit ReFix.ini, uninstall cleanly, and launch directly.",
            "Gestiona todos tus juegos con ReFix en una sola ventana nativa: escanea carpetas, despliega con 1 clic o modo manual, edita ReFix.ini visualmente y lanza directamente.",
            "在一个原生桌面窗口内管理所有 ReFix 游戏：自动扫描游戏目录，支持一键预设或手动部署，可视化编辑配置文件，并可一键卸载还原或直接启动游戏。"));
        ImGui::PopStyleColor();
        ImGui::Dummy(ImVec2(0, 24.0f * s));
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(U32ToV4(kColMuted), "%s", Tr("Interface Language:", "Idioma de la interfaz:", "界面语言:"));
        ImGui::SameLine();
        std::string curL = (g_uiLang == UiLang::Es) ? "es" : (g_uiLang == UiLang::Zh) ? "zh" : "en";
        if (SegmentedChoice("ob_lang", curL, { { "en", "English" }, { "es", "Espanol" }, { "zh", "简体中文" } })) {
            g_uiLang = (curL == "es") ? UiLang::Es : (curL == "zh") ? UiLang::Zh : UiLang::En;
        }
    } else if (g_onboardingStep == 2) {
        if (g_fontHeading) ImGui::PushFont(g_fontHeading);
        ImGui::Text("%s", Tr("Select Your Game Root Directories", "Selecciona tus carpetas raiz de juegos", "选择游戏根目录 (支持多选)"));
        if (g_fontHeading) ImGui::PopFont();
        ImGui::Spacing();
        ImGui::PushStyleColor(ImGuiCol_Text, U32ToV4(kColMuted));
        ImGui::TextWrapped("%s", Tr("Each subfolder inside these directories is detected as one game.",
                                    "Cada subcarpeta dentro de estos directorios se detecta como un juego.",
                                    "程序将按“一个子文件夹 = 一个游戏”自动扫描所选根目录。"));
        ImGui::PopStyleColor();
        ImGui::Dummy(ImVec2(0, 12.0f * s));

        for (size_t i = 0; i < g_roots.size(); ++i) {
            ImGui::PushID((int)i);
            ImGui::AlignTextToFramePadding();
            ImGui::TextColored(U32ToV4(kColAccent), "[DIR]");
            ImGui::SameLine();
            ImGui::TextUnformatted(g_roots[i].c_str());
            ImGui::SameLine(ImGui::GetContentRegionAvail().x - 36.0f * s);
            if (DangerButton("X", ImVec2(32.0f * s, 0))) {
                g_roots.erase(g_roots.begin() + (ptrdiff_t)i);
                ImGui::PopID();
                break;
            }
            ImGui::PopID();
        }
        ImGui::Spacing();
        ImGui::SetNextItemWidth(std::max(160.0f * s, ImGui::GetContentRegionAvail().x - 180.0f * s));
        ImGui::InputTextWithHint("##ob_root_in", "D:\\Games", g_newRootBuf, sizeof(g_newRootBuf));
        ImGui::SameLine();
        if (ImGui::Button(Tr("Browse...", "Explorar...", "浏览..."))) {
            std::string picked = BrowseForFolder(g_hwnd, L"Select Game Root Directory");
            if (!picked.empty() && std::find(g_roots.begin(), g_roots.end(), picked) == g_roots.end()) {
                g_roots.push_back(picked);
            }
        }
        ImGui::SameLine();
        if (ImGui::Button(Tr("Add", "Agregar", "添加"))) {
            std::string p = Trim(g_newRootBuf);
            if (!p.empty() && std::find(g_roots.begin(), g_roots.end(), p) == g_roots.end()) {
                g_roots.push_back(p);
                g_newRootBuf[0] = '\0';
            }
        }
    } else if (g_onboardingStep == 3) {
        if (g_fontHeading) ImGui::PushFont(g_fontHeading);
        ImGui::Text("%s", Tr("Configure Default Auto-Deploy Preset (Optional)",
                             "Configurar perfil por defecto (Opcional)",
                             "配置一键自动部署预设 (可选)"));
        if (g_fontHeading) ImGui::PopFont();
        ImGui::Spacing();
        ImGui::TextColored(U32ToV4(kColMuted), "%s", Tr("You can skip this step and adjust it later in Settings.",
                                                        "Puedes omitir este paso y cambiarlo luego en Ajustes.",
                                                        "可以直接跳过，以后随时在右下角设置中修改。"));
        ImGui::Dummy(ImVec2(0, 12.0f * s));

        ImGui::Text("%s", Tr("Connectivity Mode", "Modo de red", "默认联机方式"));
        SegmentedChoice("ob_mode", g_preset.mode, {
            { "lan_mixed", "LAN Mixed" }, { "lan_offline", "LAN Offline" }, { "valve", "Steam Online" }, { "photon", "Photon" }
        });
        ImGui::Dummy(ImVec2(0, 8.0f * s));

        ImGui::Text("%s", Tr("Default Game Language", "Idioma por defecto", "默认游戏与成就语言"));
        int langIdx = 0;
        for (int i = 0; i < kSteamLangCount; ++i) if (g_preset.language == kSteamLangs[i]) langIdx = i;
        ImGui::SetNextItemWidth(280.0f * s);
        if (ImGui::Combo("##ob_glang", &langIdx, kSteamLangs, kSteamLangCount)) g_preset.language = kSteamLangs[langIdx];
        ImGui::Spacing();

        char nameBuf[128] = {};
        strncpy_s(nameBuf, g_preset.playerName.c_str(), sizeof(nameBuf) - 1);
        ImGui::SetNextItemWidth(280.0f * s);
        if (ImGui::InputText(Tr("Player Name", "Nombre de jugador", "玩家名称"), nameBuf, sizeof(nameBuf))) {
            g_preset.playerName = nameBuf;
        }
        ImGui::Dummy(ImVec2(0, 8.0f * s));

        ImGui::Text("%s", Tr("Overlay Mode", "Modo de overlay", "默认浮窗模式"));
        SegmentedChoice("ob_ov", g_preset.overlayMode, { { "refix", "ReFix" }, { "steam", "Steam" }, { "none", "None" } });
        ImGui::Dummy(ImVec2(0, 10.0f * s));

        ImGui::AlignTextToFramePadding();
        ImGui::Text("%s", Tr("Auto-configure Windows Firewall", "Configurar Firewall automaticamente", "自动配置防火墙规则"));
        ImGui::SameLine();
        ToggleSwitch("##ob_fw", &g_preset.firewall);
    }
    ImGui::EndChild();

    // Centered footer buttons aligned cleanly with the card
    const float footY = topY + headerH + cardH + 16.0f * s;
    const float btnH = 36.0f * s;
    if (g_onboardingStep == 1) {
        const float nextW = 156.0f * s;
        ImGui::SetCursorPos(ImVec2(colX + colW - nextW, footY));
        if (AccentButton(Tr("Get Started ->", "Comenzar ->", "开始设置 ->"), ImVec2(nextW, btnH))) {
            g_onboardingStep = 2;
        }
    } else if (g_onboardingStep == 2) {
        ImGui::SetCursorPos(ImVec2(colX, footY));
        if (ImGui::Button(Tr("<- Back", "<- Atras", "<- 上一步"), ImVec2(116.0f * s, btnH))) {
            g_onboardingStep = 1;
        }
        const float nextW = 136.0f * s;
        ImGui::SetCursorPos(ImVec2(colX + colW - nextW, footY));
        if (AccentButton(Tr("Next ->", "Siguiente ->", "下一步 ->"), ImVec2(nextW, btnH))) {
            if (g_roots.empty()) {
                ShowToast(Tr("Please add at least one game folder", "Agrega al menos una carpeta", "请至少添加一个游戏根目录"), kColDanger);
            } else {
                g_onboardingStep = 3;
            }
        }
    } else if (g_onboardingStep == 3) {
        ImGui::SetCursorPos(ImVec2(colX, footY));
        if (ImGui::Button(Tr("<- Back", "<- Atras", "<- 上一步"), ImVec2(116.0f * s, btnH))) {
            g_onboardingStep = 2;
        }
        const float skipW = 148.0f * s;
        const float saveW = 166.0f * s;
        const float gap = 10.0f * s;
        ImGui::SetCursorPos(ImVec2(colX + colW - skipW - gap - saveW, footY));
        if (ImGui::Button(Tr("Skip & Scan", "Omitir y escanear", "跳过并扫描"), ImVec2(skipW, btnH))) {
            g_onboarding = false;
            SaveManagerConfig();
            ScanAllGames(false);
            g_selectedIdx = -1;
        }
        ImGui::SameLine(0.0f, gap);
        if (AccentButton(Tr("Save & Scan ->", "Guardar y escanear ->", "保存并扫描 ->"), ImVec2(saveW, btnH))) {
            g_onboarding = false;
            SaveManagerConfig();
            ScanAllGames(false);
            g_selectedIdx = -1;
        }
    }
}

// ---- Modals (Visual INI Editor, Manual Deploy, Global Settings, Task Log) ----
// Auto-renders any IniEntry with the right control (toggle / enum / combo / text) + original comment tooltip
void DrawDynamicIniEntry(IniEntry& e, float s, const char* displayLabel = nullptr) {
    ImGui::PushID((int)e.lineIndex);
    const std::string sk = e.sectionLower + "." + e.keyLower;
    const char* label = displayLabel ? displayLabel : e.key.c_str();
    const std::string vLow = ToLowerAscii(e.value);

    auto showTip = [&]() {
        if (!e.comment.empty() && ImGui::IsItemHovered()) {
            ImGui::BeginTooltip();
            ImGui::PushTextWrapPos(420.0f * s);
            ImGui::TextUnformatted(e.comment.c_str());
            ImGui::PopTextWrapPos();
            ImGui::EndTooltip();
        }
    };

    auto drawSegmentedWithFallback = [&](std::vector<std::pair<std::string, std::string>> opts) {
        bool found = false;
        for (const auto& o : opts) {
            if (ToLowerAscii(o.first) == vLow) {
                e.value = o.first; // normalize case to match option key
                found = true;
                break;
            }
        }
        if (!found && !e.value.empty()) {
            opts.push_back({ e.value, e.value });
        }
        ImGui::AlignTextToFramePadding();
        ImGui::Text("%s:", label);
        showTip();
        ImGui::SameLine(230.0f * s);
        std::vector<std::pair<std::string, const char*>> cOpts;
        cOpts.reserve(opts.size());
        for (const auto& o : opts) cOpts.push_back({ o.first, o.second.c_str() });
        SegmentedChoice("##seg", e.value, cOpts);
        showTip();
    };

    if (vLow == "true" || vLow == "false") {
        bool b = (vLow == "true");
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(label);
        showTip();
        ImGui::SameLine(230.0f * s);
        if (ToggleSwitch("##tog", &b)) {
            e.value = b ? "true" : "false";
        }
        showTip();
    } else if (sk == "steam.language") {
        std::vector<std::string> langs;
        int curIdx = -1;
        for (int i = 0; i < kSteamLangCount; ++i) {
            langs.push_back(kSteamLangs[i]);
            if (ToLowerAscii(kSteamLangs[i]) == vLow) curIdx = i;
        }
        if (curIdx < 0) {
            curIdx = (int)langs.size();
            langs.push_back(e.value.empty() ? "english" : e.value);
        }
        ImGui::AlignTextToFramePadding();
        ImGui::Text("%s:", label);
        showTip();
        ImGui::SameLine(230.0f * s);
        ImGui::SetNextItemWidth(260.0f * s);
        if (ImGui::BeginCombo("##lang", langs[curIdx].c_str())) {
            for (int i = 0; i < (int)langs.size(); ++i) {
                if (ImGui::Selectable(langs[i].c_str(), i == curIdx)) e.value = langs[i];
            }
            ImGui::EndCombo();
        }
        showTip();
    } else if (sk == "user.identitymode" || sk == "steam.identitymode") {
        drawSegmentedWithFallback({ { "auto", "auto" }, { "fixed", "fixed" } });
    } else if (sk == "network.mode") {
        drawSegmentedWithFallback({ { "auto", "auto" }, { "force_p2p", "force_p2p" }, { "force_relay", "force_relay" }, { "force_lan", "force_lan" }, { "offline", "offline" } });
    } else if (sk == "network.internetaccess") {
        drawSegmentedWithFallback({ { "allow", "allow" }, { "block", "block" } });
    } else if (sk == "steam.onlineservices" || sk == "network.onlineservices") {
        drawSegmentedWithFallback({ { "auto", "auto" }, { "on", "on" }, { "off", "off" } });
    } else if (sk == "steam.dlcs" || sk == "dlc.dlcmode") {
        drawSegmentedWithFallback({ { "all", "all" }, { "none", "none" }, { "custom", "custom" } });
    } else if (sk == "online.mode") {
        drawSegmentedWithFallback({ { "goldberg", "goldberg" }, { "valve", "valve" }, { "photon", "photon" } });
    } else if (sk == "eos.mode") {
        drawSegmentedWithFallback({ { "emulated", "emulated" }, { "auto", "auto" }, { "offline", "offline" }, { "disabled", "disabled" } });
    } else if (sk == "photon.backend") {
        drawSegmentedWithFallback({ { "ReFixCloud", "ReFixCloud" }, { "OfficialPhoton", "OfficialPhoton" }, { "CustomPhoton", "CustomPhoton" } });
    } else if (sk == "photon.regionmode") {
        drawSegmentedWithFallback({ { "dynamic", "dynamic" }, { "auto", "auto" }, { "fixed", "fixed" } });
    } else if (sk == "photon.defaultregion") {
        drawSegmentedWithFallback({ { "sa", "sa" }, { "us", "us" }, { "eu", "eu" }, { "asia", "asia" }, { "jp", "jp" }, { "ru", "ru" } });
    } else if (sk == "playfab.backend") {
        drawSegmentedWithFallback({ { "auto", "auto" }, { "ReFixPlayFab", "ReFixPlayFab" }, { "OfficialPlayFab", "OfficialPlayFab" } });
    } else if (sk == "voice.backend") {
        drawSegmentedWithFallback({ { "PhotonVoice", "PhotonVoice" }, { "EOSRTC", "EOSRTC" }, { "SteamVoice", "SteamVoice" }, { "Disabled", "Disabled" } });
    } else if (sk == "matchmaking.lobbydistancefilter") {
        drawSegmentedWithFallback({ { "close", "close" }, { "default", "default" }, { "far", "far" }, { "worldwide", "worldwide" } });
    } else if (sk == "overlay.displaymode") {
        drawSegmentedWithFallback({ { "0", "0 Fullscreen" }, { "1", "1 Windowed" }, { "2", "2 Borderless" } });
    } else if (sk == "overlay.openbehavior") {
        drawSegmentedWithFallback({ { "0", "0 Keep active" }, { "1", "1 Mute" }, { "2", "2 Pause" } });
    } else if (sk == "overlay.shortcut") {
        static const char* kSc[] = { "0 - Shift+Tab", "1 - Ctrl+Tab", "2 - Shift+F1", "3 - Shift+F2", "4 - F11", "5 - F12", "6 - Home", "7 - Insert" };
        int idx = std::clamp(atoi(e.value.c_str()), 0, 7);
        ImGui::AlignTextToFramePadding();
        ImGui::Text("%s:", label);
        showTip();
        ImGui::SameLine(230.0f * s);
        ImGui::SetNextItemWidth(220.0f * s);
        if (ImGui::Combo("##sc", &idx, kSc, 8)) e.value = std::to_string(idx);
        showTip();
    } else {
        char buf[512] = {};
        strncpy_s(buf, e.value.c_str(), sizeof(buf) - 1);
        ImGui::AlignTextToFramePadding();
        ImGui::Text("%s:", label);
        showTip();
        ImGui::SameLine(230.0f * s);
        ImGui::SetNextItemWidth(std::max(220.0f * s, ImGui::GetContentRegionAvail().x - 16.0f * s));
        if (ImGui::InputText("##txt", buf, sizeof(buf))) e.value = buf;
        showTip();
    }
    ImGui::PopID();
}

void DrawIniEditorView(ImVec2 disp, GameEntry& game) {
    const float s = g_dpiScale;
    const float topH = 56.0f * s;

    // Top Bar
    ImGui::PushStyleColor(ImGuiCol_ChildBg, U32ToV4(kColPanel));
    ImGui::BeginChild("##ini_topbar", ImVec2(disp.x, topH), false, ImGuiWindowFlags_NoScrollbar);
    ImGui::PopStyleColor();

    ImGui::SetCursorPos(ImVec2(18.0f * s, 11.0f * s));
    if (ImGui::Button(Tr("<- Back to Library", "<- Volver", "<- 返回游戏库"), ImVec2(148.0f * s, 34.0f * s))) {
        g_showIniModal = false;
    }
    ImGui::SameLine(0.0f, 16.0f * s);
    ImGui::SetCursorPosY(16.0f * s);
    if (g_fontHeading) ImGui::PushFont(g_fontHeading);
    ImGui::TextColored(U32ToV4(kColAccent), "%s - %s", Tr("ReFix.ini Editor", "Editor de ReFix.ini", "编辑 ReFix.ini"), game.name.c_str());
    if (g_fontHeading) ImGui::PopFont();

    const float noteW = 128.0f * s;
    const float saveW = 124.0f * s;
    const float gap = 10.0f * s;
    ImGui::SetCursorPos(ImVec2(disp.x - noteW - saveW - gap - 18.0f * s, 11.0f * s));
    if (ImGui::Button(Tr("Open Notepad", "Bloc de notas", "记事本打开"), ImVec2(noteW, 34.0f * s))) {
        ShellExecuteW(g_hwnd, L"open", Widen(game.iniPath).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }
    ImGui::SameLine(0.0f, gap);
    if (AccentButton(Tr("Save INI", "Guardar INI", "保存配置"), ImVec2(saveW, 34.0f * s))) {
        if (WriteDynamicIni(Widen(game.iniPath), g_iniDoc)) {
            game.ini = ParseReFixIni(Widen(game.iniPath));
            if (!game.ini.realAppId.empty()) game.appId = game.ini.realAppId;
            g_showIniModal = false;
            ShowToast(Tr("Saved ReFix.ini", "ReFix.ini guardado", "已无损保存 ReFix.ini"));
        } else {
            ShowToast(Tr("Failed to write ReFix.ini", "Error al escribir ReFix.ini", "写入 ReFix.ini 失败"), kColDanger);
        }
    }
    ImGui::EndChild();

    // Scrollable Centered Content
    ImGui::BeginChild("##ini_page_scroll", ImVec2(disp.x, disp.y - topH), false);
    const float colW = std::min(840.0f * s, disp.x - 40.0f * s);
    const float colX = std::max(20.0f * s, (disp.x - colW) * 0.5f);

    auto beginCard = [&](const char* id) {
        ImGui::SetCursorPosX(colX);
        ImGui::PushStyleColor(ImGuiCol_ChildBg, U32ToV4(kColPanel));
        ImGui::PushStyleColor(ImGuiCol_Border, U32ToV4(kColBorder));
        ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 10.0f * s);
        ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 1.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(22.0f * s, 18.0f * s));
        ImGui::BeginChild(id, ImVec2(colW, 0.0f),
                          ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding | ImGuiChildFlags_AutoResizeY);
        ImGui::PopStyleVar(3);
        ImGui::PopStyleColor(2);
    };

    ImGui::Dummy(ImVec2(0, 14.0f * s));
    ImGui::SetCursorPosX(colX);
    std::string tabStr = g_iniTab == 0 ? "visual" : "raw";
    if (SegmentedChoice("ini_tabs", tabStr, {
        { "visual", Tr("Visual Controls (Auto-Detected)", "Controles visuales", "可视化配置 (自动识别)") },
        { "raw",    Tr("Raw ReFix.ini Preview", "Vista previa INI", "原始 ReFix.ini 预览") }
    })) {
        g_iniTab = (tabStr == "visual") ? 0 : 1;
        if (g_iniTab == 1) g_iniRawCache = SerializeDynamicIni(g_iniDoc);
    }
    ImGui::SameLine(0.0f, 16.0f * s);
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(U32ToV4(kColMuted), "%s", Tr("Hover any field for ReFix.ini comments", "Pasa el raton para ver notas", "悬停任意项可查看原文件注释"));

    ImGui::Dummy(ImVec2(0, 12.0f * s));

    if (g_iniTab == 0) {
        // Common high-frequency keys surfaced in Card 1 (deduplicated across [User] and legacy [Steam] aliases)
        struct CommonSpec {
            const char* sec; const char* key;
            const char* altSec; const char* altKey;
            const char* en; const char* es; const char* zh;
        };
        static const CommonSpec kCommon[] = {
            { "user",    "name",              "steam",   "playername",   "Player Name",        "Nombre de jugador", "玩家名称" },
            { "user",    "identitymode",      "steam",   "identitymode", "Identity Mode",      "Modo de identidad", "SteamID 策略" },
            { "user",    "steamid",           "steam",   "steamid",      "Fixed SteamId",      "SteamId fijo",      "固定 SteamId" },
            { "steam",   "language",          nullptr,   nullptr,        "Game Language",      "Idioma del juego",  "游戏与成就语言" },
            { "steam",   "realappid",         nullptr,   nullptr,        "RealAppId",          "RealAppId",         "RealAppId" },
            { "steam",   "maskappid",         nullptr,   nullptr,        "MaskAppId",          "MaskAppId",         "MaskAppId" },
            { "steam",   "dlcs",              "dlc",     "dlcmode",      "DLCs",               "DLCs",              "DLC 解锁" },
            { "steam",   "onlineservices",    "network", "onlineservices","OnlineServices",    "OnlineServices",    "Steam 在线服务" },
            { "network", "mode",              nullptr,   nullptr,        "Network Mode",       "Modo de red",       "网络仲裁模式" },
            { "network", "custombroadcasts",  nullptr,   nullptr,        "CustomBroadcasts",   "CustomBroadcasts",  "自定义广播 IP" },
            { "network", "localip",           nullptr,   nullptr,        "LocalIP",            "LocalIP",           "指定本机 IPv4" },
            { "overlay", "enabled",           nullptr,   nullptr,        "ReFix Overlay",      "Overlay ReFix",     "启用 ReFix 浮窗" },
            { "overlay", "blocksteamoverlay", nullptr,   nullptr,        "Block Steam Overlay","Bloquear Steam",    "屏蔽 Steam 原生浮窗" },
            { "overlay", "displaymode",       nullptr,   nullptr,        "DisplayMode",        "DisplayMode",       "显示模式" },
            { "eos",     "mode",              nullptr,   nullptr,        "EOS Mode",           "Modo EOS",          "EOS 模式" }
        };

        std::vector<bool> shownInCommon(g_iniDoc.entries.size(), false);
        beginCard("##ini_card_common");
        ImGui::TextColored(U32ToV4(kColAccent), "%s", Tr("Common Settings", "Ajustes frecuentes", "常用配置"));
        ImGui::Spacing();
        for (const auto& sp : kCommon) {
            int primaryIdx = -1, altIdx = -1;
            for (size_t i = 0; i < g_iniDoc.entries.size(); ++i) {
                const auto& e = g_iniDoc.entries[i];
                if (primaryIdx < 0 && e.sectionLower == sp.sec && e.keyLower == sp.key) primaryIdx = (int)i;
                if (sp.altSec && altIdx < 0 && e.sectionLower == sp.altSec && e.keyLower == sp.altKey) altIdx = (int)i;
            }
            int showIdx = (primaryIdx >= 0) ? primaryIdx : altIdx;
            if (showIdx >= 0) {
                DrawDynamicIniEntry(g_iniDoc.entries[showIdx], s, Tr(sp.en, sp.es, sp.zh));
                shownInCommon[showIdx] = true;
                if (primaryIdx >= 0 && altIdx >= 0) {
                    g_iniDoc.entries[altIdx].value = g_iniDoc.entries[primaryIdx].value;
                    shownInCommon[altIdx] = true;
                }
            }
        }
        ImGui::EndChild();

        ImGui::Dummy(ImVec2(0, 14.0f * s));

        // Collapsible Advanced Drawer: automatically renders EVERY remaining section & key from ReFix.ini
        ImGui::SetCursorPosX(colX);
        const char* advBtn = g_showIniAdvanced
            ? Tr("v  All Advanced INI Sections (Hide)", "v  Todas las secciones avanzadas (Ocultar)", "v  全部高级配置项 (按原文件分段自动识别 - 点击收起)")
            : Tr(">  All Advanced INI Sections (Auto-Detected from ReFix.ini)", ">  Todas las secciones avanzadas (Auto-detectadas)", ">  全部高级配置项 (自动识别 ReFix.ini 剩余全部字段)");
        ImGui::PushStyleColor(ImGuiCol_Button, U32ToV4(kColRaised));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, U32ToV4(kColRowHover));
        ImGui::PushStyleColor(ImGuiCol_Text, U32ToV4(kColAccent));
        if (ImGui::Button(advBtn, ImVec2(colW, 36.0f * s))) {
            g_showIniAdvanced = !g_showIniAdvanced;
        }
        ImGui::PopStyleColor(3);

        if (g_showIniAdvanced) {
            ImGui::Dummy(ImVec2(0, 10.0f * s));
            ImGui::SetCursorPosX(colX);
            ImGui::SetNextItemWidth(colW);
            ImGui::InputTextWithHint("##ini_adv_search",
                                     Tr("Filter keys or sections (e.g. Photon, Voice, Port, Log)...",
                                        "Filtrar claves o secciones...",
                                        "快速搜索配置项或分段名 (如 Photon、Voice、Port、Log)..."),
                                     g_iniSearchBuf, sizeof(g_iniSearchBuf));
            const std::string q = ToLowerAscii(Trim(g_iniSearchBuf));

            for (const auto& secName : g_iniDoc.sectionOrder) {
                std::string secLow = ToLowerAscii(secName);
                std::vector<size_t> idxs;
                for (size_t i = 0; i < g_iniDoc.entries.size(); ++i) {
                    if (shownInCommon[i]) continue;
                    const auto& e = g_iniDoc.entries[i];
                    if (e.sectionLower != secLow) continue;
                    if (!q.empty() && e.sectionLower.find(q) == std::string::npos &&
                        e.keyLower.find(q) == std::string::npos &&
                        ToLowerAscii(e.value).find(q) == std::string::npos) continue;
                    idxs.push_back(i);
                }
                if (idxs.empty()) continue;

                ImGui::Dummy(ImVec2(0, 10.0f * s));
                std::string cid = "##ini_sec_" + secLow;
                beginCard(cid.c_str());
                ImGui::TextColored(U32ToV4(kColAccent), "[%s]", secName.c_str());
                ImGui::Spacing();
                for (size_t idx : idxs) {
                    DrawDynamicIniEntry(g_iniDoc.entries[idx], s);
                }
                ImGui::EndChild();
            }
        }
    } else {
        beginCard("##ini_card_raw");
        ImGui::TextColored(U32ToV4(kColMuted), "%s", game.iniPath.c_str());
        ImGui::Spacing();
        ImGui::InputTextMultiline("##raw_ini", g_iniRawCache.data(), g_iniRawCache.size() + 1,
                                  ImVec2(-1.0f, std::max(360.0f * s, disp.y - topH - 180.0f * s)),
                                  ImGuiInputTextFlags_ReadOnly);
        ImGui::EndChild();
    }

    ImGui::Dummy(ImVec2(0, 24.0f * s));
    ImGui::EndChild();
}

void DrawManualDeployModal(GameEntry& game) {
    if (!g_showManualModal) return;
    ImGui::OpenPopup("##manual_modal");
    ImVec2 center = ImGui::GetMainViewport()->GetCenter();
    ImGui::SetNextWindowPos(center, ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(540.0f * g_dpiScale, 390.0f * g_dpiScale), ImGuiCond_Appearing);
    if (ImGui::BeginPopupModal("##manual_modal", &g_showManualModal, ImGuiWindowFlags_NoTitleBar)) {
        if (g_fontHeading) ImGui::PushFont(g_fontHeading);
        ImGui::Text("%s - %s", Tr("Manual ReFix Setup", "Configuracion manual", "手动配置 ReFix"), game.name.c_str());
        if (g_fontHeading) ImGui::PopFont();
        ImGui::Separator();
        ImGui::Spacing();

        const char* modeNames[] = { "ReFix LAN (Mixed)", "ReFix LAN (Pure Offline)", "ReFix Online (Steam / 480)", "ReFix Photon Proxy" };
        ImGui::Combo(Tr("Connectivity Mode", "Modo de red", "联机方式"), &g_manualModeIdx, modeNames, kModeCount);
        ImGui::InputText("RealAppId", g_manualAppId, sizeof(g_manualAppId));
        ImGui::Combo(Tr("Language", "Idioma", "游戏语言"), &g_manualLangIdx, kSteamLangs, kSteamLangCount);
        const char* ovNames[] = { "refix", "steam", "none" };
        ImGui::Combo(Tr("Overlay Mode", "Modo de overlay", "浮窗模式"), &g_manualOverlayIdx, ovNames, 3);
        const char* dlcNames[] = { "none", "all", "custom" };
        ImGui::Combo("DLCMode", &g_manualDlcIdx, dlcNames, 3);

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();
        if (ImGui::Button(Tr("Cancel", "Cancelar", "取消"), ImVec2(95.0f * g_dpiScale, 0))) {
            g_showManualModal = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (AccentButton(Tr("Deploy Now", "Desplegar ahora", "开始部署"), ImVec2(130.0f * g_dpiScale, 0))) {
            g_showManualModal = false;
            ImGui::CloseCurrentPopup();
            RunDeployForGame(game, kModeKeys[g_manualModeIdx], g_manualAppId,
                             kSteamLangs[g_manualLangIdx], ovNames[g_manualOverlayIdx], dlcNames[g_manualDlcIdx]);
        }
        ImGui::EndPopup();
    }
}

void DrawSettingsView(ImVec2 disp) {
    const float s = g_dpiScale;
    const float topH = 56.0f * s;

    // Top bar matching main library header
    ImGui::PushStyleColor(ImGuiCol_ChildBg, U32ToV4(kColPanel));
    ImGui::BeginChild("##settings_topbar", ImVec2(disp.x, topH), false, ImGuiWindowFlags_NoScrollbar);
    ImGui::PopStyleColor();

    ImGui::SetCursorPos(ImVec2(18.0f * s, 11.0f * s));
    if (ImGui::Button(Tr("<- Back to Library", "<- Volver", "<- 返回游戏库"), ImVec2(148.0f * s, 34.0f * s))) {
        g_showSettings = false;
    }
    ImGui::SameLine(0.0f, 16.0f * s);
    ImGui::SetCursorPosY(16.0f * s);
    if (g_fontHeading) ImGui::PushFont(g_fontHeading);
    ImGui::TextColored(U32ToV4(kColAccent), "%s", Tr("Global Settings & Default Preset", "Ajustes globales y perfil", "全局设置与默认预设"));
    if (g_fontHeading) ImGui::PopFont();

    const float saveW = 132.0f * s;
    ImGui::SetCursorPos(ImVec2(disp.x - saveW - 18.0f * s, 11.0f * s));
    if (AccentButton(Tr("Save Settings", "Guardar", "保存设置"), ImVec2(saveW, 34.0f * s))) {
        SaveManagerConfig();
        ScanAllGames(true);
        g_showSettings = false;
        ShowToast(Tr("Settings saved", "Ajustes guardados", "全局设置已保存"));
    }
    ImGui::EndChild();

    // Scrollable centered content area (scales cleanly to any window size)
    ImGui::BeginChild("##settings_page_scroll", ImVec2(disp.x, disp.y - topH), false);
    const float colW = std::min(780.0f * s, disp.x - 40.0f * s);
    const float colX = std::max(20.0f * s, (disp.x - colW) * 0.5f);

    auto beginCard = [&](const char* id, float h) {
        ImGui::SetCursorPosX(colX);
        ImGui::PushStyleColor(ImGuiCol_ChildBg, U32ToV4(kColPanel));
        ImGui::PushStyleColor(ImGuiCol_Border, U32ToV4(kColBorder));
        ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 10.0f * s);
        ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 1.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(22.0f * s, 18.0f * s));
        ImGui::BeginChild(id, ImVec2(colW, h),
                          ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding | ImGuiChildFlags_AutoResizeY);
        ImGui::PopStyleVar(3);
        ImGui::PopStyleColor(2);
    };

    ImGui::Dummy(ImVec2(0, 16.0f * s));

    // Card 1: General & Interface Language
    beginCard("##set_card_general", 0.0f);
    ImGui::TextColored(U32ToV4(kColAccent), "%s", Tr("Interface & General", "Interfaz y general", "界面与常规"));
    ImGui::Spacing();
    ImGui::AlignTextToFramePadding();
    ImGui::Text("%s:", Tr("Interface Language", "Idioma de la interfaz", "界面显示语言"));
    ImGui::SameLine();
    std::string curL = (g_uiLang == UiLang::Es) ? "es" : (g_uiLang == UiLang::Zh) ? "zh" : "en";
    if (SegmentedChoice("set_uilang", curL, { { "en", "English" }, { "es", "Espanol" }, { "zh", "简体中文" } })) {
        g_uiLang = (curL == "es") ? UiLang::Es : (curL == "zh") ? UiLang::Zh : UiLang::En;
    }
    ImGui::Spacing();
    ImGui::AlignTextToFramePadding();
    ImGui::Text("%s:", Tr("Font Size", "Tamano de fuente", "界面字体大小"));
    ImGui::SameLine();
    std::string curFs = (g_fontScale < 0.95f) ? "sm" : (g_fontScale < 1.08f) ? "md" : (g_fontScale < 1.22f) ? "lg" : "xl";
    if (SegmentedChoice("set_fontscale", curFs, {
        { "sm", Tr("Small", "Pequena", "小 (90%)") },
        { "md", Tr("Standard", "Estandar", "标准 (100%)") },
        { "lg", Tr("Large", "Grande", "大 (115%)") },
        { "xl", Tr("Extra Large", "Muy grande", "特大 (130%)") }
    })) {
        g_fontScale = (curFs == "sm") ? 0.90f : (curFs == "lg") ? 1.15f : (curFs == "xl") ? 1.30f : 1.00f;
        g_fontRebuildNeeded = true;
    }
    ImGui::Spacing();
    if (ImGui::Button(Tr("Replay Setup Wizard", "Repetir asistente inicial", "重放首次引导"))) {
        g_showSettings = false;
        g_onboarding = true;
        g_onboardingStep = 1;
    }
    ImGui::EndChild();

    ImGui::Dummy(ImVec2(0, 14.0f * s));

    // Card 2: Watched Game Root Directories
    beginCard("##set_card_roots", 0.0f);
    ImGui::TextColored(U32ToV4(kColAccent), "%s", Tr("Watched Game Root Directories", "Carpetas raiz de juegos", "游戏根目录列表"));
    ImGui::Spacing();
    for (size_t i = 0; i < g_roots.size(); ++i) {
        ImGui::PushID((int)i + 1000);
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(U32ToV4(kColAccent), "[DIR]");
        ImGui::SameLine();
        ImGui::TextUnformatted(g_roots[i].c_str());
        ImGui::SameLine(ImGui::GetContentRegionAvail().x - 36.0f * s);
        if (DangerButton("X", ImVec2(32.0f * s, 0))) {
            g_roots.erase(g_roots.begin() + (ptrdiff_t)i);
            ImGui::PopID();
            break;
        }
        ImGui::PopID();
    }
    ImGui::Spacing();
    ImGui::SetNextItemWidth(std::max(160.0f * s, ImGui::GetContentRegionAvail().x - 180.0f * s));
    ImGui::InputTextWithHint("##set_add_root", "D:\\Games", g_newRootBuf, sizeof(g_newRootBuf));
    ImGui::SameLine();
    if (ImGui::Button(Tr("Browse...", "Explorar...", "浏览..."))) {
        std::string picked = BrowseForFolder(g_hwnd, L"Add Game Root Directory");
        if (!picked.empty() && std::find(g_roots.begin(), g_roots.end(), picked) == g_roots.end()) g_roots.push_back(picked);
    }
    ImGui::SameLine();
    if (ImGui::Button(Tr("Add", "Agregar", "添加"))) {
        std::string p = Trim(g_newRootBuf);
        if (!p.empty() && std::find(g_roots.begin(), g_roots.end(), p) == g_roots.end()) {
            g_roots.push_back(p);
            g_newRootBuf[0] = '\0';
        }
    }
    ImGui::EndChild();

    ImGui::Dummy(ImVec2(0, 14.0f * s));

    // Card 3: One-Click Default Preset
    beginCard("##set_card_preset", 0.0f);
    ImGui::TextColored(U32ToV4(kColAccent), "%s", Tr("One-Click Default Preset", "Perfil por defecto (1 clic)", "一键配置默认预设"));
    ImGui::Spacing();

    ImGui::Text("%s", Tr("Connectivity Mode", "Modo de red", "默认联机方式"));
    SegmentedChoice("set_mode", g_preset.mode, {
        { "lan_mixed", "LAN Mixed" }, { "lan_offline", "LAN Offline" }, { "valve", "Steam Online" }, { "photon", "Photon" }
    });
    ImGui::Spacing();

    int lidx = 0;
    for (int i = 0; i < kSteamLangCount; ++i) if (g_preset.language == kSteamLangs[i]) lidx = i;
    ImGui::SetNextItemWidth(280.0f * s);
    if (ImGui::Combo(Tr("Default Language", "Idioma por defecto", "默认游戏语言"), &lidx, kSteamLangs, kSteamLangCount)) {
        g_preset.language = kSteamLangs[lidx];
    }
    char pn[128] = {}, bc[256] = {};
    strncpy_s(pn, g_preset.playerName.c_str(), sizeof(pn) - 1);
    strncpy_s(bc, g_preset.customBroadcasts.c_str(), sizeof(bc) - 1);
    ImGui::SetNextItemWidth(280.0f * s);
    if (ImGui::InputText(Tr("Player Name", "Nombre", "默认玩家名"), pn, sizeof(pn))) g_preset.playerName = pn;
    ImGui::SetNextItemWidth(280.0f * s);
    if (ImGui::InputText("CustomBroadcasts", bc, sizeof(bc))) g_preset.customBroadcasts = bc;
    ImGui::Spacing();

    ImGui::AlignTextToFramePadding();
    ImGui::Text("IdentityMode:");
    ImGui::SameLine();
    SegmentedChoice("set_idmode", g_preset.identityMode, { { "auto", "auto" }, { "fixed", "fixed" } });

    ImGui::AlignTextToFramePadding();
    ImGui::Text("OverlayMode:");
    ImGui::SameLine();
    SegmentedChoice("set_ov", g_preset.overlayMode, { { "refix", "refix" }, { "steam", "steam" }, { "none", "none" } });

    ImGui::Spacing();
    ImGui::AlignTextToFramePadding();
    ImGui::Text("%s:", Tr("When AppID is missing", "Si falta el AppID", "未识别到 AppID 时"));
    ImGui::SameLine();
    SegmentedChoice("set_missing_appid", g_preset.missingAppIdPolicy, {
        { "ask", Tr("Ask before deploy (Recommended)", "Preguntar antes (Recomendado)", "部署前询问填写 (推荐)") },
        { "fallback_480", Tr("Fallback to 480", "Usar 480", "允许回退 480") }
    });

    if (g_preset.identityMode == "fixed") {
        char sid[64] = {};
        strncpy_s(sid, g_preset.steamId.c_str(), sizeof(sid) - 1);
        ImGui::SetNextItemWidth(280.0f * s);
        if (ImGui::InputTextWithHint(Tr("Fixed SteamID64", "SteamID64 fijo", "固定 SteamID64"), "7656119...", sid, sizeof(sid), ImGuiInputTextFlags_CharsDecimal)) {
            g_preset.steamId = sid;
        }
    }

    ImGui::Spacing();
    ImGui::AlignTextToFramePadding();
    ImGui::Text("%s", Tr("Auto-configure Windows Firewall (REFIX_FIREWALL)", "Configurar Firewall (REFIX_FIREWALL)", "自动配置防火墙规则 (REFIX_FIREWALL)"));
    ImGui::SameLine();
    ToggleSwitch("##set_fw", &g_preset.firewall);

    ImGui::Dummy(ImVec2(0, 10.0f * s));
    ImGui::Separator();
    ImGui::Dummy(ImVec2(0, 8.0f * s));

    // Collapsible Advanced Preset Configuration Drawer
    const char* advLabel = g_showAdvancedPreset
        ? Tr("v  Advanced Configuration (Hide)", "v  Configuracion avanzada (Ocultar)", "v  高级配置 (点击收起)")
        : Tr(">  Advanced Configuration (Network, Overlay, Saves, DLC, Runtime)", ">  Configuracion avanzada (Red, Overlay, DLC...)", ">  高级配置 (网络、浮窗、存档、DLC、运行库)");
    ImGui::PushStyleColor(ImGuiCol_Button, U32ToV4(kColRaised));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, U32ToV4(kColRowHover));
    ImGui::PushStyleColor(ImGuiCol_Text, U32ToV4(kColAccent));
    if (ImGui::Button(advLabel, ImVec2(-1.0f, 34.0f * s))) {
        g_showAdvancedPreset = !g_showAdvancedPreset;
    }
    ImGui::PopStyleColor(3);

    if (g_showAdvancedPreset) {
        ImGui::Dummy(ImVec2(0, 10.0f * s));

        // -- Network & Virtual LAN --
        ImGui::TextColored(U32ToV4(kColMuted), "%s", Tr("Network & Virtual LAN", "Red y LAN virtual", "网络与虚拟局域网"));
        ImGui::Spacing();

        char portBuf[32] = {}, ipBuf[64] = {}, nicBuf[128] = {};
        strncpy_s(portBuf, g_preset.lanPort.c_str(), sizeof(portBuf) - 1);
        strncpy_s(ipBuf, g_preset.localIp.c_str(), sizeof(ipBuf) - 1);
        strncpy_s(nicBuf, g_preset.networkAdapter.c_str(), sizeof(nicBuf) - 1);

        ImGui::SetNextItemWidth(160.0f * s);
        if (ImGui::InputText(Tr("LAN UDP Port", "Puerto UDP LAN", "LAN 监听端口"), portBuf, sizeof(portBuf), ImGuiInputTextFlags_CharsDecimal)) {
            g_preset.lanPort = portBuf;
        }
        ImGui::SetNextItemWidth(260.0f * s);
        if (ImGui::InputTextWithHint(Tr("Local IPv4 (Optional)", "IPv4 local (Opcional)", "指定本机 IPv4 (可选)"), "auto", ipBuf, sizeof(ipBuf))) {
            g_preset.localIp = ipBuf;
        }
        ImGui::SetNextItemWidth(260.0f * s);
        if (ImGui::InputTextWithHint(Tr("Network Adapter Keyword", "Adaptador de red", "网卡名称关键词 (可选)"), "e.g. Tailscale / ZeroTier", nicBuf, sizeof(nicBuf))) {
            g_preset.networkAdapter = nicBuf;
        }

        ImGui::Spacing();
        ImGui::AlignTextToFramePadding();
        ImGui::Text("%s:", Tr("Arbitration Mode", "Modo de arbitraje", "网络仲裁模式"));
        ImGui::SameLine();
        SegmentedChoice("adv_arb", g_preset.arbitrationMode, {
            { "auto", "auto" }, { "force_p2p", "force_p2p" }, { "force_relay", "force_relay" }, { "force_lan", "force_lan" }, { "offline", "offline" }
        });

        ImGui::AlignTextToFramePadding();
        ImGui::Text("%s:", Tr("Internet Access", "Acceso a Internet", "互联网访问策略"));
        ImGui::SameLine();
        SegmentedChoice("adv_inet", g_preset.internetAccess, { { "allow", "allow" }, { "block", "block" } });

        ImGui::AlignTextToFramePadding();
        ImGui::Text("%s:", Tr("Steam Online Services (Mixed)", "Servicios online Steam", "Steam 在线服务 (Mixed)"));
        ImGui::SameLine();
        SegmentedChoice("adv_osvc", g_preset.onlineServices, { { "auto", "auto" }, { "on", "on" }, { "off", "off" } });

        ImGui::AlignTextToFramePadding();
        ImGui::Text("%s:", Tr("Photon Default Region", "Region Photon", "Photon 默认区域"));
        ImGui::SameLine();
        SegmentedChoice("adv_reg", g_preset.defaultRegion, {
            { "sa", "sa" }, { "us", "us" }, { "eu", "eu" }, { "asia", "asia" }, { "jp", "jp" }, { "ru", "ru" }
        });

        ImGui::Dummy(ImVec2(0, 10.0f * s));
        ImGui::Separator();
        ImGui::Dummy(ImVec2(0, 8.0f * s));

        // -- Overlay, Saves, DLC & Runtime --
        ImGui::TextColored(U32ToV4(kColMuted), "%s", Tr("Overlay, Saves, DLC & Runtime", "Overlay, guardados, DLC y runtime", "浮窗、存档、DLC 与运行库"));
        ImGui::Spacing();

        static const char* kShortcuts[] = { "Shift+Tab", "Ctrl+Tab", "Shift+F1", "Shift+F2", "F11", "F12", "Home", "Insert" };
        ImGui::SetNextItemWidth(220.0f * s);
        ImGui::Combo(Tr("Overlay Shortcut", "Atajo de overlay", "浮窗呼出快捷键"), &g_preset.overlayShortcut, kShortcuts, 8);

        const char* kOpenBeh[3] = {
            Tr("Keep running", "Seguir ejecutando", "保持运行"),
            Tr("Mute game", "Silenciar juego", "游戏静音"),
            Tr("Pause game", "Pausar juego", "暂停游戏")
        };
        ImGui::SetNextItemWidth(220.0f * s);
        ImGui::Combo(Tr("Overlay Open Behavior", "Al abrir overlay", "打开浮窗时行为"), &g_preset.overlayOpenBehavior, kOpenBeh, 3);

        ImGui::Spacing();
        ImGui::AlignTextToFramePadding();
        ImGui::Text("%s:", Tr("DLC Unlock Mode", "Modo de DLC", "DLC 解锁模式"));
        ImGui::SameLine();
        SegmentedChoice("adv_dlc", g_preset.dlcMode, {
            { "all", Tr("Unlock All (all)", "Todos (all)", "全部解锁 (all)") },
            { "none", Tr("None (none)", "Ninguno (none)", "不解锁 (none)") }
        });

        ImGui::Spacing();
        auto advToggle = [&](const char* id, const char* label, bool* val) {
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(label);
            ImGui::SameLine(340.0f * s);
            ToggleSwitch(id, val);
        };
        advToggle("##adv_iso", Tr("Isolate Saves & Registry", "Aislar guardados y registro", "隔离游戏存档与注册表"), &g_preset.isolateSaves);
        advToggle("##adv_frd", Tr("Show First-Run Profile Dialog", "Mostrar dialogo inicial de perfil", "首次进游戏弹出资料设置框"), &g_preset.firstRunDialog);
        advToggle("##adv_snd", Tr("Overlay Notification Sounds", "Sonidos de notificacion", "浮窗通知提示音"), &g_preset.overlaySounds);
        advToggle("##adv_il2", Tr("Enable Unity IL2CPP Bridge", "Activar puente Unity IL2CPP", "启用 Unity IL2CPP 桥接"), &g_preset.enableIl2cppBridge);
        advToggle("##adv_prt", Tr("Copy Portable DirectX Runtime", "Copiar runtime DirectX portatil", "复制便携 DirectX 运行库"), &g_preset.portableRuntime);
    }

    ImGui::EndChild();

    ImGui::Dummy(ImVec2(0, 24.0f * s));
    ImGui::EndChild();
}

void DrawTaskLogModal() {
    if (!g_task.visible) return;
    ImGui::OpenPopup("##task_modal");
    ImVec2 center = ImGui::GetMainViewport()->GetCenter();
    ImGui::SetNextWindowPos(center, ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(640.0f * g_dpiScale, 420.0f * g_dpiScale), ImGuiCond_Appearing);
    if (ImGui::BeginPopupModal("##task_modal", nullptr, ImGuiWindowFlags_NoTitleBar)) {
        std::string title, logCopy;
        int code = 0;
        {
            std::lock_guard<std::mutex> lk(g_task.mu);
            title = g_task.title;
            logCopy = g_task.log;
            code = g_task.exitCode;
        }
        if (g_fontHeading) ImGui::PushFont(g_fontHeading);
        ImGui::Text("%s", title.c_str());
        if (g_fontHeading) ImGui::PopFont();
        ImGui::Separator();

        ImGui::BeginChild("##task_log_scroll", ImVec2(0, -44.0f * g_dpiScale), true);
        ImGui::TextUnformatted(logCopy.c_str());
        if (g_task.running.load()) ImGui::SetScrollHereY(1.0f);
        ImGui::EndChild();

        ImGui::Separator();
        if (g_task.running.load()) {
            ImGui::TextColored(U32ToV4(kColAccent), "%s", Tr("Running...", "Ejecutando...", "执行中..."));
        } else {
            ImGui::AlignTextToFramePadding();
            if (code == 0) ImGui::TextColored(U32ToV4(kColAccent), "%s", Tr("Completed successfully.", "Completado con exito.", "执行成功。"));
            else ImGui::TextColored(U32ToV4(kColDanger), "Exited with code %d", code);

            const float copyW = 132.0f * g_dpiScale;
            const float closeW = 96.0f * g_dpiScale;
            const float gap = 8.0f * g_dpiScale;
            ImGui::SameLine(ImGui::GetWindowWidth() - copyW - closeW - gap - 22.0f * g_dpiScale);
            if (code != 0) {
                if (DangerButton(Tr("Copy Log", "Copiar log", "复制日志"), ImVec2(copyW, 0))) {
                    ImGui::SetClipboardText(logCopy.c_str());
                    ShowToast(Tr("Log copied to clipboard", "Log copiado", "日志已复制到剪贴板"));
                }
            } else {
                if (ImGui::Button(Tr("Copy Log", "Copiar log", "复制日志"), ImVec2(copyW, 0))) {
                    ImGui::SetClipboardText(logCopy.c_str());
                    ShowToast(Tr("Log copied to clipboard", "Log copiado", "日志已复制到剪贴板"));
                }
            }
            ImGui::SameLine(0.0f, gap);
            if (AccentButton(Tr("Close", "Cerrar", "关闭"), ImVec2(closeW, 0))) {
                g_task.visible = false;
                ImGui::CloseCurrentPopup();
                ScanAllGames(true);
            }
        }
        ImGui::EndPopup();
    }
}

// ---- Main Window UI ----
void DrawMainManager(ImVec2 disp) {
    const float headerH = 54.0f * g_dpiScale;
    const float sideW = 330.0f * g_dpiScale;

    // Top bar
    ImGui::PushStyleColor(ImGuiCol_ChildBg, U32ToV4(kColBackdrop));
    ImGui::BeginChild("##topbar", ImVec2(disp.x, headerH), false, ImGuiWindowFlags_NoScrollbar);
    ImGui::SetCursorPos(ImVec2(16.0f * g_dpiScale, 13.0f * g_dpiScale));
    if (g_fontHeading) ImGui::PushFont(g_fontHeading);
    ImGui::TextColored(U32ToV4(kColAccent), "ReFix Manager");
    if (g_fontHeading) ImGui::PopFont();
    ImGui::SameLine(disp.x - 240.0f * g_dpiScale);
    if (ImGui::Button(Tr("Rescan", "Escanear", "扫描目录"), ImVec2(105.0f * g_dpiScale, 28.0f * g_dpiScale))) {
        ScanAllGames(true);
        ShowToast(Tr("Rescan complete", "Escaneo completado", "目录扫描完成"));
    }
    ImGui::SameLine();
    if (ImGui::Button(Tr("+ Add Game", "+ Juego", "+ 添加游戏"), ImVec2(110.0f * g_dpiScale, 28.0f * g_dpiScale))) {
        std::string picked = BrowseForFolder(g_hwnd, L"Select a Game Folder");
        if (!picked.empty()) {
            GameEntry g = ScanSingleGameFolder(fs::path(Widen(picked)), BuildSteamManifestAppIdMap(fs::path(Widen(picked)).parent_path()));
            g_games.insert(g_games.begin(), std::move(g));
            g_selectedIdx = 0;
        }
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();

    const float bodyH = disp.y - headerH;

    // Left Sidebar
    ImGui::SetCursorPos(ImVec2(0, headerH));
    ImGui::BeginChild("##sidebar", ImVec2(sideW, bodyH), true);
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##search", Tr("Search game or AppID...", "Buscar juego o AppID...", "搜索游戏名或 AppID..."),
                             g_searchBuf, sizeof(g_searchBuf));

    std::string fStr = (g_filter == 1) ? "cfg" : (g_filter == 2) ? "uncfg" : "all";
    if (SegmentedChoice("lib_filter", fStr, {
        { "all", Tr("All", "Todos", "全部") },
        { "cfg", Tr("Patched", "Listos", "已配置") },
        { "uncfg", Tr("Unpatched", "Sin", "未配置") }
    })) {
        g_filter = (fStr == "cfg") ? 1 : (fStr == "uncfg") ? 2 : 0;
    }
    ImGui::Separator();

    ImGui::BeginChild("##gamelist", ImVec2(0, 0), false);
    const std::string q = ToLowerAscii(Trim(g_searchBuf));
    for (int i = 0; i < (int)g_games.size(); ++i) {
        const GameEntry& g = g_games[i];
        if (g_filter == 1 && !g.configured) continue;
        if (g_filter == 2 && g.configured) continue;
        if (!q.empty() && ToLowerAscii(g.name).find(q) == std::string::npos && g.appId.find(q) == std::string::npos) continue;

        ImGui::PushID(i);
        ImVec2 p = ImGui::GetCursorScreenPos();
        const float cardW = ImGui::GetContentRegionAvail().x;
        const float fs = std::max(1.0f, g_fontScale);
        const float cardH = 62.0f * g_dpiScale * fs;
        const bool sel = (i == g_selectedIdx);

        ImGui::InvisibleButton("##card", ImVec2(cardW, cardH));
        const bool hov = ImGui::IsItemHovered();
        if (ImGui::IsItemClicked()) g_selectedIdx = i;

        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->AddRectFilled(p, ImVec2(p.x + cardW, p.y + cardH),
                          sel ? kColAccentSoft : (hov ? kColRowHover : kColRow), 10.0f * g_dpiScale);
        dl->AddRect(p, ImVec2(p.x + cardW, p.y + cardH),
                    sel ? kColAccentLine : (hov ? kColBorderHi : kColBorder), 10.0f * g_dpiScale);

        const float iconSz = 40.0f * g_dpiScale;
        DrawGameBadge(g, ImVec2(p.x + 11.0f * g_dpiScale, p.y + (cardH - iconSz) * 0.5f), iconSz, 8.0f * g_dpiScale);

        const float tx = p.x + 62.0f * g_dpiScale;
        const float titleY = p.y + cardH * 0.16f;
        const float subY   = p.y + cardH * 0.54f;
        dl->PushClipRect(ImVec2(tx, p.y), ImVec2(p.x + cardW - 12.0f * g_dpiScale, p.y + cardH), true);
        dl->AddText(ImVec2(tx, titleY), kColText, g.name.c_str());
        dl->PopClipRect();
        dl->AddText(ImVec2(tx, subY), kColMuted, g.engine.c_str());

        const char* statusTxt = g.configured ? Tr("Configured", "Configurado", "已配置") : Tr("Unconfigured", "Sin configurar", "未配置");
        ImVec2 stSz = ImGui::CalcTextSize(statusTxt);
        dl->AddText(ImVec2(p.x + cardW - stSz.x - 12.0f * g_dpiScale, subY),
                    g.configured ? kColAccent : kColMuted, statusTxt);
        ImGui::PopID();
    }
    ImGui::EndChild();
    ImGui::EndChild();

    // Right Scrollable Detail Panel (scrollbar only appears when content overflows)
    ImGui::SetCursorPos(ImVec2(sideW, headerH));
    ImGui::BeginChild("##detail_outer", ImVec2(disp.x - sideW, bodyH), false);
    const float s = g_dpiScale;
    const float paneW = disp.x - sideW;

    if (g_selectedIdx < 0 || g_selectedIdx >= (int)g_games.size()) {
        const char* emptyTitle = Tr("Select a game to continue", "Selecciona un juego para continuar", "选择一个游戏以继续");
        const char* emptySub   = Tr(
            "Choose a game on the left to deploy ReFix, edit ReFix.ini visually, or launch.",
            "Elige un juego a la izquierda para desplegar ReFix, editar ReFix.ini o iniciar.",
            "点击左侧游戏列表即可进行一键配置、手动配置、可视化修改 ini 或启动游戏。");
        if (g_fontHeading) ImGui::PushFont(g_fontHeading);
        ImVec2 tSz = ImGui::CalcTextSize(emptyTitle);
        if (g_fontHeading) ImGui::PopFont();
        ImVec2 sSz = ImGui::CalcTextSize(emptySub);

        const float blockH = tSz.y + 12.0f * s + sSz.y;
        const float startY = std::max(40.0f * s, (bodyH - blockH) * 0.44f);
        ImGui::SetCursorPos(ImVec2(std::max(24.0f * s, (paneW - tSz.x) * 0.5f), startY));
        if (g_fontHeading) ImGui::PushFont(g_fontHeading);
        ImGui::Text("%s", emptyTitle);
        if (g_fontHeading) ImGui::PopFont();

        ImGui::SetCursorPos(ImVec2(std::max(24.0f * s, (paneW - sSz.x) * 0.5f), startY + tSz.y + 12.0f * s));
        ImGui::TextColored(U32ToV4(kColMuted), "%s", emptySub);
    } else {
        GameEntry& g = g_games[g_selectedIdx];
        const float colW = std::min(880.0f * s, paneW - 48.0f * s);
        const float colX = std::max(24.0f * s, (paneW - colW) * 0.42f);

        auto beginDetailCard = [&](const char* id) {
            ImGui::SetCursorPosX(colX);
            ImGui::PushStyleColor(ImGuiCol_ChildBg, U32ToV4(kColPanel));
            ImGui::PushStyleColor(ImGuiCol_Border, U32ToV4(kColBorder));
            ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 10.0f * s);
            ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 1.0f);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(22.0f * s, 18.0f * s));
            ImGui::BeginChild(id, ImVec2(colW, 0.0f),
                              ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding | ImGuiChildFlags_AutoResizeY);
            ImGui::PopStyleVar(3);
            ImGui::PopStyleColor(2);
        };

        ImGui::Dummy(ImVec2(0, 22.0f * s));
        ImGui::SetCursorPosX(colX);

        // Header row: large icon + title + status + folder link
        ImVec2 hp = ImGui::GetCursorScreenPos();
        const float bigIcon = 74.0f * s;
        DrawGameBadge(g, hp, bigIcon, 14.0f * s);
        ImGui::Dummy(ImVec2(bigIcon + 18.0f * s, bigIcon));
        ImGui::SameLine();
        ImGui::BeginGroup();
        if (g_fontTitle) ImGui::PushFont(g_fontTitle);
        ImGui::TextUnformatted(g.name.c_str());
        if (g_fontTitle) ImGui::PopFont();
        ImGui::Dummy(ImVec2(0, 2.0f * s));
        ImGui::TextColored(g.configured ? U32ToV4(kColAccent) : U32ToV4(kColMuted),
                           "%s  |  %s",
                           g.configured ? Tr("Configured", "Configurado", "已配置") : Tr("Unconfigured", "Sin configurar", "未配置"),
                           g.engine.c_str());
        ImGui::Dummy(ImVec2(0, 2.0f * s));
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(U32ToV4(kColMuted), "%s", g.folder.c_str());
        ImGui::SameLine(0.0f, 10.0f * s);
        if (ImGui::Button(Tr("Open Folder", "Abrir carpeta", "打开目录"))) {
            ShellExecuteW(g_hwnd, L"open", Widen(g.folder).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }
        ImGui::EndGroup();

        ImGui::Dummy(ImVec2(0, 18.0f * s));

        // Card 1: Game Metadata (AppID, Executable, Patch Mode)
        beginDetailCard("##det_card_meta");
        const float labelCol = 132.0f * s * std::max(1.0f, g_fontScale);

        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(U32ToV4(kColMuted), "AppID:");
        ImGui::SameLine(labelCol);
        if (g.appId.empty()) {
            ImGui::TextColored(U32ToV4(kColDanger), "%s", Tr("Not detected", "No detectado", "未识别"));
        } else {
            ImGui::TextColored(U32ToV4(kColStar), "%s", g.appId.c_str());
        }
        if (!g.configured) {
            ImGui::SameLine(0.0f, 14.0f * s);
            if (ImGui::Button(g.appId.empty()
                              ? Tr("Set AppID", "Establecer AppID", "填写 AppID")
                              : Tr("Edit", "Editar", "修改"))) {
                strncpy_s(g_appIdEditBuf, g.appId.c_str(), sizeof(g_appIdEditBuf) - 1);
                g_appIdPromptDeployAfter = false;
                g_showAppIdPrompt = true;
            }
            ImGui::SameLine(0.0f, 8.0f * s);
            if (ImGui::Button(Tr("Search SteamDB", "Buscar SteamDB", "查 SteamDB"))) {
                std::string url = "https://steamdb.info/search/?a=all&q=" + UrlEncodeQuery(g.name);
                ShellExecuteW(g_hwnd, L"open", Widen(url).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            }
        }

        ImGui::Dummy(ImVec2(0, 6.0f * s));
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(U32ToV4(kColMuted), "%s:", Tr("Executable", "Ejecutable", "启动文件"));
        ImGui::SameLine(labelCol);
        ImGui::SetNextItemWidth(std::max(220.0f * s, ImGui::GetContentRegionAvail().x - 108.0f * s));
        if (ImGui::BeginCombo("##exe_combo", g.exeRel.empty() ? "(none)" : g.exeRel.c_str())) {
            for (const auto& cand : g.candidateExes) {
                bool isSel = (cand == g.exeRel);
                if (ImGui::Selectable(cand.c_str(), isSel)) {
                    g.exeRel = cand;
                    g_exeOverrides[g.folder] = cand;
                    SaveManagerConfig();
                }
            }
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        if (ImGui::Button(Tr("Browse...", "Explorar...", "选择..."))) {
            std::string picked = BrowseForExe(g_hwnd, g.folder);
            if (!picked.empty()) {
                std::error_code ec;
                std::string rel = Narrow(fs::relative(fs::path(Widen(picked)), fs::path(Widen(g.folder)), ec).wstring());
                g.exeRel = rel.empty() ? picked : rel;
                g_exeOverrides[g.folder] = g.exeRel;
                if (std::find(g.candidateExes.begin(), g.candidateExes.end(), g.exeRel) == g.candidateExes.end()) {
                    g.candidateExes.insert(g.candidateExes.begin(), g.exeRel);
                }
                SaveManagerConfig();
            }
        }

        ImGui::Dummy(ImVec2(0, 6.0f * s));
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(U32ToV4(kColMuted), "%s:", Tr("Patch Mode", "Modo", "修改方式"));
        ImGui::SameLine(labelCol);
        ImGui::TextColored(g.configured ? U32ToV4(kColAccent) : U32ToV4(kColMuted), "%s", ModeDisplay(g.modeKey));
        ImGui::EndChild();

        ImGui::Dummy(ImVec2(0, 14.0f * s));

        // Card 2: Actions
        beginDetailCard("##det_card_actions");
        if (g.configured) {
            const float bh = 40.0f * s;
            if (AccentButton(Tr("Launch Game", "Iniciar juego", "启动游戏"), ImVec2(150.0f * s, bh))) {
                fs::path full = fs::path(Widen(g.folder)) / Widen(g.exeRel);
                ShellExecuteW(g_hwnd, L"open", full.wstring().c_str(), nullptr, full.parent_path().wstring().c_str(), SW_SHOWNORMAL);
                ShowToast(std::string(Tr("Launching ", "Iniciando ", "正在启动 ")) + g.name);
            }
            ImGui::SameLine(0.0f, 10.0f * s);
            if (ImGui::Button(Tr("Edit ReFix.ini", "Editar ReFix.ini", "修改 ini"), ImVec2(134.0f * s, bh))) {
                g_iniDoc = LoadDynamicIni(Widen(g.iniPath));
                g_iniTab = 0;
                g_showIniAdvanced = false;
                g_iniSearchBuf[0] = '\0';
                g_showIniModal = true;
            }
            ImGui::SameLine(0.0f, 10.0f * s);
            if (ImGui::Button(Tr("Redeploy", "Redesplegar", "重新部署"), ImVec2(118.0f * s, bh))) {
                strncpy_s(g_manualAppId, g.appId.c_str(), sizeof(g_manualAppId) - 1);
                g_showManualModal = true;
            }
            ImGui::SameLine(0.0f, 10.0f * s);
            if (DangerButton(Tr("Remove ReFix", "Eliminar ReFix", "删除 ReFix"), ImVec2(134.0f * s, bh))) {
                g_showRemoveConfirm = true;
            }

            ImGui::Dummy(ImVec2(0, 10.0f * s));
            ImGui::TextColored(U32ToV4(kColMuted), "Language: %s   |   Player: %s   |   Identity: %s   |   DLC: %s",
                               g.ini.language.c_str(), g.ini.playerName.c_str(), g.ini.identityMode.c_str(), g.ini.dlcMode.c_str());
        } else {
            ImGui::TextWrapped("%s", Tr(
                "ReFix is not deployed for this game. Choose One-Click Deploy (uses your Global Preset) or Classic Manual Setup:",
                "ReFix no esta desplegado en este juego. Elige despliegue en 1 clic o configuracion manual:",
                "尚未为此游戏部署 ReFix。你可以直接套用全局预设一键配置，或使用官方手动配置："));
            ImGui::Dummy(ImVec2(0, 12.0f * s));
            const float bh = 42.0f * s;
            if (AccentButton(Tr("One-Click Deploy (Preset)", "Despliegue 1 clic (Perfil)", "一键配置 (预设模式)"), ImVec2(236.0f * s, bh))) {
                if (g.appId.empty() && g_preset.missingAppIdPolicy != "fallback_480") {
                    g_appIdEditBuf[0] = '\0';
                    g_appIdPromptDeployAfter = true;
                    g_showAppIdPrompt = true;
                } else {
                    RunDeployForGame(g, g_preset.mode, g.appId.empty() ? "480" : g.appId,
                                     g_preset.language, g_preset.overlayMode, g_preset.dlcMode);
                }
            }
            ImGui::SameLine(0.0f, 12.0f * s);
            if (ImGui::Button(Tr("Manual Setup (Classic)", "Configuracion manual", "手动配置 (官方流程)"), ImVec2(216.0f * s, bh))) {
                strncpy_s(g_manualAppId, g.appId.c_str(), sizeof(g_manualAppId) - 1);
                g_showManualModal = true;
            }
            ImGui::Dummy(ImVec2(0, 10.0f * s));
            ImGui::TextColored(U32ToV4(kColMuted), "%s: %s  |  %s  |  %s",
                               Tr("Active Preset", "Perfil activo", "当前全局预设"),
                               ModeDisplay(g_preset.mode), g_preset.language.c_str(), g_preset.identityMode.c_str());
        }
        ImGui::EndChild();

        DrawManualDeployModal(g);

        if (g_showAppIdPrompt) {
            ImGui::OpenPopup("##appid_prompt_modal");
            ImVec2 center = ImGui::GetMainViewport()->GetCenter();
            ImGui::SetNextWindowPos(center, ImGuiCond_Always, ImVec2(0.5f, 0.5f));
            ImGui::SetNextWindowSize(ImVec2(440.0f * g_dpiScale, 0.0f), ImGuiCond_Always);
            if (ImGui::BeginPopupModal("##appid_prompt_modal", &g_showAppIdPrompt, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar)) {
                if (g_fontHeading) ImGui::PushFont(g_fontHeading);
                ImGui::TextColored(U32ToV4(kColAccent), "%s",
                                   g_appIdPromptDeployAfter
                                   ? Tr("Enter Real Steam AppID to Deploy", "Ingresa el AppID real", "请输入真实 Steam AppID")
                                   : Tr("Edit Game Steam AppID", "Editar Steam AppID", "修改游戏 Steam AppID"));
                if (g_fontHeading) ImGui::PopFont();
                ImGui::TextColored(U32ToV4(kColMuted), "%s", g.name.c_str());
                ImGui::Spacing();
                ImGui::SetNextItemWidth(220.0f * g_dpiScale);
                ImGui::InputTextWithHint("##appid_in", "e.g. 268910", g_appIdEditBuf, sizeof(g_appIdEditBuf), ImGuiInputTextFlags_CharsDecimal);
                ImGui::SameLine();
                if (ImGui::Button(Tr("Search SteamDB", "Buscar SteamDB", "查 SteamDB"))) {
                    std::string url = "https://steamdb.info/search/?a=all&q=" + UrlEncodeQuery(g.name);
                    ShellExecuteW(g_hwnd, L"open", Widen(url).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                }
                ImGui::Spacing();
                ImGui::Separator();
                ImGui::Spacing();
                if (ImGui::Button(Tr("Cancel", "Cancelar", "取消"), ImVec2(90.0f * g_dpiScale, 0))) {
                    g_showAppIdPrompt = false;
                    ImGui::CloseCurrentPopup();
                }
                ImGui::SameLine();
                if (AccentButton(g_appIdPromptDeployAfter
                                 ? Tr("Save & Deploy", "Guardar y desplegar", "保存并部署")
                                 : Tr("Save AppID", "Guardar AppID", "保存 AppID"),
                                 ImVec2(140.0f * g_dpiScale, 0))) {
                    std::string val = Trim(g_appIdEditBuf);
                    if (!IsAllDigits(val)) {
                        ShowToast(Tr("Please enter a valid numeric AppID", "Ingresa un AppID numerico valido", "请输入有效的纯数字 AppID"), kColDanger);
                    } else {
                        g.appId = val;
                        g_appIdOverrides[g.folder] = val;
                        SaveManagerConfig();
                        bool deployNow = g_appIdPromptDeployAfter;
                        g_showAppIdPrompt = false;
                        ImGui::CloseCurrentPopup();
                        if (deployNow) {
                            RunDeployForGame(g, g_preset.mode, g.appId, g_preset.language, g_preset.overlayMode, g_preset.dlcMode);
                        } else {
                            ShowToast(Tr("AppID updated", "AppID actualizado", "AppID 已保存"));
                        }
                    }
                }
                ImGui::EndPopup();
            }
        }

        if (g_showRemoveConfirm) {
            ImGui::OpenPopup("##rm_confirm");
            ImVec2 center = ImGui::GetMainViewport()->GetCenter();
            ImGui::SetNextWindowPos(center, ImGuiCond_Always, ImVec2(0.5f, 0.5f));
            if (ImGui::BeginPopupModal("##rm_confirm", &g_showRemoveConfirm, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar)) {
                ImGui::TextColored(U32ToV4(kColDanger), "%s", Tr("Remove ReFix from this game?", "Eliminar ReFix de este juego?", "确认删除 ReFix 并还原原版文件?"));
                ImGui::TextUnformatted(g.name.c_str());
                ImGui::Spacing();
                if (ImGui::Button(Tr("Cancel", "Cancelar", "取消"), ImVec2(90.0f * g_dpiScale, 0))) {
                    g_showRemoveConfirm = false;
                    ImGui::CloseCurrentPopup();
                }
                ImGui::SameLine();
                if (DangerButton(Tr("Confirm", "Confirmar", "确认删除"), ImVec2(110.0f * g_dpiScale, 0))) {
                    g_showRemoveConfirm = false;
                    ImGui::CloseCurrentPopup();
                    RunUninstallForGame(g);
                }
                ImGui::EndPopup();
            }
        }
    }

    ImGui::Dummy(ImVec2(0, 28.0f * g_dpiScale));
    ImGui::EndChild();

    // Floating Bottom-Right Settings Button in its own overlay window (above ##detail_child)
    const bool anyModalOpen = g_showSettings || g_showIniModal || g_showManualModal || g_showRemoveConfirm || g_showAppIdPrompt || g_task.visible;
    if (!anyModalOpen) {
        const float s = g_dpiScale;
        const float btnSz = 44.0f * s;
        const float margin = 22.0f * s;
        ImGui::SetNextWindowPos(ImVec2(disp.x - btnSz - margin, disp.y - btnSz - margin), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(btnSz + 4.0f * s, btnSz + 4.0f * s), ImGuiCond_Always);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(2.0f * s, 2.0f * s));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
        if (ImGui::Begin("##fab_settings_win", nullptr,
                         ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground |
                         ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove |
                         ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
                         ImGuiWindowFlags_NoFocusOnAppearing)) {
            ImVec2 p = ImGui::GetCursorScreenPos();
            if (ImGui::InvisibleButton("##fab_settings_btn", ImVec2(btnSz, btnSz))) {
                g_showSettings = true;
            }
            const bool hovered = ImGui::IsItemHovered();
            const bool active  = ImGui::IsItemActive();
            if (hovered) {
                ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                ImGui::SetTooltip("%s", Tr("Global Settings", "Ajustes globales", "全局设置"));
            }

            ImDrawList* dl = ImGui::GetWindowDrawList();
            const ImVec2 c(p.x + btnSz * 0.5f, p.y + btnSz * 0.5f);
            const float r = btnSz * 0.5f - 1.0f * s;

            // Subtle drop shadow + dark elevated pill circle
            dl->AddCircleFilled(ImVec2(c.x, c.y + 2.0f * s), r, IM_COL32(0, 0, 0, 110), 32);
            const ImU32 bgCol = active ? kColAccentSoft : (hovered ? kColRowHover : kColRaised);
            const ImU32 bdCol = (hovered || active) ? kColAccentLine : kColBorderHi;
            const ImU32 fgCol = (hovered || active) ? kColAccent : kColText;
            dl->AddCircleFilled(c, r, bgCol, 32);
            dl->AddCircle(c, r, bdCol, 32, 1.4f * s);

            // Crisp vector 8-tooth gear icon
            const int teeth = 8;
            const float rRing = 6.2f * s;
            const float rToothOut = 9.4f * s;
            const float toothThick = 2.8f * s;
            for (int t = 0; t < teeth; ++t) {
                const float ang = (float)t * (6.2831853f / (float)teeth);
                const float ca = std::cos(ang), sa = std::sin(ang);
                ImVec2 a(c.x + ca * (rRing - 0.5f * s), c.y + sa * (rRing - 0.5f * s));
                ImVec2 b(c.x + ca * rToothOut, c.y + sa * rToothOut);
                dl->AddLine(a, b, fgCol, toothThick);
            }
            dl->AddCircle(c, rRing, fgCol, 24, 2.3f * s);
            dl->AddCircleFilled(c, 2.4f * s, bgCol, 16);
        }
        ImGui::End();
        ImGui::PopStyleVar(2);
    }

    DrawTaskLogModal();
}

void DrawToast(ImVec2 disp) {
    if (g_toastText.empty() || ImGui::GetTime() > g_toastUntil) return;
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    ImVec2 ts = ImGui::CalcTextSize(g_toastText.c_str());
    const float padX = 14.0f * g_dpiScale, padY = 9.0f * g_dpiScale;
    ImVec2 br(disp.x - 18.0f * g_dpiScale, 68.0f * g_dpiScale + ts.y + padY * 2);
    ImVec2 tl(br.x - ts.x - padX * 2, br.y - ts.y - padY * 2);
    dl->AddRectFilled(tl, br, kColRaised, 8.0f * g_dpiScale);
    dl->AddRect(tl, br, g_toastCol, 8.0f * g_dpiScale);
    dl->AddText(ImVec2(tl.x + padX, tl.y + padY), kColText, g_toastText.c_str());
}

// ---- Win32 + DX11 Infrastructure ----
void MakeTarget() {
    ID3D11Texture2D* back = nullptr;
    g_swap->GetBuffer(0, IID_PPV_ARGS(&back));
    if (!back) return;
    g_dev->CreateRenderTargetView(back, nullptr, &g_rtv);
    back->Release();
}

void DropTarget() {
    if (g_rtv) { g_rtv->Release(); g_rtv = nullptr; }
}

bool CreateDevice(HWND hwnd) {
    DXGI_SWAP_CHAIN_DESC sd = {};
    sd.BufferCount = 2;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hwnd;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
    const D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0 };
    D3D_FEATURE_LEVEL got;
    HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, levels, 2, D3D11_SDK_VERSION, &sd, &g_swap, &g_dev, &got, &g_ctx);
    if (FAILED(hr))
        hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, levels, 2, D3D11_SDK_VERSION, &sd, &g_swap, &g_dev, &got, &g_ctx);
    if (FAILED(hr)) return false;
    MakeTarget();
    return true;
}

static ImVector<ImWchar> g_cjkRanges;

void LoadFonts(float scale) {
    ImGuiIO& io = ImGui::GetIO();
    io.Fonts->Clear();
    io.Fonts->TexDesiredWidth = 4096;
    const float safeScale = std::clamp(scale, 0.75f, 2.25f);

    // Build compact CJK range (Common Simplified + every UI glyph + scanned game names)
    // Prevents DX11 16384px texture atlas overflow at high DPI + XL font scale
    ImFontGlyphRangesBuilder builder;
    builder.AddRanges(io.Fonts->GetGlyphRangesChineseSimplifiedCommon());
    builder.AddText("“”、。一上下不与个中为义事互以仲件任体余你使侧便保修停允入全关内册写准出击分列则删别到制前剩剪功加务动化区卡即卸原取口可右名后听启呼回固在域填墙复多大失夹套如始子字存完官定实家导将小少尚就局屏左已常并广序库开式引弹当录志快悬意戏成或所手打执扫找拟择持指按损捷接推描提搜携播支收改放效数文料新方无日时显暂有服未本机板查标根框桌档桥模次欢正此步段注流浏浮消添游火点版特玩理生用界略的监目直看真知确示离称程窗端策简管索级纯线络继续编网置署联自至荐蔽虚行表裁规视览角解言认记许设访识词询语请败贴资起跳载辑输过迎运返还进退选通速部配释重锁键闭问防除随隔静面音项预首高默，：");
    for (const auto& g : g_games) builder.AddText(g.name.c_str());
    g_cjkRanges.clear();
    builder.BuildRanges(&g_cjkRanges);

    char winDir[MAX_PATH] = {};
    GetWindowsDirectoryA(winDir, MAX_PATH);
    std::string fontsDir = std::string(winDir) + "\\Fonts\\";

    auto addWithCjk = [&](const char* latinFile, float px) -> ImFont* {
        ImFontConfig cfg;
        cfg.SizePixels = std::round(px * safeScale);
        std::string latinPath = fontsDir + latinFile;
        ImFont* f = fs::exists(latinPath)
            ? io.Fonts->AddFontFromFileTTF(latinPath.c_str(), cfg.SizePixels, &cfg, io.Fonts->GetGlyphRangesDefault())
            : io.Fonts->AddFontDefault(&cfg);
        std::string cjkPath = fontsDir + "msyh.ttc";
        if (fs::exists(cjkPath)) {
            ImFontConfig mc;
            mc.MergeMode = true;
            mc.SizePixels = cfg.SizePixels;
            mc.OversampleH = 1;
            mc.OversampleV = 1;
            io.Fonts->AddFontFromFileTTF(cjkPath.c_str(), mc.SizePixels, &mc, g_cjkRanges.Data);
        }
        return f;
    };

    g_fontBody    = addWithCjk("segoeui.ttf", 17.5f);
    g_fontHeading = addWithCjk("seguisb.ttf", 21.5f);
    g_fontTitle   = addWithCjk("seguisb.ttf", 28.0f);
}

bool g_imguiReady = false;
bool g_inSizeMove = false;
bool g_inRender   = false;

void RenderFrame() {
    if (!g_imguiReady || g_inRender || !g_swap || !g_ctx || !g_rtv) return;
    if (IsIconic(g_hwnd)) return;
    g_inRender = true;

    if (g_fontRebuildNeeded) {
        g_fontRebuildNeeded = false;
        LoadFonts(g_dpiScale * g_fontScale);
        ImGui_ImplDX11_InvalidateDeviceObjects();
        ImGui_ImplDX11_CreateDeviceObjects();
    }

    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();

    ImVec2 disp = ImGui::GetIO().DisplaySize;
    if (disp.x > 0.0f && disp.y > 0.0f) {
        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(disp);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
        ImGui::Begin("##root", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                     ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus |
                     ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        ImGui::PopStyleVar(2);

        if (g_onboarding) DrawOnboarding(disp);
        else if (g_showSettings) DrawSettingsView(disp);
        else if (g_showIniModal && g_selectedIdx >= 0 && g_selectedIdx < (int)g_games.size()) DrawIniEditorView(disp, g_games[g_selectedIdx]);
        else DrawMainManager(disp);

        ImGui::End();
        DrawToast(disp);
    }

    ImGui::Render();
    const float clear[4] = { 0.031f, 0.043f, 0.063f, 1.0f };
    g_ctx->OMSetRenderTargets(1, &g_rtv, nullptr);
    g_ctx->ClearRenderTargetView(g_rtv, clear);
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    g_swap->Present(g_inSizeMove ? 0 : 1, 0);
    g_inRender = false;
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (ImGui::GetCurrentContext() && ImGui_ImplWin32_WndProcHandler(hwnd, msg, wp, lp)) return 1;
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_GETMINMAXINFO: {
        auto* mmi = reinterpret_cast<MINMAXINFO*>(lp);
        mmi->ptMinTrackSize.x = 760;
        mmi->ptMinTrackSize.y = 500;
        return 0;
    }
    case WM_ENTERSIZEMOVE:
        g_inSizeMove = true;
        SetTimer(hwnd, 1, 16, nullptr);
        return 0;
    case WM_EXITSIZEMOVE:
        g_inSizeMove = false;
        KillTimer(hwnd, 1);
        RenderFrame();
        return 0;
    case WM_TIMER:
        if (wp == 1 && g_inSizeMove) RenderFrame();
        return 0;
    case WM_SIZE:
        if (g_swap && wp != SIZE_MINIMIZED) {
            const UINT w = LOWORD(lp);
            const UINT h = HIWORD(lp);
            if (w > 0 && h > 0) {
                DropTarget();
                g_swap->ResizeBuffers(0, w, h, DXGI_FORMAT_UNKNOWN, 0);
                MakeTarget();
                if (g_imguiReady) RenderFrame();
            }
        }
        return 0;
    case WM_PAINT:
        if (g_imguiReady) {
            ValidateRect(hwnd, nullptr);
            RenderFrame();
            return 0;
        }
        break;
    case WM_DESTROY:
        KillTimer(hwnd, 1);
        PostQuitMessage(0);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    ImGui_ImplWin32_EnableDpiAwareness();

    HBRUSH bgBrush = CreateSolidBrush(RGB(8, 11, 16));
    HICON appIcon = LoadIconW(inst, MAKEINTRESOURCEW(101));
    WNDCLASSEXW wc = { sizeof(wc), CS_CLASSDC, WndProc, 0, 0, inst, appIcon, LoadCursor(nullptr, IDC_ARROW), bgBrush, nullptr, L"ReFixManagerWnd", appIcon };
    RegisterClassExW(&wc);

    // 1.5x default size (1680x1050), clamped to monitor work area, centered on screen
    RECT wa = { 0, 0, 1920, 1080 };
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    const int waW = wa.right - wa.left;
    const int waH = wa.bottom - wa.top;
    const int winW = std::min(1680, std::max(960, waW - 40));
    const int winH = std::min(1050, std::max(640, waH - 40));
    const int winX = wa.left + (waW - winW) / 2;
    const int winY = wa.top  + (waH - winH) / 2;

    g_hwnd = CreateWindowW(wc.lpszClassName, L"ReFix Manager", WS_OVERLAPPEDWINDOW,
                           winX, winY, winW, winH, nullptr, nullptr, inst, nullptr);
    if (!g_hwnd || !CreateDevice(g_hwnd)) return 1;

    BOOL darkTitle = TRUE;
    constexpr DWORD kDwmDarkMode = 20;
    DwmSetWindowAttribute(g_hwnd, kDwmDarkMode, &darkTitle, sizeof(darkTitle));

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    ImGui_ImplWin32_Init(g_hwnd);
    ImGui_ImplDX11_Init(g_dev, g_ctx);

    InitAppPaths();
    LoadManagerConfig();

    g_dpiScale = ImGui_ImplWin32_GetDpiScaleForHwnd(g_hwnd);
    LoadFonts(g_dpiScale * g_fontScale);
    ApplyReFixImGuiStyle(g_dpiScale);
    if (!g_onboarding) ScanAllGames(false);
    g_imguiReady = true;

    ShowWindow(g_hwnd, SW_SHOWDEFAULT);
    UpdateWindow(g_hwnd);
    RenderFrame();

    MSG msg = {};
    while (msg.message != WM_QUIT) {
        if (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
            continue;
        }
        if (IsIconic(g_hwnd)) { Sleep(50); continue; }
        RenderFrame();
    }

    g_imguiReady = false;
    if (g_task.worker.joinable()) g_task.worker.join();
    ReleaseGameIcons();
    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    DropTarget();
    if (g_swap) g_swap->Release();
    if (g_ctx) g_ctx->Release();
    if (g_dev) g_dev->Release();
    if (bgBrush) DeleteObject(bgBrush);
    CoUninitialize();
    return 0;
}
