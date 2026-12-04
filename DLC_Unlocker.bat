@echo off
chcp 65001 >nul
setlocal disabledelayedexpansion
title ReFix - Universal DLC Unlocker v2.7.1 (SmokeAPI)

set "SCRIPT_DIR=%~dp0"
if "%SCRIPT_DIR:~-1%"=="\" set "SCRIPT_DIR=%SCRIPT_DIR:~0,-1%"
set "BIN_DIR=%SCRIPT_DIR%\bin"

echo ====================================================================
echo             ReFix - Universal DLC Unlocker (SmokeAPI)
echo ====================================================================
echo:

if not "%~1"=="" (
    set "TARGET_DIR=%~1"
    goto GOT_TARGET_DIR
)

echo Specify the target game folder path (where the game or Steam DLL lives):
echo  [1] Enter game folder path manually (Default)
echo  [2] Select game folder using File Explorer (GUI Picker)
echo  [3] Apply to CURRENT folder (%SCRIPT_DIR%)
echo:
set "TARGET_CHOICE="
set /p "TARGET_CHOICE=Select [1-3] or paste folder path directly (Default: 1): "
if "%TARGET_CHOICE%"=="" set "TARGET_CHOICE=1"

if "%TARGET_CHOICE%"=="1" goto MANUAL_TARGET_INPUT
if "%TARGET_CHOICE%"=="2" goto PICKER_TARGET_INPUT
if "%TARGET_CHOICE%"=="3" (
    set "TARGET_DIR=%SCRIPT_DIR%"
    goto GOT_TARGET_DIR
)

:: Allow pasting a folder path directly at the prompt
set "TARGET_DIR=%TARGET_CHOICE%"
goto GOT_TARGET_DIR

:PICKER_TARGET_INPUT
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
    echo [NOTICE] No folder was selected or operation was cancelled.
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
echo Analyzing Game Directory: "%TARGET_DIR%"
echo:

set "ENGINE_TYPE=Native"
set "EXE_DIR=%TARGET_DIR%"
set "GAME_EXE_PATH="
set "DEFAULT_GAME_NAME="
set "DETECTED_APPID="

if exist "%BIN_DIR%\detect_game.ps1" (
    for /f "usebackq tokens=1,* delims==" %%A in (`powershell -NoProfile -ExecutionPolicy Bypass -File "%BIN_DIR%\detect_game.ps1" -TargetDir "%TARGET_DIR%" ^<nul`) do (
        if /i "%%A"=="ENGINE_TYPE" set "ENGINE_TYPE=%%B"
        if /i "%%A"=="EXE_DIR" set "EXE_DIR=%%B"
        if /i "%%A"=="GAME_EXE_PATH" set "GAME_EXE_PATH=%%B"
        if /i "%%A"=="GAME_NAME" set "DEFAULT_GAME_NAME=%%B"
        if /i "%%A"=="DETECTED_APPID" set "DETECTED_APPID=%%B"
    )
)

if "%DEFAULT_GAME_NAME%"=="" (
    for %%I in ("%TARGET_DIR%") do set "DEFAULT_GAME_NAME=%%~nxI"
)

echo [DETECTION] Engine: %ENGINE_TYPE% ^| AppID: %DETECTED_APPID%
if not "%GAME_EXE_PATH%"=="" echo [DETECTION] Executable: "%GAME_EXE_PATH%"
echo:

set "GAME_NAME="
set /p "GAME_NAME=Enter Game Name (Default: %DEFAULT_GAME_NAME%): "
if "%GAME_NAME%"=="" set "GAME_NAME=%DEFAULT_GAME_NAME%"

echo:
echo DLC Unlocker Options (downloads latest SmokeAPI from GitHub):
echo  [1] Unlock ALL DLCs (Universal auto-unlock mode)
echo  [2] Choose specific DLCs to unlock (Steam catalog or manual IDs)
echo  [3] Unlock NO DLCs (Keep SmokeAPI with original ownership)
echo  [4] Uninstall SmokeAPI (Restore ReFix / original Steam DLLs)
echo  [5] Check DLC Unlocker installation status
echo:
set "ACTION_CHOICE="
set /p "ACTION_CHOICE=Select Option [1-5] (Default: 1): "
if "%ACTION_CHOICE%"=="" set "ACTION_CHOICE=1"

if "%ACTION_CHOICE%"=="4" goto DO_UNINSTALL
if "%ACTION_CHOICE%"=="5" goto DO_STATUS

set "APPID="
if not "%DETECTED_APPID%"=="" if not "%DETECTED_APPID%"=="480" (
    set /p "APPID=Enter Real Steam AppID (Default: %DETECTED_APPID%): "
    if "%APPID%"=="" set "APPID=%DETECTED_APPID%"
) else (
    set /p "APPID=Enter Real Steam AppID: "
)

set "DLC_MODE=all"
if "%ACTION_CHOICE%"=="2" set "DLC_MODE=custom"
if "%ACTION_CHOICE%"=="3" set "DLC_MODE=none"

echo:
if exist "%BIN_DIR%\dlc_unlocker.ps1" (
    powershell -NoProfile -ExecutionPolicy Bypass -File "%BIN_DIR%\dlc_unlocker.ps1" -TargetDir "%TARGET_DIR%" -BinDir "%BIN_DIR%" -Action "install" -AppId "%APPID%" -GameName "%GAME_NAME%" -DLCMode "%DLC_MODE%"
    set "PS_ERR=%ERRORLEVEL%"
    if "%PS_ERR%"=="2" goto CANCEL_EXIT
    if not "%PS_ERR%"=="0" goto ERROR_EXIT
) else (
    echo [ERROR] Could not find %BIN_DIR%\dlc_unlocker.ps1
    goto ERROR_EXIT
)
goto AFTER_ACTION

:DO_UNINSTALL
echo:
if exist "%BIN_DIR%\dlc_unlocker.ps1" (
    powershell -NoProfile -ExecutionPolicy Bypass -File "%BIN_DIR%\dlc_unlocker.ps1" -TargetDir "%TARGET_DIR%" -BinDir "%BIN_DIR%" -Action "uninstall"
    if errorlevel 1 goto ERROR_EXIT
)
goto AFTER_ACTION

:DO_STATUS
echo:
if exist "%BIN_DIR%\dlc_unlocker.ps1" (
    powershell -NoProfile -ExecutionPolicy Bypass -File "%BIN_DIR%\dlc_unlocker.ps1" -TargetDir "%TARGET_DIR%" -BinDir "%BIN_DIR%" -Action "status"
    if errorlevel 1 goto ERROR_EXIT
)
goto AFTER_ACTION

:AFTER_ACTION
echo:
if not "%GAME_EXE_PATH%"=="" (
    if "%REFIX_NON_INTERACTIVE%"=="1" goto SUCCESS_EXIT
    set "LAUNCH_NOW="
    set /p "LAUNCH_NOW=Launch game now? [Y/N] (Default: N): "
    if /i "%LAUNCH_NOW%"=="Y" (
        start "" "%GAME_EXE_PATH%"
    )
)

:SUCCESS_EXIT
echo:
echo Operation completed.
if "%REFIX_NON_INTERACTIVE%"=="" (
    echo Press any key to exit...
    pause >nul
)
exit /b 0

:CANCEL_EXIT
echo:
echo Operation cancelled by user.
if "%REFIX_NON_INTERACTIVE%"=="" (
    echo Press any key to exit...
    pause >nul
)
exit /b 0

:ERROR_EXIT
echo:
echo [FATAL ERROR] The operation could not be completed. Check the messages above.
if "%REFIX_NON_INTERACTIVE%"=="" (
    echo Press any key to exit...
    pause >nul
)
exit /b 1
