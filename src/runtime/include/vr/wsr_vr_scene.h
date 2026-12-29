#pragma once

#include <cstdint>

namespace mkw::vr {

// Called from GX projection hooks whenever the guest loads a projection matrix.
// Tracks whether the current guest frame renders main 3D perspective geometry and
// snapshots nw4r::g3d::G3DState::GetCameraMtxPtr (0x801826D0 -> 0x807C51F4) for
// stereo rendering and VR frame interpolation.
void WsrVRObserveProjection(bool perspective, float vpLeft, float vpTop, float vpWidth, float vpHeight) noexcept;
// Netplay split-screen axis last observed: 0 = horizontal (top/bottom panes), 1 = vertical (left/right panes).
uint32_t WsrVRGetSplitAxis() noexcept;
// TEMP glf-mv (Golf aim jump): every GXLoadPosMtxImm (row-major 3x4, host order); takes the first one after
// the frame's main perspective projection while armed.
void WsrVRObservePosMtx(const float* m12) noexcept;
// Every GX projection set (both HLE projection entry points): viewport = {left, top, width, height, near, far}.
// Collects Swordplay picture-in-picture insets for the stereo replay to skip, and (TEMP) the ring-out pass dump.
void WsrVRObserveViewport(bool perspective, const float* vp) noexcept;
// Normalized (l, t, w, h) rectangles of the displayed frame that the immersive eyes must not replay
// (Swordplay PIP insets). Valid after MkwVRFirstPersonCommit() for the frame being presented.
uint32_t WsrVRGetStereoExcludedSubviews(float* outRects16) noexcept;
// Guest thread, once per presented frame: how dark the eyes are for a teleport (0 = clear, 1 = black). anchorFromScene
// is the anchor published with this frame, or null when the frame is not immersive first person.
float WsrVRTeleportFade(const float* anchorFromScene, float unitsPerMeter) noexcept;
// True when an RFL head draw (RFL::DrawOpaCore/DrawXluCore, r3 = RFLCharModel*) is P1's own head in
// immersive first-person Swordplay: its model-view matrix (charModel + 0, set by RFL::SetMtx 0x801029A8)
// places it next to the VR eye and nearer to P1 than to the opponent.
bool WsrVRShouldSkipRflHeadDraw(uint32_t charModelAddr) noexcept;
// Headset-driven game camera (nw4r::g3d::Camera::GetCameraMtx 0x801890A0 output /
// SetPerspective 0x80188E60): the game culls with its own camera, so point the main camera where
// the headset looks and widen its field of view. cameraData = CameraData* the call writes to.
bool WsrVRHeadsetCameraOverride(uint32_t cameraData, uint32_t outAddr, const float in[12], float out[12]) noexcept;
bool WsrVRHeadsetCameraWidenFovy(uint32_t cameraData, float& fovy) noexcept;
// Headset cull view: when gameView (a world-to-view 3x4) is the game's main camera (or a copy of a
// view this returned in the last frame) in immersive first-person Swordplay with VR culling off,
// writes the tracked headset's world-to-head view (game units) to outView and returns true.
// Used only for the RP cull frustum (func_802A979C), never for rendering.
bool WsrVRHeadCullView(const float gameView[12], float outView[12]) noexcept;

// Called at entry to EGG::SceneManager::createScene (0x801C373C) to track the active WSR scene ID.
void WsrVRObserveSceneCreate(int32_t id) noexcept;
int32_t WsrVRCurrentSceneId() noexcept;
// Bowling (scene 9): immersive first-person approach stance active (the bowler's body is hidden).
bool WsrVRBowlFirstPersonActive() noexcept;
// Table Tennis (scene 11): immersive first-person stance active (the player's Mii is hidden; the left
// stick walks the player and is not bridged to the D-pad).
bool WsrVRPngFirstPersonActive() noexcept;
// Basketball (scene 8): first person active (the left stick walks the Mii, not the D-pad), and the player has the ball
// (grip and trigger hold and throw it, they do not press B).
bool WsrVRBskFirstPersonActive() noexcept;
bool WsrVRBskHoldsBall() noexcept;
// Archery (scene 6): first person active; which of A and Z the shot needs now (true while the bow is in the player's
// hands; `grab` is the string hand's trigger or grip).
bool WsrVRArcFirstPersonActive() noexcept;
bool WsrVRArcButtons(bool grab, bool& pressA, bool& pressZ) noexcept;
// The game asks for a Nunchuk on the MotionPlus (its controller check, any scene).
bool WsrVRGameWantsNunchuk() noexcept;
// Skydiving (scene 17): the controller as the remote the game expects, relative to its wandering camera (row-major 3x3),
// and the same controller in the seat frame. False when not falling in first person.
bool WsrVROmkRemotePose(float out[9], float seat[9]) noexcept;
// Leaves only the arms of the own Mii's body, before its CALC_VIEW (scene 17, first person).
void WsrVROmkKeepArms(uint32_t scnMdlAddr) noexcept;
// Wakeboarding (scene 12), first person: the orientation of the game's remote, held sideways between the player's hands
// (false without both hands); and the rider's legs and the tow handle, posed before a model's CALC_VIEW.
bool WsrVRWkbRemotePose(float out[9]) noexcept;
void WsrVRWkbPoseModel(uint32_t scnMdlAddr) noexcept;
// The vehicle sports (scenes 5, 10, 13, 16), before a model's CALC_VIEW: samples the vehicle once a frame, leaves only the
// legs of the own rider, puts the canoe's paddle into the hands.
void WsrVRVehPoseModel(uint32_t scnMdlAddr) noexcept;
// Their Wii Remote (orientation, row-major; accelerations in g as KPAD has them). False: the controller as it is.
bool WsrVRVehRemotePose(float out[9], float acc[3], float nunchukAcc[3]) noexcept;
// Controller that plays the Wii Remote: 1 (right), 0 for a left-handed Basketball player.
int WsrVRRemoteHand() noexcept;
// Swordplay (scene 4), wrappers in wsr_vr_culling.cpp: first person on screen; the player's own model holder
// (fighter +0x64), hidden in first person; the player's fighter, with the tracked sword's swing power.
bool WsrVRSwfFirstPersonActive() noexcept;
bool WsrVRSwfHideOwnView(uint32_t view) noexcept;
// Table Tennis: the "VS" card is being drawn (it decides whether the Mii portrait cameras go to the flat screen).
void WsrVRPngNoteVsCard() noexcept;
bool WsrVRSwfIsPlayer(uint32_t fighter, float& swingPower) noexcept;
// Table Tennis 6DoF paddle hits: after the game's racket-controller pose update 0x80467E6C (its wrapper in
// wsr_vr_culling.cpp), write the tracked paddle into the player's controller (wsr_vr_table_tennis.cpp).
void WsrVRPngRacketPoseUpdated(uint32_t racketCtl) noexcept;
// Table Tennis: the player hit 0x8045E718 ran (player, ball); logging only.
// Logs the hit and, for the player's paddle, guides the outgoing velocity (r5, world) onto the far half.
void WsrVRPngPlayerHit(uint32_t player, uint32_t ball, uint32_t vel, uint32_t spin) noexcept;
// Table Tennis: our paddle contact test in place of the game's racket-ball test 0x80466420 for the player's
// racket; -1 = run the game's test, else its result (0 none, 1 swing hit, 2 still-paddle bounce).
int WsrVRPngRacketBallTest(uint32_t ctl, uint32_t prevBall, uint32_t curBall, uint32_t outContact, uint32_t outNormal,
                           uint32_t outRacketPos, uint32_t outFrame, bool fromPlayerUpdate) noexcept;

// Golf (scene 14): buttons to inject. Bit 0 = hold A (only while the club head is at the ball),
// bit 1 = hold B (first 100 ms after both hands take the club), bit 2 = recenter the remote (once).
uint32_t WsrVRGolfAddressPulse() noexcept;
// Golf virtual remote: row-major 3x3 rotation to right-multiply onto the right controller's raw aim
// orientation, so the game's remote follows the drawn two-hand club. False when not held.
bool WsrVRGolfRemoteCorrection(float out[9]) noexcept;
// Golf: true while A is ours (the hold-A step-up), so StepOpenXR keeps it from the game: at address in
// first person with the ball at rest, or while a step-up is held.
bool WsrVRGolfOwnsAButton() noexcept;

// Called at entry to nw4r::g3d::ScnMdlSimple::ScnMdlSmpl_CalcPosture (0x8018F6C0).
void WsrVRObserveScnMdlPosture(uint32_t scnMdlAddr, uint32_t parentMtxAddr) noexcept;

// Swordplay engine-level hooks:
// - 0x805F4290 Sp2::Swf::Fighter::calc (binds P1/Opponent Model, StagePos, Move, SwordCol, SwordMotion, Physics, Swords)
// - 0x80605000 Sp2::Swf::FighterStagePos::getWorldPos (replaces P1 arena pos with IRL + thumbstick + knockback pos)
// - 0x80643F08 RPGrpModelG3d::SetMtx (applies 1:1 6DoF VR hand pose to P1 active sword visual)
// - 0x80602768 Sp2::Swf::FighterSwordCol::update (applies 1:1 6DoF VR hand pose + swing velocity to P1 sword hitbox)
// - 0x805F2FC8 Sp2::Swf::Fighter::onHit (arms P1 knockback tracking when struck by opponent)
void WsrVRObserveSwfFighterCalc(uint32_t fighterAddr) noexcept;
// The game set both fighters up for a round (0x805FC268, wrapper in wsr_vr_culling.cpp), however the last one ended.
void WsrVRSwordplayRoundStart() noexcept;
void WsrVRSwordplayFight(bool on) noexcept;
void WsrVRObserveSwfStagePos(uint32_t stagePosAddr) noexcept;
void WsrVRObserveModelSetMtx(uint32_t modelWrapperAddr, uint32_t mtxAddr) noexcept;
void WsrVRObserveSwfSwordColUpdate(uint32_t swordColAddr) noexcept;
void WsrVRObserveSwfFighterHit(uint32_t defenderFighterAddr) noexcept;
// Golf address-state calc 0x803F8558 (launches happen here) and shot-state calcs 0x803F7E48 / 0x803F7FB8 (the only callers of the shot commit 0x803FA4F0 and
// the ball launch 0x80410CAC), r3 = state object. Launches the ball on a club-face contact.
void WsrVRObserveGolfShotState(uint32_t calcAddr, uint32_t stateAddr) noexcept;
// Speed Slice cut-object piece group draw (0x8061EA1C / 0x8061EABC), r3 = group.
void WsrVRObserveSpeedSliceGroupDraw(uint32_t groupAddr) noexcept;
// TEMP diagnostic: 0x8062A0A4 (unnamed, virtual) writes the Swordplay stand-Mii face atlas via
// RPGrpModel vtable +40 ReplaceTexture("box_avatar_dummy01"); gated on byte[0x807CF5F0] == 1 && *(r13 - 29992) == 2.
void WsrVRObserveSwfStandMiiAtlas(uint32_t thisAddr, uint32_t sdaBase) noexcept;

// TEMP shape-draw census (wsr_vr_culling.cpp), scene 4 only. Register is called from the
// ScnMdlSimple/ScnMdl G3dProc wrappers (guest thread) and maps each ResShp primitive display list
// of the model's ResMdl to its shape; NoteDisplayList (GX thread, GX__CallDisplayList_gx) marks a
// shape drawn; FrameEnd (GX thread, GX__CopyDisp_gx) compares the frame's drawn shapes per model.
bool WsrVRCullDiagEnabled() noexcept;
void WsrVRShapeCensusRegister(uint32_t scnObj) noexcept;
void WsrVRShapeCensusNoteDisplayList(uint32_t listAddr) noexcept;
void WsrVRShapeCensusFrameEnd() noexcept;

// Returns the active Swordplay VR rig yaw offset (radians) for KPAD alignment.
float WsrVRSwordplayYawOffset() noexcept;

// Recenters the world-locked Swordplay VR camera stance on next anchor read.
void WsrVRRecenterSwordplayRig() noexcept;
// Table Tennis: take the current head as the Mii's standing eye (Right B).
void WsrVRPngResetHeight() noexcept;
// Frisbee Dog: returns true when B/Trigger pickup should be blocked until hand reaches the dog.
bool WsrVRFldBlockPickupB() noexcept;
// Bowling: true while B must stay pressed for the game after the player let go (its Mii swings later than the hand).
bool WsrVRBowlHoldB() noexcept;
// Bowling: around the game's swing analyser 0x804E874C. The tracked hand decides when the game throws.
void WsrVRBowlSwingBefore(uint32_t swing, uint32_t& heldArg) noexcept;
void WsrVRBowlSwingAfter(uint32_t swing) noexcept;
// Bowling: the game's aiming call 0x804EA754 (100-pin flag and half lane width).
void WsrVRBowlAim(uint32_t wideLane, double halfWidth) noexcept;
void WsrVRBowlAimed(uint32_t controller) noexcept;
// Frisbee Dog: returns true while waiting for pickup and pointing at the dog, so KPAD reports a centered valid IR pointer.
bool WsrVRFldPickupAimOverride() noexcept;
// TEMP: 0 duel, 1 Speed Slice, 2 Showdown (from the Swordplay rig).
int32_t WsrVRSwordplayMode() noexcept;
// TEMP host sampling profiler of the guest (game) thread, Windows only; started once from a
// guest-thread hook in Swordplay. Off with WSR_VR_PROFILE=0.
void WsrVRStartGuestProfiler() noexcept;

} // namespace mkw::vr
