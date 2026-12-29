// SPDX-License-Identifier: GPL-3.0-or-later
//
// Swordplay's rig, as the shared view code in wsr_vr_policy.cpp sees it. The code is in wsr_vr_swordplay.cpp.

#pragma once

#include "vr/mkw_vr_first_person.h"
#include "vr/mkw_vr_policy.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>

namespace mkw::vr {

// Lives in PolicyState (g_policy.swordplay_rig), so it is reset with it. Guarded by g_policy_mutex.
struct SwordplayRig {
    bool locked = false;
    uint32_t calmFrames = 0;
    detail::Vec3 pos{};
    float yaw = 0.0f;
    detail::Vec3 lastGameCam{};
    bool hasLastGameCam = false;
    std::chrono::steady_clock::time_point lastStepTime{};

    // Latched Swordplay engine pointers (verified from PAL RZTP01 0x805F4290 Sp2::Swf::Fighter::calc)
    uint32_t p1FighterAddr = 0;
    uint32_t p1ModelAddr = 0;
    uint32_t p1InputAddr = 0;
    uint32_t p1StagePosAddr = 0;
    uint32_t p1MoveAddr = 0;
    uint32_t p1SwordColAddr = 0;
    uint32_t p1SwordMotionAddr = 0;
    uint32_t p1PhysicsAddr = 0;
    uint32_t p1ActiveSwordAddr = 0;
    uint32_t p1Sword0Addr = 0;
    uint32_t p1Sword1Addr = 0;
    uint32_t oppFighterAddr = 0;
    uint32_t oppStagePosAddr = 0;
    // Netplay 2P: the opponent fighter's full pointers (the remote human in simultaneous Duel /
    // Speed Slice). In 1P these stay zero and the opponent remains the CPU fighter above.
    uint32_t oppModelAddr = 0;
    uint32_t oppInputAddr = 0;
    uint32_t oppMoveAddr = 0;
    uint32_t oppSwordColAddr = 0;
    uint32_t oppSwordMotionAddr = 0;
    uint32_t oppSword0Addr = 0;
    uint32_t oppSword1Addr = 0;
    uint32_t oppActiveSwordAddr = 0;
    bool hasOppVrSword = false;
    Mtx34 oppVrSwordMtx{};
    detail::Vec3 oppPrevVrSwordTip{};
    bool hasOppPrevVrSwordTip = false;
    float oppVrSwingPower = 0.0f;
    int32_t oppVrHitCooldownFrames = 0;
    // Netplay 2P: last local sword matrix/guard published by the sword-column hook, re-published
    // combined with the stage XZ by the StagePos hook (PublishLocalVrSportState replaces the whole
    // sport state, so either hook order within a frame keeps one complete packet).
    Mtx34 p1VrSwordMtx{};
    bool hasP1VrSword = false;
    uint16_t p1NetSportExtraButtons = 0;
    // Netplay 2P canonical bind latch: the first StagePos seen for each bound fighter, so the
    // local/remote assignment is made from the fighters' initial marks (Duel: z sign; Speed
    // Slice side by side: x sign) and never flips when a fighter walks across the centre.
    uint32_t netP1InitFighterAddr = 0;
    detail::Vec3 netP1InitPos{};
    bool netP1InitValid = false;
    uint32_t netOppInitFighterAddr = 0;
    detail::Vec3 netOppInitPos{};
    bool netOppInitValid = false;
    bool loggedEngineBind = false;
    bool isKnockedOff = false;
    bool wasKnockedOff = false;
    bool hasP1FallPos = false;
    detail::Vec3 p1FallPos{};
    float ringRadius = 0.0f;
    float vrSwingPower = 0.0f;
    int32_t vrHitCooldownFrames = 0;
    int32_t knockbackFrames = 0;
    uint64_t lastKnockbackFrame = 0;
    float lastWrittenX = 0.0f;
    float lastWrittenZ = 0.0f;
    bool hasLastWrittenXZ = false;
    detail::Vec3 prevVrSwordTip{};
    bool hasPrevVrSwordTip = false;
    bool loggedSwordColOverride = false;
    bool loggedHitKnockback = false;

    // Latched Mii ScnMdl nodes (used to hide P1 body/armor & fallback facing)
    uint32_t p1MdlAddr = 0;
    uint32_t oppMdlAddr = 0;
    detail::Vec3 p1Pos{};
    float p1ScaleY = 1.0f;
    bool hasP1Mii = false;
    detail::Vec3 oppPos{};
    bool hasOppMii = false;
    bool loggedMii = false;

    // Per-frame candidates accumulated during ScnMdlSmpl_CalcPosture
    uint32_t candMii1Addr = 0;
    detail::Vec3 candMii1Pos{};
    float candMii1Scale = 1.0f;
    float candMii1DistSq = 1.0e30f;

    uint32_t candMii2Addr = 0;
    detail::Vec3 candMii2Pos{};
    float candMii2DistSq = 1.0e30f;

    // VR smooth locomotion & snap-turn state anchored to initial P1 Mii origin
    detail::Vec3 walkOffset{};
    detail::Vec3 p1Origin{};
    bool hasP1Origin = false;
    float baseYaw = 0.0f;
    bool hasBaseYaw = false;
    // Speed Slice (Swordplay sub-mode): the two fighters stand side by side (P1 (-11,0,70),
    // other (11,0,70) in run base_1797127610) and face the slicing table, not each other.
    bool sideBySide = false;
    // Showdown (Swordplay sub-mode): P1 starts far from the duel ring (run base_1797155960:
    // (1378,799,-7494)) and the game walks P1 along the course, so the rig follows the game's
    // own P1 position instead of pinning it to the start mark.
    bool showdown = false;
    // Speed Slice object placement (WsrVRObserveSpeedSliceGroupDraw): the uncut object's world
    // position (piece +0x24), accepted once it has held still; the eye is placed a sword's reach
    // from it, facing it.
    // One slot per piece group seen (each fighter slices its own objects): the uncut piece's
    // last position, kept until the group splits into pieces, which is where it was cut.
    struct SsGroup {
        uint32_t addr = 0;
        detail::Vec3 lastUncutPos{};
        bool hasUncut = false;
        uint64_t lastSeen = 0;
    };
    // The other fighter's start mark, recorded with sideBySide: its cuts are mirrored onto
    // P1's side across the midline between the two marks.
    detail::Vec3 ssOppOrigin{};
    // The start facing toward the table (recorded with sideBySide); the eye stands straight
    // back from the slice spot along it.
    float ssTableYaw = 0.0f;
    std::array<SsGroup, 4> ssGroups{};
    uint64_t ssCallCounter = 0;
    detail::Vec3 ssObjectPos{};
    bool hasSsObject = false;
    bool ssAnchorDirty = false;
    detail::Vec3 ssEyeXZ{};
    bool hasSsEye = false;
    float yawOffset = 0.0f;
    bool snapTurnHeld = false;
    bool loggedSwordOverride = false;
    detail::Vec3 lastEyePos{};
    float lastYaw = 0.0f;
    float lastUnitsPerMeter = 10.0f;
    bool hasRigPose = false;
    bool thumbstickUnlocked = false;
    // Starts true so an A that is already held when the rig is (re)created (e.g. pressing A
    // to skip the replay / VS. intro between rounds) never counts as the unlocking press.
    bool prevAHeld = true;
    // Immersive first-person frames since the rig was (re)created or the round reset; in Speed
    // Slice A only counts once the new round has settled for kUnlockArmFrames.
    uint32_t unlockArmFrames = 0;
    uint32_t oppPhysicsAddr = 0;
    bool wasOppKnockedOff = false;
    // Debounced ring-out state (*(physics + 16) flickers while a fighter is in the water, which
    // previously re-fired the round reset every frame): latched after kKoEnterFrames raw
    // knocked-off frames, released (= new round) after kKoExitFrames raw clear frames.
    uint16_t p1KoFrames = 0;
    uint16_t p1ClearFrames = 0;
    uint16_t oppKoFrames = 0;
    uint16_t oppClearFrames = 0;
    // Grip tap = switch the sword to the other hand (user 2026-12-23).
    bool gripWasHeld = false;
    bool gripSwung = false;
    std::chrono::steady_clock::time_point gripDownAt{};
    // Showdown start facing: follows P1's own facing until it has settled or the player takes over.
    uint32_t sdAimFrames = 0;
    uint32_t sdAimSteady = 0;
};

extern std::atomic<int> g_swfSwordHand;  // controller holding the sword: 0 left, 1 right; kept over rounds
extern std::atomic<bool> g_swfFirstPerson;  // the last frame was shown in first person
extern std::atomic<bool> g_swfShowdown;  // the same, in Showdown
extern std::atomic<bool> g_swfDuelStageSeen;  // WS2_swf_stage* (the duel ring) is posed in this scene
extern std::atomic<bool> g_swfViewReady;  // the player's own view stands (scene-change blink)

// Called from the shared observers in scene 4: own body and stage models, and the own Mii's head (true = skip it).
void SwfObservePosture(uint32_t scnMdlAddr, uint32_t parentMtxAddr) noexcept;
bool SwfHideOwnHead(uint32_t charModelAddr) noexcept;

// Called every frame with g_policy_mutex held: Showdown's hearts and completion percent over the empty hand.
void SwfPublishHandPanelLocked() noexcept;

// Caller holds g_policy_mutex.
bool SwordplayRoundInProgressLocked() noexcept;
bool SwordplayFightRunning() noexcept;
bool SpeedSliceInitialSpot(const detail::Vec3& p1Origin, const detail::Vec3& oppOrigin, detail::Vec3& out);

}  // namespace mkw::vr
