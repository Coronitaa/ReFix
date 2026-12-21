$ErrorActionPreference = "Stop"

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$binDir = Join-Path $repoRoot "bin"
$detectScript = Join-Path $binDir "detect_game.ps1"
$deployScript = Join-Path $binDir "deploy_helper.ps1"
$uninstallBat = Join-Path $repoRoot "Uninstall_ReFix.bat"
$eacBypassBin = Join-Path $binDir "refix_eac_bypass.exe"

if (-not (Test-Path -LiteralPath $eacBypassBin)) {
    throw "Missing $eacBypassBin (compile tools/eac_bypass/main.cpp first)"
}

$tmpRoot = Join-Path $env:TEMP ("refix_test_deploy_eac_" + $PID)
if (Test-Path -LiteralPath $tmpRoot) { Remove-Item -LiteralPath $tmpRoot -Recurse -Force }
New-Item -ItemType Directory -Path $tmpRoot -Force | Out-Null

function Assert-True([bool]$Cond, [string]$Msg) {
    if (-not $Cond) { throw "ASSERTION FAILED: $Msg" }
}

function Write-MinimalPe64([string]$Path, [byte[]]$TrailingMagic = @()) {
    # Minimal valid PE x64 header (DOS + PE\0\0 + COFF Machine=0x8664 + PE32+ OptionalHeader)
    $buf = New-Object byte[] (512 + $TrailingMagic.Length)
    $buf[0] = 0x4D; $buf[1] = 0x5A # MZ
    [System.BitConverter]::GetBytes([int]0x80).CopyTo($buf, 0x3C)
    $buf[0x80] = 0x50; $buf[0x81] = 0x45 # PE\0\0
    [System.BitConverter]::GetBytes([uint16]0x8664).CopyTo($buf, 0x84) # AMD64
    [System.BitConverter]::GetBytes([uint16]1).CopyTo($buf, 0x86)      # NumberOfSections
    [System.BitConverter]::GetBytes([uint16]0xF0).CopyTo($buf, 0x94)   # SizeOfOptionalHeader
    [System.BitConverter]::GetBytes([uint16]0x20B).CopyTo($buf, 0x98)  # PE32+
    if ($TrailingMagic.Length -gt 0) {
        [System.Array]::Copy($TrailingMagic, 0, $buf, 512, $TrailingMagic.Length)
    }
    [System.IO.File]::WriteAllBytes($Path, $buf)
}

function Parse-Detect([string]$Dir) {
    $out = & powershell -NoProfile -ExecutionPolicy Bypass -File $detectScript -TargetDir $Dir
    $map = @{}
    foreach ($line in $out) {
        if ($line -match "^([^=]+)=(.*)$") { $map[$Matches[1].Trim()] = $Matches[2].Trim() }
    }
    return $map
}

try {
    # -----------------------------------------------------------------
    # Case 1: NightReign-like EAC + unrelated Shader_Data (not Unity)
    # -----------------------------------------------------------------
    $c1 = Join-Path $tmpRoot "nightreign_case"
    $c1Game = Join-Path $c1 "Game"
    $c1Shader = Join-Path $c1Game "Shader_Data"
    $c1Eac = Join-Path $c1Game "EasyAntiCheat"
    New-Item -ItemType Directory -Path $c1Shader, $c1Eac -Force | Out-Null

    $c1Exe = Join-Path $c1Game "nightreign.exe"
    Write-MinimalPe64 $c1Exe
    [System.IO.File]::WriteAllBytes((Join-Path $c1Shader "cache.bin"), [byte[]](1,2,3,4))
    [System.IO.File]::WriteAllBytes((Join-Path $c1Game "steam_api64.dll"), [System.Text.Encoding]::ASCII.GetBytes("ORIGINAL_VALVE_DLL_PLACEHOLDER"))
    $origEacBytes = [System.Text.Encoding]::ASCII.GetBytes("ORIGINAL_EAC_LAUNCHER_BYTES")
    $c1EacExe = Join-Path $c1Game "start_protected_game.exe"
    [System.IO.File]::WriteAllBytes($c1EacExe, $origEacBytes)
    [System.IO.File]::WriteAllText((Join-Path $c1Eac "Settings.json"), '{"executable": "nightreign.exe"}')

    $d1 = Parse-Detect $c1
    Assert-True ($d1["ENGINE_TYPE"] -eq "Native") "Case 1 expected Native, got $($d1['ENGINE_TYPE'])"
    Assert-True ($d1["HAS_EAC"] -eq "True") "Case 1 expected HAS_EAC=True"
    Assert-True ($d1["GAME_EXE_PATH"] -eq $c1Exe) "Case 1 expected nightreign.exe, got $($d1['GAME_EXE_PATH'])"

    & powershell -NoProfile -ExecutionPolicy Bypass -File $deployScript `
        -TargetDir $c1 -BinDir $binDir -ExeDir $c1Game `
        -OnlineMode "goldberg" -GameName "nightreign" -RealAppId "2622380" -MaskAppId "2622380" -PortableRuntime "N" | Out-Null
    Assert-True ($LASTEXITCODE -eq 0) "Case 1 deploy_helper exited with $LASTEXITCODE"

    $ini1 = Get-Content (Join-Path $c1Game "ReFix.ini") -Raw
    Assert-True ($ini1 -match "EngineType=Native") "Case 1 ReFix.ini should have EngineType=Native"
    Assert-True (Test-Path -LiteralPath "$c1EacExe.refix_orig") "Case 1 missing .refix_orig backup"
    Assert-True (([System.Text.Encoding]::ASCII.GetString([System.IO.File]::ReadAllBytes($c1EacExe))).Contains("REFIX_EAC_BYPASS")) "Case 1 start_protected_game.exe not replaced by bypass shim"
    Assert-True (-not (Test-Path -LiteralPath (Join-Path $c1Game "winhttp.dll"))) "Case 1 winhttp.dll must remain omitted when native steam_api64 hook exists"

    # Physical execution check of deployed EAC bypass shim -> spawns child target & preserves args + exit code
    $childSrc = Join-Path $tmpRoot "probe_child.cpp"
    $childCode = @'
#include <windows.h>
#include <cstdio>
#include <string>
static std::string ToUtf8(const wchar_t* w) {
    if (!w || !*w) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    std::string s(n > 0 ? n - 1 : 0, '\0');
    if (n > 1) WideCharToMultiByte(CP_UTF8, 0, w, -1, &s[0], n, nullptr, nullptr);
    return s;
}
int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR cmd, int) {
    wchar_t cwd[MAX_PATH] = {};
    GetCurrentDirectoryW(MAX_PATH, cwd);
    FILE* f = nullptr;
    fopen_s(&f, "probe_out.txt", "wb");
    if (f) {
        std::string uCwd = ToUtf8(cwd);
        std::string uCmd = ToUtf8(cmd);
        fprintf(f, "CWD=%s\nARGS=%s\n", uCwd.c_str(), uCmd.c_str());
        fclose(f);
    }
    return 42;
}
'@
    [System.IO.File]::WriteAllText($childSrc, $childCode)
    $compileArgs = "`"$childSrc`" /Fe`"$c1Exe`" user32.lib kernel32.lib /link /SUBSYSTEM:WINDOWS"
    $vcVars = @(
        "$env:ProgramFiles\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat",
        "$env:ProgramFiles\Microsoft Visual Studio\18\Professional\VC\Auxiliary\Build\vcvars64.bat",
        "$env:ProgramFiles\Microsoft Visual Studio\18\Enterprise\VC\Auxiliary\Build\vcvars64.bat",
        "$env:ProgramFiles\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat",
        "$env:ProgramFiles\Microsoft Visual Studio\2022\Professional\VC\Auxiliary\Build\vcvars64.bat",
        "$env:ProgramFiles\Microsoft Visual Studio\2022\Enterprise\VC\Auxiliary\Build\vcvars64.bat",
        "${env:ProgramFiles(x86)}\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
    ) | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
    if ((Get-Command cl.exe -ErrorAction SilentlyContinue)) {
        $compileCmd = "cl /nologo /O2 /EHsc /utf-8 $compileArgs"
    } elseif ($vcVars) {
        $compileCmd = "call `"$vcVars`" >nul 2>&1 && cl /nologo /O2 /EHsc /utf-8 $compileArgs"
    } else {
        throw "Could not find cl.exe or vcvars64.bat to compile probe_child.exe"
    }
    cmd /c $compileCmd | Out-Null
    Assert-True ($LASTEXITCODE -eq 0) "Failed to compile probe_child.exe"

    $p = Start-Process -FilePath $c1EacExe -ArgumentList '--foo', '"bar baz"' -Wait -PassThru
    Assert-True ($p.ExitCode -eq 42) "EAC bypass shim expected child exit code 42, got $($p.ExitCode)"
    $probeOut = Get-Content (Join-Path $c1Game "probe_out.txt") -Raw
    Assert-True ($probeOut -match "ARGS=--foo `"bar baz`"") "EAC bypass shim did not preserve arguments: $probeOut"

    # Uninstall must restore original start_protected_game.exe from .refix_orig
    $env:REFIX_NON_INTERACTIVE = "1"
    cmd /c "`"$uninstallBat`" `"$c1`"" | Out-Null
    Remove-Item Env:REFIX_NON_INTERACTIVE -ErrorAction SilentlyContinue
    Assert-True (-not (Test-Path -LiteralPath "$c1EacExe.refix_orig")) "Uninstall left .refix_orig behind"
    $restoredEac = [System.IO.File]::ReadAllBytes($c1EacExe)
    Assert-True (([System.Text.Encoding]::ASCII.GetString($restoredEac)) -eq "ORIGINAL_EAC_LAUNCHER_BYTES") "Uninstall did not restore original start_protected_game.exe"
    Write-Output "[PASS] Case 1: NightReign-like EAC + Shader_Data detection, bypass execution, and uninstall restore"

    # -----------------------------------------------------------------
    # Case 2: Unreal UE5 Steamv164 single-DLL placement (no duplicate in ExeDir)
    # -----------------------------------------------------------------
    $c2 = Join-Path $tmpRoot "ue5_case"
    $c2Bin = Join-Path $c2 "MyGame\Binaries\Win64"
    $c2Sw = Join-Path $c2 "Engine\Binaries\ThirdParty\Steamworks\Steamv164\Win64"
    New-Item -ItemType Directory -Path $c2Bin, $c2Sw -Force | Out-Null
    Write-MinimalPe64 (Join-Path $c2Bin "MyGame-Win64-Shipping.exe")
    [System.IO.File]::WriteAllBytes((Join-Path $c2Sw "steam_api64.dll"), [System.Text.Encoding]::ASCII.GetBytes("ORIG_UE_STEAM"))

    $d2 = Parse-Detect $c2
    Assert-True ($d2["ENGINE_TYPE"] -eq "Unreal") "Case 2 expected Unreal, got $($d2['ENGINE_TYPE'])"

    & powershell -NoProfile -ExecutionPolicy Bypass -File $deployScript `
        -TargetDir $c2 -BinDir $binDir -ExeDir $c2Bin `
        -OnlineMode "goldberg" -GameName "MyGame" -RealAppId "2870790" -MaskAppId "2870790" -PortableRuntime "N" | Out-Null
    Assert-True ($LASTEXITCODE -eq 0) "Case 2 deploy_helper exited with $LASTEXITCODE"
    Assert-True (Test-Path -LiteralPath (Join-Path $c2Sw "steam_api64.dll")) "Case 2 missing Steamv164 steam_api64.dll"
    Assert-True (-not (Test-Path -LiteralPath (Join-Path $c2Bin "steam_api64.dll"))) "Case 2 should NOT duplicate steam_api64.dll in ExeDir"
    Assert-True (Test-Path -LiteralPath (Join-Path $c2Bin "winmm.dll")) "Case 2 missing winmm.dll in ExeDir"
    Write-Output "[PASS] Case 2: UE5 Steamv164 single-DLL placement + winmm.dll"

    # -----------------------------------------------------------------
    # Case 3: Non-Unreal game with bare Engine\ folder must stay Native
    # -----------------------------------------------------------------
    $c3 = Join-Path $tmpRoot "non_ue_engine_dir"
    New-Item -ItemType Directory -Path (Join-Path $c3 "Engine") -Force | Out-Null
    Write-MinimalPe64 (Join-Path $c3 "MyApp.exe")
    $d3 = Parse-Detect $c3
    Assert-True ($d3["ENGINE_TYPE"] -eq "Native") "Case 3 bare Engine folder expected Native, got $($d3['ENGINE_TYPE'])"
    Write-Output "[PASS] Case 3: Non-Unreal bare Engine folder guard"

    # -----------------------------------------------------------------
    # Case 4: Unity with Game_Data\Managed + Plugins\x86_64 (Steam + EOS) + stray ExeDir proxy cleanup
    # -----------------------------------------------------------------
    $c4 = Join-Path $tmpRoot "unity_case"
    $c4Managed = Join-Path $c4 "TestGame_Data\Managed"
    $c4Plug = Join-Path $c4 "TestGame_Data\Plugins\x86_64"
    New-Item -ItemType Directory -Path $c4Managed, $c4Plug -Force | Out-Null
    Write-MinimalPe64 (Join-Path $c4 "TestGame.exe")
    [System.IO.File]::WriteAllBytes((Join-Path $c4Plug "steam_api64.dll"), [System.Text.Encoding]::ASCII.GetBytes("ORIG_UNITY_STEAM"))
    [System.IO.File]::WriteAllBytes((Join-Path $c4Plug "EOSSDK-Win64-Shipping.dll"), [System.Text.Encoding]::ASCII.GetBytes("ORIG_UNITY_EOS"))
    # Simulate stale ReFix copy in root ExeDir
    [System.IO.File]::WriteAllBytes((Join-Path $c4 "steam_api64.dll"), [System.Text.Encoding]::ASCII.GetBytes("STALE_ReFix_PROXY"))

    $d4 = Parse-Detect $c4
    Assert-True ($d4["ENGINE_TYPE"] -eq "Unity") "Case 4 expected Unity, got $($d4['ENGINE_TYPE'])"

    & powershell -NoProfile -ExecutionPolicy Bypass -File $deployScript `
        -TargetDir $c4 -BinDir $binDir -ExeDir $c4 `
        -OnlineMode "goldberg" -GameName "TestGame" -RealAppId "1478500" -MaskAppId "1478500" -PortableRuntime "N" | Out-Null
    Assert-True ($LASTEXITCODE -eq 0) "Case 4 deploy_helper exited with $LASTEXITCODE"
    Assert-True (Test-Path -LiteralPath (Join-Path $c4Plug "steam_api64_original.dll")) "Case 4 missing Unity steam_api64_original.dll"
    Assert-True (Test-Path -LiteralPath (Join-Path $c4Plug "EOSSDK_original.dll")) "Case 4 missing Unity EOSSDK_original.dll"
    Assert-True (-not (Test-Path -LiteralPath (Join-Path $c4 "steam_api64.dll"))) "Case 4 stale ReFix proxy in ExeDir should be cleaned"
    Write-Output "[PASS] Case 4: Unity Plugins\x86_64 Steam+EOS deploy & stray proxy cleanup"

    # -----------------------------------------------------------------
    # Case 5: Godot self-contained embedded GDPC trailer
    # -----------------------------------------------------------------
    $c5 = Join-Path $tmpRoot "godot_embedded"
    New-Item -ItemType Directory -Path $c5 -Force | Out-Null
    Write-MinimalPe64 (Join-Path $c5 "DirtTownLike.exe") ([System.Text.Encoding]::ASCII.GetBytes("GDPC"))
    $d5 = Parse-Detect $c5
    Assert-True ($d5["ENGINE_TYPE"] -eq "Godot") "Case 5 expected Godot for embedded GDPC, got $($d5['ENGINE_TYPE'])"
    Write-Output "[PASS] Case 5: Godot embedded GDPC detection"

    # -----------------------------------------------------------------
    # Case 6: ReFix LAN (lanoffline) deploy without Steam Online helpers & InternetAccess=allow
    # -----------------------------------------------------------------
    $c6 = Join-Path $tmpRoot "lanoffline_case"
    $c6Plug = Join-Path $c6 "TestGame_Data\Plugins\x86_64"
    New-Item -ItemType Directory -Path (Join-Path $c6 "TestGame_Data\Managed"), $c6Plug -Force | Out-Null
    Write-MinimalPe64 (Join-Path $c6 "TestGame.exe")
    [System.IO.File]::WriteAllBytes((Join-Path $c6Plug "steam_api64.dll"), [System.Text.Encoding]::ASCII.GetBytes("ORIG_UNITY_STEAM"))
    # Plant stale Steam Online helper artifacts from an older Mixed deploy to verify cleanup
    [System.IO.File]::WriteAllBytes((Join-Path $c6Plug "refix_steamhost64.exe"), [System.Text.Encoding]::ASCII.GetBytes("STALE_HOST"))
    [System.IO.File]::WriteAllBytes((Join-Path $c6Plug "refix_steamlink64.dll"), [System.Text.Encoding]::ASCII.GetBytes("STALE_LINK"))

    & powershell -NoProfile -ExecutionPolicy Bypass -File $deployScript `
        -TargetDir $c6 -BinDir $binDir -ExeDir $c6 `
        -OnlineMode "lanoffline" -OverlayMode "steam" -GameName "TestLanOnly" -RealAppId "1478500" -MaskAppId "1478500" -PortableRuntime "N" | Out-Null
    Assert-True ($LASTEXITCODE -eq 0) "Case 6 lanoffline deploy_helper exited with $LASTEXITCODE"
    Assert-True (-not (Test-Path -LiteralPath (Join-Path $c6Plug "refix_steamhost64.exe"))) "Case 6 lanoffline must remove refix_steamhost64.exe"
    Assert-True (-not (Test-Path -LiteralPath (Join-Path $c6Plug "refix_steamlink64.dll"))) "Case 6 lanoffline must remove refix_steamlink64.dll"
    $deployedBytes = (Get-Item -LiteralPath (Join-Path $c6Plug "steam_api64.dll")).Length
    $pureBytes = (Get-Item -LiteralPath (Join-Path $binDir "lan_offline\steam_api64.dll")).Length
    Assert-True ($deployedBytes -eq $pureBytes) "Case 6 must deploy bin\lan_offline\steam_api64.dll"
    $ini6 = Get-Content (Join-Path $c6 "ReFix.ini") -Raw
    Assert-True ($ini6 -match "InternetAccess\s*=\s*allow") "Case 6 ReFix.ini must preserve InternetAccess = allow"
    Assert-True ($ini6 -match "BlockSteamOverlay\s*=\s*true") "Case 6 ReFix.ini must block Steam overlay in ReFix LAN"
    Write-Output "[PASS] Case 6: ReFix LAN (lanoffline) deploy without Steam helpers & InternetAccess=allow"

    # ------------------------------------------------------------------
    # Case 7: NetworkAdapter pinning via deploy_helper & select_adapter syntax
    # ------------------------------------------------------------------
    $selectAdapterScript = Join-Path $binDir "select_adapter.ps1"
    Assert-True (Test-Path -LiteralPath $selectAdapterScript) "Case 7 select_adapter.ps1 must exist"
    $parseErrors = $null
    $null = [System.Management.Automation.Language.Parser]::ParseFile($selectAdapterScript, [ref]$null, [ref]$parseErrors)
    Assert-True ($parseErrors.Count -eq 0) "Case 7 select_adapter.ps1 syntax error"

    & powershell -NoProfile -ExecutionPolicy Bypass -File $deployScript `
        -TargetDir $c6 -BinDir $binDir -ExeDir $c6 `
        -OnlineMode "lanoffline" -OverlayMode "refix" -GameName "TestLanOnly" -RealAppId "1478500" -MaskAppId "1478500" -PortableRuntime "N" -NetworkAdapter "wg0" | Out-Null
    Assert-True ($LASTEXITCODE -eq 0) "Case 7 deploy_helper with -NetworkAdapter exited with $LASTEXITCODE"
    $ini7 = Get-Content (Join-Path $c6 "ReFix.ini") -Raw
    Assert-True ($ini7 -match "NetworkAdapter\s*=\s*wg0") "Case 7 ReFix.ini must contain NetworkAdapter = wg0"
    & powershell -NoProfile -ExecutionPolicy Bypass -File $deployScript `
        -TargetDir $c6 -BinDir $binDir -ExeDir $c6 `
        -OnlineMode "lanoffline" -OverlayMode "refix" -GameName "TestLanOnly" -RealAppId "1478500" -MaskAppId "1478500" -PortableRuntime "N" -NetworkAdapter "__AUTO__" | Out-Null
    Assert-True ($LASTEXITCODE -eq 0) "Case 7 deploy_helper with __AUTO__ exited with $LASTEXITCODE"
    $ini7Auto = Get-Content (Join-Path $c6 "ReFix.ini") -Raw
    Assert-True ($ini7Auto -notmatch "NetworkAdapter\s*=\s*wg0") "Case 7 __AUTO__ must clear NetworkAdapter"
    Write-Output "[PASS] Case 7: NetworkAdapter pinning, __AUTO__ clear, and select_adapter.ps1 syntax"

    # ------------------------------------------------------------------
    # Case 8: SteamStub PE .bind section-header detection (#24)
    # ------------------------------------------------------------------
    $parseErrs = $null
    $deployAst = [System.Management.Automation.Language.Parser]::ParseFile($deployScript, [ref]$null, [ref]$parseErrs)
    Assert-True ($parseErrs.Count -eq 0) "Case 8 deploy_helper.ps1 parse error"
    $stubFnAst = $deployAst.Find({
        param($node)
        $node -is [System.Management.Automation.Language.FunctionDefinitionAst] -and $node.Name -eq "Test-IsSteamStubProtected"
    }, $true)
    Assert-True ($null -ne $stubFnAst) "Case 8 deploy_helper.ps1 must define Test-IsSteamStubProtected"
    Invoke-Expression $stubFnAst.Extent.Text

    function Write-PeWithSections([string]$Path, [string[]]$SectionNames, [byte[]]$TrailingPayload = @()) {
        $secStart = 0x188
        $dataStart = [Math]::Max(512, $secStart + 40 * $SectionNames.Length)
        $buf = New-Object byte[] ($dataStart + $TrailingPayload.Length)
        $buf[0] = 0x4D; $buf[1] = 0x5A
        [System.BitConverter]::GetBytes([int]0x80).CopyTo($buf, 0x3C)
        $buf[0x80] = 0x50; $buf[0x81] = 0x45
        [System.BitConverter]::GetBytes([uint16]0x8664).CopyTo($buf, 0x84)
        [System.BitConverter]::GetBytes([uint16]$SectionNames.Length).CopyTo($buf, 0x86)
        [System.BitConverter]::GetBytes([uint16]0xF0).CopyTo($buf, 0x94)
        [System.BitConverter]::GetBytes([uint16]0x20B).CopyTo($buf, 0x98)
        for ($i = 0; $i -lt $SectionNames.Length; $i++) {
            $nameBytes = [System.Text.Encoding]::ASCII.GetBytes($SectionNames[$i])
            $copyLen = [Math]::Min(8, $nameBytes.Length)
            [System.Array]::Copy($nameBytes, 0, $buf, $secStart + ($i * 40), $copyLen)
        }
        if ($TrailingPayload.Length -gt 0) {
            [System.Array]::Copy($TrailingPayload, 0, $buf, $dataStart, $TrailingPayload.Length)
        }
        [System.IO.File]::WriteAllBytes($Path, $buf)
    }

    $c8 = Join-Path $tmpRoot "steamstub_pe_case"
    New-Item -ItemType Directory -Path $c8 -Force | Out-Null
    $c8DrmFree = Join-Path $c8 "drm_free_bind_string.exe"
    $c8Packed = Join-Path $c8 "packed_steamstub.exe"
    $c8PackedUpper = Join-Path $c8 "packed_steamstub_upper.exe"
    $c8Truncated = Join-Path $c8 "truncated_non_pe.exe"

    Write-PeWithSections $c8DrmFree @(".text", ".rdata") ([System.Text.Encoding]::ASCII.GetBytes("some.function.bind(this) in code"))
    Write-PeWithSections $c8Packed @(".text", ".bind")
    Write-PeWithSections $c8PackedUpper @(".text", ".BIND")
    [System.IO.File]::WriteAllBytes($c8Truncated, [byte[]](0x4D, 0x5A, 0x90, 0x00))

    Assert-True (-not (Test-IsSteamStubProtected -ExePath $c8DrmFree)) "Case 8 DRM-free PE containing '.bind(' string must NOT trigger SteamStub"
    Assert-True (Test-IsSteamStubProtected -ExePath $c8Packed) "Case 8 PE with '.bind' section header MUST trigger SteamStub"
    Assert-True (Test-IsSteamStubProtected -ExePath $c8PackedUpper) "Case 8 PE with '.BIND' section header MUST trigger SteamStub"
    Assert-True (-not (Test-IsSteamStubProtected -ExePath $c8Truncated)) "Case 8 truncated/non-PE file must return false cleanly"
    Write-Output "[PASS] Case 8: SteamStub PE .bind section-header detection"

    # ------------------------------------------------------------------
    # Case 9: Uninstall removes only known ReFix BepInEx files; user mods
    # survive with or without the .refix_bepinex marker, and without the
    # marker only plugins deploy recorded in .refix_installed are removed
    # ------------------------------------------------------------------
    $c9User = Join-Path $tmpRoot "user_bepinex_case"
    New-Item -ItemType Directory -Path (Join-Path $c9User "BepInEx\plugins") -Force | Out-Null
    New-Item -ItemType Directory -Path (Join-Path $c9User "BepInEx\config") -Force | Out-Null
    [System.IO.File]::WriteAllText((Join-Path $c9User "ReFix.ini"), "[Steam]`r`nRealAppId = 480`r`n")
    [System.IO.File]::WriteAllText((Join-Path $c9User "doorstop_config.ini"), "[General]`r`nenabled=true`r`n")
    [System.IO.File]::WriteAllText((Join-Path $c9User "winhttp.dll"), "USER_DOORSTOP_BINARY")
    [System.IO.File]::WriteAllText((Join-Path $c9User "BepInEx\plugins\UserMod.dll"), "USER_MOD_BYTES")
    [System.IO.File]::WriteAllText((Join-Path $c9User "BepInEx\config\UserMod.cfg"), "key=val")
    [System.IO.File]::WriteAllText((Join-Path $c9User "BepInEx\plugins\UniversalPhotonFix.dll"), "REFIX_PLUGIN")
    [System.IO.File]::WriteAllText((Join-Path $c9User "BepInEx\plugins\NekogiriFix.dll"), "USER_PLUGIN_BYTES")
    # Deploy added UniversalPhotonFix to the user's BepInEx and recorded it;
    # NekogiriFix was never recorded, so it is the user's and must stay.
    [System.IO.File]::WriteAllText((Join-Path $c9User ".refix_installed"), "BepInEx\plugins\UniversalPhotonFix.dll`r`n")

    $env:REFIX_NON_INTERACTIVE = "1"
    cmd /c "`"$uninstallBat`" `"$c9User`"" | Out-Null
    Assert-True (-not (Test-Path -LiteralPath (Join-Path $c9User "ReFix.ini"))) "Case 9a must remove ReFix.ini"
    Assert-True (-not (Test-Path -LiteralPath (Join-Path $c9User "BepInEx\plugins\UniversalPhotonFix.dll"))) "Case 9a must remove the recorded ReFix UniversalPhotonFix.dll"
    Assert-True (Test-Path -LiteralPath (Join-Path $c9User "BepInEx\plugins\NekogiriFix.dll")) "Case 9a must preserve unrecorded user NekogiriFix.dll without marker"
    Assert-True (Test-Path -LiteralPath (Join-Path $c9User "BepInEx\plugins\UserMod.dll")) "Case 9a must preserve user BepInEx plugins"
    Assert-True (Test-Path -LiteralPath (Join-Path $c9User "BepInEx\config\UserMod.cfg")) "Case 9a must preserve user BepInEx config"
    Assert-True (Test-Path -LiteralPath (Join-Path $c9User "doorstop_config.ini")) "Case 9a must preserve user doorstop_config.ini"
    Assert-True (Test-Path -LiteralPath (Join-Path $c9User "winhttp.dll")) "Case 9a must preserve user winhttp.dll"

    # Marker present, but the user added mods after ReFix installed BepInEx:
    # only the known core/plugin/marker files go, user files stay.
    $c9Owned = Join-Path $tmpRoot "refix_bepinex_case"
    New-Item -ItemType Directory -Path (Join-Path $c9Owned "BepInEx\plugins") -Force | Out-Null
    New-Item -ItemType Directory -Path (Join-Path $c9Owned "BepInEx\core") -Force | Out-Null
    New-Item -ItemType Directory -Path (Join-Path $c9Owned "BepInEx\config") -Force | Out-Null
    [System.IO.File]::WriteAllText((Join-Path $c9Owned "ReFix.ini"), "[Steam]`r`nRealAppId = 480`r`n")
    [System.IO.File]::WriteAllText((Join-Path $c9Owned "doorstop_config.ini"), "[General]`r`nenabled=true`r`ntarget_assembly=BepInEx\core\BepInEx.Preloader.dll`r`n")
    [System.IO.File]::WriteAllText((Join-Path $c9Owned "BepInEx\.refix_bepinex"), "refix")
    [System.IO.File]::WriteAllText((Join-Path $c9Owned "BepInEx\core\BepInEx.dll"), "REFIX_CORE")
    [System.IO.File]::WriteAllText((Join-Path $c9Owned "BepInEx\core\Mono.Cecil.dll"), "REFIX_CORE")
    [System.IO.File]::WriteAllText((Join-Path $c9Owned "BepInEx\core\UserCore.dll"), "USER_BYTES")
    [System.IO.File]::WriteAllText((Join-Path $c9Owned "BepInEx\plugins\UniversalPhotonFix.dll"), "REFIX_PLUGIN")
    [System.IO.File]::WriteAllText((Join-Path $c9Owned "BepInEx\plugins\UserMod.dll"), "USER_MOD_BYTES")
    [System.IO.File]::WriteAllText((Join-Path $c9Owned "BepInEx\config\UserMod.cfg"), "key=val")
    [System.IO.File]::WriteAllText((Join-Path $c9Owned ".refix_installed"), "BepInEx\plugins\UniversalPhotonFix.dll`r`n")

    cmd /c "`"$uninstallBat`" `"$c9Owned`"" | Out-Null
    Assert-True (-not (Test-Path -LiteralPath (Join-Path $c9Owned "BepInEx\core\BepInEx.dll"))) "Case 9b must remove known ReFix core files"
    Assert-True (-not (Test-Path -LiteralPath (Join-Path $c9Owned "BepInEx\core\Mono.Cecil.dll"))) "Case 9b must remove known ReFix core files"
    Assert-True (-not (Test-Path -LiteralPath (Join-Path $c9Owned "BepInEx\plugins\UniversalPhotonFix.dll"))) "Case 9b must remove ReFix plugin"
    Assert-True (-not (Test-Path -LiteralPath (Join-Path $c9Owned "BepInEx\.refix_bepinex"))) "Case 9b must remove the marker"
    Assert-True (-not (Test-Path -LiteralPath (Join-Path $c9Owned "doorstop_config.ini"))) "Case 9b must remove doorstop_config.ini still pointing at the ReFix preloader"
    Assert-True (-not (Test-Path -LiteralPath (Join-Path $c9Owned ".refix_installed"))) "Case 9b must remove .refix_installed manifest"
    Assert-True (Test-Path -LiteralPath (Join-Path $c9Owned "BepInEx\plugins\UserMod.dll")) "Case 9b must preserve user mods added after ReFix installed BepInEx"
    Assert-True (Test-Path -LiteralPath (Join-Path $c9Owned "BepInEx\config\UserMod.cfg")) "Case 9b must preserve user config added after ReFix installed BepInEx"
    Assert-True (Test-Path -LiteralPath (Join-Path $c9Owned "BepInEx\core\UserCore.dll")) "Case 9b must preserve unknown files even in core"

    # Marker present and nothing but ReFix files: the tree goes entirely,
    # but a doorstop config retargeted by the user is preserved.
    $c9Only = Join-Path $tmpRoot "refix_bepinex_only_case"
    New-Item -ItemType Directory -Path (Join-Path $c9Only "BepInEx\plugins") -Force | Out-Null
    New-Item -ItemType Directory -Path (Join-Path $c9Only "BepInEx\core") -Force | Out-Null
    [System.IO.File]::WriteAllText((Join-Path $c9Only "doorstop_config.ini"), "[General]`r`nenabled=true`r`ntarget_assembly=UserLoader.dll`r`n")
    [System.IO.File]::WriteAllText((Join-Path $c9Only "BepInEx\.refix_bepinex"), "refix")
    [System.IO.File]::WriteAllText((Join-Path $c9Only "BepInEx\core\BepInEx.Preloader.dll"), "REFIX_CORE")
    [System.IO.File]::WriteAllText((Join-Path $c9Only "BepInEx\plugins\UniversalPhotonFix.dll"), "REFIX_PLUGIN")

    cmd /c "`"$uninstallBat`" `"$c9Only`"" | Out-Null
    Assert-True (-not (Test-Path -LiteralPath (Join-Path $c9Only "BepInEx"))) "Case 9c must remove a BepInEx tree holding only ReFix files"
    Assert-True (Test-Path -LiteralPath (Join-Path $c9Only "doorstop_config.ini")) "Case 9c must preserve doorstop_config.ini retargeted by the user"
    Write-Output "[PASS] Case 9: Uninstall removes only known ReFix BepInEx files and preserves user mods"

    # ------------------------------------------------------------------
    # Case 10: Re-deploy respects explicit [EOS] Mode/DeviceIdAuth (with a
    # warning), while a fresh ini still gets the LAN/mixed defaults
    # ------------------------------------------------------------------
    $c10 = Join-Path $tmpRoot "eos_redeploy_respect_case"
    $c10EosDir = Join-Path $c10 "Engine\Binaries\Win64"
    New-Item -ItemType Directory -Path $c10EosDir -Force | Out-Null
    Write-MinimalPe64 (Join-Path $c10 "Game.exe")
    [System.IO.File]::WriteAllBytes((Join-Path $c10 "steam_api64.dll"), [System.Text.Encoding]::ASCII.GetBytes("ORIGINAL_VALVE_DLL_PLACEHOLDER"))
    [System.IO.File]::WriteAllBytes((Join-Path $c10EosDir "EOSSDK-Win64-Shipping.dll"), [System.Text.Encoding]::ASCII.GetBytes("ORIGINAL_EOSSDK_PLACEHOLDER"))
    [System.IO.File]::WriteAllBytes((Join-Path $c10EosDir "EOSSDK_original.dll"), [System.Text.Encoding]::ASCII.GetBytes("ORIGINAL_EOSSDK_PLACEHOLDER"))
    [System.IO.File]::WriteAllText((Join-Path $c10 "ReFix.ini"), "[Online]`r`nMode = goldberg`r`n[EOS]`r`nMode = passthrough`r`nDeviceIdAuth = true`r`nUnlockDLCs = true`r`n")

    $deployOut10 = & powershell -NoProfile -ExecutionPolicy Bypass -File $deployScript `
        -TargetDir $c10 -BinDir $binDir -ExeDir $c10 `
        -OnlineMode "goldberg" -OverlayMode "refix" -GameName "TestEosRespect" -RealAppId "3161310" -MaskAppId "3161310" -PortableRuntime "N" 2>&1 | Out-String
    Assert-True ($LASTEXITCODE -eq 0) "Case 10 deploy_helper exited with $LASTEXITCODE"
    $ini10 = Get-Content (Join-Path $c10 "ReFix.ini") -Raw
    Assert-True ($ini10 -match "(?m)^Mode\s*=\s*passthrough\s*$") "Case 10 must respect explicit EOS Mode=passthrough"
    Assert-True ($ini10 -notmatch "(?m)^Mode\s*=\s*emulated\s*$") "Case 10 must not silently rewrite explicit EOS Mode to emulated"
    Assert-True ($ini10 -match "(?m)^DeviceIdAuth\s*=\s*true\s*$") "Case 10 must respect explicit EOS DeviceIdAuth=true"
    Assert-True ($deployOut10 -match "WARNING.*Keeping explicit \[EOS\] Mode=passthrough") "Case 10 must warn clearly that explicit EOS Mode=passthrough is kept"
    $expectedEosSize = (Get-Item -LiteralPath (Join-Path $binDir "lan\EOSSDK-Win64-Shipping.dll")).Length
    $actualEosSize = (Get-Item -LiteralPath (Join-Path $c10EosDir "EOSSDK-Win64-Shipping.dll")).Length
    Assert-True ($actualEosSize -eq $expectedEosSize) "Case 10 must deploy ReFix EOSSDK proxy (expected $expectedEosSize, got $actualEosSize)"

    $c10Fresh = Join-Path $tmpRoot "eos_fresh_defaults_case"
    $c10FreshEosDir = Join-Path $c10Fresh "Engine\Binaries\Win64"
    New-Item -ItemType Directory -Path $c10FreshEosDir -Force | Out-Null
    Write-MinimalPe64 (Join-Path $c10Fresh "Game.exe")
    [System.IO.File]::WriteAllBytes((Join-Path $c10Fresh "steam_api64.dll"), [System.Text.Encoding]::ASCII.GetBytes("ORIGINAL_VALVE_DLL_PLACEHOLDER"))
    [System.IO.File]::WriteAllBytes((Join-Path $c10FreshEosDir "EOSSDK-Win64-Shipping.dll"), [System.Text.Encoding]::ASCII.GetBytes("ORIGINAL_EOSSDK_PLACEHOLDER"))
    [System.IO.File]::WriteAllBytes((Join-Path $c10FreshEosDir "EOSSDK_original.dll"), [System.Text.Encoding]::ASCII.GetBytes("ORIGINAL_EOSSDK_PLACEHOLDER"))

    & powershell -NoProfile -ExecutionPolicy Bypass -File $deployScript `
        -TargetDir $c10Fresh -BinDir $binDir -ExeDir $c10Fresh `
        -OnlineMode "goldberg" -OverlayMode "refix" -GameName "TestEosDefaults" -RealAppId "3161310" -MaskAppId "3161310" -PortableRuntime "N" | Out-Null
    Assert-True ($LASTEXITCODE -eq 0) "Case 10 fresh deploy_helper exited with $LASTEXITCODE"
    $ini10Fresh = Get-Content (Join-Path $c10Fresh "ReFix.ini") -Raw
    Assert-True ($ini10Fresh -match "(?m)^Mode\s*=\s*emulated\s*$") "Case 10 fresh ini must default EOS Mode=emulated in goldberg mode"
    Assert-True ($ini10Fresh -match "(?m)^DeviceIdAuth\s*=\s*false\s*$") "Case 10 fresh ini must default EOS DeviceIdAuth=false in goldberg mode"
    Write-Output "[PASS] Case 10: EOS re-deploy respects explicit Mode/DeviceIdAuth with warning; fresh ini gets LAN defaults"

    # ------------------------------------------------------------------
    # Case 11: ReFix Online BYO EOS helper deploy (no Valve DLL needed),
    #          lan_offline exclusion, official EOS/MS Store INI preservation,
    #          and Uninstall_ReFix.bat cleanup
    # ------------------------------------------------------------------
    $c11 = Join-Path $tmpRoot "refix_online_case"
    $c11Plug = Join-Path $c11 "Game_Data\Plugins\x86_64"
    New-Item -ItemType Directory -Path (Join-Path $c11 "Game_Data\Managed"), $c11Plug -Force | Out-Null
    Write-MinimalPe64 (Join-Path $c11 "Game.exe")
    [System.IO.File]::WriteAllBytes((Join-Path $c11Plug "steam_api64.dll"), [System.Text.Encoding]::ASCII.GetBytes("ORIG_STEAM"))

    $fakeBin11 = Join-Path $tmpRoot "fake_bin11"
    New-Item -ItemType Directory -Path (Join-Path $fakeBin11 "lan"), (Join-Path $fakeBin11 "lan_offline") -Force | Out-Null
    Copy-Item -LiteralPath (Join-Path $binDir "lan\steam_api64.dll") -Destination (Join-Path $fakeBin11 "lan\steam_api64.dll") -Force
    Copy-Item -LiteralPath (Join-Path $binDir "lan_offline\steam_api64.dll") -Destination (Join-Path $fakeBin11 "lan_offline\steam_api64.dll") -Force
    if (Test-Path (Join-Path $binDir "lan\refix_eoshost64.exe")) {
        Copy-Item -LiteralPath (Join-Path $binDir "lan\refix_eoshost64.exe") -Destination (Join-Path $fakeBin11 "lan\refix_eoshost64.exe") -Force
    } else {
        [System.IO.File]::WriteAllBytes((Join-Path $fakeBin11 "lan\refix_eoshost64.exe"), [System.Text.Encoding]::ASCII.GetBytes("MOCK_EOSHOST64"))
    }

    & powershell -NoProfile -ExecutionPolicy Bypass -File $deployScript `
        -TargetDir $c11 -BinDir $fakeBin11 -ExeDir $c11 `
        -OnlineMode "lan" -OverlayMode "refix" -GameName "OnlineTest" -RealAppId "123456" -MaskAppId "123456" -PortableRuntime "N" | Out-Null
    Assert-True ($LASTEXITCODE -eq 0) "Case 11 mixed deploy exited with $LASTEXITCODE"
    Assert-True (Test-Path -LiteralPath (Join-Path $c11Plug "refix_eoshost64.exe")) "Case 11 refix_eoshost64.exe must deploy in Mixed mode without Valve DLL"
    Assert-True (-not (Test-Path -LiteralPath (Join-Path $c11Plug "refix_steamlink64.dll"))) "Case 11 refix_steamlink64.dll must NOT appear when Valve DLL is absent"

    # Inject official EOS/MS Store modes + non-secret [EosTunnel] + bogus ClientSecret and redeploy
    $ini11Path = Join-Path $c11 "ReFix.ini"
    $ini11 = Get-Content $ini11Path -Raw
    $ini11 = $ini11 -replace "(?s)\[EOS\]\r?\nMode\s*=\s*[^\r\n]+\r?\nDeviceIdAuth\s*=\s*[^\r\n]+", "[EOS]`r`nMode = official`r`nDeviceIdAuth = false"
    $ini11 += "`r`n[MicrosoftStore]`r`nMode = official`r`n`r`n[EosTunnel]`r`nTunnelMode = both`r`nProductId = prod-test`r`nClientSecret = MUST_NOT_COPY`r`n"
    [System.IO.File]::WriteAllText($ini11Path, $ini11)

    & powershell -NoProfile -ExecutionPolicy Bypass -File $deployScript `
        -TargetDir $c11 -BinDir $fakeBin11 -ExeDir $c11 `
        -OnlineMode "lan" -OverlayMode "refix" -GameName "OnlineTest" -RealAppId "123456" -MaskAppId "123456" -PortableRuntime "N" | Out-Null
    Assert-True ($LASTEXITCODE -eq 0) "Case 11 mixed redeploy exited with $LASTEXITCODE"
    $ini11After = Get-Content $ini11Path -Raw
    Assert-True ($ini11After -match "(?s)\[EOS\].*?Mode\s*=\s*official\s*\r?\nDeviceIdAuth\s*=\s*false") "Case 11 [EOS] Mode=official must preserve DeviceIdAuth=false"
    Assert-True ($ini11After -match "(?s)\[MicrosoftStore\].*?Mode\s*=\s*official") "Case 11 [MicrosoftStore] Mode=official must be preserved"
    Assert-True ($ini11After -match "(?s)\[EosTunnel\].*?TunnelMode\s*=\s*both" -and $ini11After -match "ProductId\s*=\s*prod-test") "Case 11 non-secret [EosTunnel] keys must be preserved"
    Assert-True ($ini11After -notmatch "MUST_NOT_COPY") "Case 11 ClientSecret must never be emitted by deploy_helper"

    # Pure LAN (lanoffline) must remove refix_eoshost64.exe
    & powershell -NoProfile -ExecutionPolicy Bypass -File $deployScript `
        -TargetDir $c11 -BinDir $fakeBin11 -ExeDir $c11 `
        -OnlineMode "lanoffline" -OverlayMode "refix" -GameName "OnlineTest" -RealAppId "123456" -MaskAppId "123456" -PortableRuntime "N" | Out-Null
    Assert-True ($LASTEXITCODE -eq 0) "Case 11 lanoffline deploy exited with $LASTEXITCODE"
    Assert-True (-not (Test-Path -LiteralPath (Join-Path $c11Plug "refix_eoshost64.exe"))) "Case 11 lanoffline must exclude and delete stale refix_eoshost64.exe"

    # Uninstall_ReFix.bat must clean up refix_eoshost64.exe and refix_eoshost.exe
    [System.IO.File]::WriteAllBytes((Join-Path $c11Plug "refix_eoshost64.exe"), [System.Text.Encoding]::ASCII.GetBytes("STALE64"))
    [System.IO.File]::WriteAllBytes((Join-Path $c11Plug "refix_eoshost.exe"), [System.Text.Encoding]::ASCII.GetBytes("STALE32"))
    $uninstBat = Join-Path $repoRoot "Uninstall_ReFix.bat"
    & cmd.exe /c "`"$uninstBat`" `"$c11`" <nul" | Out-Null
    Assert-True (-not (Test-Path -LiteralPath (Join-Path $c11Plug "refix_eoshost64.exe"))) "Case 11 Uninstall_ReFix.bat must remove refix_eoshost64.exe"
    Assert-True (-not (Test-Path -LiteralPath (Join-Path $c11Plug "refix_eoshost.exe"))) "Case 11 Uninstall_ReFix.bat must remove refix_eoshost.exe"
    Write-Output "[PASS] Case 11: ReFix Online BYO EOS helper deploy, lan_offline exclusion, official modes, and uninstall cleanup"

    Write-Output "`nALL DEPLOY & EAC TESTS PASSED."
} finally {
    if (Test-Path -LiteralPath $tmpRoot) {
        Remove-Item -LiteralPath $tmpRoot -Recurse -Force -ErrorAction SilentlyContinue
    }
}
