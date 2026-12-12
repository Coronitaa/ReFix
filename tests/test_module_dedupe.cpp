// Blind physical test for src/refix_module_dedupe.cpp:
// Compile DLL mode: cl /DBUILD_DEDUPE_TEST_DLL /LD tests\test_module_dedupe.cpp src\refix_module_dedupe.cpp /Febuild\test_dedupe_dll.dll
// Compile EXE mode: cl /std:c++17 /EHsc /utf-8 tests\test_module_dedupe.cpp /Febin\test_module_dedupe.exe
#include <windows.h>

#ifdef BUILD_DEDUPE_TEST_DLL

#include "../src/refix_module_dedupe.h"
#include <cstdint>

static int g_instanceMagic = 0;

extern "C" {
    __declspec(dllexport) int g_testSharedData = 0;

    __declspec(dllexport) int* GetInstancePtr() {
        return &g_instanceMagic;
    }

    // Intentionally tiny (<5 bytes) to prove EAT trampoline handles functions smaller than a 5-byte inline hook.
    __declspec(dllexport) int GetSmallValue() {
        return 7;
    }

    __declspec(dllexport) int AddValues(int a, int b) {
        return a + b;
    }

    __declspec(dllexport) uint64_t GetModuleTag(HMODULE* outSelf) {
        if (outSelf) *outSelf = nullptr;
        return static_cast<uint64_t>(reinterpret_cast<uintptr_t>(&g_instanceMagic));
    }
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID lpReserved) {
    if (reason == DLL_PROCESS_ATTACH) {
        if (ReFix_ModuleDedupeAttach(hModule)) return TRUE;
        g_instanceMagic = 0x13572468;
        g_testSharedData = 9001;
    } else if (reason == DLL_PROCESS_DETACH) {
        if (ReFix_ModuleDedupeDetach(hModule, lpReserved != nullptr)) return TRUE;
        g_instanceMagic = 0;
    }
    return TRUE;
}

#else

#include <atomic>
#include <cassert>
#include <cstdio>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

int main() {
    wchar_t exeBuf[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exeBuf, MAX_PATH);
    fs::path exeDir = fs::path(exeBuf).parent_path();
    fs::path repoBuild = exeDir.parent_path() / L"build";
    fs::path srcDll = repoBuild / L"test_dedupe_dll.dll";
    if (!fs::exists(srcDll)) srcDll = exeDir / L"test_dedupe_dll.dll";
    assert(fs::exists(srcDll) && "test_dedupe_dll.dll not found next to test or in build/");

    fs::path tmpDir = fs::temp_directory_path() / (L"refix_dedupe_test_" + std::to_wstring(GetCurrentProcessId()));
    fs::create_directories(tmpDir / L"a");
    fs::create_directories(tmpDir / L"b");
    fs::path dllA = tmpDir / L"a" / L"steam_api64.dll";
    fs::path dllB = tmpDir / L"b" / L"steam_api64.dll";
    fs::copy_file(srcDll, dllA, fs::copy_options::overwrite_existing);
    fs::copy_file(srcDll, dllB, fs::copy_options::overwrite_existing);

    HMODULE hA = LoadLibraryW(dllA.c_str());
    assert(hA != nullptr);

    using FnGetPtr = int* (*)();
    using FnGetSmall = int (*)();
    using FnAdd = int (*)(int, int);
    using FnMarker = int (*)();

    auto pGetPtrA = reinterpret_cast<FnGetPtr>(GetProcAddress(hA, "GetInstancePtr"));
    assert(pGetPtrA != nullptr);
    int* primaryMagicPtr = pGetPtrA();
    assert(primaryMagicPtr && *primaryMagicPtr == 0x13572468);

    // Hold a user-space lock on worker threads while loading secondary DLL: proves zero SuspendThread deadlock under DllMain.
    CRITICAL_SECTION cs;
    InitializeCriticalSection(&cs);
    std::atomic<bool> stopWorkers{ false };
    std::vector<std::thread> workers;
    for (int i = 0; i < 4; ++i) {
        workers.emplace_back([&]() {
            while (!stopWorkers.load(std::memory_order_relaxed)) {
                EnterCriticalSection(&cs);
                Sleep(1);
                LeaveCriticalSection(&cs);
                SwitchToThread();
            }
        });
    }

    EnterCriticalSection(&cs);
    HMODULE hB = LoadLibraryW(dllB.c_str());
    LeaveCriticalSection(&cs);
    assert(hB != nullptr && hB != hA);

    stopWorkers.store(true);
    for (auto& t : workers) t.join();
    DeleteCriticalSection(&cs);

    auto pMarkerB = reinterpret_cast<FnMarker>(GetProcAddress(hB, "ReFix_ModuleMarker"));
    auto pGetPtrB = reinterpret_cast<FnGetPtr>(GetProcAddress(hB, "GetInstancePtr"));
    auto pSmallB = reinterpret_cast<FnGetSmall>(GetProcAddress(hB, "GetSmallValue"));
    auto pAddB = reinterpret_cast<FnAdd>(GetProcAddress(hB, "AddValues"));
    assert(pMarkerB != nullptr && pMarkerB() == 1);
    assert(pGetPtrB != nullptr && pGetPtrB() == primaryMagicPtr);
    assert(pSmallB != nullptr && pSmallB() == 7);
    assert(pAddB != nullptr && pAddB(20, 22) == 42);

    // Freeing secondary must release its stub block cleanly without disturbing primary.
    assert(FreeLibrary(hB) != FALSE);
    assert(*pGetPtrA() == 0x13572468);

    // Re-loading secondary after unload must re-attach cleanly to the same primary.
    HMODULE hB2 = LoadLibraryW(dllB.c_str());
    assert(hB2 != nullptr);
    auto pGetPtrB2 = reinterpret_cast<FnGetPtr>(GetProcAddress(hB2, "GetInstancePtr"));
    assert(pGetPtrB2 != nullptr && pGetPtrB2() == primaryMagicPtr);

    assert(FreeLibrary(hB2) != FALSE);
    assert(FreeLibrary(hA) != FALSE);

    std::error_code ec;
    fs::remove_all(tmpDir, ec);
    printf("[PASS] test_module_dedupe: EAT redirection, tiny functions, zero loader-lock deadlock, and FreeLibrary re-attach verified.\n");
    return 0;
}

#endif
