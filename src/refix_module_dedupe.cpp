#include "refix_module_dedupe.h"
#include <cstdarg>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace {

const char* const kEnvName = "REFIX_PRIMARY_MODULE";
bool g_isSecondary = false;
bool g_isPrimary = false;
HANDLE g_primaryMutex = nullptr;
void* g_stubBlock = nullptr;
size_t g_stubBlockSize = 0;

// Format: "<pid>:<hex HMODULE>". Env is inherited by child processes, so the pid is always compared.
HMODULE ReadValidPrimary() {
    char buf[96] = {};
    DWORD n = GetEnvironmentVariableA(kEnvName, buf, sizeof(buf));
    if (n == 0 || n >= sizeof(buf)) return nullptr;
    unsigned long pid = 0;
    unsigned long long hm = 0;
    if (sscanf_s(buf, "%lu:%llx", &pid, &hm) != 2) return nullptr;
    if (pid != GetCurrentProcessId() || hm == 0) return nullptr;
    HMODULE h = reinterpret_cast<HMODULE>(static_cast<uintptr_t>(hm));
    char path[MAX_PATH];
    if (GetModuleFileNameA(h, path, MAX_PATH) == 0) return nullptr;   // unloaded / dead
    if (!GetProcAddress(h, "ReFix_ModuleMarker")) return nullptr;      // not a ReFix module
    return h;
}

// Same file/format as ReFixLog (exe dir ReFix.log); standalone so the secondary never touches config.
void DedupeLog(const char* fmt, ...) {
    char msg[2048];
    va_list args;
    va_start(args, fmt);
    _vsnprintf_s(msg, sizeof(msg), _TRUNCATE, fmt, args);
    va_end(args);
    char exePath[MAX_PATH];
    if (GetModuleFileNameA(nullptr, exePath, MAX_PATH) == 0) return;
    std::string logPath(exePath);
    size_t pos = logPath.find_last_of("\\/");
    if (pos == std::string::npos) return;
    logPath = logPath.substr(0, pos + 1) + "ReFix.log";
    FILE* f = nullptr;
    fopen_s(&f, logPath.c_str(), "a");
    if (!f) return;
    SYSTEMTIME st;
    GetLocalTime(&st);
    fprintf(f, "[%04d-%02d-%02d %02d:%02d:%02d.%03d] [steam_api64] %s\n",
            st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds, msg);
    fclose(f);
}

bool IsExecutableRva(const IMAGE_NT_HEADERS* nt, DWORD rva) {
    const IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++sec) {
        DWORD size = sec->Misc.VirtualSize > sec->SizeOfRawData ? sec->Misc.VirtualSize : sec->SizeOfRawData;
        if (rva >= sec->VirtualAddress && rva < sec->VirtualAddress + size)
            return (sec->Characteristics & IMAGE_SCN_MEM_EXECUTE) != 0;
    }
    return false;
}

// Allocates executable stub memory within +2GB of the secondary module so 32-bit EAT RVAs reach it without MinHook/SuspendThread in DllMain.
void* AllocStubBlock(uintptr_t minAddr, uintptr_t maxAddr, size_t size) {
    SYSTEM_INFO si{};
    GetSystemInfo(&si);
    const uintptr_t gran = si.dwAllocationGranularity ? si.dwAllocationGranularity : 0x10000;
    uintptr_t cur = (minAddr + gran - 1) & ~(gran - 1);
    MEMORY_BASIC_INFORMATION mbi{};
    while (cur < maxAddr && VirtualQuery(reinterpret_cast<LPCVOID>(cur), &mbi, sizeof(mbi)) == sizeof(mbi)) {
        uintptr_t regBase = reinterpret_cast<uintptr_t>(mbi.BaseAddress);
        uintptr_t regEnd = regBase + mbi.RegionSize;
        if (mbi.State == MEM_FREE) {
            uintptr_t cand = (regBase + gran - 1) & ~(gran - 1);
            if (cand < cur) cand = cur;
            if (cand >= regBase && cand + size <= regEnd && cand + size <= maxAddr) {
                void* p = VirtualAlloc(reinterpret_cast<LPVOID>(cand), size, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
                if (p) return p;
            }
        }
        if (regEnd <= cur) break;
        cur = (regEnd + gran - 1) & ~(gran - 1);
    }
#ifndef _WIN64
    return VirtualAlloc(nullptr, size, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
#else
    return nullptr;
#endif
}

// Redirects the secondary module's EAT entries via near jump stubs so zero threads are suspended under the loader lock.
void RedirectExports(HMODULE self, HMODULE primary, int& redirected, int& unhookable) {
    auto base = reinterpret_cast<BYTE*>(self);
    auto dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
    auto nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    const IMAGE_DATA_DIRECTORY& dd = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    if (dd.VirtualAddress == 0 || dd.Size == 0) return;
    auto exp = reinterpret_cast<IMAGE_EXPORT_DIRECTORY*>(base + dd.VirtualAddress);
    if (exp->NumberOfNames == 0 || exp->NumberOfFunctions == 0) return;

    auto names = reinterpret_cast<DWORD*>(base + exp->AddressOfNames);
    auto ords = reinterpret_cast<WORD*>(base + exp->AddressOfNameOrdinals);
    auto funcs = reinterpret_cast<DWORD*>(base + exp->AddressOfFunctions);

    const size_t kStubStride = 16;
    const size_t neededSize = static_cast<size_t>(exp->NumberOfNames) * kStubStride;
    uintptr_t minAddr = reinterpret_cast<uintptr_t>(base) + nt->OptionalHeader.SizeOfImage;
#ifdef _WIN64
    uintptr_t maxAddr = reinterpret_cast<uintptr_t>(base) + 0x7FFF0000ULL;
#else
    uintptr_t maxAddr = 0xFFFFFFFFUL;
#endif
    g_stubBlock = AllocStubBlock(minAddr, maxAddr, neededSize);
    if (!g_stubBlock) {
        unhookable = static_cast<int>(exp->NumberOfNames);
        return;
    }
    g_stubBlockSize = neededSize;

    DWORD oldEatProt = 0;
    if (!VirtualProtect(funcs, exp->NumberOfFunctions * sizeof(DWORD), PAGE_READWRITE, &oldEatProt)) {
        VirtualFree(g_stubBlock, 0, MEM_RELEASE);
        g_stubBlock = nullptr;
        g_stubBlockSize = 0;
        unhookable = static_cast<int>(exp->NumberOfNames);
        return;
    }

    auto stubCursor = reinterpret_cast<BYTE*>(g_stubBlock);
    std::vector<bool> patchedOrd(exp->NumberOfFunctions, false);

    for (DWORD i = 0; i < exp->NumberOfNames; ++i) {
        const char* name = reinterpret_cast<const char*>(base + names[i]);
        if (strcmp(name, "ReFix_ModuleMarker") == 0) continue;
        WORD ord = ords[i];
        if (ord >= exp->NumberOfFunctions) { ++unhookable; continue; }
        if (patchedOrd[ord]) { ++redirected; continue; }
        DWORD rva = funcs[ord];
        if (rva >= dd.VirtualAddress && rva < dd.VirtualAddress + dd.Size) continue;  // forwarded

        FARPROC theirs = GetProcAddress(primary, name);
        void* ours = base + rva;
        if (!theirs || reinterpret_cast<void*>(theirs) == ours) continue;

        if (!IsExecutableRva(nt, rva)) {
            // Data export (e.g. g_pSteamClientGameServer): only redirectable via EAT if primary sits in +2GB RVA range.
            uintptr_t targetAddr = reinterpret_cast<uintptr_t>(theirs);
            uintptr_t selfAddr = reinterpret_cast<uintptr_t>(base);
#ifdef _WIN64
            if (targetAddr >= selfAddr && (targetAddr - selfAddr) <= 0x7FFFFFFFULL) {
                funcs[ord] = static_cast<DWORD>(targetAddr - selfAddr);
                patchedOrd[ord] = true;
                ++redirected;
            }
#else
            funcs[ord] = static_cast<DWORD>(targetAddr - selfAddr);
            patchedOrd[ord] = true;
            ++redirected;
#endif
            continue;
        }

#ifdef _WIN64
        // ff 25 00 00 00 00 <8-byte target>: indirect absolute jump with zero register clobber
        stubCursor[0] = 0xFF;
        stubCursor[1] = 0x25;
        stubCursor[2] = 0x00;
        stubCursor[3] = 0x00;
        stubCursor[4] = 0x00;
        stubCursor[5] = 0x00;
        uint64_t target64 = reinterpret_cast<uintptr_t>(theirs);
        memcpy(stubCursor + 6, &target64, sizeof(target64));
#else
        // b8 <imm32> ff e0: mov eax, target; jmp eax
        stubCursor[0] = 0xB8;
        uint32_t target32 = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(theirs));
        memcpy(stubCursor + 1, &target32, sizeof(target32));
        stubCursor[5] = 0xFF;
        stubCursor[6] = 0xE0;
#endif
        funcs[ord] = static_cast<DWORD>(reinterpret_cast<uintptr_t>(stubCursor) - reinterpret_cast<uintptr_t>(base));
        patchedOrd[ord] = true;
        stubCursor += kStubStride;
        ++redirected;
    }

    DWORD dummy = 0;
    VirtualProtect(funcs, exp->NumberOfFunctions * sizeof(DWORD), oldEatProt, &dummy);
    VirtualProtect(g_stubBlock, g_stubBlockSize, PAGE_EXECUTE_READ, &dummy);
    FlushInstructionCache(GetCurrentProcess(), g_stubBlock, g_stubBlockSize);
}

}  // namespace

extern "C" __declspec(dllexport) int ReFix_ModuleMarker() { return 1; }

bool ReFix_ModuleDedupeAttach(HMODULE self) {
    HMODULE primary = ReadValidPrimary();
    if (primary && primary != self) {
        g_isSecondary = true;
        int redirected = 0, unhookable = 0;
        RedirectExports(self, primary, redirected, unhookable);
        char selfPath[MAX_PATH] = {}, primPath[MAX_PATH] = {};
        GetModuleFileNameA(self, selfPath, MAX_PATH);
        GetModuleFileNameA(primary, primPath, MAX_PATH);
        DedupeLog("[ModuleDedupe] Secondary ReFix copy %s redirected %d exports to primary %s (%d unhookable)",
                  selfPath, redirected, primPath, unhookable);
        return true;
    }
    // First ReFix module in this process: become primary.
    char name[64];
    sprintf_s(name, "Local\\ReFix_PrimaryModule_%lu", GetCurrentProcessId());
    g_primaryMutex = CreateMutexA(nullptr, FALSE, name);  // not inheritable; dies with this process
    char val[96];
    sprintf_s(val, "%lu:%llx", GetCurrentProcessId(), static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(self)));
    SetEnvironmentVariableA(kEnvName, val);
    g_isPrimary = true;
    return false;
}

bool ReFix_ModuleDedupeDetach(HMODULE self, bool processTerminating) {
    if (g_isSecondary) {
        if (!processTerminating && g_stubBlock) {
            VirtualFree(g_stubBlock, 0, MEM_RELEASE);
            g_stubBlock = nullptr;
            g_stubBlockSize = 0;
        }
        return true;
    }
    if (g_isPrimary) {
        HMODULE cur = ReadValidPrimary();
        if (cur == self) SetEnvironmentVariableA(kEnvName, nullptr);
        if (g_primaryMutex) { CloseHandle(g_primaryMutex); g_primaryMutex = nullptr; }
        g_isPrimary = false;
    }
    return false;
}
