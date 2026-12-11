<#
.SYNOPSIS
    Builds the execution probe: a small guest with two globals, translated into an image,
    its memory image, and the generated ABI constants and symbol addresses the console app
    needs to call it.

.DESCRIPTION
    The images the console has loaded so far prove the loader accepts translated code, and
    the arithmetic probe proves it runs. This one answers the question both of those hid:
    where does translated code look for guest memory? The guest now stores to and loads
    from two globals, so the host has to place the guest's bytes somewhere and set cpu.mem
    before the answers can come out right.

    The guest is placed low (0x10000000) on purpose: the test is cheap there, and the same
    placement arithmetic (mem = arena - base) is what the real guest's four libraries need
    at 0x5a0000..., where a flat allocation covering every guest address would be a 96 TB
    reservation.

    tools\elf-image.py builds the image's bytes here, at build time, relocations and all,
    so the console only copies memory.

.PARAMETER Msys2Root
    Where MSYS2 (and its clang for aarch64) lives.

.PARAMETER WorkRoot
    Where snxtl and its caches live: the output of scripts\build-translator.ps1.

.PARAMETER OutDir
    Where the image and its generated headers go. Defaults to the repository's out\aot.

.PARAMETER Python
    The Python that runs tools\elf-image.py.

.PARAMETER ZlibSource
    Optional zlib source directory used by the Windows startup probe.
#>
[CmdletBinding()]
param(
    [string]$Msys2Root = (Join-Path $env:SystemDrive 'msys64'),
    [string]$WorkRoot  = (Join-Path $env:SystemDrive 'snx'),
    [string]$OutDir = '',
    [string]$Base = '0x10000000',
    [string]$Python = 'python',
    [string]$ZlibSource = ''
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
# The translator's own inputs live outside the repository: this checkout's folder has an
# accent in its name, and a console program's command line does not carry it intact.
if (-not $OutDir) { $OutDir = Join-Path $WorkRoot 'aot-probe' }
New-Item -ItemType Directory -Path $OutDir -Force | Out-Null

function Say($m) { Write-Host "[probe] $m" -ForegroundColor Cyan }
function Win2Msys([string]$p) { $p -replace '\\', '/' }

$bash = Join-Path $Msys2Root 'usr\bin\bash.exe'
if (-not (Test-Path $bash)) { throw "no MSYS2 at $Msys2Root - run scripts\build-translator.ps1 first" }
$scarlet = Join-Path $WorkRoot 'ScarletNX'
$snxtl = Join-Path $WorkRoot 'snxtl-build\snxtl.exe'
if (-not (Test-Path $snxtl)) { throw "no snxtl at $snxtl - run scripts\build-translator.ps1 first" }

function Invoke-Msys([string]$script) {
    & $bash -lc "export PATH=/clang64/bin:`$PATH; $script"
    if ($LASTEXITCODE -ne 0) { throw "msys failed (exit $LASTEXITCODE): $script" }
}

# ---------------------------------------------------------------- ABI constants

Say 'generating the CPU layout'
$abiC = Win2Msys (Join-Path $repo 'tools\abi_offsets.c')
$abiH = Win2Msys (Join-Path $repo 'xbox\app\phase0\snx_offsets.h')
$abiExe = Win2Msys (Join-Path $OutDir 'abi_offsets.exe')
Invoke-Msys "clang -O1 -I'$(Win2Msys $scarlet)/src' -o '$abiExe' '$abiC' && '$abiExe' > '$abiH'"
Say "wrote xbox\app\phase0\snx_offsets.h"

# ---------------------------------------------------------------- the guest

Say 'building the guest for aarch64'
$guestDir = Join-Path $OutDir 'guest'
New-Item -ItemType Directory -Path $guestDir -Force | Out-Null
# -fPIC like a real Android library: globals are reached through the GOT, so the test
# exercises the relocations as well as the load and store. 4 KiB pages so the image's
# segments sit as close together as they do on the device.
Invoke-Msys ("clang --target=aarch64-linux-gnu -fuse-ld=lld -nostdlib -shared -fPIC -O1 " +
             "-fno-stack-protector -Wl,-z,max-page-size=4096 " +
             "-o '$(Win2Msys (Join-Path $guestDir 'guest_probe.so'))' " +
             "'$(Win2Msys (Join-Path $repo 'tools\probe-guest\guest_probe.c'))'")
$guestSo = Join-Path $guestDir 'guest_probe.so'

# The layout, written once and used by both halves: the translator places the code at these
# addresses, and the image builder places the bytes.
$layout = Join-Path $OutDir 'layout-probe.txt'
Set-Content -Path $layout -Value ("$(Win2Msys $guestSo) $Base") -Encoding ascii

# The other half of the layout: the bytes the guest's address space holds, with the
# dynamic relocations applied for the base. The console only copies bytes; anything the
# build cannot resolve is written to the import list instead.
Say 'building the guest memory image'
if (-not (Get-Command $Python -ErrorAction SilentlyContinue)) {
    throw "no Python ($Python); tools\elf-image.py needs one"
}
$image = Join-Path $OutDir 'snx_probe.img'
$importsJson = Join-Path $OutDir 'snx_probe.imports.json'
$imageJson = (& $Python (Join-Path $repo 'tools\elf-image.py') $layout $image `
                        --imports-out $importsJson | Out-String) | ConvertFrom-Json
if ($LASTEXITCODE -ne 0 -or -not (Test-Path $image)) { throw "elf-image.py failed (exit $LASTEXITCODE)" }
Say ("image: {0:N1} KB, base {1}, span {2:N1} KB, {3} relocation(s), {4} import(s)" -f `
        ((Get-Item $image).Length / 1KB), $Base, ($imageJson.span / 1KB), `
        $imageJson.relocations, $imageJson.imports.patches)

# The symbols the app calls. Their addresses are what the translated image is indexed by.
$syms = @{}
foreach ($p in $imageJson.symbols.PSObject.Properties) { $syms[$p.Name] = [uint64]$p.Value.address }
Say ("symbols: " + (($syms.Keys | Sort-Object) -join ', '))

$hdr = Join-Path $repo 'xbox\app\phase0\aot_probe_pcs.h'
$lines = @(
    '/* Generated by scripts/build-aot-probe.ps1. Do not edit.',
    ' * The guest functions the console calls, at the addresses the image was translated for,',
    ' * and where its memory image sits. */',
    '#ifndef AOT_PROBE_PCS_H',
    '#define AOT_PROBE_PCS_H',
    '',
    ("#define SNX_PROBE_IMAGE_BASE 0x{0:x}ull" -f [uint64]$imageJson.base),
    ("#define SNX_PROBE_IMAGE_SPAN 0x{0:x}ull" -f [uint64]$imageJson.span),
    ''
)
foreach ($name in @('snx_probe_mul3', 'snx_probe_add', 'snx_probe_sum',
                    'snx_probe_put', 'snx_probe_get', 'snx_probe_seed_get')) {
    if (-not $syms.ContainsKey($name)) { throw "the guest does not export $name" }
    $lines += ("#define {0}_PC 0x{1:x}ull" -f $name.ToUpperInvariant(), $syms[$name])
}
foreach ($name in @('snx_probe_slot', 'snx_probe_seed')) {
    if (-not $syms.ContainsKey($name)) { throw "the guest does not define $name" }
    $lines += ("#define {0}_ADDR 0x{1:x}ull" -f $name.ToUpperInvariant(), $syms[$name])
}
$lines += ''
$lines += '#endif /* AOT_PROBE_PCS_H */'
Set-Content -Path $hdr -Value $lines -Encoding ascii
Say "wrote xbox\app\phase0\aot_probe_pcs.h"

# ---------------------------------------------------------------- the image

Say 'translating the guest'
$imageDll = Join-Path $OutDir 'snx_probe_image.dll'
$cache = Join-Path $OutDir 'cache-probe'
if (Test-Path $cache) { Remove-Item $cache -Recurse -Force }
New-Item -ItemType Directory -Path $cache -Force | Out-Null

$env:PATH = (Join-Path $Msys2Root 'clang64\bin') + ';' + $env:PATH
& $snxtl --layout $layout --cache $cache --out $imageDll 2>&1 | Out-String | Write-Host
if ($LASTEXITCODE -ne 0) { throw "snxtl failed (exit $LASTEXITCODE)" }
if (-not (Test-Path $imageDll)) { throw "no image at $imageDll" }
Say ("image: {0:N1} KB" -f ((Get-Item $imageDll).Length / 1KB))

# ---------------------------------------------------------------- the PC instrument

# aotprobe loads the image, places the guest image, and runs the same calls the console
# will. Optional: it needs the MSVC tools, and the console is the real gate.
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$probeExe = Join-Path $OutDir 'aotprobe.exe'
if (Test-Path $vswhere) {
    $vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if ($vs) {
        Say 'building aotprobe (desktop instrument)'
        $vcvars = Join-Path $vs 'VC\Auxiliary\Build\vcvars64.bat'
        $zlibArgs = ''
        if ($ZlibSource) {
            $zlibDir = New-Item -ItemType Directory -Force -Path (Join-Path $OutDir 'zlib')
            foreach ($file in @('zutil.c', 'zutil.h', 'zlib.h', 'zconf.h')) {
                Copy-Item -LiteralPath (Join-Path $ZlibSource $file) -Destination $zlibDir.FullName
            }
            $zlibArgs = '/DPVZ2_GUEST_ZLIB /DZ_SOLO /Izlib zlib\zutil.c'
        }
        $cmd = "@echo off`r`ncall `"$vcvars`" >nul`r`ncd /d `"%~dp0`"`r`ncl /nologo /O2 /W3 /Fe:aotprobe.exe $zlibArgs `"$(Join-Path $repo 'tools\aotprobe.c')`" /link /SUBSYSTEM:CONSOLE`r`n"
        $cmdPath = Join-Path $OutDir 'build-aotprobe.cmd'
        Set-Content -Path $cmdPath -Value $cmd -Encoding ASCII
        & cmd.exe /c "`"$cmdPath`""
        if ($LASTEXITCODE -ne 0) { Write-Warning "aotprobe did not build; the console run is unaffected" }
        else { Say "aotprobe: $probeExe" }
    }
}

Say "ready: build the package with -AotExecDll '$imageDll' -GuestImage '$image'"
if (Test-Path $probeExe) { Say "check first: $probeExe '$imageDll' '$image'" }
