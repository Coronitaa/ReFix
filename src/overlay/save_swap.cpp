#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "../mods/mod_host.h"
#include "save_swap.h"
#include "overlay_text.h"
#include "refix_overlay.h"
#include "../unreal_steam_emu.h"

#include <windows.h>
#include <shlobj.h>
#include <tlhelp32.h>
#include <algorithm>
#include <atomic>
#include <cwctype>
#include <fstream>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include "../minhook/MinHook.h"

extern void ReFixLog(const char* fmt, ...);

namespace refix::overlay::saves {
namespace {

constexpr wchar_t kPcOwner[] = L"_pc";

std::wstring KnownFolder(REFKNOWNFOLDERID id) {
    // Fast path: check environment variables first to avoid Shell/COM RPC hangs
    if (IsEqualGUID(id, FOLDERID_RoamingAppData)) {
        wchar_t buf[MAX_PATH] = {};
        if (GetEnvironmentVariableW(L"APPDATA", buf, MAX_PATH) > 0) return buf;
    } else if (IsEqualGUID(id, FOLDERID_LocalAppData)) {
        wchar_t buf[MAX_PATH] = {};
        if (GetEnvironmentVariableW(L"LOCALAPPDATA", buf, MAX_PATH) > 0) return buf;
    } else if (IsEqualGUID(id, FOLDERID_LocalAppDataLow)) {
        wchar_t buf[MAX_PATH] = {};
        if (GetEnvironmentVariableW(L"USERPROFILE", buf, MAX_PATH) > 0) {
            return std::wstring(buf) + L"\\AppData\\LocalLow";
        }
    } else if (IsEqualGUID(id, FOLDERID_SavedGames)) {
        wchar_t buf[MAX_PATH] = {};
        if (GetEnvironmentVariableW(L"USERPROFILE", buf, MAX_PATH) > 0) {
            return std::wstring(buf) + L"\\Saved Games";
        }
    } else if (IsEqualGUID(id, FOLDERID_Documents)) {
        wchar_t buf[MAX_PATH] = {};
        if (GetEnvironmentVariableW(L"USERPROFILE", buf, MAX_PATH) > 0) {
            return std::wstring(buf) + L"\\Documents";
        }
    } else if (IsEqualGUID(id, FOLDERID_ProgramData)) {
        wchar_t buf[MAX_PATH] = {};
        if (GetEnvironmentVariableW(L"ProgramData", buf, MAX_PATH) > 0) return buf;
        if (GetEnvironmentVariableW(L"ALLUSERSPROFILE", buf, MAX_PATH) > 0) return buf;
    }

    PWSTR p = nullptr;
    std::wstring out;
    HRESULT hrCo = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    if (SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_DONT_VERIFY, nullptr, &p)) && p) out = p;
    if (p) CoTaskMemFree(p);
    if (hrCo == S_OK) CoUninitialize();
    return out;
}

static DWORD (WINAPI* TrueGetFileAttributesW)(LPCWSTR) = nullptr;
static BOOL (WINAPI* TrueCreateDirectoryW)(LPCWSTR, LPSECURITY_ATTRIBUTES) = nullptr;

bool IsDir(const std::wstring& p) {
    auto pfnAttr = TrueGetFileAttributesW ? TrueGetFileAttributesW : GetFileAttributesW;
    const DWORD a = pfnAttr(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

void EnsureDir(const std::wstring& path) {
    auto pfnCreate = TrueCreateDirectoryW ? TrueCreateDirectoryW : CreateDirectoryW;
    for (size_t i = 3; i <= path.size(); ++i) {
        if (i == path.size() || path[i] == L'\\') pfnCreate(path.substr(0, i).c_str(), nullptr);
    }
}

std::wstring Sanitize(std::wstring s) {
    for (wchar_t& c : s) {
        if (wcschr(L"<>:\"/\\|?*", c) || c < 32) c = L'_';
    }
    return s;
}

std::vector<std::wstring> Entries(const std::wstring& dir) {
    std::vector<std::wstring> out;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return out;
    do {
        if (wcscmp(fd.cFileName, L".") && wcscmp(fd.cFileName, L"..")) out.push_back(fd.cFileName);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return out;
}

bool Kept(const std::wstring& name, const std::vector<std::wstring>& keep) {
    return std::any_of(keep.begin(), keep.end(), [&](const std::wstring& k) {
        if (k.find(L'*') != std::wstring::npos || k.find(L'?') != std::wstring::npos) {
            auto WildcardMatch = [](auto& self, const wchar_t* pat, const wchar_t* str) -> bool {
                while (*pat) {
                    if (*pat == L'*') {
                        pat++;
                        if (!*pat) return true;
                        while (*str) {
                            if (self(self, pat, str)) return true;
                            str++;
                        }
                        return false;
                    } else if (*pat == L'?' || towlower(*pat) == towlower(*str)) {
                        if (!*str) return false;
                        pat++;
                        str++;
                    } else {
                        return false;
                    }
                }
                return *str == L'\0';
            };
            return WildcardMatch(WildcardMatch, k.c_str(), name.c_str());
        }
        return _wcsicmp(k.c_str(), name.c_str()) == 0;
    });
}

bool CopyTree(const std::wstring& from, const std::wstring& to) {
    if (!IsDir(from)) return CopyFileW(from.c_str(), to.c_str(), TRUE) != 0;
    if (!CreateDirectoryW(to.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) return false;
    for (const std::wstring& e : Entries(from)) {
        if (!CopyTree(from + L"\\" + e, to + L"\\" + e)) return false;
    }
    return true;
}

bool CopyTreeWithKeep(const std::wstring& from, const std::wstring& to, const std::vector<std::wstring>& keep) {
    if (!IsDir(from)) return CopyFileW(from.c_str(), to.c_str(), TRUE) != 0;
    EnsureDir(to);
    for (const std::wstring& e : Entries(from)) {
        if (!Kept(e, keep)) {
            if (!CopyTree(from + L"\\" + e, to + L"\\" + e)) return false;
        }
    }
    return true;
}

void DeleteTree(const std::wstring& path) {
    if (IsDir(path)) {
        for (const std::wstring& e : Entries(path)) DeleteTree(path + L"\\" + e);
        RemoveDirectoryW(path.c_str());
    } else {
        SetFileAttributesW(path.c_str(), FILE_ATTRIBUTE_NORMAL);
        DeleteFileW(path.c_str());
    }
}

// Rename when both sides are on one volume; copy + delete otherwise.
bool MoveOne(const std::wstring& from, const std::wstring& to) {
    if (MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING)) return true;
    if (GetLastError() != ERROR_NOT_SAME_DEVICE) {
        if (CopyTree(from, to)) {
            DeleteTree(from);
            return true;
        }
        return false;
    }
    if (!CopyTree(from, to)) {
        DeleteTree(to);
        return false;
    }
    DeleteTree(from);
    return true;
}

// Moves every entry of `from` (except `keep`) into `to`.
bool MoveEntries(const std::wstring& from, const std::wstring& to, const std::vector<std::wstring>& keep) {
    std::vector<std::wstring> names;
    for (const std::wstring& e : Entries(from)) {
        if (!Kept(e, keep)) names.push_back(e);
    }
    if (names.empty()) return true;
    EnsureDir(to);
    for (const std::wstring& e : names) {
        std::wstring dst = to + L"\\" + e;
        if (GetFileAttributesW(dst.c_str()) != INVALID_FILE_ATTRIBUTES) {
            DeleteTree(dst);
        }
    }
    std::vector<std::wstring> moved;
    for (const std::wstring& e : names) {
        if (!MoveOne(from + L"\\" + e, to + L"\\" + e)) {
            DWORD err = GetLastError();
            std::wstring lower = e;
            for (auto& c : lower) c = towlower(c);
            bool isLockOrLog = lower.find(L"lock") != std::wstring::npos || lower.find(L"log") != std::wstring::npos ||
                               lower.find(L"tmp") != std::wstring::npos || lower.find(L"sentry") != std::wstring::npos ||
                               lower.find(L"cache") != std::wstring::npos;
            if (isLockOrLog) {
                ReFixLog("[Saves] Skipping runtime/diagnostic file '%s' (error %lu)", ToUtf8(from + L"\\" + e).c_str(), err);
                continue;
            }
            ReFixLog("[Saves] Could not move '%s' (error %lu); rolling back", ToUtf8(from + L"\\" + e).c_str(), err);
            for (const std::wstring& m : moved) MoveOne(to + L"\\" + m, from + L"\\" + m);
            return false;
        }
        moved.push_back(e);
    }
    return true;
}

std::wstring OwnersIni() { return profiles::RootDir() + L"\\saves.ini"; }

std::wstring ReadOwner(const std::wstring& label) {
    wchar_t buf[64] = {};
    GetPrivateProfileStringW(L"Owners", label.c_str(), L"", buf, 64, OwnersIni().c_str());
    return buf;
}

void WriteOwner(const std::wstring& label, const std::wstring& owner) {
    const std::wstring ini = OwnersIni();
    if (GetFileAttributesW(ini.c_str()) == INVALID_FILE_ATTRIBUTES) {
        EnsureDir(profiles::RootDir());
        // UTF-16 BOM so non-ASCII labels survive WritePrivateProfileStringW.
        HANDLE h = CreateFileW(ini.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            const WORD bom = 0xFEFF;
            DWORD written = 0;
            WriteFile(h, &bom, sizeof(bom), &written, nullptr);
            CloseHandle(h);
        }
    }
    WritePrivateProfileStringW(L"Owners", label.c_str(), owner.c_str(), ini.c_str());
}

std::wstring StashDir(const std::wstring& owner, const std::wstring& label) {
    if (owner == kPcOwner) return profiles::RootDir() + L"\\Saves\\_pc\\" + label;
    return profiles::ProfileDir(owner) + L"\\Saves\\" + label;
}

std::wstring ExePath() {
    wchar_t path[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    return path;
}

std::wstring Parent(const std::wstring& p) {
    const size_t s = p.find_last_of(L'\\');
    return s == std::wstring::npos ? std::wstring() : p.substr(0, s);
}

std::wstring Leaf(const std::wstring& p) {
    const size_t s = p.find_last_of(L'\\');
    return s == std::wstring::npos ? p : p.substr(s + 1);
}

// <Root>\<Project>\Binaries\Win64\<exe>, with <Root>\Engine next to the project.
bool DetectUnreal(Location& out) {
    const std::wstring bin = Parent(ExePath());                  // ...\Binaries\Win64
    const std::wstring binaries = Parent(bin);
    if (_wcsicmp(Leaf(binaries).c_str(), L"Binaries") != 0) return false;
    const std::wstring projectDir = Parent(binaries);
    const std::wstring project = Leaf(projectDir);
    if (project.empty() || _wcsicmp(project.c_str(), L"Engine") == 0) return false;
    if (!IsDir(Parent(projectDir) + L"\\Engine") && !IsDir(projectDir + L"\\Content")) return false;
    const std::wstring local = KnownFolder(FOLDERID_LocalAppData);
    if (local.empty()) return false;
    out.label = L"UE_" + Sanitize(project);
    out.live = local + L"\\" + project;
    return true;
}

// Locate and read <exe dir>\<exe name>_Data\app.info (with fallback to any *_Data\app.info)
bool FindUnityAppInfo(std::string& company, std::string& product) {
    const std::wstring exe = ExePath();
    std::wstring name = Leaf(exe);
    const size_t dot = name.find_last_of(L'.');
    if (dot != std::wstring::npos) name.resize(dot);

    std::wstring appInfoPath = Parent(exe) + L"\\" + name + L"_Data\\app.info";
    if (GetFileAttributesW(appInfoPath.c_str()) == INVALID_FILE_ATTRIBUTES) {
        WIN32_FIND_DATAW fd;
        HANDLE hFind = FindFirstFileW((Parent(exe) + L"\\*_Data").c_str(), &fd);
        if (hFind != INVALID_HANDLE_VALUE) {
            do {
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                    std::wstring cand = Parent(exe) + L"\\" + fd.cFileName + L"\\app.info";
                    if (GetFileAttributesW(cand.c_str()) != INVALID_FILE_ATTRIBUTES) {
                        appInfoPath = cand;
                        break;
                    }
                }
            } while (FindNextFileW(hFind, &fd));
            FindClose(hFind);
        }
    }

    std::ifstream f(appInfoPath, std::ios::binary);
    if (!f) return false;
    std::getline(f, company);
    std::getline(f, product);
    auto clean = [](std::string& s) {
        if (s.size() >= 3 && (unsigned char)s[0] == 0xEF && (unsigned char)s[1] == 0xBB && (unsigned char)s[2] == 0xBF) s.erase(0, 3);
        while (!s.empty() && (s.back() == '\r' || s.back() == '\n')) s.pop_back();
    };
    clean(company);
    clean(product);
    return !product.empty();
}

// <exe dir>\<exe name>_Data\app.info: company on the first line, product on the second (UTF-8).
bool DetectUnity(Location& out) {
    std::string company, product;
    if (!FindUnityAppInfo(company, product)) return false;
    if (company.empty() || product.empty()) return false;
    const std::wstring low = KnownFolder(FOLDERID_LocalAppDataLow);
    if (low.empty()) return false;
    const std::wstring wc = FromUtf8(company), wp = FromUtf8(product);
    out.label = L"Unity_" + Sanitize(wc) + L"_" + Sanitize(wp);
    out.live = low + L"\\" + wc + L"\\" + wp;
    // Unity has its log open from the first frame; its analytics cache is not a save.
    out.keepLive = { L"Player.log", L"Player-prev.log", L"output_log.txt", L"Unity", L"sentry-unity.lock", L"*.lock", L"*.log", L"*.tmp", L"Sentry", L"SentryNative", L"eventcache" };
    return true;
}

// Intercepts entire application root under %APPDATA%\<Product> or %APPDATA%\<Company>\<Product>
bool DetectUnityRoaming(Location& out) {
    std::string company, product;
    if (!FindUnityAppInfo(company, product)) return false;
    if (product.empty()) return false;

    const std::wstring roaming = KnownFolder(FOLDERID_RoamingAppData);
    if (roaming.empty()) return false;

    const std::wstring wc = FromUtf8(company);
    const std::wstring wp = FromUtf8(product);

    std::wstring wpNoSpace = wp;
    wpNoSpace.erase(std::remove_if(wpNoSpace.begin(), wpNoSpace.end(), iswspace), wpNoSpace.end());

    std::wstring targetSaveDir;
    std::wstring labelPart;

    if (IsDir(roaming + L"\\" + wpNoSpace)) {
        targetSaveDir = roaming + L"\\" + wpNoSpace;
        labelPart = wpNoSpace;
    } else if (IsDir(roaming + L"\\" + wp)) {
        targetSaveDir = roaming + L"\\" + wp;
        labelPart = wp;
    } else if (!wc.empty() && IsDir(roaming + L"\\" + wc + L"\\" + wp)) {
        targetSaveDir = roaming + L"\\" + wc + L"\\" + wp;
        labelPart = wc + L"_" + wp;
    } else {
        targetSaveDir = roaming + L"\\" + wp;
        labelPart = wp;
    }

    out.label = L"Unity_Roaming_" + Sanitize(labelPart);
    out.live = targetSaveDir;
    out.keepLive = { L"*.lock", L"*.log", L"*.tmp" };
    return true;
}

// Detects %USERPROFILE%\Saved Games\<Game>
bool DetectSavedGames(Location& out) {
    std::string company, product;
    std::wstring gameName;
    if (FindUnityAppInfo(company, product)) {
        gameName = FromUtf8(product);
    } else {
        const std::wstring exe = ExePath();
        std::wstring name = Leaf(exe);
        const size_t dot = name.find_last_of(L'.');
        if (dot != std::wstring::npos) name.resize(dot);
        gameName = name;
    }
    if (gameName.empty()) return false;

    const std::wstring savedGames = KnownFolder(FOLDERID_SavedGames);
    if (savedGames.empty()) return false;

    std::wstring targetDir = savedGames + L"\\" + gameName;
    if (!IsDir(targetDir)) return false;

    out.label = L"SavedGames_" + Sanitize(gameName);
    out.live = targetDir;
    out.keepLive = { L"*.lock", L"*.log", L"*.tmp" };
    return true;
}

// Detects Documents\My Games\<Game>
bool DetectMyGames(Location& out) {
    std::string company, product;
    std::wstring gameName;
    if (FindUnityAppInfo(company, product)) {
        gameName = FromUtf8(product);
    } else {
        const std::wstring exe = ExePath();
        std::wstring name = Leaf(exe);
        const size_t dot = name.find_last_of(L'.');
        if (dot != std::wstring::npos) name.resize(dot);
        gameName = name;
    }
    if (gameName.empty()) return false;

    const std::wstring docs = KnownFolder(FOLDERID_Documents);
    if (docs.empty()) return false;

    std::wstring targetDir = docs + L"\\My Games\\" + gameName;
    if (!IsDir(targetDir)) return false;

    out.label = L"MyGames_" + Sanitize(gameName);
    out.live = targetDir;
    out.keepLive = { L"*.lock", L"*.log", L"*.tmp" };
    return true;
}

bool ReadExeVersionField(const std::wstring& exePath, const wchar_t* fieldName, std::wstring& outValue) {
    outValue.clear();
    HMODULE hVer = LoadLibraryW(L"version.dll");
    if (!hVer) return false;
    using FnSize = DWORD(WINAPI*)(LPCWSTR, LPDWORD);
    using FnInfo = BOOL(WINAPI*)(LPCWSTR, DWORD, DWORD, LPVOID);
    using FnQuery = BOOL(WINAPI*)(LPCVOID, LPCWSTR, LPVOID*, PUINT);
    auto pSize = (FnSize)GetProcAddress(hVer, "GetFileVersionInfoSizeW");
    auto pInfo = (FnInfo)GetProcAddress(hVer, "GetFileVersionInfoW");
    auto pQuery = (FnQuery)GetProcAddress(hVer, "VerQueryValueW");
    if (!pSize || !pInfo || !pQuery) return false;
    DWORD dummy = 0;
    DWORD sz = pSize(exePath.c_str(), &dummy);
    if (!sz) return false;
    std::vector<uint8_t> buf(sz);
    if (!pInfo(exePath.c_str(), 0, sz, buf.data())) return false;
    struct LangCp { WORD lang; WORD cp; };
    LangCp* trans = nullptr;
    UINT transLen = 0;
    if (pQuery(buf.data(), L"\\VarFileInfo\\Translation", (LPVOID*)&trans, &transLen) && trans && transLen >= sizeof(LangCp)) {
        wchar_t sub[128] = {};
        swprintf_s(sub, L"\\StringFileInfo\\%04x%04x\\%s", trans[0].lang, trans[0].cp, fieldName);
        wchar_t* val = nullptr;
        UINT valLen = 0;
        if (pQuery(buf.data(), sub, (LPVOID*)&val, &valLen) && val && valLen > 0) {
            outValue = val;
            while (!outValue.empty() && (outValue.back() == L' ' || outValue.back() == L'\0')) outValue.pop_back();
            return !outValue.empty();
        }
    }
    return false;
}

std::wstring NormalizePath(const wchar_t* in);

bool DetectProgramData(Location& out) {
    const std::wstring pd = KnownFolder(FOLDERID_ProgramData);
    if (pd.empty()) return false;
    const std::wstring exe = ExePath();
    std::wstring exeDir = NormalizePath(Parent(exe).c_str());
    std::wstring stem = Leaf(exe);
    const size_t dot = stem.find_last_of(L'.');
    if (dot != std::wstring::npos) stem.resize(dot);
    if (stem.empty()) return false;

    std::wstring company, product;
    ReadExeVersionField(exe, L"CompanyName", company);
    ReadExeVersionField(exe, L"ProductName", product);

    auto tryCandidate = [&](const std::wstring& rel, const std::wstring& labelPart) -> bool {
        if (rel.empty()) return false;
        std::wstring full = pd + L"\\" + rel;
        if (!IsDir(full)) return false;
        // Stub-unpacked executables (e.g. ProgramData\<Vendor>\<Game>\unpacked.exe) live alongside data/userdata:
        // never relocate the executable's own directory; isolate a save subfolder inside it instead.
        if (!exeDir.empty() && NormalizePath(full.c_str()) == exeDir) {
            for (const wchar_t* sub : { L"userdata", L"saves", L"save" }) {
                std::wstring subFull = full + L"\\" + sub;
                if (IsDir(subFull)) {
                    out.label = L"ProgramData_" + Sanitize(labelPart) + L"_" + sub;
                    out.live = subFull;
                    out.keepLive = { L"*.lock", L"*.log", L"*.tmp" };
                    return true;
                }
            }
            return false;
        }
        out.label = L"ProgramData_" + Sanitize(labelPart);
        out.live = full;
        out.keepLive = { L"*.lock", L"*.log", L"*.tmp" };
        return true;
    };

    if (!company.empty()) {
        if (tryCandidate(company + L"\\" + stem, company + L"_" + stem)) return true;
        if (!product.empty() && tryCandidate(company + L"\\" + product, company + L"_" + product)) return true;
    }
    if (!product.empty() && tryCandidate(product, product)) return true;
    if (tryCandidate(stem, stem)) return true;
    return false;
}

std::wstring RegLower(std::wstring s) {
    for (wchar_t& c : s) c = (wchar_t)towlower(c);
    return s;
}

std::wstring NormalizeRegSubkey(const wchar_t* s) {
    if (!s || !*s) return L"";
    std::wstring raw(s);
    for (wchar_t& c : raw) {
        if (c == L'/') c = L'\\';
        else c = (wchar_t)towlower(c);
    }
    std::wstring out;
    out.reserve(raw.size());
    bool prevSlash = false;
    for (wchar_t c : raw) {
        if (c == L'\\') {
            if (!out.empty() && !prevSlash) { out.push_back(L'\\'); prevSlash = true; }
        } else {
            out.push_back(c);
            prevSlash = false;
        }
    }
    while (!out.empty() && out.back() == L'\\') out.pop_back();
    return out;
}

struct UnityRegTarget {
    bool valid = false;
    std::wstring company;
    std::wstring product;
    std::wstring liveSubkey;       // Software\<Company>\<Product>
    std::wstring liveLower;        // software\<company>\<product>
    std::wstring companyLower;     // software\<company>
    std::wstring regLabel;         // Unity_Registry_<Company>_<Product>
};

UnityRegTarget GetUnityRegistryTarget() {
    UnityRegTarget t;
    std::string comp, prod;
    if (!FindUnityAppInfo(comp, prod)) return t;
    const std::wstring wc = FromUtf8(comp), wp = FromUtf8(prod);
    if (wc.empty() || wp.empty()) return t;
    const std::wstring cl = RegLower(wc), pl = RegLower(wp);
    if (cl == L"unity" || cl == L"microsoft" || cl == L"valve" || pl == L"unity") return t;
    t.valid = true;
    t.company = wc;
    t.product = wp;
    t.liveSubkey = L"Software\\" + wc + L"\\" + wp;
    t.liveLower = L"software\\" + cl + L"\\" + pl;
    t.companyLower = L"software\\" + cl;
    t.regLabel = L"Unity_Registry_" + Sanitize(wc) + L"_" + Sanitize(wp);
    return t;
}

bool RegKeyHasDataBypass(const std::wstring& subkey) {
    if (subkey.empty()) return false;
    ScopedBypass bypass;
    HKEY hk = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, subkey.c_str(), 0, KEY_READ, &hk) != ERROR_SUCCESS || !hk) return false;
    DWORD numSub = 0, numVals = 0;
    LSTATUS st = RegQueryInfoKeyW(hk, nullptr, nullptr, nullptr, &numSub, nullptr, nullptr, &numVals, nullptr, nullptr, nullptr, nullptr);
    RegCloseKey(hk);
    return st == ERROR_SUCCESS && (numSub > 0 || numVals > 0);
}

void AppendPod(std::vector<uint8_t>& buf, uint32_t v) {
    const uint8_t* p = (const uint8_t*)&v;
    buf.insert(buf.end(), p, p + sizeof(v));
}

bool ReadPod(const uint8_t*& cur, const uint8_t* end, uint32_t& v) {
    if ((size_t)(end - cur) < sizeof(v)) return false;
    memcpy(&v, cur, sizeof(v));
    cur += sizeof(v);
    return true;
}

bool SerializeRegNode(HKEY hKey, std::vector<uint8_t>& out, int depth = 0) {
    if (depth > 8) return true;
    DWORD numSub = 0, maxSubLen = 0, numVals = 0, maxValNameLen = 0, maxValDataLen = 0;
    if (RegQueryInfoKeyW(hKey, nullptr, nullptr, nullptr, &numSub, &maxSubLen, nullptr, &numVals, &maxValNameLen, &maxValDataLen, nullptr, nullptr) != ERROR_SUCCESS) {
        return false;
    }
    const size_t countPos = out.size();
    AppendPod(out, 0);
    uint32_t writtenVals = 0;
    std::vector<wchar_t> vname(maxValNameLen + 2, 0);
    std::vector<uint8_t> vdata(maxValDataLen + 4, 0);
    for (DWORD i = 0; i < numVals; ++i) {
        DWORD nameLen = (DWORD)vname.size();
        DWORD type = 0;
        DWORD dataLen = (DWORD)vdata.size();
        if (RegEnumValueW(hKey, i, vname.data(), &nameLen, nullptr, &type, vdata.data(), &dataLen) == ERROR_SUCCESS) {
            AppendPod(out, nameLen);
            const uint8_t* np = (const uint8_t*)vname.data();
            out.insert(out.end(), np, np + nameLen * sizeof(wchar_t));
            AppendPod(out, type);
            AppendPod(out, dataLen);
            out.insert(out.end(), vdata.data(), vdata.data() + dataLen);
            ++writtenVals;
        }
    }
    memcpy(out.data() + countPos, &writtenVals, sizeof(writtenVals));

    const size_t subPos = out.size();
    AppendPod(out, 0);
    uint32_t writtenSubs = 0;
    std::vector<wchar_t> sname(maxSubLen + 2, 0);
    for (DWORD i = 0; i < numSub; ++i) {
        DWORD sLen = (DWORD)sname.size();
        if (RegEnumKeyExW(hKey, i, sname.data(), &sLen, nullptr, nullptr, nullptr, nullptr) == ERROR_SUCCESS) {
            HKEY child = nullptr;
            if (RegOpenKeyExW(hKey, sname.data(), 0, KEY_READ, &child) == ERROR_SUCCESS && child) {
                AppendPod(out, sLen);
                const uint8_t* sp = (const uint8_t*)sname.data();
                out.insert(out.end(), sp, sp + sLen * sizeof(wchar_t));
                SerializeRegNode(child, out, depth + 1);
                RegCloseKey(child);
                ++writtenSubs;
            }
        }
    }
    memcpy(out.data() + subPos, &writtenSubs, sizeof(writtenSubs));
    return true;
}

bool DeserializeRegNode(HKEY hKey, const uint8_t*& cur, const uint8_t* end, int depth = 0) {
    if (depth > 8) return false;
    uint32_t valCount = 0;
    if (!ReadPod(cur, end, valCount)) return false;
    for (uint32_t i = 0; i < valCount; ++i) {
        uint32_t nLen = 0, type = 0, dLen = 0;
        if (!ReadPod(cur, end, nLen)) return false;
        if ((size_t)(end - cur) < (size_t)nLen * sizeof(wchar_t)) return false;
        std::wstring name((const wchar_t*)cur, nLen);
        cur += (size_t)nLen * sizeof(wchar_t);
        if (!ReadPod(cur, end, type) || !ReadPod(cur, end, dLen)) return false;
        if ((size_t)(end - cur) < dLen) return false;
        RegSetValueExW(hKey, name.c_str(), 0, type, cur, dLen);
        cur += dLen;
    }
    uint32_t subCount = 0;
    if (!ReadPod(cur, end, subCount)) return false;
    for (uint32_t i = 0; i < subCount; ++i) {
        uint32_t sLen = 0;
        if (!ReadPod(cur, end, sLen)) return false;
        if ((size_t)(end - cur) < (size_t)sLen * sizeof(wchar_t)) return false;
        std::wstring subName((const wchar_t*)cur, sLen);
        cur += (size_t)sLen * sizeof(wchar_t);
        HKEY child = nullptr;
        if (RegCreateKeyExW(hKey, subName.c_str(), 0, nullptr, 0, KEY_ALL_ACCESS, nullptr, &child, nullptr) == ERROR_SUCCESS && child) {
            DeserializeRegNode(child, cur, end, depth + 1);
            RegCloseKey(child);
        } else {
            return false;
        }
    }
    return true;
}

constexpr char kRegMagic[8] = { 'R', 'F', 'X', 'R', 'E', 'G', '1', '\0' };

bool ExportRegSubkeyToFile(const std::wstring& hkcuSubkey, const std::wstring& filePath) {
    ScopedBypass bypass;
    HKEY hk = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, hkcuSubkey.c_str(), 0, KEY_READ, &hk) != ERROR_SUCCESS || !hk) return false;
    std::vector<uint8_t> buf(kRegMagic, kRegMagic + 8);
    const bool ok = SerializeRegNode(hk, buf);
    RegCloseKey(hk);
    if (!ok) return false;
    EnsureDir(Parent(filePath));
    std::ofstream out(filePath, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out.write((const char*)buf.data(), (std::streamsize)buf.size());
    return (bool)out;
}

bool ImportFileToRegSubkey(const std::wstring& filePath, const std::wstring& hkcuSubkey, bool clearExisting) {
    ScopedBypass bypass;
    std::ifstream in(filePath, std::ios::binary);
    if (!in) return false;
    std::vector<uint8_t> buf((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (buf.size() < 8 || memcmp(buf.data(), kRegMagic, 8) != 0) return false;
    if (clearExisting) RegDeleteTreeW(HKEY_CURRENT_USER, hkcuSubkey.c_str());
    HKEY hk = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, hkcuSubkey.c_str(), 0, nullptr, 0, KEY_ALL_ACCESS, nullptr, &hk, nullptr) != ERROR_SUCCESS || !hk) {
        return false;
    }
    const uint8_t* cur = buf.data() + 8;
    const uint8_t* end = buf.data() + buf.size();
    const bool ok = DeserializeRegNode(hk, cur, end);
    RegCloseKey(hk);
    return ok;
}

bool CopyRegSubkey(const std::wstring& srcSubkey, const std::wstring& dstSubkey) {
    ScopedBypass bypass;
    HKEY src = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, srcSubkey.c_str(), 0, KEY_READ, &src) != ERROR_SUCCESS || !src) return false;
    std::vector<uint8_t> buf;
    const bool serOk = SerializeRegNode(src, buf);
    RegCloseKey(src);
    if (!serOk) return false;
    HKEY dst = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, dstSubkey.c_str(), 0, nullptr, 0, KEY_ALL_ACCESS, nullptr, &dst, nullptr) != ERROR_SUCCESS || !dst) return false;
    const uint8_t* cur = buf.data();
    const uint8_t* end = buf.data() + buf.size();
    const bool ok = DeserializeRegNode(dst, cur, end);
    RegCloseKey(dst);
    return ok;
}

} // namespace

bool OtherInstanceRunning() {
    wchar_t restartPidBuf[16] = {};
    DWORD restartPid = 0;
    if (GetEnvironmentVariableW(L"REFIX_RESTART_PID", restartPidBuf, 16) > 0) {
        restartPid = wcstoul(restartPidBuf, nullptr, 10);
    }

    const std::wstring self = Leaf(ExePath());
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W pe = { sizeof(pe) };
    bool found = false;
    for (BOOL ok = Process32FirstW(snap, &pe); ok && !found; ok = Process32NextW(snap, &pe)) {
        if (pe.th32ProcessID == GetCurrentProcessId() || pe.th32ProcessID == restartPid) continue;
        if (_wcsicmp(pe.szExeFile, self.c_str()) == 0) {
            HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pe.th32ProcessID);
            if (proc) {
                DWORD code = 0;
                if (GetExitCodeProcess(proc, &code) && code == STILL_ACTIVE) {
                    found = true;
                }
                CloseHandle(proc);
            } else if (GetLastError() == ERROR_ACCESS_DENIED) {
                found = true;
            }
        }
    }
    CloseHandle(snap);
    return found;
}

void ForgetOwner(const std::wstring& profileId) {
    std::vector<wchar_t> buf(32 * 1024);
    const DWORD n = GetPrivateProfileSectionW(L"Owners", buf.data(), (DWORD)buf.size(), OwnersIni().c_str());
    for (const wchar_t* p = buf.data(); p < buf.data() + n && *p; p += wcslen(p) + 1) {
        const std::wstring entry = p;
        const size_t eq = entry.find(L'=');
        if (eq != std::wstring::npos && entry.substr(eq + 1) == profileId)
            WritePrivateProfileStringW(L"Owners", entry.substr(0, eq).c_str(), nullptr, OwnersIni().c_str());
    }
}

namespace {

bool HasEntries(const std::wstring& dir, const std::vector<std::wstring>& keep) {
    for (const std::wstring& e : Entries(dir)) {
        if (!Kept(e, keep)) return true;
    }
    return false;
}

void SwitchOne(const Location& loc, const Profile& active, const std::vector<Profile>& all) {
    std::wstring owner = ReadOwner(loc.label);
    const std::wstring pcStash = StashDir(kPcOwner, loc.label);

    if (owner.empty()) {
        const bool liveHasData = HasEntries(loc.live, loc.keepLive);
        if (liveHasData && !HasEntries(pcStash, {})) {
            CopyTreeWithKeep(loc.live, pcStash, loc.keepLive);
            ReFixLog("[Saves] %s: backed up pristine pre-ReFix saves to _pc", ToUtf8(loc.label).c_str());
        }

        if (!liveHasData) {
            WriteOwner(loc.label, active.id);
            return;
        }

        if (active.nativeSaves) {
            WriteOwner(loc.label, active.id);
            ReFixLog("[Saves] %s: active profile %s started with original saves", ToUtf8(loc.label).c_str(), ToUtf8(active.id).c_str());
            return;
        }

        owner = kPcOwner;
        WriteOwner(loc.label, owner);
        if (!MoveEntries(loc.live, pcStash, loc.keepLive)) {
            for (const std::wstring& e : Entries(loc.live)) {
                if (!Kept(e, loc.keepLive)) DeleteTree(loc.live + L"\\" + e);
            }
        }
        WriteOwner(loc.label, active.id);
        ReFixLog("[Saves] %s: pre-ReFix saves preserved in _pc, active %s starts clean", ToUtf8(loc.label).c_str(), ToUtf8(active.id).c_str());
        return;
    }

    if (owner == active.id) return;

    const std::wstring out = StashDir(owner, loc.label);
    const std::wstring in = StashDir(active.id, loc.label);
    if (!MoveEntries(loc.live, out, loc.keepLive)) {
        ReFixLog("[Saves] %s: could not stash the saves of %s; keeping them in place", ToUtf8(loc.label).c_str(),
                 ToUtf8(owner).c_str());
        return;
    }
    EnsureDir(loc.live);
    if (!MoveEntries(in, loc.live, loc.keepLive)) {
        MoveEntries(out, loc.live, loc.keepLive);
        ReFixLog("[Saves] %s: could not restore the saves of %s; previous saves put back", ToUtf8(loc.label).c_str(),
                 ToUtf8(active.id).c_str());
        return;
    }
    WriteOwner(loc.label, active.id);
    ReFixLog("[Saves] %s: switched from %s to %s", ToUtf8(loc.label).c_str(), ToUtf8(owner).c_str(),
             ToUtf8(active.id).c_str());
}

} // namespace

std::vector<Location> DetectLocations() {
    std::vector<Location> out;
    Location loc;
    if (DetectUnreal(loc)) out.push_back(loc);
    loc = Location{};
    if (DetectUnity(loc)) out.push_back(loc);
    loc = Location{};
    if (DetectUnityRoaming(loc)) out.push_back(loc);
    loc = Location{};
    if (DetectSavedGames(loc)) out.push_back(loc);
    loc = Location{};
    if (DetectMyGames(loc)) out.push_back(loc);
    loc = Location{};
    if (DetectProgramData(loc)) out.push_back(loc);
    return out;
}

bool HasOriginalSaves() {
    const std::vector<Location> locations = DetectLocations();
    for (const Location& loc : locations) {
        const std::wstring pcStash = StashDir(kPcOwner, loc.label);
        if (HasEntries(pcStash, {})) return true;
        const std::wstring owner = ReadOwner(loc.label);
        if (owner.empty() && HasEntries(loc.live, loc.keepLive)) return true;
        if (!owner.empty() && owner != kPcOwner) {
            const std::wstring ownerStash = StashDir(owner, loc.label);
            if (HasEntries(ownerStash, {})) {
                if (auto p = profiles::Load(owner)) {
                    if (p->nativeSaves) return true;
                }
            } else if (HasEntries(loc.live, loc.keepLive)) {
                if (auto p = profiles::Load(owner)) {
                    if (p->nativeSaves) return true;
                }
            }
        }
    }
    const UnityRegTarget reg = GetUnityRegistryTarget();
    if (reg.valid) {
        const std::wstring pcSnap = StashDir(kPcOwner, reg.regLabel) + L"\\playerprefs.rfxreg";
        if (GetFileAttributesW(pcSnap.c_str()) != INVALID_FILE_ATTRIBUTES) return true;
        if (RegKeyHasDataBypass(reg.liveSubkey)) return true;
    }
    return false;
}

bool InheritOriginalSaves(const std::wstring& profileId) {
    const std::vector<Location> locations = DetectLocations();
    if (profileId.empty()) return false;
    bool anyInherited = false;
    for (const Location& loc : locations) {
        const std::wstring pcStash = StashDir(kPcOwner, loc.label);
        if (!HasEntries(pcStash, {})) {
            const std::wstring owner = ReadOwner(loc.label);
            if (owner.empty() && HasEntries(loc.live, loc.keepLive)) {
                CopyTreeWithKeep(loc.live, pcStash, loc.keepLive);
            } else if (!owner.empty() && owner != kPcOwner) {
                const std::wstring ownerStash = StashDir(owner, loc.label);
                if (HasEntries(ownerStash, {})) {
                    CopyTree(ownerStash, pcStash);
                } else if (HasEntries(loc.live, loc.keepLive)) {
                    CopyTreeWithKeep(loc.live, pcStash, loc.keepLive);
                }
            }
        }
        if (HasEntries(pcStash, {})) {
            const std::wstring profileStash = StashDir(profileId, loc.label);
            EnsureDir(profileStash);
            if (CopyTree(pcStash, profileStash)) {
                anyInherited = true;
                ReFixLog("[Saves] Profile %s inherited original saves for %s",
                         ToUtf8(profileId).c_str(), ToUtf8(loc.label).c_str());
            }
        }
    }
    const UnityRegTarget reg = GetUnityRegistryTarget();
    if (reg.valid) {
        const std::wstring pcSnap = StashDir(kPcOwner, reg.regLabel) + L"\\playerprefs.rfxreg";
        if (GetFileAttributesW(pcSnap.c_str()) == INVALID_FILE_ATTRIBUTES && RegKeyHasDataBypass(reg.liveSubkey)) {
            ExportRegSubkeyToFile(reg.liveSubkey, pcSnap);
        }
        if (GetFileAttributesW(pcSnap.c_str()) != INVALID_FILE_ATTRIBUTES) {
            const std::wstring dstSnap = StashDir(profileId, reg.regLabel) + L"\\playerprefs.rfxreg";
            EnsureDir(Parent(dstSnap));
            ScopedBypass bypass;
            if (CopyFileW(pcSnap.c_str(), dstSnap.c_str(), FALSE)) {
                anyInherited = true;
                ReFixLog("[Saves] Profile %s inherited original Unity PlayerPrefs for %s",
                         ToUtf8(profileId).c_str(), ToUtf8(reg.regLabel).c_str());
            }
        }
    }
    return anyInherited;
}

namespace {

struct SaveRedirectRule {
    std::wstring livePrefix;
    std::wstring stashPrefix;
};

static std::vector<SaveRedirectRule> g_redirectRules;
static std::recursive_mutex g_redirectMutex;
static bool g_hooksInstalled = false;
static bool g_regHooksActive = false;
static HANDLE g_profileGateEvent = nullptr;
static std::atomic<bool> g_gateActive{ false };
static std::atomic<DWORD> g_gateOwnerThreadId{ 0 };
static std::wstring g_activeProfileId;
static thread_local int t_bypassCount = 0;

std::string FindReFixIniPathForSaves() {
    auto dirOf = [](HMODULE mod) -> std::string {
        char buf[MAX_PATH] = {};
        if (!GetModuleFileNameA(mod, buf, MAX_PATH)) return {};
        std::string s(buf);
        const size_t slash = s.find_last_of("\\/");
        return slash != std::string::npos ? s.substr(0, slash + 1) : std::string();
    };
    const std::string exeDir = dirOf(nullptr);
    HMODULE selfMod = nullptr;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCSTR>(&FindReFixIniPathForSaves), &selfMod);
    const std::string dllDir = dirOf(selfMod);
    if (!dllDir.empty() && GetFileAttributesA((dllDir + "ReFix.ini").c_str()) != INVALID_FILE_ATTRIBUTES) {
        return dllDir + "ReFix.ini";
    }
    std::string up;
    for (int i = 0; i < 6 && !exeDir.empty(); ++i, up += "..\\") {
        const std::string cand = exeDir + up + "ReFix.ini";
        if (GetFileAttributesA(cand.c_str()) != INVALID_FILE_ATTRIBUTES) return cand;
    }
    return exeDir + "ReFix.ini";
}

std::wstring NormalizePath(const wchar_t* in) {
    if (!in || !*in) return L"";
    std::wstring s = in;
    if (s.rfind(L"\\\\?\\", 0) == 0) s = s.substr(4);
    for (auto& c : s) {
        if (c == L'/') c = L'\\';
    }
    return s;
}

static std::wstring GetRoamingBase() {
    static std::wstring s = NormalizePath(KnownFolder(FOLDERID_RoamingAppData).c_str());
    return s;
}
static std::wstring GetLocalBase() {
    static std::wstring s = NormalizePath(KnownFolder(FOLDERID_LocalAppData).c_str());
    return s;
}
static std::wstring GetLocalLowBase() {
    static std::wstring s = NormalizePath(KnownFolder(FOLDERID_LocalAppDataLow).c_str());
    return s;
}
static std::wstring GetSavedGamesBase() {
    static std::wstring s = NormalizePath(KnownFolder(FOLDERID_SavedGames).c_str());
    return s;
}
static std::wstring GetDocumentsBase() {
    static std::wstring s = NormalizePath(KnownFolder(FOLDERID_Documents).c_str());
    return s;
}

static bool IsExcludedRoot(const std::wstring& folder) {
    static const wchar_t* const exclusions[] = {
        // Drivers / Gráficos
        L"nvidia", L"nvidia corporation", L"amd", L"ati", L"intel",
        // Sistema / Temp
        L"microsoft", L"windows", L"temp", L"packages", L"connecteddevicesplatform",
        L"d3dscache", L"crashdumps", L"crashreportclient", L"backtrace", L"programs",
        // Engines y launchers
        L"unity", L"unrealengine", L"steam", L"valve", L"epic", L"epic games",
        L"epicgameslauncher", L"eos", L"discord",
        // Data folders of other games (their own mod claims them back with own_save_roots)
        L"counter-strike global offensive",
        // Rutas propias de ReFix
        L"refix", L"cef", L"squirreltemp", nullptr
    };
    for (int i = 0; exclusions[i]; ++i) {
        if (_wcsicmp(folder.c_str(), exclusions[i]) == 0) return true;
    }
    return false;
}

} // namespace

void SetGateActive(bool active) {
    g_gateOwnerThreadId.store(active ? GetCurrentThreadId() : 0);
    g_gateActive.store(active);
    if (active) {
        if (!g_profileGateEvent) {
            g_profileGateEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        } else {
            ResetEvent(g_profileGateEvent);
        }
    } else {
        if (g_profileGateEvent) SetEvent(g_profileGateEvent);
    }
}

void SignalProfileGate() {
    g_gateActive.store(false);
    g_gateOwnerThreadId.store(0);
    if (g_profileGateEvent) {
        SetEvent(g_profileGateEvent);
    }
}

void WaitForProfileGate() {
    if (g_gateActive.load() && g_profileGateEvent) {
        // NEVER wait if the current thread is the one that set the gate (e.g. main/UI thread)
        if (g_gateOwnerThreadId.load() == GetCurrentThreadId()) {
            return;
        }
        ReFixLog("[Saves] Pre-Game Profile Gate: waiting for profile selection...");
        WaitForSingleObject(g_profileGateEvent, 3000);
        ReFixLog("[Saves] Pre-Game Profile Gate: unblocked, proceeding with file access");
    }
}

namespace {

static void PatchPlayerConfigXml(const std::wstring& filePath, const std::string& personaName) {
    std::ifstream in(filePath, std::ios::binary);
    if (!in.is_open()) return;
    std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    in.close();

    std::string safeName;
    for (char c : personaName) {
        if (c == '&') safeName += "&amp;";
        else if (c == '"') safeName += "&quot;";
        else if (c == '<') safeName += "&lt;";
        else if (c == '>') safeName += "&gt;";
        else safeName += c;
    }

    size_t playerPos = content.find("<player");
    if (playerPos == std::string::npos) playerPos = content.find("<Player");
    if (playerPos != std::string::npos) {
        size_t namePos = content.find("name=\"", playerPos);
        if (namePos != std::string::npos) {
            size_t tagEnd = content.find(">", playerPos);
            if (namePos < tagEnd) {
                size_t valStart = namePos + 6;
                size_t valEnd = content.find("\"", valStart);
                if (valEnd != std::string::npos && valEnd <= tagEnd) {
                    content.replace(valStart, valEnd - valStart, safeName);
                    std::ofstream out(filePath, std::ios::binary | std::ios::trunc);
                    if (out.is_open()) {
                        out.write(content.data(), content.size());
                    }
                    ReFixLog("[Saves] Patched player config XML: '%s' name set to '%s'",
                             ToUtf8(filePath).c_str(), safeName.c_str());
                }
            }
        }
    }
}

struct CachedBaseFolder {
    std::wstring base;
    const wchar_t* label = nullptr;
};

const std::vector<CachedBaseFolder>& GetCachedBaseFolders() {
    static const std::vector<CachedBaseFolder> s_bases = []() {
        std::vector<CachedBaseFolder> list;
        auto add = [&](std::wstring p, const wchar_t* label) {
            if (!p.empty()) list.push_back({ std::move(p), label });
        };
        add(GetRoamingBase(), L"Roaming");
        add(GetLocalLowBase(), L"LocalLow");
        add(GetSavedGamesBase(), L"SavedGames");
        add(GetLocalBase(), L"Local");
        add(GetDocumentsBase(), L"Documents");
        return list;
    }();
    return s_bases;
}

bool IsHex32(const wchar_t* s) {
    for (int i = 0; i < 32; ++i) {
        const wchar_t c = s[i];
        const bool ok = (c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f') || (c >= L'A' && c <= L'F');
        if (!ok) return false;
    }
    return true;
}

bool ContainsStreamingAssets(const wchar_t* sPtr, size_t sLen) {
    constexpr const wchar_t kMarker[] = L"\\StreamingAssets\\";
    constexpr size_t kLen = 17;
    if (sLen <= kLen) return false;
    for (size_t i = 0; i + kLen <= sLen; ++i) {
        if ((sPtr[i] == L'\\') && _wcsnicmp(sPtr + i, kMarker, kLen) == 0) return true;
    }
    return false;
}

bool ResolveStreamingAssetsHashedBundle(const wchar_t* sPtr, size_t sLen, bool hasLong, std::wstring& out) {
    if (sLen < 40 || !ContainsStreamingAssets(sPtr, sLen)) return false;

    const wchar_t* lastSlash = wcsrchr(sPtr, L'\\');
    if (!lastSlash || lastSlash == sPtr) return false;
    const wchar_t* leaf = lastSlash + 1;
    const size_t leafLen = sLen - (size_t)(leaf - sPtr);
    if (leafLen <= 34 || leaf[leafLen - 33] != L'_' || !IsHex32(leaf + leafLen - 32)) return false;

    static std::mutex s_saMu;
    static std::unordered_map<std::wstring, std::wstring> s_saCache;

    std::wstring key(sPtr, sLen);
    for (wchar_t& c : key) c = (wchar_t)towlower(c);
    {
        std::lock_guard<std::mutex> lock(s_saMu);
        auto it = s_saCache.find(key);
        if (it != s_saCache.end()) {
            if (it->second.empty()) return false;
            out = (hasLong ? L"\\\\?\\" : L"") + it->second;
            return true;
        }
    }

    auto pfnAttr = TrueGetFileAttributesW ? TrueGetFileAttributesW : GetFileAttributesW;
    if (pfnAttr(sPtr) != INVALID_FILE_ATTRIBUTES) {
        std::lock_guard<std::mutex> lock(s_saMu);
        s_saCache.emplace(std::move(key), std::wstring());
        return false;
    }

    const size_t dirLen = (size_t)(leaf - sPtr); // includes trailing backslash
    const size_t prefixWithUnderscore = leafLen - 32; // "<prefix>_"
    std::wstring pattern;
    pattern.reserve(dirLen + prefixWithUnderscore + 1);
    pattern.append(sPtr, dirLen);
    pattern.append(leaf, prefixWithUnderscore);
    pattern.push_back(L'*');

    std::wstring resolved;
    WIN32_FIND_DATAW fd{};
    HANDLE hFind = FindFirstFileW(pattern.c_str(), &fd);
    if (hFind != INVALID_HANDLE_VALUE) {
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            const size_t fnLen = wcslen(fd.cFileName);
            if (fnLen == leafLen &&
                _wcsnicmp(fd.cFileName, leaf, prefixWithUnderscore) == 0 &&
                IsHex32(fd.cFileName + prefixWithUnderscore)) {
                resolved.assign(sPtr, dirLen);
                resolved.append(fd.cFileName, fnLen);
                break;
            }
        } while (FindNextFileW(hFind, &fd));
        FindClose(hFind);
    }

    {
        std::lock_guard<std::mutex> lock(s_saMu);
        s_saCache.emplace(std::move(key), resolved);
    }
    if (resolved.empty()) return false;
    ReFixLog("[Saves] StreamingAssets hashed bundle fallback: '%ls' -> '%ls'", sPtr, resolved.c_str());
    out = (hasLong ? L"\\\\?\\" : L"") + resolved;
    return true;
}

bool CheckAndRedirect(const wchar_t* originalPath, std::wstring& out) {
    if (t_bypassCount > 0) return false;
    if (!originalPath || !*originalPath) return false;

    const wchar_t* rawPtr = originalPath;
    bool hasLong = false;
    if (rawPtr[0] == L'\\' && rawPtr[1] == L'\\' && rawPtr[2] == L'?' && rawPtr[3] == L'\\') {
        rawPtr += 4;
        hasLong = true;
    }

    // Normalize on stack when short to avoid per-call heap allocations on non-matching paths.
    wchar_t stackNorm[MAX_PATH * 2];
    std::wstring heapNorm;
    const wchar_t* sPtr = rawPtr;
    size_t sLen = wcslen(rawPtr);
    const bool hasDrivePrefix = (sLen >= 3 && iswalpha(rawPtr[0]) && rawPtr[1] == L':' && (rawPtr[2] == L'\\' || rawPtr[2] == L'/'));
    const bool needsClean = !hasDrivePrefix || wcschr(rawPtr, L'/') != nullptr || wcsstr(rawPtr, L"..") != nullptr;
    if (needsClean) {
        if (sLen < _countof(stackNorm)) {
            for (size_t i = 0; i <= sLen; ++i) stackNorm[i] = (rawPtr[i] == L'/') ? L'\\' : rawPtr[i];
            wchar_t fullStack[MAX_PATH * 2] = {};
            DWORD fullLen = GetFullPathNameW(stackNorm, _countof(fullStack), fullStack, nullptr);
            if (fullLen > 0 && fullLen < _countof(fullStack)) {
                memcpy(stackNorm, fullStack, (fullLen + 1) * sizeof(wchar_t));
                sPtr = stackNorm;
                sLen = fullLen;
            } else {
                sPtr = stackNorm;
            }
        } else {
            heapNorm.assign(rawPtr, sLen);
            for (auto& c : heapNorm) if (c == L'/') c = L'\\';
            DWORD need = GetFullPathNameW(heapNorm.c_str(), 0, nullptr, nullptr);
            if (need > 0) {
                std::wstring full((size_t)need, L'\0');
                DWORD got = GetFullPathNameW(heapNorm.c_str(), need, full.data(), nullptr);
                if (got > 0 && got < need) {
                    full.resize(got);
                    heapNorm = std::move(full);
                }
            }
            sPtr = heapNorm.c_str();
            sLen = heapNorm.size();
        }
    }

    // 1. Fast path: check already registered rules
    {
        std::lock_guard<std::recursive_mutex> lock(g_redirectMutex);
        for (const auto& rule : g_redirectRules) {
            const size_t rLen = rule.livePrefix.size();
            if (sLen >= rLen && _wcsnicmp(sPtr, rule.livePrefix.c_str(), rLen) == 0) {
                if (sLen == rLen || sPtr[rLen] == L'\\') {
                    out.reserve((hasLong ? 4 : 0) + rule.stashPrefix.size() + (sLen - rLen));
                    if (hasLong) out = L"\\\\?\\";
                    else out.clear();
                    out.append(rule.stashPrefix);
                    out.append(sPtr + rLen, sLen - rLen);
                    return true;
                }
            }
        }
    }

    // 2. Generic application root check under known base folders
    for (const auto& bf : GetCachedBaseFolders()) {
        const size_t bLen = bf.base.size();
        if (sLen > bLen + 1 && sPtr[bLen] == L'\\' && _wcsnicmp(sPtr, bf.base.c_str(), bLen) == 0) {
            const wchar_t* sub = sPtr + bLen + 1;
            const wchar_t* slash = wcschr(sub, L'\\');
            if (!slash) continue; // Ignore root files like desktop.ini / IconCache.db
            std::wstring firstPart(sub, (size_t)(slash - sub));
            if (firstPart.empty() || (IsExcludedRoot(firstPart) && !refix::mods::IsOwnSaveRoot(firstPart))) continue;

            if (g_gateActive.load()) {
                refix::overlay::saves::WaitForProfileGate();
            }

            std::wstring profileId = g_activeProfileId;
            if (profileId.empty()) profileId = ReFixOverlay::ActiveProfileId();
            if (profileId.empty()) {
                wchar_t envId[64] = {};
                if (GetEnvironmentVariableW(L"REFIX_PROFILE_ID", envId, 64) > 0) profileId = envId;
            }
            wchar_t slotBuf[16] = {};
            int slot = 0;
            if (GetEnvironmentVariableW(L"REFIX_INSTANCE_SLOT", slotBuf, 16) > 0) {
                slot = wcstol(slotBuf, nullptr, 10);
            }
            if (profileId.empty() && slot == 0 && !g_gateActive.load()) {
                const std::wstring lastId = profiles::LastProfileId();
                if (!lastId.empty() && !profiles::IsLockedByOther(lastId, L"")) {
                    profileId = lastId;
                }
            }
            if (profileId.empty()) {
                profileId = L"Guest_Slot" + std::to_wstring(slot);
            }

            std::wstring livePrefix = bf.base + L"\\" + firstPart;
            std::wstring stashPrefix = profiles::ProfileDir(profileId) + L"\\Saves\\" + bf.label + L"_" + Sanitize(firstPart);
            EnsureDir(stashPrefix);

            SaveRedirectRule rule;
            rule.livePrefix = livePrefix;
            rule.stashPrefix = stashPrefix;

            {
                std::lock_guard<std::recursive_mutex> lock(g_redirectMutex);
                g_redirectRules.push_back(rule);
            }

            ReFixLog("[Saves] Generic root redirection activated: '%s' -> '%s' (profile: %s)",
                     ToUtf8(livePrefix).c_str(), ToUtf8(stashPrefix).c_str(), ToUtf8(profileId).c_str());

            out = (hasLong ? L"\\\\?\\" : L"") + stashPrefix;
            out.append(sPtr + livePrefix.size(), sLen - livePrefix.size());
            return true;
        }
    }

    // 3. Game root directory check for secondary instances / guest profiles (Barotrauma, etc.)
    static const std::wstring s_gameDir = []() {
        wchar_t buf[MAX_PATH] = {};
        GetModuleFileNameW(nullptr, buf, MAX_PATH);
        wchar_t* lastSlash = wcsrchr(buf, L'\\');
        if (lastSlash) *lastSlash = L'\0';
        return NormalizePath(buf);
    }();

    if (!s_gameDir.empty() && sLen > s_gameDir.size() + 1 &&
        sPtr[s_gameDir.size()] == L'\\' &&
        _wcsnicmp(sPtr, s_gameDir.c_str(), s_gameDir.size()) == 0) {
        const wchar_t* rel = sPtr + s_gameDir.size() + 1;
        bool isCandidate = false;
        if (_wcsicmp(rel, L"config_player.xml") == 0 ||
            _wcsicmp(rel, L"creature_metrics.xml") == 0 ||
            _wcsicmp(rel, L"local_save.txt") == 0 ||
            _wcsicmp(rel, L"userdata.sav") == 0 ||
            _wcsnicmp(rel, L"save\\", 5) == 0 ||
            _wcsnicmp(rel, L"saves\\", 6) == 0 ||
            _wcsnicmp(rel, L"userdata\\", 9) == 0) {
            isCandidate = true;
        }

        if (isCandidate) {
            wchar_t slotBuf[16] = {};
            int instanceSlot = 0;
            if (GetEnvironmentVariableW(L"REFIX_INSTANCE_SLOT", slotBuf, 16) > 0) {
                instanceSlot = wcstol(slotBuf, nullptr, 10);
            }

            std::wstring profileId = g_activeProfileId;
            if (profileId.empty()) profileId = ReFixOverlay::ActiveProfileId();
            if (profileId.empty()) {
                wchar_t envId[64] = {};
                if (GetEnvironmentVariableW(L"REFIX_PROFILE_ID", envId, 64) > 0) profileId = envId;
            }
            if (profileId.empty() && instanceSlot > 0) {
                profileId = L"Guest_Slot" + std::to_wstring(instanceSlot);
            }

            bool shouldRedirect = (instanceSlot > 0);
            if (!shouldRedirect && !profileId.empty() && profileId != L"_pc") {
                auto prof = profiles::Load(profileId);
                if (prof && (prof->guest || !prof->nativeSaves)) {
                    shouldRedirect = true;
                }
            }

            if (shouldRedirect && !profileId.empty()) {
                std::wstring stashFile = profiles::ProfileDir(profileId) + L"\\Saves\\Game\\" + std::wstring(rel);
                size_t slash = stashFile.rfind(L'\\');
                if (slash != std::wstring::npos) {
                    EnsureDir(stashFile.substr(0, slash));
                }

                {
                    std::lock_guard<std::recursive_mutex> lock(g_redirectMutex);
                    DWORD attr = GetFileAttributesW(stashFile.c_str());
                    if (attr == INVALID_FILE_ATTRIBUTES) {
                        if (GetFileAttributesW(sPtr) != INVALID_FILE_ATTRIBUTES) {
                            CopyFileW(sPtr, stashFile.c_str(), FALSE);
                        }
                        if (_wcsicmp(rel, L"config_player.xml") == 0) {
                            std::string persona = "Invitado";
                            auto prof = profiles::Load(profileId);
                            if (prof && !prof->name.empty()) {
                                persona = ToUtf8(prof->name);
                            }
                            PatchPlayerConfigXml(stashFile, persona);
                        }
                    }
                }

                out = (hasLong ? L"\\\\?\\" : L"") + stashFile;
                return true;
            }
        }
    }

    if (ResolveStreamingAssetsHashedBundle(sPtr, sLen, hasLong, out)) {
        return true;
    }

    return false;
}

bool CheckAndRedirectA(const char* originalPath, std::string& out) {
    if (!originalPath || !*originalPath) return false;
    std::wstring w = FromUtf8(originalPath);
    std::wstring wOut;
    if (CheckAndRedirect(w.c_str(), wOut)) {
        out = ToUtf8(wOut);
        return true;
    }
    return false;
}

static thread_local bool t_inFsHook = false;
struct FsHookGuard {
    bool active = false;
    FsHookGuard() {
        if (!t_inFsHook) {
            t_inFsHook = true;
            active = true;
        }
    }
    ~FsHookGuard() {
        if (active) t_inFsHook = false;
    }
};

static HANDLE (WINAPI* TrueCreateFileW)(LPCWSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE) = nullptr;
static HANDLE WINAPI HookCreateFileW(LPCWSTR lpFileName, DWORD dwDesiredAccess, DWORD dwShareMode, LPSECURITY_ATTRIBUTES lpSecurityAttributes, DWORD dwCreationDisposition, DWORD dwFlagsAndAttributes, HANDLE hTemplateFile) {
    if (t_inFsHook) return TrueCreateFileW(lpFileName, dwDesiredAccess, dwShareMode, lpSecurityAttributes, dwCreationDisposition, dwFlagsAndAttributes, hTemplateFile);
    FsHookGuard guard;
    std::wstring redir;
    if (CheckAndRedirect(lpFileName, redir)) {
        if (dwCreationDisposition == CREATE_NEW || dwCreationDisposition == CREATE_ALWAYS || dwCreationDisposition == OPEN_ALWAYS) {
            EnsureDir(Parent(redir));
        }
        return TrueCreateFileW(redir.c_str(), dwDesiredAccess, dwShareMode, lpSecurityAttributes, dwCreationDisposition, dwFlagsAndAttributes, hTemplateFile);
    }
    return TrueCreateFileW(lpFileName, dwDesiredAccess, dwShareMode, lpSecurityAttributes, dwCreationDisposition, dwFlagsAndAttributes, hTemplateFile);
}

static HANDLE (WINAPI* TrueCreateFileA)(LPCSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE) = nullptr;
static HANDLE WINAPI HookCreateFileA(LPCSTR lpFileName, DWORD dwDesiredAccess, DWORD dwShareMode, LPSECURITY_ATTRIBUTES lpSecurityAttributes, DWORD dwCreationDisposition, DWORD dwFlagsAndAttributes, HANDLE hTemplateFile) {
    if (t_inFsHook) return TrueCreateFileA(lpFileName, dwDesiredAccess, dwShareMode, lpSecurityAttributes, dwCreationDisposition, dwFlagsAndAttributes, hTemplateFile);
    FsHookGuard guard;
    std::string redir;
    if (CheckAndRedirectA(lpFileName, redir)) {
        if (dwCreationDisposition == CREATE_NEW || dwCreationDisposition == CREATE_ALWAYS || dwCreationDisposition == OPEN_ALWAYS) {
            EnsureDir(Parent(FromUtf8(redir)));
        }
        return TrueCreateFileA(redir.c_str(), dwDesiredAccess, dwShareMode, lpSecurityAttributes, dwCreationDisposition, dwFlagsAndAttributes, hTemplateFile);
    }
    return TrueCreateFileA(lpFileName, dwDesiredAccess, dwShareMode, lpSecurityAttributes, dwCreationDisposition, dwFlagsAndAttributes, hTemplateFile);
}

static HANDLE (WINAPI* TrueFindFirstFileW)(LPCWSTR, LPWIN32_FIND_DATAW) = nullptr;
static HANDLE WINAPI HookFindFirstFileW(LPCWSTR lpFileName, LPWIN32_FIND_DATAW lpFindFileData) {
    if (t_inFsHook) return TrueFindFirstFileW(lpFileName, lpFindFileData);
    FsHookGuard guard;
    std::wstring redir;
    if (CheckAndRedirect(lpFileName, redir)) {
        return TrueFindFirstFileW(redir.c_str(), lpFindFileData);
    }
    return TrueFindFirstFileW(lpFileName, lpFindFileData);
}

static HANDLE (WINAPI* TrueFindFirstFileA)(LPCSTR, LPWIN32_FIND_DATAA) = nullptr;
static HANDLE WINAPI HookFindFirstFileA(LPCSTR lpFileName, LPWIN32_FIND_DATAA lpFindFileData) {
    if (t_inFsHook) return TrueFindFirstFileA(lpFileName, lpFindFileData);
    FsHookGuard guard;
    std::string redir;
    if (CheckAndRedirectA(lpFileName, redir)) {
        return TrueFindFirstFileA(redir.c_str(), lpFindFileData);
    }
    return TrueFindFirstFileA(lpFileName, lpFindFileData);
}

static HANDLE (WINAPI* TrueFindFirstFileExW)(LPCWSTR, FINDEX_INFO_LEVELS, LPVOID, FINDEX_SEARCH_OPS, LPVOID, DWORD) = nullptr;
static HANDLE WINAPI HookFindFirstFileExW(LPCWSTR lpFileName, FINDEX_INFO_LEVELS fInfoLevelId, LPVOID lpFindFileData, FINDEX_SEARCH_OPS fSearchOp, LPVOID lpSearchFilter, DWORD dwAdditionalFlags) {
    if (t_inFsHook) return TrueFindFirstFileExW(lpFileName, fInfoLevelId, lpFindFileData, fSearchOp, lpSearchFilter, dwAdditionalFlags);
    FsHookGuard guard;
    std::wstring redir;
    if (CheckAndRedirect(lpFileName, redir)) {
        return TrueFindFirstFileExW(redir.c_str(), fInfoLevelId, lpFindFileData, fSearchOp, lpSearchFilter, dwAdditionalFlags);
    }
    return TrueFindFirstFileExW(lpFileName, fInfoLevelId, lpFindFileData, fSearchOp, lpSearchFilter, dwAdditionalFlags);
}

static HANDLE (WINAPI* TrueFindFirstFileExA)(LPCSTR, FINDEX_INFO_LEVELS, LPVOID, FINDEX_SEARCH_OPS, LPVOID, DWORD) = nullptr;
static HANDLE WINAPI HookFindFirstFileExA(LPCSTR lpFileName, FINDEX_INFO_LEVELS fInfoLevelId, LPVOID lpFindFileData, FINDEX_SEARCH_OPS fSearchOp, LPVOID lpSearchFilter, DWORD dwAdditionalFlags) {
    if (t_inFsHook) return TrueFindFirstFileExA(lpFileName, fInfoLevelId, lpFindFileData, fSearchOp, lpSearchFilter, dwAdditionalFlags);
    FsHookGuard guard;
    std::string redir;
    if (CheckAndRedirectA(lpFileName, redir)) {
        return TrueFindFirstFileExA(redir.c_str(), fInfoLevelId, lpFindFileData, fSearchOp, lpSearchFilter, dwAdditionalFlags);
    }
    return TrueFindFirstFileExA(lpFileName, fInfoLevelId, lpFindFileData, fSearchOp, lpSearchFilter, dwAdditionalFlags);
}

static DWORD WINAPI HookGetFileAttributesW(LPCWSTR lpFileName) {
    if (t_inFsHook) return TrueGetFileAttributesW(lpFileName);
    FsHookGuard guard;
    std::wstring redir;
    if (CheckAndRedirect(lpFileName, redir)) {
        return TrueGetFileAttributesW(redir.c_str());
    }
    return TrueGetFileAttributesW(lpFileName);
}

static DWORD (WINAPI* TrueGetFileAttributesA)(LPCSTR) = nullptr;
static DWORD WINAPI HookGetFileAttributesA(LPCSTR lpFileName) {
    if (t_inFsHook) return TrueGetFileAttributesA(lpFileName);
    FsHookGuard guard;
    std::string redir;
    if (CheckAndRedirectA(lpFileName, redir)) {
        return TrueGetFileAttributesA(redir.c_str());
    }
    return TrueGetFileAttributesA(lpFileName);
}

static BOOL (WINAPI* TrueGetFileAttributesExW)(LPCWSTR, GET_FILEEX_INFO_LEVELS, LPVOID) = nullptr;
static BOOL WINAPI HookGetFileAttributesExW(LPCWSTR lpFileName, GET_FILEEX_INFO_LEVELS fInfoLevelId, LPVOID lpFileInformation) {
    if (t_inFsHook) return TrueGetFileAttributesExW(lpFileName, fInfoLevelId, lpFileInformation);
    FsHookGuard guard;
    std::wstring redir;
    if (CheckAndRedirect(lpFileName, redir)) {
        return TrueGetFileAttributesExW(redir.c_str(), fInfoLevelId, lpFileInformation);
    }
    return TrueGetFileAttributesExW(lpFileName, fInfoLevelId, lpFileInformation);
}

static BOOL (WINAPI* TrueGetFileAttributesExA)(LPCSTR, GET_FILEEX_INFO_LEVELS, LPVOID) = nullptr;
static BOOL WINAPI HookGetFileAttributesExA(LPCSTR lpFileName, GET_FILEEX_INFO_LEVELS fInfoLevelId, LPVOID lpFileInformation) {
    if (t_inFsHook) return TrueGetFileAttributesExA(lpFileName, fInfoLevelId, lpFileInformation);
    FsHookGuard guard;
    std::string redir;
    if (CheckAndRedirectA(lpFileName, redir)) {
        return TrueGetFileAttributesExA(redir.c_str(), fInfoLevelId, lpFileInformation);
    }
    return TrueGetFileAttributesExA(lpFileName, fInfoLevelId, lpFileInformation);
}

static BOOL WINAPI HookCreateDirectoryW(LPCWSTR lpPathName, LPSECURITY_ATTRIBUTES lpSecurityAttributes) {
    if (t_inFsHook) return TrueCreateDirectoryW(lpPathName, lpSecurityAttributes);
    FsHookGuard guard;
    std::wstring redir;
    if (CheckAndRedirect(lpPathName, redir)) {
        EnsureDir(Parent(redir));
        return TrueCreateDirectoryW(redir.c_str(), lpSecurityAttributes);
    }
    return TrueCreateDirectoryW(lpPathName, lpSecurityAttributes);
}

static BOOL (WINAPI* TrueCreateDirectoryA)(LPCSTR, LPSECURITY_ATTRIBUTES) = nullptr;
static BOOL WINAPI HookCreateDirectoryA(LPCSTR lpPathName, LPSECURITY_ATTRIBUTES lpSecurityAttributes) {
    if (t_inFsHook) return TrueCreateDirectoryA(lpPathName, lpSecurityAttributes);
    FsHookGuard guard;
    std::string redir;
    if (CheckAndRedirectA(lpPathName, redir)) {
        EnsureDir(Parent(FromUtf8(redir)));
        return TrueCreateDirectoryA(redir.c_str(), lpSecurityAttributes);
    }
    return TrueCreateDirectoryA(lpPathName, lpSecurityAttributes);
}

static BOOL (WINAPI* TrueRemoveDirectoryW)(LPCWSTR) = nullptr;
static BOOL WINAPI HookRemoveDirectoryW(LPCWSTR lpPathName) {
    if (t_inFsHook) return TrueRemoveDirectoryW(lpPathName);
    FsHookGuard guard;
    std::wstring redir;
    if (CheckAndRedirect(lpPathName, redir)) {
        return TrueRemoveDirectoryW(redir.c_str());
    }
    return TrueRemoveDirectoryW(lpPathName);
}

static BOOL (WINAPI* TrueRemoveDirectoryA)(LPCSTR) = nullptr;
static BOOL WINAPI HookRemoveDirectoryA(LPCSTR lpPathName) {
    if (t_inFsHook) return TrueRemoveDirectoryA(lpPathName);
    FsHookGuard guard;
    std::string redir;
    if (CheckAndRedirectA(lpPathName, redir)) {
        return TrueRemoveDirectoryA(redir.c_str());
    }
    return TrueRemoveDirectoryA(lpPathName);
}

static BOOL (WINAPI* TrueDeleteFileW)(LPCWSTR) = nullptr;
static BOOL WINAPI HookDeleteFileW(LPCWSTR lpFileName) {
    if (t_inFsHook) return TrueDeleteFileW(lpFileName);
    FsHookGuard guard;
    std::wstring redir;
    if (CheckAndRedirect(lpFileName, redir)) {
        return TrueDeleteFileW(redir.c_str());
    }
    return TrueDeleteFileW(lpFileName);
}

static BOOL (WINAPI* TrueDeleteFileA)(LPCSTR) = nullptr;
static BOOL WINAPI HookDeleteFileA(LPCSTR lpFileName) {
    if (t_inFsHook) return TrueDeleteFileA(lpFileName);
    FsHookGuard guard;
    std::string redir;
    if (CheckAndRedirectA(lpFileName, redir)) {
        return TrueDeleteFileA(redir.c_str());
    }
    return TrueDeleteFileA(lpFileName);
}

static BOOL (WINAPI* TrueMoveFileExW)(LPCWSTR, LPCWSTR, DWORD) = nullptr;
static BOOL WINAPI HookMoveFileExW(LPCWSTR lpExistingFileName, LPCWSTR lpNewFileName, DWORD dwFlags) {
    if (t_inFsHook) return TrueMoveFileExW(lpExistingFileName, lpNewFileName, dwFlags);
    FsHookGuard guard;
    std::wstring redirExist, redirNew;
    LPCWSTR existPath = lpExistingFileName;
    LPCWSTR newPath = lpNewFileName;
    if (CheckAndRedirect(lpExistingFileName, redirExist)) existPath = redirExist.c_str();
    if (CheckAndRedirect(lpNewFileName, redirNew)) {
        EnsureDir(Parent(redirNew));
        newPath = redirNew.c_str();
    }
    return TrueMoveFileExW(existPath, newPath, dwFlags);
}

static BOOL (WINAPI* TrueMoveFileW)(LPCWSTR, LPCWSTR) = nullptr;
static BOOL WINAPI HookMoveFileW(LPCWSTR lpExistingFileName, LPCWSTR lpNewFileName) {
    return HookMoveFileExW(lpExistingFileName, lpNewFileName, 0);
}

static BOOL (WINAPI* TrueCopyFileW)(LPCWSTR, LPCWSTR, BOOL) = nullptr;
static BOOL WINAPI HookCopyFileW(LPCWSTR lpExistingFileName, LPCWSTR lpNewFileName, BOOL bFailIfExists) {
    if (t_inFsHook) return TrueCopyFileW(lpExistingFileName, lpNewFileName, bFailIfExists);
    FsHookGuard guard;
    std::wstring redirExist, redirNew;
    LPCWSTR existPath = lpExistingFileName;
    LPCWSTR newPath = lpNewFileName;
    if (CheckAndRedirect(lpExistingFileName, redirExist)) existPath = redirExist.c_str();
    if (CheckAndRedirect(lpNewFileName, redirNew)) {
        EnsureDir(Parent(redirNew));
        newPath = redirNew.c_str();
    }
    return TrueCopyFileW(existPath, newPath, bFailIfExists);
}

static BOOL (WINAPI* TrueCopyFileExW)(LPCWSTR, LPCWSTR, LPPROGRESS_ROUTINE, LPVOID, LPBOOL, DWORD) = nullptr;
static BOOL WINAPI HookCopyFileExW(LPCWSTR lpExistingFileName, LPCWSTR lpNewFileName, LPPROGRESS_ROUTINE lpProgressRoutine, LPVOID lpData, LPBOOL pbCancel, DWORD dwCopyFlags) {
    if (t_inFsHook) return TrueCopyFileExW(lpExistingFileName, lpNewFileName, lpProgressRoutine, lpData, pbCancel, dwCopyFlags);
    FsHookGuard guard;
    std::wstring redirExist, redirNew;
    LPCWSTR existPath = lpExistingFileName;
    LPCWSTR newPath = lpNewFileName;
    if (CheckAndRedirect(lpExistingFileName, redirExist)) existPath = redirExist.c_str();
    if (CheckAndRedirect(lpNewFileName, redirNew)) {
        EnsureDir(Parent(redirNew));
        newPath = redirNew.c_str();
    }
    return TrueCopyFileExW(existPath, newPath, lpProgressRoutine, lpData, pbCancel, dwCopyFlags);
}

static BOOL (WINAPI* TrueMoveFileExA)(LPCSTR, LPCSTR, DWORD) = nullptr;
static BOOL WINAPI HookMoveFileExA(LPCSTR lpExistingFileName, LPCSTR lpNewFileName, DWORD dwFlags) {
    if (t_inFsHook) return TrueMoveFileExA(lpExistingFileName, lpNewFileName, dwFlags);
    FsHookGuard guard;
    std::string redirExist, redirNew;
    LPCSTR existPath = lpExistingFileName;
    LPCSTR newPath = lpNewFileName;
    if (CheckAndRedirectA(lpExistingFileName, redirExist)) existPath = redirExist.c_str();
    if (CheckAndRedirectA(lpNewFileName, redirNew)) {
        EnsureDir(Parent(FromUtf8(redirNew)));
        newPath = redirNew.c_str();
    }
    return TrueMoveFileExA(existPath, newPath, dwFlags);
}

static BOOL (WINAPI* TrueMoveFileA)(LPCSTR, LPCSTR) = nullptr;
static BOOL WINAPI HookMoveFileA(LPCSTR lpExistingFileName, LPCSTR lpNewFileName) {
    return HookMoveFileExA(lpExistingFileName, lpNewFileName, 0);
}

static BOOL (WINAPI* TrueCopyFileA)(LPCSTR, LPCSTR, BOOL) = nullptr;
static BOOL WINAPI HookCopyFileA(LPCSTR lpExistingFileName, LPCSTR lpNewFileName, BOOL bFailIfExists) {
    if (t_inFsHook) return TrueCopyFileA(lpExistingFileName, lpNewFileName, bFailIfExists);
    FsHookGuard guard;
    std::string redirExist, redirNew;
    LPCSTR existPath = lpExistingFileName;
    LPCSTR newPath = lpNewFileName;
    if (CheckAndRedirectA(lpExistingFileName, redirExist)) existPath = redirExist.c_str();
    if (CheckAndRedirectA(lpNewFileName, redirNew)) {
        EnsureDir(Parent(FromUtf8(redirNew)));
        newPath = redirNew.c_str();
    }
    return TrueCopyFileA(existPath, newPath, bFailIfExists);
}

static BOOL (WINAPI* TrueCopyFileExA)(LPCSTR, LPCSTR, LPPROGRESS_ROUTINE, LPVOID, LPBOOL, DWORD) = nullptr;
static BOOL WINAPI HookCopyFileExA(LPCSTR lpExistingFileName, LPCSTR lpNewFileName, LPPROGRESS_ROUTINE lpProgressRoutine, LPVOID lpData, LPBOOL pbCancel, DWORD dwCopyFlags) {
    if (t_inFsHook) return TrueCopyFileExA(lpExistingFileName, lpNewFileName, lpProgressRoutine, lpData, pbCancel, dwCopyFlags);
    FsHookGuard guard;
    std::string redirExist, redirNew;
    LPCSTR existPath = lpExistingFileName;
    LPCSTR newPath = lpNewFileName;
    if (CheckAndRedirectA(lpExistingFileName, redirExist)) existPath = redirExist.c_str();
    if (CheckAndRedirectA(lpNewFileName, redirNew)) {
        EnsureDir(Parent(FromUtf8(redirNew)));
        newPath = redirNew.c_str();
    }
    return TrueCopyFileExA(existPath, newPath, lpProgressRoutine, lpData, pbCancel, dwCopyFlags);
}

static BOOL (WINAPI* TrueSetFileAttributesW)(LPCWSTR, DWORD) = nullptr;
static BOOL WINAPI HookSetFileAttributesW(LPCWSTR lpFileName, DWORD dwFileAttributes) {
    if (t_inFsHook) return TrueSetFileAttributesW(lpFileName, dwFileAttributes);
    FsHookGuard guard;
    std::wstring redir;
    if (CheckAndRedirect(lpFileName, redir)) {
        return TrueSetFileAttributesW(redir.c_str(), dwFileAttributes);
    }
    return TrueSetFileAttributesW(lpFileName, dwFileAttributes);
}

static BOOL (WINAPI* TrueSetFileAttributesA)(LPCSTR, DWORD) = nullptr;
static BOOL WINAPI HookSetFileAttributesA(LPCSTR lpFileName, DWORD dwFileAttributes) {
    if (t_inFsHook) return TrueSetFileAttributesA(lpFileName, dwFileAttributes);
    FsHookGuard guard;
    std::string redir;
    if (CheckAndRedirectA(lpFileName, redir)) {
        return TrueSetFileAttributesA(redir.c_str(), dwFileAttributes);
    }
    return TrueSetFileAttributesA(lpFileName, dwFileAttributes);
}

static BOOL (WINAPI* TrueCreateDirectoryExW)(LPCWSTR, LPCWSTR, LPSECURITY_ATTRIBUTES) = nullptr;
static BOOL WINAPI HookCreateDirectoryExW(LPCWSTR lpTemplateDirectory, LPCWSTR lpNewDirectory, LPSECURITY_ATTRIBUTES lpSecurityAttributes) {
    if (t_inFsHook) return TrueCreateDirectoryExW(lpTemplateDirectory, lpNewDirectory, lpSecurityAttributes);
    FsHookGuard guard;
    std::wstring redirTemplate, redirNew;
    LPCWSTR templ = lpTemplateDirectory;
    LPCWSTR newDir = lpNewDirectory;
    if (lpTemplateDirectory && CheckAndRedirect(lpTemplateDirectory, redirTemplate)) templ = redirTemplate.c_str();
    if (CheckAndRedirect(lpNewDirectory, redirNew)) {
        EnsureDir(Parent(redirNew));
        newDir = redirNew.c_str();
    }
    return TrueCreateDirectoryExW(templ, newDir, lpSecurityAttributes);
}

static BOOL (WINAPI* TrueCreateDirectoryExA)(LPCSTR, LPCSTR, LPSECURITY_ATTRIBUTES) = nullptr;
static BOOL WINAPI HookCreateDirectoryExA(LPCSTR lpTemplateDirectory, LPCSTR lpNewDirectory, LPSECURITY_ATTRIBUTES lpSecurityAttributes) {
    if (t_inFsHook) return TrueCreateDirectoryExA(lpTemplateDirectory, lpNewDirectory, lpSecurityAttributes);
    FsHookGuard guard;
    std::string redirTemplate, redirNew;
    LPCSTR templ = lpTemplateDirectory;
    LPCSTR newDir = lpNewDirectory;
    if (lpTemplateDirectory && CheckAndRedirectA(lpTemplateDirectory, redirTemplate)) templ = redirTemplate.c_str();
    if (CheckAndRedirectA(lpNewDirectory, redirNew)) {
        EnsureDir(Parent(FromUtf8(redirNew)));
        newDir = redirNew.c_str();
    }
    return TrueCreateDirectoryExA(templ, newDir, lpSecurityAttributes);
}

static BOOL (WINAPI* TrueReplaceFileW)(LPCWSTR, LPCWSTR, LPCWSTR, DWORD, LPVOID, LPVOID) = nullptr;
static BOOL WINAPI HookReplaceFileW(LPCWSTR lpReplacedFileName, LPCWSTR lpReplacementFileName, LPCWSTR lpBackupFileName, DWORD dwReplaceFlags, LPVOID lpExclude, LPVOID lpReserved) {
    if (t_inFsHook) return TrueReplaceFileW(lpReplacedFileName, lpReplacementFileName, lpBackupFileName, dwReplaceFlags, lpExclude, lpReserved);
    FsHookGuard guard;
    std::wstring redirReplaced, redirReplacement, redirBackup;
    LPCWSTR replaced = lpReplacedFileName;
    LPCWSTR replacement = lpReplacementFileName;
    LPCWSTR backup = lpBackupFileName;
    if (CheckAndRedirect(lpReplacedFileName, redirReplaced)) replaced = redirReplaced.c_str();
    if (CheckAndRedirect(lpReplacementFileName, redirReplacement)) replacement = redirReplacement.c_str();
    if (lpBackupFileName && CheckAndRedirect(lpBackupFileName, redirBackup)) backup = redirBackup.c_str();
    return TrueReplaceFileW(replaced, replacement, backup, dwReplaceFlags, lpExclude, lpReserved);
}

static BOOL (WINAPI* TrueReplaceFileA)(LPCSTR, LPCSTR, LPCSTR, DWORD, LPVOID, LPVOID) = nullptr;
static BOOL WINAPI HookReplaceFileA(LPCSTR lpReplacedFileName, LPCSTR lpReplacementFileName, LPCSTR lpBackupFileName, DWORD dwReplaceFlags, LPVOID lpExclude, LPVOID lpReserved) {
    if (t_inFsHook) return TrueReplaceFileA(lpReplacedFileName, lpReplacementFileName, lpBackupFileName, dwReplaceFlags, lpExclude, lpReserved);
    FsHookGuard guard;
    std::string redirReplaced, redirReplacement, redirBackup;
    LPCSTR replaced = lpReplacedFileName;
    LPCSTR replacement = lpReplacementFileName;
    LPCSTR backup = lpBackupFileName;
    if (CheckAndRedirectA(lpReplacedFileName, redirReplaced)) replaced = redirReplaced.c_str();
    if (CheckAndRedirectA(lpReplacementFileName, redirReplacement)) replacement = redirReplacement.c_str();
    if (lpBackupFileName && CheckAndRedirectA(lpBackupFileName, redirBackup)) backup = redirBackup.c_str();
    return TrueReplaceFileA(replaced, replacement, backup, dwReplaceFlags, lpExclude, lpReserved);
}

static std::vector<void*> g_hookedTargets;

static void HookExport(const char* name, void* hookFn, void** trueFn) {
    HMODULE hKBase = GetModuleHandleW(L"kernelbase.dll");
    HMODULE hK32 = GetModuleHandleW(L"kernel32.dll");
    void* target = hKBase ? (void*)GetProcAddress(hKBase, name) : nullptr;
    if (!target && hK32) target = (void*)GetProcAddress(hK32, name);

    if (target) {
        MH_STATUS st = MH_CreateHook(target, hookFn, trueFn);
        if (st == MH_OK || st == MH_ERROR_ALREADY_CREATED) {
            MH_QueueEnableHook(target);
            g_hookedTargets.push_back(target);
        }
    }
}

static bool HookRegDualExport(const char* name, void* hookKb, void** trueKb, void* hookAdv, void** trueAdv) {
    HMODULE hKBase = GetModuleHandleW(L"kernelbase.dll");
    HMODULE hAdv = LoadLibraryW(L"advapi32.dll");
    void* pKb = hKBase ? (void*)GetProcAddress(hKBase, name) : nullptr;
    void* pAdv = hAdv ? (void*)GetProcAddress(hAdv, name) : nullptr;
    bool hookedAny = false;
    if (pKb && hookKb && trueKb) {
        MH_STATUS st = MH_CreateHook(pKb, hookKb, trueKb);
        if (st == MH_OK || st == MH_ERROR_ALREADY_CREATED) {
            MH_QueueEnableHook(pKb);
            g_hookedTargets.push_back(pKb);
            hookedAny = true;
        } else {
            ReFixLog("[Saves] HookRegDualExport kb %s failed (st=%d)", name, (int)st);
        }
    }
    if (pAdv && pAdv != pKb && hookAdv && trueAdv) {
        MH_STATUS st = MH_CreateHook(pAdv, hookAdv, trueAdv);
        if (st == MH_OK || st == MH_ERROR_ALREADY_CREATED) {
            MH_QueueEnableHook(pAdv);
            g_hookedTargets.push_back(pAdv);
            hookedAny = true;
        } else {
            ReFixLog("[Saves] HookRegDualExport adv %s failed (st=%d)", name, (int)st);
        }
    }
    return hookedAny;
}

static std::recursive_mutex g_regMutex;
static UnityRegTarget g_regTarget;
static std::wstring g_regDstPrefix;
static std::wstring g_regDstCompanyPrefix;
static std::wstring g_regSnapshotFile;
static std::atomic<bool> g_regReady{ false };
static std::atomic<bool> g_regDirty{ false };
static std::unordered_map<HKEY, std::wstring> g_trackedRegParents;
static std::unordered_set<HKEY> g_redirectedRegHandles;
static thread_local bool t_inRegHook = false;

struct RegHookGuard {
    bool active = false;
    RegHookGuard() {
        if (!t_inRegHook) {
            t_inRegHook = true;
            active = true;
        }
    }
    ~RegHookGuard() {
        if (active) t_inRegHook = false;
    }
};

std::wstring AnsiToWideReg(const char* s) {
    if (!s || !*s) return L"";
    int n = MultiByteToWideChar(CP_ACP, 0, s, -1, nullptr, 0);
    if (n <= 1) return L"";
    std::wstring out((size_t)n - 1, L'\0');
    MultiByteToWideChar(CP_ACP, 0, s, -1, out.data(), n);
    return out;
}

void InitUnityRegistryTarget() {
    std::lock_guard<std::recursive_mutex> lock(g_regMutex);
    if (!g_regTarget.valid) {
        g_regTarget = GetUnityRegistryTarget();
    }
}

void FlushUnityRegistrySnapshotIfDirty() {
    if (!g_regDirty.exchange(false)) return;
    std::wstring dst, snap;
    {
        std::lock_guard<std::recursive_mutex> lock(g_regMutex);
        dst = g_regDstPrefix;
        snap = g_regSnapshotFile;
    }
    if (!dst.empty() && !snap.empty()) {
        ExportRegSubkeyToFile(dst, snap);
    }
}

void EnsureUnityRegistryIsolation(const Profile& active) {
    InitUnityRegistryTarget();
    if (!g_regTarget.valid) {
        g_regReady.store(true);
        return;
    }
    const std::wstring dstCompany = L"Software\\ReFix\\Profiles\\" + Sanitize(active.id) + L"\\Unity\\" + Sanitize(g_regTarget.company);
    const std::wstring dstPrefix = dstCompany + L"\\" + Sanitize(g_regTarget.product);
    const std::wstring snapFile = StashDir(active.id, g_regTarget.regLabel) + L"\\playerprefs.rfxreg";
    const std::wstring pcSnap = StashDir(kPcOwner, g_regTarget.regLabel) + L"\\playerprefs.rfxreg";

    if (RegKeyHasDataBypass(g_regTarget.liveSubkey) && GetFileAttributesW(pcSnap.c_str()) == INVALID_FILE_ATTRIBUTES) {
        if (ExportRegSubkeyToFile(g_regTarget.liveSubkey, pcSnap)) {
            ReFixLog("[Saves] Backed up original Unity PlayerPrefs to _pc (%s)", ToUtf8(g_regTarget.regLabel).c_str());
        }
    }

    // For non-nativeSaves profiles, strip pre-existing identity keys once _pc is backed up so late-loaded
    // Unity titles without a root proxy DLL cannot read another account's tokens during early Awake().
    if (!active.nativeSaves && GetFileAttributesW(pcSnap.c_str()) != INVALID_FILE_ATTRIBUTES &&
        RegKeyHasDataBypass(g_regTarget.liveSubkey)) {
        ScopedBypass bypass;
        HKEY hk = nullptr;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, g_regTarget.liveSubkey.c_str(), 0, KEY_READ | KEY_SET_VALUE, &hk) == ERROR_SUCCESS && hk) {
            DWORD numVals = 0, maxValLen = 0;
            if (RegQueryInfoKeyW(hk, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, &numVals, &maxValLen, nullptr, nullptr, nullptr) == ERROR_SUCCESS && numVals > 0) {
                std::vector<std::wstring> toDelete;
                std::vector<wchar_t> vname(maxValLen + 2, 0);
                for (DWORD i = 0; i < numVals; ++i) {
                    DWORD nLen = (DWORD)vname.size();
                    if (RegEnumValueW(hk, i, vname.data(), &nLen, nullptr, nullptr, nullptr, nullptr) == ERROR_SUCCESS) {
                        std::wstring low = RegLower(std::wstring(vname.data(), nLen));
                        if (low.find(L"unity.services.authentication") != std::wstring::npos ||
                            low.find(L"unityinstallationid") != std::wstring::npos ||
                            low.find(L"unity.cloud_userid") != std::wstring::npos ||
                            low.rfind(L"userid_h", 0) == 0) {
                            toDelete.emplace_back(vname.data(), nLen);
                        }
                    }
                }
                for (const auto& k : toDelete) {
                    RegDeleteValueW(hk, k.c_str());
                }
                if (!toDelete.empty()) {
                    ReFixLog("[Saves] Sanitized %zu live Unity auth key(s) from HKCU\\%s (backup preserved in _pc)",
                             toDelete.size(), ToUtf8(g_regTarget.liveSubkey).c_str());
                }
            }
            RegCloseKey(hk);
        }
    }

    if (!RegKeyHasDataBypass(dstPrefix)) {
        if (GetFileAttributesW(snapFile.c_str()) != INVALID_FILE_ATTRIBUTES) {
            if (ImportFileToRegSubkey(snapFile, dstPrefix, false)) {
                ReFixLog("[Saves] Imported synced Unity PlayerPrefs for profile %s", ToUtf8(active.id).c_str());
            }
        } else if (active.nativeSaves && RegKeyHasDataBypass(g_regTarget.liveSubkey)) {
            if (CopyRegSubkey(g_regTarget.liveSubkey, dstPrefix)) {
                ExportRegSubkeyToFile(dstPrefix, snapFile);
                ReFixLog("[Saves] Seeded nativeSaves profile %s with original Unity PlayerPrefs", ToUtf8(active.id).c_str());
            }
        }
    } else if (GetFileAttributesW(snapFile.c_str()) == INVALID_FILE_ATTRIBUTES) {
        ExportRegSubkeyToFile(dstPrefix, snapFile);
    }

    {
        std::lock_guard<std::recursive_mutex> lock(g_regMutex);
        g_regDstCompanyPrefix = dstCompany;
        g_regDstPrefix = dstPrefix;
        g_regSnapshotFile = snapFile;
    }
    g_regReady.store(true);
    ReFixLog("[Saves] Unity PlayerPrefs registry isolation active: HKCU\\%s -> HKCU\\%s",
             ToUtf8(g_regTarget.liveSubkey).c_str(), ToUtf8(dstPrefix).c_str());
}

enum class RegMatchKind { None, TrackParent, RedirectTarget };

RegMatchKind ResolveUnityRegTarget(HKEY hKey, const wchar_t* lpSubKey, HKEY& outHKey, std::wstring& outSubkey, std::wstring& outFullLower) {
    if (!g_regTarget.valid) return RegMatchKind::None;

    std::wstring baseLower;
    if (hKey == HKEY_CURRENT_USER) {
        baseLower.clear();
    } else {
        std::lock_guard<std::recursive_mutex> lock(g_regMutex);
        auto it = g_trackedRegParents.find(hKey);
        if (it == g_trackedRegParents.end()) return RegMatchKind::None;
        baseLower = it->second;
    }

    std::wstring subNorm = NormalizeRegSubkey(lpSubKey);
    std::wstring fullLower = baseLower;
    if (!subNorm.empty()) {
        if (!fullLower.empty()) fullLower.push_back(L'\\');
        fullLower += subNorm;
    }
    if (fullLower.empty()) return RegMatchKind::None;
    outFullLower = fullLower;

    // Preserve original casing from lpSubKey for child subkeys if any
    if (fullLower == g_regTarget.liveLower ||
        (fullLower.size() > g_regTarget.liveLower.size() &&
         fullLower.compare(0, g_regTarget.liveLower.size(), g_regTarget.liveLower) == 0 &&
         fullLower[g_regTarget.liveLower.size()] == L'\\')) {
        if (g_gateActive && !g_regReady.load(std::memory_order_acquire)) {
            WaitForProfileGate();
        }
        std::wstring dst;
        {
            std::lock_guard<std::recursive_mutex> lock(g_regMutex);
            dst = g_regDstPrefix;
        }
        if (dst.empty()) return RegMatchKind::None;
        std::wstring suffix;
        if (fullLower.size() > g_regTarget.liveLower.size()) {
            suffix = fullLower.substr(g_regTarget.liveLower.size());
        }
        outHKey = HKEY_CURRENT_USER;
        outSubkey = dst + suffix;
        static std::atomic<bool> s_loggedRedir{ false };
        if (!s_loggedRedir.exchange(true)) {
            ReFixLog("[Saves] Redirected Unity PlayerPrefs call -> HKCU\\%s", ToUtf8(outSubkey).c_str());
        }
        return RegMatchKind::RedirectTarget;
    }

    if (fullLower == L"software" || fullLower == g_regTarget.companyLower) {
        return RegMatchKind::TrackParent;
    }
    return RegMatchKind::None;
}

void RecordOpenedUnityRegHandle(RegMatchKind kind, HKEY openedKey, const std::wstring& fullLower) {
    if (!openedKey) return;
    std::lock_guard<std::recursive_mutex> lock(g_regMutex);
    if (kind == RegMatchKind::RedirectTarget) {
        g_redirectedRegHandles.insert(openedKey);
    } else if (kind == RegMatchKind::TrackParent) {
        g_trackedRegParents[openedKey] = fullLower;
    }
}

bool IsRedirectedRegHandle(HKEY hKey) {
    if (!hKey || hKey == HKEY_CURRENT_USER || hKey == HKEY_LOCAL_MACHINE) return false;
    std::lock_guard<std::recursive_mutex> lock(g_regMutex);
    return g_redirectedRegHandles.count(hKey) != 0;
}

template <typename T>
inline T PickTrue(T (&arr)[2]) { return arr[0] ? arr[0] : arr[1]; }

using FnRegOpenKeyExW = LSTATUS (WINAPI*)(HKEY, LPCWSTR, DWORD, REGSAM, PHKEY);
static FnRegOpenKeyExW TrueRegOpenKeyExW[2] = {};
template <int S>
static LSTATUS WINAPI HookRegOpenKeyExW(HKEY hKey, LPCWSTR lpSubKey, DWORD ulOptions, REGSAM samDesired, PHKEY phkResult) {
    auto trueFn = TrueRegOpenKeyExW[S];
    if (t_inRegHook || t_bypassCount > 0) return trueFn(hKey, lpSubKey, ulOptions, samDesired, phkResult);
    RegHookGuard guard;
    HKEY redirKey = hKey;
    std::wstring redirSub, fullLower;
    RegMatchKind kind = ResolveUnityRegTarget(hKey, lpSubKey, redirKey, redirSub, fullLower);
    LSTATUS st = trueFn(
        kind == RegMatchKind::RedirectTarget ? redirKey : hKey,
        kind == RegMatchKind::RedirectTarget ? redirSub.c_str() : lpSubKey,
        ulOptions, samDesired, phkResult);
    if (st != ERROR_SUCCESS && kind == RegMatchKind::TrackParent && fullLower == g_regTarget.companyLower) {
        std::wstring dstComp;
        {
            std::lock_guard<std::recursive_mutex> lock(g_regMutex);
            dstComp = g_regDstCompanyPrefix;
        }
        if (!dstComp.empty()) {
            LSTATUS st2 = trueFn(HKEY_CURRENT_USER, dstComp.c_str(), ulOptions, samDesired, phkResult);
            if (st2 == ERROR_SUCCESS) st = st2;
        }
    }
    if (st == ERROR_SUCCESS && phkResult && kind != RegMatchKind::None) {
        RecordOpenedUnityRegHandle(kind, *phkResult, fullLower);
    }
    return st;
}

using FnRegOpenKeyExA = LSTATUS (WINAPI*)(HKEY, LPCSTR, DWORD, REGSAM, PHKEY);
static FnRegOpenKeyExA TrueRegOpenKeyExA[2] = {};
template <int S>
static LSTATUS WINAPI HookRegOpenKeyExA(HKEY hKey, LPCSTR lpSubKey, DWORD ulOptions, REGSAM samDesired, PHKEY phkResult) {
    auto trueFn = TrueRegOpenKeyExA[S];
    if (t_inRegHook || t_bypassCount > 0) return trueFn(hKey, lpSubKey, ulOptions, samDesired, phkResult);
    RegHookGuard guard;
    std::wstring wSub = AnsiToWideReg(lpSubKey);
    HKEY redirKey = hKey;
    std::wstring redirSub, fullLower;
    RegMatchKind kind = ResolveUnityRegTarget(hKey, wSub.c_str(), redirKey, redirSub, fullLower);
    auto openW = PickTrue(TrueRegOpenKeyExW);
    if (kind == RegMatchKind::RedirectTarget && openW) {
        LSTATUS st = openW(redirKey, redirSub.c_str(), ulOptions, samDesired, phkResult);
        if (st == ERROR_SUCCESS && phkResult) RecordOpenedUnityRegHandle(kind, *phkResult, fullLower);
        return st;
    }
    LSTATUS st = trueFn(hKey, lpSubKey, ulOptions, samDesired, phkResult);
    if (st != ERROR_SUCCESS && kind == RegMatchKind::TrackParent && fullLower == g_regTarget.companyLower && openW) {
        std::wstring dstComp;
        {
            std::lock_guard<std::recursive_mutex> lock(g_regMutex);
            dstComp = g_regDstCompanyPrefix;
        }
        if (!dstComp.empty()) {
            LSTATUS st2 = openW(HKEY_CURRENT_USER, dstComp.c_str(), ulOptions, samDesired, phkResult);
            if (st2 == ERROR_SUCCESS) st = st2;
        }
    }
    if (st == ERROR_SUCCESS && phkResult && kind != RegMatchKind::None) {
        RecordOpenedUnityRegHandle(kind, *phkResult, fullLower);
    }
    return st;
}

using FnRegCreateKeyExW = LSTATUS (WINAPI*)(HKEY, LPCWSTR, DWORD, LPWSTR, DWORD, REGSAM, const LPSECURITY_ATTRIBUTES, PHKEY, LPDWORD);
static FnRegCreateKeyExW TrueRegCreateKeyExW[2] = {};
template <int S>
static LSTATUS WINAPI HookRegCreateKeyExW(HKEY hKey, LPCWSTR lpSubKey, DWORD Reserved, LPWSTR lpClass, DWORD dwOptions, REGSAM samDesired, const LPSECURITY_ATTRIBUTES lpSecurityAttributes, PHKEY phkResult, LPDWORD lpdwDisposition) {
    auto trueFn = TrueRegCreateKeyExW[S];
    if (t_inRegHook || t_bypassCount > 0) return trueFn(hKey, lpSubKey, Reserved, lpClass, dwOptions, samDesired, lpSecurityAttributes, phkResult, lpdwDisposition);
    RegHookGuard guard;
    HKEY redirKey = hKey;
    std::wstring redirSub, fullLower;
    RegMatchKind kind = ResolveUnityRegTarget(hKey, lpSubKey, redirKey, redirSub, fullLower);
    LSTATUS st = trueFn(
        kind == RegMatchKind::RedirectTarget ? redirKey : hKey,
        kind == RegMatchKind::RedirectTarget ? redirSub.c_str() : lpSubKey,
        Reserved, lpClass, dwOptions, samDesired, lpSecurityAttributes, phkResult, lpdwDisposition);
    if (st == ERROR_SUCCESS && phkResult && kind != RegMatchKind::None) {
        RecordOpenedUnityRegHandle(kind, *phkResult, fullLower);
    }
    return st;
}

using FnRegCreateKeyExA = LSTATUS (WINAPI*)(HKEY, LPCSTR, DWORD, LPSTR, DWORD, REGSAM, const LPSECURITY_ATTRIBUTES, PHKEY, LPDWORD);
static FnRegCreateKeyExA TrueRegCreateKeyExA[2] = {};
template <int S>
static LSTATUS WINAPI HookRegCreateKeyExA(HKEY hKey, LPCSTR lpSubKey, DWORD Reserved, LPSTR lpClass, DWORD dwOptions, REGSAM samDesired, const LPSECURITY_ATTRIBUTES lpSecurityAttributes, PHKEY phkResult, LPDWORD lpdwDisposition) {
    auto trueFn = TrueRegCreateKeyExA[S];
    if (t_inRegHook || t_bypassCount > 0) return trueFn(hKey, lpSubKey, Reserved, lpClass, dwOptions, samDesired, lpSecurityAttributes, phkResult, lpdwDisposition);
    RegHookGuard guard;
    std::wstring wSub = AnsiToWideReg(lpSubKey);
    HKEY redirKey = hKey;
    std::wstring redirSub, fullLower;
    RegMatchKind kind = ResolveUnityRegTarget(hKey, wSub.c_str(), redirKey, redirSub, fullLower);
    auto createW = PickTrue(TrueRegCreateKeyExW);
    if (kind == RegMatchKind::RedirectTarget && createW) {
        std::wstring wClass = AnsiToWideReg(lpClass);
        LSTATUS st = createW(redirKey, redirSub.c_str(), Reserved, lpClass ? wClass.data() : nullptr, dwOptions, samDesired, lpSecurityAttributes, phkResult, lpdwDisposition);
        if (st == ERROR_SUCCESS && phkResult) RecordOpenedUnityRegHandle(kind, *phkResult, fullLower);
        return st;
    }
    LSTATUS st = trueFn(hKey, lpSubKey, Reserved, lpClass, dwOptions, samDesired, lpSecurityAttributes, phkResult, lpdwDisposition);
    if (st == ERROR_SUCCESS && phkResult && kind != RegMatchKind::None) {
        RecordOpenedUnityRegHandle(kind, *phkResult, fullLower);
    }
    return st;
}

using FnRegOpenKeyW = LSTATUS (WINAPI*)(HKEY, LPCWSTR, PHKEY);
static FnRegOpenKeyW TrueRegOpenKeyW[2] = {};
template <int S>
static LSTATUS WINAPI HookRegOpenKeyW(HKEY hKey, LPCWSTR lpSubKey, PHKEY phkResult) {
    auto trueFn = TrueRegOpenKeyW[S];
    if (t_inRegHook || t_bypassCount > 0) return trueFn(hKey, lpSubKey, phkResult);
    RegHookGuard guard;
    HKEY redirKey = hKey;
    std::wstring redirSub, fullLower;
    RegMatchKind kind = ResolveUnityRegTarget(hKey, lpSubKey, redirKey, redirSub, fullLower);
    LSTATUS st = trueFn(
        kind == RegMatchKind::RedirectTarget ? redirKey : hKey,
        kind == RegMatchKind::RedirectTarget ? redirSub.c_str() : lpSubKey,
        phkResult);
    if (st == ERROR_SUCCESS && phkResult && kind != RegMatchKind::None) {
        RecordOpenedUnityRegHandle(kind, *phkResult, fullLower);
    }
    return st;
}

using FnRegOpenKeyA = LSTATUS (WINAPI*)(HKEY, LPCSTR, PHKEY);
static FnRegOpenKeyA TrueRegOpenKeyA[2] = {};
template <int S>
static LSTATUS WINAPI HookRegOpenKeyA(HKEY hKey, LPCSTR lpSubKey, PHKEY phkResult) {
    auto trueFn = TrueRegOpenKeyA[S];
    if (t_inRegHook || t_bypassCount > 0) return trueFn(hKey, lpSubKey, phkResult);
    RegHookGuard guard;
    std::wstring wSub = AnsiToWideReg(lpSubKey);
    HKEY redirKey = hKey;
    std::wstring redirSub, fullLower;
    RegMatchKind kind = ResolveUnityRegTarget(hKey, wSub.c_str(), redirKey, redirSub, fullLower);
    auto openExW = PickTrue(TrueRegOpenKeyExW);
    if (kind == RegMatchKind::RedirectTarget && openExW) {
        LSTATUS st = openExW(redirKey, redirSub.c_str(), 0, KEY_ALL_ACCESS, phkResult);
        if (st == ERROR_SUCCESS && phkResult) RecordOpenedUnityRegHandle(kind, *phkResult, fullLower);
        return st;
    }
    LSTATUS st = trueFn(hKey, lpSubKey, phkResult);
    if (st == ERROR_SUCCESS && phkResult && kind != RegMatchKind::None) {
        RecordOpenedUnityRegHandle(kind, *phkResult, fullLower);
    }
    return st;
}

using FnRegCreateKeyW = LSTATUS (WINAPI*)(HKEY, LPCWSTR, PHKEY);
static FnRegCreateKeyW TrueRegCreateKeyW[2] = {};
template <int S>
static LSTATUS WINAPI HookRegCreateKeyW(HKEY hKey, LPCWSTR lpSubKey, PHKEY phkResult) {
    auto trueFn = TrueRegCreateKeyW[S];
    if (t_inRegHook || t_bypassCount > 0) return trueFn(hKey, lpSubKey, phkResult);
    RegHookGuard guard;
    HKEY redirKey = hKey;
    std::wstring redirSub, fullLower;
    RegMatchKind kind = ResolveUnityRegTarget(hKey, lpSubKey, redirKey, redirSub, fullLower);
    LSTATUS st = trueFn(
        kind == RegMatchKind::RedirectTarget ? redirKey : hKey,
        kind == RegMatchKind::RedirectTarget ? redirSub.c_str() : lpSubKey,
        phkResult);
    if (st == ERROR_SUCCESS && phkResult && kind != RegMatchKind::None) {
        RecordOpenedUnityRegHandle(kind, *phkResult, fullLower);
    }
    return st;
}

using FnRegCreateKeyA = LSTATUS (WINAPI*)(HKEY, LPCSTR, PHKEY);
static FnRegCreateKeyA TrueRegCreateKeyA[2] = {};
template <int S>
static LSTATUS WINAPI HookRegCreateKeyA(HKEY hKey, LPCSTR lpSubKey, PHKEY phkResult) {
    auto trueFn = TrueRegCreateKeyA[S];
    if (t_inRegHook || t_bypassCount > 0) return trueFn(hKey, lpSubKey, phkResult);
    RegHookGuard guard;
    std::wstring wSub = AnsiToWideReg(lpSubKey);
    HKEY redirKey = hKey;
    std::wstring redirSub, fullLower;
    RegMatchKind kind = ResolveUnityRegTarget(hKey, wSub.c_str(), redirKey, redirSub, fullLower);
    auto createExW = PickTrue(TrueRegCreateKeyExW);
    if (kind == RegMatchKind::RedirectTarget && createExW) {
        LSTATUS st = createExW(redirKey, redirSub.c_str(), 0, nullptr, 0, KEY_ALL_ACCESS, nullptr, phkResult, nullptr);
        if (st == ERROR_SUCCESS && phkResult) RecordOpenedUnityRegHandle(kind, *phkResult, fullLower);
        return st;
    }
    LSTATUS st = trueFn(hKey, lpSubKey, phkResult);
    if (st == ERROR_SUCCESS && phkResult && kind != RegMatchKind::None) {
        RecordOpenedUnityRegHandle(kind, *phkResult, fullLower);
    }
    return st;
}

using FnRegDeleteKeyW = LSTATUS (WINAPI*)(HKEY, LPCWSTR);
static FnRegDeleteKeyW TrueRegDeleteKeyW[2] = {};
template <int S>
static LSTATUS WINAPI HookRegDeleteKeyW(HKEY hKey, LPCWSTR lpSubKey) {
    auto trueFn = TrueRegDeleteKeyW[S];
    if (t_inRegHook || t_bypassCount > 0) return trueFn(hKey, lpSubKey);
    RegHookGuard guard;
    HKEY redirKey = hKey;
    std::wstring redirSub, fullLower;
    if (ResolveUnityRegTarget(hKey, lpSubKey, redirKey, redirSub, fullLower) == RegMatchKind::RedirectTarget) {
        LSTATUS st = trueFn(redirKey, redirSub.c_str());
        if (st == ERROR_SUCCESS) { g_regDirty.store(true); FlushUnityRegistrySnapshotIfDirty(); }
        return st;
    }
    return trueFn(hKey, lpSubKey);
}

using FnRegDeleteKeyA = LSTATUS (WINAPI*)(HKEY, LPCSTR);
static FnRegDeleteKeyA TrueRegDeleteKeyA[2] = {};
template <int S>
static LSTATUS WINAPI HookRegDeleteKeyA(HKEY hKey, LPCSTR lpSubKey) {
    auto trueFn = TrueRegDeleteKeyA[S];
    if (t_inRegHook || t_bypassCount > 0) return trueFn(hKey, lpSubKey);
    RegHookGuard guard;
    std::wstring wSub = AnsiToWideReg(lpSubKey);
    HKEY redirKey = hKey;
    std::wstring redirSub, fullLower;
    auto delW = PickTrue(TrueRegDeleteKeyW);
    if (ResolveUnityRegTarget(hKey, wSub.c_str(), redirKey, redirSub, fullLower) == RegMatchKind::RedirectTarget && delW) {
        LSTATUS st = delW(redirKey, redirSub.c_str());
        if (st == ERROR_SUCCESS) { g_regDirty.store(true); FlushUnityRegistrySnapshotIfDirty(); }
        return st;
    }
    return trueFn(hKey, lpSubKey);
}

using FnRegDeleteKeyExW = LSTATUS (WINAPI*)(HKEY, LPCWSTR, REGSAM, DWORD);
static FnRegDeleteKeyExW TrueRegDeleteKeyExW[2] = {};
template <int S>
static LSTATUS WINAPI HookRegDeleteKeyExW(HKEY hKey, LPCWSTR lpSubKey, REGSAM samDesired, DWORD Reserved) {
    auto trueFn = TrueRegDeleteKeyExW[S];
    if (t_inRegHook || t_bypassCount > 0) return trueFn(hKey, lpSubKey, samDesired, Reserved);
    RegHookGuard guard;
    HKEY redirKey = hKey;
    std::wstring redirSub, fullLower;
    if (ResolveUnityRegTarget(hKey, lpSubKey, redirKey, redirSub, fullLower) == RegMatchKind::RedirectTarget) {
        LSTATUS st = trueFn(redirKey, redirSub.c_str(), samDesired, Reserved);
        if (st == ERROR_SUCCESS) { g_regDirty.store(true); FlushUnityRegistrySnapshotIfDirty(); }
        return st;
    }
    return trueFn(hKey, lpSubKey, samDesired, Reserved);
}

using FnRegDeleteKeyExA = LSTATUS (WINAPI*)(HKEY, LPCSTR, REGSAM, DWORD);
static FnRegDeleteKeyExA TrueRegDeleteKeyExA[2] = {};
template <int S>
static LSTATUS WINAPI HookRegDeleteKeyExA(HKEY hKey, LPCSTR lpSubKey, REGSAM samDesired, DWORD Reserved) {
    auto trueFn = TrueRegDeleteKeyExA[S];
    if (t_inRegHook || t_bypassCount > 0) return trueFn(hKey, lpSubKey, samDesired, Reserved);
    RegHookGuard guard;
    std::wstring wSub = AnsiToWideReg(lpSubKey);
    HKEY redirKey = hKey;
    std::wstring redirSub, fullLower;
    auto delExW = PickTrue(TrueRegDeleteKeyExW);
    if (ResolveUnityRegTarget(hKey, wSub.c_str(), redirKey, redirSub, fullLower) == RegMatchKind::RedirectTarget && delExW) {
        LSTATUS st = delExW(redirKey, redirSub.c_str(), samDesired, Reserved);
        if (st == ERROR_SUCCESS) { g_regDirty.store(true); FlushUnityRegistrySnapshotIfDirty(); }
        return st;
    }
    return trueFn(hKey, lpSubKey, samDesired, Reserved);
}

using FnRegGetValueW = LSTATUS (WINAPI*)(HKEY, LPCWSTR, LPCWSTR, DWORD, LPDWORD, PVOID, LPDWORD);
static FnRegGetValueW TrueRegGetValueW[2] = {};
template <int S>
static LSTATUS WINAPI HookRegGetValueW(HKEY hkey, LPCWSTR lpSubKey, LPCWSTR lpValue, DWORD dwFlags, LPDWORD pdwType, PVOID pvData, LPDWORD pcbData) {
    auto trueFn = TrueRegGetValueW[S];
    if (t_inRegHook || t_bypassCount > 0) return trueFn(hkey, lpSubKey, lpValue, dwFlags, pdwType, pvData, pcbData);
    RegHookGuard guard;
    HKEY redirKey = hkey;
    std::wstring redirSub, fullLower;
    if (ResolveUnityRegTarget(hkey, lpSubKey, redirKey, redirSub, fullLower) == RegMatchKind::RedirectTarget) {
        return trueFn(redirKey, redirSub.c_str(), lpValue, dwFlags, pdwType, pvData, pcbData);
    }
    return trueFn(hkey, lpSubKey, lpValue, dwFlags, pdwType, pvData, pcbData);
}

using FnRegGetValueA = LSTATUS (WINAPI*)(HKEY, LPCSTR, LPCSTR, DWORD, LPDWORD, PVOID, LPDWORD);
static FnRegGetValueA TrueRegGetValueA[2] = {};
template <int S>
static LSTATUS WINAPI HookRegGetValueA(HKEY hkey, LPCSTR lpSubKey, LPCSTR lpValue, DWORD dwFlags, LPDWORD pdwType, PVOID pvData, LPDWORD pcbData) {
    auto trueFn = TrueRegGetValueA[S];
    if (t_inRegHook || t_bypassCount > 0) return trueFn(hkey, lpSubKey, lpValue, dwFlags, pdwType, pvData, pcbData);
    RegHookGuard guard;
    std::wstring wSub = AnsiToWideReg(lpSubKey);
    HKEY redirKey = hkey;
    std::wstring redirSub, fullLower;
    if (ResolveUnityRegTarget(hkey, wSub.c_str(), redirKey, redirSub, fullLower) == RegMatchKind::RedirectTarget) {
        std::string aSub = ToUtf8(redirSub);
        return trueFn(redirKey, aSub.c_str(), lpValue, dwFlags, pdwType, pvData, pcbData);
    }
    return trueFn(hkey, lpSubKey, lpValue, dwFlags, pdwType, pvData, pcbData);
}

using FnRegSetValueExW = LSTATUS (WINAPI*)(HKEY, LPCWSTR, DWORD, DWORD, const BYTE*, DWORD);
static FnRegSetValueExW TrueRegSetValueExW[2] = {};
template <int S>
static LSTATUS WINAPI HookRegSetValueExW(HKEY hKey, LPCWSTR lpValueName, DWORD Reserved, DWORD dwType, const BYTE* lpData, DWORD cbData) {
    auto trueFn = TrueRegSetValueExW[S];
    if (t_inRegHook || t_bypassCount > 0) return trueFn(hKey, lpValueName, Reserved, dwType, lpData, cbData);
    RegHookGuard guard;
    LSTATUS st = trueFn(hKey, lpValueName, Reserved, dwType, lpData, cbData);
    if (st == ERROR_SUCCESS && IsRedirectedRegHandle(hKey)) {
        g_regDirty.store(true);
    }
    return st;
}

using FnRegSetValueExA = LSTATUS (WINAPI*)(HKEY, LPCSTR, DWORD, DWORD, const BYTE*, DWORD);
static FnRegSetValueExA TrueRegSetValueExA[2] = {};
template <int S>
static LSTATUS WINAPI HookRegSetValueExA(HKEY hKey, LPCSTR lpValueName, DWORD Reserved, DWORD dwType, const BYTE* lpData, DWORD cbData) {
    auto trueFn = TrueRegSetValueExA[S];
    if (t_inRegHook || t_bypassCount > 0) return trueFn(hKey, lpValueName, Reserved, dwType, lpData, cbData);
    RegHookGuard guard;
    LSTATUS st = trueFn(hKey, lpValueName, Reserved, dwType, lpData, cbData);
    if (st == ERROR_SUCCESS && IsRedirectedRegHandle(hKey)) {
        g_regDirty.store(true);
    }
    return st;
}

using FnRegDeleteValueW = LSTATUS (WINAPI*)(HKEY, LPCWSTR);
static FnRegDeleteValueW TrueRegDeleteValueW[2] = {};
template <int S>
static LSTATUS WINAPI HookRegDeleteValueW(HKEY hKey, LPCWSTR lpValueName) {
    auto trueFn = TrueRegDeleteValueW[S];
    if (t_inRegHook || t_bypassCount > 0) return trueFn(hKey, lpValueName);
    RegHookGuard guard;
    LSTATUS st = trueFn(hKey, lpValueName);
    if (st == ERROR_SUCCESS && IsRedirectedRegHandle(hKey)) {
        g_regDirty.store(true);
    }
    return st;
}

using FnRegDeleteValueA = LSTATUS (WINAPI*)(HKEY, LPCSTR);
static FnRegDeleteValueA TrueRegDeleteValueA[2] = {};
template <int S>
static LSTATUS WINAPI HookRegDeleteValueA(HKEY hKey, LPCSTR lpValueName) {
    auto trueFn = TrueRegDeleteValueA[S];
    if (t_inRegHook || t_bypassCount > 0) return trueFn(hKey, lpValueName);
    RegHookGuard guard;
    LSTATUS st = trueFn(hKey, lpValueName);
    if (st == ERROR_SUCCESS && IsRedirectedRegHandle(hKey)) {
        g_regDirty.store(true);
    }
    return st;
}

using FnRegFlushKey = LSTATUS (WINAPI*)(HKEY);
static FnRegFlushKey TrueRegFlushKey[2] = {};
template <int S>
static LSTATUS WINAPI HookRegFlushKey(HKEY hKey) {
    auto trueFn = TrueRegFlushKey[S];
    if (t_inRegHook || t_bypassCount > 0) return trueFn(hKey);
    RegHookGuard guard;
    LSTATUS st = trueFn(hKey);
    if (IsRedirectedRegHandle(hKey)) {
        FlushUnityRegistrySnapshotIfDirty();
    }
    return st;
}

using FnRegCloseKey = LSTATUS (WINAPI*)(HKEY);
static FnRegCloseKey TrueRegCloseKey[2] = {};
template <int S>
static LSTATUS WINAPI HookRegCloseKey(HKEY hKey) {
    auto trueFn = TrueRegCloseKey[S];
    if (t_inRegHook || t_bypassCount > 0) return trueFn(hKey);
    RegHookGuard guard;
    bool wasRedirected = false;
    {
        std::lock_guard<std::recursive_mutex> lock(g_regMutex);
        g_trackedRegParents.erase(hKey);
        wasRedirected = g_redirectedRegHandles.erase(hKey) > 0;
    }
    LSTATUS st = trueFn(hKey);
    if (wasRedirected) {
        FlushUnityRegistrySnapshotIfDirty();
    }
    return st;
}

} // namespace

void InstallFileSystemHooks() {
    if (g_hooksInstalled) return;
    const ULONGLONG t0 = GetTickCount64();
    MH_Initialize();
    InitUnityRegistryTarget();

#define HOOK_API(fn) HookExport(#fn, (void*)Hook##fn, (void**)&True##fn)
    HOOK_API(CreateFileW);
    HOOK_API(CreateFileA);
    HOOK_API(FindFirstFileW);
    HOOK_API(FindFirstFileA);
    HOOK_API(FindFirstFileExW);
    HOOK_API(FindFirstFileExA);
    HOOK_API(GetFileAttributesW);
    HOOK_API(GetFileAttributesA);
    HOOK_API(GetFileAttributesExW);
    HOOK_API(GetFileAttributesExA);
    HOOK_API(CreateDirectoryW);
    HOOK_API(CreateDirectoryA);
    HOOK_API(CreateDirectoryExW);
    HOOK_API(CreateDirectoryExA);
    HOOK_API(RemoveDirectoryW);
    HOOK_API(RemoveDirectoryA);
    HOOK_API(DeleteFileW);
    HOOK_API(DeleteFileA);
    HOOK_API(MoveFileExW);
    HOOK_API(MoveFileExA);
    HOOK_API(MoveFileW);
    HOOK_API(MoveFileA);
    HOOK_API(CopyFileW);
    HOOK_API(CopyFileA);
    HOOK_API(CopyFileExW);
    HOOK_API(CopyFileExA);
    HOOK_API(ReplaceFileW);
    HOOK_API(ReplaceFileA);
    HOOK_API(SetFileAttributesW);
    HOOK_API(SetFileAttributesA);
#undef HOOK_API

#define HOOK_REG(fn) HookRegDualExport(#fn, (void*)Hook##fn<0>, (void**)&True##fn[0], (void*)Hook##fn<1>, (void**)&True##fn[1])
    const bool regOpenOk = HOOK_REG(RegOpenKeyExW);
    HOOK_REG(RegOpenKeyExA);
    HOOK_REG(RegCreateKeyExW);
    HOOK_REG(RegCreateKeyExA);
    HOOK_REG(RegOpenKeyW);
    HOOK_REG(RegOpenKeyA);
    HOOK_REG(RegCreateKeyW);
    HOOK_REG(RegCreateKeyA);
    HOOK_REG(RegDeleteKeyW);
    HOOK_REG(RegDeleteKeyA);
    HOOK_REG(RegDeleteKeyExW);
    HOOK_REG(RegDeleteKeyExA);
    HOOK_REG(RegGetValueW);
    HOOK_REG(RegGetValueA);
    const bool regSetOk = HOOK_REG(RegSetValueExW);
    HOOK_REG(RegSetValueExA);
    HOOK_REG(RegDeleteValueW);
    HOOK_REG(RegDeleteValueA);
    HOOK_REG(RegFlushKey);
    HOOK_REG(RegCloseKey);
#undef HOOK_REG

    const MH_STATUS applySt = MH_ApplyQueued();
    if (applySt != MH_OK) {
        ReFixLog("[Saves] MH_ApplyQueued failed (st=%d), enabling %zu hooks individually", (int)applySt, g_hookedTargets.size());
        for (void* target : g_hookedTargets) {
            if (target) MH_EnableHook(target);
        }
    }
    g_regHooksActive = regOpenOk && regSetOk;
    g_hooksInstalled = true;
    ReFixLog("[Saves] Multi-instance filesystem redirection hooks installed (%zu hooks in %llu ms)",
             g_hookedTargets.size(), (unsigned long long)(GetTickCount64() - t0));
}

void UninstallFileSystemHooks() {
    if (!g_hooksInstalled) return;
    g_hooksInstalled = false;
    g_regHooksActive = false;
    for (void* target : g_hookedTargets) {
        if (target) MH_QueueDisableHook(target);
    }
    MH_ApplyQueued();
    for (void* target : g_hookedTargets) {
        if (target) MH_RemoveHook(target);
    }
    g_hookedTargets.clear();
}

ScopedBypass::ScopedBypass() { ++t_bypassCount; }
ScopedBypass::~ScopedBypass() {
    if (t_bypassCount > 0) --t_bypassCount;
}

bool IsIsolateSavesEnabled() {
    static const bool enabled = []() {
        const std::string ini = FindReFixIniPathForSaves();
        char val[16] = {};
        GetPrivateProfileStringA("Overlay", "IsolateSaves", "true", val, sizeof(val), ini.c_str());
        return _stricmp(val, "false") != 0 && strcmp(val, "0") != 0 && _stricmp(val, "no") != 0 && _stricmp(val, "off") != 0;
    }();
    return enabled;
}

bool IsUnityRegistryRedirectActive() {
    InitUnityRegistryTarget();
    return IsIsolateSavesEnabled() && g_hooksInstalled && g_regHooksActive && g_regTarget.valid;
}

void InitEarly() {
    if (!IsIsolateSavesEnabled()) {
        static std::atomic<bool> logged{ false };
        if (!logged.exchange(true)) {
            ReFixLog("[Saves] IsolateSaves=false in ReFix.ini; skipping early filesystem and registry hooks");
        }
        return;
    }
    if (!g_profileGateEvent) {
        g_profileGateEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    }
    InstallFileSystemHooks();
}

void EnableMultiInstanceRedirection(const std::vector<Location>& locations, const Profile& active) {
    g_activeProfileId = active.id;
    {
        std::lock_guard<std::recursive_mutex> lock(g_redirectMutex);
        g_redirectRules.clear();
        for (const auto& loc : locations) {
            std::wstring stash = StashDir(active.id, loc.label);
            EnsureDir(stash);

            SaveRedirectRule rule;
            rule.livePrefix = NormalizePath(loc.live.c_str());
            rule.stashPrefix = stash;
            g_redirectRules.push_back(rule);
            ReFixLog("[Saves] Profile save redirect: '%s' -> '%s' (profile: %s)",
                     ToUtf8(rule.livePrefix).c_str(), ToUtf8(rule.stashPrefix).c_str(), ToUtf8(active.id).c_str());
        }
    }
    EnsureUnityRegistryIsolation(active);
    InstallFileSystemHooks();
}

void SyncUnityRegistryAfterPull(const std::wstring& profileId) {
    InitUnityRegistryTarget();
    if (!g_regTarget.valid || profileId.empty()) return;
    const std::wstring dstPrefix = L"Software\\ReFix\\Profiles\\" + Sanitize(profileId) + L"\\Unity\\" + Sanitize(g_regTarget.company) + L"\\" + Sanitize(g_regTarget.product);
    const std::wstring snapFile = StashDir(profileId, g_regTarget.regLabel) + L"\\playerprefs.rfxreg";
    if (GetFileAttributesW(snapFile.c_str()) != INVALID_FILE_ATTRIBUTES) {
        if (ImportFileToRegSubkey(snapFile, dstPrefix, true)) {
            ReFixLog("[Saves] Applied pulled Unity PlayerPrefs snapshot for %s", ToUtf8(profileId).c_str());
        }
    }
}

void SwitchTo(const Profile& active, const std::vector<Profile>& all) {
    (void)all;
    g_activeProfileId = active.id;
    if (!IsIsolateSavesEnabled()) {
        SignalProfileGate();
        return;
    }
    const std::vector<Location> locations = DetectLocations();
    EnableMultiInstanceRedirection(locations, active);
    SignalProfileGate();
}

std::wstring StashOf(const std::wstring& profileId, const std::wstring& label) { return StashDir(profileId, label); }

// Folder of a label recorded before [Paths] existed: UE_<Project>, Unity_<Company>_<Product>, Unity_Roaming_<Product>_Saves.
static std::wstring DerivePath(const std::wstring& label) {
    wchar_t buf[MAX_PATH] = {};
    if (label.rfind(L"UE_", 0) == 0) {
        if (!GetEnvironmentVariableW(L"LOCALAPPDATA", buf, MAX_PATH)) return {};
        return std::wstring(buf) + L"\\" + label.substr(3) + L"\\Saved\\SaveGames";
    }
    if (label.rfind(L"Unity_Roaming_", 0) == 0 && GetEnvironmentVariableW(L"APPDATA", buf, MAX_PATH)) {
        std::wstring rest = label.substr(14);
        if (rest.size() > 6 && rest.substr(rest.size() - 6) == L"_Saves") {
            rest = rest.substr(0, rest.size() - 6);
            return std::wstring(buf) + L"\\" + rest + L"\\Saves";
        }
        if (rest.size() > 11 && rest.substr(rest.size() - 11) == L"_SavesLocal") {
            rest = rest.substr(0, rest.size() - 11);
            return std::wstring(buf) + L"\\" + rest + L"\\SavesLocal";
        }
        return std::wstring(buf) + L"\\" + rest + L"\\Saves";
    }
    if (label.rfind(L"Unity_", 0) == 0 && GetEnvironmentVariableW(L"USERPROFILE", buf, MAX_PATH)) {
        const std::wstring rest = label.substr(6), base = std::wstring(buf) + L"\\AppData\\LocalLow\\";
        for (size_t at = rest.find(L'_'); at != std::wstring::npos; at = rest.find(L'_', at + 1)) {
            const std::wstring dir = base + rest.substr(0, at) + L"\\" + rest.substr(at + 1);
            if (GetFileAttributesW(dir.c_str()) != INVALID_FILE_ATTRIBUTES) return dir;
        }
    }
    return {};
}

std::vector<Location> OwnedBy(const std::wstring& profileId) {
    std::vector<Location> out;
    std::vector<wchar_t> buf(32768);
    const DWORD n = GetPrivateProfileSectionW(L"Owners", buf.data(), (DWORD)buf.size(), OwnersIni().c_str());
    for (const wchar_t* p = buf.data(); p < buf.data() + n && *p; p += wcslen(p) + 1) {
        const std::wstring entry = p;
        const size_t eq = entry.find(L'=');
        if (eq == std::wstring::npos || entry.substr(eq + 1) != profileId) continue;
        Location loc;
        loc.label = entry.substr(0, eq);
        wchar_t path[MAX_PATH] = {};
        GetPrivateProfileStringW(L"Paths", loc.label.c_str(), L"", path, MAX_PATH, OwnersIni().c_str());
        loc.live = path[0] ? std::wstring(path) : DerivePath(loc.label);
        if (!loc.live.empty()) out.push_back(loc);
    }
    return out;
}

std::wstring GetActiveSaveDir(const std::wstring& label) {
    if (!IsIsolateSavesEnabled()) return L"";
    std::wstring targetLabel = label;
    std::wstring livePath;
    std::vector<std::wstring> keepList;

    const std::vector<Location> locations = DetectLocations();
    for (const auto& loc : locations) {
        if (targetLabel.empty() || _wcsicmp(loc.label.c_str(), targetLabel.c_str()) == 0) {
            targetLabel = loc.label;
            livePath = loc.live;
            keepList = loc.keepLive;
            break;
        }
    }

    if (targetLabel.empty()) return L"";

    std::wstring activeId = ReFixOverlay::ActiveProfileId();
    if (activeId.empty()) {
        wchar_t envId[64] = {};
        if (GetEnvironmentVariableW(L"REFIX_PROFILE_ID", envId, 64) > 0) activeId = envId;
    }
    if (activeId.empty()) activeId = profiles::LastProfileId();
    if (activeId.empty()) activeId = kPcOwner;

    std::wstring stash = StashDir(activeId, targetLabel);
    EnsureDir(stash);
    return stash;
}

namespace {

static std::wstring Utf8ToWideReg(const char* s) {
    if (!s || !*s) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
    if (n <= 1) return AnsiToWideReg(s);
    std::wstring out((size_t)n - 1, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s, -1, out.data(), n);
    return out;
}

static std::wstring UnityPrefRegValueName(const char* utf8Key) {
    if (!utf8Key || !*utf8Key) return L"";
    uint32_t h = 5381u;
    for (const unsigned char* p = (const unsigned char*)utf8Key; *p; ++p) {
        h = ((h << 5) + h) ^ (uint32_t)(*p);
    }
    return Utf8ToWideReg(utf8Key) + L"_h" + std::to_wstring(h);
}

static std::wstring ActiveUnityRegPrefix() {
    if (!IsIsolateSavesEnabled()) return L"";
    InitUnityRegistryTarget();
    if (!g_regTarget.valid) return L"";
    if (g_gateActive && !g_regReady.load(std::memory_order_acquire)) {
        WaitForProfileGate();
    }
    {
        std::lock_guard<std::recursive_mutex> lock(g_regMutex);
        if (!g_regDstPrefix.empty()) return g_regDstPrefix;
    }
    std::wstring pid = ReFixOverlay::ActiveProfileId();
    if (pid.empty()) {
        wchar_t envId[64] = {};
        if (GetEnvironmentVariableW(L"REFIX_PROFILE_ID", envId, 64) > 0) pid = envId;
    }
    if (pid.empty()) pid = profiles::LastProfileId();
    if (pid.empty()) pid = kPcOwner;
    return L"Software\\ReFix\\Profiles\\" + Sanitize(pid) + L"\\Unity\\" + Sanitize(g_regTarget.company) + L"\\" + Sanitize(g_regTarget.product);
}

static HKEY OpenUnityPrefKey(REGSAM access, bool create) {
    const std::wstring sub = ActiveUnityRegPrefix();
    if (sub.empty()) return nullptr;
    ScopedBypass bypass;
    HKEY hk = nullptr;
    LSTATUS st = create
        ? RegCreateKeyExW(HKEY_CURRENT_USER, sub.c_str(), 0, nullptr, 0, access, nullptr, &hk, nullptr)
        : RegOpenKeyExW(HKEY_CURRENT_USER, sub.c_str(), 0, access, &hk);
    if (st != ERROR_SUCCESS) return nullptr;
    static std::atomic<bool> s_loggedPrefAccess{ false };
    if (create && !s_loggedPrefAccess.exchange(true)) {
        ReFixLog("[Saves] IL2CPP PlayerPrefs isolated -> HKCU\\%s", ToUtf8(sub).c_str());
    }
    return hk;
}

} // namespace

bool UnityPrefHasKey(const char* key) {
    if (!key || !*key) return false;
    HKEY hk = OpenUnityPrefKey(KEY_READ, false);
    if (!hk) return false;
    ScopedBypass bypass;
    const std::wstring vname = UnityPrefRegValueName(key);
    DWORD type = 0, cb = 0;
    const LSTATUS st = RegQueryValueExW(hk, vname.c_str(), nullptr, &type, nullptr, &cb);
    RegCloseKey(hk);
    return st == ERROR_SUCCESS;
}

int32_t UnityPrefGetInt(const char* key, int32_t defaultVal) {
    if (!key || !*key) return defaultVal;
    HKEY hk = OpenUnityPrefKey(KEY_READ, false);
    if (!hk) return defaultVal;
    ScopedBypass bypass;
    const std::wstring vname = UnityPrefRegValueName(key);
    uint8_t buf[16]{};
    DWORD type = 0, cb = sizeof(buf);
    const LSTATUS st = RegQueryValueExW(hk, vname.c_str(), nullptr, &type, buf, &cb);
    RegCloseKey(hk);
    if (st == ERROR_SUCCESS && (type == REG_DWORD || type == REG_QWORD || type == REG_BINARY) && cb >= sizeof(int32_t)) {
        int32_t out = 0;
        memcpy(&out, buf, sizeof(int32_t));
        return out;
    }
    return defaultVal;
}

float UnityPrefGetFloat(const char* key, float defaultVal) {
    if (!key || !*key) return defaultVal;
    HKEY hk = OpenUnityPrefKey(KEY_READ, false);
    if (!hk) return defaultVal;
    ScopedBypass bypass;
    const std::wstring vname = UnityPrefRegValueName(key);
    uint8_t buf[16]{};
    DWORD type = 0, cb = sizeof(buf);
    const LSTATUS st = RegQueryValueExW(hk, vname.c_str(), nullptr, &type, buf, &cb);
    RegCloseKey(hk);
    if (st == ERROR_SUCCESS) {
        if (cb == sizeof(double)) {
            double d = 0.0;
            memcpy(&d, buf, sizeof(double));
            return (float)d;
        }
        if (cb == sizeof(float)) {
            float f = 0.0f;
            memcpy(&f, buf, sizeof(float));
            return f;
        }
    }
    return defaultVal;
}

std::string UnityPrefGetString(const char* key, const char* defaultVal) {
    const std::string fallback = defaultVal ? defaultVal : "";
    if (!key || !*key) return fallback;
    HKEY hk = OpenUnityPrefKey(KEY_READ, false);
    if (!hk) return fallback;
    ScopedBypass bypass;
    const std::wstring vname = UnityPrefRegValueName(key);
    DWORD type = 0, cb = 0;
    if (RegQueryValueExW(hk, vname.c_str(), nullptr, &type, nullptr, &cb) != ERROR_SUCCESS) {
        RegCloseKey(hk);
        return fallback;
    }
    if (cb == 0) {
        RegCloseKey(hk);
        return "";
    }
    std::vector<uint8_t> buf(cb + 2, 0);
    if (RegQueryValueExW(hk, vname.c_str(), nullptr, &type, buf.data(), &cb) != ERROR_SUCCESS) {
        RegCloseKey(hk);
        return fallback;
    }
    RegCloseKey(hk);
    if (type == REG_SZ || type == REG_EXPAND_SZ) {
        return ToUtf8(std::wstring((const wchar_t*)buf.data()));
    }
    size_t len = (size_t)cb;
    while (len > 0 && buf[len - 1] == 0) --len;
    return std::string((const char*)buf.data(), len);
}

bool UnityPrefSetInt(const char* key, int32_t val) {
    if (!key || !*key) return false;
    HKEY hk = OpenUnityPrefKey(KEY_ALL_ACCESS, true);
    if (!hk) return false;
    ScopedBypass bypass;
    const std::wstring vname = UnityPrefRegValueName(key);
    const LSTATUS st = RegSetValueExW(hk, vname.c_str(), 0, REG_DWORD, (const BYTE*)&val, sizeof(val));
    RegCloseKey(hk);
    if (st == ERROR_SUCCESS) {
        g_regDirty.store(true, std::memory_order_release);
        return true;
    }
    return false;
}

bool UnityPrefSetFloat(const char* key, float val) {
    if (!key || !*key) return false;
    HKEY hk = OpenUnityPrefKey(KEY_ALL_ACCESS, true);
    if (!hk) return false;
    ScopedBypass bypass;
    const std::wstring vname = UnityPrefRegValueName(key);
    const double d = (double)val;
    const LSTATUS st = RegSetValueExW(hk, vname.c_str(), 0, REG_DWORD, (const BYTE*)&d, sizeof(d));
    RegCloseKey(hk);
    if (st == ERROR_SUCCESS) {
        g_regDirty.store(true, std::memory_order_release);
        return true;
    }
    return false;
}

bool UnityPrefSetString(const char* key, const char* val) {
    if (!key || !*key) return false;
    HKEY hk = OpenUnityPrefKey(KEY_ALL_ACCESS, true);
    if (!hk) return false;
    ScopedBypass bypass;
    const std::wstring vname = UnityPrefRegValueName(key);
    const char* s = val ? val : "";
    const DWORD cb = (DWORD)(strlen(s) + 1);
    const LSTATUS st = RegSetValueExW(hk, vname.c_str(), 0, REG_BINARY, (const BYTE*)s, cb);
    RegCloseKey(hk);
    if (st == ERROR_SUCCESS) {
        g_regDirty.store(true, std::memory_order_release);
        return true;
    }
    return false;
}

void UnityPrefDeleteKey(const char* key) {
    if (!key || !*key) return;
    HKEY hk = OpenUnityPrefKey(KEY_ALL_ACCESS, false);
    if (!hk) return;
    ScopedBypass bypass;
    const std::wstring vname = UnityPrefRegValueName(key);
    if (RegDeleteValueW(hk, vname.c_str()) == ERROR_SUCCESS) {
        g_regDirty.store(true, std::memory_order_release);
    }
    RegCloseKey(hk);
}

void UnityPrefDeleteAll() {
    const std::wstring sub = ActiveUnityRegPrefix();
    if (sub.empty()) return;
    ScopedBypass bypass;
    RegDeleteTreeW(HKEY_CURRENT_USER, sub.c_str());
    g_regDirty.store(true, std::memory_order_release);
}

void UnityPrefSave() {
    FlushUnityRegistrySnapshotIfDirty();
}

} // namespace refix::overlay::saves
