---
name: Bug report
about: Report a game compatibility issue, crash, or bug in ReFix (include ReFix.log)
title: ''
labels: bug
assignees: ''
---

> Want to help fix this or collaborate on ReFix using AI? Check out the [Refixer skill guide](https://github.com/Coronitaa/ReFix/wiki/Refixer).

## Game & Environment
- **Game title & version:**
- **Store / Launcher:** (Steam / Epic / MS Store / Other)
- **ReFix mode:** (LAN Offline / Mixed / Online Legacy)
- **ReFix version:**
- **OS:** (Windows 10/11 / Linux + Proton/Wine version)

## Problem Description
Describe what happens (crash, error code, license prompt, lobby/join issue, desync, save loss, overlay glitch, etc.).

## Steps to Reproduce
1.
2.
3.

## Expected Behavior
What should happen?

## Logs (`ReFix.log`) — Required
Please attach or paste your `ReFix.log` file. To generate it:
1. Open `ReFix.ini` next to the game's `.exe`.
2. Under `[Debug]`, set:
   ```ini
   [Debug]
   EnableLog = true
   ```
3. Launch the game and reproduce the issue.
4. Attach the generated `ReFix.log` file (found next to `ReFix.ini`).
