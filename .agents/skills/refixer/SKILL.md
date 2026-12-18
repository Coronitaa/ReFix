---
name: refixer
description: >-
  All-in-one AI collaboration runbook for the ReFix project (C++ Steamworks/EOS/Photon proxy,
  in-game overlay, profile isolation, and .rfmod plugin ecosystem). Use this skill whenever a
  user wants to add or fix support for a game, modify or add a ReFix core feature, create an
  overlay appearance style or sound pack, build a game or overlay mod (.rfmod), audit ReFix
  performance or code quality, or prepare a ReFix pull request.
---

# Refixer

Refixer is the unified engineering runbook for AI-assisted collaboration on **ReFix**. It enforces generic engine/protocol design, low runtime and token overhead, strict code/UI quality gates, clean system isolation across Windows and Linux (Wine/Proton), and evidence-backed delivery.

This skill contains only technical system-coexistence standards. Follow every section strictly in order.

---

## 0. Mandatory Opening Intake Questionnaire

Before designing, reading large source trees, or editing any file, interview the user to lock down scope. When the harness supports interactive choice prompts (for example `ask_question`), use them; otherwise send a concise numbered list and wait for answers. Skip questions already answered clearly in the user's opening message.

1. **Track / Goal** (pick one primary track):
   - **A. Add or fix game support:** make a title boot, authenticate, connect, or save properly through ReFix.
   - **B. Modify or add a ReFix core feature:** proxy, networking, matchmaking, profiles, cloud sync, overlay, mod host, or installer.
   - **C. Overlay personalization:** create a custom appearance style, sound pack, or both.
   - **D. Game or overlay mod (`.rfmod`):** build a game-specific plugin or overlay panel/action package.
2. **Target Details** (ask only the branch matching Track):
   - **Tracks A / D:** Game title, store (`Steam`, `Epic`, `MS Store / Xbox PC`), AppID(s) (include legacy/demo/re-release AppIDs if any), architecture (`x64` / `x86`), engine/netcode if known (`Unity IL2CPP`, `Unity Mono`, `Unreal`, `Source/GC`, `Photon Realtime/Fusion/Quantum/Voice`, `EOS`, `Steamworks`, `GDK/XStore`), local install path (if available for binary inspection and live testing).
   - **Track B:** ReFix subsystem(s) involved, affected modes (`LAN Offline`, `Mixed`, `Online Legacy`), target OS (`Windows`, `Linux Wine/Proton`, or both).
   - **Track C:** Appearance style, sound pack, or both; built-in C++ contribution vs. user disk pack (`%APPDATA%\ReFix\Sounds\`); visual mood (static vs. animated, palette direction) or audio style and cues.
3. **Problem / Desired Behavior:** Exact symptoms, crash/error codes (for example `0x800705b4`, license redirect to Steam, join freeze, missing lobby, save loss), desync behavior, or feature acceptance criteria. State **expected vs. observed** behavior.
4. **Available Evidence & Test Setup:**
   - Existing `ReFix.log` (`[Debug] EnableLog = true`), crash dumps (`.dmp`), PCAP/HTTP captures, or screenshots.
   - Test topology: single PC (multi-instance) vs. multiple PCs / virtual LAN (`RadminVPN`, `ZeroTier`, `Hamachi`) vs. Steam P2P (`Mixed`).
   - OS and runtime (`Windows 10/11`, `Linux + Proton/Wine version`).
5. **Quality & Verification Mode:**
   - Confirm `antislop` mode (`during` + post-audit is recommended for ReFix; `after` audits existing work only).
   - Confirm whether the user has a local game install ready for Tier-2 verification after Tier-1 emulation passes.

---

## 1. Non-Negotiable Core Directives

### D1. Generic-First Architecture (Engine and Protocol Level)
- Solve problems at the **engine, store, or protocol layer** (`Steamworks`, `EOS`, `Photon Realtime/Fusion/Quantum/Voice`, `Unity IL2CPP/Mono`, `Unreal`, `Source/GC`, `GDK/XStore`, `Winsock/UNAE`, generic `ReFix.ini` flags).
- **Never** hardcode game-specific branches (`if (appId == ...)`, `if (exeName == ...)`, title-specific offsets, or game-named hacks) inside ReFix core.
- Ask: *"If another game uses this same engine or protocol tomorrow, does this code solve it automatically?"* If the answer is no, move the game-specific part to a `.rfmod` (see D2).
- Historical files such as `src/csgo_*`, `src/refix_pa_*`, and game-specific legacy branches are migration debt, **not** templates to copy.

### D2. Game-Specific Escape Hatch: ReFix Mods (`.rfmod`)
- Put only irreducible game-specific logic (custom GC/HTTP payloads, game-specific UI, bespoke byte patches, version-locked hooks) inside a dedicated `.rfmod` package.
- Extract any reusable primitive discovered while building a mod back into ReFix core (`IRefixServices`, `RefixOverlayHost`, or generic adapters) so future games inherit it.
- Design mods for **multi-version resilience**: prefer pattern/AOB scanning, IL2CPP metadata lookup, protobuf field IDs, and `patch.declarative` expected-byte checks over brittle hardcoded RVAs. Use `refix_mods/catalog.tsv` `match_file`/`match_text` rows when distinct game builds truly require separate packages.
- Mods must declare exact `target_games`, request least-privilege `capabilities`, back up any modified game file atomically as `<file>.refix_orig`, and never hook system DLLs.
- See [references/mod-and-personalization.md](./references/mod-and-personalization.md).

### D3. Quality Discipline (`ub-mode` + `antislop` + Elephant-Goldfish)
- **`ub-mode` workflow:** First *Make It Work* (write a failing test or emulation repro before changing code), then *Make It Right* (refactor to minimal, readable, low-complexity code with no duplication), then *Practice* (clean diffs, clean worktree, atomic commits, grounded logs). Apply *Subtract-Before-You-Add*: remove dead/redundant paths before introducing new logic.
- **`antislop` filter:** Apply `antislop`, `antislop-code`, `interface-design-system`, and `overlay-modal-craft` both **during** design/implementation and in a **post-change audit**. Enforce WCAG AA contrast (4.5:1 normal, 3:1 large), EN+ES i18n, keyboard/gamepad focus navigation, complete empty/loading/error states, zero dead controls, zero em dashes (`—`) in prose/UI text, and zero AI-slop narrating comments.
- **Elephant-Goldfish adversarial review:** Use isolated fresh-context **Goldfish** reviewer subagents (no prior conversation bias) at three mandatory gates:
  1. **Plan Gate** (before writing implementation code),
  2. **Per-Block Diff Gate** (after each logical block or vertical slice),
  3. **Final Delivery Gate** (before opening the PR).
- See [references/quality-and-performance.md](./references/quality-and-performance.md).

### D4. Resource Optimization (Host PC/Game + AI Tokens/Context)
- **Host PC and Game Runtime (top engineering priority):**
  - ReFix must never degrade game stability, FPS, frame pacing, or memory footprint unnecessarily.
  - Perform zero heavy work, I/O, or blocking waits inside `DllMain` (loader lock). Use worker threads or lazy initialization.
  - Keep overlay/media/system DLLs behind `/DELAYLOAD` so the host executable import table stays clean.
  - Keep hook hot paths `O(1)` with zero per-frame heap allocations; idle background threads must block/wait rather than spin.
  - Bound overlay style rendering (`backdrop <= ~400 primitives/frame`, `panel/toast decor <= ~30 per panel`).
  - Measure baseline vs. ReFix resource delta (CPU %, RAM Working Set & Private Bytes, threads, handles, FPS & 1% lows). If ReFix overhead spikes, halt feature work and re-audit with resource usage as the primary focus.
- **AI Tokens and Context Budget:**
  - Build/update `graphify` (`graphify-out/graph.json`, gitignored) and query it (`query`, `path`, `explain`) before scanning raw source directories.
  - Use REA in summary-first mode (`detail: "summary"`), paging only the retained Evidence IDs needed.
  - Orchestrate tightly-scoped subagents with minimal exact context and match model/effort tier to task complexity (light/fast for log parsing, hashes, and boilerplate; balanced for focused edits and tests; high-reasoning for RE synthesis, concurrency, architecture, and Goldfish audits).

### D5. Reuse and Reduce
- Before creating any new class, manager, config section, or helper, search `graphify` and existing subsystems listed in [references/architecture-map.md](./references/architecture-map.md).
- Extend or generalize existing code instead of building parallel stacks.
- If a change seems to require inventing a brand-new subsystem, pause and re-check D1 to verify you are not reinventing a generic protocol layer or smuggling game-specific logic into core.

### D6. System Isolation, Compatibility, and Secrets
- Check blast radius via `graphify` before modifying shared headers, proxy exports, `build*.bat`, or `AutoDeploy.*`. Keep `graphify-out/` updated after edits (`--update`).
- Account for **both Windows (`x64` and `x86`) and Linux (`Wine`/`Proton`)**. Detect Wine/Proton via `src/refix_wine.h` (`ReFixIsWine()`, `ReFixHasProtonSteamEnv()`), never assume Windows-only APIs/DComp/Job Objects behave identically under Wine, and guard any static offset or ABI struct layout per OS and architecture.
- Do not break unrelated ReFix modes (`LAN Offline`, `Mixed`, `Online Legacy`) or existing store integrations (`Steam`, `Epic`, `MS Store`).
- Never commit signing keys, certificates, OAuth client secrets, or local scratch files (`*.priv`, `*.pfx`, `*.key`, `sign_dlls.ps1`, `src/overlay/cloud_keys.local.h`, `client_secret_*.json`).
- Respect technical boundaries factually: ReFix does not bypass kernel anti-cheat or emulate official studio dedicated servers/purchases.

---

## 2. Five-Phase Collaboration Workflow

### Phase 1: Discovery and Root Cause
1. Query `graphify-out/graph.json` (or build it once if missing) to locate owning subsystems, callers, and blast radius.
2. Enable diagnostics in the target `ReFix.ini` (`[Debug] EnableLog = true`, plus `GCTrace = 1` / `[Network] VerboseArbitrationLog = true` / `[P2P] ForwardGameLog = true` as needed) and run `scripts/refix_preflight.py --log <ReFix.log>` to compress errors.
3. For binary/protocol unknowns, use **REA** (`reverse-engineer-anything`) summary-first to capture Evidence IDs (PE imports/exports, IL2CPP metadata, managed assemblies, native pseudocode, PCAP/HTTP captures, crash dumps).
4. Use **Replica** (`replica-recon`) when mapping a game's multiplayer/lobby/save state machine or UI flow.
5. Full playbook: [references/debug-re-and-testing.md](./references/debug-re-and-testing.md).

### Phase 2: Architecture Plan + Plan-Gate Goldfish Review
1. Write a concise plan stating: root cause with evidence IDs/logs, **Genericity Gate** result (core vs. `.rfmod`), existing subsystems reused (D5), resource budget (D4), Windows x64/x86 + Linux Wine/Proton impact (D6), and explicit test plan (Tier 1 + Tier 2).
2. Run a fresh-context **Goldfish Plan Gate** review (see [references/quality-and-performance.md](./references/quality-and-performance.md)) to catch hardcoded hacks, duplication, concurrency hazards, missing edge cases, and unnecessary complexity.
3. Resolve every finding before editing code.

### Phase 3: Incremental Implementation + Per-Block Audits
1. Split work into thin, verifiable vertical slices (`ub-mode`).
2. For each block:
   - Write a failing test or fast emulation repro first.
   - Implement the minimal generic change (or `.rfmod` change if strictly game-specific).
   - Refactor cleanly and strip dead code/AI-slop comments.
   - Run the **Per-Block Goldfish + Anti-Slop + Resource check** before starting the next block.
3. Run `python .agents/skills/refixer/scripts/refix_preflight.py --diff` incrementally.

### Phase 4: Two-Tier Verification and 10 Basic Objectives
1. **Tier 1 (Mandatory, fast, low-token):**
   - Build affected targets (`build.bat`, `build_x86_lan.bat`, `build_online.bat`, `build_csgo_mod.bat` as applicable) and check PE exports (`tools/verify_pe_exports.py`, `tools/audit_steam_exports.py`).
   - Run targeted emulation harnesses mirroring the REA-discovered API/packet flow.
   - Run memory/leak/handle/thread stability checks (ASan `/fsanitize=address`, CRT leak check, soak loop, clean `DLL_PROCESS_DETACH`).
   - For overlay changes, run standalone render tests (`tools/compile_render_ui_test.bat`, `tools/style_lab.cpp` / appearance tests when present).
   - Run `python .agents/skills/refixer/scripts/refix_preflight.py --diff`.
2. **Tier 2 (Physical Game Testing: Ask User First):**
   - Once Tier 1 is green, **ask the user**: *"Tier 1 automated and emulation checks passed. Do you want to run the physical in-game tests yourself, or should I launch the game, take screenshots, navigate the flows, check `ReFix.log` under `[Debug]`, and measure resource overhead for you?"*
   - Validate all **10 Basic Objectives** (+ clean shutdown/uninstall) listed in [references/debug-re-and-testing.md](./references/debug-re-and-testing.md):
     1. Game launches without crashing or redirecting to Steam license error.
     2. Game reaches the main menu cleanly.
     3. ReFix Overlay opens (`Shift+Tab` / gamepad guide) and responds to mouse, keyboard, and controller.
     4. Player can create a lobby/room.
     5. Other players can join the lobby/room (same PC multi-instance and/or LAN/Steam P2P).
     6. Player can start and play a solo match/session.
     7. Player can start and play a multiplayer match with players in the lobby.
     8. Voice chat works (if the game supports voice).
     9. Game performance and resource usage are not degraded by ReFix (measured vs. baseline).
     10. No progress/save loss on restart or when switching profiles (strict per-profile save isolation).

### Phase 5: Final Audit and Delivery
1. Run the **Final Goldfish + Anti-Slop Delivery Gate** on the full diff and test evidence.
2. Update `graphify-out/` if code structure changed.
3. Prepare the Pull Request using [references/delivery-and-pr.md](./references/delivery-and-pr.md), including: problem(s) found, affected game(s), proof of problem, generic solution applied, resource delta report, pending issues, and real test results.
4. If you created or modified a **ReFix Mod (`.rfmod`)**, deliver the **complete buildable source code separately** alongside the package so the ReFix team can audit and sign/certify it.

---

## 3. References, Script, and Companion Skills

| Resource | Purpose |
|---|---|
| [references/architecture-map.md](./references/architecture-map.md) | Subsystem directory map, routing table, legacy debt warnings, build/deploy commands, Windows/Linux rules, Graphify playbook |
| [references/quality-and-performance.md](./references/quality-and-performance.md) | `ub-mode`, `antislop`, Elephant-Goldfish 3-gate prompts, runtime resource budgets, AI token/model routing |
| [references/mod-and-personalization.md](./references/mod-and-personalization.md) | `.rfmod` rules, multi-version patterns, `IRefixServices` & `RefixOverlayHost`, `catalog.tsv`, overlay appearance styles & sound packs |
| [references/debug-re-and-testing.md](./references/debug-re-and-testing.md) | REA & Replica playbooks, `ReFix.ini` debug flags, Tier-1 emulation/memory tests, Tier-2 physical test protocol, 10 Basic Objectives matrix |
| [references/delivery-and-pr.md](./references/delivery-and-pr.md) | PR evidence template and Mod Source Certification checklist |
| [scripts/refix_preflight.py](./scripts/refix_preflight.py) | Zero-dependency Python checker for `--diff` (secrets, core hardcodes, em dashes, catalog SHA-256) and `--log` summarization |

### Recommended Companion Skills and Tools
- **Binary/Protocol RE:** `reverse-engineer-anything` ([morluto/rea](https://github.com/morluto/rea))
- **Codebase Context Graph:** `graphify`
- **Flow/UI Parity & QA Mapping:** `replica-recon`, `replica-diff`, `replica-test` ([Jakeschincariol/replica-skill](https://github.com/Jakeschincariol/replica-skill))
- **Discipline & Quality:** `ub-mode` ([unclebob/ub-mode](https://github.com/unclebob/ub-mode)), `antislop`, `antislop-code`, `antislop-ui`, `antislop-human`, `antislop-copywriting`, `interface-design-system`, `overlay-modal-craft`
- **Adversarial Review:** Elephant-Goldfish (`egm-*` agents/skills, [google/elephant-goldfish-model](https://github.com/google/elephant-goldfish-model)), `code-reviewer`, `security-auditor`, `test-engineer`
- **Core Engineering:** `debugging-and-error-recovery`, `test-driven-development`, `performance-optimization`, `incremental-implementation`, `git-workflow-and-versioning`
