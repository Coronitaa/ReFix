# ReFix v2.7.1

This release expands generic engine and protocol support across Unreal, Unity (Mono & IL2CPP), Photon Fusion 2.1, PlayFab Lobby/Party, and legacy x86 Steam2 titles, resolves overlay display/performance issues, fixes deprecated Goldberg DLC configuration, and reintroduces the DLC Unlocker as an on-demand SmokeAPI downloader.

## New

* **PlayFab Multiplayer & Party emulation.** Added local + LAN/WAN `PlayFabMultiplayerWin.dll`, `PartyWin.dll`, and loopback HTTPS REST emulation (`LoginWithSteam`, `FindLobbies`, `GetLobby`, Party endpoints and transport over `ILanCore`).
* **Photon Fusion 2.1 & Unity IL2CPP improvements.** Added dynamic runtime adapter generation for Fusion 2.1 shared mode (`DynamicFusionServer`), per-profile Unity `PlayerPrefs` HKCU isolation, IL2CPP Photon PUN2 WSS-to-UDP routing, and save isolation for stub-unpacked executables.
* **Legacy 32-bit `steam.dll` emulator.** Added generic Steam2 C API emulation for legacy x86 games in ReFix LAN (`build_x86_lan.bat`).
* **On-demand DLC Unlocker (`DLC_Unlocker.bat`).** SmokeAPI DLLs are no longer bundled in the repository or release archive. `DLC_Unlocker.bat` asks for the game folder, downloads the latest `SmokeAPI` release directly from GitHub, and installs it compatibly alongside ReFix. If ReFix is not detected in the target folder, it prompts whether to install ReFix first (`AutoDeploy.bat`) or install SmokeAPI standalone.

## Fixed

* **Goldberg DLC configuration (#38).** Replaced deprecated `unlock_all_dlc` under `[app::general]` with `unlock_all` under `[app::dlcs]` in `configs.app.ini` (`deploy_helper.ps1`, `winmm_proxy.cpp`, and `dlc_unlocker.ps1`).
* **PlayFab Lobby & Party batch string lifetime.** Switched `LobbyBatch::KeepStr` and `PartyBatch::KeepStr` to stable heap buffers so short property/key strings never dangle when event batches are merged.
* **Overlay display & performance.** Stopped borderless overrides on DirectDraw / fixed-window games, ignored stale `<= 800x600` startup widths/heights in non-windowed mode, improved startup audio unmuting across late-registered FMOD/Vivox sessions, pooled Appearance tile draw lists, and capped visible composition frames at ~60 fps.
* **SmokeAPI proxy compatibility.** ReFix helpers (`winmm`, `eos_proxy`, `eossdk`, `refix_steam_flat`) now resolve ReFix exports from `steam_api64_o.dll` / `steam_api_o.dll` when SmokeAPI wraps `steam_api*.dll`.
