#Requires -RunAsAdministrator
<#
.SYNOPSIS
    Installs the pre-signed AlpsPtpBridge driver package on a target Windows 11 x64 system.
    1. Enables Windows Test Signing mode (bcdedit /set testsigning on).
    2. Imports AlpsPtpBridgeTest.cer into LocalMachine\Root and LocalMachine\TrustedPublisher.
    3. Removes any previous AlpsPtpBridge package from DriverStore.
    4. Installs the driver via pnputil and prints device stack diagnostics.
#>
param(
    [switch]$UseDebug
)

$ErrorActionPreference = "Stop"

$RootDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$ParentDir = Split-Path -Parent $RootDir
$ConfigName = if ($UseDebug) { "Debug" } else { "Release" }

$DriverDir = if ($UseDebug) { Join-Path $RootDir "Debug" } else { $RootDir }
if (-not (Test-Path (Join-Path $DriverDir "AlpsPtpBridge.sys"))) {
    $BuildCandidate = Join-Path $ParentDir "build\x64\$ConfigName"
    if (Test-Path (Join-Path $BuildCandidate "AlpsPtpBridge.sys")) {
        $DriverDir = $BuildCandidate
    }
}

$CerPath = Join-Path $RootDir "AlpsPtpBridgeTest.cer"
$InfPath = Join-Path $DriverDir "AlpsPtpBridge.inf"
$SysPath = Join-Path $DriverDir "AlpsPtpBridge.sys"
$CatPath = Join-Path $DriverDir "alpsptpbridge.cat"

if (-not (Test-Path $InfPath)) { throw "INF file not found: $InfPath" }
if (-not (Test-Path $SysPath)) {
    throw "SYS file not found: $SysPath. Run from a release package or build first (or use install_test_driver.ps1 from repo root)."
}

$rebootRequired = $false

Write-Host "[1/5] Checking Windows Test Signing mode (bcdedit testsigning)..." -ForegroundColor Cyan
$bcdOutput = & bcdedit /enum "{current}" | Out-String
if ($bcdOutput -notmatch "testsigning\s+Yes") {
    Write-Host "Enabling bcdedit /set testsigning on..." -ForegroundColor Yellow
    & bcdedit /set testsigning on
    if ($LASTEXITCODE -ne 0) {
        throw "Failed to enable testsigning. Make sure Secure Boot is disabled in BIOS/UEFI."
    }
    $rebootRequired = $true
} else {
    Write-Host "Test signing is already enabled." -ForegroundColor Green
}

Write-Host "[2/5] Importing test certificate into LocalMachine\Root and TrustedPublisher..." -ForegroundColor Cyan
if (Test-Path $CerPath) {
    $certObj = New-Object System.Security.Cryptography.X509Certificates.X509Certificate2($CerPath)
    $thumbprint = $certObj.Thumbprint

    if (-not (Get-ChildItem "Cert:\LocalMachine\Root" | Where-Object { $_.Thumbprint -eq $thumbprint })) {
        Import-Certificate -FilePath $CerPath -CertStoreLocation "Cert:\LocalMachine\Root" | Out-Null
        Write-Host "Added certificate to LocalMachine\Root ($thumbprint)." -ForegroundColor Green
    } else {
        Write-Host "Certificate is already in LocalMachine\Root." -ForegroundColor Green
    }

    if (-not (Get-ChildItem "Cert:\LocalMachine\TrustedPublisher" | Where-Object { $_.Thumbprint -eq $thumbprint })) {
        Import-Certificate -FilePath $CerPath -CertStoreLocation "Cert:\LocalMachine\TrustedPublisher" | Out-Null
        Write-Host "Added certificate to LocalMachine\TrustedPublisher ($thumbprint)." -ForegroundColor Green
    } else {
        Write-Host "Certificate is already in LocalMachine\TrustedPublisher." -ForegroundColor Green
    }
} else {
    Write-Warning "AlpsPtpBridgeTest.cer not found next to script; assuming signing certificate is already trusted."
}

Write-Host "[3/5] Removing older AlpsPtpBridge versions from DriverStore (if installed)..." -ForegroundColor Cyan
$enumOut = & pnputil /enum-drivers | Out-String
$blocks = $enumOut -split "(\r?\n){2,}"
foreach ($blk in $blocks) {
    if ($blk -match "alpsptpbridge\.inf" -and $blk -match "(oem\d+\.inf)") {
        $oemInf = $Matches[1]
        Write-Host "  Removing $oemInf..." -ForegroundColor Yellow
        & pnputil /delete-driver $oemInf /uninstall /force | Out-Null
        if ($LASTEXITCODE -eq 3010) { $rebootRequired = $true }
    }
}

Write-Host "[4/5] Verifying digital signature and installing via pnputil..." -ForegroundColor Cyan
$sysSig = Get-AuthenticodeSignature $SysPath
Write-Host "  AlpsPtpBridge.sys: $($sysSig.Status)"
if (Test-Path $CatPath) {
    $catSig = Get-AuthenticodeSignature $CatPath
    Write-Host "  alpsptpbridge.cat: $($catSig.Status)"
}

& pnputil /add-driver "$InfPath" /install
$pnpExit = $LASTEXITCODE
if ($pnpExit -eq 3010) {
    $rebootRequired = $true
} elseif ($pnpExit -ne 0) {
    Write-Warning "pnputil returned exit code $pnpExit."
}

Write-Host "[5/5] Touchpad device stack diagnostics:" -ForegroundColor Cyan
$devs = Get-PnpDevice | Where-Object { $_.InstanceId -match "ALP0501|SNYALP0501" }
foreach ($d in $devs) {
    $svc = (Get-PnpDeviceProperty -InstanceId $d.InstanceId -KeyName "DEVPKEY_Device_Service" -ErrorAction SilentlyContinue).Data
    $uf  = (Get-PnpDeviceProperty -InstanceId $d.InstanceId -KeyName "DEVPKEY_Device_UpperFilters" -ErrorAction SilentlyContinue).Data -join ", "
    $err = (Get-PnpDeviceProperty -InstanceId $d.InstanceId -KeyName "DEVPKEY_Device_ProblemCode" -ErrorAction SilentlyContinue).Data
    Write-Host "  InstanceId   : $($d.InstanceId)"
    Write-Host "  Name         : $($d.FriendlyName)"
    Write-Host "  Status       : $($d.Status) (ProblemCode=$err)"
    Write-Host "  Service (FDO): $svc  (expected: i8042prt)"
    Write-Host "  UpperFilters : $uf   (expected: vhf, AlpsPtpBridge)"
}

Write-Host ""
if ($rebootRequired) {
    Write-Host "DONE. A REBOOT is required to load the updated driver stack." -ForegroundColor Yellow
} else {
    Write-Host "DONE. Reboot the laptop to refresh the PS/2 touchpad stack." -ForegroundColor Green
}
