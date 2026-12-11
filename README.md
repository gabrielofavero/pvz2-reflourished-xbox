# PvZ2: Reflourished on Xbox

An in-development port of *Plants vs. Zombies 2: Reflourished* 1.5.0 for Xbox Developer Mode. It uses [Reflourished-Darwin](https://github.com/oenderg/Reflourished-Darwin) and ScarletNX to translate the Android ARM64 libraries to x64 ahead of time for the Xbox UWP app.

**The title screen and gameplay are still pending.** The current APPX is a developer diagnostic build.

## Current status

- **Xbox:** the UWP host, packaged translated code, guest memory, host-call dispatch, and a baked-hook self-test have passed on console. [Console bring-up](docs/PHASE0.md) · [AOT testing](docs/PHASE1.md)
- **Startup on Windows and Xbox (0.10.0.0):** Nimble and the game return JNI 1.6 and 1.4, respectively. The game registers four natives, and 398 baked hook slots resolve to translated replacements before a mod constructor reaches `pthread_create`. [Handoff and measured results](docs/HANDOFF.md)
- **Startup on Windows and Xbox (0.11.0.0):** all 1,087 constructors complete with a guest worker and zero AOT dispatch misses. The BASE mod installs 452 of the 453 baked hooks. [Handoff and measured results](docs/HANDOFF.md)

## Remaining work

1. **Trace first launch.** Follow the first lifecycle calls and track the extra hook in the baked table.
2. **Reach the title screen on Xbox.** Wire the game driver to an Xbox-compatible ANGLE build and the CoreWindow surface. Make the player's OBB readable and track translation misses until the guest reaches `Native_onDrawFrame` and renders the title screen.
3. **Make gameplay usable.** Add controller navigation and gameplay inputs, implement audio and network services, and verify save persistence and suspend/resume through a full level on console.
4. **Prepare a release.** Validate clean builds and sideloading, document how players supply their game files, and automate the build and packaging checks.

See the [implementation plan](docs/IMPLEMENTATION-PLAN.md) for the proposed architecture and release criteria.

## Build the diagnostic APPX

Choose one of the builds below. Run the commands from the repository root on Windows with the Visual Studio x64 C++ Build Tools and Windows SDK 10.0.26100.0 installed. When updating an installed build, use a higher package version and adjust the deployment filename.

### UWP host only

```powershell
.\scripts\build-phase0.ps1 -Version 0.10.0.0
```

The script produces an x64 `.appx` and a development certificate in `out\`. Use this build for the host's package-loading, rendering, memory, and controller probes.

### UWP host with the game startup check

Install Python and make it available as `python`. Have your own Reflourished 1.5.0 APK ready. Extract `lib/arm64-v8a` from the APK and place a copy of the [1.5.0 layout file](xbox/aot/layout-1.5.0.txt) beside the four libraries named in the layout. Keep their listed base addresses.

If the upstream runtime is missing, check out its pinned tag in `deps/reflourished-darwin`.

```powershell
git clone --depth 1 --branch v1.5.7 https://github.com/oenderg/Reflourished-Darwin.git deps/reflourished-darwin
```

Adjust the example paths for your machine. To include recorded desktop misses, pass the generated hints directory as `-Hints` to `build-guest.ps1`. [Coverage loop](docs/HANDOFF.md#what-to-run)

Use the zlib 1.3.1 source tree prepared by the pinned Darwin checkout's `runtime/win/fetch-zlib.sh`. The desktop-host build also prepares it under the work root's `zdeps` directory. Both startup probes use it to answer the guest's `zlibVersion` call.

```powershell
$msys = 'D:\msys64'
$work = 'D:\snx'
$layout = 'D:\reflourished-apk\lib\arm64-v8a\layout-1.5.0.txt'
$guest = Join-Path $work 'guest-build'
$probe = Join-Path $work 'aot-probe'
$zlib = Join-Path $work 'zdeps\zlib-1.3.1'

.\scripts\build-translator.ps1 -Msys2Root $msys -WorkRoot $work
.\scripts\build-guest.ps1 -Layout $layout -Msys2Root $msys -WorkRoot $work `
    -Hooks .\deps\reflourished-darwin\data\hooks-1.5.0.json
.\scripts\build-aot-probe.ps1 -Msys2Root $msys -WorkRoot $work -ZlibSource $zlib
.\scripts\build-phase0.ps1 -Version 0.11.0.0 -ZlibSource $zlib `
    -AotDll "$guest\pvz2_native.dll" -RealGuestImage "$guest\pvz2_guest.img" `
    -AotExecDll "$probe\snx_probe_image.dll" -GuestImage "$probe\snx_probe.img"
```

`pvz2_native.dll`, `pvz2_guest.img`, and the generated guest headers must come from the same build. To reproduce the startup check on Windows, run the desktop probe if `build-aot-probe.ps1` produced it.

```powershell
& "$probe\aotprobe.exe" startup "$guest\pvz2_native.dll" "$guest\pvz2_guest.img"
& "$probe\aotprobe.exe" launch "$guest\pvz2_native.dll" "$guest\pvz2_guest.img"
```

`launch` continues into Nimble's launch callback and attempts `Native_GameAppInitialize`. It reports the first unsupported Android service or untranslated address.

### Install and read the Xbox report

Install the development certificate if your Xbox does not already trust it. Set `$console` to the Xbox's IPv4 address from Dev Home. The TCP listener uses IPv4. [Console setup](docs/PHASE0.md)

```powershell
$console = '<Xbox IPv4 address>'
.\scripts\xbox-run.ps1 -ConsoleIp $console -Deploy `
    -Package .\out\PvZ2Reflourished.Phase0_0.11.0.0_x64.appx
```

Launch **PvZ2 Phase 0** from Dev Home. The tested Device Portal build refused remote launch and file access for sideloaded apps. While the app is open, read its JSON report over TCP port 27500. An early report may precede the startup check. Reconnect after the probes finish and inspect `guest_image` and `game_startup`.

```powershell
$client = [System.Net.Sockets.TcpClient]::new($console, 27500)
try {
    $client.ReceiveTimeout = 5000
    $reader = [System.IO.StreamReader]::new($client.GetStream())
    $reader.ReadToEnd() | ConvertFrom-Json
} finally {
    $client.Dispose()
}
```

## Repository guide

| Path | Contents |
|---|---|
| [`xbox/app/phase0/`](xbox/app/phase0/) | UWP host, AOT guest runner, startup checks, and TCP reporting |
| [`xbox/aot/`](xbox/aot/) | Guest address layout for Reflourished 1.5.0 |
| [`tools/`](tools/) | Translator, ELF image builder, hook baker, and desktop probe |
| [`scripts/`](scripts/) | Build, packaging, deployment, and coverage tools |
| [`docs/`](docs/) | Handoff, test results, and implementation plan |

## License

Repository code is [MIT-licensed](LICENSE). Reflourished-Darwin's runtime and converter are GPL-2.0-or-later. The game and its assets belong to their respective owners. Supply your own APK and OBB and keep both out of Git.
