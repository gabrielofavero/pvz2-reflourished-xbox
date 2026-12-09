# Phase 0 — the go/no-go gate

**Result: PASSED on the console (0.1.4.0, Xbox Series, SystemOS 2610).**

```json
{
  "gate_packaged_dll": {"loaded": 1, "called": 1, "value": 20260101, "via": "packaged",
                       "build": "phase0-probe/x64 aot-ready"},
  "gate_memory": {"usage_mb": 15, "limit_mb": 5120, "ceiling_mb": 3072, "complete": 1},
  "gate_present": {"device": 1, "feature_level": "0xb000", "swapchain": 1, "w": 8, "h": 8,
                   "d2d": 1, "fps_vsync": 59.94, "fps_free": 1458.75,
                   "ms_p50": 16.681, "ms_p99": 16.827},
  "gate_input": {"pad": 1, "buttons": 0, "samples": 501}
}
```

What it settles:

- **A packaged DLL loads and runs**: `LoadPackagedLibrary("phase0_probe.dll")` worked (`via:
  packaged`), as did a call with arguments and a string read out of its `.rdata`. Phase 1's
  "ship the translated guest as a DLL in the MSIX" design is viable.
- **The budget is 5 GB, not 1 GB**: `AppMemoryUsageLimit` reports 5120 MB, because the app is
  set to **App type = Game** in Dev Home (View details). As an "App" it would be 1024 MB, so
  Game mode is a requirement of the product, not a preference - the documentation and the
  installer steps must say so. `ceiling_mb: 3072` is the probe's own 96 x 32 MB cap, not a
  refusal: it never hit a wall.
- **Presentation works**: D3D11 feature level 11_0, `CreateSwapChainForCoreWindow`, vsync at
  59.94 fps (p50 16.68 ms, p99 16.83 ms) and 1458 fps unthrottled.
- **The pad is visible to `Windows.Gaming.Input`** (501 samples).
- **Direct2D and DirectWrite are present** — but the swapchain was created at 8x8 because the
  CoreWindow had no size yet, so the overlay had nowhere to draw. That is the whole "blue, no
  text" story, and it is a Phase 1/2 fix (wait for a real size, then `ResizeBuffers`).

Getting there cost these lessons, all now encoded in the tree:

- `TargetDeviceFamily` must be `Windows.Xbox` (a `Windows.Universal` package installs and then
  refuses to launch with `0x87E10006`).
- The app must link the Store CRT and declare `Microsoft.VCLibs.140.00`; the framework is
  already on the console (the RB Blitz probe resolved the same dependency).
- Nothing may touch WinRT before `CoreApplication::Run`, and no desktop imports (USER32/GDI32)
  may reach the image.
- The portal cannot read files from sideloaded packages on this build, so the report travels
  over TCP 27500 instead (`xbox-run.ps1 -Report`).
- Local `LocalState`/`ApplicationData` writes never showed up; the TCP channel is the one that
  worked. Treat the file log as a convenience, not the record.

Phase 0 asks the console four questions and writes the answers to
`LocalState\phase0-report.json` inside the app's own data folder. Nothing else is
attempted: no game code, no translation, no controller logic.

| # | Question | Passes when | Why it decides the plan |
|---|---|---|---|
| 1 | Can code shipped inside the MSIX load and run? | `phase0_probe.dll` loads through `LoadPackagedLibrary`, `phase0_probe_value()` returns `20260101`, `phase0_probe_mix(1000, 7)` returns `31007`, and the string export is readable | Phase 1 ships the translated guest as a packaged DLL; if this fails, the whole approach fails |
| 2 | What is the real memory budget? | `limit_mb` and `ceiling_mb` are both recorded | 1 GB (app) vs 5 GB (game) decides whether the OBB goes in the package and whether the guest heap fits |
| 3 | Can frames be presented? | `device: 1`, `swapchain: 1`, `fps_vsync` ≈ the display rate, `fps_free` ≥ it | the driver needs a GL thread that presents; ANGLE sits on this same swapchain |
| 4 | Does the pad work? | `pad: 1` and `buttons` change as you press | Phase 3 is built on `Windows.Gaming.Input` |

`d2d: 0` is not a failure — the overlay is a convenience, the JSON is the record.

## Build

```powershell
.\scripts\build-phase0.ps1                 # MSIX, signed, plus a dev certificate
.\scripts\build-phase0.ps1 -NoSign         # MSIX only
```

Output:

```
out\stage\                                staged package contents
out\PvZ2Reflourished.Phase0_<ver>_x64.msix
out\PvZ2Reflourished.Phase0.cer           install this on the console (once)
out\PvZ2Reflourished.Phase0.pfx           the signing key (password: phase0)
out\build.cmd                             the exact cl/link lines, for inspection
```

Verified locally on this machine: the executable is `x64`, carries the **App Container**
flag, imports only API sets plus `d3d11/d2d1/dwrite` (static CRT — no VCLibs
dependency), and the probe exports are present.

## What has been verified so far

The same binary was run on a Windows PC as a plain program (unpackaged), which exercises
every code path Phase 0 contains. The result, from `%TEMP%\PvZ2ReflourishedPhase0\`:

```
[0.004s] mode: full trust
[0.005s] probe dll: loaded, value=20260101 mix=31007 packaged=1 -> GATE PASS
[0.006s] module d3d11.dll present   [0.006s] module d2d1.dll present
[0.034s] window: created
[0.167s] d3d11(hwnd): device created, feature level 0xb000 (11_0)
[0.173s] dxgi(hwnd): swapchain 1264x681
[0.176s] d2d: overlay ready
[4.643s] present: vsync 60.00 fps, p50 16.66 ms, p99 17.14 ms
[4.796s] present: unthrottled 1568.42 fps
[5.758s] memory: could commit and touch 3072 MB
[5.929s] == phase0 complete: GATE PASS ==
```

So the DLL probe, the device, the swapchain, the D2D overlay, the pad poll and the memory
probe all work; what is left is the console itself.

## Run it on the console

One command does the whole round trip:

```powershell
.\scripts\xbox-run.ps1                       # deploy newest package, launch, read the answer
.\scripts\xbox-run.ps1 -Deploy               # only install
.\scripts\xbox-run.ps1 -Report               # only read phase0-report.json + phase0.log
```

It assumes the console is reachable as `xbox` (the Device Portal's hostname) with the
portal's authentication left at its default; pass `-ConsoleIp` otherwise. The certificate
in `out\PvZ2Reflourished.Phase0.cer` must already be trusted by the console
(**Trusted People**), otherwise the install fails with `0x800B0109`.

**The launch step is known to be blocked on this SystemOS build.** `POST
/api/taskmanager/app` refuses every app with `0x8D160120` — Dev Home, VLC and Kodi included,
so it is the portal, not our package. When that happens:

1. sign in on the console and stay on the dashboard,
2. open **My games & apps → Apps → PvZ2 Phase 0** and start it,
3. run `.\scripts\xbox-run.ps1 -Report`.

The app writes `LocalState\phase0-report.json` within the first second and keeps the same
numbers on screen, so the dashboard screenshot is a second copy.

## Interpreting the result

| Observation | Meaning |
|---|---|
| `gate_packaged_dll.called: 1` | Phase 1 may proceed as planned |
| `gate_packaged_dll.loaded: 1, called: 0` | the DLL loaded but an export was wrong/missing — a build bug, not a policy one |
| `gate_packaged_dll.loaded: 0` | the console refuses package-local code — stop and re-plan |
| `gate_memory.limit_mb` ≈ 1024 | the app budget, as documented; plan for the OBB on disk, streamed |
| `gate_memory.limit_mb` ≥ 4096 | the package is treated as a game; the full-package option is open |
| `gate_memory.ceiling_mb` well below `limit_mb` | the working set, not the quota, is the binding constraint |
| `gate_present.fps_vsync` far from 60 | vsync/present interval needs attention before Phase 1 |
| `gate_input.pad: 0` | pad polling path (or the pad's pairing) needs attention |

## What the console has already told us

- **`TargetDeviceFamily` must be `Windows.Xbox`.** With `Windows.Universal` the package
  installs and shows a tile, but the shell refuses it at launch with
  `0x87E10006` ("Choose a different app or game. We no longer support ..."). The
  known-good Xbox build in `rb-blitz-xenon-recomp/installer/xbox/AppxManifest.xml` targets
  `Windows.Xbox` (`MinVersion 10.0.19041.0`) as an AppContainer UWP app with no
  capabilities — the manifest now mirrors it, and the package is built as `.appx`.
- **It is a real Xbox:** `GET /api/os/devicefamily` → `{"DeviceType":"Windows.Xbox"}`.
- **The portal is open** (no credentials) but every mutating call needs the CSRF token from
  a preceding response, echoed as both a `CSRF-Token` cookie and an `X-CSRF-Token` header.
- **Install works** over `POST /api/app/packagemanager/package?package=<file>` with the
  package as a multipart part; `0.1.0.4` is installed and registered.
- **AppContainer UWP activation is refused** (`EntryPoint="App"`, `Application` class
  registered as an in-process server): the shell answers "Failed to launch". That is why the
  app now also has a full-trust path, which is the model the console's other homebrew
  (XBSX2, Xenia, DuckStation) uses.
- **The portal cannot start any app**, system ones included.

## Known limits of this build

- The console run has **not** happened yet: the portal cannot start apps here, so the
  remaining step needs one launch from the console's dashboard.
- Only the full-trust path (`runFullTrust`, `EntryPoint="Windows.FullTrustApplication"`) is
  expected to run. The AppContainer path is still in the binary and reports `mode: UWP
  CoreWindow` if it ever starts.
- Because the app is full trust, `MemoryManager` reports `limit_mb: 0`: it only knows about
  packages. `ceiling_mb` (what the allocator actually hands out) is the number that matters,
  and on the console it is the one to compare against 1024 MB.
- The overlay uses Direct2D over the swapchain and relies on `Segoe UI`. If the console
  lacks either, the JSON and log are still written: every graphics module is delay-loaded,
  so a missing one can never stop the process from starting.
- When no LocalFolder is available (unpackaged run), the log and report go to
  `%TEMP%\PvZ2ReflourishedPhase0`.
