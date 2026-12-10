# Phase 1 — the guest runs

Status: **proven end to end on the console — translated code loads and runs there, with no
runtime code generation. The guest's memory model is settled, the real guest runs on the
console, host calls and all, and the mod's 453 hooks are baked and proved (sections 6.1–6.3).**

## 1. What the console said (0.2.1.0)

```json
"guest":  {"loaded": 1, "via": "packaged", "init": 0, "entry": 268440116,
           "probe": 6985103, "probe_ok": 1, "build": "guest-stub/x64 abi1"},
"codegen": {"fromapp_alloc": 1, "fromapp_exec": 0, "fromapp_value": -2,
            "rwx_alloc": 0, "rwx_value": -3}
```

- **The AOT delivery path works.** `LoadPackagedLibrary("pvz2_guest.dll")` loaded an image
  shipped in the MSIX, the guest accepted the host API, read its own `.rodata`, called back
  through `resolve()`, and returned the value the host predicted. That is the whole mechanism
  Phase 1 needs, minus the translated code itself.
- **Runtime code generation is blocked.** `VirtualAllocFromApp` succeeds, but
  `VirtualProtectFromApp(PAGE_EXECUTE_READ)` fails, and a plain
  `VirtualAlloc(PAGE_EXECUTE_READWRITE)` returns nothing. So there is no JIT of any kind on
  this console: not the translator's, not a hook trampoline's. Everything executable must
  arrive as a mapped image.

## 2. What the translator did on the real game

Toolchain: MSYS2 CLANG64 at the versions the Windows build is pinned to (`clang 23.1.5`,
`llvm 23.1.5`), ScarletNX `f5c2fa84` + `scarletnx.patch`, built with `SNX_TOOLS_ONLY=ON`.
`scripts/build-translator.ps1` reproduces it.

`tools/snxtl` feeds a guest `.so` to the recompiler the way the Windows runtime does and
reports what came out:

| Library | Code | Hints | Functions | Fallbacks | Time | Module |
|---|---|---|---|---|---|---|
| `libNimble.so` | 4 KiB | 4 | 10 | 0 | 0.7 s | – |
| `libRFLib.so` | 3.9 MiB | 9 | 28 | 0 | 0.7 s | 0.10 MB |
| `libPVZ2.so` | 35.2 MiB | 6111 | **18 638** | **0** | **170 s** | **37.7 MB** |

The game itself translates completely: every instruction the exploration reached has an
emitter. Nothing in 35 MB of real AArch64 hit an unsupported instruction.

### The output is already a PE

The module the recompiler links and caches is a **PE32+ x64 image**, five sections, image
base `0x180000000` — not an opaque blob. That retires the plan's "write a PE emitter" step:
what the linker produces can be turned into a loadable DLL instead of being hand-assembled,
and the Windows loader applies the relocations.

### The problem the numbers also show

`libRFLib` explores to **28 functions out of a 3.9 MiB library**. Exploration follows calls
and branches from the entry points it is given; what it does not reach is compiled by the
**lazy JIT on first execution**. On this console that JIT cannot exist. So the AOT image is
only complete for code reachable statically from the hinted entry points, and the rest has to
be:

1. **discovered**, by running the game on the PC build with the miss hook instrumented (every
   pc the JIT had to compile is a function the image was missing), then
2. **baked in**, by adding those pcs as hints and translating again, until a full playthrough
   reports no misses.

That is a build-time loop, not a runtime feature, and it is the honest cost of Phase 1. The
same mechanism bakes the mod's 453 hook sites: a hooked site is code the mod rewrites, so it
becomes a dispatch stub in the image, exactly as `converter/aot-convert.py` does for the
Apple build.

## 3. The contract (unchanged, now exercised)

`xbox/guest/pvz2_guest.h` is the only thing the host and the guest agree on.

| Direction | Symbol | Meaning |
|---|---|---|
| host → guest | `pvz2_guest_init(api, info)` | hand over host services, receive the image descriptor |
| host → guest | `pvz2_guest_probe(seed)` | self-check; the host knows the expected value |
| guest → host | `api.resolve(name)` | address of a host symbol the guest imports |
| guest → host | `api.svc(number, args)` | the stub-page dispatcher (same design as the Windows build) |
| guest → host | `api.export_raw(name, fn, sig)` | a guest-callable trampoline for a host function |

## 4. The coverage loop, as built

The loop needs three pieces, and all three now exist:

1. **The host runs on a PC** — `scripts/build-desktop-host.ps1` builds the runtime's own
   Windows x64 program (`game-portable`) from a clean clone of the pinned tag, with the same
   ScarletNX library the translator uses, and stages ANGLE and the LLVM DLLs beside it. What
   runs there is what the console will run; the only difference is where the code comes from.
2. **The miss hook records what it had to compile** — `patches/reflourished-darwin-local/0001-miss-log.patch`
   wraps `RtAPI.miss` and appends each pc to `TL_X64_MISS_LOG` before handing it to the JIT.
   A pc in that file is a function the ahead-of-time image would have been missing.
3. **The pcs become hints** — `scripts/close-loop.ps1` maps each pc back to its library and
   its own address (pairing the runtime's `x64: code of <lib>: 0x<start>, <n> KiB` lines with
   the library's executable `PT_LOAD`s), and writes `hints-<lib>.txt` for `snxtl`'s third
   argument.

Loop: run the game → translate with the accumulated hints → if the run records new pcs, run
again. The loop closes when a playthrough records none.

### First turn of the loop, measured

The PC host ran the game end to end: the cold translation compiled **104 690 functions** in
about 20 minutes, then the game started and held **60 fps** for 22 528 frames. The same
translation, the same recompiler, the same hooks the console will use.

Its miss log for that session:

| | |
|---|---|
| miss events | 4 611 290 |
| **distinct pcs** | **1 276** |
| mapped back to a library | 992 (971 `libPVZ2`, 21 `libc++_shared`) |
| not mapped | 284, in `libRFLib`'s runtime-only segments (trampoline space that AOT bakes differently) |

One address, `libPVZ2` + `0x532570`, accounts for 4 610 013 of the 4 611 290 events: a pc the
JIT keeps being asked for and apparently never satisfies. That is a separate finding — on the
console there is nothing to ask, so such a pc must either become a real entry in the image or
be shown to be unreachable. It is the first thing to look at when the image is built.

Feeding the 971 mapped hints back into the translator:

| | before | after one loop |
|---|---|---|
| functions | 18 638 | **23 117** |
| module | 37.7 MB | **55.8 MB** |
| translation time | 170 s | 307 s |
| unsupported instructions | 0 | 0 |

So the static image was missing **~4 500 functions that the game actually reaches** — the
difference between an image that boots and one that traps the moment it calls through a table.


## 5. The translated image is a loadable DLL already

This was going to be the hard part — re-emitting the module as a PE with sections, exports and
relocations. It is not needed. On Windows the recompiler links its modules with `snx_link` and
loads them **through the OS loader** (a temp copy and `LoadLibraryW`), so what the cache holds
is not an opaque blob but a finished PE:

```
Characteristics 0x2022            DLL, executable, large address aware
Imports           none            the runtime library is linked into the image
Exports           snx_lib_module  returns the module's descriptor
Sections          .text .rdata .bss .pdata .reloc
DllCharacteristics 0x0160         DYNAMIC_BASE | NX_COMPAT | HIGH_ENTROPY_VA
```

That is why the console question reduces to one thing: **will the AppContainer map it?**
`tools/aotprobe.c` asks the same question on a PC first, so a failure there is not confused
with a policy refusal. On the linked module of `libPVZ2.so` with the loop's hints:

```
loaded at 0x00007FFE39710000
  abi      18
  entries  314379
  first    pc=0x0        -> fn 0x00007FFE3B798460
  last     pc=0x1dbaf54  -> fn 0x00007FFE3C257AA0
IMAGE PASS
```

**314 379 entries** — every instruction address the dispatch table can be entered at — and
every one of those function pointers resolves back to the loaded image, so the code really
was mapped, not just tabulated.

The package now carries it as `pvz2_native.dll`, and `phase0_aot_probe` in the app loads it
with `LoadPackagedLibrary`, calls the export, and checks the descriptor's ABI and that its
first and last function pointers belong to that module.

### The console's answer (0.3.1.0)

```json
"aot": {"loaded": 1, "via": "packaged", "abi": 18, "entries": 314379,
        "first_entry": 0, "fn_in_image": 1, "ok": 1}
```

A 55.8 MB translated image, loaded from the package by an AppContainer app on the console,
exported its descriptor, and the descriptor's function pointer resolved back to that module.
That is the whole of Phase 1's risk retired: the console maps translated code as an image
while refusing to compile any at run time. The same run also confirms the `package_family`
fix — it now reads `PvZ2Reflourished.Phase0_1c7sm03v380bp` instead of the version.

### The whole guest in one image, at the runtime's addresses (0.4.0.0)

That first image was one library, translated at the ELF's own (0-based) addresses. Translated
code holds guest addresses as constants, so the image is only valid for the layout it was
built at. `tools/snxtl` now takes a layout file (`xbox/aot/layout-1.5.0.txt`) naming every
library with the base the runtime's loader gives it, and translates all of them into one
module:

| | |
|---|---|
| libraries | 4 (`libc++_shared`, `libNimble`, `libPVZ2`, `libRFLib`) |
| code | 40.1 MiB |
| entries | 333 702 |
| functions | 24 919 |
| unsupported instructions | 0 |
| translation time | 414 s |
| image | 61 MB |
| dispatch table at run time | 92.6 MB of pointers (span 46 MB) |

The console then reported `first_entry: 98956047056896` — `0x5A0000088000`, the arena base —
with `ok: 1`, so the image's absolute addresses are the ones the runtime's loader produces.

Two things this number argues for later: the dispatch table costs 92.6 MB of pointers for a
46 MB span (a tighter layout of our own would cut it), and 24 919 functions is well short of
the ~104 700 the runtime translates — see the hint-quality note in section 7.

## 6. Translated code runs on the console (0.5.0.0)

The image loading proves the loader accepts it. This proves the code in it **executes**.

A guest with nothing in it but arithmetic (`tools/probe-guest/guest_probe.c`: `mul3`, `add`,
`sum` — the last with a loop) was translated at `0x10000000`, packaged, loaded, and called
through its descriptor with a CPU the host built itself:

```json
"exec": {"loaded": 1, "via": "packaged", "entries": 4,
         "mul3": 22, "add": 334000, "sum": 45, "fault": 0, "ok": 1}
```

`22`, `334000` and `45` are the expected answers, including the loop's backward branch. So on
this console, at the same time: ARM64 → x64 translation happens at build time, the result
travels as a normal signed package, the AppContainer loader maps it, and the code runs — while
`VirtualProtectFromApp` refuses to make a single page executable.

The host does this without the recompiler library, which is the point:

| piece | where it comes from |
|---|---|
| the CPU structure's layout | `tools/abi_offsets.c` compiles against the real `cpu.h` at build time and emits `xbox/app/phase0/snx_offsets.h` (ABI 18, size 904) |
| the guest's entry addresses | `scripts/build-aot-probe.ps1` reads them from the ELF's symbols into `aot_probe_pcs.h` |
| the dispatch table | built from the descriptor's `addresses[]`/`functions[]` |
| the runtime table (`RtAPI`) | a stub-filled buffer: the probe's functions ask for nothing |

## 6.1 Guest memory: where translated code looks (PC; console run of 0.6.0.0)

The 0.5.0.0 probe's functions were arithmetic only: they never touched an address, so they
could not say whether the guest's memory had to live at `0x5a0000…` or whether `cpu->mem` is
just the base of a flat mapping. Both were consistent with everything the console had shown.

The answer was in the source all along — `ir_state.c` lowers every load and store through
"`c->mem` plus the guest address", and `cpu.h` calls guest memory "a flat mapping at M" —
but the console needed to prove it, so the probe now exercises it:

- `tools/probe-guest/guest_probe.c` gained a zero-initialized global (.bss), an initialized
  one (.data), `snx_probe_put`/`snx_probe_get` (store then load, in two calls), and
  `snx_probe_seed_get` (a load that can only succeed if the image's bytes were placed). Built
  `-fPIC` like a real Android library, so the globals are reached through the GOT and the test
  exercises the relocated pointer, not just the code.
- `tools/elf-image.py` builds the memory image at build time: every `PT_LOAD` at its address,
  then RELATIVE/GLOB_DAT/JUMP_SLOT/ABS64/RELR applied for the layout (the probe has two
  GLOB_DAT relocations). On the console nothing is left to relocate.
- `guest.cpp` places it twice — offset (`mem = arena - base`, the arena anywhere) and absolute
  (the image at its own addresses, `mem = 0`) — and reads the slot back from the host's view of
  the same address, so a pass cannot be the store and the load agreeing on the wrong place.

`tools/aotprobe` runs exactly the same calls on a PC first:

```
IMAGE PASS
mem offset  : mul3=22 add=334000 sum=45 seed=0x5a5a1234 put=0x1234abcd get=0x1234abcd slot=0x1234abcd fault=0 -> PASS
mem absolute: mul3=22 add=334000 sum=45 seed=0x5a5a1234 put=0x1234abcd get=0x1234abcd slot=0x1234abcd fault=0 -> PASS
MEM PASS (mem is the flat base)
```

Both pass, which is the point: a guest access is `mem + address`, so the image can sit
anywhere and `mem` absorbs the difference. For the real guest that means **no reservation at
`0x5a0000…` and no 96 TB region**: an arena as large as the layout's span, `mem = arena -
base`, and the guest's own addresses resolve into it.

On the console, 0.6.0.0 reports the same in `exec_mem`; `absolute: -2` there would mean the
process could not reserve the probe's low range, which is recorded rather than required.

### What this measured for the real four

`tools/elf-image.py` takes the layout itself (several libraries at once, symbols resolved
between them in load order, first definition wins like the loader). Run over
`xbox/aot/layout-1.5.0.txt` and the APK's four libraries:

| | |
|---|---|
| image | **46.9 MB**, base `0x5a0000088000` |
| relocations | **269 330** — 254 108 RELATIVE, 10 082 ABS64, 4 356 JUMP_SLOT, 784 GLOB_DAT |
| resolved by the build | all but 765 (`libPVZ2.so` alone: **208 658**, the number in the runtime's log) |
| left for the host | **765 patch sites over 479 symbols** (729 JUMP_SLOT, 27 GLOB_DAT, 9 ABS64) |

The 765 are bionic libc, OpenSL ES, `__android_log_*`, ZSTD tracing — the symbols the
runtime's loader resolves against its own exports today. `--imports-out` writes them as
`{address, symbol, type}`; the console's loader maps the image, patches them from the host's
`resolve()`, and the relocation story is closed.

### The real guest runs on a PC

The question after 6.1 was what the console does with the guest's memory; the question before
the console is whether all the pieces agree on a PC. They do.

`tools/elf-image.py` now numbers the host calls: every distinct symbol the four libraries
import and nothing defines (479 of them) gets a stub number, every patch site points at that
stub, and the page itself — `svc #i; ret`, the same bytes the runtime makes at run time — is
written into the image. `tools/snxtl --stubs <base> <count>` translates that page with
everything else, so a guest call into the host lands in translated code rather than in a JIT
that cannot exist here.

| | |
|---|---|
| memory image | 46.9 MB, base `0x5a0000088000` |
| relocations | 269 330, all applied at build time |
| host calls | 765 patch sites over 479 symbols, one numbered stub each (512-stub page at `0x5a0002f70000`) |
| translated image | 42.0 MB, 20 932 functions, 257 013 dispatch entries |
| dispatch table at run time | 93.8 MB of pointers |

Then `aotprobe guest` maps the image, builds the CPU, and calls real things:

```
descriptor: abi=18 entries=257013
dispatch: 93.8 MB of slots for 0x5a0000088000..0x5a0002f70ffc
image: base=0x5a0000088000 span=0x2ee9000 elf=yes
guard       : acquire=1 word=0x100 release-word=0x1 acquire-again=0
host calls  : 8 (first stub 305 = pthread_mutex_lock), 0 unknown
stub 0      : 0x5eed (0x5eed when the svc path ran)
stops       : miss=0x0 undef=0x0 brk=0x0 fault=0
GUEST PASS
```

- `__cxa_guard_acquire` / `_release` are libc++'s own code: translated, running against the
  image's relocated data, taking and releasing libc++abi's guard exactly as they do on the
  device (1, then 0; the word goes 0 → 0x100 → 1).
- Their `pthread_mutex_lock` / `_unlock` / `cond_broadcast` calls are imports: the GOT slot
  the build patched, the translated stub, the `svc`, and the host handler — 8 host calls,
  none unknown.
- Stub 0 is the self-test: the guest calls it, the host answers 0x5EED, and the translated
  `ret` brings it back.

What this does not yet do is `JNI_OnLoad`. Its first instructions call through a JavaVM
function table (`FindClass`, …) and `pthread_key_create`, which is the Phase 2 platform
layer's job. The road there is now a list, not an unknown: every host symbol the guest
reaches is numbered and visible in `kStubSymbols`.

### The mod's hooks, baked in (0.8.0.0)

The mod hooks the game's own functions through `A64HookFunction` (and its `…V` form) — both
defined in `libRFLib` — and on a JIT-free port the branch it writes can never take effect:
the translated image's code is not what the guest writes to. So the branch is written at
build time (`tools/build-hooks.py`), and the runtime request only fills a slot:

| piece | where it lives |
|---|---|
| the site | five words: `adrp x16, slots; ldr x16, [x16, #i]; cbnz x16, +8; b tramp; br x16` |
| the trampoline | the five displaced instructions, made position-independent, then `b site+20` |
| the slot | eight bytes in the synthetic `hooks.so`'s data, zero until a hook is installed |
| `A64HookFunction` / `…V` | `svc #4096` / `svc #4097`: the host writes the slot and hands back the trampoline |

All 453 sites bake; none is skipped. Their first five instructions often include an `adr`,
an `adrp`, a literal load or a branch, and the generator rewrites each to a form that does
not depend on where the trampoline sits — a branch becomes `ldr x17, [pc, #8]; br x17; .quad`,
a call also sets `x30` to the guest's next instruction first.

A self-test in the same module proves the chain without knowing any game function — a victim
that returns 7, a replacement that returns 9 — and the console reports it, beside everything
else the real guest answered:

```json
"guest_image": {"loaded": 1, "entries": 376893, "span_mb": 47, "dispatch_mb": 94,
                "guard": 1, "guard_again": 0, "word": 256, "stub_value": 24301,
                "svc_calls": 9, "svc_missing": 0, "hook": [7, 9, 7], "hook_miss": 0,
                "miss_pc": 0, "undef_pc": 0, "fault": 0, "ok": 1}
```

What remains for the platform layer is none of the mechanism, only the bodies: the 479
numbered host symbols become real implementations, and `JNI_OnLoad` is the first caller that
needs them.

## 7. What is left in Phase 1

Done: the translation, the layout, the image, the loader, executing translated code, where
guest memory lives, the real guest running with every host call numbered, and the mod's
hooks baked and proved. What remains is coverage and the platform layer:

1. **Close the coverage loop**: 30 069 functions now, against the runtime's ~104 700. Seed
   from `.ARM.exidx` as the runtime does, grow the hint set until a playthrough records no
   new misses, and resolve the one hot pc (`libPVZ2` + `0x532570`) that accounted for 4.6 M
   of 4.6 M events.
2. **The host glue**: real bodies for the numbered host calls (bionic, JNI, EGL, OpenSL) —
   the Phase 2 platform layer. `kStubSymbols` is the work list; `JNI_OnLoad` is its first
   caller.

## 8. Known loose ends

- The Phase 0 swapchain is still created at 8x8 (the CoreWindow has no size yet); the real
  renderer must wait for a size before `CreateSwapChainForCoreWindow`.
- ~~`package_family` in the report shows the version~~ — fixed: `phase0_utf8` used one static
  buffer, so every field in a `snprintf` carried whichever argument was converted last.
