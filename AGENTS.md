# AGENTS.md — ViiSports Resort engineering guide

Instructions for AI agents (and people) working in this repository. `CLAUDE.md` only imports this file.

## What this is
A native, pure-Vulkan static recompilation of *Wii Sports Resort* (PAL `RZTP01`, Rev 0) with OpenXR stereo
rendering and tracked motion controls per sport. The project is AI-written, and the README and
docs must keep saying so near the top.

User-facing documentation is in `docs/` (VitePress). `NOTES.md` is the engineering log: verified addresses,
hooks, and per-run findings.

Target platforms, all Vulkan:
1. Windows x64 (`XR_KHR_vulkan_enable2`, `AURORA_DAWN_VULKAN_ABI = 1`): the active target
2. Meta Quest standalone (Android arm64): runs, parked
3. Linux x86_64: builds and runs with a simulated headset, no headset playtest yet. Linux arm64 (Steam Frame): compiles, only started under emulation

## Guardrails
1. **No guessed addresses or offsets.** Verify every `PPC_NATIVE_OVERRIDE`, `entry_observer`, guest pointer and
   struct offset against `projects/wsr/MAP.txt`, `build/generated/functions/`, `build/extracted/sys/main.dol`,
   or the reference checkouts. Log missing or ambiguous symbols in `NOTES.md` and leave them unmapped.
2. **Pure Vulkan.** Never enable D3D11 or D3D12 (`DAWN_ENABLE_D3D12=OFF`, `DAWN_ENABLE_D3D11=OFF`,
   `DAWN_ENABLE_VULKAN=ON`, `TINT_BUILD_HLSL_WRITER=OFF`).
3. **Never read whole generated shards.** Search for symbols or guest addresses and read small line ranges.
4. **Cap translated compile jobs** (`-DMKW_TRANSLATED_COMPILE_JOBS=8` on a 64 GB machine, less on smaller ones).
5. **Verify every change:** build, stage, run the 10-second smoke test, read the newest log.
6. **Document every change:** hooks and offsets in `NOTES.md`; anything that differs from vanilla as a row in
   `docs/sports/<sport>/_opinionated.md`, its code location in `docs/technical/code-map.md`, and keep the sport page's
   controls and status current.
7. **Phase gates:** a sport needs a human headset playtest before it counts as done. A smoke test never counts.
8. **Never commit game data** (disc images, `main.dol`, assets, translated code, fonts), and never put personal
   names, emails or absolute home paths in code, docs or outside requests.
9. **Credit other people's work:** add borrowed code, data or libraries to `THIRD-PARTY-NOTICES.md` in the same commit.

## Read-only directories (not in the repository)
`refs/ogws/` (Wii Sports decompilation, structure only), `refs/ResortCompiled/` (porting pipeline and HLE
adaptations), `refs/Wiicompiled_VR/` (recompiler, runtime, stereo backend) and `disc/`. Never modify them.

## Build and test
Full setup is in `docs/guide/building.md`. Toolchain: 64-bit LLVM-MinGW Clang, Ninja, CMake, .NET 8, `Release`.

After changing `projects/wsr/recomp.yml` (for example a new `entry_observer` address), re-translate:

```powershell
src\translator\src\Translator.Cli\bin\Release\net8.0\Translator.Cli.exe translate-recursive 0x80006310 --project projects/wsr/recomp.yml --threads 8 --output-metadata build/generated/base_translation_output.json
```

then check the new address's `build/generated/functions/func_<ADDR>.cpp` contains
`MkwVRObserveTranslatedFunctionEntry(...)`.

Shards, build, staging and smoke test:

```powershell
powershell -ExecutionPolicy Bypass -File tools\build.ps1 -SmokeTest
```

Logs are written to `build\out\UserData\Logs\base_*\console.log`.

A native wrapper only works on an address its callers reach through `InvokeDirectCpu<0x...>` or a vtable: the
translator inlines small leaf functions, so check the caller's generated file first.

## Key files
| File                                     | Role                                                                                                                                                                                                   |
| ---------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| `projects/wsr/recomp.yml`                | Project config and `entry_observer` list                                                                                                                                                               |
| `projects/wsr/MAP.txt`                   | PAL symbol map                                                                                                                                                                                         |
| `src/runtime/src/vr/wsr_vr_policy.cpp`   | Presentation policy, scene changes, and the view and stance code every sport shares                                                                                                                    |
| `src/runtime/src/vr/wsr_vr_basketball.cpp`| Basketball: rig, ball handling and physics hooks                                                                                                                                                       |
| `src/runtime/src/vr/wsr_vr_frisbee_dog.cpp`| Frisbee Dog: pick-up, held disc, throw and pointer hooks                                                                                                                                               |
| `src/runtime/src/vr/wsr_vr_frisbee_golf.cpp`| Frisbee Golf: held disc, throw, aim lines and map hooks                                                                                                                                                |
| `src/runtime/src/vr/wsr_vr_table_tennis.cpp`| Table Tennis: paddle, ball contact and shot guidance                                                                                                                                                   |
| `src/runtime/src/vr/wsr_vr_bowling.cpp`     | Bowling: ball in the hand, throw and hall walls                                                                                                                                                        |
| `src/runtime/src/vr/wsr_vr_skydiving.cpp`   | Skydiving: rig, steering and own-body hooks                                                                                                                                                            |
| `src/runtime/src/vr/wsr_vr_golf.cpp`        | Golf: club, ball contact and launch, aim line, meter, shot window, wrist panel                                                                                                                         |
| `src/runtime/src/vr/wsr_vr_swordplay.cpp`   | Swordplay: fighters, tracked sword and hitbox, ring-outs, own body, Speed Slice spot                                                                                                                   |
| `src/runtime/src/vr/wsr_vr_archery.cpp`     | Archery: bow and arrow in the hands, draw and release, launch, string, aim ring, Nunchuk check |
| `src/runtime/src/vr/wsr_vr_wakeboarding.cpp`| Wakeboarding: rig, tow handle and rope, steering and flicks, practice pages |
| `src/runtime/src/vr/wsr_vr_vehicles.cpp`    | Power Cruising, Canoeing, planes and Cycling: shared seat rig, legs, paddle, handlebar, hand swings |
| `src/runtime/src/vr/wsr_vr_policy_internal.h`| State and helpers shared by the policy file and the per-sport files                                                                                                                                    |
| `src/runtime/src/vr/wsr_vr_culling.cpp`  | Culling and draw wrappers                                                                                                                                                                              |
| `src/runtime/src/vr/wsr_vr_stubs.cpp`    | `MkwVRObserveTranslatedFunctionEntry` dispatcher                                                                                                                                                       |
| `src/runtime/include/vr/wsr_vr_scene.h`  | Scene and sport observer declarations                                                                                                                                                                  |
| `src/runtime/src/vr/openxr_input.cpp`    | Headset and controller poses                                                                                                                                                                           |
| `src/runtime/src/resort_wiimote_kbm.cpp` | Controller-to-Wii-Remote bridge, per-sport buttons                                                                                                                                                     |
| `src/builder/core/`                      | Desktop builder without its window (Rust): build steps, launcher, game settings (`settings.rs`, in step with `runtime_config.h`), Mii database, save backups and Quest copies (`saves.rs`, `quest.rs`), updating itself (`updates.rs`); tests: `cargo test -p viisports-core` in `src/builder` |
| `src/builder/app/`                       | Its window (Tauri): commands in `src/main.rs`, pages in `ui/` (plain HTML, CSS and JS, no npm)                                                                                                         |
| `src/builder/editor/`                    | Our entry point bundled into mii-creator (which is never committed)                                                                                                                                    |
| `tools/build.sh`, `tools/build_dawn_linux.sh` | Linux counterparts of `build.ps1` and `build_dawn_vulkan.ps1` (arm64: `src/runtime/cmake/linux-aarch64.cmake`) |
| `src/builder/core/src/native.rs`         | What differs where the builder makes the native Linux game: file names, build folder, Dawn, system packages |
| `tools/quest_kit.py`                     | Makes `tools/quest-kit`: the Quest app compiled without the game, for the released builder (`quest_build.rs`, `ndk.rs`, `apk.rs` in the core)                                                          |
| `.github/workflows/`                     | `builder.yml` tests the builder; `release.yml` makes its packages for Windows and Linux x64 and arm64 (dev build for `main`, draft release for a `v` tag); `docs.yml` publishes the docs to GitHub Pages                                                                                                         |
| `tools/package_builder.py`               | Makes the builder's release archive (no clone needed to use it)                                                                                                                                        |
| `tools/make_us_text.py`                  | American English text from the user's own NTSC-U disc; the builder's `us_text.rs` must make the same file                                                                                              |
| `tools/gen_vr_callouts.py`               | Generates the VR callout images                                                                                                                                                                        |
| `tools/make_branding.py`                 | Generates the logo and banner SVGs                                                                                                                                                                     |

Verified hooks and scene IDs: `docs/technical/hooks.md`. Keep Swordplay (scene 4), Golf (14) and Table Tennis
(11) hooks working when adding others.

## Status
See `docs/sports/index.md` for the per-sport state and open items.
