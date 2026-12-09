# Pulls Phase 0's answer off the console: the package list, phase0-report.json and
# phase0.log, through the Device Portal file API.
#
# SPDX-License-Identifier: MIT
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$ConsoleIp,
    [Parameter(Mandatory)][string]$User,
    [Parameter(Mandatory)][securestring]$Password,
    [int]$Port = 11443,
    [string]$PackageFullName = "",
    [string]$OutDir = "",
    [switch]$ListPackages
)

$ErrorActionPreference = "Stop"
if (-not $OutDir) { $OutDir = Join-Path (Split-Path -Parent $PSScriptRoot) "out\console" }
New-Item -ItemType Directory -Path $OutDir -Force | Out-Null

$bstr = [Runtime.InteropServices.Marshal]::SecureStringToBSTR($Password)
try {
    $plain = [Runtime.InteropServices.Marshal]::PtrToStringBSTR($bstr)
    $auth = "${User}:${plain}"
    $api = "https://${ConsoleIp}:${Port}/api"

    if (-not $PackageFullName) {
        Write-Host "== packages =="
        $json = & curl.exe -k -s -S -u $auth "$api/app/packagemanager/packages"
        if ($ListPackages) { $json | Out-Host }
        $found = ($json | ConvertFrom-Json).InstalledPackages |
            Where-Object { $_.Name -like "*Phase0*" -or $_.PackageFullName -like "*Phase0*" } |
            Select-Object -First 1
        if (-not $found) { throw "PvZ2Reflourished.Phase0 is not installed on the console" }
        $PackageFullName = $found.PackageFullName
        Write-Host "   $PackageFullName"
    }

    foreach ($name in @("phase0-report.json", "phase0.log")) {
        $dest = Join-Path $OutDir $name
        $url = "$api/filesystem/apps/file?knownfolderid=LocalAppData&packagefullname=$([uri]::EscapeDataString($PackageFullName))&filename=$([uri]::EscapeDataString($name))&path="
        & curl.exe -k -s -S -u $auth -o $dest $url
        if ($LASTEXITCODE -ne 0) { Write-Warning "could not fetch $name" }
        elseif (Test-Path $dest) { Write-Host "   $name -> $dest" }
    }
} finally {
    [Runtime.InteropServices.Marshal]::ZeroFreeBSTR($bstr)
}

$report = Join-Path $OutDir "phase0-report.json"
if (Test-Path $report) {
    Write-Host ""
    Write-Host "== report =="
    Get-Content $report -Raw | Out-Host
}
