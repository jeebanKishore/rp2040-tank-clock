param(
    [string]$Target = "tank_clock",
    [string]$BuildDir = "build",
    [string]$ComPort = ""
)

$ErrorActionPreference = "Stop"
# Refresh PATH in case tools were installed after this shell session started
$env:Path = [Environment]::GetEnvironmentVariable("Path", "Machine") + ";" + [Environment]::GetEnvironmentVariable("Path", "User")
$uf2 = Join-Path $BuildDir "$Target.uf2"

Write-Host "[1/3] Building target '$Target'..." -ForegroundColor Cyan
cmake --build $BuildDir --target $Target
if ($LASTEXITCODE -ne 0) {
    Write-Error "Build failed."
    exit 1
}

if (-not (Test-Path $uf2)) {
    Write-Error "UF2 not found: $uf2"
    exit 1
}

# Try picotool first (works automatically if WinUSB driver is bound)
Write-Host "[2/3] Attempting picotool auto-flash..." -ForegroundColor Cyan
$picotool = Get-Command picotool -ErrorAction SilentlyContinue
if ($picotool) {
    & picotool load -f -x $uf2 2>$null
    if ($LASTEXITCODE -eq 0) {
        Write-Host "[3/3] Flashed and rebooted via picotool!" -ForegroundColor Green
        exit 0
    }
}

# Fallback: 1200-baud serial reset + RPI-RP2/RP2350 mass-storage copy
function Get-PicoDrive {
    $vol = Get-Volume | Where-Object { $_.FileSystemLabel -in @("RPI-RP2", "RP2350") } | Select-Object -First 1
    if ($vol -and $vol.DriveLetter) {
        return "$($vol.DriveLetter):\"
    }
    return $null
}

$drive = Get-PicoDrive
if (-not $drive) {
    if (-not $ComPort) {
        # Look for Raspberry Pi USB CDC (VID_2E8A)
        $dev = Get-PnpDevice -Class Ports -PresentOnly -ErrorAction SilentlyContinue |
               Where-Object { $_.InstanceId -match "VID_2E8A" } |
               Select-Object -First 1
        if ($dev -and $dev.FriendlyName -match "(COM\d+)") {
            $ComPort = $Matches[1]
        }
    }

    if ($ComPort) {
        Write-Host "[2/3] Triggering 1200-baud BOOTSEL reset on $ComPort..." -ForegroundColor Cyan
        try {
            $port = New-Object System.IO.Ports.SerialPort $ComPort, 1200, None, 8, One
            $port.DtrEnable = $true
            $port.Open()
            Start-Sleep -Milliseconds 100
            $port.DtrEnable = $false
            $port.Close()
            $port.Dispose()
        } catch {
            Write-Warning "Could not open $ComPort at 1200 baud: $_"
        }

        for ($i = 0; $i -lt 25; $i++) {
            Start-Sleep -Milliseconds 200
            $drive = Get-PicoDrive
            if ($drive) { break }
        }
    }
}

if (-not $drive) {
    Write-Host ""
    Write-Host "No running Pico (VID_2E8A) or RPI-RP2/RP2350 drive detected." -ForegroundColor Yellow
    Write-Host "For the very first flash: hold BOOT, plug in USB, then re-run this script." -ForegroundColor Yellow
    exit 1
}

Write-Host "[3/3] Copying $uf2 to $drive..." -ForegroundColor Cyan
Copy-Item $uf2 $drive -Force
Write-Host "Done! Pico will reboot automatically." -ForegroundColor Green
