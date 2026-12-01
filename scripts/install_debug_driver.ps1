#Requires -RunAsAdministrator
<#
.SYNOPSIS
    Enables kernel DbgPrintEx logging (IHVDRIVER = 0xFFFFFFFF) for DebugView
    and installs the Debug build of AlpsPtpBridge.
#>
$ErrorActionPreference = "Stop"

$RootDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$MainScript = Join-Path $RootDir "install_driver.ps1"

if (-not (Test-Path $MainScript)) {
    throw "Main installer script not found: $MainScript"
}

Write-Host "[0/5] Enabling kernel KdPrintEx logs (Debug Print Filter -> IHVDRIVER)..." -ForegroundColor Cyan
$dbgKey = "HKLM:\SYSTEM\CurrentControlSet\Control\Session Manager\Debug Print Filter"
if (-not (Test-Path $dbgKey)) {
    New-Item -Path $dbgKey -Force | Out-Null
}
Set-ItemProperty -Path $dbgKey -Name "IHVDRIVER" -Type DWord -Value 0xFFFFFFFF
Write-Host "  Set IHVDRIVER = 0xFFFFFFFF (takes full effect for boot logs after reboot)." -ForegroundColor Green

& $MainScript -UseDebug
