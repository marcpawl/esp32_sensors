#Requires -RunAsAdministrator
[CmdletBinding()]
param(
    [string]$BusId,
    [string]$FilterPattern = 'CP210|CH340|CH341|FTDI|Silicon Labs|Espressif|USB Serial|JTAG'
)

if (-not (Get-Command usbipd -ErrorAction SilentlyContinue)) {
    Write-Error "usbipd was not found. Install it first with: winget install dorssel.usbipd-win"
    exit 1
}

$lines = usbipd list 2>&1
if ($LASTEXITCODE -ne 0) {
    Write-Error "Failed to run 'usbipd list'."
    exit 1
}

$devices = foreach ($line in $lines) {
    # Matches rows like: 2-4  10c4:ea60  CP2102 USB to UART Bridge Controller  Not shared
    if ($line -match '^\s*(\d+-\d+)\s+[0-9a-fA-F]{4}:[0-9a-fA-F]{4}\s+(.+?)\s{2,}(.+)$') {
        [PSCustomObject]@{
            BusId = $matches[1].Trim()
            Name  = $matches[2].Trim()
            State = $matches[3].Trim()
            Raw   = $line.Trim()
        }
    }
}

if (-not $devices) {
    Write-Warning "No USB devices parsed from 'usbipd list'. Raw output:"
    $lines | ForEach-Object { Write-Host $_ }
    exit 1
}

if ([string]::IsNullOrWhiteSpace($BusId)) {
    $matchesFound = @($devices | Where-Object { $_.Name -match $FilterPattern })

    if ($matchesFound.Count -eq 0) {
        Write-Warning "No ESP32/serial device matched '$FilterPattern'. Current USB devices:"
        $devices | Format-Table BusId, State, Name -AutoSize
        Write-Host "Re-run with: .\attach-esp32-wsl.ps1 -BusId <BUSID>" -ForegroundColor Yellow
        exit 1
    }

    if ($matchesFound.Count -gt 1) {
        Write-Host "Multiple matching USB devices found:" -ForegroundColor Yellow
        $matchesFound | Format-Table BusId, State, Name -AutoSize
        Write-Host "Re-run with: .\attach-esp32-wsl.ps1 -BusId <BUSID>" -ForegroundColor Yellow
        exit 1
    }

    $target = $matchesFound[0]
} else {
    $target = $devices | Where-Object { $_.BusId -eq $BusId }
    if (-not $target) {
        Write-Error "BUSID '$BusId' was not found in 'usbipd list'."
        $devices | Format-Table BusId, State, Name -AutoSize
        exit 1
    }
}

Write-Host "Target device: [$($target.BusId)] $($target.Name) (State: $($target.State))" -ForegroundColor Cyan

# Bind if not already shared/bound
if ($target.State -eq 'Not shared') {
    Write-Host "Binding BUSID $($target.BusId)..."
    usbipd bind --busid $target.BusId
    if ($LASTEXITCODE -ne 0) {
        Write-Error "usbipd bind failed for BUSID $($target.BusId)."
        exit 1
    }
}

# Attach to WSL with auto-attach enabled
Write-Host "Attaching BUSID $($target.BusId) to WSL with --auto-attach..."
usbipd attach --wsl --busid $target.BusId --auto-attach
if ($LASTEXITCODE -ne 0) {
    Write-Host "Attach failed. If WSL kernel is missing vhci-hcd, run: wsl -e sudo modprobe vhci-hcd" -ForegroundColor Yellow
    exit 1
}

Write-Host "Done. Verify inside WSL with: ls -l /dev/ttyUSB* /dev/ttyACM*" -ForegroundColor Green