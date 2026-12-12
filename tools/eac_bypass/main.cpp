#include <windows.h>
#include <string>
#include <vector>

// Marker searched by deploy/uninstall tooling to distinguish this shim from genuine game files.
static const char kEacBypassMarker[] = "REFIX_EAC_BYPASS";

static bool ContainsInsensitive(const std::wstring& haystack, const wchar_t* needle) {
    std::wstring low = haystack;
    for (wchar_t& c : low) c = towlower(c);
    std::wstring n(needle);
    for (wchar_t& c : n) c = towlower(c);
    return low.find(n) != std::wstring::npos;
}

static bool IsValidTargetFile(const std::wstring& path, const std::wstring& selfPath) {
    if (_wcsicmp(path.c_str(), selfPath.c_str()) == 0) return false;
    DWORD attr = GetFileAttributesW(path.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
}

static std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    if (n <= 0) return L"";
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n);
    return w;
}

static std::wstring ReadExecutableFromSettingsJson(const std::wstring& jsonPath) {
    HANDLE h = CreateFileW(jsonPath.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return L"";
    DWORD sz = GetFileSize(h, nullptr);
    if (sz == INVALID_FILE_SIZE || sz == 0 || sz > 1024 * 1024) {
        CloseHandle(h);
        return L"";
    }
    std::string buf(sz, '\0');
    DWORD read = 0;
    BOOL ok = ReadFile(h, &buf[0], sz, &read, nullptr);
    CloseHandle(h);
    if (!ok || read == 0) return L"";
    buf.resize(read);

    // Locate "executable" JSON string value without pulling a full JSON parser into a tiny shim.
    size_t pos = buf.find("\"executable\"");
    if (pos == std::string::npos) return L"";
    pos = buf.find(':', pos + 12);
    if (pos == std::string::npos) return L"";
    pos = buf.find('"', pos + 1);
    if (pos == std::string::npos) return L"";
    ++pos;

    std::string val;
    while (pos < buf.size()) {
        char c = buf[pos++];
        if (c == '"') break;
        if (c == '\\' && pos < buf.size()) {
            char esc = buf[pos++];
            if (esc == '\\' || esc == '/' || esc == '"') val.push_back(esc);
            else if (esc == 'n') val.push_back('\n');
            else if (esc == 'r') val.push_back('\r');
            else if (esc == 't') val.push_back('\t');
            else val.push_back(esc);
        } else {
            val.push_back(c);
        }
    }

    std::wstring w = Utf8ToWide(val);
    for (wchar_t& ch : w) {
        if (ch == L'/') ch = L'\\';
    }
    while (!w.empty() && (w.front() == L' ' || w.front() == L'\t')) w.erase(w.begin());
    while (!w.empty() && (w.back() == L' ' || w.back() == L'\t')) w.pop_back();
    if (w.size() >= 2 && w[0] == L'.' && w[1] == L'\\') w.erase(0, 2);
    return w;
}

static std::wstring FindFallbackSiblingExe(const std::wstring& exeDir, const std::wstring& selfPath) {
    WIN32_FIND_DATAW fd{};
    HANDLE hFind = FindFirstFileW((exeDir + L"\\*.exe").c_str(), &fd);
    if (hFind == INVALID_HANDLE_VALUE) return L"";

    std::wstring bestPath;
    ULONGLONG bestSize = 0;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        std::wstring name = fd.cFileName;
        if (ContainsInsensitive(name, L"original") ||
            ContainsInsensitive(name, L".refix_orig") ||
            ContainsInsensitive(name, L"start_protected_game") ||
            ContainsInsensitive(name, L"easyanticheat") ||
            ContainsInsensitive(name, L"unitycrashhandler") ||
            ContainsInsensitive(name, L"crashpad") ||
            ContainsInsensitive(name, L"crash_handler") ||
            ContainsInsensitive(name, L"unins") ||
            ContainsInsensitive(name, L"setup") ||
            ContainsInsensitive(name, L"redist") ||
            (_wcsnicmp(name.c_str(), L"refix_", 6) == 0)) {
            continue;
        }
        std::wstring full = exeDir + L"\\" + name;
        if (!IsValidTargetFile(full, selfPath)) continue;
        ULONGLONG sz = (static_cast<ULONGLONG>(fd.nFileSizeHigh) << 32) | fd.nFileSizeLow;
        if (bestPath.empty() || sz > bestSize) {
            bestPath = full;
            bestSize = sz;
        }
    } while (FindNextFileW(hFind, &fd));
    FindClose(hFind);
    return bestPath;
}

static std::wstring ExtractArgsAfterArgv0(const wchar_t* cmdLine) {
    if (!cmdLine) return L"";
    const wchar_t* p = cmdLine;
    while (*p == L' ' || *p == L'\t') ++p;
    if (*p == L'"') {
        ++p;
        while (*p && *p != L'"') ++p;
        if (*p == L'"') ++p;
    } else {
        while (*p && *p != L' ' && *p != L'\t') ++p;
    }
    while (*p == L' ' || *p == L'\t') ++p;
    return std::wstring(p);
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    volatile const char* keepMarker = kEacBypassMarker;
    (void)keepMarker;

    wchar_t selfBuf[MAX_PATH] = {};
    if (GetModuleFileNameW(nullptr, selfBuf, MAX_PATH) == 0) return 1;
    std::wstring selfPath(selfBuf);
    size_t slash = selfPath.find_last_of(L"\\/");
    std::wstring exeDir = (slash != std::wstring::npos) ? selfPath.substr(0, slash) : L".";

    std::wstring targetPath;
    const wchar_t* settingsCandidates[] = {
        L"\\EasyAntiCheat\\Settings.json",
        L"\\EasyAntiCheat_EOS\\Settings.json",
        L"\\Settings.json"
    };
    for (const wchar_t* rel : settingsCandidates) {
        std::wstring relExe = ReadExecutableFromSettingsJson(exeDir + rel);
        if (relExe.empty()) continue;
        std::wstring cand = (relExe.find(L':') != std::wstring::npos || (relExe.size() >= 2 && relExe[0] == L'\\' && relExe[1] == L'\\'))
            ? relExe
            : (exeDir + L"\\" + relExe);
        if (IsValidTargetFile(cand, selfPath)) {
            targetPath = cand;
            break;
        }
    }

    if (targetPath.empty()) {
        targetPath = FindFallbackSiblingExe(exeDir, selfPath);
    }
    if (targetPath.empty()) {
        return 2;
    }

    std::wstring args = ExtractArgsAfterArgv0(GetCommandLineW());
    std::wstring childCmd = L"\"" + targetPath + L"\"";
    if (!args.empty()) {
        childCmd += L" ";
        childCmd += args;
    }

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(targetPath.c_str(), &childCmd[0], nullptr, nullptr, FALSE, 0, nullptr, exeDir.c_str(), &si, &pi)) {
        return 3;
    }

    CloseHandle(pi.hThread);
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD exitCode = 0;
    GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(pi.hProcess);
    return static_cast<int>(exitCode);
}
