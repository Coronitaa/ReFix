# Refixer (AI Collaboration Skill)

**Refixer** is the all-in-one AI coding skill for contributing to **ReFix**. It enforces generic engine and protocol design, runtime resource budgets, strict code and UI quality gates, Windows and Linux (Wine/Proton) compatibility, two-tier testing, and evidence-backed pull requests.

The skill lives in the repository at [`.agents/skills/refixer/SKILL.md`](../../.agents/skills/refixer/SKILL.md) (with progressive-disclosure manuals in `references/` and a zero-dependency checker in `scripts/refix_preflight.py`).

---

## 1. Supported Tracks & Opening Questionnaire

Whenever Refixer is invoked, the AI starts with a concise intake questionnaire before reading large source trees or editing files:

1. **Track / Goal:**
   - **A. Add or fix game support:** boot, auth, lobby, P2P, voice, or save isolation for a title.
   - **B. Modify or add a ReFix core feature:** proxy, UNAE networking, Photon, EOS, SteamLink, overlay, profiles, cloud sync, mod host, or installer.
   - **C. Overlay personalization:** appearance style, sound pack, or both.
   - **D. Game or overlay mod (`.rfmod`):** game-specific plugin or overlay panel/action package.
2. **Target Details:** game title, store (`Steam`, `Epic`, `MS Store / Xbox PC`), AppID(s), engine/netcode, architecture (`x64`/`x86`), affected modes (`LAN Offline`, `Mixed`, `Online Legacy`), target OS (`Windows`, `Linux Wine/Proton`), or style/sound concept.
3. **Problem / Desired Behavior:** exact symptoms, error codes, expected vs. observed behavior.
4. **Available Evidence & Test Setup:** `ReFix.log` (`[Debug] EnableLog = true`), dumps, captures, screenshots, single-PC multi-instance vs. multi-PC/VPN setup.
5. **Quality & Testing Mode:** `antislop` mode (`during` + post-audit recommended) and Tier-2 physical test availability.

---

## 2. Core Directives

- **Generic-First Architecture:** Solve issues at the engine, store, or protocol layer (`Steamworks`, `EOS`, `Photon Realtime/Fusion/Quantum/Voice`, `Unity IL2CPP/Mono`, `Unreal`, `Source/GC`, `GDK/XStore`, `Winsock/UNAE`). Never hardcode game AppIDs or `.exe` checks inside ReFix core.
- **Game-Specific Escape Hatch (`.rfmod`):** Only irreducible game-specific logic belongs in a dedicated mod (see [Mod-SDK](Mod-SDK.md) and [Mod-SDK-Overlay](Mod-SDK-Overlay.md)). Prefer multi-version resilience (AOB scans, metadata lookup, protobuf descriptors, `catalog.tsv` `match_file`/`match_text`), least-privilege capabilities, and atomic `<file>.refix_orig` backups. Reusable primitives go upstream into ReFix core.
- **Quality Discipline:**
  - **`ub-mode`:** TDD (failing test first), *Make It Work -> Make It Right -> Practice*, Subtract-Before-You-Add, minimal diffs, low complexity, no duplicate logic.
  - **`antislop`:** Apply `antislop`, `antislop-code`, `interface-design-system`, and `overlay-modal-craft` both during work and in a post-audit (WCAG AA contrast, EN+ES i18n, keyboard/gamepad navigation, no dead controls, no em dashes in UI/prose, no narrating comments).
  - **Elephant-Goldfish:** Isolated fresh-context reviewer subagents audit at 3 gates: **Plan Gate**, **Per-Block Diff Gate**, and **Final Delivery Gate**.
- **Resource Optimization (PC/Game + AI Tokens):**
  - Zero heavy work inside `DllMain`, keep overlay/media DLLs `/DELAYLOAD`, zero per-frame allocations on hot paths, event-driven threads (no busy-wait), bounded overlay style primitives, and mandatory baseline-vs-ReFix CPU/RAM/FPS/handle/thread delta checks. If overhead spikes, stop and re-audit.
  - Build/query `graphify-out/graph.json` (`graphify`), use REA summary-first Evidence IDs, and route tightly-scoped subagents to the right model tier to reduce token waste.
- **Reuse and Reduce:** Extend existing ReFix subsystems instead of inventing parallel stacks.
- **Isolation & Cross-OS Safety:** Check blast radius via `graphify`, support **Windows (`x64` and `x86`) and Linux (`Wine`/`Proton` via `src/refix_wine.h`)**, preserve all three modes (`LAN Offline`, `Mixed`, `Online Legacy`), and never commit private keys or OAuth secrets.

---

## 3. Recommended Companion Skills & Tools

| Tool / Skill | Purpose |
|---|---|
| `reverse-engineer-anything` ([morluto/rea](https://github.com/morluto/rea)) | Static/runtime binary, IL2CPP, managed, PE, PCAP/HTTP, and crash-dump analysis |
| `graphify` | Persistent AST knowledge graph for architecture queries and blast-radius checks (`graphify-out/` is gitignored) |
| `replica-recon`, `replica-diff`, `replica-test` ([Jakeschincariol/replica-skill](https://github.com/Jakeschincariol/replica-skill)) | Game flow/state-machine mapping, UI parity comparison, structured QA reports |
| `ub-mode` ([unclebob/ub-mode](https://github.com/unclebob/ub-mode)) | Red-green-refactor TDD and minimal clean edits |
| `antislop` + `antislop-code` + `overlay-modal-craft` + `interface-design-system` | UI, modal, copy, and comment quality filter |
| Elephant-Goldfish ([google/elephant-goldfish-model](https://github.com/google/elephant-goldfish-model)) | Fresh-context adversarial reviews at Plan, Block, and Final gates |

---

## 4. Installation & Usage

### Workspace (Automatic in this repo)
Because the skill sits in `.agents/skills/refixer/`, AI IDEs that discover workspace `.agents/skills/` (such as Antigravity) pick it up automatically once merged.

### Global IDE Install (Optional, across worktrees)
Copy `.agents/skills/refixer/` into your machine's global skills folder:

- **Windows (Antigravity):** `%USERPROFILE%\.gemini\config\skills\refixer\`
- **Linux / macOS (Antigravity):** `~/.gemini/config/skills/refixer/`
- **Claude Code / Cursor / Codex:** copy the same folder into `~/.claude/skills/refixer/`, `~/.cursor/skills/refixer/`, or `~/.codex/skills/refixer/`.

### Preflight Script
Run the included zero-dependency helper during development and before opening a PR:

```bash
# Check git diff for secret files, hardcoded core game checks, em dashes, and catalog SHA-256
python .agents/skills/refixer/scripts/refix_preflight.py --diff

# Summarize a ReFix.log into crash/error/refusal/opcode buckets to save tokens
python .agents/skills/refixer/scripts/refix_preflight.py --log path/to/ReFix.log
```

---

## 5. Testing Tiers & The 10 Basic Objectives

### Tier 1 (Mandatory, Fast, Low-Token)
- Build all affected targets (`build.bat`, `build_x86_lan.bat`, `build_online.bat`, `build_csgo_mod.bat`).
- Verify PE exports (`tools/verify_pe_exports.py`, `tools/audit_steam_exports.py`).
- Run fast emulation harnesses replicating the REA-observed API/packet flow.
- Run memory/leak/handle checks (ASan `/fsanitize=address`, CRT leak check, soak loop, clean `DLL_PROCESS_DETACH`).
- Run `refix_preflight.py --diff`.

### Tier 2 (Physical Game Testing)
After Tier 1 passes, the AI **asks the user** whether they want to run physical in-game tests themselves or let the AI launch the game, capture screenshots, navigate each flow, inspect `ReFix.log` (`[Debug] EnableLog = true`), and record resource deltas.

Every game-support or core-runtime PR reports real results for these **10 Basic Objectives** (+ clean exit/uninstall):

1. Clean boot with no crash or Steam license error.
2. Reaches the main menu cleanly.
3. ReFix Overlay opens (`Shift+Tab` / gamepad guide) and responds to input.
4. Player can create a lobby/room.
5. Other players can join the lobby/room.
6. Player can start and play a solo match/session.
7. Player can start and play a multiplayer match with lobby players.
8. Voice chat works (if the game supports voice).
9. No performance or resource regression vs. baseline.
10. No save/progress loss on restart or when switching profiles (per-profile isolation).
11. Clean exit (no orphan helper processes) and clean uninstall (`.refix_orig` restored).

---

## 6. Pull Request & Mod Certification Expectations

Every PR uses the template in [`.agents/skills/refixer/references/delivery-and-pr.md`](../../.agents/skills/refixer/references/delivery-and-pr.md) and includes:
- Problem(s) found and affected game(s)/engine(s)/protocol(s).
- Proof of problem (`ReFix.log`, REA Evidence IDs, captures, or screenshots).
- Generic solution applied and existing systems reused.
- Baseline vs. ReFix resource overhead table.
- Quality audit sign-off (`ub-mode`, `antislop`, Elephant-Goldfish gates).
- Pending issues and real Tier-1 + Tier-2 test results.

If a PR introduces or modifies a **`.rfmod`**, deliver the **complete buildable source code separately** alongside the package so the ReFix team can audit and sign it with the official release key.

---

## 7. Skill File Index

- [`.agents/skills/refixer/SKILL.md`](../../.agents/skills/refixer/SKILL.md)
- [`.agents/skills/refixer/references/architecture-map.md`](../../.agents/skills/refixer/references/architecture-map.md)
- [`.agents/skills/refixer/references/quality-and-performance.md`](../../.agents/skills/refixer/references/quality-and-performance.md)
- [`.agents/skills/refixer/references/mod-and-personalization.md`](../../.agents/skills/refixer/references/mod-and-personalization.md)
- [`.agents/skills/refixer/references/debug-re-and-testing.md`](../../.agents/skills/refixer/references/debug-re-and-testing.md)
- [`.agents/skills/refixer/references/delivery-and-pr.md`](../../.agents/skills/refixer/references/delivery-and-pr.md)
- [`.agents/skills/refixer/scripts/refix_preflight.py`](../../.agents/skills/refixer/scripts/refix_preflight.py)
