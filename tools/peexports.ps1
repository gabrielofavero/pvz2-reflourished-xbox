param([Parameter(Mandatory)][string]$Path)

# Reads a PE's export directory and prints its names, the way a loader would see them.
$fs = [IO.File]::OpenRead($Path)
$br = New-Object IO.BinaryReader($fs)
try {
    $fs.Position = 0x3C; $lfanew = $br.ReadUInt32()
    $fs.Position = $lfanew + 24; $optsize = $br.ReadUInt16()
    $opt = $lfanew + 24
    $fs.Position = $opt + 32; $sectAlign = $br.ReadUInt32()
    $fs.Position = $opt + 56; $sizeImage = $br.ReadUInt32()
    $fs.Position = $opt + 100; $nsec = [BitConverter]::ToUInt16((Get-Content $Path -AsByteStream -TotalCount 8)[0..1], 0) # placeholder
    $fs.Position = $lfanew + 6; $nsec = $br.ReadUInt16()
    $fs.Position = $opt + 112; $expRva = $br.ReadUInt32(); $expSize = $br.ReadUInt32()
    if (-not $expRva) { "no export directory"; return }

    # section table, to turn RVAs into file offsets
    $fs.Position = $opt + $optsize
    $sections = @()
    for ($i = 0; $i -lt $nsec; $i++) {
        $name = ([Text.Encoding]::ASCII.GetString($br.ReadBytes(8))).TrimEnd([char]0)
        $vsize = $br.ReadUInt32(); $vaddr = $br.ReadUInt32(); $rsize = $br.ReadUInt32(); $roff = $br.ReadUInt32()
        $br.ReadUInt32() | Out-Null; $br.ReadUInt32() | Out-Null; $br.ReadUInt16() | Out-Null; $br.ReadUInt16() | Out-Null
        $schar = $br.ReadUInt32()
        $sections += [pscustomobject]@{ Name = $name; Vaddr = $vaddr; Vsize = $vsize; Roff = $roff; Rsize = $rsize }
    }
    function Rva2Off([uint32]$rva) {
        foreach ($s in $sections) {
            $span = if ($s.Vsize) { $s.Vsize } else { $s.Rsize }
            if ($rva -ge $s.Vaddr -and $rva -lt ($s.Vaddr + $span)) { return [uint32]($s.Roff + ($rva - $s.Vaddr)) }
        }
        return [uint32]$rva
    }
    function ReadStr([uint32]$rva) {
        $o = Rva2Off $rva; $fs.Position = $o
        $bytes = @()
        while ($true) { $c = $br.ReadByte(); if ($c -eq 0) { break }; $bytes += $c }
        return [Text.Encoding]::ASCII.GetString([byte[]]$bytes)
    }

    $o = Rva2Off $expRva
    $fs.Position = $o + 12
    $nameRva = $br.ReadUInt32(); $ordBase = $br.ReadUInt32(); $nFuncs = $br.ReadUInt32(); $nNames = $br.ReadUInt32()
    $addrFuncs = $br.ReadUInt32(); $addrNames = $br.ReadUInt32(); $addrOrds = $br.ReadUInt32()
    "export dir rva=0x{0:x} size=0x{1:x}" -f $expRva, $expSize
    "  dll name: {0}" -f (ReadStr $nameRva)
    "  ordinal base {0}, {1} functions, {2} names" -f $ordBase, $nFuncs, $nNames
    $fo = Rva2Off $addrFuncs; $no = Rva2Off $addrNames; $oo = Rva2Off $addrOrds
    for ($i = 0; $i -lt $nNames; $i++) {
        $fs.Position = $no + 4 * $i; $nm = $br.ReadUInt32()
        $fs.Position = $oo + 2 * $i; $ord = $br.ReadUInt16()
        $fs.Position = $fo + 4 * $ord; $frva = $br.ReadUInt32()
        "  [{0}] {1}  rva=0x{2:x}" -f ($ord + $ordBase), (ReadStr $nm), $frva
    }
} finally { $br.Close(); $fs.Close() }
