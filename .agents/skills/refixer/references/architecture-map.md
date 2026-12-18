# ReFix Architecture Map and System Boundaries

Use this map before searching raw files or designing a new subsystem. Always pair it with `graphify` to verify live dependencies and blast radius.

---

## 1. Repository Subsystem Map

| Path | Responsibility | Notes / Key Files |
|---|---|---|
| `src/steam_proxy.cpp`, `src/steam_api64.def`, `src/steam_api_x86.def`, `src/steam_fwd*.asm` | Main Steamworks proxy DLL (`steam_api64.dll` / `steam_api.dll`) | Exports generated via `tools/generate_steam_x86_fwd.py`, `tools/audit_steam_exports.py`. |
| `src/proxy32/` | 32-bit Steamworks forwarding helpers | Used by `build_x86_lan.bat`. |
| `src/winmm_proxy.*`, `src/winhttp_proxy.*` | Non-Steam bootstrapper proxies (`AutoLoadSteamApi`, MS Store watchdog) | Delay-load safe; never block `DllMain`. |
| `src/generated/` | Generated Steamworks interface adapters and flat C dispatch | Regenerate using `tools/gen_steam_flat_dispatch.py` and `tools/gen_steam_iface_adapters.py`; do not hand-patch. |
| `src/steam_p2p_hook.cpp`, `src/steam_sockets_flat.cpp`, `src/steam_network_compat.cpp` | Winsock/P2P/SDR hooks and SteamNetworkingSockets compatibility | Controlled by `[P2P] EnableWinsockHooks`, `EnableSteamSDR`. |
| `src/lan_core/` | Core LAN transport, discovery, firewall, wire format | `refix_lan_core.*`, `refix_lan_transport.*`, `refix_lan_firewall.*`, `refix_lan_wire.h`. |
| `src/network/` | UNAE network mode arbitration, fault injector, message tracker | `network_mode.*`, `fault_injector.*`, `message_tracker.*`. |
| `src/steam_link/` | Out-of-process Spacewar (480) helper (`refix_steamhost64.exe`) and IPC | Keeps Steam client session isolated from game process; handles breakaway/cleanup. |
| `src/refix_online/` | Online backend client, wire protocol, and state | `refix_backend_client.*`, `refix_backend_protocol.*`, `refix_backend_state.*`, `refix_wire.*`. |
| `src/eossdk/` | ReFix EOS v3 monolithic emulator (`EOSSDK-Win64-Shipping.dll` / `RedboneEOS.dll`) | `core/`, `net/`, `api/` (`eos_api_platform`, `connect`, `user`, `lobby`, `sessions`, `p2p`, `storage`, `anticheat`, `ecom`, `passthrough`). |
| `src/eos/`, `src/eos_core/` | Shared EOS helpers, callbacks, lobby/room manager | Reuse before adding EOS state. |
| `src/photon/` | Photon Realtime, PUN 2, Fusion, Quantum 2.x, ENet, Proto18, DNS, P2P emulator | `pn_proto18.*`, `pn_enet.*`, `pn_server.*`, `pn_fusion.*`, `pn_quantum.*`, `pn_shared.*`, `pn_p2p.*`, `pn_lan_backend.*`, `pn_dns.*`, `pn_crypto.*`. |
| `src/fusion_shared/` | C# Photon Fusion Shared-mode server helper | `SharedServer.cs`, `Bridge.cs`, `PluginPatches.cs`. Reference assemblies are gitignored. |
| `src/refix_il2cpp*`, `src/refix_mono*` | Generic Unity IL2CPP & Mono runtime bridges, scene hooks, log forwarding | Configured via `[P2P] EnableIL2CPPBridge`, `OfflineModeType`, `ForwardGameLog`. |
| `src/unreal_detect.*`, `src/unreal_steam_emu.*` | Unreal Engine detection and Steam subsystem emulation | Extend generically for UE4/UE5 networking quirks. |
| `src/engine/` | Engine-level host adapters exposed to mods | `source/source_engine.*`, `panorama/panorama_adapter.*`. |
| `src/gc/` | Generic Valve Game Coordinator routing, SOCache, LAN relay, rooms | `gc_core.*`, `gc_relay.*`, `lan_rooms.*`. |
| `src/econ/` | Generic item schema and inventory persistence | `econ_schema.*`, `inventory_store.*`. |
| `src/entitlements/` | DLC/entitlements store and Microsoft Store XStore hooks | `entitlements_store.*`, `xstore_hook.*`. |
| `src/identity/`, `src/providers/` | Identity providers and provider factory/interfaces | `online_identity_provider.*`, `provider_factory.*`, `provider_interfaces.h`. |
| `src/overlay/` | Dear ImGui 1.91.x overlay, profiles, save isolation, cloud sync, achievements, i18n, WebView2, gamepad, audio, NVIDIA/Steam overlay blocks | See `overlay_app.*`, `overlay_host.*`, `overlay_ui_*.cpp`, `overlay_i18n.*`, `overlay_theme.*`, `overlay_sound.*`, `profile_store.*`, `profile_sync.*`, `save_swap.*`, `achievements.*`. |
| `src/overlay/game_actions/` | Overlay C ABI host for mod panels and builtin game modules | `overlay_actions.*`, `mod_panels.*`, `builtin_modules.*`. |
| `src/mods/` | `.rfmod` loader, manifest validation, Ed25519 signing, trust store, scheduler, wasm3 sandbox, native host, patch engine, game scope | `mod_host.*`, `mod_manifest.*`, `mod_package.*`, `mod_signature.*`, `sandbox_wasm.*`, `native_host.*`, `game_scope.*`. |
| `src/refix_services.cpp`, `src/include/refix_services.h` | Versioned `IRefixServices` host ABI passed to native mods | Extend carefully with backwards compatibility (`version`). |
| `src/refix_wine.h` | Wine/Proton runtime detection | `ReFixIsWine()`, `ReFixHasProtonSteamEnv()`. |
| `src/refix_crash_log.*`, `src/refix_multi_instance.*`, `src/refix_module_dedupe.*`, `src/refix_portable_com.*` | Crash logging, multi-instance slot isolation, duplicate DLL dedupe, COM portability | Shared runtime infrastructure. |
| `sdk/` | Public Mod SDK headers, C++/Rust bindings, and examples | `include/refix_mod_api.h`, `include/refix_overlay_api.h`, `examples/`. |
| `tools/` | `refixmod` CLI, export generators/verifiers, UI test runner, release packer | `tools/refixmod/main.cpp`, `verify_pe_exports.py`, `audit_steam_exports.py`, `compile_render_ui_test.bat`. |
| `refix_mods/` | Shipped `.rfmod` packages and `catalog.tsv` | AutoDeploy reads `catalog.tsv` and verifies SHA-256. |
| `AutoDeploy.bat`, `AutoDeploy.sh`, `Uninstall_ReFix.*`, `DLC_Unlocker.bat` | Windows/Linux installers, uninstaller, standalone DLC unlocker | Keep Windows and Linux installer/uninstaller behavior in parity. |

### Legacy Debt (Do NOT Copy as a Pattern)
These files exist for historical reasons prior to the generic Mod SDK architecture. Do not imitate their game-specific coupling inside ReFix core:
- `src/csgo_schema.*`, `src/csgo_operation_patch.*`, `src/csgo_item_defs.h`
- `src/overlay/csgo/`
- `src/refix_pa_*`

New game-specific code belongs in `refix_mods/` via a `.rfmod` package, with reusable primitives added generically to ReFix core.

---

## 2. "Where Does This Change Belong?" Routing Table

| Need | Put It Here | Do NOT Put It Here |
|---|---|---|
| Steam API / callback / lobby / P2P bug | `src/steam_proxy.cpp`, `src/steam_p2p_hook.cpp`, `src/generated/` (via generator) | Game-specific `if (appId)` branch |
| EOS auth / lobby / P2P / Ecom bug | `src/eossdk/api/`, `src/eossdk/net/`, `src/eos_core/` | `steam_proxy.cpp` |
| Photon Realtime / Fusion / Quantum / Voice | `src/photon/` or `src/fusion_shared/` | Inline inside `steam_proxy.cpp` |
| Generic Unity IL2CPP / Mono hook or scene bridge | `src/refix_il2cpp*`, `src/refix_mono*` | Game-specific backend file |
| Generic Unreal networking quirk | `src/unreal_detect.*`, `src/unreal_steam_emu.*` | Hardcoded exe check in `steam_proxy.cpp` |
| MS Store / GDK / XStore licensing or DLC | `src/entitlements/xstore_hook.*`, `src/winhttp_proxy.cpp` | Game-specific bypass |
| Profile isolation, saves, cloud sync, achievements | `src/overlay/profile_store.*`, `save_swap.*`, `profile_sync.*`, `achievements.*` | Mod-local ad-hoc save folder |
| Overlay look/theme or sound packs | `src/overlay/styles/` / `overlay_sound*` (note: check branch `feat/overlay-appearance` if not yet merged into `main`) | Modifying `imgui/` internals |
| Game-only GC messages, item tables, UI panel, byte patch | Dedicated `.rfmod` + `refix_mods/catalog.tsv` | ReFix core `src/` |
| Shared helper needed by multiple mods | `src/include/refix_services.h` + `src/refix_services.cpp` | Copy-pasted inside two mods |

---

## 3. Build, Export Audit, and Deploy Commands

Run from repository root on Windows (MSVC x64/x86 Build Tools):

```bat
build.bat                :: Builds ReFix LAN x64 (winmm, winhttp, EOSSDK, RedboneEOS, steam_api64, refix_steamhost64), calls build_x86_lan.bat, builds bin\refixmod.exe
build_x86_lan.bat        :: Builds 32-bit ReFix LAN (bin\lan\x86\steam_api.dll)
build_online.bat         :: Builds ReFix Online Legacy (bin\online)
build_csgo_mod.bat       :: Example native 32-bit .rfmod build (src/games/csgo/*.cpp)
```

Verification scripts:
```bat
python tools/verify_pe_exports.py
python tools/audit_steam_exports.py
tools\compile_render_ui_test.bat
```

Deployment scripts (test both Windows and Linux parity when modifying install/uninstall logic):
- Windows: `AutoDeploy.bat`, `Uninstall_ReFix.bat`, `DLC_Unlocker.bat`
- Linux (Wine/Proton): `bash AutoDeploy.sh`, `bash Uninstall_ReFix.sh`

Keep build flags aligned across modes:
- `#ifdef REFIX_LAN_EDITION` (LAN Offline and Mixed)
- `#ifdef REFIX_STEAM_LINK` (Mixed Steam P2P helper)
- `Online Legacy` (`build_online.bat`, Steam overlay only, no ReFix overlay or mod loader)

---

## 4. Windows (x64 / x86) vs. Linux (Wine / Proton) Rules

1. **Always check architecture width:** Never assume 64-bit pointers, calling conventions (`__cdecl` / `__thiscall` / `__stdcall` on x86), or struct packing. Update both `x64` and `x86` paths when touching shared headers or forwarding tables.
2. **Detect Wine/Proton safely:** Include `src/refix_wine.h` and use `ReFixIsWine()` and `ReFixHasProtonSteamEnv()` instead of ad-hoc registry hacks.
3. **Overlay presentation fallback:** DirectComposition and DXGI swapchain interactions can behave differently under Wine/DXVK or when third-party hooks patch DXGI. Keep layered-window fallback paths intact.
4. **Job Objects and helper processes:** `CREATE_BREAKAWAY_FROM_JOB` and UI Automation dialogs (`IUIAutomation`) can fail or differ under Wine/MSIX. Always keep safe fallbacks and avoid deadlocks on process exit.
5. **Filesystem case sensitivity:** Linux filesystems underneath Proton are case-sensitive. Match exact casing in `#include`, `catalog.tsv`, `refixmod.json`, DLL names, and `WINEDLLOVERRIDES`.
6. **Static addresses:** If a `.rfmod` or adapter uses a static address or signature, separate Windows vs. Linux/Wine expectations and verify image base, PE timestamp/version, and expected original bytes before patching.

---

## 5. Graphify Context Optimization Playbook

`graphify-out/` is already in `.gitignore`. Use it as the project's persistent mental map to cut token spend and expose hidden cross-module dependencies:

1. **Check first:** If `graphify-out/graph.json` exists, run `graphify query "<question>"` (or `path` / `explain`) before opening directories or grepping blindly.
2. **Build once if absent:** Run `/graphify .` (code-only AST extraction needs no API key and runs fast).
3. **Query blast radius before editing shared code:**
   - `graphify path "steam_p2p_hook" "overlay_host"`
   - `graphify query "who reads ReFix.ini [P2P] keys?" --budget 1500`
4. **Update incrementally after structural changes:** Run `/graphify . --update` before completing Phase 5 so future sessions inherit an accurate graph.
5. **Never commit `graphify-out/`** to git.
