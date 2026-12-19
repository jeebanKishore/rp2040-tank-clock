# TankClockSysmon - Windows Task Scheduler Installer

$ErrorActionPreference = 'Stop'

# Automatically request administrator privileges
$identity = [Security.Principal.WindowsIdentity]::GetCurrent()
$principal = New-Object Security.Principal.WindowsPrincipal($identity)

if (-not $principal.IsInRole(
    [Security.Principal.WindowsBuiltInRole]::Administrator
)) {
    Write-Host "Requesting administrator privileges..."

    Start-Process powershell.exe `
        -Verb RunAs `
        -ArgumentList "-NoProfile -ExecutionPolicy Bypass -File `"$PSCommandPath`""

    exit
}

# Configuration
$taskName = 'TankClockSysmon'
$scriptPath = Join-Path $PSScriptRoot 'sysmon_sender.py'

if (-not (Test-Path $scriptPath)) {
    throw "Python script not found: $scriptPath"
}

# Locate Python
$python = Get-Command pythonw.exe -ErrorAction SilentlyContinue

if (-not $python) {
    $python = Get-Command python.exe -ErrorAction Stop
}

$pythonPath = $python.Source

# Current Windows user
$currentUser = [Security.Principal.WindowsIdentity]::GetCurrent().Name

# Task action
$action = New-ScheduledTaskAction `
    -Execute $pythonPath `
    -Argument "`"$scriptPath`"" `
    -WorkingDirectory $PSScriptRoot

# Trigger on login
$trigger = New-ScheduledTaskTrigger -AtLogOn -User $currentUser

# Task settings
$settings = New-ScheduledTaskSettingsSet `
    -AllowStartIfOnBatteries `
    -DontStopIfGoingOnBatteries `
    -RestartCount 3 `
    -RestartInterval (New-TimeSpan -Minutes 1) `
    -ExecutionTimeLimit (New-TimeSpan -Seconds 0)

# Run as current user without storing password
$taskPrincipal = New-ScheduledTaskPrincipal `
    -UserId $currentUser `
    -LogonType Interactive `
    -RunLevel Limited

# Register task
Register-ScheduledTask `
    -TaskName $taskName `
    -Action $action `
    -Trigger $trigger `
    -Settings $settings `
    -Principal $taskPrincipal `
    -Description 'RP2040 Tank Clock USB PC Stats Sender' `
    -Force | Out-Null

# Start immediately
Start-ScheduledTask -TaskName $taskName

Write-Host ""
Write-Host "SUCCESS: Task installed and started!" -ForegroundColor Green
Write-Host "Task: $taskName"
Write-Host "Python: $pythonPath"
Write-Host "User: $currentUser"