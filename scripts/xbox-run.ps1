# One command for the whole console round trip: deploy the newest package, launch
# it, and pull the answer back.
#
# The Device Portal details this encodes (learned the hard way):
#   * every mutating call needs the CSRF-Token cookie echoed as X-CSRF-Token,
#   * app install is POST /api/app/packagemanager/package?package=<file name> with
#     the package as a multipart file part,
#   * task manager identifiers are base64 (the docs' "hex64"),
#   * on this SystemOS build the task manager cannot start apps at all
#     (0x8D160120 for every app, system ones included), so -Launch reports the
#     failure and stops; launch from the dashboard instead.
#
# SPDX-License-Identifier: MIT
[CmdletBinding()]
param(
    [string]$ConsoleIp = "xbox",
    [int]$Port = 11443,
    [string]$Package = "",
    [string]$Praid = "App",
    [string]$Pfn = "PvZ2Reflourished.Phase0_1c7sm03v380bp",
    [switch]$Deploy,
    [switch]$Launch,
    [switch]$Report
)

$ErrorActionPreference = "Stop"
if (-not ($Deploy -or $Launch -or $Report)) { $Deploy = $true; $Launch = $true; $Report = $true }

$root = Resolve-Path (Join-Path $PSScriptRoot "..")
$api = "https://${ConsoleIp}:${Port}/api"

function B64([string]$s) { [Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($s)) }

function New-Csrf {
    $hdr = curl.exe -k -s -D - -o NUL --max-time 20 "$api/os/info"
    $m = $hdr | Select-String -Pattern "^Set-Cookie: CSRF-Token=(.+)$"
    if (-not $m) { throw "the portal did not return a CSRF token; is the console awake?" }
    return $m.Matches[0].Groups[1].Value.Trim()
}

function Get-State {
    for ($i = 0; $i -lt 90; $i++) {
        $body = curl.exe -k -s --max-time 20 "$api/app/packagemanager/state"
        if ($body -match '"Success"') { return $body }
        Start-Sleep -Seconds 2
    }
    return "timed out waiting for the install"
}

if (-not $Package) {
    $Package = Get-ChildItem (Join-Path $root "out") -Filter "PvZ2Reflourished.Phase0_*" |
        Sort-Object LastWriteTime -Descending | Select-Object -First 1 -Expand FullName
    if (-not $Package) { throw "no package in out/; run scripts/build-phase0.ps1 first" }
}
$Package = (Resolve-Path $Package).Path
$token = New-Csrf

if ($Deploy) {
    $name = Split-Path $Package -Leaf
    Write-Host "== deploy $name =="
    Push-Location (Split-Path $Package -Parent)
    try {
        curl.exe -k -s -S --max-time 600 -H "X-CSRF-Token: $token" -b "CSRF-Token=$token" `
            -F "file=@$name;type=application/octet-stream" `
            "https://${ConsoleIp}:${Port}/api/app/packagemanager/package?package=$name" | Out-Host
    } finally { Pop-Location }
    Write-Host (Get-State)
}

if ($Launch) {
    Write-Host "== launch (${Pfn}!${Praid}) =="
    $resp = curl.exe -k -s --max-time 30 -H "X-CSRF-Token: $token" -b "CSRF-Token=$token" -X POST -d "" `
        "https://${ConsoleIp}:${Port}/api/taskmanager/app?appid=$(B64 $Praid)&package=$(B64 $Pfn)"
    if ($resp) {
        Write-Host $resp
        Write-Warning "The console refused the launch. On this SystemOS build the portal cannot start any app - launch it from the dashboard, then run this script with -Report."
    }
}

if ($Report) {
    Write-Host "== read the answer =="
    $full = (curl.exe -k -s --max-time 30 "$api/app/packagemanager/packages" | ConvertFrom-Json).InstalledPackages |
        Where-Object { $_.PackageFullName -like "PvZ2Reflourished.Phase0_*" } |
        Sort-Object { [version]"$($_.Version.Major).$($_.Version.Minor).$($_.Version.Build).$($_.Version.Revision)" } -Descending |
        Select-Object -First 1
    if ($full) { $fullName = $full.PackageFullName } else { $fullName = "PvZ2Reflourished.Phase0_0.1.0.4_x64__1c7sm03v380bp" }

    $outDir = Join-Path $root "out\console"
    New-Item -ItemType Directory -Path $outDir -Force | Out-Null
    $found = $false
    foreach ($file in @("phase0-report.json", "phase0.log")) {
        $dest = Join-Path $outDir $file
        curl.exe -k -s --max-time 30 -o $dest `
            "$api/filesystem/apps/file?knownfolderid=LocalAppData&packagefullname=$([uri]::EscapeDataString($fullName))&filename=$file&path=LocalState"
        if ((Test-Path $dest) -and (Get-Item $dest).Length -gt 0) {
            Write-Host "   $file -> $dest"
            if ($file -like "*.json") { $found = $true }
        } else { Write-Host "   $file : not there yet" }
    }
    if ($found) { Write-Host ""; Get-Content (Join-Path $outDir "phase0-report.json") -Raw | Out-Host }
    else { Write-Warning "no report: the app has not run yet. Launch 'PvZ2 Phase 0' on the console." }
}
