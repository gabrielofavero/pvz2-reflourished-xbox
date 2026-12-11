# Xbox port implementation plan

## Scope

Run *PvZ2: Reflourished* 1.5.0 on an Xbox in Developer Mode, from first launch through a saved level played entirely with a controller. Ship a signed x64 UWP package and use the player's APK and OBB. The target is sideloaded Dev Mode. Retail mode, Store submission, and a GDK port are outside this plan.

Xbox Series is the measured target. Validate Xbox One separately before listing it as supported. Keep the game-version layout and hook data pinned so that a later Reflourished update can be evaluated and rebuilt independently.

## Verified baseline

| Build | Verified result |
|---|---|
| 0.1.4.0 on Xbox | The UWP host loaded a packaged DLL, presented D3D11 FL 11_0 frames, and read a WinRT gamepad. [Phase 0 results](PHASE0.md) |
| 0.7.0.0 and 0.8.0.0 on Xbox | Relocated guest memory and host calls passed. The baked-hook self-test dispatched to a replacement and back through its trampoline. [Phase 1 results](PHASE1.md) |
| 0.9.0.0 on Windows | The AOT image translated 103,161 functions. The guest ran all 1,046 pre-JNI constructors and entered `libPVZ2.so`'s `JNI_OnLoad`. The first unsupported JNI call was `FindClass` for `com/popcap/SexyAppFramework/AndroidGameApp`. [Handoff](HANDOFF.md) |
| 0.9.0.0 on Xbox | The guest and baked-hook probes passed. Startup matched the Windows result and stopped at `JNI.FindClass`. [Handoff](HANDOFF.md) |
| 0.10.0.0 on Windows and Xbox | Nimble returned JNI 1.6 and the game returned JNI 1.4. Both hosts verified four registrations and 398 of 453 baked hook slots before the mod reached `pthread_create` after 1,070 constructors. [Handoff](HANDOFF.md) |
| 0.11.0.0 on Windows and Xbox | A guest worker started and all 1,087 constructors completed with zero dispatch misses. The strict hook check recorded 452 of 453 hooks installed. [Handoff](HANDOFF.md) |

### Xbox constraints that affect the design

- Package the host for `Windows.Xbox` and load the translated DLL with `LoadPackagedLibrary` inside AppContainer. The tested Xbox rejected runtime executable memory, so translate the game and bake its hooks before packaging. [Phase 0 results](PHASE0.md) · [Phase 1 results](PHASE1.md)
- Set **App type → Game** in Dev Home. The measured memory limit was 5,120 MB in that configuration. An app classified as **App** has a 1,024 MB budget. Measure the working set again with real textures, OBB reads, and the game heap. [Phase 0 results](PHASE0.md)
- Launch from Dev Home and read the JSON over TCP 27500. The tested Device Portal accepted installation and rejected remote launch and sideloaded app file access. [Build and reporting commands](../README.md#install-and-read-the-xbox-report)

## Build and runtime architecture

```mermaid
flowchart LR
    APK["Player's APK<br/>Four ARM64 libraries"] --> Build["build-guest.ps1<br/>Relocations, hook baking, translation"]
    Hooks["Pinned layout and hook table"] --> Build
    Build --> DLL["pvz2_native.dll<br/>x64 code and dispatch descriptor"]
    Build --> IMG["pvz2_guest.img<br/>Relocated guest memory and SVC stubs"]
    DLL --> Package["build-phase0.ps1<br/>Signed Xbox APPX"]
    IMG --> Package
    Package --> Host["UWP host<br/>ScarletNX ABI and guest host calls"]
    Host --> Report["TCP startup report"]
```

The DLL and memory image share the same guest layout and generated headers. The host loads the DLL, builds the dispatch table from `snx_lib_module`, and maps the guest memory image. Numbered SVC stubs call host handlers. Build-time hook trampolines and writable dispatch slots let the translated mod register replacements during startup. `pvz2_guest.dll` is the separate host–guest ABI probe. [Build scripts and source paths](../README.md#repository-guide)

The pinned Reflourished-Darwin checkout supplies the driver, Java contract, startup order, hook list, and ScarletNX revision. Reuse its JNI, Bionic, graphics, and lifecycle code where it fits UWP. Put the Xbox-specific adapters in this repository and keep changes to the upstream driver small. The desktop miss-logging patch is the current local upstream patch. [Dependency notes](../deps/README.md) · [Desktop miss recorder](../patches/reflourished-darwin-local/0001-miss-log.patch)

## Milestones and exit criteria

| Milestone | State | Exit criterion |
|---|---|---|
| 0. UWP bring-up | Passed | Packaged DLL executes and memory, presentation, and pad probes report on Xbox. |
| 1. Translated guest and hooks | Passed for the diagnostic path | The console maps the guest assets, dispatches host calls, and passes the hook self-test. |
| 2A. Complete native startup | In progress | `JNI_OnLoad` returns its JNI version, required natives register, and `libRFLib` initializes with its expected hooks. Record the result on Windows and Xbox. |
| 2B. First game frame and title screen | Pending | The guest calls `Native_onDrawFrame`, Xbox presents a frame from the game, and it reaches the title screen with a player-supplied OBB. |
| 3. Playable level and lifecycle | Pending | Complete a full level with a controller, hear game audio, and verify saves survive suspend/resume and a relaunch. |
| 4. Sideloadable release | Pending | A clean checkout can build a signed package, and another tester can install it, provide the game files, and complete the smoke test. |

### 2A. Complete native startup

1. The startup probe now follows Reflourished-Darwin's JNI load order and verifies the three classes and four native signatures used by the game. It also services Nimble's class loader calls.
2. The startup probe runs guest pthreads with a separate CPU, stack, and thread-local state and waits for them to stop before releasing the shared image. With zlib linked, the full constructor sequence completes on Windows and Xbox.
3. Trace the remaining baked hook at `0x5a0000b9a944` as the driver takes the guest through first launch. The APK contains the BASE mod, and the pinned Darwin notes record one additional hook in revisions R00 through R02.

### 2B. Render the first frame and title screen

- Bring up an x64 UWP build of ANGLE from the revision pinned by Reflourished-Darwin. A packaged EGL clear-and-present probe can run while JNI work continues. Wait for usable CoreWindow dimensions before creating the game surface, then verify a resize on the console.
- The guest `statfs` service maps `/sdcard` to the app's `LocalFolder` on Xbox and the probe's working directory on Windows. Use that mapping to open and read ranges from a locally supplied OBB so download and recovery work can follow once rendering is verified.
- Connect the upstream driver to the guest JNI/native entry points and the UWP display. Verify a real draw and present, then the title screen. Include any audio or networking calls that block this path, and leave in-game service behavior to milestone 3.
- Use the desktop runtime's miss recorder and `close-loop.ps1` to feed additional PCs to `build-guest.ps1 -Hints`. The translator already seeds from `.eh_frame_hdr`, symbols, and relocated constructors. Repeat against the console path until the title-screen smoke test reports zero dispatch misses. [Coverage loop](HANDOFF.md#what-to-run)

### 3. Make a level playable

- Use `Windows.Gaming.Input` for pad input. Extend the driver's existing `tl_pvz2_ui_geometry()` with a read-only snapshot of menus, board geometry, seed slots, and tools as needed. Convert controller actions to the driver's touch and lifecycle requests on the game thread. Use PvZ2NativeWDRPC as a reference for focus navigation, lawn targeting, and drag behavior, with MIT attribution for any code reused.
- Exercise menus, seed selection, planting, shovel, plant food, pause, and return to the map. Keep controller logic testable against recorded UI and input states.
- Fill in the OpenSL-facing services with the proposed WASAPI backend. Route CDN requests through WinRT HTTP, verify first-run OBB setup and recovery, and keep the OBB on disk while playing. Wire UWP suspend and resume events into the driver and verify persistence with a dedicated test save.

### 4. Prepare the release and future updates

- Automate clean compilation, artifact pairing, package checks, and the desktop AOT probes. Keep a reproducible manual console smoke test for installation, first launch, title screen, a controller-only level, and save reload.
- Document certificate trust, Game classification, compatible APK/OBB versions, and how to provision the game files. Keep APKs, OBBs, translated game binaries, and signing material out of Git.
- For an upstream update, verify the source and game pins, review driver changes, regenerate layout and hook data where the binary layout changes, and repeat startup and console smoke tests before shipping the new version.

## Validation and open risks

| Area | Test or decision |
|---|---|
| Guest artifacts | Build the DLL and image together. Run the `probe`, `guest`, and `startup` modes of `aotprobe` and record the first unsupported call until startup passes. |
| Console evidence | Verify the installed package version, launch it manually, and capture `guest_image` and `game_startup` over TCP. Confirm the displayed title screen separately from the draw callback. |
| Rendering and input | Validate ANGLE imports, surface recreation, and a representative shader-heavy level on the actual Xbox. Measure input and frame times with the game running. |
| Storage and memory | Check where the user can place the OBB, test interrupted setup and saved progress, and record peak memory in the title-screen and full-level tests. |
| Console compatibility | A Series result establishes the Series baseline. Run the packaged renderer and full gameplay smoke test on Xbox One before advertising support there. |

Use the [README](../README.md#build-the-diagnostic-appx) for current build commands and the [handoff](HANDOFF.md) for the detailed measurements.
