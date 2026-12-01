# Monster Hunter Rise — Japanese v16.0.1 port (work in progress)

This is a region fork of [klark231/mhrise-recomp](https://github.com/klark231/mhrise-recomp),
itself a fork of [IamWilmar/mhrise-recomp](https://github.com/IamWilmar/mhrise-recomp).
It targets the **Japanese** release of Monster Hunter Rise at **v16.0.1**
(title ID `0100559011740000`) instead of the Western release (`0100B04011742000`).

> Status: **unverified build**. The code changes below are complete, but this fork has not been
> built or run on a device yet. Expect to debug. See "Known risks" before investing time.

## Why a fork was needed

The upstream port accepts only the Western game. Its start screen rejected Japanese dumps with
"ExeFS belongs to a different game" (see upstream issue #7) because `Game.APP_ID` is checked
against the NSO's ACI0 title ID. That is a hard gate before any game code runs.

## What was changed (and why)

| File | Change | Reason |
|---|---|---|
| `android/.../Game.java` | `APP_ID` → `0x0100559011740000`; `NAME` → JP; `VERSION` → `16.0.1 (JP)` | Correct title ID for the Japanese base game, confirmed from multiple independent sources. |
| `android/.../Game.java` | `BUILD_ID` set to empty string | The JP v16.0.1 build ID is a 20-byte hash from the NSO header. It is **not** published anywhere reliable — cheat sites list only the first 8 bytes and mix game versions. Guessing it would break the port in a silent way, so no guess was made. |
| `android/.../DumpScanner.java` | Skip build-ID equality check when `BUILD_ID` is empty; record the real ID from the user's `main` into `Result.detectedBuildId`; write `buildid=` into `rutas.txt` | Lets the app accept a genuine JP 16.0.1 ExeFS while still validating magic (`NSO0`/`META`), title ID, and the RomFS `patch_015` marker. The real ID is retained for cheats/logs instead of being hardcoded. |
| `runtime/src/nnsdk/fs.cpp` | `kProgramId` → `0x0100559011740000` | Save mount path is derived from the program ID; using the WW ID would point at the wrong save location. |
| `runtime/src/loader/lua_mod_hooks.cpp` | Build-ID gate → runtime check that `main.build_id` is non-zero | The hardcoded `55d5…` hash is WW-only. Per-hook instruction probes still decide whether each patch site exists. |
| `runtime/src/loader/tdb_lua.cpp` | Removed hardcoded build-ID check in `prepare_player_probe` | Same reason. The subsequent instruction checks (`0x6b61f2c`, `0x6b621cc`, etc.) remain as the real version gate; a mismatch skips only the optional player-probe feature. |

## How to obtain your JP v16.0.1 build ID (for diagnostics)

1. Dump ExeFS from your own console with update 16.0.1 applied.
2. Read bytes `0x40`–`0x53` of the `main` NSO file — that is the 20-byte module/build ID.
3. The app writes the detected value to `<game folder>/rutas.txt` as `buildid=<hex>`.
4. Cheat files use only the **first 8 bytes** as a 16-character uppercase hex name, e.g.
   `mods/<name>/cheats/<FIRST16HEX>.txt`.

Never share a build ID as a substitute for game files; it is only an identifier.

## Building

The repo carries GitHub Actions workflows, so no local Android SDK is required:

- `build.yml` — runs on every push to `main`; attaches an unsigned APK as a workflow artifact.
- `release.yml` — runs on `v*` tags; needs two repository secrets (`RELEASE_KEYSTORE_B64`,
  `RELEASE_KS_PASS`) and produces signed APKs attached to the release.

Local build (needs Android SDK + NDK 28.2.13676358, JDK 17+, CMake 3.22+):

```bash
tools/setup.sh
tools/shaders.sh
tools/build_apk.sh
```

## Known risks — read before use

1. **Address layout may differ.** The upstream patch table (about 98 `main+0x…` anchors in
   `docs/mh-rise.md` and the runtime) was derived from the WW 16.0.1 binary. The JP build is a
   different executable. Most of the runtime is a reimplementation of the console SDK and is
   address-independent, but any feature that patches game code in place — 60 fps unlock, dynamic
   resolution, shadow/LOD controls, aspect ratio, player probe — can silently stop working if the
   instruction at that offset differs. The port is designed to skip such patches when their
   expected instructions are absent, so the base game should still run.

2. **Lua mods from the WW fork may not work.** The REFramework-style hooks were calibrated against
   WW 16.0.1 type definitions. `profile_matches` now permits them to load, but individual hooks
   that rely on WW-only addresses will no-op or, in a worst case, misbehave. Disable mods when
   first testing.

3. **RomFS marker assumption.** `UPDATE_MARKER` is assumed to be `re_chunk_000.pak.patch_015.pak`
   in the JP v16.0.1 RomFS as well. If the JP update uses a different PAK name, the start screen
   will report that the RomFS is missing the update. This can be fixed by setting `UPDATE_MARKER`
   to `null` in `Game.java` (disables the marker check) — do this only if you are certain your
   RomFS has 16.0.1 applied.

4. **Not tested.** No device or game dump was used to validate this fork. Treat the first run as
   a diagnostic session: enable the `registro` option for verbose logging, and inspect `log.txt`.

## Legal

Free, unofficial fan project, GPL-3.0-or-later like its upstreams. Contains no game code or
assets. Requires the user's own legally obtained copy of the game with files extracted on their
own hardware.
