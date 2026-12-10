#!/usr/bin/env python3
"""build-hooks -- bake the mod's runtime hooks into the ahead-of-time guest.

    build-hooks.py <layout> <hooks.json> <out-dir>

The Reflourished mod hooks the game's own functions through A64HookFunction: it asks for a
branch to be written over the first instruction of each function it replaces. The console
has no JIT and the translated image's code is not what the guest writes to, so the branch is
written here, at build time, and the runtime request only fills a slot.

For every site in the hooks table (converter/aot-hook-sites.py's output: the function's
address in libPVZ2.so), the site's first four instructions become

    adrp  x16, slots_page
    ldr   x16, [x16, #slot]
    cbnz  x16, site+16          ; hooked: jump to the replacement in the slot
    b     trampoline            ; not hooked: run the displaced code, then continue
  +16:
    br    x16

and the four displaced instructions go to a trampoline in a synthetic module appended to the
layout, followed by a branch to site+16. Anything position-dependent among them (adr, adrp,
literal loads) is rewritten to an absolute form, because the trampoline is somewhere else.
A site whose displaced instructions cannot be made position-independent is left alone and
listed, so nothing is silently half-hooked.

The mod's own implementations of A64HookFunction and A64HookFunctionV are patched at their
entries to `svc #4096; ret` and `svc #4097; ret`: the host answers them by writing the
replacement's address into the site's slot and handing back the trampoline's.

Outputs, into <out-dir>:
    libPVZ2.so, libRFLib.so   patched copies (same addresses, same sizes)
    hooks.so                  the trampoline module and its slots
    layout.txt                the layout with the copies and hooks.so in place
    hooks-report.json         what was baked, what was skipped, and where every piece is
    hook_table.h              the same, as constants for the host

SPDX-License-Identifier: MIT
"""
import json
import os
import struct
import sys

PAGE = 0x1000
HOOK_PAGE_ALIGN = 0x10000
SVC_HOOK = 4096       # A64HookFunction
SVC_HOOKV = 4097      # A64HookFunctionV
CODE_VADDR = 0x1000   # the synthetic module's code, after its headers
PREFIX_WORDS = 5      # adrp, ldr, cbnz, b(trampoline), br
DISPLACED = 5


def die(msg):
    sys.stderr.write("build-hooks: %s\n" % msg)
    raise SystemExit(2)


def align_up(v, a):
    return (v + a - 1) & ~(a - 1)


def sign_extend(value, bits):
    if value & (1 << (bits - 1)):
        return value - (1 << bits)
    return value


def enc_b(pc, target):
    delta = target - pc
    if delta % 4 or not -(1 << 27) <= delta < (1 << 27):
        die("b from 0x%x to 0x%x is out of range" % (pc, target))
    return 0x14000000 | ((delta >> 2) & 0x03FFFFFF)


def enc_adrp(pc, target, rd):
    page = target & ~0xFFF
    delta = page - (pc & ~0xFFF)
    if not -(1 << 32) <= delta < (1 << 32) or delta % 0x1000:
        die("adrp from 0x%x to 0x%x is out of range" % (pc, target))
    imm = delta >> 12
    return 0x90000000 | ((imm & 3) << 29) | (((imm >> 2) & 0x7FFFF) << 5) | rd


def enc_ldr_x_imm(pc, rn, rt, addr):
    imm = addr & 0xFFF
    if imm & 7:
        die("slot 0x%x is not 8-byte aligned" % addr)
    return 0xF9400000 | ((imm // 8) << 10) | (rn << 5) | rt


def enc_cbnz(pc, rt, target):
    delta = target - pc
    if delta % 4 or not -(1 << 20) * 4 <= delta < (1 << 20) * 4:
        die("cbnz from 0x%x to 0x%x is out of range" % (pc, target))
    return 0xB5000000 | (((delta >> 2) & 0x7FFFF) << 5) | rt


def enc_br(rn):
    return 0xD61F0000 | (rn << 5)


def enc_svc(imm):
    return 0xD4000001 | (imm << 5)


def enc_ret():
    return 0xD65F03C0


def enc_mov_abs(rd, value):
    """movz/movk x<rd>, #value: four words, no PC in them."""
    words = []
    for hw in range(4):
        part = (value >> (16 * hw)) & 0xFFFF
        op = 0xD2800000 if hw == 0 else 0xF2800000
        words.append(op | (hw << 21) | (part << 5) | rd)
    return words


def enc_mov_w_imm(rd, value):
    return 0x52800000 | ((value & 0xFFFF) << 5) | rd


def word_at(data, phdrs, vaddr):
    for p in phdrs:
        if p["flags"] & 1 and p["vaddr"] <= vaddr < p["vaddr"] + p["filesz"]:
            off = p["offset"] + (vaddr - p["vaddr"])
            return struct.unpack_from("<I", data, off)[0]
    return None


def file_offset(phdrs, vaddr):
    for p in phdrs:
        if p["type"] == 1 and p["vaddr"] <= vaddr < p["vaddr"] + p["filesz"]:
            return p["offset"] + (vaddr - p["vaddr"])
    return None


class Elf:
    def __init__(self, data, path):
        self.data = data
        self.path = path
        if len(data) < 64 or data[:4] != b"\x7fELF":
            die("%s is not an ELF file" % path)
        (self.phoff,) = struct.unpack_from("<Q", data, 0x20)
        phentsize, phnum = struct.unpack_from("<HH", data, 0x36)
        self.phdrs = []
        for i in range(phnum):
            p = struct.unpack_from("<IIQQQQQQ", data, self.phoff + i * phentsize)
            self.phdrs.append({"type": p[0], "flags": p[1], "offset": p[2], "vaddr": p[3],
                               "filesz": p[5], "memsz": p[6]})
        self.end = max(p["vaddr"] + p["memsz"] for p in self.phdrs if p["type"] == 1)


def enc_jump_abs(target):
    """ldr x17, [pc, #8]; br x17; .quad target -- an absolute jump, 4 words.

    The quad must be 8-byte aligned, so a caller emitting this at an odd word offset pads
    first (nop) -- which is why `odd_pad` exists."""
    return [0x58000051, 0xD61F0220, target & 0xFFFFFFFF, (target >> 32) & 0xFFFFFFFF]


def odd_pad(out):
    if len(out) % 2:
        out.append(0xD503201F)


def relocate_displaced(words, pc):
    """The displaced instructions at pc, made position-independent for a trampoline elsewhere.

    Anything that names an address through the program counter is rewritten to a form that
    names it absolutely: adr/adrp and literal loads, and the branch family (a jump becomes
    ldr/br to an address; a call sets x30 to the guest's next instruction first, which is
    what the callee returns to)."""
    out = []
    for i, w in enumerate(words):
        at = pc + 4 * i
        if (w & 0x9F000000) == 0x10000000:            # adr
            target = at + sign_extend(((w >> 29) & 3) | (((w >> 5) & 0x7FFFF) << 2), 21)
            out += enc_mov_abs(w & 31, target)
        elif (w & 0x9F000000) == 0x90000000:          # adrp
            imm = ((w >> 29) & 3) | (((w >> 5) & 0x7FFFF) << 2)
            target = (at & ~0xFFF) + (sign_extend(imm, 21) << 12)
            out += enc_mov_abs(w & 31, target & 0xFFFFFFFFFFFFFFFF)
        elif (w & 0x3B000000) == 0x18000000:          # ldr/ldrsw/prfm literal
            kind = (w >> 24) & 0x3F
            if kind not in (0x18, 0x19, 0x58, 0x59, 0x98, 0x99):
                return None, "literal opcode 0x%02x" % kind
            target = at + sign_extend((w >> 5) & 0x7FFFF, 19) * 4
            out += enc_mov_abs(17, target)
            rt = w & 31
            if kind in (0x18, 0x19):
                out.append(0xB9400000 | (17 << 5) | rt)     # ldr w<rt>, [x17]
            elif kind in (0x58, 0x59):
                out.append(0xF9400000 | (17 << 5) | rt)     # ldr x<rt>, [x17]
            else:
                out.append(0xB9800000 | (17 << 5) | rt)     # ldrsw x<rt>, [x17]
        elif (w & 0xFF000010) == 0x54000000:          # b.cond
            target = at + sign_extend((w >> 5) & 0x7FFFF, 19) * 4
            odd_pad(out)
            out.append(0x54000000 | (5 << 5) | ((w & 0xF) ^ 1))   # not taken -> past the jump
            out += enc_jump_abs(target)
        elif (w >> 26) == 0x05:                       # b
            target = at + sign_extend(w & 0x03FFFFFF, 26) * 4
            odd_pad(out)
            out += enc_jump_abs(target)
        elif (w >> 26) == 0x25:                       # bl
            target = at + sign_extend(w & 0x03FFFFFF, 26) * 4
            out += enc_mov_abs(30, pc + 4 * len(words))   # returns to where the block ends
            odd_pad(out)
            out += enc_jump_abs(target)
        elif (w & 0x7E000000) == 0x34000000:          # cbz/cbnz
            target = at + sign_extend((w >> 5) & 0x7FFFF, 19) * 4
            odd_pad(out)
            inv = (w ^ 0x01000000) & ~0x00FFFFE0
            out.append(inv | (5 << 5))
            out += enc_jump_abs(target)
        elif (w & 0x7E000000) == 0x36000000:          # tbz/tbnz
            target = at + sign_extend((w >> 5) & 0x7FFFF, 19) * 4
            odd_pad(out)
            inv = (w ^ 0x01000000) & ~0x00FFFFE0
            out.append(inv | (5 << 5))
            out += enc_jump_abs(target)
        else:
            out.append(w)
    return out, None


def build_synthetic_elf(code, slots_len, symbols):
    """One RX segment (the trampolines) and one RW segment of zeros (the slots)."""
    code_vaddr = CODE_VADDR
    slots_vaddr = align_up(code_vaddr + len(code), PAGE)
    strtab = bytearray(b"\0")
    syms = []
    for name, value in symbols:
        off = len(strtab)
        strtab += name.encode() + b"\0"
        syms.append((off, value))
    symtab = bytearray()
    # null symbol first
    symtab += struct.pack("<IBBHQQ", 0, 0, 0, 0, 0, 0)
    for off, value in syms:
        symtab += struct.pack("<IBBHQQ", off, (1 << 4) | 2, 0, 1, value, 0)
    shstr = bytearray(b"\0")
    sec_names = {}
    for nm in (".text", ".bss", ".symtab", ".strtab", ".shstrtab"):
        sec_names[nm] = len(shstr)
        shstr += nm.encode() + b"\0"

    symtab_off = align_up(code_vaddr + len(code), 8)
    strtab_off = symtab_off + len(symtab)
    shstr_off = strtab_off + len(strtab)
    shoff = align_up(shstr_off + len(shstr), 8)

    ehdr = struct.pack("<16sHHIQQQIHHHHHH",
                       b"\x7fELF" + bytes([2, 1, 1, 0]) + b"\0" * 8,
                       3, 183, 1, 0, 64, shoff, 0, 64, 56, 2, 64, 6, 5)
    phdrs = struct.pack("<IIQQQQQQ", 1, 5, code_vaddr, code_vaddr, code_vaddr,
                        len(code), len(code), PAGE)
    phdrs += struct.pack("<IIQQQQQQ", 1, 6, slots_vaddr, slots_vaddr, slots_vaddr,
                         0, slots_len, PAGE)

    def shdr(name, typ, flags, addr, off, size, link=0, info=0, addralign=1, entsize=0):
        return struct.pack("<IIQQQQIIQQ", name, typ, flags, addr, off, size,
                           link, info, addralign, entsize)

    shdrs = shdr(0, 0, 0, 0, 0, 0)
    shdrs += shdr(sec_names[".text"], 1, 0x6, code_vaddr, code_vaddr, len(code), addralign=4)
    shdrs += shdr(sec_names[".bss"], 8, 0x3, slots_vaddr, slots_vaddr, slots_len, addralign=8)
    shdrs += shdr(sec_names[".symtab"], 2, 0, 0, symtab_off, len(symtab),
                  link=4, info=1, addralign=8, entsize=24)
    shdrs += shdr(sec_names[".strtab"], 3, 0, 0, strtab_off, len(strtab))
    shdrs += shdr(sec_names[".shstrtab"], 3, 0, 0, shstr_off, len(shstr))

    out = bytearray(shoff + len(shdrs))
    out[0:64] = ehdr
    out[64:64 + len(phdrs)] = phdrs
    out[code_vaddr:code_vaddr + len(code)] = code
    out[symtab_off:symtab_off + len(symtab)] = symtab
    out[strtab_off:strtab_off + len(strtab)] = strtab
    out[shstr_off:shstr_off + len(shstr)] = shstr
    out[shoff:shoff + len(shdrs)] = shdrs
    return out, slots_vaddr


def main(argv):
    if len(argv) != 4:
        die("usage: build-hooks.py <layout> <hooks.json> <out-dir>")
    layout, hooks_path, out_dir = argv[1], argv[2], argv[3]
    os.makedirs(out_dir, exist_ok=True)

    folder = os.path.dirname(os.path.abspath(layout))
    entries = []
    with open(layout, "r", encoding="utf-8-sig") as f:
        for line in f:
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            path, _, base = line.rpartition(" ")
            path = path.strip() if path else line.rpartition("\t")[0].strip()
            if not path:
                die("bad layout line: %s" % line)
            base = int(base.strip(), 16)
            entries.append((path if os.path.isabs(path) else os.path.join(folder, path), base))

    libs = {}
    highest = 0
    for path, base in entries:
        with open(path, "rb") as f:
            elf = Elf(f.read(), path)
        libs[os.path.basename(path)] = {"path": path, "base": base, "elf": elf}
        highest = max(highest, base + elf.end)
    if "libPVZ2.so" not in libs or "libRFLib.so" not in libs:
        die("the layout must name libPVZ2.so and libRFLib.so")

    hooks_base = align_up(highest, HOOK_PAGE_ALIGN)

    with open(hooks_path, "r", encoding="utf-8-sig") as f:
        table = json.load(f)
    # The table records the function's address *in the library*; the image's addresses add
    # the base the library is laid out at.
    sites = sorted({int(h["site"]) for h in table["hooks"]})
    if not sites:
        die("the hooks table is empty")

    pvz2 = libs["libPVZ2.so"]
    pvz2_data = bytearray(pvz2["elf"].data)
    pvz2_base = pvz2["base"]

    # The synthetic module: trampolines first, then the self-test victim and replacement,
    # then the slots.
    code = bytearray()
    symbols = []          # (name, vaddr)
    baked = []            # {site, slot, tramp, len}
    skipped = []

    # The self-test and the API entries are functions in the synthetic module too.
    def emit_words(words):
        at = CODE_VADDR + len(code)
        for w in words:
            code.extend(struct.pack("<I", w))
        return at

    for index, site_vaddr in enumerate(sites):
        site = pvz2_base + site_vaddr
        words = [word_at(pvz2_data, pvz2["elf"].phdrs, site_vaddr + 4 * i)
                 for i in range(DISPLACED)]
        if any(w is None for w in words):
            skipped.append({"site": site, "reason": "not in the code"})
            continue
        displaced, why = relocate_displaced(words, site)
        if displaced is None:
            skipped.append({"site": site, "reason": why})
            continue
        tramp_vaddr = CODE_VADDR + len(code)
        tramp_abs = hooks_base + tramp_vaddr
        body = displaced + [enc_b(tramp_abs + 4 * len(displaced), site + PREFIX_WORDS * 4)]
        emit_words(body)
        while len(code) % 16:
            code.extend(struct.pack("<I", 0xD503201F))   # nop
        baked.append({"site": site, "tramp": tramp_abs, "len": len(body) * 4})
        symbols.append(("hook_tramp_%d" % len(baked), tramp_vaddr))

    # The self-test: a victim that answers 7, a replacement that answers 9. The victim is
    # five words so a real prefix fits over it, and its trampoline is built the same way.
    victim_vaddr = CODE_VADDR + len(code)
    victim_words = [enc_mov_w_imm(0, 7), enc_ret(), 0xD503201F, 0xD503201F, 0xD503201F]
    emit_words(victim_words)
    replacement_vaddr = CODE_VADDR + len(code)
    emit_words([enc_mov_w_imm(0, 9), enc_ret()])
    while len(code) % 16:
        code.extend(struct.pack("<I", 0xD503201F))
    symbols.append(("hook_selftest_victim", victim_vaddr))
    symbols.append(("hook_selftest_replacement", replacement_vaddr))

    victim_tramp_vaddr = CODE_VADDR + len(code)
    victim_site = hooks_base + victim_vaddr
    displaced, why = relocate_displaced(victim_words, victim_site)
    if displaced is None:
        die("the self-test victim cannot be made position-independent: %s" % why)
    body = displaced + [enc_b(hooks_base + victim_tramp_vaddr + 4 * len(displaced),
                              victim_site + PREFIX_WORDS * 4)]
    victim_tramp_len = len(body) * 4
    emit_words(body)
    while len(code) % 16:
        code.extend(struct.pack("<I", 0xD503201F))
    symbols.append(("hook_selftest_tramp", victim_tramp_vaddr))

    slots_len = (len(baked) + 1) * 8 + 8      # one more slot for the victim, then the miss counter
    elf_bytes, slots_vaddr = build_synthetic_elf(bytes(code), slots_len, symbols)
    slots_abs = hooks_base + slots_vaddr
    miss_abs = slots_abs + slots_len - 8

    # Patch the sites now that the slots have addresses, and record what the host needs.
    for i, rec in enumerate(baked):
        site = rec["site"]
        slot = slots_abs + 8 * i
        rec["slot"] = slot
        tramp = rec["tramp"]
        prefix = [
            enc_adrp(site, slot, 16),
            enc_ldr_x_imm(site + 4, 16, 16, slot),
            enc_cbnz(site + 8, 16, site + 16),
            enc_b(site + 12, tramp),
            enc_br(16),                       # the hooked path lands here
        ]
        off = file_offset(pvz2["elf"].phdrs, site_vaddr)
        if off is None:
            die("site 0x%x is not in libPVZ2's file" % site_vaddr)
        for j, w in enumerate(prefix):
            struct.pack_into("<I", pvz2_data, off + 4 * j, w)

    # The self-test's prefix
    victim_slot = slots_abs + 8 * len(baked)
    prefix = [
        enc_adrp(victim_site, victim_slot, 16),
        enc_ldr_x_imm(victim_site + 4, 16, 16, victim_slot),
        enc_cbnz(victim_site + 8, 16, victim_site + 16),
        enc_b(victim_site + 12, hooks_base + victim_tramp_vaddr),
        enc_br(16),
    ]
    # the victim lives in the synthetic module, whose bytes were already written
    voff = CODE_VADDR + (victim_vaddr - CODE_VADDR)
    for j, w in enumerate(prefix):
        struct.pack_into("<I", elf_bytes, voff + 4 * j, w)

    # The mod's hook API: svc stubs at both entries.
    rfl = libs["libRFLib.so"]
    rfl_data = bytearray(rfl["elf"].data)
    # find the two symbols' values from the dynsym
    def symbol_value(data, name):
        (shoff,) = struct.unpack_from("<Q", data, 0x28)
        shentsize, shnum = struct.unpack_from("<HH", data, 0x3A)
        for i in range(shnum):
            sh = struct.unpack_from("<IIQQQQIIQQ", data, shoff + i * shentsize)
            if sh[1] != 11:
                continue
            strtab = struct.unpack_from("<IIQQQQIIQQ", data, shoff + sh[6] * shentsize)
            for k in range(sh[5] // sh[9]):
                st = struct.unpack_from("<IBBHQQ", data, sh[4] + k * sh[9])
                end = data.index(b"\0", strtab[4] + st[0])
                if data[strtab[4] + st[0]:end].decode() == name:
                    return st[4]
        return None

    for name, imm in (("A64HookFunction", SVC_HOOK), ("A64HookFunctionV", SVC_HOOKV)):
        value = symbol_value(rfl_data, name)
        if value is None:
            die("libRFLib does not export %s" % name)
        off = file_offset(rfl["elf"].phdrs, value)
        if off is None:
            die("%s's entry is not in libRFLib's file" % name)
        struct.pack_into("<II", rfl_data, off, enc_svc(imm), enc_ret())

    # Write everything.
    out_pvz2 = os.path.join(out_dir, "libPVZ2.so")
    out_rfl = os.path.join(out_dir, "libRFLib.so")
    out_hooks = os.path.join(out_dir, "hooks.so")
    with open(out_pvz2, "wb") as f:
        f.write(pvz2_data)
    with open(out_rfl, "wb") as f:
        f.write(rfl_data)
    with open(out_hooks, "wb") as f:
        f.write(elf_bytes)

    lines = ["# Written by tools/build-hooks.py from %s" % os.path.basename(hooks_path)]
    for path, base in entries:
        name = os.path.basename(path)
        if name == "libPVZ2.so":
            path = out_pvz2
        elif name == "libRFLib.so":
            path = out_rfl
        lines.append("%s 0x%x" % (path.replace("\\", "/"), base))
    lines.append("%s 0x%x" % (out_hooks.replace("\\", "/"), hooks_base))
    out_layout = os.path.join(out_dir, "layout.txt")
    with open(out_layout, "w", encoding="ascii") as f:
        f.write("\n".join(lines) + "\n")

    report = {
        "base": hooks_base,
        "slots": slots_abs,
        "miss_counter": miss_abs,
        "api": {"A64HookFunction": SVC_HOOK, "A64HookFunctionV": SVC_HOOKV},
        "baked": baked,
        "skipped": skipped,
        "selftest": {"victim": victim_site, "replacement": hooks_base + replacement_vaddr,
                     "slot": victim_slot, "tramp": hooks_base + victim_tramp_vaddr},
    }
    with open(os.path.join(out_dir, "hooks-report.json"), "w", encoding="utf-8") as f:
        json.dump(report, f, indent=1)
        f.write("\n")

    hdr = ["/* Generated by tools/build-hooks.py. Do not edit. */",
           "#ifndef HOOK_TABLE_H",
           "#define HOOK_TABLE_H",
           "",
           "#define HOOK_SVC_A64HOOK %d" % SVC_HOOK,
           "#define HOOK_SVC_A64HOOKV %d" % SVC_HOOKV,
           "#define HOOK_SELFTEST_VICTIM_PC 0x%xull" % victim_site,
           "#define HOOK_SELFTEST_REPLACEMENT_PC 0x%xull" % (hooks_base + replacement_vaddr),
           "#define HOOK_SELFTEST_SLOT 0x%xull" % victim_slot,
           "#define HOOK_SELFTEST_TRAMP 0x%xull" % (hooks_base + victim_tramp_vaddr),
           "#define HOOK_SELFTEST_TRAMP_LEN %d" % victim_tramp_len,
           "#define HOOK_SITES_COUNT %d" % len(baked),
           "#define HOOK_MISS_COUNTER 0x%xull" % miss_abs,
           "",
           "static const unsigned long long kHookSites[HOOK_SITES_COUNT] = {"]
    hdr.append(",\n".join("    0x%xull" % r["site"] for r in baked))
    hdr.append("};")
    hdr.append("static const unsigned long long kHookSlots[HOOK_SITES_COUNT] = {")
    hdr.append(",\n".join("    0x%xull" % r["slot"] for r in baked))
    hdr.append("};")
    hdr.append("static const unsigned long long kHookTramps[HOOK_SITES_COUNT] = {")
    hdr.append(",\n".join("    0x%xull" % r["tramp"] for r in baked))
    hdr.append("};")
    hdr.append("static const unsigned short kHookLens[HOOK_SITES_COUNT] = {")
    hdr.append(",\n".join("    %d" % r["len"] for r in baked))
    hdr.append("};")
    hdr.append("")
    hdr.append("#endif /* HOOK_TABLE_H */")
    with open(os.path.join(out_dir, "hook_table.h"), "w", encoding="ascii") as f:
        f.write("\n".join(hdr) + "\n")

    print("build-hooks: %d site(s) baked, %d skipped; hooks at 0x%x, slots at 0x%x"
          % (len(baked), len(skipped), hooks_base, slots_abs))
    for s in skipped[:10]:
        print("  skipped 0x%x: %s" % (s["site"], s["reason"]))
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
