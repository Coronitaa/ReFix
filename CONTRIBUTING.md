# Contributing to ReFix

Thanks for helping improve ReFix!

## Collaborating with AI (Refixer Skill)
If you use an AI assistant to add or fix game support, modify core features, create overlay appearance/sound packs, or build `.rfmod` plugins, use the **Refixer** skill:

- **Wiki guide:** https://github.com/Coronitaa/ReFix/wiki/Refixer
- **Skill files:** [`.agents/skills/refixer/`](.agents/skills/refixer/)

## Reporting Issues (Include Logs)
When opening an issue, please include `ReFix.log`:

1. Open `ReFix.ini` next to the game's executable.
2. Under `[Debug]`, enable logging:
   ```ini
   [Debug]
   EnableLog = true
   ```
3. Launch the game and reproduce the problem.
4. Attach the generated `ReFix.log` to your issue.
