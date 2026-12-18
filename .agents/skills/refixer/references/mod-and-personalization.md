# ReFix Mods (`.rfmod`) and Overlay Personalization Guide

Use this reference whenever work touches **Track C (Overlay Personalization)** or **Track D (Game / Overlay Mods)**.

---

## 1. Where Does It Go? Decision Matrix

| Requirement | Destination | Notes |
|---|---|---|
| Protocol, engine, store, or SDK behavior useful to 2+ games | **ReFix core** (`src/`) | Generic `ReFix.ini` flags, no hardcoded game IDs. |
| Game-specific logic needing native hooks, memory, `IRefixServices`, or game overlay HUD | **Native `.rfmod`** (`execution_tier: "native"`) | Requires ReFix team Ed25519 release signature to run without `DevMode = true`. Deliver full source for certification. |
| Game-specific lightweight logic needing only storage/logging/events | **Sandboxed WASM `.rfmod`** (`execution_tier: "sandboxed"`) | Runs in `wasm3` (`wasm32-unknown-unknown`, no WASI/OS/sockets). Community authors can self-sign. |
| Custom visual theme for the ReFix overlay | **Overlay Appearance Style** | Pure stateless draw hooks in `src/overlay/styles/` (see note in Section 3 on branch availability). |
| Custom UI/achievement sound pack | **Overlay Sound Pack** | Built-in synthesized C++ pack or user WAV pack under `%APPDATA%\ReFix\Sounds\<id>\`. |

---

## 2. Game and Overlay Mod Directives (`.rfmod`)

Authoritative SDK references in this repo:
- [docs/wiki/Mod-SDK.md](../../../../docs/wiki/Mod-SDK.md)
- [docs/wiki/Mod-SDK-Overlay.md](../../../../docs/wiki/Mod-SDK-Overlay.md)
- `src/include/refix_services.h` (`IRefixServices`)
- `sdk/include/refix_overlay_api.h` (`RefixOverlayHost` C ABI)
- `sdk/include/refix_mod_api.h` (`RefixHostApi` future C table)

### Mandatory Mod Rules
1. **Upstream generalization first:** If a helper, parser, hook adapter, or protocol handler can serve other games, implement it inside ReFix core (`IRefixServices` or generic adapters) and keep only the game-specific glue inside the mod.
2. **Multi-version compatibility:**
   - Do **not** bind blindly to one game build's raw RVA. Prefer byte-pattern/AOB scanning with masks, exported symbols, Unity IL2CPP metadata/name lookup, or protobuf field descriptors embedded in the game.
   - Always validate expected original bytes before patching (`patch.declarative`).
   - List every AppID the game has shipped under in `target_games` (each entry requires `app_id` or `exe_name`; when both are present, both must match).
   - If separate game builds truly require distinct packages, add one `refix_mods/catalog.tsv` row per build, newest first, gated by `match_file` and `match_text`.
3. **Least-privilege capabilities:** Declare only required values (`log`, `config`, `storage`, `events`, `overlay.panel`, `patch.declarative`, `hooks.game`, `memory.write`, `net.inspect_channel`, `net.override_channel`, `players.display_name`). Never hook system DLLs (`kernel32`, `ntdll`, `ws2_32`, etc.).
4. **Atomic disk patching & clean rollback:** If the mod modifies any game file on disk, copy the untouched original once to `<file>.refix_orig`, write to a temp file, and atomically rename. This guarantees `Uninstall_ReFix.bat` / `Uninstall_ReFix.sh` can restore the game completely.
5. **Resource limits:** Declare realistic `resource_limits` (`max_memory_mb`, `watchdog_timeout_ms`, `max_hooks`, `storage_quota_kb`). Keep `draw` callbacks fast with no blocking I/O or network calls (ReFix's crash guard disables any mod whose call faults, throws, exceeds 5 s, or unbalances ImGui stacks).
6. **ImGui context & allocator contract (native overlay mods):** Native DLLs have their own ImGui copy and CRT heap. Before calling any `ImGui::*` function, set ReFix's shared context and allocator from `RefixPanelDrawArgs` (or `IRefixServices`). Target Dear ImGui `1.91.x`. Respect caps: up to 8 panels (`REFIX_PANEL_SLOT_GRID` or `REFIX_PANEL_SLOT_HUD`) and 8 actions per mod.
7. **Lifecycle awareness:** Currently fired startup phases are `Boot`, `PreRefix`, `PostRefix`, and `EngineReady`. Do not depend on unimplemented future phase callbacks without verifying `src/mods/mod_host.cpp`.
8. **Zero key leaks:** Never commit `*.priv` Ed25519 private keys. Generate keys locally with `refixmod keygen` and share only `.pub`.

### Manifest Template (`refixmod.json`)
```json
{
  "schema_version": 1,
  "id": "author.game.mod_name",
  "name": "Readable Mod Name",
  "version": "1.0.0",
  "author": "Author Name",
  "entrypoint": "mod_entry.dll",
  "execution_tier": "native",
  "phase": "EngineReady",
  "priority": 100,
  "target_games": [
    { "app_id": 123456, "exe_name": "Game.exe", "engine": "Unity" }
  ],
  "capabilities": ["log", "config", "events", "overlay.panel"],
  "resource_limits": {
    "max_memory_mb": 32,
    "watchdog_timeout_ms": 50,
    "max_hooks": 16,
    "storage_quota_kb": 1024
  }
}
```
(Do not fill `files` by hand; `refixmod pack` computes SHA-256 hashes and populates `author_pubkey`.)

### Build, Lint, Pack, Verify, and Local Test Workflow
```bat
:: 1. Validate manifest
bin\refixmod.exe lint path\to\refixmod.json

:: 2. Pack (and sign with your key if sandboxed, or dev key for local native test)
bin\refixmod.exe pack build\pkg refix_mods\author.game.mod_name.rfmod --key author.priv

:: 3. Verify integrity and inspect manifest/capabilities/risk
bin\refixmod.exe verify refix_mods\author.game.mod_name.rfmod
bin\refixmod.exe inspect refix_mods\author.game.mod_name.rfmod
```
Local test:
1. Deploy ReFix into the target game folder.
2. Copy the `.rfmod` into `<game exe folder>\refix_mods\`.
3. Set `[Mods] DevMode = true` and `[Debug] EnableLog = true` in `ReFix.ini`.
4. Launch the game and inspect `[ModHost]` and `[OverlayMods]` lines in `ReFix.log`.
5. Set `DevMode = false` again after testing.

Publishing in `refix_mods/catalog.tsv` (tab-separated):
```tsv
# id	product	exe	match_file	match_text	file	sha256
author.game.mod_name	lan	Game.exe	version.txt	1.2	author.game.mod_name.rfmod	<sha256>
```
Compute SHA-256 with `Get-FileHash <file> -Algorithm SHA256` (Windows) or `sha256sum <file>` (Linux).

---

## 3. Overlay Personalization: Appearance Styles and Sound Packs

> **Branch Note:** The modular overlay style registry (`src/overlay/overlay_appearance.*`, `src/overlay/styles/`) and custom sound pack manager (`src/overlay/overlay_sound_packs.*`, `src/overlay/overlay_sound_wav.*`, `src/overlay/overlay_sound_synth.*`) were developed on branch `feat/overlay-appearance`. Before editing those files, verify whether `feat/overlay-appearance` is merged into your current base branch.

### A. Appearance Styles
1. **Pure stateless draw hooks:** Every hook has the signature:
   - `DrawBackdropFn`: `void (*)(ImDrawList*, ImVec2 min, ImVec2 max, const LookCtx&)`
   - `DrawPanelDecorFn`: `void (*)(ImDrawList*, ImVec2 min, ImVec2 max, float rounding, const LookCtx&)`
   - Must be pure functions of `(rect, LookCtx)`: same `ctx.time` produces the exact same frame; **zero heap allocation, zero static mutable state, never read globals**.
2. **Strict rendering budget:**
   - `backdrop` <= **~400 primitives per frame**.
   - `panelDecor` / `toastDecor` / `elementDecor` <= **~30 primitives per panel**.
   - Scale particle count with rect area using deterministic hashing.
   - Wrap any geometry that could escape bounds in `PushClipRect(..., true)` / `PopClipRect()`.
3. **Registration:** Define a style set in its own file under `src/overlay/styles/` using `REFIX_STYLE_SET_BEGIN(name)` / `REFIX_STYLE_SET_END(name)` and register it with one line in `src/overlay/styles/style_sets.inc`.
4. **Metadata & contrast:**
   - Use a stable, lowercase, unique `id` (persisted by id, never array index).
   - Provide both `nameEn` and `nameEs`.
   - Set a tasteful frozen `stillTime` for users who disable animations, and respect `LookCtx::opacity`, `LookCtx::scale`, `LookCtx::animate`, and `LookCtx::solid`.
   - Verify text/background contrast meets WCAG AA (4.5:1 normal, 3:1 large) via `InkFor(...)` and run `tests/test_appearance.cpp` / `tools/style_lab.cpp` when available.

### B. Sound Packs
ReFix defines **12 logical cues** mapped into **6 custom-pack groups**:
- `CueGroup::Open` -> `Open`
- `CueGroup::Close` -> `Close`
- `CueGroup::Click` -> `Select`
- `CueGroup::Move` -> `Move`
- `CueGroup::Notify` -> `Notify`, `Denied`
- `CueGroup::Achievement` -> `AchievementProgress`, `AchievementCommon`, `AchievementUncommon`, `AchievementRare`, `AchievementVeryRare`, `AchievementUltraRare`

Rules for both built-in and custom packs:
- **Built-in packs (C++):** Synthesize cues procedurally in memory (see `overlay_sound_synth.*`, `overlay_sound_packs.*`) so binary size stays tiny and no copyrighted audio assets are bundled. Keep EN+ES names and one-line descriptions.
- **Custom user packs (disk):** Stored under `%APPDATA%\ReFix\Sounds\<id>\pack.ini` with one normalized mono PCM WAV per group (`kMaxCustomPacks = 12`). Decoding/import runs on a worker thread, never on the UI thread.
- **Memory & mute discipline:** Only the **active** pack is held in memory (built lazily on first use). Honor `SetVolume(0..100)`, `SetEnabled(false)`, and `[Overlay] Sounds = false` (`ForceOff()`). Test with `tests/test_sound_packs.cpp` and `tests/test_sound_play.cpp` when present.
