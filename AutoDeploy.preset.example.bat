@echo off
:: ====================================================================
::  ReFix AutoDeploy - Optional Preset Configuration Template
:: ====================================================================
::  Copy this file to "AutoDeploy.preset.bat" in the same folder as
::  AutoDeploy.bat and customize the values you reuse across deployments.
::  Any value left empty keeps ReFix's built-in default (or prompts).
:: ====================================================================

:: 1. Workflow & Interaction
::    0 = Interactive mode (presets prefilled as defaults)
::    1 = Unattended mode (deploy automatically after selecting folder)
set "PRESET_SKIP_PROMPTS=0"

::    Target selection mode when no folder is dragged onto AutoDeploy.bat:
::    1 = Current folder, 2 = File Explorer GUI Picker, 3 = Manual path
set "PRESET_TARGET_CHOICE=2"

::    Auto-launch game after deployment: Y = Yes, N = No, empty = Ask
set "PRESET_LAUNCH_AFTER_DEPLOY="

:: 2. Connectivity Mode & Player Identity
::    1 = ReFix Mixed (LAN + Online), 2 = ReFix LAN (Offline), 3 = Online Legacy
set "PRESET_DEPLOY_MODE=1"

::    Player display name (empty = reuse existing ReFix.ini or Windows username)
set "PRESET_USERNAME="

::    Fixed 17-digit SteamID64 (sets IdentityMode=fixed; empty = auto)
set "PRESET_STEAMID="

::    Steam API game language (empty = english; e.g. schinese, tchinese,
::    japanese, koreana, spanish, french, german, russian, brazilian, etc.)
set "PRESET_LANGUAGE="

:: 3. LAN & Virtual LAN
::    LAN discovery & listen UDP port (default: 47584)
set "PRESET_LAN_PORT=47584"

::    Comma-separated custom broadcast / peer IPs (e.g. 172.16.1.10,172.16.1.11)
set "PRESET_CUSTOM_BROADCASTS="

::    Network arbitration mode: auto / force_p2p / force_relay / force_lan / offline
set "PRESET_NETWORK_MODE="

::    Internet access policy: allow / block (empty = default allow)
set "PRESET_INTERNET_ACCESS="

::    Optional local IPv4 or network adapter name keyword (empty = auto)
set "PRESET_LOCAL_IP="
set "PRESET_NETWORK_ADAPTER="

::    Photon default region (e.g. sa, us, eu, asia, jp, ru; empty = sa)
set "PRESET_DEFAULT_REGION="

:: 4. Overlay, Save Isolation, DLCs & System Integration
::    Overlay mode: 1 or refix, 2 or steam, 3 or none
set "PRESET_OVERLAY_MODE=1"

::    Save & registry isolation: true / false (empty = default true)
set "PRESET_ISOLATE_SAVES="

::    Show first-run profile dialog: true / false (empty = default true)
set "PRESET_FIRST_RUN_DIALOG="

::    Overlay notification sounds: true / false (empty = default true)
set "PRESET_OVERLAY_SOUNDS="

::    Overlay shortcut: 0=Shift+Tab, 1=Ctrl+Tab, 2=Shift+F1, 3=Shift+F2,
::                      4=F11, 5=F12, 6=Home, 7=Insert
set "PRESET_OVERLAY_SHORTCUT="

::    Overlay open behavior: 0=Keep running, 1=Mute, 2=Pause game
set "PRESET_OVERLAY_OPEN_BEHAVIOR="

::    Steam Online Services toggle (Mixed mode): auto / on / off
set "PRESET_ONLINE_SERVICES="

::    Unity IL2CPP bridge toggle: true / false (empty = default true)
set "PRESET_IL2CPP_BRIDGE="

::    DLC mode: 1 = ALL, 2 = NONE, 3 = Custom Picker
set "PRESET_DLC_CHOICE=1"

::    Automatically add Windows Firewall rules for LAN UDP port: Y / N
set "PRESET_FIREWALL=Y"

::    Copy portable DirectX runtime libraries into game directory: Y / N
set "PRESET_PORTABLE_RUNTIME=Y"
