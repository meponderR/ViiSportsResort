# Where each change lives

The code behind every [opinionated change](/sports/), by sport. Functions are in `src/runtime/src/vr/` unless the entry says otherwise; hook addresses are recorded in `NOTES.md`.

## All sports

| Change | Where |
|---|---|
| The view blinks black on every teleport | `WsrVRTeleportFade`, `aurora_set_stereo_fade` |
| Scene and hole changes in the sports go through black; no white-outs and no picture wipes | `WsrVRTeleportFade`, `WsrWipeDraw_80265d08`, `WsrFreezeDraw_8026576c`, `WsrSceneFaderDraw_8023bc78` |
| No replays in VR | Golf: `WsrGolfReplayWanted_803fc5c4`. Table Tennis: `WsrPngReplay_804802e8`. Basketball: `WsrBskShotState_805059ac`, `WsrBskFinalReplay_80506d54`. Swordplay: `WsrSwfReplay_80630eb0` (Golf's in `wsr_vr_golf.cpp`, Basketball's in `wsr_vr_basketball.cpp`, the others in `wsr_vr_policy.cpp`) |
| Mii icons finished before the next one is built | `WsrCapTextureFlush_801a5a38` in `wsr_vr_culling.cpp` |
| No safety page before a sport | `WsrSceneLoadWait_802315e8` in `wsr_vr_culling.cpp` |
| No end-of-point screen wipe in VR | `WsrWipeStart_80267084` in `wsr_vr_policy.cpp` (wipe type 6 only) |
| World scaled to the player | Per-sport rigs (`wsr_vr_<sport>.h`), used in `MkwVRFirstPersonGetAnchor` (`wsr_vr_policy.cpp`) |
| Thumbstick walking and snap turning | `MkwVRFirstPersonGetAnchor` (`wsr_vr_policy.cpp`), with the per-sport rigs |
| American English text and units | `tools/make_us_text.py`, `us_text.rs` (builder), `dvd.cpp`, `WsrWithUsUnits` |
| Shorter freezes at scene starts and camera cuts; parts of the picture can appear a moment later instead | `CopyTextureRef::redrawn` (`GXFrameBuffer.cpp`), `kRedrawnCopyPipelineWaitMs` (`gfx/common.cpp`), `wait_pipeline_impl` (`pipeline_cache.cpp`) |
| Smooth edges in the headset | `[vr] antialiasing` (`runtime_config.h`), `AuroraConfig::eyeMsaa`, `ensure_stereo_eye_target` (`aurora.cpp`), `eyeSamples` in the stereo pipelines (`command_processor.cpp`) |
| The desktop window takes the headset view's shape | `request_mirror_window_aspect` (`aurora.cpp`), `apply_requested_aspect` (`window.cpp`) |
| Recording mode: a 16:9 picture of one eye, optionally steadied, without the panels | `finish_immersive_eye`, `draw_mirror_eye` (`aurora.cpp`), `stereo_recording.cpp` / `.hpp`; settings in `runtime_config.h`, `ApplyVrRecordingMode` (`settings_overlay.cpp`) |

## Platforms

| Part | Where |
|---|---|
| OpenXR and Vulkan on the PC, Windows and Linux | `openxr_vulkan_win32.cpp`, `openxr_integration.cpp`, `openxr_windows.h` |
| Dawn's Vulkan device made through the OpenXR runtime | `vulkan_win32_interop.cpp` (in `src/aurora-main/lib/webgpu/`) |
| Linux builds | `tools/build.sh`, `tools/build_dawn_linux.sh`, `src/runtime/cmake/linux-aarch64.cmake` |
| The native Linux game in the builder | `native.rs`, `pipeline.rs`, `launcher.rs` (in `src/builder/core/src/`) |

## Swordplay

In `wsr_vr_swordplay.cpp`, with the rig in `wsr_vr_swordplay.h`; `MkwVRFirstPersonGetAnchor` is in `wsr_vr_policy.cpp`, the `WsrSwf...` hooks are in `wsr_vr_culling.cpp`.

| Change | Where |
|---|---|
| Buttonless blocking | `WsrVRObserveSwfSwordColUpdate` (`0x80602768`) |
| Blade meets blade, the hit is blocked | `WsrSwfHitTest_80601240` |
| Tap the empty hand's grip to take the sword in it | `MkwVRFirstPersonGetAnchor`, `g_swfSwordHand` |
| Speed Slice cuts only while the sword hand's grip is held | `WsrVRObserveSwfSwordColUpdate` |
| Duel starts on the ring, Showdown facing the way the stage sets you down | `MkwVRFirstPersonGetAnchor` |
| Showdown: only the nearest enemy attacks, and walks to sword range | `WsrSwfShowdownEnemy_80638afc`, `WsrSwfShowdownUpdate_80634cd0` |
| Showdown: hearts and percent over the empty hand | `SwfPublishHandPanelLocked`, `WsrGolfLytPaneDraw_801976b0` (in `wsr_vr_golf.cpp`), `WsrSwfShowdownDraw_80635370` |
| Your own Mii and its round hands are not drawn; far Miis keep their heads | `WsrSwfViewDraw_805f7fe4`, `WsrSwfFighterShown_805f2630`, `WsrSwfViewLists_805f79fc`, `WsrSwfFighterLevel_805f2750` |
| Swing power from blade-tip speed | `0x80602768` hook |
| Hit latch cleared after 10 frames | `0x80602768` hook |
| Thumbstick walking | `MkwVRFirstPersonGetAnchor`, `0x80605000` |
| Back to the start mark with walking locked each round until "Fight" | `ResetSwordplayRoundState`, `WsrSwfFightersPaired_805fc268`, `WsrSwfShowFight_8060d4bc`, `WsrSwfSetPhase_806048b0` |
| Room-scale movement moves your fighter freely | `seat_from_head` in the Swordplay rig |

## Golf

In `wsr_vr_golf.cpp`, with the rig in `wsr_vr_golf.h`, unless stated.

| Change | Where |
|---|---|
| Shot stabilization | `GolfStabilizeAngle` |
| Our own club-face contact and launch | `WsrVRObserveGolfShotState` (`0x803F8558`, `0x803F7E48`, `0x803F7FB8`) |
| Wrist-panel hole map refreshed at 15 Hz on Quest | `GolfMapDrawThrottled` |
| Power from backswing height and downswing speed | `GolfSwingPower`, `GolfBackswingPeakLocked` |
| Overspeed and divot are our own model | `GolfOverspeed`, `GolfDivot` |
| Rough / bunker overspeed point is where the shrunk gauge ends | `GolfOverspeedThreshold`, `GolfLieMaxPower` |
| Slight taps are ignored | `kGolfMinSpeedMps`, `golf tap ignored` |
| Putt strength from head speed with a small backswing factor | `GolfClubStepLocked` putter contact, `kPuttBackWeight` / `kPuttBackRefM` |
| Putt glide | `GolfPuttGlideLocked`, `kPuttGlideKeep` |
| Putter brushes don't count | `GolfClubStepLocked`, `kGolfMinSpeedMps`, `WsrVRObserveGolfShotState` |
| Overspeed grace on rough and bunker | `kLieGraceBar`, `GolfLieGracePower` |
| Club shots use the swing's peak speed | `kGolfPeakBackS`, `kGolfPeakAfter` |
| Practice phase skipped | `WsrGolfPracticeFlag_803fa648` |
| Aim turns re-line you up after a pause | Golf stance in `MkwVRFirstPersonGetAnchor` (`wsr_vr_policy.cpp`) |
| Pressing A squares you up and moves you to the ball | Golf step-up in `MkwVRFirstPersonGetAnchor`, `GolfActiveYaw`, `kStepUpHeadM` / `kStepUpBallFwdM` / `kStepUpLevelLoU` / `kStepUpLevelHiU` (`wsr_vr_policy.cpp`) |
| Backspin measured from the held club | `GolfSpinApply`, `kGolfSpin*` |
| Floating shot window on the game's landing view | `ShotWindowPublishLocked`, `GolfPredictApply`; `aurora_set_stereo_shot_window`, `gfx::render_shot_window`, `composite_shot_window` in Aurora |
| Irons and wedge only in bunkers | `WsrGolfClubChange_80409610` |
| No stroke right after the A step-up | `GolfRig::stepGuard` |
| VR power meter, ground aim line and wrist panel | Golf HUD and Aurora `cockpit.hpp` |

## Table Tennis

In `wsr_vr_table_tennis.cpp`, with the rig in `wsr_vr_table_tennis.h`.

| Change | Where |
|---|---|
| Shot guidance on your returns | `PngGuideShot`, from the `0x8045E718` wrapper |
| The game's own 30-frame re-aim is switched off after a guided shot | `WsrVRPngPlayerHit` |
| Serve guidance (net clearance pass, (vy, vz) scan fallback) | `PngGuideShot` (serve), `PngFlight::netClr`, `WsrVRPngRacketBallTest` |
| Opponent returns aimed at you | `WsrVRPngPlayerHit` (CPU branch) |
| Large paddle and hit area | `kPngPaddleFaceM`, `WsrVRPngRacketBallTest` |
| A moving paddle plays the game's full shot | `PngWriteHitSwing`, `WsrVRPngRacketBallTest` |
| Thumbstick walking | `MkwVRFirstPersonGetAnchor` in `wsr_vr_policy.cpp`, speed `kPngWalkSpeedMps` |
| Height reset on Right B | `WsrVRPngResetHeight`, `resort_wiimote_kbm.cpp` |
| No Mii close-up at the start of the Return Challenge | `WsrPngCameraMode_80457224` in `wsr_vr_culling.cpp` |
| No ground shadow overlays | `aurora_set_skip_shadow_overlays`, Aurora `push_resolved_draw` |
| Harness paddles for the unattended netplay CLI (debug only): world pose + face normal via `debug.wiicompiled.pngpaddle` (P1) and `debug.wiicompiled.pngpaddle2` / `WSR_PNGPADDLE2_FILE` (netplay P2) | `ReadDebugPaddleSpec`, `PngPaddleModelWorld`, `WsrVRPngRacketPoseUpdated`, `WsrVRPngRacketBallTest`, `WsrVRPngPlayerHit` |

## Bowling

In `wsr_vr_bowling.cpp`, with the rig in `wsr_vr_bowling.h`; the `WsrBowl...` hooks are in `wsr_vr_culling.cpp`.

| Change | Where |
|---|---|
| Hall side walls | `BowlPublishHallWallsLocked` |
| HUD fixed in place | `aurora_set_stereo_hud_follow_locked` |
| The ball is in your hand | `BowlThrowSampleLocked`, `BowlDriveBall` |
| Straight roll with aim assist | `BowlDriveBall` (`slope`) |
| Wrist twist curves the ball | `BowlThrowSampleLocked`, `BowlDriveBall` (`curve`) |
| Everyone behind you stays | `WsrBowlHallDraw_804d269c`, `WsrBowlSpectatorDraw_804d4b44`, `WsrBowlWaitingDraw_804d68f8`, `WsrBowlWalkerDraw_804cf748` |
| You never see your own Mii, and your ball stays solid | `WsrBowlBowlerDraw_804d7dc4`, `WsrBowlBallDraw_804d1158`, `WsrBowlSceneDraw_804c3a20` |
| Taking the ball does not lock your aim | `WsrVRBowlSwingBefore/After` |
| 100-pin: a ball let go over a side rail runs along its top | `BowlDriveBall` (`railX`), `WsrBowlAim_804ea754` |
| 100-pin: the pins are always drawn in first person | `WsrBowlDisplay_804c809c` |
| No picture wipe and no black when the last pin falls | `WsrFreezeDraw_8026576c`, `WsrVRTeleportFade` (scene 9) |
| You stand closer to the lane | `MkwVRFirstPersonGetAnchor` (`kStanceForward`) in `wsr_vr_policy.cpp` |
| Only your hand decides when the ball is thrown | `WsrVRBowlSwingBefore` / `After` (0x804E874C), `WsrVRBowlHoldB`; behind you: `BowlThrowSampleLocked` (`backward`), `BowlDriveBall` (`launchBack`) |

## Frisbee Dog

| Change | Where |
|---|---|
| HUD fixed in place | `aurora_set_stereo_hud_follow_locked` in `WsrVRObserveSceneCreate` |
| Practice phase and point-at-screen banner skipped | `WsrFldPracticeSkip_805dc66c` (`0x805DC66C`), `WsrFldPointSkip_805d9184` (`0x805D9184`) in `wsr_vr_frisbee_dog.cpp` |
| No intro flyover camera movement | `MkwVRFirstPersonGetAnchor` (`sceneId == 7`) in `wsr_vr_policy.cpp` |
| Point-at-dog frisbee pickup with flat `RT` speech-bubble quad | `WsrFldPlayerWaitPickup_805d62b0` (`0x805D62B0`), `FldPublishDogCalloutLocked`, `WsrVRFldBlockPickupB`, `aurora_set_stereo_callout_quad` in `wsr_vr_frisbee_dog.cpp` / `stereo_overlay.cpp` |
| No hand pointer during a round | `WsrCursorUpdate_8024c754` (`0x8024C754`), `WsrCursorEnable_80264058` (`0x80264058`) in `wsr_vr_frisbee_dog.cpp` |
| No "Take stance" and "take the Frisbee" prompts | `WsrGolfLytPaneDraw_801976b0` (`0x801976B0`; panes `N_TextR_00`, `N_btn_00` with `N_disk_00`, `N_BbtnText_00`) |
| 1:1 6DoF Frisbee holding and throwing | `WsrFldPlayerThrow_805d56ac` (`0x805D56AC`), `WsrFldSwingDetect_805b7028` (`0x805B7028`), `FldMarkThrown`, `WsrFldDiskHeld_805e77d4` (`0x805E77D4`), `WsrFldPlayerAim_805d5f90` (`0x805D5F90`), `WsrFldDiskLaunch_805e7a38` (`0x805E7A38`), `FldObservePosture` in `wsr_vr_frisbee_dog.cpp`; `throwing::MeasureSwing` in `wsr_vr_throw.h` |

## Frisbee Golf

In `wsr_vr_frisbee_golf.cpp`, with the rig in `wsr_vr_frisbee_golf.h`.

| Change | Where |
|---|---|
| HUD fixed in place, turning with the throw direction | `aurora_set_stereo_hud_follow_locked` in `WsrVRObserveSceneCreate`, `DglPublishHudYawLocked` (`aurora_set_stereo_hud_locked_yaw`) |
| Throw power from hand speed, full power at 10 m/s on a flat curve (5 m/s gives 78 %, 7 m/s 88 %) | `DglComputeReleaseFromHistoryLocked` (`kDglFullPowerMps`), hand cap in `WsrDglDiskHeld_80207ee4` |

## Basketball

In `wsr_vr_basketball.cpp`, with the rig in `wsr_vr_basketball.h`.

| Change | Where |
|---|---|
| Teleport between the 3-Point Contest racks | `WsrBskContestPlay_80521bd4` |
| Free walking in the Pickup Game | `BskPreStep` |
| Passes go where the ball is thrown | `BskRelease`, `WsrBskCarrierInput_8050b4d4`, `WsrBskPassLaunch_80525244` |
| Thrown shots are rated like the original's flick | `BskShotVelocity` |
| Balls are taken from the rack by hand | `WsrBskRackPickup_80532c58` |
| Contest hints reworded | `VR_TEXT` in `tools/make_us_text.py` and `us_text.rs` (builder) |
| No tutorial boxes | `WsrBskContestHints_8053e634`, `WsrBskPickupHints_8053e160` |
| No pass button pictures | `WsrBskPassIcons_8051f1f8`, `WsrBskPassAdvice_8053607c` |
| Lifting the ball to eye height starts the shot | `BskRaise` |
| Dribble follows the hand | `BskPostStep` |
| Dunks are a leap to the ring | `BskJump`, `BskPreStep`, `WsrBskDunkNode_8052def4` |
| Defenders can be beaten | `BskRaise`, `WsrBskBodyHit_8050fbd4` |
| Jumping at any time | `BskJump` |
| Shots are blocked with the hands | `BskBlock` |
| On defence the view turns to the opponent with the ball | `BskPreStep` |
| Dribbling and walking (2.5 m) before the opening pass | `BskPreStep`, `BskPostStep` |
| No walk at the start of a Pickup Game | `WsrBskStartWalk_804fdfb8` |
| Either hand holds the ball | `BskPreStep`, `WsrVRRemoteHand` |
| Control changes as a pass leaves the hand | `BskPreStep`, `WsrBskPassLaunch_80525244`, `WsrBskPassIcons_8051f1f8` |
| Only you move your Mii | `BskRig::pinned` in `BskPreStep` / `BskPostStep` |

## Air Sports: Skydiving

In `wsr_vr_skydiving.cpp`, with the rig in `wsr_vr_skydiving.h`.

| Change | Where |
|---|---|
| The view stays level and never turns with the Mii | `OmkFlowStep` (called by `WsrOmkFlow_801d7b7c`), scene 17 branch in `MkwVRFirstPersonGetAnchor` (`wsr_vr_policy.cpp`) |
| The Mii takes the controller's own pose | `WsrVROmkRemotePose`, used by `StepOpenXR` in `resort_wiimote_kbm.cpp` |
| The plane scene is seen from the player's own seat | `kOmkSeat` (from the plane object) in `OmkFlowStep` |
| Your Mii's head (and in the plane its body) is hidden | `OmkObservePosture`, `OmkHideHead` |
| Only your Mii's arms are shown while you fall | `WsrVROmkKeepArms`, called from the G3dProc wrappers in `wsr_vr_culling.cpp` |
| The sun's lens flare is hidden | `OmkObservePosture` |
| The game does not start with the skydive | `WsrSceneRequest_8022f074` |
| Your drift follows the controller at once; the left stick steers too | `OmkBeforeFlowStep`, `kOmkSteerFast`, `kOmkSteerSlow` |
| The comfortable hand pose is neutral | `neutralWanted` in `WsrVROmkRemotePose` and `OmkFlowStep` |
| Steering works from the start of the fall | `OmkBeforeFlowStep` |

## Archery

In `wsr_vr_archery.cpp`, with the rig in `wsr_vr_archery.h`.

| Change | Where |
| --- | --- |
| Player's place, direction and height | `ArcAnchorLocked` |
| Bow and arrow in the hands | `PoseFromHandsLocked`, `ArcObservePosture`, `WsrArcArrowUpdate_80550ec8` |
| The arrow flies where the hands point | `WsrArcLaunch_80550b70` |
| Taking the string, drawing, letting go | `WsrVRArcButtons`, pressed in `resort_wiimote_kbm.cpp` |
| The game's bowstring follows the hands | `ArcStringDraw` |
| Ring where the arrow points | `ArcPublishAimRingLocked`, `AimPointLocked` |
| Bow visible close to the face | `VrNearClampForScene` (scene 6), used by `ClampVrNearPlane` in `gx_transform.cpp` and by the fog in `gx_pixel.cpp` |
| Bow and arrow as recorded in a replay | `IsReplay`, `PoseFromHandsLocked`, `ArcArrowUpdate` |
| The game's aiming circle and blur hidden | `WsrArcAimCircleDraw_80570614`, `WsrArcAimCircleUpdate_80571048`, `ArcHideAimCircle` |
| HUD fixed in place | `aurora_set_stereo_hud_follow_locked` in `WsrVRObserveSceneCreate` |
| Wind arrow shown on the HUD | `aurora_set_stereo_hud_models`, `arcWindArrow` in `WsrVRObserveViewport` |
| Steadied aim, and the aim from before the release | `PoseFromHandsLocked`, `TakeReleaseAimLocked` |
| The bow comes up without A | `AutoRaiseLocked` |
| Mii and quiver hidden | `ArcObservePosture`, `WsrVRShouldSkipRflHeadDraw` |
| The game's helper camera is not taken for the view | scene-view capture in `wsr_vr_policy.cpp` (`projScene == 6`) |
| Virtual Nunchuk | `WsrControllerCheck_803157f0`, `NunchukAttached` in `resort_wiimote_kbm.cpp` |

## Wakeboarding

In `wsr_vr_wakeboarding.cpp`, with the rig in `wsr_vr_wakeboarding.h`.

| Change | Where |
| --- | --- |
| Level view on the board, turning after the boat, waves smoothed | `WkbPlayerStep`, `WkbAnchorLocked` |
| The eye of the frame that was drawn, not of the next one | `drawnEye` in `WkbSceneDraw` and `WkbAnchorLocked` |
| Handle in the hands, at half size | `HandsStepLocked`, `WsrVRWkbPoseModel`, `kHandleScale` |
| Rope to the handle | `WkbRopeDraw` |
| Only the Mii's legs are shown | `WsrVRWkbPoseModel`, `WkbOwnHeadLocked` |
| Tilting the handle steers | `WsrVRWkbRemotePose`, used by `StepOpenXR` in `resort_wiimote_kbm.cpp` |
| Flick of both hands | `HandsStepLocked`, `WkbInputStep` |
| The left stick steers | `WkbInputStep` |
| Less steering in the air | `JumpStepLocked`, `WkbInputStep`, `kAirSteer`, `kAirFree`, `kAirEase` |
| Length of a flick | `kFlickFrames` |
| The left grip does not press − | Minus mask for scene 12 in `resort_wiimote_kbm.cpp` |
| The world stays visible during practice text | `WkbSceneStep`, `WkbSceneDraw`, `WsrWkbReflect_8028a2ac` |
| Handle visible close to the face | `VrNearClampForScene` (scene 12) in `gx_transform.cpp` |
| HUD fixed in place | `aurora_set_stereo_hud_follow_locked` in `WsrVRObserveSceneCreate` |

## Power Cruising, Canoeing, Cycling and Air Sports: Island Flyover

In `wsr_vr_vehicles.cpp`, with the rig in `wsr_vr_vehicles.h`.

| Change | Where |
| --- | --- |
| Seat of each vehicle, smoothing and level view | `SeatOf`, `SampleLocked`, `VehAnchorLocked` |
| The view moves with the plane; eyes above the wing | `VehAnchorLocked`, `ReadVehicle`, `NotePlaneModel` |
| Only the Mii's legs are shown | `PoseRiderLocked`, `VehOwnHeadLocked` |
| Paddle in the hands; the Mii's hand and the reflection hidden | `PaddleInSeat`, `PosePaddleLocked` |
| Canoe paddle and bike halves as the game's remote | `WsrVRVehRemotePose`, used by `StepOpenXR` in `resort_wiimote_kbm.cpp` |
| Pedal strokes and steering (Cycling) | `PedalStep`, `VehBikeStroke`, `VehBikeSteer` |
| Paddle drag turns the canoe | `CanoeDragLocked` |
| Strokes come from the blade in the hands (Canoeing) | `VehCanoeBlade`, `VehCanoeBladeBack` |
| No wheelies or side shakes (Cycling) | `VehBikeGesturesOff` |
| Stage map on the flat screen (Cycling) | `VehBikeMapOpen`, used in `MkwVRFirstPersonCommit` |
| Boost button (planes) | `VehPlaneInput`; Z masked in `resort_wiimote_kbm.cpp` |
| View rises with the standing rider (Power Cruising) | `risen` in `SampleLocked` |
| World kept behind hint pages | `PageScene`, `WkbSceneStep`, `WkbSceneDraw` in `wsr_vr_wakeboarding.cpp` |
| Bar between the hands and left stick steer (Power Cruising) | `BarTilt`, `VehJetSkiInput` |
| Boost by twist or left trigger (Power Cruising) | `BoostWanted`, `VehJetSkiSample` |
| MotionPlus axes in the game's own order | `OwnMplsAxes`, `WriteStatus` in `resort_wiimote_kbm.cpp` |
| A Nunchuk is always there (Power Cruising, Cycling) | `NunchukAttached` in `resort_wiimote_kbm.cpp` |
| The left grip does not press − | Minus mask in `resort_wiimote_kbm.cpp` |
| Things visible close to the face | `VrNearClampForScene` in `gx_transform.cpp` |

## Netplay determinism and CLI harness

| Change | Where |
|---|---|
| AX mix runs synchronously on the guest thread in deterministic mode (was a host worker thread racing the guest's AX bookkeeping) | `AxDspHle::DispatchCommandList` in `hle/audio/ax_mix.cpp` |
| Bluetooth HCI timers / ACL refills follow the virtual lockstep clock (`NowUs`) | `hle/bluetooth/bt_usb_device.cpp` |
| Per-chunk MEM1 hash dump and raw chunk dumps for offline desync diffs (`WII_NETPLAY_HASH_DUMP`, `WII_NETPLAY_DUMP_CHUNK=a,b,...`) | `DumpMem1ChunkHashes`, `ComputeMem1Hash` in `netplay/wsr_netplay.cpp` |
| Table Tennis flow/score/ball telemetry for the CLI (`debug.wiicompiled.pngflow`): `pngflow` log lines and `png_state.txt` with `score1`/`score2` read from `*(ref+384)` +32/+36 | `PngTelemetry*` in `wsr_vr_table_tennis.cpp`, `WsrPngFlow_*` in `wsr_vr_culling.cpp` |
| CLI end-to-end runner (menus, 2P prompt, serves, captures, metrics) | `tools/netplay_e2e.ps1` |
| Deterministic `GXDrawDone`: wait the fence on the host thread (`GxThread::WaitFence`) instead of parking the guest with `OSSleepTicks`, so host GX speed cannot change guest scheduling / heap layout | `GX__DrawDone_800350e0` in `hle/gx/gx_stubs.cpp`, `WaitFence` in `hle/gx/gx_thread.cpp`, `include/gx_thread.h` |
| Quest Table Tennis perf: drop remote split-screen perspective draws at GX translation (same player-region rule as the eyes) | `skip_remote_split_draw`, `note_stereo_replay_layout` in `gfx/common.cpp/.hpp`, `aurora.cpp`; early return in `push_resolved_draw` (`gx/command_processor.cpp`) |
| Quest Table Tennis perf: memoize raw vertex-state publication (`vtxStateGeneration` + VAT row + options) and invalidate from display-list/fallback paths | `PublishAuroraVtxState` in `hle/gx/gx_stream_common.h`, `ApplyAuroraVtxDesc` / `InvalidateAppliedAuroraState` in `hle/gx/gx_dl.cpp` |
| GX thread cost stats sampled 1/32 records (was every FIFO record + 1/8) | `GxThread::ConsumerLoop` in `hle/gx/gx_thread.cpp` |
