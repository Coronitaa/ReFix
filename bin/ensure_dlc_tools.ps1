# Shared updater and deployment helpers for SmokeAPI (acidicoala/smoke) and XStoreUnlocker (Zephkek/XStoreUnlocker).
# Designed to be dot-sourced by deploy_helper.ps1 and import_dlcs.ps1.

[System.Net.ServicePointManager]::SecurityProtocol = [System.Net.SecurityProtocolType]::Tls12

$script:ReFixStudioName = "Cor$([char]0x00F8)na's Studios"

function Get-LatestGitHubReleaseAsset {
    param(
        [Parameter(Mandatory = $true)][string]$Repo,
        [string]$AssetPattern = "*.zip"
    )
    $headers = @{ "User-Agent" = "ReFix-Updater/2.7" }
    try {
        $apiUrl = "https://api.github.com/repos/$Repo/releases/latest"
        $rel = Invoke-RestMethod -Uri $apiUrl -Headers $headers -TimeoutSec 8 -ErrorAction Stop
        if ($rel -and $rel.tag_name) {
            $asset = $rel.assets | Where-Object { $_.name -like $AssetPattern } | Select-Object -First 1
            if ($asset -and $asset.browser_download_url) {
                return [PSCustomObject]@{
                    Tag     = "$($rel.tag_name)".Trim()
                    ZipUrl  = "$($asset.browser_download_url)"
                    ZipName = "$($asset.name)"
                }
            }
        }
    } catch {}

    # Fallback via GitHub /releases/latest redirect (resilient if GitHub REST API is rate-limited)
    try {
        $req = [System.Net.HttpWebRequest]::Create("https://github.com/$Repo/releases/latest")
        $req.Method = "HEAD"
        $req.AllowAutoRedirect = $false
        $req.Timeout = 8000
        $req.UserAgent = "ReFix-Updater/2.7"
        $resp = $req.GetResponse()
        $loc = $resp.Headers["Location"]
        $resp.Close()
        if ($loc -match "/releases/tag/([^/?#]+)$") {
            $tag = $Matches[1].Trim()
            $zipName = if ($Repo -ieq "acidicoala/smoke") { "smoke-$tag.zip" } else { "XGameRuntime.zip" }
            return [PSCustomObject]@{
                Tag     = $tag
                ZipUrl  = "https://github.com/$Repo/releases/download/$tag/$zipName"
                ZipName = $zipName
            }
        }
    } catch {}

    return $null
}

function Resolve-CachedSmokeInfo {
    param([Parameter(Mandatory = $true)][string]$ToolDir, [string]$Version = "")
    if (-not (Test-Path -LiteralPath $ToolDir)) { return $null }
    $d64 = Join-Path $ToolDir "smoke64.dll"
    $d32 = Join-Path $ToolDir "smoke32.dll"
    $isV5 = $true
    if (-not (Test-Path -LiteralPath $d64)) {
        $d64 = Join-Path $ToolDir "smoke_api64.dll"
        $d32 = Join-Path $ToolDir "smoke_api32.dll"
        $isV5 = $false
    }
    if (-not (Test-Path -LiteralPath $d64)) { return $null }
    return [PSCustomObject]@{
        Tool      = "smoke"
        Version   = $Version
        ToolDir   = $ToolDir
        Dll64     = $d64
        Dll32     = if (Test-Path -LiteralPath $d32) { $d32 } else { "" }
        ConfigRef = Join-Path $ToolDir "smoke.config.zon"
        IsSmokeV5 = $isV5
    }
}

function Ensure-DlcTool {
    param(
        [Parameter(Mandatory = $true)][ValidateSet("smoke", "xstore")][string]$Tool,
        [Parameter(Mandatory = $true)][string]$BinDir
    )

    if ($env:REFIX_SKIP_TOOL_UPDATE -eq "1") {
        if ($Tool -eq "smoke") {
            $td = Join-Path $BinDir "tools\SmokeAPI"
            $vf = Join-Path $td "version.txt"
            $cv = if (Test-Path -LiteralPath $vf) { (Get-Content -LiteralPath $vf -Raw).Trim() } else { "" }
            return (Resolve-CachedSmokeInfo -ToolDir $td -Version $cv)
        }
        $tdx = Join-Path $BinDir "tools\XStoreUnlocker"
        $vfx = Join-Path $tdx "version.txt"
        $cvx = if (Test-Path -LiteralPath $vfx) { (Get-Content -LiteralPath $vfx -Raw).Trim() } else { "" }
        $xdll = Join-Path $tdx "XGameRuntime.dll"
        if (Test-Path -LiteralPath $xdll) {
            return [PSCustomObject]@{ Tool = "xstore"; Version = $cvx; ToolDir = $tdx; Dll = $xdll; IniRef = (Join-Path $tdx "xstore_unlocker.ini") }
        }
        return $null
    }

    $repo = if ($Tool -eq "smoke") { "acidicoala/smoke" } else { "Zephkek/XStoreUnlocker" }
    $subDir = if ($Tool -eq "smoke") { "tools\SmokeAPI" } else { "tools\XStoreUnlocker" }
    $toolDir = Join-Path $BinDir $subDir
    $verFile = Join-Path $toolDir "version.txt"
    $cachedVer = if (Test-Path -LiteralPath $verFile) { (Get-Content -LiteralPath $verFile -Raw -ErrorAction SilentlyContinue).Trim() } else { "" }
    $label = if ($Tool -eq "smoke") { "SmokeAPI" } else { "XStoreUnlocker" }

    $cachedOk = if ($Tool -eq "smoke") {
        $null -ne (Resolve-CachedSmokeInfo -ToolDir $toolDir -Version $cachedVer)
    } else {
        Test-Path -LiteralPath (Join-Path $toolDir "XGameRuntime.dll")
    }

    $latest = Get-LatestGitHubReleaseAsset -Repo $repo -AssetPattern "*.zip"
    if ($latest) {
        if ($cachedOk -and $cachedVer -eq $latest.Tag) {
            Write-Host "  [OK] $label is up to date ($cachedVer)." -ForegroundColor Green
        } else {
            $actionDesc = if ($cachedVer) { "Updating $label ($cachedVer -> $($latest.Tag))" } else { "Downloading latest $label ($($latest.Tag))" }
            Write-Host "  [INFO] $actionDesc from GitHub..." -ForegroundColor Cyan
            $tmpRoot = Join-Path $env:TEMP ("refix_dl_" + $Tool + "_" + [System.Guid]::NewGuid().ToString("N"))
            $zipPath = Join-Path $tmpRoot $latest.ZipName
            $extractDir = Join-Path $tmpRoot "extracted"
            try {
                New-Item -ItemType Directory -Force -Path $extractDir | Out-Null
                New-Item -ItemType Directory -Force -Path $toolDir | Out-Null
                Invoke-WebRequest -Uri $latest.ZipUrl -OutFile $zipPath -UseBasicParsing -TimeoutSec 30 -Headers @{ "User-Agent" = "ReFix-Updater/2.7" } -ErrorAction Stop
                Add-Type -AssemblyName System.IO.Compression.FileSystem -ErrorAction SilentlyContinue
                [System.IO.Compression.ZipFile]::ExtractToDirectory($zipPath, $extractDir)

                if ($Tool -eq "smoke") {
                    # Replace any previous SmokeAPI binaries/configs cleanly before copying the new release files.
                    Get-ChildItem -LiteralPath $toolDir -File -ErrorAction SilentlyContinue |
                        Where-Object { $_.Name -match '^(smoke|smoke_api|libsmoke)' } |
                        Remove-Item -Force -ErrorAction SilentlyContinue
                } else {
                    Get-ChildItem -LiteralPath $toolDir -File -ErrorAction SilentlyContinue |
                        Where-Object { $_.Name -in @("XGameRuntime.dll", "xstore_unlocker.ini", "SETUP.txt") } |
                        Remove-Item -Force -ErrorAction SilentlyContinue
                }

                $copied = 0
                Get-ChildItem -LiteralPath $extractDir -Recurse -File | ForEach-Object {
                    if ($_.Extension -in @(".dll", ".zon", ".ini", ".txt", ".json")) {
                        Copy-Item -LiteralPath $_.FullName -Destination (Join-Path $toolDir $_.Name) -Force
                        $copied++
                    }
                }
                if ($copied -gt 0) {
                    [System.IO.File]::WriteAllText($verFile, $latest.Tag, (New-Object System.Text.UTF8Encoding $false))
                    $cachedVer = $latest.Tag
                    Write-Host "  [OK] $label $($latest.Tag) installed into $toolDir" -ForegroundColor Green
                }
            } catch {
                Write-Host "  [WARN] Could not download/extract $label ($($latest.Tag)): $_" -ForegroundColor Yellow
            } finally {
                Remove-Item -LiteralPath $tmpRoot -Recurse -Force -ErrorAction SilentlyContinue
            }
        }
    } elseif ($cachedOk) {
        Write-Host "  [NOTICE] GitHub unreachable; using cached $label ($cachedVer)." -ForegroundColor Yellow
    } else {
        Write-Host "  [WARN] Could not fetch $label from GitHub and no local cache exists in $toolDir." -ForegroundColor Yellow
    }

    if ($Tool -eq "smoke") {
        return (Resolve-CachedSmokeInfo -ToolDir $toolDir -Version $cachedVer)
    }
    $xDll = Join-Path $toolDir "XGameRuntime.dll"
    if (Test-Path -LiteralPath $xDll) {
        return [PSCustomObject]@{
            Tool    = "xstore"
            Version = $cachedVer
            ToolDir = $toolDir
            Dll     = $xDll
            IniRef  = Join-Path $toolDir "xstore_unlocker.ini"
        }
    }
    return $null
}

function Test-UsesXGameRuntime {
    param([Parameter(Mandatory = $true)][string]$TargetDir)
    if (-not (Test-Path -LiteralPath $TargetDir)) { return $false }

    $markers = @("MicrosoftGame.Config", "appxmanifest.xml", "gamelaunchhelper.exe", "XGameRuntime.dll", "XGameRuntime_o.dll")
    foreach ($m in $markers) {
        $hit = Get-ChildItem -LiteralPath $TargetDir -Filter $m -Recurse -Depth 3 -File -ErrorAction SilentlyContinue | Select-Object -First 1
        if ($hit) { return $true }
    }

    $exes = Get-ChildItem -LiteralPath $TargetDir -Filter "*.exe" -Recurse -Depth 3 -File -ErrorAction SilentlyContinue | Select-Object -First 8
    foreach ($exe in $exes) {
        try {
            if ($exe.Length -lt 150MB) {
                $bytes = [System.IO.File]::ReadAllBytes($exe.FullName)
                $ascii = [System.Text.Encoding]::ASCII.GetString($bytes)
                if ($ascii -match "XGameRuntime\.dll") { return $true }
            }
        } catch {}
    }
    return $false
}

function Install-XStoreUnlocker {
    param(
        [Parameter(Mandatory = $true)][string[]]$TargetDirs,
        [Parameter(Mandatory = $true)][string]$BinDir,
        [string]$DLCMode = "all",
        [hashtable]$DLCList = @{}
    )

    $info = Ensure-DlcTool -Tool "xstore" -BinDir $BinDir
    if (-not $info -or -not (Test-Path -LiteralPath $info.Dll)) {
        Write-Host "  [WARN] XStoreUnlocker DLL unavailable; skipping XGameRuntime deployment." -ForegroundColor Yellow
        return 0
    }

    $proxySize = (Get-Item -LiteralPath $info.Dll).Length
    $sysXGame = Join-Path $env:SystemRoot "System32\XGameRuntime.dll"
    $unlockAllNum = if ($DLCMode.ToLower() -eq "none" -or $DLCMode.ToLower() -eq "custom") { "0" } else { "1" }
    $count = 0

    foreach ($dir in ($TargetDirs | Select-Object -Unique)) {
        if (-not (Test-Path -LiteralPath $dir)) { continue }
        $dstDll = Join-Path $dir "XGameRuntime.dll"
        $bakDll = Join-Path $dir "XGameRuntime_o.dll"
        $sysMarker = Join-Path $dir ".refix_xstore_sys32"

        if (-not (Test-Path -LiteralPath $bakDll)) {
            if (Test-Path -LiteralPath $dstDll) {
                $curLen = (Get-Item -LiteralPath $dstDll).Length
                if ($curLen -ne $proxySize) {
                    Copy-Item -LiteralPath $dstDll -Destination $bakDll -Force
                    Write-Host "  [OK] Backed up original XGameRuntime.dll -> XGameRuntime_o.dll in $dir" -ForegroundColor Green
                }
            } elseif (Test-Path -LiteralPath $sysXGame) {
                Copy-Item -LiteralPath $sysXGame -Destination $bakDll -Force
                [System.IO.File]::WriteAllText($sysMarker, "sys32`r`n", (New-Object System.Text.UTF8Encoding $false))
                Write-Host "  [OK] Copied System32 XGameRuntime.dll -> XGameRuntime_o.dll in $dir" -ForegroundColor Green
            }
        }

        Copy-Item -LiteralPath $info.Dll -Destination $dstDll -Force
        Write-Host "  [OK] Deployed XStoreUnlocker ($($info.Version)) -> $dstDll" -ForegroundColor Green

        $iniLines = @(
            "; =============================================================================",
            "; Generated by ReFix Import DLCs ($($script:ReFixStudioName))",
            "; NOTE: Only declare DLCs that you have legally purchased and own.",
            "; DISCLAIMER: This tool is provided strictly to declare legally owned DLCs",
            "; for local/offline compatibility. $($script:ReFixStudioName) is not responsible for",
            "; misuse or unauthorized DLC declarations.",
            "; =============================================================================",
            "[Settings]",
            "unlock_all=$unlockAllNum",
            "log_enabled=0",
            "",
            "[Blacklist]",
            "",
            "[DLCs]"
        )
        if ($DLCList) {
            foreach ($k in $DLCList.Keys) {
                $iniLines += "$k=1"
            }
        }
        $iniPath = Join-Path $dir "xstore_unlocker.ini"
        [System.IO.File]::WriteAllText($iniPath, ($iniLines -join "`r`n") + "`r`n", (New-Object System.Text.UTF8Encoding $false))
        Write-Host "  [OK] Generated $iniPath (unlock_all=$unlockAllNum)" -ForegroundColor Green
        $count++
    }
    return $count
}
