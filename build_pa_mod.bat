@echo off
setlocal enabledelayedexpansion
title Build Party Animals LAN Overhaul Mod

cd /d "%~dp0"
if not exist build_pa_mod\unpacked mkdir build_pa_mod\unpacked

where cl >nul 2>&1
if %ERRORLEVEL% equ 0 goto COMPILE

set "VCVARS="
if exist "%ProgramFiles%\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" set "VCVARS=%ProgramFiles%\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
if not defined VCVARS if exist "%ProgramFiles%\Microsoft Visual Studio\2022\Professional\VC\Auxiliary\Build\vcvars64.bat" set "VCVARS=%ProgramFiles%\Microsoft Visual Studio\2022\Professional\VC\Auxiliary\Build\vcvars64.bat"
if not defined VCVARS if exist "%ProgramFiles%\Microsoft Visual Studio\2022\Enterprise\VC\Auxiliary\Build\vcvars64.bat" set "VCVARS=%ProgramFiles%\Microsoft Visual Studio\2022\Enterprise\VC\Auxiliary\Build\vcvars64.bat"
if not defined VCVARS if exist "%ProgramFiles(x86)%\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" set "VCVARS=%ProgramFiles(x86)%\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
if defined VCVARS call "!VCVARS!" >nul 2>&1

:COMPILE
echo [*] Compiling pa_mod.dll...
cl /nologo /O2 /Zi /FS /EHsc /std:c++17 /utf-8 /LD /Fobuild_pa_mod\ /Isrc /Isrc\include src\games\party_animals\pa_mod.cpp src\games\party_animals\pa_hooks.cpp src\games\party_animals\pa_offline.cpp src\games\party_animals\pa_p2p_sync.cpp src\games\party_animals\pa_rooms.cpp src\games\party_animals\pa_services.cpp src\games\party_animals\pa_state.cpp src\refix_gql.cpp /Febuild_pa_mod\unpacked\pa_mod.dll /Fdbuild_pa_mod\pa_mod.pdb user32.lib kernel32.lib /link /DEBUG
if %ERRORLEVEL% neq 0 ( echo [!] Error compiling pa_mod.dll & exit /b 1 )

copy /Y src\games\party_animals\refixmod.json build_pa_mod\unpacked\refixmod.json >nul

echo [*] Updating SHA-256 hashes and packing refix.partyanimals.lan_overhaul.rfmod...
powershell -NoProfile -Command ^
  "$dllHash = (Get-FileHash 'build_pa_mod\unpacked\pa_mod.dll' -Algorithm SHA256).Hash.ToLower();" ^
  "$j = Get-Content 'build_pa_mod\unpacked\refixmod.json' -Raw;" ^
  "$j = $j -replace '\"pa_mod\.dll\":\s*\"[0-9a-fA-F]+\"', ('\"pa_mod.dll\": \"' + $dllHash + '\"');" ^
  "[System.IO.File]::WriteAllText((Resolve-Path 'build_pa_mod\unpacked\refixmod.json'), $j, (New-Object System.Text.UTF8Encoding($false)))"
if %ERRORLEVEL% neq 0 ( echo [!] Failed updating refixmod.json hash & exit /b 1 )

if not exist refix_mods mkdir refix_mods
bin\refixmod.exe pack build_pa_mod\unpacked refix_mods\refix.partyanimals.lan_overhaul.rfmod
if %ERRORLEVEL% neq 0 ( echo [!] refixmod pack failed & exit /b 1 )

powershell -NoProfile -Command ^
  "$modHash = (Get-FileHash 'refix_mods\refix.partyanimals.lan_overhaul.rfmod' -Algorithm SHA256).Hash.ToLower();" ^
  "$catPath = 'refix_mods\catalog.tsv';" ^
  "$lines = @(Get-Content $catPath | Where-Object { $_ -and -not $_.StartsWith(\"refix.partyanimals.lan_overhaul`t\") });" ^
  "$lines += \"refix.partyanimals.lan_overhaul`tParty Animals`tPartyAnimals.exe`t`t`trefix.partyanimals.lan_overhaul.rfmod`t$modHash\";" ^
  "[System.IO.File]::WriteAllLines((Resolve-Path $catPath), $lines, (New-Object System.Text.UTF8Encoding($false)))"
if %ERRORLEVEL% neq 0 ( echo [!] Failed updating refix_mods\catalog.tsv & exit /b 1 )

echo [OK] Built refix_mods\refix.partyanimals.lan_overhaul.rfmod
exit /b 0
