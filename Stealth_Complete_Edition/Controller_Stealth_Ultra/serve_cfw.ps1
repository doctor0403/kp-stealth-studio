param(
    [Parameter(Mandatory=$true)][Alias("FirmwareFile")][string]$WkfwFile,
    [Parameter(Mandatory=$false)][string]$Md5File = "",
    [string]$Label = "Stealth Ultra CFW"
)

$ErrorActionPreference = "Stop"
$scriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$wkfwPath = Join-Path $scriptDir $WkfwFile
if ([string]::IsNullOrWhiteSpace($Md5File)) {
    $candidateMd5 = ($WkfwFile -replace '\.wkfw$', '_MD5.bin')
    if (Test-Path (Join-Path $scriptDir $candidateMd5)) {
        $Md5File = $candidateMd5
    } else {
        $Md5File = "LBX1482_MD5.bin"
    }
}
$md5Path  = Join-Path $scriptDir $Md5File

if (-not (Test-Path $wkfwPath)) {
    Write-Host "[ERROR] Firmware file not found: $wkfwPath" -ForegroundColor Red
    exit 1
}
if (-not (Test-Path $md5Path)) {
    Write-Host "[ERROR] MD5 file not found: $md5Path" -ForegroundColor Red
    exit 1
}

$wkfwBytes = [System.IO.File]::ReadAllBytes($wkfwPath)
$md5Bytes  = [System.IO.File]::ReadAllBytes($md5Path)
$md5Text   = [System.Text.Encoding]::ASCII.GetString($md5Bytes).Trim()

Write-Host "==================================================================" -ForegroundColor Magenta
Write-Host "  TURTLE BEACH STEALTH ULTRA - LOCAL FIRMWARE SERVER (PORT 8482)  " -ForegroundColor Magenta
Write-Host "==================================================================" -ForegroundColor Magenta
Write-Host "  Profile : $Label"
Write-Host "  Firmware: $WkfwFile ($($wkfwBytes.Length) bytes)"
Write-Host "  MD5     : $md5Text"
Write-Host ""

# Ensure UWP loopback exemption for Turtle Beach Control Center 2
$pkgFamily = "TurtleBeachInc.TurtleBeachControlCenter2_3pzeze0ym1bc2"
Write-Host "[1] Ensuring UWP loopback exemption for $pkgFamily..."
try {
    CheckNetIsolation LoopbackExempt -a -n="$pkgFamily" | Out-Null
    Write-Host "    OK." -ForegroundColor Green
} catch {
    Write-Host "    [WARN] CheckNetIsolation returned an error (run as Administrator if needed)." -ForegroundColor Yellow
}

# Stop any stale PowerShell listener already holding TCP port 8482
Write-Host "[2] Checking port 8482..."
try {
    $conns = Get-NetTCPConnection -LocalPort 8482 -State Listen -ErrorAction SilentlyContinue
    foreach ($c in $conns) {
        if ($c.OwningProcess -and $c.OwningProcess -ne $PID) {
            $proc = Get-Process -Id $c.OwningProcess -ErrorAction SilentlyContinue
            if ($proc -and ($proc.ProcessName -match "powershell|pwsh")) {
                Write-Host "    Stopping previous PowerShell server on port 8482 (PID $($proc.Id))..." -ForegroundColor Yellow
                Stop-Process -Id $proc.Id -Force -ErrorAction SilentlyContinue
                Start-Sleep -Milliseconds 350
            } else {
                Write-Host "    [WARN] Port 8482 in use by $($proc.ProcessName) (PID $($c.OwningProcess))." -ForegroundColor Red
            }
        }
    }
} catch {
    # Fallback using netstat for older Windows PowerShell environments
    $lines = netstat -ano -p TCP 2>$null | Select-String ":8482\s+.*LISTENING\s+(\d+)"
    foreach ($m in $lines) {
        $ownerPid = [int]$m.Matches[0].Groups[1].Value
        if ($ownerPid -ne $PID) {
            $proc = Get-Process -Id $ownerPid -ErrorAction SilentlyContinue
            if ($proc -and ($proc.ProcessName -match "powershell|pwsh")) {
                Write-Host "    Stopping previous PowerShell server on port 8482 (PID $ownerPid)..." -ForegroundColor Yellow
                Stop-Process -Id $ownerPid -Force -ErrorAction SilentlyContinue
                Start-Sleep -Milliseconds 350
            }
        }
    }
}

$listener = New-Object System.Net.HttpListener
$listener.Prefixes.Add("http://127.0.0.1:8482/")
try {
    $listener.Start()
} catch {
    Write-Host "[ERROR] Failed to start listener on http://127.0.0.1:8482/: $_" -ForegroundColor Red
    Write-Host "        Close any other open flash windows or run as Administrator and try again." -ForegroundColor Yellow
    exit 1
}

Write-Host "[3] Serving on http://127.0.0.1:8482/ -- Ready!" -ForegroundColor Cyan
Write-Host ""
Write-Host "NEXT STEPS IN CONTROL CENTER 2:" -ForegroundColor White
Write-Host "  1. Open Turtle Beach Control Center 2 with controller plugged in via USB."
Write-Host "  2. Update Firmware (click 'Force Update' / 'Update All' if already up to date"
Write-Host "     so BOTH Controller MCU and Display OLED update 100%)."
Write-Host "  3. Wait until controller reboots back to Home Screen, then press Ctrl+C here."
Write-Host ""

try {
    while ($listener.IsListening) {
        $ctx = $listener.GetContext()
        $req = $ctx.Request
        $res = $ctx.Response
        $path = $req.Url.AbsolutePath
        Write-Host ("[{0}] {1} {2}" -f (Get-Date -Format "HH:mm:ss"), $req.HttpMethod, $req.RawUrl) -ForegroundColor Gray

        if ($path -eq "/LBX1482_MD5.bin") {
            $res.StatusCode = 200
            $res.ContentType = "application/octet-stream"
            $res.ContentLength64 = $md5Bytes.Length
            if ($req.HttpMethod -ne "HEAD") {
                $res.OutputStream.Write($md5Bytes, 0, $md5Bytes.Length)
            }
        } elseif ($path -eq "/LBX1482.wkfw") {
            $res.StatusCode = 200
            $res.ContentType = "application/octet-stream"
            $res.ContentLength64 = $wkfwBytes.Length
            if ($req.HttpMethod -ne "HEAD") {
                $res.OutputStream.Write($wkfwBytes, 0, $wkfwBytes.Length)
            }
            Write-Host "    -> Delivered $WkfwFile ($($wkfwBytes.Length) bytes)" -ForegroundColor Green
        } else {
            $res.StatusCode = 404
        }
        $res.Close()
    }
} finally {
    if ($listener.IsListening) { $listener.Stop() }
    $listener.Close()
}
