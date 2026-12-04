#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <io.h>
#include <sys/stat.h>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>

// Generic Valve Steam2 C API (steam.dll) emulator for x86 legacy games.
// Avoids "Unable to load Steam.dll" and satisfies Steam2 startup/subscription checks
// cleanly while reading identity & AppID configuration from ReFix.ini when present.

extern "C" {

enum ESteamError : int {
    eSteamErrorNone = 0,
    eSteamErrorUnknown = 1,
    eSteamErrorBadArg = 2,
    eSteamErrorEOF = 12,
};

enum EDetailedPlatformErrorType : int {
    eNoDetailedErrorAvailable = 0,
};

struct TSteamError {
    int eSteamError;
    int eDetailedErrorType;
    int nDetailedErrorCode;
    char szDesc[256];
};

struct TSteamProgress {
    int bValid;
    unsigned int uPercentDone;
    char szProgress[256];
};

struct TSteamSubscriptionDiscount {
    char szName[256];
    unsigned int uDiscountInCents;
    unsigned int uNumQualifiers;
};

struct TSteamAppStats {
    unsigned int uNumApps;
    unsigned int uMaxNameChars;
    unsigned int uMaxInstallDirNameChars;
    unsigned int uMaxVersionLabelChars;
    unsigned int uMaxLaunchOptions;
    unsigned int uMaxLaunchOptionDescChars;
    unsigned int uMaxLaunchOptionCmdLineChars;
    unsigned int uMaxNumIcons;
    unsigned int uMaxIconSize;
    unsigned int uMaxAccountNameChars;
};

struct TSteamUpdateStats {
    unsigned __int64 uBytesTotal;
    unsigned __int64 uBytesPresent;
};

struct TSteamGlobalUserID {
    unsigned int m_SteamInstanceID;
    union {
        unsigned __int64 As64bits;
        struct {
            unsigned int Low32bits;
            unsigned int High32bits;
        } Split;
    } m_SteamLocalUserID;
};

struct TSteamElemInfo {
    int bIsDir;
    unsigned int uSizeOrCount;
    int bIsLocal;
    char cszName[255];
    long lLastAccessTime;
    long lLastModificationTime;
    long lCreationTime;
};

using SteamCallHandle_t = unsigned int;
using SteamHandle_t = unsigned int;
using KeyValueIteratorCallback_t = void(__cdecl*)(const char* Key, const char* Value, void* pvCKeyValue);

} // extern "C"

namespace {

std::mutex g_mu;
std::string g_userName;
unsigned int g_nextHandle = 1;
unsigned int g_nextFileHandle = 100;

struct FileEntry {
    FILE* fp = nullptr;
    std::string path;
};

struct FindEntry {
    HANDLE hFind = INVALID_HANDLE_VALUE;
    WIN32_FIND_DATAA data{};
    bool firstPending = false;
};

std::unordered_map<unsigned int, FileEntry> g_files;
std::unordered_map<unsigned int, FindEntry> g_finds;

void ClearErr(TSteamError* pError) {
    if (pError) {
        memset(pError, 0, sizeof(TSteamError));
    }
}

void LoadConfiguredPersona() {
    std::lock_guard<std::mutex> lock(g_mu);
    if (!g_userName.empty()) return;

    char exePath[MAX_PATH] = {};
    GetModuleFileNameA(nullptr, exePath, MAX_PATH);
    std::string dir(exePath);
    size_t slash = dir.find_last_of("\\/");
    if (slash != std::string::npos) dir.resize(slash + 1);
    std::string ini = dir + "ReFix.ini";

    char buf[128] = {};
    if (GetPrivateProfileStringA("User", "Name", "", buf, sizeof(buf), ini.c_str()) > 0 && buf[0]) {
        g_userName = buf;
    } else if (GetPrivateProfileStringA("Steam", "PersonaName", "", buf, sizeof(buf), ini.c_str()) > 0 && buf[0]) {
        g_userName = buf;
    } else {
        DWORD len = sizeof(buf);
        if (GetUserNameA(buf, &len) && buf[0]) g_userName = buf;
        else g_userName = "Player";
    }
}

SteamCallHandle_t NextCallHandle() {
    std::lock_guard<std::mutex> lock(g_mu);
    unsigned int h = g_nextHandle++;
    if (g_nextHandle == 0 || g_nextHandle >= 0x80000000u) g_nextHandle = 1;
    return h;
}

std::string ResolveLocalPath(const char* cszFileName) {
    if (!cszFileName) return "";
    std::string p(cszFileName);
    for (char& c : p) {
        if (c == '/') c = '\\';
    }
    while (!p.empty() && p.front() == '\\') p.erase(p.begin());
    return p;
}

void FillElemInfo(const WIN32_FIND_DATAA& fd, TSteamElemInfo* pInfo) {
    if (!pInfo) return;
    memset(pInfo, 0, sizeof(TSteamElemInfo));
    pInfo->bIsDir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ? 1 : 0;
    pInfo->uSizeOrCount = fd.nFileSizeLow;
    pInfo->bIsLocal = 1;
    strncpy_s(pInfo->cszName, sizeof(pInfo->cszName), fd.cFileName, _TRUNCATE);
}

} // namespace

extern "C" {

int __cdecl SteamStartEngine(TSteamError* pError) {
    ClearErr(pError);
    LoadConfiguredPersona();
    return 1;
}

int __cdecl SteamShutdownEngine(TSteamError* pError) {
    ClearErr(pError);
    return 1;
}

int __cdecl SteamStartup(unsigned int uUsingMask, TSteamError* pError) {
    (void)uUsingMask;
    ClearErr(pError);
    LoadConfiguredPersona();
    return 1;
}

int __cdecl SteamCleanup(TSteamError* pError) {
    ClearErr(pError);
    std::lock_guard<std::mutex> lock(g_mu);
    for (auto& kv : g_files) {
        if (kv.second.fp) fclose(kv.second.fp);
    }
    g_files.clear();
    for (auto& kv : g_finds) {
        if (kv.second.hFind != INVALID_HANDLE_VALUE) FindClose(kv.second.hFind);
    }
    g_finds.clear();
    return 1;
}

int __cdecl SteamGetVersion(char* szVersion, unsigned int uVersionBufSize) {
    if (szVersion && uVersionBufSize > 0) {
        strncpy_s(szVersion, uVersionBufSize, "2.0.0.0", _TRUNCATE);
    }
    return 1;
}

void __cdecl SteamClearError(TSteamError* pError) {
    ClearErr(pError);
}

int __cdecl SteamAbortCall(SteamCallHandle_t handle, TSteamError* pError) {
    (void)handle;
    ClearErr(pError);
    return 1;
}

int __cdecl SteamBlockingCall(SteamCallHandle_t handle, unsigned int uProcessPeriod, TSteamError* pError) {
    (void)handle;
    (void)uProcessPeriod;
    ClearErr(pError);
    return 1;
}

int __cdecl SteamProcessCall(SteamCallHandle_t handle, TSteamProgress* pProgress, TSteamError* pError) {
    (void)handle;
    ClearErr(pError);
    if (pProgress) {
        memset(pProgress, 0, sizeof(TSteamProgress));
        pProgress->bValid = 1;
        pProgress->uPercentDone = 100;
    }
    return 1;
}

int __cdecl SteamSetMaxStallCount(unsigned int uNumStalls, TSteamError* pError) {
    (void)uNumStalls;
    ClearErr(pError);
    return 1;
}

int __cdecl SteamGetLocalClientVersion(unsigned int* puBootstrapperVersion, unsigned int* puClientVersion, TSteamError* pError) {
    ClearErr(pError);
    if (puBootstrapperVersion) *puBootstrapperVersion = 2;
    if (puClientVersion) *puClientVersion = 1000;
    return 1;
}

int __cdecl SteamIsSecureComputer(int* pbIsSecure, TSteamError* pError) {
    ClearErr(pError);
    if (pbIsSecure) *pbIsSecure = 1;
    return 1;
}

SteamCallHandle_t __cdecl SteamSetUser(const char* cszUser, int* pbUserSet, TSteamError* pError) {
    ClearErr(pError);
    {
        std::lock_guard<std::mutex> lock(g_mu);
        if (cszUser && cszUser[0]) g_userName = cszUser;
        else if (g_userName.empty()) g_userName = "Player";
    }
    if (pbUserSet) *pbUserSet = 1;
    return NextCallHandle();
}

int __cdecl SteamGetUser(char* szUser, unsigned int uBufSize, unsigned int* puUserLen, TSteamGlobalUserID* pUserId, TSteamError* pError) {
    ClearErr(pError);
    LoadConfiguredPersona();
    std::string name;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        name = g_userName;
    }
    if (szUser && uBufSize > 0) {
        strncpy_s(szUser, uBufSize, name.c_str(), _TRUNCATE);
    }
    if (puUserLen) *puUserLen = (unsigned int)name.size();
    if (pUserId) {
        pUserId->m_SteamInstanceID = 1;
        pUserId->m_SteamLocalUserID.Split.High32bits = 0x01100001u;
        pUserId->m_SteamLocalUserID.Split.Low32bits = 1u;
    }
    return 1;
}

int __cdecl SteamGetCurrentEmailAddress(char* szEmail, unsigned int uBufSize, unsigned int* puEmailLen, TSteamError* pError) {
    ClearErr(pError);
    const char* email = "player@localhost";
    if (szEmail && uBufSize > 0) strncpy_s(szEmail, uBufSize, email, _TRUNCATE);
    if (puEmailLen) *puEmailLen = (unsigned int)strlen(email);
    return 1;
}

SteamCallHandle_t __cdecl SteamIsAppSubscribed(unsigned int uAppId, int* pbIsAppSubscribed, int* pbIsSubscriptionPending, TSteamError* pError) {
    (void)uAppId;
    ClearErr(pError);
    if (pbIsAppSubscribed) *pbIsAppSubscribed = 1;
    if (pbIsSubscriptionPending) *pbIsSubscriptionPending = 0;
    return NextCallHandle();
}

SteamCallHandle_t __cdecl SteamIsSubscribed(unsigned int uSubscriptionId, int* pbIsSubscribed, int* pbIsSubscriptionPending, TSteamError* pError) {
    (void)uSubscriptionId;
    ClearErr(pError);
    if (pbIsSubscribed) *pbIsSubscribed = 1;
    if (pbIsSubscriptionPending) *pbIsSubscriptionPending = 0;
    return NextCallHandle();
}

int __cdecl SteamGetAppDLCStatus(unsigned int uAppId, unsigned int uDLCAccountId, int* pbInstalled, TSteamError* pError) {
    (void)uAppId;
    (void)uDLCAccountId;
    ClearErr(pError);
    if (pbInstalled) *pbInstalled = 1;
    return 1;
}

int __cdecl SteamGetAppPurchaseCountry(unsigned int uAppId, char* szCountry, unsigned int uBufSize, unsigned int* pCountryCodeLen, TSteamError* pError) {
    (void)uAppId;
    ClearErr(pError);
    if (szCountry && uBufSize > 0) strncpy_s(szCountry, uBufSize, "US", _TRUNCATE);
    if (pCountryCodeLen) *pCountryCodeLen = 2;
    return 1;
}

int __cdecl SteamGetAppUserDefinedInfo(unsigned int uAppId, const char* cszPropertyName, char* szPropertyValue, unsigned int uBufSize, unsigned int* puPropertyValueLen, TSteamError* pError) {
    (void)uAppId;
    (void)cszPropertyName;
    ClearErr(pError);
    if (szPropertyValue && uBufSize > 0) szPropertyValue[0] = '\0';
    if (puPropertyValueLen) *puPropertyValueLen = 0;
    return 0;
}

int __cdecl SteamGetAppUserDefinedRecord(unsigned int uAppId, KeyValueIteratorCallback_t AddEntryToKeyValueFunc, void* pvCKeyValue, TSteamError* pError) {
    (void)uAppId;
    (void)AddEntryToKeyValueFunc;
    (void)pvCKeyValue;
    ClearErr(pError);
    return 1;
}

SteamCallHandle_t __cdecl SteamRefreshLogin(const char* cszPassphrase, int bIsSecureComputer, TSteamError* pError) {
    (void)cszPassphrase;
    (void)bIsSecureComputer;
    ClearErr(pError);
    return NextCallHandle();
}

SteamCallHandle_t __cdecl SteamWaitForResources(const char* cszMasterList, TSteamError* pError) {
    (void)cszMasterList;
    ClearErr(pError);
    return NextCallHandle();
}

int __cdecl SteamGetUserType(unsigned int* puUserTypeFlags, TSteamError* pError) {
    ClearErr(pError);
    if (puUserTypeFlags) *puUserTypeFlags = 0;
    return 1;
}

int __cdecl SteamGetAppIds(unsigned int* puIds, unsigned int uMaxIds, TSteamError* pError) {
    ClearErr(pError);
    if (puIds && uMaxIds > 0) puIds[0] = 0;
    return 0;
}

int __cdecl SteamGetNumApps(unsigned int* puNumApps, TSteamError* pError) {
    ClearErr(pError);
    if (puNumApps) *puNumApps = 1;
    return 1;
}

int __cdecl SteamGetAppUpdateStats(unsigned int uAppId, int eStatType, TSteamUpdateStats* pStats, TSteamError* pError) {
    (void)uAppId;
    (void)eStatType;
    ClearErr(pError);
    if (pStats) {
        pStats->uBytesTotal = 0;
        pStats->uBytesPresent = 0;
    }
    return 1;
}

int __cdecl SteamGetTotalUpdateStats(TSteamUpdateStats* pStats, TSteamError* pError) {
    ClearErr(pError);
    if (pStats) {
        pStats->uBytesTotal = 0;
        pStats->uBytesPresent = 0;
    }
    return 1;
}

SteamHandle_t __cdecl SteamOpenFile(const char* cszFileName, const char* cszMode, TSteamError* pError) {
    ClearErr(pError);
    std::string p = ResolveLocalPath(cszFileName);
    FILE* fp = nullptr;
    if (fopen_s(&fp, p.c_str(), cszMode ? cszMode : "rb") != 0 || !fp) {
        if (pError) pError->eSteamError = eSteamErrorUnknown;
        return 0;
    }
    std::lock_guard<std::mutex> lock(g_mu);
    unsigned int h = g_nextFileHandle++;
    g_files[h] = FileEntry{ fp, std::move(p) };
    return h;
}

SteamHandle_t __cdecl SteamOpenFileEx(const char* cszFileName, const char* cszMode, unsigned int* puSize, TSteamError* pError) {
    SteamHandle_t h = SteamOpenFile(cszFileName, cszMode, pError);
    if (!h) return 0;
    if (puSize) {
        std::lock_guard<std::mutex> lock(g_mu);
        auto it = g_files.find(h);
        if (it != g_files.end() && it->second.fp) {
            long cur = ftell(it->second.fp);
            fseek(it->second.fp, 0, SEEK_END);
            long sz = ftell(it->second.fp);
            fseek(it->second.fp, cur, SEEK_SET);
            *puSize = sz >= 0 ? (unsigned int)sz : 0;
        }
    }
    return h;
}

int __cdecl SteamCloseFile(SteamHandle_t file, TSteamError* pError) {
    ClearErr(pError);
    std::lock_guard<std::mutex> lock(g_mu);
    auto it = g_files.find(file);
    if (it == g_files.end()) return 0;
    if (it->second.fp) fclose(it->second.fp);
    g_files.erase(it);
    return 0;
}

unsigned int __cdecl SteamReadFile(void* pBuf, unsigned int uSize, unsigned int uCount, SteamHandle_t file, TSteamError* pError) {
    ClearErr(pError);
    FILE* fp = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        auto it = g_files.find(file);
        if (it != g_files.end()) fp = it->second.fp;
    }
    if (!fp || !pBuf) return 0;
    size_t n = fread(pBuf, uSize, uCount, fp);
    if (n < uCount && feof(fp) && pError) pError->eSteamError = eSteamErrorEOF;
    return (unsigned int)n;
}

unsigned int __cdecl SteamWriteFile(const void* pBuf, unsigned int uSize, unsigned int uCount, SteamHandle_t file, TSteamError* pError) {
    ClearErr(pError);
    FILE* fp = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        auto it = g_files.find(file);
        if (it != g_files.end()) fp = it->second.fp;
    }
    if (!fp || !pBuf) return 0;
    return (unsigned int)fwrite(pBuf, uSize, uCount, fp);
}

int __cdecl SteamSeekFile(SteamHandle_t file, long lOffset, int esMethod, TSteamError* pError) {
    ClearErr(pError);
    FILE* fp = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        auto it = g_files.find(file);
        if (it != g_files.end()) fp = it->second.fp;
    }
    if (!fp) return -1;
    return fseek(fp, lOffset, esMethod);
}

long __cdecl SteamSizeFile(SteamHandle_t file, TSteamError* pError) {
    ClearErr(pError);
    FILE* fp = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        auto it = g_files.find(file);
        if (it != g_files.end()) fp = it->second.fp;
    }
    if (!fp) return -1;
    long cur = ftell(fp);
    fseek(fp, 0, SEEK_END);
    long sz = ftell(fp);
    fseek(fp, cur, SEEK_SET);
    return sz;
}

int __cdecl SteamStat(const char* cszFileName, TSteamElemInfo* pInfo, TSteamError* pError) {
    ClearErr(pError);
    std::string p = ResolveLocalPath(cszFileName);
    WIN32_FIND_DATAA fd{};
    HANDLE h = FindFirstFileA(p.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) {
        if (pError) pError->eSteamError = eSteamErrorUnknown;
        return -1;
    }
    FindClose(h);
    FillElemInfo(fd, pInfo);
    return 0;
}

SteamHandle_t __cdecl SteamFindFirst(const char* cszPattern, int eFilter, TSteamElemInfo* pFindInfo, TSteamError* pError) {
    (void)eFilter;
    ClearErr(pError);
    std::string p = ResolveLocalPath(cszPattern);
    WIN32_FIND_DATAA fd{};
    HANDLE h = FindFirstFileA(p.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) {
        if (pError) pError->eSteamError = eSteamErrorUnknown;
        return 0;
    }
    FillElemInfo(fd, pFindInfo);
    std::lock_guard<std::mutex> lock(g_mu);
    unsigned int fh = g_nextFileHandle++;
    g_finds[fh] = FindEntry{ h, fd, false };
    return fh;
}

int __cdecl SteamFindNext(SteamHandle_t dir, TSteamElemInfo* pFindInfo, TSteamError* pError) {
    ClearErr(pError);
    std::lock_guard<std::mutex> lock(g_mu);
    auto it = g_finds.find(dir);
    if (it == g_finds.end()) return -1;
    if (!FindNextFileA(it->second.hFind, &it->second.data)) {
        if (pError) pError->eSteamError = eSteamErrorEOF;
        return -1;
    }
    FillElemInfo(it->second.data, pFindInfo);
    return 0;
}

int __cdecl SteamFindClose(SteamHandle_t dir, TSteamError* pError) {
    ClearErr(pError);
    std::lock_guard<std::mutex> lock(g_mu);
    auto it = g_finds.find(dir);
    if (it == g_finds.end()) return -1;
    if (it->second.hFind != INVALID_HANDLE_VALUE) FindClose(it->second.hFind);
    g_finds.erase(it);
    return 0;
}

} // extern "C"

BOOL WINAPI DllMain(HINSTANCE hinstDLL, DWORD fdwReason, LPVOID lpvReserved) {
    (void)lpvReserved;
    if (fdwReason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hinstDLL);
    }
    return TRUE;
}
