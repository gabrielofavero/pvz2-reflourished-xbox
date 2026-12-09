# PvZ2: Reflourished — Xbox (Dev Mode homebrew)

Implementation plan for `pvz2-reflourished-xbox`.

---

## 1. Objective and non-goals

**Objective.** Run the actual *PvZ2: Reflourished* Android build on an Xbox One / Series X|S in
Developer Mode, played entirely with a controller, and be able to pick up a new Reflourished
release by bumping a submodule and re-running one script.

**Non-goals.**

- Store submission, ID@Xbox, GDK/GameCore. This is sideloaded UWP homebrew.
- Running on retail-mode consoles.
- Keyboard/mouse as the primary input (they are supported where free, but never required).
- Re-implementing the game, emulating it (dynarmic), or writing a new engine.

---

## 2. Target platform constraints (verified)

| Constraint | Value | Source / consequence |
|---|---|---|
| App model | UWP, AppContainer, MSIX sideloaded via Device Portal | same code as a Store app minus certification |
| Architecture | **x64 only** | "All apps and games must target the x64 architecture" — no ARM64 build exists |
| Memory | **1 GB** as an app, 5 GB if classified as a game | classification comes from Store submission, so a sideloaded build must be assumed to get 1 GB |
| CPU / GPU | share of 2–4 cores; D3D11 **FL 10.1** as an app (D3D12 FL 11 as a game) | ANGLE D3D11 backend targets 9_3/10_0/11_0 — 10.1 is workable |
| Threads / files | AppContainer: `LocalFolder`, `RoamingFolder`, `TemporaryFolder`, package; `broadFileSystemAccess` **unsupported**; folder pickers unsupported | the game's `/sdcard/...` VFS must be remapped into `LocalFolder` |
| Input | `Windows.Gaming.Input.Gamepad`; **XInput is not available** in this app model | pad adapter must be WinRT, not XInput |
| Notifications | toasts partial, tiles/badges unsupported | drop the reminder/notification feature on this target |
| Code | no `LoadLibrary` outside the package; `LoadPackagedLibrary` only | converted guest code must ship **inside the MSIX as DLLs** |
| Code generation at run time | must be treated as unavailable | not worth relying on; the whole design is ahead-of-time |

The last two rows are the design drivers. Reflourished-Darwin already answers them for iOS;
this port reuses that answer with a different output format.

---

## 3. What we reuse, and from where

| Piece | From | How |
|---|---|---|
| Game driver, Java contract, boot order, GL thread, lifecycle | `Reflourished-Darwin` (`husk-tl-pvz2.c`) | **submodule**, unchanged + 2 small patches |
| JNI, bionic, EGL/GLES, audio | `Reflourished-Darwin` (`runtime/src/translation-layer-next`) | submodule; Windows/UWP variants |
| ARM64→x64 recompiler | ScarletNX, vendored **inside** the Darwin submodule (`runtime/win/x64/scarletnx`) | run it at **build time**, not at first start |
| Hook table + version pins | `Reflourished-Darwin` (`data/game-*.json`, `data/hooks-*.json`) | reused verbatim — this is the upstream-tracking mechanism |
| ANGLE (D3D11, UWP) | upstream ANGLE at the commit in `runtime/win/ANGLE_COMMIT` | **submodule**, built with UWP support |
| Controller UX (focus graph, mode FSM, drag synthesis, binds) | `PvZ2NativeWDRPC` (`src/input/gamepad.cpp`) | **copied** into `xbox/controller/`, MIT attribution |
| Pad state model | `Reflourished-Darwin` (`husk-tl-gamepad.h`, `tl_pad_state`) | reused as the neutral pad struct |

`PvZ2NativeWDRPC` is deliberately **not** a dependency: its guest is ARM32-only (v4.5.2 / v6.6.1)
and its CPU is a JIT. It contributes design and code, not architecture.

---

## 4. Repository layout and submodules

```
pvz2-reflourished-xbox/            # this repo: hosts, controller, packaging, CI
├─ deps/
│  ├─ reflourished-darwin/         # SUBMODULE  → github.com/oenderg/Reflourished-Darwin @ tag
│  └─ angle/                       # SUBMODULE  → ANGLE @ runtime/win/ANGLE_COMMIT
├─ patches/reflourished-darwin/
│  ├─ 0001-driver-controller-view.patch
│  └─ 0002-uwp-paths.patch
├─ xbox/
│  ├─ app/                         # UWP host: manifest, ANGLE surfaces, D2D overlay, WinRT pad
│  ├─ controller/                  # portable controller core (no SDL, no GL) + binds + tests
│  ├─ aot/                         # build-time: translation cache → PE DLL, verification
│  └─ platform/                    # UWP replacements: files, audio, HTTP
├─ scripts/                        # bootstrap, build, package, deploy, sync-upstream
├─ tests/                          # controller FSM tests + on-console smoke runs
└─ docs/
```

### Submodule decisions

| Candidate | Decision | Reason |
|---|---|---|
| `Reflourished-Darwin` | **submodule, pinned tag** | It is the engine. Pinned tag + patch series keeps `git fetch upstream` a fast-forward, and makes every local deviation reviewable. |
| ANGLE | **submodule, pinned SHA** | UWP needs a UWP build (`angle_is_winuwp`) of exactly `ANGLE_COMMIT`; Darwin's prebuilt Windows zips are desktop-only. Pinning the SHA keeps us in lockstep with upstream's GL fixes. |
| ScarletNX | **no submodule** | Already pinned (and patched) inside the Darwin submodule. A second pin invites skew, and it is only used at build time. |
| `PvZ2NativeWDRPC` | **no submodule** | We copy ~2k lines of logic into a different interface. A submodule would imply linking code we cannot link. Attribution in `xbox/controller/ATTRIBUTION.md` (MIT). |
| `dynarmic` | **excluded** | Runtime code generation; also ARM32 only. |
| Game files (APK/OBB) | **never** | User-provided, downloaded at build/first-run. |

**Fork-only escape hatch.** If the patch series ever exceeds ~300 changed lines or touches more
than three upstream files, convert `deps/reflourished-darwin` into a fork with an `xbox` branch
and keep the same pinning discipline. Until then, patches.

---

## 5. Architecture

```mermaid
flowchart LR
  subgraph MSIX["MSIX (x64, Windows.Universal, xbox)"]
    HOST["xbox/app<br/>CoreWindow + ANGLE(D3D11)<br/>D2D overlay · WinRT Gamepad"]
    CTL["xbox/controller<br/>ctl_step(view, pad) → intents"]
    DRV["husk-tl-pvz2.c<br/>(upstream + 2 hunks)"]
    GUEST["pvz2_guest.dll<br/>AOT-translated x64<br/>(+ .reloc, exports, baked hooks)"]
    HOST --> CTL
    CTL -->|"tl_pvz2_touch_injected / tl_pvz2_request_*"| DRV
    DRV -->|"SVC stub page + exports"| GUEST
    DRV -.->|"controller view (2 hunk patch)"| CTL
  end
  BUILD["scripts/build-translation.ps1<br/>desktop harness: ELF → translate → cache"] --> GUEST
```

### 5.1 The seam (new code, read-only)

One addition to the driver, published on the game thread from the existing widget walk that
already backs `tl_pvz2_ui_geometry()`:

```c
typedef struct tl_pvz2_controller_view {
    unsigned generation;
    int live;                      /* in level, unpaused, no modal — same predicate as badges */
    int modal;                     /* none / objectives / pause / confirm / seed chooser / map */
    struct { int valid; float ax, bx, ay, by; int cols, rows; } board;  /* tile → surface px */
    int tray_count, tray[10][4];   /* seed packets: x, y, w, h */
    int shovel[4], plant_food[4], powerups[3][4];
    int chooser_rows, chooser_cells;
    int chooser[8][10][4]; unsigned char chooser_used[8][10];
    int pause_buttons, pause[3][4];
    int fast_forward_on;
} tl_pvz2_controller_view;

bool tl_pvz2_controller_view_get(tl_pvz2_controller_view *out);   /* lock-free, generation-checked */
```

This replaces `pvz2native`'s framebuffer probing (`probe_screen`, pixel dimming, measured constants)
with guest geometry. Nothing writes into the guest; nothing is version-fragile beyond the addresses
already maintained upstream.

### 5.2 Controller core

```c
typedef struct { unsigned buttons; float lx, ly, rx, ry, lt, rt; } ctl_pad;
typedef struct {
    int tap; float tx, ty;        /* inject a tap at these surface pixels */
    int seed_slot;                /* 1..10, 0 = none */
    int shovel, plant_food, powerup, speed, pause;
    float rumble;                 /* 0..1 */
} ctl_out;

void ctl_step(const tl_pvz2_controller_view *v, const ctl_pad *p, float dt, ctl_out *out);
```

Three modules, ported from `gamepad.cpp`:

- `ctl_core` — mode FSM (`menu / chooser / level / pause / modal`), focus graph over the published
  rectangles, D-pad repeat curve (`0.18s → 0.14s`, accel `10 ms`), dead zones.
- `ctl_lawn` — tile cursor over `view->board`, drag synthesis for aimed plants and conveyor belts,
  plant/shovel/plant-food/powerup intents.
- `ctl_binds` — rebinding table persisted next to `settings.ini`; same button set as
  `PvZ2NativeWDRPC` (A plant, X shovel, Y plant food, B cancel, LB/RB packet, LT speed, Start pause,
  R3 free cursor, L3 last stand) so the muscle memory is shared.

Platform adapter (`xbox/app/pad_winrt.cpp`) polls `Windows.Gaming.Input.Gamepad` each frame into
`ctl_pad`; on the desktop host the same struct is filled from XInput, on Apple from `GCController`.

### 5.3 Guest code: build-time translation

Runtime path today (desktop x64): `husk-tl-ld.c` maps the guest ELF into a reserved region,
`tl_x64_translate()` (ScarletNX/LLVM) translates all libraries into one module and caches it on
disk, and `tl_x64_export()` builds an `svc #n; ret` stub page so guest→host calls can be
marshalled by signature.

Xbox path — move only the translation step:

1. Run the same harness on a desktop build machine: load the four guest libraries, translate with
   the same ScarletNX commit and the same hook table, dump the module. **Built**: `tools/snxtl`
   does this today (`scripts/build-translator.ps1` sets up its toolchain); on the real game it
   translates 18 638 functions of `libPVZ2.so` with zero unsupported instructions in 170 s.
2. Package the module as `pvz2_guest.dll`. The module ScarletNX links is **already a PE32+ image**
   (five sections, base `0x180000000`), so this is a conversion, not a from-scratch emitter:
   - `.text` = translated code, `.rdata`/`.data` = guest memory image,
   - `.reloc` for the whole image, because the loader chooses the base,
   - an export table the guest ABI DLL binds to, and no imports — the runtime support the
     generated code calls must be linked into the same image.
3. Ship the DLL inside the MSIX; at start-up `LoadPackagedLibrary("pvz2_guest.dll")`,
   `GetProcAddress` for the entry points, keep the **SVC stub mechanism unchanged** (exceptions are
   allowed; code generation is not).
4. `husk-tl-aot-win.c`-style shim: `tl_aot_guest_code_ptr*` answer from the DLL's sections, so the
   driver's `GUEST_*` lookups keep working untouched.

Hooks: the mod's 453 inline hooks are baked at build time (they are already recorded per version in
`data/hooks-*.json`). The recompiler must route every hook site through the dispatch stub — this is
the one translator change, and it is small: it reuses the Apple converter's site list.

**Coverage is a build-time loop, not a runtime feature.** Exploration only compiles what the hinted
entry points reach — `libRFLib` yields 28 functions out of 3.9 MiB — and everything else is compiled
by the lazy JIT on first execution, which this console forbids. So: instrument `RtAPI.miss` on the
desktop build, run the game, take every pc the JIT had to compile as a new hint, translate again,
and repeat until a playthrough reports no misses. The same list is what proves the hook sites are
all covered.

---

## 6. Build pipeline

```
bootstrap.ps1      → submodules, toolchains (llvm-mingw, python), prebuilt ANGLE-UWP if cached
build-angle-uwp.ps1→ ANGLE @ pinned SHA, angle_is_winuwp, x64  (CI-cached per SHA)
build-translation.ps1
                   → reads data/game-<ver>.json + hooks-<ver>.json
                   → tools/snxtl translates the four .so files (ScarletNX, build-time)
                   → the linked module becomes out/dlls/pvz2_guest.dll
                   → verify: exports present, no JIT-trampoline symbols, reloc table complete
build-package.ps1  → stage manifest/assets/dlls/ANGLE → out/PvZ2Reflourished_<game>_x64.msix
deploy.ps1         → Xbox Device Portal: POST /api/app/packagemanager/package (+ cert if needed)
```

APK/OBB are never committed: `build-translation.ps1` takes `-Apk <path>` like upstream's `build.sh`,
and CI substitutes a placeholder for compile-only checks.

---

## 7. Patch policy (the upstream-tracking guarantee)

Rules, enforced by `scripts/check-patch-budget.ps1` in CI:

- Only these upstream files may appear in `patches/`: `husk-tl-pvz2.c`, `husk-tl-pvz2.h`.
- Budget: **≤ 300 changed lines, ≤ 3 files**.
- Everything else lives in this repo and is compiled into the UWP target by our own build script.
- New files never become patches.

`scripts/sync-upstream.ps1`:

1. `git -C deps/reflourished-darwin fetch --tags && git checkout <new tag>`
2. re-apply the patch series; a conflict is a **stop**, not a merge
3. run upstream's Apple build unchanged (their gate must stay green)
4. run our UWP build + console smoke test
5. bump the submodule pointer in one commit, patch changes in a second commit

Per new Reflourished release the cost is upstream's documented one (new `data/game-*.json`,
re-record hooks, re-find `GUEST_*` only if `libPVZ2.so` changed) plus one AOT rebuild. The Xbox
target may trail upstream by a release without blocking Mac/iOS.

---

## 8. Phases

| Phase | Deliverable | Exit gate | Est. |
|---|---|---|---|
| **0 — bring-up** ✅ | UWP app (`xbox/app/phase0`): CoreWindow + D3D11 swapchain, WinRT pad readout, packaged-DLL probe, memory ceiling probe | **PASSED on the console** — [PHASE0.md](PHASE0.md) | done |
| **1 — AOT** | `pvz2_native.dll` (build-time translation), baked hooks; driver boots to `Native_onDrawFrame` on console | **a 314 379-entry translated image loads and binds on the console** ([PHASE1.md](PHASE1.md)); hooks, guest layout and the coverage loop remain, then first frame | 1–2 wk |
| **2 — platform** | UWP files (LocalFolder `/sdcard` mapping), WASAPI audio, WinRT HTTP for the CDN, first-run OBB download, suspend → `tl_pvz2_lifecycle_background` | main menu reachable, sound plays, saves survive a suspend | 1–2 wk |
| **3 — controller** | `ctl_*` modules + patch 0001 view; menus → pause → level → chooser → map, rumble, prompts, rebinding | a full level completed with the pad alone | 2–3 wk |
| **4 — ship** | MSIX + cert + `deploy.ps1`, docs, release notes, CI | a stranger can deploy and play | 1 wk |

Total ~6–9 weeks of focused work, dominated by phase 1.

### Phase 0 findings (measured, they change two assumptions below)

- **The budget is 5 GB only with App type = Game.** `AppMemoryUsageLimit` reports 5120 MB
  when Dev Home's *App type* is **Game**; as an "App" it is 1024 MB. That setting is part of
  the install contract (the RB Blitz package needs the same step), so the OBB/heap plan must
  assume it is always applied - and the app should degrade sensibly if it is not.
- **A packaged DLL loads and runs** (`LoadPackagedLibrary`, arguments, `.rdata` reads), so the
  AOT DLL-in-MSIX design stands.
- **Presentation is fine**: D3D11 FL 11_0, 59.94 fps vsync (p99 16.83 ms), 1458 fps unthrottled.
- **The host is a CoreWindow app**, not full trust: `TargetDeviceFamily=Windows.Xbox` plus
  AppContainer and the Store CRT (`Microsoft.VCLibs.140.00`, already on the console).
- **Direct2D exists**, but the swapchain was born at 8x8 because the CoreWindow had no size
  yet; the real renderer must wait for a size before creating it, then `ResizeBuffers`.
- **The portal cannot read sideloaded app files** on this build, and WDP cannot launch apps.
  Telemetry goes over TCP 27500; launching stays manual.
- **JIT is measured dead.** `VirtualProtectFromApp(PAGE_EXECUTE*)` fails and plain RWX
  allocation returns nothing, so there is no runtime code generation on this console. AOT is
  mandatory, and so is baking the mod's 453 hooks into the image (package code is read-only).

### Phase ordering note

Phase 0 is a **go/no-go gate**, not a formality. If packaged DLLs cannot be executed, or if the
1 GB budget is already exceeded by the driver's staging, the whole approach changes (fork toward a
GDK/GameCore plan, which needs partner access). Everything after phase 0 assumes the gate passed.

---

## 9. Risk register

| Risk | Impact | Mitigation |
|---|---|---|
| 1 GB memory budget too small for the guest heap + staging | product-defining | measure in phase 0 with the real OBB; keep the OBB/ CDN tar on disk, stream like Android's VFS already does; if needed, investigate game classification on dev-mode packages |
| Translation cache is not position-independent | blocks phase 1 | spike early: dump the cache, count absolute fixups; fall back to a preferred base + loader assertion |
| Recompiler emits JIT trampolines / self-modifying stubs | blocked on console | audit the generated image in `verify_pe.py`; route those sites through the interpreter (legal: no code generation) |
| Hook routing in translated code | game never draws | reuse the Apple converter's hook-site list; validate against `HUSK_HOOK_TRACE` expectations |
| ANGLE on FL 10.1 / UWP quirks | visual or shader failures | pin the SHA upstream uses; test the specific levels with custom shaders (Far Future, Dark Ages) |
| WinHTTP unavailable in AppContainer | CDN/covers fail | WinRT `HttpClient` behind the existing host hook; offline mode already exists upstream |
| Suspend timing | save corruption | driver already saves on background; test with Instant-On and 20 cold resumes |

---

## 10. Testing

- **Controller FSM**: headless unit tests — feed recorded `tl_pvz2_controller_view` snapshots and pad
  sequences, assert intents. Runs in CI with no console.
- **On-console smoke**: `deploy.ps1` + a scripted run that taps through first boot to the main menu
  and captures a screenshot through the Device Portal (`/api/resourcemanager/screenshot`), compared
  against a golden image per game version (upstream does the same for Windows).
- **Upstream parity**: the Apple build runs on every PR, so a break in the shared driver is caught
  before it reaches the console.

---

## 11. Open questions

1. Does the console's Dev Mode budget apply to a package that declares the game category without a
   Store submission? (Decides full-package vs first-run OBB.)
2. Sideload package size ceiling through the Device Portal with a 1.4 GB payload — acceptable upload
   time, or always first-run download?
3. Do we want desktop parity for the controller (XInput / `GCController`) in the same repo, or keep
   this repo console-only?
