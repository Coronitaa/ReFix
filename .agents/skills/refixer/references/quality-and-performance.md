# Quality Standards, Adversarial Reviews, and Resource Optimization

ReFix combines three quality disciplines (**ub-mode**, **antislop**, and **Elephant-Goldfish**) with strict **PC/game runtime resource limits** and **AI token budgeting**.

---

## 1. `ub-mode` Engineering Discipline

Follow the three-stage cycle for every code change:

1. **First, Make It Work:**
   - Reproduce the bug or define the behavior with a **failing test or minimal emulation harness** before modifying production code.
   - Verify the test fails for the expected reason.
   - Write the **smallest** generic edit that makes it pass.
   - Get data shapes, thread ownership, and protocol boundaries right before optimizing syntax.
2. **Then, Make It Right:**
   - **Subtract before you add:** remove obsolete branches, dead flags, and duplicated helpers before introducing new logic.
   - Keep functions focused and shallow. Avoid god functions, copy-pasted blocks across subsystems, and speculative abstractions ("just in case" flags nobody asked for).
   - Check cyclomatic complexity and duplication mentally (or with deterministic tools such as `crapper` / `dryer` / `mutator` when available).
   - Test **observable behavior** (packets, callbacks, state transitions, saved files), not internal private helpers.
3. **Practice:**
   - Keep the git worktree clean (no stray `.log`, `.dmp`, `.tmp`, or scratch files).
   - Make small, atomic, logically scoped commits.
   - Keep diagnostic logs structured, rate-limited, and behind `[Debug]` flags.

---

## 2. Anti-Slop Filter (Code, Overlay UI, and Copy)

Load and apply `antislop`, `antislop-code`, `interface-design-system`, and `overlay-modal-craft` both **during** implementation and in a **post-change audit**.

### Code & Comments (`antislop-code`)
- Delete comments that merely restate the next line (`// increment counter`, `// return result`).
- Keep comments that encode **why**, invariants, lock ordering, ABI/padding rules, Wine/Proton quirks, or protocol field numbers.
- No fake TODO placeholders presented as finished behavior.
- Never alter UI styles or CSS/source via external string-replace patch scripts.

### Overlay UI & Modals (`antislop` + `overlay-modal-craft`)
- **Theme tokens:** Reuse ReFix's established palette (`PanelRaised`, `Row`, `Border`, `Danger`, `Muted`) and active `Appearance` palette when present.
- **WCAG AA contrast:** Normal text >= 4.5:1, large text (18px+) >= 3:1 across every background state (including gradients, hover, and disabled states).
- **No em dashes (`—`):** Replace with colon (`:`), comma (`,`), period (`.`), or parentheses `()` in UI copy, tooltips, docs, and PR notes.
- **No dead controls:** Every button, toggle, filter, or link performs a real action (or is removed).
- **Three UI states:** Every data-driven view implements Empty, Loading, and Error states.
- **Keyboard and gamepad navigation:** Full `Tab` / `Shift+Tab` / arrow / `Enter` / `Space` / `Escape` support with visible focus indicators.
- **Internationalization:** Add every user-facing string in both English and Spanish (`src/overlay/overlay_i18n.cpp`).
- **Safety modals:** Destructive or restart-triggering actions follow the two-step click-and-hold confirmation pattern (3s to 5s hold with discharge on early release, framed notice card, explicit Cancel bound to `Escape`).
- **No AI marketing buzzwords or fabricated metrics:** Use factual labels and measured numbers only.

### Audit Report Format (When Auditing Existing UI/Code)
When running an after-the-fact Anti-Slop audit, write numbered findings in `anti-slop/audit-NNN-YYYY-MM-DD.md` with priority (`HIGH` = Hard Gate, `MEDIUM` = Purpose-Gate, `LOW` = Quality Lock), violated rule ID, file/line, and one-line fix reason.

---

## 3. Elephant-Goldfish Adversarial Audit Protocol

The primary coding session is the **Elephant**: it carries full context and momentum, which causes blind spots and confirmation bias. **Goldfish** reviewers are isolated fresh-context subagents spawned with zero conversation history. They read only the artifact under review and the relevant repo files.

Run Goldfish reviews at **three mandatory gates**:

| Gate | When | Input Given to Goldfish | Recommended Subagents / Focus |
|---|---|---|---|
| **1. Plan Gate** | End of Phase 2, before editing code | Proposed plan, evidence IDs, files to touch, genericity check, resource budget | `egm-design` (architecture/risks), `egm-zoom-out` (simplicity/reuse/YAGNI), `egm-implementation-readiness` (unambiguous steps) |
| **2. Per-Block Diff Gate** | After each logical block in Phase 3 | Only `git diff` of that block + its tests + claimed resource impact | `code-reviewer` (correctness/concurrency/readability), `security-auditor` (when touching hooks, parsing, crypto, network, mods) |
| **3. Final Delivery Gate** | End of Phase 4/5, before PR | Full `git diff main...HEAD`, Tier-1/Tier-2 evidence, resource delta table, PR draft | `egm-codebase-details` (verify claims match code), `test-engineer` (coverage & missing edge cases), Anti-Slop checklist |

### Goldfish Reviewer Prompt Template
```text
You are a fresh-context Goldfish reviewer with NO prior conversation history.
Audit the attached [PLAN | BLOCK DIFF | FINAL DIFF] against ReFix's rules:
1. Genericity: Any hardcoded game AppID, exe name, title string, or game-specific hack inside core src/?
2. Reuse & Reduction: Did this duplicate an existing ReFix helper or introduce an unnecessary subsystem?
3. Resource & Memory Safety: Any DllMain loader-lock work, per-frame allocation, busy-wait thread,
   unbounded buffer/cache, lock-order inversion, or leak on DLL_PROCESS_DETACH?
4. Cross-OS & Mode Isolation: Does anything break x86, Linux Wine/Proton, LAN Offline, Mixed, or Online Legacy?
5. Correctness & Edge Cases: Missing null/bounds checks, unvalidated external input, swallowed errors, race conditions?
6. Anti-Slop: Dead controls, missing states, poor contrast, em dashes, narrating comments, unverified claims?

Return ONLY concrete findings grouped by BLOCKER / MAJOR / MINOR with file:line and a minimal fix.
Do not praise the work. If a claim lacks evidence, flag it as UNVERIFIED.
```

Resolution rule: Fix every **BLOCKER** and **MAJOR** finding (or document an explicit, evidence-backed trade-off approved by the user) before advancing to the next gate.

---

## 4. PC and Game Performance Optimization Standards

Resource efficiency is a **first-class gate**, not a post-release bonus.

### Hard Runtime Rules
- **Loader-lock safety:** Never call networking, COM init, UI, file logging, `LoadLibrary`, or blocking waits directly inside `DllMain`. Defer to a lazy init path or a worker thread created outside the loader lock.
- **Clean import table:** Keep overlay, Direct3D, WebView2, audio, and WinHTTP dependencies behind `/DELAYLOAD` (`build.bat`).
- **Hot-path discipline:** Hooked Winsock/Steam/DXGI/EOS functions run thousands of times per second.
  - Zero heap allocations (`std::string`, `std::vector` growth) on the common fast path.
  - Use `std::atomic` flags or fast early-outs before taking mutexes.
  - Avoid formatting log strings when `[Debug] EnableLog = false`.
- **Zero busy-wait loops:** Background discovery, relay, watchdog, and sync threads must sleep on condition variables, events, or socket timeouts (`select`/`WSAPoll`).
- **Bounded memory:** Cap queues, packet histories, caches, and avatar/icon pools. Never leak memory per lobby join, frame, or reconnect.
- **Overlay cost:** Only render when overlay/toast is open or animating. For custom styles, obey `backdrop <= ~400 primitives/frame` and `panel/toast decor <= ~30 per panel`.
- **Clean teardown:** Stop threads, release handles/sockets/hooks, and kill spawned helper processes (`refix_steamhost`) cleanly on `DLL_PROCESS_DETACH` or game exit.

### Baseline vs. ReFix Measurement Protocol
Measure **before and after** in the same game scene (at least 60s steady state after loading):

| Metric | Target Overhead vs. Vanilla Game | Action If Exceeded |
|---|---|---|
| Idle/Menu CPU % (ReFix-attributable) | <= 1% single core (ideally ~0% overlay closed) | Profile hot threads/hooks; eliminate polling or log spam |
| In-Game Overlay-Closed CPU % | <= 2% single core | Check Winsock/Photon/IL2CPP hooks and timer frequency |
| RAM (Private Bytes / Working Set delta) | <= 40 MB typical (overlay closed); no monotonic growth over 10 min | Audit caches, loaded packs, WebView2 lazy init, leak check |
| Extra Threads | Minimal, event-driven, zero spin | Consolidate timers/workers; block on events |
| Handle Count delta | Flat after warmup (0 leak per match/lobby cycle) | Audit sockets, file handles, GDI/D3D objects, events |
| FPS / Frame-time 1% Low | No noticeable regression (< 2-3% variance) | Move work off present/render thread; cut per-frame locks |

**Re-audit trigger:** If any metric spikes beyond expectations (or increases noticeably compared to the previous ReFix commit), **stop adding features**, run a performance-focused audit, and reduce overhead without dropping ReFix capabilities whenever possible.

---

## 5. AI Token and Model Routing Strategy

Optimize AI tokens and latency by matching model tier and context size to each step:

| Task | Model / Effort Tier | Context Passed |
|---|---|---|
| Log filtering, SHA-256 checks, `catalog.tsv` formatting, boilerplate test stubs | Light / Fast | Single file or `refix_preflight.py` summary |
| Focused C++ implementation slice, unit/emulation tests, docs edits | Balanced | Exact Graphify subgraph + target files only |
| Binary/protocol RE synthesis (REA), concurrency/lock-order bugs, architecture plans, Goldfish Plan/Final Gates | High Reasoning | REA Evidence IDs + summaries + targeted diffs |

Additional token discipline:
- Run `scripts/refix_preflight.py --log <ReFix.log>` instead of dumping multi-megabyte logs into context.
- Use `graphify query ... --budget 1500` instead of reading entire directories.
- Pass `detail: "summary"` to REA tools and page only specific views via `parent_evidence_id`.
- Delegate independent read-only checks in parallel subagents so the main context stays crisp.
