param([Parameter(Mandatory)][string]$Path)

$fs = [IO.File]::OpenRead($Path)
$br = New-Object IO.BinaryReader($fs)
try {
    $fs.Position = 0x3C
    $lfanew = $br.ReadUInt32()
    $fs.Position = $lfanew
    $sig = $br.ReadUInt32()
    if ($sig -ne 0x4550) { throw "no PE signature at 0x$('{0:x}' -f $lfanew)" }
    $machine = $br.ReadUInt16(); $nsec = $br.ReadUInt16()
    $br.ReadUInt32() | Out-Null; $br.ReadUInt32() | Out-Null; $br.ReadUInt32() | Out-Null
    $optsize = $br.ReadUInt16(); $chars = $br.ReadUInt16()
    "machine=0x{0:x4} sections={1} optsize={2} characteristics=0x{3:x4}" -f $machine, $nsec, $optsize, $chars
    $optStart = $fs.Position
    $magic = $br.ReadUInt16()
    "optmagic=0x{0:x4}" -f $magic
    $fs.Position = $optStart + 16; $entry = $br.ReadUInt32(); "AddressOfEntryPoint=0x{0:x}" -f $entry
    $fs.Position = $optStart + 20; $baseCode = $br.ReadUInt32(); "BaseOfCode=0x{0:x}" -f $baseCode
    $fs.Position = $optStart + 24; $imageBase = $br.ReadUInt64(); "ImageBase=0x{0:x}" -f $imageBase
    $fs.Position = $optStart + 32; $sectAlign = $br.ReadUInt32(); $fileAlign = $br.ReadUInt32()
    "SectionAlignment=0x{0:x} FileAlignment=0x{1:x}" -f $sectAlign, $fileAlign
    $fs.Position = $optStart + 56; $sizeImage = $br.ReadUInt32(); $sizeHeaders = $br.ReadUInt32()
    "SizeOfImage=0x{0:x} ({0:N0} bytes) SizeOfHeaders=0x{1:x}" -f $sizeImage, $sizeHeaders
    $fs.Position = $optStart + 68; $subsystem = $br.ReadUInt16(); $dllchars = $br.ReadUInt16()
    "Subsystem={0} DllCharacteristics=0x{1:x4}" -f $subsystem, $dllchars
    $fs.Position = $optStart + 108; $ndirs = $br.ReadUInt32()
    "NumberOfRvaAndSizes=$ndirs"
    $names = 'Export','Import','Resource','Exception','Certificate','BaseReloc','Debug','Arch','GlobalPtr','TLS','LoadConfig','BoundImport','IAT','DelayImport','CLR','Reserved'
    "--- data directories ---"
    $fs.Position = $optStart + 112
    for ($i = 0; $i -lt [Math]::Min(16, $ndirs); $i++) {
        $rva = $br.ReadUInt32(); $size = $br.ReadUInt32()
        if ($rva -or $size) { "  {0,-12} rva=0x{1:x8} size=0x{2:x}" -f $names[$i], $rva, $size }
    }
    "--- sections ---"
    $fs.Position = $optStart + $optsize
    for ($i = 0; $i -lt $nsec; $i++) {
        $nameBytes = $br.ReadBytes(8); $name = ([Text.Encoding]::ASCII.GetString($nameBytes)).TrimEnd([char]0)
        $vsize = $br.ReadUInt32(); $vaddr = $br.ReadUInt32(); $rsize = $br.ReadUInt32(); $roff = $br.ReadUInt32()
        $br.ReadUInt16() | Out-Null; $br.ReadUInt16() | Out-Null; $schar = $br.ReadUInt32()
        $exec = if ($schar -band 0x20000000) { 'X' } else { '-' }
        $read = if ($schar -band 0x40000000) { 'R' } else { '-' }
        $write = if ($schar -band 0x80000000) { 'W' } else { '-' }
        $code = if ($schar -band 0x20) { 'code' } else { '' }
        "{0,-10} vaddr=0x{1:x8} vsize=0x{2:x8} raw=0x{3:x8}+0x{4:x} {5}{6}{7} {8} char=0x{9:x8}" -f $name, $vaddr, $vsize, $roff, $rsize, $read, $write, $exec, $code, $schar
    }
} finally {
    $br.Close(); $fs.Close()
}
