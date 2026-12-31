// SPDX-License-Identifier: GPL-3.0-or-later
//
// Table Tennis's rig, as the shared view code in wsr_vr_policy.cpp sees it. The code is in wsr_vr_table_tennis.cpp.

#pragma once

#include "vr/mkw_vr_first_person.h"
#include "vr/mkw_vr_policy.h"

#include <atomic>
#include <chrono>
#include <cstdint>

namespace mkw::vr {

inline constexpr float kPngTableHalfLen = 16.40f;
inline constexpr float kPngTableHalfWidth = 9.156f;  // table top 18.312 u wide (Common.carc, NOTES)
// Left-stick walking speed in Table Tennis only (m/s); Swordplay keeps its own 3.5 m/s.
inline constexpr float kPngWalkSpeedMps = 4.0f;

// Table Tennis (scene 11) first-person stance. Guarded by g_policy_mutex.
// Table at the origin, long axis Z, top at y = 0, grass at y = -5.95 (disc assets, NOTES "Phase 3 ·
// Table Tennis"). The player's end is the one the game camera stands behind during play (run
// base_1797530824: cam z = -64..-85, |x| < 20, P1 racket at z = -16..-38, the CPU's at z = +18..+31).
struct PngRig {
    int side = 0;  // z sign of the player's end: -1 (faces +Z) or +1 (faces -Z); 0 = not known yet
    int sideCand = 0;
    std::chrono::steady_clock::time_point sideCandSince{};
    uint32_t avatarMdl = 0u;
    detail::Vec3 avatarPos{};
    bool hasAvatar = false;
    // Locked once per scene: the player's Mii's first settled spot. The game keeps moving its Mii
    // toward the ball; the view stays here (user: "automovement disabled").
    detail::Vec3 stableRef{};
    std::chrono::steady_clock::time_point stableSince{};
    bool hasStance = false;
    detail::Vec3 stancePos{};
    float yaw = 0.0f;
    detail::Vec3 lastEyePos{};
    bool hasRigPose = false;
    float playerEyeM = 1.65f;
    bool hasPlayerEye = false;
    float originRefM = 0.0f;
    bool hasOriginRef = false;
    float eyeDropM = 0.0f;
    float upm = 7.5f;
    // Height (user, run base_1797537734: "We need to be able to update height on the fly. Sometimes
    // recentering throws things off"): heightRefM is the head's height above the floor that maps to the Mii's
    // eye; set at the first reading and again on each Right B (stand straight, press B).
    float heightRefM = 0.0f;
    bool hasHeightRef = false;
    float lastFloorHeadM = 0.0f;
    bool hasLastFloorHead = false;
    uint32_t heightLogs = 0u;
    uint32_t paddleLogs = 0u;
    // Left-stick walking (user, run base_1797531832: "The thumbstick should move the player but not into
    // the table, just in a normal boundary behind the table"): offset from stancePos, kept inside
    // PngClampWalk's box behind the player's end.
    detail::Vec3 walk{};
    std::chrono::steady_clock::time_point lastWalkTime{};
    bool hasWalkTime = false;
    uint32_t walkLogs = 0u;
    // 6DoF paddle hits (user 2026-12-17: "Make hit detection based on the 6dof paddle"). The player's racket
    // controller (ctor 0x80468FE0, vtable 0x806DA568, +8 = player) holds the racket pose the game's own
    // swept ball test 0x80466420 uses: position +0xFC, frame axes X +0x108 / Y +0x114 / Z +0x120 (previous
    // frame: +0x138 / +0x144..), in the player's frame (0x8045EAA8: x and z negated when player+0x28 != 0).
    // 0x80467E6C (wrapped) updates it each frame; our paddle is written over the game's result.
    uint32_t racketCtl = 0u;
    Mtx34 gameCtlWorld{};  // the game's racket pose this frame (world), before our write
    uint64_t gameCtlFrame = 0u;
    bool hasGameCtl = false;
    // Racket model (WS2_png_racket) from controller pose, measured from the game's own frames:
    // model world = controller world x calRel.
    Mtx34 calFirst{};
    Mtx34 calSum{};
    Mtx34 calRel{};
    uint32_t calSamples = 0u;
    bool calLocked = false;
    bool calFallback = false;
    bool hasFpSince = false;
    std::chrono::steady_clock::time_point fpSince{};
    Mtx34 lastWrittenLocal{};
    bool hasWrittenLocal = false;
    uint64_t ctlOverrideFrame = 0u;
    uint32_t ctlOverrides = 0u;
    uint32_t calLogs = 0u;
    uint32_t ctlLogs = 0u;
    uint32_t testLogs = 0u;
    uint32_t missLogs = 0u;
    uint32_t swingLogs = 0u;
    // Debug-only ball trace for the unattended harness (pngflow telemetry): last position seen by the
    // local player's racket-ball test (player's frame) and the guest frame it was read on.
    detail::Vec3 traceBall{0.0f, 0.0f, 0.0f};
    uint64_t traceBallFrame = 0u;
    uint32_t traceBallCount = 0u;
    // Debug-only harness paddle for player 2 (netplay slot 1, mirror == 1): controller pose written by the prop
    // debug.wiicompiled.pngpaddle2 (Android) / file WSR_PNGPADDLE2_FILE (desktop) on both peers.
    uint32_t dbgCtl = 0u;
    uint64_t dbgCtlFrame = 0u;
    uint32_t dbgLogs = 0u;
    // Face normal at the last paddle contact (player's frame, pointing out of the face the ball met) and the
    // guest frame it was taken on; PngGuideShot aims the player's swing shots along it.
    detail::Vec3 hitFaceN{0.0f, 0.0f, 0.0f};
    uint64_t hitFaceFrame = 0u;
    bool hitFaceSwing = false;
    float hitSpeedMps = 0.0f;  // paddle speed at that contact
    uint32_t staleLogs = 0u;
    // Netplay 2P: the remote human's racket controller (the other player's), its replicated paddle
    // pose (world frame, from the lockstep sport state) and its last paddle contact in that player's
    // frame. All zero/false in 1P, where the opponent is the CPU.
    uint32_t oppRacketCtl = 0u;
    uint64_t oppOverrideFrame = 0u;
    Mtx34 oppPaddleWorld{};
    bool hasOppPaddleWorld = false;
    float oppUpm = 0.0f;
    detail::Vec3 oppHitFaceN{0.0f, 0.0f, 0.0f};
    uint64_t oppHitFaceFrame = 0u;
    bool oppHitFaceSwing = false;
    float oppHitSpeedMps = 0.0f;
};
extern PngRig g_png;
extern std::atomic<bool> g_pngFirstPerson;
extern std::atomic<bool> g_pngHeightReset;
extern std::atomic<bool> g_png_census_reset;

void PingPongPostureCensus(uint32_t scnMdlAddr, uint32_t resMdl) noexcept;
void PngObservePosture(uint32_t scnMdlAddr, uint32_t resMdl, uint32_t parentMtxAddr) noexcept;
bool PngVsCardRecent() noexcept;  // the "VS" card was drawn in the last half second

// Debug-only game-flow telemetry for the CLI netplay test harness. Enabled with
// `debug.wiicompiled.pngflow=1` on Android or `WII_PNGFLOW=1` on desktop; writes
// <user data>/png_state.txt on flow/replay events and logs `[wsr-vr] pngflow ...`.
void PngTelemetryReset() noexcept;
void PngTelemetryFlow(uint32_t stateAddr, const char* tag, uint32_t self, uint32_t ref) noexcept;
void PngTelemetryReplay(uint32_t ref) noexcept;
bool PngTelemetryEnabled() noexcept;
struct PngTelemetryTraceBall {
    float x = 0.0f, y = 0.0f, z = 0.0f;
    unsigned long long frame = 0u;
};
void PngTelemetryReadTraceBall(PngTelemetryTraceBall& out) noexcept;
void PngTelemetryOppSnapshot(uint32_t callNo) noexcept;

}  // namespace mkw::vr
