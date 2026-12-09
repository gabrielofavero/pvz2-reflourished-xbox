<#
.SYNOPSIS
    Builds the desktop (Windows x64) host of the runtime and stages everything it needs to
    run the game on this PC — the machine the coverage loop runs on.

.DESCRIPTION
    The console cannot compile code, so the ahead-of-time image must contain every function
    the game reaches, including the ones only reachable through a pointer. The way to find
    them is to run the game on the same translation on a PC: its lazy JIT compiles each one
    on first use, and with TL_X64_MISS_LOG set the runtime records them. Those pcs become
    hints for the next translation (scripts\close-loop.ps1).

    This script produces that PC program and its runtime files. It is the same recompiler,
    commit and patch as the translator build, so what runs here is what the console will run.

    Requires scripts\build-translator.ps1 to have run (it provides MSYS2, the pinned CLANG64
    packages and the ScarletNX library).

.PARAMETER Msys2Root
    Where MSYS2 lives. Its clang64 tree supplies the LLVM and C++ DLLs the program imports.

.PARAMETER WorkRoot
    Working folder. Must be ASCII and free of spaces: the runtime's build scripts do not
    quote their paths, and a checkout under "Area de Trabalho" breaks the compiler command
    lines.

.PARAMETER Tag
    The runtime release tag to build. Translated code is only valid for the version it was
    made from, so this is pinned rather than "main".

.PARAMETER Apk
    The game's APK, copied beside the program as Game\pvz2.apk.

.EXAMPLE
    .\scripts\build-desktop-host.ps1 -Msys2Root D:\msys64 -WorkRoot D:\snx `
        -Apk 'D:\Games\PvZ2 Reflourished 1.5.0.apk'
#>
[CmdletBinding()]
param(
    [string]$Msys2Root = (Join-Path $env:SystemDrive 'msys64'),
    [string]$WorkRoot  = (Join-Path $env:SystemDrive 'snx'),
    [string]$Tag = 'v1.5.7',
    [string]$Apk = ''
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot

function Say($msg) { Write-Host "[host] $msg" -ForegroundColor Cyan }
function Step($msg) { Write-Host "[host] == $msg ==" -ForegroundColor Green }
function Win2Msys([string]$p) { $p -replace '\\', '/' }

$bash = Join-Path $Msys2Root 'usr\bin\bash.exe'
if (-not (Test-Path $bash)) { throw "no MSYS2 at $Msys2Root - run scripts\build-translator.ps1 first" }
$scarlet = Join-Path $WorkRoot 'ScarletNX'
if (-not (Test-Path (Join-Path $scarlet 'build\lib\recompiler-library\libscarletnx-recompiler.a'))) {
    throw "no ScarletNX library in $scarlet - run scripts\build-translator.ps1 first"
}
if ($WorkRoot -match '\s') { throw "WorkRoot must not contain spaces: $WorkRoot" }

function Invoke-Msys([string]$script, [switch]$ClangOnPath) {
    $prefix = if ($ClangOnPath) { 'export PATH=/clang64/bin:$PATH; ' } else { '' }
    & $bash -lc "$prefix$script"
    if ($LASTEXITCODE -ne 0) { throw "msys script failed (exit $LASTEXITCODE): $script" }
}

# ---------------------------------------------------------------- source

Step 'runtime source'
$darwin = Join-Path $WorkRoot 'darwin'
if (-not (Test-Path (Join-Path $darwin 'runtime\win\x64\build-x64.sh'))) {
    # core.autocrlf=false: the tree's shell scripts and patches are applied as committed, and
    # a carriage return in a patch stops `git apply`.
    Invoke-Msys "git -c core.autocrlf=false clone -q --depth 1 --branch $Tag https://github.com/oenderg/Reflourished-Darwin '$(Win2Msys $darwin)'"
}
Say "source at $darwin ($Tag)"

Step 'zlib'
$zdeps = Join-Path $WorkRoot 'zdeps'
$zdepsUnix = Win2Msys $zdeps
Invoke-Msys "mkdir -p '$zdepsUnix'; bash '$(Win2Msys (Join-Path $darwin 'runtime\win\fetch-zlib.sh'))' '$zdepsUnix' > /dev/null"

# ---------------------------------------------------------------- build

Step 'build (game-portable: no updater)'
$scarletUnix = Win2Msys $scarlet
$out = Join-Path $WorkRoot 'rfl-x64'
$runtime = Win2Msys (Join-Path $darwin 'runtime')
Invoke-Msys "bash '$runtime/win/x64/build-x64.sh' '$runtime' '$scarletUnix' '$zdepsUnix' '$(Win2Msys $out)' game-portable" -ClangOnPath

$folder = "$out-portable"
$exe = Join-Path $folder 'PvZ2 Reflourished x64.exe'
if (-not (Test-Path $exe)) { throw "the build did not produce $exe" }
Say "built $exe"

# ---------------------------------------------------------------- runtime files

# ANGLE comes from MSYS2 as a package, extracted rather than installed: installing it would
# move the pinned clang/LLVM the translation was made with.
Step 'ANGLE'
$angleDir = Join-Path $WorkRoot 'angle'
New-Item -ItemType Directory -Path $angleDir -Force | Out-Null
if (-not (Test-Path (Join-Path $angleDir 'libGLESv2.dll'))) {
    $pkg = 'mingw-w64-clang-x86_64-angleproject'
    Invoke-Msys "pacman -Sw --noconfirm $pkg > /dev/null 2>&1; f=$(ls /var/cache/pacman/pkg/$pkg-*.pkg.tar.zst | tail -1); tar -xf `"$f`" -C '$(Win2Msys $angleDir)' --strip-components=2 clang64/bin/libEGL.dll clang64/bin/libGLESv2.dll"
}

# The program's own non-system imports: LLVM and what it drags in, all from clang64.
$dlls = 'libLLVM-23.dll','libwinpthread-1.dll','libc++.dll','libffi-8.dll','zlib1.dll','libzstd.dll','libxml2-16.dll','libiconv-2.dll'
foreach ($d in $dlls) {
    $src = Join-Path $Msys2Root "clang64\bin\$d"
    if (Test-Path $src) { Copy-Item $src $folder -Force }
    else { Write-Warning "missing $src" }
}
Copy-Item (Join-Path $angleDir 'libEGL.dll'), (Join-Path $angleDir 'libGLESv2.dll') $folder -Force

Step 'game files'
$game = Join-Path $folder 'Game'
New-Item -ItemType Directory -Path $game -Force | Out-Null
if ($Apk) {
    if (-not (Test-Path $Apk)) { throw "no APK at $Apk" }
    Copy-Item $Apk (Join-Path $game 'pvz2.apk') -Force
    Say "APK staged"
} else {
    Write-Warning "no -Apk given: the host will have nothing to load"
}

Step 'done'
Say "run it with TL_X64_MISS_LOG set to record what the JIT had to compile:"
Say "  `$env:TL_X64_MISS_LOG = '$(Join-Path $WorkRoot 'run\miss.log')'; & '$exe'"
Say "then map the log back to hints: .\scripts\close-loop.ps1 -RuntimeLog <pvz2.log> -MissLog <miss.log> -LibDir <folder of .so> -OutDir <out>"
