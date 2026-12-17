@echo off
chcp 65001 >nul
setlocal disabledelayedexpansion
title ReFix - Universal AutoDeploy Tool v2.7.4 (Preset Edition)

:: ====================================================================
::  [USER PRESET CONFIGURATION]
::  Configure once at the top to reuse across deployments.
::  Leave any option empty to keep ReFix's default value or prompt.
:: ====================================================================

:: 1. Workflow & Interaction
::    PRESET_SKIP_PROMPTS=0 : Interactive mode (defaults prefilled from presets below)
::    PRESET_SKIP_PROMPTS=1 : Unattended mode (after picking target folder, deploy automatically)
set "PRESET_SKIP_PROMPTS=0"

::    Target directory selection mode when no folder is dragged onto this script:
::    1 = Current folder, 2 = File Explorer GUI Picker (default), 3 = Manual path input
set "PRESET_TARGET_CHOICE=2"

::    Auto-launch game after deployment: Y = Yes, N = No, empty = Ask
set "PRESET_LAUNCH_AFTER_DEPLOY="

:: 2. Connectivity Mode & Player Identity
::    1 = ReFix Mixed (LAN + Online), 2 = ReFix LAN (Offline, no Steam), 3 = ReFix Online Legacy (Spacewar)
set "PRESET_DEPLOY_MODE=1"

::    Player display name (empty = reuse existing ReFix.ini or Windows username)
set "PRESET_USERNAME="

::    Fixed 17-digit SteamID64 (sets IdentityMode=fixed so games with SteamID-scoped saves match Steam;
::    leave empty to keep IdentityMode=auto)
set "PRESET_STEAMID="

::    Steam API game language (empty = english; examples: schinese, tchinese, japanese, koreana,
::    spanish, french, german, italian, russian, brazilian, portuguese, polish, turkish, thai, ukrainian)
set "PRESET_LANGUAGE="

:: 3. LAN & Virtual LAN (ZeroTier, Tailscale, Radmin VPN, EasyTier, etc.)
::    LAN discovery & listen UDP port (default: 47584)
set "PRESET_LAN_PORT=47584"

::    Comma-separated custom broadcast / peer IPs (e.g. 172.16.1.10,172.16.1.11; empty = none)
set "PRESET_CUSTOM_BROADCASTS="

::    Network arbitration mode: auto / force_p2p / force_relay / force_lan / offline (empty = auto)
set "PRESET_NETWORK_MODE="

::    Internet access policy: allow / block (empty = keep default)
set "PRESET_INTERNET_ACCESS="

::    Bind specific local IP or network adapter name keyword (empty = auto)
set "PRESET_LOCAL_IP="
set "PRESET_NETWORK_ADAPTER="

::    Photon default region (e.g. sa, us, eu, asia, jp, kr; empty = sa)
set "PRESET_DEFAULT_REGION="

:: 4. Overlay, Save Isolation, DLCs & System Integration
::    Overlay mode: 1 or refix = ReFix Overlay, 2 or steam = Native Steam Overlay, 3 or none = Disabled
set "PRESET_OVERLAY_MODE=1"

::    Save & registry isolation: true / false (empty = keep default true; set false to share native Steam saves)
set "PRESET_ISOLATE_SAVES="

::    Show first-run profile setup dialog: true / false (empty = keep default)
set "PRESET_FIRST_RUN_DIALOG="

::    Overlay notification sounds: true / false (empty = keep default)
set "PRESET_OVERLAY_SOUNDS="

::    Overlay shortcut: 0=Shift+Tab, 1=Ctrl+Tab, 2=Shift+F1, 3=Shift+F2, 4=F11, 5=F12, 6=Home, 7=Insert
set "PRESET_OVERLAY_SHORTCUT="

::    Overlay open behavior: 0=Keep running, 1=Mute, 2=Pause game (empty = keep default)
set "PRESET_OVERLAY_OPEN_BEHAVIOR="

::    Steam Online Services toggle (Mixed mode only): auto / on / off (empty = keep default)
set "PRESET_ONLINE_SERVICES="

::    Unity IL2CPP bridge toggle: true / false (empty = keep default true)
set "PRESET_IL2CPP_BRIDGE="

::    DLC mode: 1 = ALL, 2 = NONE, 3 = Custom Picker (interactive mode only)
set "PRESET_DLC_CHOICE=1"

::    Automatically add Windows Firewall rules for LAN UDP port: Y / N
set "PRESET_FIREWALL=Y"

::    Copy portable DirectX runtime libraries into game directory: Y / N
set "PRESET_PORTABLE_RUNTIME=Y"

:: ====================================================================
::  EXECUTION LOGIC (No edits needed below this line)
:: ====================================================================

set "SCRIPT_DIR=%~dp0"
if "%SCRIPT_DIR:~-1%"=="\" set "SCRIPT_DIR=%SCRIPT_DIR:~0,-1%"
set "BIN_DIR=%SCRIPT_DIR%\bin"

echo ====================================================================
echo            ReFix Universal AutoDeploy Tool (Preset Edition)
echo ====================================================================
if "%PRESET_SKIP_PROMPTS%"=="1" (
    echo  [MODE] Unattended Preset Mode enabled
) else (
    echo  [MODE] Interactive Mode enabled ^(presets loaded as defaults^)
)
echo:

if not exist "%BIN_DIR%\online\steam_api64.dll" if not exist "%BIN_DIR%\lan\steam_api64.dll" if not exist "%BIN_DIR%\lan_offline\steam_api64.dll" if not exist "%BIN_DIR%\steam_api64.dll" (
    echo [ERROR] Required binaries not found in "%BIN_DIR%"!
    echo Please place this script in the root folder of ReFix ^(next to the 'bin' folder^).
    goto ERROR_EXIT
)

if not "%~1"=="" (
    set "TARGET_DIR=%~1"
    goto GOT_TARGET_DIR
)

set "TARGET_CHOICE=%PRESET_TARGET_CHOICE%"
if "%TARGET_CHOICE%"=="" set "TARGET_CHOICE=2"

if "%PRESET_SKIP_PROMPTS%"=="1" goto ROUTE_TARGET_CHOICE

echo Select deployment target mode:
echo [1] Deploy to game in CURRENT folder (%SCRIPT_DIR%)
echo [2] Select game folder using File Explorer (GUI Picker)
echo [3] Enter game folder path manually
echo:
set /p "TARGET_CHOICE=Select option [1-3] (Default: %TARGET_CHOICE%): "
if "%TARGET_CHOICE%"=="" set "TARGET_CHOICE=%PRESET_TARGET_CHOICE%"
if "%TARGET_CHOICE%"=="" set "TARGET_CHOICE=2"

:ROUTE_TARGET_CHOICE
if "%TARGET_CHOICE%"=="1" (
    set "TARGET_DIR=%SCRIPT_DIR%"
    goto GOT_TARGET_DIR
)
if "%TARGET_CHOICE%"=="3" goto MANUAL_TARGET_INPUT

:: Option 2: GUI Picker
echo:
echo [INFO] Opening File Explorer folder selection dialog...
if exist "%BIN_DIR%\select_folder.ps1" (
    for /f "usebackq delims=" %%I in (`powershell -NoProfile -ExecutionPolicy Bypass -File "%BIN_DIR%\select_folder.ps1" ^<nul`) do (
        set "TARGET_DIR=%%I"
    )
)
goto GOT_TARGET_DIR

:MANUAL_TARGET_INPUT
echo:
set /p "TARGET_DIR=Enter target game directory path: "
goto GOT_TARGET_DIR

:GOT_TARGET_DIR
if "%TARGET_DIR%"=="" (
    echo:
    echo [NOTICE] No folder was selected or operation was cancelled by user.
    goto ERROR_EXIT
)

set "TARGET_DIR=%TARGET_DIR:"=%"
:TRIM_TARGET_DIR
if "%TARGET_DIR:~-1%"==" " set "TARGET_DIR=%TARGET_DIR:~0,-1%" & goto TRIM_TARGET_DIR
if "%TARGET_DIR:~-1%"=="\" set "TARGET_DIR=%TARGET_DIR:~0,-1%" & goto TRIM_TARGET_DIR
if "%TARGET_DIR:~-1%"=="/" set "TARGET_DIR=%TARGET_DIR:~0,-1%" & goto TRIM_TARGET_DIR

if not exist "%TARGET_DIR%" (
    echo:
    echo [ERROR] Directory does not exist: "%TARGET_DIR%"
    goto ERROR_EXIT
)

echo:
echo ====================================================================
echo Analyzing Game Directory: "%TARGET_DIR%"
echo ====================================================================
echo:

set "ENGINE_TYPE=Native"
set "STORE_TYPE=steam"
set "EXE_DIR=%TARGET_DIR%"
set "GAME_EXE_PATH="
set "DEFAULT_GAME_NAME="
set "DETECTED_APPID="
set "HAS_EAC="
set "CANDIDATE_EXES="

set "REFIX_TARGET_DIR=%TARGET_DIR%"
set "REFIX_BIN_DIR=%BIN_DIR%"

if exist "%BIN_DIR%\detect_game.ps1" (
    for /f "usebackq tokens=1,* delims==" %%A in (`powershell -NoProfile -ExecutionPolicy Bypass -File "%BIN_DIR%\detect_game.ps1" -TargetDir "%TARGET_DIR%" ^<nul`) do (
        if /i "%%A"=="ENGINE_TYPE" set "ENGINE_TYPE=%%B"
        if /i "%%A"=="STORE_TYPE" set "STORE_TYPE=%%B"
        if /i "%%A"=="EXE_DIR" set "EXE_DIR=%%B"
        if /i "%%A"=="GAME_EXE_PATH" set "GAME_EXE_PATH=%%B"
        if /i "%%A"=="GAME_NAME" set "DEFAULT_GAME_NAME=%%B"
        if /i "%%A"=="DETECTED_APPID" set "DETECTED_APPID=%%B"
        if /i "%%A"=="HAS_EAC" set "HAS_EAC=%%B"
        if /i "%%A"=="CANDIDATE_EXES" set "CANDIDATE_EXES=%%B"
    )
)

if "%DEFAULT_GAME_NAME%"=="" (
    for %%I in ("%TARGET_DIR%") do set "DEFAULT_GAME_NAME=%%~nxI"
)

if not "%DETECTED_APPID%"=="" goto AFTER_APPID_LOOKUP
if "%DEFAULT_GAME_NAME%"=="" goto AFTER_APPID_LOOKUP
set "REFIX_SEARCH_NAME=%DEFAULT_GAME_NAME%"
for /f "usebackq delims=" %%A in (`powershell -NoProfile -Command "try { $q = [uri]::EscapeDataString($env:REFIX_SEARCH_NAME); $r = Invoke-RestMethod -TimeoutSec 4 -Uri ('https://store.steampowered.com/api/storesearch/?term=' + $q + '&l=english&cc=US'); if ($r.items -and $r.items.Count -gt 0) { $r.items[0].id } } catch {}" ^<nul`) do (
    if not "%%A"=="" set "DETECTED_APPID=%%A"
)
set "REFIX_SEARCH_NAME="
:AFTER_APPID_LOOKUP

echo [DETECTION] Store Platform: %STORE_TYPE%
echo [DETECTION] Engine Type:    %ENGINE_TYPE%
echo [DETECTION] Exe Directory:  "%EXE_DIR%"
if not "%GAME_EXE_PATH%"=="" echo [DETECTION] Game Exe:       "%GAME_EXE_PATH%"
if not "%DETECTED_APPID%"=="" echo [DETECTION] Steam AppID:    %DETECTED_APPID%
if /i "%HAS_EAC%"=="True" echo [DETECTION] Anti-Cheat:     EasyAntiCheat (EAC)
echo:

if "%PRESET_SKIP_PROMPTS%"=="1" goto AFTER_EXE_CHOICE
if "%REFIX_NON_INTERACTIVE%"=="1" goto AFTER_EXE_CHOICE

echo Confirm or Change Executable Location:
echo [1] Use detected executable and location (Default)
echo [2] Select game executable using File Explorer (GUI Picker)
echo [3] Enter game executable path manually (.exe)
echo [4] Enter executable directory path manually (folder)
echo:
set "EXE_CHOICE=1"
set /p "EXE_CHOICE=Select option [1-4] (Default: 1): "
if "%EXE_CHOICE%"=="" set "EXE_CHOICE=1"

if "%EXE_CHOICE%"=="2" goto EXE_CHOICE_GUI
if "%EXE_CHOICE%"=="3" goto EXE_CHOICE_MANUAL_FILE
if "%EXE_CHOICE%"=="4" goto EXE_CHOICE_MANUAL_DIR
goto AFTER_EXE_CHOICE

:EXE_CHOICE_GUI
echo:
echo [INFO] Opening File Explorer to select executable...
set "REFIX_EXE_DIR=%EXE_DIR%"
if not exist "%BIN_DIR%\select_exe.ps1" goto AFTER_EXE_CHOICE
set "USER_EXE="
for /f "usebackq delims=" %%I in (`powershell -NoProfile -ExecutionPolicy Bypass -File "%BIN_DIR%\select_exe.ps1" -InitialDir "%EXE_DIR%" ^<nul`) do (
    set "USER_EXE=%%I"
)
if "%USER_EXE%"=="" goto AFTER_EXE_CHOICE
set "GAME_EXE_PATH=%USER_EXE%"
for %%F in ("%USER_EXE%") do set "EXE_DIR=%%~dpF"
if "%EXE_DIR:~-1%"=="\" set "EXE_DIR=%EXE_DIR:~0,-1%"
for %%F in ("%USER_EXE%") do set "DEFAULT_GAME_NAME=%%~nF"
goto AFTER_EXE_CHOICE

:EXE_CHOICE_MANUAL_FILE
echo:
set "MANUAL_EXE_PATH="
set /p "MANUAL_EXE_PATH=Enter full executable file path (.exe): "
if "%MANUAL_EXE_PATH%"=="" goto AFTER_EXE_CHOICE
set "MANUAL_EXE_PATH=%MANUAL_EXE_PATH:"=%"
set "GAME_EXE_PATH=%MANUAL_EXE_PATH%"
for %%F in ("%MANUAL_EXE_PATH%") do set "EXE_DIR=%%~dpF"
if "%EXE_DIR:~-1%"=="\" set "EXE_DIR=%EXE_DIR:~0,-1%"
for %%F in ("%MANUAL_EXE_PATH%") do set "DEFAULT_GAME_NAME=%%~nF"
goto AFTER_EXE_CHOICE

:EXE_CHOICE_MANUAL_DIR
echo:
set "MANUAL_EXE_DIR="
set /p "MANUAL_EXE_DIR=Enter executable directory path: "
if "%MANUAL_EXE_DIR%"=="" goto AFTER_EXE_CHOICE
set "MANUAL_EXE_DIR=%MANUAL_EXE_DIR:"=%"
set "EXE_DIR=%MANUAL_EXE_DIR%"
if "%EXE_DIR:~-1%"=="\" set "EXE_DIR=%EXE_DIR:~0,-1%"
goto AFTER_EXE_CHOICE

:AFTER_EXE_CHOICE
set "USER_ENGINE_CHOICE="
if "%PRESET_SKIP_PROMPTS%"=="1" goto SKIP_ENGINE_PROMPT
if "%REFIX_NON_INTERACTIVE%"=="1" goto SKIP_ENGINE_PROMPT
echo:
set /p "USER_ENGINE_CHOICE=Confirm Engine [Unity/Godot/Unreal/Source/Mono/Native] (Default: %ENGINE_TYPE%): "
if not "%USER_ENGINE_CHOICE%"=="" set "ENGINE_TYPE=%USER_ENGINE_CHOICE%"
:SKIP_ENGINE_PROMPT

:: Read existing settings from ReFix.ini if it already exists in target
set "EXISTING_REAL_APPID=%DETECTED_APPID%"
set "EXISTING_USERNAME="
set "EXISTING_STEAMID="
set "EXISTING_LAN_PORT=%PRESET_LAN_PORT%"
if "%EXISTING_LAN_PORT%"=="" set "EXISTING_LAN_PORT=47584"

if exist "%EXE_DIR%\ReFix.ini" (
    for /f "usebackq tokens=1,* delims== " %%A in ("%EXE_DIR%\ReFix.ini") do (
        if /i "%%A"=="RealAppId" (
            if not "%%B"=="" if not "%%B"=="0" if not "%%B"=="480" set "EXISTING_REAL_APPID=%%B"
        )
        if /i "%%A"=="Name" set "EXISTING_USERNAME=%%B"
        if /i "%%A"=="SteamId" set "EXISTING_STEAMID=%%B"
        if /i "%%A"=="DiscoveryPort" set "EXISTING_LAN_PORT=%%B"
        if /i "%%A"=="ListenPort" set "EXISTING_LAN_PORT=%%B"
    )
)
if "%EXISTING_REAL_APPID%"=="" set "EXISTING_REAL_APPID=480"

set "GAME_NAME=%DEFAULT_GAME_NAME%"
if "%PRESET_SKIP_PROMPTS%"=="1" goto SKIP_GAMENAME_PROMPT
if "%REFIX_NON_INTERACTIVE%"=="1" goto SKIP_GAMENAME_PROMPT
set /p "GAME_NAME=Enter Game Name (Default: %DEFAULT_GAME_NAME%): "
if "%GAME_NAME%"=="" set "GAME_NAME=%DEFAULT_GAME_NAME%"
:SKIP_GAMENAME_PROMPT

:: Connectivity Mode
set "ONLINE_MODE_CHOICE=%PRESET_DEPLOY_MODE%"
if "%ONLINE_MODE_CHOICE%"=="" set "ONLINE_MODE_CHOICE=1"
if not "%REFIX_DEPLOY_MODE%"=="" set "ONLINE_MODE_CHOICE=%REFIX_DEPLOY_MODE%"

if "%PRESET_SKIP_PROMPTS%"=="1" goto SKIP_MODE_PROMPT
if "%REFIX_NON_INTERACTIVE%"=="1" goto SKIP_MODE_PROMPT
echo:
echo ====================================================================
echo                  Select Connectivity Mode
echo ====================================================================
echo  [1] ReFix Mixed - LAN + Online
echo  [2] ReFix LAN (No Steam Online Services)
echo  [3] ReFix Online Legacy via Steam
echo:
set /p "ONLINE_MODE_CHOICE=Select Option [1-3] (Default: %ONLINE_MODE_CHOICE%): "
if "%ONLINE_MODE_CHOICE%"=="" set "ONLINE_MODE_CHOICE=1"
:SKIP_MODE_PROMPT

set "ONLINE_MODE_NAME=goldberg"
set "HELPER_MODE=goldberg"
set "PRODUCT_LABEL=ReFix Mixed - LAN + Online"
if "%ONLINE_MODE_CHOICE%"=="2" (
    set "HELPER_MODE=lanoffline"
    set "PRODUCT_LABEL=ReFix Offline LAN"
)
if "%ONLINE_MODE_CHOICE%"=="3" (
    set "ONLINE_MODE_NAME=valve"
    set "HELPER_MODE=valve"
    set "PRODUCT_LABEL=ReFix Online Legacy via Steam"
)

:: Resolve Username, SteamID, Language, AppID, Port, Broadcasts from Presets
set "CUSTOM_USERNAME=%PRESET_USERNAME%"
if "%CUSTOM_USERNAME%"=="" set "CUSTOM_USERNAME=%EXISTING_USERNAME%"
if "%CUSTOM_USERNAME%"=="" set "CUSTOM_USERNAME=%USERNAME%"

set "CUSTOM_STEAMID=%PRESET_STEAMID%"
if "%CUSTOM_STEAMID%"=="" set "CUSTOM_STEAMID=%EXISTING_STEAMID%"

set "CUSTOM_LANGUAGE=%PRESET_LANGUAGE%"
if "%CUSTOM_LANGUAGE%"=="" set "CUSTOM_LANGUAGE=english"

set "REAL_APPID=%EXISTING_REAL_APPID%"
if "%REAL_APPID%"=="" set "REAL_APPID=480"

set "LAN_PORT=%PRESET_LAN_PORT%"
if "%LAN_PORT%"=="" set "LAN_PORT=%EXISTING_LAN_PORT%"
if "%LAN_PORT%"=="" set "LAN_PORT=47584"

set "CUSTOM_BROADCASTS=%PRESET_CUSTOM_BROADCASTS%"

set "ARBITRATION_MODE=%PRESET_NETWORK_MODE%"
if "%ARBITRATION_MODE%"=="" set "ARBITRATION_MODE=auto"

set "DEFAULT_REGION=%PRESET_DEFAULT_REGION%"
if "%DEFAULT_REGION%"=="" set "DEFAULT_REGION=sa"

if "%ONLINE_MODE_NAME%"=="valve" (
    set "MASK_APPID=480"
) else (
    set "MASK_APPID=%REAL_APPID%"
)

:: Interactive overrides if PRESET_SKIP_PROMPTS=0
if "%PRESET_SKIP_PROMPTS%"=="1" goto RESOLVE_OVERLAY
if "%REFIX_NON_INTERACTIVE%"=="1" goto RESOLVE_OVERLAY

echo:
set /p "CUSTOM_USERNAME=Enter Player Username (Default: %CUSTOM_USERNAME%): "
if "%CUSTOM_USERNAME%"=="" set "CUSTOM_USERNAME=%PRESET_USERNAME%"
if "%CUSTOM_USERNAME%"=="" set "CUSTOM_USERNAME=%EXISTING_USERNAME%"
if "%CUSTOM_USERNAME%"=="" set "CUSTOM_USERNAME=%USERNAME%"

set /p "REAL_APPID=Enter Real Steam AppID (Default: %REAL_APPID%): "
if "%REAL_APPID%"=="" set "REAL_APPID=%EXISTING_REAL_APPID%"
if "%ONLINE_MODE_NAME%"=="goldberg" set "MASK_APPID=%REAL_APPID%"

if not "%ONLINE_MODE_NAME%"=="goldberg" goto RESOLVE_OVERLAY
set /p "LAN_PORT=Enter LAN Listen Port (Default: %LAN_PORT%): "
if "%LAN_PORT%"=="" set "LAN_PORT=%EXISTING_LAN_PORT%"
set /p "CUSTOM_BROADCASTS=Enter Custom Broadcast IPs (Default: %CUSTOM_BROADCASTS%): "

:RESOLVE_OVERLAY
set "OVERLAY_CHOICE=%PRESET_OVERLAY_MODE%"
if "%OVERLAY_CHOICE%"=="" set "OVERLAY_CHOICE=1"
if not "%REFIX_OVERLAY_MODE%"=="" set "OVERLAY_CHOICE=%REFIX_OVERLAY_MODE%"

if not "%ONLINE_MODE_NAME%"=="goldberg" goto SKIP_OVERLAY_PROMPT
if "%PRESET_SKIP_PROMPTS%"=="1" goto SKIP_OVERLAY_PROMPT
if "%REFIX_NON_INTERACTIVE%"=="1" goto SKIP_OVERLAY_PROMPT
echo:
echo In-game Overlay: [1] ReFix  [2] Steam  [3] None
set /p "OVERLAY_CHOICE=Select Option [1-3] (Default: %OVERLAY_CHOICE%): "
:SKIP_OVERLAY_PROMPT

set "OVERLAY_MODE=refix"
if "%OVERLAY_CHOICE%"=="2" set "OVERLAY_MODE=steam"
if /i "%OVERLAY_CHOICE%"=="steam" set "OVERLAY_MODE=steam"
if "%OVERLAY_CHOICE%"=="3" set "OVERLAY_MODE=none"
if /i "%OVERLAY_CHOICE%"=="none" set "OVERLAY_MODE=none"

:: DLC Configuration
set "DLC_CHOICE=%PRESET_DLC_CHOICE%"
if "%DLC_CHOICE%"=="" set "DLC_CHOICE=1"
if "%PRESET_SKIP_PROMPTS%"=="1" goto SKIP_DLC_PROMPT
if "%REFIX_NON_INTERACTIVE%"=="1" goto SKIP_DLC_PROMPT
echo:
echo DLCs: [1] ALL  [2] NONE  [3] Custom Picker
set /p "DLC_CHOICE=Select Option [1-3] (Default: %DLC_CHOICE%): "
if "%DLC_CHOICE%"=="" set "DLC_CHOICE=1"
:SKIP_DLC_PROMPT

set "DLC_MODE=all"
set "DLCS=all"
if "%DLC_CHOICE%"=="2" (
    set "DLC_MODE=none"
    set "DLCS=none"
)
if "%DLC_CHOICE%"=="3" if not "%PRESET_SKIP_PROMPTS%"=="1" goto DLC_CUSTOM_SELECT
goto AFTER_DLC_SELECT

:DLC_CUSTOM_SELECT
set "DLC_MODE=custom"
set "TMP_DLC_OUT=%TEMP%\refix_dlc_sel_%RANDOM%.txt"
if not exist "%BIN_DIR%\select_dlcs.ps1" (
    set /p "DLCS=Enter DLC AppIDs [Comma-separated]: "
    goto AFTER_DLC_SELECT
)
powershell -NoProfile -ExecutionPolicy Bypass -File "%BIN_DIR%\select_dlcs.ps1" -AppId "%REAL_APPID%" -GameName "%GAME_NAME%" -OutputFile "%TMP_DLC_OUT%"
if not exist "%TMP_DLC_OUT%" goto AFTER_DLC_SELECT
set "DLC_MODE_SET="
for /f "usebackq delims=" %%L in ("%TMP_DLC_OUT%") do (
    if not defined DLC_MODE_SET (
        set "DLC_MODE=%%L"
        set "DLC_MODE_SET=1"
    ) else (
        set "DLCS=%%L"
    )
)
set "DLC_MODE_SET="
del "%TMP_DLC_OUT%" >nul 2>&1

:AFTER_DLC_SELECT
:: Firewall
set "FIREWALL_AUTO_APPLY=false"
if not "%ONLINE_MODE_NAME%"=="goldberg" goto AFTER_FIREWALL_PROMPT
set "FW_CHOICE=%PRESET_FIREWALL%"
if "%FW_CHOICE%"=="" set "FW_CHOICE=Y"
if not "%REFIX_FIREWALL%"=="" set "FW_CHOICE=%REFIX_FIREWALL%"
if "%PRESET_SKIP_PROMPTS%"=="1" goto APPLY_FW_CHOICE
if "%REFIX_NON_INTERACTIVE%"=="1" goto APPLY_FW_CHOICE
set /p "FW_CHOICE=Apply Windows Firewall rules for UDP %LAN_PORT%? [Y/N] (Default: %FW_CHOICE%): "
:APPLY_FW_CHOICE
if /i not "%FW_CHOICE%"=="N" set "FIREWALL_AUTO_APPLY=true"
:AFTER_FIREWALL_PROMPT

:: Portable Runtime
set "PORTABLE_CHOICE=%PRESET_PORTABLE_RUNTIME%"
if "%PORTABLE_CHOICE%"=="" set "PORTABLE_CHOICE=Y"
if not "%REFIX_PORTABLE_RUNTIME%"=="" set "PORTABLE_CHOICE=%REFIX_PORTABLE_RUNTIME%"
if "%PRESET_SKIP_PROMPTS%"=="1" goto APPLY_PORTABLE_CHOICE
if "%REFIX_NON_INTERACTIVE%"=="1" goto APPLY_PORTABLE_CHOICE
set /p "PORTABLE_CHOICE=Include portable DirectX runtime libraries? [Y/N] (Default: %PORTABLE_CHOICE%): "
:APPLY_PORTABLE_CHOICE
set "PORTABLE_RUNTIME=true"
if /i "%PORTABLE_CHOICE%"=="N" set "PORTABLE_RUNTIME=false"
if /i "%PORTABLE_CHOICE%"=="NO" set "PORTABLE_RUNTIME=false"

set "DISPLAY_ISOLATE_SAVES=%PRESET_ISOLATE_SAVES%"
if "%DISPLAY_ISOLATE_SAVES%"=="" set "DISPLAY_ISOLATE_SAVES=default"

echo:
echo ====================================================================
echo Starting ReFix Deployment... (%PRODUCT_LABEL%)
echo  Game: "%GAME_NAME%" ^| Engine: %ENGINE_TYPE% ^| AppID: %REAL_APPID%
echo  User: "%CUSTOM_USERNAME%" ^| SteamID: "%CUSTOM_STEAMID%" ^| Lang: %CUSTOM_LANGUAGE%
echo  Overlay: %OVERLAY_MODE% ^| IsolateSaves: %DISPLAY_ISOLATE_SAVES% ^| Region: %DEFAULT_REGION%
echo ====================================================================

set "REFIX_TARGET_DIR=%TARGET_DIR%"
set "REFIX_BIN_DIR=%BIN_DIR%"
set "REFIX_EXE_DIR=%EXE_DIR%"
set "REFIX_ENGINE_TYPE=%ENGINE_TYPE%"
set "REFIX_ONLINE_MODE=%ONLINE_MODE_NAME%"
set "REFIX_GAME_NAME=%GAME_NAME%"
set "REFIX_USER_NAME=%CUSTOM_USERNAME%"
set "REFIX_STEAM_ID=%CUSTOM_STEAMID%"
set "REFIX_REAL_APPID=%REAL_APPID%"
set "REFIX_MASK_APPID=%MASK_APPID%"
set "REFIX_LANGUAGE=%CUSTOM_LANGUAGE%"
set "REFIX_DLCS=%DLCS%"
set "REFIX_DLC_MODE=%DLC_MODE%"
set "REFIX_LISTEN_PORT=%LAN_PORT%"
set "REFIX_CUSTOM_BROADCASTS=%CUSTOM_BROADCASTS%"

if not exist "%BIN_DIR%\deploy_helper.ps1" (
    echo [ERROR] Required script missing: "%BIN_DIR%\deploy_helper.ps1"
    goto ERROR_EXIT
)

echo [1/4] Running ReFix deployment engine...
powershell -NoProfile -ExecutionPolicy Bypass -File "%BIN_DIR%\deploy_helper.ps1" -TargetDir "%TARGET_DIR%" -BinDir "%BIN_DIR%" -ExeDir "%EXE_DIR%" -EngineType "%ENGINE_TYPE%" -OnlineMode "%HELPER_MODE%" -GameName "%GAME_NAME%" -UserName "%CUSTOM_USERNAME%" -SteamId "%CUSTOM_STEAMID%" -RealAppId "%REAL_APPID%" -MaskAppId "%MASK_APPID%" -Language "%CUSTOM_LANGUAGE%" -DLCs "%DLCS%" -DLCMode "%DLC_MODE%" -ListenPort "%LAN_PORT%" -CustomBroadcasts "%CUSTOM_BROADCASTS%" -ArbitrationMode "%ARBITRATION_MODE%" -DefaultRegion "%DEFAULT_REGION%" -OverlayMode "%OVERLAY_MODE%" -PortableRuntime "%PORTABLE_RUNTIME%"
if errorlevel 1 (
    echo:
    echo [ERROR] Deployment engine reported failure! Aborting.
    goto ERROR_EXIT
)

:: ====================================================================
:: [2/4] Post-Deploy INI Patcher (applies optional preset INI overrides)
:: ====================================================================
echo [2/4] Applying optional preset overrides to ReFix.ini...
set "PATCH_INI_PATH=%EXE_DIR%\ReFix.ini"
set "PATCH_ISOLATE_SAVES=%PRESET_ISOLATE_SAVES%"
set "PATCH_FIRST_RUN_DIALOG=%PRESET_FIRST_RUN_DIALOG%"
set "PATCH_OVERLAY_SOUNDS=%PRESET_OVERLAY_SOUNDS%"
set "PATCH_OVERLAY_SHORTCUT=%PRESET_OVERLAY_SHORTCUT%"
set "PATCH_OVERLAY_OPEN_BEHAVIOR=%PRESET_OVERLAY_OPEN_BEHAVIOR%"
set "PATCH_NETWORK_MODE=%PRESET_NETWORK_MODE%"
set "PATCH_INTERNET_ACCESS=%PRESET_INTERNET_ACCESS%"
set "PATCH_LOCAL_IP=%PRESET_LOCAL_IP%"
set "PATCH_NETWORK_ADAPTER=%PRESET_NETWORK_ADAPTER%"
set "PATCH_IL2CPP_BRIDGE=%PRESET_IL2CPP_BRIDGE%"
set "PATCH_ONLINE_SERVICES=%PRESET_ONLINE_SERVICES%"
set "PATCH_DEFAULT_REGION=%PRESET_DEFAULT_REGION%"

if not exist "%PATCH_INI_PATH%" goto SKIP_INI_PATCH
powershell -NoProfile -ExecutionPolicy Bypass -Command "$p=$env:PATCH_INI_PATH; $lines=[System.Collections.Generic.List[string]]::new([string[]](Get-Content -LiteralPath $p -Encoding UTF8)); $rules=@(@('Overlay','IsolateSaves',$env:PATCH_ISOLATE_SAVES),@('Overlay','FirstRunDialog',$env:PATCH_FIRST_RUN_DIALOG),@('Overlay','Sounds',$env:PATCH_OVERLAY_SOUNDS),@('Overlay','Shortcut',$env:PATCH_OVERLAY_SHORTCUT),@('Overlay','OpenBehavior',$env:PATCH_OVERLAY_OPEN_BEHAVIOR),@('Network','Mode',$env:PATCH_NETWORK_MODE),@('Network','InternetAccess',$env:PATCH_INTERNET_ACCESS),@('Network','LocalIP',$env:PATCH_LOCAL_IP),@('Network','NetworkAdapter',$env:PATCH_NETWORK_ADAPTER),@('P2P','EnableIL2CPPBridge',$env:PATCH_IL2CPP_BRIDGE),@('Steam','OnlineServices',$env:PATCH_ONLINE_SERVICES),@('Photon','DefaultRegion',$env:PATCH_DEFAULT_REGION)); $applied=0; foreach($r in $rules){$sec=$r[0];$k=$r[1];$v=$r[2];if([string]::IsNullOrWhiteSpace($v)){continue};$inSec=$false;$secEnd=-1;$done=$false;for($i=0;$i -lt $lines.Count;$i++){$t=$lines[$i].Trim();if($t -match '^\[(.+)\]$'){if($inSec){$secEnd=$i;break};$inSec=($Matches[1] -ieq $sec);continue};if($inSec -and $t -match ('^'+[regex]::Escape($k)+'\s*=')){$lines[$i]=($k+' = '+$v);$done=$true;$applied++;break}};if(-not $done){if($inSec -and $secEnd -lt 0){$secEnd=$lines.Count};if($secEnd -ge 0){$lines.Insert($secEnd,($k+' = '+$v))}else{$lines.Add('');$lines.Add(('['+$sec+']'));$lines.Add(($k+' = '+$v))};$applied++}}; if($applied -gt 0){[System.IO.File]::WriteAllLines($p,$lines,[System.Text.UTF8Encoding]::new($false)); Write-Host ('  [OK] Applied ' + $applied + ' preset override(s) to ReFix.ini') -ForegroundColor Green} else {Write-Host '  [OK] No optional INI overrides set (kept ReFix defaults)'}"
:SKIP_INI_PATCH

if "%ONLINE_MODE_NAME%"=="valve" (
    echo [3/4] Copying Steam Shortcut scripts...
    if exist "%BIN_DIR%\add_steam_shortcut.ps1" copy /y "%BIN_DIR%\add_steam_shortcut.ps1" "%EXE_DIR%\add_steam_shortcut.ps1" >nul
    if exist "%BIN_DIR%\Install_ReFix_Steam_Shortcut.bat" copy /y "%BIN_DIR%\Install_ReFix_Steam_Shortcut.bat" "%EXE_DIR%\Install_ReFix_Steam_Shortcut.bat" >nul
) else (
    echo [3/4] Finalizing portable configuration...
)

if "%FIREWALL_AUTO_APPLY%"=="true" (
    echo [4/4] Configuring Windows Firewall rules...
    if exist "%BIN_DIR%\apply_firewall.ps1" (
        powershell -NoProfile -ExecutionPolicy Bypass -File "%BIN_DIR%\apply_firewall.ps1" -GameExe "%GAME_EXE_PATH%" -GameName "%GAME_NAME%" -LanPort "%LAN_PORT%" -Mode "%ONLINE_MODE_NAME%"
    )
) else (
    echo [4/4] Skipping Windows Firewall configuration...
)

echo:
echo [VERIFICATION] Verifying deployed files on disk...
if not exist "%EXE_DIR%\ReFix.ini" (
    echo [ERROR] Mandatory ReFix.ini missing in "%EXE_DIR%"
    goto ERROR_EXIT
)
if not exist "%EXE_DIR%\steam_appid.txt" (
    echo [ERROR] Mandatory steam_appid.txt missing in "%EXE_DIR%"
    goto ERROR_EXIT
)
echo [VERIFICATION OK] Deployed cleanly to "%EXE_DIR%".

:: Launch Offer
if "%GAME_EXE_PATH%"=="" goto SUCCESS_EXIT
if "%REFIX_NON_INTERACTIVE%"=="1" goto SUCCESS_EXIT
if /i "%PRESET_LAUNCH_AFTER_DEPLOY%"=="Y" goto DO_LAUNCH
if /i "%PRESET_LAUNCH_AFTER_DEPLOY%"=="N" goto SUCCESS_EXIT

echo:
set "LAUNCH_NOW=Y"
set /p "LAUNCH_NOW=Launch game now? [Y/N] (Default: Y): "
if /i "%LAUNCH_NOW%"=="N" goto SUCCESS_EXIT

:DO_LAUNCH
echo [LAUNCH] Starting "%GAME_NAME%"...
start "" "%GAME_EXE_PATH%"

:SUCCESS_EXIT
echo:
echo Deployment completed successfully.
echo:
if "%REFIX_NON_INTERACTIVE%"=="" (
    echo Press any key to exit...
    pause >nul
)
exit /b 0

:ERROR_EXIT
echo:
echo [FATAL ERROR] The operation could not be completed. Check the messages above.
echo:
if "%REFIX_NON_INTERACTIVE%"=="" (
    echo Press any key to exit...
    pause >nul
)
exit /b 1
