# Debugging, Reverse Engineering, and Testing Playbook

Use this playbook across **Phase 1 (Discovery & Root Cause)** and **Phase 4 (Two-Tier Verification)** to minimize slow full-game launches and token waste while catching real bugs.

---

## 1. Reverse Engineering and Analysis Tools

### A. REA (`morluto/rea` / `reverse-engineer-anything`)
Use REA whenever behavior depends on a shipped game binary, DLL, metadata file, network capture, or runtime trace. Always start **summary-first** and cite returned **Evidence IDs** in your plan and PR.

| Game / Target Type | First REA Tool(s) | What to Extract |
|---|---|---|
| Unknown Windows binary / store wrapper | `inspect_pe_imports`, `inspect_native_exports`, `inspect_pe_resources`, `inspect_pe_load_config` | Architecture (`x86`/`x64`), linked Steam/EOS/XStore DLLs, TLS callbacks, anti-cheat/packer markers |
| Unity IL2CPP (`global-metadata.dat` + `GameAssembly.dll`) | `inspect_il2cpp_metadata` (compact counts, then view filtered types/methods) | Auth, lobby, Photon/EOS/Steam wrappers, save paths, room codes, region selection |
| Unity Mono / .NET (`Assembly-CSharp.dll`, Photon DLLs) | `inspect_managed_artifact`, `inspect_managed_members` | Exact class/method signatures, network opcodes, serialization schema, license checks |
| Native C++ / Unreal / Source (`client.dll`, `server.dll`, `*-Shipping.exe`) | `open_binary`, `search_strings`, `analyze_function`, `trace_native_values` | Steam/EOS/GC/Winsock call sequences, embedded protobuf descriptors, error triggers |
| Packet / HTTP / WebSocket captures | `inspect_pcap_capture`, `inspect_packet_capture`, `inspect_web_network_capture` | Endpoints, Photon/EOS/custom auth flows, ports, TLS/HTTP timeouts, packet framing |
| Crash dumps / recorded cores | `inspect_recorded_crash` | Faulting module/thread/register state and stack context |
| Runtime calls (when static leaves gaps) | `capture_process_scenario`, `instrument_with_frida`, `observe_native_calls` | Live API call order, exact return codes, stall/deadlock location |

Close native REA sessions with `close_binary` when done. Separate **observations**, **inferences**, and **unknowns** explicitly.

### B. Replica (`Jakeschincariol/replica-skill`)
- **`replica-recon`:** Map the game's screen/state flow (Boot -> Auth -> Main Menu -> Lobby Create/Join -> Solo/MP Match -> Voice -> Exit -> Restart) and infer expected backend/network states.
- **`replica-diff`:** Compare overlay layout parity, style contrast, or UI regressions across resolutions and themes.
- **`replica-test`:** Turn mapped flows into structured happy-path and edge-case test matrices and fixed-format bug reports (severity, exact repro steps, logs, screenshots).

### C. ReFix Diagnostic Settings (`ReFix.ini`)
Before reproducing any bug or running Tier-2 tests, turn on logging in the target game's `ReFix.ini`:

```ini
[Debug]
EnableLog = true
GCTrace = 1

[Network]
VerboseArbitrationLog = true

[P2P]
ForwardGameLog = true   ; only when troubleshooting IL2CPP/Unity engine logs
```

On Linux (Wine/Proton), add `WINEDEBUG=+loaddll` temporarily when verifying proxy DLL override loading (`WINEDLLOVERRIDES="winmm=n,b"` or `version=n,b`).

Save tokens by summarizing logs first instead of pasting full files:
```bat
python .agents/skills/refixer/scripts/refix_preflight.py --log path\to\ReFix.log
```
Key log tags to inspect: `[ModHost]`, `[OverlayMods]`, `[UNAE]`, `[Photon]`, `[EOS]`, `[SteamLink]`, `[SaveSwap]`, `[XStore]`.

---

## 2. Tier 1: Fast Emulation and Memory Tests (Mandatory, Low-Token)

Do **not** launch the full game on every edit. Build a fast, deterministic Tier-1 harness that emulates the exact API or packet flow discovered with REA:

1. **Protocol / API Flow Emulation Harness:**
   - Feed REA-captured sequences into ReFix's proxy/backend/photon/EOS/GC functions directly (for example: create room -> join second peer -> send state/voice packet -> disconnect -> late-join -> exit).
   - Cover edge cases: malformed packets, truncated buffers, duplicate callbacks, out-of-order opcodes, missing `RealAppId`, offline/blocked egress, and rapid restart.
   - Use `src/network/fault_injector.*` to test packet loss, latency, and reconnect stability.
2. **Memory, Leak, and Handle Safety Checks:**
   - Compile test harness with MSVC AddressSanitizer (`/fsanitize=address /Zi`) when supported, or CRT debug heap leak reporting (`_CrtSetDbgFlag(_CRTDBG_ALLOC_MEM_DF | _CRTDBG_LEAK_CHECK_DF)`).
   - Run a **soak loop** (for example 500+ create/join/leave/packet cycles or frame renders) and assert:
     - Private Bytes / Working Set stay flat after warmup.
     - Windows handle count and thread count do not drift upward.
     - Clean teardown on `DLL_PROCESS_DETACH` with zero deadlocks or lingering helper processes.
3. **Build, Export, and Preflight Gates:**
   - Build every affected target (`build.bat`, `build_x86_lan.bat`, `build_online.bat`, `build_csgo_mod.bat`).
   - Run `python tools/verify_pe_exports.py` and `python tools/audit_steam_exports.py` if exports/proxies changed.
   - For overlay UI/styles/sound packs, run `tools\compile_render_ui_test.bat` (and `tests/test_appearance.cpp`, `tests/test_sound_packs.cpp`, `tests/test_sound_play.cpp`, `tools/style_lab.cpp` when present on your branch).
   - Run `python .agents/skills/refixer/scripts/refix_preflight.py --diff`.

---

## 3. Tier 2: Physical In-Game Testing (Always Ask the User First)

After Tier 1 passes, **stop and ask the user** before launching the real game:

> *"Tier 1 automated, emulation, and memory checks are passing. Would you like to run the physical in-game tests yourself, or should I launch the game, capture screenshots, navigate each flow, inspect `ReFix.log` under `[Debug]`, and measure resource overhead for you?"*

### If the User Runs Tier 2
Provide a short tailored checklist covering the changed flows plus instructions to enable `[Debug] EnableLog = true`, capture baseline vs. ReFix Task Manager/frame metrics, and send back `ReFix.log` + screenshots.

### If the Agent Runs Tier 2
1. Confirm `[Debug] EnableLog = true` in `ReFix.ini` (and confirm `DevMode = true` only if testing an unsigned `.rfmod`, remembering to turn it off afterwards).
2. Capture **baseline metrics** (vanilla game if available, or prior ReFix build) in the same menu/in-game scene for 60 seconds: CPU %, Working Set / Private Bytes, thread count, handle count, FPS / frame pacing.
3. Launch the game with ReFix deployed. Open a second instance (multi-instance profile prompt) or connect a second peer when testing lobby join, multiplayer, voice, and profile isolation.
4. Capture **screenshots** at every milestone:
   - Boot / splash / post-launch window
   - Main menu
   - ReFix Overlay open (`Shift+Tab`) and interactive navigation
   - Lobby created & second player joined
   - Solo match loaded
   - Multiplayer match loaded with peer synced
   - Voice indicator / audio verification (if supported)
   - Profile switch & post-restart save check
5. Inspect every screenshot visually for UI glitches, clipped text, bad contrast, missing icons, black overlay, or flicker.
6. Run `python .agents/skills/refixer/scripts/refix_preflight.py --log <ReFix.log>` and review any warnings/errors.
7. Compare resource metrics against baseline. If overhead spiked, trigger a performance re-audit (see `references/quality-and-performance.md`).
8. Confirm clean exit with zero zombie game or `refix_steamhost` processes.

---

## 4. The 10 Basic Objectives Verification Matrix (+ Shutdown/Uninstall)

Every game-support or core-runtime change must record real status (`PASS`, `FAIL`, `PARTIAL`, `N/A`, or `UNTESTED` with reason) for all 10 objectives:

| # | Objective | Pass Criteria | Evidence Required |
|---|---|---|---|
| **1** | **Clean Boot / No License Error** | Game starts without crashing, hanging, or redirecting to Steam/store license error | Screenshot + `ReFix.log` startup lines |
| **2** | **Reach Main Menu** | Passes splash, auth gates, and online checks to a usable main menu | Screenshot + zero fatal log errors |
| **3** | **Overlay Open & Interactive** | Opens via `Shift+Tab` (or gamepad guide); mouse, keyboard, and controller input work cleanly with no bleed-through or flicker | Screenshot of open overlay + interaction check |
| **4** | **Create Lobby / Room** | Host creates a lobby/room without stall, timeout, or fake failure | Screenshot + lobby creation log lines |
| **5** | **Join Lobby / Room** | Another player (second instance, LAN/VPN, or Steam friend in `Mixed`) discovers and joins cleanly | Screenshot showing 2+ players + peer sync log |
| **6** | **Solo Match** | Host can start, play, and exit a solo match/session normally | Screenshot in-match + clean exit |
| **7** | **Multiplayer Match** | Host starts a match with lobby players; all players spawn, sync state, and finish/leave cleanly | Screenshot(s) from host & peer + packet log |
| **8** | **Voice Chat (if supported)** | Mic/voice activates, transmits to peer, and hears remote peer (or mark `N/A` if game has no voice) | Audio/indicator confirmation + log |
| **9** | **No Performance Regression** | CPU, RAM, handles, threads, and FPS/1% lows stay within budget vs. baseline | Baseline vs. ReFix measurement table |
| **10** | **Save Persistence & Profile Isolation** | Progress survives game restart; switching profiles keeps separate saves, stats, and achievements with zero cross-contamination or data loss | Before/after restart & profile-switch proof |
| **11** | **Clean Exit & Uninstall (when applicable)** | Process exits immediately with no orphan `refix_steamhost` processes; uninstaller restores `.refix_orig` files | Process check + uninstall log |
