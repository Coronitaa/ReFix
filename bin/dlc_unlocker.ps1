param(
    [Parameter(Mandatory=$true)]
    [string]$TargetDir,

    [string]$BinDir = "",
    [string]$Action = "install",   # "install" | "uninstall" | "status"
    [string]$AppId = "",
    [string]$GameName = "",
    [string]$DLCMode = "all",       # "all" | "none" | "custom"
    [string]$DLCs = "",
    [switch]$StandaloneSmokeAPI
)

$ErrorActionPreference = "Stop"
[System.Net.ServicePointManager]::SecurityProtocol = [System.Net.SecurityProtocolType]::Tls12

$target = $TargetDir.TrimEnd('\').Trim('"')
if (-not (Test-Path -LiteralPath $target)) {
    Write-Host "[ERROR] Target directory does not exist: $target" -ForegroundColor Red
    exit 1
}

if (-not $BinDir) {
    $BinDir = Split-Path -Parent $MyInvocation.MyCommand.Path
}
$rootDir = Split-Path -Parent $BinDir

function Test-BinaryContains([string]$filePath, [string[]]$markers) {
    if (-not (Test-Path -LiteralPath $filePath)) { return $false }
    try {
        $bytes = [System.IO.File]::ReadAllBytes($filePath)
        $ascii = [System.Text.Encoding]::ASCII.GetString($bytes)
        foreach ($m in $markers) {
            if ($ascii.Contains($m)) { return $true }
        }
    } catch {}
    return $false
}

function Test-SmokeApiDll([string]$filePath) {
    return (Test-BinaryContains $filePath @("acidicoala/SmokeAPI", "SmokeAPI.config.json", "SmokeAPI_v"))
}

function Test-ReFixDll([string]$filePath) {
    return (Test-BinaryContains $filePath @("ReFix_ModuleMarker", "RedboneEOS"))
}

function Find-ReFixInstallation([string]$dir) {
    $ini = Get-ChildItem -LiteralPath $dir -Filter "ReFix.ini" -Recurse -File -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($ini) { return $ini.FullName }

    $allFiles = @(Get-ChildItem -LiteralPath $dir -Recurse -File -ErrorAction SilentlyContinue)
    $markerNames = @("steam_api64_original.dll","steam_api_original.dll","steam_api64_valve.dll","steam_api_valve.dll","EOSSDK_original.dll")
    $markers = $allFiles | Where-Object { $_.Name -in $markerNames } | Select-Object -First 1
    if ($markers) { return $markers.FullName }

    $dllNames = @("steam_api64.dll","steam_api.dll","steam_api64_o.dll","steam_api_o.dll","EOSSDK-Win64-Shipping.dll")
    $dlls = $allFiles | Where-Object { $_.Name -in $dllNames }
    foreach ($d in $dlls) {
        if (Test-ReFixDll $d.FullName) { return $d.FullName }
    }
    return $null
}

function Get-LatestSmokeApiBinaries {
    $headers = @{ "User-Agent" = "ReFix-DLC-Unlocker" }
    $tag = ""
    $zipUrl = ""

    Write-Host "[INFO] Fetching latest SmokeAPI release from GitHub..." -ForegroundColor Cyan
    try {
        $rel = Invoke-RestMethod -Uri "https://api.github.com/repos/acidicoala/SmokeAPI/releases/latest" -Headers $headers -TimeoutSec 20
        $tag = [string]$rel.tag_name
        $asset = $rel.assets | Where-Object { $_.name -match "^SmokeAPI-.*\.zip$" } | Select-Object -First 1
        if ($asset) { $zipUrl = [string]$asset.browser_download_url }
    } catch {
        # Fallback if the GitHub REST API is rate-limited
        try {
            $req = [System.Net.HttpWebRequest]::Create("https://github.com/acidicoala/smoke/releases/latest")
            $req.AllowAutoRedirect = $true
            $req.UserAgent = "ReFix-DLC-Unlocker"
            $req.Timeout = 20000
            $resp = $req.GetResponse()
            $finalUrl = $resp.ResponseUri.AbsoluteUri
            $resp.Close()
            if ($finalUrl -match "/tag/([^/]+)$") {
                $tag = $Matches[1]
                $zipUrl = "https://github.com/acidicoala/SmokeAPI/releases/download/$tag/SmokeAPI-$tag.zip"
            }
        } catch {}
    }

    if (-not $zipUrl) {
        throw "Could not resolve the latest SmokeAPI release from https://github.com/acidicoala/smoke/releases"
    }

    $safeTag = ($tag -replace '[^A-Za-z0-9._-]', '_')
    if (-not $safeTag) { $safeTag = "latest" }
    $cacheDir = Join-Path $env:LOCALAPPDATA "ReFix\Cache\SmokeAPI\$safeTag"
    $cached64 = Join-Path $cacheDir "smoke_api64.dll"
    $cached32 = Join-Path $cacheDir "smoke_api32.dll"

    if ((Test-Path -LiteralPath $cached64) -and (Test-Path -LiteralPath $cached32)) {
        Write-Host "  [OK] Using cached SmokeAPI $tag ($cacheDir)" -ForegroundColor Green
        return @{ Tag = $tag; Dll64 = $cached64; Dll32 = $cached32 }
    }

    New-Item -ItemType Directory -Path $cacheDir -Force | Out-Null
    $tmpZip = Join-Path $env:TEMP ("SmokeAPI_" + $safeTag + "_" + (Get-Random) + ".zip")
    $tmpExtract = Join-Path $env:TEMP ("SmokeAPI_ext_" + (Get-Random))

    try {
        Write-Host "  [INFO] Downloading SmokeAPI $tag ($zipUrl)..." -ForegroundColor Cyan
        Invoke-WebRequest -Uri $zipUrl -Headers $headers -OutFile $tmpZip -TimeoutSec 60 -UseBasicParsing
        Add-Type -AssemblyName System.IO.Compression.FileSystem
        [System.IO.Compression.ZipFile]::ExtractToDirectory($tmpZip, $tmpExtract)

        $src64 = Get-ChildItem -LiteralPath $tmpExtract -Filter "smoke_api64.dll" -Recurse -File | Select-Object -First 1
        $src32 = Get-ChildItem -LiteralPath $tmpExtract -Filter "smoke_api32.dll" -Recurse -File | Select-Object -First 1
        if (-not $src64 -or -not $src32) {
            throw "Downloaded archive does not contain smoke_api64.dll and smoke_api32.dll"
        }

        Copy-Item -LiteralPath $src64.FullName -Destination $cached64 -Force
        Copy-Item -LiteralPath $src32.FullName -Destination $cached32 -Force
        Write-Host "  [OK] Downloaded SmokeAPI $tag cleanly." -ForegroundColor Green
        return @{ Tag = $tag; Dll64 = $cached64; Dll32 = $cached32 }
    } finally {
        Remove-Item -LiteralPath $tmpZip -Force -ErrorAction SilentlyContinue
        Remove-Item -LiteralPath $tmpExtract -Recurse -Force -ErrorAction SilentlyContinue
    }
}

function Set-IniKey([string]$text, [string]$sec, [string]$key, [string]$val) {
    if ($text -match "(?ms)^\[$sec\].*?(?=^\[|\z)") {
        $block = $Matches[0]
        if ($block -match "(?m)^\s*$key\s*=.*$") {
            $newBlock = [regex]::Replace($block, "(?m)^\s*$key\s*=.*$", "$key = $val")
        } else {
            $newBlock = $block.TrimEnd() + "`r`n$key = $val`r`n"
        }
        return $text.Replace($block, $newBlock)
    }
    return $text.TrimEnd() + "`r`n`r`n[$sec]`r`n$key = $val`r`n"
}

$targetDlls = Get-ChildItem -LiteralPath $target -Filter "steam_api*.dll" -Recurse -File -ErrorAction SilentlyContinue |
    Where-Object { $_.Name -in @("steam_api64.dll", "steam_api.dll") }

$targetDirs = @()
foreach ($dll in $targetDlls) {
    if ($targetDirs -notcontains $dll.DirectoryName) {
        $targetDirs += $dll.DirectoryName
    }
}

$reFixDetected = Find-ReFixInstallation $target

if ($Action -eq "status") {
    Write-Host "`nDLC Unlocker Status for: $target" -ForegroundColor Cyan
    Write-Host ("  - ReFix detected: " + $(if ($reFixDetected) { "Yes ($reFixDetected)" } else { "No (Standalone / Vanilla)" })) -ForegroundColor $(if ($reFixDetected) { "Green" } else { "Yellow" })

    if ($targetDirs.Count -eq 0) { $targetDirs = @($target) }
    foreach ($dir in $targetDirs) {
        $api64 = Join-Path $dir "steam_api64.dll"
        $api32 = Join-Path $dir "steam_api.dll"
        $bak64 = Test-Path -LiteralPath (Join-Path $dir "steam_api64_o.dll")
        $bak32 = Test-Path -LiteralPath (Join-Path $dir "steam_api_o.dll")
        $orig64 = Test-Path -LiteralPath (Join-Path $dir "steam_api64_original.dll")
        $orig32 = Test-Path -LiteralPath (Join-Path $dir "steam_api_original.dll")
        $hasSmoke = (Test-SmokeApiDll $api64) -or (Test-SmokeApiDll $api32)
        $hasSmokeJson = Test-Path -LiteralPath (Join-Path $dir "SmokeAPI.config.json")

        Write-Host "Directory: $dir" -ForegroundColor White
        Write-Host "  - SmokeAPI active: $hasSmoke | SmokeAPI.config.json: $hasSmokeJson" -ForegroundColor $(if ($hasSmoke) { "Green" } else { "DarkGray" })
        Write-Host "  - SmokeAPI backups (_o): x64=$bak64 | x86=$bak32" -ForegroundColor DarkGray
        Write-Host "  - ReFix backups (_original): x64=$orig64 | x86=$orig32" -ForegroundColor DarkGray
    }
    exit 0
}

if ($Action -eq "uninstall") {
    Write-Host "`nUninstalling SmokeAPI DLC Unlocker in: $target" -ForegroundColor Yellow
    $restoredCount = 0
    if ($targetDirs.Count -eq 0) { $targetDirs = @($target) }
    foreach ($dir in $targetDirs) {
        $bak64 = Join-Path $dir "steam_api64_o.dll"
        $api64 = Join-Path $dir "steam_api64.dll"
        if (Test-Path -LiteralPath $bak64) {
            if (Test-Path -LiteralPath $api64) { Remove-Item -LiteralPath $api64 -Force }
            Move-Item -LiteralPath $bak64 -Destination $api64 -Force
            Write-Host "  [OK] Restored steam_api64_o.dll -> steam_api64.dll in $dir" -ForegroundColor Green
            $restoredCount++
        }

        $bak32 = Join-Path $dir "steam_api_o.dll"
        $api32 = Join-Path $dir "steam_api.dll"
        if (Test-Path -LiteralPath $bak32) {
            if (Test-Path -LiteralPath $api32) { Remove-Item -LiteralPath $api32 -Force }
            Move-Item -LiteralPath $bak32 -Destination $api32 -Force
            Write-Host "  [OK] Restored steam_api_o.dll -> steam_api.dll in $dir" -ForegroundColor Green
            $restoredCount++
        }

        foreach ($cfg in @("cream_api.ini", "SmokeAPI.config.json", "SmokeAPI.json", "SmokeAPI.log", "SmokeAPI.cache.json")) {
            $cfgPath = Join-Path $dir $cfg
            if (Test-Path -LiteralPath $cfgPath) {
                Remove-Item -LiteralPath $cfgPath -Force -ErrorAction SilentlyContinue
                Write-Host "  [OK] Removed $cfg in $dir" -ForegroundColor Green
            }
        }
    }

    $iniFiles = Get-ChildItem -LiteralPath $target -Filter "ReFix.ini" -Recurse -File -ErrorAction SilentlyContinue
    foreach ($ini in $iniFiles) {
        $iniText = Get-Content -LiteralPath $ini.FullName -Raw -ErrorAction SilentlyContinue
        if ($iniText) {
            $iniText = Set-IniKey $iniText "Steam" "BypassLicenseCheck" "false"
            $iniText = Set-IniKey $iniText "Steam" "DLCs" ""
            $iniText = Set-IniKey $iniText "EOS" "UnlockDLCs" "false"
            [System.IO.File]::WriteAllText($ini.FullName, $iniText, (New-Object System.Text.UTF8Encoding $false))
            Write-Host "  [OK] Reset DLC flags in $($ini.FullName)" -ForegroundColor Green
        }
    }

    if ($restoredCount -gt 0) {
        Write-Host "`n[SUCCESS] SmokeAPI removed (ReFix / original Steam DLLs restored)." -ForegroundColor Green
    } else {
        Write-Host "`n[NOTICE] No SmokeAPI backups (_o.dll) found to restore." -ForegroundColor Yellow
    }
    exit 0
}

# --- Action: INSTALL ---
Write-Host "ReFix DLC Unlocker | Target: $target" -ForegroundColor Cyan

# Require explicit user confirmation when ReFix is missing so SmokeAPI is not overwritten by a later AutoDeploy run.
if (-not $reFixDetected -and -not $StandaloneSmokeAPI) {
    Write-Host "`n[WARNING] ReFix was NOT detected in '$target'." -ForegroundColor Yellow
    Write-Host "          SmokeAPI must be installed AFTER ReFix so AutoDeploy does not overwrite it." -ForegroundColor Yellow
    Write-Host ""
    if ($env:REFIX_NON_INTERACTIVE -eq "1") {
        Write-Host "[ERROR] ReFix not detected. Install ReFix first or pass -StandaloneSmokeAPI." -ForegroundColor Red
        exit 2
    }

    Write-Host "  [1] Install ReFix FIRST (launches AutoDeploy.bat for this folder, then applies SmokeAPI)" -ForegroundColor White
    Write-Host "  [2] I am NOT using ReFix - install SmokeAPI standalone only" -ForegroundColor White
    Write-Host "  [3] Cancel" -ForegroundColor DarkGray
    Write-Host ""
    $choice = (Read-Host "Select option [1-3] (Default: 1)").Trim()
    if (-not $choice) { $choice = "1" }

    if ($choice -eq "1") {
        $autoDeployBat = Join-Path $rootDir "AutoDeploy.bat"
        if (-not (Test-Path -LiteralPath $autoDeployBat)) {
            $autoDeployBat = Join-Path $PSScriptRoot "..\AutoDeploy.bat"
        }
        if (-not (Test-Path -LiteralPath $autoDeployBat)) {
            Write-Host "[ERROR] AutoDeploy.bat not found at $autoDeployBat" -ForegroundColor Red
            exit 1
        }
        Write-Host "`n[INFO] Launching AutoDeploy.bat for '$target'..." -ForegroundColor Cyan
        & cmd /c "`"$autoDeployBat`" `"$target`""
        $reFixDetected = Find-ReFixInstallation $target
        if (-not $reFixDetected) {
            Write-Host "`n[NOTICE] ReFix installation was not completed. Aborting DLC Unlocker." -ForegroundColor Yellow
            exit 2
        }
        Write-Host "`n[OK] ReFix detected ($reFixDetected). Continuing with SmokeAPI setup..." -ForegroundColor Green
    } elseif ($choice -eq "2") {
        $StandaloneSmokeAPI = $true
        Write-Host "[INFO] Continuing with standalone SmokeAPI installation (without ReFix)." -ForegroundColor Yellow
    } else {
        Write-Host "[NOTICE] Operation cancelled." -ForegroundColor Yellow
        exit 2
    }
}

# Re-scan Steam DLL directories after any AutoDeploy pass.
$targetDlls = Get-ChildItem -LiteralPath $target -Filter "steam_api*.dll" -Recurse -File -ErrorAction SilentlyContinue |
    Where-Object { $_.Name -in @("steam_api64.dll", "steam_api.dll") }
$targetDirs = @()
foreach ($dll in $targetDlls) {
    if ($targetDirs -notcontains $dll.DirectoryName) {
        $targetDirs += $dll.DirectoryName
    }
}

$finalAppId = $AppId
if (-not $finalAppId -or $finalAppId -eq "0" -or $finalAppId -eq "480") {
    $appIdFile = Get-ChildItem -LiteralPath $target -Filter "steam_appid.txt" -Recurse -File -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($appIdFile) {
        $content = Get-Content -LiteralPath $appIdFile.FullName -Raw -ErrorAction SilentlyContinue
        if ($content -match "([0-9]{3,9})") { $finalAppId = $Matches[1].Trim() }
    }
}
if (-not $finalAppId -or $finalAppId -eq "0") { $finalAppId = "480" }

$dlcList = @{}
$unlockAll = $true
$effectiveMode = $DLCMode.ToLower()

if ($effectiveMode -eq "none" -or $DLCs -eq "none") {
    Write-Host "[1/3] Selected Mode: NONE (Lock all DLCs)..." -ForegroundColor Yellow
    $unlockAll = $false
} elseif ($effectiveMode -eq "custom" -or ($DLCs -and $DLCs -ne "all" -and $DLCs -ne "none")) {
    $unlockAll = $false
    if ($DLCs -and $DLCs -ne "custom" -and $DLCs -ne "all") {
        foreach ($it in ($DLCs -split '[,;]')) {
            $trimIt = $it.Trim()
            if (-not $trimIt) { continue }
            if ($trimIt -match "^(\d+)=(.+)$") { $dlcList[$Matches[1].Trim()] = $Matches[2].Trim() }
            elseif ($trimIt -match "^\d+$") { $dlcList[$trimIt] = "DLC $trimIt" }
        }
    } else {
        $selectScript = Join-Path $BinDir "select_dlcs.ps1"
        if (-not (Test-Path -LiteralPath $selectScript)) { $selectScript = Join-Path $PSScriptRoot "select_dlcs.ps1" }
        if (Test-Path -LiteralPath $selectScript) {
            $tmpOut = Join-Path $env:TEMP ("refix_dlc_sel_" + (Get-Random) + ".txt")
            & powershell -NoProfile -ExecutionPolicy Bypass -File $selectScript -AppId $finalAppId -GameName $GameName -OutputFile $tmpOut
            if (Test-Path -LiteralPath $tmpOut) {
                $lines = Get-Content -LiteralPath $tmpOut -ErrorAction SilentlyContinue
                if ($lines.Count -gt 0) {
                    $resMode = $lines[0].Trim().ToLower()
                    if ($resMode -eq "none") {
                        $unlockAll = $false
                    } elseif ($resMode -eq "all") {
                        $unlockAll = $true
                        for ($i = 2; $i -lt $lines.Count; $i++) {
                            if ($lines[$i] -match "^(\d+)=(.+)$") { $dlcList[$Matches[1].Trim()] = $Matches[2].Trim() }
                        }
                    } else {
                        $unlockAll = $false
                        if ($lines.Count -gt 2) {
                            for ($i = 2; $i -lt $lines.Count; $i++) {
                                if ($lines[$i] -match "^(\d+)=(.+)$") { $dlcList[$Matches[1].Trim()] = $Matches[2].Trim() }
                            }
                        } elseif ($lines.Count -gt 1 -and $lines[1].Trim()) {
                            foreach ($id in ($lines[1] -split ',')) {
                                if ($id.Trim()) { $dlcList[$id.Trim()] = "DLC $($id.Trim())" }
                            }
                        }
                    }
                }
                Remove-Item -LiteralPath $tmpOut -Force -ErrorAction SilentlyContinue
            }
        }
    }
} else {
    Write-Host "[1/3] Selected Mode: ALL (Universal DLC Unlock)..." -ForegroundColor Cyan
    $unlockAll = $true
    if ($finalAppId -and $finalAppId -ne "480") {
        try {
            Add-Type -AssemblyName System.Net.Http -ErrorAction SilentlyContinue
            $client = [System.Net.Http.HttpClient]::new()
            $client.Timeout = [TimeSpan]::FromSeconds(5)
            $response = $client.GetStringAsync("https://store.steampowered.com/api/appdetails?appids=$finalAppId").GetAwaiter().GetResult()
            $json = ConvertFrom-Json $response
            $appData = $json.$finalAppId.data
            if ($appData -and $appData.dlc) {
                Write-Host "  [OK] Found $($appData.dlc.Count) official DLC(s) for AppID $finalAppId." -ForegroundColor Green
                foreach ($dId in $appData.dlc) { $dlcList["$dId"] = "DLC $dId" }
            }
        } catch {
            Write-Host "  [NOTICE] Offline or Steam API unreachable; using universal SmokeAPI unlock." -ForegroundColor Yellow
        }
    }
}

$unlockBool = if ($unlockAll -or $dlcList.Count -gt 0) { "true" } else { "false" }
$dlcsIniVal = if (-not $unlockAll -and $dlcList.Count -eq 0) { "" } elseif ($unlockAll) { "all" } else { ($dlcList.Keys | Sort-Object { [long]$_ }) -join "," }

# Pure EOS game without steam_api*.dll only needs ReFix EOS flags synced.
if ($targetDirs.Count -eq 0) {
    $eosDlls = @(Get-ChildItem -LiteralPath $target -Filter "EOSSDK-Win64-Shipping.dll" -Recurse -File -ErrorAction SilentlyContinue)
    if ($eosDlls.Count -gt 0 -and $reFixDetected) {
        $iniFiles = Get-ChildItem -LiteralPath $target -Filter "ReFix.ini" -Recurse -File -ErrorAction SilentlyContinue
        foreach ($ini in $iniFiles) {
            $iniText = Get-Content -LiteralPath $ini.FullName -Raw -ErrorAction SilentlyContinue
            if ($iniText) {
                $iniText = Set-IniKey $iniText "EOS" "UnlockDLCs" $unlockBool
                [System.IO.File]::WriteAllText($ini.FullName, $iniText, (New-Object System.Text.UTF8Encoding $false))
                Write-Host "  [OK] Updated EOS UnlockDLCs=$unlockBool in $($ini.FullName)" -ForegroundColor Green
            }
        }
        exit 0
    }
    Write-Host "[ERROR] No steam_api64.dll or steam_api.dll found in $target" -ForegroundColor Red
    exit 1
}

Write-Host "[2/3] Resolving latest SmokeAPI release..." -ForegroundColor Cyan
$smoke = Get-LatestSmokeApiBinaries

Write-Host "[3/3] Deploying SmokeAPI $($smoke.Tag) ($($targetDirs.Count) folder(s), ReFix compatible=$([bool]$reFixDetected))..." -ForegroundColor Cyan
$deployedCount = 0

foreach ($dir in $targetDirs) {
    $api64 = Join-Path $dir "steam_api64.dll"
    $bak64 = Join-Path $dir "steam_api64_o.dll"
    if (Test-Path -LiteralPath $api64) {
        if (-not (Test-Path -LiteralPath $bak64) -and -not (Test-SmokeApiDll $api64)) {
            Copy-Item -LiteralPath $api64 -Destination $bak64 -Force
            Write-Host "  [OK] Preserved $(if ($reFixDetected -and (Test-ReFixDll $bak64)) { 'ReFix proxy' } else { 'original DLL' }) -> steam_api64_o.dll in $dir" -ForegroundColor Green
        }
        Copy-Item -LiteralPath $smoke.Dll64 -Destination $api64 -Force
        Write-Host "  [OK] Deployed SmokeAPI $($smoke.Tag) (x64) -> $api64" -ForegroundColor Green
        $deployedCount++
    }

    $api32 = Join-Path $dir "steam_api.dll"
    $bak32 = Join-Path $dir "steam_api_o.dll"
    if (Test-Path -LiteralPath $api32) {
        if (-not (Test-Path -LiteralPath $bak32) -and -not (Test-SmokeApiDll $api32)) {
            Copy-Item -LiteralPath $api32 -Destination $bak32 -Force
            Write-Host "  [OK] Preserved $(if ($reFixDetected -and (Test-ReFixDll $bak32)) { 'ReFix proxy' } else { 'original DLL' }) -> steam_api_o.dll in $dir" -ForegroundColor Green
        }
        Copy-Item -LiteralPath $smoke.Dll32 -Destination $api32 -Force
        Write-Host "  [OK] Deployed SmokeAPI $($smoke.Tag) (x86) -> $api32" -ForegroundColor Green
        $deployedCount++
    }

    $dlcStatus = [ordered]@{}
    $knownDlcs = [ordered]@{}
    foreach ($id in ($dlcList.Keys | Sort-Object { [long]$_ })) {
        $knownDlcs["$id"] = "$($dlcList[$id])"
        if (-not $unlockAll) { $dlcStatus["$id"] = "unlocked" }
    }
    $extraDlcs = [ordered]@{}
    if ($knownDlcs.Count -gt 0 -and $finalAppId -ne "480") {
        $extraDlcs["$finalAppId"] = [ordered]@{ dlcs = $knownDlcs }
    }
    $smokeConfig = [ordered]@{
        '$schema' = "https://raw.githubusercontent.com/acidicoala/SmokeAPI/refs/tags/v4.0.0/res/SmokeAPI.schema.json"
        '$version' = 4
        logging = $false
        log_steam_http = $false
        default_app_status = if ($unlockAll) { "unlocked" } else { "original" }
        override_app_status = [ordered]@{}
        override_dlc_status = $dlcStatus
        auto_inject_inventory = $true
        extra_inventory_items = @()
        extra_dlcs = $extraDlcs
    }
    $smokeJsonPath = Join-Path $dir "SmokeAPI.config.json"
    [System.IO.File]::WriteAllText($smokeJsonPath, (ConvertTo-Json $smokeConfig -Depth 6) + "`r`n", (New-Object System.Text.UTF8Encoding $false))
    Write-Host "  [OK] Generated $smokeJsonPath (default_app_status=$($smokeConfig.default_app_status), overrides=$($dlcStatus.Count))" -ForegroundColor Green
}

if ($reFixDetected) {
    $iniFiles = Get-ChildItem -LiteralPath $target -Filter "ReFix.ini" -Recurse -File -ErrorAction SilentlyContinue
    foreach ($ini in $iniFiles) {
        $iniText = Get-Content -LiteralPath $ini.FullName -Raw -ErrorAction SilentlyContinue
        if ($iniText) {
            $iniText = Set-IniKey $iniText "Steam" "BypassLicenseCheck" $unlockBool
            $iniText = Set-IniKey $iniText "Steam" "DLCs" $dlcsIniVal
            $iniText = Set-IniKey $iniText "EOS" "UnlockDLCs" $unlockBool
            [System.IO.File]::WriteAllText($ini.FullName, $iniText, (New-Object System.Text.UTF8Encoding $false))
            Write-Host "  [OK] Synced ReFix.ini ($($ini.FullName))" -ForegroundColor Green
        }
    }

    $cfgApps = Get-ChildItem -LiteralPath $target -Filter "configs.app.ini" -Recurse -File -ErrorAction SilentlyContinue
    foreach ($cfgApp in $cfgApps) {
        $appText = Get-Content -LiteralPath $cfgApp.FullName -Raw -ErrorAction SilentlyContinue
        if ($appText) {
            $appText = [regex]::Replace($appText, "(?m)^\s*unlock_all_dlc\s*=.*\r?\n?", "")
            $appText = Set-IniKey $appText "app::dlcs" "unlock_all" $(if ($unlockAll) { "true" } else { "false" })
            [System.IO.File]::WriteAllText($cfgApp.FullName, $appText, (New-Object System.Text.UTF8Encoding $false))

            $dlcTxt = Join-Path $cfgApp.DirectoryName "DLC.txt"
            if ($dlcList.Count -gt 0) {
                $lines = @()
                foreach ($id in ($dlcList.Keys | Sort-Object { [long]$_ })) { $lines += "$id=$($dlcList[$id])" }
                [System.IO.File]::WriteAllText($dlcTxt, ($lines -join "`r`n") + "`r`n", (New-Object System.Text.UTF8Encoding $false))
            } elseif (-not $unlockAll) {
                [System.IO.File]::WriteAllText($dlcTxt, "", (New-Object System.Text.UTF8Encoding $false))
            }
        }
    }
}

Write-Host "`nSmokeAPI $($smoke.Tag) installed successfully ($deployedCount DLL(s), AppID: $finalAppId)." -ForegroundColor Green
