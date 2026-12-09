# PvZ2: Reflourished — Xbox (Dev Mode homebrew)

Runs the actual *PvZ2: Reflourished* Android build on an Xbox in Developer Mode, played
with a controller. Built on [Reflourished-Darwin](https://github.com/oenderg/Reflourished-Darwin),
which already solves ahead-of-time execution for iOS — the same property the Xbox UWP
sandbox needs.

The plan: [docs/IMPLEMENTATION-PLAN.md](docs/IMPLEMENTATION-PLAN.md).

## Status

| Phase | What | State |
|---|---|---|
| **0** | Packaged code executes, real memory budget measured, presentation and pad verified on the console | **PASSED on the console** — [docs/PHASE0.md](docs/PHASE0.md) |
| **1** | AOT-translate the guest to a packaged x64 DLL | **translated code runs on the console**: the whole guest is one 61 MB image, loaded from the package and executed there with no run-time code generation — [docs/PHASE1.md](docs/PHASE1.md) |
| 2 | UWP platform layer (files, audio, HTTP, OBB) | planned |
| 3 | Controller | planned |
| 4 | Packaging and distribution | planned |

Where things stand, what to run, and what is next: **[docs/HANDOFF.md](docs/HANDOFF.md)**.

## Quick start (Phase 0)

```powershell
.\scripts\build-phase0.ps1     # MSIX + self-signed dev certificate
.\scripts\xbox-run.ps1         # deploy to the console, launch, read the answer back
```

Needs only a Windows SDK and the Visual Studio C++ build tools: `cl`/`link` drive the
build and `MakeAppx` packs it, so no MSBuild, no UWP workload, no Visual Studio IDE.

The Device Portal on this console cannot start apps (it refuses every app, system ones
included), so the launch is manual: start **PvZ2 Phase 0** from the dashboard, then run
`.\scripts\xbox-run.ps1 -Report`.

## Quick start (Phase 1, translator)

```powershell
.\scripts\build-translator.ps1 -Msys2Root D:\msys64 -WorkRoot D:\snx   # MSYS2, ScarletNX, snxtl
.\scripts\build-aot-probe.ps1 -Msys2Root D:\msys64 -WorkRoot D:\snx    # the execution probe
& D:\snx\snxtl-build\snxtl.exe --layout <layout.txt> --cache <dir> --out <image.dll>
```

Installs MSYS2 CLANG64 with the exact compiler and LLVM the Windows build is pinned to,
builds ScarletNX's recompiler library at the patched commit, and builds `tools/snxtl`,
which translates the guest at build time. It lives outside the repository: nothing of it
ships. The image is packaged with `build-phase0.ps1 -AotDll <image.dll>`; the console then
loads it with `LoadPackagedLibrary` and runs the code in it.

## Layout

```
xbox/app/phase0/     the Phase 0 UWP app: framework view, D3D11, D2D overlay, WinRT pad, probes
xbox/app/phase0/probe/   the DLL shipped in the package that must load and run
xbox/guest/          the host↔guest ABI (pvz2_guest.h) and the stub guest that proves it
xbox/aot/            the guest's address layout, as the runtime's loader gives it
xbox/controller/     the controller modules ported from PvZ2NativeWDRPC (MIT)
tools/snxtl/         the build-time translator: guest .so → one AOT module
tools/probe-guest/   the arithmetic-only guest that proves translated code runs
scripts/             build, deploy, read the answer back, set up the toolchains
patches/             local patches (the miss recorder the coverage loop needs)
docs/                plan, Phase 0, Phase 1, handoff notes, dependency pinning
deps/                submodules (Phase 1+): Reflourished-Darwin, ANGLE
```

Nothing from the game is in this repository: the APK and OBB are the player's own files.

## Licence

MIT for this repository's code. The game and its assets belong to EA/PopCap; the runtime
and converter this builds on are GPL-2.0-or-later as their project states.
