$ErrorActionPreference = "SilentlyContinue"
$ProjectRoot = Split-Path -Parent $MyInvocation.MyCommand.Path
Set-Location $ProjectRoot

$port = if ($env:PORT) { $env:PORT } else { "8080" }

# Detect active Wi-Fi / LAN IPv4 address
$lanIp = $null
try {
    $ips = Get-NetIPAddress -AddressFamily IPv4 | Where-Object {
        $_.InterfaceAlias -notlike "*Loopback*" -and
        $_.IPAddress -notlike "169.254.*" -and
        $_.PrefixOrigin -ne "WellKnown"
    }
    $wifi = $ips | Where-Object { $_.InterfaceAlias -like "*Wi-Fi*" } | Select-Object -First 1
    if ($wifi) { $lanIp = $wifi.IPAddress }
    elseif ($ips) { $lanIp = ($ips | Select-Object -First 1).IPAddress }
} catch {}

if (-not $lanIp) {
    $line = ipconfig | Select-String -Pattern "IPv4 Address.*:\s*([0-9]+\.[0-9]+\.[0-9]+\.[0-9]+)" | Select-Object -First 1
    if ($line -and $line.Matches.Count -gt 0) {
        $lanIp = $line.Matches[0].Groups[1].Value
    }
}

# Check / add Windows Firewall rule for inbound TCP port
$ruleName = "SpiceZestBistro-HTTP-$port"
$hasRule = (netsh advfirewall firewall show rule name="$ruleName" 2>$null) -match $ruleName
if (-not $hasRule) {
    $isAdmin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
    if ($isAdmin) {
        netsh advfirewall firewall add rule name="$ruleName" dir=in action=allow protocol=TCP localport=$port profile=private,domain,public | Out-Null
        $hasRule = $true
        Write-Host "[OK] Added Windows Firewall rule '$ruleName' for TCP port $port." -ForegroundColor Green
    }
}

Write-Host ""
Write-Host "=============================================================" -ForegroundColor Cyan
Write-Host "  Spice & Zest Bistro — Wi-Fi / LAN Hosting Ready" -ForegroundColor Cyan
Write-Host "=============================================================" -ForegroundColor Cyan
Write-Host "  On this PC:"
Write-Host "    Customer Site : http://localhost:$port/index.html"
Write-Host "    Admin Panel   : http://localhost:$port/admin.html"
if ($lanIp) {
    Write-Host ""
    Write-Host "  On any Phone / Laptop on the SAME Wi-Fi:" -ForegroundColor Yellow
    Write-Host "    Customer Site : http://$($lanIp):$port/index.html" -ForegroundColor Green
    Write-Host "    Admin Panel   : http://$($lanIp):$port/admin.html" -ForegroundColor Green
} else {
    Write-Host "  [!] Could not auto-detect Wi-Fi IPv4. Run 'ipconfig' to check your IP." -ForegroundColor Yellow
}
if (-not $hasRule) {
    Write-Host ""
    Write-Host "  [!] Windows Firewall may block other devices on Wi-Fi!" -ForegroundColor Red
    Write-Host "      Right-click start_wifi.bat -> 'Run as administrator' once, OR run:" -ForegroundColor Yellow
    Write-Host "      netsh advfirewall firewall add rule name=`"$ruleName`" dir=in action=allow protocol=TCP localport=$port" -ForegroundColor White
}
Write-Host "=============================================================" -ForegroundColor Cyan
Write-Host ""

& "$ProjectRoot\backend\restaurant_server.exe"
