# Delivery, Pull Request Template, and Mod Certification

Use this template for **Phase 5 (Final Audit & Delivery)**. Replace every bracketed section with factual, verified data. Do not invent numbers or claim `PASS` for untested items.

---

## 1. ReFix Pull Request Template

```markdown
## Summary
[One or two concise sentences describing what changed and why.]

- **Track:** [Game Support | Core Feature | Overlay Personalization | ReFix Mod (.rfmod)]
- **Affected Mode(s):** [LAN Offline | Mixed | Online Legacy]
- **Target OS / Arch:** [Windows x64 | Windows x86 | Linux Wine/Proton]

## Problem(s) Found
- [Exact failure, crash code, desync, missing callback, UX defect, or resource issue]

## Affected Game(s) / Engine(s) / Protocol(s)
- **Game(s) Tested:** [Title, Store, AppID(s), Version/Build, Arch]
- **Engine / Netcode Layer:** [e.g., Unity IL2CPP + Photon Fusion Shared, UE5 + SteamSockets, EOS v3]
- **Expected Generic Reach:** [Why this fix also benefits other games using the same layer]

## Proof of Problem
- **Logs (`ReFix.log` / console):** [Paste exact trimmed snippet]
- **REA Evidence IDs / Captures:** [IDs, packet/opcode summary, or dump findings]
- **Screenshots / Video:** [Before evidence, if visual]

## Generic Solution Applied
- **Files Changed:** [Brief bullet list]
- **Existing Systems Reused / Reduced:** [Which existing ReFix subsystems were extended; any dead code removed]
- **Game-Specific Code Isolated?** [Confirm zero hardcoded game IDs/exes in core `src/`, or link separate `.rfmod` source below]
- **Cross-OS / Arch Safety:** [How Windows x64/x86 and Linux Wine/Proton compatibility were preserved]

## Performance & Resource Overhead
(Same scene, >= 60s steady state; mark unmeasured items explicitly as `not measured`.)

| Metric | Vanilla / Prior Baseline | With Change | Delta |
|---|---|---|---|
| Idle/Menu CPU % | | | |
| In-Game CPU % (overlay closed) | | | |
| RAM Private Bytes / Working Set (MB) | | | |
| Threads | | | |
| Handles (after warmup vs. soak) | | | |
| FPS / 1% Low | | | |

## Quality Audit Sign-Off
- **`ub-mode` (TDD / minimal diff / DRY):** [Pass / Notes]
- **`antislop` (code, UI, copy, no em dashes, contrast, EN+ES):** [Pass / Notes / Link to `anti-slop/audit-*.md`]
- **Elephant-Goldfish Gates:**
  - Plan Gate: [Findings resolved]
  - Per-Block Diff Gate: [Findings resolved]
  - Final Delivery Gate: [Findings resolved]
- **Preflight Script:** `python .agents/skills/refixer/scripts/refix_preflight.py --diff` -> [exit code / summary]

## Verification Results

### Tier 1 (Automated / Emulation / Memory)
- Build(s): [`build.bat`, `build_x86_lan.bat`, `build_online.bat`, `build_csgo_mod.bat`] -> [result]
- PE Export Checks: [`verify_pe_exports.py`, `audit_steam_exports.py`] -> [result]
- Emulation Harness: [What flow was emulated and result]
- ASan / Leak / Soak Test: [Cycles run and memory/handle drift]

### Tier 2 (Real Physical Test Results)
Tester: [Agent | User] | Environment: [OS, GPU/RAM summary, single-PC multi-instance vs. multi-PC/VPN]

| # | Basic Objective | Status | Evidence / Notes |
|---|---|---|---|
| 1 | Clean boot / no license error | [PASS/FAIL/UNTESTED] | |
| 2 | Reach main menu | | |
| 3 | Overlay open & interactive | | |
| 4 | Create lobby / room | | |
| 5 | Join lobby / room | | |
| 6 | Solo match | | |
| 7 | Multiplayer match | | |
| 8 | Voice chat (if supported) | [PASS/FAIL/N/A/UNTESTED] | |
| 9 | No performance regression | | |
| 10 | Save persistence & profile isolation | | |
| 11 | Clean exit & uninstall | | |

## Pending Issues & Known Limits
- [List anything unresolved, untested (for example Linux Proton if tested only on Windows), or deferred.]

## Mod Source Delivery (if a `.rfmod` was created/updated)
- **Mod ID & Version:** [id @ version]
- **Execution Tier:** [native | sandboxed]
- **Separate Full Source Package:** [Link / archive path for evaluation and signing]
```

---

## 2. Mod Source Certification Checklist

When submitting a **`.rfmod`**, native DLLs only run without `DevMode = true` after the ReFix team reviews the source and signs the package with the official Ed25519 release key. Always deliver a **separate, complete, buildable source package** containing:

- [ ] Complete source code (no closed-source prebuilt blobs inside the mod source tree).
- [ ] Reproducible build script and exact compiler/SDK versions (for example MSVC v143, Dear ImGui `1.91.x`, clang `wasm32`).
- [ ] Valid `refixmod.json` passing `bin\refixmod.exe lint`.
- [ ] Justification for every declared capability (especially `memory.write`, `hooks.game`, `net.override_channel`, `players.display_name`).
- [ ] Confirmation of multi-version strategy (AOB/metadata/protobuf lookup, expected-byte checks, or `catalog.tsv` `match_file`/`match_text`).
- [ ] Confirmation that any game file written to disk keeps an untouched `<file>.refix_orig` backup written atomically.
- [ ] Output of `bin\refixmod.exe inspect <mod.rfmod>`.
- [ ] Proposed `refix_mods/catalog.tsv` row with computed SHA-256.
- [ ] Proof that zero reusable generic helpers were trapped inside the mod (or note follow-up upstreaming to `IRefixServices`).
- [ ] Zero committed private keys (`*.priv`, `*.pfx`, `*.key`) or secrets.
