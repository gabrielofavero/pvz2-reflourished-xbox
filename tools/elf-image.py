#!/usr/bin/env python3
"""elf-image -- the guest's memory image, built at translation time.

    elf-image.py <layout> <out.img> [--stubs <count|auto>] [--stubs-out <file>]
                 [--symbols-out <file> --want name[,name...]] [--imports-out <file>]

The layout is snxtl's: one library per line, `<path> <base in hex>`, paths relative to the
layout file, in load order. Translated code holds guest addresses as absolute constants, so
an image is only valid for the layout it was built at. This tool builds the other half of
that layout: the bytes the guest's address space holds, ready to be placed in one flat
allocation and handed to the CPU as `mem` (cpu.h: "the host address of guest address 0"; a
translated access is mem + guest address).

What it does, in the order the runtime's loader does it:

  * every PT_LOAD segment of every library is copied to its own virtual address, file bytes
    first, .bss left zero (the buffer starts zeroed, and the memsz/filez difference is
    already inside the segment);
  * the dynamic relocations are applied -- R_AARCH64_RELATIVE, _GLOB_DAT, _JUMP_SLOT,
    _ABS64 and RELR. A symbol one library defines for another resolves through the layout's
    own symbol table, first definition wins in load order;
  * a symbol nothing in the layout defines is a host call. With --stubs, each distinct one
    gets a numbered guest stub (`svc #i; ret`, the same page snxtl translates) and every
    patch site points there; the manifest written by --stubs-out says which symbol is which
    number, so the host's svc handler knows what it is being asked for. The stub page sits
    above every library, at a 64 KiB boundary -- snxtl must be given the same base.

So the console copies bytes and installs handlers; everything the build could know is
already applied, and a relocation the tool cannot type is a build error instead of a fault
on the console.

Symbols: the addresses the app calls are written to a small JSON with --symbols-out, so the
build script can generate a header from them -- no second ELF reader in PowerShell.

The image is byte-for-byte what the guest would see: byte i of the file is guest address
image_base + i, so the host places that byte at host address mem + image_base + i, which is
why the app sets mem = arena - image_base.
"""
import json
import os
import struct
import sys

PT_LOAD = 1
SHT_RELA = 4
SHT_REL = 9
SHT_RELR = 19
SHT_DYNSYM = 11
SHT_INIT_ARRAY = 14
PT_DYNAMIC = 2
DT_INIT = 12
STT_OBJECT = 1
STT_FUNC = 2
STT_TLS = 6
EM_AARCH64 = 183
PAGE = 4096
STUB_ALIGN = 0x10000

R_AARCH64_NONE = 0
R_AARCH64_ABS64 = 257
R_AARCH64_GLOB_DAT = 1025
R_AARCH64_JUMP_SLOT = 1026
R_AARCH64_RELATIVE = 1027

RELOC_NAMES = {
    R_AARCH64_NONE: "NONE",
    R_AARCH64_ABS64: "ABS64",
    R_AARCH64_GLOB_DAT: "GLOB_DAT",
    R_AARCH64_JUMP_SLOT: "JUMP_SLOT",
    R_AARCH64_RELATIVE: "RELATIVE",
}


def die(msg):
    sys.stderr.write("elf-image: %s\n" % msg)
    raise SystemExit(2)


class Elf:
    def __init__(self, data, path):
        self.data = data
        self.path = path
        if len(data) < 64 or data[:4] != b"\x7fELF":
            die("%s is not an ELF file" % path)
        if data[4] != 2 or data[5] != 1:
            die("%s is not a 64-bit little-endian ELF" % path)
        (self.e_type, self.e_machine, self.e_version, self.e_entry, self.e_phoff,
         self.e_shoff, self.e_flags, self.e_ehsize, self.e_phentsize, self.e_phnum,
         self.e_shentsize, self.e_shnum, self.e_shstrndx) = struct.unpack_from(
            "<HHIQQQIHHHHHH", data, 16)
        if self.e_machine != EM_AARCH64:
            die("%s is not AArch64 (machine %d)" % (path, self.e_machine))
        self.phdrs = []
        for i in range(self.e_phnum):
            off = self.e_phoff + i * self.e_phentsize
            p = struct.unpack_from("<IIQQQQQQ", data, off)
            self.phdrs.append({
                "type": p[0], "flags": p[1], "offset": p[2], "vaddr": p[3],
                "filesz": p[5], "memsz": p[6], "align": p[7]})
        self.shdrs = []
        for i in range(self.e_shnum):
            off = self.e_shoff + i * self.e_shentsize
            s = struct.unpack_from("<IIQQQQIIQQ", data, off)
            self.shdrs.append({
                "name": s[0], "type": s[1], "addr": s[3], "offset": s[4],
                "size": s[5], "link": s[6], "info": s[7], "entsize": s[9]})


def dynsym(elf):
    """Every .dynsym entry, in symbol-number order, with its name resolved."""
    out = []
    for sh in elf.shdrs:
        if sh["type"] != SHT_DYNSYM or sh["entsize"] < 24:
            continue
        strtab = elf.shdrs[sh["link"]]
        for i in range(sh["size"] // sh["entsize"]):
            off = sh["offset"] + i * sh["entsize"]
            st_name, st_info, st_other, st_shndx, st_value, st_size = struct.unpack_from(
                "<IBBHQQ", elf.data, off)
            name = ""
            if st_name:
                end = elf.data.index(b"\0", strtab["offset"] + st_name)
                name = elf.data[strtab["offset"] + st_name:end].decode("utf-8", "replace")
            out.append({"name": name, "kind": st_info & 0xF, "defined": st_shndx != 0,
                        "value": st_value, "size": st_size})
        return out
    return out


def layout_entries(path):
    """The layout's (library path, base) pairs; paths relative to the layout file."""
    folder = os.path.dirname(os.path.abspath(path))
    libs = []
    try:
        with open(path, "r", encoding="utf-8-sig") as f:
            lines = f.readlines()
    except OSError as e:
        die("cannot read the layout %s: %s" % (path, e))
    for line in lines:
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        # the base is the last token and the path everything before it, so a checkout
        # whose folder has a space in it still works
        p, _, base_s = line.rpartition(" ")
        if not p:
            p, _, base_s = line.rpartition("\t")
        if not p:
            die("bad layout line: %s" % line)
        try:
            base = int(base_s.strip(), 16)
        except ValueError:
            die("bad base %r in the layout line: %s" % (base_s, line))
        if base & (PAGE - 1):
            die("base 0x%x of %s is not page-aligned" % (base, p))
        p = p.strip()
        libs.append((p if os.path.isabs(p) else os.path.join(folder, p), base))
    if not libs:
        die("the layout names no libraries")
    return libs


def build_image(libs):
    """One flat buffer holding every library at its own address, and the common base."""
    image_base = min(l["base"] for l in libs)
    for l in libs:
        span = 0
        segments = 0
        for ph in l["elf"].phdrs:
            if ph["type"] != PT_LOAD or ph["memsz"] == 0:
                continue
            span = max(span, ph["vaddr"] + ph["memsz"])
            segments += 1
        if not segments:
            die("%s has no loadable segments" % l["path"])
        l["span"] = (span + PAGE - 1) & ~(PAGE - 1)
        l["image_offset"] = l["base"] - image_base
        l["segments"] = segments
        l["symbols"] = dynsym(l["elf"])

    span = max(l["image_offset"] + l["span"] for l in libs)
    image = bytearray(span)
    for l in libs:
        elf = l["elf"]
        for ph in elf.phdrs:
            if ph["type"] != PT_LOAD or ph["memsz"] == 0:
                continue
            if ph["offset"] + ph["filesz"] > len(elf.data):
                die("%s: segment at 0x%x runs past the file" % (l["path"], ph["vaddr"]))
            at = l["image_offset"] + ph["vaddr"]
            image[at:at + ph["filesz"]] = elf.data[ph["offset"]:ph["offset"] + ph["filesz"]]
    return image, image_base


def patch(image, offset, value, what):
    if offset & 7 or offset + 8 > len(image):
        die("%s: relocation write at 0x%x is outside the image or misaligned" % (what, offset))
    struct.pack_into("<Q", image, offset, value & 0xFFFFFFFFFFFFFFFF)


def constructors(lib, image):
    elf = lib["elf"]
    for ph in elf.phdrs:
        if ph["type"] != PT_DYNAMIC:
            continue
        for offset in range(ph["offset"], ph["offset"] + ph["filesz"], 16):
            tag, value = struct.unpack_from("<qQ", elf.data, offset)
            if tag == 0:
                break
            if tag == DT_INIT and value:
                yield lib["base"] + value
    for sh in elf.shdrs:
        if sh["type"] != SHT_INIT_ARRAY:
            continue
        at = lib["image_offset"] + sh["addr"]
        if sh["size"] % 8 or at + sh["size"] > lib["image_offset"] + lib["span"]:
            die("%s: invalid constructor array" % lib["path"])
        for offset in range(at, at + sh["size"], 8):
            value, = struct.unpack_from("<Q", image, offset)
            if value not in (0, (1 << 64) - 1):
                yield value


def stub_page(base, count):
    """`svc #i; ret` for i in 0..count-1: the same bytes snxtl translates, and what the
    guest's own memory holds at those addresses in the runtime."""
    out = bytearray(count * 8)
    for i in range(count):
        struct.pack_into("<II", out, i * 8, 0xD4000001 | (i << 5), 0xD65F03C0)
    return out


def apply_relocations(lib, image, defined, imports, relocated):
    """Applies one library's relocations at its place in the image.

    `defined` is the layout's symbol table (name -> guest address); a name missing from it
    is an import, and its patch site goes to `imports` for the host to fill."""
    elf = lib["elf"]
    base = lib["base"]
    shift = lib["image_offset"]
    counts = {}

    def field_addend(at):
        return struct.unpack_from("<q", image, at)[0]

    def write(at, address):
        patch(image, at, address, elf.path)
        if relocated is not None:
            relocated.add(address & ((1 << 64) - 1))

    def one(sh, entry):
        r_offset, r_info = struct.unpack_from("<QQ", elf.data, entry)
        r_type = r_info & 0xFFFFFFFF
        r_sym = r_info >> 32
        at = shift + r_offset
        if r_offset >= lib["span"]:
            return  # not part of the mapped image (debug or non-alloc sections)
        if sh["type"] == SHT_RELA:
            addend = struct.unpack_from("<q", elf.data, entry + 16)[0]
        else:
            # REL keeps the addend in the field itself (the relative forms only).
            addend = field_addend(at)
        counts[r_type] = counts.get(r_type, 0) + 1
        if r_type == R_AARCH64_NONE:
            return
        if r_type == R_AARCH64_RELATIVE:
            write(at, base + addend)
            return
        if r_type in (R_AARCH64_GLOB_DAT, R_AARCH64_JUMP_SLOT, R_AARCH64_ABS64):
            name = ""
            if r_sym:
                sym = lib["symbols"][r_sym] if r_sym < len(lib["symbols"]) else None
                if sym is None:
                    die("%s: relocation %s names symbol %d, which .dynsym does not hold"
                        % (elf.path, RELOC_NAMES.get(r_type, str(r_type)), r_sym))
                name = sym["name"]
            if not name:
                # symbol 0: the symbol's value is 0, so the addend is the answer
                write(at, addend)
            elif name in defined:
                write(at, defined[name] + addend)
            else:
                imports.append({"address": base + r_offset, "symbol": name,
                                "type": RELOC_NAMES[r_type]})
                patch(image, at, 0, elf.path)
            return
        die("%s: relocation type %d (%s) at 0x%x is not one this tool can resolve"
            % (elf.path, r_type, RELOC_NAMES.get(r_type, "?"), r_offset))

    for sh in elf.shdrs:
        if sh["type"] not in (SHT_RELA, SHT_REL) or not sh["entsize"]:
            continue
        for i in range(sh["size"] // sh["entsize"]):
            one(sh, sh["offset"] + i * sh["entsize"])

    # RELR (SHT_RELR): packed relative relocations, the implicit addend in the field.
    for sh in elf.shdrs:
        if sh["type"] != SHT_RELR:
            continue
        counts[R_AARCH64_RELATIVE] = counts.get(R_AARCH64_RELATIVE, 0)

        def relative(at):
            write(at, base + field_addend(at))
            counts[R_AARCH64_RELATIVE] += 1

        offset = 0
        pos, end = sh["offset"], sh["offset"] + sh["size"]
        while pos < end:
            entry = struct.unpack_from("<Q", elf.data, pos)[0]
            pos += 8
            if not (entry & 1):
                offset = entry
                relative(shift + offset)
                offset += 8
            else:
                for bit in range(63):
                    if entry & (2 << bit):
                        relative(shift + offset + bit * 8)
                offset += 63 * 8
    return counts


def main(argv):
    if len(argv) < 3:
        die("usage: elf-image.py <layout> <out.img> [--stubs <count|auto>] [--stubs-out <file>]\n"
            "                        [--symbols-out <file> --want a,b,...] [--imports-out <file>]")
    layout, out = argv[1], argv[2]
    imports_out = None
    stubs_out = None
    symbols_out = None
    want = []
    stub_arg = None
    reserved = {}   # stub number -> host symbol the build intercepts even though it is defined
    rest = argv[3:]
    while rest:
        if rest[0] == "--imports-out" and len(rest) > 1:
            imports_out = rest[1]
            rest = rest[2:]
        elif rest[0] == "--stubs-out" and len(rest) > 1:
            stubs_out = rest[1]
            rest = rest[2:]
        elif rest[0] == "--symbols-out" and len(rest) > 1:
            symbols_out = rest[1]
            rest = rest[2:]
        elif rest[0] == "--want" and len(rest) > 1:
            want += [n for n in rest[1].split(",") if n]
            rest = rest[2:]
        elif rest[0] == "--stubs" and len(rest) > 1:
            stub_arg = rest[1]
            rest = rest[2:]
        elif rest[0] == "--reserve" and len(rest) > 1:
            for item in rest[1].split(","):
                if not item:
                    continue
                index, _, name = item.partition("=")
                if not name:
                    die("--reserve wants index=name, not %r" % item)
                reserved[int(index, 0)] = name
            rest = rest[2:]
        else:
            die("unknown argument: %s" % rest[0])

    libs = []
    for path, base in layout_entries(layout):
        try:
            with open(path, "rb") as f:
                libs.append({"path": path, "base": base, "elf": Elf(f.read(), path)})
        except OSError as e:
            die("cannot read %s: %s" % (path, e))

    image, image_base = build_image(libs)
    highest = max(l["base"] + l["span"] for l in libs)
    stub_base = (highest + STUB_ALIGN - 1) & ~(STUB_ALIGN - 1)

    # The layout's symbol table: what a relocation from any library can resolve against,
    # in load order, first definition wins -- the same rule the loader applies. TLS symbols
    # are excluded: their value is an offset in the thread block, not an address.
    defined = {}
    report_symbols = {}
    library_symbols = {}
    for l in libs:
        name = os.path.basename(l["path"])
        for sym in l["symbols"]:
            if not sym["defined"] or not sym["name"] or sym["kind"] == STT_TLS:
                continue
            address = l["base"] + sym["value"]
            entry = {
                "kind": ("func" if sym["kind"] == STT_FUNC
                         else "object" if sym["kind"] == STT_OBJECT else "other"),
                "size": sym["size"], "address": address}
            library_symbols.setdefault(f'{name}:{sym["name"]}', entry)
            defined.setdefault(sym["name"], address)
            report_symbols.setdefault(sym["name"], entry)

    imports = []
    counts = {}
    relocated = set() if symbols_out else None
    for l in libs:
        for r_type, n in apply_relocations(l, image, defined, imports, relocated).items():
            counts[r_type] = counts.get(r_type, 0) + n

    # Host calls: one numbered stub each, in name order so a rebuild of the same guests
    # produces the same numbering. Stub 0 is never handed out (the runtime's convention).
    # --reserve pins numbers the build intercepts by patching a definition's entry, which no
    # relocation points at (the mod's own A64HookFunction, for one).
    names = sorted({i["symbol"] for i in imports})
    stub_count = 0
    if (stub_arg is not None and stub_arg != "0") or reserved:
        if stub_arg is None or stub_arg == "auto":
            base_count = 1 << max(8, len(names).bit_length())
        else:
            try:
                base_count = int(stub_arg, 0)
            except ValueError:
                die("--stubs %r is not a number or 'auto'" % stub_arg)
            if base_count <= len(names):
                die("%d stub(s) cannot cover %d host symbol(s)" % (base_count, len(names)))
        stub_count = max([base_count] + [i + 1 for i in reserved])
        if stub_count > 65536:
            die("stub %d is past what svc #imm can name" % (stub_count - 1))
        if any(i <= len(names) for i in reserved):
            die("a reserved stub overlaps the automatically numbered imports")
        stubs = {name: stub_base + (i + 1) * 8 for i, name in enumerate(names)}
        for imp in imports:
            patch(image, imp["address"] - image_base, stubs[imp["symbol"]], "stub")
            imp["stub"] = stubs[imp["symbol"]]
        # The page itself: the guest's memory holds the same `svc; ret` bytes the runtime's
        # stub page does, and the host's arena covers them.
        if stub_base - image_base + stub_count * 8 > len(image):
            image.extend(b"\0" * (stub_base - image_base + stub_count * 8 - len(image)))
        image[stub_base - image_base:stub_base - image_base + stub_count * 8] = \
            stub_page(stub_base, stub_count)

    with open(out, "wb") as f:
        f.write(image)
    if imports_out:
        with open(imports_out, "w", encoding="utf-8") as f:
            json.dump({"base": image_base, "imports": imports}, f, indent=2)
            f.write("\n")
    if stubs_out:
        # position = stub number; the first is unused, as in the runtime's stub page
        table = [None] * stub_count
        for i, name in enumerate(names):
            table[i + 1] = name
        for i, name in reserved.items():
            table[i] = name
        with open(stubs_out, "w", encoding="utf-8") as f:
            json.dump({"base": stub_base, "count": stub_count, "stubs": table}, f, indent=2)
            f.write("\n")
    if symbols_out:
        available = {**report_symbols, **library_symbols}
        missing = [n for n in want if n not in available]
        if missing:
            die("the layout defines no %s" % ", ".join(missing))
        # Function pointers in relocated data can target local routines
        # absent from the dynamic symbols and unwind tables.
        code_ranges = [(l["base"] + ph["vaddr"], l["base"] + ph["vaddr"] + ph["filesz"])
                       for l in libs for ph in l["elf"].phdrs
                       if ph["type"] == PT_LOAD and ph["flags"] & 1 and ph["filesz"]]
        code_relocations = sorted(address for address in relocated if address % 4 == 0 and
                                  any(lo <= address < hi for lo, hi in code_ranges))
        with open(symbols_out, "w", encoding="utf-8") as f:
            json.dump({"image_base": image_base, "image_span": len(image),
                       "stub_base": stub_base if stub_count else 0,
                       "stub_count": stub_count,
                       "code_relocations": code_relocations,
                       "symbols": {n: available[n] for n in want},
                       "libraries": {os.path.basename(l["path"]): {"base": l["base"], "span": l["span"]}
                                     for l in libs},
                       "constructors": {os.path.basename(l["path"]): list(constructors(l, image))
                                        for l in libs}}, f, indent=2)
            f.write("\n")

    distinct = sorted({i["symbol"] for i in imports})
    report = {
        "base": image_base,
        "span": len(image),
        "libraries": [{"path": l["path"], "base": l["base"], "span": l["span"],
                       "segments": l["segments"]} for l in libs],
        "relocations": sum(counts.values()),
        "by_type": {RELOC_NAMES.get(k, "type_%d" % k): v
                    for k, v in sorted(counts.items()) if v and k != R_AARCH64_NONE},
        "imports": {"patches": len(imports), "symbols": len(distinct),
                    "names": distinct},
        "stub_base": stub_base if stub_count else 0,
        "stub_count": stub_count,
        "symbols": report_symbols,
    }
    json.dump(report, sys.stdout, indent=2)
    sys.stdout.write("\n")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
