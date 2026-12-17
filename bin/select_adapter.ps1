param(
    [string]$Current = "",
    [string]$OutFile = ""
)

$ErrorActionPreference = "SilentlyContinue"

function Get-BestDefaultRouteIfIndex {
    try {
        $routes = Get-NetRoute -AddressFamily IPv4 -DestinationPrefix "0.0.0.0/0" -ErrorAction Stop |
                  Sort-Object { [int]$_.RouteMetric + [int]$_.InterfaceMetric } |
                  Select-Object -First 1
        if ($routes) { return [int]$routes.InterfaceIndex }
    } catch {}
    return 0
}

function Get-SelectableAdapters {
    $bestIf = Get-BestDefaultRouteIfIndex
    $list = @()
    foreach ($ni in [System.Net.NetworkInformation.NetworkInterface]::GetAllNetworkInterfaces()) {
        if ($ni.OperationalStatus -ne [System.Net.NetworkInformation.OperationalStatus]::Up) { continue }
        if ($ni.NetworkInterfaceType -eq [System.Net.NetworkInformation.NetworkInterfaceType]::Loopback) { continue }
        $ipProps = $ni.GetIPProperties()
        if (-not $ipProps) { continue }

        $v4Props = $null
        try { $v4Props = $ipProps.GetIPv4Properties() } catch {}
        $ifIdx = if ($v4Props) { [int]$v4Props.Index } else { 0 }

        $hasGw = $false
        foreach ($gw in $ipProps.GatewayAddresses) {
            if ($gw.Address.AddressFamily -eq [System.Net.Sockets.AddressFamily]::InterNetwork) {
                $gwStr = $gw.Address.ToString()
                if ($gwStr -ne "0.0.0.0") { $hasGw = $true; break }
            }
        }

        $textLower = ($ni.Name + " " + $ni.Description).ToLowerInvariant()
        $isVpn = $textLower -match 'wireguard|easytier|wintun|zerotier|tailscale|radmin|hamachi'
        $isVirtual = (-not $isVpn) -and ($textLower -match 'virtual|vbox|virtualbox|vmware|hyper-v|hyperv|wsl|docker|vethernet|veth|switch|conmutador|bridge|multiplexor|vmnet|tap|tun')
        $isBest = ($bestIf -ne 0 -and $ifIdx -eq $bestIf)

        foreach ($uni in $ipProps.UnicastAddresses) {
            if ($uni.Address.AddressFamily -ne [System.Net.Sockets.AddressFamily]::InterNetwork) { continue }
            $ipStr = $uni.Address.ToString()
            if ($ipStr.StartsWith("127.") -or $ipStr.StartsWith("169.254.") -or $ipStr -eq "0.0.0.0") { continue }
            $prefix = try { [int]$uni.PrefixLength } catch { 24 }
            $speedBps = [int64]$ni.Speed
            $speedText = if ($speedBps -ge 1000000000) {
                "$([math]::Round($speedBps / 1000000000.0, 1)) Gbps"
            } elseif ($speedBps -ge 1000000) {
                "$([math]::Round($speedBps / 1000000.0)) Mbps"
            } else { "" }

            $tags = @()
            if ($isBest) { $tags += "Default" }
            if ($isVpn) { $tags += "VPN" }
            elseif ($isVirtual) { $tags += "Virtual" }
            if (-not $hasGw) { $tags += "No Gateway" }

            $rank = 0
            if ($isBest) { $rank += 1000 }
            if ($hasGw) { $rank += 200 }
            if ($isVpn) { $rank += 100 }
            if (-not $isVirtual -or $hasGw -or $isBest) { $rank += 50 }

            $list += [PSCustomObject]@{
                Name      = $ni.Name
                Ip        = $ipStr
                Prefix    = $prefix
                SpeedText = $speedText
                Tags      = ($tags -join ", ")
                Rank      = $rank
            }
        }
    }
    return @($list | Sort-Object -Property @{Expression="Rank";Descending=$true}, @{Expression="Name";Descending=$false})
}

$adapters = @(Get-SelectableAdapters)
$result = ""

if ($adapters.Count -gt 1) {
    Write-Host ""
    Write-Host "===================================================================="
    Write-Host "  Multiple Network Adapters Detected"
    Write-Host "===================================================================="
    Write-Host "  [0] Automatic (follow Windows preferred route)"
    for ($i = 0; $i -lt $adapters.Count; $i++) {
        $a = $adapters[$i]
        $sp = if ($a.SpeedText) { " ($($a.SpeedText))" } else { "" }
        $tg = if ($a.Tags) { " [$($a.Tags)]" } else { "" }
        Write-Host ("  [{0}] {1} - {2}/{3}{4}{5}" -f ($i + 1), $a.Name, $a.Ip, $a.Prefix, $sp, $tg)
    }
    if ($Current) {
        Write-Host "  Current ReFix.ini override: $Current"
    }
    Write-Host ""
    $prompt = if ($Current) {
        "Select adapter [0-$($adapters.Count)] (Enter to keep '$Current', 0 for Auto)"
    } else {
        "Select adapter [0-$($adapters.Count)] (Enter for Automatic)"
    }
    $choice = (Read-Host $prompt).Trim()
    if ($choice -ne "") {
        if ($choice -eq "0" -or $choice -ieq "auto") {
            $result = "__AUTO__"
        } elseif ($choice -match '^\d+$') {
            $idx = [int]$choice
            if ($idx -ge 1 -and $idx -le $adapters.Count) {
                $result = $adapters[$idx - 1].Name
            }
        } else {
            $result = $choice
        }
    }
}

if ($OutFile) {
    $utf8NoBom = New-Object System.Text.UTF8Encoding($false)
    [System.IO.File]::WriteAllText($OutFile, $result, $utf8NoBom)
} elseif ($result) {
    Write-Output $result
}
