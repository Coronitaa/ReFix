// =============================================================================
// ReFix - Forwarded winmm.dll Proxy (100% Crash-Proof Dynamic MASM Forwarding)
// =============================================================================
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <wincrypt.h>
#include <string>
#include <vector>
#include <sstream>
#include <cstdio>
#include <stdint.h>
#include <intrin.h>
#pragma comment(lib, "advapi32.lib")

#define WINMM_FORWARD_COUNT 182

extern "C" {
    __declspec(dllexport) FARPROC g_winmmProcs[WINMM_FORWARD_COUNT] = { 0 };
}

static const char* g_winmmNames[WINMM_FORWARD_COUNT] = {
    "CloseDriver",
    "DefDriverProc",
    "DriverCallback",
    "DrvGetModuleHandle",
    "GetDriverModuleHandle",
    "OpenDriver",
    "PlaySound",
    "PlaySoundA",
    "PlaySoundW",
    "SendDriverMessage",
    "WOWAppExit",
    "auxGetDevCapsA",
    "auxGetDevCapsW",
    "auxGetNumDevs",
    "auxGetVolume",
    "auxOutMessage",
    "auxSetVolume",
    "joyConfigChanged",
    "joyGetDevCapsA",
    "joyGetDevCapsW",
    "joyGetNumDevs",
    "joyGetPos",
    "joyGetPosEx",
    "joyGetThreshold",
    "joyReleaseCapture",
    "joySetCapture",
    "joySetThreshold",
    "mciDriverNotify",
    "mciDriverYield",
    "mciExecute",
    "mciFreeCommandResource",
    "mciGetCreatorTask",
    "mciGetDeviceIDA",
    "mciGetDeviceIDFromElementIDA",
    "mciGetDeviceIDFromElementIDW",
    "mciGetDeviceIDW",
    "mciGetDriverData",
    "mciGetErrorStringA",
    "mciGetErrorStringW",
    "mciGetYieldProc",
    "mciLoadCommandResource",
    "mciSendCommandA",
    "mciSendCommandW",
    "mciSendStringA",
    "mciSendStringW",
    "mciSetDriverData",
    "mciSetYieldProc",
    "midiConnect",
    "midiDisconnect",
    "midiInAddBuffer",
    "midiInClose",
    "midiInGetDevCapsA",
    "midiInGetDevCapsW",
    "midiInGetErrorTextA",
    "midiInGetErrorTextW",
    "midiInGetID",
    "midiInGetNumDevs",
    "midiInMessage",
    "midiInOpen",
    "midiInPrepareHeader",
    "midiInReset",
    "midiInStart",
    "midiInStop",
    "midiInUnprepareHeader",
    "midiOutCacheDrumPatches",
    "midiOutCachePatches",
    "midiOutClose",
    "midiOutGetDevCapsA",
    "midiOutGetDevCapsW",
    "midiOutGetErrorTextA",
    "midiOutGetErrorTextW",
    "midiOutGetID",
    "midiOutGetNumDevs",
    "midiOutGetVolume",
    "midiOutLongMsg",
    "midiOutMessage",
    "midiOutOpen",
    "midiOutPrepareHeader",
    "midiOutReset",
    "midiOutSetVolume",
    "midiOutShortMsg",
    "midiOutUnprepareHeader",
    "midiStreamClose",
    "midiStreamOpen",
    "midiStreamOut",
    "midiStreamPause",
    "midiStreamPosition",
    "midiStreamProperty",
    "midiStreamRestart",
    "midiStreamStop",
    "mixerClose",
    "mixerGetControlDetailsA",
    "mixerGetControlDetailsW",
    "mixerGetDevCapsA",
    "mixerGetDevCapsW",
    "mixerGetID",
    "mixerGetLineControlsA",
    "mixerGetLineControlsW",
    "mixerGetLineInfoA",
    "mixerGetLineInfoW",
    "mixerGetNumDevs",
    "mixerMessage",
    "mixerOpen",
    "mixerSetControlDetails",
    "mmDrvInstall",
    "mmGetCurrentTask",
    "mmTaskBlock",
    "mmTaskCreate",
    "mmTaskSignal",
    "mmTaskYield",
    "mmioAdvance",
    "mmioAscend",
    "mmioClose",
    "mmioCreateChunk",
    "mmioDescend",
    "mmioFlush",
    "mmioGetInfo",
    "mmioInstallIOProcA",
    "mmioInstallIOProcW",
    "mmioOpenA",
    "mmioOpenW",
    "mmioRead",
    "mmioRenameA",
    "mmioRenameW",
    "mmioSeek",
    "mmioSendMessage",
    "mmioSetBuffer",
    "mmioSetInfo",
    "mmioStringToFOURCCA",
    "mmioStringToFOURCCW",
    "mmioWrite",
    "mmsystemGetVersion",
    "sndPlaySoundA",
    "sndPlaySoundW",
    "timeBeginPeriod",
    "timeEndPeriod",
    "timeGetDevCaps",
    "timeGetSystemTime",
    "timeGetTime",
    "timeKillEvent",
    "timeSetEvent",
    "waveInAddBuffer",
    "waveInClose",
    "waveInGetDevCapsA",
    "waveInGetDevCapsW",
    "waveInGetErrorTextA",
    "waveInGetErrorTextW",
    "waveInGetID",
    "waveInGetNumDevs",
    "waveInGetPosition",
    "waveInMessage",
    "waveInOpen",
    "waveInPrepareHeader",
    "waveInReset",
    "waveInStart",
    "waveInStop",
    "waveInUnprepareHeader",
    "waveOutBreakLoop",
    "waveOutClose",
    "waveOutGetDevCapsA",
    "waveOutGetDevCapsW",
    "waveOutGetErrorTextA",
    "waveOutGetErrorTextW",
    "waveOutGetID",
    "waveOutGetNumDevs",
    "waveOutGetPitch",
    "waveOutGetPlaybackRate",
    "waveOutGetPosition",
    "waveOutGetVolume",
    "waveOutMessage",
    "waveOutOpen",
    "waveOutPause",
    "waveOutPrepareHeader",
    "waveOutReset",
    "waveOutRestart",
    "waveOutSetPitch",
    "waveOutSetPlaybackRate",
    "waveOutSetVolume",
    "waveOutUnprepareHeader",
    "waveOutWrite"
};

static void InitWinmmProxy() {
    char sysDir[MAX_PATH];
    GetSystemDirectoryA(sysDir, MAX_PATH);
    std::string realWinmmPath = std::string(sysDir) + "\\winmm.dll";
    HMODULE hRealWinmm = LoadLibraryA(realWinmmPath.c_str());
    if (!hRealWinmm) {
        hRealWinmm = LoadLibraryA("C:\\Windows\\System32\\winmm.dll");
    }

    if (hRealWinmm) {
        for (int i = 0; i < WINMM_FORWARD_COUNT; i++) {
            if (g_winmmNames[i]) {
                g_winmmProcs[i] = GetProcAddress(hRealWinmm, g_winmmNames[i]);
            }
        }
    }
}

#pragma comment(lib, "advapi32.lib")

static bool InjectSteamOverlayWinmm(const char* appIdStr) {
#ifdef _WIN64
    const char* overlayDllName = "GameOverlayRenderer64.dll";
#else
    const char* overlayDllName = "GameOverlayRenderer.dll";
#endif

    char steamPath[MAX_PATH] = { 0 };
    DWORD pathSize = sizeof(steamPath);
    HKEY hKey = NULL;

    if (RegOpenKeyExA(HKEY_CURRENT_USER, "Software\\Valve\\Steam", 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        RegQueryValueExA(hKey, "SteamPath", NULL, NULL, (LPBYTE)steamPath, &pathSize);
        RegCloseKey(hKey);
    }
    if (steamPath[0] == '\0') {
        if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, "SOFTWARE\\WOW6432Node\\Valve\\Steam", 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
            pathSize = sizeof(steamPath);
            RegQueryValueExA(hKey, "InstallPath", NULL, NULL, (LPBYTE)steamPath, &pathSize);
            RegCloseKey(hKey);
        }
    }
    if (steamPath[0] == '\0') return false;

    std::string sPath(steamPath);
    for (size_t i = 0; i < sPath.size(); i++) {
        if (sPath[i] == '/') sPath[i] = '\\';
    }

    if (!appIdStr || appIdStr[0] == '\0') appIdStr = "480";

    char pidStr[32];
    sprintf_s(pidStr, sizeof(pidStr), "%lu", GetCurrentProcessId());

    SetEnvironmentVariableA("SteamPath", sPath.c_str());
    SetEnvironmentVariableA("SteamAppId", appIdStr);
    SetEnvironmentVariableA("SteamGameId", appIdStr);
    SetEnvironmentVariableA("SteamOverlayGameId", appIdStr);
    SetEnvironmentVariableA("_SteamInjectionPIDs", pidStr);
    SetEnvironmentVariableA("ENABLE_STEAM_OVERLAY", "1");

    char eventName[128];
    sprintf_s(eventName, sizeof(eventName), "SteamOverlayRunning_%s", appIdStr);
    HANDLE hEvt = CreateEventA(NULL, TRUE, TRUE, eventName);
    (void)hEvt;

    if (GetModuleHandleA(overlayDllName) != NULL) return true;

    std::string fullOverlayPath = sPath + "\\" + overlayDllName;
    HMODULE hOverlay = LoadLibraryA(fullOverlayPath.c_str());
    return (hOverlay != NULL);
}

static uint64_t GenerateMachineUniqueSteamId() {
    char rawString[512] = { 0 };
    HKEY hKey = NULL;
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, "SOFTWARE\\Microsoft\\Cryptography", 0, KEY_READ | KEY_WOW64_64KEY, &hKey) == ERROR_SUCCESS) {
        DWORD dwSize = sizeof(rawString);
        RegQueryValueExA(hKey, "MachineGuid", NULL, NULL, (LPBYTE)rawString, &dwSize);
        RegCloseKey(hKey);
    }
    if (rawString[0] == '\0') {
        char compName[MAX_COMPUTERNAME_LENGTH + 1] = { 0 };
        DWORD compSize = sizeof(compName);
        GetComputerNameA(compName, &compSize);
        char userName[256] = { 0 };
        DWORD userSize = sizeof(userName);
        GetUserNameA(userName, &userSize);
        sprintf_s(rawString, sizeof(rawString), "%s_%s", compName, userName);
    }

    HCRYPTPROV hProv = 0;
    HCRYPTHASH hHash = 0;
    uint32_t accountId = 0;
    if (CryptAcquireContextA(&hProv, NULL, NULL, PROV_RSA_FULL, CRYPT_VERIFYCONTEXT)) {
        if (CryptCreateHash(hProv, CALG_MD5, 0, 0, &hHash)) {
            CryptHashData(hHash, (BYTE*)rawString, (DWORD)strlen(rawString), 0);
            BYTE md5Bytes[16] = { 0 };
            DWORD md5Len = sizeof(md5Bytes);
            if (CryptGetHashParam(hHash, HP_HASHVAL, md5Bytes, &md5Len, 0)) {
                memcpy(&accountId, md5Bytes, sizeof(uint32_t));
            }
            CryptDestroyHash(hHash);
        }
        CryptReleaseContext(hProv, 0);
    }
    if (accountId == 0) {
        accountId = 123456789;
    }
    accountId = (accountId & 0x1FFFFFFF) + 100000000;
    uint64_t baseSteamId = 76561197960265728ULL;
    return baseSteamId + (uint64_t)accountId;
}

static void WriteTextFileIfChanged(const std::string& path, const std::string& content) {
    char existing[2048] = { 0 };
    FILE* f = NULL;
    if (fopen_s(&f, path.c_str(), "rb") == 0 && f) {
        size_t r = fread(existing, 1, sizeof(existing) - 1, f);
        fclose(f);
        if (r == content.size() && memcmp(existing, content.c_str(), r) == 0) {
            return;
        }
    }
    if (fopen_s(&f, path.c_str(), "wb") == 0 && f) {
        fwrite(content.c_str(), 1, content.size(), f);
        fclose(f);
    }
}

static void SyncGoldbergFolder(const std::string& folderPath,
                               const std::string& playerName,
                               const std::string& steamIdStr,
                               const std::string& listenPort,
                               const std::string& customBroadcasts,
                               const std::string& language,
                               const std::string& realAppId,
                               const std::string& dlcs) {
    std::string settingsDir = folderPath + "\\steam_settings";
    CreateDirectoryA(settingsDir.c_str(), NULL);

    WriteTextFileIfChanged(settingsDir + "\\force_account_name.txt", playerName);
    WriteTextFileIfChanged(settingsDir + "\\force_steamid.txt", steamIdStr);
    WriteTextFileIfChanged(settingsDir + "\\force_listen_port.txt", listenPort);
    WriteTextFileIfChanged(settingsDir + "\\force_language.txt", language);
    if (!customBroadcasts.empty()) {
        WriteTextFileIfChanged(settingsDir + "\\custom_broadcasts.txt", customBroadcasts);
    }
    // Delete offline.txt and disable_lan_only.txt so Goldberg runs in online/LAN mode
    DeleteFileA((settingsDir + "\\offline.txt").c_str());
    DeleteFileA((settingsDir + "\\disable_lan_only.txt").c_str());
    WriteTextFileIfChanged(settingsDir + "\\steam_appid.txt", realAppId);
    WriteTextFileIfChanged(folderPath + "\\steam_appid.txt", realAppId);

    std::string userIni = "[user::general]\naccount_name=" + playerName + "\naccount_steamid=" + steamIdStr + "\nlanguage=" + language + "\n";
    WriteTextFileIfChanged(settingsDir + "\\configs.user.ini", userIni);

    std::string mainIni = "[main::general]\nlisten_port=" + listenPort + "\n";
    WriteTextFileIfChanged(settingsDir + "\\configs.main.ini", mainIni);

    const bool unlockAll = (!dlcs.empty() && _stricmp(dlcs.c_str(), "all") == 0);
    std::string appIni = "[app::general]\nappid=" + realAppId + "\n\n[app::dlcs]\nunlock_all=" + (unlockAll ? "1" : "0") + "\n";
    WriteTextFileIfChanged(settingsDir + "\\configs.app.ini", appIni);
}

static bool g_enableConsoleAllowed = false;
static bool g_enableServerBrowserAllowed = false;
static bool g_enableLogAllowed = false;


typedef struct _REFIX_UNICODE_STRING {
    USHORT Length;
    USHORT MaximumLength;
    PWSTR  Buffer;
} REFIX_UNICODE_STRING;

static std::wstring g_syntheticCmdLineW;
static std::string g_syntheticCmdLineA;
static bool g_cmdLineInjected = false;

static void InjectProcessCommandLine(const char* appendCmd) {
    if (g_cmdLineInjected) return;
    if (!appendCmd || appendCmd[0] == '\0') return;

    HMODULE hKBase = GetModuleHandleA("KernelBase.dll");
    if (!hKBase) hKBase = LoadLibraryA("KernelBase.dll");
    if (!hKBase) return;

    uint8_t* pKB_W = (uint8_t*)GetProcAddress(hKBase, "GetCommandLineW");
    uint8_t* pKB_A = (uint8_t*)GetProcAddress(hKBase, "GetCommandLineA");
    if (!pKB_W || !pKB_A) return;

    if (pKB_W[0] != 0x48 || pKB_W[1] != 0x8B || pKB_W[2] != 0x05 || pKB_W[7] != 0xC3) return;
    if (pKB_A[0] != 0x48 || pKB_A[1] != 0x8B || pKB_A[2] != 0x05 || pKB_A[7] != 0xC3) return;

    int32_t dispW = *(int32_t*)(pKB_W + 3);
    wchar_t** ppGlobalW = (wchar_t**)(pKB_W + 7 + dispW);

    int32_t dispA = *(int32_t*)(pKB_A + 3);
    char** ppGlobalA = (char**)(pKB_A + 7 + dispA);

    wchar_t* origW = (ppGlobalW && *ppGlobalW) ? *ppGlobalW : (wchar_t*)L"";
    char* origA = (ppGlobalA && *ppGlobalA) ? *ppGlobalA : (char*)"";

    std::wstring curW = origW;
    std::string curA = origA;

    std::string firstToken = appendCmd;
    size_t sp = firstToken.find(' ');
    if (sp != std::string::npos) firstToken = firstToken.substr(0, sp);
    std::wstring firstTokenW(firstToken.begin(), firstToken.end());

    if (!firstTokenW.empty() && curW.find(firstTokenW) != std::wstring::npos) {
        g_cmdLineInjected = true;
        return;
    }

    std::string appendStr = appendCmd;
    std::wstring toAppendW(appendStr.begin(), appendStr.end());
    g_syntheticCmdLineW = curW + L" " + toAppendW;
    g_syntheticCmdLineA = curA + " " + appendStr;

    DWORD oldProtect = 0;
    if (VirtualProtect(ppGlobalW, sizeof(wchar_t*), PAGE_READWRITE, &oldProtect)) {
        *ppGlobalW = (wchar_t*)g_syntheticCmdLineW.c_str();
        VirtualProtect(ppGlobalW, sizeof(wchar_t*), oldProtect, &oldProtect);
    }
    if (VirtualProtect(ppGlobalA, sizeof(char*), PAGE_READWRITE, &oldProtect)) {
        *ppGlobalA = (char*)g_syntheticCmdLineA.c_str();
        VirtualProtect(ppGlobalA, sizeof(char*), oldProtect, &oldProtect);
    }

#ifdef _WIN64
    uint8_t* pPeb = (uint8_t*)__readgsqword(0x60);
    if (pPeb) {
        uint8_t* pParams = *(uint8_t**)(pPeb + 0x20);
        if (pParams) {
            REFIX_UNICODE_STRING* pCmd = (REFIX_UNICODE_STRING*)(pParams + 0x70);
            pCmd->Buffer = (PWSTR)g_syntheticCmdLineW.c_str();
            pCmd->Length = (USHORT)(g_syntheticCmdLineW.length() * sizeof(wchar_t));
            pCmd->MaximumLength = (USHORT)((g_syntheticCmdLineW.length() + 1) * sizeof(wchar_t));
        }
    }
#endif

    g_cmdLineInjected = true;
}

static DWORD WINAPI WinmmExtraDllsThread(LPVOID param) {
    char* pIni = reinterpret_cast<char*>(param);
    if (!pIni) return 0;
    std::string iniPath(pIni);
    free(pIni);

    char evtName[64];
    sprintf_s(evtName, sizeof(evtName), "Local\\ReFixSteamBoot_%lu", GetCurrentProcessId());
    HANDLE hEvt = CreateEventA(NULL, TRUE, FALSE, evtName);
    if (hEvt && GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(hEvt);
        return 0;
    }

    char autoSteam[32] = "false";
    GetPrivateProfileStringA("Paths", "AutoLoadSteamApi", "false", autoSteam, sizeof(autoSteam), iniPath.c_str());
#ifdef _WIN64
    const char* steamDllName = "steam_api64.dll";
#else
    const char* steamDllName = "steam_api.dll";
#endif
    if ((_stricmp(autoSteam, "true") == 0 || strcmp(autoSteam, "1") == 0) && GetModuleHandleA(steamDllName) == NULL) {
        size_t slash = iniPath.find_last_of("\\/");
        std::string iniDir = (slash != std::string::npos) ? iniPath.substr(0, slash) : "";
        std::string steamPath = iniDir.empty() ? steamDllName : (iniDir + "\\" + steamDllName);
        HMODULE hSteam = LoadLibraryA(steamPath.c_str());
        if (!hSteam) hSteam = LoadLibraryA(steamDllName);
        if (hSteam) {
            typedef bool (*fn_SteamAPI_Init)();
            fn_SteamAPI_Init pInit = (fn_SteamAPI_Init)GetProcAddress(hSteam, "SteamAPI_Init");
            if (pInit) pInit();
        }
    }

    char buf[1024] = "";
    GetPrivateProfileStringA("Paths", "ExtraDLLs", "", buf, sizeof(buf), iniPath.c_str());
    if (buf[0] != '\0') {
        std::stringstream ss(buf);
        std::string dllPath;
        while (std::getline(ss, dllPath, ',')) {
            size_t first = dllPath.find_first_not_of(" \t\r\n");
            size_t last = dllPath.find_last_not_of(" \t\r\n");
            if (first != std::string::npos && last != std::string::npos && last >= first) {
                dllPath = dllPath.substr(first, (last - first + 1));
                if (!dllPath.empty()) {
                    LoadLibraryA(dllPath.c_str());
                }
            }
        }
    }
    return 0;
}

static bool IsHelperOrToolProcess(const std::string& exeName) {
    char envBuf[16] = {};
    if (GetEnvironmentVariableA("REFIX_HELPER_PROCESS", envBuf, sizeof(envBuf)) > 0 && envBuf[0] == '1') {
        return true;
    }
    if (GetEnvironmentVariableA("REFIX_NO_BOOTSTRAP", envBuf, sizeof(envBuf)) > 0 && envBuf[0] == '1') {
        return true;
    }
    std::string lowerName = exeName;
    for (char& c : lowerName) c = (char)::tolower((unsigned char)c);

    return lowerName.find("refix_steamhost") != std::string::npos ||
           lowerName == "refixfusionshared.exe" ||
           lowerName == "refixmod.exe" ||
           lowerName == "gamelaunchhelper.exe" ||
           lowerName == "eosbootstrapper.exe" ||
           lowerName == "unitycrashhandler64.exe" ||
           lowerName == "unitycrashhandler.exe" ||
           lowerName == "crashpad_handler.exe" ||
           lowerName.find("crashhandler") != std::string::npos ||
           lowerName.find("crashpad") != std::string::npos;
}

static std::string g_resolvedBaseDir;
static bool g_isValveOnlineMode = false;

static void LoadAndApplyConfig() {
    char exePath[MAX_PATH];
    GetModuleFileNameA(NULL, exePath, MAX_PATH);
    std::string iniPath(exePath);
    size_t slashPos = iniPath.find_last_of("\\/");
    std::string exeName = (slashPos != std::string::npos) ? iniPath.substr(slashPos + 1) : iniPath;
    if (IsHelperOrToolProcess(exeName)) {
        return;
    }
    std::string baseDir = "";
    size_t pos = iniPath.find_last_of("\\/");
    if (pos != std::string::npos) {
        baseDir = iniPath.substr(0, pos);
    }
    g_resolvedBaseDir = baseDir;
    std::string candidates[] = {
        baseDir + "\\ReFix.ini",
        baseDir + "\\..\\ReFix.ini",
        baseDir + "\\..\\..\\ReFix.ini",
        baseDir + "\\..\\..\\..\\ReFix.ini",
        baseDir + "\\..\\..\\..\\..\\ReFix.ini"
    };
    for (const auto& cand : candidates) {
        if (GetFileAttributesA(cand.c_str()) != INVALID_FILE_ATTRIBUTES) {
            iniPath = cand;
            break;
        }
    }

    char buf[1024];

    // --- Mode Config ---
    char mode[64] = "valve";
    char appendCmd[512] = "";
    GetPrivateProfileStringA("Steam", "AppendCommandLine", "", appendCmd, sizeof(appendCmd), iniPath.c_str());
    if (appendCmd[0] != '\0') {
        InjectProcessCommandLine(appendCmd);
    }

    GetPrivateProfileStringA("Online", "Mode", "valve", mode, sizeof(mode), iniPath.c_str());
    g_isValveOnlineMode = (_stricmp(mode, "valve") == 0 || _stricmp(mode, "steam") == 0);

    // --- Debug & UI Config ---
    GetPrivateProfileStringA("Debug", "EnableConsole", "false", buf, sizeof(buf), iniPath.c_str());
    g_enableConsoleAllowed = (_stricmp(buf, "true") == 0 || strcmp(buf, "1") == 0);

    GetPrivateProfileStringA("Debug", "EnableServerBrowser", "false", buf, sizeof(buf), iniPath.c_str());
    g_enableServerBrowserAllowed = (_stricmp(buf, "true") == 0 || strcmp(buf, "1") == 0);

    GetPrivateProfileStringA("Debug", "EnableLog", "false", buf, sizeof(buf), iniPath.c_str());
    g_enableLogAllowed = (_stricmp(buf, "true") == 0 || strcmp(buf, "1") == 0);

    // --- Steam Config ---
    char maskAppId[64] = "480";
    char realAppId[64] = "0";
    char overlayAppId[64] = "480";
    char enableOverlayStr[64] = "true";
    GetPrivateProfileStringA("Steam", "MaskAppId", "480", maskAppId, sizeof(maskAppId), iniPath.c_str());
    GetPrivateProfileStringA("Steam", "RealAppId", "0", realAppId, sizeof(realAppId), iniPath.c_str());
    GetPrivateProfileStringA("Overlay", "Enabled", "", enableOverlayStr, sizeof(enableOverlayStr), iniPath.c_str());
    if (enableOverlayStr[0] == '\0') {
        GetPrivateProfileStringA("Overlay", "EnableOverlay", "true", enableOverlayStr, sizeof(enableOverlayStr), iniPath.c_str());
    }
    GetPrivateProfileStringA("Overlay", "OverlayAppId", maskAppId, overlayAppId, sizeof(overlayAppId), iniPath.c_str());

    bool enableOverlay = (_stricmp(enableOverlayStr, "true") == 0 || strcmp(enableOverlayStr, "1") == 0);

    if (_stricmp(mode, "valve") == 0 || _stricmp(mode, "steam") == 0) {
        // In Valve Spacewar mode, mask with 480
        SetEnvironmentVariableA("SteamAppId", maskAppId);
        SetEnvironmentVariableA("SteamGameId", maskAppId);
        SetEnvironmentVariableA("SteamOverlayGameId", overlayAppId);
        SetEnvironmentVariableA("STEAM_COMPAT_APP_ID", maskAppId);
    } else {
        // In Goldberg LAN mode, use real AppId
        const char* targetAppId = (realAppId[0] != '\0' && strcmp(realAppId, "0") != 0) ? realAppId : maskAppId;
        SetEnvironmentVariableA("SteamAppId", targetAppId);
        SetEnvironmentVariableA("SteamGameId", targetAppId);
        SetEnvironmentVariableA("SteamOverlayGameId", targetAppId);
        SetEnvironmentVariableA("STEAM_COMPAT_APP_ID", targetAppId);
    }

    if (realAppId[0] != '\0') SetEnvironmentVariableA("REFIX_REAL_APPID", realAppId);

    char language[64] = "english";
    GetPrivateProfileStringA("Steam", "Language", "english", language, sizeof(language), iniPath.c_str());
    SetEnvironmentVariableA("SteamLanguage", language);

    char dlcs[1024] = "";
    GetPrivateProfileStringA("Steam", "DLCs", "", dlcs, sizeof(dlcs), iniPath.c_str());
    if (dlcs[0] != '\0') SetEnvironmentVariableA("REFIX_DLC_LIST", dlcs);

    // Deactivate NVIDIA Reflex overlay for games starting with our overlay
    char blockReflexStr[64] = "true";
    GetPrivateProfileStringA("Overlay", "BlockNvidiaReflex", "true", blockReflexStr, sizeof(blockReflexStr), iniPath.c_str());
    bool blockReflex = (_stricmp(blockReflexStr, "true") == 0 || strcmp(blockReflexStr, "1") == 0);
    if (enableOverlay && blockReflex) {
        SetEnvironmentVariableA("NV_LOWLATENCY_FLASH_INDICATOR", "0");
        SetEnvironmentVariableA("NV_LOW_LATENCY_FLASH_INDICATOR", "0");
        SetEnvironmentVariableA("NV_REFLEX_DISABLE_OVERLAY", "1");
        SetEnvironmentVariableA("NV_DISABLE_REFLEX_OVERLAY", "1");
        SetEnvironmentVariableA("NV_REFLEX_DISABLE", "1");
        SetEnvironmentVariableA("GFE_DISABLE_OVERLAY", "1");
        SetEnvironmentVariableA("DISABLE_VK_LAYER_NV_optimus_1", "1");
        SetEnvironmentVariableA("DISABLE_VK_LAYER_NV_nomad_1", "1");
        SetEnvironmentVariableA("PROTON_NVAPI_DISABLE", "1");
        SetEnvironmentVariableA("DXVK_NVAPI_VKREFLEX", "0");
    }

    // Perform deferred Steam Overlay injection in Valve mode outside loader lock
    if (enableOverlay && (_stricmp(mode, "valve") == 0 || _stricmp(mode, "steam") == 0)) {
        std::string sAppId = (overlayAppId && overlayAppId[0] != '\0') ? overlayAppId : "480";
        char* pAppId = _strdup(sAppId.c_str());
        CreateThread(NULL, 0, [](LPVOID param) -> DWORD {
            char* appId = (char*)param;
            Sleep(800);
            InjectSteamOverlayWinmm(appId);
            free(appId);
            return 0;
        }, pAppId, 0, NULL);
    }

    // --- EOS Config ---
    GetPrivateProfileStringA("EOS", "DeviceIdAuth", "true", buf, sizeof(buf), iniPath.c_str());
    if (std::string(buf) == "true") {
        SetEnvironmentVariableA("EOS_LOGIN_CREDENTIAL_TYPE", "DeviceID");
        SetEnvironmentVariableA("EOS_DEVICE_ID_AUTH", "true");
    }

    GetPrivateProfileStringA("EOS", "EpicAppId", "", buf, sizeof(buf), iniPath.c_str());
    if (buf[0] != '\0') SetEnvironmentVariableA("EOS_APP_ID", buf);

    char playerName[256] = "Player";
    GetPrivateProfileStringA("User", "Name", "", playerName, sizeof(playerName), iniPath.c_str());
    if (playerName[0] == '\0') {
        GetPrivateProfileStringA("User", "PersonaName", "Player", playerName, sizeof(playerName), iniPath.c_str());
    }

    char autoSteamIdStr[64] = "true";
    GetPrivateProfileStringA("User", "AutoGenerateSteamId", "true", autoSteamIdStr, sizeof(autoSteamIdStr), iniPath.c_str());
    bool autoSteamId = (_stricmp(autoSteamIdStr, "true") == 0 || strcmp(autoSteamIdStr, "1") == 0);

    char steamIdBuf[64] = "";
    GetPrivateProfileStringA("User", "SteamId", "", steamIdBuf, sizeof(steamIdBuf), iniPath.c_str());
    std::string finalSteamId = steamIdBuf;

    if (autoSteamId || finalSteamId.empty() || finalSteamId == "0") {
        uint64_t uniqueSid = GenerateMachineUniqueSteamId();
        char sidStr[64];
        sprintf_s(sidStr, sizeof(sidStr), "%llu", uniqueSid);
        finalSteamId = sidStr;
    }

    // Respect [User] IdentityMode=auto and active ReFix Overlay so we do not mask profile identities
    // with machine-generated SteamIDs or default PersonaNames before steam_api initializes.
    char identityMode[32] = "auto";
    GetPrivateProfileStringA("User", "IdentityMode", "auto", identityMode, sizeof(identityMode), iniPath.c_str());
    char overlayEnabledBuf[32] = "true";
    GetPrivateProfileStringA("Overlay", "Enabled", "true", overlayEnabledBuf, sizeof(overlayEnabledBuf), iniPath.c_str());
    char envProfileId[64] = "";
    const bool hasProfileEnv = (GetEnvironmentVariableA("REFIX_PROFILE_ID", envProfileId, sizeof(envProfileId)) > 0 && envProfileId[0] != '\0');
    const bool fixedIdentity = (_stricmp(identityMode, "fixed") == 0);
    const bool overlayEnabled = (_stricmp(overlayEnabledBuf, "true") == 0 || strcmp(overlayEnabledBuf, "1") == 0);

    if (!hasProfileEnv && (fixedIdentity || !overlayEnabled)) {
        SetEnvironmentVariableA("REFIX_USERNAME", playerName);
        SetEnvironmentVariableA("REFIX_USER_NAME", playerName);
        SetEnvironmentVariableA("REFIX_STEAM_PERSONA_NAME", playerName);
        SetEnvironmentVariableA("SteamPersonaName", playerName);
        SetEnvironmentVariableA("REFIX_STEAMID", finalSteamId.c_str());
        SetEnvironmentVariableA("REFIX_STEAM_ID", finalSteamId.c_str());
        SetEnvironmentVariableA("SteamID", finalSteamId.c_str());
    }

    // --- Network / Lobby Config ---
    char listenPort[32] = "47584";
    GetPrivateProfileStringA("Network", "ListenPort", "47584", listenPort, sizeof(listenPort), iniPath.c_str());

    char customBroadcasts[512] = "";
    GetPrivateProfileStringA("Network", "CustomBroadcasts", "", customBroadcasts, sizeof(customBroadcasts), iniPath.c_str());

    GetPrivateProfileStringA("Network", "GameFilter", "", buf, sizeof(buf), iniPath.c_str());
    if (buf[0] != '\0') {
        SetEnvironmentVariableA("REFIX_GAME_FILTER", buf);
    } else {
        std::string dynAppId = (realAppId[0] != '\0' && strcmp(realAppId, "0") != 0) ? realAppId : maskAppId;
        std::string dynFilter = "refix_game_" + dynAppId;
        SetEnvironmentVariableA("REFIX_GAME_FILTER", dynFilter.c_str());
    }

    GetPrivateProfileStringA("Network", "PublicIP", "", buf, sizeof(buf), iniPath.c_str());
    if (buf[0] != '\0') SetEnvironmentVariableA("REFIX_PUBLIC_IP", buf);

    GetPrivateProfileStringA("Network", "LocalIP", "", buf, sizeof(buf), iniPath.c_str());
    if (buf[0] != '\0') SetEnvironmentVariableA("REFIX_LOCAL_IP", buf);

    GetPrivateProfileStringA("Network", "NetworkAdapter", "", buf, sizeof(buf), iniPath.c_str());
    if (buf[0] != '\0') SetEnvironmentVariableA("REFIX_NETWORK_ADAPTER", buf);

    // --- LIVE GOLDBERG SYNCHRONIZATION ---
    // If running in Goldberg LAN mode, dynamically synchronize ReFix.ini values to steam_settings/
    if (_stricmp(mode, "goldberg") == 0 || _stricmp(mode, "offline") == 0 || _stricmp(mode, "lan") == 0) {
        std::string finalAppId = (realAppId[0] != '\0' && strcmp(realAppId, "0") != 0) ? realAppId : maskAppId;

        // Sync root folder
        SyncGoldbergFolder(baseDir, playerName, finalSteamId, listenPort, customBroadcasts, language, finalAppId, dlcs);

        // Scan for Unity/Unreal plugin subdirectories
        WIN32_FIND_DATAA fd;
        HANDLE hFind = FindFirstFileA((baseDir + "\\*_Data").c_str(), &fd);
        if (hFind != INVALID_HANDLE_VALUE) {
            do {
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                    std::string dataPluginDir = baseDir + "\\" + fd.cFileName + "\\Plugins\\x86_64";
                    if (GetFileAttributesA(dataPluginDir.c_str()) != INVALID_FILE_ATTRIBUTES) {
                        SyncGoldbergFolder(dataPluginDir, playerName, finalSteamId, listenPort, customBroadcasts, language, finalAppId, dlcs);
                    }
                    std::string dataPluginDir32 = baseDir + "\\" + fd.cFileName + "\\Plugins\\x86";
                    if (GetFileAttributesA(dataPluginDir32.c_str()) != INVALID_FILE_ATTRIBUTES) {
                        SyncGoldbergFolder(dataPluginDir32, playerName, finalSteamId, listenPort, customBroadcasts, language, finalAppId, dlcs);
                    }
                }
            } while (FindNextFileA(hFind, &fd));
            FindClose(hFind);
        }

        // Unreal Engine Steamworks locations: enumerate Steamv* dynamically so newer SDKs (v161, v164, ...) stay synced
        std::string swRoot = baseDir + "\\..\\..\\..\\Engine\\Binaries\\ThirdParty\\Steamworks\\";
        WIN32_FIND_DATAA swFd{};
        HANDLE hSw = FindFirstFileA((swRoot + "Steamv*").c_str(), &swFd);
        if (hSw != INVALID_HANDLE_VALUE) {
            do {
                if (swFd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
#ifdef _WIN64
                    std::string ueSteam = swRoot + swFd.cFileName + "\\Win64";
#else
                    std::string ueSteam = swRoot + swFd.cFileName + "\\Win32";
#endif
                    if (GetFileAttributesA(ueSteam.c_str()) != INVALID_FILE_ATTRIBUTES) {
                        SyncGoldbergFolder(ueSteam, playerName, finalSteamId, listenPort, customBroadcasts, language, finalAppId, dlcs);
                    }
                }
            } while (FindNextFileA(hSw, &swFd));
            FindClose(hSw);
        }
    }

    // Load ExtraDLLs / AutoLoadSteamApi off the loader lock
    char autoSteamBuf[32] = "false";
    GetPrivateProfileStringA("Paths", "ExtraDLLs", "", buf, sizeof(buf), iniPath.c_str());
    GetPrivateProfileStringA("Paths", "AutoLoadSteamApi", "false", autoSteamBuf, sizeof(autoSteamBuf), iniPath.c_str());
    if (buf[0] != '\0' || _stricmp(autoSteamBuf, "true") == 0 || strcmp(autoSteamBuf, "1") == 0) {
        char* pCopy = _strdup(iniPath.c_str());
        HANDLE hThread = CreateThread(NULL, 0, WinmmExtraDllsThread, pCopy, 0, NULL);
        if (hThread) CloseHandle(hThread);
        else free(pCopy);
    }
}

#include "server_browser_gui.h"

// =============================================================================
// REFIX IN-GAME DEBUG CONSOLE & STANDALONE GUI SERVER BROWSER
// =============================================================================
static bool g_ConsoleAllocated = false;
static bool g_ConsoleVisible = false;
static DWORD g_LastToggleTime = 0;

static void ToggleConsoleWindow() {
    if (!g_ConsoleAllocated) {
        if (AllocConsole()) {
            FILE* fDummy;
            freopen_s(&fDummy, "CONOUT$", "w", stdout);
            freopen_s(&fDummy, "CONOUT$", "w", stderr);
            freopen_s(&fDummy, "CONIN$", "r", stdin);

            HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
            if (hOut != INVALID_HANDLE_VALUE) {
                DWORD dwMode = 0;
                GetConsoleMode(hOut, &dwMode);
                SetConsoleMode(hOut, dwMode | 0x0004);
            }

            SetConsoleTitleA("[ReFix Online Debug Console] - F1 / INSERT to Show/Hide");
            printf("====================================================================\n");
            printf("           ReFix Online Debug Console Initialized\n");
            printf("====================================================================\n");
            printf("[INFO] Process ID: %lu\n", GetCurrentProcessId());
            printf("[INFO] Press F2 or HOME to open Standalone Server Browser GUI\n");
            printf("[INFO] Press F1 or INSERT to Hide/Show this Console Window\n");
            printf("====================================================================\n\n");
            fflush(stdout);

            g_ConsoleAllocated = true;
            g_ConsoleVisible = true;
        }
    } else {
        HWND hConsole = GetConsoleWindow();
        if (hConsole) {
            g_ConsoleVisible = !g_ConsoleVisible;
            ShowWindow(hConsole, g_ConsoleVisible ? SW_SHOW : SW_HIDE);
            if (g_ConsoleVisible) {
                SetForegroundWindow(hConsole);
            }
        }
    }
}

static DWORD WINAPI ConsoleHotkeyThread(LPVOID lpParam) {
    while (true) {
        Sleep(50);
        DWORD now = GetTickCount();
        if (now - g_LastToggleTime > 300) {
            bool keyF2Pressed     = (GetAsyncKeyState(VK_F2) & 0x8000) != 0;
            bool keyHomePressed   = (GetAsyncKeyState(VK_HOME) & 0x8000) != 0;
            bool keyInsertPressed = (GetAsyncKeyState(VK_INSERT) & 0x8000) != 0;
            bool keyF1Pressed     = (GetAsyncKeyState(VK_F1) & 0x8000) != 0;

            if (g_enableServerBrowserAllowed && (keyF2Pressed || keyHomePressed)) {
                g_LastToggleTime = now;
                ShowServerBrowserGUI();
            } else if (g_enableConsoleAllowed && (keyInsertPressed || keyF1Pressed)) {
                g_LastToggleTime = now;
                ToggleConsoleWindow();
            }
        }
    }
    return 0;
}

static void StartConsoleHotkeyMonitor() {
    if (!g_enableConsoleAllowed && !g_enableServerBrowserAllowed) return;  // no hotkey to watch: no polling thread
    HANDLE h = CreateThread(NULL, 0, ConsoleHotkeyThread, NULL, 0, NULL);
    if (h) CloseHandle(h);
}

static INIT_ONCE g_earlyBootOnce = INIT_ONCE_STATIC_INIT;

static HMODULE FindAndPreloadSteamApi(const std::string& baseDir) {
#ifdef _WIN64
    const char* steamDll = "steam_api64.dll";
    const char* subArch = "Win64";
    const char* unityArch = "x86_64";
#else
    const char* steamDll = "steam_api.dll";
    const char* subArch = "Win32";
    const char* unityArch = "x86";
#endif
    if (HMODULE existing = GetModuleHandleA(steamDll)) return existing;
    if (baseDir.empty()) return nullptr;

    std::string direct = baseDir + "\\" + steamDll;
    if (GetFileAttributesA(direct.c_str()) != INVALID_FILE_ATTRIBUTES) {
        if (HMODULE h = LoadLibraryA(direct.c_str())) return h;
    }

    // Unreal Engine: <Project>\Binaries\Win64 -> ..\..\..\Engine\Binaries\ThirdParty\Steamworks\Steamv*\Win64
    std::string swRoot = baseDir + "\\..\\..\\..\\Engine\\Binaries\\ThirdParty\\Steamworks\\";
    WIN32_FIND_DATAA fd{};
    HANDLE hFind = FindFirstFileA((swRoot + "Steamv*").c_str(), &fd);
    if (hFind != INVALID_HANDLE_VALUE) {
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                std::string cand = swRoot + fd.cFileName + "\\" + subArch + "\\" + steamDll;
                if (GetFileAttributesA(cand.c_str()) != INVALID_FILE_ATTRIBUTES) {
                    FindClose(hFind);
                    if (HMODULE h = LoadLibraryA(cand.c_str())) return h;
                    break;
                }
            }
        } while (FindNextFileA(hFind, &fd));
        if (hFind != INVALID_HANDLE_VALUE) FindClose(hFind);
    }

    // Unity: *_Data\Plugins\<arch>\steam_api*.dll
    WIN32_FIND_DATAA ufd{};
    HANDLE hU = FindFirstFileA((baseDir + "\\*_Data").c_str(), &ufd);
    if (hU != INVALID_HANDLE_VALUE) {
        do {
            if (ufd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                std::string cand = baseDir + "\\" + ufd.cFileName + "\\Plugins\\" + unityArch + "\\" + steamDll;
                if (GetFileAttributesA(cand.c_str()) != INVALID_FILE_ATTRIBUTES) {
                    FindClose(hU);
                    if (HMODULE h = LoadLibraryA(cand.c_str())) return h;
                    break;
                }
            }
        } while (FindNextFileA(hU, &ufd));
        if (hU != INVALID_HANDLE_VALUE) FindClose(hU);
    }
    return nullptr;
}

static BOOL CALLBACK EarlyBootOnceCallback(PINIT_ONCE, PVOID, PVOID*) {
#ifdef _WIN64
    HMODULE hSteam = GetModuleHandleA("steam_api64.dll");
    const char* refixWrap = "steam_api64_o.dll";
#else
    HMODULE hSteam = GetModuleHandleA("steam_api.dll");
    const char* refixWrap = "steam_api_o.dll";
#endif
    if (!hSteam && !g_isValveOnlineMode) {
        hSteam = FindAndPreloadSteamApi(g_resolvedBaseDir);
    }
    typedef void (*fn_EarlyBoot_t)();
    fn_EarlyBoot_t fn = hSteam ? (fn_EarlyBoot_t)GetProcAddress(hSteam, "ReFix_EarlyBootHooks") : nullptr;
    if (!fn) {
        if (HMODULE hWrap = GetModuleHandleA(refixWrap)) {
            fn = (fn_EarlyBoot_t)GetProcAddress(hWrap, "ReFix_EarlyBootHooks");
        }
    }
    if (fn) fn();
    return TRUE;
}

static void TriggerEarlySteamHooks() {
    InitOnceExecuteOnce(&g_earlyBootOnce, EarlyBootOnceCallback, nullptr, nullptr);
}

using FnCertOpenSystemStoreW_t = HCERTSTORE (WINAPI*)(HCRYPTPROV_LEGACY, LPCWSTR);
using FnCertOpenStore_t = HCERTSTORE (WINAPI*)(LPCSTR, DWORD, HCRYPTPROV_LEGACY, DWORD, const void*);
static FnCertOpenSystemStoreW_t g_origExeCertOpenSystemStoreW = nullptr;
static FnCertOpenStore_t g_origExeCertOpenStore = nullptr;

static HCERTSTORE WINAPI Early_CertOpenSystemStoreW(HCRYPTPROV_LEGACY hProv, LPCWSTR szSubsystemProtocol) {
    TriggerEarlySteamHooks();
    HMODULE hCrypt = GetModuleHandleW(L"crypt32.dll");
    auto live = hCrypt ? (FnCertOpenSystemStoreW_t)GetProcAddress(hCrypt, "CertOpenSystemStoreW") : nullptr;
    auto fn = live ? live : g_origExeCertOpenSystemStoreW;
    return fn ? fn(hProv, szSubsystemProtocol) : nullptr;
}

static HCERTSTORE WINAPI Early_CertOpenStore(LPCSTR lpszStoreProvider, DWORD dwEncoding, HCRYPTPROV_LEGACY hProv, DWORD dwFlags, const void* pvPara) {
    TriggerEarlySteamHooks();
    HMODULE hCrypt = GetModuleHandleW(L"crypt32.dll");
    auto live = hCrypt ? (FnCertOpenStore_t)GetProcAddress(hCrypt, "CertOpenStore") : nullptr;
    auto fn = live ? live : g_origExeCertOpenStore;
    return fn ? fn(lpszStoreProvider, dwEncoding, hProv, dwFlags, pvPara) : nullptr;
}

static void PatchCrypt32StoreIatInMainExe() {
    HMODULE hExe = GetModuleHandleW(NULL);
    if (!hExe) return;
    __try {
        auto dos = reinterpret_cast<IMAGE_DOS_HEADER*>(hExe);
        if (dos->e_magic != IMAGE_DOS_SIGNATURE) return;
        auto nt = reinterpret_cast<IMAGE_NT_HEADERS*>((uintptr_t)hExe + dos->e_lfanew);
        if (nt->Signature != IMAGE_NT_SIGNATURE) return;
        auto dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
        if (dir.VirtualAddress == 0 || dir.Size == 0) return;
        auto desc = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>((uintptr_t)hExe + dir.VirtualAddress);
        for (; desc->Name != 0; ++desc) {
            const char* modName = reinterpret_cast<const char*>((uintptr_t)hExe + desc->Name);
            if (_stricmp(modName, "crypt32.dll") != 0 || desc->FirstThunk == 0 || !desc->OriginalFirstThunk) continue;
            auto thunk = reinterpret_cast<IMAGE_THUNK_DATA*>((uintptr_t)hExe + desc->FirstThunk);
            auto orig = reinterpret_cast<IMAGE_THUNK_DATA*>((uintptr_t)hExe + desc->OriginalFirstThunk);
            for (; thunk->u1.Function != 0 && orig->u1.AddressOfData != 0; ++thunk, ++orig) {
                if (IMAGE_SNAP_BY_ORDINAL(orig->u1.Ordinal)) continue;
                auto ibn = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>((uintptr_t)hExe + orig->u1.AddressOfData);
                const char* fnName = reinterpret_cast<const char*>(ibn->Name);
                void* hookPtr = nullptr;
                void** origSlot = nullptr;
                if (strcmp(fnName, "CertOpenSystemStoreW") == 0) {
                    hookPtr = (void*)&Early_CertOpenSystemStoreW;
                    origSlot = (void**)&g_origExeCertOpenSystemStoreW;
                } else if (strcmp(fnName, "CertOpenStore") == 0) {
                    hookPtr = (void*)&Early_CertOpenStore;
                    origSlot = (void**)&g_origExeCertOpenStore;
                }
                if (hookPtr && origSlot) {
                    DWORD oldProt = 0;
                    if (VirtualProtect(&thunk->u1.Function, sizeof(void*), PAGE_READWRITE, &oldProt)) {
                        if (!*origSlot) *origSlot = reinterpret_cast<void*>(thunk->u1.Function);
                        thunk->u1.Function = reinterpret_cast<uintptr_t>(hookPtr);
                        VirtualProtect(&thunk->u1.Function, sizeof(void*), oldProt, &oldProt);
                    }
                }
            }
            break;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

static DWORD WINAPI EarlyBootThreadProc(LPVOID) {
    TriggerEarlySteamHooks();
    return 0;
}

extern "C" UINT WINAPI ReFix_timeBeginPeriod(UINT uPeriod) {
    TriggerEarlySteamHooks();
    if (!g_winmmProcs[134]) InitWinmmProxy();
    using Fn = UINT (WINAPI*)(UINT);
    return g_winmmProcs[134] ? ((Fn)g_winmmProcs[134])(uPeriod) : 0;
}

extern "C" DWORD WINAPI ReFix_timeGetTime() {
    TriggerEarlySteamHooks();
    if (!g_winmmProcs[138]) InitWinmmProxy();
    using Fn = DWORD (WINAPI*)();
    return g_winmmProcs[138] ? ((Fn)g_winmmProcs[138])() : GetTickCount();
}

extern "C" __declspec(dllexport) int ReFix() {
    return 1;
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD ul_reason_for_call, LPVOID lpReserved) {
    switch (ul_reason_for_call) {
        case DLL_PROCESS_ATTACH:
            DisableThreadLibraryCalls(hModule);
            InitWinmmProxy();
            LoadAndApplyConfig();
            StartConsoleHotkeyMonitor();
            if (!g_isValveOnlineMode && !g_resolvedBaseDir.empty()) {
                PatchCrypt32StoreIatInMainExe();
                HANDLE hEarly = CreateThread(NULL, 0, EarlyBootThreadProc, NULL, 0, NULL);
                if (hEarly) CloseHandle(hEarly);
            }
            break;
    }
    return TRUE;
}
