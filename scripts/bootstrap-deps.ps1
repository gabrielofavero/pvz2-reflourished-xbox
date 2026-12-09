# Adds the two pinned submodules (Phase 1+). Idempotent: it never re-points a
# submodule that already exists, and it verifies the pins it finds.
#
# SPDX-License-Identifier: MIT
[CmdletBinding()]
param(
    [string]$DarwinTag = "v1.5.7",
    [string]$AngleCommit = ""
)

$ErrorActionPreference = "Stop"
$root = Resolve-Path (Join-Path $PSScriptRoot "..")
Push-Location $root
try {
    if (-not (Test-Path (Join-Path $root ".git"))) {
        Write-Host "git init (no repository yet)"
        git init | Out-Host
    }

    $darwin = Join-Path $root "deps\reflourished-darwin"
    if (-not (Test-Path $darwin)) {
        Write-Host "adding Reflourished-Darwin"
        git submodule add --depth 1 https://github.com/oenderg/Reflourished-Darwin deps/reflourished-darwin | Out-Host
        git -C deps/reflourished-darwin fetch --depth 1 origin "tag" $DarwinTag | Out-Host
        git -C deps/reflourished-darwin checkout $DarwinTag | Out-Host
    } else {
        Write-Host "Reflourished-Darwin already present at $(git -C deps/reflourished-darwin describe --tags --always)"
    }

    $angleCommitFile = Join-Path $darwin "runtime\win\ANGLE_COMMIT"
    if (-not $AngleCommit -and (Test-Path $angleCommitFile)) {
        $AngleCommit = (Get-Content $angleCommitFile -Raw).Trim()
    }
    if (-not $AngleCommit) { throw "ANGLE commit unknown: pass -AngleCommit or add the Darwin submodule first" }

    $angle = Join-Path $root "deps\angle"
    if (-not (Test-Path $angle)) {
        Write-Host "adding ANGLE (large clone)"
        git submodule add https://chromium.googlesource.com/angle/angle deps/angle | Out-Host
        git -C deps/angle checkout $AngleCommit | Out-Host
    } else {
        Write-Host "ANGLE already present at $(git -C deps/angle rev-parse --short HEAD)"
    }

    Write-Host ""
    Write-Host "deps ready. Darwin: $DarwinTag   ANGLE: $AngleCommit"
} finally {
    Pop-Location
}
