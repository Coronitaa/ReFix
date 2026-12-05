#pragma once
#include <windows.h>
#include <cstdint>

namespace refix { struct IIl2CppRuntime; }

#if !defined(_WIN64)
namespace ReFixIL2CPP {
    inline void Initialize() {}
    inline void Shutdown() {}
    inline void Update() {}
    inline bool IsAvailable() { return false; }
}
#else
namespace ReFixIL2CPP {
    // Initializes the generic IL2CPP bridge and hooks if GameAssembly.dll is present
    void Initialize();

    // Cleans up IL2CPP hooks and terminates the background watcher thread
    void Shutdown();

    // Per-frame main thread update hook (called from SteamAPI_ManualDispatch_RunFrame)
    void Update();

    // Returns true if GameAssembly.dll and IL2CPP runtime are loaded and active
    bool IsAvailable();

    // Returns the generic C-ABI IL2CPP runtime interface exposed to native mods
    refix::IIl2CppRuntime& GetRuntime();
}
#endif
