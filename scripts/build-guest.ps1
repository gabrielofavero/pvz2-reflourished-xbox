<#
.SYNOPSIS
    Builds the real guest's two halves for the console: the translated image (tools/snxtl)
    and the memory image with its host-call stubs (tools/elf-image.py).

.DESCRIPTION
    The probe proved the mechanisms on a guest of two globals. This builds the guest itself:
    the four libraries at the addresses the runtime's loader gives them, every relocation the
    build can resolve already applied, and one numbered `svc #i; ret` stub for each host
    symbol the guest calls. What ships to the console is then:
      pvz2_native.dll   the translated code (this script's -OutDll)
      pvz2_guest.img    the guest's memory, relocations and stub addresses in place
    and two generated headers that say where everything is.

    The stub page's base and count are chosen here, from the image builder's own geometry,
    and passed to the translator: both must agree or a host call lands on nothing.

.PARAMETER Layout
    The guest layout (xbox\aot\layout-1.5.0.txt, or a copy whose paths point at the
    unpacked APK). Paths are read relative to the layout file.

.PARAMETER Msys2Root
    Where MSYS2 (and its clang for aarch64) lives.

.PARAMETER WorkRoot
    Where snxtl and its caches live: the output of scripts\build-translator.ps1.

.PARAMETER OutDir
    Where the image, the memory image and the manifest go. Defaults to <WorkRoot>\guest-build.

.PARAMETER Hints
    A folder of hints-<lib>.txt files from scripts\close-loop.ps1, when there are any.

.PARAMETER Hooks
    The mod's hook table (deps\reflourished-darwin\data\hooks-<ver>.json). When given, the
    hook sites are baked into the guest first (tools\build-hooks.py): the sites' prologues
    become slot dispatches, the trampolines go into a synthetic module, and the mod's
    A64HookFunction/A64HookFunctionV entries become host calls. Both halves are then built
    from the patched layout.

.PARAMETER Python
    The Python that runs tools\elf-image.py.
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string]$Layout,
    [string]$Msys2Root = (Join-Path $env:SystemDrive 'msys64'),
    [string]$WorkRoot  = (Join-Path $env:SystemDrive 'snx'),
    [string]$OutDir = '',
    [string]$Hints = '',
    [string]$Hooks = '',
    [string]$Python = 'python'
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
if (-not $OutDir) { $OutDir = Join-Path $WorkRoot 'guest-build' }
New-Item -ItemType Directory -Path $OutDir -Force | Out-Null
$OutDir = (Resolve-Path -LiteralPath $OutDir).Path
$Layout = (Resolve-Path $Layout).Path

function Say($m) { Write-Host "[guest] $m" -ForegroundColor Cyan }

$snxtl = Join-Path $WorkRoot 'snxtl-build\snxtl.exe'
if (-not (Test-Path $snxtl)) { throw "no snxtl at $snxtl - run scripts\build-translator.ps1 first" }
if (-not (Get-Command $Python -ErrorAction SilentlyContinue)) { throw "no Python ($Python)" }

# ---------------------------------------------------------------- the mod's hooks

$reservedStubs = @('3840=JavaVM.GetEnv', '4080=JNI.GetModule')
if ($Hooks) {
    $Hooks = (Resolve-Path $Hooks).Path
    Say 'baking the hook sites'
    $hookDir = Join-Path $OutDir 'hooks'
    & $Python (Join-Path $repo 'tools\build-hooks.py') $Layout $Hooks $hookDir
    if ($LASTEXITCODE -ne 0) { throw "build-hooks.py failed (exit $LASTEXITCODE)" }
    # Both halves read the layout the baker wrote: patched libraries plus hooks.so.
    $Layout = Join-Path $hookDir 'layout.txt'
    $reservedStubs += '4096=A64HookFunction', '4097=A64HookFunctionV'
    Copy-Item (Join-Path $hookDir 'hook_table.h') (Join-Path $repo 'xbox\app\phase0\hook_table.h') -Force
    Say 'wrote xbox\app\phase0\hook_table.h'
}

# ---------------------------------------------------------------- the memory image

Say 'building the memory image (relocations and host-call stubs)'
$img = Join-Path $OutDir 'pvz2_guest.img'
$report = Join-Path $OutDir 'image-report.json'
$stubs = Join-Path $OutDir 'stubs.json'
$symbols = Join-Path $OutDir 'symbols.json'
$nimbleLaunch = 'libPVZ2.so:Java_com_ea_nimble_bridge_NimbleCppApplicationLifeCycle_onApplicationLaunch'
$want = "__cxa_guard_acquire,__cxa_guard_release,libNimble.so:JNI_OnLoad,libPVZ2.so:JNI_OnLoad,A64HookFunction,A64HookFunctionV,$nimbleLaunch"
& $Python (Join-Path $repo 'tools\elf-image.py') $Layout $img `
        --stubs auto --stubs-out $stubs --symbols-out $symbols --want $want `
        --imports-out (Join-Path $OutDir 'imports.json') --reserve ($reservedStubs -join ',') > $report
if ($LASTEXITCODE -ne 0) { throw "elf-image.py failed (exit $LASTEXITCODE)" }

$geo = Get-Content $symbols -Raw | ConvertFrom-Json
$stubTable = Get-Content $stubs -Raw | ConvertFrom-Json
$constructorGroups = @('libc++_shared.so', 'libNimble.so', 'libPVZ2.so', 'libRFLib.so')
$constructors = @(
    foreach ($group in $constructorGroups) {
        $geo.constructors.$group
    }
)
$startup = Join-Path $OutDir 'startup-entries.txt'
$startupPcs = @($constructors) + @($geo.symbols.'libNimble.so:JNI_OnLoad'.address, $geo.symbols.'libPVZ2.so:JNI_OnLoad'.address)
$startupPcs += $geo.symbols.$nimbleLaunch.address
$startupPcs += @($geo.code_relocations)
$startupPcs | ForEach-Object { '{0:x}' -f [uint64]$_ } | Set-Content -Path $startup -Encoding ascii
Say ("image {0:N1} MB, base 0x{1:x}, span 0x{2:x}" -f ($geo.image_span / 1MB), $geo.image_base, $geo.image_span)
Say ("stubs {0}, base 0x{1:x}, host symbols {2}" -f $stubTable.count, $stubTable.base, ($stubTable.stubs.Count - 1))

# ---------------------------------------------------------------- the translated image

Say 'translating the code'
$dll = Join-Path $OutDir 'pvz2_native.dll'
$cache = Join-Path $OutDir 'cache'
if (Test-Path $cache) {
    $cacheDir = Get-Item -LiteralPath $cache
    if ($cacheDir.Parent.FullName -ne (Get-Item -LiteralPath $OutDir).FullName -or $cacheDir.LinkType) {
        throw "unexpected cache path: $cache"
    }
    Remove-Item -LiteralPath $cacheDir.FullName -Recurse -Force
}
$env:PATH = (Join-Path $Msys2Root 'clang64\bin') + ';' + $env:PATH
$snxtlArgs = @('--layout', $Layout, '--cache', $cache, '--out', $dll,
               '--stubs', ('0x{0:x}' -f [uint64]$stubTable.base), [string]$stubTable.count,
               '--startup-entries', $startup)
if ($Hints) { $snxtlArgs += @('--hints', $Hints) }
& $snxtl @snxtlArgs
if ($LASTEXITCODE -ne 0) { throw "snxtl failed (exit $LASTEXITCODE)" }
if (-not (Test-Path $dll)) { throw "no image at $dll" }
Say ("translated image {0:N1} MB" -f ((Get-Item $dll).Length / 1MB))

# ---------------------------------------------------------------- the generated headers

Say 'writing the headers'
$pcs = Join-Path $repo 'xbox\app\phase0\guest_pcs.h'
$lines = @(
    '/* Generated by scripts/build-guest.ps1. Do not edit.',
    ' * Where the code and memory of the real guest are, and its host-call stubs. */',
    '#ifndef GUEST_PCS_H',
    '#define GUEST_PCS_H',
    '',
    ("#define SNX_GUEST_IMAGE_BASE 0x{0:x}ull" -f [uint64]$geo.image_base),
    ("#define SNX_GUEST_IMAGE_SPAN 0x{0:x}ull" -f [uint64]$geo.image_span),
    ("#define SNX_GUEST_STUB_BASE 0x{0:x}ull" -f [uint64]$stubTable.base),
    ("#define SNX_GUEST_STUB_COUNT {0}" -f $stubTable.count),
    ''
)
foreach ($pair in @(@('SNX_GUEST_GUARD_ACQUIRE_PC', '__cxa_guard_acquire'),
                    @('SNX_GUEST_GUARD_RELEASE_PC', '__cxa_guard_release'),
                    @('SNX_GUEST_NIMBLE_ONLOAD_PC', 'libNimble.so:JNI_OnLoad'),
                    @('SNX_GUEST_JNI_ONLOAD_PC', 'libPVZ2.so:JNI_OnLoad'),
                    @('SNX_GUEST_NIMBLE_LAUNCH_PC', $nimbleLaunch),
                    @('SNX_GUEST_HOOK_API_PC', 'A64HookFunction'),
                    @('SNX_GUEST_HOOK_APIV_PC', 'A64HookFunctionV'))) {
    $addr = $geo.symbols.($pair[1]).address
    if (-not $addr) { throw "the image has no address for $($pair[1])" }
    $lines += ("#define {0} 0x{1:x}ull" -f $pair[0], [uint64]$addr)
}
$lines += ''
$lines += 'static const struct guest_module {'
$lines += '    const char *name;'
$lines += '    unsigned long long base, span;'
$lines += '} kGuestModules[] = {'
foreach ($group in $constructorGroups) {
    $module = $geo.libraries.$group
    $lines += ('    {{ "{0}", 0x{1:x}ull, 0x{2:x}ull }},' -f $group, [uint64]$module.base, [uint64]$module.span)
}
$lines += '};'
$lines += ''
$lines += 'static const unsigned long long kGuestConstructors[] = {'
$lines += '    0, /* sentinel for a layout with no constructors */'
foreach ($address in $constructors) { $lines += ('    0x{0:x}ull,' -f [uint64]$address) }
$lines += '};'
$lines += ('#define SNX_GUEST_CTORS_BEFORE_JNI {0}' -f ($constructors.Count - $geo.constructors.'libRFLib.so'.Count))
$lines += ''
$lines += '#endif /* GUEST_PCS_H */'
Set-Content -Path $pcs -Value $lines -Encoding ascii
Say "wrote xbox\app\phase0\guest_pcs.h"

$syms = Join-Path $repo 'xbox\app\phase0\guest_stub_symbols.h'
$table = @('/* Generated by scripts/build-guest.ps1. Do not edit.',
           ' * Stub number -> the host symbol the guest calls through it (NULL: unused). */',
           '#ifndef GUEST_STUB_SYMBOLS_H',
           '#define GUEST_STUB_SYMBOLS_H',
           '',
           'static const char *const kStubSymbols[] = {')
foreach ($name in $stubTable.stubs) {
    if ($null -eq $name) { $table += '    NULL,' } else { $table += ('    "{0}",' -f $name) }
}
$table += '};'
$table += ''
$table += '#endif /* GUEST_STUB_SYMBOLS_H */'
Set-Content -Path $syms -Value $table -Encoding ascii
Say "wrote xbox\app\phase0\guest_stub_symbols.h"

Say "ready: .\scripts\build-phase0.ps1 -Version X.Y.Z.0 -AotDll '$dll' -RealGuestImage '$img'"
Say "check first: D:\snx\aot-probe\aotprobe.exe guest '$dll' '$img'"
