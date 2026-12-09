# Deploys a signed .msix to an Xbox in Developer Mode through the Windows Device
# Portal. The console must have Device Portal enabled and the signing certificate
# trusted; both are one-time steps (see docs/PHASE0.md).
#
# SPDX-License-Identifier: MIT
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$ConsoleIp,
    [Parameter(Mandatory)][string]$User,
    [Parameter(Mandatory)][securestring]$Password,
    [Parameter(Mandatory)][string]$Package,
    [int]$Port = 11443,
    [switch]$Uninstall
)

$ErrorActionPreference = "Stop"
if (-not (Test-Path $Package)) { throw "package not found: $Package" }
$Package = (Resolve-Path $Package).Path

# Readable form only inside this process; never written to disk or output.
$bstr = [Runtime.InteropServices.Marshal]::SecureStringToBSTR($Password)
try {
    $plain = [Runtime.InteropServices.Marshal]::PtrToStringBSTR($bstr)
    $base = "https://${ConsoleIp}:${Port}/api/app/packagemanager/package"

    if ($Uninstall) {
        Write-Host "uninstalling via $base"
        $resp = & curl.exe -k -s -S -u "${User}:${plain}" -X DELETE $base
        $resp | Out-Host
        exit $LASTEXITCODE
    }

    Write-Host "deploying $Package to ${ConsoleIp}"
    $resp = & curl.exe -k -s -S -u "${User}:${plain}" -F "file=@$Package" $base
    $code = $LASTEXITCODE
    $resp | Out-Host
    if ($code -ne 0) { throw "upload failed (curl exit $code)" }
} finally {
    [Runtime.InteropServices.Marshal]::ZeroFreeBSTR($bstr)
}

Write-Host ""
Write-Host "If the response is empty, the console accepted the upload; the install"
Write-Host "continues in the background. Watch it on the console's Dev Mode page or run:"
Write-Host "  scripts\read-report.ps1 -ConsoleIp $ConsoleIp -User $User -Password ... -ListPackages"
