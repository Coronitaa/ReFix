# ReFix v2.6.6

## What's New Since v2.6.5

ReFix v2.6.6 makes cross-store online play through the emulated Epic Online Services work end to end, fixes Microsoft Store / GDK games hanging on exit or refusing to launch again, and fixes a startup crash and a Steam link drop on some PCs.

---

### Cross-Store Multiplayer (EOS)
* **Hosting and joining:** `EOS_Auth_GetLoginStatus(NULL)` no longer reports a logged-in user, so titles run their login before creating a lobby instead of failing with an empty user id.
* **P2P handshake:** `EOS_P2P_AcceptConnection` now asks the other peer for a connection, as the real SDK does, and the host learns the joiner's address from the first packet. Requests that arrive before the game starts listening are delivered when it does.

### Profiles and Startup
* **Profile picker holds the game:** with a second instance, the game now waits until a profile is picked instead of loading on without one.
* **Unreal startup crash:** ReFix no longer leaves COM initialised on the game's main thread, which made some games close right after launch.

### Microsoft Store Exit and Relaunch
* The GDK runtime is closed before the process ends, so the game no longer hangs on exit and the next launch is not refused.
* The launch watchdog no longer ends the new game's Steam helper.

### Steam Online Services
* The link stays up on PCs whose Steam client reports no active user in the registry while signed in (it dropped a few seconds after connecting).

### Performance
* Lighter logging with a size cap, a capped idle server callback queue, fewer background threads and a slower overlay fallback loop.

---

## Key Changes

### Process Isolation & Anti-Recursion Guards
* **Proxy Exclusion (`winhttp.dll` / `winmm.dll`)**: Added `IsHelperOrToolProcess` filtering for `refix_steamhost*`, `refixfusionshared.exe`, `refixmod.exe`, `gamelaunchhelper.exe`, `eosbootstrapper.exe`, and crash handlers, plus `REFIX_HELPER_PROCESS=1` / `REFIX_NO_BOOTSTRAP=1` environment checks so helper processes act strictly as passthroughs without loading `steam_api64.dll`.
* **Emulator Guard (`steam_api64.dll` / `steam_api.dll`)**: Added early exit guards in `DllMain`, `ReFixInitializePre`, `SteamAPI_Init`, and `SteamAPI_InitSafe` when running inside a helper or tool process.
* **Host Environment & Overlay (`steam_link.cpp` / `steam_host.cpp` / `overlay_app.cpp`)**: Injected `REFIX_HELPER_PROCESS=1`, `REFIX_NO_BOOTSTRAP=1`, and `REFIX_NO_OVERLAY=1` into helper environments and stopped triggering redundant license probes when Steam is signed out (`newSteamId == 0`).

### Clean Process Exit (Task Manager & `0x800705b4` Watchdog)
* **Exit Deadlock Fix (`refix_lan_transport.cpp` / `steam_proxy.cpp`)**: Replaced blocking `Stop()` / `.join()` calls inside `LanTransport::~LanTransport()` with non-blocking `detach()` and socket closure to prevent Windows OS loader-lock deadlocks during `ExitProcess`. Moved `ForceTerminateHelpersOnExit()` to run first in `DLL_PROCESS_DETACH`.
* **WinGDK / Microsoft Store `0x800705b4` Watchdog (`winhttp_proxy.cpp`)**: Extended `MsStoreLaunchWatchdogThread` to launch from WinGDK / Microsoft Store game processes (in addition to `gamelaunchhelper.exe`), scanning `GamingServicesUI.exe`, `ApplicationFrameHost.exe`, `XboxPcApp.exe`, `XboxPcAppFT.exe`, and `XboxAppServices.exe` to automatically dismiss or terminate lingering "already running" error dialogs.

### Microsoft Store DLC Entitlements (`xstore_hook.cpp`)
* Added `XGameRuntime.dll` alongside `XGamingRuntimeThunks.dll` and `XGamingRuntime.dll` for `XStore*` API hooking, and added diagnostic logging when `xgameruntime.dll` is loaded with static GDK thunks.
