<#
.SYNOPSIS
    Sets up the build-time translator: MSYS2 CLANG64 at the versions the x64 build is
    pinned to, ScarletNX's recompiler library at the commit the project patches, and
    tools/snxtl built against it.

.DESCRIPTION
    Phase 1 translates the guest at build time. That needs the same compiler and LLVM the
    upstream release was made with, because a different LLVM is a different translator.
    This script reproduces the documented route end to end, and is idempotent: re-running
    it only redoes what is missing.

    Nothing here ends up in the package. It installs a build toolchain outside the repo.

.PARAMETER Msys2Root
    Where MSYS2 lives (or goes). Its clang64 tree carries clang 23 and LLVM 23.

.PARAMETER WorkRoot
    Working folder for the ScarletNX checkout, its install prefix and the snxtl build.
    ASCII and short on purpose: the recompiler's build does not enjoy long or non-ASCII
    paths, and this folder is always outside the repository.

.PARAMETER SkipPackages
    Skip the pinned CLANG64 package install (when the packages are already there).

.PARAMETER Force
    Re-download and re-extract MSYS2 even if it is present.

.EXAMPLE
    .\scripts\build-translator.ps1 -Msys2Root D:\msys64 -WorkRoot D:\snx
#>
[CmdletBinding()]
param(
    [string]$Msys2Root = (Join-Path $env:SystemDrive 'msys64'),
    [string]$WorkRoot  = (Join-Path $env:SystemDrive 'snx'),
    [switch]$SkipPackages,
    [switch]$Force
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$darwin = Join-Path $repo 'deps\reflourished-darwin'

function Say($msg) { Write-Host "[translator] $msg" -ForegroundColor Cyan }
function Step($msg) { Write-Host "[translator] == $msg ==" -ForegroundColor Green }

# The MSYS2 base archive. Any recent one works: the pinned package list is installed on top
# of it, and `pacman -U` installs exact versions whatever the base had.
$msysBaseVersion = '20261120'
$msysBaseUrl = "https://repo.msys2.org/distrib/x86_64/msys2-base-x86_64-$msysBaseVersion.sfx.exe"

function Invoke-Msys([string]$script, [switch]$ClangOnPath) {
    $prefix = if ($ClangOnPath) { 'export PATH=/clang64/bin:$PATH; ' } else { '' }
    $bash = Join-Path $Msys2Root 'usr\bin\bash.exe'
    & $bash -lc "$prefix$script"
    if ($LASTEXITCODE -ne 0) { throw "msys script failed (exit $LASTEXITCODE): $script" }
}

# MSYS2's tools take a Windows path with forward slashes; this avoids the /c/... rewriting.
function ConvertTo-MsysPath([string]$path) { $path -replace '\\', '/' }

# ---------------------------------------------------------------- MSYS2

Step 'MSYS2'
$bashExe = Join-Path $Msys2Root 'usr\bin\bash.exe'
if ($Force -or -not (Test-Path $bashExe)) {
    $sfx = Join-Path $env:TEMP "msys2-base-$msysBaseVersion.sfx.exe"
    if (-not (Test-Path $sfx)) {
        Say "downloading $msysBaseUrl"
        $ProgressPreference = 'SilentlyContinue'
        Invoke-WebRequest -Uri $msysBaseUrl -OutFile $sfx -UseBasicParsing
    }
    $parent = Split-Path -Parent $Msys2Root
    Say "extracting to $Msys2Root"
    Start-Process -FilePath $sfx -ArgumentList '-y', "-o$parent\" -Wait -NoNewWindow | Out-Null
    if (-not (Test-Path $bashExe)) { throw "extraction did not produce $bashExe" }
}
Say "MSYS2 at $Msys2Root"
Invoke-Msys 'pacman -Syu --noconfirm > /dev/null 2>&1; true'

# The pinned list and the two scripts come from the Darwin submodule. They are copied to an
# ASCII path inside MSYS2 and their CRLF stripped: a carriage return in the package list
# breaks every URL it builds, and one in the patch stops `git apply`.
$stage = Join-Path $Msys2Root 'sn-setup'
New-Item -ItemType Directory -Path $stage -Force | Out-Null
$sources = @(
    (Join-Path $darwin 'runtime\win\x64\setup-msys2.sh'),
    (Join-Path $darwin 'runtime\win\x64\msys2-clang64.txt'),
    (Join-Path $darwin 'runtime\win\x64\scarletnx\build-scarletnx.sh'),
    (Join-Path $darwin 'runtime\win\x64\scarletnx\scarletnx.patch')
)
foreach ($src in $sources) {
    if (-not (Test-Path $src)) { throw "missing $src - run scripts\bootstrap-deps.ps1 first" }
    $name = Split-Path -Leaf $src
    $text = (Get-Content $src -Raw) -replace "`r`n", "`n"
    [IO.File]::WriteAllText((Join-Path $stage $name), $text)
}

if (-not $SkipPackages) {
    Step 'CLANG64 packages'
    Invoke-Msys "bash $(ConvertTo-MsysPath (Join-Path $stage 'setup-msys2.sh'))"
}
# git is not in the MSYS2 base archive any more, and the ScarletNX fetch needs it.
Invoke-Msys 'pacman -S --noconfirm --needed git > /dev/null 2>&1; true'

# ---------------------------------------------------------------- ScarletNX

Step 'ScarletNX recompiler'
$scarlet = Join-Path $WorkRoot 'ScarletNX'
$prefix = Join-Path $WorkRoot 'prefix'
New-Item -ItemType Directory -Path $WorkRoot -Force | Out-Null
Invoke-Msys "bash $(ConvertTo-MsysPath (Join-Path $stage 'build-scarletnx.sh')) $(ConvertTo-MsysPath $scarlet)" -ClangOnPath

Step 'install prefix'
Invoke-Msys "cmake --install $(ConvertTo-MsysPath $scarlet)/build/lib --prefix $(ConvertTo-MsysPath $prefix) > /dev/null" -ClangOnPath

# ---------------------------------------------------------------- snxtl

Step 'snxtl'
$toolsUnix = ConvertTo-MsysPath (Join-Path $repo 'tools\snxtl')
$buildUnix = ConvertTo-MsysPath (Join-Path $WorkRoot 'snxtl-build')
$scarletUnix = ConvertTo-MsysPath $scarlet
$prefixUnix = ConvertTo-MsysPath $prefix
# The installed headers of snx_recompiler.h are incomplete (cpu.h reaches into the source
# tree), so the source folder goes on the include path as well.
Invoke-Msys "cmake -S '$toolsUnix' -B '$buildUnix' -G Ninja -DCMAKE_C_COMPILER=clang -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH=$prefixUnix -DCMAKE_C_FLAGS=-I$scarletUnix/src && cmake --build '$buildUnix'" -ClangOnPath

$exe = Join-Path $WorkRoot 'snxtl-build\snxtl.exe'
Say "ready: $exe"
Say "run it with: `$env:PATH = '$(Join-Path $Msys2Root 'clang64\bin');' + `$env:PATH; & '$exe' <library.so> [cache-dir]"
