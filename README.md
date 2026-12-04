# ReFix

[![Release](https://img.shields.io/badge/version-v2.7.1-blue.svg)](https://github.com/Coronitaa/ReFix/releases/tag/v2.7.1)
[![Platform](https://img.shields.io/badge/platform-Windows%20x64%20%7C%20x86%20%7C%20Proton-lightgrey.svg)](https://github.com/Coronitaa/ReFix)
[![License: GPL-3.0-or-later](https://img.shields.io/badge/license-GPL--3.0--or--later-blue.svg)](LICENSE)

ReFix is a C++ layer that implements the Steam and Epic (EOS) online APIs locally for Unity, Unreal and native PC games. The game keeps calling the APIs it already knows, and ReFix carries its multiplayer over its own P2P and LAN transport instead. Because both stores end up on the same transport, a Steam copy and an Epic copy of the same game can play together (crossplay).

On top of that it adds an in-game overlay, separate player profiles with their own saves and achievements, a mod loader, Linux support through Proton, and integration with the BlueStar launcher.

---

## Responsible use / Uso responsable

**Use ReFix only with games you own a licence for, on any platform.** Crossplay is the point: you own the game on Steam, a friend owns it on Epic, and you want to play together.

- ReFix is not affiliated with, endorsed by or sponsored by Valve, Epic Games, or any game publisher. Steam and Epic are trademarks of their owners.
- ReFix gives you no way around buying a game, and we give no support for doing that. Requests for it will be closed.
- The authors are not responsible for how you use this software, or for bans, data loss or other consequences in the games you run it with.
- Do not use it against anti-cheat systems or to affect players who did not choose to play with you.

Usa ReFix solo con juegos de los que tengas licencia, en cualquier plataforma. No es una herramienta para saltarse compras y no damos soporte para eso.

---

## What it does

| Feature | Details |
| :--- | :--- |
| Local Steam and Epic APIs | The game talks to ReFix, not to the stores' online services. |
| Own transport | Lobbies, invites and game traffic go over LAN or ReFix's P2P layer. Optional Steam P2P through Spacewar (AppID 480). |
| Crossplay | Steam and Epic copies of the same game join the same lobby. |
| Overlay | `Shift+Tab` or the controller Xbox / PS button. Players, invites, achievements, settings, appearance styles and overlay sounds. |
| Profiles | One profile per player on the same PC: own SteamID, saves, stats, items and achievements. Import a profile from another game. |
| Profile sync | `.rfxp` file, Google Drive, OneDrive or any folder. Optional. |
| Mods | Built-in mod loader and a header-only Mod SDK. |
| Linux | `AutoDeploy.sh` for Windows games under Proton or Wine. |
| BlueStar | Installs and configures ReFix from the BlueStar launcher. |

## How it works

```mermaid
flowchart LR
    G[Game] -->|Steam / EOS calls| R[ReFix proxy DLLs]
    R --> L[Local identity, lobbies, achievements]
    R --> T[ReFix transport]
    T --> LAN[LAN / virtual LAN]
    T --> P2P[Internet P2P]
    T --> SP[Optional Steam P2P]
    LAN --- O[Other players]
    P2P --- O
    SP --- O
```

ReFix replaces the game's `steam_api` and EOS DLLs with proxies. Nothing in the game's own files is patched beyond that swap, and `Uninstall_ReFix` restores the originals.

---

## Modes

Pick one during install with `AutoDeploy`, or change it later in the config.

1. **ReFix LAN Offline.** No Steam, no internet needed. Play on your local network, or over a virtual LAN (RadminVPN, Hamachi, ZeroTier). Overlay, profiles, achievements and mods included.
2. **ReFix Mixed (LAN + Online).** Everything in LAN, plus optional Steam P2P through Spacewar. Your Steam friends show up next to the LAN players and can be invited or joined from the overlay.
3. **ReFix Online Legacy.** The classic mode. It needs the Steam client and an internet connection, uses the Steam overlay only, and is kept for older setups with few updates.

| | LAN Offline | Mixed | Online Legacy |
| :--- | :--- | :--- | :--- |
| Requires Steam | No | Optional | Yes |
| Requires internet | No | Only for Steam P2P | Yes |
| Overlay | ReFix | ReFix (+ optional Steam) | Steam only |
| Profiles and achievements | Yes | Yes | Steam default |
| Mods | Yes | Yes | No |
| Maintenance | Active | Active | Rare updates |

---

## Install

1. Download `ReFix_Release.zip` from [Releases](https://github.com/Coronitaa/ReFix/releases) and extract it anywhere.
2. Run `AutoDeploy.bat` on Windows, or `AutoDeploy.sh` on Linux.
3. Select the game folder, pick a mode and choose which overlay to show (ReFix's, Steam's or none).
4. Start the game. Everyone playing together needs the same game version and the same ReFix version.

You can also install from [BlueStar](https://github.com/Coronitaa/BlueStar).

### Linux (Proton / Wine)

```bash
bash AutoDeploy.sh                                        # asks for everything
bash AutoDeploy.sh "/path/to/game" lan                    # ReFix Mixed (LAN + Online)
bash AutoDeploy.sh "/path/to/game" offline                # ReFix Offline LAN (2.3.2)
bash AutoDeploy.sh "/path/to/game" online 480 none        # game folder, mode, AppID, overlay
bash Uninstall_ReFix.sh "/path/to/game"                   # or bash AutoDeploy.sh --uninstall
```

Your launcher (Steam, Heroic, Lutris, Faugus) needs the DLL override for the proxy DLL placed in the game folder, for example `WINEDLLOVERRIDES="winmm=n,b"` or `version=n,b`. For Online Legacy, launch the game from Steam with Proton so the Steam client is running. If it fails on your distro, open an issue with the terminal output.

---

## Overlay and profiles

Press **Shift+Tab**, or the Xbox / PS button of a controller.

- See who is playing on your network, join their match or invite them. Invites show up as a notification in the other player's game.
- Achievements: a notice with icon and rarity on unlock, recent ones, and the full list with progress, saved per profile.
- Settings pages: Notifications, Sound, Language, Appearance, Performance and Syncing.
- Works with Xbox and XInput controllers, DualShock 4 and DualSense, in English and Spanish.
- Draws over borderless and fullscreen-window games. Games in exclusive fullscreen minimise while it is open.
- `BlockSteamOverlay = false` under `[Overlay]` loads Steam's overlay as well.

Profiles: the first time you start a game you create one (name, picture, SteamID). A second copy of the game on the same PC asks "Who's playing?", and you can pick a profile, create one or play as a guest.

### Profile sync

Settings > **Syncing** keeps each profile's saves, achievements, stats and items in one `.rfxp` file, wherever you choose: Google Drive, OneDrive, a USB drive, any folder, or only on this PC. ReFix only gets its own app folder in your cloud account, and the sign-in stays on the PC, encrypted for your Windows user. Profiles always stay on the PC too. Privacy policy: <https://coronitaa.github.io/privacy.html>. To build ReFix yourself with cloud sync, see [docs/wiki/cloud-sync-setup.md](docs/wiki/cloud-sync-setup.md).

### Steam online services (Mixed mode)

The overlay's **Steam** button turns on Steam P2P as Spacewar (AppID 480). Friends running a ReFix game with Steam on become players of your network, and one room can mix LAN players and Steam friends. Turned off, ReFix goes back to LAN only. `ReFix.ini` `[Steam] OnlineServices` takes `auto` (default), `on` or `off`; the overlay switch wins.

---

## Mods

ReFix loads mods without patching game binaries on disk. They can add overlay panels, draw ImGui windows, and send custom packets between players in the same lobby.

- [Mod SDK](docs/wiki/Mod-SDK.md) and [overlay panels](docs/wiki/Mod-SDK-Overlay.md). The SDK is in `sdk/` (`refix_mod_sdk.h`).
- Drop a `.dll` mod into `refix_mods/` inside the game folder, then manage it from the **Mods** tab in the overlay.
- Some games get a mod made for them (the first one is CS:GO 1.37). AutoDeploy checks [`refix_mods/catalog.tsv`](refix_mods/catalog.tsv) and installs it, checked against its SHA-256.
- Community mods are third-party material. Read [MODS_POLICY.md](MODS_POLICY.md).

---

## Configuration

AutoDeploy writes a `ReFix.ini` next to the game's executable. The settings you are most likely to change:

```ini
[User]
IdentityMode = auto        ; auto: SteamID derived from this PC. fixed: use SteamId below
Name = Player
SteamId =

[Overlay]
Enabled = true             ; ReFix overlay
BlockSteamOverlay = true   ; keep Steam's overlay out of the game
Sounds = true
BlockNvidiaReflex = true   ; NVIDIA Reflex off in the game, NVIDIA App's overlay hidden
IsolateSaves = true        ; each profile keeps its own saves

[Steam]
RealAppId =                ; the game's real AppID
OnlineServices = auto      ; Mixed: auto | on | off (the overlay's Steam button wins)

[Network]
DiscoveryPort = 47584      ; LAN discovery
CustomBroadcasts =         ; extra broadcast IPs for VPNs, comma-separated
InternetAccess = allow     ; Mixed: block keeps the game on the local network

[P2P]
EnableWinsockHooks = true  ; false if a game freezes when joining a lobby (games on Steam networking sockets)

[Debug]
EnableLog = false          ; set to true to get a ReFix.log for a bug report
```

## Known limits

- ReFix cannot reach official online services: ranked matchmaking, server-side inventories and leaderboards stay offline. FromSoftware games (Dark Souls III, Elden Ring, Sekiro, Armored Core VI) start in their offline mode.
- ReFix does not bypass anti-cheat. Games with anti-cheat file checks refuse their protected modes.
- Most testing has been done with two copies of a game on one PC. Reports from setups with separate PCs are welcome.

---

## BLU membership

BLU is an optional, cosmetic membership that supports the project. It does not unlock gameplay or change how ReFix works.

- Pay what you want, with a minimum of 5 USD per year.
- Valid on 2 PCs.
- Renewals add to the time you already have.
- Details and sign-up: <https://coronitaa.github.io/blu/>

**BLU+** is coming soon.

## Support the project

ReFix is built in free time. If it is useful to you, you can help with a donation. These are optional and unlock nothing.

<!-- TODO (owner): fill in the real links and addresses below. Do not publish placeholders. -->
- GitHub Sponsors: TODO
- PayPal: TODO
- MercadoPago: TODO
- USDT (state the network): TODO

## Documentation

- [Mod SDK](docs/wiki/Mod-SDK.md), [Mod SDK overlay panels](docs/wiki/Mod-SDK-Overlay.md), [cloud sync setup](docs/wiki/cloud-sync-setup.md)
- [Wiki](https://github.com/Coronitaa/ReFix/wiki)
- [TRADEMARKS.md](TRADEMARKS.md), [ASSETS_NOTICE.md](ASSETS_NOTICE.md), [MODS_POLICY.md](MODS_POLICY.md)

## Building from source

You need Windows 10 or 11 and Visual Studio 2022 with the "Desktop development with C++" workload.

- `build.bat` builds ReFix LAN (64-bit and 32-bit) into `bin\lan`.
- `build_online.bat` builds ReFix Online into `bin\online`.
- `tools\make_release.ps1` assembles the release package.

```
AutoDeploy.bat / AutoDeploy.sh   installers (Windows / Linux)
Uninstall_ReFix.bat / .sh        restores the game's original files
bin/online, bin/lan              the two products
bin/*.ps1                        detection, deploy and firewall helpers
src/                             C++ sources (Steam and EOS proxies, LAN core, overlay, Photon emulator)
```

## Credits

- [Mr_Goldberg](https://gitlab.com/Mr_Goldberg/goldberg_emulator) and [gbe_fork](https://github.com/Detanup01/gbe_fork): ReFix LAN started as a Goldberg-based mode.
- [TsudaKageyu](https://github.com/TsudaKageyu/minhook): MinHook.
- [ocornut](https://github.com/ocornut/imgui): Dear ImGui.

See [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) for the full list.

## License

ReFix is licensed under **GPL-3.0-or-later** (SPDX: `GPL-3.0-or-later`). Copyright (C) Coronitaa. See [LICENSE](LICENSE). Third-party code and its licences are listed in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

The BLU server, its signing keys and the official BLU assets are separate and are not covered by this licence; see [ASSETS_NOTICE.md](ASSETS_NOTICE.md).

The ReFix name and logos are not covered by this licence; see [TRADEMARKS.md](TRADEMARKS.md). Community mods are governed by [MODS_POLICY.md](MODS_POLICY.md).
