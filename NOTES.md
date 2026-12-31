# NOTES.md — ViiSports Verified Addresses, Patches & Build Log

Historical log. Older entries mention files since removed or moved: `tools/claude_build.*` is now `tools/build.ps1`, and
`Opinionated Changes.md` is now `docs/sports/*/_opinionated.md`. `CLAUDE.md` now only imports `AGENTS.md`.

## Disc & DOL Verification
- **Target Game:** *Wii Sports Resort* (PAL `RZTP01`, Rev 0)
- **RVZ File:** `disc/wii_sports_resort.rvz`
  - Size: `965,185,872` bytes
  - RVZ Header: GameID `RZTP01`, Disc `0`, Revision `0`, Title `WSP2 EU(P)`
- **Reference Wii Sports RVZ:** `disc/wii_sports.rvz` (`RSPE01`, Rev 0, `297,635,768` bytes, Title `SPORTS PACK for REVOLUTION`)
- **`main.dol` SHA-256:** `855e4ffe4f8d69d172c44b05ec3a4ddb89645bebfadca41c98effab69111d448` (Verified exact match to `refs/ResortCompiled/projects/wsr/recomp.yml`)

---

## Toolchain Pins
- `llvm-mingw`: `llvm-mingw-20260616-ucrt-x86_64` (`tools/portable-tools/llvm-mingw`)
- `CMake`: `4.3.3` (`tools/portable-tools/CMake`)
- `Ninja`: `1.13.2` (`tools/portable-tools/Ninja`)
- `dtk`: `v1.8.4` (`tools/bin/dtk.exe`)

---

## Translator Patches (`src/translator/`)
- Base: `refs/Wiicompiled_VR/translator/` (already includes `JumpTableDetector.cs` index-shift upper-bound backtracking from ResortCompiled patch `0002`).
- Applied: Out-of-image call target skipping (`refs/ResortCompiled/patches/wiicompiled/0001-translator-skip-out-of-image-targets.patch` equivalent in `Program.cs`) for `__OSDBJump` (`bla 0x60`).

---

## Aurora Patches (`src/aurora-main/`)
- Base: `refs/Wiicompiled_VR/aurora-main/` (already includes linear XF partial matrix writes from ResortCompiled patch `0003`).

---

## Runtime & HLE Hook Log (PAL `RZTP01`)
- **Single-Region `guest_abi` (`src/runtime/include/guest_abi/`):**
  - `guest_region.h`: Identity `Map`/`RowOf` pass-through; `kFacts` pinned to `RZTP01` (`'P'`, `0x525A5450u`, region `1u`, arena lo `0x807E9080u`, `"EUR"`, `"RVL-001(EUR)"`, `"LEH"`, `"PAL"`, `"EU"`).
  - `dispatch.h`: No-op `ApplyRuntimeCallOptions`; `OSLoadContext` re-keyed `0x801A1F58` -> `0x80046AA0`.
- **Re-keying (`tools/rekey_wsr_runtime.py`):**
  - `54` runtime files updated, `2,063` MKW addresses re-keyed to PAL `RZTP01`, `65` unmapped MKW hooks disabled (`#if 0 // WSR-UNMAPPED`).
  - Address audit parity against `refs/ResortCompiled/runtime/wsr/src`: `529 / 529` active hook addresses matched (`0` missing, `0` extra).
- **Pure-Vulkan Enforcement (`src/runtime/` & `build/out/`):**
  - `CMakeLists.txt`: Forced `DAWN_ENABLE_D3D11=OFF`, `DAWN_ENABLE_D3D12=OFF`, `DAWN_ENABLE_VULKAN=ON`, `TINT_BUILD_HLSL_WRITER=OFF` for from-source Dawn options, defaulted `MKW_ENABLE_OPENXR=OFF`, excluded D3D12/MKW-specific OpenXR & scene sources (`openxr_d3d12.cpp`, `openxr_driving.cpp`, `mkw_vr_*`, `boot_race.cpp`, `strap_scene.cpp`, `gx_model_visibility.cpp`, `gx_native_wheel.cpp`, `bt_sysconf.cpp`, `friend_code_keyboard.cpp`, `voice_chat.cpp`). (Note: prebuilt `dawn_prebuilt` `v20260603.191052` package metadata exposes `DAWN_ENABLE_D3D12:INTERNAL=ON` in `CMakeCache.txt`, but `dxcompiler.dll`/`dxil.dll` are omitted from `build/out/` and runtime selects Vulkan exclusively.)
  - `include/vr/openxr_windows.h`: Replaced with Vulkan-only `OpenXRWindowsBackend` wrapper.
  - `include/runtime_config.h` & `src/main.cpp`: Restricted `graphics_api` to `"auto"` / `"vulkan"` (default `"vulkan"` on Windows -> `BACKEND_VULKAN`).
  - `build/out/UserData/Config.toml`: Configured `graphics_api = "vulkan"`, `widescreen = true`, `dvd_root` pointing at the repo's `build/extracted` directory.
- **WSR Boot, OS, GX & MotionPlus Hooks/Patches Ported from `refs/ResortCompiled/`:**
  - `src/resort_wsr_boot.cpp`: `SCGetMplsMovieWatched_HLE` (`0x80054320`, returns `1` to bypass unsupported `OSExec` into `sys/mpls_movie/player.dol`) and `OSLaunchDol_HLE` (`0x80048DF0`, aborts with requested path if secondary DOL launch is attempted).
  - `src/resort_wiimote_kbm.cpp` (+ `include/resort_wiimote.h`, `include/resort_motion.h`, wired in `src/hle/input/wpad.cpp` & `src/settings_overlay.cpp`): Virtual Wii Remote + MotionPlus KPAD/WPAD injection (`KPADReadEx` `0x800CB890`, `KPAD` raw copy `0x800CD620`, `WPAD MPLS mode` `0x800242E0`, `WPADProbe` `0x80020670`, `kKpadStateBase = 0x8076A718u`), with netplay/`GuestClock` dependencies removed (`std::chrono::steady_clock::now()`, `MKW_GUEST_FUNC(800CFCB0)`, `MKW_GUEST_FUNC(800CE180)`).
  - `src/resort_{ipl_rom,sensor_bar,gx_breakpt,hang_watchdog,unmapped_stubs}.cpp`: Ported WSR IPL font loader (`font_western.bin` / `font_japanese.bin`), sensor bar GPIO stub, GX breakpoint log (`GXEnableBreakPt` `EGG::ProcessMeter`), hang watchdog, and unmapped symbol stubs.
  - `src/hle/os/os_init.cpp`: Added `BTM_IsDeviceUp_HLE_80078014` (`0x80078014`); `src/hle/task_thread.cpp`: disabled MKW `0x801C2BE4` override; `src/hle/audio/ax_effects.cpp`: fixed `#if 0` brace boundary around `AXFXReverbHiExpCallback_801284b4` keeping `AXFXReverbStdExpCallback_800691b0` active.
  - Runtime patches ported: `0001`/`0005` (`system_bridge.cpp` IOS55 `0x0037161Fu` + `0x800000CC=5u`), `0009` (`os_alarm.cpp` RFL `+0x1B20u`), `0010` (`settings_overlay.cpp` `g_strapInputAccepted=true`/`g_startupDismissFrame=0` + `os_interrupt.cpp` `OSSetPowerCallback` log dedup), `0013` (`gx_fifo.cpp` `includeNbt=false`), `0020` (`gx_dl.cpp` `InvalidateAppliedVtxState` + per-VAT `s_appliedVtxAttrFmtValid`). (`0012` `TryGetOrExtractTexObjMeta` & `0021` `vtxCount==0` were already present in `refs/Wiicompiled_VR/`.)
  - Phase 1 MKW-only stubs: `src/vr/wsr_vr_stubs.cpp` (`BootRace::*`, `FriendCodeKeyboard::*`, `GxNativeWheel::*`, `VoiceChat::*`, `mkw::vr::MkwVR*`, `MkwVRObserveTranslatedFunctionEntry`), `src/music_attenuation.cpp` (guarded WinRT + early return), `src/dynamic_aspect.cpp` (early return in `ApplyEggScreenRecords` / `AssertOffscreenScreenBypass`).

---

## Phase 1 Build & Smoke-Test Verification (Flat-Screen Pure-Vulkan)
- **Translation (`projects/wsr/recomp.yml` -> `build/generated/`):** `34,255` functions recursively translated across `72` shards (`MKW_TRANSLATED_GUEST_REGION 0`), `0` unsupported instructions (`build/logs/translate.log`).
- **Build (`build/win-vulkan/` -> `build/out/WiiCompiled.exe`):** Compiled cleanly with `llvm-mingw` Clang `22.1.8` + Ninja `1.13.2` (`-DCMAKE_BUILD_TYPE=Release -DMKW_ENABLE_OPENXR=OFF -DMKW_ENABLE_VOICECHAT=OFF -DMKW_BUILD_TESTS=OFF -DMKW_TRANSLATED_COMPILE_JOBS=8`).
- **Smoke Test (12-second unattended run of `build/out/WiiCompiled.exe`):**
  - Process remained alive cleanly at `12s` (`RUNNING_AT_12S=True`, no `OSFatal`, `OSLaunchDol_HLE` abort, or crash).
  - Verified Vulkan initialization in `build/out/UserData/Logs/base_1797034970_pid144152/console.log`: `Requested graphics backend: Vulkan`, `API: Vulkan`, `Device: NVIDIA GeForce RTX 3080 Ti (DiscreteGPU)`, `BGRA8Unorm` / `Mailbox`, seeded `1199` pipeline cache rows from `initial_pipeline_cache.db`, zero D3D12.
  - Verified subsystem boot progression in `console.log`: `OSInit` (NDEV 1.2, Firmware 55.22.31, MEM1 `0x807e9080 - 0x817f0520`, MEM2 `0x90000800 - 0x97dc0000`), `SC`, `NWC24`, `DVD` (`567` disc files, `932` FST entries), `GX` (FIFO at `0x8070C490`), `VI`, `NW4R` (`EF`, `LYT`, `G3D`, `SND`), `KPAD`, `AX`/`DSP` mix worker thread, IPL `font_western.bin` (`6478` bytes), `WPAD`/`MotionPlus` virtual channel 0, `RFL`, and `EGG::ProcessMeter` (`GXEnableBreakPt(0x3B579436)`).
  - *Note on Mii database:* `RFL_DB.dat` is not yet present in `build/out/UserData/NAND/shared2/menu/FaceLib/` (`NANDSafeOpen` warning); WSR uses built-in guest Miis unless a user supplies `RFL_DB.dat` (and optionally `RFL_Res.dat` per `refs/ResortCompiled/scripts/seed_nand.sh`).

---

## Phase 1 Playtest Fixes (Wii Menu Exit, Resize/Letterboxing, Mouse Capture)
- **Wii Menu / Mii Channel Clean Exit (`src/runtime/src/hle/os/os_reset.cpp`):**
  - Selecting "Go to Wii Menu" (e.g. from the "Create a Mii" prompt) previously entered `OSReturnToMenu` -> `__OSReturnToMenu` -> `__OSLaunchMenu` -> unhooked `ESP_GetTicketViews` and crashed (`0x801CF97C` / `func_8026C268` in `base_1797035687_pid428512`).
  - Added fiber-safe `CleanExitToHostMenu` (`ExitForAuroraWindowClose()` in `aurora_events.h`) `PPC_NATIVE_OVERRIDE_VOID` hooks for verified PAL `RZTP01` addresses (`projects/wsr/MAP.txt` & `func_80237A84.cpp`):
    - `0x8004C800` (`OS::ShutdownSystem`)
    - `0x8004C920` (`__OSReturnToMenu`)
    - `0x8004CBB0` (`OSReturnToMenu`)
    - `0x8004CBF0` (`OSReturnToDataManager`)
    - `0x8004CC30` (`OSReturnToSetting`)
    - `0x8004CD10` (`OS::__ReturnToMenuForError`)
    - `0x800483E0` (`__OSLaunchMenu`)
    - `0x80051D70` (`OS::__LaunchTitle`)
  - Replaced `"Mario Kart Wii"` fatal popup strings in `os_reset.cpp` with `"Wii Sports Resort"`, and regenerated `build/generated/build_shards/` via `Translator.Cli emit-build-shards` so `base_dispatch` excludes all 8 overridden addresses (`MATCH_COUNT=0`).
- **Window Resizing & Aspect-Preserving Letterboxing (`src/runtime/include/runtime_config.h`, `src/aurora-main/lib/window.cpp`):**
  - Changed default `force_aspect` template and `ForceAspectEnabled(bool fallback = true)` to `true` so Aurora uses `AURORA_VIEWPORT_16_9` (or `AURORA_VIEWPORT_FIT` for 4:3) and centers/letterboxes inside any window size instead of stretching (`AURORA_VIEWPORT_STRETCH`).
  - Fixed `aurora_window_proc` in `src/aurora-main/lib/window.cpp` to forward `WM_SIZE`/`WM_WINDOWPOSCHANGED` to SDL3's `g_prevWindowProc` before updating `g_nativeClientSize` and flagging `g_nativeResizePending`, preventing race reads on resize; also set `SDL_PROP_WINDOW_CREATE_RESIZABLE_BOOLEAN` explicitly in `create_window()`.
- **Mouse Capture & Letterbox-Aligned Pointer Mapping (`src/runtime/include/resort_wiimote.h`, `src/runtime/src/resort_wiimote_kbm.cpp`, `src/runtime/src/settings_overlay.cpp`):**
  - Added `MouseShouldGrab()` and `ComputePointerViewportRect()` matching Aurora's letterboxed content rect, normalized pointer coordinates `(in.mouseX, in.mouseY)` and post-tilt `SDL_WarpMouseInWindow` against that rect, and wired `SDL_SetWindowMouseRect` + `SDL_SetWindowMouseGrab` in `UpdateCursorAutoHide()` (`settings_overlay.cpp`).
  - Added `F9` / `F10` / `Esc` mouse release (and click-in-window / focus-loss reset) so the cursor cannot escape onto desktop windows or secondary monitors during active play.
- **Verification after Rebuild (`build/win-vulkan` -> `build/out/WiiCompiled.exe`):**
  - *12s Smoke Test (`base_1797037195_pid56436/console.log`):* `RUNNING_AT_12S=True`, zero runtime/dispatch errors, `API: Vulkan`, `force_aspect=true viewportPolicy=16:9 presentAspect=16:9`, updated `[wiimote]` capture banner printed, reached `GXEnableBreakPt(0x3B579436)` (`EGG::ProcessMeter`).
  - *Live Resize Test (`base_1797037228_pid51596/console.log`):* Resized live window via Win32 `MoveWindow` from `1024x576` client to `985x862` (`1000x900` outer); `ALIVE=True`, `Config.toml` persisted `1232x1078`, zero surface/Vulkan errors; `build/out/UserData/Config.toml` restored to clean `1280x720` (`force_aspect = true`, `graphics_api = "vulkan"`).

---

## Default Mii Database (`RFL_DB.dat`) Auto-Seeding
- **Motivation:** Without `RFL_DB.dat`, *Wii Sports Resort* falls back to temporary Guest Miis that cannot save sport progress, skill levels, or stamps, and prompts the user to launch the external Wii Menu / Mii Channel.
- **Implementation (`src/runtime/src/hle/storage/nand_internal.h`, `nand_fs.cpp`, `nand_async.cpp`, `nand_api.cpp`, `nand_isfs.cpp`):**
  - Added `IsFaceLibDatabasePath` and `SeedFaceLibDatabase` (matching `refs/ogws/include/RVLFaceLib/{RFLi_Database.h,RFLi_HiddenDatabase.h,RFLi_Format.h,RFLi_Types.h,RFLi_Config.h}` and `refs/ogws/src/RVLFaceLib/{RFL_Format.c,RFL_Database.c,RFL_DefaultDatabase.c}`).
  - Wired into `NANDSafeOpen_HLE` (read & write paths), `NANDOpen_HLE`, and `IOS_Open`: only creates `/shared2/menu/FaceLib/RFL_DB.dat` (`build/out/UserData/NAND/shared2/menu/FaceLib/RFL_DB.dat`) if it does not already exist on disk (user-supplied `RFL_DB.dat` files are never overwritten).
  - Format & starter Miis: `779,968` bytes (`0xBE6C0`), `RNOD` header (`0x1F1E0` bytes), `RNHD` hidden DB header at `0x1D00` (`head = -1`, `tail = -1`, `10,000` cleared table entries), `isolation = TRUE`, valid `RFLiCalculateCRC` CRC-16 at `0x1F1DE..0x1F1DF`, and 6 persistent user Miis (`Player 1`–`Player 4`, `Mii 5`–`Mii 6`, creator `ViiSports`, non-temporary `createID` `80 01 00 01..06 56 53 52 01..06`) from the 6 `VERSION_RSPE01_01` Nintendo templates in `RFL_DefaultDatabase.c`.
- **Verification after Rebuild (`build/win-vulkan` -> `build/out/WiiCompiled.exe`):**
  - *Fresh NAND 12s Smoke Test (`base_1797037677_pid143860/console.log`):* `RUNNING_AT_12S=True`, `API: Vulkan`, `FaceLibSeed: created default RFL_DB.dat with 6 starter Miis (Player 1-4, Mii 5-6)`, zero `NANDSafeOpen: FAILED to open '...RFL_DB.dat'` or `RFL` errors, reached `EGG::ProcessMeter`. Binary verified at `779,968` bytes with `RNOD`, `RNHD`, `RFLiCalculateCRC == 0`, and slot 0 decoded as `Player 1`.
  - *Second Launch 8s Test (`base_1797037705_pid147784/console.log`):* `RUNNING_AT_8S=True`, `PRESERVED_MTIME=True` (existing `RFL_DB.dat` untouched), zero `FaceLib` warnings, reached `EGG::ProcessMeter`.

---

## Phase 2: OpenXR Vulkan Stereo Bring-Up
- **Custom Pure-Vulkan Dawn DLL (`tools/build_dawn_vulkan.ps1` -> `tools/dawn-vulkan/`):**
  - Built pinned Dawn (`13abc3bc8ea2d3c2050f9e77a12d012108ceee24`, patched via `src/aurora-main/patches/dawn/apply.py`) with `DAWN_ENABLE_D3D12=OFF`, `DAWN_ENABLE_D3D11=OFF`, `TINT_BUILD_HLSL_WRITER=OFF`, `DAWN_ENABLE_VULKAN=ON`.
  - Manifest `tools/dawn-vulkan/aurora-dawn.json`: `AuroraVulkanAbi = 1`, `AuroraFdmAbi = 1`, `DllSha256 = 57fd25bde435acd8b48b3b72ba8dd0767d126a5cd79e4a5f2dc66d8e64a3285d`.
  - Verified all 8 C ABI exports in `build/out/webgpu_dawn.dll` (`9,207,296` bytes): `AuroraDawnVulkanConfigure`, `AuroraDawnVulkanDrain`, `AuroraDawnVulkanGetHandles`, `AuroraDawnVulkanLock`, `AuroraDawnVulkanRelease`, `AuroraDawnVulkanUnlock`, `AuroraDawnVulkanVersion`, `AuroraDawnVulkanWrap`.
- **Pure-Vulkan OpenXR Wiring:**
  - `src/aurora-main/cmake/AuroraDawnProvider.cmake`: forced `DAWN_ENABLE_D3D12 OFF` for Windows prebuilt packages.
  - `src/runtime/CMakeLists.txt`: enabled `MKW_ENABLE_OPENXR=ON` by default (`OpenXR 1.1.61` loader + `vulkan_headers`), re-included `openxr_driving.cpp`, and built `wsr_vr_culling.cpp` with `SKIP_PRECOMPILE_HEADERS ON` and `-fno-fast-math -ffp-contract=off`.
  - `src/runtime/src/vr/openxr_integration.cpp` & `src/runtime/include/runtime_config.h`: pinned `_WIN32` OpenXR backend to `BACKEND_VULKAN` (`XR_KHR_vulkan_enable2`, zero D3D12 LUID path), updated default `world_units_per_meter` from `500.0f` to `10.0f` (WSR RP world scale, matching `refs/ogws/src/Pack/RPSports/RPBowScene/`), and set `kVrFlatRaceIntroDefault = false`.
- **WSR 3D/2D Stereo Policy, Camera View Bridge & Frustum Culling:**
  - `src/runtime/src/vr/wsr_vr_culling.cpp`: natively replaced PAL `RZTP01` `nw4r::math::FRUSTUM::IntersectAABB_Ex` (`0x8013DAA0`, verified in `projects/wsr/MAP.txt` and `func_8013DAA0.cpp`) via `PPC_NATIVE_OVERRIDE`. When `vr.object_culling = false`, returns `FrustumAabbResult::Partial` (`2`) so `nw4r::g3d::ScnObjGather::Add` (`0x8018E6D0`) retains peripheral 3D objects outside the base camera frustum. `emit-build-shards` regenerated (`33,878` shared functions, `0x8013DAA0` excluded from `base_dispatch`).
  - `src/runtime/include/vr/wsr_vr_scene.h` & `src/runtime/src/vr/wsr_vr_policy.cpp` + `src/runtime/src/hle/gx/gx_transform.cpp`: hooked `GX__SetProjection_800399e0` (`0x800399E0`) and `GX__SetProjectionv_80039A50` (`0x80039A50`) -> `WsrVRObserveProjection()` to classify 3D perspective vs 2D orthographic UI frames and snapshot the active `nw4r::g3d::G3DState::GetCameraMtxPtr` (`0x801826D0` -> `0x807C51F4`, index `* 48 + 52`) 3x4 view matrix. `MkwVRFirstPersonCommit()` (`VI_HLE_PresentFrame` in `vi.cpp`) publishes coherent per-frame scene/camera observations (3-frame perspective hold hysteresis) for Aurora stereo eye projection, floating 2D HUD quad (`hud_virtual_screen = true`), and decoupled VR frame interpolation (`MkwVRReadSceneView`, `frame_interpolation_fps = 1`).
- **Build & Phase 2 Smoke Verification (`build/win-vulkan` -> `build/out/WiiCompiled.exe`):**
  - `CMakeCache.txt`: `MKW_ENABLE_OPENXR:BOOL=ON`, `DAWN_ENABLE_D3D12:INTERNAL=OFF`, `DAWN_ENABLE_D3D11:INTERNAL=OFF`, `DAWN_ENABLE_VULKAN:INTERNAL=ON`, `TINT_BUILD_HLSL_WRITER:BOOL=OFF`, `Dawn_DIR=tools/dawn-vulkan/lib/cmake/Dawn`.
  - Built & linked `WiiCompiled.exe` (`105,477,120` bytes) + `webgpu_dawn.dll` (`9,207,296` bytes) with zero `dxcompiler.dll`/`dxil.dll`.
  - *12s Smoke Test (`base_1797039434_pid578844/console.log`, `[vr]` configured in `Config.toml`):* `RUNNING_AT_12S=True`, logged `vr_enabled=true vr_required=false`, `[vr] object culling off`, OpenXR loader queried system runtime and fell back gracefully when no headset was attached (`xrGetSystem failed: XR_ERROR_FORM_FACTOR_UNAVAILABLE`, zero Dawn ABI errors), initialized `API: Vulkan`, compiled/loaded `598` pipelines, and reached `EGG::ProcessMeter`.
- **Phase 2 Playtest Fixes (OpenXR Controllers + MotionPlus Bridge & Settings Panel Swapchain Race):**
  - `src/runtime/include/vr/openxr_wii_remote.h` & `src/runtime/src/vr/openxr_input.cpp`: Extended `OpenXRWiiRemoteSample` with `orientation`, `orientation_valid`, `angular_velocity`, `angular_velocity_valid`, `recenter`, and `timestamp_ns`. `OpenXRInput::PublishWiiRemote()` now queries `XrSpaceVelocity` (`XR_SPACE_VELOCITY_ANGULAR_VALID_BIT`) on aim/grip spaces, transforms angular velocity from `AppSpace` to controller body frame via `Rotate(Conjugate(aims[1].orientation), omega)`, publishes right-controller aim quaternion and right thumbstick-click `recenter` (cleared when settings panel withholds input).
  - `src/runtime/src/resort_wiimote_kbm.cpp`: Wired `OpenXRReadWiiRemote` into `StepLive()` -> `StepOpenXR()` for `KPADReadEx_HLE` (`0x800CB890`) / `KPADGetUnifiedWpadStatus_HLE` (`0x800CD620`) / `ProcessMotionPlus()` (`0x800CFCB0`). Feeds OpenXR IR pointer, horizon roll, orientation (`Mat3FromQuat`), body-frame angular velocity (with `AngularVelocity` delta fallback), KPAD accelerometer, left-stick D-pad fallback, and `0x800CE180` (`KPADResetMpls`) recenter trigger on rising edge; disables desktop cursor capture in `CursorShouldHide()` when OpenXR Touch input is active.
  - `src/runtime/src/vr/openxr_vulkan_win32.cpp` & `src/runtime/src/vr/openxr_vulkan_direct.cpp`: Pre-create the settings panel swapchains (`EnsurePanelSwapchains()`) during `BindAurora()` before Dawn's async queue worker begins submitting frames, avoiding the mid-session `xrCreateSwapchain` / `vkQueueSubmit` `VK_ERROR_DEVICE_LOST` race observed in `base_1797040068_pid44296`.
  - *Verification (`build/win-vulkan` -> `build/out/WiiCompiled.exe`, `105,485,824` bytes; 10s smoke test `base_1797040821_pid140660/console.log`):* Clean incremental build, `ALIVE_AT_10S=True`, zero `Stale generated indirect dispatch winner` or crashes, initialized Vulkan (`NVIDIA GeForce RTX 3080 Ti`), `KPAD`, and reached `EGG::ProcessMeter`. (Headset live verification of OpenXR Touch controls & artifact triage pending Phase 2 re-test.)
- **Phase 2 Polish (Auto-Active OpenXR Controllers & Stereo EFB Artifact Fix):**
  - `src/runtime/src/resort_wiimote_kbm.cpp`: Updated `VirtualRemoteActive(0)` to check `OpenXRWiiRemoteActive()` before `!WiiRemoteInput::IsRemoteChannel(0)` so OpenXR Touch controllers activate on channel 0 automatically without needing manual unassign/reassign in controller settings.
  - `src/aurora-main/lib/gfx/common.cpp`: In immersive stereo eye replay (`CommandType::Draw` -> `ShaderType::GX`), skipped orthographic `nativeEfbEffect` quads (`!draw.gx.uniformReplayLayout.perspective && draw.gx.uniformReplayLayout.nativeEfbEffect`) when rendering stereo eyes (`overrideTarget && invocation.stereoEye < AURORA_STEREO_EYE_COUNT`), eliminating the misaligned mono EFB post-effect overlay in the bottom-right quadrant (`media_1797041732217_98c3e250.jpg`, `media_1797041732220_c59663eb.jpg`) while preserving all 3D perspective draws and floating 2D HUD elements.
  - *Verification (`base_1797041900_pid231640/console.log`):* Clean build + 10s desktop smoke test (`ALIVE_AT_10S=True`, reached `EGG::ProcessMeter`). Ready for Phase 2 headset sign-off before Phase 3 per-sport cameras & controls.
- **Scene-Gated Immersive VR Stereo (`EGG::SceneManager::createScene`, `0x801C373C`):**
  - `projects/wsr/recomp.yml`: Added `entry_observer` (`MkwVRObserveTranslatedFunctionEntry` from `vr/mkw_vr_instrumentation.h`) on `0x801C373C` (`EGG::SceneManager::createScene`, verified in `projects/wsr/MAP.txt` and `build/generated/functions/func_801C373C.cpp`). Re-translated (`34,255` functions, `14` updated) and regenerated `build/generated/build_shards/` (`33,878` shared functions).
  - `src/runtime/include/runtime_config.h`: Added `[vr] immersive_scenes = [...]` (`VrImmersiveScenes()`, default empty).
  - `src/runtime/include/vr/wsr_vr_scene.h`, `src/runtime/src/vr/wsr_vr_stubs.cpp`, `src/runtime/src/vr/wsr_vr_policy.cpp`: Observed `r4` (`scene id`) on `0x801C373C` via `WsrVRObserveSceneCreate(id)`, logging `[wsr-vr] createScene id=%d` and `[wsr-vr] scene %d -> immersive|virtual-screen`. Gated `SelectPresentation()` / `SelectStablePresentation()` so unmapped/menu scenes (e.g., Title / Mii Character Select) stay on the flat floating virtual screen instead of partial stereo, while allow-listed `[vr] immersive_scenes` enable full 3D stereo.
  - *Verification (`base_1797072491_pid500456/console.log`):* Clean build + 10s smoke test (`ALIVE_AT_10S=True`, zero `Stale generated indirect dispatch winner`), logged `[wsr-vr] createScene id=0`, `[wsr-vr] scene 0 -> virtual-screen`, and reached `EGG::ProcessMeter`. Ready for user scene-ID mapping run before Phase 3 per-sport cameras & controls.
- **Verified PAL `RZTP01` Scene IDs & Sport-Only Immersive Stereo (`base_1797074916_pid239788/console.log`):**
  - Mapped `EGG::SceneManager::createScene` (`0x801C373C`) IDs from live headset run: `0` = Boot/Health, `1` = Title/Island, `2` = Sport Select, `3` = Mii/Character Select, `4` = Swordplay, `9` = Bowling.
  - Updated `IsSceneImmersiveAllowed()` in `src/runtime/src/vr/wsr_vr_policy.cpp` so when `[vr] immersive_scenes` is unset/empty, scenes `0..3` stay on the flat virtual screen and sport scenes (`id >= 4`) automatically enter full 3D stereo.
- **Title/Sport-Select VR Restoration & Split-Viewport Fallback (`src/runtime/src/vr/wsr_vr_policy.cpp`):**
  - Updated `IsSceneImmersiveAllowed()` default to `id > 0 && id != 3` so Boot (`0`) and Mii/Character Select (`3`) stay flat while Title/Island (`1`), Sport Select (`2`), Swordplay (`4`), Bowling (`9`), and other sports run in full 3D stereo.
  - Updated `WsrVRObserveProjection()` / `MkwVRFirstPersonCommit()` to require full-frame perspective viewports (`>= 560x400`) for `saw_main_perspective`, and detect partial/split-screen perspective viewports (`200..559` x `200..399`, e.g., Swordplay `VS.` intro, `media_1797076047216_5b51a8ce.jpg`) as `saw_split_perspective`, automatically dropping that frame to `VRSceneMode::FrontEnd` (flat virtual screen) ONLY when there is no full-frame perspective draw in the same frame (`splitOnly = saw_split_perspective && !saw_main_perspective`), keeping Bowling, Title, and Sport Select in 3D stereo despite offscreen/pin-cam passes.

---

## Phase 3: First-Person Camera Anchors & Per-Sport Controls
- **Flat-Screen Menu Return (`src/runtime/src/vr/wsr_vr_policy.cpp`):**
  - Set `IsSceneImmersiveAllowed()` default back to `id >= 4`, keeping Boot (`0`), Title (`1`), Sport Select (`2`), and Mii Select (`3`) on the flat floating virtual screen (`media_1797077054387_b6fc3c5d.jpg`, `media_1797077054394_afd32590.jpg` showed horizon/overlay issues on Title/Sport Select) while Swordplay (`4`), Bowling (`9`), and all other sports (`>= 4`) enter immersive 3D stereo.
- **Horizon-Leveled First-Person Anchors (`src/runtime/src/vr/wsr_vr_policy.cpp`, `src/runtime/src/vr/wsr_vr_stubs.cpp`):**
  - Replaced `MkwVRFirstPersonGetAnchor()`, `MkwVRInRace()`, `MkwVRCameraSwitchAvailable()`, `MkwVRSelectedCameraMode()`, `MkwVRGetCameraMode()`, and `MkwVRSetCameraMode()` stubs with WSR implementations (default `CameraMode::FirstPerson` in sports, toggleable live via Right Thumbstick Click).
  - Levels `anchor_from_scene` against world up (`u_scene = (V[1], V[5], V[9])` from active `nw4r::g3d::G3DState::GetCameraMtxPtr`) using `YawOnly` orthonormalization and applies per-sport eye offsets scaled by `world_units_per_meter`: Swordplay (`id=4`, `forward=1.80m, up=0.05m`), Bowling (`id=9`, `forward=1.50m, up=0.10m`), default (`forward=1.00m`).
- **Per-Sport Quest Touch Controls (`src/runtime/include/vr/openxr_wii_remote.h`, `src/runtime/src/vr/openxr_input.cpp`, `src/runtime/src/resort_wiimote_kbm.cpp`):**
  - Published `right_grip` (`squeeze > 0.5`) and `right_b` (`secondary`) in `OpenXRWiiRemoteSample`.
  - Swordplay (`4`) & Bowling (`9`): Right Grip OR Right Trigger -> `WPAD B` (Swordplay Guard / Bowling Ball Grip-and-Release); Right `B` -> MotionPlus Recenter (`KPADResetMpls`, `0x800CE180`); Right Thumbstick Click -> First-Person / Game Camera toggle; Left Stick -> Bowling Aim / Menu D-Pad; Right `A` -> `A`; Right Stick Up/Down -> `1`/`2`; Left `X` / Menu -> `+`.
  - *Verification (`base_1797077338_pid505952/console.log`):* Clean incremental build + 10s desktop smoke test (`ALIVE_AT_10S=True`, `[wsr-vr] scene 0 -> virtual-screen`, reached `EGG::ProcessMeter`) staged at `build/out/WiiCompiled.exe`. Ready for human playtest gate on Swordplay & Bowling.
- **Direct 6DoF Pose + Velocity & Swordplay `VS.` Split-Screen Fix:**
  - `src/runtime/src/vr/wsr_vr_policy.cpp`: In `MkwVRFirstPersonCommit()`, `forceFlatSplit = g_policy.saw_split_perspective && (sceneId == 4 || !g_policy.saw_main_perspective)` forces Swordplay (`id=4`) split-screen `VS.` intros cleanly onto the flat virtual screen even if a background pass uses a full viewport, while keeping Bowling (`id=9`) in 3D stereo despite its pin-cam sub-viewport.
  - `src/runtime/include/vr/openxr_wii_remote.h`, `src/runtime/src/vr/openxr_input.cpp`, `src/runtime/src/resort_wiimote_kbm.cpp`: Published right-hand 6DoF `position` and `linear_velocity` from `XrSpaceVelocity`. Replaced legacy 3DoF MotionPlus gyro integration (`ProcessMotionPlus` bypassed, `s.sdkMpls = false`) with direct, drift-free 6DoF orientation (`targetR = Mul(RotY(openxrRefYaw), rawR)` -> `WiiDir` -> `kMplsDirX/Y/Z`) anchored to a recenterable room-forward heading (`Right B` recenter), plus direct 6DoF linear hand velocity blended into `s.acc` for Swordplay slashes/thrusts (`vBody`) and Bowling swings (`-vRel.z`).
- **Sport World-Scale & `ScnMdl` Node Instrumentation (`nw4r::g3d::ScnMdlSimple::ScnMdlSmpl_CalcPosture`, `0x8018F6C0`):**
  - Added `0x8018F6C0` to `entry_observer` in `projects/wsr/recomp.yml` and re-translated (`34,255` functions, `1` updated) + regenerated shards (`33,878` shared functions).
  - `src/runtime/include/vr/wsr_vr_scene.h`, `src/runtime/src/vr/wsr_vr_stubs.cpp`, `src/runtime/src/vr/wsr_vr_policy.cpp`: Implemented `WsrVRObserveScnMdlPosture(uint32_t scnMdlAddr)` to log unique sport `ScnMdl` names (`ResMdl + 0x3C`), world positions (`mMtxArray[MTX_WORLD]` `+0x48/+0x58/+0x68`), bounding-box heights (`volume_max.y - volume_min.y`), and active camera world position `camPos` once per sport scene (`id >= 4`) to measure true 1:1 world scale and locate player Mii/sword nodes.
- **Verified 1:1 World Scale (`base_1797078532_pid621888/console.log`):**
  - Measured Swordplay (`id=4`) Miis (`bboxH=1.65` units) and swords (`bboxH=0.78` units), confirming Swordplay uses `1.0` world units/meter (`Config.toml` / `VrWorldUnitsPerMeter` fallback changed from `10.0` to `1.0`), while Bowling (`id=9`, `RPBowGlobalLaneManager.cpp` lane spacing `16.1..17.6`) uses `10.0` units/meter.
  - Updated `MkwVRFirstPersonGetAnchor()` in `wsr_vr_policy.cpp` to set `anchor.cockpit = true` and `anchor.units_per_meter` per sport (`1.0f` for Swordplay with `forward=1.60m, up=0.10m`; `10.0f` for Bowling with `forward=1.50m, up=0.10m`), propagating true life-sized scale through `vi.cpp` (`PublishVrSceneAnchor()`). Quieted `WsrVRObserveScnMdlPosture()` after capture.

- **World-Locked Swordplay VR Rig (`src/runtime/src/vr/wsr_vr_policy.cpp`, `src/runtime/include/vr/wsr_vr_scene.h`, `src/runtime/src/resort_wiimote_kbm.cpp`):**
  - Replaced Swordplay's camera-relative offset with a persistent world-locked VR rig (`PolicyState::SwordplayRig`) computed via `V_vr * InvertRigidMtx34(V_game)` so random game camera orbits, swoops, and idle bobbing are completely cancelled.
  - Rig latches starting stance/yaw on round entry (re-latched after `VS.` split-screen intro, scene change, or `Right B` recenter via `WsrVRRecenterSwordplayRig()`), and moves only via Left Thumbstick locomotion (`2.2 m/s`, D-pad disabled in `sceneId == 4`) or backward knockback impulses (`0.04m..1.50m`) when hit.
  - *Verification (`base_1797079338_pid317620/console.log`):* Clean build + 10s desktop smoke test (`ALIVE_AT_10S=True`, `[wsr-vr] scene 0 -> virtual-screen`, reached `EGG::ProcessMeter`). Ready for human playtest gate on Swordplay rig stability, locomotion, and 1:1 sword tracking next.
  - **Settle-Before-Lock & Smooth Locomotion Fix (`wsr_vr_policy.cpp`, `openxr_wii_remote.h`, `openxr_input.cpp`):**
    - Waits for 15 calm camera frames (`camSpeed < 0.5f`) after the Swordplay intro swoop (`media_1797079575052_8dd3e443.jpg` showed latching during the low intro swoop) before locking `SwordplayRig` at Mii eye level (`+0.25m` Y, `+1.60m` forward).
    - Added `right_stick` to `OpenXRWiiRemoteSample` for smooth yaw turning (`Right Thumbstick Left/Right`, `1.8 rad/s`) alongside Left Thumbstick smooth locomotion (`3.5 m/s`) and hit knockback tracking.
  - **First-Valid Gameplay Camera Capture Fix (`wsr_vr_policy.cpp`):**
    - `TryReadActiveG3dCameraView()` now rejects zeroed/identity (`|t|^2 < 1e-4`) and far skybox (`|camPos| > 400`) matrices, and `WsrVRObserveProjection()` captures only the first valid gameplay camera per frame (`captured_cam_this_frame`), preventing late identity effect draws from resetting `SwordplayRig` to floor level `(0, 0.25, -1.60)` (`base_1797079846_pid648232/console.log`).
  - **Mii-Anchored Swordplay VR Rig & Mii/Sword Synchronization (`wsr_vr_policy.cpp`, `wsr_vr_scene.h`, `wsr_vr_stubs.cpp`):**
    - `WsrVRObserveScnMdlPosture(scnMdlAddr, parentMtxAddr)` (`0x8018F6C0`) resolves Player 1's Mii (`bboxH` `1.20..2.20`, closest to gameplay camera), opponent Mii (`oppPos`), and Player 1's sword (`bboxH` `0.55..1.05`) in world space, measuring exact `p1ScaleY`.
    - `MkwVRFirstPersonGetAnchor()` anchors headset eye height directly at `p1Pos.y + 1.45 * p1ScaleY` facing `oppPos` (`baseYaw`), hides Player 1's own Mii body via `SCNOBJFLAG_DISABLE_DRAW` (`+0xCC`), and moves both the VR view and Player 1 Mii + sword transforms (`MTX_LOCAL` `+0x18/+0x38`) via Left Thumbstick smooth locomotion (`3.0 * scaleY m/s`) and Right Thumbstick smooth yaw (`1.8 rad/s`).
  - **Bird Exclusion, Root Bone Fallback & Latched P1 Mii (`wsr_vr_policy.cpp`):**
    - Tightened Mii filter to `bboxH` `1.55..1.75` (excluding `2.04` flying seagulls `0x81041C40` / `0x81043940` seen in `base_1797080601_pid453532`), falls back to `mpWorldMtxArray[0]` (`ScnMdlSimple + 0xEC`) when `localMtx` translation is `(0,0,0)`, rejects origin/far template models, and latches `p1MdlAddr` once per round so the VR camera stays locked on Player 1 without teleporting.
  - **One-Shot Latched Facing (`wsr_vr_policy.cpp`):**
    - `baseYaw` is now latched once per round (`hasBaseYaw`) rather than recomputed every frame from `oppPos - p1Pos` (which spun the view when adjacent Player 1 Mii meshes `0x80F9CFE0` / `0x80FA0140` were paired in `base_1797081069_pid42212`). Widened opponent separation threshold to `2.0 * scaleY` with ring-center fallback.
  - **Faster Locomotion, Instant 45° Snap-Turn & 1:1 6DoF Sword Attachment (`projects/wsr/recomp.yml`, `src/runtime/include/vr/openxr_driving.h`, `src/runtime/src/vr/openxr_input.cpp`, `src/runtime/include/vr/wsr_vr_scene.h`, `src/runtime/src/vr/wsr_vr_stubs.cpp`, `src/runtime/src/vr/wsr_vr_policy.cpp`, `src/runtime/src/resort_wiimote_kbm.cpp`):**
    - Added `entry_observer` on PAL `RZTP01` `nw4r::g3d::ScnMdlSimple::ScnMdlSmpl_G3DPROC_CALC_VIEW` (`0x8018F960`, re-translated `34,255` functions + `emit-build-shards` `33,878` shared / `72` shards) routing to `WsrVRObserveScnMdlCalcView(scnMdlAddr)`.
    - Verified `ResMdlData` offsets against `func_8018F520.cpp` and `func_80191230.cpp` (`+0x48` model name offset, `+0x6E` `is_valid_volume`, `+0x74..+0x7C` `volume_min`, `+0x80..+0x88` `volume_max`, `mpWorldMtxArray` at `ScnMdlSimple + 0xEC`, `mNumViewMtx` at `+0x102`, `mFlagScnMdlSimple` at `+0x104`).
    - Published OpenXR right-controller `seat_from_aim` / `aim_valid` in `DrivingHand` via `OpenXRInput::UpdateDriving()`.
    - Increased Swordplay Left Thumbstick speed (`3.0f` -> `10.0f * rigUnitsPerMeter`), replaced smooth yaw with instant ±45° snap-turn on Right Thumbstick (`|rx| > 0.65f` with `< 0.30f` hysteresis), hid all Player 1 Mii/armor sub-meshes within `1.5 * scaleY` in `WsrVRObserveScnMdlPosture()`, latched Player 1 sword `ScnMdl` nodes (`p1Swords`) in `WsrVRObserveScnMdlCalcView()`, and wrote the 1:1 OpenXR hand world matrix `vVrInv * seatFromHand * gripFromModel` (with `det = +1` axis alignment and rigid/uniform-scale child bone propagation) directly into `mpWorldMtxArray` + `MTX_WORLD` (`+0x3C`).
    - Synchronized KPAD MotionPlus `refRot` in `StepOpenXR()` with `WsrVRSwordplayYawOffset()` during `sceneId == 4`.
    - *Verification (`build/win-vulkan` -> `build/out/WiiCompiled.exe`, `105,577,984` bytes):* Clean incremental build (`0` warnings/errors) and 10s desktop smoke test (`ALIVE_AT_10S=True`, no crashes). Ready for headset Swordplay playtest gate.
  - **Inlined `ScnMdlSimple::G3dProc` CalcView Hook, Auto-Movement Removal & Verified `WS2_swf_sword` Axis/Scale (`projects/wsr/recomp.yml`, `src/runtime/src/vr/wsr_vr_stubs.cpp`, `src/runtime/src/vr/wsr_vr_policy.cpp`):**
    - Verified in `func_8018FCD0.cpp` / `func_801930C0.cpp` that Swordplay sword models call `ScnMdlSimple::G3dProc` (`0x8018FCD0`) with `r4 = 4` (`G3DPROC_CALC_VIEW` inlined inside `func_8018FCD0.cpp` instead of calling `0x8018F960`). Added `0x8018FCD0` to `entry_observer` (`recomp.yml`, re-translated `34,255` functions + `emit-build-shards` `33,878` shared / `72` shards) and dispatched `address == 0x8018FCD0u && context->gpr[4] == 4u` to `WsrVRObserveScnMdlCalcView()`.
    - Verified `Common.carc` `WS2_swf_sword` / `WS2_swf_sword_gray` `MDL0` rev-11 headers (`validVol = 0`, `min = (-0.83, -0.78, -1.47)`, `max = (+0.83, +0.87, +8.87)` -> `10.34` world units long along `+Z`, duelist spacing `46.35` units -> `10.0` world units/m).
    - Replaced default `+Y` sword axis with `+Z -> -Z` (`180°` about `+Y`, `det = +1`), matched `"WS2_swf_sword"` by `ResMdlData` name (`+0x48`), widened P1 sword latch radius (`25.0f` units) and P1 Mii sub-mesh hide radius (`12.0f` units), set Swordplay `rigUnitsPerMeter = 10.0f * clamp(p1ScaleY, 0.5, 5.0)`, and added one-shot `[wsr-vr] swordplay 1:1 sword override active` diagnostic logging.
    - Removed game auto-movement from the VR camera by latching `p1Origin` once per round and computing `eyePos = p1Origin + walkOffset + (0, 1.5, 0)` with Left Thumbstick movement at `3.5 * rigUnitsPerMeter` (`3.5 m/s`).
    - *Verification (`build/win-vulkan` -> `build/out/WiiCompiled.exe`, `105,579,008` bytes; 10s smoke test `base_1797099459_pid341856/console.log`):* Clean build, `ALIVE_AT_10S=True`, `API: Vulkan`, `[wsr-vr] scene 0 -> virtual-screen`, reached `EGG::ProcessMeter`. Ready for Swordplay headset playtest.
  - **Engine-Level Swordplay Mii Locomotion & 1:1 6DoF Sword Override (`projects/wsr/recomp.yml`, `src/runtime/src/vr/openxr_input.cpp`, `src/runtime/include/vr/wsr_vr_scene.h`, `src/runtime/src/vr/wsr_vr_stubs.cpp`, `src/runtime/src/vr/wsr_vr_policy.cpp`, `src/runtime/src/resort_wiimote_kbm.cpp`):**
    - Replaced `0x8018F960` / `0x8018FCD0` observers with verified PAL `RZTP01` Swordplay game-logic entry points: `0x805F4290` (`Sp2::Swf::Fighter::calc`), `0x80605000` (`Sp2::Swf::FighterStagePos::getWorldPos`), and `0x80643F08` (`RPGrpModelG3d::SetMtx`). Re-translated (`34,255` functions) and regenerated `build/generated/build_shards/` (`33,878` shared functions across `72` shards).
    - `WsrVRObserveSwfFighterCalc()` reads verified `Fighter` pointers (`+100` model wrapper, `+108` stage pos, `+128` physics; `playerIdx == *(model + 204)`, sword wrappers at `model + 64/68/72`).
    - `WsrVRObserveSwfStagePos()` latches `p1Origin` from `StagePos + 12/16/20`, computes `targetX/targetZ = p1Origin + walkOffset + RotY(yaw) * seat_from_head` (enabled unconditionally in `OpenXRInput::UpdateDriving()`), writes `StagePos + 12/+20`, and zeros the game's auto-step offset (`+60/+64/+68`) whenever grounded (`*(physics + 16) == 0`).
    - `WsrVRObserveModelSetMtx()` intercepts `RPGrpModelG3d::SetMtx` (`0x80643F08`) for Player 1's active sword wrapper (`+64/+68/+72`) and writes `vVrInv * seatFromHand * kSwordGripFromModel` (`+Z -> -Z`, `det = +1`) preserving native `origScale`.
    - Updated `MkwVRFirstPersonGetAnchor()` eye offset to `+12.0f` above `FighterStagePos` feet (`1.2 m` at `10.0` u/m) and locked `StepOpenXR()` `gyro` in `sceneId == 4` to `AngularVelocity(r.prevR, targetR, dt)` to eliminate KPAD MotionPlus drift.
    - *Verification (`build/win-vulkan` -> `build/out/WiiCompiled.exe`, `105,573,888` bytes; 10s smoke test `base_1797100875_pid612140/console.log`):* Clean build, `ALIVE_AT_10S=True`, `API: Vulkan`, `[wsr-vr] scene 0 -> virtual-screen`, reached `EGG::ProcessMeter`. Ready for Swordplay headset playtest.
  - **Swordplay Fighter 0 vs Fighter 1 Binding Fix (`src/runtime/src/vr/wsr_vr_policy.cpp`):**
    - Live run (`base_1797102049_pid103356/console.log`) showed both Duel fighters read `0` at `modelAddr + 204u`, causing Fighter 1 (Mike at `Z = +43.00`, higher address) to overwrite Fighter 0 (Player 1 at `Z = -43.00`, lower address).
    - Updated `WsrVRObserveSwfFighterCalc()` to distinguish fighters by `fighterAddr` with Player 1 = lower address (moving any prior higher address into `oppFighterAddr` / `oppStagePosAddr`) and gated the one-shot `[wsr-vr] swordplay P1 Fighter=...` log on `VRPresentationMode::ImmersiveRace`.
    - *Verification (`build/win-vulkan` -> `build/out/WiiCompiled.exe`, `105,573,888` bytes; 10s smoke test `base_1797102309_pid225096/console.log`):* Clean build, `ALIVE_AT_10S=True`, `API: Vulkan`, `[wsr-vr] scene 0 -> virtual-screen`, reached `EGG::ProcessMeter`. Ready for Swordplay headset playtest.
  - **Swordplay Player 1 vs Opponent Swap Fix (`src/runtime/src/vr/wsr_vr_policy.cpp`):**
    - Confirmed in `base_1797102457_pid646420/console.log` that `0x80EC6E78` (`Swords=(0x80FA5110, 0x80FA5C6C)`, `stageOrigin=(0.00, 0.00, 43.00)`) is the opponent, whereas Player 1 owns the lower-addressed sword wrapper (`0x80F9B...`) at `Z = -43.00`.
    - Updated `WsrVRObserveSwfFighterCalc()` to select the fighter with the smaller sword wrapper (`sword0Addr < rig.p1Sword0Addr`, fallback `fighterAddr > rig.p1FighterAddr`) as Player 1 and demote any prior higher-sword fighter into `oppFighterAddr`/`oppStagePosAddr`/`oppPos`, and gated `[wsr-vr] swordplay P1 stageOrigin=...` on `VRPresentationMode::ImmersiveRace`.
    - *Verification (`build/win-vulkan` -> `build/out/WiiCompiled.exe`, `105,574,400` bytes; 10s smoke test `base_1797102712_pid268756/console.log`):* Clean build, `ALIVE_AT_10S=True`, `API: Vulkan`, `[wsr-vr] scene 0 -> virtual-screen`, reached `EGG::ProcessMeter`. Ready for Swordplay headset playtest.
  - **Swordplay 1:1 VR Hitbox & Opponent Hit Knockback (`projects/wsr/recomp.yml`, `src/runtime/include/vr/wsr_vr_scene.h`, `src/runtime/src/vr/wsr_vr_stubs.cpp`, `src/runtime/src/vr/wsr_vr_policy.cpp`):**
    - Verified from PAL `RZTP01` (`func_805F4A40.cpp`, `func_80602768.cpp`, `func_80601240.cpp`, `func_80600EC8.cpp`, `func_806055C0.cpp`, `func_80601120.cpp`, `func_805F2FC8.cpp`):
      - `Sp2::Swf::FighterSwordCol` (`*(Fighter + 116)`) stores the authoritative combat sword hilt (`+12..20` input -> `+60..68` current -> `+108..155` prev) and column-major `MTX33` (`+24..56` input -> `+72..107` current).
      - `Sp2::Swf::FighterSwordMotion` (`*(Fighter + 120)`) gates hit/clash collision via swing flag `+260 == 1` and active swing speed/timer `+292 > threshold`.
      - `Sp2::Swf::FighterMove` (`*(Fighter + 112)`) stores authoritative arena stage XZ at `+12/+20`, copied to `FighterStagePos` in `func_805F4A40.cpp`.
    - Added 2 verified entry observers in `projects/wsr/recomp.yml`: `0x80602768` (`Sp2::Swf::FighterSwordCol::update`) and `0x805F2FC8` (`Sp2::Swf::Fighter::onHit`), re-translated (`34,255` functions, `2` updated), and regenerated `build/generated/build_shards/` (`72` shards).
    - `WsrVRObserveSwfSwordColUpdate()` writes the 1:1 OpenXR sword hilt position and column-major `MTX33` directly into Player 1's `FighterSwordCol` (`+12..56`) prior to `0x80602768` angular-velocity/history integration, and sets `FighterSwordMotion +260/+292` when tip displacement `>= 0.16` u/tick (`WS2_swf_sword` `max.z = +8.87`) while not blocking (`!right_grip && !(hold & kButtonB)`).
    - `WsrVRObserveSwfFighterHit()` arms a 32-frame knockback window when Player 1 is struck; `WsrVRObserveSwfStagePos()` measures per-frame knockback delta from `FighterMove +12/+20` (filtering large teleports `< 100.0` u²), adds it into `p1Origin` so both the VR camera and Player 1's Mii recoil, keeps `FighterMove +12/+20` synced when grounded, and resets origin after ring-out recovery.
    - *Verification (`build/win-vulkan` -> `build/out/WiiCompiled.exe`, `105,577,472` bytes; 10s smoke test `base_1797104140_pid430816/console.log`):* Clean build, `ALIVE_AT_10S=True`, `API: Vulkan`, `[wsr-vr] scene 0 -> virtual-screen`, reached `EGG::ProcessMeter`. Ready for Swordplay headset playtest.
  - **Swordplay Ring-Out Detection, Falling Physics Camera & Platform Rim Clamp (`src/runtime/src/vr/wsr_vr_policy.cpp`):**
    - Verified from PAL `RZTP01` (`func_8062B7C4.cpp` `FighterMoveDuel::isRingOut`, `func_8062BA54.cpp`, `func_805FE868.cpp` `FighterMove::onHit`, `func_805F4290.cpp`):
      - `FighterMove` (`*(Fighter + 112)`) tracks arena coordinates at `+12/+20` (`mPos`), `+72/+80`, `+84/+92`, and `+112/+120` (checked by `FighterMoveDuel::isRingOut` when `*(move + 164) == 1`), plus the Duel ring radius at `*(move + 168)`.
      - When knocked off (`*(physics + 16) != 0`), `Fighter::calc` (`0x805F4290`) skips `FighterStagePos::getWorldPos` (`0x80605000`) and integrates falling world position at `*(physics + 528..536)`.
    - `WsrVRObserveSwfFighterCalc()` now reads `*(move + 168)` into `ringRadius`, tracks `isKnockedOff` (`*(physics + 16) != 0`), captures falling position `*(physics + 528..536)` into `p1FallPos`, and resets origin/walk state when returning from a ring-out.
    - `WsrVRObserveSwfStagePos()` syncs `FighterMove +72/+80`, `+84/+92`, and `+112/+120` alongside `+12/+20` when grounded and outside knockback (`knockbackFrames == 0`) so ring-out checks see Player 1's actual VR arena position without disturbing active knockback interpolation.
    - `MkwVRFirstPersonGetAnchor()` follows `p1FallPos` (`+4.0` u Y) when `isKnockedOff` so the camera falls into the water cleanly, and clamps voluntary thumbstick walking within `ringRadius - 2.0` u while leaving knockback free to push Player 1 over the edge.
    - *Verification (`build/win-vulkan` -> `build/out/WiiCompiled.exe`, `105,577,984` bytes; 10s smoke test `base_1797104802_pid84776/console.log`):* Clean build, `ALIVE_AT_10S=True`, `API: Vulkan`, `[wsr-vr] scene 0 -> virtual-screen`, reached `EGG::ProcessMeter`. Ready for Swordplay headset playtest.
  - **Swordplay Level-3 Finishing Hit Power & Non-Rubber-Banding Rim Guard (`src/runtime/src/vr/wsr_vr_policy.cpp`):**
    - Verified from PAL `RZTP01` (`func_80601070.cpp`, `func_8062B7C4.cpp`, `main.dol`):
      - `FighterMoveDuel::isRingOut` (`0x8062B7C4`) requires `hitStrength >= 3`, computed by `0x80601070` from `*( *(Fighter + 104) + 60 )` (`swingPower`) against `main.dol` thresholds `8.0f` (`0x806F3F5C`, level 2) and `13.0f` (`0x806F3F60`, level 3 / ring-out).
    - `WsrVRObserveSwfFighterCalc()` latches `p1InputAddr = *(fighter + 104)` and resets `vrSwingPower` on init/swap.
    - `WsrVRObserveSwfSwordColUpdate()` computes peak-hold decaying `vrSwingPower = min(30.0f, max(vrSwingPower * 0.88f, tipDelta * 36.0f))` from 6DoF blade-tip displacement (`>= 0.16` u/tick) when not guarding, and writes it to `*(p1InputAddr + 60)` so real VR swings reach Level 3 (`>= 13.0f`) to knock opponents off the platform.
    - `MkwVRFirstPersonGetAnchor()` replaces unconditional radial clamping with an outward-only guard on thumbstick input (`newDist > ringRadius - 1.0f && newDist > oldDist`), preventing voluntary walk-offs without ever snapping or rubber-banding Player 1 back inward when knocked near or past the edge.
    - *Verification (`build/win-vulkan` -> `build/out/WiiCompiled.exe`, `105,578,496` bytes; 10s smoke test `base_1797105406_pid449084/console.log`):* Clean build, `ALIVE_AT_10S=True`, `API: Vulkan`, `[wsr-vr] scene 0 -> virtual-screen`, reached `EGG::ProcessMeter`. Ready for Swordplay headset playtest.
  - **Swordplay Hit-Latch Auto-Reset & Buttonless 6DoF Blocking (`src/runtime/src/vr/wsr_vr_policy.cpp`):**
    - Verified from PAL `RZTP01` (`func_80601240.cpp`, `func_80601028.cpp`, `func_805F2FC8.cpp`):
      - `func_80601240` latches `*(swordCol + 236) = 1 or 2` and `*(swordCol + 240) = defenderFighter` after a hit/clash until MotionPlus swing-end (`0x80601028`) resets them, dropping rapid follow-up 6DoF swings.
      - `func_80601240:565-633` invokes full 3D blade-vs-blade block/parry (`0x80600EC8` + `0x805F362C`/`0x805F3578`) whenever defender `*(input + 12) != 0` and `(*(fighter + 28) & 128) != 0`.
    - `WsrVRObserveSwfSwordColUpdate()` now auto-clears `*(swordCol + 236/+240)` after a 10-frame (`~167` ms) single-swing debounce (or sooner when `tipDelta < 0.08` u) so rapid swings consistently register, keeps `swordMotion +260/+292` and `input +60` energized through swing follow-through (`isAttacking = !manualGuard && (tipDelta >= 0.14f || swingPower >= 6.5f)`), and automatically enables `*(input + 12) = 1` and `*(fighter + 28) |= 128` whenever the sword is held steady (`!isAttacking`) for buttonless angle-based blocking.
    - *Verification (`build/win-vulkan` -> `build/out/WiiCompiled.exe`, `105,579,008` bytes; 10s smoke test `base_1797106416_pid175516/console.log`):* Clean build, `ALIVE_AT_10S=True`, `API: Vulkan`, `[wsr-vr] scene 0 -> virtual-screen`, reached `EGG::ProcessMeter`. Ready for Swordplay headset playtest.
  - **Swordplay Consistent Guard Tolerance, Head-Relative Forward Cone & Pre-Match Thumbstick Lock (`src/runtime/src/vr/wsr_vr_policy.cpp`):**
    - Verified from PAL `RZTP01` (`func_80601240.cpp:1045-1063`, `func_80601BE8.cpp`):
      - `func_80601BE8` accumulates an anti-waggle motion penalty at `*(defenderSwordCol + 232)`; values `> 0.30f` shrink the allowed guard angle margin toward `0°`.
    - `WsrVRObserveSwfSwordColUpdate()` clears `*(swordColAddr + 232)` to `0.0f` whenever `!isAttacking` (`tipDelta < 0.20f && swingPower < 7.5f`, raising `instPower` entry to `tipDelta >= 0.16f`) so moving your VR sword into a block always keeps full native blocking tolerance.
    - `MkwVRFirstPersonGetAnchor()` adds `rig.thumbstickUnlocked` (unlocked when `A` is pressed, reset on `sceneCreate` / `VS.` split / `WsrVRRecenterSwordplayRig`), computes `forward` / `right` from the active HMD horizontal heading (`seat_from_head` rotated by `baseYaw + yawOffset`), and restricts thumbstick locomotion to the 90° forward cone (`sy > 0 && |sx| <= sy`, i.e., `[π/4, 3π/4]`). IRL room-scale movement in `WsrVRObserveSwfStagePos()` remains completely unaffected by both the A-button lock and the forward cone.
    - *Verification (`build/win-vulkan` -> `build/out/WiiCompiled.exe`, `105,579,520` bytes; 10s smoke test `base_1797107203_pid234932/console.log`):* Clean build, `ALIVE_AT_10S=True`, `API: Vulkan`, `[wsr-vr] scene 0 -> virtual-screen`, reached `EGG::ProcessMeter`. Ready for Swordplay headset playtest.
  - **Swordplay Opponent-Relative 90° Thumbstick Cone (`src/runtime/src/vr/wsr_vr_policy.cpp`):**
    - Updated `MkwVRFirstPersonGetAnchor()` so the 90° forward thumbstick cone is checked against the vector from Player 1 to the opponent (`toOpp = normalize(oppPos - p1Pos)` in world XZ, falling back to `forward` when `oppLen <= 1.0f` or `!hasOppMii`), requiring `dot(moveDir, toOpp) >= 0.70710678f` (`cos(45°)`) where `moveVec = right * sx + forward * sy` remains head-relative.
    - IRL physical room-scale movement in `WsrVRObserveSwfStagePos()` remains completely unaffected by both the pre-match `A` lock and the opponent-relative cone.
    - *Verification (`build/win-vulkan` -> `build/out/WiiCompiled.exe`, `105,579,520` bytes; 10s smoke test `base_1797107947_pid582492/console.log`):* Clean build, `ALIVE_AT_10S=True`, `API: Vulkan`, `[wsr-vr] scene 0 -> virtual-screen`, reached `EGG::ProcessMeter`. Swordplay (Sport 1) ready for final headset playtest before moving to Sport 2 (Bowling).
  - **Swordplay Round-2 Thumbstick Re-Lock (`src/runtime/src/vr/wsr_vr_policy.cpp`) (handoff from Antigravity to Claude, 2026-12-12) — built, pending headset test:**
    - Symptom: at the start of round 2 the thumbstick was already unlocked. The rig *was* being wiped between rounds (`forceFlatSplit` -> `swordplay_rig = {}`, seen in `base_1797108030_pid231052/console.log` lines 406-420), but that wipe set `prevAHeld = false`, so an `A` press used to skip the replay / `VS.` intro (still held, or pressed during the intro swoop) counted as a fresh rising edge and unlocked immediately.
    - Antigravity's in-progress `ResetSwordplayRoundState()` (re-lock + re-anchor when either fighter recovers from a ring-out, `*(physics + 16)` 1 -> 0) is kept.
    - Added: `prevAHeld` defaults to `true` (also in `ResetSwordplayRoundState()` and `WsrVRRecenterSwordplayRig()`), so `A` must be released and pressed again; new `unlockArmFrames` counter requires 30 settled immersive first-person frames (~0.5 s, not knocked off) after any rig wipe / round reset before `A` can unlock; one-shot `[wsr-vr] swordplay A pressed -> thumbstick unlocked` log.
- **RP View Sphere Culling Bypass (`src/runtime/src/vr/wsr_vr_culling.cpp`) — built, pending headset test:**
  - With `vr.object_culling = false` (already set in `build/out/UserData/Config.toml`, logged as `[vr] object culling off`), objects still vanished in VR because WSR has a second culling path the `0x8013DAA0` frustum override does not reach.
  - `0x801CFB80` (unnamed in `projects/wsr/MAP.txt`): RP view sphere-visibility test, identified from `build/generated/functions/func_801CFB80.cpp` and a `main.dol` scan. `r3` = view object, `r4` = `VEC3*` centre, `f1` = radius; transforms by the view matrix at `*(this + 60)` (inlined `PSMTXMultVec` `0x8003F410`), then tests against the `RPGrpScreen` at `*(this + 64)`: near Z `+96`, four side planes `+264..+308` (12 B each), far Z `+100`; returns `r3 = 1` visible / `0` culled. Matches `RPGrpView::Clipper::Clip` (`refs/ogws/src/Pack/RPGraphics/RPGrpView.cpp`) with the bool inverted.
  - Callers (all `bl` in `main.dol`, RP graphics library range): `0x801DFE30`, `0x801E0FB8`, `0x801E52BC`, `0x801EB0B0`, `0x801F1C1C`, `0x801F345C`, `0x801FBFF8`, `0x801FD2A8` (all via `InvokeDirectCpu<0x801CFB80u>`).
  - `WsrRpViewSphereVisible_801cfb80` is a raw `REGISTER_NATIVE_FUNCTION_AS` wrapper: culling on -> `MKW_GUEST_FUNC(801CFB80)` (base translation kept, exact game behaviour); culling off -> returns `1`. Added to `kHookPoints` in `wsr_vr_policy.cpp`.
  - Other `nw4r::math` geometry helpers called from game code (`0x8013D150/D210/D470/D720/D820/DC50`) were checked and are line/plane intersection utilities, not view culling.
  - Because generated callers resolve `0x801CFB80` statically, `emit-build-shards` must be re-run so the shard emitter sees the new native wrapper (no re-translate needed).
  - *Verification (`tools/claude_build.cmd` -> `emit-build-shards` + `build/win-vulkan` -> `build/out/WiiCompiled.exe`, `105,583,616` bytes; 10s smoke test `base_1797113552_pid666896/console.log`):* Clean build (`wsr_vr_culling.cpp`, `wsr_vr_policy.cpp` and 2 `base_common` shards recompiled), `ALIVE_AT_10S=True`, reached `EGG::ProcessMeter`. Ready for Swordplay headset re-test (round-2 lock + culling).
- **Swordplay Stadium "Missing Stands" Is Authored Geometry, Not Culling (2026-12-12):**
  - Headset screenshot (`VirtualDesktop.Android-20261212-161439.jpg`, looking right from P1) showed the grandstand tiers ending abruptly over open sea, with both culling overrides active (`[vr] object culling off`).
  - `Stage/SwfScene/Match.carc` -> `WS2_swf_stadium.brres` (`WS2_swf_stadium` MDL0, 428 vertex-position arrays): the whole model's bbox is `min (-366.5, -314.0, -253.9)` / `max (86.3, 101.7, 226.4)`. The stands are a horseshoe open on the `+X` side; seat tiers end at `SeatA1/B1 x <= 43.7` and `SeatA4/B4 x <= 62.9` (matching the two different tier cut-offs in the screenshot), with modelled end faces and stairs.
  - Conclusion: no geometry exists there because the flat game camera never looks that way. Closing the ring would need runtime duplication of the stand models (not implemented).
  - Correction/update: user reports the missing stands DO appear on the Swordplay victory screen, so they exist at runtime (the `WS2_swf_stadium` bind pose has identity transforms on every Seat* node, so the extra stands must come from another instance/placement of the model). Added a temporary diagnostic `CensusStageModel()` in `WsrVRObserveScnMdlPosture()` (`0x8018F6C0`): logs `[wsr-vr] stage-census new|changed mdl=... name=... flags=... row0..row2` for every non-Mii `ScnMdl` (name from MDL0 header `+0x48`, world matrix `+0x3C`, ScnObj flags `+0xCC`), re-logging stadium/stage models when flags or translation change. Built + smoke-tested (`base_1797115119_pid311756`, `ALIVE_AT_10S=True`). Remove once the hiding mechanism is found.
- **Wuhu Island Per-Area Joint Culling (`src/runtime/src/vr/wsr_vr_culling.cpp`) — built, pending headset test (2026-12-12):**
  - Census run (`base_1797119035_pid487760`): only ONE `WS2_swf_stadium` instance exists (identity placement), so the open side of the Swordplay arena is not a hidden second copy. Its 9 unnamed models were Wuhu Island (`Stage/Static/StageArc.carc` -> `WS2_common_island.brres`: `WS2_common_island` (42 nodes `Island_N_Model` / `Island_N_Kiwa`, 236 shapes), `_L`, `_R`, `_V`, `WS2_common_sea`, `_under`, `_vr`, `_vr_E`, `_vr_N`); their MDL0 name offsets exceed `0x400000` (fixed the census limit to `0x02000000`).
  - User reports island areas appearing/disappearing as the view turns -> per-area joint visibility, not `ScnObjGather` culling.
  - `0x80251A58` (unnamed in `MAP.txt`): `RPGrpModelG3D::SetJointVisible` equivalent, identified from `func_80251A58.cpp`: `r3` RP model, `r4` joint index, `r5` visible; reads the g3d wrapper `*(r3 + 68)` (type `+4`: 1 = `ScnMdl`, 0 = `ScnMdlSimple`; `ScnMdl*` at `+0`) and for `ScnMdl` calls `ScnMdl::CopiedVisAccess` ctor `0x80191EF0` + `0x80191E20` (SetVisible, next to `CopiedVisAccess::IsVisible` `0x80191DA0` in MAP.txt). No `bl` callers in `main.dol` (virtual, `RPGrpModel` vtable slot `0x2C` per `refs/ogws/include/Pack/RPGraphics/RPGrpModel.h`).
  - `WsrRpSetJointVisible_80251a58` (raw `REGISTER_NATIVE_FUNCTION_AS` wrapper, base translation kept): for models whose MDL0 name starts with `WS2_common_island`, when VR culling is off a hide request (`r5 = 0`) is turned into a show request; logs `[wsr-vr] island joint hide|show model=... name joint=N` per state change (cap 400 lines). Unverified that the island uses this path: if no `island joint` lines appear in Swordplay, the island hides areas some other way.
  - Built + smoke-tested (`base_1797119416_pid388888`, `ALIVE_AT_10S=True`).
- **Swordplay Stadium Pinning + Wuhu Island Node Keep-Visible (`src/runtime/src/vr/wsr_vr_policy.cpp`) — built, pending headset test (2026-12-12):**
  - Run `base_1797119620_pid503432`: zero `island joint` lines, so `0x80251A58` is not how Wuhu Island hides areas. `WS2_swf_stadium` / `WS2_swf_stage` flip ScnObj flags `0x80000000 <-> 0`: that is `SCNOBJFLAG_MTX_LOCAL_IDENTITY` (`refs/ogws/include/nw4r/g3d/g3d_scnobj.h`, flags at `+0xCC`), i.e. the game re-places the single stadium (non-identity `MTX_LOCAL` at `+0x0C`) for Round banners / victory shots rather than hiding it.
  - `CensusStageModel()` now (a) logs `[wsr-vr] stadium local mtx ...` whenever the stadium's local matrix is non-identity and, in first-person immersive VR, pins it back to identity (+ sets the identity flag) at `ScnMdlSmpl_CalcPosture` entry so Round banners cannot move it out of view; (b) for `WS2_common_island*` models reads ResMdl node visibility (MDL0 v11 node group = section 1 at `ResMdl + 0x14`, entries 16 B from `group + 8`, `ResNodeData.flags` `+0x14`, `FLAG_VISIBLE = 0x100`), logs `[wsr-vr] island-vis` mask changes, and while VR culling is off re-sets `FLAG_VISIBLE` on every node that has been visible at least once this session (respecting variant chunks that are never shown); (c) logs `draw-flags` changes of ScnObj flag bits 0..7 (`DISABLE_DRAW_OPA/XLU`, gather, calc) for all non-Mii models, to catch how the shore Miis (`WS2_common_avaC0/C1`) are hidden.
  - Built + smoke-tested (`base_1797120044_pid82788`, `ALIVE_AT_10S=True`).
- **Plan (not implemented): fill the 130-degree open side of the Swordplay arena with a partial stadium clone:**
  - Seat geometry spans 70-280 degrees around the ring centre (sections 1, 6, 2, 5, 3, 4 at roughly 70-110, 100-150, 140-190, 180-220, 220-260, 250-290). A copy rotated 180 degrees about Y maps sections 6, 2, 5, 3 onto ~280-80 degrees, closing the gap; sections 1 and 4 of the copy would overlap originals and must be hidden.
  - Steps: on first `CensusStageModel` hit of `WS2_swf_stadium` in scene 4, call `nw4r::g3d::ScnMdl::Construct` (`0x80191FB0`) with the stadium's own heap (`G3dObj + 8`) and ResMdl (`ScnMdlSimple + 0xE8`), requesting a VIS buffer so node visibility is per-instance (ResNode flags are shared with the original); hide the copy's section-1 and section-4 node blocks via `ScnMdl::CopiedVisAccess` (`0x80191EF0` ctor, `0x80191E20` SetVisible); set its local matrix to `RotY(180)` with `ScnObj::SetMtx` (`0x8018C4D0`); insert it next to the original with `ScnGroup::Insert` (`0x8018D450`) on the original's parent (`G3dObj + 4`); VR-only, removed with `ScnGroup::Remove(ScnObj)` (`0x8018D6A0`) + `G3dObj::Destroy` (`0x8017EBA0`) on scene change. Signatures to be verified from the generated functions before implementation.
- **Reverted "keep visible" strategies (2026-12-12, user playtest):**
  - Island node keep-visible removed: Wuhu Island has alternate/variant chunks that overlapped in the wrong place when kept visible (run `base_1797120223_pid98308`: `WS2_common_island` mask toggles e.g. `0x...FEACE3FF` -> `0x...FE1CE5FF` -> `0x...FEBCE7FF`). Logging (`[wsr-vr] island-vis`) kept.
  - Stadium pinning removed: every logged `WS2_swf_stadium` local matrix was identity, so the `0x80000000` flag toggle is not a re-placement and pinning did nothing. User observes that more stands appear in shots where the original game would show them behind the opponent, i.e. the stadium's visible parts are view/shot dependent; investigate per-node visibility on `WS2_swf_stadium` the same way as the island before attempting a fix.
  - The planned 180-degree stadium clone is on hold for the same reason (it would duplicate geometry the game can already show).
  - Added `build/out/claude_build.cmd` (calls `tools/claude_build.ps1`). Built + smoke-tested (`base_1797120457_pid482964`, `ALIVE_AT_10S=True`).
- **Ring-Out Debounce + Stadium Node-Visibility Logging (`wsr_vr_policy.cpp`) — built, pending headset test (2026-12-12):**
  - Run `base_1797120606_pid48228`: `ResetSwordplayRoundState` fired 1,176 times after a ring-out (no `P1 knocked off` line, so the opponent's `*(physics + 16)` flickers 0/non-zero while in the water). Every reset re-anchored the rig, which also explains the Round 2 view ending up inside P1's own head.
  - New `UpdateRingOutLatch()`: a ring-out latches after 6 consecutive raw knocked-off frames and releases (one round reset) after 20 consecutive clear frames, separately for P1 (`p1KoFrames/p1ClearFrames`, drives `rig.isKnockedOff` for the fall camera) and the opponent (`oppKoFrames/oppClearFrames`). Removed the duplicate reset in `WsrVRObserveSwfStagePos()`. Reset log now names who recovered.
  - `LogNodeVisibility()` (replaces the island-only logger) handles up to 128 nodes and logs `[wsr-vr] node-vis <model> mask=... hidden=[node names]` for `WS2_common_island*` and `WS2_swf_stadium` (93 nodes), to map which stadium sections the game hides per shot.
  - Built + smoke-tested (`base_1797120910_pid627536`, `ALIVE_AT_10S=True`).
- **Stadium Is Not Culled; Stand-Mii Face Placeholder; VR-Native Ring-Out (2026-12-12):**
  - Run `base_1797121099_pid49936`: `[wsr-vr] node-vis WS2_swf_stadium nodes=93 ... hidden=[]` logged once and never changed: no stadium node is ever hidden, and the model is a single identity-placed instance. The open sea side (Round 1 view toward the opponent) has no geometry in `WS2_swf_stadium`; the flat game's Round banner shots simply frame the stands from other angles.
  - Stand Miis' green numbers: `Match.carc` -> `WS2_swf_stadiumMii.brres` texture `box_avatar_dummy01` (512x256 RGB5A3) is a placeholder atlas of 80 sample Mii faces stamped with green numbers 1-80 (decoded copy at `build/logs/box_avatar_dummy01.png`). The real game overwrites it at runtime with rendered faces of the player's Miis; in the recomp that render-to-texture result is not reaching the texture (renderer issue, affects flat mode too). Not yet investigated.
  - Ring-out window: during ring-outs the presentation dropped to `virtual-screen` for seconds because `MkwVRFirstPersonCommit()`'s `forceFlatSplit` fires in scene 4 on ANY sub-560x400 perspective viewport and also wipes `swordplay_rig`. New `SwordplayRoundInProgressLocked()` (scene 4 && (`thumbstickUnlocked` || P1 ring-out latched || opponent ring-out latched)): while true, sub-sized perspective viewports count as main instead of split, so the headset stays in first person through the game's ring-out sequence (incl. its slow motion). The `VS.` intro (before A) still goes flat.
  - Diagnostics: `[wsr-vr] swordplay frame view=none|main|split->flat viewports=[WxH,...] roundInProgress=0|1` logged on every class change (cap 200).
  - Built + smoke-tested (`base_1797121539_pid331324`, `ALIVE_AT_10S=True`).
- **Stand-Mii Face Atlas Writer Located + Diagnostics; SetJointVisible Wrapper Removed (2026-12-12) — built, pending a Swordplay run:**
  - No headset session ran after the ring-out latch build (newest log was the smoke test `base_1797121539_pid331324`), so the ring-out / round-reset / Round-banner checks are still open.
  - `box_avatar_dummy01` string is at `0x8068C285` (`main.dol` file `0x688365`, section 12) = string pool `0x8068C248 + 61`; pool `+200` = `stadiumMii.brres` (`0x8068C310`, loaded by `func_8062A504`). Found by scanning `main.dol` `lis/addi` pairs for the pool, then `(r4 + 61)` in `build/generated/functions`.
  - `0x8062A0A4` (unnamed in `MAP.txt`, no `bl` callers -> virtual) is the atlas writer: gate `byte[0x807CF5F0] == 1` (`0x807D0000 - 2576`) and `*(r13 - 29992) == 2`; then `0x802A7194(*(this + 112), 0, 0)`, `0x801A5B08(**(*(this + 112) + 4))` (ResTIMG), `0x8025A5C0(&stackTex, resTIMG, 0)`, and RP model vtable `+40` on `*(*(this + 104) + 8)` with `("box_avatar_dummy01", &stackTex, 1)` (ReplaceTexture, slot per `refs/ogws` `RPGrpModel`); finally clears bit 0 of the u16 at `+4` of an SDA-table entry (inlined leaf `0x8037F018`).
  - GX CopyTex (`0x800364F0`) callers in `main.dol`: `EGG::CapTexture::copyFromEFB` `0x801A5194`, `RFLiCapture` `0x801065F0`, `RFLiSetupCopyTex` `0x80104860`, unnamed `0x80256F80`. Aurora EFB copies are GPU-only and are bound to a texture only on an exact `(dest, width, height, format)` match (`find_copy_texture_for_texobj`, `src/aurora-main/lib/gx/gx.cpp`); a guest cache flush over the destination retires the copy (`InvalidateEfbCopyDestinationsForRange`, `gx_copy.cpp`).
  - TEMP diagnostics (remove once the root cause is fixed): `entry_observer` `0x8062A0A4` -> `WsrVRObserveSwfStandMiiAtlas(gpr[3], gpr[13])` logs `[wsr-vr] atlas writer ... flag= pass= WRITES|skips cap= model=`; `[wsr-vr] atlas copytex` (each distinct copy dest/shape once, `gx_copy.cpp`); `[wsr-vr] atlas copy-retire` (retirement of copies >= 64 KiB); `[wsr-vr] atlas texload` (512x256 texobj binds with data address and whether it is a live EFB copy, `gx_texture.cpp`, helper `DebugQueryEfbCopyDestination`).
  - Removed the `0x80251A58` `RPGrpModelG3D::SetJointVisible` wrapper from `wsr_vr_culling.cpp` (never fired for Wuhu Island).
  - Re-translated (`translate-recursive`, `func_8062A0A4.cpp` contains `MkwVRObserveTranslatedFunctionEntry`), built via `tools/claude_build.cmd` (`exit=0`, `WiiCompiled.exe` `105,594,880` bytes), smoke test `base_1797122359_pid401672` `ALIVE_AT_10S=True`.
- **Headset run `base_1797122674_pid630280` results + ring-out pass diagnostics (2026-12-12) — built, pending headset run:**
  - Ring-out: no `split->flat` while a round was in progress (first person held), and exactly one `new round` reset per ring-out (opponent at line 961, P1 at 1150). After the P1 reset the rig rebound with `stageOrigin=(-14.75,0.00,-31.65)` (off the Z axis; watch this).
  - User report: both ring-outs are "very glitchy". Opponent ring-out: view ends up below the platform rim near the cliffs. P1 ring-out: view from the water looking up at the tower (expected fall-follow). Both: a solid black head-locked rectangle bottom-centre (same screen position in both screenshots, so it is an orthographic/HUD-layer draw, not world geometry). Round 1/2 banner shots still lack the background objects.
  - Hypothesis (unverified): `anchor_from_scene = vVr * inverse(last_scene_view)` assumes every perspective draw in the frame used the camera captured from the first >= 560x400 viewport; during ring-out sequences the game draws additional sub-viewports with other cameras, which `SwordplayRoundInProgressLocked()` now routes as main view, so they are re-projected with the wrong correction.
  - Atlas: `0x8062A0A4` gate passed exactly once (`flag=1 pass=2 WRITES`, `this=0x80D5F6A4`, `cap=*(this+112)=0x80E2D460`, `model=*(this+104)=0x80E2D408`). "flag" is a per-frame counter (0..32) and "pass" cycles 0..5. The copy/texload logs had already used their caps in the menus, so the copy made by that write was not captured. The writer's capture call `0x802A7194` draws with `EGG::DrawGX` + `nw4r::ut::CharWriter` and ends in `EGG::CapTexture::copyFromEFB` (`0x801A5194`); `0x8025A5C0` builds the GXTexObj via `EGG::GXUtility::getTexObj` (`0x801BF5A8`). User: stand Miis still show the stock placeholder atlas (sample faces + green numbers).
  - Recurring (also in earlier headset runs `base_1797120223`, `..120606`, `..121099`; never in smoke tests): `[memory] unmapped guest touch` reads at `0xC84xxxxx` (one new 64 KiB block every ~20 lines), active `func_801CF97C`, `lr=0x8026C3A0` (`func_8026C268+0x138`), `ctr=func_80264D90`. Not yet investigated.
  - New TEMP diagnostics: `WsrVRDiagProjection()` (called from `GX__SetProjection_800399e0` / `GX__SetProjectionv_80039A50` in `gx_transform.cpp`) logs `[wsr-vr] pass f=... persp|ortho vp=(l,t wxh) cam=<G3DState idx> pos= fwd= captured=` for 2 frames when armed (`[wsr-vr] pass dump armed (...)`): at ring-out start, every 90 frames during a ring-out, and once when A unlocks a round (reference); max 16 arms / 2000 lines. The atlas writer passing its gate now calls `GxDiagArmAtlasLogging()` (`gx_copy.cpp`): logs the next 6 CopyTex calls and the next 48 RGB5A3 512x256 texture loads regardless of earlier caps.
  - Built (`claude_build`, exit 0), smoke test `base_1797123175_pid103628` `ALIVE_AT_10S=True`.
- **Run `base_1797123395_pid250512` findings; PIP exclusion, round-start re-anchor, atlas texobj scan (2026-12-12) — built, pending headset run:**
  - Pass dumps: every perspective draw in normal play AND during both ring-outs uses G3DState camera 0 with the same matrix (the camera-mismatch hypothesis is wrong). Normal play adds a perspective inset at viewport `(488,376) 120x80`; ring-outs add a picture-in-picture at `(336,224) 272x232` (also set as `(336,224) 608x456`, i.e. the same lower-right region). Render-to-texture bakes use ortho `(0,0) 200x200 / 256x256`; letterbox band `(0,456) 608x72`.
  - Cause of the ring-out "black square" + "P1's Mii in the way": `SwordplayRoundInProgressLocked()` lets the PIP through as main view, and the stereo replay re-projects the PIP's close-up draws (incl. P1's own, unhidden Mii) into the world at the eye, and its background into the 2D layer.
  - Fix: new Aurora per-frame metadata `aurora_set_stereo_excluded_subviews(rects, count)` (`src/aurora-main/include/aurora/aurora.h`, `lib/aurora.cpp` `StereoSceneAnchor`, `gfx::set_stereo_excluded_subviews` -> `SealedFrameData` -> `RenderInvocation.excludedSubviews`): normalized display-frame rects; the per-eye replay (`render_impl`, `common.cpp`) skips GX draws whose viewport, scissor or screen rect lies inside one, and scissored clears inside one. Desktop/mono rendering unchanged. Runtime: `WsrVRObserveViewport()` (both HLE projection setters, `gx_transform.cpp`) records Swordplay viewports that start away from the frame origin, inside the 608x456 frame and cover < half of it (`[wsr-vr] swordplay PIP inset ... -> excluded from eyes`), held 30 frames after last use; published in `MkwVRFirstPersonCommit()` (immersive scene 4 only), read by `vi.cpp` (`WsrVRGetStereoExcludedSubviews`) into `GxPresentRecord`.
  - Round reset bug: P1 eye at the opponent ring-out was `(7.33,12,45.12)` (P1 had walked across) and the new round re-anchored to `(6.24,0,41.09)`: `ResetSwordplayRoundState()` cleared the origin, and the next `getWorldPos` adopted P1's current (still overridden) position. Fix: `PolicyState::sp_start_stagepos/sp_start_origin` records P1's stage position the first time each FighterStagePos is bound in the scene (round 1 start, `(0,0,-43)`); re-anchoring (`WsrVRObserveSwfStagePos` and the anchor fallback) uses that mark. Cleared on scene change; survives rig wipes.
  - Atlas: the write copied the faces to `0x80E2E420` (512x256 RGB5A3, `src=(0,0 512x256)`), but every stand-Mii draw keeps binding texobjs `0x97330A3C` / `0x97331644` (in the brres, MEM2) whose image is the placeholder `0x1734B940` (`efbCopy=0`). The runtime re-decodes guest GXTexObj stores (32-byte shadow compare in `TryGetOrExtractTexObjMeta`), so those two texobjs were never overwritten: ReplaceTexture wrote elsewhere. TEMP: on the observer call after the write, scan MEM1/MEM2 for GXTexObjs with `word2 = 511 | 255<<10 | 5<<20` and log `[wsr-vr] atlas texobj-scan obj= image=`.
  - Built (`claude_build`, exit 0), smoke test `base_1797124003_pid465740` `ALIVE_AT_10S=True`.
- **Run `base_1797124330_pid619468`: PIP exclusion + round reset confirmed; P1 body hiding by eye distance (2026-12-12) — built, pending headset run:**
  - User confirmed the ring-out black square is gone. Log: PIP insets `(488,376 120x80)`, `(526,414 82x42)`, `(336,224 272x232)` excluded. Round reset confirmed: after P1's ring-out `stageOrigin=(0.00,0.00,-42.99) (round start mark) game=(4.90,0.00,-16.96)`; after the opponent's, eye back at `(0.09,12.00,-42.61)`.
  - User: P1's own Mii is still visible (ring-outs). `WsrVRObserveScnMdlPosture()` (`0x8018F6C0`) hides Mii models within 12 u (XZ) of `rig.p1Pos` (DISABLE_DRAW_OPA/XLU bits 5/6 of ScnObj flags `+0xCC`). While P1 is knocked off, the eye follows the fall physics (`physics + 528..536`) but `p1Pos` stays at the stage position (the StagePos override is off when knocked off), so the falling body was never hidden. Now a Mii is also treated as P1 when within 10 u (1 m, XZ) of `rig.lastEyePos` and not closer to the opponent. TEMP: during pass-dump frames each Mii posture logs `[wsr-vr] mii f= mdl= pos= dP1= dEye= closerToOpp= p1= flags=`.
  - Atlas scan result: 3 hits in MEM1/`0x90000000-0x94000000`, all garbage words. The scan missed the brres region (stand texobjs are at `0x9733xxxx`); widened to `0x90000000-0x98000000`, and it now also dumps the raw 8 words of texobjs `0x97330A3C` / `0x97331644`.
  - TODO (user, deferred): Swordplay scenery culling at round starts / banner shots (Wuhu Island view-dependent area hiding, stadium open side). Not addressed yet.
  - Built (`claude_build`, exit 0), smoke test `base_1797124612_pid62024` `ALIVE_AT_10S=True`.
- **Run `base_1797124807_pid466696`: P1 RFL head skip, texobj meta resync (stand-Mii faces), lazy-follow HUD (2026-12-12) — built, pending headset run:**
  - **P1 Mii still visible — root cause:** the TEMP `mii` lines show P1's g3d body models (`0x80F9CFE0`, `0x80F9ED80`, `0x80F9F760`, `0x80FA0140`) already carry DISABLE_DRAW (`flags=0x40000060`). The visible part is the **Mii head**, drawn by RVLFaceLib, not g3d. Two callers draw it: `RFL::DrawOpa`/`RFL::DrawXlu` (`0x80102D8C`/`0x80102D98`, called from `0x802452A4`), and `0x8025AD44`, which calls `RFL::DrawOpaCore` (`0x80102F28`) / `RFL::DrawXluCore` (`0x80103434`) directly (MAP.txt, generated callers). Fix: raw wrappers on both Core functions (`wsr_vr_culling.cpp`, `kHookPoints`). They call `WsrVRShouldSkipRflHeadDraw(r3)`:
    - In immersive first-person scene 4, the check reads the `RFLiCharModel.posMtx` translation (`+12/+28/+44`; layout from `refs/ogws/include/RVLFaceLib/RFLi_Model.h`; `RFL::SetMtx` `0x801029A8` copies a model-view matrix to `+0`).
    - It takes that position back to world through the inverse of the captured camera-0 view.
    - It skips the draw when the head is within 10 u (XZ) and 12 u (Y) of `rig.lastEyePos`, and nearer the eye than the opponent.
    - It logs `[wsr-vr] swordplay P1 RFL head skipped` (cap 8).
  - **Stand-Mii faces — root cause:** the widened scan found the stand texobjs `0x97330A3C`, `0x97331044`, `0x97331624`, `0x97331644`. Their guest bytes point at the capture `0x00E2E420` (word2 `0x0053FDFF` = 512x256 RGB5A3; word3 `0x00071721` = image `0x00E2E420`). Yet run `base_1797123395` bound them with image `0x1734B940` (the brres placeholder). ReplaceTexture copies a new GXTexObj over the material's with plain stores, then calls HLE `GXInitTexObj*` setters on it. `GetTexObjMeta()` (`gx_objects.cpp`) re-captured the shadow without folding in those stores, so the stale meta stayed "in sync". Fix: `GetTexObjMeta()` now re-extracts and merges the guest texobj when the shadow differs, before the setter mutates it.
  - **Lazy-follow HUD (user request):** `HudScreen.follow` is set only for the immersive HUD screen (`stereo_hud_screen()`, never the menu window). In `write_stereo_uniform`'s 2D path, `viewFromCenter` is composed with `hud_follow_center_from_hud()` (`common.cpp`):
    - The screen holds still while the head forward stays within 15° of it.
    - Past 15° it glides to the head forward (exponential, rate 6/s) and settles within 2°.
    - It tracks yaw and pitch (pitch clamped to |y| ≤ 0.85) with no roll.
    - It snaps to the head after a gap of more than 0.5 s with no HUD draws.
    - State is time-based under a mutex, so the per-draw calls of one frame add up to that frame's step.
  - Built (`claude_build`, exit 0), smoke test `base_1797125183_pid165368` `ALIVE_AT_10S=True`.
- **Run `base_1797127610_pid542412`: menu/pointer lazy follow, Left Grip = −, Speed Slice facing, atlas source logging (2026-12-12) — built, pending headset run:**
  - User: HUD lazy-follow good, but the Wii Remote cursor didn't follow it, and the menu "screen in the void" didn't lazy-follow. Stand Miis now have **no** faces. In Speed Slice, − is needed to skip practice, and the objects/mat were 90° CCW of the start facing.
  - **Stand faces now blank:** the texobj resync worked. Stand texobjs bind data `0x00E2E420`, `efbCopy=1 copySize=0x40000`, matching the capture `copytex dest=0x80E2E420 dst=512x256 fmt=0x5` exactly. So the copy is found, but what it captured is blank. Next suspect: the face textures the capture draws from (64x64/32x32 RFL copies at `0x80E6xxxx-0x80E9xxxx`, made earlier) were retired or lost. TEMP: while the capture frame is armed, every non-512x256 texload is logged as `[wsr-vr] atlas src-texload ... efbCopy=` (48 loads), and `copy-retire` now also logs any copy in `0x00E60000-0x00EA0000`. Not fixed yet.
  - **Pointer follows the HUD:**
    - Aurora publishes the HUD follow rotation (`aurora_get_stereo_hud_follow_rotation`, `gfx.h`; `common.cpp` stores it under a mutex each time `hud_follow_center_from_hud` runs).
    - `RaceScreenPose()` (`openxr_integration.cpp`) now poses the pointer screen as `lean * follow`, at `base + (lean*follow)*(0,0,-d)`.
    - `QuaternionFromRotation()` was added there.
  - **Menu screen lazy follow:** `UpdateVirtualScreenPose()` now re-places the quad every frame from its own state (`menu_follow_yaw_/pitch_/center_`). It uses the same 15° dead zone, 6/s glide and 2° settle as the HUD, with yaw and pitch and no roll. Initial pitch is 0 (as before), and a recenter or origin change still re-places it. The pointer uses `quad_pose`, so it follows automatically. `ScreenPoseAhead()` is now unused.
  - **Left Grip → Wii −** (`kButtonMinus 0x1000`) in `wii_remote::RemoteButtons` (`openxr_wii_remote.h`). Left thumbstick click stays push-to-talk and the settings chord; Left Y stays the settings panel.
  - **Speed Slice facing:** Speed Slice runs in scene 4 with P1 at `(-11,0,70)` and the other fighter at `(11,0,70)`. The rig faced the "opponent", so it looked 90° to the right of the table. When the two stand side by side (`|dz| < 4 && |dx| > 8`), `rig.sideBySide` is set: the rig faces the ring's centre line (`baseYaw = 0` for `z > 0`, else `π`), and the walk cone aims along that facing instead of at the other fighter. The log line is now `[wsr-vr] swordplay baseYaw=... sideBySide=`. The direction comes from the user's report (table 90° CCW), not a verified game field.
  - Built (`claude_build`, exit 0), smoke test `base_1797128390_pid635384` `ALIVE_AT_10S=True`.

### Run base_1797128576 (headset) → menu window 50°, Speed Slice walking off
- Headset feedback: the 15° menu window was nauseating; the in-game HUD's 15° is perfect (unchanged). Speed Slice had random lag spikes.
- **Menu lazy follow** (`UpdateVirtualScreenPose`, `openxr_integration.cpp`): dead zone is now 50° (`cos 0.64278761`) and the glide is 3/s (was 6/s). Settle stays at 2°. In-game HUD follow (`hud_follow_center_from_hud`, Aurora `common.cpp`) is untouched.
- **Speed Slice thumbstick walking disabled:** the locomotion block in `wsr_vr_policy.cpp` now also requires `!rig.sideBySide`, so only room-scale movement works there. Snap-turn is unchanged.
- The log confirmed Speed Slice detection: `baseYaw=0.00 (sideBySide=1)` for P1 at `(11,0,70)`, then `baseYaw=3.14 (sideBySide=1)` for the round at `(6,0,0)` with the opponent at `(-6,0,0)`.
- Lag spikes: the log has no frame timing. 167 Aurora warnings `GX display-copy marker did not follow a main-EFB resolve` (`common.cpp:895`) appear during Speed Slice, but they are also present in earlier runs (792 across logs), so they are not proven to be the cause. Next run: enable Settings → Diagnostics → "OpenXR diagnostic logging" (per-second `[xr-diag]` frame timing) to locate the spikes.
- Built (`claude_build`, exit 0), smoke test `base_1797128973_pid387188` `ALIVE_AT_10S=True`.

### Menu window 30°; the settings panel button in Gamepad mode
- Headset feedback: 50° was too wide for the menus. `UpdateVirtualScreenPose` dead zone is now **30°** (`cos 0.86602540`); the glide stays at 3/s and the settle at 2°. The in-game HUD stays at 15°.
- "Left Y did not work": the log shows `OpenXR controller actions attached (gamepad)`. In Gamepad mode `settings_panel::ToggleHeld` (`openxr_settings_panel.h`) uses **both thumbstick clicks together**; Left Y is GameCube Y. Left Y opens the panel only in Wii Remote / None mode. No code change.
- The user reports the Speed Slice lag spikes have always been present (they predate this session's changes). Diagnosis is still pending: frame timing needs the `[xr-diag]` toggle.
- Built (`claude_build`, exit 0), smoke test `base_1797129317_pid479496` `ALIVE_AT_10S=True`.

### Run base_1797129406 (headset, xr-diag on) → Speed Slice snap-turn off, lag spike, placement census
- **Lag spike** (just before the pause, t≈74.5–77.5 s): the app's own render stayed at about 3 ms (`render=2.8/5.2`). The compositor skipped slots and SteamVR dropped `predicted-rate` from 90 Hz to 45 Hz (`cycles=48`, `wait-frame` up to 21 ms). In the same window, Aurora's `GX display-copy marker did not follow a main-EFB resolve` (`mark_last_resolve_as_display_copy`, `aurora-main/lib/gfx/common.cpp`) went from a few lines to dozens per second.
  - Change: that warning is now rate-limited (the first 3, then every 1000th, with a running count). This is a mitigation, not a proven fix; the burst also means the game is issuing display copies with no preceding main-EFB resolve, which is not investigated yet.
- **Snap-turn disabled in Speed Slice:** the snap block in `wsr_vr_policy.cpp` now requires `!rig.sideBySide`.
- **Player too far from the Speed Slice object:** no object position is known yet (Speed Slice models never reached the 128-entry stage census, which was full). Added a TEMP `SpeedSliceCensus()` (`wsr_vr_policy.cpp`), called from `WsrVRObserveScnMdlPosture` for non-Mii models while `rig.sideBySide` is set. It logs each distinct model once (cap 96) as `[wsr-vr] speedslice model mdl= name= pos=(ScnMdl +0x3C world translation, as in CensusStageModel) p1=`. The placement fix waits for that log.
- Built (`claude_build`, exit 0), smoke test `base_1797129666_pid488076` `ALIVE_AT_10S=True`.

### Run base_1797129856 (headset) → lag spike gone; Speed Slice object position still unknown
- The user reports **the lag spike seems fixed** after rate-limiting the `display-copy marker` warning (a console-write flood).
- `SpeedSliceCensus` (ScnMdlSmpl_CalcPosture) logged these models:
  - Practice phase: `WS2_swf_trainer (0,0,40)`, `WS2_ava_hand1 (±2.8,6,39)` and the fighters `WS2_avaA4 (±11,0,70)`. P1 is at `(11,0,70)` with `baseYaw=0`, so facing -Z toward the trainer.
  - Match phase: only `WS2_swf_flag (0,0,0)`. P1 is at `(6,0,0)` and the neighbour at `(-6,0,0)`, with `baseYaw=π` (facing +Z).
  - The sliced objects (`WS2_swf_bread/cake/orange/watermelon.brres`, strings in main.dol) never show up there.
- Added a TEMP `SpeedSliceSetMtxCensus()` on the existing `RPGrpModelG3d::SetMtx` observer (`0x80643F08`: r3 = wrapper, r4 = Mtx34; translation at +12/+28/+44). While `rig.sideBySide` is set, it logs each distinct wrapper once (cap 128) as `[wsr-vr] speedslice setmtx wrap= pos= p1=`.
- Neighbour Mii "looks weird" (user unsure whether it is new): the mii log shows the neighbour's four g3d parts unhidden (`flags=0x40000000`, dEye 11–13 u), and `RFL head skipped` only fired for P1's own head (`0x80D008DC`). The cause is not identified yet.
- Built (`claude_build`, exit 0), smoke test `base_1797130075_pid597704` `ALIVE_AT_10S=True`.

### Run base_1797130196 (headset) → Speed Slice lag spike cause; objects still unplaced
- The lag spike is **not fixed**; the earlier "fixed" run was luck. The warning rate-limit stays because it is harmless.
- **Spike cause** (t≈65.6–68.5 s, just after the second object):
  - Aurora logged `Eye replay plan: 0 EFB passes -> 0 render passes per eye` plus `display-copy marker did not follow a main-EFB resolve`.
  - The `vr-motion` summary shows `scene-step` max **2217 ms**: for about 2.2 s the game drew frames with no main-EFB 3D pass, so stereo had nothing new and held/reprojected the last frame.
  - `pickup` / `open` rose to 10–17 ms and SteamVR dropped to 45 Hz.
  - The app render stayed at about 3 ms, so the stall is not a GPU-cost issue. It is a post-slice effect the stereo replay cannot express (likely an EFB-copy-based freeze or result frame). Not fixed yet.
- **Speed Slice objects:** `SpeedSliceSetMtxCensus` logged only fighter parts (P1 wrappers at about (11,y,70) and the neighbour's at about (-11,y,70) in practice). Neither `ScnMdlSmpl_CalcPosture` nor `RPGrpModelG3d::SetMtx` sees the sliced objects. They are probably custom GX geometry, since they are cut along arbitrary planes.
- During the match, the game camera (pass dump, run base_1797128576 f=4870) sits at `(0,13.78,-15.76)` with forward `(0,-0.17,0.98)`, centred between the fighters at `(±6,0,0)`. The object is therefore centred at x≈0, ahead in +Z; its exact Z is still unknown.
- Neighbour "only hands": its four g3d parts are unflagged (`0x40000000`) and its RFL head is not skipped by us. This is most likely the game's own Speed Slice presentation (only hands and sword are drawn), not our hiding. Unverified.
- User clarification: the Speed Slice **lag spike happens when slicing the countdown clock** (the ~2.2 s non-stereo stretch). The game normally **draws the neighbour/opponent faintly** (translucent body), so "only hands" in VR is a stereo-path bug (the faint body pass is lost), not the original look.

### Speed Slice: staging-split stereo fallback, object placement, neighbour pass dump (2026-12-12) — built, pending headset run
- **Clock-slice lag spike — root cause:** `split_staging_batch()` (`aurora-main/lib/gfx/common.cpp`) submits a frame mid-way when a staging buffer runs out (`ensure_staging_space` / `admit_draw` / `fifo::process_all`). Its continuation `RenderPass` was built **without `efbTarget`**, and every later pass inherits the flag (`resolve_pass` copies `prevPass.efbTarget`). So the frame's display copy no longer counted as main EFB: this produced the `display-copy marker did not follow a main-EFB resolve` warning, and the eye plan found `0 EFB passes`. The split also marks the frame replay-unsafe, so no late stereo replay is captured and the VR worker kept holding the last one (`scene-step` 2217 ms, 45 Hz). No other path creates a non-EFB pass in WSR: `begin_offscreen` is reached only through `GXCreateFrameBuffer`, which nothing calls.
  - Fixes: (1) the continuation now copies `.efbTarget = active.efbTarget`. (2) `end_batch_impl` reports a staging-split frame as not stereo-prepared (`g_frameHadStagingSplit`). The presenter's existing fallback then shows that frame's completed mono image on the virtual screen instead of freezing the eyes. Log: `Stereo replay skipped for a staging-split frame (xN)`. (3) Each split logs `Staging split #N in frame F: verts a/b uniforms a/b indices a/b storage a/b (KiB)`; the first 24 are logged, then every 500th. Next run: this shows which buffer overflows. If it is the uniform buffer (24 MiB; stereo interpolation multiplies per-draw uniform demand ×5 in `admit_draw`), enlarging it would keep those frames in stereo.
- **Speed Slice object position — verified in `main.dol`** (Speed Slice = "Makiwari", `Stage/SwfScene/Makiwari.carc`; object names `clock`, `bread`, … and `Proj/%s.dat` in the pool at `0x8068BD90`):
  - Sword-vs-object collision `0x80601E90` gets the cut-object manager `*(*(r13 - 0x2130) + 0x1A0)` and calls the cut routine `0x80622EE4` (call at `0x8060219C`). Each cut object owns a piece group at `+0x150`.
  - Piece group draw `0x8061EA1C` and its variant `0x8061EABC` (r3 = group) loop over `*(group + 0x48)` pieces in `*(group + 0x40)`. They skip pieces with `+0x1E4 != 0` and draw through `0x8061ADC0` / `0x8061AEB0`. Those build the piece world matrix with `0x80328168(out, piece + 0x24 translation, piece + 0x30 3x3, scale)` (disassembled: `out[3,7,11] = *(r4)`), then multiply by the game view at `0x807CF5F8` (`0x80327C38`) and draw the display list (`0x8061AC50`: `GX::LoadPosMtxImm`, DL at `+0x200/+0x204`). The objects never touch `ScnMdlSmpl_CalcPosture` / `RPGrpModelG3d::SetMtx`, which is why the census missed them.
  - New `entry_observer`s `0x8061EA1C`, `0x8061EABC` -> `WsrVRObserveSpeedSliceGroupDraw(gpr[3])` (re-translated; both `func_*.cpp` contain `MkwVRObserveTranslatedFunctionEntry`). A group with exactly one live piece is an uncut object; its `+0x24` translation is accepted after 40 calls with < 0.3 u horizontal motion. It is re-accepted only when a new object rests more than 2 u away. Log: `[wsr-vr] speedslice object group= piece= pos= p1=`.
  - Placement (`MkwVRFirstPersonGetAnchor`, `rig.sideBySide` only): eye XZ = object + 0.9 m (`0.9 * rigUnitsPerMeter`) toward P1's start mark, and `baseYaw` faces the object. It is recomputed every frame and logged on change as `[wsr-vr] speedslice anchor object= eye= baseYaw= reach=`. Room-scale head motion still applies. A round reset clears it.
  - Because the eye can now be away from P1's body, `WsrVRShouldSkipRflHeadDraw` also skips a head within 10 u (XZ) / 12 u (Y) of `rig.p1Pos` that is not nearer the opponent. g3d body hiding already measured from `p1Pos`.
- **Neighbour "only hands" — diagnosis in progress:**
  - Aurora already re-issues a "ghost" pass per eye (`link_composite_source`, MKW ghost kart), but only when the composite quad samples a **depth** copy. That path never fired in any Speed Slice log (`re-issued by each eye` absent).
  - Likely mechanism (unverified): the neighbour's body and RFL head are drawn and captured with a colour EFB copy plus a clear, then blended back by an orthographic `nativeEfbEffect` quad. Stereo eyes skip that quad, so only the hands, drawn later, survive.
  - Not changed blindly: widening the composite path to colour copies could catch bloom/DOF and turn the whole scene translucent.
  - TEMP: `aurora_request_frame_structure_dump(frames)` (`aurora.h`; `gfx::request_frame_structure_dump`). It logs `[frame-structure]` per pass (efb, clears, postCopyClear, persp/ortho/efbEffect/depthComposite draws, copy clears, resolve rect/format, displayCopy, compositeSource). It also logs every ortho draw that samples a fresh EFB copy (`shader_info.cpp`: copy pointer, size, GX format, blend, viewport, nativeEfbEffect). The runtime arms 2 frames whenever the pass dump arms while `rig.sideBySide` (e.g. `round unlocked (reference)`).
- Removed the TEMP `SpeedSliceCensus` (posture) and `SpeedSliceSetMtxCensus` (SetMtx) logging.
- Re-translated, built (`claude_build`, exit 0, `WiiCompiled.exe` 105,633,280 bytes), smoke test `base_1797131653_pid372084` `ALIVE_AT_10S=True`.

### Runs base_1797155779 / base_1797155960 (headset) → split fallback rejected, Speed Slice anchored to the wrong object, Showdown under the map (2026-12-13) — built, pending headset run
- User: the flat virtual-screen fallback on the clock slice is unacceptable (headache); still too far away and too far right; hit detection finicky; Swordplay Showdown put them under the map.
- **Clock-slice splits: the storage staging (indexed vertex arrays) overflows**, every time (`storage 7988..8139/8192 KiB`, verts/uniforms nearly empty), up to ~6 splits a frame (~48 MiB of array uploads). Cause, verified in `main.dol`: each cut piece is drawn by `0x8061ADC0` after `0x8061AF54` sets `GXSetArray(attr, *(*(piece+0x1E8)+0x20/0x24/0x28/0x2C), stride)` (GXSetArray = `0x80034900`; POS/NRM/CLR0/TEX0 = 9/10/11/13), so all pieces of an object share one buffer. The HLE sizes each array by that draw's highest index, so the same bytes were uploaded again at a growing span for every piece.
  - `gx/command_processor.cpp` `stage_vertex_array` / `find_staged_array`: within one staging batch (`gfx::staging_batch_epoch()`, bumped wherever `AttrArray::cachedRange` is reset), an array of ≥ 4 KiB reuses an earlier upload of the same base, stride and endianness that covers its span. Within one `GXInvalidateVtxCache` epoch no check is needed (the rule `cachedRange` follows); after one, the reused bytes must still hash the same (XXH3). `admit_draw` counts reused arrays as staged. Log: `Shared vertex array uploads: N re-uploads avoided (M MiB)`.
  - `StorageBufferSize` 8 → 32 MiB (`gfx/common.hpp`) as headroom.
  - The split-frame virtual-screen fallback is still there as a last resort (`Stereo replay skipped for a staging-split frame`); it should no longer fire. If it does, the `Staging split` line names the buffer.
- **Wrong Speed Slice object:** run 1 anchored to group `0x811D0088` at (-11.7,4.7,21.4) / (-8.3,4.7,19.7), with P1 at x=+6 and the opponent at x=-6. That is the opponent's object (each fighter slices its own), which is why P1 stood too far and too far right. Run 2 never anchored. `WsrVRObserveSpeedSliceGroupDraw` now keeps up to 4 group slots (`rig.ssGroups`), each with its own stability count, and uses a resting object only if it is nearer `p1Origin` than the opponent. Logs: `[wsr-vr] speedslice candidate group= pos= side=p1|opp` (once per resting object) and `speedslice object ... p1Origin= opp=`. Reach 0.9 → 0.8 m.
- **Showdown misdetected as Speed Slice:** fighters at (1378,799,-7494) and (1292,799,-7494) passed the side-by-side test. New `rig.showdown` (P1 start more than 200 u from the ring origin horizontally or more than 50 u vertically) disables the side-by-side rules. `WsrVRObserveSwfStagePos` then never pins P1 (only records `p1Pos`), thumbstick walking is off (the game walks the course), the eye follows the live `p1Pos` + 12 u, and the start yaw is the game camera's (snap-turn stays on). The `baseYaw` log line now also prints `showdown=`. The under-the-map cause was not proven from the log (no knock-off line); pinning P1's XZ while the game moves P1 along the course is the likely culprit.
- **Neighbour (faint body) restored in stereo:** the `[frame-structure]` dump (match frames 2453/2454, 21 passes) shows that pass 8 draws 13 perspective draws on a cleared EFB, resolves a 892x456 RGBA8 copy, and the next pass starts with its copy clear. The display pass later lays a full-resolution copy over the frame with `GX_BM_BLEND`, SRCALPHA/INVSRCALPHA, through an ortho `nativeEfbEffect` quad (viewport 608x456). The copy it samples is the one the previous frame's pass 8 resolved: the game alternates two copies.
  - `gx/shader_info.cpp`: such a quad (one non-reduced colour copy, full viewport, SRCALPHA/INVSRCALPHA) sets `UniformReplayLayout::compositeColorCopy`.
  - `gfx/common.cpp` `link_composite_source`: for a colour composite, the source is this frame's main-EFB pass that resolves a copy of the same size and format, starts with a copy clear and is followed by one, with 1..48 perspective draws (`kMaxColorCompositeSourceDraws`, so the 200-draw world pass can never qualify). The composite is repointed at that pass's copy. Each eye then re-issues those draws at the composite at `kCompositeSourceAlpha` (0.5), depth-tested (the MKW ghost path).
  - The eye replay now runs the composite re-issue before the WSR PostEffect ortho-quad skip, which used to drop the composite first. Log once: `Immersive replay: pass N (M perspective draws) is re-issued by each eye in place of a composite that samples its colour copy`.
- Hit detection: no change. In both runs P1 stood 1–2 m from their own object (wrong anchor or none), which is the likely cause; re-check after this run.
- Built (`claude_build`, exit 0), smoke test `base_1797156935_pid59808` `ALIVE_AT_10S=True`. No `recomp.yml` change.

### Run base_1797157171 (headset) → Speed Slice teleporting, hits finicky, Showdown in the sky (2026-12-13) — built, pending headset run
- Clock lag confirmed fixed: no `Staging split` / no virtual-screen fallback in the whole run; `Shared vertex array uploads: 100000 re-uploads avoided (6060 MiB)`.
- **Teleporting:** "resting" uncut objects were all over the place (hovering at y≈36 before they drop, on the floor at y≈0.2, out at z≈37), and each new one moved P1. Replaced by learning the slice spot from where the **CPU cuts its own objects**. `WsrVRObserveSpeedSliceGroupDraw` keeps each group's last uncut piece position (`SsGroup::lastUncutPos`). When the group's piece count rises above 1 the object was cut there, and it logs `[wsr-vr] speedslice cut group= pos= side=`. An opponent-side cut at 2–25 u height is mirrored onto P1's side across the plane midway between the two start marks (`rig.ssOppOrigin`, recorded with `sideBySide`), and averaged in the file-static `g_ssLearned`, kept per P1 start mark across rounds (log `speedslice spot mirrored= learnt=`). The anchor (0.8 m from the spot, facing it) is set **once per round**: from the learnt spot at round start, or from the first CPU cut. It never moves mid-round.
- **Hits (Speed Slice):** `FighterSwordCol::update` (`0x80602768`, verified in main.dol) derives the blade from the +0x0C..+0x38 we write and sweeps it against the previous frame (`+0x6C..+0x98`), so the hitbox does follow the VR sword. The finickiness came from our buttonless auto-guard: any frame with a tip speed under 0.20 u/frame switched P1 into guard (`input+12 = 1`, motion `+260 = 0`), including a deliberate slice through the object. With `rig.sideBySide` set, the auto-guard is off, and "attacking" needs only 0.10 u/frame (0.6 m/s) or swing power ≥ 4.
- **Showdown in the sky:** `FighterStagePos::getWorldPos` (`0x80605000`) returns `pos(+0x0C) + (1 − t(+0x1A8)) · M33(+0x18, row-major) · v(+0x3C)`. This is verified in main.dol: the multiply is `0x80327434`, and `r2+0x6740` = `0x80704E60` = 1.0f. The duel override zeroes v, but Showdown does not, so +0x0C alone is not P1's world position there. The Showdown branch now computes the full formula into `p1Pos` and logs it every 120 frames: `[wsr-vr] showdown P1 pos(+0x0C)= world=`.
- Built (`claude_build`, exit 0), smoke test `base_1797157638_pid384284` `ALIVE_AT_10S=True`.

### Run base_1797158058 (headset) → Speed Slice starts too far then too close; Showdown still in the sky (2026-12-13) — built, pending headset run
- **Speed Slice:** P1 stood at the start mark until the CPU's first cut (objects about 1.7 m away), then 0.8 m from the learnt spot, which was too close. Measured CPU cuts for the fighter at x=-6: (-9.80,3.81,16.40), (-9.40,3.51,18.21), (-12.02,10.59,17.35), plus one outlier at (-25.49,2.97,17.38).
  - `SpeedSliceInitialSpot()`: a round starts at the spot learnt at this start mark, or else, in the match layout (start marks at (±6,0,0)), at the measured default `p1Origin + (±3.6 outward, 3.7, +17.3)`. It is applied from the round's first frame in `MkwVRFirstPersonGetAnchor` (and in the group observer), so there is no move from the start mark.
  - Reach 0.8 → 1.2 m. CPU cuts more than 25 u horizontally from the CPU's start mark are ignored (`ignored: out of reach`).
- **Showdown:** the new `showdown P1 pos(+0x0C)= world=` lines show the offset term is 0 and P1 stays on the ground: (1378,799,-7494), then (-549.8,739,-1456.6) walking to (-584.9,739,-1458.8). The eye is P1 + 12 u, so P1's position is not the cause. The likely cause is that the camera captured at `0x807C51F4` in Showdown is not the one the island is drawn with (the anchor is `vVr · inverse(vGame)`), which is unverified. TEMP: `[wsr-vr] showdown eye= gameCam= camFwd= p1= yaw=` every 120 frames, to compare the captured game camera with P1.
- Built (`claude_build`, exit 0), smoke test `base_1797158533_pid662876` `ALIVE_AT_10S=True`.

### Run base_1797158625 (headset) → Showdown still in the sky: root cause found (2026-12-13) — built, pending headset run
- `[wsr-vr] showdown eye= gameCam=` showed the captured game camera fixed at (0,0,100) looking -Z, while P1 walked the course at y=739..799. The pass dump showed `cam=0 (unreadable)` for every Showdown perspective pass.
- Cause: `TryReadActiveG3dCameraView` (G3DState camera table `0x807C51F4`) rejected any camera more than 400 u from the world origin. The duel ring sits at the origin, but Showdown's camera follows P1 across the island (around (1378,799,-7494) and (-585,739,-1456)), so every read failed. `last_scene_view` stayed stale, and the anchor (`vVr · inverse(vGame)`) put the island far below.
- Fix: the bound is now 20000 u (a plausibility check only). Showdown's start yaw now also comes from the real camera.
- Speed Slice, same run: started at the default spot `object=(9.60,3.70,17.30) eye=(7.16,5.55) reach=12.00` (user feedback on it pending).
- The TEMP `showdown eye= gameCam=` and `showdown P1 pos(+0x0C)= world=` logs stay until Showdown is confirmed.
- Built (`claude_build`, exit 0), smoke test `base_1797158932_pid278096` `ALIVE_AT_10S=True`.
- User (same run): Speed Slice placed P1 too far to the right. The eye used to stand back from the slice spot toward P1's start mark, which with spot (9.6,·,17.3) and mark (6,0) shifted it 2.4 u toward -x (P1's right). It now stands straight back along the table facing (`rig.ssTableYaw`, recorded with `sideBySide`), so the spot is dead ahead. Rebuilt, smoke test `base_1797159075_pid139296` `ALIVE_AT_10S=True`.

### Run base_1797159167 (headset) → Speed Slice placement good; neighbour still missing; Showdown jittery, wants free movement (2026-12-13) — built, pending headset run
- The Showdown camera fix worked: `gameCam` now tracks P1 (for example (1362.8,803.8,-7483.2) next to P1 (1378,799,-7494)).
- **Showdown, per user:** no auto-walk, thumbstick in any direction. In `WsrVRObserveSwfStagePos`, Showdown now takes the duel override path: P1's +0x0C XZ is pinned to `p1Origin + walkOffset + room-scale`, and v(+0x3C) is zeroed, so +0x0C is the world position. When the game moves P1 more than 30 u from the last written position (next area), `p1Origin` re-anchors there and the walk offset resets (log `[wsr-vr] showdown P1 anchored at`). `p1Origin.y` follows the game's y. The thumbstick has no 90° cone and no ring rim guard in Showdown (the A unlock still applies). The eye is `p1Origin + walkOffset`, y + 12 u. The jitter was probably the eye following the game's stepwise auto-walk, which is now gone; unverified.
- **Neighbour:** no `re-issued by each eye ... colour copy` line, so the colour composite never linked. TEMP `[composite-miss]` (first 4 colour composites with no source) lists every earlier pass with efb/resolve size/format/display/startsCleared/nextCleared/persp, to show which check fails.
- Built (`claude_build`, exit 0), smoke test `base_1797159635_pid241264` `ALIVE_AT_10S=True`.

### Run base_1797160436 (headset) → Showdown better but jittery; culling everywhere (2026-12-13) — built, pending headset run
- **Showdown jitter, root cause:** the pass dump at f=9703 shows that the camera captured at the frame's first main perspective pass (`WsrVRObserveProjection`, `captured_cam_this_frame`) was one frame stale. The first pass had cam z=-7477.27, and every later pass in the same frame had z=-7476.80: Showdown's follow camera is updated after that pass. Duels and Speed Slice have a static camera, so it never showed there.
  - Fix: later main perspective projections in the frame that read the same camera slot (`camAddr == last_cam_addr`) overwrite `last_scene_view`. The anchor is built at frame end (`PublishVrSceneAnchor` in `hle/vi.cpp`), so it now uses the camera most draws used.
- Showdown free movement works: the user walked about 450 u. `showdown P1 anchored at` fired 4 times; 3 of those were game pushes of more than 30 u (watch whether re-anchors feel like teleports).
- **Culling audit:**
  - g3d: the only caller of `FRUSTUM::IntersectAABB_Ex` (`0x8013DAA0`) is `ScnObjGather::Add` (`0x8018E6D0`, matches `refs/ogws` `g3d_scnroot.cpp`).
  - RP: the sphere test `0x801CFB80` has 8 callers, all reached through `InvokeDirectCpu`, so the native registration applies. Both are already bypassed (`[vr] object culling off`).
  - Aurora: no draw culling (grep of `src/aurora-main/lib`).
  - Wuhu Island node visibility toggled only twice during Showdown, and the census found no scenery DISABLE_DRAW toggles beyond the sun/lens-flare models.
  - Because the game camera does not turn with the head, a culled object stays culled, so toggle logs can't reveal it.
  - TEMP `[wsr-vr] cull-stats g3dAabb culled=/ rpSphere culled=/` (every 60000 tests) and `cull-sample` lines (up to 4 culled AABBs/sphere centres per period): with culling off, both bypasses also run the game's test and count what it would have hidden. This shows whether those paths matter per scene. If both counts stay near 0 while things are missing, the missing objects come from another mechanism (authored-for-camera geometry, Sp2-side placement, or RP visible flags).
- Built (`claude_build`, exit 0), smoke test `base_1797161255_pid262744` `ALIVE_AT_10S=True`.

### Run base_1797165296 (headset) → Miis and island culled behind the flat view; Showdown slowdown (2026-12-13) — diagnostics built, pending headset run
- The user reports Miis and Wuhu Island geometry missing outside the original flat field of view in every scene. They also report Showdown audio stutter and slow-motion Miis while the eyes stay smooth, which means the guest loop is slow, not the renderer.
- **Findings:**
  - With culling off, the TEMP `cull-stats` line never printed in the whole session (fewer than 60000 calls in total). `ScnObjGather::Add`'s AABB test and the RP sphere test are therefore barely used: the existing bypasses are not what hides the island or the Miis.
  - The RP sphere test is not a compile-time `KnownTranslatedCpuCall` in its caller's shard (`shard_b5796ca…`), so `InvokeDirectCpu` resolves through the registry and the native wrapper applies.
  - `0x80273288` (unnamed, 2948 lines) sets and clears `ResNode` `FLAG_VISIBLE` (0x100 at +0x14) through the inlined leaf `0x80251B64`, after node lookups by name (`0x8016BBE0`) and calls to `0x801B4BB0` (probably a string compare). That is one-time island variant setup, not per-view culling, consistent with only two `node-vis` changes in Showdown.
- **TEMP diagnostics:**
  - Raw wrappers on `nw4r::g3d::ScnObj::SetScnObjOption` `0x8018C260` and `ScnLeaf::SetScnObjOption` `0x8018C860` (MAP.txt; option ids from `refs/ogws` `g3d_scnobj.h`: 1 DISABLE_GATHER, 6/7 DISABLE_DRAW_OPA/XLU, 9 ENABLE_CULLING; both virtual). In scene 4 each logs `[wsr-vr] scnobj-option ScnObj|ScnLeaf caller=<LR-4> option= value= count= obj= name=` for every distinct (caller, option, value), then again at power-of-two counts. That names the game code that hides objects per view.
  - `[wsr-vr] cull-calls g3dAabb|rpSphere=N` counts every call at powers of two, whatever the culling state.
  - `[wsr-vr] guest-pace scn= frames= (fps) slow>20ms= max=` once a second in scenes ≥ 4 (`MkwVRFirstPersonCommit`).
- Built (`claude_build`, exit 0), smoke test `base_1797165834_pid73476` `ALIVE_AT_10S=True`.

## base_1797165978 headset run (duel + Showdown) -> base_1797166480

- **Bridge fall fixed.** Log line 4556: `new round (opponent recovered from ring-out)` ran `ResetSwordplayRoundState`, which clears `hasP1Origin`. The frame-end anchor (`MkwVRFirstPersonGetAnchor` path, `if (!rig.hasP1Origin)`) then re-anchored to `g_policy.sp_start_origin` (the Showdown start mark, -549.8,-1456.6) while P1's Y was already 725. P1 was written below the start-area floor and fell (Y 739 -> 592).
  - The opponent ring-out reset is now skipped when `rig.showdown` (enemy knock-offs are progress, not a new round). This also means the thumbstick is no longer re-locked after each enemy.
  - The anchor-side re-anchor uses `rig.p1Pos` (current position) in Showdown instead of the start mark.
- **scnobj-option findings** (0x8018C260 / 0x8018C860 callers in scene 4): only per-pass toggles.
  - 0x8024E198 sets option 1 (gather) on and off for whole models (island, stadium, stage, sun, avatars, protectors) per render pass.
  - 0x80274358/0x802743CC/0x80274438/0x802744AC/0x80274C78/0x80274D20 toggle option 7 (XLU draw) on island and sea.
  - None of these is view-direction culling. Option 9 (ENABLE_CULLING) is never set.
- **cull-calls:** no lines over a full duel + Showdown run. Neither 0x8013DAA0 nor 0x801CFB80 is called 16 times, so neither is what hides geometry behind the player.
- **Island node-vis** changed 8 times during Showdown: area switching while travelling, not per-view.
- **guest-pace:** 60 fps in the duel. Showdown fights drop to 45-55 fps with many 20-28 ms frames, a sustained overrun, not spikes. The cause is not identified yet.
- **Pre-existing, unrelated to recent changes:** `unmapped guest touch` reads inside func_801CF97C (lr 0x8026C3A0 in func_8026C268) walk 64 KB pages from 0xC84xxxxx. They appear in every Swordplay log since base_1797129406 and grow with session length.
- **Candidate for the culling problem: drive the game's own camera from the headset.** nw4r::g3d::Camera setters (SetCameraMtxDirectly 0x80188E10, SetPosture 0x80188BF0, SetPerspective 0x80188E60) have only 6 non-self callers: func_80248C88, func_801BEB38, func_801B7CBC, func_8025AC04, func_80256CDC, func_8024CB48. Not implemented yet.

## Headset-driven game camera (base_1797166885)

Instead of chasing each culling path, the game's main g3d camera now follows the headset, so every camera-relative test the game makes keeps what the headset can see. Active in scene 4 when `vr.object_culling = false`, the presentation is ImmersiveRace, the camera is in first-person mode, the head is tracked and `rig.hasRigPose` is set.

- **`0x80188E10` `nw4r::g3d::Camera::SetCameraMtxDirectly`** (MAP.txt; refs/ogws g3d_camera.cpp copies rMtx into CameraData.cameraMtx).
  - Wrapper: `WsrG3dCameraSetCameraMtxDirectly_80188e10` (`REGISTER_NATIVE_FUNCTION_AS`, wsr_vr_culling.cpp).
  - Arguments: r3 = Camera* (word 0 = CameraData*), r4 = const MTX34*.
  - Callers: func_801B7CBC (EGG::ScnRootEx area), func_8025AC04, func_80256CDC. No `_traits.h` binds it statically, so the registry wrapper is used.
  - When `WsrVRHeadsetCameraOverride` accepts the matrix, the headset view is written into the caller's matrix for the copy, then the caller's values are restored.
- **`0x80188E60` `Camera::SetPerspective`**.
  - Wrapper: `WsrG3dCameraSetPerspective_80188e60`.
  - Arguments: r3 = Camera*, f1 = fovy in degrees (func_80188E60 stores it at CameraData+172), f2 aspect, f3 near, f4 far.
  - fovy is raised to 110 degrees only for the CameraData* the override last drove (within 2 frames).
- **Main-camera match.**
  - The rotation must be proper (det 0.9 to 1.1, which excludes mirrored reflection cameras).
  - It must be within 25 u and have a forward dot of at least 0.9 against the game's own previous main view (`orig_main_view`, fresh within 2 frames).
  - Otherwise, to bootstrap or recover after a camera cut, it must be within 3 u and have a dot of at least 0.99 against `last_scene_view`. A cut therefore shows the game's view for one frame.
- **Override view** = inverse(worldFromSeat · seatFromHead). worldFromSeat is built from `rig.lastEyePos`/`rig.lastYaw`. seatFromHead is `DrivingSnapshot.seat_from_head` with its translation scaled by `rig.lastUnitsPerMeter`. This is the same composition `ComputeVrSwordWorldMtx` uses for the hand.
- **Image is unaffected.**
  - The anchor still composes with `last_scene_view` (the view the draws actually used): `anchor_from_scene = vVr · inv(vGame)`.
  - aurora `stereo_replay::compose_projection` replaces the game projection's frustum terms with the eye's, so the widened fovy never reaches the headset.
- **Rig decisions** use `orig_main_view` while it is fresh: camPos/fwd in `MkwVRFirstPersonGetAnchor`, including the baseYaw seed and the Speed Slice/Showdown logic.
- **Log line:** `[wsr-vr] headset-camera n= camData= game=() fwd=() -> head=() fwd=()` at power-of-two counts, plus `headset-camera fovy A -> 110`.
- **Possible side effects:** game LOD by screen size (wider fovy means smaller on screen), sun lens flare and any camera-relative audio now follow the head.

## Headset-driven game camera: FAILED in headset, switched off (run base_1797190068)

- **What worked:** the hook itself. `headset-camera` lines n=1..512 show camData 0x80D59C58 matched and followed the head.
- **What broke:** the image did. P1's own Mii head floated in front of the eyes, and the world was misplaced against the HUD.
- **Cause:** only g3d draws take their view from CameraData.cameraMtx. RFL Mii heads (posMtx) and other non-g3d draws build their view from the game's own camera, so the scene was drawn with two different views. The anchor composes with one of them (`last_scene_view`, the overridden view), so everything drawn with the other view was misplaced.
- **Now:** `kHeadsetCameraEnabled = false` in wsr_vr_policy.cpp. Both wrappers (0x80188E10, 0x80188E60) are still registered but just call the base translation. `orig_main_view_valid` is never set, so `MkwVRFirstPersonGetAnchor` uses `last_scene_view` exactly as before.
- **To make this work:** the camera would have to be replaced at its source (the EGG/RP camera that every draw path reads), which also changes what gameplay code sees.
- **Build status:** not built yet. WiiCompiled.exe was running (possible headset session), and the build script would have closed it.

## Headset-driven game camera, attempt 2: override GetCameraMtx output (base_1797191207)

- **Why attempt 1 broke** (run base_1797190068): the override was written into CameraData by SetCameraMtxDirectly. The opponent's Mii head floated away from its body, so some draws still used the game's original view.
- **Attempt 2 hooks `0x801890A0` `nw4r::g3d::Camera::GetCameraMtx` instead.**
  - Wrapper: `WsrG3dCameraGetCameraMtx_801890a0`.
  - Arguments: r3 = const Camera* (word 0 = CameraData*), r4 = MTX34* out.
  - It calls the base translation, then replaces *out with the headset view when `WsrVRHeadsetCameraOverride` recognises the main view. The stored camera is never changed.
- **Callers of GetCameraMtx** (from build/generated/functions; none bound statically in any `_traits.h`):
  - G3DState::SetCameraProjMtx 0x80182620, which fills the 0x807C51F4 table the capture reads;
  - ScnRoot::CalcView 0x8018E280, which computes every ScnObj view matrix. This includes the Mii head ScnObj: func_802452A4 calls ScnObj::CalcViewMtx 0x8018C0D0 at CALC_VIEW, then GetMtx(2) 0x8018C5C0 feeds RFL::SetMtx 0x801029A8;
  - ScnRoot::GatherDrawScnObj 0x8018E300;
  - EGG::ScnRootEx::SetCamera 0x801B7F8C;
  - func_801B7A3C;
  - func_8024CB48, the ResAnmCamera animated camera.
- **Every camera returning the main view gets the headset view**, so a second camera holding the same view can't disagree with the first.
- **The 0x80188E10 wrapper was removed.** 0x80188E60 SetPerspective widening (110 degrees) now applies to any CameraData that returned the headset view within 2 frames. Up to 4 are tracked; the log shows `headset-camera new camera camData=`.
- **New setting `[vr] headset_camera`** (runtime_config.h `VrHeadsetCamera`, default true). Setting it to false turns the feature off without a rebuild.
- **Side effect:** gameplay code that calls GetCameraMtx now gets the headset view.

## Headset camera attempt 3: main camera by G3DState slot (base_1797192032)

- **What went wrong in run base_1797191798** (attempt 2, image fine, culling unchanged):
  - Similarity matching locked onto CameraData 0x807CF450. That camera stayed at the duel-intro view (-67.1,23.5,0.0) for the whole duel and kept `orig_main_view` fresh.
  - The real main camera 0x80D59C58 cut to (0,13.8,-58.9) and was never overridden.
- **How the main camera is now identified.** func_80182620 (G3DState::SetCameraProjMtx) calls GetCameraMtx with the camera-table slot itself as the output: r4 = 0x807C51F4 + idx*48 + 52, lr 0x80182660. `slot_cam_data[idx]` records the CameraData written into each slot. The main camera is the CameraData in the slot the VR capture uses (`last_cam_addr`).
- **Copies of the main view.** A different CameraData whose matrix is within 2 u and has a forward dot above 0.995 of the main camera's view in the same or previous frame also gets the headset view, so no draw disagrees with the anchor. A camera left at an old view doesn't qualify.
- **Signature change:** `WsrVRHeadsetCameraOverride(cameraData, outAddr, in, out)`.

## Headset camera attempt 3 result (run base_1797192372): failed, now off by default (base_1797192748)

- **What the log shows:** the main slot first mapped to 0x80D59C58 (correct). Then dozens of other CameraData entries (0x80D48524 to 0x80D49C2C, stride 0x10C) wrote the same G3DState slot with an identity view (game=(0,0,0) fwd=(0,0,-1)).
  - Slot ownership flipped to them, so identity-view cameras got the headset view.
  - These are used by camera-locked layers (sky and background elements), which is what the user saw as "things tied to the camera in the background".
- **Culling was unchanged** in the frames where 0x80D59C58 was overridden. The culling that hides things behind the player is therefore probably not driven by the g3d camera at all. More likely it is game code using its own camera object (EGG/RP or sport camera position and target).
- **Setting:** `VrHeadsetCamera` now defaults to false. `[vr] headset_camera = true` re-enables it. The GetCameraMtx/SetPerspective wrappers remain and just call the base translations when it is off.

## TEMP draw census (base_1797193733)

Diagnostic only; it does not change behaviour. In scene 4 it compares the g3d models the game updates with the ones it draws.

- **Hooks** (wsr_vr_culling.cpp). None of these addresses has a bl caller or a `_traits.h` binding, so the registry wrappers see every call.
  - `0x8018FCD0` ScnMdlSimple::G3dProc and `0x801930C0` ScnMdl::G3dProc (`REGISTER_NATIVE_FUNCTION_AS`). r3 = obj, r4 = task (refs/ogws g3d_obj.h: 1 CALC_WORLD, 5 GATHER_SCNOBJ). CALC_WORLD marks a model as updated; GATHER marks it as offered.
  - `0x8018E6D0` ScnObjGather::Add, wrapped after the base call. r4 = ScnObj*. The result in r3 is a CullingStatus (g3d_scnobj.h: INTERSECT 0, INSIDE 1, OUTSIDE 2, NOTEST 3); anything but OUTSIDE marks the model as drawn.
- **States:** every 0.5 s each model is classed over the last 0.5 s as drawn, offered-not-drawn, not-offered or gone.
- **Log lines:**
  - each state change: `[wsr-vr] draw-census t= <old> -> <new> obj= name= pos=(world translation from obj+0x3C) gameCam= camFwd=`;
  - every 5 s: `draw-census summary`.
- **Limits:** 3000 lines in total, 40 transitions per model, 768 models.
- **Reading it:**
  - a model that goes `drawn -> not-offered` while it is still updated was taken out of the gather by the game (gather option or flags);
  - `drawn -> gone` means the game stopped updating it (removed from the scene or not calculated);
  - a model that disappears but never shows a transition is drawn, with parts of it hidden inside the model (node visibility; see node-vis).

## Draw census results (run base_1797194021) and node-visible logging (base_1797195121)

- **User report:** in the duel, what's missing follows the opponent-framed game camera (stands missing, the island varies). In Showdown, the bridge and the Miis behind the player are missing.
- **Census findings:**
  - WS2_swf_stadium and WS2_swf_stage stay `drawn` the whole duel, and node-vis shows all 93 stadium ResNodes visible. So the stands are hidden inside the model, not by gather or the ResNode flag.
  - Crowd and enemy avatars (WS2_avaA4, WS2_common_avaC1) flip between not-offered and gone: they are taken out of the gather, and at other times not updated at all.
  - The same flipping applies to WS2_common_windmill, bird, hawk, FlagA1, the protectors, swords and balloons.
  - Island chunk variants switch (Island_16/16b, 19/19b/19c, 20/20b/20c, 21, 22) as the camera moves.
- **New hook: `func_80251A58`**, the RP model "set node visible" function (`WsrRpModelSetNodeVisible_80251a58`).
  - Arguments: r3 = model wrapper, r4 = node index, r5 = visible.
  - For ScnMdl (*(*(r3+68)+4) == 1) it uses ScnMdl::CopiedVisAccess (ctor 0x80191EF0, set 0x80191E20), i.e. the per-copy vis buffer DrawResMdlReplacement.visArray at ScnMdl+0x144, which node-vis does not read. func_80251958 is the getter.
  - Only indirect callers, no `_traits.h` binding.
  - Log line: `[wsr-vr] node-visible caller= model= node=idx:name visible= count=` at power-of-two counts, capped at 1500 lines.
- **scnobj-option logging** now covers every option (it was limited to 1/6/7/9), to find what stops models being updated.

## Run base_1797196292 results; vis-buffer watch and stadium test (base_1797196642)

- **node-visible (func_80251A58):** 0 calls in scene 4.
- **Full scnobj-option list:**
  - option 2 (DISABLE_CALC_WORLD) from 0x802528D4/0x802528F8 (function 0x80252890) toggles the scene-root-like objects 0x80D48320/0x80D59B60 (no ResMdl) on and off every frame. That is per-pass, not hiding.
  - option 5 (DISABLE_CALC_VIEW) from 0x80250F54 (function 0x80250F1C) hits WS2_avaA4 (0) and WS2_common_avaC1 (1).
  - option 3 (DISABLE_CALC_MAT) from 0x8027F080, 0x80281A98, 0x802759E8 and 0x802A8580/C0/600 (sun).
- **The census is incomplete:** windmill, bird, hawk and crowd avaC1 never reach `drawn`, probably because they are drawn as instances by ScnObjGatherExScnMdl, which doesn't go through ScnObjGather::Add.
- **ScnObjGatherExScnMdl::DrawLoop (0x80194530)** checks each node with ScnMdl::CopiedVisAccess::IsVisible (0x80191DA0). That reads DrawResMdlReplacement.visArray (ScnMdl+0x144), not the ResNode flag.
- **New in the ScnMdl::G3dProc wrapper** (`ScnMdlVisBufferCheck`, at GATHER task 5):
  - logs `[wsr-vr] vis-buffer <model> obj= nodes= hidden=[node names]` whenever a ScnMdl's visArray changes (up to 600 lines);
  - test fix: forces all of WS2_swf_stadium's visArray entries to 1 while VR culling is off.

## Wider culling search and RP model hide-flag watch (base_1797198238)

- **Public symbol maps** (downloaded to the session scratchpad, not to the repo):
  - riptl/wii-symbols `symbols/RZTP01.txt` (3449 entries) and PackProject/Kokeshi `base/symbols_resort.txt` (3623 entries).
  - Both match MAP.txt at every overlapping address (PAL Rev 0). They add about 940 names, all library code (GX/nw4r/EGG/homebutton), none for RP or Sp2.
  - No new culling functions: the only frustum code is still nw4r FRUSTUM::Set/IntersectAABB_Ex (used only by ScnRoot::GatherDrawScnObj) and EGG::Frustum (projection setup only).
- **RP view sphere test 0x801CFB80** (already bypassed) is the only clip test among the RP view functions 0x801CF980..0x801D0400.
  - It reads the view at *(view+64): near at +96, planes at +264...
  - Its 8 callers (0x801DFE30, 0x801E0FB8, 0x801E52BC, 0x801EB0B0, 0x801F1C1C, 0x801F345C, 0x801FBFF8, 0x801FD2A8) only branch on its result.
- **RP model hide flag:** func_8024E174 (r3 = RP model) passes `u16 flags(+8) & 1` to 0x801B43A4 as ScnObj option 1 DISABLE_GATHER on *(model+68), every pass.
  - Callers: virtual methods 0x80251C20 / 0x8025B728 only; no _traits.h binding.
  - Setter 0x8024DF98 (r3 model, r4 visible: sets bit 0 when r4 == 0) has 6 callers (0x80264D90, 0x8026576C, 0x802A51E8, 0x804D4ADC, 0x804D7D20, 0x8055F5B0). It IS statically bound (shard_6ae6..._traits.h), so it can't be wrapped through the registry.
  - The base_1797196292 log already showed bit 0 set (hidden) for WS2_avaA4, the protectors and the sun.
- **New TEMP wrapper** `WsrRpModelApplyHideFlag_8024e174` (scene 4 only):
  - logs `[wsr-vr] rp-hide HIDDEN|shown name= pos= dist= front= gameCam=` on every per-model change of bit 0 (up to 2500 lines, 60 per model);
  - `front` = cosine between the flat game camera's forward and the direction to the object. Negative on HIDDEN means the game hid it for being behind its camera.

## rp-hide results (base_1797198423) and scene-group watch (base_1797198829)

- **The RP hide bit (model+8 & 1) is not camera culling.** Every one-time hide happened with the object in front of the game camera (front 0.86..1.00):
  - protectors after the round starts;
  - defeated Showdown Miis;
  - Island/sea/stage at scene teardown.
- The sun/sunshine/lensfx and the airship flip on and off between render passes in the same frame, which is a per-pass choice, not culling.
- **Census direction check:** crowd WS2_common_avaC1 goes gone/not-offered while in front of the camera (front avg 0.90), so it's not behind-camera culling either.
  - The island ships in variants (island_L/R/V, under, vr_E/N, sea_S/B/P/nami). Name strings are at 0x80669A42.. and 0x80668778.. in main.dol.
  - Constructor func_8028F3AC (only caller 0x8028C7CC) builds them, and the Island_22_Model group func_80272C44..80275750 handles the sea/backdrop. The variants stop updating without the hide bit.
- **New TEMP wrappers** on nw4r::g3d::ScnGroup::Insert 0x8018D450 (r5 obj), Remove(idx) 0x8018D5E0 and Remove(obj) 0x8018D6A0 (r4 obj).
  - Signatures are from riptl/wii-symbols RZTP01. They are virtual-only with no traits binding.
  - Log `[wsr-vr] scn-group <op> caller= group= obj= name= front=` at counts 1, 2, 4... per (caller, op, obj).

## scn-group results (base_1797199035) and proc-chain logging (base_1797199292)

- **The RP renderer rebuilds its draw group every frame.** Layer function 0x80252924 (caller 0x80254650):
  - inserts each model into group 0x80D59B60 via 0x802567C4 (Insert at 0x80256830);
  - toggles that group's option 2 via 0x80252890;
  - removes the models via 0x80256B80.
- Inserted per frame: the stadium, stage, avatarC, protectors, avaA4, balloon, sun, airship, island, island_V, vr, sea and fountain.
- **Never inserted:** island_L/R, under, vr_E/N, crowd avaC1, windmill, bird and hawk. A parent object forwards G3dProc to them, and that parent is the likely place where variants get picked.
- **New TEMP:** CensusNoteProc logs `[wsr-vr] proc-chain name= obj= task= lr=<direct> <3 backchain LRs>` once per distinct chain, for G3dProc tasks 1 and 5 in scene 4.
  - Backchain: *(r1) is the caller frame, with the saved LR at +4 (func_8024E174 prologue layout).

## proc-chain results (base_1797199383) and the VR near-plane clamp (base_1797199619)

- **These models are updated but never drawn in Swordplay:** island_L/R, under, vr_E/N, crowd avaC1, windmill, bird and hawk.
  - They only ever see G3dProc task 1 (CALC_WORLD) and never task 5 (GATHER), even in the flat game.
  - They're shared Wuhu assets loaded for every sport, updated from parents 0x80275298 (island), 0x8027EB68 (crowd), 0x8029A6FC (windmill) and 0x803285B0 (bird/hawk) via 0x8024E400.
  - So they were never the missing objects, and the census transitions for them are noise.
- **Everything Swordplay draws is gathered every frame**, regardless of camera direction. Gather chain: 0x8018CF08 <- 0x8018D078 <- 0x8018DC60 <- 0x8018E3CC.
- **New cause: depth clipping, not culling.** aurora `stereo_replay::compose_projection` keeps the game projection's depth terms, so the flat camera's near plane also clips near the headset.
- **Fix in `src/runtime/src/hle/gx/gx_transform.cpp`** (`ClampVrNearPlane`, called from GX__SetProjection 0x800399E0 and GX__SetProjectionv 0x80039A50):
  - Conditions: perspective, viewport >= 560x400, scene 4, `MkwVRPolicySessionActive()`.
  - Changes near to 1.0 u (10 cm) and keeps far, using A = -n/(f-n) and B = -fn/(f-n), verified in func_8003F5A0 (C_MTXPerspective: m[10] = -n/(f-n), m[11] = -fn/(f-n), m[14] = -1).
  - Only the GPU copy changes: the guest projection vector keeps the game's values.
  - Logs `[wsr-vr] near-clamp game near= far=` whenever the game's values change (up to 200 lines).

## Headset mirror captures and the ResNode visibility watch (base_1797201565)

- **Capture setup:**
  - Config `[vr] mirror_view` set to "left" in build\out\UserData\Config.toml (was "normal").
  - A scratchpad PowerShell script saves the WiiCompiled window with PrintWindow (PW_RENDERFULLCONTENT) every 2.5 s.
- **Run base_1797200998 + capture2:**
  - Frame 19 (duel, head turned sideways) shows the stadium's lower crowd tier missing in clean-edged segments, with sea and scaffolding visible through them, while neighbouring segments draw.
  - So hiding happens per part inside WS2_swf_stadium, not per model.
  - The Showdown bridge looked intact in the frames captured.
- **Near-plane clamp:** the game's main projection is near 10 u / far 100000 u, so the 1 u clamp isn't the culling fix. It's kept, since it lets close objects draw near the head.
- **New TEMP `ResNodeVisCheck`** (ScnMdlSimple 0x8018FCD0 and ScnMdl 0x801930C0 wrappers, task 5):
  - logs `[wsr-vr] node-vis <model> hidden=N [names] gameCam camFwd` when a model's ResNodeData.flags & FLAG_VISIBLE (0x100 at +0x14, refs/ogws g3d_resnode.h) mask changes;
  - reads nodes through the ResMdl+0x14 node ResDic (data offset at entry+12).

## node-vis results (base_1797201797) and the immediate-draw census (base_1797202024)

- **Stadium nodes:** all 93 nodes of WS2_swf_stadium keep FLAG_VISIBLE the whole match. Only island/sea/sun nodes are hidden, once at load (other-sport island areas).
- **Captures (capture3):** looking sideways or behind in the duel shows the stadium's scaffolding but no crowd tier (frames 16 to 18). The missing geometry is not hidden through any nw4r mechanism.
- **New TEMP `NoteImmediateBegin`** in GX__Begin_800357d0 (`src/runtime/src/hle/gx/gx_vertex.cpp`):
  - counts GXBegin vertices per guest caller LR (TryGetCpuContext()->lr) per g_gxFrameCount;
  - logs `[wsr-vr] imm-draw caller= frame= draws= verts=` the first time a caller is seen and whenever its per-frame total changes by more than 25% (up to 40 lines per caller, 1500 in total), scene 4 only;
  - goal: find game code that builds crowd geometry only for the sections the flat camera sees.

## Swordplay assets checked offline, and the shape-draw census (this build)

- **No headset run of the imm-draw build yet.** The 10 s smoke test (base_1797202024) never reaches scene 4, so it has no imm-draw lines.
- **Assets unpacked** (Yaz0 + U8, scratchpad tool, nothing written to the repo) from `build/extracted/files/Stage/SwfScene/Match.carc`: `G3D/WS2_swf_stadium.brres`, `G3D/WS2_swf_stadiumMii.brres`, `G3D/WS2_swf_stage.brres`.
- **The crowd is a normal g3d model, not GXBegin geometry.**
  - `WS2_swf_stadiumMii.brres` holds WS2_swf_avatarA (118 shapes, 23,798 verts), avatarB (117, 9,586) and avatarC (97, 3,422): the same crowd at three detail levels.
  - Each has six sections, box_avatar_X1..X6, laid over the same arc.
  - Only WS2_swf_avatarC is ever created in Swordplay (every log since base_1797193733). It's gathered every frame through ScnGroup 0x80D59B60, and all its nodes are visible (flags 0x318).
- **The stadium is a horseshoe by design.**
  - Every WS2_swf_stadium seat, fence, frame and spotlight node lies at x <= 70 (x -264..70, z -238..215), in six sections (SeatA1..A6, SeatB1..B6, FenceA1..A6...).
  - Only the flag poles (hatapole1..3) and their shadows sit at x 256..327. The +x side is open sea and island.
  - The duel's main camera (CameraData 0x80D59C58, see the attempt-3 notes) sits behind P1 at about (0, 13.8, -58.9) looking +z. In VR, facing the opponent (+z), the stands are to the right (-x) and wrap ahead (+z) and behind (-z); the left (+x) is open.
  - So "no stands" toward +x is the arena itself, not culling.
- **Renderer:** no `Frame staging full` warning in any Swordplay log, and every immersive pass replays every perspective draw (243 of 243). Aurora drops nothing.
- **Only one main projection** in Swordplay: near 10, far 100000 (near-clamp log), so there's no separate far-scenery pass with its own near plane.
- **New TEMP shape-draw census** (wsr_vr_culling.cpp; hooks in gx_dl.cpp and gx_copy.cpp):
  - `WsrVRShapeCensusRegister(obj)` runs from the ScnMdlSimple 0x8018FCD0 and ScnMdl 0x801930C0 G3dProc wrappers. On first sight of a ResMdl (obj+0xE8) it maps every shape's primitive display list to (model, shape).
  - Layout, verified on all four Swordplay models above: shape ResDic at ResMdl+0x38; ResShpData.toResMdlData at +0x4 (shape + it == ResMdl); tagPrimDL at +0x24, with cmdSize at tag+4 and toDL at tag+8 relative to the tag. Each list starts with a draw opcode (0x98/0x90).
  - `WsrVRShapeCensusNoteDisplayList(addr)`, at the top of `GX__CallDisplayList_gx` (GX thread), marks a shape drawn (key = address & 0x1FFFFFFF). Both GXCallDisplayList 0x80039910 and the FIFO CALL_DL packet (GXFastCallDisplayList, used by ResShp::CallPrimitiveDisplayList) reach it.
  - `WsrVRShapeCensusFrameEnd()`, at the top of `GX__CopyDisp_gx`, gives frame boundaries in GX order.
  - Log `[wsr-vr] shape-draw t= <model> drawn=N/M missing=K [shape names] returned=R [names] gameCam= camFwd=` whenever a model's drawn-shape set changes and holds for 2 frames. `missing` = shapes drawn earlier in the scene but not now.
  - Also logs `shape-draw register <model> shapes= mapped=` once per model, and `shape-draw stats` every 5 s (shape-DL vs other DL calls per frame; a 0 shape rate would mean nested/recorded display lists hide the calls).
  - Limits: 80 lines per model, 2500 in total, 200 stats lines. State resets on scene change.
- **imm-draw census fix:** at each frame boundary every known GXBegin caller now reports its total, 0 included, so a caller that stops drawing shows as `verts=0 (was N)`.

## Shape-draw census results (run base_1797203552) and the shape-visibility fix (this build)

- **The census works:** about 75 to 250 shape display-list calls matched per frame, across 47 to 52 models.
- **The game hides individual shapes by its flat camera.**
  - WS2_swf_stadium draws 6 to 54 of its 96 shapes, depending on where the game camera is.
  - With the duel camera at (0, 13.8, -59) looking +z, every section-4 shape behind it is gone: SeatA4/B4/C3, polySurface36, FenceA4/B04/B05/C3, Fenceku3/4, SpotLight3, mizu4, kage3_1. So are the flag poles (hatapole1..3) and their shadows (kage7..9), and knaban06/07.
  - WS2_swf_avatarC (crowd) and WS2_common_island (17 to 106 of 236 shapes) behave the same way.
  - All their ResNode flags stay visible, so the skip is per shape.
- **Mechanism:** WSR's DrawResMdlLoop(byteCode) 0x80187250 checks the node's FLAG_VISIBLE, then skips the shape when `ResShpData.flag (+0x34) & 2` (FLAG_INVISIBLE, refs/ogws g3d_resshp.h; `ResShp::SetVisible` is inline). The other draw-path callee, 0x80187C20 (called after SetUpMdlZ 0x801877D0), is a leaf sort.
- **Writer:** func_802511DC, unnamed in MAP.txt. Of the 27 functions that call ResMdl::GetResShp, only it and 0x802A81D8 also set or clear bit 1 at +52.
  - It is the RP model's "set shape visible", reached only through vtable 0x806BA2F0 slot +0x40 (word at 0x806BA330 in main.dol), next to the node setter 0x80251A58 at +0x38.
  - No static bl caller and no `_traits.h` binding.
  - Arguments: r3 = RP model, r4 = shape index (ResMdl shape ResDic index), r5 = visible.
  - Body: ScnMdl = *(*(r3+68)) when *(*(r3+68)+4) <= 1; ResMdl = *(ScnMdl+0xE8); GetResShp 0x8016C420; r5 != 0 clears flag bit 1 (show), r5 == 0 sets it (hide).
- **Fix: new wrapper `WsrRpModelSetShapeVisible_802511dc`** (REGISTER_NATIVE_FUNCTION_AS, wsr_vr_culling.cpp).
  - Conditions: scene 4, `MkwVRObjectCullingEnabled()` false and `MkwVRPolicySessionActive()`.
  - A hide request for an environment model (name prefix WS2_swf_stadium, WS2_swf_avatar, WS2_common_island, WS2_common_sea, WS2_common_vr, WS2_common_under) becomes a show (r5 = 1) when the shape is visible at the call or the game showed it earlier in this Swordplay scene.
  - Shapes flagged invisible in the resource and never shown stay hidden.
- **TEMP log:** `[wsr-vr] shape-vis t= caller=<bl site> <- <2 backchain LRs> <model> shape=idx:name show|hide count= kept-visible=` at power-of-two counts per (caller LR, ResMdl, show/hide), up to 1500 lines.
- **Census reset fix:** the census and the wrapper's shown-set now reset on every return to Swordplay. A "left Swordplay" flag is set whenever the G3dProc wrappers run outside scene 4; the duel -> menus -> Showdown path keeps scene id 4 at both ends.
- **Still open:** Showdown's enemy Miis share one model (WS2_avaA4, 1 shape), so the per-model census can't tell instances apart.

## Shape-visible setter never runs (base_1797207030); draw-time env probe and fix (this build)

- **Result:** `WsrRpModelSetShapeVisible_802511dc` logged 0 `shape-vis` lines in a full duel + Showdown run, while the census still showed stadium shapes missing. So func_802511DC is not what hides them, and neither is its 0x802511DC hide-to-show fix. The wrapper stays registered and harmless.
- **Other ResShpData.flag (+52) writers checked:**
  - Functions that store to +52 and both set and clear bit 1: 0x801D14D4 (a large RP init function), 0x802511DC, 0x803AF800, 0x8046965C, 0x8055C704.
  - 0x802A81D8 only clears.
  - The 6 callers of the second GetResShp 0x8016C480 (incl. ScnMdl::Construct 0x80191FB0) and the only caller of 0x8016C3D0 (0x8025108C) don't write +52.
- **Draw paths:**
  - DrawResMdlDirectly 0x80187940 is called by ScnMdlSimple::G3dProc 0x8018FCD0, ScnMdl::G3dProc 0x801930C0 and eggScnMdlEx_BigThing 0x801B4664 (EGG draw with its own view matrices).
  - The four DrawResMdlLoop variants and SetUpMdlZ are called only from 0x80187940.
- **Skip inputs:**
  - DrawResMdlLoop(byteCode) 0x80187250 skips a DRAW op on ResNode flags & 0x100 or ResShp flag & 2.
  - SetUpMdlZ 0x801877D0 uses DrawResMdlReplacement visArray (*(r7+4)) by node id when present, else the ResNode flag.
  - The DRAW op is 8 bytes: op 4, mat idx at +1..2, shape idx at +3..4, node idx at +5..6, priority at +7; stride 8 (func_80187250 `r25 += 8`).
- **ScnMdlSimple::G3dProc DRAW path (func_8018FCD0):**
  - It calls the ScnObj callback *(obj+0xD4) through vtable +0x18 when exec-op mask *(obj+0xDA) & 0x10 and timing *(obj+0xD8) & 1.
  - It then calls DrawResMdlDirectly with r7 = *(obj+0x110) (mpByteCodeDrawOpa, refs/ogws g3d_scnmdlsmpl.h; offsets match WSR since mResMdl is at 0xE8 in both), r8 = 0, r9 = 0, r10 = drawMode *(obj+0x118).
  - RP's func_80252120 installs the RP model (+76) as that callback but only enables exec-op 2 (CALC_MAT); func_801A8B68 enables 4 (CALC_VIEW). Nothing found enabling DRAW_OPA.
- **New TEMP `EnvDrawPre`/`EnvDrawPost`** around both G3dProc wrappers. Scope: tasks 6 DRAW_OPA and 7 DRAW_XLU (refs/ogws g3d_obj.h), scene 4, environment models + WS2_swf_stage.
  - **Log:** `[wsr-vr] env-draw t= OPA|XLU <model> obj= ScnMdl|ScnMdlSimple bc= in-res|OUTSIDE-RES resBc= ops=<draw ops in bc>/<in ResMdl bytecode> hidden node= shape= vis= cb= mask= timing= cbFn= drawMode= gameCam= [shape:NSV flags]`, whenever any of those change per (model, task), up to 60 per model and 2000 in total.
  - **Fix:** VR session, culling off, environment model, for this draw only.
    - Applies to DRAW ops whose shape the census saw drawn in this Swordplay scene, or that passed all checks at an earlier draw: force ResNode flag 0x100 on, ResShp flag bit 1 off and visArray[node] = 1.
    - If the bytecode pointer lies outside the ResMdl, the ResMdl's own "DrawOpa"/"DrawXlu" bytecode (bytecode ResDic at ResMdl+0x10) is used instead.
    - All restored after the draw, where the value still equals what was written.
    - Every 5 s it logs `[wsr-vr] env-draw fix forced-ops= swapped-bytecode= eligible=`.

## The real part culler: RP func_802A7E10 (found from run base_1797208342), and a diagnostics switch

- **The env-draw probe confirmed the mechanism:** at draw time the hidden stadium/crowd/island parts have ResShpData.flag bit 1 (FLAG_INVISIBLE) set ("S" in the log). Node flags hide a few island/sea parts, and no visArray, bytecode swap or draw callback is involved.
  - The draw-time force-visible fix brought the stands back in the headset (user-confirmed).
  - It logged forced-ops ≈ 1.3M and swapped-bytecode = 0 over the run.
- **The writer:** the flag is written through pointers, so searches for stores to +52 missed it.
  - Setup **func_802A81D8**: for each shape of a model, it stores `&ResShpData.flag` (GetResShp 0x8016C420 + 52) into the culler object's pointer array, sets each state byte to 0xFF and clears bit 1.
    - Culler object: +0 owner, +4 u16 count, +8 u8* state, +12 u32* flag pointers.
    - Then it calls 0x802A8044, which sets state bit 0x40 ("use AABB") from each part's bounds proportions.
    - Called from 0x80275750 (island group), 0x8062A504 (Swordplay) and 0x8038D50C.
  - Per frame **func_802A7E10**: r3 = culler, r4 = RP view (near at +96, planes at +264..+308, the same layout as the RP sphere test 0x801CFB80), r5 = view bit.
    - For each part: state & 0x40 → AABB test 0x802A95B4; otherwise a sphere-vs-planes test.
    - Visible → `*ptr &= ~2`, `state |= 1<<r5`; culled → `*ptr |= 2`, `state &= ~(1<<r5)`.
    - Called from 0x802745A8, 0x80629EB8 and 0x8038D1C4. It was statically bound in shard_3c0af78bc6c39a8236ee7592_traits.h.
- **Fix: `WsrRpPartCuller_802a7e10`** (REGISTER_NATIVE_FUNCTION_AS). The build drops the trait for registered addresses, as it does for 0x801CFB80: after the rebuild 0x802A7E10 is in no `_traits.h`.
  - With `vr.object_culling = false` and `MkwVRPolicySessionActive()`, it marks every part visible for that view (clears bit 1, sets the view's state bit) without testing.
  - Otherwise it runs the game's code.
  - Not scene-specific: it applies to any sport whose models use this RP culler.
  - Logs `[wsr-vr] part-culler bypass culler= parts= viewBit= scene=` for the first 32 calls.
- **Diagnostics switch `WsrVRCullDiagEnabled()`** (wsr_vr_scene.h), on only with env var `WSR_VR_CULL_DIAG=1`. All TEMP culling diagnostics are now off by default, including the env-draw probe and its force-visible fix, which the culler bypass replaces.
  - Reason: guest-pace showed the guest loop at 40-45 fps in Showdown while vr-worker render stayed at 4-6 ms with no late frames. So the slowdown is guest-thread time, and the audio (guest-clocked) stutters with it.
  - Slow seconds (<55 fps) per run were about 12-29 before, and 66 with the env-draw build.
  - The switch covers: draw census, proc-chain, scnobj-option, node-vis, vis-buffer, scn-group, node-visible, rp-hide, shape-draw census (and its GX display-list and CopyDisp hooks), env-draw, imm-draw.
  - guest-pace and the cull-stats counters stay on.

## Part-culler bypass result (base_1797209214) and GX thread for the Showdown slowdown

- **The part-culler bypass works.** The env-draw force-visible fix is now gated off with the diagnostics, yet the stands stayed (user: "no change on culling"). `part-culler bypass` fired from the menus onward (island cullers 236 and 72 parts).
- **Still hidden: model-level, not part-level.** The draw census from base_1797208342 lists:
  - mostly shared island ambient objects: WS2_common_avaC1 (crowd), WS2_common_FlagA1, WS2_common_windmill, WS2_common_bird, WS2_common_hawk, WS2_common_yadokari;
  - the Showdown enemy Miis (WS2_avaA4);
  - swords, protectors and the balloon.
  - These go "gone" (not even CALC_WORLD) or "not-offered" (no GATHER). The earlier rp-hide and front-angle checks said several aren't behind-camera culls, and some are probably drawn as ScnObjGatherExScnMdl instances the census can't see. So they need the user's list of what is actually missing on screen.
- **Showdown slowdown is game-thread time.**
  - guest-pace in base_1797209214: Showdown 37..52 fps, duel dips to 41..50, with steady 20..30 ms frames.
  - vr-worker render stays at 4-6 ms.
  - With `video.gx_thread` unset, the PC default is off (runtime_config.h `GxThread()`: on by default only on Android, "where the game thread is the bottleneck"), so all host GX work (FIFO decode, aurora encoding) ran on the game thread.
- **Set `gx_thread = true` under [video]** in build/out/UserData/Config.toml (backup in the session scratchpad). The smoke test showed `[gx] GX thread started (16 MiB command ring)` and ran 12 s.
  - VR drains the GX thread before submit (openxr_integration.cpp GxThread::Drain); VI posts present and begin-frame to it.
  - With it on, the frame log also prints GX thread stats (busy %, drain and space waits per frame).

## Houses, trees, cars, umbrellas (user report) and lighter default logging (this build)

- **The user reports houses, trees, cars and umbrellas among the objects that still hide.**
  - No such separate models are registered in Swordplay: the full model list from base_1797208342 `shape-draw register` lines has only common_* ambient models (FlagA1, airship, avaC0/C1, bird, cruiser_ef, fountain, hawk, windmill, yadokari), island/island_L/R/V, sea, under, vr/vr_E/vr_N, sun, plus the swf_* and result-banner models.
  - So these are parts of WS2_common_island (236 parts), island_R (72) or island_L (10).
  - The island's node-flag hides (9 nodes: Island_16/17/17b/19b/19c/20b/20c/21/22_Model) are variant selection (19 vs 19b vs 19c), not view culling, and are left alone.
- **Now on by default (cheap, log only):**
  - the env-draw probe; its force-visible fix still needs WSR_VR_CULL_DIAG=1;
  - rp-hide;
  - `part-culler bypass culler= model= parts= viewBit= scene= caller=`, once per (culler, view bit, scene). The model is named via the first flag pointer - 52 → ResShp → +4 toResMdlData → ResMdl name at +0x48.
- **What the next run shows:** whether island parts are still hidden at draw time in Swordplay ("S" = part flag, "N" = node flag in env-draw lines), and which cullers run there.

## base_1797210264 results, guest-thread sampling profiler (this build)

- **User report:** houses are back; umbrellas, cars and "some other things" still sometimes vanish. Showdown audio no longer chops with `gx_thread = true`, but is sometimes laggy or missing.
- **Culling data:**
  - `part-culler bypass` covers island (236) and island_R (72) via caller 0x8027464C, stadium (96) via 0x80629F08 and avatarC (97) via 0x80629F44.
  - At draw time no part is hidden by flag ("shape=0") in any env model.
  - Island node hides are fixed per mode: 40 draw ops in the duel, 37 in Showdown, the Island_16..22 variant nodes.
  - island_R/L, under, vr_E/N, avaC1, windmill, bird and hawk are never drawn in Swordplay even in the flat game (per the earlier proc-chain notes).
  - No separate umbrella or car models exist among the G3dProc-visible models.
  - EGG ScnMdlEx draw 0x801B4664 (callers 0x801BA3B4, 0x802742DC, 0x8028CC08, 0x8028D5B4): r3 ScnMdlEx, r5/r6 opa/xlu, r7 bytecode flag. Without r7 it calls G3dProc 6/7 (seen by our wrappers); with r7 it calls DrawResMdlDirectly, with replacement ScnMdl+324 only for type 1 (ScnMdl).
  - 0x8028D5B4 is an EGG EFB-capture screen effect, not a prop renderer.
  - **Open:** what the user sees vanishing (mode, place, and whether it is tied to head turns or to the game camera).
- **Showdown pacing:** guest 43..55 fps (duel mostly 60 now). No audio "output queue full" drops. Lag or missing sound points at the guest AX callbacks bunching up on long guest frames, so the fix is guest frame time.
- **New TEMP profiler `WsrVRStartGuestProfiler`** (end of wsr_vr_culling.cpp, Windows only).
  - Guest threads are fibers on one host thread (host_context.cpp). Started from the ScnMdlSimple G3dProc wrapper (guest thread) in scene 4. `WSR_VR_PROFILE=any` profiles every scene (testing); `=0` disables it.
  - A sampler thread does Sleep(1), SuspendThread, GetThreadContext, then RtlLookupFunctionEntry/RtlVirtualUnwind up to 12 frames (frameless fallback only for the innermost frame, Rsp kept within 1 MiB), then ResumeThread. No heap use while suspended.
  - Measured ~640 samples/s.
  - Every 10 s or on a Swordplay mode change it prints `[wsr-prof] mode= secs= samples= base=`, then `leaf` (top 30) and `incl` (top 60, once per sample) RVA:count lists. RVA 0xFFFFFFFF = outside the exe.
  - Offline: `llvm-nm -n --defined-only WiiCompiled.exe` plus scratchpad tools/profsym.py (image base 0x140000000) gives % self / % on-stack per symbol; filter with a mode arg.
  - Menu test (base_1797210871): 59% idle in OSSleepThread/ReceiveMessage. **29% in GX::DrawDone (0x800350E0) called from func_802A862C (island/sun code, also calls SinCosFIdx), which drains the GX thread (GxThread::Drain)**: a per-frame CPU/GPU sync.

## Showdown audio: GXDrawDone starved the sound thread; sleeping DrawDone (this build)

- **User report (run base_1797211301):** audio still broken; cars vanish in the duel, trees in Showdown.
- **Profiler, mode 2 (Showdown):** 62% of game-thread samples are inside `GX__DrawDone_800350e0`, reached from func_802A862C ← func_8026C268 ← func_8026928C, waiting in `GxThread::Drain`. The duel shows 58%. Guest pace 43..60 fps.
- **Audio log:** `output queue full ... dropping blocks` appears once in the duel. audio_backend.cpp only reports the first drop, so it may be frequent.
- **Cause:**
  - Guest threads are fibers on one host thread. The HLE DrawDone blocked that host thread in `Drain()`.
  - The wait callback (`ServiceGuestTimingDuringAuroraFrameWait`) still ran VI/alarm/AX callbacks, but OS_HLE_ProcessAlarmsDeferred raises the scheduler-disable count, so no guest thread switch happened until DrawDone returned.
  - The NW4R sound thread woken by the AX callback therefore waited ~10 ms a frame.
  - The SDK's GXDrawDone instead sleeps the caller on the finish queue, so other threads run.
- **Fix in gx_stubs.cpp:** `GX__DrawDone_800350e0` now takes `CpuContext*`. The catalog entry in src/runtime/include/guest_abi/native_cpu_calls.inc changed to `(CpuContext* ctx)` and `MKW_KNOWN_TYPED_NATIVE(800350E0, ..., cpu)`. The new DrawDone:
  1. posts GXDrawDone_gx and a non-blocking fence (new `GxThread::PostFence()` / `FenceDone()` in gx_thread.cpp/.h);
  2. spins ≤200 µs;
  3. loops `OS__SleepTicks_HLE_8004f180` with 0.25 ms (kTicksPerSecond/4000 = 15187 ticks, r3:r4, restored after) until the fence passes;
  4. if a sleep returns in <50 µs (cannot park: scheduler disabled or context mismatch), falls back to `Drain()`.
  - **Kill switch:** `WSR_GX_DRAWDONE_SLEEP=0` restores the old blocking drain.
  - **Menu run base_1797212010:** DrawDone → OSSleepTicks → OSSuspendThread → SelectThread on the stack, with no "cannot park" or "failed to switch away" lines. Alive at 50 s.
- **Profiler** now also samples the GX consumer thread (`GxThread::NativeThreadId()`, OpenThread). Lines read `[wsr-prof] thread=guest|gx mode=...`; profsym.py takes `<nm> <log> <mode|all> <guest|gx>`.
  - Menu GX thread: 54% idle; aurora fifo process 24%; texture creation (`new_static_texture_2d`/DecodeTiled) 14%.
- **Shape census only:** `WSR_VR_CULL_DIAG=shape` turns on just the shape-draw census (`WsrVRShapeCensusEnabled`). It prints `[wsr-vr] shape-draw t= <model> drawn= missing=[...] returned=[...] gameCam= camFwd=` whenever a model's set of drawn shapes changes, for finding the vanishing cars and trees.

## Run base_1797264381 (sleeping DrawDone in the headset) and census via config

- **User:** "I think the audio might be better." Trees (Showdown), cars (duel) and Miis are still culled.
- **Sleep path confirmed in VR:** Showdown guest stack shows GX__DrawDone → OS__SleepTicks_HLE → OSSuspendThread → SelectThread (62%). No "cannot park" lines and no audio "output queue full".
- **Guest pace still 38..60 fps:**
  - The GX consumer thread is 76% busy in Showdown: aurora fifo process 51%, GX__CallDisplayList_gx 42%, texture creation and copies ~15%.
  - The game waits each frame for it (DrawDone), so guest work and GX work don't overlap. That is the next frame-rate lever.
- **The census never ran** in that session (no `shape-draw` lines; the env var did not reach the game). It is now also switched by `[diagnostics] wsr_shape_census = true` (runtime_config.h `DiagnosticsWsrShapeCensus`). That is set in build/out/UserData/Config.toml for the next run, so **remove it afterwards**. The first scene-4 query logs `[wsr-vr] shape-draw census ON|off`.
- **Headset-driven game camera (`[vr] headset_camera`)** is still off (attempt 3 failed). So every remaining cull still sees the game's flat camera, and the leftovers are game code with its own camera tests outside the three bypassed ones.
  - EGG::Frustum::CopyToG3D_Perspective 0x801BEB38 and func_80248C88 are the only callers of g3d Camera::SetPerspective 0x80188E60.
  - RP model exec-option setter func_80250F1C (virtual, r4 → *(r3+60), toggles option 5 DISABLE_CALC_VIEW via the ScnObj vtable +32) hides the Mii avatars.

## Run base_1797265049 (duel, Speed Slice, Showdown): audio fixed, Showdown motion choppy

- **User:** "The showdown audio is definitely fixed but the movement is still choppy." (Culling not mentioned this run.)
- **Choppiness = guest frame rate, not the headset renderer:**
  - `[wsr-vr] guest-pace`: Speed Slice holds 60.0 fps. Showdown's busy stretches run at 45..50 fps, with 30..44 frames a second over 20 ms. The duel dips to 52..57 fps.
  - `[vr-motion]`: Speed Slice blends ~91 of 91 headset images a second; Showdown only 31..45, with 15..27 `discontinuous`. aurora.cpp `seal_frame_locked` marks a scene discontinuous when the guest frame gap exceeds 1.5 intervals (`scheduleBase - boundary > interval*3/2`), so each late guest frame shows unblended images, which reads as judder.
  - The OpenXR compositor itself is steady: 90 cycles a second, no skipped slots, render ~3-4 ms.
- **Profile, Showdown (58k samples):**
  - Game thread: 60% asleep in GX__DrawDone (waiting for the GX thread).
  - GX thread: 25% idle in its condition variable and 5% waiting for the VR worker to seal. fifo process_all 49% and GX__CallDisplayList_gx 40%, versus 31% and 21% in Speed Slice.
  - 73% of GX-thread leaf samples are outside WiiCompiled.exe. Dawn is a separate DLL (webgpu_dawn.dll, MSVC build, no symbols), and so are libc++ and the UCRT, so that time could not be named yet.
- **Census result:** during play no island, stadium or avatarC shapes toggle; only small whole models do (WS2_common_avaC1 crowd, bird, hawk, FlagA1, swf_balloon, fountain). So the vanishing trees and cars are not ScnMdlSimple shapes dropped by the game. They are drawn or hidden by a path the census does not cover. Census switched off again (`wsr_shape_census = false` in build/out/UserData/Config.toml).
- **Profiler extended** (wsr_vr_culling.cpp, TEMP): samples whose innermost frame lies in a DLL now also feed
  - `[wsr-prof] xleaf <rva>:<n>`: the innermost exe frame, which of our calls into the DLL costs the time;
  - `[wsr-prof] mods <dll>:<n>` and `[wsr-prof] dleaf <dll>+<off>:<n>`: resolved at flush with GetModuleHandleExW, offsets in 256-byte buckets.
  - profsym.py prints these three sections too.
- **Where the Showdown frame goes:** the GX consumer loop spins in `std::this_thread::yield()` before it sleeps (gx_thread.cpp ConsumerLoop, `kConsumerSpinBudget`). The menu run base_1797265725 with the new profiler shows those ntdll samples attributed to ConsumerLoop (16% of GX samples), so they are idle time.
  - Net of the condition-variable wait, the spin and the wait for the VR worker's seal, the GX thread is busy ~55% of a Showdown frame (~11 ms). The game thread computes ~40% (~8 ms) and sleeps in DrawDone the rest.
  - 8 + 11 ≈ the whole 20 ms frame: the game computes frame N, posts its draws quickly, then waits while the GX thread processes them. Guest and GX work are fully serialized.
- **GXDrawDone frame overlap (new, opt-in):** `[video] gx_overlap_frames = true` (runtime_config.h `GxOverlapFrames`; env `WSR_GX_OVERLAP=0|1` overrides). Logs `[gx] GXDrawDone frame overlap ON|off (sport scenes)` once.
  - gx_stubs.cpp `GX__DrawDone_800350e0`: in sport scenes (`WsrVRCurrentSceneId() >= 4`) and with the same scene as the previous call, DrawDone waits for the last DrawDone fence of the *previous presented frame* instead of its own (`DrawDoneWaitTarget`). vi.cpp calls the new `GxDrawDoneFrameBoundary()` just before it posts `GxPresent_gx`, which latches that fence. After more than 4 DrawDone calls without a present it falls back to the previous call's fence.
  - The game computes frame N+1 while the GX thread draws N. Expected: ~max(8, 11) ms a frame instead of ~20. Games call DrawDone more than once a frame (the menus twice, 120 calls/s), so "previous call" alone could be the same frame.
  - `WSR_GX_OVERLAP=any` also overlaps outside sport scenes, for menu testing.
  - TEMP `[gx] drawdone <s> calls= overlapped= waited= wait-ms avg= max= scene=` every 5 s.
  - **Menu A/B (30 s each, previous-call version):** off (base_1797266175): ~60% of calls wait, avg ~2.2 ms. `any` (base_1797266207): 1..5 waits per 600 calls; scene 2 still waits on 196 of 775 calls. Both alive.
  - Still correct: the frame's VR anchor, camera view, present schedule and content tag are latched on the game thread and posted through the GX ring with that frame's commands (vi.cpp `GxPresentRecord` / `GxPresent_gx`), so they stay paired. Nothing else syncs with the GX thread (DrawDone and openxr Shutdown are the only `Drain()` callers; there are no GX→guest read-backs).
  - Risk: the GX thread reads display lists (`GX__CallDisplayList_gx`), indexed matrices (`GX__LoadPosMtxIndx_80039b30_gx`), vertex arrays (`GX__SetArray_80034900_gx` keeps guest addresses) and textures from guest memory when it runs, so some of them can be one frame newer than the rest. Expected effect: at most a one-frame glitch on CPU-animated geometry. The first DrawDone after a scene change waits for everything.
  - Set to `true` in build/out/UserData/Config.toml for the next Showdown test. Turn off with `gx_overlap_frames = false`.
  - **Menu A/B, previous-frame version (30 s each):** off (base_1797266315): ~58% of calls wait, avg 2.3 ms; scene 2 waits on 336 of 771 calls. `any` (base_1797266347): scene 0 has 0 waits in 602 calls; scene 2 has 26 waits of 777 (avg 1.1 ms). No GX faults, both alive.
  - **Not yet verified in the headset:** Showdown frame rate, visual glitches, audio with overlap on. The build passes the smoke test.

## Showdown overlap result (headset) and the cull frustum aimed along the headset (this build)

- **User, after the overlap run:** Showdown "may be a little improved, but its still a little jittery".
  - **TODO (deferred by the user):** Showdown frame pacing is still a little jittery with `gx_overlap_frames = true`. Next levers are GX-thread cost (aurora fifo processing, CallDisplayList, texture creation; see the xleaf/mods profiler lines). Keep `gx_overlap_frames = true` for now.
- **Focus now:** trees (Showdown), cars (duel) and Miis still vanish. Once fixed, move to the next sport.
- **They are separate island prop models drawn without g3d G3dProc**, which is why the shape census never saw them.
  - Static/StageArc.carc holds Tree/WS2_common_tree{,2,3} (LOD models `_M`/`_H`), Car/WS2_common_car, Parasol/WS2_common_parasol, Audience/WS2_common_avaC0/avaC1 (walking Miis) and more. Name strings are at 0x8066D792.., 0x8066E2E0.., 0x806BD040...
  - The tree class (vtable 0x806BB2A0; calc 0x802870E0, draw 0x80286D34 at vtable +0x28) draws through a shared instancer. That instancer is RP culler-base subclass vtable 0x806BEA40 (ctor 0x802AEA20, base ctor 0x802A9F3C: +4 count, +8 u8 per-view state bits, +0xC vtable; draw 0x802ADD64 loads each visible instance matrix and calls ResShp draw 0x8016DCF0).
  - Draw 0x80286D34 skips an instance when its view bit is clear, or when its screen size (instance +0x60 + 4*view) is at or below the type's threshold (type +0x1C). Below type +0x14 it draws a GX billboard (GXCallDisplayList at 0x80286F08).
- **The cull:** func_8026C510 is the island ambient view update (called from the per-frame island code).
  - For each view it fills an RP cull frustum with func_802A9C04 (0x8026C5F0), then calls the prop systems (0x80289440, 0x8029BFC0, 0x8029A688, 0x80287D00 trees, 0x8029FCAC cars, 0x8028088C, 0x80290388, 0x802A1FEC).
  - For each object in its list (bounding sphere at *(mgr+0xC4) + 16*idx) it tests against that frustum, inline: culled if near(+0x60) > -z + r or any side normal·c >= r.
  - If visible, size = r * (+0x88) / (-z + r), stored per view. The view bit is set if size >= threshold. Behind the flat camera the size is negative, so no frustum anchored at the flat camera can keep those objects.
- **RP cull frustum** (0x138 bytes), filled by func_802A9C04 (r3 frustum, r4 source matrices, r5 camera params) or copied by func_802A9B38:
  - +0x00 world-to-view 3x4; +0x30 its inverse;
  - +0x60 near, +0x64 far, +0x68 near/(far-near);
  - +0x6C aspect; +0x7C/+0x80/+0x84 viewport scale and centre offsets; +0x88 cot(fovy/2) (half-height at near = near / +0x88);
  - +0x90..+0xA4 world AABB of the frustum corners; +0xA8..+0x107 six world planes; +0x108..+0x134 four view-space side normals.
  - Built by **func_802A979C** (callers 0x802A9BD8 and 0x802A9CC4).
  - Readers found by scanning for loads of +0x108..+0x134: 0x801CFB80 and 0x802A7E10 (already bypassed), 0x8026C510, the AABB test 0x802A95B4 (planes at +0xA8: culled when n·p + d > 0 at the nearest vertex), and helpers that use the frustum's own view matrix: 0x802965EC, 0x8038879C, 0x80399A70, 0x803CD6A4, 0x803D56D8, 0x805ADB10.
- **Fix: wrapper `WsrRpCullFrustumBuild_802a979c`** (REGISTER_NATIVE_FUNCTION_AS, wsr_vr_culling.cpp). The build dropped its trait: after emit-build-shards no `_traits.h` names 0x802A979C.
  - Conditions: VR culling off, VR session active, and `WsrVRHeadCullView` (new, wsr_vr_policy.cpp; declared in wsr_vr_scene.h) accepts the frustum.
  - `WsrVRHeadCullView` accepts when: scene 4, immersive first-person, head tracked, rig pose valid, and the frustum's view is either the main camera or a copy.
    - Main camera: within 6 u and forward dot > 0.97 of `last_scene_view`, the view the stereo capture last read; one frame old, so camera motion is allowed. Reflections are excluded (det outside 0.9..1.1).
    - Copy: an exact copy of the view it returned in the last frame.
  - It returns the headset's world-to-head view, using the same math as the old headset-camera code, now factored into `HeadWorldViewLocked`.
  - The wrapper writes that view to +0x00 and its rigid inverse to +0x30. For the builder only, it lowers +0x88 to cot(70°), giving about a 140° vertical and 157° horizontal frustum, then restores +0x88. So the LOD screen-size scale is unchanged. Then the game's builder runs.
  - The render camera and projection are not touched. Every frustum test (props, RP spheres, AABBs, sport helpers) now follows the headset. LOD distances are measured from the head.
  - Logs: `[wsr-vr] cull-frustum head override frustum= caller= near= far= projScale= inverseErr=` for the first 8 overrides (inverseErr checks that +0x00 * +0x30 = identity); `[wsr-vr] cull-view n= main|copy game=(pos) fwd= -> head=(pos) fwd=` at power-of-two counts.
  - Risk: game logic that asks "is it on screen" through these helpers now uses the headset view. More objects are drawn (wider frustum), so GPU and GX cost rise a little.
  - Smoke test (base_1797267672, no headset): alive; the override only runs in a headset session.

## Headset run base_1797268177: culling fixed; menus smeared with frame overlap; car glow

- **User:** "WOW! That worked for culling." Trees, cars and Miis no longer vanish. The cull-frustum override ran as intended: `cull-view main` lines show the game camera replaced by the head (e.g. game=(1.6,13.8,-59.7) → head=(1.6,11.8,-44.0)), inverseErr=0.0000 (the +0x30 inverse layout is confirmed), near 0.50, far 110000, projScale 2.145.
- **New problem 1: menus smeared after menu → VR → menu** (screenshot: the virtual-screen menu streaked horizontally). That menu is still scene 4 (the Swordplay mode menus keep scene id 4), so the GXDrawDone frame overlap was active there.
  - The log has 11 `[gx] GX guest pointer: memory error at 0x41439800 / 0x3f459800 / 0x434a4850 ...` (float- and text-like values read as pointers), all in scene 4 with overlap on and before the first cull override. No earlier run (40 checked) has any.
  - So the GX thread read guest memory the game had already reused. With overlap, the game runs a frame ahead and rewrites display lists, vertex arrays and textures that pending commands still point at. The SDK's DrawDone contract (single-buffered data is safe after DrawDone) is broken by design.
  - **Action:** `gx_overlap_frames = false` in build/out/UserData/Config.toml (the code stays, opt-in, default off). Smoke test base_1797268853: `frame overlap off`, alive. The Showdown pacing TODO stays open; a safe overlap would need the GX ring to snapshot the referenced guest data at post time.
- **New problem 2: cars show a "weird overlay" (orange glare) in VR.** No screenshot received yet. What is known:
  - The car manager (setup around 0x8029FF64..0x802A01E8; name base 0x8066E3B8: +0x41 WS2_common_car, +0x50 car_shadow, +0x66 car_light, +0x7B car_light2) makes RP instancers (vtable 0x806BEA40).
  - car_light is made with ctor 0x802AE944 only when *(*(r13-0x326C)+0xBC) == 2. car_light2 is made always, with instancer mode 1 (setup 0x802AE8FC, r6 = 1 → +0x20). Mode 1 in draw 0x802ADD64 (0x802AE000) loads each instance matrix × view and sets GXSetTevColor(1, per-instance colour) before the shape draw.
  - Per frame (around 0x8029FB6C..0x8029FC5C) each car copies its own world matrix into the car, car_light and car_light2 instancers and writes the cull mask into their state bytes. car_light2 is only filled when car+0x5C != 0, with colour car+0x90..0x93; the alpha at +0x93 fades by 3 a frame, driven by 0x8029F584 (car inside a region AABB) and 0x802A02A4.
  - So the glow is a mesh attached to the car, not a camera-facing sprite. Next step: a screenshot to see what is wrong (draw order, depth or size), then look at its material (Car/G3D/WS2_common_car.brres, car_light2).

## Headset run base_1797269210: car "glare" is eye-space lighting; Miis still vanish (this build)

- **User:** culling fixed for trees/cars/houses. The menu screenshots in this run look normal with overlap off (no `memory error` lines). Cars show a white sheen that comes and goes and moves (screenshots: the same car white in one frame, blue in the next, at the duel "Point the Wii Remote" screen). Also "Swordplay Miis are still culled".
- **Car code decoded** (paired singles via a scratchpad decoder): it computes velocity +0xA8 = pos(+0x9C) - prev(+0xB4) and stores dot(axis +0x68/78/88, velocity) at +0xEC. Every 16th frame per car (car+8 & 0xF == counter & 0xF) it sets car+0x5C = 0xFF on a speed drop (dot(axis, Δvelocity) < *(r13-0x72A8)) or slow speed (< *(r13-0x72A4)). So car_light2 is the brake/tail light glow, not camera-dependent.
  - The car body instancer is mode 1 too: per-instance TEV colour = car+0x90..0x93 (set at 0x8029FEC8). Alpha +0x93 fades by 3 a frame toward *(r13-0x7260) (0x802A02A4) while the car is inside a region of the *(r13-0x326C)+0x34 list (0x8029F584).
- **Cause of the moving sheen: aurora's stereo replay rotated normals but not lights.** gfx/common.cpp `write_stereo_uniform` composes every normal matrix with the eye's viewFromScene (normals move into eye space). The GX lights (`ubuf.lights`, gx::Light {pos, dir, color, cosAtt, distAtt}, 80 bytes, GX::MaxLights = 8) stay in the game camera's view space. So N·L, and the specular half-angle (GXInitSpecularDir puts pos far along -half, dir = half), change whenever the head and the flat game camera point differently: a glossy car flashes white as the head or the game camera moves.
- **Fix (aurora):**
  - `UniformReplayLayout::lightsOffset` (gx/shader_info.hpp) is the byte offset of the light array, recorded in `build_uniform` (gx/shader_info.cpp) as `buf.size()` just before the lights are appended; it is 0 without lighting.
  - `write_stereo_uniform` (perspective path) transforms each light's pos with viewFromScene (affine) and its dir (linear) after the normals, using the same mirrored/non-mirrored matrix. Bounds are checked against the uniform size.
  - Not done: the frame-interpolation rebase (frame_interpolation.cpp compose_normal with s_currentFromPreviousView) still leaves lights alone. That is a small per-frame rotation.
- **Miis:** the RP model flag 0x80 (+8) that func_80250F1C turns into ScnObj option 5 DISABLE_CALC_VIEW is set by 0x8024E4A8 / 0x8024E4D4 whenever the model takes its matrix from a parent (+0x3C). That is matrix ownership, not culling. Which Miis vanish (duel stands, Showdown enemies, island spectators) still needs the user's description.
- Build + smoke test base_1797269678: alive.

## Headset run base_1797271469: car paint still flickers (it's an env map); Showdown enemies ahead vanish (this build)

- **User:** the car "glare" is the paint, and it's still glitchy (same car orange in one frame, white in the next). Showdown: "the view automatically focuses on the Mii that's closest to the start, so if you run ahead, all of the miis in front of you disappear and the ones behind you (close to the start) are the only ones that are present."
- **Car colour is not mixed up between cars:** the car's vtable+0x1C (0x8029F9D8, called by the island culler with the per-view mask) writes matrix (+0x10, index*0x30) and tint (+0x18, index*8+4 = car+0x90..0x93) into the same instance slot of manager+0x80+type*4. The draw (0x802AE000) loads pos/nrm matrices, `GXSetTevColor(1, tint)` (posted in order through GxThread), then the shape. Interpolation also keeps the current draw's uniform bytes (only matrices are blended).
- **The paint is an environment map.** WS2_common_car material mt_car_00 (Stage.carc Car/G3D): 3 texgens; texgen 2 is XF 0x1042 = 0x5086 (STQ, ABC1, source row 1 = NORMAL), post 0x1052 = 0x106 (normalize, PTTEXMTX index 6).
  - The instancer's draw setup (0x802ADD64) sets texgen n = instancer+0x24 to GX_TEXMTX(n) via GDSetCurrentMtx (0x8017F170; default table 0x8066EB88 = 0x3C identity). When +0x24 != -1 it branches to 0x802AE1D0, which per instance computes MTX34ToMTX33(view * instance) (0x8013C130) and loads it as that texture matrix (0x8017F1F0).
  - **Cause:** aurora's eye replay rotated positions, normals and (last build) lights into each eye, but left texture matrices as recorded. So the reflection lookup used the flat game camera's rotation: it jumps when that camera cuts or pans, which the player doesn't see.
- **Fix (aurora):**
  - `UniformMatrixLayout::normalTexgenMask` (gx/gx.hpp) is computed with the matrix layout (gx/shader_info.cpp): compact postex indices read by a sampled texgen with src GX_TG_NRM, type MTX2x4/3x4, a literal matrix (not identity, no per-vertex index).
  - It is carried as `UniformReplayLayout::normalTexgenMatrixMask`. `write_stereo_uniform` (gfx/common.cpp) pre-multiplies the 3x3 part of each such matrix (excluding those already eye-transformed as position matrices) by the eye's viewFromScene rotation, keeping the translation column.
  - Projection-mapped texgens (src POS) are untouched.
- **Showdown enemies:** the hide bit only fires for defeated enemies (rp-hide), so the enemies ahead are not culled by the renderer. They depend on the game's wave/progress logic.
  - New TEMP `enemy-watch` (wsr_vr_culling.cpp, CensusNoteProc, always on in scene 4) logs each WS2_avaA4 ScnMdl's change between gathered (G3dProc task 5 within 250 ms), updated-only (task 1) and gone, with world position, game camera and distance; summary every 5 s; 1500-line cap.
- Build + smoke test base_1797272390: alive.

## Headset run base_1797272847: Showdown enemies culled by the game camera (fixed); cars still sometimes untinted (diagnostic) (this build)

- **User:** cars more consistent but still often broken (a white car in the duel). In Showdown, after walking ahead, some invisible Miis were still hit by the sword.
- **enemy-watch:** Showdown enemies are never gathered (only P1's own WS2_avaA4 is). Many are updated-only, and some go gone and come back. So they're drawn through the RP per-frame model list, not the gather.
- **Cause (verified in main.dol):**
  - RP per-frame draw list: `0x8024E374(model)` appends to *(r13-0x3364) (link +0x24), and layer 0x80252924 inserts that list into the draw group.
  - The Swordplay fighter draw (0x805F81F0..) calls it for the body (+0x1C) only when `r31 = func_805F2630(fighter+0x10)` = `805F2688(f,0) || 805F2688(f,1)`. Sword/parts go through `0x80643EA4(wrapper, flag)` (SetMtx, calc 0x8024E3AC, entry 0x8024E374).
  - `func_805F2688(fighter, view)`: false if *(fighter+0x64)+0xC4 == 0 or the draw level `+0x11C + 12*view <= 0`. True for players (type +0xC == 0/1). Enemies also need size `+0x120 + 12*view >= lerp(*(r13-0x49E0), *(r13-0x49DC), *(manager+0xB0))`, where manager = *(*(*(r13-0x2130)+0x158)+0x44)+0x94.
  - `func_805F2750(fighter, view)` (callers 0x805FBCCC, 0x805FBDF0) computes point +0x140 and calls `0x8035F238(camera+0x5C, camera+0x60 view, point, radius)` with camera = *(*(r13-0x2130)+0x158 + view*4)+0x44.
    - On failure: level 0.
    - On success: size = -r * (+0x08) / (+0x4C view z); level 4/3/2/1 from thresholds at *(r13-0x2130)+0x170 +0x44/+0x48/+0x4C; players forced 4.
  - `0x8035F238` is a sphere test against the row-major 3x4 view: z = row 2 to +0x4C, x/y to +0x44/+0x48; near/far from +0x0C/+0x10/+0x50; sides from +0x14/+0x1C and +0x30/+0x34. Callers: 0x805F2828 (Swordplay) and 0x8046B308.
  - So enemies the flat camera can't see (it aims at the nearest enemy) were never drawn, though still alive and hittable.
- **Fix:** `WsrSwfCameraSphereTest_8035f238` (wsr_vr_culling.cpp, registered at 0x8035F238; emit-build-shards dropped its trait).
  - Only for lr 0x805F282C, VR culling off, session active, and `WsrVRHeadCullView` accepting the view.
  - It temporarily replaces the view at r4 with one at the head position aimed straight at the point, calls the original, then restores it. Side tests pass; near/far and the size use the true head distance. So enemies are culled only by distance (too small), never by direction.
  - Logs `[wsr-vr] swf-sphere ...` (12 lines) or `swf-sphere no head view` (4 lines).
- **Cars:** the game's only tints are (r13 = 0x806F87C0; picker 0x8029F684, written at 0x8029FEC8):
  - *(r13-0x725C) = FF780000 orange, *(r13-0x7258) = 0ABE0000 green, *(r13-0x7254) = 0078FF00 blue;
  - alpha +0x93 = 0xFF, or *(r13-0x7260) = 0x78 inside the 0x8029F584 regions. No white.
  - mt_car_00 TEV (ResTev at mat+0x28): stage0 TEXC(map0) * RASC; stage1 + TEXC(map2, env) * A(TEVREG1) (0xA0/255); stage2 (CPREV + lerp(CPREV, C0 tint, TEXA map1)) / 2; stage3 * A0.
  - Chan0 ctrl 0x702 (diffuse clamp, spot attenuation, no specular): the light rotation is correct for it. Material and ambient colours are white.
  - A white car means the tint is missing. TEMP aurora `[env-tint]` log (gx/shader_info.cpp build_uniform): every 5 s, a histogram of TEVREG0 for perspective draws with an env texgen, plus draws that don't read TEVREG0.
- Build + smoke test base_1797273537: alive.

## Swordplay fixes, build base_1797274516 (2026-12-14)
- **Showdown enemy sphere-test wrapper never ran** (log base_1797274147: 0 `swf-sphere` lines in a Showdown run).
  - Cause: the translated callers reach 0x8035F238 through `InvokeDirectCpu<0x8035F238u>` and do not set `lr`, so the `lr == 0x805F282C` check always failed.
  - Fix: the caller is now recognised by its view and the scene:
    - scene 4;
    - r4 == cam+0x60, where cam = `*(*(*(r13-0x2130)+0x158) + 0x44 + v*4)` for v = 0, 1;
    - path verified in the generated loc_805F27F8: lwz -0x2130(r13); lwz 0x158; add view*4; lwz 0x44; addi 0x60.
  - Correction to the earlier note: the camera table is `*(mgr+0x158)` indexed +0x44+v*4, not `*(mgr+0x158+v*4)+0x44`.
  - The other caller (loc_8046B2EC) reads its manager from r13-0x2988, so it does not match unless both globals hold the same camera.
- **Car paint: correction.** The tint was assumed to come from mode 1, but mode 2 (0x802AE288) is the per-instance material-colour path:
  - it writes the tint straight to the gather pipe at 0x802AE318..0x802AE324: stb 0x10, sth 0, sth 0x100C, stw tint;
  - that is XF 0x100C, the chan-0 material colour; r23 = 0xCC010000, -0x8000 gives 0xCC008000;
  - mode 1 (0x802AE340) instead uses GXSetTevColor(1, tint) at 0x802AE3C4.
  - The `[env-tint]` log in base_1797274147 found no car colours in TEVREG0 (only FFFFFFFF/1C1C1CFF in the duel), which is consistent with mode 2.
  - Aurora handles XF 0x0C: command_processor.cpp sets colorChannelState[COLOR0/ALPHA0].matColor and stateDirty.
  - The gather-pipe front (gx_fifo.cpp GxFifoFrontWrite) posts these writes in order to the GX thread.
- **TEMP diagnostics:**
  - `[env-tint]` now histograms the chan-0 matColor (24 bins) for perspective draws that have an env texgen.
  - New wrapper `WsrRpInstancerDrawWatch_802add64` at 0x802ADD64 (r3 instancer, r4 view):
    - logs `car-inst inst= view= mode= env= count= drawn= i:tint...` for env-texgen instancers in scene 4;
    - rate 2 s, cap 120 lines.
    - Instancer layout: count u16 +6, visibility bytes *(+8)[i] & (1<<view), tints *(+0x18)+i*8+4, mode +0x20, env +0x24.

## Swordplay status, build base_1797275535 (2026-12-14)
- **Showdown enemies:** confirmed fixed in the headset (log base_1797275218) by the view-matched 0x8035F238 wrapper.
- **Car paint (TODO, deferred by user).**
  - Log base_1797275218 `car-inst`: every car instancer is mode 1, env texgen 2.
    - Per-instance tints are always FF7800FF / 0ABE00FF / 0078FFFF, so the game sends correct colours.
    - The tint is set per car with GXSetTevColor(TEVREG0) at 0x802AE3C4, then the shape DL is called by a raw 0x40 pipe write in 0x8016DCF0.
    - The earlier note that mode 2 is the car path was wrong.
  - Checked and correct on reading:
    - the native override GX__SetTevColor_80038760 (gx_tev.cpp), posted to the GX thread;
    - aurora GXSetTevColor writes BP 0xE0+2id / 0xE1+2id;
    - the command processor BP 0xE0..0xE7 case sets colorRegs and stateDirty;
    - GXCallDisplayList drains the FIFO before decoding;
    - the handle_draw and draw_cached_geometry merges require !stateDirty.
  - Not explained: the `[env-tint]` histogram, filtered on perspective plus normalTexgenMask, never saw a car tint in TEVREG0. Either the car draws miss that filter or the tint is lost after the BP decode.
  - Next step: key a histogram on the car material itself (TEVREG1 alpha == 0xA0) and compare TEVREG0 at build_uniform and in the stereo/interpolation replay.
  - Both TEMP car diagnostics (the `[env-tint]` block in shader_info.cpp and WsrRpInstancerDrawWatch_802add64) were removed.

## Handoff: Swordplay → Golf (2026-12-14, build base_1797275535)
**Swordplay is signed off.** Next sport: **Golf** (user's choice; Bowling later). The plan is in CLAUDE.md under "Next Milestone".

**Golf starting facts**
- The scene ID is unknown: logs only ever show createScene ids 0, 1, 2, 3, 4 and 9. Get it from one headset run (enter Golf, quit, grep `createScene id=`).
- MAP.txt has no sport or class names.
- Structure references (Wii Sports Golf, not WSR, so addresses differ; read-only):
  - refs/ogws/include/Pack/RPSports/RPGolScene/RPGolScene.h
  - refs/ogws/include/Pack/RPSports/RPGolScene/RPGolResourceManager.h
  - refs/ogws/src/Pack/RPSystem/RPSysSceneCreator.cpp
- Reusable Swordplay pieces:
  - scene observer 0x801C373C;
  - RPGrpModelG3d::SetMtx 0x80643F08 (hand-attached model matrix);
  - MkwVRFirstPersonGetAnchor;
  - StepOpenXR MotionPlus bridge (resort_wiimote_kbm.cpp);
  - culling overrides 0x8013DAA0 / 0x801CFB80 / 0x802A979C.
- **Scene-4 gating:** most Swordplay hooks check `WsrVRCurrentSceneId() == 4`. Anything Golf needs from them must be widened deliberately.

**Runtime config** (build/out/UserData/Config.toml)
- `mirror_view` restored to "normal".
- Kept on purpose:
  - `gx_thread = true`;
  - `gx_overlap_frames = false`, which fixed the menu memory errors and smearing;
  - `[diagnostics] wsr_shape_census = false`.

**Open TODOs carried over**
1. Car paint in Swordplay VR (see "Swordplay status, build base_1797275535"): the game sends correct tints, but the colour is sometimes lost. The cause is in Aurora and not found yet.
2. Showdown jitter / frame pacing (user-deferred).
3. TEMP diagnostics cleanup. Left in deliberately: removing them untested could regress Swordplay. All are scene-4-gated, config-gated or line-capped, so they do not affect Golf. Inventory:
   - **wsr_vr_culling.cpp:**
     - census, shape-draw and env-draw;
     - node-vis, vis-buffer, rp-hide, ScnGroup and ResNode watches;
     - proc-caller chain;
     - Showdown enemy watch;
     - `swf-sphere` log;
     - guest sampling profiler (`[wsr-prof]`).
     - The env-draw block is "probe + fix": keep the fix part.
   - **wsr_vr_policy.cpp:**
     - ring-out pass dump and ring-out Mii log;
     - stand-Mii atlas gate;
     - pass-structure / Speed Slice dump arming;
     - Showdown "in the sky" camera log;
     - guest frame timing.
   - **gx_copy.cpp, gx_texture.cpp, gx_internal.h:** stand-Mii atlas diagnostic.
   - **gx_dl.cpp, gx_vertex.cpp:** shape and immediate-draw census hooks.
   - **gx_stubs.cpp:** DrawDone wait statistics.
   - **runtime_config.h:** `wsr_shape_census`.
   - **aurora:** gfx/common.cpp/.hpp, aurora.h and shader_info.cpp, the frame-structure dump and composite-source log.
4. Still to decide: the near clamp and the 0x802511DC wrapper (Swordplay-era; see earlier sections).

## Phase 3 · Golf

### Milestone 0: scene ID mapped (headset run base_1797276322_pid250896, 2026-12-14)
- **Golf = createScene id 14** (`[wsr-vr] createScene id=14` → `scene 14 -> immersive`, log line 530).
  - Sequence in the run: 0, 1, 2, 3, 14. Course select, hole play and ball flight are all in scene 14: no second Golf scene id.
- **What already works:**
  - immersive stereo (`frames immersive=90 screen=0` at 90 Hz through the hole);
  - the replay plan covers all passes (523 of 523 perspective draws);
  - the guest runs at about 60 fps, with dips to 50–55 fps (up to 32 slow frames >20 ms per second) for about 6 s after the hole loads;
  - one 493 ms hitch on load.
- **Why it is third-person and shaky:** scene 14 has no branch in `MkwVRFirstPersonGetAnchor()`, so it uses the generic fallback at the end of the function:
  - `anchor_from_scene` = 1 m ahead of the game's own camera (`forwardMeters = 1.0`, `unitsPerMeter` from config);
  - the headset is therefore glued to Golf's moving aim, idle and follow camera.
  - The user's screenshot shows the over-the-shoulder address camera with the HUD (wind, shot meter, hole map, club/angle labels) drawn in the world.
- 3 `unmapped guest touch` reads near 0xC844xxxx (lr=0x8026C3A0) on hole load. Zero-filled; no visible effect. Note only.

### Milestone 2 (started): the scene creator and the Golf scene class (build base_1797277058)
- **TEMP log** `[wsr-vr] scene-creator ...` in `wsr_vr_stubs.cpp` (0x801C373C dispatcher, capped at 4 lines). Path verified in the generated `func_801C373C`:
  - `r29 = r3` (mgr);
  - `creator = *(mgr + 4)` (loc 0x801C3858);
  - `create = *(*creator + 8)`, called indirectly with r4 = id.
  - Smoke test: mgr=0x8087B30C, creator=0x8087B404, creator vtbl=0x806B8B60, **create = 0x8022EF08**.
- **0x8022EF08** (scene create):
  - calls 0x8022E6B0 (construct by id);
  - then 0x8022ED04 (linear search of the scene table for the id).
- **Scene table at 0x80665AF0** in `main.dol`: 28 entries of 28 bytes, `{id, isSport, isDebug, sportIndex, dirStr*, nameStr*, ?*}`.
  - Read with a DOL section parser (scratchpad doltab.py). Sport entries:

    | id | dir | name | sportIndex |
    |---|---|---|---|
    | 4 | SwfScene/ | Swf (Swordplay) | 0 |
    | 5 | JskScene/ | Jsk (Power Cruising) | 1 |
    | 6 | ArcScene/ | Arc (Archery) | 2 |
    | 7 | FldScene/ | Fld (Frisbee) | 3 |
    | 8 | BskScene/ | Bsk (Basketball) | 4 |
    | 9 | BwlScene/ | Bwl (Bowling) | 5 |
    | 10 | CanScene/ | Can (Canoeing) | 6 |
    | 11 | PngScene/ | Png (Table Tennis) | 7 |
    | 12 | JskScene/ | Wkb (Wakeboarding) | 8 |
    | 13 | PlnScene/ | Pln (Air Sports) | 9 |
    | **14** | **GlfScene/** | **Glf (ゴルフ, Golf)** | **10 (0x0A)** |
    | 15 | DglScene/ | Dgl (Frisbee Golf) | 11 |
    | 16 | BicScene/ | Bic (Cycling) | 12 |
    | 17 | OmkScene/ | Omk (おまけ, Bonus) | 13 |

  - Non-sport ids: 0 Strap, 1 SaveDataLoad, 2 Title, 3 MiiSelect; ids 18–27 are debug/test scenes.
- **0x8022E6B0** (construct by id): jump table at **0x806B8900** (read from main.dol; index = id).
  - Golf (id 14) → loc 0x8022E974:
    - `new(324)` via 0x801C1C48;
    - shared sport-scene ctor **0x80268D58** (also used by ids 7, 9, 10, 11, 13, 15, ...);
    - then `*(scene) = 0x806D4CA8` (Golf vtable) and `*(scene + 52) = 0x806D4CD0`.
  - Swordplay (id 4) instead uses `new(464)` + its own ctor 0x80604574.
- **Golf vtable 0x806D4CA8** (main.dol):
  - slot 2 = **0x803ECF04** (Golf scene dtor) and slot 12 = **0x803ECF70** (secondary-vtable thunk) are Golf-specific;
  - all other slots are the shared base: 0x8022F9xx–0x8022FCxx, 0x801CF9xx, 0x802693xx–0x8026986C.
  - So Golf gameplay is not in scene overrides: it is reached from the base through sport index 0x0A, with Golf code around 0x803ECxxx.
- **Next:** trace sportIndex 0x0A from the base scene (0x80268D58 and the 0x8026xxxx slots) to the Golf manager, player, club and shot classes. Then confirm the club model by its `RPGrpModelG3d::SetMtx` (0x80643F08) calls in scene 14.

### Milestone 2 (continued): Golf globals, clubs, and the hit-system route (build base_1797277803)
- **SDA base** r13 = 0x806F87C0 (`build/generated/RuntimeConfig.h` `SDA1_BASE`).
- **Golf code range:** about 0x803E0000–0x80420000. In MAP.txt these are unnamed `0x...` entries.
  - Found by: strings → data pointers → code;
  - and by cross-referencing callees shared with Swordplay (0x805F0000–0x80650000; scratchpad xref.py).
- **Golf init `func_80417764`** calls through the Golf globals (address = r13 + offset):

  | r13 offset | address | role |
  |---|---|---|
  | -11416 | 0x806F5B28 | → 0x804057B8 |
  | -11424 | 0x806F5B20 | → 0x80404264 |
  | -11328 | 0x806F5B80 | → 0x80411524 |
  | **-11392** | **0x806F5B40** | **club manager → 0x80409850 (club model loader)** |
  | -11448 | 0x806F5B08 | → 0x803FC0F8 |
  | -11400 | 0x806F5B38 | round state: **+12 = current hole index**. Indexes the 36-byte hole table at 0x806D51D8 (`fcJP11`, `fcJP6`, ... course hole names), read by the shot function `func_80408B74`. |
  | -11408, -11368, -11456 | 0x806F5B30, 0x806F5B58, 0x806F5B00 | loaded; role unknown |

- **Club models** (`G3D/glf_club.brres`, string at 0x8067C274; brres path list at 0x806F1FE0):
  - name pointer table at **0x806D57B8**: 8 left-handed `WS2_glf_club_{WD1,WD3,IR3,IR5,IR7,IR9,SW,PT}_L`, then 8 `_R` at 0x806D57D8.
  - `func_80409850(clubMgr)`, for i = 0..7:
    - `entry = *(mgr + 12 + 4i)`;
    - `*(entry + 16)` = L wrapper and `*(entry + 20)` = R wrapper, built by 0x803EF440 from name `*(0x806D57B8 + 4i)` / `*(0x806D57D8 + 4i)`;
    - then `0x8024E66C(*(wrapper + 4), 1)`.
  - `0x803EF440` stores the result of 0x8024E950 (model create) at wrapper + 4.
  - The game has its own left- and right-handed club models.
- **Correction (CLAUDE.md hook table):** 0x80643F08 is not a general `RPGrpModelG3d::SetMtx`.
  - It is a 12-float copy helper, `*(X + 12) + 36 ← mtx`, called only from Swordplay's 0x805F7FE4 (twice).
  - Golf never calls it, so the club needs its own hook point.
- **TEMP `glf-census`** (wsr_vr_policy.cpp `GolfPostureCensus`, called from the 0x8018F6C0 posture observer, scene 14 only, capped at 400 lines):
  - logs each new ResMdl name once;
  - then logs clubs, the ball and Mii-sized models every 2 s;
  - prints both candidate matrices, ScnMdl + 0x24 and + 0x54, to settle which is the world matrix (the Swordplay census used + 0x3C, which overlaps the copy helper's + 0x24..+ 0x54 block).
  - Scene-4 behaviour is unchanged: the scene 14 branch returns before the Swordplay code.
- **Hit-system route (proposal):**
  - `openxr_input.cpp` (around line 1253) already locates the aim and grip poses and velocities of both hands each frame;
  - `StepOpenXR()` (resort_wiimote_kbm.cpp) turns one orientation, angular velocity and linear velocity into the KPAD/MotionPlus samples the game reads.
  - For scene 14, replace the right-hand sample with the **two-hand club pose** (lead-hand grip; shaft from lead → trail when the trail hand is in the socket):
    - the virtual remote's pointing axis = shaft, and its twist = club-face roll;
    - so Golf's own swing detector sees the club's real rotation (backswing, downswing speed, face angle).
  - No guest Golf swing hook is needed for the first version; a direct shot hook stays an option if the MotionPlus route feels indirect.

### Census run base_1797278232_pid456628 (headset, 2026-12-14): club, ball and matrix layout
- **ScnObj matrix layout** (nw4r `g3d_scnobj.h`; structure only, but it matches the WSR data):
  - `mMtxArray` at +0x0C: LOCAL +0x0C, **WORLD +0x3C**, VIEW +0x6C;
  - `mScnObjFlags` at +0xCC.
  - The log confirms it: club translation (x, y, z) is at +0x48 / +0x58 / +0x68 in WORLD and the same in LOCAL (+0x18 / +0x28 / +0x38).
  - The club has no parent (local == world).
  - The census's +0x24 / +0x54 dumps were misaligned windows over these.
- **Models posed in scene 14** (one ScnMdl each, addresses from this run):
  - golfer avatar `WS2_avaA10` (0x80DDE8A0), its hand `WS2_ava_hand1` (0x80DDFBA0);
  - ball `glf_ball1` (0x80E2F040), `glf_teeOBJ`, `glf_cup`, `glf_pin1`, course `glf_course_fcJP11`;
  - all 16 club models (WD1_L 0x80E34700 … PT_R 0x80E368C0, consecutive at 0x240 stride).
  - clubMgr = *(0x806F5B40) = 0x80D03D34 in this run.
- **Active club:** only the held club's world matrix is live; the others keep a stale or identity world. Cycling clubs moved the live one through WD1_R → WD3_R → IR3_R → … → PT_R (right-handed Mii).
- **Tee shot, hole 1:**
  - ball on the tee at world (-493.2, 150.95, 1986.0);
  - club (driver, at address) at (-502.7, 155.6, 1982.6), rotation rows (-0.315 0.88 -0.359) / (-0.932 -0.36 -0.06) / (-0.182 0.32 0.931);
  - the club matrix follows the swing animation (lines 1148/1160).
  - Second shot (IR5) from about (701.6, 62.3, -15.8).
  - In flight the ball matrix carries a scale of about 4 (row norms around 4).
- **Model bounds** (`Common/GlfScene/common.carc` → `G3D/glf_club.brres`, VTX0 min/max read by scratchpad mdlbbox.py):
  - the club origin is the grip end; the shaft runs along **+Y**;
  - the head is offset along **−X for `_R`** and +X for `_L`;
  - top of shaft: WD1 8.13, WD3 7.99, IR3 7.88, IR5 7.58, IR7 7.38, IR9 7.25, SW 7.05, PT 6.50.
  - Ball `glf_ball1`: 1.0 u across. `glf_teeOBJ`: 77 × 5 × 7 u (the tee-box marker strip).
- **Scale:** grip origin → ball = 11.1 u at address, which is about one club length plus the head offset. So Golf uses **10.0 u/m** like Swordplay: the Mii driver is 0.86 m, a real driver about 1.15 m. Optional club scale to be decided in playtest.

### Milestone 3: first-person tee stance (build base_1797278701) — built, pending headset run
Everything is scene-14-only; the Swordplay (scene 4) paths are unchanged. All of it is in `wsr_vr_policy.cpp`.
- **`GolfRig g_golf`:**
  - guarded by `g_policy_mutex`;
  - reset on every scene change in `WsrVRObserveSceneCreate`.
- **`GolfObservePosture`** (from the 0x8018F6C0 posture observer, scene 14 branch):
  - golfer = ScnMdl named `WS2_ava*` (not `WS2_ava_*`), ball = `glf_ball1`;
  - positions come from the WORLD matrix translation (ScnMdl + 0x48 / 0x58 / 0x68), avatar facing from WORLD +Z, scale from the Y-column length;
  - hides the golfer root and `WS2_ava_hand*` with the ScnObj draw-disable bits (+0xCC, bits 5|6, as the Swordplay P1 body) while the first-person stance is shown, and unhides them otherwise;
  - logs `[wsr-vr] golf avatar ...` when the golfer model is first seen.
- **`WsrVRShouldSkipRflHeadDraw`:** a scene 14 branch skips Mii heads within 6 u horizontally of the golfer (same posMtx → world conversion as Swordplay).
- **`MkwVRFirstPersonGetAnchor`**, scene 14 branch (before the generic fallback that caused the shaking):
  - eye = golfer feet + 12 u (1.2 m), at 10 u/m × avatar scale;
  - yaw starts from the avatar's facing; it is set to face the ball once the ball is within 25 u horizontally and 8 u vertically (address);
  - the stance re-locks only when the golfer moves more than 3 u (a new lie);
  - logs `golf stance lock` and `golf stance faces ball`;
  - the view no longer follows the game camera.
- **Not yet:**
  - the follow-the-ball and flyover cameras still go nowhere (the view stays at the stance);
  - the club still plays the game's swing animation (hit system is Milestone 4).
- The TEMP `glf-census` stays on (capped at 400 lines) for this run.

### Stance run base_1797280363 (headset): still jitters; club grip redesign (build base_1797280883) — built, pending headset run
- **Log:**
  - stance locked once at golfer (-504.64, 150.00, 1982.06), yaw -1.90, facing the ball 12.1 u away;
  - avatar `WS2_avaA10` scale 1.00; guest at 60 fps.
  - So the stance itself does not move.
- **Jitter (not yet found).** The anchor is `vVr × inverse(last_scene_view)`.
  - `last_scene_view` = the active G3D camera of the frame's first full-size (≥ 560×400) perspective pass, updated by later passes of the same camera slot (WsrVRObserveProjection).
  - Golf's camera moves every frame, so a wrong or stale pairing would show up as jitter.
  - TEMP diagnostics for the next run:
    - `glf-pass`: every perspective pass of one frame every 5 s, with viewport, camera slot, camera position and forward (cap 240);
    - `glf-anchor`: the paired camera and the eye for 10 consecutive frames every 10 s (cap 200).
- **User report:** the game's club floated until right trigger was pressed, then followed the right hand.
  - Right trigger = Wii Remote **B** (`wii_remote::RemoteButtons`), so this is the game's own B behaviour.
- **Grip-to-attach club (user design), `GolfObserveClub` / `GolfClubStepLocked`:**
  - **Live club:** the `WS2_glf_club_*` model whose LOCAL translation is within 40 u of the golfer. Handedness comes from the `_R` / `_L` suffix (`_R` → lead = left hand).
  - **Rest:** with no hand holding it, the game's own pose is left alone (it floats by the ball at address while the golfer is hidden).
  - **Grab:**
    - Squeezing a grip within 2.5 u (25 cm) of the grab point takes hold.
    - Lead grab point = model y 0.8; trail socket = model y 1.8.
    - The club keeps its rotation relative to the hand and slides so the grab point sits in the hand.
    - Releasing the grip lets go.
    - Squeeze hysteresis 0.6 / 0.4.
  - **Two hands:** grip at the lead hand; the shaft is re-aimed (minimal rotation about the lead hand) from the lead hand to the trail hand.
  - **One hand (loose):** the shaft direction lags the hand's own direction at 9/s, so a fast swing lets the head trail to the side.
  - **Write:** the pose goes to ScnObj LOCAL (+0x0C) and WORLD (+0x3C) at CalcPosture entry (0x8018F6C0).
  - Hand poses: `OpenXRReadDriving().hands[h].seat_from_grip` × 10 u/m, placed with the stance eye and yaw (as in ComputeVrSwordWorldMtx).
  - Logs: `golf club live`, `grab`, `grab missed`, `release`.
- **Scene 14 input:** the left grip no longer presses Minus (`StepOpenXR` masks `kButtonMinus`), because both grips now hold the club.
- **Not yet:** power and direction. The game still reads the raw right controller as the remote (B / right trigger behaviour unchanged).
  - TEMP `glf-cal` logs the game's own club rotation (LOCAL, before our write) with the raw right-controller quaternion and the buttons, every 0.2 s (cap 300).
  - That gives the game's remote → club mapping, which is needed to feed the two-hand club (full power) or the loose club (lower power, pushed to the side) into the game's swing input.

### Grip run base_1797281003 (headset) → build base_1797282750: real height, fixed grip, X = Minus
- **Log findings:**
  - Grabs worked (lead 0.4–2.2 u, trail 0.4–1.8 u); misses at 2.7–3.3 u.
  - The camera paired with the anchor (slot 0x807C5228) was identical for whole 10-frame windows, and the stance re-locked only when aiming moved the golfer (yaw -1.90 → -1.67 → -1.42).
  - Each frame also has 608×456 passes on the same slot with camPos (0, 0, 100) (2D layout) and 59×80 / 120×80 minimap passes.
  - Jitter source still not proven; the user did not report it this run.
- **User:** "No way to skip practice. Map - to X on the left controller. The sockets on the club were weird. Make sure the Mii is the real height of the player and resize the club to work properly with that."
- **Buttons (scene 14 only, `StepOpenXR`):** left X → Minus; + only on the left Menu button; left grip never presses Minus. New `OpenXRWiiRemoteSample::left_x` / `left_menu` (openxr_input.cpp) carry the two buttons separately.
- **Real player height:**
  - New optional OpenXR STAGE space (`OpenXRRuntime::StageSpace()`); `DrivingSnapshot::head_floor_height` = headset height above the floor.
  - Tracking-origin height = stage head y − seat head y (`seat_from_head[7]`), low-passed (0.05 per frame), accepted for 0.9–2.3 m. Default 1.65 m when the runtime has no STAGE.
  - Golf `upm = 12 u × avatar scale / origin height`: the Mii eye maps onto the player's eye, feet on the real floor. Log: `golf player eye height`.
- **Fixed golf grip (replaces grab-relative hold):** `GolfHandFromClub`. Shaft (model +Y) along grip −Z, face (model −Z) toward the target, i.e. the back of the lead hand:
  - `_R`: model X = −grip Y, Z = +grip X;
  - `_L`: model X = +grip Y, Z = −grip X.
  - Lead grip 7 cm and trail socket 18 cm from the grip end; grab radius 25 cm (all real metres × upm).
- **Club size:** while held, the club is scaled about its grip end to a standard length × (player eye / 1.65 m): WD1 1.156, WD3 1.092, IR3 0.991, IR5 0.965, IR7 0.940, IR9 0.914, SW 0.902, PT 0.889 m, over the model shaft lengths above. Log: `golf club size`.

### Run base_1797283593 (headset) → build base_1797284841: layout camera, steadier club, auto address
- **User:** still jittery before teeing up (gone after), club "quite janky"; drop A (step up) and B (recenter); wants a 3D shot meter and the hole map on a holographic GPS watch.
- **Log:**
  - player eye measured 1.592 m (seat head 0.000 → tracking origin = head at recenter); upm 7.54.
  - Grabs all within 1–12 cm.
  - `glf-pass f=2700`: the frame's first full-size passes (608×72, 608×456 ×2) use a perspective camera in the same slot 0x807C5228 at (0, 0, 100) with identity rotation (2D layout), then 20 course passes, then the 120×80 / 59×80 minimap passes (minimap camera (0, 65.0, 122.3)).
- **Layout camera fix (scene 14, `WsrVRObserveProjection`):** a view with identity rotation and translation (0, 0, −100) is never taken as the scene view. Before, it was the frame's first capture, so an anchor published before the course passes paired with it.
  - Unproven as the jitter cause (the 200 `glf-anchor` samples all showed the course camera).
  - TEMP `glf-viewchk` compares the ball's ScnObj VIEW matrix (+0x6C, translation at +12/+28/+44) with `last_scene_view × WORLD` (cap 120 lines).
- **Two-hand club:** the shaft follows the mean of both controllers' grip −Z axes, pivoting at the lead hand, instead of the 11 cm lead→trail vector.
- **Auto address (`WsrVRGolfAddressPulse`, polled by `StepOpenXR` in scene 14):** on the frame both hands take the club:
  - A held 0–100 ms (step up);
  - at 250 ms one recenter (KPAD reset `0x800CE180`, the same path as Right B; the yaw reference is kept because the controller points down);
  - B held 250–350 ms.
  - Log: `golf address`. The A and B buttons still work as before.

### Run base_1797285039 (headset + video) → build base_1797285463: learned handle axis, A held while gripped
- **User (video VirtualDesktop.Android-20261214-155207):** the club feels "even more janky"; "the long part of the touch controller should be treated like the club and when they're lined up it should be straight"; a swing still needs A.
- **Video:** with both hands on, the shaft crosses the view at odd angles. The game's prompt reads "B: Reset stance". A white Mii glove is still visible at the grip.
- **Log:** `glf-viewchk` diff = 0.000 u in every sample, so the anchor and the draws use the same camera; the jitter is not a camera-pairing error.
- **Handle axis:** grip −Z is not the controller handle on this runtime (Virtual Desktop OpenXR). The mean-of-−Z shaft is gone.
  - `GolfLearnAxis` learns each controller's handle axis in its own grip frame from the other controller's position while both grips are held: lead uses trail − lead; trail uses trail − lead seen from the trail grip.
  - Gap ≥ 5 cm; first sample taken directly, then a 0.6 s low-pass.
  - `GolfHandFromClub(rightHanded, gripY, axis)`: model Y = axis; model Z = ±grip X made perpendicular to it; X = Y × Z. With axis = −Z it equals the previous fixed grip.
  - Two hands: rigid on the lead hand along its learned axis. One hand: that hand's axis plus the loose lag.
  - TEMP `glf-axis` logs the axes and the gap every 0.5 s (cap 120 lines).
- **Address buttons (`WsrVRGolfAddressPulse`):** when both hands take the club, B (Reset stance) plus one remote recenter for 100 ms, then **A held for as long as both hands stay on** (WSR treats a swing without A as a practice swing). Releasing either hand releases A.
- **Open:** the white glove (not `WS2_ava_hand1`'s hide path, or a different draw).

### Rewrite plan (user, 2026-12-14) and M5a tracing (build base_1797286360)
- **User:** "still not great … nearly completely rewrite hit detection and Mii placement". Decisions:
  - physical club–ball contact decides the shot (head speed = power, path / face = direction and curve), and the game keeps flight, wind and scoring;
  - stand at a real address position at the ball, showing the Mii body without arms, with disconnected Mii hands at the controllers.
  - Plan: M5a tracing → M5b placement / body / hands → M5c contact and launch injection.
- **Mii avatar (offline, `Common/Kokeshi/common.carc`):**
  - `WS2_avaA10` (and every `WS2_avaA*` / `B*`) is ONE skinned shape (`polygon0`, mtxId −1, DrawOpa visNode 0), so node visibility cannot hide the arms.
  - 28 bones (index / matrix id):

    | bone | index / mtx id |
    |---|---|
    | all_root | 0 / 9 |
    | skl_root | 1 / 10 |
    | chest | 2 / 0 |
    | clavicle_l → arm_l1 → arm_l2 → wrist_l → finger_l1/2, thumb_l1/2 | 3–10 / 11–18 |
    | clavicle_r → arm_r1 → arm_r2 → wrist_r → finger_r1/2, thumb_r1/2 | 11–18 / 19–26 |
    | head | 19 / 1 |
    | head_set | 20 / 27 |
    | hip | 21 / 2 |
    | legs | 22–27 / 3–8 |

  - The gloves are separate one-bone models `WS2_ava_hand1..4`.
  - Scratchpad readers: `mdlnodes.py` (bones), `mdlobjs.py` (definitions and shapes).
- **Arm hiding (for M5b):** collapse the arm bones' world matrices (mtx 11–26) to zero scale at the clavicle position before the view matrices are built.
  - `0x8018F960` (MAP: `nw4r::g3d::ScnMdlSimple::ScnMdlSmpl_G3DPROC_CALC_…`) reads ScnMdlSimple +0xE8 ResMdl, +0xEC world matrix array, +0xF0 attributes and +0xF4 view position array (`func_8018F960.cpp` lines 279–374), i.e. CALC_VIEW. Layout matches refs/ogws `g3d_scnmdlsmpl.h` (structure only).
  - An entry_observer there is the hook point.
- **TEMP M5a logs:**
  - `glf-trace`: on the ball's first flight frames (> 0.5 u per frame, up to 3 shots), one exact-byte scan of MEM1 (24 MiB) and MEM2 (64 MiB) for its WORLD translation (skipping the ScnObj), then 32 words around up to 8 hits for 4 frames, to find the ball object and its velocity offset.
  - `glf-hand`: each `WS2_ava_hand*` instance with its world matrix, every 3 s (cap 40 lines).

### M5a run base_1797286453 → build base_1797286680
- **User:** practice swings are impossible; every swing hits. Cause: the auto A-hold while both hands grip (`WsrVRGolfAddressPulse`). It is replaced in M5c by club–ball contact.
- **Ball object** (heap; this run 0x81679790): position xyz at the hit, previous-frame position xyz at hit+12. Every flight frame the game copies pos → prev, then steps.
  - There is no separate velocity field in the 32 words around: velocity = pos − prev (f=2633–2637: delta (4.36, 2.35, −12.53) → (4.28, 2.34, −12.31), slowing slightly).
  - Other hits (0x816A68F8 / 0x816C5AD4 / 0x816A72C4, a changing pair 12 bytes apart) are temporaries.
  - M5c candidate: launch by setting prev = pos − v on the launch frame.
- **Gloves:** a single `WS2_ava_hand1` instance (0x80DDFBA0) whose world pose follows the club grip; there is no second glove model.
- **Extended tracer (this build):** on the first scan it also logs:
  - the Golf r13 globals and whether the hit lies inside an object they point to;
  - words in the 0x1000 bytes below the hit that look like main.dol vtables;
  - every MEM1/MEM2 word pointing into [hit − 0x1000, hit] (owner).

### M5a run base_1797287026 → build base_1797287161: the hit was the ball's trail emitter
- The persistent exact-byte hit (this run 0x8167B928) sits at +0x108 of a 0x158-byte pooled object that has vtable 0x806B9B58 at +0x1C (14 such objects back to back, linked).
- 0x806B9B58 (main.dol) = {0x80244704, 0, 0, 0, `nw4r::ef::Emitter::DestroyFunc` 0x801177E0, 0x801177F0, 0x80244D30, 0x80244C94, 0x80244A80, `Emitter::CalcParticle` 0x80119020, `Emitter::CalcEmission` 0x801190B0, `Emitter::CalcBillboard` 0x801191D0, 0x80244D8C}: a particle emitter (the ball trail).
- So pos/prev at +0x108/+0x114 is the emitter's position, **not** the ball physics, and is not usable for launch.
- None of the Golf r13 globals point within 0x4000 below the hit.
- **New tracer:**
  - tolerant search (three consecutive floats within 0.05 of the ball position at scales 1, 0.1, 0.01, 100);
  - pointers to the ball ScnMdl and pointers to their owners, each with the nearest .data vtable below it.

### M5a run base_1797287374: ball model owners are scene-graph nodes
- **Tolerant scan:** only NaN words matched (the build treats NaN compares as true, likely fast-math), so it found nothing. A retry needs a bit-pattern NaN check.
- **Pointers to the ball ScnMdl 0x80E2F040:**
  - 0x807E6EF8 (static);
  - 0x80D35C3C (no .data vtable within 0x400 below);
  - field +0x1E8 of 0x80D3522C, vtable 0x806B4590 (nw4r g3d functions 0x8018xxxx: a scene-graph group).
  - 0x80D3522C is itself held at +0xE8 of 0x80D329A0 (vtable 0x806B45C0, followed by the string "NodeTree": also a g3d node).
  - So the game-side ball class is not yet found. The route continues from 0x80D35C3C (an RP model wrapper) to its owner.
- **Static:** "glf_ball1" is at 0x8067C724 (string table base 0x8067C710 = lis 0x8068 / −14576). The base is used by `func_804125AC` (a 4206-line function), `func_80413BC0`, `func_80415344`, `func_8041556C`, `func_80415E34` and `func_80415F88`; not traced further.
- **Remote → game club:** in run base_1797281003, `glf-cal` `rest` samples give R(q)ᵀ·G that is constant only while still (≈ [−0.30 0.89 −0.36 | −0.94 −0.34 −0.07 | −0.19 0.31 0.93]) and differs elsewhere.
  - The game's club follows the remote only in part (its own swing arc), so there is no single fixed offset.
- **Decision pending (user):** either
  - finish tracing the ball class to inject launch velocity (full physics control; more tracing runs), or
  - inject at the input level: feed the game a virtual remote built from the VR club and hold A only on frames where the club head reaches the ball (contact-gated; the game's own power and face logic decides the shot).

### M5a: keep tracing the ball (user's choice) → build base_1797287752
- `glf-trace` on the first scan now logs:
  - **P:** position matches with tolerance. NaN/Inf words are skipped by bit pattern (`(bits & 0x7F800000) == 0x7F800000`).
  - **V:** velocity matches, i.e. the frame's ball delta × 1, 60, 1/60, 0.1 and 6, within 5 % + 0.002.
  - **Owner chain:** 3 levels from the ball ScnMdl; nearest .data vtable within 0x1000 below each pointer, duplicates dropped.

### Two-hand swing rewrite, step 1: headset camera + launch watch (build base_1797289556)
- **User (run base_1797288174):** the contact-gated swing isn't enough ("we will have to rewrite swing detection as the two handedness really changes things"), and the world and club both still shake when teeing up. Chosen route: our own two-hand swing detection, plus overwriting the ball's launch velocity at contact. The game keeps shot counting, flight, wind and scoring.
- **Tee-up jitter, cause addressed:** the Golf anchor is composed with the game's main view (`last_scene_view`), which moves while the camera dollies in for address. That is the same problem the Swordplay headset camera solves.
  - The headset camera (`WsrVRHeadsetCameraOverride` on `GetCameraMtx` 0x801890A0, and fovy widening on SetPerspective 0x80188E60) now also runs in scene 14, on a `HeadRig` built from `g_golf` (upm, stanceYaw, lastEyePos).
  - It is **on by default in Golf only**: `VrHeadsetCamera(fallback = scene == 14)`. Swordplay stays off (attempt 3). `[vr] headset_camera` overrides both.
  - Identity-rotation views are never overridden in Golf. That covers the Golf 2D layout camera at (0, 0, 100) and the camera-locked layers that broke attempt 3.
  - The RP cull view (`WsrVRHeadCullView`) is still scene 4 only.
- **Ball velocity (from run base_1797287833, tolerant scan):** the float triple at **0x80CFF860** equalled the ball's per-frame model delta (want (4.384, 2.347, −12.589), found (4.365, 2.347, −12.532)) during flight. It lies in the Golf heap, whose layout was the same in three runs (globals 0x806F5B00..0x806F5B80 → same pointers). Its owner class and the write site are not yet known.
  - TEMP `GolfLaunchWatchLocked` (ball posture branch): reads 0x80CFF860 once per guest frame. On a shot's first non-zero frame it dumps 0x80CFF400–0x80CFFA00 once (3 shots max) and then logs velocity and ball position for 6 frames (`glf-launch`).
- **Contact-gated swing** (below) stays active until the own detection replaces it.
- **Result, run base_1797289640: failed, reverted (build base_1797289791).**
  - The user saw no first person any more: the world stayed fixed however the headset moved.
  - The override did engage on camData 0x80D32A98: game (−782.8, 247.0, 2666.8) → head (−504.6, 162.0, 1982.1). The anchor (vVr × inverse(last_scene_view)) and the overridden view then cancel each other, so head motion no longer moves the view.
  - `VrHeadsetCamera()` is default-off in every scene again. The Golf `HeadRig` and identity-view exclusion stay in the code, but run only with `[vr] headset_camera = true`.
  - No shot was taken in this run, so there is no `glf-launch` output yet.
  - The tee-up jitter is still open.

### Launch run base_1797289882 → build base_1797290267
- **User:** first person is back as before. The club shakes far more than the world does. Hitting is still janky, since it is mostly the game's own swing code.
- **0x80CFF860 is not the ball.**
  - It is +0x80 of an object at 0x80CFF7E0 (heap block header 0x80CFF7D0 "UD", size 0xD4) with vtable 0x806BF020. In `main.dol` that vtable's slots are 0x802BAB58, 0x802BACF4, 0x80154D10, 0x80154D50, 0x80296498 and 0x80154CF0, and `func_802BA6F8` (second vtable 0x806BF048) returns 128 when the sound system is unavailable (r13 −12440 +1770).
  - So it is most likely the ball's nw4r::snd 3D sound actor: +0x74 = position (already ball + velocity), +0x80 = per-frame velocity. Gravity is −0.0306 u/frame² and horizontal drag ×0.99555 per frame (shot 1 launch velocity (1.42, 0.74, −4.09)).
  - Writing it would only move the sound. It is still the exact launch-frame signal. The guard is vtable 0x806BF020 at 0x80CFF7E0.
- **Real ball candidates (run base_1797286453 dumps):**
  - Around 0x81679790: current and previous position side by side, plus a translation matrix.
  - Around 0x816A68F8: the launch point twice, plus a unit vector (0.819, 0.4406, 0.3675), unchanged during flight. This could mean an analytic trajectory from a launch record.
  - Both are in MEM1 0x816xxxxx, and the addresses differ between runs.
- **TEMP launch watch rewritten:** on the launch frame, scan MEM1 0x81000000–0x81800000 for the bit-exact tee position (up to 6 matches). Dump each match from −0x40 to +0x80 at launch and again 20 frames later (3 shots max, `glf-launch`).
- **Result, run base_1797290364:** still shaky. That run had no shot, so no `glf-launch` output. `glf-anchor` showed eye and yaw constant every frame, so the stance anchor is not the cause.
- **TEMP `glf-shake` (build base_1797290542):** one line per club posture call while held, 400 lines max. Each line gives the guest frame and the call index within it, and how far the LOCAL matrix at entry is from our last write (dT translation, dR max rotation element). A non-zero value means the game rewrote the club between calls. It also gives the new club origin and the raw left grip position in seat space.
- **Club shake:** the handle-axis learning (`GolfLearnAxis`) now runs only in the first 0.6 s after both hands grip, then stays frozen until release.

### Run base_1797290934 (shake + launch data)
- **The club pose we compute is smooth.** 400 `glf-shake` lines show one posture call per guest frame (call=0 always, no frame gaps). The written club origin moves only 0.001–0.03 u per frame while held still, in both lead-loose (382 lines) and two-hand (18 lines).
- **The game rewrites the club's LOCAL matrix every frame.** It differs from our previous write by dT 0.9–2.6 u and dR up to 0.56, presumably from the hidden Mii's hand. Our write at CalcPosture entry (0x8018F6C0) comes after that, so the drawn pose should be ours.
- **So the shake the user sees is downstream of the game.** It is in rendering and timing:
  - `xr-diag` shows end-margin of about 45 ms at 90 Hz;
  - the hand pose is sampled at guest-frame time (60 Hz, irregular, with some 20–40 ms frames) and then drawn through Aurora's per-draw transform interpolation (`gx::interpolate_transform`, stereo_interpolation);
  - the world is reprojected with the head pose and looks steady, but a hand-held object shows the guest-rate stepping and latency.
  - **Proposed fix (not done):** an Aurora late update of the club's draw transform with the newest hand pose (late-latch).
- **The tee-position matches are not the ball.** All 6 tee matches per shot are 3 `nw4r::ef::Emitter`s (vtable 0x806B9B58, the ball trail): launch point ×2 plus a fixed matrix, unchanged 20 frames later.
  - Shot 3 (a putt, actor velocity (0, −0.007, 0)) had no matches.
  - So the ball object stores no bit-exact model position.
- **User detail (2026-12-14):** the club "was teleporting between about 2 cm back and forth each frame"; the world moves a much smaller distance. That is a per-frame alternation, not latency, and points at Aurora's per-draw VR frame interpolation (`interpolate_draw_transform` / draw matching by `transform_match_distance_squared`, view rebase).
  - **Test:** `build/out/UserData/Config.toml` `[vr] frame_interpolation_fps` set 1 → 0 (user config only, no rebuild). Set it back to 1 after the test.
  - **Result:** the flicker was gone with interpolation off, so interpolation causes it. The tracked club is still "a little shaky", which is the 60 fps guest pose plus latency.
- **Fix, build base_1797293259:** interpolation is back on (config restored to 1), but the held club's draws skip it.
  - **Aurora** (`src/aurora-main`):
    - new `gx::set_interpolation_exclusion(objectFromView, maxDistance)` (frame_interpolation.hpp/.cpp) and C API `aurora_set_interpolation_exclusion` (aurora.h/aurora.cpp);
    - in `record_interpolation_draw` a draw is not staged (no interpolated copies, no stereo previous endpoint, so it replays its current transform) when objectFromView × its position matrix has its origin within maxDistance and a determinant in 0.6–1.6;
    - indexed draws are excluded if any used palette slot matches;
    - the exclusion lapses 150 ms after the last set.
  - **Runtime** (`GolfObserveClub`): while the club is held it publishes inverse(`last_scene_view` × drawn club world) with 14 model units (shaft top 6.5–8.13 plus the head), via the new `GeneralInvertMtx34`, and clears it on release (`GolfRig::clubExclusionSet`).
  - Ball (different scale, determinant 1/s³) and world draws do not match. The camera is still during address and swing, so the one-frame-old view is close enough.
  - **Next for the remaining shake:** a display-time late update of the club pose from the newest controller pose. Next idea: find the ball's model matrix writer (nw4r ScnObj SetMtx-type call with r3 = the ball ScnMdl) and walk the guest stack to the Golf ball update. Before, it kept learning through the swing, so tracking noise and hand slip turned the shaft against the controller.

### Run base_1797301830 (club exclusion failed) → build base_1797302714: interpolation off, ball trace, GPS watch
- **User:** the club flickered again with the per-club exclusion. Re-disable interpolation; next work is the new hit detection and the watch.
- **Interpolation:** `build/out/UserData/Config.toml` `[vr] frame_interpolation_fps = 0`. The exclusion is removed again, so there is no dead code:
  - Aurora: `set_interpolation_exclusion` / `aurora_set_interpolation_exclusion` and the `excludedDraw` test;
  - runtime: the `GolfObserveClub` call, `GolfRig::clubExclusionSet` and `GeneralInvertMtx34`.
- **Ball class (static, `build/generated/functions/`):**
  - `func_802BA7FC(actor, vec*)` is an RP sound-actor position wrapper. It skips when `*(actor + 160) == 0`, otherwise calls `nw4r::snd::Sound3DActor::SetPosition` 0x80153590 (MAP.txt) on actor + 16.
  - The Golf functions `func_80411FDC` (loc 0x80412050), `func_80413340` (lr 0x80413460), `func_80413670` (lr 0x80413878) and `func_80413BC0` (lr 0x80413C54 / 0x80413D30) call it with r3 = `*(B + 376)`, r4 = `*(B + 76)`.
  - So the ball object **B** holds the sound actor (0x80CFF7E0 in earlier runs) at **+376** and a pointer to its position vector at **+76**.
  - `func_80413BC0` also reads the `glf_ball1` string table (0x8067C710). `func_80413340` writes B +136/+140/+144, +152/+156/+160 and the byte +382 (roles unknown; launch candidates).
- **TEMP `glf-ball` trace** (replaces the tee-match launch watch; `GolfLaunchWatchLocked`, ball posture branch):
  - Scans MEM1 and MEM2 for words equal to the actor address (up to 20 scans, 2 s apart, until found). Each hit gives B = hit − 376, logged as `glf-ball cand` with word 0 and `*(B + 76)`. The one whose position block lies within 2 u of the ball model is kept (`KEEP`).
  - On each launch (actor velocity becomes non-zero, 3 shots max), dumps B +0..+0x1C0 and the position block −0x20..+0x60 at frames −1, 0, +1, +2 and +20 (`glf-ball B|P f-1|f0|f+1|f+2|f+20`).
- **GPS watch (first version):**
  - **Eyes:** Golf (scene 14) now uses the Swordplay PIP-inset path (`WsrVRObserveViewport`). A viewport inside the 608×456 frame, not at (0, 0), and at most 40 % of its width and height is left out of the eyes and published (`golf PIP inset ... -> excluded from eyes`). TEMP `golf viewport` logs each distinct Golf viewport once (cap 40), with its origin.
  - **Watch:** `GolfPublishWatchLocked` (from `MkwVRFirstPersonCommit`) takes the union of the published insets as the map rectangle (`golf map rect`). It shows that rectangle of the finished mono frame on a 9 cm hologram 10 cm above the left grip, turned toward the headset, only while the left hand is raised (grip within 45 cm below the head). Logs `golf watch shown / hidden`.
  - **Aurora:** new `aurora_set_stereo_inset_quad(rect, seatFromQuad, halfW, halfH)` (aurora.h / aurora.cpp).
    - `stereo_overlay` draws it over each immersive eye, before the settings panel and badge. It samples the frame's present source (the display copy, logged once as `stereo inset source WxH`) with a cyan rim and 0.88 alpha.
    - The seat pose (metres) goes into the eye through viewFromCenter's rotation plus its translation ÷ the replay frame's units per metre (`cockpit.unitsPerMeter`).
    - While it shows, the mono render is not cut short (`last_pass_feeding_replay` is skipped), so the present source holds the whole frame.
    - It lapses 200 ms after the last set.
  - **Open:** this only works if the hole map is drawn in real inset viewports. If its passes are texture bakes at (0, 0), no inset is found and no watch shows; the `golf viewport` log will show which.

### Run base_1797303020 → build base_1797303387: watch rectangle, aim-based club hold
- **User (screenshot):** the watch showed the whole screen. The club "doesn't follow quite right", the shaft points the wrong way, and the club isn't in the hands.
- **Golf viewports (`golf viewport`):**

  | viewport | projection | role |
  |---|---|---|
  | (0,0 608x456) | ortho | main |
  | (0,0 128x128), (0,0 256x256), (0,0 400x400) | | bakes |
  | (0,456 608x72) | | band |
  | **(432,168 145x250)** | **ortho** | **the hole map** |
  | (0..25,19 59x80), (529,108 59x80) | perspective | gauges (wind etc.) |
  | (488,376 120x80) | perspective | gauge |

  - The first watch took the union of the perspective insets, which covered almost the whole frame.
  - **Fix:** in Golf, only ortho insets, at most 40 % of the width and 60 % of the height, become the map: excluded from the eyes and shown on the watch. The 3D gauges stay in the HUD.
- **Ball object found:** `glf-ball cand B=0x80CFE070 word0=0x806D5DE0 +76=0x80CFE0A0`, position block = the ball's tee position exactly (d = 0). So B = 0x80CFE070 (vtable 0x806D5DE0, main.dol .data), and the position vector sits inline at B + 0x30 (`*(B + 76)` = B + 0x30). No shot was taken this run, so there are no launch dumps yet.
- **Club hold:** the handle axis learned from the two controllers' positions differed on every grab (`glf-axis` lead (0.64, 0.03, −0.75) → (0.84, 0.19, −0.51)).
  - Replaced with the Swordplay sword's convention (`ComputeVrSwordWorldMtx`, signed off): `GolfHandWorld` takes its rotation from the aim pose and its position from the grip. The shaft (model +Y) runs along aim −Z (`kGolfShaftAxis`), and the face (model −Z) along −aim X (the back of the lead hand).
  - Two hands: rigid on the lead controller.
  - `GolfLearnAxis`, `handAxis` and `glf-axis` are removed.
  - The virtual remote correction is now C = Aᵀ·Av, with Av = R(lead aim)·R(lead←club)·R(right←club)ᵀ (both hand frames are aim frames).

### Run base_1797303578 → build base_1797303851: watch = the map only; ball flight fields
- **User:** the club "feels a lot more fluid" (aim-based hold). The watch still showed almost the whole screen.
- **Watch:** the 59×80 wind gauge at (0..25, 19) also sets an ortho projection in its own viewport, so it joined the union again (`golf map rect (0,19 577x399)`).
  - **Fix:** a Golf map inset must also be at least 30 % of the frame height. The map is 250 px tall and the gauges 80 px.
- **Ball object B** (0x80CFE070 this run, vtable 0x806D5DE0). Read from three `glf-ball` launches in run base_1797303578; to be confirmed against the writer in `build/generated/functions/` before any write:

  | offset | contents |
  |---|---|
  | +0x0C..+0x2F | 3×3 orientation (rolls with spin) |
  | **+0x30/+0x34/+0x38** | **position** (`*(B + 76)` points here) |
  | +0x3C..+0x44 | display scale (1 on the tee; 1.69 / 2.07 at f+20) |
  | +0x54 | substep counter (+4 per frame, so physics runs 4 substeps per 60 Hz frame) |
  | +0x5C | flight frame counter |
  | +0x60 | 0x00010000 at rest, 0x01000000 in flight |
  | +0x64..+0x6C | launch point |
  | **+0x7C/+0x80/+0x84** | **launch velocity per substep**, constant in flight (shot 1: (0.4074, 0.2186, −1.1709)) |
  | **+0x88/+0x8C/+0x90** | **current velocity per substep** (vy −0.0074 per frame from gravity, vx ×0.99617 per frame) |
  | +0x94 | its speed |
  | +0x98 | slowly falling (0.2376 → 0.2107 over 20 frames), likely spin |
  | +0x9C | 0.492 in shot 2 at f+20 (side spin or curve?) |
  | +0xEC..+0x12C | after launch, a predicted landing point (direction matches the velocity) |

  - Per frame the position moves by about 4 × the current velocity (the actor's velocity at +0x80).
  - "Shot 3" (0, −0.0046, 0) was the ball settling on the green, not a shot. The step-4 launch detector must require a real speed.
- **Launch write plan (step 4):** on the launch frame, write our swing's velocity per substep (m/s × upm / 240) to +0x7C and +0x88, and its speed to +0x94. The landing prediction (+0xEC..) and the spin fields still need checking against the launch writer.

### Hit trigger rewrite: the game's shot commit path (user, 2026-12-15) → build base_1797347916
- **User:** the swing → launch build was "still the old system". The shot must come from the club face hitting the ball, not from the game's Wii-remote swing detection ("VR motion controllers do not work the same as wii motes"). So the game's swing detector must not decide shots any more.
- **Shot commit path** (static, `build/generated/functions/`):
  - `func_80410CAC(ballMgr)` → `func_8041556C(ballMgr + 4816)` is the **ball launch**: it sets ball +96 = 1 and +97 = 0 (the +0x60 in-flight word), plays the effect (0x803F2608 / 0x803F2294) and sounds (+372 → 0x8023EB4C, +368 → 0x8023EC3C). ballMgr = `*(r13 − 11328)` = `*(0x806F5B80)`, so ball = mgr + 4816 (0x80CFE070 in runs 303020/303578).
  - `func_803FA4F0(playerMgr)` is the **shot commit**. It reads power = min(`*(entry + 136)`, `*(r2 − 2340)`), with entry = `*(cur + 232 + 4·*(u8)(cur + 80))`, and r4 = `*(u16)(cur + 176)`. Then it calls `func_80408B74(clubMgr, power, r4, 0, 0, 1)`. The player update `func_803FAED0` calls 0x80408B74 with r7 = 0 (preview) at 0x803FB318 and 0x803FB3E8.
  - Its only callers are the Golf state-machine state calcs **0x803F7E48** and **0x803F7FB8**. These are vtable slot 2 of the 16-byte state vtables in the table at 0x806D4E90..0x806D4FB0 (main.dol); 0x806D4F10 = {0x803F958C, 0x803F7E48} and 0x806D4F20 = {0x803F95DC, 0x803F7FB8}.
  - 0x803F7E48 commits and launches when `func_803FC90C(cur)` is true, i.e. `*(cur + 392) == *(cur + 400)`. 0x803F7FB8 also calls `func_803FA534` (`*(cur + 400) = *(cur + 384)`, `0x80407AD0`, playerMgr + 1688 = 1).
  - Globals (address = r13 + offset): 0x806F5B00 = state machine, `+12` = next state; 0x806F5B08 = player manager; `+1636` = current player, `+1644` = player count (408-byte stride, `+131` flag, `func_803FABFC`).
  - `+392` takes action ids 12 / 19 / 30 in `func_803F49F0`; `+400` = 120 at reset (`func_803F5A3C`, which also sets `+408` = 3).
- **TEMP `glf-shot`** (`GolfShotTraceLocked`, per frame from `MkwVRFirstPersonCommit`, scene 14, change-only, at most 900 lines) logs:
  - state-machine words +0..+0x20 and the vtable of `*(+12)`;
  - the current player's `+80`, `+176`, `+384..+408`, `+412`, `+416`, `+424`;
  - playerMgr bytes `+1688`, `+2218`, `+1652`, `+1653`;
  - the power float and ball +0x60.
- **Next:** with the trace, fire the shot from our contact (force the commit condition in the right state, with our power) and stop sending the remote swing in Golf.

### Golf HUD → wrist panel: hole line, distance line and map rendered offscreen (2026-12-16, not yet headset-tested)
- **Request (user, with a HUD screenshot):** take the top-left wind gauge off the HUD (the wind is already on the wrist map). Put "Hole 1: Par 4" and the distance on the hologram, both always shown, above the map. Stop sampling the flat frame, which is partly see-through and not always drawn.
- **Layout (read from the disc, scratchpad lytdump.py / brlandump.py):** `LayoutCommon/GlfScene/common.carc` → `WS2_game_glf.arc/blyt/65805_glf_info_layout.brlyt`.
  - `N_golf_00` → `N_indRT_00` → `N_holePin_00`:
    - `P_holeBg_s_R_00` / `_L_00` (underline)
    - `N_tHole_00` → `T_hole_00`
    - `N_tPin_00` → `T_pin_00`
  - `N_golf_00` → `N_indRT_00` → `N_wind_00` (top-left gauge).
  - `N_mapWiPoAd_00` / `_01` → `N_mapWindow_00` / `_01` (right- and left-handed map frame: `P_mapWiBg_00` 194x250, `W_mapWiFrame_00` 208x264).
  - `N_windIcon2D_00` (the map's wind arrow).
  - The `changeText` brlan only cross-fades the two lines by pane alpha (RLVC target 16): `N_tPin_00` 180:255 / 210:0 / 610:0 / 680:255, and `N_tHole_00` 210:0 / 280:255 / 580:255 / 610:0.
- **nw4r::lyt in WSR (verified in `build/generated/functions/func_801976B0.cpp`, `func_80197240`, `func_801973B0`):** offsets are 4 bytes larger than refs/ogws.
  - `Pane::Draw` `0x801976B0` (r3 = pane, r4 = DrawInfo): returns unless `+187` bit 0 (visible) is set, then calls DrawSelf (vtable `+24`), then each child's Draw (vtable `+20`).
  - The child list's sentinel is at `+20`: child = node − 4, next = `*(node)`, stop at pane + 20.
  - The name is char[16] at `+188` (`FindPaneByName` `0x80197240` compares `r3 + 188`).
  - `+184` = alpha. `+185` = global alpha, written by `Pane::CalculateMtx` `0x801973B0` and read by TextBox `0x8019A150`, Picture `0x80199940` and Window `0x8019BA40` DrawSelf.
- **Game side (`wsr_vr_policy.cpp`, `WsrGolfLytPaneDraw_801976b0`, REGISTER_NATIVE_FUNCTION_AS 0x801976B0):** active only while `g_golfHideHudBar` is set (scene 14, immersive, first person); otherwise it calls the base translation directly. Only panes whose name starts with `N` are looked at.
  - `N_wind_00` is not drawn.
  - `N_holePin_00` is drawn twice:
    - First with tag LINE1, `T_hole_00 +185 = 255` and `T_pin_00 +185 = 0`.
    - Then with tag LINE2, alphas swapped.
    - `P_holeBg_s_*` are hidden (`+187` bit 0 cleared). All values are restored afterwards.
  - `N_mapWiPoAd_00` / `_01` and `N_windIcon2D_00` are drawn with tag MAP.
  - Tags are written to the GX FIFO as `0x50` (GX_LOAD_AURORA), u16 `0x0040` (`GX_LOAD_AURORA_DRAW_TAG`, new in GXAurora.h), then a u8 tag (`AURORA_WATCH_TAG_MAP` 1, `LINE1` 2, `LINE2` 3, aurora.h), and back to 0 afterwards.
- **FIFO:** `HleFifoWrite` (`gx_fifo.cpp`) hands `0x50 0x0040 tag` to Aurora (GXCallDisplayList, 4 bytes) in stream order. Its unknown-byte skip used to drop it.
- **Aurora:**
  - `command_processor.cpp` keeps the current tag. It stores it in `DrawData::watchTag`, plus `DrawData::watchRect` (orthographic screen bounds of any vertex count, for glyph runs) for tagged draws.
  - Every replay into another target (the eyes) skips tagged draws; the flat frame keeps them.
  - `gfx::render_watch` (after `gfx::render` in immersive frames) replays the EFB passes once per section into its own offscreen target (2 px per layout unit, its own D24S8 depth, cleared to dark teal; recorded clears skipped).
    - Text lines: a fixed 232x34-unit box centred on the line's glyph bounds.
    - Map: the tagged frame's bounds plus margin, plus the untagged draws whose viewport lies inside it (the map's own 145x250 pass).
    - A section with no draws keeps its last picture.
  - `stereo_overlay` composites the sections on the quad, stacked line 1 / line 2 / map, with a rounded cyan rim at 90 % alpha. It replaces the old inset quad, which sampled the finished mono frame.
  - `aurora_set_stereo_inset_quad` is replaced by `aurora_set_stereo_watch_quad(seatFromQuad, halfWidth)`. The height follows the content and the panel lapses 200 ms after the last call.
  - The mono render is no longer forced whole for the inset (`insetNeedsMono` removed).
- **Eyes:** `WsrVRObserveViewport` also leaves out the top-left wind gauge viewport (left ≤ 40, top ≤ 40, ≤ 80x100: the 59x80 one at (0..25,19)). The lie gauges at (529,108) and (488,376) stay. `GolfPublishWatchLocked` no longer needs the map subviews; the quad is 10 cm wide, 10 cm above the left grip.
- **TEMP logs:** `golf lyt: N_wind_00 … not drawn`, `golf lyt: N_holePin_00 … T_hole_00 … T_pin_00 …`, Aurora `Wrist panel section N: WxH target`.

### Run base_1797476557: the white rounded rectangle is the map frame
- **User:** "White rectangle still is there". The HUD screenshot from the wrist-panel request (transcript image, 2026-12-16 20:15) shows it: the hole map's white rounded outline on the right, where the map sat, now empty inside.
- **Log:** the TEMP `golf lyt pane seen` list filled its 64 slots on the scorecard and menus before play (`g_golfHideHudBar` is already set there), so it never reached the play HUD. Removed.
- **Why it stayed:** the eyes skip every tagged draw (`common.cpp` render_pass_impl), so the frame's draws were never tagged. main.dol's info-layout string table (0x8067CE00…) holds `N_mapWindow_00/01` (0x8067CE9F / CEAE), `W_mapWiFrame_00/01` (0x8067CEBD / CECD) and `P_mapWiBg_00/01` (0x8067CF6D / CF7A), but not `N_mapWiPoAd_*`. The game looks the map pieces up by name and can draw them apart from the tagged `N_mapWiPoAd_*` parent.
- **Fix (`wsr_vr_policy.cpp`):**
  - `GolfLytIsMapPiece` matches `N_mapWiPoAd_0x`, `N_mapWindow_0x`, `W_mapWiFrame_0x`, `P_mapWiBg_0x` and `N_windIcon2D_0x`. `WsrGolfLytPaneDraw_801976b0` tags any of them MAP, whatever the first letter.
  - New wrappers `WsrGolfLytWindowDrawSelf_8019ba40` (`nw4r::lyt::Window::DrawSelf` 0x8019BA40, MAP.txt) and `WsrGolfLytPictureDrawSelf_80199940` (`nw4r::lyt::Picture::DrawSelf` 0x80199940, MAP.txt; r3 = pane, r4 = DrawInfo) tag a map piece drawn directly.
  - `ScopedGolfDrawTag` restores the tag that was active before, not 0, so a nested map piece no longer ends its parent's tag early.
- **TEMP log:** `golf lyt: Window::DrawSelf W_mapWiFrame_0x … tag before=N` (8 lines; 0 = drawn apart from its parent).

### Run base_1797475676: wrist panel works; putter, overspeed, hand colour, A-button prompt
- **User:** "Putter is hits too soft. White rounded rectangle is still present on hud. Mii sphere hands should be tan, not pure white. Hit strength max should be moved a bit, its a little too easy to get overspeed." No complaint about the wrist panel.
- **Log:** `golf lyt: N_holePin_00 0x80E89C20 T_hole_00 0x80E8F9DC T_pin_00 0x80E8FBAC`, `N_wind_00 not drawn`, `Wrist panel section 0/1: 464x68`, `section 2: 448x512`. Wind-gauge viewport excluded at (−0 / 10 / 25, 19) 59x80; map (432,168 145x250) excluded.
- **Putts:** 2.9 / 3.1 / 3.5 / 4.3 / 6.0 m/s strokes rolled 22–26 / 28 / 27 / 19 / 45 u. `kPuttSoftExp` 1.4 → 1.2: about 1.55x longer at 3 m/s and 1.15x at 6 m/s; the full 8.6 m/s stroke (35 yd) is unchanged.
- **Overspeed:** `kGolfFullSwingMps` 27 → 30 m/s (the power meter uses the same function).
- **Hands:** `mii_hand` (aurora `lib/gfx/cockpit.hpp`) colour {0.91, 0.95, 1.0} → tan {0.93, 0.74, 0.56}.
- **White rounded rectangle:** no pane in `65805_glf_info_layout.brlyt` other than the ones already moved matches for sure. The full pane tree (RootPane → `N_golf_00` { `N_indRT_00`, `N_contourPoAd_00`, `N_mapWiPoAd_00/01`, `N_windIcon2D_00` }, `N_AButton_00` → `P_AButton_00` 58x58 at (0,−176)) leaves the A-button prompt as the likeliest match. `WsrGolfLytPaneDraw_801976b0` now also skips `N_AButton_00`. TEMP log `golf lyt pane seen: <name>` lists every distinct `N_` pane drawn while the HUD is trimmed (64 max), to name whatever is left if this was not it.

### Run base_1797471871 → build base_1797472652: practice skipped at its source, no auto-press
- **User:** "Doesn't work. you shouldn't auto press button". The step-1 auto-press never fired, and it is removed (bit 3 of WsrVRGolfAddressPulse, the kbm Minus line, `GolfRig::practiceWait`). Left X → − stays as the manual binding.
- **Why it never fired:** the log showed `step=1 x417=1 pm2216=1` for the whole practice. The gate wanted pm2216 == 0. **Every branch sense in the two sections below was read inverted:** CR0 EQ = 0x20000000, and the code branches on EQ set, i.e. on value == 0. Re-verified in build/generated/functions:
  - `0x80400ABC(state, c, r5)` → `0x80400A30(state, 0x7FFFFFFF, c, r5)`. At the matching step: a set done byte (+12) clears and loads timer +16 = 0x7FFFFFFF; timer−1 < 0 → advance; **c == 0 → advance** (loc_80400A88, returns 0); c != 0 → returns 1 (still busy; the caller exits through loc_803F8AB0).
  - **playerMgr+2216 = practice on.** Step 1 (loc_803F8644): if +2216 != 0, call the practice handler `func_803F49F0(X)`; then `0x80400ABC(state, +2216, 0)` stays at step 1 while it is non-zero. The handler's clear (as `func_803FA62C` does: `+2216 = 0`) is how − ends practice.
  - `func_803F5D24(X)` (loc_803F5D44): +2216 != 0 → the practice setup (X+417 = 1 and the rest listed below); +2216 == 0 → loc_803F5E28: X+388 = 38, X+417 = 0, X+424 = 0.
  - `func_803FA648`: +2216 = (r4 != 0) || func_803FA690(pm) != 0 (as before). Its only caller is address step 0 (0x803F85C0).
  - Step 0's block with start sound 8, the entry +112 counter and 0x8041ABF8 runs when X+417 != 0 (loc_803F85E0 skips it when X+417 == 0), not the other way round.
- **Fix:** `WsrGolfPracticeFlag_803fa648` (REGISTER_NATIVE_FUNCTION_AS 0x803FA648):
  - Runs the base first, so func_803FA690's side effects stay.
  - Then, in scene 14 with a VR session, sets playerMgr+2216 = 0 when it is set. Log: `golf practice skipped (playerMgr … +2216 1 -> 0)`, max 8.
  - So func_803F5D24 takes the no-practice path that every later shot's step 0 also takes, and step 1 passes at once. No button is pressed. Flat play is unchanged.
- TEMP `glf-practice` keeps logging step / x417 / pm2216 (its `wait=` field is gone).
- **To confirm:** start Golf; the round should begin without practice. The log should show `golf practice skipped` and `step=0 … step=1 x417=0 pm2216=0`, then steps move on.

### Run base_1797470420 → build base_1797470727: practice is address step 1 (X+417 = 1), not step 6
- **Superseded:** the branch senses here are inverted; see the section above.
- **User:** "Had to press x to skip". The step-6 auto-press never fired. The trace showed why: byte = 0 throughout, and X+417 = 1 from step 1 on.
  - Address step 1 lasted f 1757 → 3295 (25.6 s), until the user pressed −. Then steps 3 → 5 → 6 followed quickly. X+417 stayed 1 afterwards.
- **Practice, verified in build/generated/functions:**
  - At address step 0 (func_803F8558 loc_803F8590), `func_803FA648(playerMgr, r4)` runs with r4 = (cur+192 == 1 && X+420 == 2). It sets `playerMgr+2216 = (r4 != 0) || func_803FA690(pm) != 0`.
    - It is the only non-zero writer of pm+2216 and has one caller.
    - `func_803FA62C` and its inlined copies in func_803F49F0 / func_803FC070 clear 2216..2220.
    - `func_803FA690` has a second caller (func_803F7660) and calls 0x80406274 / 0x80405F7C, so it is not overridden.
  - `func_803F5D24(X)`, same step:
    - If pm+2216 == 0 (practice): practice setup. It sets entry+165 = 1, calls the ball setup 0x8041134C / 0x80411384, writes X+388 = 39 and X+400 = 120, sets X+415 / X+416 / X+417 = 1, and sets pm+2220 = 1.
    - Otherwise: X+388 = 38, X+417 = 0, X+424 = 0.
    - So X+417 = practice mode.
  - With X+417 != 0, step 0 also skips its round-start block (start sound 8, the +112 counter of the current entry, 0x8041ABF8), and the step-5 fader wait is not counted.
  - Step 1 (loc_803F8634..loc_803F8660): while pm+2216 == 0 it calls the practice handler `func_803F49F0(X)` (5299 lines) every frame, and waits until pm+2216 != 0.
    - How − makes step 1 move on was not traced. The handler's only write to 2216 is a clear.
- **Fix:**
  - `GolfRig::practiceWait` = address step 1 && X+417 == 1 && pm+2216 == 0.
  - Bit 3 presses − exactly as before: after 0.5 s at that step, then every 1.5 s while it still waits. Pressing − is the game's own way out, so its practice teardown runs. Writing pm+2216 directly would leave practice setup in place.
  - TEMP `glf-practice` now also logs pm2216.
- **Correction:** the step-6 hypothesis in the section below was wrong. Its wait is `func_803FCE54`, which was 0 in this run.

### Run base_1797466152 → build base_1797470297: auto-skip of the Golf practice phase (to confirm)
- **Result of the replay skip:** `golf replay skipped` after every shot (the log caps it at 8). The replay state X+184 never ran, and all 3 holes went on to the scorecard.
- **User (2026-12-16):** "Whenever I start golf, it wants to do practice. We need to disable practice." Golf starts in practice; − (left X) starts the round. Practice swings themselves work as intended.
- **State vtables** (main.dol, word 2 / word 3 = calc):

  | State | Vtable | Calc |
  |---|---|---|
  | X+4 | 0x806D4FA8 | 0x803F910C |
  | X+24 | 0x806D4F98 | 0x803F8F90 |
  | X+44 | 0x806D4F88 | 0x803F8E14 |
  | X+64 | 0x806D4F78 | 0x803F8C10 |
  | X+84 | 0x806D4F68 | 0x803F8AC4 |
  | X+104 | 0x806D4F58 | 0x803F8558 (address) |
  | X+124 | 0x806D4F48 | 0x803F83EC |
  | X+144 | 0x806D4F38 | 0x803F8340 |
  | X+164 | 0x806D4F28 | 0x803F81B0 |
  | X+184 | 0x806D4F18 | 0x803F7FB8 (replay) |
  | X+204 | 0x806D4F08 | 0x803F7E48 |
  | X+224 | 0x806D4EF8 | 0x803F7D80 |
  | X+244 | 0x806D4EE8 | 0x803F7CE0 |
  | X+264 | 0x806D4ED8 | 0x803F7C14 |

  - Opening order in every run: X+24 → X+44 → X+104. X+44 goes to X+84 only if `func_803FC9A0(cur)` is non-zero, which no logged run did.
- **Practice is inside the address state.**
  - Runs base_1797463948 and 1797455755 stayed at address step 6 for 25 s and 5 s, then went 6 → 8 → 10.
  - Runs that went 5 → 10 within 52 frames never showed step 6.
- **Step numbering in func_803F8558.** Each `0x80400AF8` (inline) and each `0x80400ABC` / `0x80400AD0` call is one step. `0x80400ABC(state, cond, r5)` = `0x80400A30(state, 0x7FFFFFFF, cond, r5)`: at the matching step it advances once `cond` is non-zero.
  - The step-5 block (wait for the fader `0x80267050(*(r13-13000), 0)`) is skipped, along with its count, while `*(X + 417) != 0`. So the numbers below hold for X+417 == 0.
  - Step 6 (loc_803F87C8): waits while `func_803FCE54(cur)` is non-zero. `func_803FCE54(cur)` = `*(u8)(*(*(cur + 232 + 4 * *(u8)(cur + 80)) + 12) + 96)`. Every frame it also runs `0x803F4900(X)`, plus `0x803FACC0` / `0x803F9B08(playerMgr)` while at that step.
  - Step 7: `*(*(X + 384) + 257) = 1`. Step 8: waits until `0x8041AC74(*(X + 384)) == 0`.
- **Hypothesis, to confirm with the trace:** that byte is the practice flag, and − clears it.
- **Build (Golf only):**
  - In the address calc, `GolfRig::practiceWait` = step 6 && X+417 == 0 && byte != 0.
  - `WsrVRGolfAddressPulse` bit 3 presses − (StepOpenXR adds `kButtonMinus`) for 100 ms after 0.5 s at that step, repeated every 1.5 s while it still waits. Logs `golf practice skip: pressing minus (#n …)`.
  - TEMP `glf-practice f= step= x417= byte= obj= wait=` on every change, cap 60.
  - Left X still presses − by hand.

### Run base_1797463948 → build base_1797464983: no shot replays in VR Golf (replay softlock)
- **User (2026-12-16):** trail and putting "seem all good"; "when a replay is triggered, it does a softlock until you leave to menu. We could remove replays as they make less sense in vr."
- **Log:** after a wedge shot (f 22040) the address state ended (step 13). At f 22452 the game entered the state with calc `0x803F7FB8` (state object 0x80CFC968, vtable 0x806D4F18), reached step 3 at f 22455, and never left it until the user quit to scene 2.
- **Golf state container** (verified in build/generated/functions):
  - X = `*(*(0x806F5B00) + 4)`. `func_803F9D84` constructs 19 states at X+4, X+24 … X+364 (20 bytes each) and stores X at +4. The glf-shot trace reads it as 0x80CFC8B0 (seq word +4). An earlier version of this note said 0x80CFC8A4, which was an arithmetic slip.
  - X+104: vtable 0x806D4F58 (ctor 0x803FA18C), the address state, calc `0x803F8558` (0x80CFC918 in the logs).
  - X+184: vtable 0x806D4F18 (ctor 0x803FA09C), the replay, calc `0x803F7FB8` (0x80CFC968).
  - X+204: vtable 0x806D4F08 (ctor 0x803FA060), calc `0x803F7E48`. The replay's last step goes here.
  - Next state = `*(*(0x806F5B00) + 12)` (inline leaf 0x803F9CBC).
  - At its end (loc_803F8A78) the address state goes to X+124 if current player +68 == 2, else to X+164.
- **The replay's steps** (`func_803F7FB8`):
  - 0: `0x80267084(*(r13-13000), 1, 2, 1, 0)`, a fade.
  - 1: wait until `0x80267000(…, 0) == 0`.
  - 2: `0x8041AE10`, `0x802B7548(73)`, `0x803FA534(playerMgr)`, `0x80410CB4(ballMgr)`, `0x8040ED24(*(r13-11368))`.
  - 3: when the current player's +392 == +400 (the recorded swing at impact), call shot commit `0x803FA4F0` and ball launch `0x80410CAC`, then wait for shot ball `ballMgr+4816` +96 != 0 with +188 == 0.
  - 4: wait for the ball to stop.
  - 5: wait 120 frames, then go to X+204.
- **Why it locks:** our shots write the ball directly with no game swing, so step 3's impact never comes.
- **Who starts a replay:** only `func_803F81B0` (loc_803F82E4) and `func_803F83EC` (loc_803F84FC). Both go to X+184 only when `func_803FC5C4(current player)` returns non-zero. Otherwise they go to the game's own no-replay states, X+244 and X+144 respectively. Before the replay they also write the byte X+432 (0 or 1).
  - `func_803FC5C4` has no other caller and writes only its own stack frame.
- **Fix: `WsrGolfReplayWanted_803fc5c4`** (REGISTER_NATIVE_FUNCTION_AS, in wsr_vr_policy.cpp).
  - While the scene is 14 and the VR session is active, it returns r3 = 0 without running the game's code. Otherwise the base translation runs, so flat play keeps its replays.
  - 0x803FC5C4 was statically bound (`shard_c1ddcb3e20f63b2333522439_traits.h`, line 289). Like 0x802A7E10, the build drops the trait for a registered address.
  - Logs `[wsr-vr] golf replay skipped` for the first 8 calls.
  - Scene 4 is not affected.

### Run base_1797458809 → build base_1797459655: trail drawn on top, putt glide back on, soft putts shortened
- **User (2026-12-16):** "Putting is still a bit fast at low speeds. Also the trail is completely broken and needs to be redone."
- **Run:** 3 holes, 8 putts.
  - No putt failed to move after the motion-counter reset.
  - Trail sampling logged normally (start at launch, "none, along the ground" on putts, end once rolling), so the fault is in drawing it.
- **Trail redo (drawing):**
  - The trail was a depth-tested overlay tube. Points beyond the game's far plane get depth clamped to the far plane, so they lose against a sky dome or distant terrain at the same depth. A later scene draw in the same pass can also cover it.
  - So only the near part of a long flight showed. That fits "intermittent" with the old 3 s tail (mostly far points), and "broken" with the whole-flight trail (near part shown, far part missing).
  - **New Aurora flag `AURORA_GUIDE_ON_TOP` (4) / `cockpit::kGuideOnTop`:**
    - `build_geometry` appends those channels after the hands and reports where they start (`frameOnTopFirst`).
    - `upload_eye_vertices` gives those vertices the nearest depth: 0, or w with reversed depth.
    - So the trail is never hidden by the scene and later depth-tested draws cannot cover it.
  - The Golf trail (channel 5) now uses `AURORA_GUIDE_TUBE | AURORA_GUIDE_ON_TOP`. Sampling is unchanged. The trail log cap is 24 → 60 lines.
  - Not seen in a headset yet: if it is still broken, it is not depth.
- **Putt glide was off:**
  - From the wedge onto the green on, flights read `+60 = 0x01000001`. Byte +99 was set by the game around the landing and never cleared, since our launch writes only +96/+97.
  - `GolfPuttGlideLocked` and `GolfLaunchApplyLocked` tested the whole word (`== 0x01000000`), so the glide did not run on those putts. A 4.2 m/s flat putt slowed at 0.00116 u/substep per frame and rolled 36.7 u, vs ~76 u with the glide.
  - Both now test the bytes: `+96 == 1 && +97 == 0`.
- **Soft putts:**
  - The head speed is bent below the cap: `e = cap · (h/cap)^1.4`, with cap = `kPuttMaxMps` ≈ 8.63 m/s, in `GolfPuttEffectiveMps`. The meter's distance dots use the inverse (`GolfPuttHeadMps`).
  - Flat roll (`kPuttRollU · e²`):

    | Head speed | Before | Now |
    |---|---|---|
    | 1.6 m/s | 11 u | 2.9 u |
    | 2.7 m/s | 31 u | 12 u |
    | 4.2 m/s | 76 u | 43 u |
    | 6 m/s | 155 u | 116 u |
    | 8.6 m/s | 320 u (35 yd) | 320 u (35 yd) |

  - For comparison, this run's glide-off putts: 1.6 m/s rolled 8.5 u, 4.2 m/s rolled 36.7 u.

### Run base_1797455755 → build base_1797458568: putts that "do not move" hit the ball's 30 s motion limit
- **User (2026-12-16):** "The hole is not the issue with putting, sometimes the ball just does not move."
- **Run:** two strokes that launched never rolled: f=26834 (4.5 m/s) and f=28096 (6.1 m/s).
  - Each logged "golf launch" and the hit sound, then the address state went step 11 → 13 in one frame.
  - There was no glf-putt trace or trail line, the next putt was from the same spot, and the stroke counted.
  - Run base_1797454759 f=26946 and f=27145 did the same.
- **Cause, verified in `build/generated/functions/func_80413E88.cpp`** (the per-substep ball update, r3 = ball):
  - It adds 1 to `ball+0x54` (substeps; loc ~0x80413EB8) and stores `+0x54 >> 2` in `ball+0x5C` (frames).
  - At loc 0x80414704 it compares `+0x54` with 7200. If greater, it calls 0x80413E24, which stops the ball after 1800 frames (30 s).
  - `func_804125AC` loc 0x80412E6C also branches on `+0x5C < 15` (the first 15 frames of a flight).
- Both counters read 0 before a hole's first shot (glf-ball dump f-1, run base_1797451898: +0x54 = +0x5C = 0; f0: 4 and 1).
- Our launch never reset them, so they ran on across every shot of the hole:
  - Run base_1797451898: putts started at +5C = 999, 1345, 1758.
  - Once the hole's balls had moved for 30 s in total, each launch was stopped in the frame it started. Long holes with many putts reached it; short ones did not, hence "sometimes".
  - The 1.1 / 1.4 m/s micro-putts that ended at exactly +5C = 1800 were the same stop.
- **Fix:** the launch (`WsrVRObserveGolfShotState`) writes `ball+0x54 = 0` and `ball+0x5C = 0` with the flight byte. Side effect: `GolfLaunchApplyLocked`'s first-frame check (`+0x5C` 1..2) now runs on every shot. Before, only a hole's first shot had a small counter there ("golf flight started (own launch)" was logged once per run).
- No backswing rule added. The slow contacts at 1.0–4.1 m/s before full shots were all refused by the per-club minimum ("golf tap ignored", e.g. 1.3 < 8.0 m/s for club 0), and no putt was lost to one.

### Run base_1797454759 → build base_1797455416: the "deleted" putts were holed; TEMP glf-pin trace
- **User (2026-12-16):** "Still randomly deletes ball after putting."
- **Run:** 3 holes, 3 putts. Trails logged as intended: "trail none, along the ground" on each putt; drives ended at 69–84 points.
- **Both vanishing putts were holed:**
  - Putt #1: 2.5 m/s, 10.6 u (1.06 m) along the target line. From t=30 the ball fell 2.93 u in 6 frames, then hopped straight up and down with v=(0, ±0.02, 0) (the cup bottom). The flight ended at t=66, and `createScene id=14` (next hole) followed.
  - Putt #3: 3.2 m/s, 17.5 u. It dropped 1.86 u from t=52, ended at t=93, and the next hole loaded.
  - Putt #2: 4.6 m/s, missed, rolled to rest normally.
- **So the ball is not removed: it goes in the cup.** Open question: whether the cup and flag are visible in VR, and whether the cup-in message shows.
  - The census saw `glf_pin1`, `glf_pin1b`, `glf_cup`, `glf_cup_side` and `glf_matoPIN` created (flags +0xCC 0xA0000000 / 0xC0000000, identity matrices at creation), but never tracked them.
  - The HUD message names include `nice_in` and `hole_in_one`.
- **TEMP glf-pin** (`GolfPostureCensus`, before the census cap): every 3 s per model, 80 lines, logs:
  - the world position (+0x54 translation);
  - the flags word +0xCC, and `hidden` = bits 0x60 (the ScnObj draw-disable bits used to hide the golfer);
  - the horizontal distance from the current ball.

### Run base_1797451898 → build base_1797453587: whole-flight trail, no ground trails, view frozen after the hit
- **User (2026-12-16):** "Distances good. some putts still get deleted. Trails still intermittent. If you press A after you hit it can be a little wack."
- **Run:** 2 full shots and 5 putts on one hole.
  - Drive: 29.5 m/s → |v| 3.601, first bounce t=349, rest t=519.
  - 7-iron-length shot: 16.4 m/s, rest t=478.
- **Trail:** both full shots logged one unbroken trail ("start (launch)" → "end: 90 points" once rolling). Two faults:
  - 90 points at one per 2 frames held only the last 3 s of a 5.8 s drive, so the tail left the tee and chased the ball.
  - Every putt drew a 4-point trail on the green that ended 6 frames later: a flash on each putt.
  - **Fix (`GolfTrailSampleLocked`):**
    - A launch with vy < 0.05 u/substep (putts launch at |vy| < 0.004) starts no trail; the airborne-again rule still catches a hop.
    - `kTrailMax` is 90 → 96 (Aurora `kMaxGuideSegments` = 96 segments).
    - A point is kept every frame. When the buffer is full, the odd points are dropped and the spacing doubles (96, 192, 384 frames…), so the whole flight stays.
- **View after the hit:**
  - A held for the step-up and released mid-flight snapped the view back ~1 m.
  - The stance re-locked 2–3 times per shot while the ball moved. The game steps the golfer ~3 u and back (lines "stance lock … ball dist=-1.00"), so the view jumped twice.
  - **Fix:**
    - `GolfRig::stepUpShotTaken` is set at our launch and cleared on the stance lock or the next step-up. A release no longer drops the step-up after a shot.
    - No stance re-lock while the ball moves: flight byte `ball+96` != 0 and `|v|` at `ball+0x94` > 0, with the ball at `*(*(0x806F5B80)+4804)`.
    - A is kept from the game while the ball moves (`ownsA`). The game gets A again once the ball rests.
- **Contact guard:** putt #3 (f=7440) was a 1.1 m/s putter move at 79° to the line, 12 frames after a step-up, and it rolled the ball 8.5 u. A contact now needs the horizontal head path within 60° of the target line (`d·t > 0.5·|d|`, was `> 0`).
- **Putts seen in the run (cause of "deleted" not confirmed):**
  - Putt #4: 4.7 m/s, rolling at 0.157 u/substep (3.8 m/s game) over the cup. At t=40 it dipped (vy −0.028), the game reversed it (BOUNCE, v=(−0.034,0.024,−0.004)), and the flight ended the next frame with the ball on the cup's edge. The glide did not write that frame (|vy| ≥ 0.004).
  - Putt #5, from that spot: the address state went step 11 → 13 in one frame, the ball never set its flight byte, and the hole ended (presentation → virtual screen). It was holed at once. **Corrected (run base_1797455755):** not holed. Putt #4 had ended at +5C = 1800, the ball's 30 s motion limit (see the section above), so the launch was stopped in the same frame.
  - Putter contacts register 13–20 cm before the head reaches the ball: the miss falls 0.38 → 0.29 → 0.19 m on successive poses, and the hit radius is 0.20 m.
- Meter log text: "putter: 1.00 = 35 yd flat roll" (was the stale "12 m").

### User club ranges → build base_1797404933: club launches set to the WSR yardages, putter capped at 35 yd
- **User (2026-12-16):** putter < 35 yd, wedge < 80, 9-iron < 100, 7-iron < 135, 5-iron < 155, 3-iron < 175, 3-wood < 200, driver < 250.
- **`kGolfFullLaunch` (`wsr_vr_policy.cpp`):** each full launch carries that far to tee level in the `flight2.py` model at 9.144 u/yd, aimed 2 % short because the model read 1.7–3.4 % short of run base_1797403584's real carries. Elevations (`kElevDeg`) unchanged.

  | Club | Was | Now | Carry was → now |
  |---|---|---|---|
  | WD1 | 3.45 | 3.43 | 252 → 250 yd |
  | WD3 | 3.25 | 3.03 | 228 → 200 yd |
  | IR3 | 3.03 | 2.81 | 202 → 175 yd |
  | IR5 | 2.83 | 2.59 | 183 → 155 yd |
  | IR7 | 2.50 | 2.31 | 156 → 135 yd |
  | IR9 | 2.19 | 1.88 | 131 → 100 yd |
  | SW | 1.76 | 1.57 | 97 → 80 yd |

  - Over-power stays at 1.05× (a hard swing can still go ~5 % past the range), and roll comes on top of the carry.
- **Putter:** `kPuttGlideKeep` moved next to `GolfBallSpeed`, with file-scope `kPuttRollU` = 2.15 / (1 − 0.5) = 4.3 u per (head m/s)² (run base_1797391110 roll fit). `kPuttMaxMps` = √(35 × 9.144 / 4.3) ≈ 8.63 m/s; `GolfBallSpeed` caps the putter's head speed there.
  - Putt meter: full = `kPuttMaxMps` (was the speed for 12 "m" at the Mii view scale, ~90 u), dots at 5 / 10 / 20 / 30 yd (were 1 / 2 / 4 / 8 m).
  - The 4.3 roll constant is from a pre-glide fit scaled by the glide, not re-measured with the glide on.

### Run base_1797403584 → build base_1797404167: trail follows the ball's ground probe; game units are 10 u/m
- **User:** "The trail stops, starts and stops again, then starts, then stops. I cycled through clubs."
- **Trail cause (log):** `golf trail end: 4 points … vy=0.617`, then `start (airborne again)` at flight frame 30. Backspin lift (`func_80413E88`) keeps vy rising for the first ~30 frames of a drive (0.6147 → 0.6154 → 0.6158), so the "vy not falling for 6 frames" test read the climb as rolling.
- **Ground probe (verified in `build/generated/functions/func_804125AC.cpp`, ball update, r15 = ball):**
  - loc_804131B8: the ball XZ from `*(ball + 76)` (position block) goes to the ground query `0x803EF93C` (r5 = stack +92 hit point, r7 = stack +8 surface type).
  - loc_80413214: the hit point is stored at ball `+208 / +212 / +216` (0xD0..0xD8), unless the surface type is 7 or 12 (then the old value stays, so it can go stale over water / OB). Runs while `*(ball + 188) == 0`.
  - Seen in the `glf-ball` dumps: f0 ball y 153.41 / probe 150.00; f+20 ball 202.57 / probe 92.26 (downhill from the tee). At rest before the shot the field was 0 (not updated).
- **Change (`GolfTrailSampleLocked`, `wsr_vr_policy.cpp`):** height above ground = ball `+0x34` − `+0xD4`.
  - Grounded = between −1 u and 1.5 u (below −1 u the probe is stale and the ball counts as airborne).
  - The trail ends after 6 grounded frames in a row (a bounce is 1–2 frames, so the trail carries through bounces). It restarts only after 3 frames more than 3 u above the ground (off a ledge).
  - The end / restart log lines now print the height above ground.
- **TEMP `glf-marker` removed:** no `glf_marker` model was ever posed in the run (only `glf_teeOBJ`, `glf_cup`, `glf_cup_side`, `glf_map_fcJP11`, and `glf_matoPIN` once at load at the origin), so the game's target marker does not go through `ScnMdlSimple` posture.
- **Game units (verified):** SDA2 `0x806FE250` (r2 − 1232, `sda2_base` 0x806FE720) = 9.144. `func_80409368` returns (int from a virtual call) × 9.144, and `func_80408440` uses the same factor, i.e. yards → units at 9.144 u/yd = **10 u/m**. The HUD text (`sports2.bmg` #2097 "… to go", #2111 "Distance: …", units #2400–#2410 m / yd) shows distances in those yards.
  - The 7.27–7.55 u/m view scale (`upm`) comes from putting the Mii's eye at the player's real eye height, so it describes the Mii's size, not the course. Distances shown to the user and compared with the game's yards must use 10 u/m (9.144 u/yd). `upm` is unchanged.
- **Club distances (not changed; waiting for the user's confirmation):** our full-power carry to tee level from the `flight2.py` model (g 0.002, drag 0.001 per substep; within 1–3 % of the run's measured carries: drive 2560 vs 2646 u, 16° club 943 vs 959 u, SW 323 vs 329 u), with the current `kGolfFullLaunch` and `kElevDeg`:

  | Club | Launch | Carry | Carry (yd) |
  |---|---|---|---|
  | WD1 | 3.45 | 2259 u | 247 |
  | WD3 | 3.25 | 2047 u | 224 |
  | IR3 | 3.03 | 1813 u | 198 |
  | IR5 | 2.83 | 1644 u | 180 |
  | IR7 | 2.50 | 1402 u | 153 |
  | IR9 | 2.19 | 1177 u | 129 |
  | SW | 1.76 | 868 u | 95 |

  - The game's own per-club power is chosen through a virtual call (`*(vtable + 40)`) of the per-player object in the shot setup `func_80408B74` (called from the commit `0x803FA4F0` with r4 = player `+176`, f1 = power); not decoded. No club table found in `main.dol`, `common.carc` or the course archives.
  - Reference used for the proposal (MiiWiki Golf page, attribution to WSR likely but not certain): driver < 250 yd, 3-wood < 200, 3-iron < 175, 5-iron < 155, 7-iron < 135; no 9-iron or wedge value.

### Run base_1797398096 → build base_1797398746: one trail per shot, TEMP target-marker log for club distances
- **User:** "the trail is very finicky". The club distances do not match the original WSR distances: analyse them and confirm the percent change before changing anything.
- **Trail (log):**
  - The drive's trail started 3 frames after the launch.
  - It ended at every bounce and restarted from nothing: a 90-point arc vanished at once, then 61-, 25-, 11-, 9- and 6-point stubs flickered, one per hop.
  - 90 points showed only the last 1.5 s of a ~5 s flight.
- **Trail (change, `GolfTrailSampleLocked`):**
  - One trail per shot. It starts on the launch frame (flight byte +96 rising) and runs through the bounces.
  - It ends once the ball rolls (6 frames in a row without vy falling by more than 0.002), then shrinks from the tail as before.
  - It restarts only if the ball goes airborne again after rolling (3 falling frames).
  - A point is kept every second frame and the newest point follows the ball, so 90 points cover 3 s.
  - Tube radius `kTrailRadiusRad` 0.0015 → 0.0025: the thin tube shimmered far away.
- **Club distances (this run):**
  - WD1, 28.3 m/s (full + 5 %, |v| 3.622): from (−493.2, 151.0, 1986.0), first bounce (380.5, −41.8, −548.5). Carry 2681 u, landing 193 u lower; rest (457.6, −771.6), 2917 u in total.
  - 16° club, 18.9 m/s, |v| 2.019: carry 959 u, total 1185 u.
  - SW, 15.3 m/s, |v| 0.999: carry 329 u.
  - At 7.51 u/m that drive is ~357 m carry; at 10 u/m, 268 m.
  - main.dol has no recognisable club-distance table: scans for 7 descending floats, ints, u16 and u8 at strides 1–64 found only maths and lookup tables (0x8065E00C…). Golf's `common.carc` holds no parameter file. The shot setup `func_80408B74` reads its curves through `func_80407AD8` (an SDA2 piecewise-linear table at r2 − 1344…), not decoded.
- **TEMP `glf-marker`** (`GolfObservePosture`, scene 14 only):
  - It logs each `glf_marker*`, `glf_mato*`, `glf_cup*`, `glf_map*` and `glf_teeOBJ` model, by name (all seen in the census), when it moves more than 2 u or the club changes. Cap 200 lines.
  - Fields: world position (ScnMdl +0x3C matrix), scale (|first column|), the club index, the ball (`(ball moving)` unless the current ball's +96 == 0), and the horizontal distance and height from the ball.
  - Purpose: the game's own marker should mark its full-power landing per club. Unverified whether `glf_marker` is in world or map space; the map and tee lines are there to scale it if needed.
- Build + smoke test base_1797398746: alive.

### Run base_1797397633 → build base_1797398016: full power at 27 m/s, wider hit zone, putt roll friction halved
- **User:** decrease the swing speed for maximum ball speed. Putts don't roll right: "the friction was too high, but if not, the speed is too low". Increase the club-face hitbox.
- **Log:**
  - Contacts at 17.3 / 25.7 m/s (driver) and 21.6 m/s (IR9) filled the meter to 0.66 / 0.83 / 0.62. The launch gate (steps 9 / 10) passed every time.
  - Near misses (`glf-hit near`): 31.2 m/s at 0.181 m (u 0.21) and 28.1 m/s at 0.260 m.
  - Putts: #1, 3.9 m/s head → |v| 0.1525 u/substep, rolled 31.2 u (~4.2 m at 7.51 u/m) in 129 frames. #2, 4.2 m/s → 42.7 u.
    - The deceleration is smooth: about 0.0022 u/substep per frame at |v| 0.15, 0.0010 at 0.06, 0.0008 near 0.01. There was no drop.
    - Start speed ~4.9 m/s and a 2.2 s roll for a 4 m putt is about 3× the deceleration of a real green.
- **Changes (wsr_vr_policy.cpp):**
  - `kGolfFullSwingMps` 35 → 27 m/s (WD1..SW use it; the putter's `kGolfBallScale` is unchanged).
  - `kGolfHitRadiusM` 0.12 → 0.20 m, `kGolfHitAboveM` 0.10 → 0.15 m (`kGolfHitBelowM` 0.60 unchanged).
  - New `GolfPuttGlideLocked(ball)`, called from `GolfLaunchApplyLocked` once per guest frame.
    - It runs for putter flights only: `meterHitClub == 7`, ball +96 != 0, +0x60 == 0x01000000.
    - On a rolling frame (|vy| < 0.004, y not 0.05 u below the lowest point so far, 0 < loss < 0.01), it gives back `kPuttGlideKeep` = 0.5 of the speed the game removed since the previous frame. It scales +0x88..+0x90 along the ball's own direction and writes the new |v| to +0x94.
    - Every deceleration (friction and slope) is scaled by 0.5, so the same start speed rolls twice as far and twice as long.
  - The putt meter's `kPuttRollU` = 2.15 / (1 − `kPuttGlideKeep`) = 4.3, so its 1 / 2 / 4 / 8 m dots stay right.
  - Unverified: how the cup capture behaves with the glide (it is skipped once the ball drops 0.05 u).
- Build + smoke test base_1797398016: alive.

### Run base_1797394829 → build base_1797394997: tee shots launch at address step 10
- **User:** the shot meter and hands look good, but no hits register.
- **Log:** at the first tee the address state went 0 → 1 → 3 → 5 → 10. Both contacts (12.3 and 4.2 m/s) logged `golf launch refused: address step 10, not 9`.
- **Earlier runs:** every tee shot that played on launched at step 10 (base_1797391110 f 3735, base_1797392796 f 2054, base_1797393586 f 3867); every later lie launched at 9. Only step 5 left the state stuck.
- **Change:** the launch gate accepts step 9 or 10 (`WsrVRObserveGolfShotState`). The step-5 re-pulse is unchanged.
- Build + smoke test base_1797394997: alive.

### Run base_1797393586 → build base_1797394406: launch only at address step 9, meter filtering, smooth Mii hands, lifted ground guides
- **User:** the shot meter needs filtering. The Mii hand spheres need smoothing or more polygons. "Sometimes when you hit on to the green the ball goes, but you do not teleport to it". The meter should follow uneven ground instead of being a flat plane that cuts into it.
- **Log:** `golf HUD bar draw skipped` fired; the user reported no gray this time.
- **No teleport (the last shot, f 12483, SW 10.4 m/s):**
  - The address state (calc 0x803F8558, step at `*(state + 8)`) went 0 → 5 at the new lie, and the address pulse fired. It never reached step 9.
  - The contact launched at step 5. There were no step 11 / 13, no stance re-lock, and the golfer stayed put for over 10 s while the ball rested about 250 u away (census).
  - Every other shot in the run launched at step 9: 0 → 5 → 9 (9 right after `golf address`), then 11 → 13 after the launch, then a new lie.
  - Static check: the state's ball-flight wait (loc 0x803F89BC..0x803F89DC: ball +96 != 0, +188 == 0) is one phase of a checkpoint sequence. `+4` is reset to 0 at each calc entry and stepped by leaf 0x80400AF8, and a phase runs when `+4 == +8`. The step numbers do not map one-to-one to checkpoints, so step 9 is taken from the log, not decoded.
- **Changes (wsr_vr_policy.cpp):**
  - `GolfRig::addressStep` / `addressStepAt` / `addressStepSince` record the address calc's step on every entry.
  - A launch request is consumed only at step 9. Otherwise it logs `golf launch refused: address step N` and the contact and meter hold are cleared; the ball stays put for another swing.
  - `WsrVRGolfAddressPulse` re-sends the pulse (B + recenter) when the step has sat at 5 for 1.5 s, both hands hold the club and the address calc ran in the last 200 ms, at most every 1.5 s. Log `golf address re-sent`.
  - Unverified that B is what moves 5 → 9.
- **Meter filtering (`GolfClubStepLocked`):** `meterLiveMps` is now the median of the last 3 raw head speeds (`meterRawHist`), then smoothed with a 50 ms time constant. Below 1.0 m/s (putter 0.3) it reads 0. The peak tick follows the filtered speed. Shot power still uses the raw contact speed.
- **Smooth Mii hands (Aurora `cockpit.hpp`):** `smooth_sphere`, 16 × 32 facets with per-vertex wrap lighting from the sphere normal (0.5 to 1.0), replaces the flat-shaded 12 × 24 ellipsoid.
- **Ground guides lifted (Aurora):** new flag `AURORA_GUIDE_LIFT` (`kGuideLift`): each ribbon corner is moved 5 cm toward the viewer (the midpoint of the eyes, eye = −Rᵀt of `AuroraCockpit::eyeFromSeat`) along its line of sight. Where it sits on screen is unchanged, but ground up to 5 cm above the flat ribbon no longer hides it.
  - Used by meter channels 1–4 and the aim line (now on `aurora_set_stereo_guide_ribbons` channel 0 with this flag, in place of `aurora_set_stereo_guide_segments`).
  - It is an eye projection, not a terrain sample. No usable ground-height query was found: the ball integrator `func_804125AC` builds collision probes (`func_803F2608`, vtable 0x806D4DC0) and runs the 0x8023E… KCL code, which would need guest calls from native code.
  - Club or hands closer than 5 cm above the meter can be drawn under it.
- Build + smoke test base_1797394406: alive, no warnings in the changed files.

### Run base_1797392796 → build base_1797393415: whole HUD bar draw skipped, +10 % power, Mii ball hands
- **User:** "still a bit of gray left on the hud". Wants shots about 10 % stronger (didn't reach the green, so putting is untested). Wants the hands to look like a Mii's (no fingers), with an image of Miis attached.
- **Log:**
  - `golf HUD bar texture hidden` fired for `WS2_glf_bar`, `_dot` and `_diamond` (`WS2_glf_arrow` was never bound).
  - Trails started and ended as designed. The drive's trail started at vy 0.300 after launching at 0.325; its bounces each started a short new trail.
  - Drives were 14.8 m/s (fill 0.60) and 28.7 m/s (0.89).
- **The gray:** the video frames (scratchpad `barzoom.png`) show the old bar with a dark see-through inside and a pale fill strip at its base. Neither uses the bar textures, so the texture hide leaves them.
- **Whole draw skipped:** `func_8041EB2C(r3 = bar object)` is the only function that reads the four bar textures (+236 / +240 / +244 / +248). It passes them to the RP draw helpers 0x801A68F4 / 0x801A7A4C / 0x801A8810 / 0x801A89D4 and also calls the GXBegin path through `func_80420390` → `func_80420600`. Its only caller, `func_80420854`, runs it unless `func_803FAD94()` returns non-zero; that caller is reached from `func_803FD430`.
  - New wrapper `WsrGolfHudBarDraw_8041eb2c` (wsr_vr_policy.cpp, `REGISTER_NATIVE_FUNCTION_AS(0x8041EB2C, …)`, the same pattern as the Swordplay 0x8035F238 wrapper) returns without drawing while `g_golfHideHudBar` is set, otherwise runs `MKW_GUEST_FUNC(8041EB2C)`. Log `golf HUD bar draw skipped` (2 lines). The texture hide stays as a backstop.
  - Not verified that the function only draws: it also calls `func_80407FE8` / `func_80411E7C`, which look like getters.
- **Power +10 %:** `kGolfFullLaunch` × 1.10 → {3.45, 3.25, 3.03, 2.83, 2.50, 2.19, 1.76}. The WD1 over-power cap 3.62 stays under `kGolfMaxSubstepSpeed` 4.0. The putter is unchanged. The meter's fill is a ratio to this table, so it reads the same.
- **Mii hands (Aurora `cockpit.hpp`):** `kMiiHands` draws every tracked hand as one sphere of radius 4.2 cm (`mii_hand`, 12 × 24 tessellation; `ellipsoid` gained ring and segment counts). It sits at the grip origin (palm centroid), or at the palm joint (joint 0) under hand tracking. Colour is the existing off-white glove colour; the Mii's favourite colour is not known to the runtime. This replaces the runtime hand mesh, the joint skeleton and the finger glove (those code paths are kept behind the flag).
- Build + smoke test base_1797393415: alive, no warnings in the changed files.

### Run base_1797391110 → build base_1797392599: HUD bar hidden by texture, WSR-style ground bar, ball trail, putt trace
- **User:** distance is good. The old bar is still on the HUD. Make the meter look like WSR's bar, placed in front of the ball like Wii Sports Club's GamePad view. Add a ball trail, only while the ball is in the air. Short putts (< 2 m from the hole) sometimes "stop or fall through"; the user suspects topping the ball into the ground.
- **Log:** no `golf power bar` line, so the `golf_powerbar*` models never reach the posture observer. They are never loaded: no `glf_bar_tex` / `glf_bar_frame` / `powerbar` string exists in main.dol, so `G3D/glf_bar_*.brres` in `Common/GlfScene/common.carc` are unused leftovers. The previous build's hide (GolfObservePosture) was dead code and is removed. The putter priority write ran (`golf putter draw priority 0x08 -> 0x21`, 8 lines); whether the putter showed is still to be asked.
- **The real HUD bar** (yellow-framed gauge with dots and a diamond, seen in the user's earlier video frames, scratchpad `vid2/sheet02.jpg`):
  - Textures from `G3D/WS2_glf_bar.brres` (strings 0x8067D254 file, 0x8067D26A `WS2_glf_bar_dot`, 0x8067D27A `WS2_glf_bar_diamond`, 0x8067D28E `WS2_glf_bar`, 0x8067D29A `WS2_glf_arrow`). In the disc file each TEX0 has toTexData 0x40 (`WS2_glf_arrow` 64×64 IA8, `WS2_glf_bar` 32×32 RGB5A3, `_diamond` / `_dot` 64×64 RGB5A3).
  - Bar object: constructor `func_804233BC` (vtable 0x806D6D98, base constructor `func_8035D9E8`) zeroes +236..+248. `func_80423508` loads the four ResTex (`func_8016A0A0`, name = string base 0x8067D254 + 22 / 38 / 58 / 70) into +236 / +240 / +244 / +248. It is called from `func_803FF75C` for the owner's +232 and +236 objects. Calc `func_804236DC` sets byte +96 = 1, `func_80422A00` clears it. The draw routine was not found.
- **Hide (texture level):** `GXLoadTexObj` (`gx_texture.cpp` `GX__LoadTexObj_80037780`, HLE of 0x80037780) asks `WsrVRSuppressGolfHudBarTexture(dataAddr)` (wsr_vr_policy.cpp) before loading.
  - It returns true only while `g_golfHideHudBar` is set: scene 14, immersive, first person, stored every frame in `MkwVRFirstPersonCommit`'s subview block.
  - The texture must also carry a TEX0 header at data − 0x40 (refs/ogws `g3d_restex.h` ResTexData: magic, +0x10 toTexData == 0x40, +0x14 name offset, the name's length in the word before it) whose name is one of the four above.
  - When it does, the 1×1 transparent placeholder is bound instead (`GxHostBindPlaceholder_gx`, the existing refused-load path). All four bar textures carry alpha, so the bar should draw nothing.
  - Log `golf HUD bar texture hidden: <name> data=` (8 lines max). Unverified in the headset.
- **New meter (`GolfPublishMeterLocked`, replaces the arc):** the WSR gauge flat on the ground in front of the ball along the target line, from 0.10 m ahead of the ball centre, 0.55 m long and 7 cm wide. Aurora guide channels:
  - 1: yellow frame, 4 mm lines;
  - 2: fill, half-width 2.7 cm, 24 pieces coloured by the power at each piece's middle;
  - 3: white dots, plus the swing's peak as a pale tick across the bar;
  - 4: diamond (a square turned 45°) just past the far end, at full power; it lights up when the fill reaches it. Not shown for the putter.
  - Layers sit above the aim line by 0.05 / 0.07 / 0.09 u (fill / frame and diamond / dots).
  - Clubs: fill = `GolfBallSpeed / kGolfFullLaunch` (display cap 1.08), teal → green → yellow, red past full, grey below the club's minimum; dots at 1/4, 1/2, 3/4.
  - Putter: fill = head speed / the speed that rolls 12 m on the flat. Roll ≈ 2.15 u per (m/s)², from this run: 5.7 m/s → 70.0 u, 7.4 m/s → 119.8 u (slightly downhill). Metres = u / upm. Dots at 1, 2, 4 and 8 m.
  - The 3 s hold after a hit and the shown / hidden rules are unchanged. Log `golf meter hit: head … club … -> fill …`.
- **Aurora:**
  - 6 guide channels (`cockpit.hpp` `kGuideChannels`).
  - `aurora_set_stereo_guide_ribbons` gained `flags`. `AURORA_GUIDE_TUBE` (`kGuideTube`) draws each segment as a 6-sided `tube`, radius = halfWidth radians × the segment middle's distance from the seat origin (at least 4 mm), so it stays visible from any side and at any range.
- **Ball trail:**
  - **Sampling (`GolfTrailSampleLocked`):** called from `GolfLaunchApplyLocked`, once per guest frame. The ball counts as airborne after 3 frames in a row where vy (+0x8C) falls by more than 0.002 u. In run base_1797391110 gravity took 0.004–0.006 u per frame off vy; rolling keeps it nearly flat; a bounce makes it jump up. The first frame without that fall ends the airborne phase. Positions come from +0x30, with the frames from the launch or bounce point kept. Up to 90 points (1.5 s). Flight byte +96 == 0 clears it.
  - **Drawing (`GolfPublishTrailLocked`):** guide channel 5 as tubes of 1.5 mrad, white at the ball to sky blue at the tail. When the airborne phase ends, the trail shrinks from its tail over 0.6 s. Shown in first person only.
  - Logs: `golf trail start|end` (24 lines max).
- **Putts:** TEMP `glf-putt` (`GolfPuttTraceLocked`) traces every putter flight (club 7 at contact): every frame for 20 frames, then every 5. Each line carries pos, v, |v|, +0x60 and +0x5C, with `DROP` when the ball sinks 0.3 u below its lowest point so far and `STATE` when +0x60 changes. 16 putts, 80 lines each. glf-fly only traced the first 6 flights.
  - What this run shows: putts launch flat (elev 0.0°, our vy = 0). A 1.1 m/s putt (|v| 0.042 u per substep) seemed to move the ball only about 0.04 u before it was back at its start position (from the census lines only, which are sparse).
- Build + smoke test base_1797392599: alive, no warnings in the changed files.

### Run base_1797389986 → build base_1797390888: VR power meter, HUD power bar hidden, putter priority test, distance −6 %
- **User:** the hit sound works now. Clubs still hit "a bit far". The putter is still invisible. Asked for a VR-native shot power meter and for the old one to be removed from the HUD.
- **Distance:** a 36.9 m/s drive launched 3.518 (at the over-power cap). `kGolfFullLaunch` × 0.94 → {3.14, 2.95, 2.75, 2.57, 2.27, 1.99, 1.60}; `kGolfOverPowerMax` 1.08 → 1.05.
- **Putter (`glf-club-dump`, PT_R vs WD1_R / IR9_R / SW_R):**
  - The ScnMdl words +0xC0..+0x240 match apart from matrices, heap pointers, +0x234 (0x9C vs 0x220) and **+0xD0 = 0x08 for the putter, 0x21 for every other club**. In `refs/ogws` `g3d_scnobj.h` (structure only), +0xD0 is `mPriorityDrawOpa`, +0xD1 `mPriorityDrawXlu` (both clubs 0x04).
  - Materials (`Common/GlfScene/common.carc` → `G3D/glf_club.brres`, read by scratchpad `clubmats.py` / `matdiff.py`): both putter MDL0s draw opaque (DrawOpa, no XLU flag, cull mode 2, alpha compare always, same blend word as the SW).
    - `M_PutterHead` vs `M_SwHead`: TEV stage 0 colour is TEXC × RASC + C0 (C0 = TEV reg 1 = (50, 40, 5)), stage 1 uses no raster colour (RAS1_TREF channel 7 → `GX_COLOR_ZERO`, which Aurora handles). Its reflection texture `glf_env04` is the only I4 texture among the clubs (others use `glf_env1` / `glf_env08`, IA8).
    - `glf_club_PT_M_Grip` normals are S8 (NRM0 format 1, 3-byte stride); every other club uses S16.
    - None of these explains an invisible model; no renderer warnings in the log.
  - **TEMP test (`GolfObserveClub`):** a putter ScnMdl (`_PT_` in the name) with +0xD0 == 0x08 gets 0x21, like the visible clubs. Log `golf putter draw priority 0x08 -> 0x21`. Replaces the `glf-club-dump` trace (removed).
- **HUD power bar hidden:** the game's power bar is 3D, not a layout pane: MDL0s `golf_powerbar_tex01`, `_tex01frame`, `_tex01bg`, `_tex01bg_out` (`G3D/glf_bar_tex.brres`, `glf_bar_frame.brres`, `glf_bar_tex_bg.brres`, `glf_bar_tex_bg2.brres` in `Common/GlfScene/common.carc`), drawn in a small perspective HUD viewport. `GolfObservePosture` sets the ScnObj draw-disable bits (+0xCC, bits 5|6) on any `golf_powerbar*` ScnMdl while first person is shown and clears them otherwise. Log `golf power bar <name> mdl= hidden|shown` (16 lines max).
  - Unverified: these models were not in the earlier census name list (it only ran early in the hole), so whether they reach the posture observer 0x8018F6C0 is shown by that log.
- **VR power meter (`GolfPublishMeterLocked`, called after the aim line in `MkwVRFirstPersonCommit`, scene 14):**
  - A flat arc on the ground around the ball, on the side away from the player: radius 0.42 m, 2.2 cm wide, from 70° behind the ball to 70° toward the target, at the aim line's height (ball y − 0.4 u).
  - It fills from the back end toward the target with the power the current head speed would give: `GolfBallSpeed / kGolfFullLaunch[club]` (putter: head speed / 6 m/s, display only). The full arc = 1.10; full power is at 1/1.10 of it, marked by a white notch outside the arc.
  - Colours: teal → green (0.6) → yellow (1.0); red past full (over-power, capped at 1.05); grey while the fill is below the club's minimum (`kGolfMinSpeedMps`, a tap that would be ignored). Unfilled: dark, dark red in the over-power zone. A pale notch inside the arc marks the swing's peak (held 1.5 s, then falls at 20 m/s per s).
  - Live speed is fed from `GolfClubStepLocked` (`meterLiveMps`, 0 after 100 ms without a new pose); the fill falls back at 2 power units per s.
  - After a contact the arc holds that shot's power at the ball and target line it was hit from for 3 s (`meterHit*`). Log `golf meter hit: head … m/s club … -> power …`, and `golf power meter shown|hidden`.
  - Shown at address (ball at rest, golfer within 25 u, as the aim line) and during the hold.
- **Aurora:** guide ribbons now have 2 channels with a colour per segment, 96 segments each (`lib/gfx/cockpit.hpp` `guides`, `set_guide(channel, …, colors, uniformColor)`). New `aurora_set_stereo_guide_ribbons(channel, seatPoints, colors, count, halfWidth)` (`include/aurora/aurora.h`, `lib/gfx/common.cpp`). `aurora_set_stereo_guide_segments` is channel 0 with one colour (the aim line); the meter is channel 1.
- Build + smoke test base_1797390888: alive.

### Run base_1797389493: faint hit sound → main id on TV too; putter ScnMdl dump
- **User:** the hit sound was there but "very faint"; the putter was still invisible, though putts worked. Distance was not commented on. A 35.4 m/s drive launched 3.378 and went 2591 u (was 2943).
- **Log:**
  - `func_802B76DC` returned r3 = 1 for 1426 / 1428 / 1430 on every shot.
  - `glf-club-vis`: PT_R flags 0x40000000, column scale 1.000 and position by the golfer, like WD1 / IR7 / SW (all visible). Nothing in those fields marks the putter as hidden, and the user cannot see it at rest either, where the game places it itself.
- **Change (`wsr_vr_policy.cpp`):**
  - **Sound:** the main id (1425 / 1427 / 1429, the remote-speaker hit, which this port does not output) is now also played through `func_802B76DC`, before the `_TVSP` id. Both results are logged.
  - **TEMP `glf-club-dump`:** on each club's 3rd `glf-club-vis` line, the ScnMdl words +0xC0..+0x240 (the club ScnMdls are 0x240 apart), to compare the putter with a visible club.

### Run base_1797388119: distance trimmed, TV hit sound, putter visibility trace
- **User:** distance "a tiny bit too far, but almost exactly right"; the putter could not be seen; still no hit sound.
- **Log:**
  - The drive at 38.6 m/s launched 3.834 (1.10× over full power) and went 2943 u (h −202).
  - A sand-wedge shot at 25.5 m/s launched 1.290.
  - Putts at 5.4 and 1.9 m/s launched 0.215 / 0.074. Their contacts worked, so the putter's head pose is right even though the user saw nothing.
  - Many putter grabs missed (0.25–0.60 m from the grip), consistent with not seeing it.
  - Every shot logged `golf hit sound …`, but nothing was heard.
- **Sound route:**
  - `func_80408B74` (loc 0x80408C0C / 0x80408C2C / 0x80408C4C) plays 1425/1426, 1427/1428 or 1429/1430 through `0x80407AD8`, exactly like our call.
  - `0x80407AD8` → `0x802B75F0` → `0x802BAA80` (r6 = 1) → `0x802BA5D8`, which returns early when `0x802B9EDC(obj, id)` fails. Not traced further.
  - `func_8041556C` (ball launch) calls `0x803F2608` / `0x803F2294` and `0x8023EB4C` / `0x8023EC3C` on ball +372 / +368. These go into effect code (`0x80116430`, `0x80116500`, `0x8023D538`), so they are effects, not the hit sound.
- **Change (`wsr_vr_policy.cpp`):**
  - **Distance:** `kGolfFullLaunch` × 0.96 (WD1 3.34, WD3 3.14, IR3 2.93, IR5 2.73, IR7 2.42, IR9 2.12, SW 1.70); `kGolfOverPowerMax` 1.15 → 1.08.
  - **Sound:** after the two `0x80407AD8` calls, the TV-speaker id (id + 1) is also played through `func_802B76DC(r3 = id)`. That calls `0x802BB724(*(*(r13 − 12440) + 1512), id)`, with r13 − 12440 = 0x806F5828, checked as a valid pointer first. Its r3 result is logged.
  - **TEMP `glf-club-vis`:** every 0.5 s per live club (12 per club, 60 total), the ScnObj flags +0xCC, LOCAL (+0x0C) translation and column scale, WORLD (+0x3C) translation, and whether we wrote the hand pose.

### Golf flight model decoded; launch calibrated to the hole 1 map (no headset run)
- **User (screenshot of the hole 1 map):** in the original game a driver easily clears the pond. They asked whether our units-to-metres conversion is right.
- **The VR view scale is not involved:** ball distance is purely the game's flight from our launch speed. The VR scale (upm ≈ 7.3–7.5, from the Mii eye height) only sizes the view.
- **The map:**
  - Tee to pin is ~340 px. The pond spans ~70–150 px from the tee (0.21–0.44), and the game's yellow target marker sits at ~198 px (0.58).
  - The hazard drop spot (−221.0, 0.6, 1246.4), 780 u out, is the pond's near edge. That puts the far edge at ~1670 u, the marker at ~2200 u and the pin at ~3800 u.
  - So the game's own full drive carries roughly 2000–2300 u. Ours (|v| 2.14) carried 1196 u into the pond.
  - The game's own drives in the earlier flight comparison (|v| 1.25 / 1.53) came from our weak bridged remote swings, not from full shots.
- **Flight step (`func_80413E88`, called per substep; +84 = substep counter, +92 = +84 / 4):**
  - `0x803EE06C(ball + 136, out)` gives a direction from the velocity. Then v += dir × (`+0x94` speed × 0.0012 (SDA2 −52 = 0x806FE6EC) × `+0x98` backspin), and backspin ×= 0.9985 (SDA2 −48 = 0x806FE6F0). This is the lift.
  - Side spin `+0x9C`: v += perpendicular (`0x803EE130` of (vz, 0, −vx)) × speed × 0.001 (SDA2 −80) × side spin, and side spin ×= 0.999 (SDA2 −44). This is the game's own curve; it stays 0 in our launches.
  - `func_804147D8` recomputes `+0x94` = |`+0x88`| every step, so lift is the game's own for our launches too.
  - `func_80413340` (bounce) zeroes `+0x98` / `+0x9C` / `+0xA0` (SDA2 −228 = 0.0).
- **Fit (scratchpad `flight2.py`):** with that lift, gravity 0.002 and drag 0.001 per substep reproduce run base_1797383434's drive within 2.5 u over 200 frames. Carry to fairway level (h −150): v 2.14 → 1152, 3.0 → 1958, 3.5 → 2489, 4.0 → 3019 u.
- **Change (`wsr_vr_policy.cpp`, no new hook):**
  - **Full-power launch per club** (`kGolfFullLaunch`, u/substep), set for a carry ladder to tee level with the existing elevations (apex ≈ 0.1 of carry):

    | Club | Launch | Carry |
    |---|---|---|
    | WD1 | 3.48 | 2300 u |
    | WD3 | 3.27 | 2070 u |
    | IR3 | 3.05 | 1840 u |
    | IR5 | 2.84 | 1656 u |
    | IR7 | 2.52 | 1426 u |
    | IR9 | 2.21 | 1196 u |
    | SW | 1.77 | 874 u |

  - **`GolfBallSpeed`:**
    - full power at `kGolfFullSwingMps` = 35 m/s;
    - slower swings: (s / 35)^0.6 for WD1..IR7, linear for IR9 / SW;
    - faster swings: linear up to 1.15×;
    - putter unchanged (linear `kGolfBallScale`). The smash table no longer scales WD1..SW.
  - **Curve:** `kGolfCurvePerRadFrame` 0.012 → 0.0027. It is added every frame until the first bounce, so it accumulates. At the 8° face-to-path clamp, 0.012 would drift a 3.48 drive ~1000 u sideways; 0.0027 gives ~230 u. The out-of-bounds drive in run base_1797375971 had −0.0081/frame.
- **Still open:** the game's own per-club launch speed and loft, computed in the shot setup `func_80408B74` (its preview with r7 = 0 likely places the map marker). Not traced; the ladder above is our calibration.

### Run base_1797383434: face read at the ball and from the address face, more power
- **User:** "still not hitting very strongly or very straight"; asked what feels weak, chose "lands too short".
- **Log:**
  - Drive 32.2 m/s, face −6.2°, path 0.4°: start 0°, |v| 2.150, apex 47.8 u.
    - It flew dead straight along the target (0.329, −0.944) for 1216 u, then sank (y −41 → −71 over 40 frames): water past the fairway.
    - The game dropped the ball at (−221.0, 0.6, 1246.4), 780 u out. That is where the flight's ground track (t=120: (−221.1, 1230.0)) entered the hazard.
    - The same drop spot ended a 23.8 m/s drive in run base_1797375971, so its "774 u" was also a drop and not a carry.
  - Second shot 39.0 m/s, face −32.1°, path −15.9°: start −6.0° (the clamp), rested 1651 u out.
  - Faces across runs base_1797375971 and base_1797383434: −28.1, −4.6, 5.8, −21.4, −6.2, −32.1°. They are mostly closed, so off-line shots start left.
- **Change (`wsr_vr_policy.cpp`, no new hook or offset):**
  - **Face at the ball:** `GolfClubStepLocked` keeps the face angle of each pose (`GolfRig::prevFaceRad`, stored with `prevHead`). The contact face is now interpolated at the crossing fraction `u` between the previous and current pose, not the current pose (the face turns fast near impact).
  - **Address face:**
    - While A is held at the ball (`stepUpActive`), with head speed < 0.5 m/s and the head < 0.15 m from the ball, the face angle is averaged (EMA 0.1, clamped ±30°) into `addressFaceRad`.
    - The contact face is measured from it.
    - It is reset on each step-up press and on a stance re-lock.
    - New log: `golf contact face: pose …, previous …, at ball (u=…) …, address … -> …`.
  - **Power:** full power at `kGolfFullSwingMps` 25 m/s (was 30), cap `kGolfMaxSubstepSpeed` 4.0 (was 3.4).
- **Flight model fit (scratchpad sim, for later tuning):** per frame, quadratic drag c ≈ 0.00228 and gravity ≈ 0.0048 u/substep, fitted to this drive. The game applies no visible lift, so a 10° drive peaks at only ~5 % of its carry.

### Run base_1797375971: more direction stabilization, power curve for full swings
- **User:** "add some more directional stabilization"; "you still cannot hit the ball with enough power". The hole-start A fix worked (the player reached the tee).
- **Log (four shots):**
  | Club | Head m/s | Face / path ° | Start ° | \|v\| u/substep | Result |
  |---|---|---|---|---|---|
  | WD1 | 48.3 | −28.1 / 6.0 | −9.0 | 2.759 | out of bounds, reset (`STATE END d=10.8`) |
  | WD1 | 49.8 | −4.6 / 17.6 | 1.2 | 2.843 | 2086 u |
  | WD1 | 23.8 | 5.8 / 11.8 | 2.2 | 1.360 | 774 u |
  | IR3 | 23.8 | −21.4 / −4.0 | −7.0 | 1.293 | — |
- **Change (`wsr_vr_policy.cpp`, tuning only, no new hook or offset):**
  - Stabilization: dead zone 3° → 6°, `kGolfAimAssist` 0.5 → 0.3, start clamp 12° → 6°, face-to-path clamp 15° → 8°.
  - Power, new `GolfBallSpeed(head, smash, club)`, used by both launch paths:
    - for WD1..IR7, v = 2.0 × smash / 1.45 × (s / 30)^0.6 below 30 m/s, and linear above it (so 24 m/s gives 87 % of full power instead of 68 %);
    - IR9, SW and the putter keep the linear scale 2.0 / (35 × 1.45);
    - cap `kGolfMaxSubstepSpeed` 3.0 → 3.4.

### Run base_1797375710: hole start blocked by our A → A is ours only in the address state
- **Symptom (user):** the player could not reach the tee-up, because the game wants an A press before it hands over control.
- **Log:**
  - The stance locked (`golf stance lock … ball dist=12.10`) during the hole start.
  - Every A press then logged `golf step-up` / `released` (17 times), and no `glf-state` line was ever written.
  - So the address calc **0x803F8558** never ran: the game was still in its pre-control state.
  - `ownsA = atRest && atAddress` was true there, so `StepOpenXR` removed A and the game never saw it.
- **Change (`wsr_vr_policy.cpp`):**
  - `WsrVRObserveGolfShotState` stores `GolfRig::addressCalcAt = now` on every entry with `calcAddr == 0x803F8558`.
  - The anchor's `atAddress` now also needs `inAddressState` (that entry within the last 150 ms).
  - So the step-up and A ownership start only once the game's address state runs, and the hole-start A reaches the game again.
  - No new hook or offset: 0x803F8558 is the existing entry observer.

### Run base_1797375079 → build base_1797375586: A kept from the game at address, per-club tap threshold, one launch per contact, +15 % power
- **User:**
  - shots are still short of where they should go;
  - the wedge should accept slow swings;
  - every shot from the edge of the green was "deleted", as if out of bounds;
  - the A step-up "teleports around randomly".
- **Log:**
  - **A:** each press logged a stance re-lock from ball dist 12.10 to 9.11 (8.68, 8.29 at later lies), and back on release. **The game's own A at address steps the golfer ~3 u toward the ball.** That moved the avatar, our stance re-locked and dropped the step-up, so the view jumped twice per press.
  - **Green:** chips of 7.4 and 7.9 m/s (SW) were ignored as taps (min 8 m/s). Then a 14.3 m/s chip (|v| 0.568 at 27°) carried 114 u, rolled to 227 u, and was stopped while still rolling at 0.22 u/substep (STATE END, v = 0). The next stance was back at the old lie, which looks like the game's out-of-bounds or hazard reset; the ball did not fall through the ground (h −2.5).
  - **Putter:** launched twice, one frame apart (f 13012 and 13013), because the launch cleared `contactValid` and the follow-through then counted as a new contact.
  - **Distance:**
    - WD1 44.6 m/s → |v| 2.232, 1536 u (~204 m at 7.51 u/m);
    - IR3 32.3 m/s → 868 u;
    - IR5 34.3 m/s → 951 u.
- **Changes:**
  - **A ownership:** the anchor sets `GolfRig::ownsA` (+ `ownsAAt`) = step-up held, or at address with the ball at rest. New `WsrVRGolfOwnsAButton()` (`wsr_vr_scene.h`) returns it while fresh (100 ms). `StepOpenXR` (scene 14) then clears `kButtonA` from the remote. In menus, on the virtual screen and during flight, A reaches the game as before.
  - **Tap threshold** per club, `kGolfMinSpeedMps` = {8, 8, 8, 8, 8, 4 (IR9), 2 (SW), 0.5 (PT)} m/s.
  - **One contact per 1.5 s** whether it launched or not (`fresh` now tests only `contactAt`).
  - **Power:** `kGolfBallScale` = 2.0 / (35 × 1.45); cap `kGolfMaxSubstepSpeed` = 3.0.

### Run base_1797374775 → build base_1797374995: more power, no spike guard
- **User:** "the power is just not there to be able to hit it far."
- **Log** (pose-timed speeds):
  - Drive 1: 40.1 m/s → |v| 1.605 at 10°, apex 21.9 u, first bounce 784 u, rest 1031 u from the tee (game's own drives on hole 1 rested ~790 u).
  - Drive 2: 37.2 m/s → 1.489, landed 505 u out and came back to its lie (hazard drop).
  - 3-iron: contact 46.2 m/s, but the 1.5× guard launched it at 18.0 m/s (|v| 0.686, carried 169 u).
  - The step-up moved the view 0.6–1.2 m each time. The hit sound ran for every shot (`golf hit sound 1425/1426`, `1427/1428`).
- **Changes:**
  - The 1.5× spike guard is removed. Contact speed is now capped at `kGolfMaxHeadSpeedMps` = 70 m/s.
  - `kGolfBallScale` = 2.0 / (40 × 1.45): a 40 m/s driver swing gives 2.0 u/substep. `kGolfMaxSubstepSpeed` = 2.8.
- **Open:** whether the course looks short because of the world scale (1 m = 7.27 u from the Mii's 12 u eye) rather than the launch. The in-game yardage would give the course's own units per yard.

### Run base_1797373402 → build base_1797374603: swing speed timing, power, loft, hit sound, hold-A step-up
- **User:** the aim line "looks great". Holding A should move them closer to the ball, as in the original game. Distance is still far too short. The 3-iron's flight looked like a 9-iron, and the power looked too low. Hitting the ball no longer makes a sound.
- **Log:**
  - Drive (WD1): contact read 67.7 m/s but launched at 31.8 (|v| 0.848). The frame before read 21.2, and the 1.5× spike guard cut the contact speed.
  - The cause is the frame timing. The `glf-shake` lines show the club pose repeating on some guest frames (f 2672/2673, 2676/2677) while the XR compositor skipped slots. Distance over guest dt therefore read 0, then double.
  - 3-iron: 52.1 m/s → |v| 1.321 at 15°. Apex 29 u, first bounce ~528 u, rest ~544 u. The tee drive (0.843) rested ~513 u out.
- **Swing speed** (`GolfClubStepLocked`):
  - The head speed is measured over the time between hand poses (`DrivingSnapshot::published_ns`, `GolfRig::prevHeadNs`, clamped 4–60 ms) instead of guest dt.
  - A guest frame with no new pose is skipped: prevHead is kept and no contact test runs.
  - The 1.5× spike guard stays, now against the previous pose interval.
- **Power:** `kGolfBallScale` = 2.0 / (50 × 1.45), so a 50 m/s driver swing gives 2.0 u/substep (the game's own fairway shots launched at 1.92–1.93). The cap `kGolfMaxSubstepSpeed` is now 2.4.
- **Loft:** typical real launch angles: WD1 10°, WD3 10.5°, IR3 11°, IR5 12.5°, IR7 16°, IR9 20°, SW 27°, PT 0°. These are tuning values, not read from the game. The game's own per-club values are in the shot setup `func_80408B74` (2,793 lines; not traced). Spin stays 0.19·|v|.
- **Hit sound** (static, `build/generated/functions/`):
  - Sound names come from `files/Sound/Static/Sp2Snd.brsar` (SYMB string table + INFO sound table, parsed read-only):
    - 1425/1426 = `SE_GLF_TR_DRIVER_HIT` / `_TVSP`;
    - 1427/1428 = `SE_GLF_TR_IRON_HIT` / `_TVSP`;
    - 1429/1430 = `SE_GLF_TR_PUTTER_HIT` / `_TVSP`.
  - The table agrees with the code: 1465 = `SE_GLF_LV_ShotAngleAdj` (aim, `func_803FD248`); 1487–1490 = club change (`func_80409610`); 1494–1501 = crowd `Kansei_*` (`func_803FE9E8`).
  - They are played only by the shot setup `func_80408B74` (loc 0x80408BE0: r7 != 0 or r5 != 0 branches past them to 0x80408C68), and only when its r5 == 0 and r7 == 0. So the commit `0x803FA4F0` (r7 = 1) plays none, and our direct ball write skipped the sound.
  - Category from the club object: 0 → driver, 1–2 → iron, 3 → putter.
  - The player is `func_80407AD8(r3 = *(r13 − 11392) = *(0x806F5B40), r4 = id, f1 = power)`:
    - it returns if power < 0.002 (SDA2 `0x806FE1E0`; sda2_base 0x806FE720 from recomp.yml);
    - volume = clamp(0.25 + 0.75 p, ≤ 1) (`0x806FE1E4`/`E8`/`EC`); pitch = clamp(0.9 + 0.1 p, 0.25..2) (`0x806FE1F4`/`F8`/`FC`, `E4`);
    - it plays through `func_802B75F0(*(r3 + 4), id, 1 << *(entry + 200), vol, pitch)`.
  - **Change:** `WsrVRObserveGolfShotState` calls `MKW_GUEST_FUNC(80407AD8)` after the ball write, for id and id + 1. Ids: WD1/WD3 → 1425, putter → 1429, else 1427. Power = |v| / 2.0 clamped to 0..1.
    - The call runs outside `g_policy_mutex`, on a `GuestInterruptCallbackContext` copy, from the address calc's entry. It is skipped unless `*(0x806F5B40)` and `*(+4)` are valid.
    - Log: `golf hit sound`.
- **Hold-A step-up** (anchor Golf block):
  - On the right-A press (`OpenXRReadWiiRemote` hold & `kButtonA`), with the ball at rest (byte `+96` == 0) and at address (lockBallDist ≥ 0, within 25 u), the view moves horizontally. The player's own head (`seat_from_head`, seat → world = eye + R(yaw)·seat·upm) ends up a set distance behind the ball, along golfer → ball = (−tz, tx) for a right-handed golfer, mirrored for left:
    - woods 0.50 m, irons 0.42 m, SW 0.40 m, putter 0.25 m (tuning values).
  - The offset (`GolfRig::stepUpOffset`) is latched for the hold. It is dropped on release and on a stance re-lock. `hasPrevHead` is reset on each jump, so the club's jump cannot count as a contact.
  - A still reaches the game.
  - Log: `golf step-up`.

### Runs base_1797371853 / base_1797371942 → build base_1797372825: world shrank after a pause; aim line
- **Shots (build base_1797371407, 1:1 speed, cap 2.0):**
  - Run 371853: full drive 75.5 m/s → |v| 2.000 (cap). It carried ~1088 u into the water and was dropped 781 u out.
  - Run 371942: half swing 29.4 m/s → |v| 0.784, came to rest ~250 u out. Next shot 41.8 m/s → |v| 1.115, ~520 u.
  - A second contact one frame after a launch is refused ("ball in flight"), as intended.
- **The pause bug** (the user, after pausing: "moved me way far back and up and I could not hit the ball"):
  - In both runs, STAGE head height minus seat head height read **2.28–2.30 m**. Earlier runs read 1.64 m, so this STAGE floor is ~0.64 m too low.
  - In run 371942 the first in-range reading (< 2.3 m) came right after the first pause; the old code then smoothed toward each new reading.
  - The scale went from 12/1.65 to 12/2.28 u/m. The world shrank by 28 %: the ball was out of reach and the ground far below.
  - Every return from the pause screen also re-latches the immersive base at the head (`openxr_integration.cpp` `BuildPublishedFrame`: `!last_immersive_`). Run 371942 also had 4 reference-space change events (LOCAL + STAGE), each resetting the base (`ApplyPendingReferenceSpaceChange`).
- **Fix** (`WsrVRFirstPersonGetAnchor`, Golf block):
  - **Scale:** the eye height is taken once, from the first reading inside 1.20–2.05 m; otherwise 1.65 m is kept (logged as "STAGE reading implausible"). It is never changed afterwards.
  - **Height:**
    1. `originRefM` = the first seat-origin height above the STAGE floor.
    2. After a re-latch, the eye moves by (origin − originRefM) × upm (`eyeDropM`). A resume while bent over no longer lifts the world, and a constant STAGE error cancels out.
    3. A jump > 0.8 m resets the reference ("golf floor reference reset").
  - TEMP `glf-eye` logs each change.
- **Aim line** (user: the target line can't be seen in VR; aim is the left stick = D-pad left/right):
  - `GolfTargetLine` now uses the golfer's **live** facing (avatar root +Z, horizontal) instead of the locked stance → ball direction. At lock both gave yaw −1.90 (run 371942); the earlier launch check (within 0.3°) still holds.
  - New Aurora API `aurora_set_stereo_guide_segments(seatPoints, count, halfWidth, color)` (`aurora.h`; `gfx/common.cpp` → `gfx/cockpit.hpp` `set_guide` / `guide_ribbons`):
    - flat ribbons in the cockpit seat frame, drawn in the cockpit pass, depth-tested against the scene;
    - at most 64 segments; they lapse 200 ms after the last call;
    - they join the geometry cache key (`guide_key`).
  - `GolfPublishAimLineLocked` (called beside `GolfPublishWatchLocked`, scene 14):
    - draws dashes of 12 cm with 8 cm gaps, from 0.3 m behind the ball to 3 m ahead, 1.2 cm wide, pale (0.80, 0.85, 0.78);
    - height = ball centre − 0.4 u (on a flat lie the ball centre sat 0.50 u above the feet, run 371214);
    - world → seat = the anchor's vVr (stance yaw, `lastEyePos`) ÷ upm;
    - shown only in first person, with the ball at rest (`*(*(0x806F5B80)+4804)` byte +96 == 0) and the golfer within 25 u of it.
  - TEMP `glf-aim` logs each heading change > 0.5° with the golfer, ball and stance positions. It is there to confirm how the game's aim moves the golfer (an orbit about the ball, or a turn in place); not yet observed.
- **Stance relock:** an aim turn no longer relocks the view (the ball stays within 1 u and the golfer's ball distance changes ≤ 0.3 u from the lock, `lockBall` / `lockBallDist`). The player turns their own body to the line. A new lie (ball moved), or a walk or step (distance changed), still relocks once settled.

### Run base_1797371214 (glf-fly) → build base_1797371407: hazards, capped swings, stance thrash
- **Swings:** raw contact speeds 76.7, 96.0, 86.4 m/s. With the 1.6 gain every shot hit the 1.8 cap (launch |v| 1.791 each time).
- **Shot 1** (tee, start −3.2°):
  - apex +29.4 u at t 50; carried **944 u** (t 188).
  - It then sank slowly (vy decaying while falling, y 150 → −72): **water**.
  - At END, `+60` = 0x00010000 and the ball was reset to (−331.9, 0.5, 1183.9), 811 u from the tee (the hazard drop).
- **Shot 2** (from the drop, start 7°):
  - at t 111 (d 624 u) the velocity flipped sideways, (0.22, −0.37, −1.11) → (0.70, 0.06, 0.05): it hit an obstacle;
  - it then fell into the hazard again and was **re-dropped at the same spot** (−331.9, 0.5, 1183.9). The player saw no progress.
- **Shot 3:** first bounce at t 102 (d 587 u) with a strong rebound (vy −0.31 → +0.60, apex +72 u); came to rest 836 u out at (−52.0, −4.8, 388.5).
- **Result:** the flight model is fine; distance was set by the cap, plus hazards on hole 1. Spin (`+0x98`) decays in flight and drops to 0 at the first bounce. `+0x9C` stayed 0.
- **Stance thrash:** while the golfer walked to the dropped ball, the 0.5 u threshold re-locked 9 times in 0.5 u steps back and forth.
- **Changes:**
  - **Speed:** gain 1.0 (`kGolfControllerSpeedGain`); `kGolfMaxSubstepSpeed` = 2.0; `kGolfBallScale` = 2.0 / (75 × 1.45), so a 75 m/s raw swing reaches the cap; tap threshold 8 m/s.
  - **Stance re-lock:** only once the avatar has stayed within 0.1 u for 0.4 s (`GolfRig::stableRef`/`stableSince`) and is > 0.3 u from the locked stance.

### Flight comparison (runs base_1797303578, base_1797363971, base_1797369591, base_1797370590) → build base_1797371062
- **User:** still can't hit far enough. Their max raw head speed last run was 63.1 m/s (×1.6 = 101 → capped launch 1.8 u/substep).
- **Tee drives on hole 1** (tee ball (−493.2, 150.95, 1986)), from the `glf-ball` dumps. "In 20 frames" is the horizontal distance and rise from f0 to f+20.

  | Run | Launch \|v\| | Elevation | Spin `+0x98` | In 20 frames | Rest (next stance) |
  |---|---|---|---|---|---|
  | game 303578 | 1.253 | 10.1° | 0.238 | 94.8 u, +10.9 | (−250, 1241), ~785 u |
  | game 363971 | 1.531 | 9.8° | 0.291 | 130.4 u, +18.2 | (−235, 1243), ~788 u |
  | ours 369591 | 2.200 | 10° | 0.418 | — | (−187, 1253), ~795 u |
  | ours 370590 | 1.791 | 9.7° | 0.340 | 135.4 u, +19.4 | run ended in flight |

- **Game fairway shots** (shot 2 in both runs) launched at **1.934 and 1.920**, which is above our 1.8 cap. So the game's own range goes at least that high.
- **Result:** launch fields and early flight match the game's in kind (same elevation, same spin/speed ratio), and ours is faster. Yet every drive comes to rest ~790 u from the tee whatever the speed. The distance is lost after f+20: landing, bounce, roll, or the hole's terrain.
- **`+0x9C`** becomes non-zero during the game's flights (−0.036, 0.49, 0.32 at f+20) but stays 0 in ours; role unknown.
- **TEMP `glf-fly`** (`GolfFlightTraceLocked`, called from `GolfLaunchApplyLocked`): logs every 10 frames while byte `+96` != 0, plus each bounce (vy jumps), `+60` change and the end. Fields: distance, height, apex, pos `+0x30`, v `+0x88`, `+0x94`, `+0x98`, `+0x9C`, `+0x60`, `+0x5C`. 6 flights, 120 lines each.

### Run base_1797370301 → build base_1797370484: controller speed gain
- **User:** shots are better but don't go far; their swings were near max, and a controller is hard to swing fast because it lacks a club's inertia.
- **Log:** contact 35.2 m/s → launch used 21.7; contact 85.5 → 31.9. The 3-frame mean (build base_1797370005) pulled in the slower frames before impact, while the club was still accelerating.
- **Changes:**
  - **Contact speed** = this frame's head speed, limited to 1.5 × the previous frame's (spike guard), × `kGolfControllerSpeedGain` = 1.6. The putter keeps 1:1.
  - So a 35 m/s controller swing = 56 m/s → about a full drive (1.6 u/substep); the 1.8 cap is ~62 m/s.
  - **Tap threshold** `kGolfMinShotSpeedMps` = 10 m/s after the gain (about 6 m/s real).

### Run base_1797369591 (club-face launch works) → build base_1797370005: stabilization, taps, short shots
- **User:** it works "a little too well" (their real driver swing). They asked for shot stabilization and to ignore slight taps (except with the putter). After a slight tap the ball moved but they were not moved to the next stroke.
- **Log:**
  - Full shots ran the whole flow: launch → address state steps 11/12 → 13/14 → 0 → 5 → 9 (next address), and a new stance lock at the second lie.
  - The user's full swings read 56.6 and 57.7 m/s and hit the old 2.2 u/substep cap.
  - Shot 1: face −17.2°, path 9.1° → start −10.6° plus a hook.
  - The 1.9 m/s tap (IR3) launched |v| 0.081. The state then went straight 7 → 9 (back to address), and ball `+60` stayed **0x00000000** (not 0x00010000), so every later contact was refused ("not at rest").
  - The golfer moved less than the 3 u stance re-lock distance, so the view stayed put.
- **Changes:**
  - **Power:** `kGolfBallScale` = 1.6 / (55 × 1.45), so a 55 m/s driver swing gives 1.6 u/substep (the game's own drives: 1.25, 1.53). Cap `kGolfMaxSubstepSpeed` = 1.8.
  - **Contact speed** = mean of this frame's head speed and the two before (`GolfRig::speedHist`), against single-frame tracking spikes.
  - **Stabilization** (`GolfStabilizeAngle`): face and path within ±3° count as square; beyond that the angle is scaled ×0.5 (`kGolfAimAssist`). Start direction is clamped to ±12°, face − path to ±15°. The putter has no curve.
  - **Taps:** any club but the putter ignores contacts slower than 8 m/s (`golf tap ignored`); the putter needs 0.5 m/s.
  - **Rest check:** the launch only needs byte `+96` == 0 (not in flight).
  - **Stance re-lock** distance is now 0.5 u (was 3 u), so a short shot's new lie moves the view.
- **Open:** whether the game counts a very short shot as a stroke (the state path 7 → 9 skips the next-lie sequence).

### Run base_1797368882 → build base_1797369235: launch the visible ball directly
- **User:** "that hid the tee, but not the ball".
- **Log:** the contact at f 2961 (26.9 m/s, face 3.8°) called 0x803FA4F0 + 0x80410CAC from 0x803F8558. `+60` became 0x01000000 on **ballMgr + 4816** (0x80CFF33C), but the address state stayed at step 10 and no flight frame followed.
- **Ball manager layout** (static: `func_80410FDC`, `func_80410CB4`, `func_80410C6C`), ballMgr = `*(0x806F5B80)` (0x80CFE06C):
  - balls at `+4 + 480·i`; `+4812` = count; **`+4804` = current ball**; `+4808` = saved current;
  - **`+4816` = a separate shot ball.** `0x80410CB4` resets it (`0x804155F8`: +96 = 0, +97 = 1) and makes it current (saving the old one in `+4808`); `0x80410C6C` restores.
  - `func_80410FDC` runs the current ball's calc (`0x80414A54` → integrator `0x804125AC`) when its `+96` != 0 and `+364` == 0.
  - The visible ball at address is slot 0 = ballMgr + 4 = 0x80CFE070 (vtable 0x806D5DE0): the ball found in every run. (Correction: the earlier note "ball = mgr + 4816" was wrong.)
- **What a real launch writes** (run base_1797303578 dump, frame before → launch frame):
  - `+0x60` 0x00010000 → 0x01000000;
  - `+0x7C..+0x84` = `+0x88..+0x90` = (0.4074, 0.2186, −1.1709), i.e. 10.1° elevation for the driver;
  - `+0x94` = 1.2526; `+0x98` = 0.2376 (0.19 × speed).
  - Everything else (orientation `+0x0C..`, positions `+0x30`/`+0x64`/`+0xF0`/`+0x120`/`+0x12C`, counters `+0x54`/`+0x5C`/`+0x138`/`+0x14C`/`+0x150`, `+0xB4`, `+0x15C`, `+0x16C`) is the integrator's output from then on. Correction: `+0x64` is the previous position, not the launch point.
  - At rest `+188` = 0 and `+364` = 0.
- **Change:** `WsrVRObserveGolfShotState` no longer calls guest functions. At the address calc's entry (0x803F8558; requests are consumed only there), with the current ball `*(ballMgr + 4804)` at rest, it writes:
  - `+0x7C`/`+0x88` = v;
  - `+0x94` = |v|;
  - `+0x98` = 0.19·|v| (0 for the putter);
  - byte `+96` = 1, `+97` = 0.
  - v: speed = head m/s × smash × `kGolfBallScale`; elevation per club (WD1 10°, WD3 12.5°, IR3 15°, IR5 18°, IR7 22°, IR9 28°, SW 34°, PT 0°); start direction = target + 0.75 face + 0.25 path.
  - The curve is armed here. `GolfLaunchApplyLocked` skips its own rewrite for this flight (`ownLaunch`, log `golf flight started (own launch)`).
- **Unknown:** whether the stroke counts, and the follow camera.

### Run base_1797368493 → build base_1797368735: launch from the address state
- **User:** "Hitting the ball does nothing."
- **Log:** 10 `golf contact` lines (7.9–58.6 m/s, face −39.5° … +21.3°, all toward the target) but **no `glf-state` lines**, so neither 0x803F7E48 nor 0x803F7FB8 ran at address and the requests expired.
- **Golf state machine layout** (static, `build/generated/functions/`):
  - State machine S = `*(0x806F5B00)`. Current state = `*(S + 8)`; transitions write `*(S + 12)` = `*(S + 4)` + off. State objects are 20 bytes at `*(S + 4)` + 4 + 20k.
  - Calc by offset (from the run base_1797303… trace: `+24` had vtable 0x806D4F98 (calc 0x803F8F90) and `+44` vtable 0x806D4F88 (calc 0x803F8E14); the transitions below agree):

    | Offset | Calc | Role |
    |---|---|---|
    | +4 | 0x803F910C | |
    | +24 | 0x803F8F90 | |
    | +44 | 0x803F8E14 | |
    | +64 | 0x803F8C10 | |
    | +84 | 0x803F8AC4 | |
    | **+104** | **0x803F8558** | **address** (`*(S + 8)` = `*(S + 4)` + 104 = 0x80CFC918 in run base_1797364560) |
    | +124 | 0x803F83EC | |
    | +144 | 0x803F8340 | |
    | +164 | 0x803F81B0 | |
    | +184 | 0x803F7FB8 | |
    | +204 | 0x803F7E48 | |
    | +224 | 0x803F7D80 | |

  - **The address state waits for the ball to fly.** At loc 0x803F89BC..0x803F89DC (r29 = ball) it advances its step when ball `+96` != 0 and `+188` == 0. Then (loc 0x803F8A78) it goes to `+124` (0x803F83EC) if `*(cur + 68) == 2`, else to `+164` (0x803F81B0). Both lead to `+184` (0x803F7FB8).
- **Change:** new entry observer **0x803F8558** (re-translated, observer at func_803F8558.cpp line 10) on the same handler. The launch (commit 0x803FA4F0 + launch 0x80410CAC) now runs only from the address state's calc entry. Our launch sets ball `+96`, which is what that state waits for.

### Own club-face launch, no remote, no A (user, 2026-12-15) → build base_1797365917
- **User:** "we do not use the wiimote motion and a button code at all": the shot must come from our own club-face contact (face angle and speed at the ball). They also note the remote motion mappings were inverted (as Swordplay and Bowling were at first). That no longer matters for Golf, since the remote is frozen.
- **New entry observers** (`projects/wsr/recomp.yml`, re-translated; `func_803F7E48.cpp` / `func_803F7FB8.cpp` contain `MkwVRObserveTranslatedFunctionEntry`):
  - **0x803F7E48** and **0x803F7FB8**, the Golf shot-state calcs, call `WsrVRObserveGolfShotState(address, r3 = state object)`.
  - They are the only callers of shot commit `0x803FA4F0` and ball launch `0x80410CAC`.
- **`WsrVRObserveGolfShotState`:**
  - If `golf contact` fired within 250 ms and the ball (`*(0x806F5B80) + 4816`) is at rest (+0x60 == 0x00010000), it sets the commit's power float `*(entry + 136)` = head m/s ÷ 40, clamped to 0.02..1. Here entry = `*(cur + 232 + 4·*(u8)(cur + 80))` and cur = `*(*(0x806F5B08) + 1636)`.
  - It then calls `MKW_GUEST_FUNC(803FA4F0)(r3 = playerMgr)` and `MKW_GUEST_FUNC(80410CAC)(r3 = ballMgr)` in a `GuestInterruptCallbackContext`, from inside the state calc's entry (the game's own calling context).
  - Logs `golf launch: …` and `golf launch done: ball +60=…`.
  - The flight's first frame then gets our speed, direction and curve (`GolfLaunchApplyLocked`, contact window 1.5 s).
- **TEMP `glf-state`:** which calc runs, the state object, vtable, step `+8`, done `+12` and ball +0x60, logged on change (400 lines max).
- **Remote in Golf (`StepOpenXR`, scene 14):** orientation frozen at the first Golf frame (`Remote::golfFrozenR`), gyro 0, acc (0, −1, 0). So the game's swing detection never sees a swing.
  - A is never pressed (`WsrVRGolfAddressPulse` bit 0 removed).
  - The B + recenter pulse when both hands take the club stays (address / "Reset stance").
- **Unknown until the headset run:** whether the shot state machine follows a ball we launched (camera, stroke count, next shot) the way it follows its own launch. `glf-state` shows the step sequence.

### Run base_1797364560 → build base_1797364800: A only on contact
- **Contact works with the fixed target line:** four `golf contact` lines on forward swings through the ball, all with target (0.326, −0.946):

  | Speed (m/s) | Face | Path | Miss (m) |
  |---|---|---|---|
  | 2.0 | 5.2° | −53.5° | 0.117 |
  | 9.9 | −4.8° | 24.1° | 0.040 |
  | 9.6 | 7.5° | −1.6° | 0.050 |
  | 23.6 | 11.3° | −9.3° | 0.074 |

  The game's one launch was still `kept (no club contact)`, i.e. more than 0.7 s after the contact.
- **Ring (first real `glf-ring` dump, 180 frames before launch f 3760):**
  - Nothing but frame counters changes for 3 s: state machine `+8` = 0x80CFC918, player `+392` = −1, `+400` = 0, power 0.002, playerMgr bytes `+1688` = 1 and `+2218` = 1.
  - On the launch frame itself, power (`*(entry + 136)`) becomes 0.344, playerMgr `+1688`/`+2218` clear, and ball +0x60 = 0x01000000.
  - So the game decides and commits within one frame.
  - Counters to ignore: state machine `+16` and `+24`; player `+384` (wraps at 240) and `+388`.
- **The `0x803F7E48` path never fires:** it needs `+392 == +400`, here −1 vs 0. `0x803F7FB8` launches at loc 0x803F80A4 when its step cursor reaches the step (`func_80400B18`: state `+4 == +8`) and `+392 != +400`.
  - The state objects are 20 bytes at 0x80CFC8B4 + 20k: {vtable, `+4` cursor, `+8` step, `+12` done flag}.
  - State vtables are {0, 0, dtor, calc}, at row + 8 of the 0x806D4E90 table: calc 0x803F7E48 → vtable 0x806D4F08, calc 0x803F7FB8 → vtable 0x806D4F18.
- **Why the game fired on backswings:** WSR Golf only shoots a swing made with A held (without A it is a practice swing). Our zone A-hold lasted 300 ms after the head left the zone, and a backswing starts at the ball.
- **Change (build base_1797364800):**
  - The zone no longer presses A. A is held for 400 ms from a `golf contact` only (`gr.contactUntil`), so backswings and waggles cannot shoot.
  - The launch override accepts a contact up to 1.5 s before the game's launch, and logs `golf launch f=… N ms after contact` or `kept (…; last N ms ago)`.
  - `golf contact` now logs the guest frame.
  - The trace logs the current state object `*(state machine + 8)`: its vtable and step `+8`/`+12`.
- **Still open:** whether WSR Golf accepts A pressed mid-downswing (at contact). If not, the next step is to drive the hit state (vtable 0x806D4F18) directly.

### Run base_1797363971 → build base_1797364269: target line was reversed; trace moved to the ball hook
- **User:** the game fired only when swinging backwards; they never hit the ball. Also: with ZR (their in-game recenter binding) pressed, the club is still attached to the motion controls (open: what they expect).
- **Target line was reversed.** `GolfTargetLine` gave (−0.329, 0.944) on the tee. The `glf-hit near` lines show the real swings through the ball (miss 0.005–0.013 m at 6.6–15.2 m/s) all as `forward=0`. The one accepted pass measured face = −177°, i.e. the face pointed at the true target.
  - Cause: avatar +Z points at the ball, so (−fz, fx) was the wrong side. The earlier "verification" derived the facing from yaw −1.90 with the wrong sign.
  - Fix: f = ball − stance (horizontal, fallback avatar +Z), t = **(fz, −fx)** right-handed, mirrored left.
  - Checked on both launches of this run:

    | Golfer → ball | t | Game launch |
    |---|---|---|
    | (−504.64, 1982.06) → (−493.20, 1986.00) | (0.326, −0.946) | (0.329, −0.944) |
    | (−234.80, 1243.06) → (−222.99, 1245.59) | (0.209, −0.978) | (0.209, −0.978) |

- **Trace:**
  - The player's `+384` also counts frames (from f 1372), so the 600-line live log ran out again by f 1964.
  - The ring never dumped, because `GolfShotTraceLocked` ran from `MkwVRFirstPersonCommit`.
  - Now it runs from the ball posture hook with the found ball B (`GolfShotTraceLocked(s_ball)`, after `GolfLaunchApplyLocked`). The live log also ignores `+384`, and the ring line logs ballMgr (expected B = mgr + 4816).
  - Seen at address: state machine 0x80CFC87C words `+8`/`+12` step through 0x80CFC8B4 → 0x80CFC8C8 → 0x80CFC8DC with state vtables 0x806D4F98 then 0x806D4F88 (f 1133, f 1228); current player 0x80D065C8, `+392` = −1, `+400` = 0.

### Trace run base_1797348066 → build base_1797348228: trace fixed, contact cylinder
- **The trace missed both shots.** The state machine's `+16` and the player's `+388` count up every frame, so the change-only log hit its 900-line limit by f ≈ 1920, before any swing.
  - What the trace did show: state machine at 0x80CFC87C, `+0` = 0x806D4FC4, current player 0x80D065C8, `+176` = 15, `+392` = −1 at address, ball +0x60 = 0x00010000.
  - Fix: the change log ignores those two counters (600 lines max). A 180-frame ring of every field is dumped (`glf-ring`) when the ball goes into flight (3 shots max).
- **Contact missed both real hits.** The zone log had the hosel 0.01 m from the ball horizontally, 0.13 m below its origin, at 26.8 m/s, but no `golf contact`, so the game launched its own shot each time (`golf launch kept`). The 3D test (within 0.5 u + 7 cm of ball centre + 0.5 u) was too tight vertically.
  - New test: the head's path this frame crosses a vertical cylinder around the ball. That means within **0.12 m** horizontally (`kGolfHitRadiusM`), at a height between ball origin + 1 u + 0.10 m and ball origin − 0.60 m (into the ground, since there's no floor to feel), moving forward along the target line, at more than 1 m/s.
  - TEMP `glf-hit near:` logs every pass within 0.40 m faster than 3 m/s (80 lines max).

### Swing → launch (user, 2026-12-14) → build base_1797304220
- **Launch writer verified (`build/generated/functions/func_804125AC.cpp`, the `glf_ball1` ball function, r15 = B):**
  - loc **0x80412C24** copies +136/+140/+144 (current velocity) into **+124/+128/+132** (launch velocity) when r19 > 0;
  - loc **0x80412D74** multiplies +136/+144 by the drag constant at r2 − 140 and +140 by r2 − 136 (when `*(B + 188) == 1`).
  - So +0x88..+0x90 is the velocity the flight integrates, and +0x7C..+0x84 is its launch copy, matching the dumps.
- **Contact** (`GolfClubStepLocked`, two hands only):
  - The head point (model (0, shaft top, 0) of the drawn club) moves from last frame's point to this frame's. The contact is that segment passing within 0.5 u + 7 cm of the ball centre (model position + 0.5 u up), with the head moving forward along the target line, at more than 0.5 m/s, at most once every 1.5 s.
  - It records the head speed (m/s), the face angle (model −Z, horizontal) and the path angle, both relative to the target line.
  - Log: `golf contact speed=… path=… face=… miss=…`.
- **Target line:** perpendicular to the avatar's facing, (−fz, fx) for a right-handed golfer and mirrored for left. Verified on shot 1 of run base_1797303578: facing (−0.946, −0.323) launched along (0.329, −0.944).
- **Launch** (`GolfLaunchApplyLocked`, from the ball posture branch):
  - Runs on the first flight frame (+0x60 == 0x01000000 and +0x5C ≤ 2, once per flight), and only with a contact in the last 0.7 s. Otherwise the game's own shot is kept (`golf launch kept`).
  - Speed = head m/s × smash (WD1 1.45, WD3 1.42, IR3 1.38, IR5 1.33, IR7 1.30, IR9 1.25, SW 1.15, PT 1.0) × `kGolfBallScale` (1.6 u/substep for a 50.75 m/s ball), clamped to 2.2. This is a tuning value.
  - Elevation = the game's own (its club loft).
  - Start direction = target + 0.75 face + 0.25 path, clamped to ±26°.
  - Writes +0x7C/+0x88 (xyz) and +0x94.
  - Log: `golf launch from swing`.
- **Curve:** each flight frame until the first bounce (vy jumps up), landing, or 6 s, adds `0.012 × (face − path) × speed` to +0x88/+0x90 along the target's right. Positive means a slice for a right-handed golfer.
- **Still the game's:** the shot trigger (A is held only while the head is in the contact zone, and the virtual remote swing), wind, bounce and scoring.
- **Not done:** one-handed shots (contact requires both hands), the landing prediction at +0xEC.. (it keeps the game's own, which may only affect the camera), and the position after the first flight frame (one frame along the game's direction).

### Contact-gated swing (user switched route, 2026-12-14) → build base_1797288084
- **User:** "just do the contact gated swing to make it more accurate to the original game". The ball-class trace is dropped: the tracer (`GolfBallTraceLocked`, `glf-trace`) is removed, and run base_1797287752's trace was not read.
- **Virtual remote (`GolfClubStepLocked` → `WsrVRGolfRemoteCorrection` → `StepOpenXR`):** while both hands hold the club, the game's remote orientation is the right controller as if rigidly fixed on the drawn club.
  - Seat space: Gv = R(lead grip) · R(lead←club) · R(right←club)ᵀ.
  - The sample's orientation is the right **aim** pose (openxr_input.cpp:1323), so StepOpenXR right-multiplies the raw orientation by C = Aᵀ · Gv · Gᵀ · A (A = right aim, G = right grip; the seat→app rotation cancels).
  - The gyro then comes from the virtual orientation's change (as in scene 4), not from the controller's angular velocity.
  - Stale after 100 ms without a club step.
- **A only at the ball (`WsrVRGolfAddressPulse` bit 0):**
  - Held while the club head is in the contact zone, plus 300 ms. Head = drawn (scaled) club × (0, shaft-top y, 0).
  - Zone: within 20 cm of the ball horizontally, and from 50 cm below to 15 cm above its centre.
  - A swing that misses the ball stays a practice swing; the game's own swing logic decides every real shot.
  - Log: `golf contact zone: head … from ball, … above, speed … m/s -> A held`.
- **Address:** B ("Reset stance") plus one remote recenter for 100 ms when both hands take the club. There is no A at address any more. The player's own A button still works.

### Design: two-handed club (user, 2026-12-14)
- WSR Golf was built for one Wii Remote. VR Golf uses both controllers.
- The club is **locked to the lead hand**: the top hand, which is the left hand for a right-handed player.
- The club has a **socket for the trail hand** (the right hand for a right-handed player) a little below the lead grip.
  - When the trail hand is in the socket, the shaft direction comes from lead hand → trail hand (two-handed aim).
  - Otherwise the club follows the lead hand's pose alone.
- Handedness swaps the lead and trail roles (mirror).
- Swing speed and face angle come from this two-hand club pose (club-head velocity, face normal at impact), not from one remote's MotionPlus.

## Quest standalone port (2026-12-16)
User: "This is great! Let's get it working on quest standalone" (after the Golf map-frame build base_1797477159; run base_1797477261 logged `Window::DrawSelf W_mapWiFrame_00 ... tag before=1` and `Picture::DrawSelf P_mapWiBg_00 ... tag before=1`, so the frame is drawn inside the tagged map scope).
Choices (user, 2026-12-16): Quest 3/3S target (`-mcpu=cortex-a77`, also Quest 2/Pro); game library inside a debug APK (personal sideload, no launcher or on-headset build like the reference); our patched Dawn built from local source; downloads approved (Gradle 8.13, AGP 8.13.2, SDL3 3.4.4 Android AAR).

What already existed (inherited from refs/Wiicompiled_VR, unchanged): `src/runtime/CMakeLists.txt` Android arm64 platform (`MKW_PLATFORM_ANDROID`), `openxr_android.cpp`, `openxr_vulkan_direct.cpp` (direct presentation through Dawn's own VkDevice), `openxr_vulkan.cpp` (AHardwareBuffer bridge fallback), `host_platform.cpp` (`MKW_ANDROID_DATA_DIR` / `MKW_ANDROID_RESOURCES_DIR`), `aurora/android.h` surface lock, `PublicProducts.cmake` (`libmain.so`, PE→ELF blob rewrite, `-Wl,-Bsymbolic`). WSR-specific Windows code (`wsr_vr_culling.cpp` profiler, `windows.h`/`Sleep`) is already under `#if defined(_WIN32)`.

New files:
- `tools/build_dawn_quest.ps1`: the pinned Dawn `13abc3bc…` from `build/dawn-vulkan-work` (already patched by `src/aurora-main/patches/dawn/apply.py`; re-applied idempotently), cross-built with NDK 29.0.14206865 (`android-29`, `c++_shared`, static monolithic, Vulkan only: OpenGL ES/desktop GL/HLSL off) into `tools/dawn-quest`, `aurora-dawn.json` with `AuroraVulkanAbi = 1`, `AuroraFdmAbi = 2` (matches `dawn_fdm_abi.h`). Build dir `build/dawn-quest-work/build`.
- `src/android/` (Gradle 8.13, AGP 8.13.2, Java only, package `org.viisports.quest`): `QuestActivity` (SDLActivity; sets the two env paths, unpacks `runtime_resources` = `src/runtime/assets` wii→`wii_bootstrap`, `dsp_coef.bin`, `initial_pipeline_cache.db`, `cacert.pem`, plus `font_western.bin`/`font_japanese.bin` from `build/out`), `QuestSurface` (1280x720 buffer, Aurora surface mutation bracket), `app/src/main/cpp/CMakeLists.txt` (adds `src/runtime`, SDL3 prefab, `tools/dawn-quest`, reuses `build/win-vulkan/_deps/*-src` sources), `quest_surface_jni.cpp`. `app/libs/SDL3-3.4.4.aar` from `SDL3-devel-3.4.4-android.zip` (SHA-256 `da67b5a4…92bc0`, same pin as the reference).
- `tools/quest_build.ps1` (log `build/logs/quest_build.log`, `QUEST_BUILD_DONE exit=<n>`): emit-build-shards, `gradlew assembleDebug` with Android Studio's JBR 21 (system JDK is 24, too new for Gradle 8.13), `-Install` (`adb install -r -g`), `-PushData` (build/extracted → `/sdcard/Android/data/org.viisports.quest/files/WiiCompiledOpenXRVR/DATA`, PC NAND once, `tools/quest_config.toml` → `Config.toml` with `dvd_root = "DATA"`), `-Launch`, `-PullLogs` (newest `Logs/<run>` + logcat → `build/quest-logs`).

### First Quest build (2026-12-16)
- `tools/build_dawn_quest.ps1`: 1195 Ninja steps, `tools/dawn-quest/lib/libwebgpu_dawn.a` installed; `log build/logs/dawn_quest.log`.
- `tools/quest_build.ps1` (no device): `QUEST_BUILD_DONE exit=0`, Gradle `BUILD SUCCESSFUL in 5m 23s` with zero compile errors. `app-debug.apk` 152,214,330 bytes: `libmain.so` 147,585,688 (stripped; 1,356,633,432 unstripped in `app/build/intermediates/cxx/Debug/<hash>/obj/arm64-v8a`, keep it for symbolizing crash offsets), `libSDL3.so`, `libpng16.so`, `libc++_shared.so`, runtime_resources assets.
- `llvm-readelf -d libmain.so`: NEEDED libandroid, liblog, libvulkan, libdl, libpng16, libm, libz, libSDL3, libc++_shared, libc; `FLAGS SYMBOLIC BIND_NOW`. Exported: `SDL_main`, `Java_org_viisports_quest_QuestSurface_native{Begin,End}SurfaceMutation`, and the patched Dawn's `AuroraDawnVulkan{Version,Configure,GetHandles,Wrap,Release,Lock,Unlock,Drain}` (direct presentation available).
- Not yet run on a headset (no adb device connected at build time).

### First headset attempts (Quest 3, `eureka`, 2026-12-16)
- `adb install` OK. Directory `adb push` fails on this Quest 3 after the first file (`failed to read copy response: EOF`, also with `-z none`; adb 37.0.0); single files are fine. `quest_build.ps1 -PushData` now sends `build/extracted` and the PC NAND as one tar each and unpacks them with toybox `tar` on the headset (DATA 811 MB, NAND 1.4 MB), then `chmod -R a+rwX NAND` and `chmod 666 Config.toml` (adb-created files belong to `shell`). The app is started once first so it creates its own `files/` tree (u0_a64).
- Run base_1797478813 (launched by adb with the headset asleep): Config loaded (`dvd_root=DATA`), DOL/REL sections loaded, 356 static constructors, `OpenXR initialized: runtime 'Oculus', system 'Meta Quest 3'`, `XR_KHR_vulkan_enable2 ... direct presentation`, then the log stopped at `Requested graphics backend: Vulkan` with 0% CPU.
- Diagnosis (lldb-server from the NDK via `run-as`, `/proc/<pid>/maps`, APK-offset → library-offset, `llvm-symbolizer` on the unstripped libmain.so): game thread in `SDL_CreateWindowWithProperties` ← `aurora::window::create_window` (`window.cpp:475`) ← `aurora.cpp:1502`, waiting on an SDL semaphore: SDL's Android window creation waits for the activity to be resumed. `dumpsys power`: `mWakefulness=Asleep`; activity `state=STOPPED`. Not a code fault: the headset must be worn (awake) when the game starts.
- `dumpsys activity` showed the task as `mode=multi-window` (2D panel). Restored the reference manifest's `android.window.PROPERTY_XR_ACTIVITY_START_MODE = XR_ACTIVITY_START_MODE_FULL_SPACE_UNMANAGED` on QuestActivity; rebuilt and reinstalled (152,216,337 bytes).

### Run base_1797479066 (Quest 3, worn): runs; Golf shading issues; slow everywhere
- **User:** "It ran ok but there's some shading issues in golf. Also there's some performance issues everywhere. Disable hand tracking for now."
- Log: Adreno 740, Vulkan multiview on, direct presentation (`eyes drawn into the swapchain on Dawn's queue`), eyes 1680x1760, render_scale 1, display set to 72 Hz (session started at 90), performance level "boost". No foveation (default `off` on Android). Scenes 0→1→2→3→14 (Golf)→2→3→4 (Swordplay)→2.
- **Game thread below 60:** `guest-pace` scn=14 avg 47.7 fps (n=107 s), scn=4 avg 45.0. Golf `[gx] drawdone` every 5 s: ~700 calls, ~400 waited, avg wait ~5 ms ⇒ the game thread spends ~0.37 s/s blocked in GXDrawDone on the GX thread (host FIFO decode + Aurora encode). Frame overlap (`gx_overlap_frames`) stays off: it is unsafe (NOTES, run base_1797268177: guest memory reused under pending GX commands).
- **XR side:** immersive seconds show `render=11–18 ms` average against the 13.9 ms period at 72 Hz, `cycles` 37–57/s, `skipped-slots` 16–36/s. Menus: 60 cycles, 12 skipped (60 Hz game on a 72 Hz display).
- **Changes (build 152,216,249 bytes):** AndroidManifest drops `horizonos/com.oculus.permission.HAND_TRACKING` and `oculus.software.handtracking` (controllers only; Horizon now shows "controller required" if launched with idle controllers: `RequiresControllersLaunchInterceptor`). `tools/quest_config.toml`: `hand_tracking = false`, `foveation = "medium"` (fixed foveated rendering via the patched Dawn's fragment density maps, `AuroraFdmAbi = 2`), `refresh_rate = 72`, `performance_level = "boost"`.
- New `tools/quest_profile.ps1`: NDK simpleperf (`record --app org.viisports.quest -p <game pid> -e cpu-clock -f 2000`), reports per thread and per symbol with the unstripped libmain.so in `build/quest-logs/perf_<stamp>/`. Needs the game running in the scene to measure.
- Golf shading issue: not yet described (awaiting user detail/screenshot).
- **Parked (user, 2026-12-16):** "We'll worry about improving standalone later." Open Quest items, untouched: Golf shading issue (undescribed), game thread ~45–48 fps (GXDrawDone stalls), XR render 11–18 ms at 72 Hz, foveation=medium not yet measured, `tools/quest_profile.ps1` never run on a live game. The installed APK and pushed config are the state above.

## Handoff: Golf → Bowling (2026-12-16)
**Golf is signed off** (user, 2026-12-16: "It's good for now"). Next sport: **Bowling** (scene 9). The plan is in CLAUDE.md under "Next Milestone".

**Bowling starting facts**
- Scene id 9 = `BwlScene/`, sportIndex 5 (scene table 0x80665AF0, see "Milestone 2 (started)" under Phase 3 · Golf). It has been entered in early logged runs and is immersive (`id >= 4`).
- Existing Bowling code (Phase-2 era, never playtested as a 1:1 sport):
  - `MkwVRFirstPersonGetAnchor()` (wsr_vr_policy.cpp): scene 9 → `unitsPerMeter = 10.0`, `forward 1.50 m`, `up 0.10 m`, anchored to the game camera (the generic fallback style that made Golf shaky). The 10 u/m came from refs/ogws `RPBowGlobalLaneManager.cpp` (Wii Sports): **not verified for WSR**. Measure it (lane, ball or Mii size) before relying on it; Golf's 10 u/m was measured (run base_1797403584).
  - `resort_wiimote_kbm.cpp` `StepOpenXR`: scene 9 shares the Swordplay button map (Right Grip/Trigger → B, Right B → recenter) and adds forward arm speed (`-vRel.z`) into the remote accelerometer.
  - `forceFlatSplit` keeps Bowling stereo despite its pin-cam sub-viewport.
- Structure references (Wii Sports, read-only, structure only): refs/ogws/include/Pack/RPSports/RPBowScene/ (`RPBowScene.h`, `bowling.h`).
- Reusable Golf pieces (all gated on `sceneId == 14`; widen deliberately):
  - headset camera (`VrHeadsetCamera(fallback = scene == 14)`) and the identity-rotation layout-camera exemption;
  - Mii sphere hands (`mii_hand`, aurora `lib/gfx/cockpit.hpp`);
  - layout pane hiding/tagging (`WsrGolfLytPaneDraw_801976b0`, Window/Picture DrawSelf wrappers 0x8019BA40 / 0x80199940) and the wrist panel (`aurora_set_stereo_watch_quad`, `gfx::render_watch`);
  - PIP-inset viewport exclusion in `WsrVRObserveViewport`;
  - own contact detection and launch write (`GolfLaunchApplyLocked`) as the model for "our motion, the game's physics".
- **Gating:** Swordplay (scene 4) and Golf (scene 14) hooks must stay untouched when Bowling code is added.

**Runtime config** (build/out/UserData/Config.toml): `frame_interpolation_fps = 0` (club flicker), `gx_thread = true`, `gx_overlap_frames = false`.

**Golf open items (deferred)**
1. Putter visibility: last reported invisible in run base_1797389986; the draw-priority test (+0xD0 0x08 → 0x21, build base_1797390888) was not commented on in later runs. Confirm in the first Bowling-era Golf check.
2. TEMP diagnostics cleanup, all scene-14-gated or capped: `glf-shot`, `glf-practice`, `glf-pin`, `glf-putt`, `glf-fly`, `glf-state`, `glf-census`, `golf lyt: …` logs (wsr_vr_policy.cpp), Aurora `Wrist panel section N` log.
3. Quest standalone: parked (see "Quest standalone port", last entry).
4. Swordplay carry-overs from "Handoff: Swordplay → Golf" are still open.

## Phase 3 · Bowling

### Milestone 1: Bowling classes, world scale, stance and throw plan (build 2026-12-16 22:09, smoke run base_1797480579)
Static trace only (no headset run yet). Every address below was read from `build/extracted/sys/main.dol` or the generated `build/generated/functions/func_*.cpp`. MAP.txt has no names in this range. refs/ogws `RPBowScene/bowling.h` is Wii Sports and was used for structure only (no WSR address comes from it).

**Scene construction (id 9)**
- `0x8022E6B0` (construct by id), jump table `0x806B8900[9]` = loc **0x8022E87C** (func_8022E6B0.cpp line 597):
  - `new(408)` via 0x801C1C48 (Golf: 324, Swordplay: 464);
  - shared sport-scene ctor **0x80268D58** (same as Golf);
  - `*(scene + 320) = 0x806B98F0` (inline leaf 0x8023C020), then `*(scene) = 0x806DE964`, `*(scene + 52) = 0x806DE98C`, `*(scene + 320) = 0x806DEA28`.
- **Primary vtable 0x806DE964:** slot 2 = **0x804C4AF0** (Bowling dtor); slots 3–9 are the shared base (0x8022F9xx–0x8022FCxx), as in Golf's 0x806D4CA8.
- **Secondary vtable 0x806DE98C** (`scene + 52`): slot 2 = 0x804C4B74 (thunk → dtor). Slots 3–32 are the shared base, identical to Golf's 0x806D4CD0 except Golf's own slots 28/32. **Slots 33–38 are Bowling's own scene methods:**

  | slot | Bowling | Golf (same slot) | role (from what it calls) |
  |---|---|---|---|
  | 33 | **0x804C4234** | 0x803ECE28 | create: allocates the Bowling managers (below) |
  | 34 | **0x804C3FAC** | 0x803ECE20 | resource load: `Normal.carc`/`100Pin.carc` (0x804C7CC0), model factory 0x804C8A14, light/lmap 0x804C504C / 0x804C50C0 |
  | 35 | 0x804C3E78 | 0x803ECDE8 | not traced |
  | 36 | 0x804C3C3C | 0x803ECDE0 | not traced (uses r13−12864) |
  | 37 | 0x804C3A20 | 0x803ECDB0 | debug text `Level:%d Frame:%d` (0x80681A78) |
  | 38 | 0x804C39B4 | 0x803ECDB8 | not traced |
- Third vtable 0x806DEA28 (`scene + 320`): slot 10 = 0x804C5760.
- Unlike Golf (thin scene slots that dispatch elsewhere), Bowling's scene builds its game objects directly in slots 33/34.

**Code and data ranges**
- Code: about **0x804C3000–0x804FB000**. Every function that references Bowling rodata lies in 0x804C3A20–0x804F89E4 (scratchpad `strref.py`: lis/addi pairs into 0x80681A00–0x80683800).
- Rodata: 0x80681ADE (`bwg_field_front.kcl`) to ~0x80683800 (asset names, layouts `65700_bwl_*`, state names).
- .data vtables: 0x806DE700–0x806DF800.
- SDA globals used by Bowling code (r13 = 0x806F87C0):

  | r13 offset | address | used by |
  |---|---|---|
  | −10192 | **0x806F5FF0** | 28 fns incl. the scene create/load (create writes `*(g+36)`, reads `+24`, `+28`): Bowling game-state singleton (role inferred) |
  | −10200 | 0x806F5FE8 | scene slots 33–37, light setup 0x804C5124 / 0x804C504C |
  | −13032 / −13028 | 0x806F54D8 / 0x806F54DC | 43 fns (model factory and lane objects) |
  | −12864 | 0x806F5580 | 38 fns (slot 36, 0x804E78xx) |
  | −13112 | 0x806F5488 | model factory 0x804C8A14 (`+20` written) |

**Objects allocated by scene create 0x804C4234** (scene field ← `new(size)`, vtable written, ctor called):

| scene field | size | vtable | ctor / next call | notes |
|---|---|---|---|---|
| +324 | 268 | – | 0x804ED9A0 | |
| **+328** | **620** | 0x806DE938 | **0x804CA3DC** (args: `scene+392`, `*(0x806F5FF0)+24`) | lane/game manager; owns the objects in the next table |
| +336 | 32 | 0x806DE918 | 0x804DE90C (writes base vtable 0x806DF3C0) | field later overwritten |
| +340 | 131072 | **0x806DF638** (base 0x806DF3C0 via 0x804C493C, then 0x804C48BC) | 0x804F225C(obj, `*(+328)+168`) | big class, methods 0x804EF630–0x804F5A80 |
| +332 | 36 | 0x806DE908 | 0x804D49A0 | |
| +344 / +348 | 1 / 65536 | 0x806DE8F8 | 0x804E9AF4 | |
| +368 | 32 | – | inline 0x804E80C4 | |
| +352 | 1340 | 0x806DE8E8 | 0x804EAC64 | |
| +356..+364 | 192 / 196 | 0x806DF4A0 / 0x806DF6C0 | | |
| +372 | 3472 | 0x806DE948 / 0x806DF470 | 0x804C4850 | |
| +376 | 12 | – | 0x802B3B98 | |

**Lane/game manager 0x804CA3DC** (`scene+328`):

| field | size | vtable | notes |
|---|---|---|---|
| +12 | **17104** | **0x806DF368** (methods 0x804D9650 dtor, 0x804D951C, 0x804D7090, 0x804D775C, 0x804D7D20, 0x804D7C40) | **player avatar (inferred):** the skeleton bone-name table (`skl_root`, `chest`, `clavicle/arm1/arm2/wrist _l/_r`, `head`, `leg/ankle`) sits at 0x806DF31C right before this vtable; walk/wait animation states `WALK_LEG`, `WALK_ARM_BACK`, `WALK_ARM_FRONT`, `WAIT_LEG`, `WAIT_ARM`, `WAIT_NO_SYNC` at 0x806827B0 |
| – | 140 | 0x806DF2E8 (0x804D6F90, 0x804D6EB4, 0x804D68F8) | |
| – | 180 | 0x806DF2A8 (0x804D5EAC, 0x804D5CF0, 0x804D4B44, 0x804D4A3C) | uses the hand node name **`item_R`** (0x80682758): the Mii's right-hand item node (where the ball is held; inferred) |
| – | 164 | 0x806DF0A8 (0x804D01B0, 0x804D0104, 0x804CF748) | |
| – | 76 | 0x806DF1D0 (0x804D1FFC, 0x804D1F38, 0x804D1CCC) | |
| +496 | 256 | – | |
| +520 / +524 | 304 / 304 | – | |

**Model factory 0x804C8A14** (called by load slot 34):
- Ball model names at **0x80681FF0** (table read by the factory): `bwg_ball_{blue,red,green,yellow}`, each with `_mirror` (lane reflection) and `_pro` variants, from `G3D/WS2_bwl_ball.brres` / `WS2_bwl_ball_pro.brres`.
- Lane objects share base vtable **0x806DEFF8** (dtor 0x804CA334, 0x804C85A0, 0x804C84EC, 0x804C8098, 0x804C7E80, 0x804C8034, 0x804C8030). Derived classes built here: 0x806DF170 (136 B), 0x806DF1F8 (940 B; `bwg_field_fan`), 0x806DF128 (9616 B), 0x806DF0E0 (988 B), 0x806DF080 (180 B), 0x806DF198 (220 B), 0x806DF250 (184 B).
- The ball physics body is **not yet identified**: no ball radius or speed constant appears inline (they are data-driven: `ThrowData.exbin` is 1010 float pairs, `BowExcelGlobal.exbin` unnamed floats). The runtime scan below is meant to find it.

**Other state tables (names only):**
- Camera states (0x8068254F, used by 0x804CD4D8): `IDLE`, `OPENING_1..4`, `100PIN_OPENING_1..4`, `THROWSTART`, `RESULT`, `RESULT_1/2`, `100PIN_RESULT*`, `100PIN_REPLAY1..6`, `100PIN_REPLAY_CONST_1/2`.
- NPC bowlers (0x806826E0, used by 0x804D3D20): `IDLE`, `WAIT_PREPARE_LINE`, `PREPARE`, `BACK`, debug `NPC[%d(%s)] %s phy:%d`.
- Neighbour-lane X positions: base vtable 0x806DF3C0 data (−16.1, 17.6, −33.75, 33.6, −49.85, 51.15) and rodata 0x80682760 (−16.0, 17.23, −33.6, 33.79, −49.89, 51.29).

**World scale: 10 u/m holds for WSR Bowling** (measured from the disc assets, vertex bounds of `Common/BwlScene/common.carc` and `Stage/BwlScene/Normal.carc`):

| model | game units | real (regulation) | u/m |
|---|---|---|---|
| ball `bwg_ball_*` diameter | 2.18 | 8.595 in = 0.218 m | 10.0 |
| pin `bwg_pin_*` height | 3.82 | 15 in = 0.381 m | 10.0 |
| pin max width | 1.22 | 4.766 in = 0.121 m | 10.1 |
| `lane_alpha` width (lane + gutters) | 14.97 | 60 in = 1.524 m | 9.8 |
| `bwg_field_pin` deck strip front edge | z = −182.27 (lane_alpha starts at z = 0) | foul line → head pin 60 ft = 18.29 m | 10.0 if the foul line is z = 0 |
| neighbour lane pitch | 16.1–17.6 | ~1.6–1.7 m | ~10 |

- The old comment in `MkwVRFirstPersonGetAnchor()` (10 u/m "from ogws RPBowGlobalLaneManager.cpp") is now replaced with these measurements; the value is unchanged.
- To confirm at runtime: the census below logs the ball's world scale (expect 1.0) and every pin's world position (head pin expected ~182.9 u down-lane from the foul line).

**TEMP diagnostics added (wsr_vr_policy.cpp `BowlingPostureCensus`, scene 9 only, logging only, nothing written):**
- Called from the posture observer 0x8018F6C0 in a new `sceneId == 9` branch placed after the Golf branch; scene 4 and 14 paths are unchanged.
- `bwl-census new|track|pin`: each new ResMdl once; each distinct pin ScnMdl once (24 max); Mii-sized models and the ball every 2 s (world matrix +0x3C, row-norm scale, world height = bbox × scale). 400 lines max.
- `bwl-ball move`: every posture while the ball moves (> 0.05 u), with the per-frame delta and the spin angle of model +Z between postures. 360 lines max.
- `bwl-scan`: on the first 3 moving postures, a MEM1/MEM2 search for the ball's LOCAL translation as three big-endian floats (outside the ScnMdl). The hits, with ±0x30 bytes of context, should show the ball physics body (position, then velocity).

**First-person stance plan (step 3)**
- New scene-9 branch in `MkwVRFirstPersonGetAnchor()`, modelled on Golf's scene-14 stance:
  - eye on the bowler avatar (feet = its ScnMdl WORLD translation from the census, 12 u = 1.2 m eye height, or the avatar scale × 10 u/m);
  - yaw down the lane (−Z, corrected by the game's aim);
  - locked while the ball rolls, re-locked only when the bowler is moved on the approach (left stick aim/step).
- `HeadRigLocked()` / `VrHeadsetCamera(fallback)` widened to scene 9 on purpose (Golf's identity-rotation layout exemption stays).
- Hide the bowler's own body (ScnObj flags +0xCC bits 0x60, as Golf) and show the Mii sphere hands (`mii_hand`).
- Pin-cam inset: widen Golf's PIP viewport exclusion in `WsrVRObserveViewport` to scene 9 (keep `forceFlatSplit` behaviour).
- Room-scale: `seat_from_head` moves the player freely; no thumbstick walking (the approach is short).

**1:1 throw plan (step 4), "our motion, the game's physics" as in Golf**
1. **Find the ball body** from `bwl-scan` (position, velocity, then angular velocity or spin), and the function that writes the launch values at release. That is Bowling's equivalent of Golf's 0x803F7E48 / 0x803F7FB8, and it gets the entry observer.
2. **Hold:** Right Grip near the ball binds the game ball's model matrix to the tracked hand (visual only, like Swordplay's sword `SetMtx` write). Grip stays mapped to the game's B, so the game's own throw state machine (B held → swing → release) keeps running.
3. **Release:** on grip release, take the OpenXR hand linear velocity (smoothed over ~4 frames) and its twist (angular velocity about the velocity axis), plus the release point's lateral offset.
4. **Write at the launch:** speed (m/s × 10 u/m, per frame as the census measures), direction, lateral position and spin into the game's ball body at its own launch point. The game keeps the lane physics, hook, pins and scoring.
5. **Calibrate** against the census: the game's own release speeds (u/frame) and spin for a soft, a hard and a twisted throw.
- **Gating:** every new hook checks `sceneId == 9`. Swordplay (4) and Golf (14) code paths stay untouched.

**Headset run wanted (this build):** Bowling, standard 10-pin game, 4–5 throws (slow straight, fast straight, a twisted hook throw, one after moving the bowler with the left stick). Expected: the old scene-9 camera (1.5 m ahead of the game camera, may sway). The log gives `bwl-census`, `bwl-ball move` and `bwl-scan`.

### Run base_1797482211 (first Bowling headset run) → this build: world-fixed approach stance, census fixes
- **User:** "I threw a few balls … The pins were not visible when I was preparing to and throwing the ball. We also need to get rid of the teleport when it teleports to the remaining pins."
- **Runtime facts from the census:**
  - The player's ball is ScnMdl `bwg_ball_blue` 0x810754C0 (this run). At address it is held at about (±2, 3.1–6.2, 17.7–21.2). It is released around z = 0…9 and rolls at y = 1.08 (= ball radius, so the lane surface is y = 0), with x within ±7, to the pit at z ≈ −197.9 (y −0.89).
  - Neighbour-lane NPC balls: x ≈ +32, −18.7, −33…−35, −48…−53 (the lane-X tables in milestone 1).
  - Roll speed, from 2-second samples: z −21 → −147 (about 6 m/s at 10 u/m).
  - Bowler avatar models: `WS2_avaA6`, `WS2_avaC2`, `WS2_avaC3` and `WS2_ava_hand1`. All were logged only at creation (world 0), because the Mii bbox test reads 0 for them.
  - Pins: 10-pin `bwg_pin_{866,286,438,74,166}_10` and 100-pin `bwg_pin_{438,286}_100` ScnMdls (0x810C9E20…0x810D62A0). Their first postures carried flags 0x40000000 → 0xC0000000 (`NOT_GATHER_DRAW_XLU | MTX_LOCAL_IDENTITY`, nw4r `g3d_scnobj.h`) with a zero world. They were logged only once each, so their later state is unknown.
  - **No `bwl-ball move` / `bwl-scan` lines.** Bug: one shared "last position" for every ball, and several ScnMdls share a ball name (the player's ball and an NPC's `bwg_ball_red` alternate), so the same ball was never seen twice in a row. Now there is a history per ScnMdl, and only the player's lane (|x| < 12) is logged and scanned.
  - No `part-culler bypass` line in scene 9: Bowling does not use the RP part culler 0x802A7E10.
  - xr-diag: many seconds at a predicted rate of 45 Hz (reprojection) in Bowling.
- **Teleport fix: scene-9 first-person stance** (`MkwVRFirstPersonGetAnchor`, new `sceneId == 9` branch after Golf's; `BowlRig g_bowl`, reset on scene change):
  - The eye is world-fixed at the bowler's spot, life-size (`units_per_meter = 10`), facing down the lane (yaw 0 = −Z), at the player's real eye height above the bowler's feet. The eye height uses Golf's STAGE rule: first reading in 1.20–2.05 m, else 1.65 m, then only re-latch differences.
  - `anchor_from_scene = vVr × vGameInv`, so game camera cuts (pin cam, result, replay) no longer move the view.
  - Lock: the bowler has been still (< 0.1 u) for 0.4 s. A re-lock also needs the bowler to have moved > 0.3 u, stand at z ≥ 14 (address area, not the foul line), and the player's ball not rolling (it moved down-lane of z = +10 within the last 0.5 s). Logs `[wsr-vr] bowl stance lock …` and `bowl player eye height …`.
  - Until the bowler is seen, the old scene-9 fallback (1.5 m ahead of the game camera) still applies.
- **Bowler and ball tracking:** `BowlObservePosture` (posture observer 0x8018F6C0, scene 9).
  - Bowler = `WS2_ava*` root with |x| < 10 and −20 < z < 80 (logs `bowl avatar …` when it changes). Ball = `bwg_ball_*` (not `_mirror`) with |x| < 12.
  - While the stance is shown, the bowler's root and its `WS2_ava_hand*` within 10 u are hidden with ScnObj +0xCC bits 5|6 (as Golf).
  - Scene 4 and 14 paths are unchanged.
- **Pins not visible: not found yet.** New TEMP lines:
  - `bwl-pin` every 3 s per pin ScnMdl: flags, LOCAL +0x0C and WORLD +0x3C translations;
  - `bwl-obj` every 3 s for `bwg_field_pin` (the all-lanes pin-deck stand-in) and every `WS2_ava*` root;
  - 120 lines max for both.
  - These show whether the game hides the pins (draw/gather bits) or never places them while the bowler addresses the ball.

### Run base_1797482978 → this build: Mii-height eye, headset-aimed cull frustum in Bowling, ball body found
- **User (two headset screenshots, before the first throw):** "It puts me too tall, the sides are still all black, the pins are still invisible."
  - Screenshot 2, the stance view straight down the lane: every other lane shows its pins (the `bwg_field_pin` stand-in), but the player's lane end is an empty dark opening.
  - Screenshot 1, the old fallback view: the hall above-left is black.
- **Stance:** locked at the bowler `WS2_avaA6` (0x810697C0) at (0, 0, 20). Player eye 1.605 m (STAGE). Eye = 16.05 u above the feet at 10 u/m.
  - Two other `WS2_avaC2` (0x81065900, 0x8109A560) stood on the lane axis at (−3, ±0.5, 55). The bowler filter is now z < 40.
- **Ball physics body (bwl-scan, ball ScnMdl 0x810754C0):** in this run its **position is at 0x8138BC50 and its velocity at +0x0C, in u per frame**.
  - Scan 3: posture delta (0.102, −0.461, 0.469) and the floats at +0x0C were (0.102, −0.461, 0.469).
  - It sits in MEM1 heap, so the address changes per run. Next: find the owner (struct start and class) from the census and the Bowling objects.
- **Other scan hits:**
  - 0x807E6E0C–0x807E6E30: three copies of the position, then (0, 0, 20.0), (2.5, 0, 20): game-side state.
  - 0x972443E4…0x97244440: (2.5, 0, 20), the ball position, then (2.5, 8.754, 42.882) and (2.5, −15.0, −150.0), which look like a camera eye and target.
- **Pins: the 15 pin ScnMdls** (5 LODs, by vertex count: 866, 438, 286, 166, 74; `_10` ten-pin, `_100` hundred-pin) read LOCAL = WORLD = 0 at every 3 s sample.
  - Exception: two had LOCAL z = −186.84.
  - Flags flip between 0xC0000000 and 0x40000000 (MTX_LOCAL_IDENTITY on/off, NOT_GATHER_DRAW_XLU). No draw-disable bits.
  - So the drawn pins do not get their matrices through these ScnMdls' LOCAL/WORLD. Still open.
- **Changes in this build:**
  - **Eye height:** the Golf/Swordplay rule ("the Mii is the real height of the player"). The Mii eye 12 u above the feet is the player's real eye: `upm = 12 / playerEyeM` (7.5 u/m at 1.60 m) and eye = feet + 12 u. The lane, ball and pins are ~1.34× life-size, to match the Miis.
  - **Hall sides:** `WsrVRHeadCullView` (RP cull frustum builder 0x802A979C and copy 0x802A9B38) now also runs in scene 9. When the frustum is the main camera's, it is aimed along the tracked head with a 70° half-FOV. `HeadRigLocked` gains a scene-9 entry (`g_bowl` upm, yaw 0, eye). Logs `cull-frustum head override` / `cull-view` if Bowling builds RP cull frustums.
  - **TEMP `bwl-shapevis`** (wsr_vr_culling.cpp, `WsrRpModelSetShapeVisible_802511dc`, scene 9, logging only): every (caller, model, shape, visible) at power-of-two counts, 300 lines.
  - **TEMP `bwl-pin`** now also prints the VIEW matrix translation (+0x6C), header words +0x04/+0x08 and the ScnObj callback +0xD4 (200 lines).
  - Scene 4 keeps its own cull view and shape fix; scene 14 is unchanged.

### Run base_1797483505 → this build: pins are drawn from several cameras; hall/pin shape-flag and viewport probes
- No comment yet from the user on height, sides or pins in this run ("Run done, read log").
- **Stance:** 19 re-locks, mostly the bowler stepping between x = 0 and 0.5 around each throw. Others were left-stick steps to x = −2.9…−4.1 and +1.9. The re-lock distance is now 0.6 u.
- **Bowling uses neither RP visibility hook widened last build:**
  - no `cull-frustum head override` / `cull-view` lines, so the RP cull frustum 0x802A979C is not built in scene 9 (or never matched the main view);
  - no `bwl-shapevis` lines, so the RP shape setter 0x802511DC is never called in scene 9.
  - So the black hall sides are not those cullers. The scene-9 cull-view widening stays (it is harmless when unused).
- **Pins (`bwl-pin`):** the 5 LOD ScnMdls are re-posed once per pin each frame. LOCAL/WORLD alternate between pin positions, e.g. (0, 0, −186.84) and (−2.29, 0, −190.58); the 438/74 LODs sit at world 0 when unused.
  - Their VIEW translations show draws from **several cameras**:
    - the main game camera (view z ≈ −229 for the head pin, camera at (2.5, 8.75, 42.9));
    - a close pin camera (view z −16 … −20);
    - one at view z ≈ −199;
    - a high camera (view y +117).
  - The main-view draws exist, so the missing pins are not the game skipping them in its own camera. Still open: an inset or offscreen pass dropped from the eyes, or a draw-time hide.
- **New TEMP probes:**
  - `bwl-shpflag`: per hall/pin model (`bwg_field*`, `lane_alpha*`, `bwg_pin_*`), the shapes with ResShpData FLAG_INVISIBLE (+0x34 bit 1), logged when the set changes, 150 lines.
  - `bwl viewport`: each distinct viewport once, with the perspective flag (Golf's viewport log widened to scene 9).
- `bwl-ball move` hit its 360-line cap during the approach walk (in-hand moves of about 0.1–0.4 u per frame). To be limited to after release once the throw work starts.

### Run base_1797525280 → this build: draw-time probe for the hall
- **User:** "Height is good." (The Mii-height eye, upm = 12 / eye, is confirmed for Bowling.)
  - "Sides still black. … behind the player is also all black. You can get it to render by throwing the ball backwards, which partially unrenders the bowling lanes and renders behind the player."
  - So what is drawn follows the game camera: the camera turns to follow the ball.
- **`bwl-shpflag`:** no hidden shapes on any hall/pin model at calc time.
  - `bwg_field` has 26 shapes, `bwg_field_front` 18, `bwg_field_pin` 1, `lane_alpha*` 1 each, pins 10 (100 for `_100`).
  - The hall has only 2 nodes (`bwg_field_all_loc`, `bwg_field_fan`), so node visibility cannot cut it by section.
- **`bwl viewport`:**
  - (0,0 608x456) ortho;
  - (0,0 128x128) and (0,0 256x256) perspective at frame 1041 (render-to-texture bakes);
  - (0,456 608x72) letterbox band;
  - (0,0 398x398) ortho.
  - No inset pin-cam viewport inside the frame.
- **New TEMP probes (logging only):**
  - **`bwl-draw` / `bwl-draw-sum`** (wsr_vr_culling.cpp `BowlDrawProbe`, called from the ScnMdlSimple/ScnMdl G3dProc wrappers 0x8018FCD0 / 0x801930C0 before the draw):
    - covers scene 9 models `bwg_*`, `lane_alpha*`, `pin_*`;
    - per (model, OPA/XLU): the draw bytecode at ScnMdl +0x110/+0x114 against the ResMdl's own DrawOpa/DrawXlu (a pointer outside the ResMdl = a game-built shape list), the shape-draw ops it holds against the ResMdl's, and the shapes hidden by node, shape flag or copied vis;
    - logged on change (200 lines);
    - every 2 s, draws per hall model with the game camera position (120 lines).
  - **`bwl-gather culled`** (`WsrScnObjGatherAdd_8018e6d0`): scene-9 models the ScnRoot gather returns OUTSIDE for, 60 lines.

### Run base_1797525830 → this build: the hall is two models the game swaps; first-person keeps both
- **`bwl-draw-sum`:** Bowling swaps whole hall models by where its camera faces.
  - **Game camera down the lane** ((2.5, 8.8, 42.9) and the ball-follow cameras): it draws `bwg_field_front`, `bwg_field_pin`, `lane_alpha`, `lane_alpha_etc` (3 of 4) and `bwg_throwline`/arrows, at ~120 per 2 s. `bwg_field` is drawn 0 times.
  - **Game camera facing back** ((5.5, 4.2, 1.0), (−5.7, 4.4, 18.4): ball select/return): `bwg_field` only; the front set is drawn 0 times.
  - This is the user's "throw backwards renders behind the player and partially unrenders the lanes".
- **`bwl-draw`:** every hall draw uses its ResMdl's own bytecode with all shapes and nothing hidden (bwg_field 20 OPA + 6 XLU, bwg_field_front 13 + 5). So nothing is culled inside a model.
  - Only `pin_conveyer` polygon1 is hidden, by copied vis.
- **No `bwl-gather culled` lines.**
- **Mechanism (verified):** the RP model hide bit, u16 at RP model +8, bit 0.
  - It is set by 0x8024DF98 (`|1` hide / `&0xFFFE` show; inlined at func_804D4ADC, which toggles the models at +180 and +184 of its owner) and also called from 0x804D7D20, both in the Bowling code range.
  - It is applied every pass by 0x8024E174 as ScnObj DISABLE_GATHER (existing wrapper `WsrRpModelApplyHideFlag_8024e174`).
- **Hall shapes from the disc** (`Stage/BwlScene/Normal.carc` G3D/bwg_field.brres; shape → vertex array → bounds):
  - `bwg_field` (26 shapes): the back half, z 27..160 (chair_table, counter `back3`, back roof `back1/back2`, `back_froor`, carpet, `back_light`, ball racks `put_ball`/`ball_mdl0_5`, all lanes' ball conveyers, fan). Plus the shared lane area: polygon4 ball_return_cap, 21 ball_return_cap_mirror, 57/58 floor, 59 gater, 129 foul line, 231 roof_front_mirror, 232 z_clear (alpha_z box ±550/±199/±564).
  - `bwg_field_front` (18 shapes): the same lane area (its own polygon4/21/80/81/119/229/397/398), the player's conveyer only (polygon0–3, x 5..13), and the pin end: front screen and frame, pin spots, inside back wall z −223..−183, front roof z −182..27, front lights.
- **Fix (`WsrRpModelApplyHideFlag_8024e174`, scene 9):**
  - While `WsrVRBowlFirstPersonActive()` (new, wsr_vr_policy.cpp: scene 9 and the stance rig posed in immersive first-person, set in `BowlObservePosture`), the game's hide bit on `bwg_field`, `bwg_field_front`, `bwg_field_pin`, `lane_alpha`, `lane_alpha_etc` is cleared before the pass applies it. The halves stay shown whatever the game camera faces.
  - Each change of the game's wish is logged as `bwl-hall <name> wants HIDDEN|shown` (40 lines).
- **Duplicates (`BowlHallDrawPre`, both G3dProc wrappers, first-person only):** shapes the two models share are skipped through ResShp FLAG_INVISIBLE for that draw and restored after (EnvDrawRestore).
  - `bwg_field` skips polygon4/21/57/58/59/129/231/232.
  - `bwg_field_front` skips polygon0–3.
  - Logged as `bwl-hall draw … duplicate shapes skipped` (4 lines).
- **`bwl-draw-sum`** now also counts pin-model draws (`pins=`) and leaves out throwlines and balls.

### Run base_1797526532 (hall show-all) → reverted; this build logs how the halves swap
- **User:** "It's all black. You can still see the other lanes pins, the miis, and all of their mirrored."
- **Log:**
  - From the ball-select camera onward, **no hall model was drawn at all** (`bwg_field`, `bwg_field_front`, `bwg_field_pin`, `lane_alpha*` = 0 draws per 2 s). Pins, Miis, arrows and conveyers still drew.
  - `bwl-hall` showed the RP hide bit change only during the intro: front set HIDDEN, then `bwg_field` HIDDEN→shown, `lane_alpha` HIDDEN (cleared by the force), then all shown. After that the bit never changed again, though the game normally swaps halves at every camera change.
  - So the RP hide bit is not the swap mechanism. Forcing it during the intro left the game's hall state broken (cause not known).
- **This build:**
  - The force is off: `WsrRpModelApplyHideFlag_8024e174` only logs `bwl-hall … wants … (first-person=) caller=`.
  - `BowlHallDrawPre` is disabled (`kBowlHallBothShown = false`).
  - New TEMP **`bwl-hallobj`**: for `bwg_field*` / `lane_alpha*`, every ScnObj/ScnLeaf SetScnObjOption (0x8018C260 / 0x8018C860: option, value) and ScnGroup Insert (0x8018D450: group, index) / Remove(obj) (0x8018D6A0). Logged with caller, flags and game camera at power-of-two counts, 200 lines.

### Run base_1797526866 → this build: the halves are swapped by the RP per-frame draw list
- **`bwl-hallobj`:** every frame, `group-insert` from 0x80256830 puts the hall models into ScnGroup 0x80CFAAE0.
  - Looking down the lane: `bwg_field_front`, `bwg_field_pin`, `lane_alpha`, three `lane_alpha_etc`. Facing back: `bwg_field`.
  - `bwl-draw-sum` matches exactly: only inserted models draw.
  - SetScnObjOption from 0x8024E198 (inside 0x8024E174) is always option 1 (DISABLE_GATHER) value 0, while the model's +8 bit 0 reads 1. So bit 0 = 1 is the normal drawn state, and the `bwl-hall … wants HIDDEN` text is inverted. The run base_1797526532 force (clearing bit 0) therefore disabled gathering of every hall model: the all-black hall.
- **RP per-frame draw list (verified in the generated code):**
  - **Entry function 0x8024E374** (also inlined, e.g. func_801E52BC, and in Bowling code such as 0x804D7DC4): if the byte at r13−13124 is non-zero, append r3 (RP model) to the list. Head is at r13−13156 and tail at r13−13152; the next pointer is at model +36. Then set model +8 bit 1.
  - **Drain 0x80252924** (one caller, func_80254650, by bl): sets the tail's +36 to 0, then for each model calls 0x802567C4(scene[model +1 byte], model). That links it into the scene's list (+160/+164) and calls ScnGroup::Insert (0x8018D450, from 0x80256830). It then clears head and tail.
- **Fix:**
  - **New wrapper `WsrRpDrawListDrain_80252924`** (wsr_vr_culling.cpp) calls `BowlHallQueueFill` before the drain. In scene 9 it walks the queued list and records the hall RP models (by ScnMdl name through RP model +68 → info → ScnMdl).
  - While `WsrVRBowlFirstPersonActive()`, with VR culling off and the entry byte set, it appends exactly as 0x8024E374 does whatever the game left out this frame:
    - `bwg_field`, `bwg_field_front`, `bwg_field_pin`: always once seen.
    - `lane_alpha` / `lane_alpha_etc`: only if the game queued them in the last 30 s, because the player's lane `lane_alpha_etc` is never queued; `lane_alpha` replaces it.
  - Logs `bwl-hall queue + <name>` (20 lines) and a total every 10 s.
  - `BowlHallDrawPre` is on again (`kBowlHallBothShown = true`) to skip the shared shapes.
  - TEMP `bwl-group insert FAILED`: a scene-9 ScnGroup::Insert that returns false (the group full), 30 lines.

### Run base_1797528700 (last Bowling run) → Bowling shelved (user, 2026-12-17)
- **User:** "Bowling still is off. We'll shelf it for the time being and move on to table tennis".
- **Log:** no `bwl-hall queue +` line: the draw-list fill never appended a model. Every `bwl-hall … wants` line reads `first-person=0`, so `WsrVRBowlFirstPersonActive()` was false when the fill ran (or the entry byte r13−13124 was zero). `bwl-hall draw … 4 duplicate shapes skipped` did fire. Not investigated further.
- **State left in place (all gated on scene 9; Swordplay and Golf unaffected):**
  - Mii-height first-person stance (`upm = 12 / playerEyeM`, user-confirmed height), world-fixed approach anchor, bowler body hidden.
  - `WsrRpDrawListDrain_80252924` + `BowlHallQueueFill`, `BowlHallDrawPre` (`kBowlHallBothShown = true`), `WsrVRHeadCullView` for scene 9.
  - All TEMP `bwl-*` logging.
- **Open when Bowling resumes:** black hall sides and back (the fill never engaged: check the first-person flag timing against the drain), the player's-lane pins invisible in VR although drawn in the main view, the game-camera cut to the remaining pins, then the 1:1 throw (ball body owner not found).

## Phase 3 · Table Tennis

### Milestone 1: scene class, world scale, census build (2026-12-17)
Static trace from `main.dol` and `build/generated/functions/`. MAP.txt has no names in this range. No headset run yet.

**Scene construction (id 11, `PngScene/`, sportIndex 7)**
- Jump table `0x806B8900[11]` = loc **0x8022E8F4** (func_8022E6B0.cpp line 717): `new(428)` via 0x801C1C48, then ctor **0x80456E40**.
- **0x80456E40:** calls base ctor **0x80328FEC**, then writes `*(scene) = 0x806D9FE0`, `*(scene + 52) = 0x806DA008`, and stores the scene in the SDA at **r13−10632 = 0x806F5E38**.
- **0x80328FEC** is an intermediate sport-scene base shared with Swordplay only (its only other caller is the Swordplay ctor 0x80604574). It calls the common sport-scene ctor 0x80268D58 and writes the base vtable 0x806CCD88 (`0x806D0000 − 12920`).
- **Primary vtable 0x806D9FE0:** slot 2 = **0x80456E88** (dtor); slots 3–9 are the shared base (0x8022F9xx–0x8022FCxx).
- **Secondary vtable 0x806DA008:** slots 3–31 are the shared base (0x801CF9xx, 0x8026xxxx) except slot 15 = 0x80328DA0 and slots 25 / 29 = 0x8045612C / 0x80456134. Slots 32–38 belong to the Swordplay/Table Tennis base (0x80328F7C, 0x80328EA4, 0x80328E90, 0x80328DE8, 0x80328CB8, 0x80328C98, 0x80328E34). **Slots 39–49 are Table Tennis's own (slot 44 is the base 0x80328DE4):** 0x80456DC8 (resource load: `Return.carc`, light/lmap/env names), **0x80456808** (create, below), 0x80456534, 0x804564A4, 0x804563D8, 0x80328DE4 (base), 0x80456384, 0x804562F8, 0x8045624C, 0x8045619C, 0x80456E34.

**Code and data ranges**
- Code: about **0x80455E58–0x8048C000** (every function that references Table Tennis rodata; scratchpad `strref.py` over 0x8067F800–0x80680500).
- Rodata: 0x8067F890 (env/light names) to ~0x80680450. Asset names: `G3D/WS2_png_table.brres`, `WS2_png_field`, `WS2_png_racket`, `WS2_png_slipper`, `WS2_png_ava` (animations `wait`, `fore`, `back`, `fore_SP*`, `back_SP*`, `front`, `walk`, `servewait_F/B`, `toss_F/B`, `tosswait_F/B`, `serve_F/B`, `waitLose` at 0x8067FB68), `WS2_png_ball` (0x8067FE23), `Data/courseTable.dat`, `Data/serveCourseTable.dat`, `cpu/Sp2PngCpuData.exbin`.

**Objects allocated by scene create 0x80456808** (`new(size)` → ctor):

| size | ctor | notes |
|---|---|---|
| 56 | 0x804759B8 | |
| 60 | 0x804580CC | |
| 84 | 0x80457110 | |
| 344 | 0x804619AC | |
| 232 | 0x80483F40 | |
| 204 | 0x804770E0 | |
| 192 | 0x8048486C | |
| 12 / 24 | 0x802B3328 / 0x80328B88 | shared |
| 68 | 0x804719A0 | |
| 92 | 0x80482C90 | |
| 128 | 0x8045AE94 | |
| 32 | 0x80479D88 | |
| 40 | 0x8046F6E0 | ball-side code range (shadow / course tables 0x8046E5F0–0x80470C70) |
| **60** | **0x80461308** | **player manager** (vtable 0x806DA438): `new(244)` → 0x80460A44, then 2–4 players `new(760)` → **0x8045D970**, stored at manager +24 / +28 / +32 / +36 / +40 depending on the mode |
| 8 / 8 | 0x80470CA4 / 0x804755FC | |
| 96 | 0x80488910 | uses `WS2_png_can*` (Return Challenge cans) |

- **Player (760 B):** ctor **0x8045D970**, vtable **0x806DA3D0** (`0x806E0000 − 23600`). Its models are built by **0x8045D49C** (called from 0x80461290): `WS2_png_ava` animations, `WS2_png_racket`, `WS2_png_slipper` (the bat the Mii holds in some modes), the racket node **`hand_position`**, and grass-step effects.
- The ball class is not identified yet: the runtime scan below is meant to find its physics body.

**World scale: 12 u/m on the table, from the disc assets** (`Stage/PngScene/Common.carc`, vertex-array bounds, scratchpad `mdlshapes3.py`):

| model / part | game units | regulation | u/m |
|---|---|---|---|
| `WS2_png_table` top (`table1__m_table`) width | 18.312 | 1.525 m | **12.01** |
| table top length | 32.802 | 2.74 m | **11.97** |
| net height (`m_net_side`, top at y 1.873) | 1.87 | 15.25 cm | 12.3 |
| table top above the grass (`pngtable__mt_kusaA` y −5.95; legs reach y −6.06) | 5.95 | 0.76 m | **7.8** |
| ball `WS2_png_ball` diameter | 0.80 | 40 mm | 20 (enlarged) |
| racket face width (`WS2_png_racket`, x ±1.645 in the face plane) | 3.29 | ~15 cm | ~22 (enlarged) |

- The table is regulation size in plan at 12 u/m but only about two thirds of the regulation height (Mii proportions). No single uniform scale makes both the footprint and the height real.
  - 12 u/m: real footprint, table top at 0.50 m.
  - ~7.8 u/m: real table height (0.76 m), table 2.35 × 4.2 m.
  - The Mii-height rule used in Bowling (`upm = Mii eye / player eye`) is set once the census gives the Table Tennis Mii's world height.
- Racket model: face in the model's y/z plane (thickness 0.40 u along x), handle toward +z (z −1.21 … +4.12), grip node `hand_position` at (−0.02, 0.74, −1.03).

**TEMP diagnostics (this build; `wsr_vr_policy.cpp` `PingPongPostureCensus`, called from the posture observer 0x8018F6C0 in a new `sceneId == 11` branch; logging only, nothing written):**
- `png-census new`: each new (ResMdl name, ScnMdl) once, 300 lines: bbox height, world scale, flags, position, rows, game camera position (from the captured scene view).
- `png-census track`: Mii-sized models (bbox 1.55–1.75), `WS2_png_racket*`, `WS2_png_ball*`, `WS2_png_table` every 2 s, 400 lines.
- `png-ball`: every posture while a ball moves (> 0.02 u), with the per-posture delta, 900 lines; ` HIT?` marks a z-velocity sign flip.
- `png-racket`: each racket posture within 6 u of a ball that moved in the last 0.3 s: position and rows, 400 lines.
- `png-scan`: on the first 3 moving ball postures (per process), every 4-aligned copy of the ball's LOCAL translation in MEM1/MEM2 with 16 words of context, to find the ball physics body and its velocity (same method as `bwl-scan`).
- Tables reset on every createScene (`g_png_census_reset`).

**Plan (after the census run)**
1. **Headset stance:** first-person at the player's Mii (found from the census: the Mii nearest the near end of the table, P1 racket), anchor fixed to the player's end of the table rather than the game camera, so camera cuts do not move the player. Scale from the Mii-height rule, with the user deciding between real table height and real footprint.
2. **1:1 bat:** the racket model's world matrix set from the tracked hand pose every frame (as the Swordplay sword, 0x80643F08 path), gripped at `hand_position`; the Mii's own racket hidden.
3. **Hits:** our own contact test between the tracked bat face and the ball (as Golf's club face), then the ball's outgoing velocity and spin written into the game's ball body (found by `png-scan`), so the game keeps bounces, the net, scoring and the CPU opponent.

### Run base_1797530824 (first Table Tennis headset run) → this build: intro on the flat screen, stance at the player's Mii, Mii hidden, bat 1:1
- **User:** "when it starts the view is all black. Then, in the match we are way back and high up ... Ideally, we will be at the position of the mii, with automovement disabled and the paddle tracked 1:1". Screenshots: the "Player 1 vs Cole" intro card on black in the headset; the over-the-shoulder game camera; a replay with ghosted overlays.
- **Census findings:**
  - Before play every model is posed at the origin and the only camera is a layout camera at (0, 0, 100), identity rotation (Golf has the same kind). The `VS` intro is drawn through it.
  - Rackets: `WS2_png_racket` ×2, flags 0x40000000. The player's at z −16…−38 (the game camera behind it at z −57…−85, y 7.5–26); the CPU's at z +18…+31. Racket y −2.7…+3 around the table top (y = 0). Table `WS2_png_table` at the origin, identity.
  - Miis: `WS2_avaA6` + `WS2_ava_hand3L/R` per player (ResMdl bbox height 0, so the census's Mii test missed them; now tracked by name).
  - **No ball model reached the posture observer 0x8018F6C0:** no `WS2_png_ball` in the census, no `png-ball`/`png-scan` lines.
- **Intro fix** (`WsrVRObserveProjection`): in scene 11 the layout camera (identity rotation at (0, 0, 100)) no longer counts as a main perspective pass. A frame with nothing else goes to the flat virtual screen (as menus do) once `perspective_hold_frames` runs out. The Golf pass log (`glf-pass`) now also runs in scene 11 every 60 frames, to confirm which cameras draw the intro.
- **Stance (`MkwVRFirstPersonGetAnchor`, new scene-11 branch; `PngRig g_png`, reset on createScene):**
  - **Player's end:** the z side the game camera stands behind (|x| < 30, |z| > 40, y > 0) for 1 s. Logged `png player end z-/z+`. Yaw π at the −Z end (faces +Z), 0 at the +Z end.
  - **Player's Mii:** a `WS2_ava*` root at that end, 14.4–60 u from the net, |x| < 25 (logged `png avatar`).
  - **Lock:** once per scene, at its first spot settled 0.4 s (< 0.1 u); logged `png stance lock`. The Mii keeps running to the ball, but the view never follows it.
  - **Scale:** the Mii-height rule as Bowling: eye = feet + 12 u, `upm = 12 / player eye` (7.5 u/m at 1.60 m; table top 0.79 m, table 2.44 × 4.37 m). Eye height taken from the STAGE floor as Golf/Bowling (`png player eye height`).
  - The anchor composes with the game's view (`vVr × vGameInv`), so camera cuts and replays don't move the player.
  - `HeadRigLocked` and `WsrVRHeadCullView` accept scene 11 (head-aimed RP cull view).
- **`PngObservePosture`** (posture observer, after the census), while immersive first-person with the stance posed:
  - **Hides the player's Mii:** root, and hands within 8 u of it, via ScnObj +0xCC bits 5|6 (as Bowling, Golf, Swordplay). They are unhidden otherwise. The opponent is untouched.
  - **Bat 1:1:** the player's `WS2_png_racket` (at the player's end) is drawn at the right controller every frame (`GolfHandWorld`: aim rotation, grip position, stance eye/yaw/upm).
    - Model → hand: X → X, Y → −Y, Z → −Z (det +1). Blade along aim −Z, face normal along controller X, grip at model z −0.25.
    - Scaled so the blade is `kPngPaddleFaceM` = 0.17 m wide (the model blade is 3.29 u).
    - LOCAL = parent⁻¹ × WORLD when CalcPosture's parent matrix (r5) is set (general affine inverse `InvertAffineMtx34`), and WORLD is written too. Logged `png paddle 1:1` ×6 with the parent.
  - **Bat model frame** (disc vertex profile, scratchpad `vtxdump.py`): handle along +Z from the butt at −1.21 to ~+0.7 (±0.35 wide); round blade z 0.6…4.11 (centre ~2.4, ±1.65 wide); thickness ±0.16 along X.
  - Hits are still the game's own: the controller's swing still reaches the game as the remote's motion, and the game still auto-moves its (now hidden) Mii to the ball. Our own contact test needs the ball first.
- **TEMP `png-balldraw`** (`wsr_vr_culling.cpp` `PngDrawProbe`, in both G3dProc wrappers 0x8018FCD0 / 0x801930C0): every model with "ball" in its name at DRAW_OPA/XLU, first draw then every 30th, with WORLD/VIEW translations, 200 lines. This shows whether the ball is a G3D model that skips CalcPosture.

### Run base_1797531832 (second Table Tennis run) → this build: VS card flat, wipes skipped, near clamp, stick walking
- **User:** the VS screen is still black; "red and black floating things sometimes, particularly during replays"; "Replays also should not show the player Mii"; "part of the table is cut off"; "The thumbstick should move the player but not into the table, just in a normal boundary behind the table."
- **Engaged as designed:** `png player end z-` (game cam (-13.0, 7.5, -64.1)), `png avatar mdl=0x80DCA260 WS2_avaA6`, `png stance lock pos=(-5.49,-6.00,-23.93) yaw=3.14`, eye height 1.608 m, `png paddle 1:1 ... parent=none scale=0.386`. The player's Mii (`0x80DCA260`) keeps flags `0x40000060` (DISABLE_DRAW) for the whole match in `png-census track`, so the Mii seen near the table at "Game" is the opponent (`0x80DC85A0`, which walks to (14.89, -6, -6.40) at match end).
- **VS card (glf-pass f=1740):** the flyover before it uses slot `0x807C5228` on an ~85 u orbit at y 60.3. The card's full-size (608x456) passes are drawn with no active G3D camera (cam=0) or with Mii portrait cameras at (-7.68, 4.01, -/+6.24) in slots `0x807C5228` / `0x807C5258` (82x42 / 608x72 / 608x456 viewports). They counted as the main 3D view. **Fix** (`WsrVRObserveProjection`, scene 11): a full-size pass with no camera, or with a camera inside |x| < 12, |z| < 12, y < 10 (the table footprint; every match, replay and flyover camera seen is outside it), is not a main perspective, so the card goes to the flat virtual screen.
- **Red/black shapes:** `wipe_replay` (bbox 4.58 u) and `wipe_slide` are posed with the 2D layout camera (identity at (0, 0, 100)), i.e. screen-space wipes drawn in the 3D pass. In the headset they land around the table's centre. **Fix** (`PngSkipWipeDraw`, `wsr_vr_culling.cpp`, both G3dProc wrappers `0x8018FCD0` / `0x801930C0`): skip their task 6/7 draws while `WsrVRPngFirstPersonActive()` (new `g_pngFirstPerson`, set from the player's Mii in `PngObservePosture`). Not yet confirmed that these are the shapes: TEMP `png-overlay` logs wipe / VS / WS2_ava* draws (VIEW translation, flags, SKIPPED/drawn), 150 lines.
- **Cut-off table:** the near-plane clamp (`ClampVrNearPlane`, `gx_transform.cpp`, before only scene 4) now also covers scene 11, at 0.5 u (~7 cm at ~7.5 u/m). The game camera's own near plane cut the table's near end a few units in front of the player.
- **Stick walking** (`MkwVRFirstPersonGetAnchor` scene-11 branch, `PngRig::walk`): head-relative left stick, 2 m/s, dead zone 0.15. The stance point is clamped to a box behind the player's end: depth `16.40 + 0.35 m .. 16.40 + 4 m` from the table centre, `|x| <= 9.156 + 2.5 m` (`kPngTableHalfWidth` = half of the 18.312 u table top). The bat follows (it is posed from `lastEyePos`). Room-scale head movement is not limited. Log `png walk` x6. The left-stick → D-pad bridge (`resort_wiimote_kbm.cpp`) is off in scene 11 while first person is active.
- **Still open:** the ball is not drawn through either G3dProc wrapper (`png-balldraw`: 0 lines), so it is not a ScnMdl/ScnMdlSimple. Next, trace the ball class (ctor `0x8046F6E0` area) for its position fields and draw path. The game still moves its hidden Mii and decides the hits.

### Run base_1797532933 (third Table Tennis run) → this build: silhouette pass left out of the eyes, faster walking, 6DoF paddle hits
User: "The black and red things are still there. Make thumbstick movement faster only in table tennis. Make hit detection based on the 6dof paddle".
- **Run facts:** the VS card went to the flat screen (`presentation=virtual-screen` at f=1516..1567). Stick walking engaged (`png walk stance=(-5.34,-24.00) box x=+-27.9 depth=19.0..46.4`). `png-overlay`: no `wipe_*` draw at all while in first person (only `wipe_slide` and `VS` once at f≈1516, before the stance), so the wipe skip never fired and the wipes were not the shapes.
- **Red/black shapes, found:** the user's screenshots (run base_1797531832) show flat black/red Mii-and-racket silhouettes about 20 % × 18 % of the view, i.e. the size of the **120x80 perspective pass** that `glf-pass` logs every match frame (slot `0x807C5228`, the main camera). The eyes replayed that off-screen pass into the view. **Fix** (`WsrVRObserveViewport`, `wsr_vr_policy.cpp`): in scene 11 every perspective viewport no larger than half the frame each way is an excluded subview (including ones at (0,0), unlike Swordplay/Golf); scene 11 subviews are published to the eyes when immersive (`published_subviews`). The flat frame keeps the pass. Logged as `png PIP inset (...) -> excluded from eyes`; the viewports themselves as `png viewport (...)` (TEMP watch, now also scene 11).
- **Stick speed:** `kPngWalkSpeedMps = 4.0` (was 2 m/s), Table Tennis only.
- **Ball and hit code (main.dol, capstone disassembly; scratchpad `dis.py`):**
  - **Ball** (not a ScnMdl): position `+0x08` (vec3), velocity `+0x14`, spin `+0x44`, previous position `+0x1A0`, state `+0x194` (4 = hit), last hitter `+0x198` (player), side `+0x178`, bounce counters `+0x180/+0x184/+0x18C`, flags `+0x250`.
  - `0x8046A2CC(ball, vel*, spin*, side)` sets velocity, spin and side and clears the bounce counters. `0x8046A094(ball, player, vel*, spin*, r7, f1)` is the hit: state 4, hitter, then `0x8046A2CC`, and tells the referee (`*(r13−0x2988)+0x17C`, `0x80481E9C`, event 5/6). `0x8046A39C` is the ball bouncing off a Mii's face (`WS2_png_boundFace`), called from `0x8047EFA4`.
  - **Player hit `0x8045E718`**(player, ball, vel*, spin*, r7, f1): serve path `0x80469FFC` when player+0x18 == 0, else `0x8046A094`. Its only caller is the **racket-ball test `0x80468730`** (racket controller r3, its player at +8): gets the ball (`0x8045EEB8`), needs a hittable ball not last hit by this player, brings the ball's previous (+0x1A0) and current (+0x08) positions into the player's frame (`0x8045EAA8`: x and z negated when player+0x28 != 0), then the swept test **`0x80466420`** (8 steps) against the racket pose, then `0x80467350` (the return shot) / `0x8046B550` (passive bounce) and `0x8045E718`.
  - **Racket controller** (ctor `0x80468FE0`, vtable `0x806DA568`, +8 player; the player update `0x8045DCB4` also calls the update and the test): current pose position `+0xFC`, frame axes X `+0x108`, Y `+0x114`, Z `+0x120` (orthonormal, rebuilt in `0x80465564`); previous `+0x138` / `+0x144`, `+0x150`, `+0x15C`; snapshot `+0xC8..+0xF4`. `0x80466420` returns 0 unless `+0x1A4` != 0 and the swing flag `+0x190` != 0 (from `0x80468730`; the player update passes a stack flag that allows the passive bounce). **`0x80467E6C`** copies current → previous and computes the new pose from the remote's motion (`0x80467018`: base `+0x10`/`+0x1C` plus a local offset; `0x80465564`: table push-out).
- **6DoF hits (this build):** `REGISTER_NATIVE_FUNCTION_AS(0x80467E6C)` wrapper (`wsr_vr_culling.cpp`) calls the game, then `WsrVRPngRacketPoseUpdated(ctl)`:
  - the player's controller is the one whose pose is on the player's end (z · side > 5); logged `png racket ctl=`.
  - Calibration: the posture observer reads the game's own `WS2_png_racket` matrix (LOCAL, skipped when it is still what we wrote) and the controller pose of the same frame; 20 consistent frames give `model = controller × calRel` (`png racket cal sample/locked`). If none lock within 8 s of first person: `calRel` = identity (`png racket cal FALLBACK`).
  - Then every frame in first person: controller rotation = paddle rotation × calRel rotationᵀ; position puts the game's hit face (game size) on the drawn blade centre (model z 2.4); written in the player's frame to +0xFC/+0x108/+0x114/+0x120 (and the previous pose on the first frame or after a gap, so there is no sweep from the game's racket). Logged `png racket 1:1` (game vs paddle position, swing / active flags).
  - The game still needs its swing flag (a real swing through the remote bridge) and still picks the return shot. The game's hit face is the enlarged model size (blade 3.29 u ≈ 0.44 m at this scale), larger than the drawn 0.17 m blade.
  - `0x8045E718` wrapper logs `png hit player= (player 1, paddle | other) ball= pos=` (60 lines).

### Run base_1797535000 (fourth Table Tennis run) → this build: bake passes left out of the eyes, our own paddle contact test
User: "Red and black still present. The hitbox is too small and not quite right for the paddle." (and asked whether spin still works as with a Wii Remote).
- **Calibration result:** `png racket cal locked: model = controller x [0 -1 0 0 | 1 0 0 0 | 0 0 1 -2.40]`: the racket controller's position is the **blade centre** (model z 2.4), its Y axis is the model's X (the **face normal**), its X is model −Y, its Z the handle axis. `png racket ctl=0x80D71CB8 player=0x80D6DF10 mirror=0` (the −Z end needs no mirroring).
- **Hits:** 3 `png hit ... (player 1, paddle)`; contact only counted inside the game's own (run-time-built) hit shape and swing window (`swing=0` on most frames).
- **Viewports seen in scene 11** (`png viewport`): perspective (0,0 128x128) and (0,0 256x256), orthographic (0,0 512x512) at the EFB origin (offscreen bakes, e.g. shadows), perspective (488,376 120x80) (bottom-right inset, already excluded), the 608x72 band below the frame, and the VS card's split (0,0 304x456) / (304,0 304x456) / 82x42 portraits.
- **Silhouettes fix:** scene 11 now also excludes every pass at (0,0) that is not the full 608x456 frame, perspective or orthographic, by its unclamped viewport (`pngBake`). All scene-11 rects are **viewport-only**: the policy sends them with a negative width and aurora (`common.cpp`, `excludedViewportOnly`) then skips draws by viewport/scissor (and scissored clears) but not 2D draws that merely lie on screen inside the rect, so HUD elements in that corner stay.
- **Our contact test:** `REGISTER_NATIVE_FUNCTION_AS(0x80466420)` (`WsrPngRacketBallTest_80466420`, `wsr_vr_culling.cpp`) → `WsrVRPngRacketBallTest`. For the player's controller while the paddle is written into it: the ball's previous → current position (r4/r5, player frame) against the drawn blade (disc at the controller position, normal = controller frame × calRel column 0), both moving, 16 steps; contact when the ball crosses the face plane or closes to within ball radius + 2 cm, within blade radius (0.085 m) + ball radius (0.40 u) + 3 cm of the centre. Outputs as the game's: r6 contact point (ball moved there, on the incoming side), r7 normal (`+0x1CC` during the game's swing, else the face normal), r8 racket position, r9 the 3 axes. Returns **1** when the game's swing flag `+0x190` is set (the game's shot from the swing, `0x80467350`: speed, spin and placement from the remote motion) or **2** with a still paddle (bounce off the face normal, `0x8046B550`, the 0x80468730 branch at 0x80468970). The player update's call (first stack word nonzero, read at caller r1+8) gets 0 for this controller, so a contact is taken once. Logged `png paddle contact` / `png paddle near miss` (60 lines).
- **Spin:** the bridge (`resort_wiimote_kbm.cpp`) feeds the right controller's OpenXR angular velocity to KPAD as MotionPlus gyro, so the game's swing reading (and its spin choice) works as with a Wii Remote + MotionPlus; only where and when contact happens is ours.

### Run base_1797536017 (fifth Table Tennis run) → this build: larger, steadier paddle contact
User: "Make it a little stabler and with a larger hitbox. WSR table tennis isnt normally that difficult to hit the ball". That run logged only 2 `png paddle contact` lines (r 0.91 and 1.25 of hitR 1.25: one swing shot, one block) and 3 player hits.
- `WsrVRPngRacketBallTest`: contact radius = blade radius (0.085 m) + ball radius (0.40 u) + **13 cm** (was 3 cm): about 2.0 u at 7.5 u/m; face slab = ball radius + **7 cm** (was 2 cm).
- No longer gated on the racket-active flag `ctl+0x1A4` (the game's own test returns 0 without it); the caller 0x80468730 already checks the ball is in play and not last hit by this player.
- New logs: `png paddle miss` (closest in-plane approach within 3x the slab, when under 2x the contact radius; 80 lines) and `png paddle test -> game's own (paddle not written ...)` (20 lines) for frames where our test hands back to the game's.

### Run base_1797536308 (sixth Table Tennis run) → this build: paddle contacts play the game's hit swing
User: "Like it barely hits it. Make hits feel more like vanilla WSR". That run: 4 `png paddle contact`, all with `swing=0` → every one a block bounce (2); 67 `png paddle miss` lines (closest approaches 1.3–4 u off the blade centre).
- **How vanilla decides (main.dol):** the player update 0x8045DCB4 asks the swing detector (player+0xEC, 0x80469284; type from its vfunc +0x28) and calls the swing start `0x80465DD8(ctl, type, 0)`. That stores the type at `+0x168`, sets `+0x1A4 = 1` and asks `0x80466C20` whether the timing reaches the ball: **nonzero** → hit swing (0x80465FBC: `+0x1B0 = +0x190 = 1`, `+0x1F0 = +0x1EC`, swing amounts `+0x188` / `+0x184` = sum of the last 30 entries (+0 / +4) of the remote-motion history ring at `+0x220..+0x6C4` (12-byte entries, write pointer `+0x6D0`, filled at 0x804680E8), copied to `+0x20C` / `+0x210`, `+0x214 = +0xAC`); **zero** → whiff (`+0x190 = 2`, amounts zeroed, `sda2 0xF40` = 0.0f verified). `0x80465DB4` / 0x804683A4 clear `+0x190`. The shot `0x80467350` reads `+0x20C/+0x210/+0x214/+0x208/+0x218/+0x21C/+0x1B8/+0x1AC/+0x168/+0xC0/+0xF8/+0xB0` (+0x208/+0x218 written by the hit test at 0x80468904/0x80468928 just before it; +0x21C/+0x1B8 inside it).
- **Change (`WsrVRPngRacketBallTest`):** a contact with the paddle moving at ≥ `kPngSwingSpeedMps` (0.6 m/s), or with the game's hit swing already set, returns 1 after writing the hit-swing state exactly as 0x80465FBC does (when `+0x190` isn't already 1), so `0x80467350` plays the game's full shot, its strength and spin from the controller's MotionPlus history. A contact with a still paddle stays the block bounce (2). Logged `png paddle swing` (speed, the game's swing state, type, amounts).

### Run base_1797536760 (seventh Table Tennis run) → this build: the game's own swing start at each paddle contact
User: "Its still hard to hit it straight and way to easy to hit it underpowered. Can we use the old hit code with the new system?" That run: 9 contacts, 6 judged "paddle still" (block bounce), 2 forced hit states (amounts e.g. (-32.98,-0.02,0.46): history sums, likely the sideways/weak shots), 2 with the game's hit swing already set.
- **Change:** the still-paddle block is gone; every paddle contact is a hit. `WsrVRPngRacketBallTest` returns **3** when the game's hit swing (`+0x190 == 1`) isn't set; the 0x80466420 wrapper (`wsr_vr_culling.cpp`) then runs the game's swing start **`0x80465DD8(ctl, type, 0)`** (as the player update does at 0x8045DF00 when the remote swings; translated function, link register saved and restored around the call), with type = `+0x168` (forehand/backhand from the game's swing detector, 1 or 2; 1 if unset). The game sets the hit-swing state, target and amounts itself; the wrapper copies the racket normal it computed (`+0x1CC`, from 0x804661A8) to the test's normal output and returns 1, so 0x80467350 plays the shot.
- **Fallback:** `WsrVRPngAfterSwingStart` writes the hit-swing state as 0x80465FBC only when the game's prediction 0x80466C20 judged a whiff (`+0x190` ≠ 1). Logged `png paddle swing start type= state a -> b (game's hit swing | whiff → hit state written) amounts=` (60 lines).

### Run base_1797537734 (eighth Table Tennis run) → this build: old hit code back, bigger paddle, height on Right B
User: "We need to be able to update height on the fly. Sometimes recentering throws things off. This new hit code is awful. Make the paddle bigger and go back to old code". That run: 21 contacts, 12 through the game's swing start (all judged hits by 0x80466C20, `state 0 -> 1`).
- **Hit code:** back to the run-base_1797536760 behaviour: a contact with the paddle moving ≥ 0.6 m/s (`kPngSwingSpeedMps`) or the game's hit swing already set → result 1 with the hit-swing state written as 0x80465FBC writes it (now the helper `PngWriteHitSwing`); a still paddle → 2 (block). The swing-start call (0x80465DD8 from the 0x80466420 wrapper, `WsrVRPngAfterSwingStart`) is removed.
- **Paddle:** `kPngPaddleFaceM` 0.17 → **0.24 m** (drawn blade and contact disc; contact radius = 0.12 m + ball radius + 0.13 m).
- **Height:** the rig eye is now `Mii eye + (head above floor − heightRefM)`: built each frame from `head_floor_height` (via `originM − heightRefM` on the rig, the seat head height added by the renderer), so a recenter or seat re-latch no longer moves the world (the old `originRefM`/`eyeDropM` drop only reset on jumps > 0.8 m). `heightRefM` = the first reading, and again on each **Right B** (`resort_wiimote_kbm.cpp` recenter branch → `WsrVRPngResetHeight`, scene 11), which also re-measures the scale (`playerEyeM`) from the current head if 1.20–2.05 m. A floor-reading jump > 0.5 m in one frame shifts the reference. Logged `png height first reading / reset (Right B)` and `png height: floor reading jumped`.

### Run base_1797538260 (ninth Table Tennis run) → this build: shot guidance onto the far half
User: "Add some guidance to keep the ball from going out of bounds as easily. Also, some hits go backwards." That run: 21 paddle contacts (2 blocks), height first reading 1.612 m.
- **Ball step `0x8046BB54`** (main.dol; callers 0x8046A220, 0x8046FD14), per step h = ball `+0x21C` × `+0x220`: velocity `+0x14` and spin `+0x44` × 0.9986^h (sda2 `0x1088` = 0x806FF7A8), vy += −0.00221181·h (sda2 `0x108C`), v += (spin × v)·1e-4·h (sda2 `0x1090`, `0x8003F820` = PSVECCrossProduct per MAP.txt), then the position moves (0x8033EB60). The previous position/velocity is saved to `+0x1A0..+0x1B4` first.
- **The hit's velocity is world space:** 0x80468730 converts the shot's velocity (and spin) from the player frame with `0x8045EAA8` before calling `0x8045E718(player, ball, vel r5, spin r6, r7, f1)`; the block path copies the ball's own velocity after the bounce 0x8046B550.
- **Change (`PngGuideShot`, from the 0x8045E718 wrapper via `WsrVRPngPlayerHit(player, ball, vel, spin)`):** only for the player's paddle in first person and only on returns (player `+0x18` != 0; 0 is the serve path 0x80469FFC):
  1. **Never backwards:** the far-half share of the horizontal speed is at least 0.55 (side speed limited to 0.6 of that).
  2. **Landing guided in:** the flight is simulated with the game's model (h 0.5); the landing point (ball bottom at the table top) is moved inside the far half, 1.6 u from the side and end lines and 3.5 u past the net, by changing vx/vz over the flight time; a ball that drops into the net or onto our side gets more lift, until it crosses 0.35 u above the net top. Up to 16 iterations; velocity at r5 rewritten before the game applies it.
  - Logged `png guide pos= v=a->b spin= land (x,z)[ NET] -> (x,z) [TURNED (was backwards)] iters= step=` (80 lines; step = the ball's h, to check the time units).

### Run base_1797538882 (tenth Table Tennis run) → this build: serves guided, stronger table guidance, larger contact
User: "Sometimes hits dont register. Serves can only be hit with one side of the paddle otherwise it goes backwards with minimal velocity. Also, its still way too easy to hit it off the table. Add more table guidence." That run: 11 serve contacts (ball y 6–9) were never guided (the guidance skipped serves), 6 still-paddle blocks came back with the ball still moving toward the player (`TURNED`), and `png paddle miss` shows balls passing 2.2–3.2 u off the blade centre.
- **Block bounce `0x8046B550`(ball, contact r4, normal r5, r6, f1, f2 restitution, f3 friction):** returns at once when −(n·v_rel) ≤ 0, so a normal facing the wrong way leaves the ball unchanged. The hit test writes that normal at `ctl+0x1C0` (r7 of 0x80466420 from 0x80468730). The ball step calls it for the table at 0x8046BD94 with restitution **0.82** (sda2 `0x1094`) and friction **0.2** (sda2 `0x1098`).
- **Ball hit `0x8046A094`:** state `+0x194 = 4`, hitter `+0x198`, `+0x224 = f1`, the referee's vfunc +0x58 rescales `+0x21C` (rally speed), then `0x8046A2CC` copies the velocity and spin as given (no further change to the velocity).
- **Changes:**
  - `PngGuideShot(ball, vel, spin, serve)` also runs for serves (player `+0x18 == 0`). The flight model bounces a serve once on our half (vy' = −0.82 vy, horizontal speed reduced by up to 0.2 × 1.82 × |vy|; spin coupling left out). The first bounce is steered onto our half, then the landing onto the far half. A serve with speed < 0.12 or moving backwards is given a plain (0, 0.02, 0.25) serve first.
  - Margins: 2.6 u from the side lines, 3.2 u from the end, 4.0 u past the net (were 1.6 / 1.6 / 3.5). Every landing is also pulled 30 % toward the middle of the far half. The forward share is at least 0.70 (was 0.55).
  - `WsrVRPngRacketBallTest`: contact radius + 18 cm (was 13), slab ball radius + 10 cm (was 7); a serve contact is always a swing (1), never a block.
  - TEMP `png guide check bounce n at (x,y,z) predicted (x,z) ON/OFF TABLE` (`PngGuideCheckTick`, once per frame from `WsrVRPngRacketPoseUpdated` for the player's controller; 120 lines) compares the model with the real bounces.

### Run base_1797539886 (eleventh Table Tennis run) → this build: the game's re-shot disabled after guidance, CPU returns aimed at the paddle
User: "It still goes sideways when you hit it sometimes and you end up needing a very large playspace for roomscale."
- **Bounce check results:** blocks (not the swing-shot path) bounced exactly where predicted (e.g. predicted (−4.85, 7.38), real (−4.85, 7.38)), so the flight model is right. Guided swing shots and serves bounced where the game's **original** velocity was going (f=4506: original landing x 24.6, guided to 4.7, real x 34.1 off the table; f=8394: −23.3 → −4.75, real −29.4).
- **Why (main.dol, 0x80468730):** the shot path stores the ball at `ctl+0x208` and `ctl+0x204 = 30` (0x80468900–0x80468910). After the hit (0x80468A84–0x80468B28), while `+0x204 > 0` (counted down each call) and the ball is still on the hitter's half (player-frame z ≤ 0), it re-runs the shot `0x80467350(ctl, ball, …, r7 0)`, converts it with 0x8045EAA8 and re-sets the ball with `0x8046A198` (velocity and a ball step), then 0x8045E6D8. That replaced our velocity on every frame until the net.
- **Changes (`WsrVRPngPlayerHit`):**
  - After a guided shot, the hitter's controller (`player+0x88`, as 0x8045E718 reads it; checked `ctl+8 == player`) gets `+0x204 = 0`, so the game no longer re-aims it.
  - **CPU returns guided** (other player, not a serve): the bounce lands in the middle third of our half (depth `zMid −2.5 … +2.0` u), on the straight line in plan from the hit point to the player's paddle (`ctl+0xFC`, mirrored by player +0x28), so the ball comes to the paddle's side position and less room-scale movement is needed. Logged `png guide CPU`.
  - Log caps: `png guide` 160, `png guide check` 240.

### No replays in VR Table Tennis and Swordplay; `Opinionated Changes.md`
User (2026-12-17): "let's remove replays, they're really buggy in every sport in vr", and a list of the changes that stray from vanilla in `Opinionated Changes.md` (repo root; future settings-menu toggles).
- **How found:** every sport builds the common "Replay" banner layout (ctor `0x80369104`, strings `replay` / `G_replay_00` / `61200_commonReplay` at 0x80678D00). Table Tennis stores it at HUD `+0xC0` (HUD ctor 0x80483F40, from 0x80456808); its accessors 0x80483B44/0x80483B58/0x80483B6C/0x80483B78 are called only by **`0x804802E8`**, the replay step of the match sequence (PTMF table at 0x806DB6D8: 0x8047FA8C, **0x804802E8**, 0x80480674, 0x80480934, 0x804809B8, 0x80480D08, 0x8048104C). Swordplay stores it at HUD `+0xD4` (0x8060DBD4); accessors 0x8060CEF0/0x8060CF04 are called only by **`0x80630EB0`**.
- **Both steps:** first call at label 0x21C (Table Tennis) / 0x35C (Swordplay) sets up the playback (players, camera, banner); the end, once the banner and playback are done:
  - Table Tennis (0x804805E4..0x8048065C): `*(*(ref+0x158)+0x40)` = sda2 `0x14C0`; `0x80267084(*(r13−0x32C8), 6, 2, 1, 0)` (wipe); `0x802B7528(0x3C)`; then `0x80461854(*(this+4), 0x80471318(*(ref+0x180)) ? 7 : 3)` (0x80471318 = `*(x+0x28) != 0`). ref = `*(r13−0x2988)`.
  - Swordplay (0x80631264..0x806312D8): camera `+0x40` = sda2 `0x6EDC`; the same wipe and `0x802B7528(0x3C)`; then `0x806048B0(*(this+4), *(*(ref+0x17C)+0x10) == 3 ? 0xA : 4)`. ref = `*(r13−0x2130)`.
- **Change (`wsr_vr_policy.cpp`):** `WsrPngReplay_804802e8` (scene 11) and `WsrSwfReplay_80630eb0` (scene 4), `REGISTER_NATIVE_FUNCTION_AS`, active while `MkwVRPolicySessionActive()`: on the step's first call they run only that ending (`WsrReplaySkipEnding`, guest calls on the caller's context, which is restored afterwards) and return, so no playback starts. Flat play runs the base translation. Logged `[wsr-vr] png|swf replay skipped (VR)` (16 lines). Golf's replay was already skipped (`WsrGolfReplayWanted_803fc5c4`). Bowling (shelved) is not changed.

### Run base_1797543221 → build base_1797547467: no type-6 screen wipes in VR Table Tennis and Swordplay
- **User (2026-12-17):** "Both sports still do a weird fade on the overlay plane. Also, the play Mii is visible in both sports." Answers: the fade is when a point/round ends, the Mii is on the overlay plane, only around the fade.
- **Run:** the replay skip worked: `png replay skipped (VR)` twice (match went on, then the match end and the menu), `swf replay skipped (VR)` once after the opponent's ring-out, then "new round (opponent recovered from ring-out)". In-match the player Mii keeps its draw-disable bits (flags 0x40000060; nw4r G3dProc returns for task 6/7 when bit 5/6 is set).
- **Cause:** the screen wipe `0x80267084(mgr *(r13-0x32C8), type r4, r5, r6, fader slot r7)` with type 6. A new 608x456 fmt-4 frame copy (`atlas copytex dest=0x9766D040`) is logged right before `png replay skipped`. Type 6 copies the flat frame (the game camera's view, with the player's Mii) and fades it out on the overlay plane.
- **Wipe start 0x80267084** (main.dol): `0x802671C0(mgr, type)` finds or takes one of 3 entries (12 bytes at mgr+0x18: object +0x18, type byte +0x1C, flags +0x1E); fader slot `mgr+0x3C+4*r7`, vtable +0x18 (entry index, mode byte sda2-0x4198[r5] = {0,0,1,2,2}, duration halfword 0x80667478[6*r5+2*r6] = rows {10,60,120},{10,60,120},{10,30,60},{10,30,60}, colour 0x807CF810[r5]: black, then white; r5 = 3 alpha 0xC8, r5 = 4 alpha 0). Sets entry flags +0x1E |= (r7 ? 2 : 1) and the entry object +4 |= 1.
- **Waits:** `0x80267000(mgr, slot)` = 1 while the fader state (+4 or +5) is 1 and +0x30 != 0; `0x80267050(mgr, slot)` = 1 when neither +4 nor +5 is 1. An idle fader passes both.
- **Type-6 callers** (scan of every `bl 0x80267084` in main.dol): Table Tennis 0x804801F4, 0x80480298, 0x80480620, 0x80480910, 0x8048135C, 0x804816FC, 0x80481B90, 0x80481DB8 (all (6,2,1,0)); Swordplay 0x8062F5F0 … 0x8064CA10 (18 calls); shared 0x8038F404 (6,1), 0x8038F83C, 0x8038FB70, 0x80390E5C, 0x803911BC.
- **Fix: `WsrWipeStart_80267084`** (REGISTER_NATIVE_FUNCTION_AS, wsr_vr_policy.cpp): with r4 == 6, scene 4 or 11 and the VR session active, returns without starting the wipe. Logs `wipe type 6 skipped (VR) scene= r5= r6= slot= lr=` (24 lines). The replay-skip ending (`WsrReplaySkipEnding`) no longer calls the wipe. Flat play and other scenes are unchanged.
- **To check in the headset:** no fade and no flat picture on the overlay plane at the end of a point or ring-out; the match goes on to the next serve / round.

### Run base_1797547611 → build base_1797548233: player head hidden after rallies; grass flicker diagnostics
- **User (2026-12-17):** "You can still see the Mii head right after a rally finishes. Also, theres a weird shading issue on the grass area surrounding the table. Its dark but it glitches to be bright and then flickers."
- **Run:** wipe skip worked: 11 × `wipe type 6 skipped (VR) scene=11 r5=2 r6=1 slot=0 lr=0x80480914`, each right before `png replay skipped (VR)`. Match ran to the end and back to the menu.
- **Head:** Table Tennis hides the body and hands by their ScnObj draw-disable bits, but the RFL head is drawn on its own (RFL::DrawOpaCore 0x80102F28 / DrawXluCore 0x80103434, through `WsrVRShouldSkipRflHeadDraw`, which only had Golf and Swordplay paths). After a point the game walks its Mii back while the view stays at the stance, so the head came into view.
  - **Fix:** a scene-11 path in `WsrVRShouldSkipRflHeadDraw`: while `g_pngFirstPerson`, a head whose world position (RFLiCharModel posMtx +0 translation, back through the captured scene view) is on the player's end (z sign == `g_png.side`) and within 10 u sideways of the player's Mii root (y from −2 to +25 u of it) or of the eye (|dy| < 12 u) is skipped. Logs `png player RFL head skipped` (8 lines).
- **Grass (WS2_png_field):** cause not found yet. Scene 11 has per-frame offscreen bakes: perspective (0,0 128x128) and (0,0 256x256), each copied to 0x97D623C0 (fmt 5) and 0x8089C9A0 (fmt 6), then to 0x973B9AE0 (128) / 0x973C1C20 (256). The eyes leave out those passes' draws (pngBake), but copies are not redone per eye. The stage also has `Env/basic/WS2_png.plmap` (light map), `.pblm` (bloom), `.pdof` (depth of field) and `G3D/shadow_tex.brres`. EGG post effects (ortho nativeEfbEffect) are already skipped in the eyes.
  - **TEMP diagnostics:** `[wsr-vr] png frame-structure dump n requested` at 10 s of first person and every 20 s after (6 dumps, 2 frames each), and in `shader_info.cpp` `[frame-structure]   persp draw samples copy <ref> map= WxH gxfmt= copyFrame= frame= vp= texgens=` for perspective draws that sample a fresh EFB copy (160 lines).

### Run base_1797548439 → build base_1797549020: head fix confirmed; head-aimed cull view off in Table Tennis (grass test)
- **User (2026-12-17):** "Mii is invisible, so that's good", plus 4 headset screenshots of the grass: inside a large curved boundary around the near end of the table the grass is dark, lighter outside it; a big blurry Mii-shaped shadow lies on the near half of the table.
- **Dumps:** the 160 `persp draw samples copy` lines all went to two 32x32 fmt-6 copies (maps 1/2, copied each frame), so the shadow bakes (128x128 / 256x256) were not seen. The log now skips copies under 64 px wide.
- **Change (test):** `WsrVRHeadCullView` no longer accepts scene 11 (RP cull frustum builder 0x802A979C / copy 0x802A9B38 keep the game camera's frustum). Scene 11 was added at milestone 1 with no culling problem behind it. The override only applies while the frustum's view matches the last scene view (ViewsMatch 6 u / 0.97); as the game camera moves during a rally it switches on and off frame to frame, which fits "dark, then glitches bright and flickers". Suspected (not shown) that the 140° head frustum (far 110000) feeds the shadow or light fitting. If the grass is unchanged, the next suspect is the eyes' texgen matrices in the absolute matrix layout (`texgenMatrixMask` is never set there, so a texgen reading a position slot gets the eye view while its post-transform matrix still holds the game camera's).
- **To watch:** trees, parasols or the walking Mii audience vanishing at the edge of view in Table Tennis (what the override prevented in Swordplay).

### Run base_1797549274 → build base_1797549639: cull view back in Table Tennis; projected-texture fix in the absolute matrix layout
- User: grass unchanged with `WsrVRHeadCullView` off in scene 11, and the trees and side audience vanished. Scene 11 is back in the `WsrVRHeadCullView` gate (`headScene != 4 && != 9 && != 11`).
- Frame dump: per frame exactly 4 main-view perspective draws (vp 0,0 608x456) sample the fresh 128x128 R8 copies (gxfmt 0x28, copied from the (0,0) bakes; 1–2 texgens each). These are the light/shadow maps projected onto the field, so their texgen path in the eye replay is the suspect.
- Aurora: in the absolute matrix layout (per-vertex PNMTXIDX or TEXnMTXIDX), a texgen through a position row reads the eye-transformed staged matrix, while the game's post-transform (dual tex) matrix still expects game-view positions. New `UniformMatrixLayout::eyePostMtxMask` (gx.hpp, computed in `build_shader_info`): post matrices fed only by GX_TG_POS / MTX3x4 / not-normalized texgens through a position row (literal slot < 10, or a per-vertex texmtx index). `UniformReplayLayout::postMtxOffset` / `eyePostMtxMask` (shader_info.hpp). `write_stereo_uniform` (gfx/common.cpp) sets postmtx' = postmtx × inverse(viewFromScene) for those. Compact-layout texgens already keep the recorded camera (`texgenMatrixMask`).
- TEMP: the `persp draw samples copy` log now adds absolute/pnmtxidx/eyePost/uncorrected/dualTex and one `texgen n type src mtx post norm idxAttr` line per texgen.

### Run base_1797549883 → build base_1797550198: fog rebuilt for the VR near-plane clamp
- User: grass not fixed by the absolute-layout post-matrix fix. The texgen log shows why: the 4 shadow-map receivers are compact layout, texgen MTX3x4 from POS through GX_TEXMTX0 (mtx 30) / GX_TEXMTX1 (33), post GX_PTIDENTITY (125). They are not eye-transformed, so the projection was already right. The `eyePostMtxMask` code stays (correct for absolute-layout draws) but did nothing here.
- The shadow bakes are 4 ortho passes (163 / 348 / 155 / 340 draws) into (0,0 256x256), reduced to 128x128 R8 copies.
- New suspect, now fixed: `ClampVrNearPlane` (gx_transform.cpp) moves the GPU near plane to 0.5 u in scene 11 (1.0 u in scene 4). The game's perspective fog (GXSetFog 0x80038C50: A = fn/((f-n)(e-s)), B = f/(f-n)) is still built for the camera near, which the log shows alternating between 10 and 1. So fog read depth n/n2 times too far: it started 2–20x too close and jumped with the camera.
- `GX__SetFog_80038c50` (gx_pixel.cpp) now replaces nearz with `GxVrNearClampUnits()` (new, gx_transform.cpp) for perspective fog when nearz is beyond it and the clamp is active (scenes 4 and 11, OpenXR session). This affects Swordplay too, where it restores the game's fog distances. Logged `[wsr-vr] fog type= start= end= near= far= -> near=` (60 lines, on change).
- TEMP: aurora `fog_uniform` logs `fog range adjust in use` once if range-adjusted fog is ever enabled (its x term uses the game viewport width, which the eye targets do not share).

### Run base_1797550655 → build base_1797551011: fog ruled out; right-grip movement diagnostics
- Fog ruled out for the grass: Table Tennis fog is type 2 (PERSP_LIN), start ~23400 u, end ~53000 u, near 0.5 / far 110000. The main camera's near is already 0.5, so the GXSetFog near rebuild never triggers there. It is kept: it is correct whenever a camera's near is beyond the clamp.
- The near-clamp log shows two perspective projections alternating: near 0.5 / far 110000 (main camera) and near 1 / far 100000.
- The desktop window (`mirror_view = "normal"`) shows the flat game frame, so the user can compare the grass there with the headset (game-side vs eye-replay-side).
- User: "right grip randomly moves me". Right grip is not mapped to a Wii button in scene 11 (resort_wiimote_kbm.cpp maps it to B only in scenes 4/9), and no scene-11 code reads it. TEMP in the scene-11 stance block: `png right grip pressed|released eye= walk= cam= head= tracked= hold=` (40), and `png jump eye N u cam N u grip=` when the eye moves > 0.6 u or the game camera > 6 u in one frame (40).

### Run base_1797552016: shadows are game-side; right grip does not move the rig
- User: the dark grass shadows show on the desktop flat view too, so they are drawn by the game, not caused by the eye replay.
- Right grip: in every `png right grip pressed/released` line the eye, walk and game camera are unchanged. The only `png jump` lines are 0.6 u left-stick walking steps (4 m/s), plus one game-camera cut of 20 u (x -13 → +13) with no eye jump. So our rig does not move on grip; still to ask the user what moves.
- Suspect: the VR culling bypass (0x8013DAA0 returns Partial, 0x801CFB80 returns visible, plus the `WsrVRHeadCullView` frustum) also opens the light-view culling of the 4 per-frame shadow bakes. Their ortho passes draw 163 / 348 / 155 / 340 draws, so every object, trees and parasols included, may land in every shadow map. Note that 0x801CFB80's planes (+0x108..+0x134) have no d terms, so that test is perspective-only.
- TEST (config only, no build): `build\out\UserData\Config.toml` `[vr] object_culling = true` (marked TEMP, normally false). With it on, all culling is the game's own and `WsrVRHeadCullView` is off. Revert after the run.

### Run base_1797552425 → build base_1797552949: shots aimed by the paddle face; stance camera in Table Tennis
- The culling-on test (`object_culling = true`) did not change the shadows (user), so the culling bypass is not the cause. The config is back to `object_culling = false` (the settings overlay had rewritten the file with the TEMP comment on its own line; cleaned).
- Runtime is VirtualDesktopXR on a Meta Quest 3.
- Right grip: the eye and walk never change across a press/release, but the game camera did move during holds (1930→1948: (5.0,13.7,-70.6) → (-1.2,21.4,-67.9); a 20 u cut at 1733 while held). User: "the whole game slides when the rg is held almost like the collision of the paddle is moving the player". The scene-11 anchor composes with the moving rally camera (vVr × inverse(last_scene_view)), the same composition whose camera cuts Bowling never fixed.
- **Stance camera (scene 11, on by default):** `WsrVRHeadsetCameraOverride` (GetCameraMtx 0x801890A0 wrapper) now holds the main camera at the player's stance view in scene 11: inverse(worldFromSeat) from the `HeadRig` (g_png upm, yaw, lastEyePos), with no head pose, so the anchor is identity and does not cancel head tracking (the Golf failure, run base_1797289640). Not gated by `[vr] headset_camera`; off when `object_culling = true`. Identity-rotation views are excluded as in Golf. `WsrVRHeadsetCameraWidenFovy` (SetPerspective 0x80188E60) widens the matched camera to 110° in scene 11 too. The desktop window now shows the stance view.
- **Shots aimed by the paddle face** (user: "Get rid of some of the stabilization so that the paddle orientation actually directs the ball like in vanilla WSR"): `WsrVRPngRacketBallTest` stores the contact face normal (`g_png.hitFaceN`, player frame, toward the ball's incoming side), the frame and whether it was a swing. `WsrVRPngPlayerHit` passes it, mirrored to world by player +0x28 (`PngMirror`), to `PngGuideShot` for swing shots taken on this or the previous guest frame. There the horizontal heading becomes the face normal's (the game's horizontal and vertical speed are kept), with no centre pull and margins 0.9 u (sides) / 1.2 u (end) / 2 u (net). "Never backwards" (70 % forward) and the net lift stay. Logged ` FACE-AIMED` on the `png guide` line.

### Run base_1797553387 → build (stance camera off; kart wheel grab off)
- User: "Everything's position is shifted now. Ball, shadows, some background Miis. RG still slides." The scene-11 stance camera (GetCameraMtx 0x801890A0 override at the player) left some draws on the game's own camera, so they were misplaced. It is now disabled (`kPngStanceCamEnabled = false` in `WsrVRHeadsetCameraOverride`), and the scene-11 fovy widening is back to scenes 4/14 only.
- Grip slide, root cause: this run logged **no** `png right grip` presses although the user held it. Every WSR first-person anchor sets `cockpit = true`, so `OpenXRInput::UpdateDriving` (openxr_input.cpp) ran the Mario Kart hand-steering wheel (`vr.hand_steering` default true). A right squeeze near the invisible wheel in front of the seat grabbed it: `driving::ApplyHandSteering` zeroed the squeeze and wrote the wheel angle into the left stick X, which the scene-11 walk reads (the player slides sideways). Fix: `kWheelGrabAllowed = false` makes the wheel inactive. `hand_steering` itself stays on, because line ~1611 publishes the tracked driving hands with it, and Golf reads those.
- This also affects Swordplay (right grip = B guard could be swallowed near the wheel) and Golf grips. It is a fix for all sports.

### Run base_1797554062 → build (grip fixed; face shots uncorrected)
- User: "Grip sliding is fixed. Paddle still has too much stabilization. It should be possible to get an out of bounds and the angle of paddle should impact more. Shadows still broken."
- The log had 18 FACE-AIMED shots, all landing ON TABLE. The face yaw was mostly near straight, and the landing clamp did the rest.
- `PngGuideShot` with faceDir now does three things: (1) yaw = atan2(nx, nz·fwd) × `kPngFaceYawGain` 1.6, clamped to ±`kPngFaceYawMax` 1.2 rad, at the game's horizontal speed; (2) v.y += `kPngFacePitchGain` 0.45 × hSpeed × ny/|n|; (3) skips both the never-backwards step and the landing/net loop. Blocks and serves are unchanged.
- Shadows: still open (not the eye replay, culling, fog, post matrices or the stance camera).
- Follow-up (user: "Add a little more stabilization"): face-aimed shots run the full landing/net loop again (margins 0.9 / 1.2 / 2 u, no centre pull), then keep only `kPngFaceAssist` = 40 % of the correction (v = vFace + 0.4·(vCorrected − vFace)). Yaw gain is now 1.4 (was 1.6), pitch gain 0.35 (was 0.45). The never-backwards step stays skipped for face shots.
- Follow-up (user: "Sometimes balls go at angles that are not normal to the paddle"): two causes. The 1.4× yaw amplification, and the 40 % landing assist also moved the sideways direction. Now `kPngFaceYawGain` = 1.0, and after the blend the horizontal velocity is re-pointed along the face heading at the blended horizontal speed, so the assist changes only speed and lift. Game spin from its own swing can still curve the ball a little in flight.
- Shadows: the player's Mii is hidden with ScnObj disable-draw flags (`kDisableDrawMask`, PngObservePosture), yet its shadow still shows (the "big blurry Mii-shaped shadow" on the near half). So the shadow passes draw it some other way. In vanilla the Mii's own body covers that shadow from the behind-the-player camera. The dark curved area and the flicker are unexplained. Next test: flat play with `[vr] enabled = false`, to see whether vanilla shows the same.
- Follow-up (user: "Make it a little easier. Shadows still not fixed"): `kPngFaceAssist` 0.4 → 0.6.
- Shadow lead: the frame dump (run base_1797555179) shows the EFB at 892x456. That is 608x456 stretched horizontally to the 1902x991 window aspect (`[video] widescreen = true`, Aurora `map_logical_viewport` scaleX ≈ 1.467). So the 4 shadow bakes are drawn into (0,0 376x256), not 256x256, and their blur passes (efbEffect, 188x128) work on the stretched region. The shadow system is EGG::ShadowTexture (a ModelSnapshot: it draws its models' shapes directly, which is why the Mii hidden by disable-draw flags still casts a shadow). Test: `window_width` 1902 → 1321 (4:3, no stretch); the previous Config.toml is saved in the session scratchpad. Restore after the test.

### Run base_1797555579 → build (shot heading mix; shadow overlay skip test)
- User: "Shadows are still messed up. It's still too easy to hit out of bounds", with a flat screenshot: a dark, soft-edged circle of grass centred on the table, and the hidden player Mii's shadow on the grass at the near end.
- 4:3 window test invalid: the frame dump still showed 892x456. The game renders 16:9 and the window only letterboxes it. `window_width` is restored to 1902.
- Shots: all 5 face shots landed wide (x 15–22, half width 9.16). The face yaw at contact was 30–45°, the game's swing heading ~8°. Now heading = 0.5·face yaw + 0.5·game yaw (`kPngFaceYawGain` 0.5). The 60 % assist applies to all components again; its loop moves the sideways aim only when the landing is wide (goalX = clamp of the landing x, no centre pull).
- TEMP test: `aurora_set_skip_shadow_overlays(id == 11)` (set in `WsrVRObserveSceneCreate`). Aurora `push_resolved_draw` (command_processor.cpp) drops perspective draws that sample a fresh 128x128 GX_CTF_R8 (0x28) EFB copy: the 4 EGG ShadowTexture ground overlays. If the dark circle goes, they draw it.

### Run base_1797555962 → build (overlay skip narrowed; shot speed)
- User: "Shadows are fixed but ... the opponent's face is missing and the net is not present. Also, ball speed is too high ... Minimum hit hits the very back of table."
- The skip also dropped models that sample the 128x128 R8 shadow copy in their own material (the Mii faces, the net). Now it drops only draws with ≤ 4 vertices (the ShadowTexture::DrawQuad overlays), with a TEMP `[shadow-overlay] skip|keep` log (24 lines: prim, verts, blend, TEV stages, texgens) to confirm.
- Speed: the game's own shots landed ~6 u deep at ~0.23 u/step whatever the swing (0.9–5.8 m/s). The face-tilt term added ~+0.06 vy to every shot (the face sits tilted up), landing them 14–17 u deep. The tilt term is removed. hSpeed ×= clamp(0.70 + 0.086·paddle m/s, 0.70, 1.15) (`g_png.hitSpeedMps` from the contact test).

### Run base_1797556360 (Table Tennis): shadows still broken, too many net shots
- `[shadow-overlay]` log: the 4-vertex quads (prim 160, 1–2 TEV stages, blend src 4 / dst 1 or 5) and a 3-vertex
  triangle were skipped, but a 6-vertex triangle list (prim 144, 2 TEV stages, src 4 / dst 1, the same setup as the
  quads) was kept. That is a ground overlay drawn as two triangles. The draws kept on purpose are much larger
  (45/48 vertices, 2 stages; 18 vertices / 48 indices, 4 stages): Mii faces and the net. The skip limit in
  `push_resolved_draw` (command_processor.cpp) is now `vtxCount <= 6`.
- Net shots: FACE-AIMED shots that were slow after the paddle speed scaling, e.g. landing 6.09 → 1.68 NET. The 60 %
  assist left them in the net. After the loop, a faced shot now tries assist 0.6, then 0.8, then 1.0, and stops at
  the first one that clears the net and lands past it. Long and wide misses keep 0.6.
- Built base_1797556769 (exit 0, alive at 10 s).

### Run base_1797556841 (Table Tennis): shadows still broken ("seem like they change as the ball moves")
- The log only recorded the first 24 shadow-copy draws (opening frames). The run where every draw sampling the
  128x128 R8 copy was skipped fixed the shadows, so the culprit is in that set: one with more than 6 vertices that
  is not a face or the net.
- The rule is turned around in `push_resolved_draw`: keep only draws with >= 12 vertices, >= 2 TEV stages and blend
  dst 5 (the face/net shape), and skip the rest. The log now records each distinct draw signature once over the
  whole run (frame, texmap slot, prim, verts, indices, blend, TEV stages, texgens, z compare/update; up to 96).
- Built base_1797557335 (exit 0, alive at 10 s).

### Run base_1797557665 (Table Tennis): shadows still janky
- The whole-run signature log shows most draws that sample the 128x128 R8 shadow copy are non-indexed triangle lists
  (prim 144) whose vertex count changes every few frames (3 to 153). They are ground shadow meshes rebuilt (clipped
  to the ground under each caster) as things move, so they "change as the ball moves". They come with 1 or 2 TEV
  stages, so the face-shape rule kept some. All of them have depth update off; the net (prim 152, 18 verts /
  48 indices) has depth update on.
- The rule is now keep only `g_gxState.depthUpdate` draws, skip the rest. The log also lists each draw's other
  sampled textures (slot:WxH/format), to identify a face receiver if one exists.
- Built base_1797557802 (exit 0, alive at 10 s).

## Rebrand to ViiSports Resort (2026-12-17)
User: "change all icons and names from Mario kart WiiCompiled to ViiSports Resort"; chose exe and data-folder rename
and an original icon.
- Executable: `PublicProducts.cmake` sets `OUTPUT_NAME ViiSportsResort` on the Windows/Linux `WiiCompiled` target. The
  CMake target name is unchanged (`--target WiiCompiled`), as are the Android `libmain.so` and visionOS framework
  names. `tools/claude_build.ps1` stages and runs `build\out\ViiSportsResort.exe` (it also stops a stale
  WiiCompiled.exe). The old `build\out\WiiCompiled.exe` and `build\win-vulkan\WiiCompiled.exe` are stale leftovers.
- Data folder: `kApplicationDirectoryName` is `ViiSportsResort` (was `WiiCompiledOpenXRVR` on Windows/Android,
  `WiiCompiled` elsewhere). The PC build is portable (`build\out\UserData`), so nothing moved there. On the Quest the
  folder is now `/sdcard/Android/data/org.viisports.quest/files/ViiSportsResort` (QuestActivity.APP_DIRECTORY,
  quest_build.ps1, quest_config.toml); the old WiiCompiledOpenXRVR folder on the headset must be moved by hand
  before the next Quest run.
- Visible names: window title / OpenXR application name (`base_product.cpp` displayName, openxr_vulkan,
  openxr_integration, openxr_config), crash and CPU dialogs, startup and settings overlay titles, runtime log
  header, log-export folder prefix, config file header, Discord activity name "Wii Sports Resort", Android log tag,
  Quest label "ViiSports Resort".
- Discord still uses WiiCompiled's Discord application ID (runtime_config.h `DiscordClientId` fallback), so Discord
  shows that application's name until `[discord] client_id` is set to a ViiSports Resort application.
- Icon: original artwork (white V, sunset sky, sea waves, orange ball), drawn by a Pillow script:
  `src/runtime/resources/ViiSportsResort.{png,ico,icns}` (`WiiCompiled.rc` now points at it) and Quest launcher
  icons `src/android/app/src/main/res/mipmap-*/ic_launcher.png` (manifest `android:icon`).
- Built base_1797558727 (exit 0, alive at 10 s; log header "ViiSports Resort", UserData config and NAND loaded).

### Quest build after the rebrand (2026-12-17)
- `tools/quest_build.ps1` (user's run): emit-build-shards, Gradle `BUILD SUCCESSFUL`, `QUEST_BUILD_DONE exit=0`. The APK
  has 32 entries, 152.3 MB compressed (libmain.so 147.7 MB, the ic_launcher mipmaps, label "ViiSports Resort"). The
  file is 299.9 MB because AGP's incremental debug packaging leaves dead space; a clean build drops it.
- Not installed yet (no adb device). The headset's old data folder `files/WiiCompiledOpenXRVR` (DATA, NAND saves,
  Config.toml) must be renamed to `files/ViiSportsResort` before the first launch of this build, or the app starts
  empty: `adb shell mv /sdcard/Android/data/org.viisports.quest/files/WiiCompiledOpenXRVR /sdcard/Android/data/org.viisports.quest/files/ViiSportsResort`.

### Quest run base_1797561294 (2026-12-17): Table Tennis fine, out of memory after leaving it
- User: "It ran table tennis great but ran out of ram."
- Scenes 0→1→2→3→11 (Table Tennis, steady: GXDrawDone avg 4.5–13 ms, max under 50 ms)→2→3. After leaving scene 11 the
  menus stalled (drawdone max 1105 ms in scene 2, 1778 ms in scene 3), the XR session went STOPPING/IDLE, and lmkd
  killed `org.viisports.quest:game` (pid 12054) at 20:40:15: `killinfo` reason 4 (low memory and thrashing),
  oom_score_adj 200 (backgrounded by then), `oom_reaper ... file-rss:284644kB`.
- The game log does not record its own memory, so it doesn't show what grew. Next run: sample `dumpsys meminfo`
  every 5 s (native heap, graphics/GL mtrack, MemAvailable) through Table Tennis and back to the menus, into
  `build/quest-logs/meminfo_run2.csv`.

### Quest memory: meminfo run (2026-12-17) and the scene-change texture trim
- `dumpsys meminfo` every 5 s (`build/quest-logs/meminfo_run2.csv`): native heap steady at ~350 MB; Graphics (GL
  mtrack) is the growth. It was 1.32 GB at the menus and stepped up at each scene change (1.47 → 1.51 → 1.72 →
  1.75 GB), never going back down. MemAvailable fell to 480 MB.
- Cause (Aurora gx.cpp): the texture caches are capped by entry count (1024 texture objects, 512 static sources,
  pruning only unreferenced handles), not bytes. WSR keeps its textures in the static source cache: 653 entries,
  468 MiB of live textures on the PC boot screen alone. The only full reset was on revision-counter wrap.
- Fix: `reset_texture_caches()` (shared with the wrap path) plus `consume_texture_trim_request()`, which runs on the
  GX thread at the start of every FIFO batch (`fifo::process_all`). `aurora_request_texture_cache_trim()` (aurora.h)
  sets the flag; `WsrVRObserveSceneCreate` calls it on every scene. Bound or in-flight textures keep their own
  references; the rest are converted again from guest memory on their next use. Log:
  `[tex-trim] live A (X MiB) -> B (Y MiB); dropped texObj= static=`.
- TEMP counters: `TextureRef` ctor/dtor track `gfx::g_liveTextureCount/Bytes`; `aurora_texture_memory_stats()` is
  appended to the `[gx] drawdone` line (`tex live=N (M MiB) texObj= static= copies=`).
- PC build base_1797562528: exit 0, alive at 10 s, trim logged at scene 0.

### Quest run 3 (2026-12-17): slowdown and reboot; the static texture cache never pruned
- meminfo_run3.csv: graphics 485 MB → 1.46 GB in the first 16 s (boot), +150 MB at the next scene change; then the headset bogged down and had to be rebooted (no console.log pulled; adb lost the headset).
- PC repro (45 s, base_1797563047): scene 0 static cache grew 654 → 1675 textures (472 → 1213 MiB) without a scene change; the trim on createScene 1 dropped 1255 MiB → 8 MiB, so the trim works, the in-scene pruning did not.
- Cause (Aurora `gx.cpp` `resolve_static_texture` / palette variant): the prune at 512 (256) entries erased only `use_count() <= 1` handles, but the 256-entry front cache and the 2048-entry resolve identity cache also hold references, so nothing was ever pruned.
- Fix: `prune_static_source_map` drops those holders (`drop_static_source_holders`: front cache, identity cache, `s_last*` arrays, stateDirty) before pruning, and the next threshold becomes max(floor, 2 × remaining) so a busy scene does not rescan on every new texture; `reset_texture_caches` restores the floors.
- PC check (base_1797563173): boot peaks at 442 textures / 316 MiB (was 1213 MiB), menus 69 MiB (was 127 MiB).
- Quest run 3 console (base_1797562697): live textures stayed at 66–174 MiB in Table Tennis/Golf and every trim dropped them to ~30 MiB, yet GL mtrack held 1.07 GB after boot and rose to 1.22 GB. Cause: Dawn's Vulkan `ResourceMemoryAllocator` pools freed 8 MiB heap blocks (`PooledResourceMemoryAllocator`) and frees them only in `dawn::native::ReduceMemoryUsage`, which Aurora never called.
- Fix: `webgpu::reduce_memory_usage()` (gpu.cpp; Windows looks up `?ReduceMemoryUsage@native@dawn@@YA_NPEAUWGPUDeviceImpl@@@Z`, checked in webgpu_dawn.dll's exports; static Dawn calls it directly). `consume_texture_trim_request` runs it 120 command batches (~2 s) after each trim, once the GPU has finished with the dropped textures, and logs `[tex-trim] Dawn pooled memory released`. PC smoke base_1797563xxx logged it.
- Quest run 4 (base_1797563964, meminfo_run4.csv): every trim followed by the Dawn release; GL mtrack held 1.04–1.11 GB across Table Tennis, menus and three Golf scenes (one 5 s spike to 2.04 GB at a scene load, back to 1.04 GB), MemAvailable 1.5–1.7 GB (run 2 fell to 480 MB). Memory growth fixed. The user reports "weird shadows" in Golf on Quest: the same Quest-only Golf shading issue as run base_1797479066 (still undescribed; Table Tennis's shadow skip is scene 11 only, so it is not from that).

### Golf shadows on Quest (2026-12-17): diagnostics
- User, with a headset screenshot: a hard-edged dark region across the fairway; "some shadows move with player head some do not".
- Table Tennis dump (run base_1797563964) shows the kind of draw that would do this: a perspective draw sampling a 304x228 RGB565 copy (half the 608x456 game frame) through texgen 0 = POS × PNMTX0, post GX_PTTEXMTX0 (64), i.e. a screen-space projection from the game camera. Light-space R8 shadow maps (texgen mtx 30, post 125) stay fixed in the world. No scene-14 dump existed.
- TEMP: wsr_vr_policy.cpp (guest-pace block) requests a 2-frame Aurora frame-structure dump every 20 s of scene 14, 8 times (`[wsr-vr] golf frame-structure dump`).
- Run base_1797565161 (Quest, Golf dumps): scene 14 bakes two sun shadow maps per frame from ortho passes at (0,0): pass 0–2 → 128x128 R8 (gxfmt 0x28, rect 188x128 at the 892-wide EFB, blurred by two native EFB-effect passes) and pass 3 (24 ortho draws, rect 587x400) → 400x400 R8. The ground receivers (persp, compact layout) project them with texgen MTX3x4 from POS through GX_PNMTX0 (mtx 0) and post matrices 64–79 (dual tex). Compact layout keeps literal slot 0 on the recorded camera (`texgenMatrixMask`), so the projection itself matches the game view; it is not the eye-transform mistake fixed for absolute layouts.
- Suspect: the shadow-camera fit follows the game camera, which in Golf is the headset view with fovy widened to 110° (`WsrVRHeadsetCameraWidenFovy`, NOTES "Possible side effects"), so the shadowed area and its edge move as the head turns. PC uses the same config (widescreen, object_culling false, headset camera), so PC should show it too: unconfirmed. The Golf shadow-fit code is not found yet (MAP.txt names only EGG::ShadowTextureDirector 0x801BF9D8–0x801BFAE0).
- Golf shadow fit (static, generated code): `func_804023A0` (r3 = owner) writes two materials' texture matrices (`*(m+76)`, flag 0x400) as C_MTXLightOrtho (inlined 0x8003F380, symmetric half size from SDA r13−11420) × a top-down frame [right, dir, up | −R·B] (0x803F2C6C) centred on B = `*(*(owner+60)+76)` and turned along the XZ direction from A = `*(*(0x806F5B08)+1636)+152` to B (0x803EDE4C difference, 0x803EDD70 2D normalise, compared with SDA2 r2−1768, 0x8003F820 cross). `func_804024F4` is the same with other constants (SDA2 r2−1528 …) and `*(owner+84)`. Roles of A and B are not verified yet.
- TEMP for the next run: wrapper `WsrGolfShadowMtx_804023a0` (wsr_vr_culling.cpp) logs `[wsr-vr] golf-shadow-fit` A, B, dir every 60 calls (40 lines); Aurora shader_info.cpp logs `[golf-shadow-mtx]` post × PNMTX for the POS texgens of the first dump-frame draw sampling the 400x400 copy (96 lines). A product that changes while only the head moves means the post matrix was built for another camera.
- Run base_1797566923 (Quest, Golf): `func_804023A0` ran once per stance, not per frame. A = `*(*(0x806F5B08)+1636)+152` is the ball (equal to `golf stance faces ball=(-493.20,150.95,1986.00)`), B (0x97A8EC40, (240.3,−58.2,−1555.5)) is ~3600 u away along the aim, so it is the ball→pin frame of a course texture, not a head-following shadow fit. `[golf-shadow-mtx]` post × PNMTX of the 400x400 receivers: post70/post79 products constant within a hole, post64 (scale 0.054/u) rotates between dumps with the shot direction, post73 is view-dependent (3x3 with depth row, an environment-style map). No product tracked the head inside a stance, so the game's projection matrices are consistent with the camera they are drawn with. Cause still open; next question is whether PC Golf shows the same edge (game-side) or not (Quest/eye-replay side).
- User: Golf shadows are fine on PC and wrong on Quest. Difference in the logs: PC "Vulkan multiview unavailable on this Dawn or device"; Quest "Vulkan multiview on: both eyes in one render pass" (plus foveation medium). Multiview shaders read the view's uniform copy in the vertex stage only; the fragment stage reads eye 0 (gx/shader.cpp `to_multiview_source`). Test: the headset's Config.toml now has `[vr] multiview = false` (TEMP; backup of the previous config in the session scratchpad), so the eyes replay one after the other as on PC.
- Run base_1797568345 (multiview confirmed off: "available but off ([vr] multiview)"): user "Still broken", so multiview is not the cause. Multiview restored (line removed); headset config now has `foveation = "off"` (TEMP, was "medium") for the next test.
- Run base_1797568507 (foveation off): "Still broken", so foveation is not the cause (restored to "medium"). Next test: the Quest-only resident geometry path (runtime_config.h `kResidentGeometryDefault`: deindex_vertices / geometry_cache_mb 32 / native_vertex_input on Android, off on PC) is turned off in the headset config (TEMP `[video]` lines).
- Run base_1797568655 (resident geometry / deindex / native vertex input off): "Still broken", so that path is not the cause (headset config restored; "Vertex stride padding for Adreno: on" still applies on the non-deindexed path).
- TEMP live bisect: `UniformReplayLayout::debugClass` (shader_info.cpp) tags perspective draws: 1 samples a recent R8 copy 400x400, 2 another recent R8 copy, 4 a recent non-R8 copy, 8 blended with no recent copy, 16 colour updates off, 32 alpha-only writes. On Android, `adb shell setprop debug.viisports.skip <mask>` (read every 32 frames in gfx/common.cpp, logged `[eye-skip]`) leaves those classes out of the eye replay.
- Live bisect results (Quest Golf): skip 1 (400x400 R8 receivers) no change; 2 (128x128 R8 receivers) ground missing; 4 and 56 no change; new classes 64 (offscreen bake draws) and 128 (bake native-effect blur) both turn the whole ground dark (the maps start lit and casters darken them). User: the dark area moves with the club, so the suspect is a caster (the club) drawn wrong into the 128x128 bake. Next test: Quest-only vertex stride padding off (`adb shell setprop debug.wiicompiled.vtxpad 0`, read at startup).
- Vertex padding off (run 2026-12-18): "Still dark", not the cause (restored to 1). TEMP: shader_info.cpp `[bake-draw]` logs each offscreen bake draw of a dumped frame (vp, ortho proj rows, current PNMTX, blend, TEV, textures; 400 lines) to find the caster that darkens the 128x128 map.
- Run base_1797636121 `[bake-draw]`: the 128x128 bake (pass 0, 313 draws) is a lit fill quad (128x128 at -64..64, alpha write) and ~312 colour-only casters: the skinned Mii (pnmtxidx, matrix row norm ~6.6 bake px/u, i.e. a ~2 m player-shadow map) plus two other objects (row norm 0.52 and 6.8). No oversized matrix. User video (Quest VideoShots, 2026-12-18): the dark areas are big straight-edged polygons fanning out from the player to the horizon, moving with the club: the look of a dark edge texel stretched by clamp-to-edge outside the 2 m map. TEMP: gfx/common.cpp `dump_shadow_copy` logs the 128x128 R8 resolve targets (pass 0 bake and the two blur copies) as hex rows `[shadow-dump]` every 1800 such resolves, 6 sets.
- **Cause found (run base_1797637774, `[shadow-dump]`):** the Quest's 188x128 bake copy (guest 128x128 at 892/608 = 187.79 px) has its last column x=187 at ~133 (the clear colour; lit is 0, shadow up to ~85) in every row already in the pass-0 bake, and after the two blur copies row 127 reads ~70. Clamp-to-edge sampling outside the 2 m map stretches that column/row into the straight-edged dark wedges. `map_logical_viewport` (gx.cpp) passed the fractional 187.79 px viewport edge, which desktop drivers honour and Adreno evidently does not (the fill quad stopped at 187), while scissors and copy rects round outward (188). **Fix:** `map_logical_viewport` now snaps the scaled viewport edges outward to whole pixels (floor left/top, ceil right/bottom, 1e-3 tolerance), matching `scale_logical_scissor_rect`. Row 127 after blur to be re-checked with the dump.
- Run base_1797638254 (viewport snap): user screenshot shows the dark wedges gone; `[shadow-dump]` max 80, no clear-colour column. **Golf Quest shadows fixed.** Side effect: the hole map (excluded PIP (432,168 145x250)) showed in the eyes again; host map rect 633.8..846.5 snapped to 633..847 sits at the 1 px edge of `stereo_replay::subview_contains`; tolerance raised to 2 px (stereo_replay.hpp). Performance: Golf guest pace averaged 45 fps over 64 s (40 fps for most of the stance; `[gx] drawdone` waited about 300–480 of 600 calls per 5 s, 5–7.5 ms avg, i.e. the guest waits on the GPU), headset 72 Hz with frame interpolation off (60 fps alone drops ~12 slots/s). Golf has 21 render passes and ~63 EFB copies a frame, each a pass break on Adreno's tiler.
- **Golf Quest performance (2026-12-18):** simpleperf (build/quest-logs/perf_20261218_181627, 20 s at the ball): aurora worker, game (SDLThread) and MKW GX threads each ~60 % of a core; the worker spends 45 % in vulkan.adreno.so (command recording) and 25 % in libc memcpy/jemalloc. fpslog (`debug.wiicompiled.fpslog 1`): at the ball 47–50 fps, worker 12 ms encoding a frame, 1416 draw calls a frame (944–979 and 54–57 fps away from it), GPU passes-span ~5.3 ms (mono 3.8). Frame dump: pass 19 (2D layer) 835 ortho draws, pass 0 bake 313 casters; the ~470 draws only present at the ball are the hole map, which the wrist panel replays (`render_watch`) every frame. TEMP: aurora.cpp `[encode-steps]` ms per encode step every 300 immersive frames.
- Encode steps (run base_1797639790): finish+submit 8–10 ms of the worker's ~12 ms, native 0.8, eyes 0.7, watch 0.5–0.9; but the game never waits on the worker (SEALED wait ≤0.9 ms). GX thread stats: busy 82–87 %, `fifo` 12–15 ms/frame over ~700 chunks, ~8400 records/frame; GXDrawDone waits 4.5–5.7 ms avg. So the GX thread (Aurora FIFO decode + draw building, ~10 µs/draw) caps the game. **Changes:** (1) `GolfMapDrawThrottled` (wsr_vr_policy.cpp, Android only): hole-map panes (`WsrGolfLytPaneDraw_801976b0` map pieces and `GolfLytDrawSelf`) are drawn only when `guest_frame_counter & 3 == 0`; `render_watch` keeps the last map image on frames with no map draws. (2) gx_thread.cpp ConsumerLoop times FIFO chunks always and other records 1 in 8 (weighted x8), instead of two clock reads per record. Opinionated Changes: Golf map 15 Hz on Quest.
- Run base_1797640874 (map throttle + GX timing sampling): user "Much better but you kinda jump around when aiming with left stick". Golf guest pace avg 55.0 fps over 43 s (was 45.3), 52–54 at the ball; GX thread busy 73–88 %. The aim jumps are frame pacing: aiming rotates the whole view in game-frame steps, and at ~53 fps on a 72 Hz display (interpolation off since the 2026-12-14 club flicker) steps last 1 or 2 display frames. TEMP test: headset Config.toml `refresh_rate = 120` (backup quest_Config_72.toml in the session scratchpad), so 60 fps is an even 2:1 and 53 fps alternates 2/3 slots.
- 120 Hz test (run base_1797641306): user "The world shake is still present"; Golf fell to 51.8 fps and XR cycles to 37–51/s at 120 Hz (render 13 ms), so 72 Hz is restored on the headset. The Golf rig locks the stance during aim turns (`aimTurnOnly`: the view stays, the aim line turns) and the anchor is published per frame through the GX ring (vi.cpp `PublishVrSceneAnchor`), so a frame-pairing mismatch is unlikely. Awaiting a description or video of what shakes.
- User video (VideoShots 20261218-185525) + "Whole view jerks" while aiming: phase correlation of the 30 fps capture shows no regular back-and-forth (capture too slow to show 72 Hz repeats); no stance re-lock in run base_1797641693; guest pace 50–57 fps with 7–21 frames >20 ms a second. No depth layer is submitted (rotation-only reprojection), so each repeated display frame lags head translation: whole-view judder. TEMP test: headset `frame_interpolation_fps = 1` (Auto; eyes redrawn per display slot), was 0 since the PC club flicker of 2026-12-14; watch for club flicker and frame rate.
- Interpolation test (run base_1797642148): user "Now it jitters more"; display a clean 72 Hz but Golf fell to 41.8 fps (the extra eye renders took CPU), so `frame_interpolation_fps = 0` is restored. fpslog merge breaks at the ball: of ~1407 draws, 1168 were 2D draws kept apart while stereo records, only 123 by a state change. **Change:** command_processor.cpp `orthographic_offscreen_bake` / `stereo_keeps_draw_apart`: orthographic draws whose logical viewport is at the EFB origin (|left|,|top| < 1) and covers < 90 % of the frame in width or height (offscreen bakes: Golf 128x128/400x400 shadow maps) may merge with the previous draw as usual; other 2D draws still stay apart in stereo.
- Run base_1797643072 (offscreen-bake merging): 2D draws kept apart in stereo fell from 1168 to ~752 a frame at the ball (~10 away from it); GX thread busy 68–88 %; Golf guest pace mostly 58–60 fps (game frame rate 57.7–59.4). User: "Still jitters a lot." xr-diag shows why: the game now delivers ~59–60 frames a second into a 72 Hz display, so ~13 display slots a second repeat a frame (uneven 1-1-1-1-2 cadence; rotation-only reprojection without depth leaves positional and stick-turn judder). Next test: 120 Hz display (an even 2:1 cadence for 60 fps), headset Config.toml `refresh_rate = 120` (backup of the 72 Hz original in the session scratchpad).
- User, 2026-12-18: "when aiming with left stick, the whole world jumps between two positions when at certain angle ranges" (not the 72 Hz cadence). No stance re-lock in run base_1797643072, so the suspect is the scene view taken out of the draws (anchor_from_scene = vVr * inv(last_scene_view)). TEMP `glf-cam` logs in wsr_vr_policy.cpp: a full-size pass whose camera differs from the one already taken that frame (`mid-frame`), and a frame-to-frame scene-view move > 0.5 u or > 3 deg (`jump`). Headset back at 72 Hz for this run.
- Run base_1797643568 (glf-cam): no mid-frame camera change; the aim camera moves ~0.67 u and 0.4–0.9 deg a frame, the per-frame turn alternating big/small (0.78, 0.87, 0.68, 0.45, 0.44, 0.66, 0.87 deg). The stance stays locked and the golfer orbits the ball smoothly (glf-aim, dist 12.10). Hypothesis: the course draws are built with a different frame's camera than the one taken at the main SetProjection (0x807C5228), so the world is off by one camera step, which alternates: the jump. TEMP `glf-mv`: GX__LoadPosMtxImm_80039ae0 hands each matrix to `WsrVRObservePosMtx`; the first after the main projection is compared frame to frame against the captured camera's change this frame (errNow) and last frame (errPrev). Both logs now only run once the stance is locked.
- Run base_1797644043: user "Unchanged". `glf-mv` caught a camera-fixed matrix (mv change 0 every frame, translation (0,-11.42,-36.86)), so it says nothing about the lag; the captured camera's per-frame turn wobbles 0.49–0.93 deg with a ~6-frame period while aiming. Earlier `glf-viewchk` (base_1797283593) had shown the ball's VIEW = last_scene_view x WORLD. Cause of the jump still unproven. **User design, built:** aim turns no longer keep the stance forever: once the golfer has stood still (< 0.1 u) for 500 ms after orbiting > 0.1 u from the locked spot, the stance re-locks there facing the ball (`aimRelock` in the scene-14 anchor; log `golf aim re-line-up`). Opinionated Changes row added.
- User: "increase the angle range that you can move without teleporting. Also, jitter movement is still there" (testing on PC next). Re-line-up now needs > 15 deg of orbit about the ball (`kAimRelockDeg`), measured as the angle ball->stance vs ball->golfer.
- User, 2026-12-18: "Change to be 10deg. It is present on PC" (the world jump while aiming happens on PC too, so it is not Quest timing). Re-line-up threshold now 10 deg.
- **Ground meter hold:** the hit's meter (power at the ball it was hit from) now stays until the stance re-locks at the next lie, which clears `GolfRig::meterHitAt`; a ball back at rest within 1 u of where it was hit from (a miss) lets the live meter return after `kMeterHoldS` (3 s). Was: 3 s after every hit.
- **Shot view (wrist panel section 3):** new `aurora_set_stereo_watch_shot_view(bool)` (aurora.h). `gfx::render_watch` replays the whole displayed frame (every EFB pass up to the display copy, mono transforms, `clearTargetFirst`) into a 384 px wide texture shown 232 layout units wide at the top of the panel (order: shot view, text lines, map; `stereo_overlay.cpp` shader binding 5, `WatchUniform` 160 bytes). Watch-tagged map draws stay off it (the map is on the panel). Golf turns it on while the panel is raised and `meterHitAt` is latched (from our contact until the next lie). `render_watch` now runs only while the panel is raised (`stereo_overlay::watch_raised`), which also saves its cost on frames the panel is down. Log: `golf shot view on/off`.

### 2026-12-18 · Run base_1797645745 (PC): shot view off, glf-mv rewritten
- User: the jump is still there on PC; the shot view "still contains menu elements and doesn't really show where the ball lies" -> disabled (`kGolfShotViewEnabled = false` in `GolfPublishWatchLocked`; the Aurora section-3 path stays in place). Row removed from `Opinionated Changes.md`.
- The meter hold (until the next lie's re-lock) and the 10 deg aim re-line-up stay (re-line-up fired at 33.1 deg in this run).
- Old glf-mv lines: while aiming the game camera turns on two frames out of every three and stands still on the third (camPrev = 0.000 every third logged frame, 0.3-0.8 deg on the others). The tracked matrix was camera-fixed (T = (0, -11.42, -36.86), the golfer).
- Hypothesis: the course draws are a frame behind `last_scene_view` on some frames, so with a 2-of-3 camera cadence the world flicks between two positions.
- TEMP glf-mv now keeps every `GX__LoadPosMtxImm` matrix after the frame's camera capture (up to 256, draw order). At frame end, per index, it compares the rotation change with the camera change this frame (now) and last frame (prev). Line: `now / prev / both / fixed / other` counts, plus the first stale index and its translation. Many `prev` matches mean stale draws against the anchor.
- Run base_1797646189 (PC, "Still jitters"): of 55 matrices per aim frame, 29 never turn (the golfer, camera-fixed, T = (0, -11.4, -36.9)) and about 25 came out as "both". Those are scaled model matrices: the trace metric clamped, so they matched every camera, and the run is inconclusive. glf-mv now normalizes the stored 3x3 columns and measures angles with atan2(|skew|, (tr - 1) / 2) in double.

### 2026-12-18 · Run base_1797646351 (PC): glf-mv result; backspin
- User: the jitter "improved a fair bit but still present" (no behaviour change went in; only the probe).
- glf-mv, now scale-normalized: there are no frames where the draws turn while the camera stands still, and none matching last frame's camera. The `GX__LoadPosMtxImm` draws are in step with `last_scene_view`, so the stale-draw hypothesis is ruled out for those matrices.
- While aiming, most matrices are "fixed" (the golfer and club, camera-fixed) and 6-7 turn with the camera. Course geometry may be loaded another way (indexed or display-list matrices), which this probe does not see.
- This run's camera moved smoothly; the 2-of-3 cadence of base_1797645745 was mostly absent. Guest pace is 60 fps, with 1-8 frames over 20 ms a second.
- **Backspin (user: vanilla's stop-at-impact or wrist-flick backspin with an iron or wedge does not work with our hit system).** Our launch writes the ball fields directly; the game's shot setup `0x80408B74` (called from the shot commit `0x803FA4F0` with r5 = r6 = 0, r7 = 1, f1 = power, and from `0x803FAED0`) never runs for our shots, so its spin choice is skipped.
- The bounce `func_80413340` reads no spin field. It zeroes +0x98 / +0x9C / +0xA0 at loc 0x80413638 after writing the bounced velocity +0x88..+0x90. Vanilla's roll-back must come from somewhere not traced (the shot setup's parameters).
- **Change (own effect):**
  - After contact the raw head speed is watched (`GolfRig::spinWatch`). It skips the first 60 ms, then takes the lowest speed up to 320 ms.
  - Below 30 % of the contact speed, with IR3..SW (club index 2..6), the shot is a backspin shot. Logged `golf follow-through: contact / lowest / % -> BACKSPIN | full follow-through`.
  - In `GolfLaunchApplyLocked`, the first frame where +0x98 reads 0 after a non-zero value (the first bounce) reverses the horizontal velocity: ×(−0.15, −0.20, −0.25, −0.30, −0.40) for IR3, IR5, IR7, IR9, SW. Logged `golf backspin bounce`.
  - Tuning values; listed in `Opinionated Changes.md`.
- **User (next run):** our backspin was wrong. It should not always roll back, and a small wedge swing with a normal follow-through still triggered it. "You need to look at how it's implemented in the vanilla game." The custom backspin is removed (spin watch, `kGolfSpin*`, `kGolfBackspinBounce`, the bounce reversal) and its `Opinionated Changes.md` row deleted.
- **Vanilla spin path (traced in build/generated/functions):**
  - Shot launch `0x803FAED0` (loc 0x803FB2B4) calls `0x8041242C(ballMgr, shot)`, with shot = `*(player + 232 + 4·byte(player + 80))` and player = `*(golfMgr + 1636)`.
  - `0x8041242C`: power = shot +152. The course vfunc +12 gives the velocity and lift. Then `0x80415344(ball, vel*, shot)`, f1 = lift, f2 = f3 = 0.
  - `0x80415344` calls `0x804151DC` (writes +0x7C, +0x88, +0x98 = f1, +0x9C = f2, +0xA0 = f3, flags) and stores the shot at ball +0x16C (364).
  - Next ball update `0x80410FDC` (loc 0x80411054): when +0x16C != 0 it calls `0x80414B74(ball)`:
    - +0x9C = `0x80407D08(0x8041E8B4(shot))`, side spin from shot +192;
    - +0xA0 = `0x80407CA8(shot +124)`, the course vfunc +20;
    - it copies both to the shot ball `*(r13 - 11312)` and clears +0x16C.
  - Roll `0x804125AC` (loc 0x80412B10..0x80412B90): with +0xA0 != 0 on the ground, the roll is changed by it. +0xA0 decays (×f1) unless +0xA4 is set; +0xA4 is set by the flight step at flight frame 30 (`func_80413E88`, loc 0x80414008).
  - Shot +124 is a running maximum written by the swing reader `0x80420890` (loc 0x80420F54), fed by the bridged MotionPlus. 0x80401880 and 0x803F0EFC also write it (reset, presumably).
  - r13 = 0x806F87C0 (`*(r13 − 11392)` = `*(0x806F5B40)`, ballMgr `*(r13 − 11328)` = `*(0x806F5B80)`), so golfMgr = `*(r13 − 11448)` = `*(0x806F5B08)`. NOTES' older 0x806F5828 for r13 − 12440 is off by 0x100.
- **Change:** at our launch (after the hit sound, `WsrVRObserveGolfShotState`), ball +0xA0 = `MKW_GUEST_FUNC(80407CA8)(shot +124)`, the game's own reading and conversion. +0x9C stays ours (curve). Logged `golf vanilla spin: shot +124 -> +0xA0 (+192 +136 +152)`. Not verified yet whether shot +124 is filled during our VR swings, or reset per shot.
- **Run base_1797648674 (PC):** every launch logged shot `80D28B30` with +124 = +136 = +152 = +192 = 0. Cause: in scene 14 the bridge freezes the game's remote orientation (`resort_wiimote_kbm.cpp` `golfFrozen`, user 2026-12-15: shots only from our contact). It also presses B while both hands grip (`golfAddress & 2`) and keeps A from the game during the step-up. So the game's swing reader `0x80423090` never measures a swing. It also skips any frame where the remote hold has 0x400 (B) set (loc 0x804230D4), or where shot +228 == 0.
- So vanilla backspin cannot come from the game while its remote is frozen. TEMP `glf-swing` (top of `WsrVRObserveGolfShotState`) logs the gate (+228, +167, the remote hold) and the shot's +72 / +124 / +136 / +152 / +192 on every change, for the next step.
- **User chose "port the game's maths".** The reader `0x80420890(shot, r4, f1)` is a per-frame filter (~1800 lines):
  - its motion inputs are vectors at M +104, +128 and +216 (M = `*(*(shot + 12) + 16)`, magnitudes via `0x8003F7B0` PSVECMag, |M+128.x|);
  - its state is shot +20..+32, +48, +72, +120, +136;
  - constants are SDA2 (r2) +304..+560 and −30808 / −30804;
  - it calls `0x8013BE50`, `0x8013B9B0`, `0x8035B004`, `0x8035B28C`;
  - the backspin maximum goes to shot +124.
- M is neither WSR's KPADStatus (MotionPlus at 0xB0..0xEC, `resort_wiimote_kbm.cpp` `guest::kMpls`) nor `EGG::CoreController` (status array at 0x14), so the fields must be identified at runtime.
- **TEMP diagnostic build:**
  - `golfFrozen` in `StepOpenXR` now applies only while both hands hold the club (`golfVirtual`). With the club let go the game gets the live controller.
  - `glf-motion` logs M +104 / +128 / +216 next to the OpenXR angular and linear velocity, plus shot +124 / +72 / +32 / +228.
  - The "launch kept (no club contact)" line also logs the game's own +0x98 / +0x9C / +0xA0.
  - Test: vanilla swings with the club let go (sharp stop vs full follow-through), so the game's own reading and launch can be compared with the motion.

### TEMP: A passes to the game with the club let go (2026-12-18)
User: no vanilla hit was possible because A (the game's hold-A address) was kept from the game. `StepOpenXR` (resort_wiimote_kbm.cpp, scene 14) now strips A only while both hands hold the club (`golfVirtual && WsrVRGolfOwnsAButton()`). With the club let go the game gets A and the live remote, so its own swing can launch for the glf-swing / glf-motion diagnostic. Side effect: the game's A steps the golfer ~3 u (run base_1797375079), which re-locks our stance and can drop our step-up (view jump). Revert with the rest of the glf-swing TEMP.

### Run base_1797649982: vanilla swings with the club let go (2026-12-18)
13 game launches from the user's own hold-A swings ("golf launch ... kept (no club contact)"). At launch the game's ball +0xA0 is always 0: spin is applied later.
- **When the reading happens:** shot +124 (the backspin reading) stays 0 through the downswing and launch (+228 = 1 at launch). It rises over the ~5..14 frames *after* impact, then freezes when +72 resets to 0 (~14 frames after launch). Examples: f1770 launch, +124 0.186 → 0.583 at f1775..1782 while the remote slowed from |w| 3.3 to 0.95 rad/s; f4011..4020 +124 0.05 → 0.807 with |w| < 0.4 rad/s (remote stopped dead); f2767 small swing +124 0.214 → 0.328, capped by its strength.
- **Final formula, 0x80420890 loc 0x80420EBC..0x80420F60 (constants read from main.dol, SDA2 r2 = 0x806FE720 per recomp.yml):**
  `strength = (clamp(shot+72, 0.125 [r2+560], 0.75 [r2+556]) - 0.125) / 0.625`; `value = min(f24, strength)` (the code computes max(f24·strength, min(f24, strength))); `shot+124 = max(shot+124, value)`. Checked: +72 0.3299 → strength 0.3279 = the logged cap.
- **f24, the stillness term (loc 0x80420D48..0x80420EB8), only while shot+48 == 1:** `s = clamp(shot+136, 0, 1)`; `lo = 0.01 s` (r2+308); `hi = 0.03 s + 0.01` (r2+368, r2+308); `x = max(*(*(shot+16)+4) - max(shot+28, 0.5 [r2+360]), 0) · (0.8 [r2+480] - shot+24)`; `u = (clamp(x, lo, hi) - lo) / (hi - lo)`; `f24 = 1.0 · 0x8035B28C(FLog(0.7) [r2+296, nw4r::math::detail::FLog 0x8013B9B0], u)`. 0x8035B28C(k, x) = 0 for |x| < 0.001 (r2-9736), else sign(x)·FExp(-(k·1.4427 [r2-9732])·FLog|x|) (FExp-like 0x8013B910): a power curve of u.
- **Its inputs come from the game's own motion analyzer:** shot+24 is a rate-limited follower (loc 0x80420C10, +28 keeps its max) of a target built from M+128 (PSVECMag, |x|, 0x8013BE50, r2+532/536/352, 0x8035B28C → shot+120). *(shot+16)+4 is a value 80423090 compares with 0.5. M = *(*(shot+12)+16) is filled from the Wii Remote pipeline. M+216 is not raw acceleration (|216| ≈ 7 with the remote nearly still).
- **Where spin lands:** 0x80414B74 (writes ball +0x9C / +0xA0 from shot +192 / +124 via 0x80407D08 / 0x80407CA8) is called right away only when shot+48 == 2 (0x80414C2C loc 0x80414CF0), otherwise later from 0x80411384 (callers 0x803F49F0 ×3, 0x803F5D24 ← 0x803F8558).

### Vanilla backspin ported onto our tracking (2026-12-18, user: "Port on our tracking")
- **Window:** the window opens at our contact (GolfClubStepLocked), for every club but the putter. For each new pose within `kGolfSpinWindowS` (14/60 s, the game's reading froze ~14 frames after launch):
  - r = head speed / contact speed;
  - q = clamp((0.35 − r) / (0.35 − 0.05), 0, 1);
  - u += q · poseDt / 0.25 s, capped at 1.
- **Strength:** (clamp(contactSpeed / kGolfFullSwingMps, 0.125, 0.75) − 0.125) / 0.625, the game's normalization of shot +72.
- **Apply:** `GolfSpinApply` runs at the start of WsrVRObserveGolfShotState, outside g_policy_mutex, after the window closes, and only if the ball is still in flight. Steps:
  - f24 = guest 0x8035B28C(guest FLog 0x8013B9B0(0.7), u), the game's curve called as the game calls it;
  - reading = min(f24, strength);
  - ball +0xA0 = guest 0x80407CA8(reading), the game's per-club conversion.
  - Log line: `golf backspin: stillness u=...`.
- **Our launch frame:** it now writes +0xA0 = 0, as vanilla does at launch. The old block (+0xA0 from the game's shot +124, always 0 for our swings) is gone.
- **Diagnostic removed:** the TEMP bridge changes are reverted. Golf's remote is frozen again in scene 14, and A is kept from the game whenever it is ours. The glf-swing / glf-motion logging is still in place.
- **Not yet known:** whether the bounce code uses +0xA0 before func_80413340 zeroes it (loc 0x80413638). A ball that lands inside the window gets no spin (logged).

### Run base_1797651776: first test of the backspin port (2026-12-18)
- **Readings:** 8 full shots logged `golf backspin`. The curve gives f24 = u^0.5146: u 0.048 → 0.210, so 0x8035B28C(FLog 0.7, u) = u^(−ln 0.7 / ln 2).
- **The club conversion 0x80407CA8 works per club:**
  - Long shots at strength 1.0 (readings 0.21 / 0.25 / 0.31) gave +0xA0 = 0, so the long clubs get no backspin, as in vanilla.
  - Irons gave 0.2148 (reading 0.43), 0.3582 (0.716) and 0.6161 (0.616; this club converts 1:1).
- **Stillness after impact:** sharp stops reached u 0.39–0.52 (lowest head/contact speed 0.03–0.10). Swings that kept moving read 0.05–0.11 (lowest 0.15–0.21).
- **Short taps:** ~10 short taps (1–3 m/s contacts) never flew ("ball not in flight", nothing applied).
- **Open:** whether +0xA0 survives to the ground. glf-fly logged only +0x98 (zeroed at the first landing). +0xA0 is now in the glf-fly trace, which also logs on every +0xA0 change; the trace covers 40 flights (was 6).

### Run base_1797652525: backspin reaches the ground (2026-12-18)
- **+0xA0 survives the flight.** It is unchanged in the air and spent at each bounce:
  - #8: 0.602 → 0.353 → 0.255;
  - #7: 0.403 → 0.279 → 0.214 → 0.173;
  - #6: 0.074 → 0.067 → 0.062 → 0.053.
- **The bounce slows the ball:** #7 horizontal 0.434 → 0.311 u/substep (−28 %), then −17 %. The first landing clears +0x98 (lift) only. The ball still rolled forward on every shot; none spun back.
- **Readings:** sharp stops gave u 0.31–0.55 (readings 0.55–0.73). Vanilla's dead stop read 0.81 (u ≈ 0.665), so `kGolfSpinFillS` 0.25 → 0.20.
- **Open:** whether vanilla's spin-back needs a higher +0xA0 than our irons get. The conversion 0x80407CA8 was 1:1 for one club and 0.25–0.5 for others.
- **User, 2026-12-18:** "Yes, feels right". Sharp-stop iron shots check up compared with follow-through shots. The backspin port is accepted with `kGolfSpinFillS` 0.20 (the feel was judged on the 0.25 build; 0.20 only raises sharp-stop readings toward vanilla). Still TEMP: glf-swing / glf-motion logging, plus the wider glf-fly trace (40 flights, +0xA0).

### Step-up follows the ball's height (2026-12-18, user: "also move to it in height in case of a large bank")
- **Height shift:** on the A press, `stepUpOffset.y` moves the eye by how far the ball centre sits outside a level band. The band is ball.y − stancePos.y in [−0.5, +1.0] u (`kStepUpLevelLoU` / `kStepUpLevelHiU`); logged stance locks read −0.30..+0.51 on fairways and +0.95 on a tee.
- **Club and contact:** both follow, because the club is placed through the same view, so the contact cylinder still sits on the ball.
- **Log:** the step-up line now includes `height ... u (ball ... u above feet)`.

### Cleanup before handoff (2026-12-18)
- **Removed:** the backspin diagnostics (`glf-swing` / `glf-motion` in WsrVRObserveGolfShotState). The glf-fly trace is back to 6 flights / 120 lines and keeps the +0xA0 column.
- **Already reverted:** the bridge test changes (frozen remote and A outside the grip).
- **Still in for the aim-jitter work (TEMP):** `glf-mv` (gx_transform hook `WsrVRObservePosMtx`, declared in wsr_vr_scene.h), `glf-cam`, `glf-aim`, `glf-anchor`, `glf-eye`, `glf-hit`.
- **Earlier TEMP still in:** shadow-dump, bake-draw, encode-step timers, debugClass/eye-skip, golf-shadow-mtx, golf-shadow-fit.
- **Handoff prompt for the jitter:** `Handoff - Golf aim jitter.md`.
- PC build passed (exit 0). Quest not rebuilt this session.


### 2026-12-18 · Run base_1797654909 (PC): `[glf-replay]` full-draw matrix probe for Golf aim jitter
- **Newest PC log (`base_1797654909_pid339960`):** during aiming (`f=1429..1500`, `glf-aim` heading `19.6 -> 29.4 -> 16.5 deg`), `glf-mv` saw smooth camera acceleration (`camNow` stepping `+0.020 deg/frame` from `0.140` to `0.722 deg`) and ~54 `GX__LoadPosMtxImm` calls/frame (`fixed=47`, `both=6`, `other=1`, `now=0`, `prev=0`), with zero mid-frame camera changes.
- **Why `glf-mv` is incomplete:** Golf draws course/terrain geometry via indexed matrices (`GXLoadPosMtxIndx`), display lists, or raw FIFO `CP_CMD_LOAD_XF_REG` (`command_processor.cpp`), which `GX__LoadPosMtxImm` never sees.
- **TEMP `[glf-replay]` probe (`src/aurora-main/lib/gfx/common.hpp`, `src/aurora-main/lib/aurora.cpp`, `src/aurora-main/lib/gfx/common.cpp`):**
  - Added `anchorFromScene` and `anchorActive` to `gfx::StereoReplayFrame` (populated in `make_stereo_replay_frame`).
  - In `prepare_stereo_replay_uniforms`, records every full-viewport perspective non-`nativeEfbEffect` draw's first eye-transformed position matrix `source` and `anchored = anchorFromScene * source` (up to 512 draws/frame). When the anchor rotates between frames (`0.05..10 deg`), compares `anchored` and `source` frame-to-frame per draw (`fixed`, `cam`, `moved`, `mis`, `max` deg/u, `ex0`), testing Hypothesis 1 (whether any course draw disagrees with `anchorFromScene`).
- **Verification:** `tools\claude_build.cmd` passed (`CLAUDE_BUILD_DONE exit=0`, `ALIVE_AT_10S=True`, `EXE_SIZE=106060800`). Awaiting user PCVR aim test (`"Run done"`).

### 2026-12-18 · Run base_1797655788 (PC): `[glf-replay]` translation jump (`0.14–0.49 u`) while aiming
- **Findings (`base_1797655788_pid222604`):**
  - During steady aiming (`f=1555..2126`), `dAnchor` rotates cleanly by `1.146 deg/frame` (`0.020 rad/frame`, or `2.292 deg` when a frame is skipped in `glf-replay` due to `dAnchor` / `s_glfReplayLogs`).
  - As soon as aiming stops (`f=2128`), `fixed=204 cam=0 moved=3 mis=2`, ruling out stale course draws.
  - While aiming (`f=1501..2126`), however, `60–97` world draws in pass 8 (e.g., `idx=14, vtx=1018` and `idx=14, vtx=288`) show `dA = 0.000–0.010 deg` (rotation matches `anchorFromScene`) alongside a `0.14–0.49 u` (`2–7 cm` at `7.5 u/m`) translation jump (`dP`).
- **Refined `[glf-replay]` (`src/aurora-main/lib/gfx/common.cpp`):**
  - Split `moved` into `tJump` (`dA < 0.05 && 0.10 <= dP < 5.0`), `rJump` (`dA >= 0.05`), and `big` (`dA < 0.05 && dP >= 5.0`), and added `orth` (3x3 row orthonormality error of `anchorFromScene`) plus `tEx` (`dT` 3D shift vector, `aT` anchored translation, `sT` source translation).
- **Verification:** `tools\claude_build.cmd` passed (`CLAUDE_BUILD_DONE exit=0`, `ALIVE_AT_10S=True`, `EXE_SIZE=106062336`). Awaiting short PCVR aim run (`"Run done"`).

### 2026-12-18 · Run base_1797656253 (PC): Golf aim-jitter root cause found and fixed
- **Root cause (`base_1797656253_pid467404`):**
  - `last_scene_view` (from `0x807C5228`, built by the Wii's `C_MTXLookAt` / `frsqrte`) has a row orthonormality error (`orth`) oscillating between `0.00002` and `0.00008` every 3–5 frames while aiming.
  - `InvertRigidMtx34(g_policy.last_scene_view)` assumed `R^-1 == R^T`, leaving `R^T * R - I ~ 0.00008`. Multiplied by Golf's large world coordinates (`~2,050 u` at the tee, up to `~9,000 u` across the island), that shifted `anchorFromScene * source` back and forth by `0.14–0.49 u` (`2–7 cm` in VR) on `60–97` world draws (`tJump=72..93`, e.g., `f=1401 orth=0.00002 -> aT.x=1403.2`, `f=1403 orth=0.00008 -> aT.x=1403.6`, `f=1405 orth=0.00003 -> aT.x=1403.2`), causing the whole VR world to jump between two positions while aiming.
- **Fix (`src/runtime/src/vr/wsr_vr_policy.cpp`):**
  - Added `TryInvertAffine3x4Double`, `InvertAffineMtx34`, and `ComposeAnchorMtx34` (exact double-precision 3x3 cofactor inverse + double-precision `vVr * inv(vGame)` composition).
  - Updated Golf's `MkwVRFirstPersonGetAnchor` branch to use `InvertAffineMtx34` and `ComposeAnchorMtx34`. Swordplay, Bowling, and Table Tennis are untouched.
- **Verification:** `tools\claude_build.cmd` passed (`CLAUDE_BUILD_DONE exit=0`, `ALIVE_AT_10S=True`, `EXE_SIZE=106063872`). Awaiting PCVR verification run (`"Run done"`).

### 2026-12-18 · Run base_1797656847 (PC): Aim jitter verified fixed; Hold-A step-up revamped; `[glf-replay]` removed
- **Aim-jitter verification (`base_1797656847_pid105500`):** `[glf-replay]` confirmed `orth=0.00000` and `tJump=0` across all aiming frames (`fixed=143..153`, `cam=50..56`), and user confirmed `"Works great!"`.
- **TEMP `[glf-replay]` removed:** Cleaned out `anchorFromScene`/`anchorActive` from `src/aurora-main/lib/gfx/common.hpp` and `src/aurora-main/lib/aurora.cpp`, and removed `GlfReplayDraw` + probe logging from `src/aurora-main/lib/gfx/common.cpp`.
- **Golf Hold-A step-up revamped (`src/runtime/src/vr/wsr_vr_policy.cpp`):**
  - Added `GolfRig::stepUpYaw` and `GolfActiveYaw(gr)` (used across `MkwVRFirstPersonGetAnchor`, `GolfHandWorld`, `GolfPublishAimLineLocked`, `GolfPublishPowerMeterLocked`, `GolfPublishBallTrailLocked`, and `HeadRigLocked`).
  - On pressing A at address, `stepUpYaw` rotates the VR view so the player's current horizontal head facing (`+X_head` from `seat_from_head` to avoid gimbal lock when looking down) is squared to `GolfTargetLine(gr)`.
  - Positioned the head at club-matched distance back from the ball (`kStepUpHeadM = {0.65, 0.60, 0.56, 0.54, 0.52, 0.50, 0.48, 0.25}` m) and forward-in-stance lateral offset (`kStepUpBallFwdM = {0.10, 0.08, 0.06, 0.04, 0.02, 0.00, 0.00, 0.02}` m), both scaled by `playerEyeM / 1.65f`, plus existing slope-height adjustment.
- **Verification:** `tools\claude_build.cmd` passed (`CLAUDE_BUILD_DONE exit=0`, `ALIVE_AT_10S=True`, `EXE_SIZE=106056704`).

### 2026-12-18 · Golf aim line & power meter projected onto curved 3D terrain (`0x803EF93C`)
- **Verified guest terrain query (`build/generated/functions/func_804125AC.cpp:281,3886-3915` & `func_803EF93C.cpp`):**
  - `*(0x806F5B18)` (`r13 - 11432`) is the Golf terrain manager passed as `r3` to `0x803EF93C(terrainMgr, inXZ*, outHit*, 0, 0, 0, maxY*)`, returning nonzero and writing the surface hit `(x, y, z)` to `outHit`.
- **Implementation (`src/runtime/src/vr/wsr_vr_policy.cpp`):**
  - Added `GolfRig::GroundProfile` (`groundCache`) and `GolfUpdateGroundProfile()` (called at the top of `MkwVRFirstPersonCommit()` outside `g_policy_mutex` only when `(origin, target, upm)` changes). Samples `centerY` at `0.05 m` steps from `-0.30` to `+3.00 m` (`67` points) and `leftY` / `rightY` at `±0.035 m` along `[0.05, 0.75] m` (`15 × 2` points) with `maxY = origin.y + 15.0f`.
  - `GolfGroundYLocked()` bilinearly interpolates the cached profile; `GolfPublishAimLineLocked()` (channel 0) and `GolfPublishMeterLocked()` (channels 1–4) drape every endpoint onto `terrainY + 0.14 u` (`~2 cm` above turf), subdivide the power meter's long frame sides into `12` segments, and disable `AURORA_GUIDE_LIFT` (`0u`) so the guides hug slopes and curved greens without floating.
- **Verification:** `tools\claude_build.cmd` passed (`CLAUDE_BUILD_DONE exit=0`, `ALIVE_AT_10S=True`, `EXE_SIZE=106062336`).
- **Aim-line meter gap (`GolfPublishAimLineLocked`, `src/runtime/src/vr/wsr_vr_policy.cpp`):** Clipped/skipped dashes over `s` in `[0.06, 0.70]` m (putter) / `[0.06, 0.74]` m (clubs, clearing the diamond) so the target line no longer overlaps or z-fights with the shot meter. `tools\claude_build.cmd` passed (`CLAUDE_BUILD_DONE exit=0`, `ALIVE_AT_10S=True`, `EXE_SIZE=106063360`).

---

## Phase 3 · Frisbee Dog (scene 7, `FldScene`)

### Milestone 1: Mii-anchored VR stance & scene census (2026-12-19)
- **Verified PAL `RZTP01` addresses (`func_8022E6B0.cpp` & `main.dol`):**
  - Jump table `0x806B8900` entry `7` -> `0x8022E7FC` (`FldScene/`, `Fld(フリスビー)`, asset `Common/FldScene/common.carc`).
  - Scene vtable `0x806E8D60` (`+8 = 0x805B678C`); secondary vtable `0x806E8D88` (`+132 = 0x805B6674` create, calls `0x805C2BF0`, global `*(r13 - 8608)` = `*(0x806F6620)`).
  - Asset strings in `main.dol`: `WS2_fld_disk`, `WS2_fld_disk_white`, `WS2_fld_ava*`, `WS2_fld_targetA*`, `WS2_fld_signC*`.
- **Implementation (`src/runtime/src/vr/wsr_vr_policy.cpp`):**
  - Added `FldRig` (`g_fld`, reset on `WsrVRObserveSceneCreate`) and `FldObservePosture` (called from `WsrVRObserveScnMdlPosture` when `sceneId == 7`): logs TEMP `fld-census` (up to 60 unique models) and `fld disc`, binds the player's `WS2_ava*` Mii, and hides the Mii body (`SCNOBJFLAG_DISABLE_DRAW` `0x60`) in immersive first-person.
  - Added `sceneId == 7` to `WsrVRShouldSkipRflHeadDraw` (hides player RFL head near `avatarPos`/`lastEyePos`), `WsrVRObserveProjection` (`(0,0,100)` `layoutCam` filter + TEMP `fld-pass`), `HeadRigLocked`, and `MkwVRFirstPersonGetAnchor` (settle-locked Mii stance at `12.0 * scale / playerEyeM`, exact `ComposeAnchorMtx34`).
- **Verification:** `tools\claude_build.cmd` passed (`CLAUDE_BUILD_DONE exit=0`, `ALIVE_AT_10S=True`, `EXE_SIZE=106073600`). Awaiting first PCVR Frisbee Dog run (`"Run done"`).

### 2026-12-19 · Run base_1797660472 (Frisbee Dog): practice skipped, Left X -> Minus, beach-facing stance
- **Census (`base_1797660472_pid415128`):** `WS2_avaA3` at `(0, 5, 15)` (`scale=1.00`), `WS2_fld_disk` `bboxH=0.40`, `WS2_fld_balloon` `bboxH=7.00` (`10 u/m`), camera at `(-5.9, 13.6, -55.3)` looking toward `+Z` (`fwd=(0.083, -0.051, +0.995)`).
- **Stance facing fix (`src/runtime/src/vr/wsr_vr_policy.cpp`):** Rejected initial `(0,0,0)` Mii posture before the beach loads, and locked `g_fld.stanceYaw` to the horizontal game-camera forward (`+Z` down the beach) instead of `avatarFwd` (which pointed `-Z` backwards).
- **Practice skipped in VR (`WsrFldPracticeSkip_805dc66c`):** Verified in `func_805DC66C.cpp` & `func_805DD670.cpp`: `0x805DC66C(obj)` checks Minus (`0x1000`), sets `*(obj + 156) = 1`, and returns `1` when `*(obj + 156) != 0`. Native wrapper sets `*(obj + 156) = 1` in VR scene `7` before calling `MKW_GUEST_FUNC(805DC66C)`.
- **Controls (`src/runtime/src/resort_wiimote_kbm.cpp`):** Mapped Left `X` -> `Minus` and Left `Menu` -> `+` globally across all scenes (still blocking Left Grip -> `Minus` in Golf), and mapped Right Grip -> `B` in scene `7` (matching Swordplay and Bowling).
- **Verification:** `tools\claude_build.cmd` passed (`CLAUDE_BUILD_DONE exit=0`, `ALIVE_AT_10S=True`, `EXE_SIZE=106076672`).

### 2026-12-19 · Frisbee Dog (`sceneId == 7`): PIP black-rect exclusion, tutorial/point skips, and 1:1 6DoF disc holding & throwing
- **PIP / offscreen-bake black rectangle (`WsrVRObserveViewport` & `MkwVRFirstPersonCommit`, `src/runtime/src/vr/wsr_vr_policy.cpp`):** Added `sceneId == 7` to `WsrVRObserveViewport` (logging `fld viewport` once per distinct viewport and excluding sub-frame PIP insets / `(0,0)` offscreen bakes with `wSign = -1.0f` viewport-only so HUD draws remain visible while removing the bottom-center black box) and to `MkwVRFirstPersonCommit`'s `published_subviews` gate.
- **Point-at-screen & tutorial/help overlay skips (`src/runtime/src/vr/wsr_vr_policy.cpp`):**
  - `WsrFldPointSkip_805d9184` (`0x805D9184`, verified in `func_805D9184.cpp` lines 140–159): sets bit `0x02` on `*(ui + 256)` (`ui = *(*(*(r13 - 12968) + 348) + 156)`) when bit `0x10` is set, dismissing the `"Point the Wii Remote at the middle of the screen."` banner (`0x805C8D94` / `0x805C8EAC`).
  - `WsrFldHelpSkip_805d93c0` (`0x805D93C0`, verified in `func_805D93C0.cpp` lines 706–828): when `*(fldGame + 160) == 0` (real game), sets bit `32` (`0x20`) on `*(r28 + 52)` so `loc_805D964C` calls `0x805C8EAC` to dismiss the help overlay.
- **1:1 6DoF Frisbee holding & throwing (`src/runtime/src/vr/wsr_vr_policy.cpp`):**
  - Verified PAL `RZTP01` `FldPlayer` (`0x806EAC90`), `Disk` (`0x806EB2E8`), and physics offsets:
    - `func_805D5F90` (`FldPlayer` State 3 aiming) -> `player + 476` = `Disk*`, `disk + 16` = state (`1` = held, `2` = in flight).
    - `func_805D56AC(player, 0)` launches the throw (`0x805E8D8C` + throw SFX + turn/dog state transitions).
    - `func_805E7A38` (`Disk` State 1 held update) writes `disk + 72..80` (pos), `disk + 272..304` (`-row2, -row1, -row0`), and `phys = *(disk + 412)` -> `body = *(phys + 16)` (`+4..12` pos, `+28..60` 3x3 rotation matrix).
    - `func_805E75B8` (`Disk` State 2 flight entry) calls `0x805E6EFC(phys)` reading `body + 4..12` (pos), `body + 16..24` (vel), `body + 28..60` (3x3 R), `body + 64..72` (angVel).
  - `WsrFldDiskHold_805e7a38` (`0x805E7A38`): places the held disc 1:1 at the right controller (`FldComputeHandDiscWorld`, `0.11 m` forward along controller `-Z`), tracks 4-frame hand velocity + yaw rate, updates `Disk`/`body` pose, and latches release state when Right Grip or Right Trigger (`B`) is released at `>= 1.0 m/s`.
  - `FldObservePosture`: poses `WS2_fld_disk*` `ScnMdl` (`+0x0C` local, `+0x3C` world) to match `handDiscWorld` while held.
  - `WsrFldPlayerAim_805d5f90` (`0x805D5F90`): triggers `MKW_GUEST_FUNC(805D56AC)` when `releasePending` is latched and `disk + 16 == 1`.
  - `WsrFldDiskEnterFlight_805e75b8` (`0x805E75B8`): writes the latched 1:1 release pose, clamped velocity (`12..52 u/s`), basis, and spin (`15..60 rad/s` around Y) into `body` before `0x805E6EFC` starts flight physics, and logs `[wsr-vr] fld launch`.
- **Verification:** `tools\claude_build.cmd` passed (`CLAUDE_BUILD_DONE exit=0`, `ALIVE_AT_10S=True`, `EXE_SIZE=106091520`). Awaiting PCVR playtest (`"Run done"`).

### 2026-12-19 · Run base_1797709075 (Frisbee Dog): fixed `Disk` state table (`0x805E77D4` held / `0x805E7A38` launch), `u/frame` units, and removed backwards `0x805D93C0` hook
- **Log findings (`base_1797709075_pid111052\console.log`):**
  - Subview exclusion worked (`(0,0 128x128)`, `(0,0 256x256)`, `(0,0 24x24)`, `(336,224 272x232)`).
  - `WsrFldHelpSkip_805d93c0` (`0x805D93C0`) fired repeatedly with `*(r28 + 52) |= 32`, which in `func_805D93C0.cpp` (lines 936–1068) actually simulates pressing Minus to **re-open** the help overlay every frame. Removed `WsrFldHelpSkip_805d93c0` completely.
  - `WsrFldPointSkip_805d9184` (`0x805D9184`) had a `(flags & 16u) != 0u` precondition that prevented it from firing before `0x805D9184` itself set bit `16`; removed that precondition so it sets `*(ui + 256) |= 2` immediately.
  - `WsrFldDiskEnterFlight_805e75b8` (`0x805E75B8`) was actually State 2's **per-frame flight update** (`func_805E98D4.cpp` table `0x806EB2E8`: State 1 update = `0x805E77D4`, State 2 enter = `0x805E8C78 -> 0x805E7A38`, State 2 update = `0x805E75B8`), and `body + 16..24` (`vel`) is in `u/frame` (`gameVel=(-0.24,-0.05,0.68)`), `body + 64..72` (`angVel`) is in `rad/frame` (`gameSpinY=-0.45`).
- **Fixes (`src/runtime/src/vr/wsr_vr_policy.cpp`):**
  - Replaced `WsrFldDiskHold_805e7a38` with `WsrFldDiskHeld_805e77d4` (`0x805E77D4`): tracks 1:1 6DoF right-hand disc pose (`Disk +72..80` pos, `+84..116` transposed 3x3 rotation) and 4-frame velocity (`u/s`) + yaw rate (`rad/s`), latching `releasePending` (`u/frame`, `rad/frame`) when Right Grip or Right Trigger (`B`) is released at `>= 0.8 m/s`.
  - Replaced `WsrFldDiskEnterFlight_805e75b8` with `WsrFldDiskLaunch_805e7a38` (`0x805E7A38`, one-shot State 2 launch): calls `MKW_GUEST_FUNC(805E7A38)(ctx)` first, then writes the latched `releasePos`, `launchVel` clamped to `[0.25, 1.80] u/frame`, 3x3 `basis`, and `spinY` (`[0.25, 0.90] rad/frame`) into `body + 4..72`. `0x805E75B8` (flight update) is now unhooked.
- **Verification:** `tools\claude_build.cmd` passed (`CLAUDE_BUILD_DONE exit=0`, `ALIVE_AT_10S=True`, `EXE_SIZE=106090496`). Awaiting PCVR playtest.

### 2026-12-19 · Run base_1797709883 (Frisbee Dog): blocked MotionPlus auto-throws, 110 ms peak-velocity release, transposed `body + 28..60` row-basis & world-space spin
- **Log & code findings (`base_1797709883_pid370492\console.log`, `func_80331228.cpp`, `func_805E7A38.cpp`):**
  - MotionPlus auto-throws were still firing `0x805D56AC` on the third throw (`pending=0`) and during grip release.
  - At the instant the user releases the grip/trigger, the hand has often already decelerated (`vrVel=(0.23,0.02,-0.33)` or `(-0.84,-0.33,0.68)`).
  - Verified in `func_80331228.cpp` (lines 26–68) and `func_805E7A38.cpp` (lines 3466–3481): `body + 28..60` stores a 3x3 matrix whose **rows** are `(discX, discY, discZ)` (the transpose of `Mtx34`'s column-basis rotation), and `body + 64..72` stores **world-space** angular velocity `discY * spinY` rather than `(0, spinY, 0)`.
- **Fixes (`src/runtime/src/vr/wsr_vr_policy.cpp`):**
  - Added `WsrFldPlayerThrow_805d56ac` (`0x805D56AC`) gated by `g_fldAllowThrow`: blocks MotionPlus auto-throws in VR scene `7` unless triggered by `WsrFldPlayerAim_805d5f90` on 6DoF grip release.
  - Replaced the 4-frame ring in `FldRig` with a 12-entry `HandSample` ring (`~200 ms`): on Grip/Trigger release, `WsrFldDiskHeld_805e77d4` scans the last `110 ms` for peak swing speed (preferring forward-directed samples `>= 1.2 m/s`) and averages with the adjacent sample (`0.65 / 0.35`).
  - Updated `WsrFldDiskLaunch_805e7a38` (`0x805E7A38`) to construct an orthonormal right-side-up basis `(discX, discY, discZ)` (clamping `discY.y >= 0.707`), write it **row-major** into `body + 28..60`, write world-space `discY * spinY` into `body + 64..72`, and sync `disk + 272..304` (`-discZ, -discY, -discX`).
- **Verification:** `tools\claude_build.cmd` passed (`CLAUDE_BUILD_DONE exit=0`, `ALIVE_AT_10S=True`, `EXE_SIZE=106097152`). Awaiting PCVR playtest.

### 2026-12-19 · Run base_1797710464 (Frisbee Dog): stroke-chord aiming, `Disk::Launch` inputs, and `params + 68` spin ratio
- **Log & code findings (`base_1797710464_pid445608\console.log`, `func_805D56AC.cpp`, `func_805E7A38.cpp`):**
  - `0x805D56AC -> 0x805E8D8C -> 0x805E7A38` saw `gameVel=(0,0,0), gameSpinY=0` because `player + 280` (`+64..72` dir, `+124` speed, `+128` spin) and `player + 288..296` (pos) were zero when `0x805D56AC` was invoked directly.
  - `vrSpinY=0.90` was ~2x vanilla (`0.28–0.53`), and raw 1-frame velocity whipped sideways along the arm arc.
- **Fixes (`src/runtime/src/vr/wsr_vr_policy.cpp`):**
  - Reset `handHistCount = 0` on fresh grip press; on release (`>= 1.0 m/s` peak in `110 ms`), compute the `65 ms` stroke-chord direction, blend `65%` horizontal chord + `35%` head/stance forward, clamp elevation to `[-0.035, +0.28] rad` with `+0.05 rad` flat-throw loft bias, and map swing speed into `[0.45, 1.00] u/frame`.
  - Populate `*(player + 280)` (`+64..72`, `+124`, `+128`) and `player + 288..296` right before `MKW_GUEST_FUNC(805D56AC)(ctx)` so `0x805E8D8C` / `0x805E7A38` initialize internal flight, bounce, and dog-AI state cleanly.
  - Read Nintendo's `spinPerSpeed` from `params + 68` (`*(disk + 408) + diskType * 4 + 204`, `func_805E7A38.cpp` lines 3452–3465) and clamp `spinMag = targetSp * spinPerSpeed` to `[0.22, 0.58] rad/frame`, with tilt clamped to `<= 30°` (`discY.y >= 0.866`).
- **Verification:** `tools\claude_build.cmd` passed (`CLAUDE_BUILD_DONE exit=0`, `ALIVE_AT_10S=True`, `EXE_SIZE=106099200`). Awaiting PCVR playtest.

### 2026-12-19 · Run base_1797712410 (Frisbee Dog): cleared `disk + 69` miss/foul flag
- **Code finding (`func_805E7A38.cpp` lines 2552–2608, `func_805D93C0.cpp` lines 1747–1783):** `0x805E7A38` sets `*(disk + 69) = 1` when its internal throw-direction dot product against `disk + 244..252` fails, causing `func_805D93C0` to enter State 5 (MISS / drop) instead of State 4 (dog chases & catches).
- **Fix (`WsrFldDiskLaunch_805e7a38`, `src/runtime/src/vr/wsr_vr_policy.cpp`):** Logs `gameMiss` and clears `*(disk + 69) = 0` after `MKW_GUEST_FUNC(805E7A38)(ctx)`.
- **Verification:** `tools\claude_build.cmd` passed (`CLAUDE_BUILD_DONE exit=0`, `ALIVE_AT_10S=True`, `EXE_SIZE=106099200`). Awaiting PCVR playtest.

### 2026-12-19 · Run base_1797712995 (Frisbee Dog): removed `player + 288..296` Mii teleport, tuned glide envelope, added `0x805D55A0` dog-chase diagnostic
- **Log findings (`base_1797712995_pid445064\console.log`):**
  - `player + 288..296` is the player Mii's own position, so writing `relPos` there teleported the Mii & VR stance forward/upward (`(2.58,15.96,5.46)` -> `(12.26,17.52,24.94)`) after every throw.
  - `vrVel` had `vy = +0.24..+0.28` (`+16°`) and `|v| ~ 0.96–1.00`, popping the disc over the dog's catch height and past the scoring zone (vanilla launches at `vy = +0.04..+0.05` and `|v| = 0.64–0.75 u/frame`).
- **Fixes (`src/runtime/src/vr/wsr_vr_policy.cpp`):**
  - Removed `player + 288..296` write from `WsrFldPlayerAim_805d5f90` (keeping `*(player + 280)`).
  - Scaled & clamped launch pitch to `[-0.02, +0.10] rad` (`atan2(chord.y, horiz) * 0.35 + 0.04`) and speed to `[0.42, 0.85] u/frame`.
  - Added diagnostic `WsrFldDogChase_805d55a0` (`0x805D55A0`) logging `[wsr-vr] fld dog-chase` with the `body` pose/velocity seen when the dog starts chasing.
- **Verification:** `tools\claude_build.cmd` passed (`CLAUDE_BUILD_DONE exit=0`, `ALIVE_AT_10S=True`, `EXE_SIZE=106103296`). Awaiting PCVR playtest.

### 2026-12-19 · Run base_1797713757 (Frisbee Dog): fixed speed/pitch saturation, deadzoned involuntary bank, synced `*(phys + 20)`
- **Log findings (`base_1797713757_pid301932\console.log`):**
  - All 4 throws hit the `0.85 u/frame` speed cap (`vrSpinY=0.54` vs vanilla `|v|=0.68`, `gameSpinY=0.30–0.43`) and `+0.10 rad` pitch cap (`vrVel.y=0.08`), causing the disc to climb and sail too far.
  - All 4 throws had `discY.x = +0.16..+0.46` (`10°–27°` left tilt) from the natural right-hand controller grip angle; since `func_805E66D4.cpp` applies lift strictly along `+discY`, this yanked every throw sharply sideways.
  - `WsrFldDogChase_805d55a0` confirmed the dog-chase trigger received our exact `vrPos` and `vrVel`.
- **Fixes (`src/runtime/src/vr/wsr_vr_policy.cpp`):**
  - `WsrFldDiskHeld_805e77d4`: softened pitch (`atan2(chord.y, horiz) * 0.25 + 0.015`, clamped `[-0.02, +0.12] rad`) and speed (`0.32 + (swingMps - 1.2) * 0.048`, clamped `[0.32, 0.78] u/frame`), saving `releaseSwingMps` in `FldRig`.
  - `WsrFldDiskLaunch_805e7a38`: clamped `targetSp` to `[0.32, 0.78] u/frame` and `spinMag` to `[0.20, 0.50] rad/frame`; replaced raw `discY` tilt clamping with a `0.18` (~10°) deadzone around level on `rawBank = dot(rawY, side)` (excess scaled by `0.45`, clamped `[-0.22, +0.22]`); synced `*(phys + 20) + 0..44` (collision/sweep transform copied in `func_805E7008.cpp` lines 88–149); added `swingMps`, `rawBank`, and `gameDiscY` to `[wsr-vr] fld launch`.
  - `FldObservePosture`: added TEMP `[wsr-vr] fld fly` trace every 15 frames (first 3 throws, up to 180 frames) to record the flight arc.
- **Verification:** `tools\claude_build.cmd` passed (`CLAUDE_BUILD_DONE exit=0`, `ALIVE_AT_10S=True`, `EXE_SIZE=106104320`). Awaiting PCVR playtest.

### 2026-12-19 · Run base_1797714799 (Frisbee Dog): fixed `DiskPhysics` `RotZ(180°)` (`-Y`-down) convention
- **Root cause (`main.dol`, `func_805E77D4.cpp`, `func_805E7A38.cpp`, `func_805E8E98.cpp`, `func_805E66D4.cpp`):**
  - `*(r2 + 25240)` = `128.0` FIdx (`180°`). `func_805E77D4` rotates `disk + 84..116` by `RotZ(180°)` so `DiskPhysics` (`body + 28..60`) has `row1` (`bodyY`) pointing **downward (`-up`)**.
  - `func_805E8E98` applies `RotX(180°)` in State 2 (flight) to flip `body`'s `-Y` back to `+Y` up for rendering `WS2_fld_disk`, and `func_805E66D4` applies lift as `-|spin| * (+coeff) * bodyY` (pointing `+up` only when `bodyY = -up`).
  - Writing `+up` into `bodyY` made the disc render upside down in flight and receive downward lift (dropping into the sand in ~90 frames in `base_1797714799`).
- **Fixes (`src/runtime/src/vr/wsr_vr_policy.cpp`):**
  - `WsrFldDiskHeld_805e77d4`: writes `RotZ(180°)`-rotated basis (`-col0, -col1, +col2`) into `disk + 84..116`.
  - `WsrFldDiskLaunch_805e7a38`: converts upright `(discX, discY, discZ)` to `(bodyX, bodyY, bodyZ) = (-discX, -discY, +discZ)` and writes it into `body + 28..60`, `body + 64..72` (`bodyY * spinY`), `*(phys + 20) + 12..44`, `disk + 320..352`, and `disk + 272..304` (`-bodyZ, -bodyY, -bodyX`).
- **Verification:** `tools\claude_build.cmd` passed (`CLAUDE_BUILD_DONE exit=0`, `ALIVE_AT_10S=True`, `EXE_SIZE=106104320`). Awaiting PCVR playtest.

### 2026-12-19 · Run base_1797715577 (Frisbee Dog): removed heavy stabilization for direct 1:1 vanilla-style flight
- **Log findings (`base_1797715577_pid80832\console.log`):**
  - The `-Y`-down fix worked (disc glides cleanly right-side up), but the `0.18` bank deadzone + `0.45×` scaling flattened `discY` to `(±0.02, 1.00, -0.07)` on every throw, the `65/35` head-aim blend pulled horizontal aim, and `0.25×` pitch scaling clamped `vy` to `0.04..0.07` (user: *"too much stabilization. Make it feel more like vanilla WSR"*).
- **Fixes (`src/runtime/src/vr/wsr_vr_policy.cpp`):**
  - `WsrFldDiskHeld_805e77d4`: raised `instVel` cap `140 -> 180 u/s` (`18 m/s`), shortened stroke-chord window `65 ms -> 40 ms` (min `20 ms`), removed the `65/35` head-aim blend (pure `chordH` with `aimFwd` fallback), widened pitch (`atan2(chord.y, horiz) * 0.75`, clamped `[-0.25, +0.35] rad`), and mapped speed to `[0.25, 0.85] u/frame` (`0.25 + swingMps * 0.045`).
  - `WsrFldDiskLaunch_805e7a38`: clamped `targetSp` to `[0.25, 0.85] u/frame` and `spinMag` to `[0.16, 0.55] rad/frame`; replaced the deadzoned/scaled bank with the controller's real 3D normal `discY = {basis[1], basis[5], basis[9]}` (clamping only extreme tilt > 50° via `discY.y >= 0.64`) without projecting `discY` perpendicular to `discZ`, preserving natural curve and angle-of-attack aerodynamics.
- **Verification:** `tools\claude_build.cmd` passed (`CLAUDE_BUILD_DONE exit=0`, `ALIVE_AT_10S=True`, `EXE_SIZE=106104320`). Awaiting PCVR playtest.

### 2026-12-19 · Frisbee Dog (`sceneId == 7`): gentle throw assist, intro camera lock, RP cull frustum, reach-to-dog pickup & 3D `"GRAB"` callout
- **Gentle throw assist (`src/runtime/src/vr/wsr_vr_policy.cpp`):**
  - `WsrFldDiskHeld_805e77d4`: blended `15%` head aim into `chordH` (`85/15`), softened pitch (`atan2(chord.y, horiz) * 0.55 + 0.01`, clamped `[-0.15, +0.25] rad`), and mapped speed to `[0.28, 0.82] u/frame` (`0.28 + swingMps * 0.042`).
  - `WsrFldDiskLaunch_805e7a38`: clamped `targetSp` to `[0.28, 0.82] u/frame` and `spinMag` to `[0.18, 0.52] rad/frame`; blended `discY` `25%` toward level `(0,1,0)` and clamped extreme tilt (`discY.y >= 0.707`, `<= 45°`).
- **Intro cinematic removal (`MkwVRFirstPersonGetAnchor`, `src/runtime/src/vr/wsr_vr_policy.cpp`):**
  - Locks `g_fld.stancePos` at `{0, 5, 0}` facing `+Z` (`yaw = pi`) immediately when `sceneId == 7` has `last_scene_view_valid`, ignoring the `(0, 5, 15)` intro cutscene Mii posture (`avatarPos.z < 6.0f && |avatarPos.x| < 10.0f` filter).
- **RP culling fix (`WsrVRHeadCullView`, `src/runtime/src/vr/wsr_vr_policy.cpp`):**
  - Added `headScene != 7` to the `WsrVRHeadCullView` allow-list so `WsrRpCullFrustumBuild_802a979c` (`0x802A979C`) builds the RP cull frustum from the tracked headset instead of the flat game camera.
- **Reach-to-dog pickup & 3D callout (`src/runtime/include/vr/wsr_vr_scene.h`, `src/runtime/src/resort_wiimote_kbm.cpp`, `src/runtime/src/vr/wsr_vr_policy.cpp`):**
  - `WsrFldBbtnDraw_805cd6c0` (`0x805CD6C0`, `65205_fldBbtnText` vtable `+104` Draw): suppresses the floating `"Press B to hold the Frisbee"` 2D prompt in VR scene `7`.
  - `FldObservePosture` tracks `WS2_fld_dog_model` (`g_fld.dogPos`); `WsrFldPlayerAim_805d5f90` checks right-hand reach in `Disk` State `0` (`<= 0.65 m` of `discPos` or `<= 0.75 m` of `dogPos + 0.45 m` up) and gates `B` (`kBtnB`) via `WsrVRFldBlockPickupB()` (`resort_wiimote_kbm.cpp`).
  - `FldPublishDogCalloutLocked`: renders a billboarded, gently bobbing 3D `"GRAB"` pill + downward chevron above the dog via `aurora_set_stereo_guide_ribbons(0u, ..., AURORA_GUIDE_TUBE | AURORA_GUIDE_ON_TOP)` (cyan while out of reach, green when hand is in range).
- **Verification:** `tools\claude_build.cmd` passed (`CLAUDE_BUILD_DONE exit=0`, `ALIVE_AT_10S=True`, `EXE_SIZE=106108416`). Awaiting PCVR playtest.

### 2026-12-19 · Run base_1797717301 (Frisbee Dog): authoritative `0x802A6418` pickup visibility, point-at-dog cone, and mockup `RT` speech-bubble callout
- **Log & code findings (`base_1797717301_pid97360\console.log`):**
  - `WsrFldPlayerAim_805d5f90` only gated `diskState == 0` inside `0x805D5F90`, whereas `65205_fldBbtnText` (`0x805CD6C0` calling `0x802A6418` `IsVisible()`) is the game's authoritative pickup-prompt state. `WS2_fld_dog_model` is a skinned model whose root matrix can sit at `(0,0,0)`, while `WS2_fld_disk` sits rigidly at the dog's mouth when waiting for pickup.
- **Fixes (`src/runtime/src/vr/wsr_vr_policy.cpp`):**
  - `WsrFldBbtnDraw_805cd6c0` (`0x805CD6C0`): calls `MKW_GUEST_FUNC(802A6418)(ctx)` to read `visible`, suppresses `0x80277AC8`, targets `WS2_fld_disk` (`pickupTargetPos`), and gates `B` (`g_fldBlockPickupB`) on pointing the right controller in the general direction of the dog (`dot >= 0.68`, ~47° cone) or reaching within `0.65 m`.
  - `FldPublishDogCalloutLocked`: renders a billboarded 3D `RT` trigger icon inside a white-backed sky-blue circular speech bubble with downward pointer tail above `pickupTargetPos` (Channel `0u` white circle backdrop, Channel `1u` sky-blue/green bubble + black trigger silhouette + `RT` strokes, `AURORA_GUIDE_TUBE | AURORA_GUIDE_ON_TOP`).
- **Verification:** `tools\claude_build.cmd` passed (`CLAUDE_BUILD_DONE exit=0`, `ALIVE_AT_10S=True`, `EXE_SIZE=106112000`). Awaiting PCVR playtest.

### 2026-12-19 · Run base_1797718159 (Frisbee Dog): Round 2+ pickup fix + flat PNG `RT` callout quad (`aurora_set_stereo_callout_quad`)
- **Log findings (`base_1797718159_pid409240\console.log`):**
  - Round 1 launched and tracked cleanly (`fld launch` / `fld dog-chase` / `fld fly` + `pickup-prompt target=(-17.12,0.54,22.75)`), but on Round 2 (`line 1025: fld held-tick disk=0x80D048E8 grip=0`) `0x805E77D4` ticked while `fr.diskHeld` was stale or `grip=0`, overwriting `disk + 72..116`. Also, primitive 3D guide tubes looked rough compared to a flat 2D sprite.
- **Flat PNG callout assets & Aurora quad renderer:**
  - `tools/gen_vr_callouts.py`: generates two 256×256 antialiased RGBA PNGs (`src/runtime/assets/vr_callouts/fld_pickup_rt.png` and `fld_pickup_rt_active.png`, copied to `build/out/UserData/vr_callouts/`) matching the mockup (sky-blue / green speech bubble with pointer tail, white interior, dark trigger silhouette + `RT`).
  - `aurora_set_stereo_callout_quad` (`src/aurora-main/include/aurora/aurora.h`, `aurora.cpp`, `stereo_overlay.hpp`, `stereo_overlay.cpp`): loads & caches PNGs via `aurora::gfx::png::load_png_file` (falling back to `aurora::g_config.userPath`), premultiplies alpha, and composites a seat-space textured 3D quad in `composite_immersive`.
- **Round 2+ pickup fix (`src/runtime/src/vr/wsr_vr_policy.cpp`):**
  - `WsrFldBbtnDraw_805cd6c0`: removed `!diskHeld` guard so `visible` from `0x802A6418` always activates `waitingPickup`, clears `diskHeld`, and updates `g_fldBlockPickupB`.
  - `WsrFldDiskHeld_805e77d4`: returns early without overwriting `disk + 72..116` when `promptWaiting || (!gripHeld && !fr.diskHeld)`, and clears `diskHeld` on a gentle grip release without throwing.
  - `FldPublishDogCalloutLocked`: publishes the billboarded 3D quad via `aurora_set_stereo_callout_quad(..., 0.14f, 0.14f, "vr_callouts/fld_pickup_rt*.png")`.
- **Verification:** `tools\claude_build.cmd` passed (`CLAUDE_BUILD_DONE exit=0`, `ALIVE_AT_10S=True`, `EXE_SIZE=106116608`). Awaiting PCVR playtest.

### 2026-12-19 · Run base_1797719718 (Frisbee Dog): fix inverted `0x802A6418` (`IsHidden()`) polarity & Round 2 pickup handoff
- **Root cause (`func_805CD6C0.cpp` & `func_802A6418.cpp`):**
  - `func_805CD6C0` calls `0x802A6418` (`IsHidden()`) and branches past `0x80277AC8` (`Layout::Draw`) when `r3 != 0` (`(cr & 0x20000000u) == 0`). Thus `r3 == 0` means **visible** and `r3 != 0` means **hidden**.
  - `WsrFldBbtnDraw_805cd6c0` previously used `visible = (ctx->gpr[3] != 0u)` (inverted), hiding the callout and blocking `B` whenever the pickup prompt was actually active, and activating `waitingPickup` whenever it was hidden. Also `WS2_fld_disk_white` at `(0,0,0)` overwrote `g_fld.discPos` via `strncmp(..., "WS2_fld_disk", 12)`.
- **Fixes (`src/runtime/src/vr/wsr_vr_policy.cpp`):**
  - `WsrFldBbtnDraw_805cd6c0`: inverted `visible` to `(hiddenRes == 0u)`, guarded `waitingPickup` with `!diskHeld` so the post-pickup `out` fade cannot clear an active hold, targeted `dogPos + 0.35f * upm` (`dot >= 0.60f`), and added compact `[wsr-vr] fld bbtn` state-transition logging.
  - `WsrFldDiskHeld_805e77d4`: removed the `promptWaiting` block so pulling the trigger grabs the disc immediately without fighting the `out` fade animation, while still returning early when `!gripHeld && !fr.diskHeld`.
  - `FldObservePosture`: restricted `fr.hasDisc`/`fr.discMdl`/`fr.discPos` updates to exact `std::strcmp(name, "WS2_fld_disk") == 0`.

### 2026-12-19 · Run base_1797720858 (Frisbee Dog): drive pickup & `RT` callout from `FldPlayer` State 2 (`0x805D62B0`) + centered KPAD IR override
- **Root cause (`base_1797720858_pid312260\console.log`, `func_805D62B0.cpp`, `resort_wiimote_kbm.cpp`):**
  - `65205_fldBbtnText` (`0x805CD6C0`) stayed in `hidden=0 state=2/10` even after picking up and throwing the disc, leaving the `RT` callout stuck above the dog. Meanwhile, `FldPlayer` State 2 (`0x805D62B0`, state table `0x806EAC5C`) runs **only** while waiting for pickup.
  - Frisbee Dog requires a valid KPAD IR pointer (`dpdValid != 0`) before accepting `B` for pickup; in VR (`resort_wiimote_kbm.cpp`), `pointerValid` was only true when aiming at the floating 2D virtual screen, forcing the player to aim at the menu to pick up the frisbee.
- **Fixes (`src/runtime/include/vr/wsr_vr_scene.h`, `src/runtime/src/vr/wsr_vr_policy.cpp`, `src/runtime/src/resort_wiimote_kbm.cpp`):**
  - `WsrFldBbtnDraw_805cd6c0` (`0x805CD6C0`): simplified to suppress the 2D `"Press B to hold the Frisbee"` layout in VR scene `7`.
  - `WsrFldPlayerWaitPickup_805d62b0` (`0x805D62B0`): drives `waitingPickup` (`<= 2` frame staleness in `FldPublishDogCalloutLocked`), `g_fldBlockPickupB` (`!pointingAtDog`), and `g_fldForceCenterPtr` (`pointingAtDog`) directly from `FldPlayer` State 2.
  - `WsrVRFldPickupAimOverride()`: when true in scene `7`, `resort_wiimote_kbm.cpp` overrides `pointerValid = true`, `posX = 0.0`, `posY = 0.0` so `RT` (`kBtnB`) picks up the frisbee while pointing at the dog without aiming at the menu.

### 2026-12-19 · Run base_1797721885 (Frisbee Dog): fix Round 2 deadlock by unhooking `0x805CD6C0` (`Layout::Calc`) & hiding `N_BbtnText_00` in `0x801976B0`
- **Root cause (`func_805CD6C0.cpp`, `func_80277AC8.cpp`, `func_8026F838.cpp`, `65205_fldBbtnText.brlyt`):**
  - `0x805CD6C0` is **`Layout::Calc()`** (called from `0x805CD5FC`), which calls `0x80277AC8` -> `0x8026F838` (animation frame advance) + `0x8025D47C` (`Layout::Animate` / `CalculateMtx`), **not** `Layout::Draw()`. Skipping `0x805CD6C0` froze `65205_fldBbtnText`'s `in`/`keyDecide`/`out` animations at frame 0, deadlocking the Round 1 -> Round 2 transition.
- **Fixes (`src/runtime/src/vr/wsr_vr_policy.cpp`):**
  - Removed `WsrFldBbtnDraw_805cd6c0` (`0x805CD6C0`) completely so `Layout::Calc()` runs unmodified.
  - Hid `N_BbtnText_00` purely at draw time in `WsrGolfLytPaneDraw_801976b0` (`0x801976B0`, `nw4r::lyt::Pane::Draw`) when `sceneId == 7`.
  - Relaxed `WsrFldPlayerWaitPickup_805d62b0` pointing cone threshold from `dot >= 0.60f` to `dot >= 0.45f` (~63° half-angle).

### 2026-12-19 · Run base_1797722943 (Frisbee Dog): overhaul 6DoF throwing physics & Round 7 callout fallback
- **Root cause (`build/out/UserData/Logs/base_1797722943_pid401320/console.log`, `src/runtime/src/vr/wsr_vr_policy.cpp`):**
  - `WsrFldDiskHeld_805e77d4` (`0x805E77D4`) tracked `discPos` (`-0.11 m` in front of the grip) so wrist rotation whipped the tip sideways, and picked `bestIdx` by peak total speed with only 15% `aimFwd` blend, producing `-43°` to `+54°` lateral scatter on throws.
  - `WsrFldDiskLaunch_805e7a38` (`0x805E7A38`) kept 75% of the controller's raw `basis[1,5,9]` up-axis (natural ~20° nose-up grip tilt -> `discY.z = -0.15..-0.43`) and clamped speed up to `0.82` u/frame (vs vanilla `0.40..0.72`), causing discs to stall/skyrocket (`y=25, z=181`).
  - Round 7 (`disk=0x80D048E8`) entered `Disk` State 1 (`0x805E77D4`) without `FldPlayer` State 2 (`0x805D62B0`) running first, so the `RT` callout never appeared, and a gentle release (`sp < 1.0 * upm`) reset `fr.diskHeld = false`.
- **Fixes (`src/runtime/src/vr/wsr_vr_policy.cpp`):**
  - `FldComputeHandDiscWorld`: added optional `outHandPos` to return the grip center before the `-0.11 * upm` Z offset.
  - `WsrFldDiskHeld_805e77d4`:
    - When `!gripHeld && !fr.diskHeld` and `fr.hasDog || fr.hasDisc`, keeps `waitingPickup = true` / `handNearDog = true` so the `RT` callout still appears even if `Disk` State 1 starts without `0x805D62B0` (Round 7).
    - Tracks `handPos` (grip center) for `instVel` (clamped at `120.0f` u/s) and the `~55 ms` stroke chord.
    - Selects `bestIdx` by peak **forward-projected speed** along `aimFwd` (`vFwd >= 0.4 * upm` over `0.14 s`) with 3-tap velocity smoothing, lowers throw threshold to `0.75 * upm`, damps & clamps release yaw relative to `aimFwd` (`deltaYaw * 0.55`, clamped `[-0.48, +0.48]` rad), clamps pitch (`[-0.06, +0.16]` rad), and maps grip speed to vanilla `launchSp` (`0.30..0.72`).
    - Smooths `yawRate` across `bestIdx`/`bestIdx+1` and defaults `releaseSpinY = +1.0f` unless `|avgYawRate| >= 1.5` and negative.
  - `WsrFldDiskLaunch_805e7a38`: clamps `targetSp` to `0.30..0.72`, aligns `discZ` to `launchVel` with zero AoA pitch from the controller grip, and extracts only the damped roll/bank angle (`rawBank * 0.55`, clamped `[-0.42, +0.42]` rad) around `discZ` to build `discY`.

### 2026-12-19 · Run base_1797731481 (Frisbee Dog power boost & Frisbee Golf `scene 15` first-person VR bring-up)
- **Frisbee Dog (`scene 7`, `src/runtime/src/vr/wsr_vr_policy.cpp`):**
  - Raised `launchSp` in `WsrFldDiskHeld_805e77d4` to `clamp(0.30f + swingMps * 0.072f, 0.32f, 0.88f)`, `targetSp` clamp in `WsrFldDiskLaunch_805e7a38` to `0.32..0.88`, and `spinMag` cap to `0.58f`.
- **Frisbee Golf (`scene 15`, `DglScene`, `src/runtime/src/vr/wsr_vr_policy.cpp`):**
  - Added `DglState g_dgl` (reset on `WsrVRSetSceneId`), `DglObservePosture` (`WS2_ava*` tracking, body hiding, and `dgl-census` logging), `WsrVRShouldSkipRflHead` support (`rflScene == 15`), `HeadRigLocked` (`sceneId == 15`), `ComputeFirstPersonAnchorLocked` (`sceneId == 15` Mii-anchored stance with `kRelockDist = 0.5f`, `kRelockYawRad = 0.14f`, `400 ms` settle), `IsGolfLayoutView` / `WsrVRObserveProjection` (`dgl-pass`), `WsrVRObserveViewport` (`dgl` PIP/bake exclusion), `WsrVRBeginFrame` subview publishing, and lightweight `scene 15` probe logs in `WsrFldDiskHeld_805e77d4` (`0x805E77D4`) and `WsrFldDiskLaunch_805e7a38` (`0x805E7A38`).

### 2026-12-19 · Run base_1797732152 (Frisbee Dog stability/power + Frisbee Golf `scene 15` 6DoF disc & Holo GPS Watch)
- **Frisbee Dog (`scene 7`, `src/runtime/src/vr/wsr_vr_policy.cpp`):**
  - Tightened release yaw damping (`outYaw = clamp(deltaYaw * 0.42f, -0.42f, 0.42f)`), raised `launchSp` / `targetSp` to `0.36..0.96` (`0.34f + swingMps * 0.080f`), raised `spinMag` to `clamp(targetSp * spinPerSpeed * 1.10f, 0.22f, 0.62f)`, and tightened bank damping (`bank = clamp(rawBank * 0.35f, -0.26f, 0.26f)`).
  - Removed temporary `scene 15` probe logs from `WsrFldDiskHeld_805e77d4` / `WsrFldDiskLaunch_805e7a38`.
- **Frisbee Golf (`scene 15`, `DglScene`, `src/runtime/src/vr/wsr_vr_policy.cpp`):**
  - Enabled the left-wrist Holo GPS Watch (`GolfPublishWatchLocked(immersive)` + `g_golfHideHudBar` in `WsrVRBeginFrame`, plus `dglBake` `-width` / `dglWatchPiece` `+width` viewport exclusion in `WsrVRObserveViewport`).
  - Added 1:1 6DoF disc holding (`WsrDglDiskHeld_80207ee4` at `0x80207EE4`, verified `func_80207EE4.cpp` `disk +84..92` pos and `+96..128` transposed `RotZ(180°)` matrix; `DglObservePosture` posing `WS2_dgl_disk*` / `WS2_fld_disk*`) and 6DoF throwing (`WsrDglDiskLaunch_80208260` at `0x80208260`, verified `func_80208260.cpp` `disk +476 -> phys +16 -> body`, `disk +8 -> diskType`, `0x806B7338 + diskType * 140 + 76 -> spinPerSpeed`, `disk +292..324 -> (-bodyZ, -bodyY, -bodyX)`), with `0x80345AD8` State 2 fallback (`disk +24 = 2`, `disk +33..34 = 1`) if `DglDisk` stays in State 1 after grip release.

### 2026-12-19 · Run base_1797733858 (Frisbee Golf `scene 15`): skip practice, clear `gameMiss` (`disk + 80`), fix map HUD exclusion
- **Root causes (`build/out/UserData/Logs/base_1797733858_pid568940/console.log`, `func_80208260.cpp`, `wsr_vr_policy.cpp`):**
  - `WsrGolfPracticeFlag_803fa648` (`0x803FA648`) only cleared `playerMgr + 2216` in `sceneId == 14`, leaving practice active in Frisbee Golf (`sceneId == 15`).
  - `WsrVRObserveViewport`'s `dglBake` filled all 4 `g_policy.subviews` slots with `(0,0)` offscreen bakes (`128x128`, `256x256`, `400x400`, `64x64`), preventing the `(432,168 145x250)` hole map viewport from getting a subview slot and leaving part of the map on the HUD.
  - `WsrDglDiskLaunch_80208260` (`0x80208260`) left `DglDisk`'s `gameMiss` byte (`disk + 80`, verified `func_80208260.cpp` lines 2878–2899) set, triggering the `"Press B to take the disc..."` messed-up-throw popup after throwing.
- **Fixes (`src/runtime/src/vr/wsr_vr_policy.cpp`):**
  - Extended `WsrGolfPracticeFlag_803fa648` (`0x803FA648`) to `sceneId == 15`.
  - Cleared `disk + 80` in `WsrDglDiskLaunch_80208260` (`0x80208260`).
  - Removed `dglBake`/`dglWatchPiece` from `WsrVRObserveViewport` so `sceneId == 15` uses the exact same watch-piece exclusion as Golf (`sceneId == 14`).

### 2026-12-19 · Run base_1797735927 (Frisbee Golf `scene 15`): Holo GPS watch persistence, vanilla-ish per-disc throws + `±20°` corridor lines
- **Holo GPS Watch (`src/aurora-main/lib/stereo_overlay.hpp`, `src/aurora-main/lib/stereo_overlay.cpp`, `src/aurora-main/lib/aurora.cpp`, `src/runtime/src/vr/wsr_vr_policy.cpp`):**
  - `set_watch_sections`: merges non-empty sections `0..2` instead of overwriting with empty sections when layout panes hide (e.g., while selecting disc type).
  - Added `has_watch_sections()` and updated `aurora.cpp` to prime `gfx::render_watch` whenever `!has_watch_sections()` so the map texture is populated before the watch is raised.
  - Slightly relaxed `GolfPublishWatchLocked` raise threshold in `sceneId == 15` (`0.55f` vs `0.45f` in Golf `sceneId == 14`).
- **Frisbee Golf throws & ground corridor (`src/runtime/src/vr/wsr_vr_policy.cpp`):**
  - Added `DglState::aimYaw` (live Mii fairway aim), `DglState::inFlight`, `DglUpdateGroundProfile()` (terrain queries via `0x803EF93C`), and `DglPublishAimCorridorLocked()` rendering two terrain-projected dashed target lines at `±20°` (`kHalfAngleRad = 0.34906585f`) on `aurora_set_stereo_guide_ribbons` channel `0` (`1.0..15.0 m`).
  - Added `DglComputeReleaseFromHistoryLocked()`: clamps release yaw strictly to `±20°` around `dr.aimYaw` (so throws can never go sideways or backwards), applies vanilla-ish per-disc-type speed ranges (`0.38..0.96` Driver, `0.30..0.74` Midrange, `0.22..0.60` Putter), and runs on both `pending == 1` (`0x80207EE4`) and `pending == 0` (`0x80208260`) launches.

### 2026-12-20 · Run base_1797736970 (Frisbee Golf `scene 15`): skip practice (`0x80200A78`) & fix non-vanilla hyzer curve
- **Root causes (`build/out/UserData/Logs/base_1797736970_pid581476/console.log`, `func_80200A78.cpp`, `func_80200AC0.cpp`, `func_80224C94.cpp`):**
  - `WsrGolfPracticeFlag_803fa648` (`0x803FA648`) is Golf-only and did not fire in Frisbee Golf (`scene 15`); `DglScene` uses its own twin practice-on setter `func_80200A78(playerMgr, r4)`, which writes `playerMgr + 1636 = (r4 != 0) || func_80200AC0(playerMgr) != 0`.
  - Natural VR controller grip tilt produced `rawBank` between `-0.62` and `-1.44 rad` on nearly every throw, saturating `bank = clamp(rawBank * 0.35f, -0.26f, 0.26f)` at `-0.26 rad` (`-15°` hyzer) and causing excessive non-vanilla curve.
- **Fixes (`src/runtime/src/vr/wsr_vr_policy.cpp`):**
  - Added `WsrDglPracticeFlag_80200a78` (`0x80200A78`, PAL `RZTP01`, `DglPlayerMgr + 1636`): calls `MKW_GUEST_FUNC(80200A78)(ctx)` then clears `pm + 1636` to `0` in VR `sceneId == 15`. Reverted `sceneId == 15` from `WsrGolfPracticeFlag_803fa648`.
  - Updated `WsrDglDiskLaunch_80208260` (`0x80208260`) to apply a `0.30 rad` bank deadzone and gentler scaling (`bank = clamp(bankAdj * 0.14f, -0.14f, 0.14f)`), and logged `bank=%.2f` alongside `rawBank=%.2f` in `dgl launch`.

### 2026-12-20 · Run base_1797738581 (Golf `scene 14` & Frisbee Golf `scene 15`): fix pre-teleport flat flash & enable `scene 15` RP cull view
- **Root causes (`build/out/UserData/Logs/base_1797738581_pid457028/console.log`, `src/runtime/src/vr/wsr_vr_policy.cpp`):**
  - During the shot/hole transition fade right before teleporting, Golf (`14`) and Frisbee Golf (`15`) omit 3D perspective for 5–7 guest frames (`scene-frame=6577..6581`, `8941..8943`, `frames immersive=41 screen=3`), exhausting `perspective_hold_frames = 3u` and briefly dropping `SelectPresentation` into `VirtualScreen` (bumping `safety_generation`).
  - `WsrVRHeadCullView` did not include `headScene == 15`, leaving RP-level cull frustums on the game camera rather than the tracked headset view.
- **Fixes (`src/runtime/src/vr/wsr_vr_policy.cpp`):**
  - Raised `perspective_hold_frames` to `15u` when `sceneId == 14 || sceneId == 15` in `MkwVRFirstPersonCommit`.
  - Added `headScene != 15` to the `WsrVRHeadCullView` allow-list (with `IsGolfLayoutView(v)` guard for `headScene == 14 || headScene == 15`).

### 2026-12-20 · Run base_1797740115 (Golf `14` & Frisbee Golf `15`): pre-teleport flat flash, watch staleness/clipping, `Shot #` / `Throw #`, vertical disc throws
- **Root causes (`build/out/UserData/Logs/base_1797740115_pid445988/console.log`):**
  - During the pre-teleport transition fade (`scene-frame=7055..7059`, `11441..11445`), the `400x400` offscreen sun shadow bake still set `saw_split_perspective = true`, so `forceFlatSplit` became `true` when `saw_main_perspective == false` and zeroed `perspective_hold_frames = 0u`, bypassing the `15u` hold and flashing `VirtualScreen`.
  - `aurora.cpp` only ran `gfx::render_watch` when `watch_raised() || !has_watch_sections()`, leaving the watch showing Hole 2 on Hole 3 Shot 1 until the wrist was raised on a frame with fresh watch draws.
  - Mid-slide `N_holePin_00` text animations clipped against the screen edge (`"Hol" / "38"`), overwriting `render_watch` sections `0..1`.
  - `WsrDglDiskLaunch_80208260` clamped `bank` to `±0.14 rad`, snapping vertical frisbee throws flat immediately on release.
- **Fixes:**
  - `src/runtime/src/vr/wsr_vr_policy.cpp` (`MkwVRFirstPersonCommit`): excluded `sceneId == 14 || sceneId == 15` from `forceFlatSplit` so `perspective_hold_frames = 15u` holds `ImmersiveRace` across the fade.
  - `src/aurora-main/lib/aurora.cpp` (`2924`): removed the `watch_raised() || !has_watch_sections()` gate so `gfx::render_watch` keeps the watch texture current every immersive frame with watch draws.
  - `src/aurora-main/lib/gfx/common.cpp` (`render_watch`): skipped updating text sections `0..1` when their bounding box is clipped against the left/right display edges.
  - `src/runtime/src/vr/wsr_vr_policy.cpp` (`WsrGolfLytPaneDraw_801976b0`): prefixed `T_pin_00` (`nw4r::lyt::TextBox` `+216` `mTextBuf`, `+252` `mTextBufBytes`, `+254` `mTextLen`, verified in `func_8019AC10.cpp`) with `"Shot N - "` (Golf `*(*(0x806F5B08)+1636)+192`) or `"Throw N - "` (Frisbee Golf `*(*(r13-13712)+1460)+164`) when rendering `AURORA_WATCH_TAG_LINE2`, restoring the original buffer immediately afterward.
  - `src/runtime/src/vr/wsr_vr_policy.cpp` (`WsrDglDiskLaunch_80208260`): replaced the `±0.14 rad` bank clamp with a soft-knee curve (`0` inside `±0.25 rad`, gentle `0.18x` up to `0.70 rad`, quadratic ramp up to `±1.45 rad` for vertical throws).

### 2026-12-20 · Holo GPS watch 3rd line (`AURORA_WATCH_TAG_LINE3`) & map-clipping guard
- **Fixes:**
  - `src/aurora-main/include/aurora/aurora.h`: added `AURORA_WATCH_TAG_LINE3 = 4u`.
  - `src/aurora-main/lib/gfx/common.cpp` (`watch_section`, `render_watch`): mapped `AURORA_WATCH_TAG_LINE3` to watch section slot `3`, kept `g_watchTargets[3]` alive when `g_watchShotView` is off, and skipped updating map section `2` when `b` is partial/clipped (`< 100x150` layout units or touching left/right display edges) so mid-slide frames never blank the watch map.
  - `src/aurora-main/lib/stereo_overlay.cpp` (`render_watch`, `set_watch_sections`): stacked sections in `{0, 1, 3, 2}` order (Hole/Par, Shot/Throw #, Distance, Map) with `kLineGap` between text lines, and merged all 4 non-empty views.
  - `src/runtime/src/vr/wsr_vr_policy.cpp` (`WsrGolfLytPaneDraw_801976b0`): draws `"Shot N"` / `"Throw N"` on Line 2 (`AURORA_WATCH_TAG_LINE2`) and the unmodified distance (`T_pin_00`) on Line 3 (`AURORA_WATCH_TAG_LINE3`) to avoid Line 2 text overflow.

### 2026-12-20 · Frisbee Golf (`scene 15`): GX `depthCompare && depthUpdate` fix for beacon cutouts & Disc Select watch sync (`0x8022B098`)
- **Fixes:**
  - `src/aurora-main/lib/gx/gx.cpp` (`1706`): changed `.depthWriteEnabled` from `config.depthUpdate` to `config.depthCompare && config.depthUpdate` (matching Wii GX hardware `GXSetZMode`, where `compare_enable = GX_FALSE` disables both depth test and depth write), plus a 16-hit diagnostic log `[gx] depthUpdate suppressed because depthCompare=false` to confirm draws hitting this path (e.g. rotated-square cutouts over `WS2_dgl_goalarea`).
  - `src/runtime/src/vr/wsr_vr_policy.cpp` (`WsrDglDiskSelectOpen_8022b098` at `0x8022B098`, verified against `func_8022B098.cpp`, `func_8022AECC.cpp`, and `func_8022A6D8.cpp`): in VR `sceneId == 15`, also invokes `0x8041C87C`, `0x8022A6D8`, `*(shotInfoLyt + 279) = 1`, and `0x8041CA70(shotInfoLyt, 1)` when Disc Select opens so the Holo GPS watch map and Hole/Par/Distance/Wind stats stay updated and visible during disc selection.

### 2026-12-20 · Run base_1797743514 (Frisbee Golf `scene 15`): gate Disc Select throws (`+1479`), unhide 3D map (`0x8021C640`) & confirm GX `depthUpdate` suppression
- **Log & code findings (`build/out/UserData/Logs/base_1797743514_pid267328/console.log`, `func_8021C640.cpp`, `func_80220EA4.cpp`):**
  - `[gx] depthUpdate suppressed because depthCompare=false (blend=1 src=4 dst=1 colorUpd=1 alphaUpd=0)` confirmed additive particle draws were hitting the fixed `depthCompare && depthUpdate` path.
  - `WsrDglDiskHeld_80207ee4` (`0x80207EE4`) was still running while Disc Select was open (`*(DglPlayerMgr + 1479) != 0`), so clicking a disc on the menu could trigger a State 2 invisible-disc throw.
  - `func_8021C640` returned `1` (hidden) during Disc Select because `*(hudMgr + 266) == 0`, preventing `DglMapMgr` from rendering the 3D hole map onto the Holo GPS watch.
- **Fixes (`src/runtime/src/vr/wsr_vr_policy.cpp`):**
  - Gated `WsrDglDiskHeld_80207ee4` (`0x80207EE4`) and `WsrDglDiskLaunch_80208260` (`0x80208260`) on `*(DglPlayerMgr + 1479) != 0`, clearing `releasePending`, `releaseFramesLeft`, `handHistCount`, `prevGripHeld`, and `diskHeld` while Disc Select is open.
  - Added `WsrDglMapHidden_8021c640` (`0x8021C640`): returns `0` in VR `sceneId == 15` when `*(DglPlayerMgr + 1479) != 0` so the live 3D hole map renders onto the Holo GPS watch during Disc Select.

### 2026-12-20 · Run base_1797751670 (Frisbee Golf `scene 15`): fix Disc Select re-open loop & capture live 3D map directly in `render_watch`
- **Root cause (`func_80221E68.cpp` lines 400–467):**
  - `WsrDglDiskSelectOpen_8022b098` (`0x8022B098`) forced `ShotInfoLyt` visible (`*(shotInfoLyt + 208) = 1`) during Disc Select, which caused `func_80221E68` to take its hide-HUD transition / re-open Disc Select right after selecting a disc.
- **Fixes:**
  - `src/runtime/src/vr/wsr_vr_policy.cpp`: removed `WsrDglDiskSelectOpen_8022b098` (`0x8022B098`), while keeping `WsrDglMapHidden_8021c640` (`0x8021C640`) and the `*(DglPlayerMgr + 1479)` Disc Select guards in `WsrDglDiskHeld_80207ee4` / `WsrDglDiskLaunch_80208260`.
  - `src/aurora-main/lib/gfx/common.cpp` (`render_watch`): when `s == 2` (`AURORA_WATCH_TAG_MAP`) has no tagged 2D map frame (`draws[2] == 0`), scans `passes` for any untagged 3D map viewport contained inside `s_lastMapRect` (or `(428, 164, 153x258)` layout units) and renders `g_watchTargets[2]` from it directly without touching `ShotInfoLyt`.


### 2026-12-20 · Run base_1797752290 (Golf `14` & Frisbee Golf `15`): eliminate pre-Shot-1 `VirtualScreen` & fix widescreen watch map fallback
- **Root causes (`build/out/UserData/Logs/base_1797752290_pid113524/console.log`):**
  - Entering `scene 15` (`f=1455`) briefly triggered `immersive-race`, then the 118-frame hole load / intro had no 3D perspective passes, so `perspective_hold_frames` (`15u`) expired at `f=1473` and dropped to `presentation=virtual-screen` for 104 frames (`f=1473..1576`) before Shot 1 loaded at `f=1577`.
  - In 16:9 widescreen, `display` is `893x456` (`unit = 1.0`, `xScale = display.width / 608.f = 1.46875`). The 3D map viewport `(432, 168, 145x250)` is at `x ≈ 634.5..847.5` in source pixels, whereas `render_watch`'s `fallbackRect` used `428.f * unit`, missing the 3D map before `s_lastMapRect` was populated.
  - When the frisbee launches, `DglMapMgr` (`0x8021C640`) immediately hides the 3D map while `ShotInfoLyt` (`draws[2] > 0`) still slides out, causing `render_watch` to overwrite `g_watchTargets[2]` with an empty `kWatchBackground`.
- **Fixes:**
  - `src/runtime/src/vr/wsr_vr_policy.cpp` (`MkwVRFirstPersonCommit`): keep `ImmersiveRace` active whenever `g_policy.perspective_hold_frames > 0u || sceneId == 14 || sceneId == 15` so Golf (`14`) and Frisbee Golf (`15`) never drop to `VirtualScreen` during course loads or transitions (menu scenes `2`/`3` still return to `VirtualScreen` immediately).
  - `src/aurora-main/lib/gfx/common.cpp` (`render_watch`): added `xScale = display.width / 608.f` and `hasMapPassInRect(...)`, scaled `fallbackRect` to `{display.x + 424.f * xScale, display.y + 160.f * unit, 160.f * xScale, 266.f * unit}`, and guarded `s == 2` updates on `hasMapPassInRect(mapRect)` so slide-out frames without a 3D map pass never overwrite the saved watch map.

### 2026-12-20 · Title Screen (`scene 2`) & Game Select (`scene 3`): immersive 3D beach background, tan sphere hands & semi-transparent pointer ray
- **Aurora translucent guide-tube support (`src/aurora-main/include/aurora/aurora.h`, `src/aurora-main/lib/gfx/cockpit.hpp`):**
  - Added `AURORA_GUIDE_TRANSLUCENT` (`8u` / `kGuideTranslucent`) and bumped `kGuideChannels` from `6` to `7`.
  - Updated `guide_ribbons`, `build_geometry`, `make_pipeline`, `ensure_pipelines`, `upload_eye_vertices`, `render`, and `render_multiview` to split translucent vertices after opaque/on-top geometry and draw them with alpha blending (`0.42` alpha), `depthWriteEnabled = false`, and `stencilWriteMask = 0` (so the beam never stencil-masks the 2D HUD).
- **Menu pointer raycast beam (`src/runtime/include/vr/openxr_input.h`, `src/runtime/src/vr/openxr_input.cpp`):**
  - Passed `seat` to `OpenXRInput::PublishWiiRemote`; in `scene 2` and `scene 3`, transforms `aims[1]` into seated space via `driving::SeatFromApp` and publishes a `2.5 mm` radius soft white-cyan (`{0.88, 0.96, 1.0}`) `AURORA_GUIDE_TUBE | AURORA_GUIDE_TRANSLUCENT` beam on channel `6u` from `4.5 cm` in front of the right hand out to the virtual screen hit (`hit.distance_meters`, or `2.0 m` fallback). Clears channel `6u` when withheld or leaving `scene 2`/`3`.
- **Immersive `scene 2` & `scene 3` (`src/runtime/src/vr/wsr_vr_policy.cpp`):**
  - Updated `IsSceneImmersiveAllowed` (`id >= 2`), `WsrVRObserveProjection` (`layoutCam` `(0,0,100)` filter + `camPos`/`fwd` logging for `sceneId >= 2`), and `MkwVRFirstPersonCommit` (`forceFlatSplit` exclusion, `15u` hold, and persistent `ImmersiveRace` for `2`/`3`).
  - Added a `sceneId == 2 || sceneId == 3` branch in `MkwVRFirstPersonGetAnchor`: sets `anchor.cockpit = true`, `units_per_meter = 10.0f`, and levels the horizon (`vVr`) at the game camera's world position and yaw so Wuhu Island / beach renders in full 3D stereo around the floating 2D menu quad.

### 2026-12-20 · Run base_1797755600 (Title `scene 2` & Game Select `scene 3`): disable HUD head-follow, exclude black PIP inset, boost ray & log beach camera
- **Findings (`build/out/UserData/Logs/base_1797755600_pid149160/console.log`, user screenshots):**
  - `scene 2` starts on an aerial flyover camera `(500.00, 2200.00, 11798.00)` before reaching the beach (`scene 3` / Game Select beach).
  - Both `scene 2` and `scene 3` had the immersive HUD head-follow active (`screen.follow = true`), and an unexcluded sub-frame PIP/bake viewport (e.g. `(336,224 272x232)`, `(0,0 256x256)`) drew a black rectangle over the lower center.
- **Fixes:**
  - `src/aurora-main/include/aurora/gfx.h`, `src/aurora-main/lib/aurora.cpp`, `src/aurora-main/lib/gfx/common.hpp`, `src/aurora-main/lib/gfx/common.cpp`: added `aurora_set_stereo_hud_follow(bool enabled)` and `set_stereo_hud_follow` (resets `g_hudFollowPublished` to identity when disabled so the pointer ray aims at the stationary HUD).
  - `src/runtime/src/vr/wsr_vr_policy.cpp` (`WsrVRObserveSceneCreate`): disables HUD head-follow in `scene 2` and `scene 3` (`aurora_set_stereo_hud_follow(id != 2 && id != 3)`).
  - `src/runtime/src/vr/wsr_vr_policy.cpp` (`WsrVRObserveViewport`): extended `fldInset` (`wSign = -1.0f`, viewport-only exclusion) to `insetScene == 2 || insetScene == 3` to eliminate the black rectangle while keeping 2D HUD draws intact.
  - `src/runtime/src/vr/wsr_vr_policy.cpp` (`WsrVRObserveProjection`): added jump-triggered `scn=%d camPos=... fwd=...` logging (`> 50 u`, up to 16 lines) for `scene 2` and `scene 3` to record the exact verified beach camera coordinates on the next PCVR run.
  - `src/aurora-main/lib/gfx/cockpit.hpp`, `src/runtime/src/vr/openxr_input.cpp`: increased translucent pointer ray alpha to `0.50` and tube radius to `4 mm` (`0.004f`).

### 2026-12-20 · Run base_1797756956 (Title `scene 2` & Game Select `scene 3`): publish `subviews` & capture beach camera + pass dump
- **Root cause (`build/out/UserData/Logs/base_1797756956_pid3356/console.log`, `src/runtime/src/vr/wsr_vr_policy.cpp`):**
  - `MkwVRFirstPersonCommit`'s `published_subviews` gate did not include `sceneId == 2 || sceneId == 3`, so `WsrVRObserveViewport` recorded `PIP inset (336,224 272x232)` / `(0,0 200x200)` but `MkwVRFirstPersonCommit` immediately cleared `slot.ttl = 0u` instead of publishing them to Aurora (leaving the bottom-center black square and red-and-black artifact).
- **Fixes (`src/runtime/src/vr/wsr_vr_policy.cpp`):**
  - Added `sceneId == 2 || sceneId == 3` to `MkwVRFirstPersonCommit`'s `published_subviews` publish and TTL-retention gates, and added `"menu"` viewport logging in `WsrVRObserveViewport`.
  - Added a one-shot TEMP `scn=2 beach camPos=...` log + `aurora_request_frame_structure_dump(1u)` in `WsrVRObserveProjection` when `sceneId == 2 && cy < 500.0f` to capture the exact Game Select beach camera coordinates and the pass structure of the invisible Game Select icons.

### 2026-12-20 · Run base_1797757431 (Title/Game Select `scene 2`): pin Title Screen to verified beach camera + delayed Game Select pass dump
- **Verified log findings (`build/out/UserData/Logs/base_1797757431_pid420772/console.log`):**
  - `PIP inset (0,0 200x200)` and `(336,224 272x232)` excluded cleanly (user confirmed black square and red-and-black artifact are gone).
  - Game Select (`scene 2` after pressing A+B) places the beach camera at `camPos=(7300.00, 20.00, 5300.00)`, `fwd=(0.614, 0.150, -0.775)`.
- **Changes (`src/runtime/src/vr/wsr_vr_policy.cpp`):**
  - Defined `kMenuBeachEye{7300.0f, 20.0f, 5300.0f}` and `kMenuBeachYaw = -0.669971f` (`atan2(-0.614, 0.775)`).
  - Pinned `MkwVRFirstPersonGetAnchor` (`sceneId == 2`) to `kMenuBeachEye` / `kMenuBeachYaw` so both Title Screen and Game Select share the exact same stationary beach background.
  - Added `sceneId == 2` to `HeadRigLocked` and `WsrVRHeadCullView` (with `IsGolfLayoutView(v)` guard) so beach umbrellas/trees/props stay unculled during Title Screen even while the game's flyover camera is at `y=2200`.
  - Updated `WsrVRObserveProjection` to trigger `aurora_request_frame_structure_dump(1u)` and `menu-pass` logging 180 frames after reaching the beach (`s_beachFirstFrame + 180u`) to inspect why the Game Select sport cards are invisible.

### 2026-12-20 · Run base_1797757951 (Title/Game Select `scene 2`): lock `scene 2` G3D camera & clear depth before HUD layer
- **Root causes (`build/out/UserData/Logs/base_1797757951_pid263844/console.log`):**
  - **Title Screen camera still moved:** `WsrVRHeadsetCameraOverride` only ran for `headScene == 4 || headScene == 14`, leaving `scene 2`'s G3D camera flying from `(500, 2200, 11798)` toward the beach so skybox/ocean/fog/island moved during Title Screen.
  - **Game Select sport cards invisible:** `frame 1164` structure dump showed `pass 15` (266 perspective 3D beach draws) followed by `pass 28` (447 `ortho` HUD draws at `z = 0..280`). With `skipCopyClears = true`, post-copy depth clears (`pass 15`/`pass 23` `copyClears = 1`) are dropped in stereo replay, leaving the 3D beach depth buffer intact when `pass 28` renders depth-tested HUD icons (`Back`, `Settings`, and cursor use `depthCompare = Always` so only they showed).
- **Fixes:**
  - `src/runtime/src/vr/wsr_vr_policy.cpp`: enabled `menuBeachCam = (headScene == 2)` in `WsrVRHeadsetCameraOverride` (with `IsGolfLayoutView(v)` guard) to lock `scene 2`'s G3D camera to `kMenuBeachEye` / `kMenuBeachYaw`, and removed the temporary `g_menuBeachDumpTargetFrame` / `menu-pass` / delayed frame-structure dump diagnostics.
  - `src/aurora-main/lib/gfx/clear.hpp`, `src/aurora-main/lib/gfx/clear.cpp`: added bindless `clear::clear_hud_depth(...)` and `clear::shutdown_hud_depth()`, drawing a fullscreen triangle with `ColorWriteMask::None`, `depthWriteEnabled = true`, `depthCompare = Always`, `Depth24PlusStencil8` (`stencilWriteMask = 0` so cockpit hand stencil=1 is preserved), and `reversedDepth ? 0.0 : 1.0`.
  - `src/aurora-main/lib/gfx/common.cpp`: added `hudDepthCleared` to `RenderInvocation` (initialized in `render_stereo_eye` and `render_stereo_eyes_multiview`), tracked `sceneDrawn` unconditionally for perspective draws when `overrideTarget` is set, invoked `clear::clear_hud_depth(...)` once per eye after `cockpit::render` and right before the first `virtualScreenDraw`, and called `clear::shutdown_hud_depth()` in `gfx::shutdown()`.

### 2026-12-20 · Run base_1797758909 (Title/Game Select `scene 2`): hook `RPGrpCamera::calcViewMatrix` (`0x8024D0E4`) & add `[hud-card-diag]`
- **Findings (`build/out/UserData/Logs/base_1797758909_pid460044/console.log`, `build/generated/functions/func_8024D0E4.cpp`):**
  - Overriding `nw4r::g3d::Camera::GetCameraMtx` (`0x801890A0`) in `scene 2` left RP-level props (trees, windmills, island objects) reading the original flyover `RPGrpCamera` view matrix (`0x8024D0E4`) while G3D used the beach view, causing floating objects in midair on the Title Screen.
  - Game Select sport cards remain invisible even with `clear::clear_hud_depth` before `virtualScreenDraw`; exact GX state of the `mz >= 5.0` card draws and depth-only pre-pass is not yet logged.
- **Changes:**
  - `src/runtime/src/vr/wsr_vr_policy.cpp` (`WsrVRHeadsetCameraOverride`): reverted `menuBeachCam` so `0x801890A0` no longer diverges from `RPGrpCamera`.
  - `src/runtime/src/vr/wsr_vr_culling.cpp` (`WsrRpCameraCalcViewMatrix_8024d0e4` at `0x8024D0E4`): in `scene 2`, pins `RPGrpCamera` (`+0xC0` `mPos`, `+0xCC` `mTarget`, `+0xF4` `mUp`) to `(7300, 20, 5300)` looking toward `(7361.4, 35, 5222.5)` so both G3D and RP culling/props share the stationary beach camera.
  - `src/aurora-main/lib/gx/shader_info.cpp` (`build_uniform`): added capped (20 lines) `[hud-card-diag]` logging for ortho non-EFB stereo draws with `(!colorUpdate && !alphaUpdate)` or `mz >= 5.0`.

### 2026-12-20 · Run base_1797760446 (Title/Game Select `scene 2`): fix `ztexDepth` precedence & lock all `RPGrpCamera` modes
- **Root causes (`build/out/UserData/Logs/base_1797760446_pid118232/console.log`, `refs/ogws/src/egg/gfxe/eggDrawGX.cpp`):**
  - **Game Select sport cards invisible:** `[hud-card-diag]` showed `mz=10..20` with `zcmp=1 zfunc=3 (GX_LEQUAL) effZ=[0.00005, 0.50000]` while the pre-HUD `EGG::DrawGX::ClearEfb` quad (`GX_ZT_REPLACE` with `CLEAR_Z_TEX_OBJ`, `ztexDepth = 1.0`) had `effZ=[1.0, 1.0]`. In `shader.cpp`, `if (config.exactScreenDepth)` took precedence over `usesZTextureDepth`, discarding `ztexDepth` and writing `1.0` (near) across the VR virtual screen so all depth-tested 2D sport cards (`effZ = 0.5005..0.5175`) failed the depth test.
  - **Title Screen moved off the beach after ~5 s:** `WsrRpCameraCalcViewMatrix_8024d0e4` previously overrode `mPos`/`mTarget`/`mUp` only before `RPGrpCamera::calcViewMatrix`, which handles non-LookAt camera modes (e.g. `Dir` / `AnmCamera` / `Direct` on later Title Screen shots) without reading `mTarget`.
- **Fixes:**
  - `src/aurora-main/lib/gx/shader.cpp`: gave `usesZTextureDepth` precedence over `config.exactScreenDepth` for `fragDepth` output (and used `exact_screen_depth_range` for `oldZ` in `GX_ZT_ADD` when `exactScreenDepth` is set).
  - `src/aurora-main/lib/gx/shader_info.cpp`: removed the temporary `[hud-card-diag]` logging.
  - `src/runtime/src/vr/wsr_vr_culling.cpp` (`WsrRpCameraCalcViewMatrix_8024d0e4` at `0x8024D0E4`): now runs `MKW_GUEST_FUNC(8024D0E4)` first and overrides the resulting `mViewMtx` (`+0x00`), `mInvViewMtx` (`+0x30`), `mPos` (`+0xC0`), `mTarget` (`+0xCC`), and `mUp` (`+0xF4`) for any upright 3D world camera in `scene 2`.

### 2026-12-20 · Run base_1797760891 (Title/Game Select `scene 2` & `scene 3`): save `cam` before `0x8024D0E4` call & dump `scene 3`
- **Findings (`build/out/UserData/Logs/base_1797760891_pid53104/console.log`):**
  - All 12 Game Select sport cards are now visible (`shader.cpp` `usesZTextureDepth` precedence fix worked).
  - `WsrRpCameraCalcViewMatrix_8024d0e4` read `ctx->gpr[3]` *after* `MKW_GUEST_FUNC(8024D0E4)(ctx)` (which clobbered volatile `r3`), so the `scene 2` camera lock silently skipped (`Memory::Contains` failed on the return value) and `camPos` remained `(500, 2200, 11798)` during Title Screen.
  - Selecting a sport transitions to `scene 3` (Mii / player select, `camPos=(6190, 120, 3770)`), which currently renders an all-black void in VR.
- **Changes:**
  - `src/runtime/src/vr/wsr_vr_culling.cpp` (`WsrRpCameraCalcViewMatrix_8024d0e4`): saved `const uint32_t cam = ctx->gpr[3];` *before* calling `MKW_GUEST_FUNC(8024D0E4)(ctx)`.
  - `src/runtime/src/vr/wsr_vr_policy.cpp` (`MkwVRFirstPersonCommit`): added a one-shot `aurora_request_frame_structure_dump(1u)` at frame 60 of `commitScene == 3` to inspect why `scene 3` renders black.

### 2026-12-20 · Run base_1797801525 (Sport Select `scene 3`): pin `scene 3` to the stationary beach view
- **Root cause (`build/out/UserData/Logs/base_1797801525_pid36964/console.log`):**
  - `[eye0-scn3-diag]` confirmed `perspRendered=487` in `scene 3` (`pass 0`), while `[scn3-pass]` showed every `scene 3` frame only has layout/no-cam passes (`camPos=(0,0,100)` or `cam=0`) after the entry frame, so `last_scene_view` stayed at the `RPGrpCamera` view `(6190, 120, 3770)` (far from the beach / looking away from the island) instead of the stationary beach view.
- **Fixes:**
  - `src/runtime/src/vr/wsr_vr_culling.cpp` (`WsrRpCameraCalcViewMatrix_8024d0e4`): extended the `RPGrpCamera` beach lock to `scene 3` (`scn == 2 || scn == 3`) with `scn3-beach-cam` logging.
  - `src/runtime/src/vr/wsr_vr_policy.cpp`: extended `HeadRigLocked`, `WsrVRHeadCullView`, and `MkwVRFirstPersonGetAnchor` to use `kMenuBeachEye` / `kMenuBeachYaw` in `scene 3` as well as `scene 2`, and removed the temporary `scn3-pass` logging.
  - `src/aurora-main/lib/gfx/common.cpp`: removed the temporary `[eye0-scn3-diag]` logging.

### 2026-12-20 · Sport Select (`scene 3`): skip post-scene `GXCopyTex` copy-clears in stereo eyes
- **Root cause (`build/out/UserData/Logs/base_1797763568_pid364556/console.log`, `frame 1729`):**
  - `pass 0` renders the 3D beach (`persp=487`), then `pass 13..15` perform `GXCopyTex(..., src=(0,0 608x456), clear=1)`, emitting scissored `ShaderType::Clear` (`copyClear=true`, `postCopyClear=false`) into `pass 14..16`, while `pass 15` draws a mono `nativeEfbEffect=1` quad to composite the copied background on PC desktop before `pass 16` draws the 2D menu (`ortho=297`).
  - Stereo eyes skip `nativeEfbEffect` quads, so `pass 14..16`'s `copyClear` draws wiped `pass 0`'s 3D beach to solid black before `pass 16` drew the floating 2D menu.
- **Fixes:**
  - `src/aurora-main/lib/gfx/common.cpp`: added `lastPerspectivePass` to `RenderInvocation` (populated via `find_last_perspective_pass` in `render_stereo_eye` and `render_stereo_eyes_multiview`), and skipped `clearDraw.copyClear` in `render_pass_impl` when `postSceneCopyClear` is true (`stereoEye < AURORA_STEREO_EYE_COUNT && !postCopyClear && *invocation.sceneDrawn && idx > lastPerspectivePass`), decoupled from `invocation.skipCopyClears` (which `src/runtime/src/vr/openxr_integration.cpp` sets to `false`, confirmed by `base_1797805964_pid670772` `[scn3-eye0]` `execClear=1 skipCopyClear=0`). Pre-scene/mid-scene `GXCopyTex` clears, `GXCopyDisp` (`postCopyClear`), and virtual-screen frames are unaffected.
  - `src/aurora-main/lib/gfx/common.cpp` (`base_1797806832_pid510096`, Mii Select `scene 3` 22 EFB passes): restricted `find_last_perspective_pass` in single-player to full-frame perspective passes (`vp.width >= displayRegion.width * 0.9f && vp.height >= displayRegion.height * 0.9f`) and skipped post-scene offscreen small-viewport perspective bakes (`idx > lastPerspectivePass`) in single-player stereo eyes so Mii portrait bakes still populate the mono EFB for the 2D Mii cards without pushing `lastPerspectivePass` past `pass 8..13` or stamping portrait thumbnails onto the 3D stereo eyes.

### 2026-12-20 · Boot safety screen skip, smooth Wii light blue pointer, & 22-pass diagnostic
- **Boot safety screen skip (`src/runtime/src/vr/wsr_vr_culling.cpp`):**
  - Hooked `RPSysBootScene` vtable `0x806BF530` `+0x5C` `Calculate` (`0x802C5C10`) via `WsrBootSceneCalc_802c5c10` (`mPressed` `+112` = 1, `mFrame` `+116` >= 1201 before calling `0x802C5C10` so it advances to `scene 1` immediately after RFL/boot init) and `+0x6C` `UserDraw` (`0x802C5B98`) via `WsrBootSceneDraw_802c5b98` (no-op so the Wii Remote strap screen never draws).
- **Smooth Wii light blue pointer (`src/aurora-main/lib/gfx/cockpit.hpp`, `src/runtime/src/vr/openxr_input.cpp`):**
  - Added 24-sided `smooth_tube` with per-vertex radial shading for `kGuideTranslucent` tubes and changed the menu pointer ray color to Wii light blue (`{0.26f, 0.72f, 1.0f}`).
- **Mii Select (`scene 3`) steady-state black void fixed (`base_1797810007_pid187420`, frame 1102; `src/aurora-main/lib/gfx/common.cpp`):**
  - Steady-state Mii Select draws `pass 0` (`persp=267`), `pass 11` (`vscr=89`), and full-frame perspective draws in `pass 14` (`persp=5`) and `pass 16` (`persp=3`, `vscr=162`), so `lastPerspectivePass` was `16` and `pass 8, 12..16` still executed their `GXCopyTex(..., clear=1)` clears (`execClear=1 skipCopyClear=0`), wiping `pass 0`'s 3D beach and `pass 11`'s UI.
  - Removed `lastPerspectivePass` / `find_last_perspective_pass` and temporary `[mii-eye0]` / 120-frame dump diagnostics; gated `*invocation.sceneDrawn = true` on full-frame perspective draws (`!isSmallViewport`), skipped post-scene small-viewport perspective bakes (`*invocation.sceneDrawn && isSmallViewport`), and skipped all non-`postCopyClear` `copyClear` draws once `*invocation.sceneDrawn` is true.
- **Mii Select (`scene 3`) 3D Mii icon projected onto floating HUD quad (`src/aurora-main/lib/gx/shader_info.hpp`, `src/aurora-main/lib/gfx/stereo_replay.hpp`, `src/aurora-main/lib/gfx/common.cpp`):**
  - `pass 14` (`persp=5`) and `pass 16` (`persp=3`) draw the 3D Mii icon using a screen-space layout camera after `pass 11` (`vscr=89`) has already drawn the 2D Mii Select cards. Treating them as world perspective placed the Mii ~10 m away in the 3D beach background.
  - Added `UniformReplayLayout::hudScreenPerspective` (set on non-`nativeEfbEffect` perspective draws after both a full-frame world perspective pass and a displayed `HudScreen` ortho draw in single-player) and `compose_hud_screen_perspective_projection(...)` (projects through the game projection onto the floating HUD quad with hardware `z/w` in `[0.55, 0.70]` under reversed-Z so it sits in front of the `0.50..0.52` 2D cards while preserving 3D self-occlusion), plus full-eye viewport/scissor in `render_pass_impl` / `replay_composite_source`.
  - Fixed `sawWorldPerspective` / `sawVirtualScreenHud` per-pass ordering in `prepare_stereo_replay_uniforms`: `sawWorldPerspective` is latched at the end of a full-frame world perspective pass (`passHadWorldPerspective`), and `sawVirtualScreenHud` only arms on a full-frame ortho draw *after* `sawWorldPerspective` is already true, so pre-scene ortho draws in `scene 2` (Title Screen / Sport Select) never flatten `pass 15`'s 3D beach onto the HUD quad.
- **Offscreen scratch-strip `virtualScreenDraw` fix (`src/aurora-main/lib/gfx/common.cpp`):**
  - Verified from `base_1797809134_pid615136` `[bake-draw]` (`vp=(0,456 608x72)`, `m=[32, 0, 0, 0|32]`): the two circles below the floating "Main Menu" button in `scene 3` were offscreen `32x32` light-map sphere bakes in the `y=456..528` EFB scratch strip. Skipped `virtualScreenDraw`s in `render_pass_impl` when `sourceViewport` does not overlap `displayRegion`, keeping them on the mono EFB without projecting them below the floating HUD.
  - `src/runtime/src/vr/wsr_vr_culling.cpp`: removed the temporary `scn3-beach-cam` diagnostic log.

### 2026-12-21 · Golf / Frisbee Golf: floating shot window (vanilla camera) after the hit
User: "show a view window in front of the player with wii light blue border ... with the vanilla WSR camera shown to show the flight of the ball. This window should only pop up after hitting."
- **Aurora API** `aurora_set_stereo_shot_window(seatFromQuad[12], halfWidthMeters)` (`include/aurora/aurora.h`): seat-space quad in metres, height from the frame's aspect, republished every frame, lapses after 200 ms, null clears it.
- **Picture** `gfx::render_shot_window` (`lib/gfx/common.cpp`): runs only while the window is posed (`stereo_overlay::shot_window_raised`, called from `aurora.cpp` right after `render_watch`). It replays the displayed frame's EFB passes with their recorded mono transforms (the game's own camera) into a 768 px wide target. New `RenderInvocation::worldOnly` skips non-perspective draws, native EFB effects and draws whose viewport is under 90 % of the display (this drops the 2D HUD and the inset hole map).
- **Composite** `composite_shot_window` (`lib/stereo_overlay.cpp`, first in `composite_immersive`): a 1x1 Wii light blue texture `(66,184,255)` = `(0.26,0.72,1.0)` on a quad 3.5 % larger (the border), then the picture through the new opaque pipeline `fs_opaque` (alpha forced to 1).
- **Policy** `ShotWindowPublishLocked` (`wsr_vr_policy.cpp`, end of the per-frame HUD publish): first person, immersive, and either Golf (14) with `GolfRig::meterHitAt` set (our contact; cleared when the stance re-locks at the next lie) or Frisbee Golf (15) with `DglState::inFlight` (set at release, cleared at the next stance lock or grip). The pose is latched when it opens: 2.4 m ahead of the head's horizontal facing, 0.15 m above the head, 0.6 m half-width, facing the player. Logs `shot window opened at seat ...` / `shot window closed`.
- Built OK, smoke test alive (base_1797892341). Not yet tested in the headset; unknown whether the game's follow camera behaves as on the flat screen under the VR anchor.


### 2026-12-21 · Run base_1797896730: the shot window shows a camera that stays and tilts → Golf camera modes traced
- **User:** "The camera stayed mostly where the player was, only tilting to frame the ball." Log: `shot window opened` at contact, ball flew ~160 m; the glf-cam trace had used its 120 lines on the intro sweep, so no camera record in flight.
- **Golf camera manager (main.dol / generated code):** M = `*(0x806F5B58)` (`r13 − 11368`, sda_base 0x806F87C0; stored by `func_8040F4F4` after the constructor `func_8040F368`).
  - Mode objects: M+4 (vtable 0x806D5C88), M+24 (`func_8040B510`, vt 0x806D5BC0), M+28 (`func_8040AC74`, vt 0x806D5B98), M+32 (`func_8040DDF4`, vt 0x806D5C38), M+36 (`func_8040D8D8`, vt 0x806D5C10), M+40 (`func_8040C4CC`, vt 0x806D5BE8; its calc `0x8040B9AC` reads the current ball), M+44 (`func_8040F768`), M+48 (`func_8040E910`, vt 0x806D5C60), M+52 (`func_8040F910`), M+56 (`func_8040A624`, vt 0x806D5B70).
  - Active mode `*(M+8)`, id at mode+60. Mode change `0x8040EC58(M, mode)`.
  - Flight selector `func_8040F1B8`, by id: from the address mode (M+24) `0x8040B83C` decides (returns 0 while the ball +96 is 0; 2 for club `player+176` ∈ {6, 10, 11} or by an angle test against a target; otherwise a value that switches to M+40), then M+28 / M+40 → M+36 when `0x8040D85C` says so; ball +364 / +328 / +344 also lead to M+36.
- **TEMP `glf-cammode` / `glf-flycam`** (`wsr_vr_policy.cpp`, inside the scene-14 glf-cam block): every active-mode change (slot, id, vtable, ball state, camera position; 80 lines max), and the game camera and ball every 15 frames while the ball flies (160 lines max). Built OK, smoke test alive (base_1797897835).

### 2026-12-21 · Run base_1797898146: the flight camera never reaches the landing view → landing-camera inputs logged
- **glf-cammode:** address mode id 1 (M+24, vt 0x806D5BC0); every full shot switched to **id 2 (M+28, vt 0x806D5B98)** at launch and stayed there until the ball stopped; short shots used **id 5 (M+40, vt 0x806D5BE8)**, which moves a little. **M+36 (vt 0x806D5C10) was never reached.**
- **glf-flycam:** in id 2 the camera stays exactly at the stance position (e.g. (746.5, 273–281, 1945.0) for a 208 m drive) and only turns to the ball. This matches what the user saw in the shot window.
- **Landing switch (main.dol):** `func_8040F1B8` leaves id 2 only when `0x8040F858` → `0x8040CCC4(M+28)` and then `0x8040D85C(M+36)` both agree. `0x8040CCC4` needs ball +364 == 0, +328 ≥ 0, +344 != 2, flight frame +92 ≥ 45 (30/28 in one branch) and +92 within a window around the predicted landing frame +316. `0x8040D85C` → `0x8040C834` places the landing camera from the predicted landing point +252 and +276 (terrain test `0x803EF93C`).
- **The predictor** `0x80414DB4` writes +240..+344. It runs from the per-frame Golf calc `0x80417684` → `0x80410E98` (while ball +96 != 0: `0x80414C2C`, or `0x80414D28` when +364 != 0), and from the player update `0x803FAED0` → `0x8041242C` → `0x80415344` → `0x80414D64` (sets +349 = 1).
- **Change:** `glf-flycam` also logs +92, +316, +252..+260, +328, +344, +348, +349, +364; the slot lookup skips M+8..M+20. Built OK, smoke test alive (base_1797898506).

### 2026-12-21 · Run base_1797899621: no landing prediction for our shots → the game's predictor is now run after our launch
- **glf-flycam:** for all four full shots the predicted landing frame +316 and +328 stayed **−1** the whole flight (+344 = 0, +348 = 0, +349 = 0, +364 = 0). So `0x8040CCC4` could never pass and the camera stayed in the tee view (M+28).
- **Why:** the per-frame refresh `0x80410E98` → `0x80414D28` runs the predictor `0x80414DB4(ball, +312 + 60, 0)` only when +364 == 0 **and +328 ≥ 0**, i.e. it only refreshes an existing prediction. The first prediction comes from the game's launch `0x80415344` (player update `0x803FAED0` → `0x8041242C`): with +364 == 0 it calls `0x80414D64(ball)` = `0x804159CC(*(r13 − 11320), ball, 0)`, +349 = 1, `0x80414DB4(ball, −1, 0)`. Our launch writes the ball directly and skipped it.
- **Change:** `GolfPredictApply()` (`wsr_vr_policy.cpp`, called next to `GolfSpinApply` from `WsrVRObserveGolfShotState`, outside `g_policy_mutex`, through a `GuestInterruptCallbackContext`). `GolfRig::predictPending` is set by our launch. On the first observer call with ball +96 == 1, +97 == 0, +0x5C ≥ 1, +364 == 0 and +328 < 0, it calls `0x80414D64(ball)` once. Log: `golf landing prediction: frame N -> lands at frame F (x, y, z)`. Our per-frame curve is not in the prediction (the landing point can be a little off for curved shots).
- Built OK, smoke test alive (base_1797899836). Expected: `glf-cammode` shows a switch to vt 0x806D5C10 (M+36) near landing, and the shot window shows the landing view.

### 2026-12-21 · Shot window: opens on the game's camera change, placed toward the shot 45° down, rounded WSR-style frame
- **User:** "Looks good. Only make the window shown once the camera change happens, showing a window from the player perspective makes no sense. Also, make the window toward the direction the ball travels but down at a 45deg angle as to not block the view. Also round the corners of the view and add a small gap before the light blue border with rounded corners to look more WSR-esque". This confirms the landing prediction fix (`GolfPredictApply`) brings in the game's landing view.
- **When** (`ShotWindowPublishLocked(sport, dirX, dirZ, upm)`, `wsr_vr_policy.cpp`):
  - Golf: shown while the game's active camera mode `*(M+8)` is the landing mode `*(M+36)` (M = `*(0x806F5B58)`), within a shot (`GolfRig::meterHitAt`).
  - Frisbee Golf (camera not traced): opens once the game camera (`last_scene_view`) is more than 5 m (`kShotWindowMoveM` × `g_dgl.upm`) from where it was when the disc left the hand; stays until the next throw spot (`DglState::inFlight` cleared).
- **Where:** latched when it opens. 1.8 m from the head along the shot's horizontal direction, 45° below the horizon, facing the head and tilted back by the same 45°.
  - Golf direction: new `GolfRig::launchDir` (our launch's horizontal world direction, both launch writers), turned into seat space with `GolfActiveYaw`.
  - Frisbee Golf direction: new `DglState::flightDir` (the release velocity), turned with `stanceYaw`.
  - Falls back to the head's facing.
- **Look** (`stereo_overlay.cpp`): new pipeline `kShotWindowShader` on one quad. Signed distances in metres give the picture as a rounded rectangle (radius 10 % of its half width), a transparent gap (3 %), then a rounded light blue (0.26, 0.72, 1.0) border (4.5 %). Antialiased with `fwidth`, premultiplied. The earlier 1x1 border texture and the `fs_opaque` entry point are removed. Half width 0.55 m.
- Built OK, smoke test alive (base_1797900410). The shader only compiles when the window first opens, so a WGSL error would show then (Aurora log).
- **Follow-up (user: "Make border a lighter blue and move it higher something like 30deg"):** border colour (0.55, 0.85, 1.0) (was 0.26, 0.72, 1.0); `kShotWindowDownRad` 30° (was 45°), so the window sits 1.56 m out and 0.9 m below the eyes. Built OK, smoke test alive (base_1797900773).

### 2026-12-21 · Shot window sharper, black square fixed; Golf power from backswing + speed, overspeed and divot
- **User:** "Seems good but the resolution is a little low and there's a black square in the bottom right. Also, golf swing power needs to be adjusted. It is near impossible to hit it moderate power, only low power and high power. Base the power on backswing height, speed at bottom. Overspeed should screw with both distance and angle. In vanilla, overspeed makes your ball go way off to a side. Overspeed is also too common to get. Additionally, full speed should not exceed vanilla distance. Also, if you swing too low, it should divot like in vanilla wsr"
- **Shot window:**
  - `render_shot_window` target 768 → 1280 px wide.
  - In a `worldOnly` replay, Clear draws that are copy clears or scissored to under 90 % of the display are skipped (`common.cpp`, Clear case). The hole map opens its inset with a scissored clear, which was the black square.
- **Power** (`GolfSwingPower`): power = min(s, 1)^0.5 × (0.30 + 0.70 b), with s = head speed / `kGolfFullSwingMps` (30) and b the backswing factor.
  - **Backswing factor:** b = `GolfBackswingPeakLocked`, the highest mean-grip-minus-head height (seat frame, m) in the last 1.4 s, mapped −1.0 m → 0 and −0.15 m → 1.
  - **Samples:** ring of 128 entries in `GolfRig`, one per new pose in `GolfClubStepLocked`. With no hand samples, b = 1.
  - **Removed:** the 0.6 exponent for WD1–IR7 and the 1.05× over-power (`kGolfOverPowerMax`, `kGolfPowerCurveExp`). Full power = `kGolfFullLaunch` (WSR ranges) at most.
- **Overspeed** (`GolfOverspeed`, our launch only, not the putter):
  - Threshold: from 1.35× full (40.5 m/s; was anything past 30 m/s). Severity k over the next 0.40×.
  - Effects: speed × (0.88 − 0.20k); start direction + (12° + 18°k) toward the face's side (else the path's), past the ±6° clamp; elevation × (1 + 0.30k).
  - Log: `golf overspeed: ...`.
- **Divot** (`GolfDivot`):
  - Trigger: head crossing more than 0.30 m below the ball origin (recent swings read −0.09 … −0.36 m, `glf-hit near`). Severity over the next 0.20 m.
  - Effects: speed × (0.50 − 0.25d), elevation × 0.6. Log: `golf divot: ...`. No dirt effect or sound; the game's duff was not traced.
- **Meter:** the live fill uses the current backswing window; the held fill uses the shot's (`meterHitBackswing`); an overspeed reads 1.06 (red).
- **Contact log** now adds `backswing=… height=… power=… overspeed=… divot=…`.
- All of this is design tuning, not vanilla maths. Built OK, smoke test alive (base_1797901871).
- **Follow-up, run base_1797903110** (user: "Make the whole bar red if overspeed also its too easy to hit overspeed when swinging like an irl golf club"):
  - Real-style swings read 50.2 and 60.4 m/s; both were overspeeds.
  - `kOverspeedRatio` 1.35 → 2.2 (66 m/s); severity still over the next 0.40× (to 78 m/s). `kGolfMaxHeadSpeedMps` 70 → 85, so an overspeed can register.
  - The meter draws every fill piece red while the fill reads overspeed (> 1.0).
  - Built OK, smoke test alive (base_1797903252).
- **Overspeed sound** (user: "Oh also play the vanilla wsr sound when overspeed"):
  - Vanilla overswing path: 0x80422A1C at 0x80422C74 plays sound 1464 then 1463 via 0x802B767C(id, mask). The mask is 1 << *(p + 4 * *(u8*)(p+80) + 200), with p = *(*(0x806F5B08) + 1636) (r13−11448 = 0x806F5B08).
  - Names were decoded from `files/Sound/Static/Sp2Snd.brsar` (SYMB string table + INFO sound table): 1463 `SE_GLF_TR_SwingOver`, 1464 `SE_GLF_TR_SwingOver_TVSP`.
  - Other Golf sound helpers: 0x802B764C, 0x802B76DC.
  - Our launch sets `overspeedSoundPending`; `GolfOverspeedSoundApply` (outside the policy mutex, after `GolfPredictApply`) makes the same two calls. Log: `golf overspeed sound: ...`.
  - Built OK, smoke test alive (base_1797903539).
- **Follow-up, run base_1797904264** (user: "Its hard to do small swings like with a wedge. Also, why did my last driver swing so short"):
  - **Short driver:** it was a divot. 37.6 m/s, head 0.40 m under the ball against a 0.30 m limit, so distance × 0.37. Hard swings dip lower; `kDivotDepthM` 0.30 → 0.50 m.
  - **Small swings:** near-still putts read backswing ≈ 0.4, because the fixed address height (−1.0 m) was wrong for this player (hands sat about −0.65 m under the head).
    - The backswing is now self-calibrating: b = (highest − lowest hands-minus-head sample in the last 2.5 s) / 0.55 m (`kBackswingFullRiseM`).
    - Power = min(s, 1)^0.75 × (0.15 + 0.85 b) (was ^0.5 and 0.30 + 0.70 b). Example: a chip with 10 cm rise at 6 m/s gives about 9 %; a half swing (b 0.5, 12 m/s) about 29 %.
  - Built OK, smoke test alive (base_1797904647).
- **Divots are cosmetic** (user, with a pasted description: vanilla divots are only flying grass, dirt or sand particles, with no gameplay effect):
  - The divot no longer changes distance or loft. `kDivotKeep` / `kDivotLoss` / `kDivotLoft` were removed; the `golf divot:` log stays.
  - **Vanilla turf particles found, not yet ported.** The shot setup `func_80408B74` spawns them; our launch never runs it, so they never play.
    - String base 0x8067C148 (0x80680000 − 16056) plus offset: +349 `WS2_glf_tee_shot`, +373 `WS2_glf_fairway_shot`, +394 / +420 / +444 `WS2_glf_rough_shot_waraji` / `_soil` / `_leaf`, +468 / +490 `WS2_glf_bunker_shot01` / `02`. The names are in `Effect/GlfScene/effect.carc`.
    - Fairway case (loc 0x80408F6C, r26 = lie type, r30 = club category, skipped when r30 == 3): 0x803F22F8(handle on stack r1+1584, name, pos r1+136); then 0x8023E9E0 / 0x8023E9D8 / 0x8023E9B8 / 0x8023E9C0 (handle, 3, value scaled by f31); then 0x803F2294(handle, −1).
  - Built OK, smoke test alive (base_1797904863).
- **Shot particles ported** (user: "Port the particles"): `GolfShotEffectsSpawn(power)` runs after our launch's hit sound, outside the policy mutex. Its comment holds the full trace of `func_80408B74` loc 0x80408D58..0x804091B0. Summary:
  - **Inputs:**
    - lie = `*(u16)(cur + 176)` (1 fairway, 2 rough, 3 bunker);
    - tee = `*(u16)(ball + 180) == 15`;
    - club category = `*(*(m + 12 + 4·*(m + 44)) + 4)`, m = `*(0x806F5B40)`; 3 = putter, no effect;
    - power = our launch speed / the club's full launch.
  - **Tee:** 0x803F2528(h, `WS2_glf_tee_shot`, &pos, &dir), with size and particle count set from power.
  - **Ground:** terrain query 0x803EF93C(`*(0x806F5B18)`, …), matrix 0x803F2D1C, translation a − 0.5·b. Then the fairway, rough (wood: the persistent emitter `*(m + 8)` plus waraji and soil; iron: leaf) or bunker (01 + 02) effects through 0x803F22F8, with the game's power-scaled parameters (0x8023E9E0 / E9D8 / E9B8 / E9C0).
  - **Release:** every handle is dropped with 0x803F2294(h, −1).
  - **Scratch frame:** 0x400 bytes below the interrupted r1, holding the handles, vectors and matrices.
  - **Log:** `golf shot particles: …`, plus the terrain outputs a/b for checking.
  - **Verification:** built OK, smoke test alive (base_1797905146); untested in game.

### 2026-12-21 · Menu beam from hand to menu, round and see-through; desktop window mirrors the left eye
- **User:** "Fix menu line tracer to actually cast between hand and menu and also be semi transparent and look properly cylindrical. Also, make the desktop window show a vr eye preview. The desktop window rendering the vanilla game view is quite wasteful."
- **Beam position** (`openxr_input.cpp`):
  - **Before:** `PublishWiiRemote` drew it from input-time aim poses, starting 4.5 cm ahead of the aim origin. The Mii hand spheres are drawn from display-time grip poses (`UpdateDriving`), so the beam trailed the hand and started away from it.
  - **Now:** `PublishWiiRemote` only stores the screen it aims at (`m_beam_screen`, `m_beam_wanted` in scenes 2/3). `UpdateDriving` draws channel 6 from the display-time poses:
    - start: the right grip origin, moved 4.2 cm (the sphere radius) toward the end;
    - end: where the display-time aim ray meets the menu (`RaycastScreen`, |u|,|v| ≤ 1.05), or 2 m along the aim when it misses.
  - Colour {0.40, 0.80, 1.0}, radius 4 mm.
- **Beam look** (Aurora `cockpit.hpp` `beam_tube`, used for every `kGuideTranslucent` tube):
  - 32 sides, but only the half facing the viewer is drawn, with no end caps. Before, all 24 sides plus caps were alpha-blended on top of each other, which read as a flat band.
  - Shading by facing f: colour × (0.30 + 0.70 f) plus a 0.55 f¹² highlight, giving dim rims, a bright core and a highlight line. Alpha stays 0.50.
- **Desktop window:**
  - `kVrMirrorViewDefault` "normal" → "left" (desktop only; the Quest stays "none"). `build/out/UserData/Config.toml` was set to `mirror_view = "left"`.
  - With an eye mirror, an immersive frame renders only the mono passes the eyes replay (`gfx::last_pass_feeding_replay`) instead of the whole vanilla view.
  - Menus still render the mono image: the virtual screen is built from it, and the window shows it there (`MirrorState::Resolve`).
- Built OK, smoke test alive (base_1797906249).
- **Follow-up** (user: "It still looks hexagonal and doesn't reach the menus when you point toward the edges"):
  - **Hexagonal:** `aurora_set_stereo_guide_ribbons` (`common.cpp`) never passed `AURORA_GUIDE_TRANSLUCENT` on as `kGuideTranslucent`. So the beam was always the opaque 6-sided `tube`, and the 2026-12-20 translucency and `beam_tube` never ran. The flag is now passed through.
  - **Short at the edges:** `RaycastScreen`'s `distance_meters` is the perpendicular distance to the screen plane. The beam now ends at the hit point itself: screen centre + R·(u·hw, v·hh, 0), with length |hit − aim origin| along the aim.
  - Built OK, smoke test alive (base_1797906536).
- **Follow-up** (user: "The trace line is drawn under the sports and pointer on the menu. It's quite headache inducing"):
  - **Cause:** the cockpit overlay is drawn inside the replay pass just before the first virtual-screen draw (`common.cpp`, "mark visible cockpit samples before HUD depth replaces it"). Only opaque cockpit samples set the stencil that the screen draws skip, and translucent guides set none. So the menu tiles and the pointer painted over the beam, while stereo depth put the beam in front.
  - **Fix** (`cockpit.hpp`):
    - `render` / `render_multiview` given an `existingPass` now defer the translucent range (`translucentPending`).
    - `render_translucent_late(_multiview)` draws it with a new late pipeline (blend, no depth write, depth compare Always, since the screen's draws have replaced depth by then). It is called in `common.cpp` at the end of the eye's last render pass, before the window mask.
    - Renders in their own pass, which already come after everything, still draw the beam directly.
  - Built OK, smoke test alive (base_1797906958).

### 2026-12-21 · Shot meter reads distance (linear, matching the map dots)
- **User** (with screenshots of our ground meter, the vanilla bar and the vanilla map): "Make the shot meter look linear ... Also the spots on the shot meter don't line up with what the vanilla game shows on the map". The vanilla map shows evenly spaced dots from the ball to the full-power diamond.
- **Cause:** our fill was the power p, a launch-speed fraction, with dots at p = ¼, ½, ¾. Carry grows about as p^1.9, so the dots sat at about 7 %, 27 % and 58 % of full distance.
  - Launch speed vs predicted landing in recent runs: SW carries 18 / 45 / 79 / 190 / 499 u at |v| 0.26 / 0.35 / 0.44 / 0.67 / 1.30 (exponent about 1.8–2.1). Woods: |v| 1.73 → 552 u against 3.43 → ~2500 u (about 2.2).
- **Fix** (`GolfPublishMeterLocked`): the fill and peak tick show `asDistance(p)` = p^1.9 (`kMeterDistExp`; putter p²), so the dots at ¼, ½, ¾ are quarter distances, like the map's.
  - Putter dots at d / 35 yd. The unused `puttMps` helper was removed.
  - Overspeed (> 1) still reads 1.06.
  - The too-soft grey test still compares raw power.
- Not traced: how the game spaces its map dots. The even spacing is read from the screenshot.
- Built OK, smoke test alive (base_1797908158).

### 2026-12-21 · Run base_1797908355: putter meter matches the launch; stray Mii behind the menu
- **User:** "Putter still feels off and the meter is off too. Also, the selected mii is still present after the mii select screen after you select the sport. It is off in the distance behind the menu without a face."
- **Putter meter (`wsr_vr_policy.cpp` `GolfPublishMeterLocked` `powerOfB`):** the putter fill used the raw head speed over `kPuttMaxMps`, but the launch uses `GolfPuttEffectiveMps` (bent by `kPuttSoftExp` 1.2, capped). A 14.3 m/s stroke read 1.66 (launch capped at 1.00) and a 6.2 m/s stroke 0.52 (launch 0.45). The fill is now `GolfPuttEffectiveMps(h) / kPuttMaxMps`, squared by `asDistance` = flat roll over 35 yd, never past full. Putt physics unchanged.
- **Measured rolls (glf-putt starts, last 25 logs):** roll / e^2 for putts that stopped on the green: median ~3.9 u per (m/s)^2 against the model's `kPuttRollU` 4.3 (noisy: slopes, holed putts). Not changed.
- **Stray Mii (`aurora-main/lib/gfx/common.cpp` `prepare_stereo_replay_uniforms`):** in menu scenes (2, 3: detected by `g_stereoHudFollowEnabled == false`, set off only there by `WsrVRObserveSceneCreate`), a full-frame perspective draw in a pass after the beach pass whose projection `m0[0]` or `m1[1]` differs by over 2 % from the beach pass's is a layout camera and now goes onto the HUD quad (`hudScreenPerspective`), even before any 2D draw. Before, only perspective draws after a 2D HUD draw did, so this Mii was replayed through the beach camera, far behind the menu. Untested; the face may still be missing.
- **TEMP `[menu-persp]`** (aurora log): in menu scenes, one line whenever the per-pass classification changes: `p<pass>:w<world>/h<hud>/l<layout>(m00,m11)`. Remove once the Mii is confirmed.
- Built OK, smoke test alive (base_1797908813).

### 2026-12-21 · Run base_1797908991: Mii hidden after Mii select; putt speed over an 80 ms window
- **User:** "Putting just feels bad. the mii should be hidden after mii select." Asked what feels bad: "Distance unpredictable".
- **Mii:** `[menu-persp]` showed the case: during selection the Mii's passes classify as HUD (`p14:h5 p16:h3`), after the pick as layout camera (`p14:l5 p16:l3`, projection differs from the beach's 1.356 / 2.414). Those layout-camera draws now get `UniformReplayLayout::eyeSkip` (new, `gx/shader_info.hpp`, reset per draw in `prepare_stereo_replay_uniforms`) and `render_pass_impl` leaves them out of the stereo eyes; the mono frame keeps them. TEMP `[menu-persp]` stays until confirmed.
- **Putt speed (`GolfClubStepLocked` contact):** the putter used the one-pose head speed: 3D distance over the gap between `published_ns` stamps (90 Hz, skipped slots), so similar strokes read 4.6-9.5 m/s. New `GolfRig::headRing` (12 poses + ns). A putter contact now uses the head's horizontal travel along this frame's stroke direction over the poses of the last 80 ms (at least 30 ms), falling back to the one-pose speed. Logs `golf putt speed: X m/s over N ms (one pose Y m/s)`. Clubs unchanged.
- Built OK, smoke test alive (base_1797909492).

### 2026-12-21 · Run base_1797909871: putts from the backswing, rough divot, rough / bunker power cap
- **User:** "Putts still don't feel great. Use their backswing. Also add the dirt divot when hitting when it normally would in vanilla. Also, add the shot distance penalty in the rough and bunker. This is where the max power is 3 points on the rough and 2 points in the bunkers. Look at the code at the actual penalty amount."
- **Putts (`GolfPuttBackswingLocked`, `GolfPuttBackswingEffMps`; design values):** `GolfRig::headRing` grew 12 → 320 poses (~3.5 s). At contact, walking back from the newest pose, the lowest along-target-line offset of the head from the ball is the backswing L; the walk stops once the head had come forward from it by max(3 cm, 60 % of L) (the address) or after 3 s. Flat roll = 35 yd × (L / `kPuttFullBackM` 0.60)^`kPuttBackExp` 1.5 (min L 1.5 cm); `contactSpeedMps` = `GolfPuttHeadMps(e)` so the launch and held meter are unchanged. The live putter meter shows the current backswing (peak tick = top of the backstroke). The 80 ms windowed speed is logged only. Log: `golf putt backswing: L cm -> effective m/s, flat roll yd`.
- **Divot (`GolfShotEffectsSpawn`):** the shot setup `func_80408B74` (r30 = club category `*(club + 4)`, r26 = lie) at 0x80408FF8, rough: `cmpwi r30, 0; beq 0x804090A4`, so irons / SW (category != 0) get the persistent emitter `*(clubMgr + 8)` moved to the spot + `WS2_glf_rough_shot_waraji` (the turf piece) + `_soil`, then every club gets `_leaf` (0x804090A4). Our port had it the wrong way round (woods got the divot, irons only leaves). Fairway is `WS2_glf_fairway_shot` only, as before (no divot emitter there in vanilla).
- **Lie power cap (`GolfLieMaxPower`), verified in main.dol:** club vtable slot +0x40 = 0x80409FD0: lie 2 → `*(param + 0x48)`, lie 3 → `*(param + 0x50)`, else 1.0 (SDA2 r2 − 0x480); param = `*(club + 0x18)` (set by base ctor 0x8040A4F4 from r7). 0x80407FE8 returns it for the current club; 0x80408028 compares the swing power against it. Club tables (0xA0 bytes, +0x04 = the club's full launch 3.39 / 3.13 / 2.79 / 2.45 / 2.13 / 1.78 / 1.28 / 0.41):
  - WD1 / WD3 `0x806D55A0` / `0x806D5640` (ctor 0x804077C4, vtable 0x806D56E0): rough 0.75, bunker 0.25;
  - IR3 / IR5 / IR7 / IR9 `0x806D5860 + 0xA0 k` (ctor 0x80409E58, vtable 0x806D5AE0): rough 0.75, bunker 0.50;
  - SW `0x8067C008` (ctor 0x804078E0, vtable 0x806D5728): rough 0.75, bunker 0.75;
  - PT `0x8067C0A8` (ctor 0x804079DC, vtable 0x806D5770): 1.0.
  - Slot +0x44 (0x80409F90: rough +0x4C = 1.0, bunker +0x54 = 0.5 / 0.75 / 1.0, else +0x58) is a second per-lie value, not decoded, not used.
  - 0x8041E844 (lie 2: (2, 4, 0.6), lie 3: (2, 12, 0.7) into 0x8041E670) is a per-lie angle wobble, not decoded, not used.
  - Read live (clubMgr `*(0x806F5B40)`, club `*(clubMgr + 12 + 4 * *(clubMgr + 44))`, lie `*(u16)(cur + 176)`). The launch caps the ball speed at full launch × cap (log `golf lie penalty`), also in the older fallback `GolfLaunchApplyLocked`. The meter caps the fill and moves the full-power diamond onto the bar at the cap; the held shot keeps its own cap (`meterHitLieMax`).
- Built OK, smoke test alive (base_1797911100).

### 2026-12-21 · Run base_1797911541: putts speed-first; rough / bunker cap at 3/4 and 2/4 of the gauge, drawn like vanilla
- **User** (with a photo of the vanilla gauge in the rough): "Shot meter looks bad on the rough and bunker. Also, currently bunker is 1/4 and rough is 2/4. Should be bunker 2/4 and rough 3/4 ... the bar is just shrunk to the correct amount and the original bar is grayed out. As for putting, the backswing should not be the most important factor, hit speed should. currently it is impossible to hit the ball with low speed."
- **Log:** iron in the bunker `lie 3 max power 0.50 -> power 0.50`, in the rough `0.75`; the gauge reads distance (p^1.9), so they showed at 0.27 and 0.58. Putts: 1.1-3.5 m/s strokes read 17-82 cm of backswing (140 cm once) and rolled 5-35 yd.
- **Lie cap (`GolfLiePowerCap`):** the game's value (`GolfLieMaxPower`, unchanged) is now the fraction of full distance: power cap = value^(1 / `kGolfCarryExp` 1.9) (rough 0.86, iron bunker 0.69, wood bunker 0.48, SW bunker 0.86). Used by the launch and `GolfLaunchApplyLocked`. Woods in a bunker are 1/4 of the gauge (the game's 0.25).
- **Meter:** on a capped lie the yellow frame ends and closes at the cap, the rest of the frame is grey, the bar past the cap is a dark grey strip (channel 2), the diamond is hidden; the fill colours run teal → yellow up to the cap.
- **Putt:** head speed again (80 ms window, `GolfPuttEffectiveMps`), times 1 + 0.15 × (clamp(backswing / 0.40 m, 0, 2) − 1), capped at `kPuttMaxMps`. Putter contact gate 1.0 → 0.4 m/s, putter tap minimum 0.5 → 0.3 m/s. Live putter meter is head speed again. Log: `golf putt: head … backswing … x… -> effective …, flat roll … yd`.
- Built OK, smoke test alive (base_1797912185).

### 2026-12-21 · Run base_1797912556: rough / bunker lower the overspeed threshold (no distance cap)
- **User:** "The shot meter is still 3/4 when in a bunker instead of the correct 2/4. Also, the swing speed is not correct when in a penalty. All the bunkers do normally is lower the overspeed threshold. Let's do that."
- **Bunker 3/4:** the log's bunker shot was the SW (club 6, category 2). The SW is built by ctor 0x804078E0 called from 0x80409C14 with r4 = 6, r5 = 0 → table 0x8067C008, bunker `+0x50` = 0.75. So 3/4 is the game's value for the SW; irons are 0.50 (2/4), woods 0.25. Left as the game has it.
- **main.dol:** the gauge value 0x8041EAB4 = `*(this + 0x8C)` × lie value (power ≤ 1), or lie value + min(power − 1, 0.25) past it (not with category 3), so the bar's end is the lie value. The over-power curve 0x8040A324 uses threshold 1.0 instead of `*(param + 0x40)` (1.1) when the lie value is below 1. (0x80408028, which also reads the lie value, is a target / green aim helper; not decoded.)
- **Change:** the distance cap is gone (launch and `GolfLaunchApplyLocked`). `GolfOverspeed(mps, thresholdRatio)`; `GolfOverspeedThreshold(liePow, backswing)` = the head-speed ratio whose power (`GolfSwingPower`) reaches the lie's cap (`GolfLiePowerCap`, the shrunk bar's end), min with `kOverspeedRatio` 2.2; a backswing too short to reach the cap keeps 2.2. Rough irons with a full backswing: overspeed from ~24.6 m/s; iron bunker ~18.4 m/s. The meter uses the same threshold (red past the shrunk bar), fill otherwise unscaled. Log: `golf lie: lie N gauge … (power …) -> overspeed from … m/s`.
- Built OK, smoke test alive (base_1797912967).

### 2026-12-21 · Rough 3/4, bunker 2/4 for every club
- **User:** "The normal game doesnt affect swing power in a bunker or rough, just adjusts when the overspeed is 3/4 in rough, 2/4 in bunker. So what would be a 3/4 swing in regular game would be overspeed in bunker."
- `GolfLieMaxPower` now returns 0.75 (lie 2) / 0.50 (lie 3) for clubs 0-6; the club table value (woods 0.25, SW 0.75 in bunkers) is only logged (`golf lie N: club table value …`). Swing power is unchanged on every lie (since the previous change); a fill past the mark is an overspeed (`GolfOverspeedThreshold`).
- Built OK, smoke test alive (base_1797913118).

### Practice-swing overspeed sound (2026-12-21)
User: "Overspeed feels good, just make it where the overspeed sound is played even on practice swings."
`GolfPublishMeterLocked` (live meter, clubs 0–6, not holding a hit): when the live power passes full (the lie's
overspeed point, `GolfOverspeedThreshold`) a timer starts; if no club-face contact latches `meterHitAt` within
250 ms, `overspeedSoundPending` is set and `GolfOverspeedSoundApply` plays SE_GLF_TR_SwingOver (1464 + 1463 via
0x802B767C, same as a real overspeed shot). A real shot latches the meter at contact, so it plays only the launch's
sound. Re-armed after 0.5 s under full. Log: `golf practice swing overspeed: club N head X m/s -> sound`.

### Practice-swing meter hold (2026-12-21)
User: "Pause the shot meter after a practice swing for a short bit of time so that you can look at it."
`GolfPublishMeterLocked` live fill (`s_fill`): stays at its highest value for 2 s after the last rise, then falls at
2 power units / s as before (was: fell immediately). An overspeed practice swing holds the red bar for those 2 s.

### Frisbee Golf shot window check (2026-12-21)
User: "let's show the shot view that we did in regular golf in frisbee golf." The scene-15 path of `ShotWindowPublishLocked`
was already in place (armed by `DglState::inFlight`, set in the release `WsrDglDiskHeld_80207ee4`, cleared at the next
grip / stance lock; opens once the game camera is 5 m from where it was at release) but no Frisbee Golf run has happened
since it was added (last scene-15 run base_1797806832, where the flight camera ended ~110 m from the thrower, e.g.
(-44.6, 127.9, 961.4) vs throw (-488.6, 160.5, 1973.4) at f=3900). TEMP log `dgl-shotwin: flight ended, window never
opened (camera moved at most X m)` if a flight passes without it.

### Run base_1797915004 (Frisbee Golf): shot window opens; framing questioned; throws not written (2026-12-21)
- The shot window opened on most flights (`frisbee golf camera moved`); twice `dgl-shotwin ... camera moved at most 1.7 m` (short / missed throws).
- User: "The framing feels wrong. Is the predicted spot just wrong?" Findings: the launch `0x80208260` does no prediction
  (it only fills the phys body through getters 0x8020410C pos, 0x80204100 vel, 0x802040F4 spin, 0x802040E8 rot, then
  0x80204118 stores a word); our write replaces those right after it. On the first throw the game camera sat still at
  (-327, 118, 715), partway down the throw line, turning to follow the disc; its last logged forward (0.76, -0.17, -0.64)
  pointed at the landing spot (142, -12, 244). Camera code not found yet (disc getters 0x8020784C vel / 0x802078E4 pos;
  callers 0x80201038, 0x8020222C, 0x80202AD8, 0x801FE368, 0x8021318C).
- **Bug:** about 10 of 15 throws opened the window (so `WsrDglDiskLaunch_80208260` ran and set `inFlight`) but logged no
  `dgl launch`, so the `hasRig && phys && body` block was skipped and the disc flew on the game's own throw (in the run's
  logged throws `gameVel` and ours differ by up to ~90 deg). Same pattern in base_1797806832 (6 launches / 19 locks).
- TEMP logs: `dgl-launch-skip` (why the write was skipped) and `dgl-camtrace` (every 15th flight frame: disc, camera, angle
  of the disc off the camera's centre, window state).

### Run base_1797915606 (Frisbee Golf): throws were written after all; camera placed from the game's own throw; distance (2026-12-21)
- Correction: every throw was written. The "dgl launch" lines were split by interleaved stderr (`wsr-vr] dgl launch` without
  `[`), so a `\[wsr-vr\]` filter dropped them. No `dgl-launch-skip` lines; base_1797915004 has 15 launches.
- `dgl-camtrace`: before the cut, the camera stays at the thrower (disc 4–15 deg off centre). After the cut (~50 frames) it
  jumps to a fixed spot and keeps the disc within ~1–9 deg. That spot is ~230 u left of the **game's own** throw path
  (`gameVel`), not ours: throw 1 (gameVel (-0.36, -0.86) vs ours (0.39, -0.88)) put the camera at (-945.6, 102, 1447),
  690 u left of our path, 87 m from the disc; throw 4 (both close) put it ~230 u left of both. The launch stores its throw
  only in the phys body, which we overwrite right after it, so the camera must read it inside the launch. Last call there:
  0x80209608 `*(disk + 0x1E4)` vtable slot +8 (listener set by 0x80203B54 from 0x801FE7AC r5 = player-list entry + 0x1A0,
  via 0x801FF314). TEMP `dgl-listener` logs its address for a hook.
- Distance (user: "are our discs going too far?"): launch speed = base + hand m/s × slope, clamped to the disc's range;
  the slopes reached the top at ~7.5 m/s and the hand speed was capped at 120 u/s (~8 m/s), so most throws were full
  power. Now full power at 14 m/s (`kDglFullPowerMps`, slope = (max − base) / 14 per disc) and the hand cap is 25 m/s
  (`WsrDglDiskHeld_80207ee4`). Frisbee Dog's copy of the cap (scene 7) is unchanged.

### Run base_1797916189 (Frisbee Golf): flight camera re-aimed from our throw (2026-12-21)
- Power now varies with throw speed (driver launch 0.53–0.96; `swingMps` 4–25).
- `dgl-listener`: `*(disk + 0x1E4)` = the player's sub-object (+0x1A0), vtable 0x806B70E4, slot +8 = 0x80203AF4 (`addi r3,-0x1A0;
  b 0x8020221C`) -> 0x801FF874(*(r13 - 0x3598), *(player + 0x1E8) = disk) -> 0x80201038(*(r13 - 0x3590), disk), which reads
  the disc velocity (0x8020784C) and calls 0x80213A80(cam = *(*(r13 - 0x35A0) + 0x4B4), &vel, f1 = f2 = *(r2 - 0x5274)).
  0x80213A80 -> 0x80213A30 stores vel at cam + 0x6C..0x74, f1 / f2 at + 0x7C / + 0x80, clears + 0x54 / 0x58 / 0x88..0x90 /
  0xA0 / 0x5D / 0x5E, sets + 0x5C = 1, then calls cam vtable + 0x24.
- Fix: `WsrDglDiskLaunch_80208260`, after our body write, calls 0x80213A80 again with our launch velocity (SDA2 r2 =
  0x806FE720, r13 = 0x806F87C0). Log: `dgl flight camera re-aimed`. 0x80201038's other call (0x80220DF0 -> 0x801C4AB8) is not
  repeated. TEMP `dgl-listener` / `dgl-launch-skip` removed; `dgl-camtrace` kept to check the framing.

### Run base_1797916719 (Frisbee Golf): shorter throws fixed with a concave power curve
- User: "too many shots fall short. Some are correct, but some are not". Every throw had its camera re-aimed (`dgl flight camera re-aimed` once per launch), and the shot window opened on every long throw.
- Driver hand speeds in this run: 6.1-12.5 m/s. The linear ramp (full power at 14 m/s) gave 0.62-0.90 of the disc's speed range, while the game's own launch speeds for the same throws were about 0.94-1.07.
- `DglComputeReleaseFromHistoryLocked`: launch speed = base + (max - base) * (handMps / 12)^0.6, clamped to [min, max]. 6 m/s gives 66 % of the range, 8 m/s 78 %, 10 m/s 90 %, 12 m/s or more 100 %. The per-disc min/base/max values are unchanged (top speed stays the same, so full-power throws go no further than before).
- Follow-up (user: "decrease that from 12m/s to 10m/s"): `kDglFullPowerMps` = 10, so 6 m/s gives 74 %, 8 m/s 87 %, 10 m/s or more 100 %.
- Run base_1797917398 (user: "Make it closer to original game"): the game's own driver speeds for the same throws were 0.93-1.08 even at 4.8 m/s hand speed, ours 0.74-0.96. `kDglPowerCurve` 0.6 -> 0.35: 5 m/s gives 78 % of the range, 7 m/s 88 %, 9 m/s 96 %, 10 m/s 100 % (driver 0.83 / 0.89 / 0.94 / 0.96). Top speeds unchanged.

### Frisbee Golf: disc at a wrong angle for a moment after Disc Select (2026-12-22)
- User: "When you select a frisbee, it is a weird angle for just a second".
- `DglObservePosture` only wrote the tracked-hand disc pose while the state-1 update `WsrDglDiskHeld_80207ee4` (0x80207EE4) had run within the last 2 guest frames. That update is gated off while Disc Select is open (`*(DglPlayerMgr + 1479) != 0`) and may not run for a moment after it closes, so the game's own hand pose showed.
- Fix: when that recent held pose is missing, the disc is not in flight (`g_dgl.inFlight` false), the rig pose is valid and the view is first-person immersive, `DglObservePosture` computes the hand pose itself with `FldComputeHandDiscWorld` (same eye position, stance yaw and scale as the held hook) and writes it into the `WS2_dgl_disk*` model.
- TEMP log `dgl-disc-fallback: <model> posed in hand (run of N draws)` shows when this path is used; remove after the check.
- Run base_1797922257: the fallback ran on the draws right after Disc Select (`WS2_dgl_disk_ap_white` / `WS2_fld_disk_white` for 300+ draws while the menu was open, then single draws after each pick); user: "Great!". TEMP `dgl-disc-fallback` log removed.

## Phase 3 · Bowling resumed (2026-12-22)

### Hall side walls added (no headset run yet)
- **User:** "As it turns out, I believe that the bowling alley does not have sides so we will need to add them."
- **Confirmed from the disc** (`Stage/BwlScene/Normal.carc`, `G3D/bwg_field.brres`, per-shape vertex-array bounds with scratchpad `mdlshapes3.py`): neither hall model has anything standing along the sides.
  - Floors, lanes and gutters: x −194.3 … 194.5.
  - Front roof (`roof_front_mdl`): x −209.9 … 193.8, y 18.4 … 46.69, z −181.6 … 26.9. Back roof (`back2`): x −230 … 210.
  - End walls only: pin-end `inside_back_mdl` (x ±204.2, z −222.8 … −182.8) and the hall back wall `back1` (x −230 … 210 at z 160).
  - So the eyes saw the clear colour at both sides.
- **Aurora:** new guide flag `AURORA_GUIDE_QUAD` (16, `cockpit::kGuideQuad`): each segment's two points are opposite corners of a solid two-sided quad (vertical when the corners differ in height, else horizontal along the seat's X/Z), in the opaque depth-tested overlay with the hands.
- **Policy:** `BowlPublishHallWallsLocked` (guide channel 6, scene 9 only, first-person immersive with the Bowling rig pose) publishes, in world units converted to the seat frame (yaw 0: `(world − eye) / upm`):
  - walls at x = −210 and x = +194.5 from z −223 to 160, in 12 panels: wainscot y −1 … 9 (brown), wall 9 … 40 (beige, alternate panels 10 % darker), top band 40 … 46.7 (dark);
  - the floor strip left of the floor (x −210 … −194.3, y −0.5).
  - 73 quads. The channel lapses 200 ms after the last publish, so it disappears on leaving scene 9.
- TEMP `bwl-hallpos` logs each `bwg_field*` model's world translation once, to confirm the hall is at the world origin as the walls assume.

### Run base_1797924282 (first wall run): walls not seen
- **User (5 headset screenshots):** "Wall is not there." Both sides still show black beyond the lanes and beyond the back area's carpet. The back half of the hall (seats, ball racks, carpet) now draws. A black rectangle shows in the ceiling over the player.
- **Log:** `bwl-hallpos`: all three hall models at world (0, 0, 0), x scale 1. So the wall positions are right. The stance locked at (0, 0, 20). So `BowlPublishHallWallsLocked` was publishing.
- **Suspect:** the overlay pass. Aurora draws the cockpit only when `cockpit.active` and a full-view perspective pass offered a depth mapping (`cockpitDepth`, taken from the last such pass). Bowling has extra passes (floor reflections, a `z_clear` box `alpha_z_mat` ±550 u in both hall models, 128/256 bakes).
- **This build, TEMP diagnostics:**
  - Aurora `bwl_walls_diag` (common.cpp, both eye paths): every 3 s while guide channel 6 is fresh, logs `bwl-walls diag (...)`: cockpit.active, the depth row used (z, c), upm, and every pass that offered a depth row.
  - Policy `bwl-walls publish`: every 3 s, the quad count, eye, upm and the first quad in seat metres.
- **User also asked:** whether the extra Mii bowling on an adjacent lane can be repeated on more lanes. Not started; it needs the Bowling code that spawns the neighbour bowler found first.

### Run base_1797925164: why the walls never drew; wood walls and a locked HUD
- **Cause 1:** the per-frame publish block passes `immersive`, which is true only for scenes 2, 3, 4, 7, 11, 14 and 15 (it also gates subview exclusion). Scene 9 is not in that list, so `BowlPublishHallWallsLocked` never published (no `bwl-walls publish` line in the run although the stance locked). It now gets `SelectPresentation(g_policy) == ImmersiveRace` directly; the shared list is unchanged.
- **Cause 2:** guide channel 6 is the menu pointer beam (`openxr_input.cpp`, translucent tube). The `bwl-walls diag` lines were the beam. Aurora now has 8 guide channels (`kGuideChannels = 8`); the walls use channel 7.
- The diag still showed something to watch: the overlay depth row usually came from pass 3 (z 0.0001, c 10.001 = reversed depth, near 10 u), but in one sample from pass 16 (c 1.0). A frame taking its row from pass 16 would draw the overlay with the wrong depth.
- **Walls (user: "I suggest using the striped ceiling texture as the wall texture"):** new flag `AURORA_GUIDE_WOOD` (32, `cockpit::kGuideWood`) with `AURORA_GUIDE_QUAD`. The quad is unlit; its vertex colour carries its own metres (along, up, −1), and the opaque cockpit fragment shaders (single and multiview) shade such vertices with a procedural striped wood pattern in the ceiling's colours (planks every 9 cm, soft light blotches). It imitates the ceiling; it is not the game's texture.
  - Now three quads: the left wall (x −210), the right wall (x 194.5), each z −223 … 160, y −1 … 46.7, and the left floor strip.
- **HUD (user: "lock the hud in place for bowling"):** Aurora `aurora_set_stereo_hud_follow_locked(bool)` (`g_stereoHudFollowLocked`) turns off the HUD screen's lazy follow, so the screen stays where it is in the seat frame. Unlike `aurora_set_stereo_hud_follow(false)` it does not switch on the menu-scene draw classification. `WsrVRObserveSceneCreate` sets it for scene 9 only.
- TEMP `bwl-hallpos` removed (hall confirmed at the origin). TEMP `bwl-walls publish` / `bwl-walls diag` kept for the next run.

### Run base_1797926097: crash on close, side pins, throw (2026-12-22)
- **User:** "Whenever you try to close the game it says this" (fatal popup: access violation reading host 0xFFFFFFFFFFFFFFFF "while executing func_80006310"). "Many pins off to the side are still culled. The bowling ball throw is quite bad. We need to get it working properly."
- **Crash on close:** `crash_seh.txt` in runs base_1797922257, base_1797925164 and base_1797926097 (none before 2026-12-22 00:56): a guest thread (active target `OS::ReceiveMessage`, PC 0x8015B220 / 0x00000000, sound voice callbacks on the stack) faults while the process is already exiting through `ExitForAuroraWindowClose` (controllers released, pipeline caches stored, then `ExitProcess`).
  - **Fix:** `g_runtimeExitInProgress` (system_bridge.h/.cpp), set first thing in `ExitForAuroraWindowClose`. `ReportFatalSehAndExit` (main.cpp) then logs one line `fault on a thread during exit ignored` and parks the faulting thread (`Sleep(INFINITE)`) until `ExitProcess` ends it, instead of the popup and fatal log. Faults before the exit starts are reported as before.
- **Walls:** no comment from the user this run.
- **TEMP diagnostics for the next run (scene 9, logging only):**
  - `bwl-owner` (`BowlingPostureCensus`): at each throw's first fast down-lane posture (up to 4 throws), the ball physics body (MEM1/MEM2 copy of the ball's LOCAL translation), 32 words around it, and up to 10 pointers into it (0..0x60 before the position) with 16 words of context, to find the owner object and its vtable, then the release function to hook.
  - `bwl-pinlanes`: every 2 s, pin postures counted per lane (x / 16.5 u; 0 = player's lane), to tell whether side lanes' pins are never posed by the game or posed and culled at draw time.

### Run base_1797926698: close is clean; throw and pin findings
- **Close:** no `crash_seh.txt` and no `fault on a thread during exit` line: the game closed cleanly.
- **`bwl-owner`** fired during the in-hand swing (ball z 12..21, steps 0.4..2.1 u), not after release. Its copies of the ball position:
  - 0x807E6E0C.. (three copies): the main thread's stack (back chains 0x807E6Exx, saved LRs 0x804F6128, 0x804CBD88, 0x804D12CC, 0x804D27A4, 0x804C81F8, 0x8024E404). These are the Bowling functions on the call path that poses the ball, not an object.
  - 0x8138BC50: an object with vtable **0x806BF048** at −0x10 (methods 0x802BACEC, 0x802BA6F8 …; 0x802BA6F8 works on `*(r13−0x3098)+0x610`), position at +0x10 and per-frame velocity at +0x1C. Most likely the ball's 3D sound actor (position + velocity for the rolling sound), **not** the physics body that the earlier notes called "ball physics body".
  - 0x972443D4: an object with vtable **0x806DEA48** (slots 0x804C5760, 0x8024D420, 0x8024D404, 0x801D0E74, 0x801D0E78, 0x804C57A0, 0x804C5648), holding the start spot (2.5, 0, 20), the ball position, the pin-deck z −182.88 and a camera eye/target ((2.5, 8.75, 42.9), (2.5, −15, −150)): a ball-follow camera/view object.
- **`bwl-pinlanes`:** only lane 0 (the player's) gets `bwg_pin_*` postures (≈ 120 per second: 10 pins plus LODs). `bwl-draw-sum`: about 12 pin draws a frame, and `bwg_field_pin` (one shape, x ±173.4: a low-poly pin set for every lane) drawn every frame while the game camera faces down the lane. So other lanes' pins are that one static model, not moving pins.
- **This build:** `bwl-owner` now triggers past the foul line (z < −5, step > 0.3), skips the stack range 0x807E0000–0x807F0000 and the sound actor, and leaves stack frames out of the pointer search.

### Side pins "pop out as the ball goes down the lane" (user, 2026-12-22)
- From the earlier `bwl-draw-sum` lines: `bwg_field_pin` (the static low-poly pin set for all lanes) is drawn once per frame through the whole roll, and the game camera stays near the foul line (z ≈ 3..7) while the ball rolls. `pin_conveyer` (14+ instances) is a small box (`hako`, ±5 u), not pins.
- So the draw is not dropped. Next check: which camera it is drawn with. If, during the roll, it is drawn only through a pin camera (an offscreen or inset pass) instead of the main view, the eyes lose it.
- TEMP `bwl-pincam` (wsr_vr_culling.cpp `BowlDrawProbe`): the G3D camera matrix in use when `bwg_field_pin` draws (OPA), logged when that camera moves > 2 u, 80 lines.

### Run base_1797927316: ball rigid body found; side pins logged per object
- **Ball rigid body:** heap block (MEM header `UD`, size 0x108) at 0x8138BA4C in both throws. Vtables 0x806CFE10 (+0), 0x806CFE1C (+4), 0x806CFE2C (+0xC); methods in a shared physics library (0x80376C64, 0x803795EC, 0x80379698, 0x80376F2C …). Fields: position +0x10, velocity per physics substep +0x1C (−0.212 u while the ball posture moves 0.85 u a frame: 4 substeps), +0x28 zero, 3×3 rotation +0x34, then 1, 0, 0, 4.0, 0.004, y.
- Also seen: a ball-follow camera object (vtable 0x806DEA48) holding the start spot, the pin deck z −182.88 and the follow camera eye.
- **Throw input today:** the game reads the throw only from the emulated Wii Remote (`resort_wiimote_kbm.cpp`: forward hand speed pushes the accelerometer, Right Grip = B).
- **`bwl-pincam`:** `bwg_field_pin` is always drawn with the main camera (idx 0), which follows the ball from z 42.9 down the lane. The user says the neighbour-lane pins are physics bodies (they get knocked over), so they are `bwg_pin_*` ScnMdls, not the static set. `bwl-draw-sum` undercounted them: its 96 records fill up.
- **This build (TEMP):**
  - `bwl-pinvis` (wsr_vr_culling.cpp): every drawn `bwg_pin_*` is registered; logs `gone` / `back` with world x/z and ScnObj flags `+0xCC` and the game camera, plus pins drawn per lane every 2 s.
  - `bwl-body` (wsr_vr_policy.cpp): finds the rigid body by vtable triple + position, logs it every frame between z +25 and −30 with the right grip state, to find the release frame and its fields.
  - `bwl-owner` is switched off.

### Run base_1797928017: release data, 1:1 throw write, side pins still unexplained
- **`bwl-pinvis`:** only 12 `bwg_pin_*` ScnMdls ever draw, all on the player's lane (x 0, z −186.8; two LOD copies of the head pin swap in turn). No neighbour-lane pin goes through the ScnMdl/ScnMdlSimple draw procs (0x801930C0 / 0x8018FCD0). `bwg_field_pin` is one static shape with one bone (`pin_74_10set_all_loc`), drawn every frame with camera 0. So the neighbour pins the user sees as physics bodies are drawn some other way (not found yet); a screenshot of before/after is needed.
- **`bwl-body` (throw 2):**
  - The game frees the ball at z ≈ 14.9, y 3.8, with velocity (0, −0.028, −0.172) per substep.
  - Gravity adds −0.016 per substep each frame; the ball bounces at y 1.08 (= ball radius 1.075 u → **10 u/m**, matching the 18.29 m lane to the head pin at z −186.8).
  - It then rolls at −0.208 → −0.203 per substep (4 substeps a frame: 0.83 u per frame ≈ 5 m/s), with no sideways velocity (straight, no hook). +0x28 stays 0.
- **1:1 throw (this build, `BowlThrowSampleLocked` / `BowlApplyThrowToBody`, wsr_vr_policy.cpp):**
  - The right hand is sampled every frame (seat_from_grip, published_ns).
  - On the grip's release (squeeze 0.6 / 0.4 hysteresis), it latches the hand velocity over the last ≥ 60 ms, the twist about the lane axis, and the hand position.
  - On the first ball posture where the body moves down-lane (vz < −0.02, z > 0) within 0.6 s, it writes:
    - position = the hand (stance eye + seat × upm), x clamped to ±4.4 (lane centre x 0), y 1.075..9.1;
    - velocity = hand m/s × 10 u/m / 240, clamped (vz −0.45..−0.06, vy −0.25..0.03, vx ±0.08).
  - **Hook (non-vanilla):** past z −50, rolling (y < 1.3), sideways push −0.27 u/s² per rad/s of twist (counter-clockwise curves left), vx capped ±0.06, until z −178.
  - Logs: `bwl-throw grip released …`, `bwl-throw written …`, or `… did not free the ball`.
  - The body is now kept while its vtables stay (no position test until the ball rolls).
- **Not done:** the ball in hand still follows the hidden Mii's swing, not the tracked hand.
- **Run base_1797928561:** no `bwl-throw` line. `DrivingSnapshot::hands[1].tracked` and `squeeze` are only filled for the driving cockpit, so the release was never seen. The sampler now uses `grip_valid` and the grip from `OpenXRReadWiiRemote` (right grip or B), as Frisbee does (`FldObservePosture`).
- **Run base_1797928847 (screenshots):** neighbour lanes show partly knocked-down pin sets, and a yellow ball rolls down a lane on the right. So the other lanes have computer bowlers whose balls knock their pins over (vanilla). Their bowler Miis are not seen.
- **Run base_1797928847 (`bwl-throw`):**
  - The game frees the ball by itself at the bottom of the swing (z ≈ 2.3, vel (0, 0.03, −0.22)).
  - The player opens the grip later, at the top of the follow-through (hand 0.3 m above the head, moving up 5.5 m/s and back 5.4 m/s). Five of seven releases were therefore missed ("did not free within 0.6 s"); one was written at 1.6 m/s from 9 u high.
- **Rewrite (this build):**
  - Once the game frees the ball with the grip still closed, the ball is held in the tracked hand: body position = hand (clamped to the lane, y 1.075..10, z −2..30), velocity 0, every frame. Up to 3 s; after that, or if tracking is lost, it is released at 5 m/s.
  - When the grip opens, the ball leaves from the hand with the swing's speed: the peak down-lane hand speed over the last 0.4 s (velocities over ≥ 40 ms spans), with that moment's sideways part. vy is clamped to 0 or below.
  - A grip opened ≤ 0.6 s before the game frees the ball is written on the free frame.
  - A new grip press starts a new throw. The hook is unchanged.
- **Close hang (user, 2026-12-22: "it keeps hanging after pressing the red x"):** `ExitForAuroraWindowClose` (aurora_events.h) now:
  - starts a 4 s watchdog that calls `TerminateProcess`;
  - after saving settings, window placement and pipeline caches, flushes every C stream (`fflush(nullptr)`) and calls `TerminateProcess` itself, skipping ExitProcess's DLL detach pass (OpenXR runtime, Vulkan driver), where the close could stall.
  - Logs `[runtime] window closed: state saved, ending the process`, or the watchdog line.
- **Run base_1797929488 (user: "The 1:1 does not feel good"):**
  - The close now logs `window closed: state saved, ending the process`, with no hang.
  - In all 10 throws the grip opened before the game freed the ball, so it was never held. The write pulled the ball back to the hand (up to 10 u high, 10–20 u behind where the game had it). Peak hand speeds of 11–16 m/s pinned 8 throws at the 10.8 m/s cap. Twist readings up to ±10 rad/s.
  - **Now:** the ball's position is never rewritten at release (it stays where the game, or the hand while held, put it). Speed = 2 + 0.45 × (forward hand speed − 2), 2..8.5 m/s. Direction = half the hand's sideways angle, ≤ 3°. The game's vertical speed is kept.
  - Hook only above 1.5 rad/s of twist, clamped to ±8, at 0.15 u/s² per rad/s (was 0.27).
- **Run base_1797979172 (user: "They still spin off to the side with very little power. Revert the power decrease as i was purposely throwing extremely fast earlier. Also, it still feels like I'm throwing the ball using wii motion plus not 1:1"):**
  - Throw 1 (hand 8.9 m/s) got no write at all: the cached body was dropped as "far from the ball" during the swing and found again only at z -9. The game's own throw then curved from x +2.6 into the left gutter (x -6.1 in the pit), so part of the sideways drift is the game's own curve.
  - Our direction cap of 3 degrees was also too wide: over the 187 u to the pins it is 9.8 u, and the lane half-width is about 5.2 u.
- **Rewrite: the hand owns the ball (`BowlDriveBall`, called from the scene 9 posture dispatch; replaces `BowlApplyThrowToBody`).** States:
  - **InHand:** the drawn ball (ScnObj LOCAL +0x0C and WORLD +0x3C) is posed at the tracked hand while the game's ball is at the bowler. A body the game already freed is pinned to the hand (max 3 s).
  - **Flight:** the grip opened (swing >= 1 m/s) but the game has not freed its body: we fly the ball from the hand (gravity 0.004 u/substep^2, measured from the game's falling ball). If the game never frees one within 1.5 s, the ball goes back to the hand and that is logged.
  - **Lane:** position and velocity are handed to the body when the game frees it. Until z -178, |x| > 5.2 or a lost body, vx is held on the launch line, which cancels the game's curve.
  - Speed = peak forward hand speed over 0.4 s, 1:1, 2..10.8 m/s. Vertical -2..0.5 m/s.
  - Aim assist: x at the pins = 0.35 x release x + 6 u x (swing angle beyond 5 degrees, full at 30).
  - Wrist-twist hook removed. The player's floor reflection is not drawn while the ball is in the hand or in our flight.
  - All bodies with the ball's vtables are kept as candidates (rescan at grip press); the freed one is matched to the game's ball.
  - Logs: `bwl-throw grip opened / launched from / body ... takes the ball / end of the line / never freed`. Smoke test does not reach Bowling; needs a headset run.
- **Run base_1797979711 (user: "Some swings it pops up the menu and doesn't register. My lane's pins sometimes become invisible. Also move me closer to the lane."):**
  - **Missed swings (2 of 4):** the game let go of the ball during its own Mii's backswing and flung it behind the bowler (game ball at z 36, camera turned round). Our flight timed out ("never freed") and the turn restarted. The Mii swings later than the hand, so our B release reached it too early.
  - **Fix:** `WsrVRBowlHoldB` (used in `StepOpenXR`, scene 9): after the launch B stays pressed until the game's ball swings forward (z < 12, step < -0.25 u per frame), the game frees it by itself, or 0.6 s pass; plus 5 reads of grace. During a throw a body moving backwards is taken over too. The `takes the ball` log now has the game's vz and the delay after launch.
  - **Pins:** `bwg_pin_*` were drawn only on frames with `bwg_field_front`; both dropped to 0 while the game camera faced back (after a backward throw, and on the ball-return camera).
  - **Old bug found:** `BowlHallQueueFill` tested the byte at r13-13124 the wrong way round. 0x8024E374 returns without queuing when it is NON-zero (0x8033AFA8 sets it to 1 for catch-up ticks and clears it for the last one). So the fill had never added a hall half (no `bwl-hall queue +` line in any run). Fixed.
  - The fill now also queues the player's pins (kind 3): the last set the game queued together with `bwg_field_front`, whenever it leaves that half out.
  - **Stance:** the eye stands 12 u (about 1.6 m) further forward: z 8 instead of 20, foul line at z 0. Launch z clamp is now -8..30.
  - To check in the next run: `bwl-hall queue +` lines, `bwl-group insert FAILED`, pins and hall while the game camera faces back, and no "never freed" lines.
- **Run base_1797984926 (user: "most swings are still not counted, but throwing feels about right"):** 3 of 5 launches ended in "never freed". `bwl-hall queue +` lines now appear (the fill works).
  - **Player's throw controller 0x804E9D20** (object = scene +352; analyser `swing` = +0x518, ball +0x51C; +0x4E8 swing started, +0x4E9 thrown, +0x4EA thrown backwards; minimum speed +0x474 = 0.01). It calls the swing analyser **0x804E874C** (swing r3, samples r4, count r5, B held r6), throws when `swing+0x10` is set, through the ball launch 0x804DB054 (also used by the NPC bowlers, 0x804D3E0C).
  - **Analyser:** state `swing+0x1C` (0 waiting, 1 swinging, 2 thrown, 3 cancelled). With the auto-release flag `swing+0xB99C` set, it finds the release point itself; B let go before that point, or within 11 frames after it, cancels: state 3 and `swing+0xA138` = 1. The turn update 0x804F3DD4 reads that byte (0x804E9CF8) and goes to phase 4, so the turn restarts. State 0 also ignores B after 120 samples without holding still (`swing+0x68`).
  - **Fix (wrapper on 0x804E874C, `WsrVRBowlSwingBefore/After`, first person only):** the flag is off, `+0x68` is cleared in state 0, and B counts as held in state 1. When the hand launches the ball, the writes of the analyser's own forced release (0x804E9150..0x804E9174) are made, with angle `+0x28` = 3.05 rad and speed `+0x58` / `+0xA134` = 14. Our launch then replaces the freed body's velocity as before.
  - `WsrVRBowlHoldB` now lasts until the analyser has thrown (the 0.6 s limit and ball-step test are gone). A grip opened while the analyser is not running (last call > 10 frames ago) or has already thrown leaves the ball in the hand (`ready=0`).
  - Opening the grip without a swing (< 1 m/s) no longer cancels: the ball stays in the hand.
  - Logs: `bwl-throw analyser state a -> b (cancelled=c)`, `game told to throw`, `ready=` / `swingState=` on `grip opened`. Smoke test does not reach Bowling; needs a headset run.
- **Run base_1797985683 (user: "Feels good but any slow throw has absurd curve. Also, when the pins reset, you often cannot see them."):** every launch was taken over by the body within 34 ms (no "never freed"): missed swings are fixed.
  - **Curve:** no `end of the line` line in any run, so the line hold ended early. `BowlDriveBall` also ran for a spare ball on the rack (`bwg_ball_green` 0x810E2C00, first seen at (8.8, 3.5, 42.9)), drew it in the hand, and read it back at the bowler while the real ball rolled, which ended the Lane state just past the foul line. The game's spin then bent the ball (throw 1: aimed at x 0.46, reached x 3.4 at the pins).
    - Balls with z > 35 are ignored; in the Lane state only the ball within 12 u of the body counts; the state ends when the swing analyser is reset for the next turn (state 0).
    - The game's spin is not applied any more: `swing+0x11` (spin and sideways push, 0x804DADC0) and `swing+0xA154` (second spin, 0x804DAB48) are cleared after each analyser call.
  - **Pins:** each `bwg_pin_*_10` model is one set of ten pins (a lane's worth), with the triangle count as LOD. The sets are posed every frame by 0x804DE574 -> **0x804D02D8**, which tests each pin (radius 4) against the game camera with **0x80372F38** (view r3, centre r4, radius f1) and writes an all-zero matrix when it is outside. So the set was drawn with invisible pins whenever the game camera looked away. A wrapper returns 1 in Bowling first person with VR culling off. Also used by 0x804D14F8, 0x804D2AD8 and 0x804D4B44 (NPC bowlers), so neighbour lanes' pins and bowlers may now show up too.
  - Built, smoke test passed; not yet seen in Bowling. Next run: `end of the line` lines with x near `x at pins`, pins during the reset, frame rate.
- **Run base_1797986615 (user: "pins still invisible. Make it so that when twist wrist during throw, ball curves."):** straight roll confirmed: 3 of 3 balls reached the pins within 0.05 u of `x at pins` (6.2 to 10.2 m/s).
  - **Pins, second cause:** the player's set (update **0x804D0894**, vtable 0x806DF0E0) has two copies of its pins: `+8` (0x810D0D20) and `+0x10` (0x810D1B60); `+0xC` is the floor reflection (`bwg_pin_286_10`). While the strength `*(r13-0x27D8)+0x50` is above 0 (getter 0x804C4B7C, flag r13-0x5C68), it queues `+0x10` instead of `+8`. In the log that is from the reset until just after the release. That copy is in scene group 0x80D050C0, the hall is in 0x80CFAAE0; probably a layer the eyes do not get (not proven). The getter is inlined by the translator, so a wrapper on it never runs; the wrapper is on 0x804D0894 and empties `+0x10` during the call in first person. Log: `bwl-pinset ... keeps its main pins`; `bwl-pinvis` should no longer show 0x810D1B60 in first person.
  - **Wrist curve:** `BowlThrow::releaseTwistDeg` = turn about the forearm (grip pose -Y) summed over the last 0.35 s before the grip opens, + = clockwise seen by the bowler. Nothing under 12 deg, 4 u (40 cm) at the pins from 55 deg. Offset = curve * s^2 along the lane, so the size does not depend on speed. The game's own spin stays off. Log: `twist N deg -> curve N u` on `launched from`.
  - Built, smoke test passed; pins and curve not yet seen in the headset. Dead zone and strength are first guesses: tune from the logged twists.
- **Run base_1797987664 (user: "The miis behind the player are not present all the time. Also, theres a weird flicker on the things behind the player. Also the curve is too little"):** 17 throws. The second pin copy no longer shows up in first person (user did not mention pins).
  - **Curve:** the measuring works: straight throws read 5-6 deg (one 18), meant twists mostly 28-45, up to 138. They gave only 1.7-3 u. Now nothing under 10 deg, 9 u (90 cm) at the pins from 55 deg on (30 deg = 4 u, 40 deg = 6 u). The lane half-width is 5.2 u, so a full twist from the middle ends in the gutter.
  - **How the game draws Bowling:** update 0x804F5888 (scene) calls **0x804C809C** (display = scene+8), which calls the draw method (vtable +0x10) of each object: hall `+4` (0x804D269C), waiting players `+0x98` x4 (0x804D68F8), spectators `+0x50` x18 (0x804D4B44), walking Miis `+0x1D4` x4 (0x804CF748), rack balls `+0x1C4` x4 (0x804D14F8), neighbour pins `+0xC4` x64 (0x804D2AD8), and more, behind the switch bytes `+0x1E8..+0x1F9`.
  - **Missing Miis:** **0x804F323C**(scene, hide) runs every frame in phases 3, 6 and 8 with hide = 1 while the game camera looks down the lane (camera `+0x264`). It clears r13-0x27A0 (0x804D4B44 then skips each spectator whose state `+0x34` is 0, sitting idle), the shown byte `+0x30` of the waiting players and `+0x9C` of the walking Miis, sets display `+0x1F9` (player's pins) and the hall mask `+0x4C` to 5 (models `+0x2C`: bit 0 front, bit 2 pin set) instead of 8 (bit 3 `bwg_field`).
  - **Flicker, most likely causes (seen in the code, not proven by the log):** idle spectators dropped in and out as their state changed; `BowlHallQueueFill` added the missing hall half without the game's own per-frame model update (0x8024E3AC) and at another place in the list; and it drew `lane_alpha` and `lane_alpha_etc` on the same lane for up to 30 s after the game swapped them (hall `+0x50` = lane using `lane_alpha`).
  - **Fix (wsr_vr_culling.cpp, first person only, bytes restored after each call):** wrappers `WsrBowlHallDraw_804d269c` (mask | 0xD, so the game poses and queues both halves), `WsrBowlSpectatorDraw_804d4b44` (r13-0x27A0 = 1), `WsrBowlWaitingDraw_804d68f8` (the last shown/hidden choice made while not hiding, so the current and next bowler stay hidden) and `WsrBowlWalkerDraw_804cf748` (`+0x9C` = 1). All four are reached only through their vtables. The fill no longer adds `lane_alpha*`; for the hall halves it is now only a fallback.
  - TEMP log `bwl-behind` every 10 s: draws per kind and how often the game wanted them hidden. Expect the `bwl-hall queue added` count to grow far more slowly (pins only).
  - Built (exit 0), smoke test alive at 10 s (run base_1797988299, menus only, no headset); none of this has been seen in Bowling yet. Next run: all Miis steady behind the player, no flicker, curve strength.
- **Run base_1797989173 (user: "It curves even when I throw straight. Also, the geometry behind the player still flickers"):** 4 throws.
  - **Curve:** twists read 74, 43, 12 and 26 deg, curves 9.0, 6.5, 0.4 and 3.1 u; the first two went off the lane (x 5.2). The measure (turn about the grip pose's -Y, last 0.35 s) most likely took in arm swing and follow-through (the samples were not logged, so this is not proven). **Now** the axis is the line from the right shoulder (head + 0.17 m right, 0.22 m down) to the hand, the window is 0.25 s before to 0.10 s after peak hand speed, and the curve starts at 25 deg and reaches 9 u at 75 deg. TEMP `bwl-twist` logs both measures and the swing's samples, for tuning.
  - **Flicker:** `bwl-draw-sum` shows both hall halves drawn once every frame, so nothing was dropping out. `bwg_field_front` has `z_clear` (polygon398, opaque list priority 4, Z compare ALWAYS with write, a box of +-550/199/564 u) that wipes the depth after the floor reflections. The game gives both halves opaque priority 2 (0x804C8F88 / 0x804C8FA0, setter 0x8024E150, ScnObj +0xD0) and they share an origin, so the sort compare 0x8018F130 ties and the order depends on the rest of the list. When `bwg_field` came first, its depth was wiped and things behind it (and our side walls) drew over it.
  - **Fix:** `WsrBowlHallDraw_804d269c` sets `bwg_field`'s opaque priority to 3, so it always draws after the front half. TEMP `bwl-behind opaque order: front first N, field first N` (expect field first ~0).
  - Built (exit 0), smoke test alive at 10 s (base_1797989465, menus only); neither fix seen in Bowling yet.
- **Run base_1797989613 (user: "Make the player mii invisible not just semi transparent and make the ball before throwing opaque not semi transparent. Also area behind still flickers"):** 8 throws.
  - **Curve:** the arm-axis measure read -21, -130, -10, 6, 14, -10, -25, -7 deg (old measure 64, -78, 57, 69, 114, 92, 87, 70). Seven throws had no curve and ended within 0.12 u of the aim; the -130 deg one curved 9 u.
  - **Flicker fix had not applied:** `opaque order: front first 1932, field first 2236`, and no `priority 2 -> 3` line. ScnObj +0xD0 is not 2: 0x80251E40 (RP model vtable +0xA8) writes base + model +3, base = `(*(r13-0x334C))[model +2]` (translucent: `*(r13-0x3348)` + model +4 -> +0xD1). **Now** `bwg_field`'s model +3 / +4 go 2 -> 3 and +0xD0 / +0xD1 up by one (both, as the translucent order tied too). Other priorities: lanes 0, reflections 1 (0x804C8640), default 8 (0x8024E6FC), balls 15.
  - **Why the bowler and ball were see-through (from the code):** while the camera is in states 3 to 5 (`camera +0x3A8`), 0x804CCA08 gives the ball's strength, written every tick to ball +0x7C (0x804F6114; x 255 = material alpha in 0x804D1158), and 0x804CCA40 the Mii's (argument of 0x804D7DC4; below 0.02 the Mii is not drawn). At the same time 0x804C4BA4 (first call of the scene draw hook 0x804C3A20) copies the pin layer and blends it over the frame at strength `*(r13-0x27D8)+0x50`.
  - **Why hiding by name was not enough (not proven):** `BowlObservePosture` logged only one bowler model (0x810697C0); the floor-reflection set (`+4`) and the shadow (`+0x168`) were probably never matched.
  - **New wrappers (wsr_vr_culling.cpp):** `WsrBowlBowlerDraw_804d7dc4` (all models of the current player's two sets, +0xAC/+0xB0/+0xB4/+0xB8, and the shadow: ScnObj +0xCC bits 5 and 6 in first person, cleared for everyone else; still posed, the stance needs it), `WsrBowlBallDraw_804d1158` (player's lane ball +0x7C = 1 during the call), `WsrBowlSceneDraw_804c3a20` (layer +0x50 = 0 during the call, so no copy and no blend). 0x804D7DC4 is called directly; registering an address drops its trait, so direct calls reach the wrapper (as for 0x80252924).
  - TEMP logs: `bwl-bowler`, `bwl-ball-alpha`, `bwl-layer`, `bwl-behind ... priority`, `bwl-behind opaque order` (expect field first ~0).
  - Built (exit 0; the three new addresses have no direct-call trait left), smoke test alive at 10 s (base_1797990049, menus only); none of this seen in Bowling yet.
- **Run base_1797990160 (user: "10-Pin works well. Moving to 100-pin, throwing doesn't always originate from the hand. also, if trigger is pressed and then released at the bottom, you cannot readjust the shot."):**
  - **10-pin accepted**: Mii hidden (9 models), ball opaque, area behind steady (field model priority 79 -> 80).
  - **100-pin facts (verified):** hall `Stage/BwlScene/100Pin.carc`, one model `WS2_bwl_field_91`, a single lane (gutters out to x +-25.2, foul line z 0, lane floor to z -348; walls `bwg_wall_L/R`). Scene object +0x24 is non-null only in this mode. Lane width = float at 0x807D4768 + 0x14; the aiming state 0x804F3DD4 calls the aiming function 0x804EA754 (controller r3) with r4 = 1, f1 = width / 2 there, and r4 = 0, f1 = -1 in 10-pin.
  - **Throw origin, cause (log):** the bowler walks to x +-10 and further in 100-pin. The launch was held to the 10-pin lane (hand x 11.74 -> ball 4.40), and the player's ball was ignored past |x| 12 and the bowler past |x| 10, so throws from the far side (hand x -18) were released but never launched.
  - **Fix:** `WsrBowlAim_804ea754` publishes the half width (`g_bowlWideHalf`, log `bwl-lane`); the release clamp, end of the held line and the own-ball/own-bowler limits use it (`BowlOwnLaneX`). In 100-pin the ball runs straight from the release x; 30 degrees off = half of the half width. 10-pin values unchanged.
  - **Re-aiming, cause:** with B down the swing analyser 0x804E874C goes to state 1 (swing+0x13 = 1), the controller 0x804E9D20 sets +0x4E8 and 0x804EA754 then returns before any aiming. We hold the analyser in state 1 until a throw, so aiming never came back.
  - **Fix:** in state 0 the analyser's B argument is 0 until our own launch asks for the throw (`g_bowlForceThrow`); it then runs one tick in state 1 and is released. Taking and letting go of the ball no longer starts a swing, so stick aiming keeps working, also with the trigger held.
  - Side walls in 100-pin are still at the 10-pin positions (x -210 / 194.5), while this hall is about +-50 wide: not changed.
  - Built (exit 0), smoke test alive at 10 s (base_1797990857, menus only); not seen in the headset yet.
- **Run base_1797990972 (100-pin; user: "Sometimes pins disappear in 100 pin. Also, you cannot throw too far to the sides to be able to hit the secret button"):** 5 of 5 throws launched from the hand and re-aiming between throws worked. Three throws at the left edge were held at x -16.80 by our own clamp.
  - **Pins, cause:** the display draw **0x804C809C** (r3 = display, from 0x804F5888) draws the 100-pin set (`+0x14`, when `+0x1F4`) only while `+0x1F9` is set. **0x804F323C** clears `+0x1F9` whenever the game camera faces the bowler (start of each turn), hence `pins=0` / half counts in `bwl-draw-sum` there. The 10-pin refill (`BowlHallQueueFill`, kind 3) waits for `bwg_field_front`, which this hall does not have. New wrapper `WsrBowlDisplay_804c809c` sets `+0x1F9` during the call in first person, 100-pin only (log `bwl-pins100`).
  - **100-pin set:** 0x804F5888 poses each pin with alive byte `+0x26D` into the next free slot (0x804D0DC8, no frustum test) and zeroes the rest (0x804D0CF8); draw 0x804D1018 queues pins and reflection.
  - **Side rails:** collision panels built by 0x804F16E4 (object `+0x2E14`, 2 x 70, stride 0x58): x from half (17.6) to half + 1, top y 2.8, z -8 to the far end, rounded front z 0..-8; outer walls at x +-28. On the top the game nudges the ball outward once it is off x half-0.3..half+1.2 (0x804F0100). Beyond half + 2.7 = 20.3 the ball counts as out (0x804F0098).
  - **Hidden button:** 0x804F0334: ball z < -326 (`+0x2DEC`) and y > 3 (`+0x2DE8`) with stage 12 (`+0x20000-0x14CC`, always set for 100-pin by 0x804F61A8) sets the ball state `+0x104`; after 280 or 540 ticks 0x804DAE08 runs and every pin gets `+0x2CC` = 0x28.
  - **Fix:** in 100-pin the hand may carry the ball to half + 2.5 (was half - 0.8). Let go between half - 0.9 and half + 2.2 within 15 degrees of straight, it is a rail throw: lifted over the rounded front, held on the middle of the rail (x half + 0.5) until z -330, no curve, at least 6.5 m/s. The aiming limit (0x804EA754 f1) is 1 u wider in first person. Logs: `bwl-rail throw`, `bwl-rail end` (x, y, z and whether it was high enough).
  - Built, smoke test run (menus only); pins, rail and button not yet seen in the headset.
- **Run base_1797992074 (100-pin; user: "Ok the line can go a little bit too far to the side on the position and it ignores the rotation of the line."):** the left rail throw stayed on (x -18.10, y 3.88 at z -330: button height); `bwl-pins100` active.
  - **Position:** our extra 1 u on 0x804EA754's f1 (stance up to x +-20.1) is removed; the game's own limit is back (about +-19.1). The hand held about 1.8 u to the right of the stance there, which still reaches the left rail.
  - **Rotation, cause:** the throw never read the line's angle. It is controller `+0x4DC` in rad, direction (sin, 0, -cos) (0x804E9D64); step `+0x454` = 0.0015 per frame, limit `+0x46C` = 0.14 in 10-pin, f2 = 0.6 in 100-pin (0x804F42CC).
  - **Fix:** `WsrVRBowlAimed` publishes it after 0x804EA754 (`g_bowlLineAngle`); the launch adds tan(angle) x distance to the target x, in both games. A swing anywhere between straight ahead and along the line counts as on the line. Rail throws need the line within 1.5 degrees of straight. `bwl-throw launched` logs `line`.
  - Built; the line's rotation has not been checked in the headset yet.
- **Opening pin shot (user: "It shows a short cinematic view of the pins at the start of bowling (both 10 and 100 pin). We need to disable that"):**
  - **Game:** scene phase `+0x60` (jump table 0x806DF690, tick count `+0x68`): phase 0 = 0x804F5558, camera mode (`*(scene+0x10)+0x3A8`) 0 = the opening shot, ends after 60 ticks once the banner layout (`+0x34`, 0x8027A72C) is in state 1; phase 1 = 0x804F5330, camera mode 1 (faces the bowler). The shot varies: 0x804F5558 draws a random variant (`+0x9C`, camera `+0x3C4`); seen in 100-pin: (0, 30, -175) and (-15, 8, -150).
  - **Cause:** the first stance lock waited 0.4 s, so the headset used the game's camera until then. The bowler is already at (0, 0, 20) one frame before the first draw.
  - **Fix:** the first lock is immediate when the bowler is at the address spot (|x| < 1, z 14..26). The game's phase 0 and its banner still run. `bowl stance lock` logs the guest frame. Not checked in the headset yet.

### American English text (user, 2026-12-22: "using the NTSC-U translations since the PAL english ones use some weird naming")
- **Source:** the user's own NTSC-U image `disc/wii_sports_resort_usa.rvz` (`RZTE01`), read only. Text is `US/Message/message.carc` (Yaz0 + U8, one BMG `sports2.bmg`, UTF-16). PAL `EN/Message/message.carc` has the same 3398 message ids in the same order with the same attributes; 1266 texts differ.
- **Tool:** `python tools/make_us_text.py` writes `build/extracted/text_us/EN/Message/message.carc` (game data, do not distribute). Its RVZ reader was checked by reading the PAL file from the PAL image: identical to the extracted one. Needs a zstd DLL (Git for Windows has one).
- **Not taken over as is:** unit labels 0x1388A00..0x1388E01 and 0x1030501 stay PAL (US says ft/yd/mph, the PAL game counts in metres); canoeing license goals keep metres; 8 Frisbee hints lose a leading number slot that PAL does not fill; two disconnect messages use the PAL name slot; 0x290E01, 0xFFDC32 and 0xFFDE32 stay PAL; `#` becomes "No." (no PAL text uses that character).
- **Loading:** `dvd.cpp` scans `<dvd_root>/text_us` over the disc files (existing files only) unless Config.toml has `[game] us_text = false`. Log: `American English text: 1 file(s)`. A missing folder gives the PAL text.
- Not changed: pictures with text (the wrist strap screen), sounds, other languages. Quest: the folder has to be copied next to `files` as well.
- User checked it on screen (run base_1797995006): "Text looks good".

### Run base_1797995006: missed putts, putt meter design (user: "some of my putts were just completely missed and the putt shot meter doesnt have the new design with evenly spaced dots"; the American text "looks good")
- **Log:** 24 contacts, 17 launches; all 7 lost ones were putts.
  - 4 were brushes of the contact cylinder's edge at 0.0-0.3 m/s: taken as a contact, dropped as a tap, and the next 1.5 s of contacts blocked. At log lines 12055-12074 a 4-5 m/s stroke went through the ball's centre during that block.
  - 3 came while the game was not ready: address step 13 (contacts f 12319 and 14473; step 13 lasted ~200 frames, the calc not running) and step 5 (f 15224, refused).
  - 2 more brushes, 54-56 deg off the line, did launch at 0.4-0.5 m/s and rolled the ball 1-2 cm.
- **Fix (`wsr_vr_policy.cpp`):**
  - `GolfClubStepLocked`: the putt speed is worked out before the contact is taken. Below 0.6 m/s (`kGolfMinSpeedMps[7]`, was 0.3), more than 40 deg off the line, or at address step 11 / 13 nothing is recorded and the next pose is tested again. Log: `golf putter brush, not a stroke`.
  - `WsrVRObserveGolfShotState`: a putt hit while the address state is not at 9 / 10 waits up to 1.2 s for it. A request that gets too old logs `golf launch dropped` and frees the meter and the next contact (it was silent).
  - `WsrVRGolfAddressPulse`: an address pulse sent before step 5 began is repeated after 0.3 s (was 1.5 s).
  - Aim line and live meter are hidden at address step 11 / 13 (`GolfShotFinishing`), all clubs. The held meter of the last shot is not affected.
- **Putt meter:** dots at 1/4, 1/2, 3/4 of 35 yd and the full-power diamond, as for the other clubs (was 5, 10, 20, 30 yd and no diamond). The fill already read distance.
- Other clubs still take a too-slow contact as a tap that blocks 1.5 s; not changed.

### Run base_1797995800: club speed from the sample time; overspeed grace range on rough / bunker
- **User:** "Putts feel good. But regular shots sometimes go either too powerful or too short. In rough and bunker settings add a grace range for overspeed. like if the boundry is 75%, 82.5ish% will still be 75% and not hit the overspeed."
- **Cause of the uneven power (from the logs, to be confirmed in the next run):** the club speed was one pose step divided by the gap between two publications (`published_ns`), but the poses are located for the display time. The publications jitter, so neighbouring steps of one swing read 19.1 then 59.7 m/s (driver, f 6895: launched at 19.1), 44.6 / 12.8 / 40.3, 27.7 / 8.7 / 30.0 (older runs).
- **Fix:** new `DrivingSnapshot::sample_ns` = the display time given to `xrLocateSpace` (`OpenXRInput::UpdateDriving`). `GolfClubStepLocked` divides by its differences (also for the live meter), and a club contact takes the head's path length over the last poses spanning at least 30 ms (at most 60 ms, never across a view jump). The putter keeps its own 80 ms window on `published_ns`, unchanged. Log: `golf club speed: ... (one pose: by sample time, by delivery time; before it ...)`.
- **Grace (`kLieGraceBar` 0.15 of the gauge; first 0.075, then the user: "Actually increase the grace range more"):** rough overspeeds from 90 % of the gauge, bunker from 65 % (full backswing: head speed 27.9 m/s, was 24.5 without grace; 22.2, was 18.4). Between the bar's end and that point the shot and the meter are held at the bar's end (`GolfLieGracePower`). Fairway / tee unchanged.

### Run base_1797996916: practice swings read lower than shots on the meter
- **User:** "It feels like my pratice swings read different than my actual swings on shot meter. Is that just me swinging harder on real swings".
- **Cause:** the live meter took the one-pose speed through a median of 3 and a 50 ms smoothing; a contact takes the 30 ms path speed. A simulated swing with the same speed read 79-93 % of the shot's speed on the live meter (63-86 % of the bar against 78-98 %). The putter's live meter also left out the shot's 80 ms window and backswing factor.
- **Fix (`GolfClubStepLocked`):** one reading for both (`clubRead`, `puttRead`); the live meter shows its median of 3, without smoothing. The live putter meter now counts forward strokes only. A shot is still read at the ball, a practice swing at its fastest point.
- **Club speed:** 4 of 11 club contacts still rested on one 42-44 ms step (sample time); neighbouring steps still differ (39.5 then 16.9 m/s), so neither time base is clean. The reading now needs at least 2 poses (window at most 90 ms, was 60).
- Log: `golf practice swing top: club .. head .. backswing .. power ..`, to compare with `golf club speed`.

### Run base_1797997385: club shots use the swing's peak speed, as practice swings do
- **User:** "Still different" (practice against real swings on the shot meter).
- **Log (practice tops / shot, m/s):** driver 31.9 / 28.2; 3-wood 24.1, 23.3 / 28.5; 9-iron 14.6, 20.7 / 12.5. The 3-wood shot was a harder swing. The 9-iron was measurement: 12.5 was the mean over the 67 ms before the ball, the head read 15.6 at the ball and was still speeding up.
- **Fix:** a club shot takes the highest live-meter value from 0.20 s before the contact to 40 ms after it (`kGolfPeakBackS`, `kGolfPeakAfter`, `GolfRig::meterRing`), so meter and launch use the same number as a practice swing. The launch waits those 40 ms. The putter is unchanged.
- **Effect:** club shots read the same or higher than before, so they fly further for the same swing and reach overspeed sooner.
- Log: `golf club speed: peak so far .., at the ball ..`; `golf launch: ... head ..` has the final speed.

### Smooth ball tracer; American units (user, 2026-12-22)
- **User:** "The golf shot tracer looks pretty bad. You can see where each segment starts and ends." / "is there a way to use the American ft instrad of pal meters"
- **Tracer, cause:** each of the up to 95 segments was its own 6-sided tube with its own radius, flat colour, facet lighting and end caps. **Fix:** `AURORA_GUIDE_SMOOTH` (64; `cockpit.hpp` `smooth_line`): one Catmull-Rom tube with shared rings, blended colours and per-point radius; bounces stay corners. The trail's end now shrinks along its segment instead of from point to point.
- **Units, game side (verified in main.dol):** the region is `*(*(r13-0x3480) + 8)`: 0 Japan, 1 America, 2 Europe, 3 Korea. The PAL game still has the American branch in both golf games: 0x8022C250 / 0x8041E430 (store distance, returns feet), 0x8022C2A0 / 0x8041E480 (shown distance: yards when `+0x6C` is 0, else x 0.328084 = feet for America, x 0.1 = metres otherwise), 0x8022C328 / 0x8041E4F8 (wind, x 2 = mph for America). Constants at 0x806F9FB8.. and 0x806FE808...
- **Comparison with the NTSC-U main.dol:** the same functions in the same order with the same float constants (r2 US 0x806FE080), apart from start-up and region code. So the American game converts in the golf games only; elsewhere it shows the same numbers under yd. / ft. labels (canoeing: 200 yd. for the PAL 200 m).
- **Fix:** wrappers around those six functions set the region to 1 while they run (`WsrWithUsUnits`), only when the American text is loaded (`DvdUsTextActive`). `make_us_text.py` now takes over the American unit labels and canoeing goals (replaces "Not taken over as is" above for these). Run the tool again after updating. Log: `golf units: American`.

### Run base_1797998169: putt hit by the A step-up; clubs in bunkers
- **User:** "I had a put that hit from pressing a to square up. Also, aren't clubs restricted in bunkers"
- **Log:** right after `golf step-up`, a putter move of 2.38 m/s at 20.6 deg with 9.9 cm of backswing counted as a stroke (contact f=8436). The run's four real putts had 61-80 cm.
- **Fix (`GolfRig::stepGuard`, `GolfClubStepLocked`):** after a step-up no contact counts until the club rests at the ball (under 0.35 m/s within 0.30 m for 0.10 s) or is drawn back 15 cm along the target line. A non-putter at 6 m/s or more always counts. The head ring is emptied for the first 60 ms, so backswing and speed do not reach across the view jump. Logs: `golf step-up: strokes count from now (...)`, `golf step-up: club moved into place ..., not a stroke`. Cleared by the A release and a new stance lock.
- **Clubs in bunkers (main.dol):**
  - Manual change `0x80409610` (r4 = 0 / 1: index at `clubMgr + 0x2C` down / up; called from 0x803FB0C8 / 0x803FB0E0) is refused only on lies 6, 10 and 11, and at the ends of the list. Lie 3 (bunker) is not checked, there or right before the calls.
  - Automatic choice for a lie (0x804093CC): lies 6, 10, 11 and 9 give the putter (7). Holes of two types get club 2 and one tee case (lie 15) club 0 (0x80409474-0x804094D0). Otherwise it goes through the 8 clubs, skipping category 3 and, on lie 3 only, category 0 (woods, `*(club + 4)`); 0x80409520-0x80409528.
  - So the game does not hand out a wood in a bunker but lets the player switch to one; its power there is 0.25 (irons 0.50, SW 0.75). Our gauge uses 0.50 for every club in a bunker (user, 2026-12-21).
  - Run base_1797996916: the bunker lie started with the 3-iron, then went to WD3 and WD1 one step at a time (a manual change). First left as the game has it. Then the user: "you're limited to the wedge and irons (no woods or putter) from what i recall in the bunker" -> `WsrGolfClubChange_80409610` refuses a change to a wood or the putter on lie 3 with the game's own refusal (lie reads 10 during the call). Log: `golf bunker: club A -> B refused`.

## Phase 3 · Basketball (scene 8, `BskScene`) (2026-12-22)

User: "For 3 point challenge we will need to change it to be to teleport to each shoot point. For pickup game, we will need to make it where you free move your mii then can shoot too another mii based on which direction. If the pass was successful, you will gain control of them." All addresses below were read from `main.dol`; the first build has not been tried in the headset yet.

**Game structure**
- Construct case 0x8022E84C, scene vtable 0x806E0520. Globals: `0x806F6160` game info (`+0x14`: 0 Pickup, 1 3-Point Contest), `0x806F60C0` current game object.
- Game object: `+0x3C` court, `+0x40` player count, `+0x58..` players, `+0x88` shooter, `+0x10C` state timer, `+0x110` state step. State machines hold the current state object at word 0, so the state offset is `*(obj) - obj`.
- Pickup states: +0x1C0 normal play (0x80505E60), +0x1EC shot (0x805059AC, step 0 waits on `+0x10C`). Contest play 0x80521BD4: step 3 is the walk to the next rack; `+0x274` rack 0-4.
- Player: `+0x150` offence, `+0x154` defence, `+0x158` controller (human vtable 0x806E0F60, CPU 0x806E34E8), `+0x15C` body (position `+0xC`), `+0x160` action FSM (`+0x25C` held ball, `+0x264` aim, `+0x268` shot, `+0x278` pass).
- Offence states: +0x68 inbound, +0x94 off the ball, +0xC0 carrier, +0x118 pickup shooter, +0x170 teammate during a shot, +0x1C8 contest shooter. Defence: +0x3C idle, +0x68 stand, +0x94 walk, `+0x1E8` main defender.
- Ball: `+0xC` physics (matrix `+4`, position `+0x10/+0x20/+0x30`, velocity `+0x34`), `+0x48` radius. 240 steps/s, gravity 0.002 u/step^2.
- Ring position: court `+0x84[+0x78]` goal, its `+0x50` object, floats `+0x40/+0x50/+0x60`. Scale = ring height / 3.05 m (about 11.7 u/m).

**Hooks (`wsr_vr_policy.cpp`, all native wrappers, no re-translation)**

| Address | Role | What we do |
|---|---|---|
| 0x8050416C | per-frame physics step, both modes | before: rig, who we control, walking, throw detection; after: body position, held / bouncing / thrown ball matrix |
| 0x8050B4D4 | human ball-carrier input | pass index `+0xA0` and shot request `+0x8C` come from the throw |
| 0x8052C260 | shoot trigger | fires only for a pending throw |
| 0x8052DEF4 | dunk node | -1 (plain shot) for our player |
| 0x8051B304 | shot launch velocity | our velocity and ball position, no curve |
| 0x80525244 | pass launch | our ball position, arc to the receiver |
| 0x80521BD4 | contest play | on step 3: 0x80523130 (place at rack) + 0x8050A17C (stop walking) |

- **Control:** the human-team player with the ball, else the main defender after 15 frames, else unchanged. The rig faces the ring on every change; right stick turns 45 degrees; right B re-centres.
- **Throw:** hold grip or trigger, let go while moving the hand (> 1.2 m/s). A teammate within 30 degrees gets a pass, the ring within 60 degrees a shot; if both line up, above 35 degrees elevation is a shot.
- **Models:** `WS2_ava*` within 2 u of our body are hidden; the RFL head within 4 u.
- **Not known yet:** whether the flat intro / score cards need special handling, the type-0 wipe before a shot, defence feel, whether the hidden-body radius is right. Logs: `bsk control`, `bsk teleport`, `bsk release`, `bsk shot launch`, `bsk pass launch`, `bsk contest teleport`, `bsk-census`, `bsk court nodes`.

### Run base_1798000377 (first Basketball headset run, 3-Point Contest only): height, hands, rack pick-up
- **User:** "Basketball has built in hand models that are colored to the mii. The heigh for vr is too high and one to one movement does not work. It says to point the wii remote down to pick them up, but we need to physically pick up the ball."
- **Log:** control at the first stand (107.1, 0, 59.5), `upm=11.47`, `holds=0`; the ball never left the rack, so nothing was in the hand and no throw was possible.
- **Height:** the scale came from the ring (35 u = 3.05 m) with the player's real height on top. Now as in the other sports: 12 u x Mii body scale = the player's eye height (about 7.5 u/m). The ring is then about 4.7 m up for the player, as it is for the Mii. Hand speed gain 1.5 -> 3.0, passes 12..22 m/s, walking 5.5 m/s to suit the new scale.
- **Hands:** `WS2_ava_hand2L` / `WS2_ava_hand2R` (Kokeshi `common.carc`, `WS2_ava_hand2.brres`, one bone, wrist at the origin, fingers +X, thumb +Y, palm -Z right / +Z left; read from the vertex data). `BskObservePosture` puts the pair that stays closest to our body on the controllers (local +0x0C and world +0x3C); the body stays hidden. Their colour is the game's own.
- **Rack pick-up (addresses from the generated code):** player state machine state +0x1F4, enter 0x80513198 -> 0x805330A4(action, ball), calc 0x8051313C -> **0x80532C58**(action = `*(fsm+0x284)`, ball = game vtable +0x58), which returns 1 when done and moves the machine to +0x94 (hold).
  - Action: +4 step, +0xC lift sub-step, +0x18 timer (60ths), +0x20 player, +0x64 bend (from the remote's pitch).
  - Step 0 needs B (0x8050BC50 = controller byte +0x88) and bend > 0.6 (r2+0x42DC). Step 1 (0x805322BC) waits for timer > 20, marks the ball held (0x804FD5F4), then lifts it until 60.
  - Wrapper on 0x80532C58: the gate opens only with grip or trigger squeezed and the hand at the ball (radius + 1.5 u, plus whatever the ball lies beyond 6 u from the body), and the timer is run out so the ball is held at once. The aim-hold raise (0x80519C24, counter +8) is skipped in the contest.
- **Ball in the hand:** its surface touches the palm (offset radius + 0.3 u, mostly out of the palm, partly along the fingers). The throw speed is measured at the ball's centre.
- **Text:** `tools/make_us_text.py` `VR_TEXT` rewords the four contest hints (0xB15832..0xB15835).
- **Logs:** `bsk rack ball waiting / GRABBED` (ball, hand and distance), `bsk hand`, `bsk own Mii head`, `bsk avatar scale`, `bsk player eye`, `bsk release not possible now`.
- Not checked in the headset yet. Pickup Game has not been tried at all.

### Run base_1798000968 (3-Point Contest): shot guidance, sphere hands, guide hand
- **User:** "We need guidance to go into the net like vanilla wsr. Hide our mii sphere hands and shrink the built in mii hands. Make it where a guide hand can help the shot but not needed."
- **Log:** rack pick-up, throwing and the teleports worked on all racks (18 shots). Hand 3.8-10.8 m/s, mostly 5-8; elevation at release mostly -5..-56 deg (let go on the way down); direction error 0-20 deg in 14 of 18. The old help only touched throws within 15 deg and 25 % of the perfect strength and ignored the drag.
- **How the original steers:** shot launch 0x8051B304 -> 0x8051AD68 aims at the ring's centre plus an error offset (0x805170CC) and 0x8051ABB4 -> 0x8051A8E4 searches a sideways acceleration (ball physics `+0x4C`, for `+0x5C` = 240 steps) that bends the ball there. The step 0x80500BC0 is v = 0.9999 v (r2+0x346C) - 0.002 (r2+0x3468), then p += v.
- **Fix (`BskShotVelocity`):** direction within 25 deg and strength 0.55-2.4 of the needed one count as good: the velocity is solved exactly (drag included) for an arc through the ring's centre that comes down at about 49 deg. The hand's elevation is not used. Beyond that, 60 % of the excess angle and the excess strength (0.6-1.35) stay as the error; more than 75 deg off is thrown as it is.
- **Guide hand:** left hand within ball radius + 1.3 u of the ball's centre, no button, counts for 0.3 s after leaving: limits 40 deg and 0.4-3.2. Not needed for a shot.
- **Hands:** the tan spheres are Aurora's cockpit hands (`cockpit.hpp` `kMiiHands`); `BuildCockpit` sets `hidden` while Basketball is in first person. The game's hands are drawn at 0.6 of their size (`kHandSize`).
- **Logs:** `bsk shot aim` (error, strength, guide), `bsk shot at ring height ... u from the ring's centre` (measured on the flying ball). Not checked in the headset yet.

### Run base_1798001587 (3-Point Contest): guidance too strong, now the original's own shot rating
- **User:** "That made it too easy. It does need guidance but not this much guidance. look at how vanilla does it."
- **Log:** 19 of 19 shots passed 0.0-0.07 u from the ring's centre; the guide hand counted on all 19 (its zone was too generous). Hand 6-14.8 m/s, direction error 1-20 deg.
- **The original (0x8051B304):**
  - Strength, 0x8051AD68: flick / 5.5 (clamped to 0..1) goes through the curve at human controller `+0xD8`, points (0, 0.42) (0.3, 1.0) (0.75, 1.0) (1, 1.1); the result scales the launch speed 0.385. Soft falls short, a wide middle band is perfect, wild goes long.
  - Sideways, 0x8051B1F0: timing error / 0.6 s -> x in 0..1, through curve `+0xCC` (0.1, 0.4) (0.9, 0.6) and curve `+0xD4` (0,0) (0.34, 0.1) (0.66, 0.9) (1,1), mixed by the difficulty 0x8050B7E8 = clamp(`+0xB4` + `+0xB8`); 2y - 1 is the side error, turned into 4 deg of yaw at most (0x8051B09C, r2+0x3BCC). With the flag `+0x24` it is x3, limited to 1.2.
  - The bend towards the ring (`+0x4C`) is solved for the error-free shot, so these errors stay in the flight.
  - Curves are built in 0x8050C180, evaluated by 0x80356390 (r3 = curve, f1 = x); vtable 0x806CDEC8.
- **Now (`BskShotVelocity`):** the arc to the ring is the same, with the original's two errors on top, using its own curves (`WsrBskSampleCurves` reads 65 samples of each through 0x80356390) and its own difficulty value. Our choices: a direction error of 30 deg counts as the full timing error (more is added as it is), full strength = 3.33 x the needed speed, so the good band is 1.0-2.5 x (about 4.5-11 m/s of hand speed).
- **Guide hand:** gentle sideways curve alone and half the strength error; the palm must be within radius + 0.75 u (was 1.3), remembered 0.15 s (was 0.3).
- **Offline estimate** with the recorded throws of the last two runs (straight-line curves, difficulty 0.3, a clean shot assumed under 1.8 u): 28 of 39 clean without the guide hand, 29 with it.
- **Not taken over:** the original's small pitch change from the remote's tilt, and its 0.2-2 u target shift for hard flat flicks.
- **Logs:** `bsk shot curves`, `bsk shot aim` (with difficulty), `bsk shot result IN/MISS`. Not checked in the headset yet.

### Run base_1798002163 (3-Point Contest): the message that stops the game, and side throws
- **User:** "There's a message that pops up on the flat view that also freezes the game. Also if i grab a ball and aim off to the side, it still flies off to the hoop".
- **The message** is the game's tutorial box (not an error; no stall in the log, but 5 s between the first grab and the first throw). `0x80533700(window, index, player)` opens it with message group 0xB158 (contest, 0x32..0x35) or 0xB18A (Pickup, 0x32..0x37); `0x8053ECE4(hints, 1)` dims the picture (wipe type 0) and the manager's vtable +0x50 with 1 stops the game until a button is pressed.
- **Contest:** `0x8053E634(hints r3, close r4)`, callers 0x8053EED4 and 0x8053EF2C, reset by 0x8053EC44. State words +0x108 (0 waiting, 1 "grab a ball", 10..12 the box after the first grab, 0x14/0x15 and 0x32/0x33 reminders) and +0x10C (0 waiting for rack 2, 1..2 the "high arc" box); 0x64 = finished in both. Wrapper `WsrBskContestHints_8053e634` sets 0x64 in a VR session while nothing is on screen.
- **Pickup Game:** `0x8053E160(hints r3)`, five first-time boxes, on while byte +9 is set (0x8053E1DC: player without a finished game); states +0xC..+0x1C. Wrapper `WsrBskPickupHints_8053e160` clears the byte.
- **Side throws:** version 2 squeezed every error up to 30 degrees into at most 4. Now the original's curve helps up to 8 degrees off (11 with the guide hand), fades out by 16 (20), and past that the ball keeps its own direction. At 55 u from the ring: 6 deg off lands about 1 u off, 10 deg 3 u, 12 deg 7 u, 15 deg 14 u (guide hand: 2, 3, 8 u for 10, 12, 15 deg).
- **IN/MISS log** counts under 4.5 u as IN (was 3.0; clean shots read 3.2 to 3.4).
- Smoke test only; not checked in the headset yet.

### Run base_1798002692 (3-Point Contest, Pickup Game for 30 s): odd shots, pass prompts, dribble, passing
- **User:** "Sometimes 3pt contest shots go wacky. In pickup game, the glyphs are still on screen for passing, even though passing is now physical. Dribbling is a little janky. It does not let you physically pass it."
- **Odd shots, log:** of 25 releases, five read 19-31 deg to the side, one 106 deg (hand going up at 77 deg) and one 111 deg (straight down at 83 deg). The direction came from the ball's centre, 0.3 m from the wrist, over the fastest 3 samples, so the wrist's twist decided it. Whether some of the side throws were meant is not known.
- **Now (`BskThrowVelocity`):** speed as before (fastest 3-sample stretch of the ball's centre); direction = the hand's own path over the whole stroke around its peak (12 samples kept, neighbours above 0.4 of the peak and along it) plus 0.35 of the ball's. From 45 to 70 deg of slope `BskShotVelocity` replaces the compass error by the sideways lean, so straight up no longer flies backwards. The log prints the old reading as `ball-only az / elev`.
- **Passing, log:** no `bsk release` line at all in 28 s at the opening pass (offence +0x68, player at the centre circle), and no "not possible" line: the ball was never let go with the grip above 1.2 m/s (slower releases were not logged). So the grip was probably not used; not proven.
- **Now:** a pass needs no grip. An open-hand push towards a teammate (35 deg, slope under 40 deg, peak over 2.2 m/s at the opening pass, 2.4 m/s in play, then slowing down) passes; letting go of the grip still passes too, from 0.6 m/s at the opening pass. In play a teammate nearer to the throw's direction than the ring (45 deg) wins unless the throw goes up more than 35 deg.
- **Pass path checked in the code:** controller `+0xA0` (index = teammate offence `+0x2A0`) is read by 0x8050BC28 in the opening pass 0x8052DD04 (needs offence flag 0x80, set by manager 0x8050609C step 1 after 90 frames) and in the carrier 0x8052D114; both call 0x80513E74, which moves the action machine from +0x144 to +0x170.
- **Dribble:** was a fixed 40-frame parabola glued under the hand. Now three phases: in the hand (up to 0.22 s, or until the hand pushes down faster than 0.5 m/s), down and up with real gravity from the push's speed (1.8-4 m/s), straight down from where it left the hand, and on the way up led to where the hand is by then. Closing the hand catches it over a few frames. At the opening pass the ball is held, not dribbled. The game's own dribble sound is not tied to our bounce.
- **Pass prompts:** two of them.
  - 0x8051F1F8(team), called from 0x80520800: icons `WS2_bsk_button_icon_A/_plus/_B` (created in 0x80520964, team `+0x154/+0x158/+0x15C`) over the teammates while byte team `+0x138` is set. Wrapper `WsrBskPassIcons_8051f1f8` clears the byte for the call only.
  - 0x8053607C(HUD): opens `65408_bsk_startAdvice` (HUD `+0xB4`, "Press A or + to pass.") after 600 frames of the opening pass or on a button. Wrapper `WsrBskPassAdvice_8053607c` skips it.
- **Logs:** `bsk pickup state` (every change of the game / offence / defence / action state, grip, can-throw), `bsk release too slow`, `(open hand)` on a push.
- Smoke test only; not checked in the headset yet.

### Run base_1798003703 (3-Point Contest, Pickup Game): pass only with a gripped ball, versus card on the flat screen
- **User:** "You shouldn't be able to pass without grabbing the ball. Also, still black on vs screen. I believe we have fixed this before."
- **Passing:** the open-hand pass worked (2.77 m/s, teammate 30 deg off, control moved to the receiver) but is unwanted. Removed: a pass or shot needs the grip held and let go. Lower limit unchanged: 0.6 m/s at the opening pass, 1.2 m/s in play.
- **Versus card:** the earlier fix was Table Tennis only (scene 11, by camera position). In basketball the manager state `+0x168` (enter 0x80506570, calc 0x80506360, exit 0x8050631C; pointers at 0x806E0E90..98) draws two 341x456 halves at the EFB origin and copies them to textures. The eyes leave those out as offscreen passes, while the full-size passes kept the frame "immersive". Now `BskPreStep` marks that state (`BskRig::vsCard`) and `MkwVRFirstPersonCommit` sends those frames to the flat virtual screen. Log: `bsk versus card on / off`.
- **Contest, 20 shots:** 14 of the 18 thrown at the ring were within 7 deg; the others 35, 16, 16 and 15 deg. Two early releases were backwards and downwards at hip height (ball let go at the rack).
- Smoke test only; not checked in the headset yet.

### Run base_1798004092 (Pickup Game): dribble redone, passes need a real throw, opponents react to shots
- **User:** "Dribbling is more broken. Also, only trigger passing if the ball is thrown towards a teammate, not just if grip is pressed and released. Also, if you are shooting, the opponent doesn't have enough time to react."
- **Versus card:** the log shows it on the flat screen in this run.
- **Dribble (`BskPostStep`):** the ball is now kept straight under the hand (not off the palm), relative to the body, and follows the hand sideways in every phase. It stays on a pushing hand and leaves at the push's peak (x1.3, 1.2 to 5 m/s), falls with gravity, and rises to wherever the hand is by then. A still hand bounces it by itself (0.06 s contact); a hand that moved in the last 0.7 s gets up to 0.4 s to push. The hand's turn is only copied to a held ball. Log: `bsk dribble down` (first 60).
- **Passes (`BskRelease`):** the opening pass took any release (logged: 132 deg away from the teammate, 53 deg down, still a pass). A pass now needs a throw within 35 deg of a teammate, between 45 deg down and 55 deg up, over 1 m/s horizontally and 1.2 m/s in all. A shot needs under 60 deg from the ring, over 5 deg up and 1.5 m/s. Anything else keeps the ball (`bsk release none` / `too slow`).
- **How the original times a shot:** carrier manager state +0x1C0 (0x80505E60) goes to +0x1EC (0x805059AC, enter 0x80505D40), which sends the paired defender (game +0x8C, set in 0x8051FDE4) to guard; after 0x12 frames offence flag 0x20 opens the shot. The CPU guard routine (controller vtable 0x806E34E8 +0x54/+0x58 = 0x80542398 / 0x80542300, then 0x805408C4) waits for offence flag 2, the shooter's jump (set only in 0x8052E018), then jumps after a delay (+0x118, 240 per second, from its settings `*(ctl+0x104)+8` +0x1C / +0x20) by setting ctl+0x89. Our shots skipped the aim and never set flag 2, so the CPU was never cued.
- **Now (`BskRaise`):** holding the gripped ball at eye height for 6 frames, looking within 50 deg of the ring and not nearer to a teammate, asks for the shot state (controller +0x8C). The aim then runs at the game's pace while the player holds the ball; the Mii stays put (as with the original's aim there is no way back to dribbling). When the hand starts the throw (over 1.6 m/s, after coming to rest) the paired CPU defender is cued: ctl +0x10C = 1, +0x118 = its own delay, at most 0.12 s; a fake draws the jump too, at most every 45 frames. Logs: `bsk shot raised`, `bsk defender cued` (with the settings). A throw without raising first still shoots at once.
- The wipe to the shooting camera (0x80267084 called at 0x80505F50) is skipped in first person, because the player is aiming by then.
- Smoke test only; not checked in the headset yet. Whether the defender's jump really blocks a thrown ball is unknown.

### Run base_1798004728 (Pickup Game): dribble from the start, facing on defence, jump, hand blocks, dunks
- **User:** "Alright when you start out, you still can't dribble. When you are on defense and get teleported to the teammate defending against, you should be facing the opponent holding the ball. When blocking a shot, you should be able to physically jump(or press a) and hit the ball. Jumping should be implemented as well. We will also need to make sure the player can dunk"
- **Log:** opening pass, control change, dribble, raise and defender cue all worked; one raised shot missed by 14 u. On defence the view turned to `b.goal`, not to the ball holder.
- **Dribble at the start:** `BskPostStep` held the ball during the opening pass (offence +0x68); now only the grip or a raised shot does. The player can also walk within 2.5 m of the spot once offence flag 0x80 is set (manager +0x194, 0x8050609C step 1).
- **Facing:** on a control change, a teleport and Right B the view turns to the ring with the ball, else to the opponent who has it, else to the loose ball (`target` in `BskPreStep`).
- **Jump (`BskJump`):** A, or the head rising over 1 m/s from 5 cm above standing height. Our own arc (0.60 m for A, 0.40 m on top of a real jump), written to the body's height +0x10 with its fall speed +0x28 kept 0. The game's own jump (0x8050A0B4: speed +0x11C into +0x104, 8 crouch frames +0x10C; integrator 0x805094A4; on-ground test 0x8050A06C) is not used and is overwritten while the player is in control. Offence flag 2 is not set, so landing with the ball is no turnover (0x80506DBC).
- **Defence while an opponent shoots** (manager +0x1EC, defence +0x118 / +0x144 / +0x170): the player may now walk and jump.
- **Block (`BskBlock`):** the original bounces the ball off the Mii's body spheres (0x8050FBD4). Now either tracked hand within ball radius + 0.20 m knocks the flying shot away from the ring (2.5 to 9 m/s): velocity at ball physics +0x34, spin curve +0x4C / +0x5C cleared. The game then sees the ball land (ball +0x44 flag 0x10) and ends the play itself. Sound 0x356 through 0x802B75FC, as in the steal 0x80530304.
- **Dunk:** the game's dunk (offence +0x144, 0x8054601C) is a long remote-motion routine that would fight the tracked hand, so 0x8052DEF4 still returns -1. Instead a jump with the gripped ball within 3.2 m of the ring, facing it (70 deg), is a leap to the ring (0.55 s up, 0.5 s hang, 0.45 s down) and asks for the normal shot state. Slamming the hand down (over 0.9 m/s) or letting go with the ball over the ring (0.6 m) launches the normal shot straight down through the ring's centre.
- **Logs:** `bsk jump A/real [LEAP]`, `bsk BLOCK`, `bsk opponents' shot over, a hand came within ...`, `bsk DUNK`, `facing=` on the control-change line.
- Built, smoke test only (alive after 10 s); not checked in the headset yet.

### Run base_1798005509 (Pickup Game): blocks out of reach, dunks from the blue area
- **User:** "You can't really block shots. and the dunking should be the blue rectangle on the court"
- **Blocks, log:** no opponent shot was touched; a hand came within 0.63 to 1.67 m of four of them (3.43 m for a CPU dunk). The only `BLOCK` was the player's own first shot: the test for "the other team shoots" used the defence state, which is +0xC, not +0x3C, before the first defence. Now the player's offence must be idle (+0x3C).
- **Why out of reach:** the shooter stands 2 to 3 m away, and the original's defender jumps towards the shooter (0x8052F5C4: 0.6 u per frame, less when nearer than 10 u). Ours went straight up.
- **Block jump (`BskJump`, `block`):** while an opponent shoots, A or a real jump goes to the ball: up to 3.2 m, stopping 0.45 m short, as high as the ball needs (0.4 or 0.6 to 1.5 m), 0.25 s up, 0.35 s hang, 0.4 s down. In flight the ball is taken 0.15 s ahead. Facing over 100 deg away from it: straight up only.
- **Contact (`BskBlock`):** swept over the frame for ball and hand; ball radius + 0.35 m from the grip (was 0.20). A hand on the ball while the shooter still holds it counts too: the shot is knocked away as it leaves (within 30 frames).
- **Control change when the shot begins:** at once to the defender (was 15 frames).
- **Dunk area:** the original's own zone, |x| > 70 and |z| < 20.7 (r13-0x5B84 = 70.0, r13-0x5B80 = 20.7, read by 0x80502224 for 0x8052DEF4; its inner zone is |x| > 90.5, |z| < 8.5). Its proportions match the painted key, ring at 104.8. A jump with the ball by a head inside it is the leap (was: within 3.2 m of the ring); 0.55 to 0.75 s up by distance; facing the ring within 90 deg.
- **Grip:** several A presses near the ring came while dribbling and gave a plain jump, because the leap needed the grip held. It no longer does; the ball comes to the hand, and a downward slam works with or without the grip.
- **One dunk worked in the run** (slam 1.8 m/s, ball 0.13 m from the centre, IN).
- **Logs:** `bsk block jump`, `bsk hand on the shooter's ball`, `bsk opponents' shot left N frames after it began`.
- Built, smoke test only (alive after 10 s); not checked in the headset yet.

### Run base_1798006611 (Pickup Game): walk at the start, left hand, preview window
- **User:** "Seems good enough now. The player does get moved at the start that needs to be disabled and also left hand support needs to be implemented." Then: "make the preview window when in vr locked to the aspect ratio of the eye view for easier capture."
- **Walk at the start:** 0x8052068C puts the ball carrier at the centre (0x804FE5DC), and at 0x80520768 calls `0x804FDFB8`(player, spot = court + 0x6C, r5 = 1) to walk them to the start spot. The state ends after 60 frames (0x8050609C), not on arrival. Wrapper `WsrBskStartWalk_804fdfb8`: in first person the player is placed at the spot and the walk stopped with the game's own stop 0x8050A17C (body flags +0x6C, bits 1 and 0x80).
- **The game's handedness:** `0x8027B578`(character, 0) == 2 is left. Basketball stores it with 0x80526FD0 (2 left, 1 right) at `*(0x806F6160) + 0x2C + 4 * index` (Pickup Game: index = team, 0x80508068; contest: controller +4, 0x80523D70), and as controller +8 (1 = left, 0x8050BE9C).
- **Ball hand (`BskRig::ballHand`):** starts as the game's hand. A fresh squeeze without the ball changes it; a squeeze of the other hand near a ball that is not gripped takes it over. Dribble, rack pick-up, throws, palm and guide hand (the other hand) follow it.
- **Remote:** `WsrVRRemoteHand()` tells `openxr_input.cpp` which controller drives the Wii Remote's motion; `resort_wiimote_kbm.cpp` takes B from the left grip and trigger too in Basketball first person. Minus and Z are off there. Left X jumps like A.
- **Preview window:** `aurora.cpp` `request_mirror_window_aspect` asks for the eye texture's shape (twice the width for both eyes) while a headset view is mirrored; `window.cpp` `apply_requested_aspect` sets it with `SDL_SetWindowAspectRatio` on SDL's thread at about the same height, and gives the old size back when VR ends or `mirror_view` is normal or none. Menus keep the shape and get bars. Fullscreen is left alone. The VR size is not saved to `Config.toml`.
- **Menu sharpness:** the headset's menu screen is built from the window-sized snapshot, so while the window is locked and under 1600 px wide the snapshot is drawn at twice the window's size.
- **Logs:** `bsk start walk skipped`, `bsk the game's hand for this player`, `bsk ball hand now`, `Window aspect locked`, `Window aspect unlocked`.
- Built, smoke test alive after 10 s. The window lock was tested on the desktop with a temporary switch, since removed (1902x991 to 925x991 and back, saved size unchanged). Nothing here is checked in the headset yet.

### Run base_1798007501 (Pickup Game): instant control changes, player lights, smoother window
- **User:** "Handedness worked enough. The teleporting between miis is delayed still though. There is still a glyph that has 4 squares with 1 blue and 3 gray(probably player indicator. The desktop window has quite low framerate."
- **Our passes:** control moved only at the catch. The pass action (0x8052568C) has the passer at +4 and the receiver at +8, so `WsrBskPassLaunch_80525244` now notes the receiver (`passTo`) and `BskPreStep` moves there on the next frame, facing the ring. Until the catch the left stick is off, because the game brings the receiver to the ball (0x8052E1E8). It ends on a catch, or after 120 frames.
- **Defence:** the main-defender flag is the BYTE defence +0x1E8, rewritten every frame by 0x8051EDA4 (nearest to the carrier, 0x8051F620; none while 0x80530D74 holds). We read a word, which also took in +0x1E9, another flag. Control now changes at once when the ball goes to another opponent: at their pass launch (`oppPassTo`) to our Mii nearest the receiver, else to the game's choice. While the same opponent keeps the ball the choice must still hold for 15 frames (1 during a shot).
- **Four squares:** `WS2_bsk_indicator_icon_1P` / `_2P` (team +0x160 / +0x164, created in 0x80520964), placed by 0x8051F1F8 over the first Mii of the team while its offence state is +0x68 (opening pass). `WsrBskPassIcons_8051f1f8` makes that state read as +0x94 for the call, so the function hides them itself. The defence mark (team +0x168, 0x8051F0E0) is untouched.
- **Window:** the game ran at 60, the headset took 45 frames a second (Virtual Desktop halves 90 Hz), and the window repeated the last eye on the rest. The 2x snapshot from the run before also slowed VR (render about 8 to 12.6 ms, headset cycles 49 to 45 a second).
  - The 2x snapshot is now drawn only while the headset shows the virtual screen.
  - `MirrorEyePredictor` (`aurora.cpp`): a sealed frame without a headset packet redraws the mirrored eye from the last packet, with the head moved on to that frame's time. Nothing goes to the headset from it. Off with VR interpolation, for other mirror views and on Android.
- **Logs:** `bsk control` (compare with `bsk pass launch`), `Desktop mirror: N frames without a headset packet drawn for the window`.
- Built, smoke test alive after 10 s. Not checked in the headset yet: the smoke test has no headset, so neither the control changes nor the window's extra frames have run.

### Run base_1798008726 (Pickup Game): Mii held in place, background Miis, left hand at the start
- **User:** "There's still some involuntary movement. There's some culling of background Miis. When in left handed mode, you still start out with the ball in the right hand. Only at the very start."
- **Movement:** `BskPreStep` only held the Mii while the left stick was live (`free`) or a shot was raised. In every other state (receiving a pass, offence +0x118 after the release, manager +0x218 / +0x270 / +0x2C8, defence +0xC0, the start of a possession) the view followed the game's own walk. The run's log has no per-frame positions, so which of these the user felt is not known.
  - **Now (`BskRig::pinned`):** from manager state +0x194 on, only the player moves their Mii. The game's walk is stopped each frame (0x8050A17C) and the position is written back after the physics step. A jump of over 8 u is a new place and is followed. The view no longer rises with the game's own shot jump (the Mii's height in memory is left to the game there).
  - The manager's waits read so far (0x8050609C, 0x80505E60, 0x805059AC) are on timers, flags and on-ground tests, not on arriving somewhere. Not every state was read.
  - Start of a possession (+0x194, step 0): control goes straight to the team's first Mii. Before, the view was moved with the old Mii and then cut to the first one some frames later.
- **Background Miis:** scene 8 was missing from the list in `WsrVRHeadCullView`, so the RP cull frustum (0x802A979C) came from the game's court camera and not from the headset. This is what hid the side audience in Table Tennis.
- **Left hand:** the game's hand was read as LEFT, but a right squeeze before the versus card (manager +0x13C) changed the ball hand to right. At the first possession the hand was not tracked yet on the one frame that hands the ball to the usual hand. Now a squeeze counts only from +0x194 on, and the hand-over waits until the hand is tracked (`usualPending`).
- **Logs:** `bsk game's own walk held back, N u: game= off= def=` (first 60), `cull-view` lines in scene 8, `bsk ball hand now`.
- Built, smoke test alive after 10 s. Not checked in the headset yet.

### Run base_1798010031: teleport blink in every sport, defence drift
- **User:** "Feels good now. There's still slight things on the hud view when teleporting. How about we darken the screen on teleport like most vr games do. This goes for any time we teleport in any sport, even if its only a few inches or degrees. Golf, frisbee, even bowling."
- **Detection (`WsrVRTeleportFade`, called once per presented frame by `hle/vi.cpp` with the frame's own anchor):** anchor x scene view = world-to-seat for every sport, so one check covers all of them. A blink starts when, in one frame, the eye moves over 3.5 cm sideways (6 cm in Basketball) or 12 cm in height, the view turns over 1 degree, the scale changes over 5 %, the scene changes or first person starts (scenes 4 and up), or the head jumps in the seat (recenter: 20 cm or 34 degrees).
  - Not a teleport: a step no more than twice the previous one (steady motion), and larger limits while the left stick walks (Swordplay, Basketball, Table Tennis: 8 m/s), in a Basketball jump or dunk (14 m/s), in Swordplay knockback or a fall (30 m/s), and in Showdown (8 m/s).
  - Black on the very frame that jumps, held 0.10 s, faded in over 0.20 s. Jumps that keep coming can restart it for 1 s at most. Snap turns blink too.
- **Drawing:** `aurora_set_stereo_fade` is latched with the frame like the anchor; `stereo_overlay::composite_fade` darkens each finished eye (after the HUD, wrist panel and shot window) with a blend constant. The desktop mirror samples the eyes, so it blinks as well. The settings panel is its own layer and stays visible.
- **Log:** `teleport blink (moved|turned|rescaled|recentred|new view) scene= step= up= turn=` (first 200).
- **Defence drift:** in that run the held Mii was pulled 3.3 to 8.0 u per frame, growing, while guarding a shot (game 0x1EC, defence 0x118), until one step passed the 8 u "new place" limit and moved the player about 1 m. The integrator 0x805094A4 adds the body's speed (+0x24 x, +0x28 y, +0x2C z) to its position (+0xC) and never clears x and z. `BskPostStep` now clears +0x24 and +0x2C whenever it writes our position back.
- Built, smoke test alive after 10 s. The smoke test has no headset, so the blink has not been drawn yet.

### Run base_1798010758: Basketball replays off, flat-picture flash, white-outs, blink on scene and hole changes
- **User:** "Disable replays on basketball. It doesn't blink when going to the next course in golf and probably frisbee golf. Blink on scene transitions(though some scene transitions do not like sport select -> sport mii select) There's a flat plane that shows up right before teleporting in some sports (I know golf, basketball). It shows the vanilla view for just a split second." and "on the main menu it has a white out transition between sport select and sport no of players and mii select. There are some others. Remove those."
- **Basketball replays:** Pickup Game manager states are switched by 0x803574B4(mgr, mgr + state) (wanted state at +4, +8 cleared). State tables (enter / update / exit PTMFs, 0x806E0EB8 on): shot +0x1EC update 0x805059AC; replay +0x218 0x805057E0 / 0x80505754 / 0x8050573C; two-angle replay +0x244 0x80505728 / 0x805055D4 / 0x805055BC; both end in +0x2C8. `WsrBskShotState_805059ac` turns a wanted +0x218 / +0x244 into +0x2C8, so neither starts. End of game +0x2F4 (0x80505024) plays the last shot when 0x80506D54 (one caller) is non-zero; `WsrBskFinalReplay_80506d54` answers 0, the game's own path without it. The replay player 0x80528854 is only reached from 0x8052A030 (Pickup): the 3-Point Contest does not use it.
- **Flat-picture flash:** the wipe manager `*(r13-0x32C8)` (calc 0x802672EC, draw 0x80267228) draws a copy of the flat picture on the overlay plane. In VR sessions, scene 2 and up, the draws 0x80265D08 (slots +0x3C / +0x40, vtable 0x806BAAA8) and 0x8026576C (frozen picture, slot +0x44, vtable 0x806BAA80) are left out. The wipes still run, because Golf 0x803F7E48, menus 0x80279BBC and others wait for their "covered" bytes (0x80267000, 0x80266E5C). While the frozen picture is active in a sport the eyes are black instead (at most 1.5 s). Slot +0x48 and the ten +0x4C objects are untouched.
- **White-outs:** the scene fader (vtable 0x806B98B8, draw 0x8023BC78, colour +0x10..+0x12, alpha +0x13) gets 0xFFFFFFFF through 0x8022F074 -> 0x80230888 (from 0x801CF28C and 0x801E72C8 among others). A white one is not drawn in VR. Wipe colour 0 (0x807CF810) is white too; those wipes are hidden with the rest.
- **Scene blink (`WsrVRTeleportFade`):** in scenes 4 and up the fader's alpha also darkens the eyes. Every sport scene created (`g_blinkSceneSerial`, also the same id again: a new golf hole re-creates scene 14) holds the eyes black until the first own view, in Golf and Frisbee Golf until the next stance lock (at most 2.5 s of frames). Menus (scenes 2 and 3) never blink. The flat screen (versus cards, loading) is never darkened.
- **Logs:** `bsk replay skipped (VR)`, `bsk final replay skipped (VR)`, `wipe picture hidden (VR)`, `white scene fade hidden (VR)`, `scene blink ends scene= (view ready|time|left) after`.
- Built, smoke test alive after 10 s. The smoke test has no headset: none of this has been seen in VR yet.

### Run base_1798011740: defenders' blocks made beatable (scene 8)
- **User:** "Replays are gone in basketball. It is near impossible to get a ball past a mii once it starts blocking."
- **Log:** of five normal shots, all aimed within 0.5 deg of the ring, the only one that went in was the one without a defender cue. The four with a cue ended 8.5 and 9.0 u beside the ring or never reached it (79 u away). That the defender touched them is inferred: the hit itself was not logged.
- **Cause (likely):** `BskRaise` gave the CPU defender at most 0.12 s to react. The game's own time is about 1 s (settings +0x1C / +0x20 = 0.99 / 1.19 and 0.89 / 1.10 s, plus a random part, 0x805408C4), for a shot that leaves after a jump.
- **Reaction (`BskRaise`):** now 20 to 50 % of the game's own time, random for each shot (about 0.2 to 0.5 s after the hand starts). A fake keeps the next cue off for 75 frames instead of 45.
- **Body test (0x8050FBD4, wrapper `WsrBskBodyHit_8050fbd4`):** r3 = collision part (player at +0xB4), r4 = ball (physics +0xC). Four spheres, bones at 0x806E1010, radii at 0x806E1020 (1.6, 1.3, 2.2, 1.8 u); the fourth is between bones 23 and 26. Reached through 0x804FD750 from the physics step (0x8050443C) for every player with +0x12C set. For our own tracked shot the radii are 55 % during the call and are put back after it, and the player's own hidden Mii is skipped. The opponents' shots and all passes use the original test.
- **Log:** `bsk shot BLOCKED by a defender N frames after launch` with the ball's and the defender's position.
- Built, smoke test alive after 10 s; not tried in the headset.

### Run base_1798011740: shot clock not reset after a shot, dunks not counted (scene 8)
- **User:** "the shot clock doesn't always reset after shooting".
- **Cause:** our replay skip. The Pickup HUD (update 0x8053F1C0, PTMF 0x806E345C; state +0xF8, jump table 0x806E32D4) waits in state 0x1F for the replay states +0x218 / +0x244, then 0x28 (clears the shot display) -> 0x32 (at +0x2C8) -> 0. State 0 -> 0xA is where the next possession resets the shot clock (0x805355BC: display `*(mgr+0x328)+0xAC`, count +0x112 = 1200 frames, running +0x110), and 0x14 where a shot resets the aim timer (0x80534B80: `+0xB0`, count +0x116 = 300 frames). Without the replay it stayed in 0x1F until a time-out (0x3C) freed it.
- **Dunks (inferred from the code and log):** three of three slams never launched. The aim timer was never stopped or reset, so 0x805059AC step 10 found it at 0, went to step 0x28 and cleared offence flag 0x20, which a launch needs. In runs before the replay skip dunks launched within a frame.
- **Fix (`WsrBskHud_8053f1c0`):** with the manager (`*(r13-0x26F8)` = 0x806F60C8) in +0x2C8 and the HUD still in 0x1E / 0x1F, the HUD goes to 0x28, as the replay would do. Log: `bsk HUD moved on after the shot`.
- Not tried in the headset.

### Run base_1798012449: replay caption back, defenders jumping without a pause (scene 8)
- **User:** "It still shows replay on the screen and aren't the miis supposed to have a cooldown between block jumps?"
- **Shot clock fix works in the log:** `bsk HUD moved on after the shot` after all three possessions that ended with a skipped replay.
- **Caption (inferred from the code):** HUD state 0x28, reached again since that fix, starts the replay caption (0x80534070, HUD message object +0xA4; callers 0x8053F1C0 and the end-of-game HUD 0x8053EFD4). `WsrBskReplayCaption_80534070` skips it in VR; neither caller waits for it.
- **Cooldown:** the CPU controller has one. A jump sets +0x170 = 1 and +0x178 = settings +0x78 (+-10 %, 240 per second; 0x805408C4), and the next jump waits until +0x178 is 0. `CpuData.exbin` (Common/BskScene/common.carc, records of 0xA8 bytes from 0x10) gives 2.0 / 1.0 / 0.25 / 0.2 s for skill 50 / 100 / 150 / 120, blended by skill. `BskRaise` wrote 0 to +0x178 at every cue, so only our 75 frames counted (cues at f=3235 and 3310). It no longer does, and gives no cue while +0x170 is set and +0x178 > 0. The cue log now ends with `rest=` (the setting, in seconds).
- Not tried in the headset.

## Run base_1798013169: Swordplay shapes, shot window on results; own Mii after a ring-out still open

- **Black and red shapes in Swordplay:** `WsrVRObserveViewport` now leaves scene 4's offscreen bakes at (0,0) (200x200 and 256x256 orthographic in the log) out of the eyes: one viewport-only 256x256 rect (`swfBake`). Same kind of fix as Table Tennis. Not headset-tested.
- **Shot window on the results (scenes 14, 15):** `ShotWindowPublishLocked` closes the window for the rest of the shot once the ball (`*(*(0x806F5B80)+4804)` +0x30) or disc (disk+476 -> +16 -> body +4) has moved less than 3 cm for 2 s. Log: `shot window closed (ball or disc at rest)`. Not headset-tested.
- **Own Mii visible after knocking the opponent off: NOT fixed.** P1's four body models (0x80F9CFE0, 0x80FA0140, 0x80F9ED80, 0x80F9F760) are hidden (flags 0x40000060) up to about 90 frames after the ring-out starts; from about +180 frames `WsrVRObserveScnMdlPosture` no longer sees any Mii and P1's WS2_avaA4 0x80F207A0 is updated but not gathered, while the eye stays put. Next: find what draws P1 from then on. Suspects: the RFL head (scene-4 branch of `WsrVRShouldSkipRflHeadDraw`, whose "nearer the opponent" test can use a stale `oppPos`) or the (336,224) close-up picture, whose first two perspective passes have a 608x456 viewport.

## Run base_1798014575: playthrough of every sport, one list of fixes (2026-12-23)

None of this has been tried in the headset yet.

- **Own Mii in Swordplay (Duel, Speed Slice, Showdown), and its round hands:** the fighter's model holder (fighter +0x64): +0x1C head, +0x28/+0x2C round hands, +0x30 body, +0x40 sword, others protectors. `0x805F8B1C` and `0x805F7FE4` queue the RP models through `0x8024E374`; `0x805F79FC` fills the shared instance lists (`*(r13-0x2130)` +0x170: +0x8C..+0xD4; list +0xC = end). Wrappers in `wsr_vr_culling.cpp`: for P1 in first person the head is not queued, the other models get their visible bit (model +8 bit 0, set = visible) cleared, and the list ends are put back, except the sword (+0x8C, +0xB8). This closes the open item of run base_1798013169.
- **Heads of far Miis:** `0x805F2750(fighter, view)` sets the draw level +0x11C + 12*view (1 = far, no head). Level 1 becomes 2 in first person. The near-the-eye head skip no longer runs in Showdown.
- **Start views:** Duel: while the fighters are not placed (about 2 s) the eye stands at P1's mark (0,0,-43), facing +Z, once a `WS2_swf_stage*` model is posed. Other modes stay black until P1 is placed (`g_swfViewReady`, at most 10 s). The Swordplay rig is now reset on every scene-4 creation, rematches included. Table Tennis starts with the stance at (0,-6,-26), side z-, as in every logged run.
- **Showdown direction:** from P1's own facing (FighterMove +0x30/+0x38), at the start and in each new area; it follows a later turn for 300 frames unless the player has unlocked walking or snap-turned. Log: `showdown start facing`.
- **Blocking:** the game's test `0x80601240(attacker col, defender)` blocks only with the defender guarding (input +12), its target (+0x88) being the attacker, flag +0x1C bit 7, blade contact (r13-0x4854 = 0.8) and the blades within 50 degrees of crossed (r13-0x4844/-0x4840). `WsrSwfHitTest_80601240` measures the attacker's blade, swept from its last pose (+0x6C/+0x90) to this one (+0x3C/+0x60), against the player's: within 2.5 u it runs the game's block at any angle, swinging or not. Otherwise the game's own rule applies. Log: `attack on the player`.
- **Speed Slice:** a cut needs the sword hand's grip held; otherwise swordMotion +260/+292 are zeroed (the slice test 0x80601E90 needs +292 > 0).
- **Sword hand:** a grip tap (under 0.25 s, no swing) moves the sword to the other hand in all three modes, `g_swfSwordHand`. The grip no longer guards; the sword hand's trigger does.
- **Frisbee Dog stuck:** FldPlayer states table 0x806EAC08; State 2 `0x805D62B0` leaves for State 3 only when `*(*(r13-0x21A0)+0x74)+0x44` bit 2 is set, by the round flow 0x805DA060 on B with a valid pointer. The disc's held tick `0x805E77D4` runs in State 2 too: with grip pressed it took the disc and cleared the centred pointer, so the game never left State 2 and no throw counted. The held tick now leaves the disc alone while State 2 runs, a grab counts wherever the hand points after 0.5 s, and B is pressed afresh while held. Slowest throw 0.5 m/s (was 0.75). Logs: `fld waiting for pick-up`, `fld aiming`.
- **Bowling pins gone during the scorecard:** `0x804F323C` clears display +0x1F9 when the game camera faces the bowler, and `0x804C809C` then draws no pins. The 100-pin fix now covers 10-pin (+0x1F5, pin sets from +0x18).
- **Red shape in Golf (inferred, not seen in a capture):** bakes at the EFB origin (400x400 in this run) were replayed in the eyes, and the wind gauge sliding in took a new exclusion slot (4 in all) at each step, leaving none for the hole map. Scenes 14/15 now use one viewport-only 400x400 rect and one fixed gauge rect.

## Run base_1798018192: Swordplay own Mii and Showdown, Frisbee Dog lock, Return Challenge opening (2026-12-23)

None of these fixes has been tried in the headset yet. Blocking worked in this run (9 attacks, all "blocked, blades met").

- **Own Mii still drawn:** the hook on `0x8024E374` never ran: the translator inlines small leaf functions into their callers, so a native wrapper on one is dead code. Only addresses the caller reaches with `InvokeDirectCpu<0x...>` can be wrapped; check `build/generated/functions/func_<caller>.cpp` first. That hook is gone. Now, for P1's own holder in first person: `0x805F2630` (fighter shown in either view) answers 0 inside `0x805F8B1C`, which then does not queue the body (0x805F8F58 -> 0x805F8F84); around `0x805F7FE4` the head (+0x1C, null-checked at 0x805F82F4) and the "real Mii" marks (+0xD8/+0xDC) read 0, which leaves out head, hands and protectors but keeps the sword and its trail. The `0x805F79FC` list wrapper is unchanged. Log: `own Mii left out`.
- **Own body in Showdown:** the posture observer ignored models over 500 u from the origin, and Showdown's course is at about (-4640, 732, -2482). There a Mii body within 3 u of P1 gets its draw flags (+0xCC bits 5/6) set, and cleared when it no longer is. Log: `showdown own body`.
- **Showdown sword leaving the hand:** (1) the sword is placed during the frame from the last stand point, while the frame was shown from the new one, so it slid by one step on every walk, turn or push. The frame is now shown from the stand point the sword was placed with. (2) The log has six hand switches, some within a few seconds: any grip tap switched. Now only the empty hand's grip takes the sword.
- **Jitter (likely cause, inferred):** the Swordplay view still used the transposed inverse of the game's view matrix. That matrix is not quite orthonormal, and the error grows with distance from the origin: in Golf (run base_1797656253) it moved the world by 0.14-0.49 u per frame. Scene 4 now uses `ComposeAnchorMtx34` (exact, double) as Golf does. Still there: the game runs at 60 fps on a 90 Hz headset, with 0-5 frames over 20 ms per second in Showdown.
- **Frisbee Dog throw lock:** FldPlayer Aim `0x805D5F90` sets player +0xF4 bit 0 each frame (0x805D60A0..60B8, 0x805D61E0) only while round flow `*(*(r13-0x21A0)+0x74)` has flag +0x44 bit 3 clear (0x805D629C; an earlier version of this note said set) with its machine +0x14 in state 4 or 5, and `0x805DC3A4` is 0. Our launch ignored it: in this run a disc thrown just after pick-up flew without the round counting it and stayed in state 2. `WsrFldPlayerAim_805d5f90` now launches only with the bit set; otherwise the disc stays in the hand. Log: `fld throw not open yet` (changed later, see run base_1798082244).
- **Return Challenge opening:** f=33761..35181 (about 23 s) were on the flat screen: the "Mii portrait camera" rule for the VS card also matched this mode's opening camera, which looks at the player's Mii. The rule now needs the `VS` model drawn within the last 0.5 s (`WsrVRPngNoteVsCard`); without it the opening stays in first person at the table.

## Run base_1798019821: crowd heads, net missing in the Return Challenge opening (2026-12-23)

Crowd heads: run base_1798021009 logs `efbCopy=1` on all 48 face loads; not confirmed by the user yet. The camera change below did NOT bring the net back; see the next section for the cause.

- **Crowd without heads (Duel, Showdown), cause seen in the log:** the crowd's face sheet `box_avatar_dummy01` (512x256 RGB5A3, 0x8062A0A4 -> 0x802A7194) is drawn from 80 face icons. `0x80248AE4` makes each icon with `EGG::CapTexture::copyFromEFB` (0x801A5194), then calls the CapTexture flush `0x801A5A38` (GXGetTexBufferSize + DCFlushRange of the buffer at +0x10). Our runtime treats a flush as "the CPU rewrote this memory" and drops the GPU copy: every `atlas copytex dest=X` was followed by `atlas copy-retire` of the same range, and at the sheet every source had `efbCopy=0`. Fix: `WsrCapTextureFlush_801a5a38` (`wsr_vr_culling.cpp`) skips the flush for that caller (lr 0x80248B7C). The other caller, 0x801BDC4C, writes with the CPU and keeps it. Check: `atlas src-texload ... efbCopy=1`. The earlier theory (32x32 bakes at EFB row 456) was wrong.
- **Net and other things missing in the Return Challenge opening:** the state function `0x80481AC8` (vtable data 0x806DB78C) sets camera mode 2, the Mii close-up at (-7.7, 4.0, -6.2), through `0x80457224(viewController, mode)` (camera = *(controller + 0xA8 + 4*mode); 0 = play camera 0x80457D3C, 1 = 0x80457F68, 2 = close-up 0x80471BC4). The net is behind that camera. (Wrong lead, see the next section.) At this point: the game's table object does not hide it, and our culling hooks and the eye replay have no such rule. Camera change, kept because the opening then uses the same camera as play: `WsrPngCameraMode_80457224` turns mode 2 into 0 while `WsrPngReturnOpening_80481ac8` runs (the translated call sets no lr, so the caller is marked). The next state, 0x80481810, uses mode 0 too. Log: `png return challenge opening: play camera`.

## Run base_1798021009: Return Challenge net still missing, cause found (2026-12-23)

- **User:** "return challenge net is still invisible" (with the play camera, so the camera was not the cause).
- **Evidence:** `WS2_png_table` polygon4 (`m_net`: depth update off, blend src 4 / dst 5, 1 TEV stage, texture `net` 64x64) is one 7-vertex strip, six 4-vertex strips and one triangle. The log has exactly these as `[shadow-overlay] skip` (prim 152 verts 7 / 4, prim 144 verts 3) from the opening's second frame.
- **Cause:** in `push_resolved_draw` (`command_processor.cpp`) the shadow rule read `get_texture(i)` before `resolve_sampled_textures(info)`, so it tested the texture left by the previous draw. A skipped draw returned before resolving, so the shadow copy stayed in the slot and every later draw without depth writes was dropped too, until a depth-writing one resolved.
- **Fix:** resolve first, then test. The earlier claim that the net is the kept 18-vertex / 48-index strip with depth writes (run base_1797557665) is wrong; the net does not sample the shadow copy.
- **Check:** no `skip` line with prim 152 verts 7. Not tried in the headset yet; watch that the ground shadows stay clean.

## Run base_1798021622: Table Tennis ground shadow glitch back (2026-12-23)

- **User:** "The old shadow glitch is back on table tennis and table tennis return challenge."
- **Cause:** scene 11 makes 128x128 and 256x256 R8 shadow copies. The skip rule only tested for 128x128. A ground mesh that samples only the 256x256 copy used to be dropped by accident (the stale-texture bug fixed in the section above); with the right texture tested it got through. Frame dump: `persp draw samples copy ... map=0 256x256 gxfmt=40`, one per frame.
- **Fix:** `push_resolved_draw` skips draws without depth writes that sample a fresh 128x128 or 256x256 R8 copy. `[shadow-overlay]` lines now carry `size=`.
- **Check:** `skip size=256` lines appear, no `persp draw samples copy` line with gxfmt=40. Not tried in the headset yet.

## Run base_1798021903: shadow still there with both R8 sizes skipped (2026-12-23)

- **User:** "Shadow is still there." The log shows only `skip` for the R8 shadow meshes (128x128 and 256x256), so what is left samples another texture. Exact draw not identified.
- **Lead:** before the net fix the rule also dropped the translucent draws after the shadow meshes, and the shadows were accepted then. Those signatures (run base_1798021009): prim 160 verts 4 (dst 5, 1 stage; dst 1, 2 stages), prim 144 verts 6 and prim 152 verts 4 (dst 1, 2 stages), and the 7/3/4-vertex pieces shared by `m_net` and the `net_shadow` model.
- **Ruled out from main.dol / Common.carc:** the ball blob `0x8046E5F0` / `0x8046AAE0` (GX_QUADS, `ball_shadow` 32x32 + `ball_shadow_mask` 4x4, clean zero edges; prim 128 was never in the dropped set).
- **Shadow draw callback `0x8045613C`** (address taken at 0x804568A4): field `0x8045A760`, players `0x80460F48` (`0x8045F238`, `0x8045F524`), Return Challenge `0x8048834C`, ball `0x8046E5F0` and `0x8046E4C8`; shared two-texture setup `0x80459A10`.
- **Change:** `push_resolved_draw` hides those following draws again (`s_afterShadow`, per texture slot, ended by a depth-writing or 2D draw) but keeps any draw sampling the net texture (64x64, format 2). This can hide harmless effects too, as before the net fix.
- **Next:** the `[shadow-overlay] after-skip` lines list each hidden draw with its real textures. Use them to name the shadow and hide only that. Not tried in the headset yet.

## Portable game folder and builder release (2026-12-23)

- **Disc next to the exe:** `tools/build.ps1` stages `build/extracted` to `<out>/disc` (hard links, else copies) and rewrites a `dvd_root` that names this checkout's `build/extracted` to `../disc`. `ChooseDvdRoot` (`runtime_config.h`): configured folder if it exists, else `<exe folder>/disc`. Log: `[dvd] root:`. The MSVC runtime DLLs Dawn imports are staged too.
- **Builder release:** `tools/package_builder.py` (see the next section) packs the builder with a `kit` folder: the git-visible sources, a self-contained translator at its normal output path, and `tools/dawn-vulkan`. `kit/builder-kit.txt` marks it (`Workspace.IsKit`). The packaged `webgpu_dawn.dll` gets its embedded source paths overwritten at the same length, because they hold the build PC's home path.
- **YamlDotNet 15.1.2 -> 18.1.2:** the advisory GHSA-r5w3-c3gf-w53h (NU1903, warnings are errors) stopped a clean translator build.
- **First builds were impossible:** the documented steps never made `base_translation_output.json` (needs `translate-recursive --output-metadata`) nor `data_sections_init.cpp`, `RuntimeConfig.h` and `guest_symbol_table.cpp` (`generate-data-init`); this checkout had them from 2026-12-11. CMake also needs `-DMKW_TRANSLATED_SHARD_MANIFEST`, which was only in the old `CMakeCache.txt`. The builder and the docs now do both.
- **Translator tests do not compile here:** `Translator.Tests` refers to upstream's `Launcher/WiiCompiled.Setup.Common`, which is not in this repository.

## Desktop builder in Rust (2026-12-23)

- **Port:** the WPF builder is replaced by `src/builder/core` (no window, tests, `--example build`) and `src/builder/app` (Tauri 2, UI in plain HTML/CSS/JS). The build steps, Mii database format and folder layout are the same. `core/src/stage.rs` mirrors the staging in `tools/build.ps1`.
- **Library versions:** `resolver = "3"` with `rust-version = "1.91"` keeps Cargo on Tauri versions that Rust 1.91 can build; newer ones need 1.92 or later.
- **Mii editor frame:** it is served from its own origin (`miieditor` scheme). wry adds initialization scripts to sub-frames on Windows even when they are meant for the main frame only, so Tauri's `invoke` and its key exist in the frame. The frame's content policy blocks the request, and `page_only` in `app/src/main.rs` refuses any command whose `Origin` is the editor. Both were tested; the second with the content policy bypassed.
- **Other systems (untested; Linux has its own game since 2026-12-29):** Linux and macOS cross-compile the Windows game with the same LLVM-MinGW release. For that, two `#include <Windows.h>` became `<windows.h>` (`settings_overlay.cpp`, `OSMemory.cpp`), because MinGW's header has a lowercase name.

## VR only, and the Mii editor without Node.js (2026-12-23)

- **VR only (user request):** the desktop fallback is gone, with `[vr] enabled`, `[vr] required`, the F10 "Enable OpenXR VR" box and the builder's two switches. Old values in a `Config.toml` are ignored. If `OpenXRPrepareAurora` or `OpenXRStartAfterAurora` fails, `FailWithoutHeadset` (`main.cpp`) shows a message and the game exits with 1.
- **`--smoke-test`:** lets the build check run without a headset; `tools/build.ps1` and `core/src/stage.rs` pass it. Nothing else does.
- **Mii editor:** `core/src/editor.rs` downloads mii-creator's 12 packages and esbuild's own binary from npm (fixed versions, SHA-512 checked) and compiles the styles with the `grass` crate. `build.mjs` is gone; its UMD wrapping is now `wrap_umd`. The result was compared with the Node.js one: same scripts apart from path comments, same style rules apart from how colours are written.

## Safety page before a sport, and jitter in builder-made games (2026-12-23)

User, first game built with the released 0.2.1 builder (run base_1798073237): "weird stuttering on the sport menu"; in Golf "a weird jitter before hitting the ball that goes away after hitting"; the "be aware of your surroundings" screen before sports, black in Golf, to be skipped completely.

- **Safety page:** object at r13-0x3430 (`0x806F5390`, ctor `0x8023AE08`), layouts `52000..52003_playAdviceA..D` (table `0x806B9890`), text message `0xCB2100`. Open `0x8023ACB4`, frame `0x8023ABA0`, draw `0x8023AB30`, "A was pressed" `0x8023AB04`, close `0x8023ADAC`.
  - Only `0x802315E8` (wait for a scene load; caller `0x8022FC50`, twice, by `InvokeDirectCpu`) opens it: the scene loads in the background (`+0x54` bit 0), load phase `+0x6C` == 3, byte `+0x64` != 0, and the previous scene (scene manager `+0x1C`, set at `0x801C3610`) is not a sport: the table `0x80665AF0` (stride 0x1C, read by `0x8022ED70`) has 1 at `+4` for exactly scenes 4..17. `0x80231670` is the only read of that byte in the scene manager's code (`0x8022E000..0x80238000`); it is set at `0x8022F8F4`.
  - **Change:** `WsrSceneLoadWait_802315e8` clears the byte first, which is the game's own path for loads without the page. Log: `[wsr-vr] background scene load without the safety page`.
  - Why Golf's page was black was not looked into.
  - **Tested without a headset** with a temporary hook (removed) that asked the scene manager for a scene from the menu (`0x801C3644`, r3 = manager, r4 = scene id). Without the skip, Golf sat on the page waiting for A. With it, the page never opened in any of scenes 4..17. Most of those scenes crash after loading when entered this way, because no mode or player is set up; a control run with the page and a simulated A press (`*(page+0x1C)+0x116` = 1) crashed the same way.
  - Not the same thing: the small advice icon `61300_common_remoteAdvice` (ctor `0x803711A4`) in Swordplay's round intro (`0x805C8C0C`) and in the shared `OnePlayerIntroLyt` (ctor `0x802CAFCC`). Those are unchanged.
- **Jitter, likely cause:** a new `Config.toml` got `[vr] frame_interpolation_fps = 1` and no `gx_thread` (off on the PC). The development `Config.toml` had been set to `0` and `true` by hand on earlier findings (club flicker 2026-12-14, "jitters more" 2026-12-18), but the defaults were never changed. The user's log shows `pacing: frame-first (VR interpolation)`.
  - **Change:** both defaults now match the development settings, on every platform. An existing file keeps its values.
  - The menu's stutter had no measurements; `guest-pace` is now logged in scene 2 too.
- **Open:** none of this has been tried in a headset yet.

## Frame interpolation jitter: cause found and fixed (2026-12-23)

User: "Can we fix the cause because frame interpolation was quite nice."

- **Cause:** `inverse_rigid_view` in `src/aurora-main/lib/scene_camera.hpp` inverted the game's view by transposing it, although it accepts views up to 0.002 off orthonormal. This is the mistake Golf's own anchor had until 2026-12-18 (run base_1797656253); the interpolated copy of the anchor kept it. Blended images were therefore shifted against the unblended ones (weight 1 uses the anchor as is), by an amount that grows with the distance from the world origin.
  - Golf: view error 2e-5 to 8e-5, changing every few frames while aiming, ~2000 u out. A still eye at the tee saw 4 to 20 mm of shift, different per blend weight.
  - Sport menu (after A on the title screen, temporary A-press build, run without a headset): view error 1.3e-4 at ~9100 u, the largest of the scenes measured. The recorded views through the old code: 20 to 50 mm between blended and unblended images. With the new code: at most 0.08 mm.
- **Fix:** exact inverses and products in double precision; `SceneCameraMotion::sample` applies the eye's movement on top of the frame's own anchor, so a still eye gives that anchor unchanged. The view rebase of the previous draws uses the same exact inverse.
- **Test:** `StereoInterpolation.RoundedGameCameraDoesNotMoveTheSceneOfAStillEye` fails with the old code and passes now. The suite was built by hand: 392 pass, 6 fail the same way with the old header (5 `CockpitGeometry`, 1 `GXLighting`). `gx_test_stubs.cpp` misses 7 functions, so the CMake target `gx_fifo_tests` does not link at present.
- **Ruled out:** anchor and view read from different frames (both are read at the frame boundary on the guest thread; the repeated `glf-anchor` lines come from the hand and overlay callers).
- **Default:** `[vr] frame_interpolation_fps` is 1 again on the PC and stays 0 on the Quest, for speed (41.8 fps in Golf, 2026-12-18). The per-second `[vr-motion]` and `[vr-worker]` log lines are now on whenever interpolation is on.
- **Open:** not tried in a headset. The club flicker of 2026-12-14 was seen with this error in place, but it has not been shown to be the same fault.

## Menu pointer, results-screen Mii face, launcher settings (2026-12-23)

User, with screenshots: on the sport menu the beam sometimes ends far from the hand cursor; on the results screen a Mii has a corrupted face. Both causes come from the code and old logs. Neither was reproduced, and neither fix has been tried in a headset.

- **Pointer:** the HUD's follow rotation was reset when following was switched off, but a sport frame still being drawn could publish a turned one afterwards. Nothing replaced it in the menu, so the aiming screen stayed turned against the picture. `get_stereo_hud_follow_rotation` (`src/aurora-main/lib/gfx/common.cpp`) now gives no rotation while following is off or locked.
- **Mii face:** the icon maker `0x80248038` builds each Mii's display lists, vertices and textures in a temporary heap, draws, copies the icon (`0x80248AE4`) and destroys the heap, so the next Mii is built at the same addresses. The GX thread can still be drawing the first one then, most of all right after a scene change. Run base_1798079615 has a draw cut short (`truncated draw`) at such a moment; about 15 older logs have the same.
  - **Fix:** `WsrCapTextureFlush_801a5a38` calls `GxThread::Drain()` when it returns to `0x80248B7C`, the icon maker.
- **Launcher:** the Play page offers eight settings (`core/src/settings.rs`) and a game folder of the user's choice (`Workspace::set_game_folder`, `game-folder.txt`). The per-category volumes of `[audio]` are left out: whether they affect this game was not checked.
- **Checked:** smoke test base_1798081069 (no headset; menu at 60 fps, no truncated draw), 21 core tests, and the Play page in a browser with a stand-in for the app. The release archive was not rebuilt.

## Run base_1798082244: Frisbee Dog disc locked to the hand (2026-12-23)

User: the balloon fix "locks the frisbee even when it should not".

- **Seen in the log:** one release refused (`fld throw not open yet`), then no more Aim ticks (`fld aiming`), no launch and no further refusal for about 17 s, until the game was closed. The held tick kept the disc in the hand.
- **Cause (from the code; the log fits, but it did not record the player's state):** the game's own swing detector `0x805B7028` (swing part at player +152, called from `0x805D7CD4` each frame) fires on a flick while throws are open (+0xF4 bit 0). It sets +0xF4 bit 1, requests 3 ("thrown") on the machines `*(player+276)`+8 and player +196, then calls vtable +24 = `0x805D8CD8` -> `0x805D56AC`. We only blocked that last call. Aim `0x805D5F90` leaves for state 5 (`0x805D586C`, after-throw wait) as soon as +196 is 3, and our launch code runs only in Aim. Any flick with the disc still held could do this. A refused release made it likely, because the player then swings again.
- **Fix:** `WsrFldSwingDetect_805b7028` sets +0xF4 bit 1 around the detector, which then stops at 0x805B7144 before marking a throw. Our release does that marking itself (`FldMarkThrown`), so Aim leaves for state 5 after our launch as it does after the game's own; before, that also depended on the detector firing. A flying disc alone does not end Aim (0x805D6200).
- **Refused release:** it now waits up to 10 frames for the throw to open, then is dropped, and the disc can be thrown again. A release in the course view no longer throws the disc when the view closes.
- **Logs:** `fld throw open` / `fld throw closed`, with `release dropped` when a release ran out.
- **Checked:** build and smoke test only; scene 7 was not entered. Not tried in the headset yet.

## Run base_1798083141: Frisbee Dog prompt, pointer and a loose grip (2026-12-23)

User: hide "press B to take a stance" and the Wii Remote pointer; with the grip let go the disc used distorted
MotionPlus tracking and must always follow the controller.

- **Earlier fixes held:** this run has 10 rounds of launch, dog chase and next pick-up with no locked disc and no stuck
  round, and one early release dropped with the disc kept in the hand.
- **Prompt:** message 0xFEBC00 ("B: Take stance") is group 65212, the layout `65212_fld_BtnAdvicet`. Its `N_TextR_00`
  (children `N_lineR_00`, `T_TextR_00`) is skipped at draw time in `0x801976B0`, as `N_BbtnText_00` already was.
- **Pointer:** `CursorMgr` (r13-13008) places the hand; `0x80241DD4` updates 4 cursor objects with `0x8024C754`. Each is a
  set of effects (`WS2_cursor_indicator_light_%d`, `WS2_cursor_normal_%dp`) placed at +36 while byte +52 is set, else at
  the default (r13-13176) = (0, 12800), set by `0x8024CA90`. We clear +52 around the update only, so the pointer still works
  for the pick-up. `0x80264058(mgr, player, on)` turns it on: the round at 0x805DA3C8 (and never off), the pause
  screen at 0x80220F88. Hidden only while the player's part runs, the view is immersive and no menu turned it on.
- **Loose grip:** a release under 0.5 m/s cleared `diskHeld`, and a disc in Aim with the grip already open was never taken
  over, so both showed the game's own pose. Now Aim (state 3) always takes the disc, a slow release keeps it, and
  a controller out of sight leaves it where the hand last was.
- **Logs:** `fld lyt: N_TextR_00 ... not drawn`, `fld pointer ... hidden`, `fld pointer turned on by a menu / the round`.
- **Checked:** build and smoke test only; scene 7 was not entered. Not tried in the headset yet.

## Run base_1798084496: Frisbee Dog "Press B to take the Frisbee" still shown (2026-12-23)

- **User (screenshot):** the banner "Press B to take the Frisbee." is still there. It is not the "Take stance" text hidden in
  the section above, which the user had paraphrased.
- **Cause:** it is message 0xFEB102, group 65201: `65201_diskSetBtn`, `T_disk_00` in `N_disk_00`. Its `N_btn_00` holds the
  window, `N_remo_00` ("Point the Wii Remote at the middle of the screen", 0xFEB101) and `N_disk_00`, nothing else.
- **Fix:** `0x801976B0` skips an `N_btn_00` that has an `N_disk_00` child in scene 7. Other layouts also have an `N_btn_00`
  (pause, retry), without that child. The layout's animation and button logic still run.
- **Also in this log:** `fld pointer ... hidden`, `N_TextR_00 ... not drawn`, and held ticks with grip=0 right after a
  pick-up. How the disc looked in the headset was not reported.
- **Log to look for:** `fld lyt: N_btn_00 ... not drawn`.
- **Checked:** build and smoke test only; scene 7 was not entered.

## Frisbee Dog `RT` callouts redrawn with solid shapes (2026-12-23)

- **User:** the callouts should be "less liney".
- **Art (`tools/gen_vr_callouts.py`):** the ring, outlined trigger and stroked letters are now a filled bubble with a soft
  shadow, a filled white trigger and heavy filled letters. Blue is waiting, green is pointing at the dog, as before.
  File names, the 256x256 size and the quad in `FldPublishDogCalloutLocked` are unchanged.
- **Checked:** both images inspected at 256, 96 and 48 px on sky and grass colours; build and smoke test (base_1798085352).
  Scene 7 was not entered, so the new art has not been seen in the headset yet.

## Run base_1798086213: Frisbee Dog throws inconsistent (2026-12-23)

- **User:** "Throws still feel quite inconsistent." The 8 launches in the log read 2.4 to 10.9 m/s of hand speed.
- **Cause (from the code and a simulation; the old log has no hand poses to prove it):** the same fault as Golf's uneven
  power. `WsrFldDiskHeld_805e77d4` divided one pose step by the wall time between two guest ticks, but the poses are
  located for the display time. A tick that repeats a pose reads 0, one that skips a pose reads too high, and the release
  took the highest reading, so speed, direction and the bank sample all moved with it. The heading rate assumed 60 Hz.
- **Fix:** `throwing::MeasureSwing` (new `wsr_vr_throw.h`): one sample per located pose (`sample_ns`), speed and direction
  from the same stretch of at least 40 ms, the fastest forward one in the last 140 ms; the heading rate covers 80 ms.
  Release threshold 0.5 m/s, launch speed map, aim assist, pitch and bank limits are unchanged.
- **Simulation (4000 equal swings per case, poses at 60 / 90 Hz, 60 Hz ticks with jitter, 12 % late poses):** the standard
  deviation of the measured speed fell from 0.63..1.44 to 0.06..0.34 m/s. Example, 90 Hz: 3.6..10.7 before, 5.9..6.9 now.
  The means are within 12 %, so the power map was left alone.
- **Compare:** the game's own launch speeds for the 8 logged throws were 0.69..0.80 u/frame, ours 0.52..0.96.
- **Log to look for:** `fld swing valid=1 mps=...`, with the hand poses of each release.
- **Not changed:** Frisbee Golf (`WsrDglDiskHeld_80207ee4`) measures its throws the old way.
- **Checked:** build and smoke test only (base_1798086543); scene 7 was not entered. Not tried in the headset yet.

## Run base_1798086606: Frisbee Dog throws too hard (2026-12-23)

- **User:** Frisbee Golf "felt about right beforehand" (so its throw measurement stays as it is); Frisbee Dog "now throws too
  hard".
- **Log:** the new measurement is steady: 5 launches at 6.4, 7.4, 7.4, 7.4 and 8.1 m/s (2.4 to 10.9 the run before). The map
  0.34 + 0.080 per m/s gave 0.85..0.96 u/frame; the game's own launch speeds for the same swings were 0.68..0.80. The map
  had been raised on 2026-12-19, when the old measurement often read too low.
- **Fix:** launch speed = 0.36 + 0.050 per m/s, at most 0.86: 0.68 / 0.73 / 0.76 at 6.4 / 7.4 / 8.1 m/s. Gentle throws
  change little (3 m/s: 0.58 -> 0.51). Spin follows the launch speed as before.
- **Checked:** build and smoke test only. Not tried in the headset yet.

## Skydiving: scene 17 `OmkScene` (2026-12-23)

- **User:** "We will now implement Airsports: skydiving as that plays in the intro."
- The jump is **not** in scene 13 (`PlnScene`, the planes). A fresh save goes scene 0 -> 1 -> 17 by itself.
- **Singletons (r13 = 0x806F87C0):** `0x806F5158` graphics (`+0x3C` main camera, camera-to-world 3x4 at `+0x30`);
  `0x806F5160` config (`+0x44` mode: 1 opening, 0 normal, 2 other); `0x806F5168` actors (`+0x38` player);
  `0x806F5178` input (`+0x14` remote orientation as a quaternion, read from the KPAD direction vectors by `0x801D32B4`).
- **Flow** `0x801D7B7C` (vtable data `0x806B5BAC`): `+0x18` dive, `+0x30` phase (0 plane, 1 falling, 2 photos, mode 0 only).
  Dive state = `*(dive+0x12C)`: `+0x34` player position, `+0x40` velocity per substep (4 a frame), `+0xA0` frames fallen.
- **The player's Mii:** body ScnMdl = `*(*(*(player+0xC)+0xB0)+0x68)`, RFL character model = `*(*(player+0xC)+0x188)`; both
  found by searching the player object for the pointers seen in the draw hooks, the same in the plane and in the air. The
  body's origin is 8 u from the player position. World matrix at player `+0x16FC`, posture at `+0x17C4`.
- **Posture:** `0x801D72D0` builds the Mii as camera rotation x fixed turn x remote x fixed turn. The camera drifts and rolls all
  the way down, so with a fixed VR view the remote has to be given relative to the camera (`WsrVROmkRemotePose`).
- **Axes (measured):** this scene takes the KPAD directions in a frame turned a quarter about X (y -> -z, z -> y): without the
  correction the controller's yaw banks the Mii and its roll turns it. The desktop MotionPlus simulation gives other signs
  (pitch and roll mirrored, yaw ignored), so do not check the VR mapping with the mouse.
- **Numbers:** the plane stands still at (3000, 14000, 2500). The player's head is at (3003.35, 14008.75, 2494.7) in their seat.
  The fall is 3.2 u a frame for about 640 frames, then about 2. The game's camera is at 30 degrees when steering starts.
- **`WS2_omk_wii_remote`** is the see-through remote drawn around the Mii at the start of steering; from inside it is a grey ring
  and panels, so it is hidden.
- **Checked without a headset (temporary code, removed):** the desktop camera was driven from the VR seat for the plane and about
  25 s of the fall: level, own Mii gone, other Miis and islands drawn. Four controller poses (flat, yaw, pitch, all three
  at once) fed through the headset's input path: the Mii settled within 0.1 degrees of each.
- **Not checked:** anything in a headset (anchor, culling, scale, comfort, the message page in the plane), the landing and the end
  of the opening in first person, the Air Sports version (mode 0) with its photos, the parachute.
- **Log to look for:** `omk phase ...` and `omk own model hidden`.

### 2026-12-24 · First headset try and rework

- **User:** "looks more like 360 video than a vr game. The falling wasn't controllable. The start was just an extended view that
  lazy rotated with head." Their log (`base_1798091243`) is the Air Sports version (mode 0), not the opening.
- **Seat:** the plane is at (3000, 14000, 2500) only in the opening. In Air Sports the drop zone changes from run to run ((8800, 24000,
  5381), (-4500, 24000, 1500), ...), so the fixed seat of the first version was kilometres from the plane: only sky in view. The plane
  object is flow `+0x1C`, position at `+4`; the seat is now `kOmkSeat` from there.
- **No steering for 9.5 s:** the dive's velocity function `0x801DB568` zeroes vx/vz while the counter `+0x80` of the game camera's shot
  (`*(*(*(0x806F5168)+0x18)+0x1F8)`) runs 1..570 (`0x801D5640`). The game skips the shot by writing 999999 (`0x801D95A4`); so do we.
- **Drift too small to see:** vx/vz (dive state `+0x40`/`+0x48`) peak near 0.07 u per substep, about 0.28 u a frame or 2.3 m/s.
  `OmkBeforeFlowStep` adds up to 7 times that to `+0x34`/`+0x3C`, back to the game's own within 15..60 u of another Mii (24 slots at
  `*(0x806F5168)+0x44` -> `+8`, state `+0x1790`, position `+0x1794`), and nothing while linked (`+0xB8`), under the parachute (`+0xD0`,
  `+0xD1`) or with `+0x110`/`+0x100` set. The game keeps the player within the radius `+0x1CC` (460) of `+0x1C0`.
- **MotionPlus:** the posture follows the remote quaternion at `*(0x806F5178)+0x14`, which stays constant while the KPAD requested mode
  (`0x8076A718+0x659`) is 0. The menu's check `0x8028504C` sets it through `0x800CC980`(channel, 5). A desktop run that jumped
  straight into the scene had it off and the Mii ignored every pose; whether that also happened in the headset is unknown, the log
  did not show it. The flow hook now switches it on and logs `omk MotionPlus was off in the fall: turned on`.
- **Eyes:** 5 u along the Mii's body from its matrix (`+0x16FC`; head measured at 4.6..5.6). In the first 2 s the Mii is up to 26 u from the
  dive position, so the matrix counts, not the dive state. The body is drawn again during the fall; only the head stays hidden.
- **Trap for desktop tests:** `0x801E4AAC` (from `0x801D6EF4` -> `0x801E52BC`, after the flow step) pushes the drawn Mii away from the game
  camera when it comes too close. Moving the game camera into the first-person seat shows the body 40..95 u off; with the game's own
  camera it is exactly 5 u from the eyes. The headset view does not move the game camera.
- **Checked on the desktop (temporary code, removed), in both modes:** scripted controller poses change the direction of the drift from the
  first seconds, about 50 u back and forth in 5 s; in Air Sports the other Miis appear, the drift slows near them, link-ups and the
  photo view work.
- **Not checked:** all of it in a headset (seat, scale, comfort at 8x, whether gloves plus the Mii's own arms confuse), the parachute.
- **Log to look for:** `omk opening shot of the fall ended at 2`, `omk MotionPlus was off`, `omk phase`.

### 2026-12-24 · Second headset try: still flat, not first person; opening skipped

- **User:** "Same issue but now not first person while skydiving. It's not 3d just the lazy following flat view but extended to full
  view. Also, this is unbearable make it so that it does not start with skydiving."
- **Cause 1, near layer on the HUD:** the scene draws far world, a full-screen depth-reset quad, then the near world (plane, Miis).
  Aurora's stereo replay took the quad as the start of the HUD and put everything after it on the flat HUD quad.
  `aurora_set_stereo_layered_world(true)` in scene 17: the quad becomes a depth clear per eye and does not start the HUD.
- **Cause 2, eyes at an old camera (Air Sports only):** `TryReadActiveG3dCameraView` rejects cameras more than 20000 u from the origin.
  The Air Sports dive starts at y = 24000, up to 41400 u out, so every camera was rejected and the eyes were placed from the view of the
  scene's first frame. The bound is 100000 in scene 17. The opening starts at y = 14000 and never showed this, and earlier eye
  checks had only used the opening: check Air Sports (mode 0).
- **Own body:** trunk, straps and goggles are one mesh around the eyes and showed as grey plates. `WsrVROmkKeepArms` runs before the own
  body's `CALC_VIEW` and scales every bone but `arm_*` and `wrist_*` to 0 at the chest: world matrices at ScnMdl `+0xEC`, index ResNode
  `+0x10`, node dictionary at ResMdl `+0x14`. `WS2_common_sun_lensfx` (lens flare) is hidden by name.
- **Opening skipped:** `0x8022F074` gets the scene request (r4). When it is 17 and the current scene (`*(*(r13-13448)+24)`) is 1, the hook
  writes `*(r13-12936)` `+20` = 14, `+2718` = 1, `+2716` = 0, sets the "opening seen" byte `*(*(*(r13-13408)+40)+8)+16+19780` = 1 and
  requests scene 2. Hooking `0x8022EF88` did not work.
- **Checked on the desktop (temporary code, removed):** images of both eyes in Air Sports show cabin, other divers, islands and a level
  horizon, 2 minutes into the fall too; two starts on a new save go 0, 1, 2 without scene 17; Swordplay, Golf and Table Tennis look
  right.
- **Not checked:** a headset, landing by parachute, and these eye images with frame interpolation on.
- **Log to look for:** `skydive opening skipped`, `omk phase 1 mode=0`.

### 2026-12-24 · Third headset try: view accepted, steering rebuilt

- **User:** "Controls are jank but the vr view is good enough i guess" (`base_1798097901`, Air Sports). The log showed no fault, so the
  causes below come from the game's code and have not been confirmed by the user.
- **Lag:** `0x801DB0D8` adds 0.0008 x lean to vx/vz and multiplies them by 0.997 each substep (0.004 and 0.99 while `+0xB8` > 0), four
  substeps a frame: a time constant of 1.4 s. The first rework multiplied that drift by 8, which felt like sliding on ice.
- **Now:** `OmkBeforeFlowStep` writes vx/vz (dive state `+0x40`/`+0x48`) itself, 0.30 u a substep at most (the game scales the drift by 0.3 at
  `0x801DBD00`), 0.10 within 15 u of another Mii, eased by 0.12 a frame. Direction = the horizontal part of the controller's up
  axis, dead zone 6 degrees, full at 35. The left stick wins while it asks for more; it is relative to the head.
- **Neutral pose:** pitch and roll of the controller 30 frames into the fall or when B is pressed, at most 35 degrees each, taken out of the
  pose for both the drift and the Mii's posture. B no longer turns the view to the game camera.
- **Brake kept:** when the count at `*(0x806F5168)+0x44` -> `+0x88` rises, the game multiplies vx/vz by 0.15 (`0x801DB954`). If the game's
  drift is under half of ours, ours takes its value.
- **Correction:** dive state `+0xB8` stayed 0 through "Triple Catch!" and "Perfect Catch!", so it is not a count of caught Miis as noted
  earlier. What sets it is unknown.
- **Checked on the desktop (temporary code, removed):** scripted poses start, stop and reverse the drift within a fraction of a second in the
  right directions; a hand held 20 degrees down is neutral; the stick goes forward and right of the view; an autopilot on the new
  drift catches other Miis.
- **Not checked:** a headset (speed, comfort, whether the neutral pose is taken at a good moment), the parachute.
- **Log to look for:** `omk neutral hand pitch=.. roll=..`, `omk steer lean=.. stick=.. drift=.. near=..` every 3 s.

### 2026-12-24 · Fourth headset try: steering accepted, skydiving parked

- **User:** "Felt good enough" (`base_1798101717`). The developer note on the skydiving page adds that the mode is very nauseating
  and that they do not want to play it again, so do not plan on more headset tries from them.
- **Log:** one full dive, phases 0, 1 and 2, then back to scene 2, no errors. Neutral hand taken at pitch -8, roll 0.
- **Not used in the logged samples:** the left stick. Only the automatic neutral pose was logged, so B was not exercised.

### 2026-12-24 · Never-compiled Mario Kart Wii code removed

- **Removed from `src/runtime`:** the Direct3D 12 OpenXR backend, `mkw_vr_{culling,first_person,instrumentation,policy}.cpp`, the character
  body IK, `boot_race.cpp`, `strap_scene.cpp`, `gx_model_visibility.cpp`, `gx_native_wheel.cpp`, `friend_code_keyboard.cpp`, all of voice
  chat (including its F10 menu, `[voicechat]` settings and the `MKW_ENABLE_VOICECHAT` option), the headers only they used and
  their tests. An old `[voicechat]` table in a `Config.toml` is ignored.
- **Kept on purpose:** everything for visionOS (Metal backend, `vr/visionos/`, `platform/visionos/`, `immersion_request.h`, the
  `MKW_PLATFORM_VISIONOS` CMake branches). Also `bt_sysconf.cpp` (generic Wii Bluetooth, still excluded from the build) and
  the Retro Rewind product (tied to the translator's manifest).
- **Side effect, a fix:** the translator reads native registrations from every `.cpp` under `src/runtime/src`, compiled or not.
  `strap_scene.cpp` claimed `0x800077C8`, which is `_save_fpr_29` in `MAP.txt`, so that function was left out of the shards with
  nothing in its place. It is now emitted, and it is the only function that changed. An excluded source file can still hide a
  guest function this way.
- **Tests:** `openxr_d3d12_replay_tests.cpp` is now `openxr_vulkan_replay_tests.cpp` (Vulkan only); the visionOS part of
  `vr_policy_tests.cpp` is now `vr_immersion_request_tests.cpp`.
- **Checked:** build and 10-second smoke test (`base_1798103132`, scene 2 at about 60 fps, no faults, no headset connected);
  26 of 29 host tests pass. `mkw_vr_config_tests`, `mkw_vr_wii_remote_tests` and `mkw_openxr_vulkan_replay_tests` fail, and fail the same
  way on the commit before.
- **Headset:** `base_1798103535` (Quest 3, 90 Hz), accepted by the user. The log shows the menus and Table Tennis (scene 11) only, no
  errors and a normal exit. Swordplay and Golf were not in that run.
- **Not checked:** an Android build, a visionOS build (only that its includes and CMake paths still resolve).

### 2026-12-24 · Basketball moved out of the policy file

- **Moved, not changed:** `wsr_vr_policy.cpp` went from 16,648 to about 14,270 lines. Basketball's hooks, ball handling and Mii hand drawing are in
  `wsr_vr_basketball.cpp`, its rig in `wsr_vr_basketball.h`. `wsr_vr_policy_internal.h` holds what a sport file shares with the policy file:
  `PolicyState`, `g_policy_mutex`, the scene id and four helpers (`SelectPresentation`, `MulMtx34`, `InvertAffineMtx34`, `GolfHandWorld`).
- **Still in the policy file:** the parts of shared functions that handle scene 8 (scene reset, `MkwVRFirstPersonGetAnchor`, the versus card,
  hiding the own Mii's head) and `WsrVRRemoteHand`, which also serves Swordplay.
- **For the next sport:** give the new file the policy file's `SKIP_UNITY_BUILD_INCLUSION` entry in `CMakeLists.txt`. `wsr_vr_culling.cpp` has
  other floating-point flags, so do not copy its entry.
- **Checked:** every old code line is still there (three gained `inline`), all 54 hook registrations and all 33,879 translated functions
  are the same, build and 10-second smoke test (`base_1798104853`, menus only, no headset).
- **Headset:** `base_1798105103` (Quest 3, 90 Hz), 3-Point Contest, Pickup Game and Swordplay, no errors and a normal exit; merge asked for by the
  user.
- **Open, Basketball below full speed:** guest pace 46.9 fps in scene 8, against 56 to 60 in the 13 runs before. It is the first Basketball run
  with VR frame interpolation on (Auto, 90 images a second drawn instead of about 47). The game's own time per frame is as before, about 7 ms;
  the rest is waiting for the GPU (`drawdone` wait avg 10 to 12 ms, was 5 to 7). So the likely cause is interpolation, not the split;
  a run with it off would confirm that.

### 2026-12-24 · Frisbee Dog moved out of the policy file

- **Moved, not changed:** `wsr_vr_policy.cpp` went from about 14,270 to 13,211 lines. Frisbee Dog's hooks, callout, held disc and posture code are in
  `wsr_vr_frisbee_dog.cpp`, its rig in `wsr_vr_frisbee_dog.h`. The pointer hooks `0x80264058` and `0x8024C754` went along: they act in scene 7 only.
- **Shared:** `FldComputeHandDiscWorld` is declared in the header because Frisbee Golf uses it. `FloatBits` and `IsFiniteFloat` are now in
  `wsr_vr_policy_internal.h`.
- **Still in the policy file:** the scene 7 parts of shared functions (scene reset, `MkwVRFirstPersonCommit`, `MkwVRFirstPersonGetAnchor`,
  hiding the own Mii's head, the prompts in `WsrGolfLytPaneDraw_801976b0`).
- **Checked:** every old code line is still there (two gained `inline`, one default argument moved to the header), all 54 hook registrations,
  shards byte-identical, build and 10-second smoke test (`base_1798105605`, menus only, no headset).
- **Headset (`base_1798105774`, Quest 3, frame interpolation Auto):** Frisbee Dog for about two and a half minutes, ten throws, 59.9 fps guest pace on
  average, no errors, normal exit.
- **Not checked:** Frisbee Golf in a headset (it shares `FldComputeHandDiscWorld`).

### 2026-12-24 · Frisbee Golf: wrong start position and a broken Mii face

User, headset run `base_1798106174`: "Frisbee golf started me off in the wrong location, then it teleported me. The mii face is also back to being corrupted in frisbee golf."

- **Wrong start, cause seen in the log:** the scene draws the Mii at exactly (0,0,0) for its first frames. The stance locked there, which also ended the scene's
  black early; 28 frames later it locked again on the tee, 231 m away. Older runs show the same (13 origin locks in the kept logs, none in Golf), so the
  Frisbee Dog split did not cause it.
  - **Fix:** `DglObservePosture` ignores the Mii while it is at the origin, so the first lock is on the tee and the view stays black until then.
- **Mii face, cause not proven:** the run has no `truncated draw`, so it is not the fault fixed on 2026-12-23. Two gaps found in the code, both closed:
  - `0x80104990` (called by `RFLiInitCharModel` `0x80102634`) draws the face mask four times with `RFLiCapture` `0x801065F0`, then frees the part textures
    without `GXDrawDone`. `WsrRflCapture_801065f0` now waits for the GX thread after each capture. It logs `mii face mask waited` for the first one and any
    over 1 ms.
  - Display lists the game records itself (`GXBeginDisplayList` to `GXEndDisplayList`; Mii shapes in `0x80103E48`) were never reported to the write tracking, as
    the SDK invalidates only before recording. The list and geometry caches could keep an older or half-written list at a reused address.
    `EndDisplayListRecording` (`gx_frame.cpp`) now reports the range.
- **Checked:** build and 10-second smoke test (`base_1798106816`, menus only, no headset): hook runs, menu at 60 fps, no truncated draw.
- **Not checked:** either fix in a headset.

**Second try the same day.** User: "It still teleports you at the very beginning." Run `base_1798107464`: after the exact origin the game drops the Mii onto the ground at the map's
centre, and the stance locked there (`pos=(0.02,-19.39,0.01)`), 25 frames before the tee.

- **Fix:** the first lock in `MkwVRFirstPersonGetAnchor` now waits until the Mii has stood still for 400 ms and 20 game frames, as later locks already did for the time. In that run the
  lock on the tee came about 0.6 s after the first picture, inside the 2.5 s the black may last.
- **Removed:** an identical second scene 15 block further down in the same function. It could never run before; now it would have.
- **Checked:** build and 10-second smoke test (`base_1798107606`, menus only, no headset). **Not checked:** Frisbee Golf in a headset.

**Third try the same day.** User: "Okay, it doesn't teleport, but it's black for way too long." Run `base_1798107960`: 0.56 s of black on entering, then the game created scene 15 again for
the same hole about 6 s later. The Mii stood on the same tee, so no new stance was locked and the black ran to its 2.5 s limit (`scene blink ends scene=15 (time)`).

- **Fix:** every scene 15 creation now places the player anew (`DglState::placedSerial`), also on the same spot, once a Mii seen in that scene has stood still for 6 game frames (was
  400 ms and 20 frames). `DglObservePosture` ignores the Mii within 0.1 units of the map's centre, which covers both temporary spots.
- **Checked:** build and 10-second smoke test (`base_1798108175`, menus only, no headset). **Not checked:** Frisbee Golf in a headset.
- **Open:** one Golf run (`base_1798014575`) also reached the 2.5 s limit; Golf only locks anew when the lie moves, so the cause may be the same.

**Headset:** the user confirmed Frisbee Golf (start position and black) in run `base_1798108236`.

### 2026-12-24 · Corrupted Mii face on the Mii select: head parts recorded with size 0

- **Seen:** same run, `base_1798108236`: the Mii on the Mii select (scene 3) had a corrupted face. Its card drew 4 opaque parts; the earlier headset runs compared drew 5.
- **Cause:** `0x80103E48` records each head part with `GXBeginDisplayList` / `GXEndDisplayList` and keeps the size that `0x80039860` returns; the face library
  skips a part of size 0. Our `GX__EndDisplayList_80039860` posted the SDK's FIFO object swap to the GX thread, and that late copy (128 bytes at `0x8070CDE0`)
  could overwrite the count at `0x8070CDFC` before it was read back. The game then got 0.
  - **Measured:** recording five of the game's own lists 20,000 times each gave size 0 in 4,421 of 100,000 (1 to 7 % per list). After the fix: 0.
  - **Same look:** forcing size 0 for one part of the same Mii (list of 546 bytes) gives 4 opaque parts and a dark face with a hole; for another (584 bytes) the hair is gone.
- **Fix:** the size and the overflow flag come from the game thread's own recording state (`g_dlRecordState`), and the unused FIFO object swap is gone from both functions
  (`gx_init.cpp`, `gx_frame.cpp`). This covers every list the game records, in all scenes, so it may also be behind the earlier corrupted Mii faces (not proven).
- **Checked:** build, Mii select on a PC with a simulated headset (5 parts, correct face), 10-second smoke test of the final code (`base_1798109726`, menus only, 60 fps).
- **Headset:** `base_1798110034` (90 Hz), Mii select with all 5 opaque parts, then Frisbee Golf; no errors and a normal exit; merge asked for by the user.

### 2026-12-24 · Frisbee Golf moved out of the policy file

- **Moved, not changed:** `wsr_vr_policy.cpp` went from about 13,150 to 12,240 lines. Frisbee Golf's hooks (`0x80200A78`, `0x8021C640`, `0x80207EE4`, `0x80208260`), aim lines
  and posture code are in `wsr_vr_frisbee_golf.cpp`, its rig in `wsr_vr_frisbee_golf.h`.
- **Shared:** `g_blinkSceneSerial` is now declared in `wsr_vr_policy_internal.h`.
- **Still in the policy file:** the scene 15 parts of shared functions (scene reset, shot window, `MkwVRFirstPersonCommit`, `MkwVRFirstPersonGetAnchor` with the stance,
  hiding the own Mii's head) and the American units (`0x8022C250`, `0x8022C2A0`, `0x8022C328`), which use one helper with Golf.
- **Checked:** every old code line is still there, shards byte-identical, build and 10-second smoke test (`base_1798110569`, menus only, no headset).
- **Headset:** `base_1798110698` (90 Hz), Frisbee Golf with two throws, 59.3 fps guest pace on average, no errors, normal exit; merge asked for by the user.

### 2026-12-24 · Table Tennis moved out of the policy file

- **Moved, not changed:** `wsr_vr_policy.cpp` went from about 12,240 to 10,850 lines. The tracked paddle, ball contact, shot guidance, model census and "VS" card
  check are in `wsr_vr_table_tennis.cpp`, the rig in `wsr_vr_table_tennis.h`.
- **Shared:** `ReadResMdlName` and `InvertRigidMtx34` are now declared in `wsr_vr_policy_internal.h`.
- **Still in the policy file:** the scene 11 parts of shared functions (scene reset, `MkwVRFirstPersonGetAnchor` with the stance, walking and height, hiding the own
  Mii's head) and the replay skip (`0x804802E8`), which uses one helper with Swordplay. The wrappers (`0x80467E6C`, `0x8045E718`, `0x80466420`, `0x80481AC8`,
  `0x80457224`) stay in `wsr_vr_culling.cpp`.
- **Checked:** every old code line is still there, shards byte-identical, build and 10-second smoke test (`base_1798111033`, menus only, no headset).
- **Headset:** `base_1798111197` and `base_1798111293` (90 Hz), Table Tennis serves, rallies and walking, 59.3 and 59.4 fps guest pace on average, no errors,
  normal exit; merge asked for by the user.

### 2026-12-24 · Bowling moved out of the policy file

- **Moved, not changed:** `wsr_vr_policy.cpp` went from about 10,850 to 9,640 lines. The ball in the hand and its throw, the swing analyser and aiming observers, the
  hall's side walls and the model census are in `wsr_vr_bowling.cpp`, the rig in `wsr_vr_bowling.h`.
- **Still in the policy file:** the scene 9 parts of shared functions (scene reset, HUD lock, `HeadRigLocked`, `MkwVRFirstPersonGetAnchor` with the stance). The
  `WsrBowl...` wrappers stay in `wsr_vr_culling.cpp`.
- **Checked:** every old code line is still there, shards byte-identical, build and 10-second smoke test (`base_1798111700`, menus only, no headset).
- **Headset:** `base_1798111817`. User: "The pins and the background jitter, and sometimes the screen goes black." See the next section.

### 2026-12-24 · Bowling: jitter and false black blinks (run base_1798111817)

- **Not shown to come from the move:** it changed no code line. This was the first Bowling run with VR frame interpolation on (all 8 earlier ones had it off).
- **Measured:** 55.3 fps on average (earlier runs mostly 59.4 to 59.7). 464 of 4630 headset images were `discontinuous`, against 34 of 8131 in the Table Tennis run
  `base_1798111293`, where no jitter was reported. A single late game frame ended the blend and cut to the new frame, as noted for Showdown before.
- **Change 1** (`seal_frame_locked`, all sports): one missed game frame (gap up to 2.5 intervals, was 1.5) still blends. Longer gaps cut.
- **Change 2:** the anchors of Bowling and Table Tennis used the transposed view as its inverse, the fault fixed in Golf on 2026-12-18. Now `ComposeAnchorMtx34`.
  In the old logs the error at the pins is only about 0.02 u (2 to 3 mm), so this alone does not explain visible jitter.
- **Open:** why the standing pins and the hall would jitter is not proven; change 1 only affects things that move. TEMP log `bwl-steady` (every 300 frames) gives
  how far the pins move against the seat, and what the old inverse would have added. If it is near 0 and the jitter is still there, the cause is in the drawing or
  the head pose, not in the anchor. Comparison test: VR frame interpolation off.
- **Black, cause:** false hits of `WsrVRTeleportFade`. Three blinks (`moved`, step 0, up 0.208 to 0.382 m) came right after the runtime moved its LOCAL / STAGE
  origins; the seat's height changes there and the head's height in the seat changes back by the same amount. One (`new view`) came after a 280 ms hitch.
- **Fix:** height is judged by the head's height in the world against each of the last two frames, and a hitch under 2 s in the same scene is compared as usual.
  Scene starts, sideways steps, turns and recenters still blink.
- **Not our fade:** black while the headset was off or the system menu open (`shouldRender=false`), and about 80 frames of flat screen when the game rebuilt its bowlers.
- **Checked:** build and 10-second smoke test (`base_1798112360`, menus only, no headset). **Not checked yet:** any of this in the headset.

### 2026-12-24 · Bowling: black on a strike, pins still jitter (run base_1798112381)

User: "The screen stills blacks out like when hitting a strike, and the pins still jitter."

- **Black, cause:** with no pin left standing, 0x804F4C74..0x804F4CB0 calls 0x80266EC8 (wipe manager `*(r13-0x32C8)`, style 1 or 2; 0 = replay wipe, also from
  0x804F3B4C, 0x804F4ED4, 0x804F4F08). Its freeze wipe (manager `+0x44`, vtable 0x806BAA80, draw 0x8026576C, active byte `+4`) made `WsrVRTeleportFade` black for up to
  1.5 s. In Bowling the hall is still drawn every game frame under the wipe (`bwl-draw-sum`), so the black hid nothing.
- **Fix:** no black for this wipe in scene 9. The frozen picture stays undrawn, and the wipe itself runs on: the game waits for it (0x80266E5C, checked at 0x804F595C).
  New log line `eyes black` / `eyes back` with the reason (waiting, wipe, fader).
- **Jitter, ruled out** (temporary flat test build with scripted input, since removed): resting pins move 0.000 mm between game frames in the set's own matrices (0x60 bytes per
  pin from set `+0x14`, second matrix `+0x44`, written by 0x804D02D8). As drawn, 10 pins x 2 and the hall stay within 0.0001 u in the world, camera still or moving.
- **Jitter, not proven, two suspects left:** (a) VR frame interpolation: on in the runs with the jitter, off in the 8 before. (b) No anti-aliasing: `AuroraConfig::msaa` is
  never set, so the eyes have 1 sample per pixel, and a pin 18 m away is about 8 pixels wide.
- **Next headset run decides:** interpolation off, then on with a higher render scale. TEMP logs: `image-steady` (a fixed point 183 u down the lane in every headset image,
  blended camera included) and `bwl-pinrest`; `bwl-steady` stays until this is closed.
- **Checked:** build and 10-second smoke test (`base_1798113366`, menus only, no headset). **Not checked yet:** any of this in the headset.

### 2026-12-24 · Bowling: smooth eye images against the pin jitter, throwing backwards (run base_1798113455)

User: "Strike blackout is fixed. Pins still jitter. You cannot throw the ball backwards."

- **Strike:** confirmed fixed in the headset.
- **Jitter, measured in that run:** `image-steady` at most 0.0001 u, `bwl-steady` 0.0 mm in nearly all windows. Pins, seat and camera stand still, so what is left is the
  drawing: one sample per pixel, pins about 8 pixels wide. **By elimination, not proven.** (Wrong as the main cause, see the next section.)
- **Change:** the eye images, the wrist panel and the shot window have 4 samples per pixel (`AuroraConfig::eyeMsaa`, `[vr] antialiasing`, read at launch, off on Android and
  visionOS). Game-wide `msaa` cannot be used: depth copies stop with a fatal error on multisampled targets (`gfx/common.cpp`, `depth_peek.cpp`). The game's own frame keeps
  1 sample. With 4 samples the eyes are drawn one after the other, not in one multiview pass.
- **Backwards, cause:** the throw code only looked for a forward peak; a hand going back (3.3 m/s at the opened grip in one `bwl-twist` line) was ignored.
- **Backwards, rule:** hand still going back above 0.3 m/s, and its best backward speed of the last 0.15 s at least 1 m/s and above the best forward speed. The ball leaves the hand with
  the hand's own direction and speed (up to 6 m/s); the game then owns it, without our steering.
- **Game side:** swing `+0x18` = 1 is the game's own backward throw (0x804EA100..0x804EA168: velocity negated, speed at most 4, controller `+0x4EA` = 1).
  `WsrVRBowlSwingAfter` writes it only for such a throw.
- **Checked:** build and 10-second smoke test (`base_1798114278`, menus only, no headset). A separate stereo GPU test (Vulkan, Dawn validation on, not in the repository) at 1 and 4 samples: no
  validation errors, same picture with smooth edges for the world, the 2D layer, the hands and the walls; at 2688x2880 per eye both held 90 images a second with 20 simple draws.
- **Not checked yet:** both fixes in the headset, the cost of 4 samples in a real scene, Android and visionOS builds. The first start has to build the new eye
  pipelines, so things may stutter or appear late once.
- **Next, if the pins still jitter:** VR frame interpolation off, then a higher render scale. (Superseded by the next section.)

### 2026-12-24 · Bowling: the pin jitter is frame interpolation pairing the wrong pins (run base_1798114292)

User sent a headset recording: pins jitter on a neighbouring lane, later on their own.

- **In the video** (5 s, 151 frames, lined up on the wall behind the pins): two lanes are wrong and the rest stand still. At x = +17.6 the rack is drawn narrower, its
  pins between their real places; at x = -49.85 the only pin left is missing in most frames, then steady. About one frame in six is right, which fits the share of
  images that were not blended.
- **Cause:** all pins are one mesh, so `finalize_frame_interpolation` pairs them between game frames by place, against a prediction (2 x current - previous). Pins stand on an
  even grid: after one wrong pair the prediction lands on the next pin, and the wrong pairs renew themselves with everything at rest. Hidden pins (all-zero matrix)
  are in the same group, which would explain the pin that vanishes (inferred). The game data never moved, which is why every measurement there said 0.
- **Reproduced** with the real matching code and made-up places: after three scrambled frames, up to 189 of 300 runs still had wrong pairs 2 s later. What starts the first wrong
  pair in the game (a rack cleared or set down) was not caught in the act.
- **Fix** (`frame_interpolation.cpp`, `matchPlainSteps`): before predictions are used, draws at rest (0.001 u) pair with themselves, then draws whose step is under a quarter of the
  way to any other candidate, seen from both sides. A draw that landed on its prediction 8 frames in a row keeps being matched by prediction. Applies to every repeated mesh in
  every sport, not only pins.
- **Still ambiguous:** a row that goes from rest to more than half its spacing per frame at once looks the same as a row that moved the other way. The old code was wrong
  there too, though in fewer frames.
- **Checked:** new test `VrRepeatedMeshesInAGridPairWithThemselves` fails on the old code and passes now. `gx_fifo_tests`, built outside the repository: 394 of 399 pass; the 5
  `CockpitGeometry` hand tests that fail also fail with the old code. Its stubs (`gx_test_stubs.cpp`) no longer build or link as they are (no `Log`, 7 missing functions); that
  was filled in only in the outside copy. Build and 10-second smoke test (`base_1798114932`, menus at 60 fps, no headset).
- **Headset:** `base_1798153237` (90 Hz, 4 samples per pixel), Bowling with 17 throws, 57.1 fps guest pace on average, no errors, normal exit; no backward throw in the log. Merge asked for by the
  user, who did not comment on the pins separately.
- **Not checked yet:** the other sports with this change.

### 2026-12-24 · Skydiving moved out of the policy file

- **Moved, not changed:** `wsr_vr_policy.cpp` went from about 9,700 to 9,210 lines. The rig kept on the player, steering, the controller as the game's remote, the hidden own
  models, and the hooks `WsrOmkFlow_801d7b7c` and `WsrSceneRequest_8022f074` are in `wsr_vr_skydiving.cpp`, the rig in `wsr_vr_skydiving.h`.
- **Still in the policy file:** the scene 17 parts of shared functions (scene reset, HUD lock, `MkwVRFirstPersonGetAnchor`). The G3dProc wrappers that call `WsrVROmkKeepArms`
  stay in `wsr_vr_culling.cpp`.
- **Checked:** every old code line is still there, shards byte-identical, build and 10-second smoke test (`base_1798153912`, menus only, no headset).
- **Headset:** `base_1798154005`, plane and about half a minute of falling with hand and stick steering, 56.0 fps guest pace on average, no errors, normal exit;
  merge asked for by the user. The run was closed during the fall, so the photos and results were not reached.

### 2026-12-24 · Golf moved out of the policy file

- **Moved, not changed:** `wsr_vr_policy.cpp` went from about 9,210 to 4,970 lines. The held club, ball contact and launch, putting, backspin, landing prediction, traces, aim line,
  power meter, trail, wrist panel and shot window, and the game-side hooks (HUD bar, info layout, replay, practice, club change, American units) are in `wsr_vr_golf.cpp`, the rig in
  `wsr_vr_golf.h`.
- **Shared with Frisbee Golf, now in the Golf file:** `ShotWindowPublishLocked` and the American units wrappers (`WsrDgl...` as well as `WsrGolf...`).
- **Still in the policy file:** `GolfHandWorld` (used by several sports) and the scene 14 parts of shared functions (scene reset, stance and step-up in `MkwVRFirstPersonGetAnchor`,
  layout view test, the temporary `glf-mv` trace).
- **Checked:** every old code line is still there, shards byte-identical, build and 10-second smoke test (`base_1798154328`, menus only, no headset).
- **Headset:** `base_1798154834`, Golf from the tee to the green (drive, iron, two putts; step-up, meter, aim line, trail, wrist panel, shot window, no practice, no replay) and
  five Frisbee Golf throws (shot window opened on four; on the fifth the game camera never moved far enough). 59.8 and 59.4 fps guest pace on average, no errors, normal exit;
  merge asked for by the user.
- **Not checked yet:** a bunker shot, Frisbee Golf's units (the log line is written once per run, by Golf here), the Quest build.

### 2026-12-24 · Swordplay moved out of the policy file

- **Moved, not changed:** `wsr_vr_policy.cpp` went from about 4,970 to 3,700 lines. The fighter pointers, tracked sword and hitbox, stage position, ring-outs, stage model census, own body
  and the Speed Slice spot are in `wsr_vr_swordplay.cpp`, the rig in `wsr_vr_swordplay.h`. It was the last sport: each now has its own file.
- **Now functions of their own:** the scene 4 parts of `WsrVRObserveScnMdlPosture` and `WsrVRShouldSkipRflHeadDraw` are `SwfObservePosture` and `SwfHideOwnHead`, called from the same place.
- **The rig is still a member of `PolicyState`** (`g_policy.swordplay_rig`), so it is reset exactly as before; only its struct moved.
- **Still in the policy file:** the scene 4 parts of shared functions (scene reset, stance, walking and Showdown in `MkwVRFirstPersonGetAnchor`, viewport and ring-out trace) and
  `WsrSwfReplay_80630eb0`, which shares its ending with Table Tennis's. The other `WsrSwf...` hooks stay in `wsr_vr_culling.cpp`.
- **Checked:** every old code line is still there, shards byte-identical, build and 10-second smoke test (`base_1798155601`, menus only, no headset).
- **Headset:** `base_1798156180`, a duel, Speed Slice and Showdown after the move, 59.2 fps guest pace on average, no errors. The one report was that Showdown enemies did not attack (below).
- **Not checked yet:** the Quest build.

### 2026-12-24 · Showdown enemies did not attack

- **Report:** "It feels like the showdown opponents do not attack the player." Runs with Showdown: 0 attacks reached the player in `base_1798156180` and `base_1798018192`,
  4 in `base_1798019821`. So it is older than the Swordplay move (moving code changed nothing here).
- **How the game decides (main.dol):** the Showdown enemy update `0x80638AFC` (vtable slot `0x806EEAC8`; +8 fighter) sets fighter `+0x1C` bits 0 and 1 when the enemy may attack and clears
  them otherwise. The CPU's attack roll `0x80614EE8` needs bit 1 (through `0x805F3B18`), and any swing (`0x805F2D50`, `0x805F2E24`) needs bit 0. Permission is enemy `+0x170`, set once the
  fighter is drawn (`+0x138` bits 1-4) and its camera depth `+0x124` has been at least 20 u (r13-0x4588) for 30 frames in a row (r13-0x458C, counted in `+0x16C`). It is withheld while
  another fighter stands between the enemy and its target (`0x80638888`).
- **Cause:** `0x805F2750` takes `+0x124` from the sphere test `0x8035F238`, which `WsrSwfCameraSphereTest_8035f238` runs from the head. The game's camera is about 16 u behind the player, so
  the depth came out that much too small and any enemy nearer than 20 u kept resetting its count.
- **Not the cause:** the buttonless guard. The guard flag is read only through `0x805F3BEC`, whose callers are the hit tests and sword motion, not the CPU's decisions.
- **Fix:** `WsrSwfFighterLevel_805f2750` writes `+0x124 + 12 * view` back from the game camera's view (camera `+0x60`, third row, times the point `+0x140`). Draw level and size still come from
  the head. The only other reader found in the Swordplay code is a scale of 0.002 * depth, at least 0.5 (`0x805F3C2C`).
- **Log:** `showdown enemy 0x... may attack now (camera depth ...)`, from a log-only wrapper on `0x80638AFC`, 80 lines at most.
- **Checked:** build and 10-second smoke test (`base_1798156685`, menus only, no headset).
- **Not checked yet:** Showdown in the headset.

### 2026-12-24 · Showdown: every enemy in range attacks, hearts and percent on the hand

- **Report:** "They still don't really like to hit. I think it's because the focused mii is the only one that can attack and it is not always the closest one". The headset run after the depth
  fix (`base_1798156920`) agrees: one `may attack now` line, no attack on the player.
- **Cause 1 (main.dol):** the kumite manager (`*(r13-0x2130) + 0x184`) holds one focused enemy at `+0x24`. `0x806349A4` picks one only when that is 0 (`0x80634778`) and pairs it with the player
  (`0x805FC268`, which sets both targets with `0x805F2978`). It stays until beaten. The others have no target (fighter `+0x88`), so the CPU's attack roll and the hit test `0x80602A4C` skip them.
- **Cause 2:** when an enemy starts to fight, `0x806372A0` sends it and the player half of the way each to the fight distance (r13-0x4940). The player's Mii is held where the player stands,
  so the enemy stopped at about half of its distance plus 10 u. `0x805FE4CC` walks to the goal (move object `+0x48`).
- **Enemy move object** (fighter `+0x70`, the argument of `0x80638AFC`): `+8` fighter, `+0xC` position, `+0x48` goal, `+0x130` queue rank, `+0x138` state (2 waiting, 3 approach, 4 fight, 5-9 hit
  reactions, 10 down; handlers at `0x806EE9A8 + 12 * state`), `+0x170` may attack. Clearing the target returns it to state 2 (`0x806387DC`).
- **CPU:** fighter `+0x68` input, its `+0x5C` decision object (`+0xC` 0 idle, 1 attacking); `0x806152F0(decision, 1)` starts an attack. The CPU has no distance check of its own.
- **Fix (first person only):** target within 32 u, released past 42 u; the goal is at the fight distance from the player, with 12 u between enemies; within 26 u for 20 frames an enemy may attack
  whatever the camera sees, and one that has not swung for 90 to 180 frames is started, 40 frames apart. The focus moves to an enemy 5 u nearer, at most twice a second. Its appearance sound
  (`+0x28` = 0) plays once per enemy.
- **HUD (`mgr + 0x198`; layouts in `LayoutCommon/SwfScene/common.carc`):** `+0xA0` `65021_swf_kumite_enemyName` (focused Mii, `N_nameText*`), `+0xA4` `65022_swf_kumite_life` (`N_life_00`),
  `+0x9C` `65020_swf_kumite_enemyNumber` (`T_number_02`, set by `0x80645EE8` from `0x80633F58`: beaten `+0x2C` * 100 / total `+0x20`). The pointers `+0x5C`, `+0x60`, `+0x64` need `+0x50` bit 0.
- **Hand panel:** Golf's wrist panel, with the hearts and percent tagged as its two lines, over the hand without the sword. `aurora_set_stereo_watch_lines` sets the line boxes and drops the
  kept pictures on a change, so Golf's map cannot show in Showdown or the other way round.
- **Log:** `showdown enemy ... engages / lets go / attacks`, `showdown focus ... -> ...`, `showdown lyt: ...`, `showdown hand panel shown`.
- **Checked:** build and 10-second smoke test (`base_1798157667`, menus only, no headset).
- **Not checked yet:** all of it in the headset (attack pace, the panel's size and place, Golf's wrist panel after the shared change), the Quest build.

### 2026-12-24 · Showdown: only the closest Mii attacks

- **Headset run `base_1798161492`:** every enemy in range attacking works, but "that is difficult. Make it so that only the closest mii can attack". The log has 24 engages, 17 started swings,
  and 5 hits and 11 blocks on the player. The hearts, percent and hidden name panel were all found (`showdown lyt`), and the hand panel was shown.
- **Change:** only the focus (kumite `+0x24`) has a target and permission. The focus moves to an enemy 3 u nearer (was 5), at most every 20 frames (was 30), and never during its own swing. The one
  before loses its target, and a new focus waits its 90 to 180 frames before a started swing. The 32 / 42 u engage and release distances and the spacing between fighting enemies are gone.
- **Kept for a later toggle (user request):** "every Mii in range attacks" as a harder option. Its code is commit `d5e5e8f` (`WsrSwfShowdownEnemy_80638afc`: engage at 32 u, release at 42 u, 12 u
  between fighting enemies, started swings 40 frames apart); the current rule replaced it in `20eb3df`. There is no setting for it yet.
- **Checked:** build and 10-second smoke test (`base_1798161715`, menus only, no headset).
- **Headset:** `base_1798161837`, Showdown only: 26 focus changes, 5 started swings, 1 hit and 9 blocks on the player, 59.4 fps guest pace on average, no errors, normal exit; merge asked for by
  the user.
- **Not checked yet:** Golf's wrist panel after the shared change, a duel and Speed Slice on this build, the Quest build.

### 2026-12-24 · Passthrough off on the Quest

- **Change (user request):** `VrPassthrough()` is `false` everywhere except visionOS, whatever `[vr] passthrough` says. The Quest build no longer asks for `XR_FB_passthrough`, the manifest no longer
  names `com.oculus.feature.PASSTHROUGH`, and the F10 checkbox is visionOS only.
- **Kept:** `openxr_passthrough.cpp/.h`, unused while the setting is off, and the visionOS passthrough.
- **Not checked yet:** the Quest build.

### 2026-12-24 · Compiled Mario Kart Wii features removed

- **Runtime:** motion tricks, the physical and synthetic steering wheels, item throwing, the held item, the boot race and its
  `--race` options, the friend-code keyboard and the kart settings. Old keys for them in a `Config.toml` are ignored.
- **Renderer (`src/aurora-main`):** the cockpit overlay's wheel, handlebar and item (`cockpit_item*.hpp`), the native wheel arrays
  (`native_wheel.hpp`) and the hidden model list (`model_visibility.hpp`), none of which had a caller left. The tracked hands
  and the guide lines are unchanged. `AuroraCockpitHand::hidden` stays: visionOS and Basketball use it.
- **Retro Rewind product:** its executable, icons, `retro_rewind_root` setting, Retro-WFC network rerouting and CMake targets.
- **Kept on purpose:** everything for visionOS, the translator (`src/translator`, with its Retro Rewind support), overlay roots and
  the mod loader, the controller mapping wizard, networking and the right-stick camera switch, which every sport uses.
- **Checked:** build and 10-second smoke test (`base_1798163200`, scene 2 at 60 fps, same log lines as before the renderer change);
  all 214 translated shard files unchanged by the renderer and Retro Rewind part; 21 of 23 host tests pass.
  `mkw_vr_wii_remote_tests` and `mkw_openxr_vulkan_replay_tests` fail as they did before; `mkw_vr_config_tests` passes now.
- **Headset:** the user checked this build and approved the merge.
- **Not checked yet:** the Quest and visionOS builds.
- **Aurora's own tests** are not part of this build. `cockpit_geometry_test.cpp`, compiled by hand, passes 6 of 10; the four hand-shape
  tests that fail also fail on the commit before. `cockpit_gpu_smoke.cpp` compiles but was not run.

### 2026-12-24 · Archery (scene 6): first-person bow

- **Request:** "Let's get Archery working in VR." New `wsr_vr_archery.cpp/.h`; scene-6 branches in `wsr_vr_policy.cpp`; Nunchuk and A/Z in `resort_wiimote_kbm.cpp`. No `recomp.yml` change.
- **Game objects (read in `main.dol` and the generated code, unnamed in `MAP.txt`):** `0x806F6210` avatar manager (`+0x48` array, `+0x50` count, `+0x54` current, `+0x90` raise blend), `0x806F621C`
  sequence manager (`+0x12C` state), `0x806F61F0` physics (`+0xBC` world position of its origin), `0x806F61FC` target manager (`+0x18` array, stride 0x338, `+0x2C` current; body at `+0x1E8`, position `+8`).
- **Sequence states:** 2 wait, 3 bow up (raise blend over 0.7, about 35 frames), 4 drawn, 5 release, 6 end of the arrow, 10 between stages. The game wants A held, then Z too, and shoots when Z is let go. State 2 also waits for
  the HUD (`0x80572484`), so a draw right after "Start" begins late.
- **Arrow** (stride 0x65C): `+8` avatar, `+0x38` body, `+0xC4` flags (bit 0 held, bit 1 posed). `0x80550EC8` takes its tail from bone 16 (right finger) and its direction toward bone 6 (left wrist), bones through `0x80564FC0`;
  offsets at `0x807D5630` and `0x807D55D8`. `0x80550B70` launches at 1.2 along the arrow's axis.
- **Bow** (`WS2_arc_archery`): 1 unit is about 10 cm. The handle is the mesh `mt_remocon`, middle at (0.97, -1.2, -0.83) in the `skl_root` frame. (Handle position and string corrected in the next entry.)
- **Nunchuk:** `0x803157F0` compares the connected controllers with check `+8` (1 wants a Nunchuk on the MotionPlus `0x80315428`, 2 takes either, else none `0x8031556C`).
- **Helper camera:** each frame first draws a small view from a fixed camera at (0, 69.25, 128.36), in the main camera slot. It was taken for the scene view while the bow was drawn, which showed the Mii's head and would have moved
  the world in the headset. The capture now skips it.
- **Desktop check with temporary code (scripted hands, a jump straight into the sport; removed again), no headset:** stance locks on Stages 1 and 2 and faces the target; launches follow the hands; 0, 4 and 9 points as the aim rose;
  60 fps; no crash in 58 s (stages 1 to 3 reached). Seen from the archer's eyes and from the side, the bow stands upright and the arrow lies on it. After the camera fix the head was hidden in every logged draw.
- **Build and 10-second smoke test:** `base_1798165654` (menus only).
- **Not checked:** everything in a headset (how the bow sits in the hand, the string, HUD place, comfort), the Nunchuk screen when coming in through the menus, later stages, more than one player, the Quest build. Left-handed play is not supported.

### 2026-12-24 · Archery after the first headset run: calibration, A, arrow place, aim

- **Headset run (`base_1798167235`), user:** "It cant calibrate wiimotion plus, the a button doesnt work, the arrow is in the wrong place on the bow, and its hard to aim". The fixes below have not been tried in a headset.
- **MotionPlus calibration:** `0x80284D58` starts it, `0x80285164` ends it after 40 samples in a row whose rates differ by at most 0.0002 (`0x80277FC0`), which no hand can do. While it runs (controller list `0x806F50A8`, count `+0x18`,
  array `+0x1C`; controller `+0x1150` MotionPlus object, `+0x3E` calibrating) the bridge reports a remote that lies still, in every sport. Log: `[wiimote] MotionPlus calibration started / done`.
- **A button:** our code took A over in Archery, also in the pause menu. The sequence manager's frame counter (`+0x138`) stops while the game is paused; then all buttons go to the player. In play A is pressed for the player, with short
  breaks in state 2, which can need a new press. State 3 returns to 2 when A is not held (`0x8056D264`).
- **Handle and arrow:** the first entry's position was wrong, because the vertices had been transformed twice. In the `skl_root` frame the handle's middle is (-0.03, -0.6, -0.4) and the arrow lies on the shelf at (0, 0.42, 0).
- **Bowstring:** the first entry was wrong here too: the game draws its own string, `0x80566EB4`, as two strips through the world points `+0x240`, `+0x24C`, `+0x258` of the archer (shown when `+0x5EB` is set). Our guide ribbon is gone;
  the hook sets those points from the hands.
- **Aim:** steadied while the hands hold still; the shot uses the aim from 0.07 s before the release; a ring shows the landing point. Flight step `0x80552C00`: vertical speed minus physics `+0xF0` (0.0002), speed times `+0xEC` (0.9999),
  then the move `0x803434D0`; wind (`+0x74`, `+0x80` on) is added before it and left out of the ring.
- **Desktop check with temporary code (scripted hands; removed again), no headset:** calibration ends by itself; pause menu and Continue work with A; the arrow lies on the shelf; the string runs through the limb tips and the nock, and goes away
  when the hooked draw is skipped; the ring's landing point is within 0.2 units (about 2 cm) of the real one in the eight shots compared, all without wind; stages 1 and 2, 13 points, no crash in 50 s.
- **Build and 10-second smoke test:** `base_1798168666` (menus only).
- **Not checked:** the ring itself (guide ribbons are drawn only in the headset), how the steadying feels, shots with wind, calibration and A in the headset. Left-handed play is still not supported.

### 2026-12-24 · Archery after the second headset run: drop and replay

- **Headset run (`base_1798169098`), user:** "It seems to go exactly where you aim without drop-off. Additionally, the replay puts the arrow in the wrong position." The log shows the calibration ending and A working. The fixes below have not been
  tried in a headset.
- **Drop:** the game's gravity is a constant 0.0002 a step (physics `+0xF0`, set by the constructor `0x8055C63C`), about 0.7 units (7 cm) on Stage 1, and our ring stood on the landing point, which hid it. Now the ring stands where the arrow
  points, and the gravity is doubled (0.0004) while the VR session runs. Measured on Stage 1: 1.42 units (14 cm) below the ring at 104 units. Farther stages are not measured; the drop grows with the square of the distance.
- **Replay:** the launch `0x8054C5BC` records the arrow's place, axes and speed; the replay start `0x8054AFDC` puts them back, and the step `0x8054AB2C` calls the launch `0x80550B70` with r4 = 1, which does not set the speed. Our update hook
  overwrote the recorded pose with the live hands. In a replay it now leaves the arrow alone, and the bow and string take the pose saved at the shot.
- **Replay states:** `0x8056C3E8` replays every 10: state 7, or state 8 for the third 10 of a stage.
- **Desktop check with temporary code (scripted hands; removed again), no headset:** six replays in two runs (state 7 four times, state 8 twice) launch from the same place, axis and speed as the shot; the state-8 replays come down at the same point.
- **Build and 10-second smoke test:** `base_1798169870` (menus only).
- **Not checked:** the ring, the feel of the drop and the replay in the headset; drop on Stage 2 and later; shots with wind.

### 2026-12-24 · Archery: the game's own gravity again

- **User:** "Disable double gravity." The doubling from the entry above is removed (code and docs); nothing writes physics `+0xF0` any more. The ring still stands where the arrow points, so on Stage 1 the arrow should come down about
  0.7 units (7 cm) below it: calculated from the game's 0.0002 a step, not measured again.
- **Build and 10-second smoke test:** `base_1798171673` connected to the headset and logged no game frames; repeated without OpenXR: `base_1798171708` (menus only). Not tried in a headset by a person.

### 2026-12-24 · Archery: aiming circle hidden, HUD fixed, wind arrow shown

- **Headset runs of the previous build (`base_1798172127`, `base_1798172270`), user:** "All right, this feels all good. Let's remove the original aiming circle from the HUD. Also, lock the HUD in place." Then: "Also, forgot to mention, the
  wind 3d arrow is invisible".
- **Aiming circle:** object `0x806F6230`, vtable `0x806E482C`. Its draw `0x80570614` (`+0x3C`) is left out in first person, except for its beep when the bow is held drawn too long (`0x802B76DC`, sound `0x235`). Its update `0x80571048`
  (`+0x24`) also sets the strength of a full-screen blur, the byte `[[[0x806F54A4]+0x20]+0x18]+0x10`. With only the circle gone the whole picture was blurred while drawing, so that byte is set to 0 after the update.
- **HUD:** scene 6 now uses `aurora_set_stereo_hud_follow_locked`, as Bowling does.
- **Wind arrow:** `WS2_arc_windArrow` is a 3D model drawn in a perspective view of its own, (446,60 64x88), over the first HUD draws. Two rules kept it out of the eyes: our list of small views to leave out in this scene
  (`WsrVRObserveViewport`), and the renderer's rule that skips small perspective views drawn after the scene (Mii thumbnails). The view is no longer on the list, and the new switch `aurora_set_stereo_hud_models` (on in scene 6 only) lets
  such draws through, projected onto the HUD.
- **Desktop check with temporary code (scripted hands, simulated headset; removed again):** the eye image shows the arrow above "Wind" on Stages 1 and 2, with and without in-between frames; with the head turned 20 degrees the HUD and the
  arrow stay in place (following starts at 15); no circle and no blur while drawing; no crash in 45 s. The beep was seen in the log only before the blur fix, which does not touch it.
- **Build and 10-second smoke test:** `base_1798173278`, `base_1798173289` (menus only, 60 fps).
- **Not checked:** these three changes in a headset; the Quest build.

**Headset:** the user confirmed the circle, HUD and wind arrow in run `base_1798173928`: "Archery is good."

### 2026-12-24 · Frisbee Dog and Frisbee Golf: HUD fixed in place

- **User:** "Lock the HUD on both Frisbee Golf and Frisbee dog. Make sure the HUD rotates with the direction change in Frisbee Golf."
- **Both:** scenes 7 and 15 now use `aurora_set_stereo_hud_follow_locked`, as Bowling and Archery do.
- **Frisbee Golf:** the Mii turns with the left stick at once, but the view turns only once the aim has stood still for 0.4 s more than 8 degrees away (the stance lock). `DglPublishHudYawLocked` turns the HUD by the difference between the
  two (`aimYaw - stanceYaw`, new `aurora_set_stereo_hud_locked_yaw`), so it moves with the aim and is straight ahead again when the view turns. In a flight it stays as it was at the throw. The remote's pointer uses the same turned screen
  (`aurora_get_stereo_hud_follow_rotation`).
- **Desktop check with temporary code (scripted stick, simulated headset; removed again):** in Frisbee Golf the HUD moves with the aim, and is straight ahead after the view turned by 128 degrees; with the head turned 20 degrees the HUD stays
  in place in both sports.
- **To start a sport directly in a test:** `*(r13-12936)` `+20` = scene id - 4, and `*(r13-13384)` `+8` and `+12` = 1 (one player), before the scene request `0x8022F074`. Checked for scenes 6, 7 and 15.
- **Build and 10-second smoke test:** `base_1798174520` (menus only, 60 fps).
- **Not checked:** a headset; the HUD during a throw; the Quest build.

### 2026-12-24 · Archery: the bow disappeared close to the face

- **User:** "In archery, there is a plane that is close to the face that if you bring the bow too close to, the bow starts to become invisible."
- **Cause:** the eyes keep the depth terms of the game's projection. In scene 6 the game's near plane is 3 u while playing (10 u, then 3 u; far 103000), about 30 cm. `ClampVrNearPlane` only covered scenes 4 and 11.
- **Fix:** scene 6 now draws from 0.2 u (~2 cm). The planes per scene are in `VrNearClampForScene` (`gx_transform.cpp`); scenes 4 (1 u) and 11 (0.5 u) are unchanged. The perspective fog follows it (`GxVrNearClampUnits`).
- **Desktop check with temporary code (simulated headset and hands; removed again):** same scene with and without the fix. Without it, the bow is gone and only the arrow's tip is left when the bow is held 0.40 to 0.05 m away. With it, the bow stays
  whole, and the far scenery looks the same.
- **Build and 10-second smoke test:** `base_1798175152`, `base_1798175163` (menus only, 60 fps).
- **Headset:** the user confirmed that the bow stays visible right up to the face.
- **Not checked:** the Quest build. The other sports still use the game's own near plane.

### 2026-12-25 · Wakeboarding: first person, tow handle, steering and flicks

- **User:** "Let's get wakeboarding working in VR." Code in `wsr_vr_wakeboarding.cpp`. Not tried in a headset.
- **Player element** (vtable `0x806E5E98` at `+0x10`, update `0x80589984` in slot `+0x30`): `+0x18` state (0 introduction, 1 waiting in the water, 2 brief, 3 riding, 5 finished but still on the board), `+0x28` 0 = driven by the player, `+0x3C` vessel.
- **Vessel:** `+0x358` 1 = wakeboard (Power Cruising shares the class), `+0x58` 3x4 matrix, `+0x368` bits `0x18` taken as fallen (from the code; no fall was seen), `+0x8B0` rope and boat. Rope and boat: `+8` the boat's end, `+0x14` boat
  matrix (bow along +Z), `+0x22C` 40 points. The rope is about 181 u long; the speed is about 2.5 u a frame.
- **Input `0x80596C30`** (r3 controller, r4 result): controller `+0x0C` 1 = wakeboard, `+0x5E` what the state lets through (`0x37` riding; bit 0 steering, bit 2 flicks), `+0x64` tilt, computed by `0x805968C4` from the MotionPlus directions
  (neutral: tip along -Z, buttons up). Result `+4` steering (positive = right), `+0x28` = 1 flick. The virtual remote is therefore the handle's tilt as pitch.
- **Models:** `WS2_avaA5` (rider), `WS2_wkb_wakeboard` (bones `handle_model`, `loc_handle_L`, `loc_handle_R`, `wakeboard_model`), `WS2_wkb_motorboat`, `WS2_wkb_ava_boat`. The grips are 2.40 u apart; the rope ends at (0, 0, 3.5) in the handle bone.
- **Rope `0x805B0A40`:** a line strip in world space with the view at `0x807CF5F8`.
- **Order in a frame:** the game poses and draws, then updates the riders, then the frame is presented. The eye was taken from the updated rider, one step (2.5 u) ahead of the picture, so the handle and board looked too close. The eye is now recorded
  at the draw step `0x80361A48` (`drawnEye`). Frame interpolation moves draws by their matrices and left the world-space rope away from the handle; the rope is now drawn relative to its end, with that position in the matrix.
- **Practice pages:** the page sets bit 4 of `+0x618` in the scene object `*(*(r13-0x32A8)+0x140)`; the update `0x80361CEC` then sets bit 2 (paused) and `0x2000` in `+0x66` of the object manager `*(r13-0x326C)`, which stops the 3D world. We clear
  `0x2000` and let the draw step pick all elements (`0x803625A8`: `+0xC` count, `+0xE` picked, `+0x10` elements, `+0x14` indices; vtables `0x806E6058` water, `0x806E5E98` rider, `0x806E5FE0` wake).
- **Crash on the way:** posing riders in a pause also added their models to the water's reflections (`0x8028A2AC`), which only the paused update empties; the list grew over the water's buffers ("0xCC000000 MMIO write blocked"). It is skipped then.
- **Direct start for tests:** as for scenes 6, 7 and 15 in the entry of 2026-12-24, with scene id 12.
- **Desktop check with temporary code (scripted hands, simulated headset; removed again), 60 fps:** a whole game (about two minutes, ending with 169 points) from the water to "Finish" and the "Play Again" menu, no crash; steering follows the hands to both
  sides, flicks reach the game, the rope meets the handle, practice pages keep the world. The eye used to sink to the water after "Finish" (state 5), with the board in the face; fixed and the ride repeated.
- **"unmapped guest touch" warnings** (`lr=0x802A86BC`, the island and sun code): 12 in the ride, 12 in the same ride without the VR session, and present in logs from before this work.
- **Build and 10-second smoke test:** `base_1798184033` (menus only, 60 fps, without OpenXR because no headset was connected).
- **Open:** spray fills the view for a moment after some landings. The boat's hull was missing in pictures of practice pages. Several small views, one of 120x80, are kept out of the eyes; that one is not identified.
- **Not checked:** a headset; a fall and the return from it; more than one player; whether the flick speed (1.1 m/s) feels right; the Quest build.

### 2026-12-25 · Wakeboarding: jumps that count, Free Cruising

- **User, after a headset ride** (`base_1798184653_pid48480`): "You cannot free cruise, and it seemed like it did not count many jumps."
- **Jumps:** the jump object is vessel `+0x8AC`. Flags at `+4`: 1 airborne, 4 jump started, 8 landed, `0x80` good landing, `0x400` take-off, `0x1000` flick active on the take-off frame (`0x805B28D8`, needed for a trick). A landing is good when the
  level at `+0x20A4` reaches 1.0 (`0x805B2BDC`). `0x805A1E74` gives the full level only with side lean up to 0.6, nose down up to 0.2 and nose up up to 0.6. The handle's tilt leaned the board past that.
- **Change:** steering is eased to 40% in the air unless the handle is held on edge (above 0.85), and a flick lasts 15 frames instead of 3. Each landing is logged: `[wsr-vr] wkb landing good= level= height= trick= flick=`.
- **Measured with scripted hands:** good landings 7 of 27 and 9 of 27 before, 21 of 25 and 26 of 33 after. Two landings with a logged level of 0.94 to 1.00 still did not count; not explained.
- **Free Cruising:** the left grip was mapped to − and is held with the handle, so X was never a new press. Scene 12 now leaves the grip out of the − mask. X is still −.
- **Flow:** sports object `*0x806F5518`, flow at `+0x144`, options in `*0x806F5538` at `+0xC0 + 4 * key`. Option 2 = 1 is Free Cruising (`0x8033A998` sets it, `0x8033A80C` ends it), option 5 the tutorial; flow flags `0x40` and `0x200` follow them.
  `0x8033B9F0` reads the prompt's result from `0x80279EF0` (1 = A, 2 = −). The prompt appears only once the first-play tutorial is over.
- **Checked with the left grip held and X pressed at the prompt (scripted):** Free Cruising started both times (option 2 = 1, flags `0x0048`), and X during it led back to the contest prompt. An earlier test that sent the − bit directly did not work; not explained.
- **Build and 10-second smoke test:** `base_1798186629` (menus only).
- **Headset check by the user** (`base_1798186963_pid58432`): "Seems all good." The log has 18 good landings of 25, and 14 of the 25 had a trick, at 60 fps, and two rides: one from the practice start, one from the contest start.

### 2026-12-25 · Vehicle sports: Power Cruising, Canoeing, planes, Cycling in first person

- **User:** "Let's get Power Cruising, cycling, canoeing, and the remaining air sports working in VR." Code in `wsr_vr_vehicles.cpp`. **Not tried in a headset.**
- **Scenes:** 5 `JskScene` (vtable `0x806E5A00`, shared with 12), 10 `CanScene` (`0x806DC2A0`), 13 `PlnScene` (`0x806D71D8`), 16 `BicScene` (`0x806D05A8`).
- **Jet ski:** the player element and vessel of Wakeboarding (`+0x358` not 1); vessel vtable `0x806E5CDC`, matrix `+0x58`, ahead +Z. Rider's hip (-0.1, 1.08, -7.83). Controller `+0x0C` 0 = jet ski, `+0x5C` bit 0 throttle (hold `0xC00`), `+0x5E` what
  the state lets through. Result `+4` steering (positive = right), `+8` lean. Boost (`0x80596DFC`): throttle and sample `+0x58` below `0x806F3884` (-0.01), more than 0.8 times `+0x5C`; samples come from `0x8036A980`, stride `0xB8`.
- **Canoe:** `*0x806F5F38` (vtable `0x806DC590`) `+0x10` `+0x2F4` canoe (`0x806DC42C`) `+0x30` body (`0x806CDFE0`): axes in rows at `+8`, position `+0x2C`. The paddle's angle from upright (`0x80497EA0`) must be 75° or less, with the tip of the
  remote down. Models: `WS2_can_paddle` (one bone; grip at z 6.96, blade to z -6.6) and `WS2_ava_hand4` with the same matrix; each is there twice, the second mirrored below the water.
- **Plane:** element from `0x8042D328`, body `+0x48` (vtable `0x806D76E8`), matrix `+0x58`. The drawn `WS2_pln_plane` rides 4 to 12 u above the body, so the seat follows the model's matrix. Input step `0x80433AE0`: roll `+0xC8`, pitch `+0xCC`.
- **Bike:** `*0x806F5A60` (vtable `0x806D1800`) `+0x20` player (`0x806D25C8`) `+0xF8` body (`0x806D26E8`): position `+0x50`, axes `+0x74` left, `+0x80` up, `+0x8C` ahead. Pedalling `0x803B190C`: acceleration minus its slow average, for both halves;
  a swing needs about 1.5 g. The Nunchuk's half was all zero until the virtual remote reported a Nunchuk in this scene.
- **MotionPlus axes:** the plane ignored roll. The game's solver (`ProcessMotionPlus`, `0x800CFCB0`) was fed the same motion and its directions compared with ours: it uses X right, Y up, Z back, while `WiiDir` exchanges Y and Z, so roll arrived as yaw.
  Scenes 5, 10, 13 and 16 now get the game's order (`OwnMplsAxes`). Every other sport keeps the old one, because it was tuned in a headset that way.
- **Desktop check with temporary code (scripted hands, simulated headset; removed again), no crash in runs of 45 to 64 s:** the jet ski drives and steers both ways; the canoe moves and turns away from the side of the stroke, with the paddle in the hands;
  the bike pedals from the practice into the race, leans and turns the right way; the plane takes off, climbs, and banks and turns to both sides. Wakeboarding rides as before; Swordplay, Golf and Table Tennis start and run for 32 s.
- **Build and 10-second smoke test:** `base_1798191651` (menus only, 60 fps, without OpenXR because no headset was connected).
- **Open:** the canoe also moves forward when the stroke goes from back to front (the original was not compared). Two quick B presses in the plane brought it down level to the water; no parachute was seen. Dogfight: modes 1 to 3 passed to scene 13 all
  opened Island Flyover, so it was never reached.
- **Not checked:** a headset; the jet ski's boost; the bike's brake; the plane's speed changes; whole races; falls; more than one player; the pages that stop the world in these scenes; the Quest build.

### 2026-12-25 · Vehicle sports after the first headset ride

- **User** (`base_1798192152_pid48308`): "I never stood up fully in power cruising. In canoeing, you cannot drag the paddle on the side to inward turn. In cycling, the controls just feel janky. in island flyover, the boost should probably be bound to one
  of the buttons on the controller, and whenever it pops up like a hint, the entire background went blue. You could still see trees though."
- **Power Cruising:** the rider's hip rises from 1.1 u at rest to about 4.4 u at speed, while the eye stayed at 6.3 u. The eye now rises by the same amount (`risen`).
- **Canoe:** body `+0x50` velocity, `+0x5C` to `+0x64` turning speed in radians a frame (`+0x60` = yaw; two dumps one frame apart: -0.00932 measured, -0.0094 stored). A blade under the water that moves less than 0.11 u a frame along the canoe for 8 frames
  turns the canoe to its side, up to 0.014, and slows it. Also found in the user's log: the own rider was taken for its mirror image below the water every other frame; such a rider is now refused.
- **Cycling, main cause:** the axes at body `+0x74` that the first version used only hold the direction at the start. The user's log has yaw -1.11 for the whole ride, with 2.8 u a frame sideways to the view. `+0x50` is also a frame old. The view now takes its place from
  the drawn wheels (`tire_f`, `tire_r` of `WS2_bic_model_nomal`) and its direction from the part at `+0x18` (vtable `0x806CE7C8`, matrix `+0x4C`). Both directions agree except in a skid (0.6 rad apart in one).
- **Cycling, strokes:** state machine `0x803B1060`, phase `+0x1C`: 0 idle, 1 and 4 wait for sample `+0x78` = 2 of the right and left half, 3 and 6 for = 1 of the other half. It now gets one stroke for each 4.5 cm of one hand down against the other. The halves report only
  gravity; that the shake gestures (`0x803B0D60`, `0x803B0A94`) no longer fire, as written here first, was wrong (see the second ride). Steering `+0x18`, positive = right (forced to 0.6 and -0.6 in two rides). For the same scripted lean the game's own value had the opposite sign; not explained, and it is
  replaced.
- **Planes:** `+0x10C` thrust of the state in `0x80433AE0`; at full thrust `+0x110` charges and sets bit `0x20` of `+0x120` for one step (boost), `0x40` is the brake. With the left trigger the speed went from 3.5 to 5.8 u a frame in simulation.
- **Blue background:** same cause as Wakeboarding's practice pages (`+0x618` bits 2 and 4). The vehicle scenes now use the same code, and there every element is posed, or the vehicle is not drawn. Posing also fills the water's second list (`0x8028A2A0`): in Power Cruising
  it overflowed after about 300 frames (flat water, "unmapped guest touch"); both lists are skipped now. In Canoeing and Cycling the hints do not pause the game.
- **Checked with temporary code (scripted hands, simulated headset; removed again):** hint pages in scenes 5, 12 and 13, a drag to the right, a race start, boosts; scenes 4, 11 and 14 for 40 s. No crash and no invalid guest access in the final code.
- **Build and 10-second smoke test:** `base_1798194438` (menus only, 60 fps).
- **Not checked:** these changes in a headset; the bike's brake; a drag to the left; what the bike's shake gestures did; whole races; more than one player; the Quest build.

### 2026-12-25 · Vehicle sports after the second headset ride

- **User** (`base_1798225139_pid19268`): "The canoeing drag turning often triggers while just paddling. Cycling feels better, but it keeps wheelying. In Island Flyover, the boost is not bound to left trigger, fire blaster is. Boost is push wii remote forward."
  Then: "the cycling map view is glitchy asf".
- **Canoe drag:** the old rule (under 0.11 u a frame along the canoe for 8 frames) also fits slow strokes and the ends of strokes. The blade must now stay within 0.6 u (8 cm) of one place, seen from the player, for 36 frames, at least 0.2 u deep,
  with the canoe moving at 0.03 u a frame or more. The place may then drift by a tenth of the difference a frame. Log: `can drag held=`.
- **Cycling gestures:** `0x803B0A94` (samples `+0x40` and `+0x34`; state `+0x44`: 1 and 8 start, 2 strong, 4 end) leads to `0x803B4090`, which sets the rider's `+0x118` for 200 steps, read in `0x803C1E3C`. `0x803B0D60` (samples `+0x54`, `+0x38`, `+0x3C`; state `+0x3D`)
  gives the side shake (rider `+0x10A` to `+0x10C`, impulse on `+0x69C`). Both read how fast the fists turn. With fists that rock while pedalling the first fired on 140 steps in 55 s; with both left out, on none. The caller `0x803B190C` clears both results first.
  That the flick is the wheelie follows from the code and the user's report; no wheelie was seen in a picture.
- **Planes:** pad `+0x24` mask `0x2800` (A or Z) in `0x80433AE0` fires, `+0x120` bit 2. The left trigger is Z, so it boosted and fired together. Z no longer reaches scene 13. In simulation the trigger took the speed from 3.5 to 4.8 u a frame with no shot.
  A scripted thrust never got `+0x10C` past the threshold, so the two boosts were not compared; the trigger sets the same bit `0x20` the thrust does.
- **Stage map:** a full-screen view of the island from above with its own camera. In first person the island was drawn as a slab on the road under the grid. The scene object `*0x806F5970` has the layouts at `+0x15C`, "GridBGLyt" at their `+0x9C`, and its visible flag at `+0xD0`
  (getter `0x803E73C0`; shown by `0x80390914`, `0x8038E990`, `0x8038EF34`, `0x8038F5BC`, hidden by `0x8038FAD0`). While it is set the frame goes to the flat screen. The picture matches the game without VR.
- **Checked with temporary code (scripted hands, simulated headset; removed again):** no drag while paddling at 2.5, 4 and 5 rad/s; a drag on the right still turns the canoe right; scenes 4, 5, 11 and 14 for 40 s at about 60 fps.
- **Build and 10-second smoke test:** `base_1798226615` (menus only, 60 fps, without OpenXR because no headset was connected).
- **Not checked:** these changes in a headset; a drag to the left; whole races; more than one player; the Quest build.

### 2026-12-25 · Canoeing after the third headset ride

- **User** (`base_1798227262_pid42700`): "It feels like paddling canoeing sometimes goes in the wrong direction. Everything else felt good." So the changes after the second ride (wheelies, stage map, boost button, paddle drag) are confirmed.
- **How the game paddles:** `0x804986E4` -> `0x80497938` -> `0x80496330` takes only the tilt of the remote (and its turning speeds), and `0x80488F94` makes a paddle of it (vtable `0x806DC398`): `+0x0C` lean to the side (left positive), `+0x64` a point on the shaft,
  `+0x70` the blade's tip, `+0x94` the tip's movement in the step; all left, up, ahead in the seat's axes (matrix `*(canoe + 0x194) + 0x30 * paddler`). The stroke step `0x8048CCAC` (r3 canoe, r4 paddler; caller `0x80491A1C`) measures the depth of the tip against the water
  (`0x8049E59C`), uses at most 65% of the blade, pushes by the tip's speed (backward strokes times 0.15), and takes the side of the turn from the sign of `+0x0C`. Paddler to player: `canoe + 0x10 + 4 * paddler`; paddle: `*(*(*0x806F5F38 + 0x18 + 4 * player) + 0x30) + 8`.
- **Cause found:** the side comes from the lean alone. With the paddle on the right of the canoe but its shaft leaning 0.13 to 0.20 rad the other way, the canoe turned right instead of left, 0.35 rad in 60 frames. The user's log has no paddle angles, so that this is what they felt is likely, not proven.
- **Fix:** `WsrCanStep_8048ccac` gives the step the blade the player holds (in or out of the water, side, speed seen from the player) and puts the game's values back after it. A blade moving forward is taken 0.5 u higher, so that skimming the water does not count. Log: `can blade=`.
- **Checked with temporary code (scripted hands, simulated headset; removed again), 48 to 60 s each, old and new side by side:** a nearly upright paddle on either side turned the wrong way before and the right way now; strokes on both sides at 2.5, 4 and 5.5 rad/s, a change of side
  during the ride, and drags on both sides (the left one for the first time) all go the right way. Strokes with a low return drive about a third to a half less than before.
- **Paddling backward:** a clean stroke from back to front drove the canoe forward before (223 u in the run); now it hardly moves or turns (17 u). From the code a backward stroke should also turn the canoe to the paddle's side; that was not seen, not explained.
- **Seen, older than this change:** each Canoeing log has a few "unmapped guest touch" reads near `0xC8400000` (lr `0x802A86BC`), also the user's earlier ones. Not looked into.
- **Build and 10-second smoke test:** `base_1798228625` (menus only, 60 fps, without OpenXR because no headset was connected).
- **Not checked:** this fix in a headset; whole races; more than one player; the Quest build.

### 2026-12-25 · Canoeing after the fourth headset ride: stutter from xrEndFrame

- **User** (`base_1798228743_pid47964`): "Canoeing works a lot better, but the performance is far worse." So the paddling fix is confirmed; the stutter is **open**.
- **Compared with the ride before** (`base_1798227262`), in Canoeing: 53.3 fps instead of 58.8, a frame over 50 ms in 61% of the seconds instead of 4%. Draws (862 and 843), image render time, `drawdone` and textures are the same, so there is not more to draw.
- **Where the time goes:** `xrEndFrame`. `end-call` was over 20 ms in 56 of 88 seconds (8 of 463 before), up to 100 ms. `EndFrame` holds Dawn's whole device lock during that call, so the GX thread waits in its next Dawn call: `gx-lock-hold` has the same times, second by second.
  The other direction is unlikely: acquire and release take the same lock, and in that ride neither was ever over 1.6 ms.
- **Not only Canoeing:** two sessions from before any Canoeing work were as bad: `base_1797907560` (127 of 206 seconds at 90 Hz) and `base_1798008726` (83 of 149); a milder one is `base_1798172127`. Stalls come at 45 Hz and at 90 Hz. The runtime is VirtualDesktopXR.
- **The new paddle code:** with a simulated headset, old and new code both hold 60 fps. That headset has no `xrEndFrame`, so it cannot show this stall.
- **Not known:** what VirtualDesktopXR waits for (graphics card, video encoder, network, another program).
- **New in the log:** `[xr-diag] stages` has `end-lock` (waiting for Dawn's lock) and `end-runtime` (`xrEndFrame` itself). A slow `end-runtime` confirms the above; a slow `end-lock` refutes it.
- **Possible fix, not made:** give the OpenXR session its own Vulkan queue, with semaphores to and from Dawn's, so that `xrEndFrame` needs no Dawn lock. The game would then keep its speed during a stall; the headset would still miss images.
- **Build and 10-second smoke test:** `base_1798229197` (menus only, 60 fps, without OpenXR because no headset was connected, so the two new values are not seen in a log yet).

### 2026-12-25 · Canoeing after the fifth headset ride: speed is good again

- **User** (`base_1798229475_pid59764`): "Performance feels good now."
- **Log, Canoeing:** 59.4 fps (53.3 in the fourth ride), a frame over 50 ms in 3 of 73 seconds (42 of 69). `end-call` over 20 ms in 3 of 97 seconds (56 of 88).
- **Nothing was fixed:** the build only added `end-lock` and `end-runtime`. The stall came and went with the session, as in the older ones, and may come back.
- **The two new values:** `end-runtime` was over 20 ms twice, up to 42.2 ms, with `gx-lock-hold` up to 42.5 ms; `end-lock` was never over 9.6 ms. This fits `xrEndFrame` holding up the drawing, but a good ride has too few stalls to prove it.
- **If it comes back:** look at `end-runtime` first; the separate Vulkan queue from the entry above is the fix to try.

### 2026-12-25 · Quest build works again, without the PC build (Quest plan, phase 0)

- **Request:** phase 0 of `docs/technical/quest-plan.md`. First Quest build since 2026-12-23, with Archery, Wakeboarding, the vehicles and the Mario Kart Wii cleanup in it. No code had to be fixed for Android.
- **Stands alone:** the Android CMake file no longer takes library sources from `build/win-vulkan/_deps`; it downloads them once to `build/quest-deps/cmake`. `quest_build.ps1` runs `generate-data-init` itself, stops when a font file is missing, and skips the save copy when the PC has none.
  `win-vulkan` does not occur in the generated `build.ninja` or `CMakeCache.txt`.
- **Job limit:** the Quest build had none for translated files. It is 8 now (`-Jobs`, `vsJobs` in Gradle), and the desktop builder passes its own.
- **Bug found:** the `RT` hand hints of Frisbee Dog (`vr_callouts`) were never in the APK, so they could not show on Quest. They are packed now, and `QuestActivity` copies them to the user data folder. Not seen in the headset yet.
- **Measured:** from an empty folder, downloads included, 8 minutes; APK 300,207,547 bytes. A repeat build after a small change: 3 seconds.
- **PC:** build and 10-second smoke test pass (60 fps in the menus). `cargo test -p viisports-core`: 13 passed.
- **Installed on the Quest 3, not started:** Horizon OS holds the launch until the headset is worn with controllers (`app_launch_blocked_controller_required`).
- **Not checked:** the app running; frame rate and memory in Golf, Swordplay, Bowling and Archery.

### 2026-12-25 · Quest baseline, run base_1798234573 (Quest 3, 72 Hz, foveation medium)

- **User:** "Basketball ran quite poorly but that's probably be due to debug build." It is not: runtime and aurora are `-O3 -DNDEBUG`, translated code `-O2 -DNDEBUG`, Dawn is Release. "Debug" is only the signing.
- **Guest pace,** average over all seconds in the scene, loading included, and what most seconds were at:

  | Scene | Average | Typical |
  | --- | --- | --- |
  | 11 Table Tennis | 57.2 fps | 56 to 60 |
  | 4 Swordplay | 54.4 fps | 55 to 60 |
  | 9 Bowling | 46.0 fps | 46 to 52 |
  | 2 menus | 45.8 fps | 41 to 60 |
  | 6 Archery | 39.6 fps | 41 to 48 |
  | 8 Basketball | 25.1 fps | 35 to 42 |

- **Basketball, steady rate:** the GX thread's encoding is the limit. In the last 300 frames `finish+submit` took 17.4 ms a frame (7 to 10 in the other sports) and `native` 6.0 (about 1): together nearly the whole 25 ms frame. That average still holds one 0.8 s stall. Cause: see the diagnosis below.
- **Basketball, freezes:** `GXDrawDone` waited 10.4 s, 4.4 s and 0.8 s. The time is in the `native` encode step (36.7 ms a frame over 300 frames, about 11 s). It coincides with first-time pipeline builds; see the diagnosis below.
- **Memory:** no kill by the system. Free memory was 610 MB at the end of the session (3.3 GB after leaving). Live textures stayed at 113 MiB or less.
- **Script:** `quest_build.ps1` failed when the headset was listed over USB and Wi-Fi at once; it takes the USB one now.
- **Not checked:** Golf (not opened in this run), Frisbee Dog's hand hints.

### 2026-12-25 · Why Basketball is slow on Quest (diagnosis, nothing changed yet)

Measured from the baseline log, the headset's `pipeline_cache.db`, and temporary counters on the PC with a simulated headset. The counters are not in the source.

- **Freezes:** 435 pipelines have `first_frame_used` 9387 (the 10.4 s freeze) and 204 have 9502 (the 4.4 s one). No other Basketball frame has more than 12.
  - Path that can wait: `GXFrameBuffer.cpp:581` calls a colour copy persistent when it was not also made in the previous frame. After a new view that fits nearly every copy. `resolve_pass` then sets `requireReadyPipelines`, and `wait_pipeline_impl` (`pipeline_cache.cpp`) waits without a time limit, so "skip draws while shaders compile" does not apply.
  - The recipes are saved on the headset now, so a second visit should not freeze this way. Not checked there.
  - The 0.8 s stall falls together with the pipeline cache being stored (2251 ms, 283 ms holding the device). Not proven.
- **The shipped pipeline list is unused on every platform:** `initial_pipeline_cache.db` holds config versions 19 (GX, 1193 rows) and 3 (6 rows); the code uses 21 and 5. None of the headset's 5,022 pipelines are in it. Only 669 of them are in the PC's own cache, so a list for Quest has to come from a Quest.
- **Steady rate:** Basketball gives the renderer more work per frame than the other sports (PC, start of a match):

  | Scene | World draws | Passes | PC submit |
  | --- | --- | --- | --- |
  | 8 Basketball | 1,190 | 41 | 1.7 ms |
  | 11 Table Tennis | 413 | 24 | 1.1 ms |
  | 4 Swordplay | 500 | 20 | 1.4 ms |
  | 9 Bowling | 665 | 12 | 1.0 ms |

  - **The hoop net is 512 of those draws.** `0x80517EF8` calls `0x80517BC4` and `0x801A6C14`, which starts one `GXBegin(0xA8 = GX_LINES)` per cord piece (176 + 176 + 160). With `0x80517EF8` skipped the net disappears and world draws go from 1,186 to 676.
  - **It is not shown that the net is the main cost.** Without it the PC's submit only went from about 1.69 to 1.65 ms and `eyes` from 0.77 to 0.69. Passes stay at 41, and 27 of those are small shadow and blur passes (24 at 94x64, 3 at 188x128). How the 17.4 ms on Quest splits between draws and passes needs a headset run.
  - The game's own culling only takes 1,187 draws to 1,012.
- **Not checked:** anything on the headset; it has to be worn to start the app.

### 2026-12-25 · Swordplay draws reset the player; the desktop window only copies the headset image

- **User:** "After a round of swordplay, it does not reset you if it ends in a draw. Even the movement does not relock. Also, the desktop preview is likely redrawing from the headset, not simply using the headset view".
- **Draw, cause:** `ResetSwordplayRoundState` ran only when a ring-out latch released. A round that ends on time has no ring-out. In run base_1798252095 the stick was unlocked once and stayed so to the end of the scene, with no `new round` line.
- **Draw, fix:** `WsrSwfFightersPaired_805fc268` wraps `0x805FC268` (r3 = fighter manager, r4 and r5 = the two fighters) and calls `WsrVRSwordplayRoundStart`. The ring-out resets stay as they were.
  - Verified callers: the duel's round-start phase `0x80632490` (at `0x80632588`, in a one-shot section, phase table word `0x806EE464`), the duel's intro phase `0x80632770` (`0x806327F8`), `0x8064C970` (`0x8064CB54`). `0x806349A4` and `0x80636FF0` also call it and were not examined.
  - It does nothing once the rig is known to be in Speed Slice or Showdown. Showdown's own change of focus calls the base translation, not the wrapper.
  - Round result, for later: `0x806085A0` returns 0 = P1, 1 = P2, 2 = draw; `0x80630650` is the result phase.
- **Desktop window:** in that run it already was a copy of the headset's left eye, because VR interpolation was on. With interpolation off, `MirrorEyePredictor` drew the eye again, with a guessed head pose, for game frames the headset took no image for. That is removed: the window always copies the headset's image and holds it until the next one. With interpolation off it therefore updates only as often as the headset takes images (45 a second when Virtual Desktop halves 90 Hz), which is what the redraw was added against.
- **Logs:** `swordplay new round (round start)`. `Desktop mirror: N frames ...` is gone.
- Built, smoke test alive after 10 s (run base_1798253466). It never opens Swordplay, and no headset image was shown in it, so neither change is checked in play yet.

### 2026-12-25 · Second Quest session (run base_1798260914): Golf wrist map flicker, frame rates

- **User:** "The golf wristwatch map frame and wind direction and speed flickers a lot on standalone." and "Its overall performance is quite nauseating."
- **Flicker, cause:** Quest only. `GolfMapDrawThrottled` draws the map's tagged panes (frame, background, wind) every 4th frame. On the other three, `render_watch` found the game's untagged map passes through the fallback meant for Frisbee Golf and redrew the section from those alone, without frame and wind.
- **Flicker, fix:** the fallback waits until the tagged panes have been gone for 8 calls (`kMapPaneHoldFrames`); until then the last image stays. The PC draws the panes every frame, so nothing changes there.
- **Guest pace** (the game wants 60) and new headset images per second (the display wants 72):

  | Scene | Median guest pace | New images |
  | --- | --- | --- |
  | 7 Frisbee Dog | 60.0 fps | 57.7 |
  | 12 Wakeboarding | 56.7 fps | 49.4 |
  | 11 Table Tennis | 54.5 fps | 49.3 |
  | 14 Golf | 46.1 fps | 46.2 |
  | 2 menus | 44.1 fps | 44.6 |
  | 8 Basketball | 40.5 fps | 33.4 |
  | 6 Archery | 40.0 fps | 39.2 |

- **Freezes:** Basketball had one of 3.0 s, not the 10.4 s and 4.4 s of the first visit. Wakeboarding had five of 1.3 to 3.0 s; the longest is at the frame where 126 pipelines were first used. Golf's 22.9 s gap is a session restart, not a freeze.
- **Pipeline list on the headset:** 5,022 to 6,060 entries.
- **Built:** PC with the 10-second smoke test, and the Quest APK. The fix has not been seen in the headset.

### 2026-12-26 · Speed fixes for Quest: freezes at scene starts and camera cuts, the hoop net's draws

- **Freeze, cause:** `GXCopyTex` marked every colour copy the game had not made in the previous frame as a one-time bake. Its whole pass then waited, without a limit, for every shader it used. After a scene start or camera cut that pass is the whole world (892x456, copied to 446x228 for blur and glow).
- **Freeze, reproduced on the PC** with an empty pipeline cache: Basketball stopped once for 632 ms (56 pipelines), Table Tennis 597 ms, Wakeboarding 511 ms, Golf 292 ms.
- **Freeze, fix:** copies known to be redrawn all the time share 30 ms of waiting per frame (`kRedrawnCopyPipelineWaitMs`), and none for a second after that ran out. Draws whose shader is not ready are then skipped until it is, as in any other frame. A copy counts as redrawn (`CopyTextureRef::redrawn`) if it
  - covers at least 576x432 of the EFB,
  - is drawn from such a copy made in the same frame (the blur steps), or
  - was made 30 frames in a row before.
  - Limiting only the whole-screen copy was not enough: the blur steps then waited 45 to 130 ms each behind the same queue.
  - Everything else (Mii faces and other small bakes) still waits as long as it takes. The longest of those was 62 to 149 ms, for an 84x76 copy at a scene start.
  - Eye images never wait; they are drawn anew every frame.
  - Log: `Waited N ms for N pipelines (N not ready in time) before a WxH copy`.
- **Net, fix:** `handle_draw` now joins `GX_LINES` draws by adding instances (`DrawData::linePairs`), and loading a matrix that is already loaded no longer marks the state dirty. That second part applies to every scene.
  - World draws in Basketball: 1,190 to 810. The net's 512 draws become about 138. The rest stay apart because the game gives cords different material colours.
  - Other scenes hardly change: Table Tennis 413 to 411.
  - No measurable gain on the PC (`eyes` 0.75 ms, submit 1.8 ms, both within the usual spread). The gain on Quest is not known.
- **Unchanged:** the pipeline cache format, so shader lists already collected stay valid.
- **Checked:** Basketball, Table Tennis, Golf and Wakeboarding on the PC with a simulated headset, by screenshot; PC build with the 10-second smoke test (run base_1798264755); Quest APK builds. Nothing has been seen in the headset.

### 2026-12-26 · Mii faces with parts missing: a gap in the freeze fix

- **User:** "Sometimes Miis do not have faces. Not a massive deal though."
- **Evidence (Quest run base_1798270652):** a 64x64 copy (94x64 on the headset) in scene 16 gave up on 2 shaders in the same frame as a `mii face mask` line. 64x64 is one of the four face mask sizes. Such a picture is made once, so a skipped draw never comes back.
- **Cause:** the `redrawn` mark that limits the wait to 30 ms could land on a one-time picture in two ways:
  - "The last pass sampled a screen copy" was only cleared by the next `GXCopyTex`, so it carried over the end of the frame to the next frame's first copy.
  - The mark never wore off, so memory used again later for a face kept it.
- **Fix (`GXFrameBuffer.cpp`):** `GXCopyDisp` clears the first. The mark is now worked out anew for each copy, and `copy_repeated_frames` counts repeats by address and size. The cache entry cannot count them: ground shadow copies lose theirs every frame.
- **Checked:** five scenes on the PC with an empty shader cache (Table Tennis, Basketball, menus, Golf, a duel): the face masks and icons logged at scene start wait for their shaders; the longest wait was 187 ms, so the freezes did not come back there. Other causes of a missing face are not ruled out, and nothing has been seen in the headset.
- **Same run, median game fps against run base_1798260914:** Golf 46.1 to 52.2, Basketball 40.5 to 47.0, Table Tennis 54.5 to 58.3, Wakeboarding 56.7 to 57.6, Archery 40.0 to 41.3, menus 44.1 to 42.8.
- **Still open:** two long waits remain, 2.5 s before a 446x228 copy and 1.6 s before a 317x216 copy, both classed as one-time pictures.

### 2026-12-26 · Swordplay: walking stays locked until "Fight"

- **User:** "In swordplay, the movement lock is kind of janky. Let's make it so that you cannot move until the "Fight" message comes on stream." Later: "showdown has the same early unlock issue."
- **Before:** a fresh A press unlocked the stick from about 0.5 s into the round, also during the ready sequence.
- **Now:** `0x8060D4BC` shows layout `65000_swf_start` (message object `+0xA8`, built at `0x80612420`) and opens walking. Callers: duel `0x806323D8`, Showdown `0x80636E18`, Speed Slice `0x806302E8`.
- **Phases:** `0x806048B0(state, phase)`, stored at `+0x174`. 4 and 5 round start, 6 duel fight, 21 Showdown opening, 22 its start, 23 its fight, 2 practice. Practice never shows "Fight", so entering phase 2 opens walking.
- The fight state is kept outside the rig, so a recentre or a new rig in the middle of a round does not lock walking again.
- Room-scale steps still move the fighter before "Fight". In Speed Slice (no walking) the A press still only marks the round as under way.
- **Logs:** `swordplay phase N`, `swordplay fight on -> thumbstick unlocked`.
- **Checked on the PC, simulated headset:** duel (phases 1, 2, 4, 5, 6) and Showdown (21, 22, 23) both unlock at the message. The Showdown run had its opening confirmed by test code. PC build with the 10-second smoke test (run base_1798274290) and Quest APK build. Played on the Quest (run base_1798275401): one duel and one Showdown stage unlocked at the message; the user: "other than that it's good" (the menu hands). A draw did not come up in that log.

### 2026-12-26 · Patches on the menu hands

- **User, with a screenshot:** "hands look weird on main menu but other than that it's good."
- **Cause:** the menu's near plane is 1.0 m from the eye (`near 10`, 10 units per metre) and a hand is held at about 0.4 m. `upload_eye_vertices` (`cockpit.hpp`) gave everything nearer than the near plane the same nearest depth, so the ball's far side was drawn over its near side: everywhere on the PC (a ball that is too dark), in patches on the Quest, where rounding decides. Swordplay (0.05 m) and Golf (0.013 m) have a near plane closer than any hand.
- **Fix:** geometry nearer than the near plane goes into the nearest 0.1% of the depth range (`kNearDepthShare`), in order of distance. This covers everything the overlay draws, also one hand in front of the other.
- **Checked:** screenshots with a simulated headset and hands, menu before and after, Swordplay and Golf after. PC build with the 10-second smoke test (run base_1798275978), Quest APK builds. The fix has not been seen in the headset.

### 2026-12-26 · Builder: Saves page, and a Mii of your own before playing

- **User:** "Add a save manager tab in the launcher with options to back up saves and transfer to and from quest. Also, force the user to create a Mii before launching ViiSports." Then: "back up both game saves and Miis".
- **What a save is:** `Sports2.dat` and `banner.bin` in `title/00010004/525a5450/data`, and `shared2/menu/FaceLib/RFL_DB.dat`. The create ID of Player 1 occurs 35 times in the user's `Sports2.dat`, so the Mii database always goes along.
- **`Sports2.dat` header, worked out from that one file (390,688 bytes):** `WSP2`, version `00010001`, big-endian end offset at 8 (`0x5F60C`), CRC-32 at 12 over bytes 16 to the end offset. A save that does not match is not backed up by hand, copied or restored.
- **Quest:** the app's files were `rw-rw----` and owned by the app, so `adb` got "Permission denied", also through `run-as`. The runtime now makes NAND files readable and writable for everyone when it starts and when it closes a written file (`ShareWithAdb`, `nand_path.h`, Android only). Android keeps other apps out of `Android/data`.
- **Starter Miis:** `SeedFaceLibDatabase` fills a missing database with six Miis, so "is there a Mii" would always be true after the first start. The builder knows them by the CRC-16 of their 74 bytes (`STARTER_MIIS` in `mii_db.rs`; change both together). The user's database had exactly these six.
- **Checked:** `cargo test -p viisports-core`; the app on a copy of the user's data; copying both ways with the headset in a test folder; the PC game started 20 s in smoke test mode with a database of one plain Mii (run base_1798277274, up to scene 2); Quest APK builds.
- **Checked with the new Quest app (run base_1798277674):** starting it once made its old save files readable. The builder then backed up the real save and copied it to a test folder on the PC, byte for byte the same. The checksum rule holds for that second `Sports2.dat` too.
- **Not checked:** the file rights of a save the new app writes itself (it had not saved yet); replacing the save on the headset; playing on with a copied save; how the plain Mii looks in the game.

## Quest builds in the released builder (2026-12-26)

User: "Add quest building to desktop builder". The release now makes the Quest app without Android Studio, Gradle, Java, CMake or a
Dawn build. In a clone nothing changes, except that installing, copying and launching no longer go through `quest_build.ps1`.

- **Kit:** `tools/quest_kit.py` takes the Gradle build apart (`tools/quest-kit`, 126 MB). `ninja -n` cannot tell whether a build is current: it
  always stops at "Re-running CMake". The script therefore runs the build itself.
- **Ninja versions:** a newer Ninja deletes the `.ninja_log` of an older one, and then everything compiles again. In Gradle's folder use only
  the SDK's Ninja.
- **Compiler:** LLVM-MinGW clang 22.1.8 and its `ld.lld` with NDK r29 headers and libraries. 94 steps, 3:12 with 8 jobs. Compared with
  Gradle's `libmain.so`: the same needed libraries, SONAME, segments and imports; 150.3 MB against 148.0; three inline helper functions
  are not exported separately.
- **`ld.lld` on Windows:** Ninja must be given `ld.lld.exe`; Windows takes `.lld` for the ending.
- **NDK:** 10 MB in seven ranges out of the 834 MB archive. All 3,486 files are the same as in an installed NDK r29; their hash is in `ndk.rs`.
- **Signing:** APK Signature Scheme v2 in Rust (`apk.rs`), accepted by `apksigner`; a new key is read by `keytool`. Gradle's key is not
  always in the user folder: with `ANDROID_SDK_HOME` set it is in `.android` there. A key from the wrong place would have made
  updates fail, so `key_file` looks in Android's places in Android's order.
- **Stale translation in this checkout (open):** `build/generated/functions` is from 2026-12-12, older than `recomp.yml` (2026-12-15). A fresh
  translation differs in 148 functions. In the old one eight functions call `func_80457224_statefree` directly, so the hook
  `WsrPngCameraMode_80457224` (Table Tennis, Return Challenge opening) is bypassed there. Games from the released builder are not affected.
- **Not tried:** installing or playing this app; install, copy and launch from the builder on a headset.

## GitHub Actions for the builder (2026-12-26)

User: "Make github actions ymls for the builder". `builder.yml` tests it, `release.yml` makes the Windows zip and, for a tag, a draft release.

- **Quest kit without the game:** a runner has no disc, so `tools/quest_kit.py` no longer runs `quest_build.ps1`. It writes an empty game to
  `build/quest-kit/generated` and builds with `-PvsWithoutGame=1`, which has its own folders, so `app-debug.apk` stays the real one. The game's
  symbols stay unresolved in that `libmain.so`, which is thrown away. Compared with the kit made from the real game: every object, flag and
  the link order are the same; only the build ID of `libpng16.so` differs (another folder).
- **Runner:** `windows-2022`, for Visual Studio 2022 (the generator in `build_dawn_vulkan.ps1`), NDK 29.0.14206865 and CMake 4.1.2.
  `windows-latest` has a newer Visual Studio. .NET is held at 9 with a `global.json` that only the runner has.
- **Dawn** is built once and cached with its licence files. A tag can only read the cache of the default branch.

## Nintendo's starter Miis and missing credits (2026-12-26)

User: "Did our previous commits have copyrighted code?", then "Fix them". Every version of every file in the history was compared with
`main.dol` (runs of 16 bytes in tables and binary files).

- **Starter Miis:** the six templates in `SeedFaceLibDatabase` were 444 bytes copied from the game (`main.dol` file offset `0x658C08`,
  RVLFaceLib's default database); parts were also in `mii.rs` and `saves.rs`. They are now six Miis of our own (`kStarterMiis`), written
  as part numbers and packed into the fields of `RFLi_Types.h`. `STARTER_MIIS` in `mii_db.rs` still knows the old six by their CRC, so
  databases made earlier count the same as before. Existing databases are not changed.
- **WiiLink payloads:** `payload.RMC?D00.bin` and the test that read them are gone. `Translator.Tests` still does not compile here
  (`Launcher/WiiCompiled.Setup.Common`); the seven other `RetroWfc` tests pass in a copy without `RegionalRetroRewindTests.cs`.
- **Credits:** `THIRD-PARTY-NOTICES.md`, from WiiCompiled VR's, is new and goes into the builder's release.
- **Other matches, kept:** the Wii Remote encryption tables and the Bluetooth service record (needed to work with the hardware), addresses,
  and ordinary instruction sequences in translator tests.
- **Checked:** `cargo test -p viisports-core`; build and smoke test (scene 2); a start with empty saves makes the six Miis exactly as
  computed separately, and reaches scene 1. **Not checked:** how the six faces look in the game or the editor.
- **Older commits still hold all of this.** The 0.1.0 release zip and `tools/quest-kit` also still have the old Miis and must be made again.

## Docs on GitHub Pages (2026-12-26)

`docs.yml` builds the docs and publishes them for every change to `docs/` on `main`. The base path comes from GitHub through `DOCS_BASE`
(`config.mjs`); without it the site is served from `/` as before. Pages must be set to "GitHub Actions" once in the repository settings.

## Dev builds of the builder on GitHub (2026-12-26)

`release.yml` (now "Builder package") also runs for pushes to `main` that change the sources. Those zips, and ones started by hand, are dev
builds: `package_builder.py --dev <commit>` puts the commit in the file name and `README.txt`. The version inside stays 0.1.0.
The workflow has not run on GitHub yet.

## American text in the desktop builder (2026-12-26)

User: "Do we have American text extractor built in?", then "Add it".

- **Builder:** `us_text.rs` is `make_us_text.py` in Rust. The step `us-text` reads `sys/boot.bin` (must start with `RZTE01`) and
  `files/US/Message/message.carc` with `dtk vfs cp --no-decompress <disc>:<file>`, so the disc is not extracted. It writes
  `build/extracted/text_us`, which the "build" step puts in the game folder as before.
- **Quest:** if only `text_us` differs from the headset's `DATA`, only that folder is sent (`missing_data` in `quest.rs`), not all 850 MB.
- **Checked:** from the `.rvz` and from an `.iso` made of it, the file is identical to the script's; two other discs and a file that is not a
  disc are refused; `cargo test -p viisports-core`; the Build page in a browser with stand-in answers.
- **Not checked:** a `.wbfs`; sending only the text to a real headset; the picker in the app's own window.
- The hints in `VR_TEXT` are in both; a test compares them.

## The builder updates itself (2026-12-26)

User: "Add an update checker if the releases is newer than launcher", then "Can you do an auto updater".

- **Check:** at the start, `releases/latest` of the GitHub API against the builder's version. The tag must be `vX.Y.Z`. No release (404), no internet
  or another answer gives no notice.
- **Install (`updates.rs`):** released Windows builders only. Needs the asset `ViiSportsBuilder-X.Y.Z-win-x64.zip` with GitHub's own `digest`
  (SHA-256); without it the notice only links to the page. The download and GitHub's answer come over TLS; the zip is not signed.
- **Swap:** everything at the top of the zip replaces the same name. What the old `kit` and `kit/tools` have and the new ones do not (`build`,
  `disc`, `bin`, `portable-tools`) moves over. All moves are renames listed first in `update/moves.json`; without `update/done` they are
  undone at once or at the next start. The replaced program is deleted by the new one.
- **Compile times:** unchanged files keep their old time, so Ninja compiles only what changed.
- **What runs again after an update** (each step's `done` in `pipeline.rs`):
  - Tools: `tools/portable-tools/installed.json` has the SHA-256 of each tool's download. Another one than the builder wants counts as missing;
    the old folder goes only once the new one is checked and unpacked. No record counts as fine; an update writes the missing records first. Another LLVM-MinGW
    also deletes `build/win-vulkan` and `build/quest`. The NDK has its version in its folder name; an old one is not deleted.
  - "Translate the game" and "Prepare the code": only if `projects/` or the sources in `src/translator` changed. The program itself is not
    compared, because its version makes it differ in every release.
  - "Set up the compiler": if CMake's arguments or Dawn changed (`build/win-vulkan/builder-setup.txt`).
  - "Add the American text": if `us_text.rs` changed. The original `message.carc` is kept in `build/builder`, so the disc is not needed.
- **Rebuild note** on the Build and Play pages: `other_version`, only in a released builder. The Quest app's version is in
  `build/builder/quest-app-version.txt`. A build without a noted version counts as older.
- **`game-version.txt`** in the game folder: the version it was built from, for the Play page.
- **Checked:** `cargo test -p viisports-core`; the real app (debug build) in a scratch folder with a stand-in for GitHub
  (`VIISPORTS_TEST_RELEASES`, debug builds only): replaced and running again after 3 s, kit data kept, `update` folder gone. The Build page
  then showed the note and ticked only "Download the build tools" (one tool had another SHA-256 on record) and "Compile the game".
- **Not checked:** a real release from GitHub (there is none yet), a full-size package, and compiling the game after an update.

## Docs polished for the public beta 0.1.0 (2026-12-26)

- Status words on `docs/sports/index.md`: Good, New, Playable, Rough. The empty screenshot boxes are gone; `<Screenshot>` now always shows an image.
- `docs/about/changelog.md`: `release.yml` puts the section of the tag's version in the draft release, and stops if there is none.
- The beta must not be marked as a pre-release on GitHub: the builder asks for `releases/latest`, which leaves those out.
- `.github/ISSUE_TEMPLATE/`: a form for problem reports. **Not checked:** the draft step of `release.yml` on GitHub; only its `awk` line was run here.

## Desktop preview at about 3 fps in sports (2026-12-26)

- **User:** "Why is the desktop preview such low framerate. like 3 fps"; "It is fine in menus but bad in sports".
- Run base_1798337332, recorded with OBS (2560x1440, NVENC P5, look-ahead, multipass qres): OBS skipped 43089 of 48404 frames for encoding
  lag (89%). Its log also says `D3D11 GPU priority setup failed (not admin?)`.
- The game kept about 60 fps and about 60 worker cycles a second, each queueing one window image. Headset images went from 83-91 to 62-70 a
  second at about the time the recording started. No `Presentation job took` or `Presenter fell behind` lines.
- **Likely cause:** the graphics card is full in sports. Not measured, and how often Windows shows the window is not logged. No code changed.
- Second try, "Recording still did not work well" (run base_1798339445): 30965 of 40087 frames skipped (77%). OBS logged
  `Running as administrator: false` and the same encoder settings (Simple output mode), and the game ran at 90 Hz, `render_scale` 1.0 and
  antialiasing on, so none of the advice was in effect. Headset images again about 67 a second.
- `docs/guide/recording.md` has the advice. **Not checked:** whether OBS as administrator or its other settings fix it here.

## Quest: `remote fchown failed` when the builder copies the American text (2026-12-26)

- **User's log:** the app installed, then `adb push` of the text's tar to `DATA/text_us.tar` in the app's folder failed with
  `remote fchown failed: Operation not permitted`, after all bytes had arrived. `DATA` there belongs to `shell`, mode 777; the folder above
  it, where earlier pushes worked, belongs to the app. Why adb's chown is refused in one and not the other was not found out.
- **Fix:** `Headset::deliver` (`src/builder/core/src/quest.rs`) pushes every file to `/data/local/tmp/viisports-transfer`, puts it in its place
  with a shell command (`tar -xf` or `cat >`) and deletes it there. Used for the disc, the text, the save and Miis, and the settings.
- `Config.toml` on that headset belongs to root, mode 644, so overwriting it would have failed next: it is now replaced with `mv -f`.
- Builder tests pass. **Not checked:** the new copy on a headset.

## Recording mode (2026-12-26)

- **User:** "Is there anything we can do to make it easier to record using obs?"; "Build it"; "The 16:9 view should be a vr view".
- `[vr] recording_mode`, `recording_height`, `recording_steady`: on the VR tab, and (without the height) on the builder's Play page.
  The Quest app has no window, so it is always off there.
- **Picture:** `stereo_recording.cpp` draws a 1920x1080 image from one finished eye: a 16:9 camera at the eye, looking straight ahead
  rather than along the middle of the lopsided eye image. It is taken after the scene overlays (shot window, wrist panel, callout) and before
  the settings panel and badge, so `stereo_overlay` now has `composite_scene` and `composite_immersive`. The fade is drawn on both.
- It shows an eye whatever `mirror_view` says (right only for `right`). Menus, and a run without a headset such as the smoke test, are flat.
- **Steady:** follows a smoothed head rotation (0.35 s) with 85% of the picture's width, never leaving the eye's image.
- **Lighter:** `VrActiveRenderScale` (x0.8) and `VrActiveFrameInterpolationFps` (at most 72, 0 stays 0) apply at once and leave the settings alone.
- **Checked:** unit tests (`stereo_recording_test.cpp`), builder tests, build and smoke test. The real frame worker, run on Vulkan with a made-up
  90 Hz headset and a test scene (a changed copy of `stereo_frame_worker_smoke.cpp`, not kept): the picture matched the expected crop of the
  eye with and without steadying, and the captured window matched the picture with `mirror_view` on both eyes. That test needs its own alpha
  compare, swap table and depth range set, or the eyes are black.
- **User's recording** (run base_1798342584, 8 minutes, Golf, Frisbee Dog, Table Tennis, Swordplay): the window was captured at 1920x1080 and
  shows the VR view. OBS, now as administrator, wrote 28542 of 28604 frames and logged no skipped or lagged ones (77% skipped before). About 72
  headset images a second, the game mostly at 60. Which of the two changes did it was not separated. The file was HEVC at only 2500 kbit/s
  ("Same as stream"), and Premiere Pro refused the MKV; both are now in `docs/guide/recording.md`.
- **Not checked:** how the steadying looks with real head movement (it was off).

## Quest: dead controllers and a title scene before the shaders are done (2026-12-26)

- **User:** "Quest build controls do not seem to work. Also, it seems to launch before shader compilation finishes."
- Runs base_1798346918 (34 s) and base_1798346974 (14 s), the first two after a new app was installed: no `Pipeline prewarm finished` and no
  `OpenXR 6DoF Touch Controllers active`. In base_1798275401 those are neighbouring lines, 7.6 s after the start, from a full Dawn cache.
- **Cause, of both:** input is blocked while `StartupScreenVisible()`, which waits for the shaders, but that screen is an ImGui window on the
  flat picture. The title scene (2) is immersive, so the headset showed it with dead controllers and no message. A warm start hides this.
- **Fix:** `MkwVRPolicySetStartupCover`: no immersive picture while the start-up screen is up, so the headset shows "Compiling shaders, please
  hold on: N remaining" on the virtual screen. The wait ended after 3 minutes whatever was left; now only when the count has not dropped for one.
- The game still runs behind the screen, as before. It applies to the PC too, where a cold cache had the same fault.
- **Headset check (user: "It works", run base_1798347949, Quest 3):** prewarm finished (6627 pipelines, 7.8 s, all from the cache), then the
  controllers became active, then the first immersive picture. **Not checked:** a first start with an empty cache, which waits longer.

## Controller mode: what new players get (2026-12-26)

- The default is `controller_mode = "wii_remote"`, but every logged headset run before this date on the development PC was `gamepad`. The
  sports read the published hand sample in both modes. Differences: the settings panel button (left Y, or both thumbsticks), and
  `UpdateRumble`, which passes on the game's rumble only in Wii Remote mode.
- **Headset check on PC (user: "That feels better honestly"):** switched to Wii Remote at 23:50, then Table Tennis and Golf
  (base_1798350600). The default stays. **Not checked:** Wii Remote mode on the Quest, and in the other sports.

## Native Linux builds (2026-12-29)

- **User:** "Can we add a Linux x64 and arm 64 build?"; "You have wsl to test running."; "Make sure the builder can run on Linux as well".
- **Runtime:** `openxr_vulkan_win32.cpp` and `openxr_integration.cpp` serve desktop Linux too (`XR_KHR_vulkan_enable2`; the clock is
  `XR_KHR_convert_timespec_time`). Dawn is linked statically, so `vulkan_win32_interop.cpp` calls the `AuroraDawnVulkan*` functions directly.
- **Dawn:** `tools/build_dawn_linux.sh`, the same revision and patches as on Windows, into `tools/dawn-linux-<arch>`. Aurora builds its own
  Dawn when cross-compiling, so `src/runtime/CMakeLists.txt` sets `AURORA_DAWN_PROVIDER` to `package` on Linux.
- **Compiler:** LLVM-MinGW's clang on Linux makes native programs by default, with the system's libstdc++ and its own `ld.lld`
  (`-fuse-ld=lld`). The builder therefore downloads the same tools as elsewhere.
- **Builder:** `native.rs`. On Linux it makes and starts `ViiSportsResort` (folder `build/linux-vulkan`); Wine is only used on macOS.
- **Fresh clones:** the builder and the docs built `Translator.sln`, whose test project cannot compile here (see "Translator tests" above).
  They now build `Translator.Cli` alone.
- **Checked, x86_64** (WSL, Ubuntu 24.04, software Vulkan): `cargo test --workspace`, the builder's window, and its whole pipeline from the
  disc image to the smoke test (Dawn was built separately, with the same script and tools). In VR with Monado's simulated headset: the
  session reached FOCUSED, the title scene (2) was immersive and the mirror window showed it.
- **Checked, arm64:** cross-compiled with Ubuntu's clang 18 against a debootstrap root. Under qemu with software Vulkan it started, drew and
  reached scene 0, and was still running after 75 s. That is far too slow to show more. libpng runs the C compiler with `CMAKE_C_FLAGS` only,
  so `linux-aarch64.cmake` puts the target there too. The builder was not run on arm64.
- **A builder test fails while the game runs** (`the_launcher_says_what_is_missing`): Miis cannot be changed then. Not a fault.
- **Checked, Windows:** build, smoke test (base_1798576056) and builder tests, after the shared changes.
- **Not checked:** a real headset, a real graphics driver, controllers, sound, Vulkan multiview (llvmpipe has none here), other
  distributions.

## Release 0.1.1 with Linux packages (2026-12-29)

- **User:** "Bump code to 0.1.1, push, check actions status, and publish. Make sure actions build both Linux versions".
- `release.yml` has a `linux` job for x86_64 (`ubuntu-24.04`) and arm64 (`ubuntu-24.04-arm`), both native. It builds Dawn with the builder's own
  tools, then compiles and links `WiiCompiled` with the empty stand-in of `quest_kit.py` (`--unresolved-symbols=ignore-all`), so a platform
  break in our code shows without the game. That program is thrown away.
- The Quest part comes from the zip of the Windows job (`--quest-kit-from`), so the Linux jobs wait for it.
- The packages are linked against glibc 2.39 (Ubuntu 24.04).
- `versionCode` of the Quest app is now 2. It must go up with every release.

## 2026-12-30 - Automated 2P netplay playtest on Quest 3S + PC (request: actually enter and play)

- **New automation in `src/runtime/src/vr/openxr_input.cpp`:** `debug.wiicompiled.inject <seq>:<b1>[+<b2>...]` now accepts chords (`a+b` passes the title screen); `debug.wiicompiled.pointer <seq>:<x>,<y>` overrides the Wii Remote IR pointer (KPAD-normalized, x -1 left..+1 right, y -1 top..+1 bottom; `off` disables) and prints `[vr-inject] pointer=...`; desktop builds get a no-op stub. `debug.wiicompiled.wiimotelog=1` (Android) enables the `[wiimote]` read log (now with `chan=`), which proves which hold bits and pointer coordinates the game receives per channel.
- **2P flow verified live (Quest host + PC client, scene 11 Table Tennis):** title A+B -> Game Select (pointer `-0.15,0.05` + A = Table Tennis) -> Match (pointer `-0.15,-0.20` + A) -> info card A -> 2 players A -> Confirm OK (pointer `0.27,0.36` + A) -> Level/VS card A -> scene 11 -> 1-0 with `(A) Serve`.
- **Start prompt "Point the Wii Remote at the screen and press A." in 2P:** each remote must point inside its own split-screen pane while pressing A: P1 pointer `-0.51,-0.06` (left half, inject) and P2 mouse at 75% of the window width (HostInput mouseX ~ +0.5) + A (`z` or `c` on the PC). A centered pointer `(0,0)` never clears it. Once both sides did this the prompt vanished and the "0-0 6-Point Match" HUD, balls in hand and "Server" bubbles appeared.
- **Serve:** A tosses the ball (hold 0x0800 on chan 0 in the log); a right-hand sweep through the VR paddle via `pose6dof` (rx/ry/rz offsets; the paddle pose comes from OpenXR driving and is written to the game racket controller by `WsrVRPngRacketPoseUpdated`) connected: `png paddle swing ... speed=0.00 m/s`, `png paddle contact ... near -> 1 (game swing shot)`, `png guide SERVE ... bounce1 ON TABLE / bounce2 ON TABLE`, `png hit player=... (player 1, paddle)`. Point scored 1-0 (`6-Point Match`) and the Quest stereo capture showed the clean first-person court, HUD and P2 Mii. In the PC split-screen the replicated P1 paddle (netplay `world_mtx`) is visible at the raised hand pose.
- **Live performance, Table Tennis 2P netplay (Quest, pid 21475):** `guest-pace scn=11` average 32.6 fps over the whole run, last 40 samples avg 33.9 fps (23.6-36.4), up from 18.4-29.5 fps measured before the skip/gating work; `[gx] drawdone` ~500-537 calls / 5 s, `overlapped=100%`, wait-ms avg ~16 ms (was 22-31 ms); `encode-steps` `native=1.38`, `eyes=0.62`, `finish+submit=10.1-10.3 ms`; GPU 599 MHz, 54-59% busy; `stalled waiting` count 0. PC client 55-60 fps. The Quest remains the limiter in-match.
- **Input transport check:** `[wiimote] read chan=0` (Quest P1) and `chan=1` (PC P2) both log `hold 0x0000 -> 0x0800 -> 0x0000` (A) with valid pointers, including P2's C chord (`0x0C00`) and mouse-driven pointer (`ptr=(0.51,-0.05)`), so both peers' inputs reach the game through lockstep.
- **Tools (workspace `tools/`, not committed):** `pc_input.ps1` (focus PC game window via AttachThreadInput + optional ALT nudge, move mouse to a window fraction, hold keys) and `capture_window.ps1` (PrintWindow capture of the PC split-screen window; gave fast feedback on Prompt/HUD state). `source/tools/quest_auto.ps1` `restore`/`sleep` now also clear the pointer/inject/wiimotelog props and stop the app.
- **Not verified yet:** P2 returns/rallies (PC P2 uses the game's own keyboard/mouse virtual remote; aiming blind from automation), and P1's own racket in first person inside the headset (paddle contact and the replicated world pose work; the headless first-person capture at rest does not show it in the FOV).

## 2026-12-30 (evening) - Automated 2P netplay Table Tennis PASS: real serves for P1/P2, score telemetry, harness paddles, determinism notes

- **Post-point "stall" was a serve that never happened, not the state machine.** Flow telemetry (`pngflow`) showed rally (0x804809B8) -> end (0x80480934) -> serve (0x80480674) -> replay (0x804802E8) -> rally; the rally step waits for the next serve (the "A Serve" prompt layout is `*(mgr+400)+164`, whose vfunc +0x48 = 0x802A6418 is the gate; the step moves on when the layout is hidden and the flag at `*(mgr+384)+24` is set). The earlier serve only "worked" by accident: `WsrVRPngRacketPoseUpdated` stamped `ctlOverrideFrame` before it actually wrote the pose, so a frame with an untracked controller (`PngPaddleModelWorld` false, grip invalid) left prev (+0x138) holding the game's own racket pose and the next written frame swept the ball from the game racket to the VR paddle: a phantom contact at ball y ~ 1.04 (always the same `blade=(-4.87,1.70,-16.80)`), bouncing onto the table for a let/fault. Fixed: `ctlOverrideFrame` is stamped only after the write, `resetPrev` uses `frame - lastWrite > 1` for the local and the remote path; any gap resets prev. Evidence: ball trace (`pngdbg rallyS ball=...`, the local racket test's curBall) and the contact log lines in run e2e_20261230_212024/212908.
- **Unattended paddle (`debug.wiicompiled.pngpaddle <seq>:x,y,z,nx,ny,nz`).** On the Quest the controllers sleep (`[vr-6dof] tracked=100`, right hand untracked; pose6dof offsets are relative to a zero seat pose, so the paddle sat at seat origin + offsets, far from the ball). New debug prop places the local VR controller at a world position with controller X = face normal (`ReadDebugPaddleSpec`, `DebugPaddleFrame` in `wsr_vr_table_tennis.cpp`, used by `PngPaddleModelWorld`); "off"/unset restores tracking. The CLI harness hovers the paddle at P1's serve spot facing up; A tosses and the rising ball enters the face slab (5.40 - 1.13 = 4.27).
- **Toss spots (ball trace, runs 21:29 and 22:01).** P1's first serve of the match is tossed from world (-4.41, y, -17.06); after that point P1 serves from (+4.61, y, -17.06). P2's first serve is tossed from world (4.42, y, 17.10); after that point from (-4.61, y, 17.10). (P1/P2 both play Left-handed: the first rally starts at the intro stance, later serves from the proper stance.) `tools/netplay_e2e.ps1` tries the expected spot, then the other on a re-toss.
- **Serve guidance net clearance.** `PngFlight` now records `netClr` (ball bottom above the net top at the net plane). A measured serve the simulator accepted with 0.46 u clearance touched the net in the match (let: 0-0, replay). `PngGuideShot` now prefers a serve that clears the net by at least 0.70 u in the first pass of the (vy, vz) scan and falls back to any legal one; the guide log prints `clr=`.
- **Real score telemetry.** The match object at `*(ref+384)` holds the two scores at +32 and +36 (read by state 0x804809B8 against the target returned by 0x80471368, 6 for a 6-Point Match). `pngflow` log lines and `png_state.txt` now carry `score=1-0` / `score1= score2=`; the e2e uses the real score for point detection and serve alternation (the old `points` counter also counted lets/replays). The flat HUD digits on the PC client still showed 0-0 during the run though the game state was 1-0 .. 4-2 (not investigated further).
- **P2 (desktop client) serve.** The desktop client plays P2 with a vanilla virtual Wii Remote; its racket (game pose in the player frame (-4.9,1.7,-16.8), +0x1E8 blend 0.2-0.4 during synth swings) never passed the game's own racket-ball test (0x80466420 returned 0; +0x190 never set), and its toss peaks at y ~ 17. Added a second harness paddle for netplay player 2 (slot 1, mirror): prop `debug.wiicompiled.pngpaddle2` on the Quest host's P2 controller and file `WSR_PNGPADDLE2_FILE` on the desktop client's own P2 controller (same `<seq>:x,y,z,nx,ny,nz` value). `WsrVRPngRacketPoseUpdated` writes it for slot 1 on both peers; `WsrVRPngRacketBallTest` treats it as the remote-human paddle with the identity face convention (`rr = I`) on both peers; `WsrVRPngPlayerHit` guides the non-VR peer's own player through the remote-human branch fields so host and client compute the identical guided serve. P2's harness paddle waits at world (4.42 or -4.61, 5.40, 17.10); the client's P2 synth taps A to toss.
- **Flow telemetry added (debug.viisports.pngflow / WII_PNGFLOW):** `pngdbg rally2` (event log of the step object, layout gate inputs `frame/endA/endB/f21/hidden`, `[mgr+384]+24`), `pngdbg rallyS` (periodic snapshot + ball trace), `pngdbg opp` (remote racket pose/flags), `pngdbg gametest` (game's own ball test calls).
- **Determinism (netplay probe, PC-PC, `tools/desync_probe.ps1`, desktop build with `ax_mix.cpp` synchronous mix in deterministic mode and `bt_usb_device.cpp` virtual clock):** probe_final (22:30) 0/1536 chunk tables differ; probe_edge/final2 (22:35/22:38) 15-45 chunks differ (NW4R EF/snd/lyt heap pages 0x80718000-0x80730000, 0x807A0000-0x807C0000, 0x806F4000-0x806F8000 AX, 0x80BD0000-0x80BD8000, 0x807E4000) - discrete heap-layout states (three hashes recur across runs), so a host-timing race still occasionally shifts a small allocation; whole-hash `DESYNC DETECTED` also persists in runs whose chunk tables match because of ~19 words at the GX FIFO ring boundary (0x808692CC..) inside chunk 0x80868000, excluded from the chunk table (whole 16 KiB chunk) but not from the whole hash (byte-range exclusion 0x7E9200-0x869200). Not fixed; in-match hashing is off (host `desync_interval=0`).
- **Verification - PASS:** `source/tools/netplay_e2e.ps1 -Mode quest -Stage full -TargetPoints 6 -TimeoutSeconds 440` -> `E2E RESULT: PASS (15 checks, 0 failed)` in `test\e2e_20261230_220638` (log `test\goal_m1_full_20261230_220638.log`): menus -> scene 11 -> 2P prompt -> 6 points scored (P1 serves from intro and proper stances, P2 harness serves from 4.42 then -4.61): score 1-0, 2-0, 2-1 (P2), 2-2 (P2), 3-2, 4-2; P1 4 hits, P2 2 hits; no lockstep stall, no desync, Quest exits cleanly; stereo capture shows the "2 bounces" callouts. Perf in the same run: guest-pace scn=11 ~36-38 fps, `encode-steps native=1.18 eyes=0.60 qsubmit=8.80 ms`, GPU passes-span=10.64 ms (mono 2.47, eyes 6.81, efbcopy 1.14), `[gx] drawdone` waited ~111/570 calls avg 16.5 ms.
- **Binaries:** `ViiSportsResort-quest.apk` installed on Quest 3S (340YC20G9D07CW) and `ViiSportsBuilder\ViiSportsResort\ViiSportsResort.exe` deployed, built from this source.

## 2026-12-31 - M2 determinism closed; M3 Table Tennis match at 60 fps

- **M2 root cause was GX speed deciding guest scheduling.** In deterministic mode `GX__DrawDone_800350e0` still waited for the GX fence by parking the guest thread with `OSSleepTicks` (0.25 ms virtual slices). While it was parked, the idle/scheduler path pumped VI retraces and ran other guest threads; how many frames/slices passed depended on how fast the host GX thread drained. The sampled state diverged first at `kGxDrawDoneFlag` (`0x806F4658`, async 1 vs 0) and then in NW4R heap pages (layout shifts, chunks 0x806f4000/0x807x0000/0x80bd0000 etc.) - the earlier "boot heap race" was a symptom, not the cause. Fix: in deterministic mode `GX__DrawDone` waits on the host with `GxThread::WaitFence(target)` (`include/gx_thread.h`, `hle/gx/gx_thread.cpp`, `hle/gx/gx_stubs.cpp`): no guest-thread parking, no frame advance while waiting, same overlap fence target as before. `tools/desync_probe.ps1` PC-PC now reports `desync=0 syncok=4 stalled=0` and `chunk hashes differ: 0 / 1536` (24 s / `--desync-interval 300`, `test\goal_m2_final`, log `test\goal_m2_determinism.log`; also three 12 s runs `test\det_1..3` all 11/11 SYNC OK, 0/1536). The whole-MEM1 hash matches too (no GX-ring-boundary DESYNC remains); the GX FIFO exclusion stays at the ring byte range 0x7E9200-0x869200.
- **M3 profiling (Quest 3S, in-match serve loop).** simpleperf (`-e cpu-clock -f 2000 -g`, 15 s) on the deployed match: MKW GX 40%, SDLThread 29%, aurora worker 27% of process CPU (about 2.0 cores total). The GX thread was the serial limiter: `push_resolved_draw` built textures/bind groups/uniforms/draw commands for both split-screen panes, including the remote pane the stereo eyes drop at replay; `PublishAuroraVtxState` called 26 `GXSetVtxDesc`+`GXSetVtxAttrFmt` pairs on every raw FIFO draw even when unchanged; `GxThread::ConsumerLoop` timed every FIFO record plus 1/8 of records with `clock_gettime` (5% of the GX thread). The worker's `qsubmit` was Dawn Vulkan deferred recording (`CommandBuffer::RecordCommands` -> `RecordRenderPass` -> Adreno `vkCmdDrawIndexed`/`vkCmdBeginRendering`), i.e. draw-call/command-count bound.
- **M3 changes.** (1) `gfx::skip_remote_split_draw` + `note_stereo_replay_layout` (`gfx/common.cpp/.hpp`, `aurora.cpp`) and an early return at the top of `push_resolved_draw` (`gx/command_processor.cpp`) drop perspective draws outside the local player's split pane before textures/bind groups/uniforms are built (same `replay_player_one_draw` rule the eyes use; only when the stereo provider is active, so the PC desktop client still renders both panes). (2) `PublishAuroraVtxState` (`hle/gx/gx_stream_common.h`) memoizes the published HLE vertex state by `vtxStateGeneration` + VAT row + publish options; display-list `ApplyAuroraVtxDesc` and fallback parses invalidate the memo (`gx_dl.cpp`). (3) GX thread stats sample 1/32 records instead of every FIFO chunk + 1/8 (`gx_thread.cpp`).
- **Verification - PASS:** `tools/netplay_e2e.ps1 -Mode quest -Stage full -TargetPoints 6 -TimeoutSeconds 460` -> `E2E RESULT: PASS (15 checks, 0 failed)` in `test\perf_m3a_full` (scores 1-0, 2-0, 2-1, 2-2, 3-2, 4-2; P1 4 hits, P2 2 hits; stalled=0, desync=0; Quest exits cleanly). Host scene-11 pace (last 72 samples): **avg 59.85 fps, median 60, min 41.3, max 72.2** (was 36-38 fps). Sustained game frame rate 59.4-60.4 FPS; producer waited 0.00 ms DONE / 0.75-0.84 ms SEALED; worker encode 8.87-9.47 ms per frame; `encode-steps` **qsubmit 6.52-6.75 ms** (was 8.80; native 1.04-1.31, eyes 0.60-0.70); draw calls 761-783/frame (was 1018); GPU **passes-span 9.51-9.72 ms** (was 10.64; mono 2.24-2.58, eyes 6.07-6.26, efbcopy 0.85-0.88, snapshot 0.02); `[gx] drawdone` waited **0** of ~900 calls in every 5 s window (was 111/570 waited avg 16.5 ms). Quest capture `quest_09_point_4-2.png` matches the pre-change render. Binaries rebuilt/redeployed from this source (`ViiSportsResort-quest.apk` installed, `ViiSportsResort.exe` copied).
