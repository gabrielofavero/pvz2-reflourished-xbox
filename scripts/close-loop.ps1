<#
.SYNOPSIS
    Turns a TL_X64_MISS_LOG run into per-library hint files for tools/snxtl — the coverage
    loop's memory.

.DESCRIPTION
    The console forbids code generation, so the ahead-of-time image has to contain every
    function the game will ever reach. Static exploration from the symbol tables does not
    find the ones only reached through a pointer. The desktop build does find them: its
    lazy JIT compiles each one the first time it runs, and with TL_X64_MISS_LOG set it
    records the pc before doing so.

    Those pcs are in the runtime's own address space. This script maps each one back to the
    library and the offset inside it, using the runtime log's per-segment lines
    (`x64: code of <lib>: 0x<start>, <n> KiB`) paired with the library's own ELF executable
    PT_LOAD headers, and writes one hint file per library for snxtl's third argument.

.PARAMETER RuntimeLog
    The host's log (pvz2.log), which carries the per-segment lines.

.PARAMETER MissLog
    The file TL_X64_MISS_LOG wrote (one hex pc per line).

.PARAMETER LibDir
    Folder holding the guest .so files, by the names the runtime log uses.

.PARAMETER OutDir
    Where hints-<library>.txt and a summary land.

.EXAMPLE
    .\scripts\close-loop.ps1 -RuntimeLog "$env:LOCALAPPDATA\PvZ2 Reflourished\pvz2.log" `
        -MissLog D:\snx\run\miss.log -LibDir D:\snx\game\apk\lib\arm64-v8a -OutDir D:\snx\run\hints
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$RuntimeLog,
    [Parameter(Mandatory)][string]$MissLog,
    [Parameter(Mandatory)][string]$LibDir,
    [Parameter(Mandatory)][string]$OutDir
)

$ErrorActionPreference = 'Stop'
New-Item -ItemType Directory -Path $OutDir -Force | Out-Null

# The ELF's executable PT_LOAD headers, in address order: the segments the runtime logged.
function Get-ExecSegments([string]$path) {
    $b = [IO.File]::ReadAllBytes($path)
    if ($b.Length -lt 64 -or $b[0] -ne 0x7f -or $b[1] -ne 0x45) { return @() }
    $phoff  = [BitConverter]::ToUInt64($b, 0x20)
    $phentsize = [BitConverter]::ToUInt16($b, 0x36)
    $phnum  = [BitConverter]::ToUInt16($b, 0x38)
    $out = @()
    for ($i = 0; $i -lt $phnum; $i++) {
        $o = [int]($phoff + $i * $phentsize)
        $type  = [BitConverter]::ToUInt32($b, $o)
        $flags = [BitConverter]::ToUInt32($b, $o + 4)
        if ($type -ne 1 -or ($flags -band 1) -eq 0) { continue }
        $out += [pscustomobject]@{
            Vaddr = [BitConverter]::ToUInt64($b, $o + 16) -band (-bnot 3)
            Filesz = [BitConverter]::ToUInt64($b, $o + 32)
            MemSz = [BitConverter]::ToUInt64($b, $o + 40)
        }
    }
    return @($out | Sort-Object Vaddr)
}

# `x64: code of libPVZ2.so: 0x5a00001bc000, 36095 KiB`
$logged = @()
foreach ($line in Get-Content $RuntimeLog) {
    $m = [regex]::Match($line, 'x64: code of (\S+): 0x([0-9a-fA-F]+), (\d+) KiB')
    if ($m.Success) {
        $logged += [pscustomobject]@{
            Lib    = $m.Groups[1].Value
            Start  = [Convert]::ToUInt64($m.Groups[2].Value, 16)
            Bytes  = [int]$m.Groups[3].Value * 1024
        }
    }
}
if (-not $logged) { throw "no 'x64: code of' lines in $RuntimeLog - was the x64 build run?" }

# One entry per library: its logged segments paired, in order, with its ELF executable ones.
# The runtime logs the writable segments of libRFLib as well (A64HookFunction builds its
# trampolines there); those have no ELF counterpart, so pairing is by size and order, and a
# segment whose sizes disagree is dropped rather than guessed at.
$libs = @{}
foreach ($g in $logged | Group-Object Lib) {
    $elfPath = Join-Path $LibDir $g.Name
    if (-not (Test-Path $elfPath)) { Write-Warning "no $elfPath for $($g.Name); its pcs are skipped"; continue }
    $exec = Get-ExecSegments $elfPath
    $segs = @($g.Group | Sort-Object Start)
    if ($segs.Count -gt $exec.Count) {
        Write-Verbose "$($g.Name): $($segs.Count) logged segments, $($exec.Count) executable ones; pairing by size"
    }
    $pairs = @()
    foreach ($s in $segs) {
        # the executable segment whose rounded file size matches the logged size
        $cand = $exec | Where-Object { [math]::Abs(([double]($_.Filesz -band (-bnot 3))) - $s.Bytes) -lt 4096 } | Select-Object -First 1
        if ($cand) { $pairs += [pscustomobject]@{ Start = $s.Start; Bytes = $s.Bytes; Vaddr = $cand.Vaddr } }
        else { Write-Verbose "$($g.Name): logged segment 0x$('{0:x}' -f $s.Start) ($([int]($s.Bytes/1KB)) KiB) has no matching executable PT_LOAD" }
    }
    if ($pairs) { $libs[$g.Name] = $pairs }
}

$mapped = @{}
foreach ($line in Get-Content $MissLog) {
    $hex = $line.Trim()
    if (-not $hex) { continue }
    $pc = [Convert]::ToUInt64($hex, 16)
    foreach ($name in $libs.Keys) {
        foreach ($p in $libs[$name]) {
            if ($pc -ge $p.Start -and $pc -lt ($p.Start + $p.Bytes)) {
                if (-not $mapped.ContainsKey($name)) { $mapped[$name] = New-Object System.Collections.Generic.HashSet[uint64] }
                [void]$mapped[$name].Add($p.Vaddr + ($pc - $p.Start))
                break
            }
        }
    }
}

$report = @()
foreach ($name in $mapped.Keys | Sort-Object) {
    $file = Join-Path $OutDir ("hints-" + $name + ".txt")
    ($mapped[$name] | Sort-Object | ForEach-Object { '{0:x}' -f $_ }) | Set-Content -Path $file -Encoding ascii
    $report += [pscustomobject]@{ Library = $name; Hints = $mapped[$name].Count; File = $file }
}
$report | Format-Table -AutoSize
$report | ConvertTo-Json | Set-Content -Path (Join-Path $OutDir 'summary.json') -Encoding utf8
$total = ($report | Measure-Object Hints -Sum).Sum
Write-Host "[close-loop] $total distinct pcs the JIT had to compile, in $($report.Count) library file(s)" -ForegroundColor Green
