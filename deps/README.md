# Dependencies (submodules)

Phase 0 has **no** dependency on the upstream project: it is a self-contained UWP app, so
the gate can be run (and re-run) even while upstream moves. From Phase 1 on, two
submodules are pinned here.

| Path | Repository | Pin | Why a submodule |
|---|---|---|---|
| `deps/reflourished-darwin` | https://github.com/oenderg/Reflourished-Darwin | release tag (currently `v1.5.7`) | it is the engine: driver, runtime, converter, and the `data/game-*.json` / `hooks-*.json` pins that make a new Reflourished release cheap |
| `deps/angle` | https://chromium.googlesource.com/angle/angle | the commit in `deps/reflourished-darwin/runtime/win/ANGLE_COMMIT` | the console needs a UWP build (`angle_is_winuwp`) at exactly upstream's ANGLE commit |

Not submodules, on purpose:

- **ScarletNX** — already vendored (and patched) inside the Darwin submodule. Used at
  *build* time only. A second pin would invite version skew.
- **PvZ2NativeWDRPC** — its controller logic is copied into `xbox/controller/` under its MIT
  licence. Linking it would mean linking SDL, GL and an ARM32 emulator we must not use.
- **dynarmic** — runtime code generation, not allowed in the target app model.
- **Game files** — the APK and OBB are the player's own, never in git.

## Adding them

```powershell
.\scripts\bootstrap-deps.ps1                      # uses the tag/commit table above
.\scripts\bootstrap-deps.ps1 -DarwinTag v1.5.7
```

The script is idempotent and refuses to re-point an existing submodule. Expect the ANGLE
clone to be large; CI caches it per commit.

## Keeping up

`git -C deps/reflourished-darwin fetch --tags` then check out the new tag, re-apply the
patch series (`patches/reflourished-darwin/`), and rebuild. A conflict is a stop, not a
merge — the patch budget is small enough that a conflict means upstream changed something
we rely on.
