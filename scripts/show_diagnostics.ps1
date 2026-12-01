$ErrorActionPreference = "SilentlyContinue"
$path = "HKLM:\SYSTEM\CurrentControlSet\Services\AlpsPtpBridge\Parameters"
if (-not (Test-Path $path)) {
    Write-Host "Diagnostics registry key not found ($path). Has the driver loaded after reboot?" -ForegroundColor Red
    exit 1
}

$p = Get-ItemProperty $path
$hexFields = @(
    "InitStatus", "FailCmd", "FirstFailStatus", "CmdLog",
    "E6Report", "E7Report", "EcReport", "LastPkt03", "LastPkt45",
    "LastBtnPressPkt03", "LastBtnPressPkt45", "LastBtnRelPkt03", "LastBtnRelPkt45",
    "InputMode", "SelectiveReporting",
    "TraceBytes0", "TraceBytes1", "TraceBytes2", "TraceBytes3",
    "TraceStates0", "TraceStates1", "TraceStates2", "TraceStates3"
)

Write-Host "=== AlpsPtpBridge Diagnostics ===" -ForegroundColor Cyan
foreach ($prop in $p.PSObject.Properties) {
    if ($prop.Name -like "PS*") { continue }
    if ($hexFields -contains $prop.Name) {
        $val = [uint32]$prop.Value
        Write-Host ("{0,-20}: 0x{1:X8} ({2})" -f $prop.Name, $val, $val)
    } else {
        Write-Host ("{0,-20}: {1}" -f $prop.Name, $prop.Value)
    }
}
