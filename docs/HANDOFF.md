# Handoff — state of the port, and what to do next

Written at the end of the session that proved translated code runs on the console. Everything
here is measured, not planned; plans live in [IMPLEMENTATION-PLAN.md](IMPLEMENTATION-PLAN.md)
and the Phase 1 detail in [PHASE1.md](PHASE1.md).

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

The last row is the one Phase 1 existed for: ARM64 → x64 happens at build time, the result
travels as a normal signed package, the AppContainer loader maps it, and the code executes —
while the same console refuses to make a single page executable.

**Not yet done:** the real game's code has never run on the console. What has run is a
three-function probe guest. The gap between them is item 1 below.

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

# the execution probe: ABI offsets, the tiny guest, its image, its symbol addresses
.\scripts\build-aot-probe.ps1 -Msys2Root D:\msys64 -WorkRoot D:\snx

# package and deploy
.\scripts\build-phase0.ps1 -Version X.Y.Z.0 -AotDll <image.dll> -AotExecDll <probe.dll>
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
| `tools/snxtl/` | the build-time translator: layout file → one module, writes the image |
| `tools/aotprobe.c` | loads an image on a PC and checks its descriptor (fast pre-console check) |
| `tools/abi_offsets.c` | generates `xbox/app/phase0/snx_offsets.h` from ScarletNX's `cpu.h` |
| `tools/probe-guest/guest_probe.c` | the arithmetic-only guest used to prove execution |
| `tools/peinfo.ps1`, `tools/peexports.ps1` | throwaway PE inspectors (the first has a known bug, see below) |
| `scripts/build-translator.ps1` | MSYS2 + pinned packages + ScarletNX + snxtl, idempotent |
| `scripts/build-desktop-host.ps1` | the runtime's Windows x64 program, with ANGLE and the DLLs staged |
| `scripts/build-aot-probe.ps1` | ABI header, probe guest, probe image, symbol header |
| `scripts/close-loop.ps1` | maps `TL_X64_MISS_LOG` pcs back to per-library hints |
| `patches/reflourished-darwin-local/0001-miss-log.patch` | the `RtAPI.miss` recorder (dev only) |
| `xbox/aot/layout-1.5.0.txt` | the guest's address layout, with the bases the runtime uses |
| `xbox/app/phase0/snx_offsets.h`, `aot_probe_pcs.h` | **generated** by `scripts/build-aot-probe.ps1`, and committed on purpose so the app builds from a clone without the toolchain. Regenerate when the ScarletNX pin or the probe guest changes |
| `xbox/app/phase0/guest.cpp` | host seam, AOT image probe, and the execution probe |

## Next steps, in order

1. **Settle how translated code addresses guest memory.** This is the blocker for everything
   else and it is a one-hour experiment, not a project. The probe's functions do no loads or
   stores, so they never exercised it. Translated code holds guest addresses as absolute
   constants (which is why the image is layout-specific), so either
   (a) the guest's memory must genuinely be mapped at `0x5a0000…` inside the host process, or
   (b) `cpu->mem` is the flat base and everything is relative to it. `PHASE1.md`'s probe cannot
   tell them apart.
   *Do:* add a global variable to `tools/probe-guest/guest_probe.c`, have a function read and
   write it, and run it twice — once with the guest's bytes copied into a flat allocation at
   `cpu->mem`, once with a reservation at the guest's address. Whichever works decides how
   `husk-tl-ld.c`'s job is done on the console (reserve + map the four ELFs, apply their
   208 658 relocations).

2. **Load and relocate the real guest.** Once (1) is answered: reserve the arena, map the four
   `.so` files at their layout bases, apply the relocations the runtime's loader does today
   (`ld: libPVZ2.so 38.1 MiB 208658 relocs`), and point the CPU at it. The translation is
   already done and packaged.

3. **Bake the 453 hooks** from `data/hooks-1.5.0.json` as dispatch stubs in the image. Until
   then the mod's own patches cannot take effect, because image code is read-only.

4. **Grow the coverage loop.** The runtime translates ~104 700 functions; the image has
   24 919. The difference is hint quality — the runtime seeds from the **unwind tables**
   (`tl_ld_function_starts`), `snxtl` from symbol tables plus the miss log. Add `.ARM.exidx`
   parsing to `snxtl` (entries are 8 bytes, prel31-encoded), then re-run the loop.

5. **Resolve the one hot pc**: `libPVZ2 + 0x532570` accounted for 4 610 013 of 4 611 290 miss
   events. Something keeps asking for it and never satisfies it. On the console nothing can
   compile it, so it must be a real entry in the image or proven unreachable.

6. **Then Phase 2** (see the plan): the platform layer — files, WASAPI audio, WinRT HTTP, the
   OBB, suspend — plus the controller work in Phase 3.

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
- `tools/peinfo.ps1` has a known section-header parsing bug (it reads 4+4 where the format is
  2+2 before `Characteristics`). `llvm-objdump -p` is the reliable answer; the script is kept
  only because its output is quoted in `PHASE1.md`.

## Report fields worth knowing

`phase0_report` publishes JSON over TCP 27500 after each stage, so a crash later still leaves
the earlier answers. `gate_*` are Phase 0's, `codegen` is the JIT verdict, `guest` is the ABI
seam, `aot` is the image (loaded, abi, entries, first_entry, fn_in_image), `exec` is the
execution probe (mul3/add/sum/fault/ok).
