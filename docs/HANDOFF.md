# Handoff — state of the port, and what to do next

Written at the end of the session that proved translated code runs on the console, settled
where it looks for guest memory, and ran the real guest on a PC. Everything here is measured,
not planned; plans live in [IMPLEMENTATION-PLAN.md](IMPLEMENTATION-PLAN.md) and the Phase 1
detail in [PHASE1.md](PHASE1.md).

## Where things stand

| Gate | Evidence | Version |
|---|---|---|
| Packaged code executes in the AppContainer | `gate_packaged_dll.{\"loaded\":1,\"called\":1}` | 0.1.4.0 |
| Memory budget is 5120 MB (Game type in Dev Home) | `gate_memory.limit_mb: 5120` | 0.1.4.0 |
| Presentation: D3D11 FL 11_0, 59.94 fps vsync | `gate_present` | 0.1.4.0 |
| Runtime code generation is impossible | `codegen.{\"fromapp_exec\":0,\"rwx_alloc\":0}` | 0.2.1.0 |
| The host↔guest ABI seam works | `guest.probe_ok: 1` | 0.2.1.0 |
| The real guest translates at build time | 18 638 functions of `libPVZ2.so`, 0 unsupported | – |
| A translated image is a loadable DLL | `Characteristics 0x2022`, no imports, `snx_lib_module` | – |
| …and the console maps it | `aot.{\"loaded\":1,\"abi\":18,\"fn_in_image\":1}` | 0.3.1.0 |
| …at the runtime's own addresses | `aot.first_entry: 98956047056896` = `0x5a0000088000` | 0.4.0.0 |
| **Translated code runs there** | `exec.{\"mul3\":22,\"add\":334000,\"sum\":45,\"fault\":0,\"ok\":1}` | **0.5.0.0** |
| Guest memory is `mem` + address | `exec_mem.{\"seed\":\"0x5a5a1234\",\"put\":\"0x1234abcd\",\"ok\":1,\"absolute\":1}` | 0.7.0.0 |
| **The real guest runs there and calls the host** | `guest_image.{\"guard\":1,\"guard_again\":0,\"word\":256,\"stub_value\":24301,\"svc_calls\":8,\"svc_missing\":0,\"ok\":1}` | **0.7.0.0** |
| **The mod's hooks take effect** | `guest_image.{\"hook\":[7,9,7],\"hook_miss\":0,\"ok\":1}` | **0.8.0.0** |

The last-but-two row is the one Phase 1 existed for: ARM64 → x64 happens at build time, the
result travels as a normal signed package, the AppContainer loader maps it, and the code
executes — while the same console refuses to make a single page executable.

**Xbox baseline (0.9.0.0):** the TCP report confirmed 1,046 constructors complete
and the guest stops at `JNI.FindClass` for `com/popcap/SexyAppFramework/AndroidGameApp`.

**Desktop startup (0.10.0.0):** Nimble returns JNI 1.6 and the game returns JNI 1.4.
Four native registrations match the pinned APK, and 398 of the 453 baked hook slots hold
translated replacements. The probe completes 1,070 constructors. The next constructor
stops at `pthread_create` with guest thread entry `0x5a00017d45a8`, with zero AOT
dispatch misses so far.

**Xbox startup (0.10.0.0):** the TCP report matched Windows after launch from Dev Home.
The `guest_image` check passed, including the hook self-test `[7, 9, 7]` and zero hook lookup
misses. The `game_startup` report recorded 1,070 completed constructors, the same JNI
versions, four registrations, and 398 of 453 hooks installed. It stopped at
`pthread_create` (SVC 293) with `stop_pc: 0`.

**Desktop startup (0.11.0.0):** the detached guest worker starts with a separate CPU,
stack, and TLS. The parent passes Nimble registration and OpenSSL initialization, and the
zlib version query returns the linked library's version. The probe reports one worker
started, all 1,087 constructors completed, both JNI versions, four native registrations,
and zero dispatch misses. The AOT build includes relocated code pointers as entry points
and translates 117,396 functions. The strict hook check still reports 452 of 453. The
uninstalled hook is at guest address `0x5a0000b9a944`.

**Xbox startup (0.11.0.0):** the TCP report matched Windows at 1,087 constructors,
Nimble JNI 1.6, game JNI 1.4, four registered natives, and 452 of 453 hooks. It recorded
one guest worker, zero dispatch misses and faults, and no unsupported service. The
strict hook gate reported `ok: 0` with `first_uninstalled_hook: 0x5a0000b9a944`
(`libPVZ2 + 0x9de944`). The APK's `libRFLib.so` identifies itself as `1.5.0-BASE`.
Darwin's `docs/GAME-NOTES.md` records 452 hooks for BASE and 453 for R00 through R02.

**Desktop first-launch probe:** `launch` returns from Nimble's `onApplicationLaunch`
and enters `Native_GameAppInitialize`. The game registers 14 additional lifecycle
natives and calls `Util_GetUUIDString`. It stops while resolving
`AndroidGameApp.DEBUG_PauseInJava(Ljava/lang/String;I)V`. The probe still records
452 installed hooks and zero AOT dispatch misses. The strict startup gate expects
all 453 baked slots.

## What to run

The toolchain is **outside the repository** and is not committed: MSYS2 at `D:\msys64`
(CLANG64 with the pinned `clang`/`llvm` 23.1.5) and working files at `D:\snx`. Both are
machine-specific; the scripts take them as parameters.

```powershell
# one-time: MSYS2 + pinned CLANG64 packages + ScarletNX recompiler + tools/snxtl
.\scripts\build-translator.ps1 -Msys2Root D:\msys64 -WorkRoot D:\snx

# the AOT image of the whole guest, at the runtime's addresses
#   (layout: xbox/aot/layout-1.5.0.txt, or a copy with the paths of the unpacked APK)
& D:\snx\snxtl-build\snxtl.exe --layout <layout.txt> --cache <dir> --out <image.dll> [--hints <dir>]

# the guest's memory image for the same layout: relocations applied, and the patch sites the
# host still owes written out (tools/elf-image.py takes any number of libraries)
python tools\elf-image.py <layout.txt> <guest.img> --imports-out <imports.json>

# both halves of the real guest (memory image with numbered host-call stubs, translated
# image, and the generated headers that say where everything is); -Hooks bakes the mod's
# 453 hook sites first and builds both halves from the patched layout
.\scripts\build-guest.ps1 -Layout <layout.txt> -Hooks deps\reflourished-darwin\data\hooks-1.5.0.json `
    -Msys2Root D:\msys64 -WorkRoot D:\snx

# the execution probe: ABI offsets, the tiny guest, its memory image, its image, symbols
.\scripts\build-aot-probe.ps1 -Msys2Root D:\msys64 -WorkRoot D:\snx

# the probes on the PC: the tiny guest in both placements, then the real guest, its memory
# and its host calls
d:\snx\aot-probe\aotprobe.exe probe <probe.dll> <probe.img>
d:\snx\aot-probe\aotprobe.exe guest <pvz2_native.dll> <pvz2_guest.img>
d:\snx\aot-probe\aotprobe.exe startup <pvz2_native.dll> <pvz2_guest.img>
d:\snx\aot-probe\aotprobe.exe launch <pvz2_native.dll> <pvz2_guest.img>

# package and deploy
.\scripts\build-phase0.ps1 -Version X.Y.Z.0 -AotDll <image.dll> -AotExecDll <probe.dll> `
    -GuestImage <probe.img> -RealGuestImage <pvz2_guest.img>
.\scripts\xbox-run.ps1 -Deploy
# the console cannot be launched through the portal on this build: start it from the dashboard,
# then read the report
$c = New-Object Net.Sockets.TcpClient; $c.Connect('xbox', 27500); ...
```

The desktop host (which runs the real game on a PC, the instrument the coverage loop needs):

```powershell
.\scripts\build-desktop-host.ps1 -Msys2Root D:\msys64 -WorkRoot D:\snx -Apk '<path to apk>'
# run it with TL_X64_MISS_LOG=<file> set, then map the misses back to hints:
.\scripts\close-loop.ps1 -RuntimeLog <pvz2.log> -MissLog <miss.log> -LibDir <dir of .so> -OutDir <out>
```

## What this session added

| Path | What it is |
|---|---|
| `tools/snxtl/` | the build-time translator: layout file → one module, writes the image; `--stubs <base> <count>` translates the host-call stub page with it |
| `tools/elf-image.py` | the other half of the layout: the guest's memory image at build time — every `PT_LOAD` at its address, every relocatable relocation applied, one numbered stub per host symbol, and the manifest that says which is which |
| `tools/aotprobe.c` | the PC instrument: `probe` (the tiny guest, both placements) and `guest` (the real image, its memory, a guard call and a host round-trip) |
| `tools/abi_offsets.c` | generates `xbox/app/phase0/snx_offsets.h` from ScarletNX's `cpu.h` and `interface.h` (CPU fields and the thirteen RtAPI slots) |
| `tools/probe-guest/guest_probe.c` | the arithmetic guest, plus two globals and the store/load pair that settle the memory question |
| `tools/peinfo.ps1`, `tools/peexports.ps1` | throwaway PE inspectors (the first has a known bug, see below) |
| `scripts/build-translator.ps1` | MSYS2 + pinned packages + ScarletNX + snxtl, idempotent |
| `scripts/build-guest.ps1` | the real guest's two halves and the generated `guest_pcs.h`/`guest_stub_symbols.h`; `-Hooks` bakes the mod's sites first |
| `tools/build-hooks.py` | bakes the mod's 453 hook sites: a five-word slot dispatch at each site, the displaced code as a position-independent trampoline in a synthetic `hooks.so`, and the mod's `A64HookFunction`/`A64HookFunctionV` entries as `svc` calls |
| `scripts/build-desktop-host.ps1` | the runtime's Windows x64 program, with ANGLE and the DLLs staged |
| `scripts/build-aot-probe.ps1` | ABI header, probe guest, guest memory image, probe image, generated header, desktop instrument |
| `scripts/close-loop.ps1` | maps `TL_X64_MISS_LOG` pcs back to per-library hints |
| `patches/reflourished-darwin-local/0001-miss-log.patch` | the `RtAPI.miss` recorder (dev only) |
| `xbox/aot/layout-1.5.0.txt` | the guest's address layout, with the bases the runtime uses |
| `xbox/app/phase0/snx_offsets.h`, `aot_probe_pcs.h` | **generated** by `scripts/build-aot-probe.ps1`, and tracked so the app builds from a clone without the toolchain. The second carries the memory image's base and span as well as the probe's addresses. Regenerate them when the ScarletNX pin or the probe guest changes |
| `xbox/app/phase0/guest_pcs.h`, `guest_stub_symbols.h` | **generated** by `scripts/build-guest.ps1`: where the real image, its memory and the stub page are, and stub number → host symbol |
| `xbox/app/phase0/hook_table.h` | **generated** by `tools/build-hooks.py`: site → slot → trampoline for every baked hook, plus the self-test's numbers |
| `xbox/app/phase0/guest.cpp` | host seam, AOT image probe, execution probe, memory probe, and the real guest's probe (memory, guard calls, host round-trip) |

## Next steps, in order

1. ~~Settle how translated code addresses guest memory.~~ **Answered** (PC, 0.6.0.0):
   `cpu->mem` is the flat base. Every load and store the recompiler emits adds `cpu->mem` to
   the guest address (`ir_state.c`, and `cpu.h`'s "a flat mapping at M"), and the probe's
   globals pass in both placements. No fixed-address reservation, no region from address 0.

2. ~~Load and relocate the real guest, and call the host.~~ **Done on a PC and on the
   console** (0.7.0.0). `scripts/build-guest.ps1` builds both halves:

   | | |
   |---|---|
   | memory image | 46.9 MB, base `0x5a0000088000`, span `0x2ee9000` |
   | relocations | **269 330**, all applied at build time (254 108 RELATIVE, 10 082 ABS64, 4 356 JUMP_SLOT, 784 GLOB_DAT) |
   | host calls | **765 patch sites over 479 symbols**, each pointed at a numbered stub |
   | stub page | **512 × `svc #i; ret`** at `0x5a0002f70000`, translated with the rest |
   | translated image | 42.0 MB, 20 932 functions, **257 013 dispatch entries** (93.8 MB of pointers at run time) |

   `aotprobe guest` then runs it: libc++'s `__cxa_guard_acquire/_release` return 1 then 0 and
   move the guard word 0 → 0x100 → 1, their three pthread calls reach the host through stubs
   (8 calls, 0 unknown), and the stub-0 self-test comes back `0x5eed`. Nothing missed,
   nothing undefined.

3. ~~Run 0.7.0.0 on the console.~~ **Done**: `guest_image` reports `loaded: 1, entries:
   257013, span_mb: 46, dispatch_mb: 93, guard: 1, guard_again: 0, word: 256, stub_value:
   24301, svc_calls: 8, svc_first: 305, svc_missing: 0, fault: 0, ok: 1` — the same four
   answers as the PC.

4. ~~Bake the 453 hooks.~~ **Done and on the console** (0.8.0.0): every site's first five
   words are a slot dispatch, the displaced code is a trampoline in a synthetic `hooks.so`,
   and the mod's `A64HookFunction`/`A64HookFunctionV` entries are host calls
   (`svc #4096/#4097`). 453 baked, 0 skipped; the self-test (victim 7 → replacement 9 →
   trampoline 7) passes on a PC and on the console (`"hook": [7, 9, 7]`).

5. **Grow the coverage loop.** `snxtl` now seeds from the AArch64 `.eh_frame_hdr` search
   table and the relocated constructor addresses. The desktop `startup` command exercises
   those constructors and selects `JNI_OnLoad` from `libPVZ2.so`. The Xbox report records
   the same attempt in `game_startup`, including the first untranslated address or unavailable
   host service. The startup check ends before the renderer and title screen.

6. **Exercise `statfs` with the game files.** `libPVZ2 + 0x532570`, the guest's `statfs` PLT entry,
   accounted for 4 610 013 of 4 611 290 desktop miss events. The descriptor includes this PC
   with the desktop miss hints applied. The shared startup host now reports measured disk
   capacity with the Bionic layout and maps `/sdcard` to the Xbox `LocalFolder` or the
   desktop probe's working directory. Windows checks covered directories, files, UTF-8
   paths, and missing paths. A real OBB range read and the Xbox storage check are pending.

7. **Then Phase 2** (see the plan): real bodies for the numbered host calls (bionic, JNI,
   EGL, OpenSL — `kStubSymbols` is the work list, `JNI_OnLoad` the first caller), files,
   WASAPI audio, WinRT HTTP, the OBB, suspend — plus the controller work in Phase 3.

## Gotchas that cost time (all confirmed)

- **Nothing may generate code at run time.** ASTC/DEX/dynarmic are all out; every hook site
  must be a stub in the image (`codegen` in the report proves it).
- **The portal cannot launch apps** on this console build (`0x8D160120`, system apps too), and
  it refuses to read or write a sideloaded app's files ("File access is only allowed for
  developer packages"). Hence the TCP report on port 27500.
- **Paths.** The checkout lives under a folder with an accent and a space. The runtime's build
  scripts do not quote their paths (build from an ASCII copy), MSYS2 tools need LF (a
  `core.autocrlf=false` clone), and a Windows console program's `fopen` reads ANSI while the
  layout file is UTF-8 — `snxtl` handles both now, but a new tool must too.
- **Defender blocks the upstream Windows release zip** as PUA, so ANGLE comes from the MSYS2
  package (downloaded with `pacman -Sw` and extracted, never installed — installing would move
  the pinned clang/LLVM).
- **The OBB is not ours to commit**, and the runtime downloads the live one (~1.3 GB) on first
  start. The local 1.5.0 OBB is a different size from what the server serves today.
- **`SNX_ABI` is 18**, and `Descriptor` is `{abi, reserved, count, addresses, functions,
  interp, stale}`. A mismatch is not recoverable; check it before using an image.
- **The hook table's `site` values are `libPVZ2`-relative** (`0x5c4b28`), not arena addresses:
  add the layout base before using them. The baker skips a site only when an instruction
  cannot be made position-independent, and lists it; a skipped hook is a mod patch that
  silently never applies.
- **A ScarletNX build tree configured by a broken environment silently omits `wpath.c`**
  (`if(WIN32)` was false at configure time), and snxtl then fails to link with
  `undefined symbol: snx_host_wpath`. Delete `D:\snx\ScarletNX\build` and re-run
  `scripts\build-translator.ps1`; that is how it was fixed.
- `tools/peinfo.ps1` has a known section-header parsing bug (it reads 4+4 where the format is
  2+2 before `Characteristics`). `llvm-objdump -p` is the reliable answer; the script is kept
  only because its output is quoted in `PHASE1.md`.

## Report fields worth knowing

`phase0_report` publishes JSON over TCP 27500 after each stage, so a crash later still leaves
the earlier answers. `gate_*` are Phase 0's, `codegen` is the JIT verdict, `guest` is the ABI
seam, `aot` is the image (loaded, abi, entries, first_entry, fn_in_image), `exec` is the
execution probe (mul3/add/sum/fault/ok), `exec_mem` is the guest-memory probe (loaded, span,
seed/put/get, fault, ok for the offset placement, absolute for the placement at the image's
own addresses — `-2` there means the range was not free in the process), and `guest_image` is
the real guest (entries, span_mb, dispatch_mb, guard/guard_again, word, stub_value, svc
counts, hook [before, after, trampoline], hook_miss, miss_pc/undef_pc, fault, ok).

`game_startup` records both JNI versions, the number of registered natives and installed
hooks, the constructor count, and the number of guest workers started and exited.
`first_uninstalled_hook` names the first baked slot without a translated replacement.
`service` names the first unsupported host call. If translation stops first, use
`stop_pc` with the coverage loop.
