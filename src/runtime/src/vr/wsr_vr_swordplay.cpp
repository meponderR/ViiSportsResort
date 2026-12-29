// SPDX-License-Identifier: GPL-3.0-or-later
//
// Swordplay (scene 4, duel, Speed Slice and Showdown): the fighters and their pointers, the tracked sword and its
// hitbox, walking on the ring, ring-outs, the hidden own body and the Speed Slice spot. Addresses: NOTES.md.

#include "vr/mkw_vr_policy.h"
#include "vr/mkw_vr_first_person.h"
#include "vr/openxr_driving.h"
#include "vr/openxr_wii_remote.h"
#include "vr/wsr_vr_scene.h"
#include "wsr_vr_golf.h"
#include "wsr_vr_policy_internal.h"
#include "wsr_vr_swordplay.h"

#include "netplay/wsr_netplay.h"

#include "memory.h"
#include "runtime_config.h"

#include <aurora/aurora.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <utility>

void GxDiagArmAtlasLogging() noexcept; // TEMP, gx_copy.cpp

namespace mkw::vr {

// Swordplay (scene 4).
std::atomic<int> g_swfSwordHand{1};              // controller holding the sword: 0 left, 1 right; kept over rounds
std::atomic<bool> g_swfFirstPerson{false};       // the last frame was shown in first person
std::atomic<bool> g_swfShowdown{false};          // the same, in Showdown
std::atomic<bool> g_swfDuelStageSeen{false};     // WS2_swf_stage* (the duel ring) is posed in this scene
std::atomic<bool> g_swfViewReady{false};         // the player's own view stands (scene-change blink)

namespace {

// Returns true once when a latched ring-out has stayed clear long enough to count as a new round.
inline bool UpdateRingOutLatch(bool rawKnockedOff, uint16_t& koFrames, uint16_t& clearFrames,
                               bool& latched) noexcept {
    constexpr uint16_t kKoEnterFrames = 6;
    constexpr uint16_t kKoExitFrames = 20;
    if (rawKnockedOff) {
        clearFrames = 0;
        if (koFrames < 0xFFFFu) {
            ++koFrames;
        }
        if (koFrames >= kKoEnterFrames) {
            latched = true;
        }
        return false;
    }
    koFrames = 0;
    if (clearFrames < 0xFFFFu) {
        ++clearFrames;
    }
    if (latched && clearFrames >= kKoExitFrames) {
        latched = false;
        return true;
    }
    return false;
}

// New round (the game set the fighters up again, or either recovered from a ring-out): re-lock the thumbstick until the
// "Fight" message and re-anchor P1 to the new start position. Room-scale movement is unaffected.
template <class Rig>
void ResetSwordplayRoundState(Rig& rig, const char* why) noexcept {
    rig.thumbstickUnlocked = false;
    rig.prevAHeld = true;
    rig.unlockArmFrames = 0;
    rig.hasP1Origin = false;
    rig.walkOffset = {};
    rig.hasLastWrittenXZ = false;
    rig.knockbackFrames = 0;
    rig.hasP1FallPos = false;
    rig.vrSwingPower = 0.0f;
    rig.vrHitCooldownFrames = 0;
    rig.hasPrevVrSwordTip = false;
    rig.oppVrSwingPower = 0.0f;
    rig.oppVrHitCooldownFrames = 0;
    rig.hasOppPrevVrSwordTip = false;
    rig.hasOppVrSword = false;
    rig.hasP1VrSword = false;
    rig.p1NetSportExtraButtons = 0;
    std::fprintf(stderr, "[wsr-vr] swordplay new round (%s) -> thumbstick locked until Fight\n", why);
}

bool ComputeVrSwordWorldMtx(const detail::Vec3& eyePos, float yaw, float upm, Mtx34& outSword) noexcept {
    const DrivingSnapshot driving = OpenXRReadDriving();
    const auto& hand = driving.hands[g_swfSwordHand.load(std::memory_order_relaxed) == 0 ? 0 : 1];
    if (!driving.cockpit_active || (!hand.grip_valid && !hand.aim_valid)) {
        return false;
    }

    const auto& rotSrc = hand.aim_valid ? hand.seat_from_aim : hand.seat_from_grip;
    const auto& posSrc = hand.grip_valid ? hand.seat_from_grip : hand.seat_from_aim;
    const Mtx34 seatFromHand{
        rotSrc[0], rotSrc[1], rotSrc[2], posSrc[3] * upm,
        rotSrc[4], rotSrc[5], rotSrc[6], posSrc[7] * upm,
        rotSrc[8], rotSrc[9], rotSrc[10], posSrc[11] * upm,
    };
    const float c = std::cos(yaw);
    const float s = std::sin(yaw);
    const Mtx34 vVrInv{
        c,    0.0f, s,    eyePos.x,
        0.0f, 1.0f, 0.0f, eyePos.y,
        -s,   0.0f, c,    eyePos.z,
    };
    // Maps verified WS2_swf_sword +Z blade axis onto OpenXR aim -Z (det = +1).
    constexpr Mtx34 kSwordGripFromModel{
        -1.0f, 0.0f,  0.0f, 0.0f,
         0.0f, 1.0f,  0.0f, 0.0f,
         0.0f, 0.0f, -1.0f, 0.0f,
    };
    const Mtx34 wHand = MulMtx34(vVrInv, seatFromHand);
    outSword = MulMtx34(wHand, kSwordGripFromModel);
    return true;
}

// Netplay 2P simultaneous sport rigs: every 2P branch below is gated on this, so offline 1P
// (netplay off, or fewer than two players) keeps its exact previous behaviour.
inline bool SwfNet2pActive() noexcept {
    return mkw::netplay::IsNetplayEnabled() && mkw::netplay::PlayerCount() >= 2u;
}

// One fighter's engine pointers as latched by WsrVRObserveSwfFighterCalc.
struct SwfBindAddrs {
    uint32_t fighter = 0;
    uint32_t model = 0;
    uint32_t input = 0;
    uint32_t stagePos = 0;
    uint32_t move = 0;
    uint32_t swordCol = 0;
    uint32_t swordMotion = 0;
    uint32_t physics = 0;
    uint32_t activeSword = 0;
    uint32_t sword0 = 0;
    uint32_t sword1 = 0;
};

// Caller holds g_policy_mutex. The P1 transient state is cleared whenever the local fighter
// occupant changes (mirrors the offline lower-sword rebind in WsrVRObserveSwfFighterCalc).
void SwfResetP1TransientLocked(SwordplayRig& rig) noexcept {
    rig.hasP1Origin = false;
    rig.hasLastWrittenXZ = false;
    rig.knockbackFrames = 0;
    rig.vrSwingPower = 0.0f;
    rig.vrHitCooldownFrames = 0;
    rig.hasPrevVrSwordTip = false;
    rig.hasBaseYaw = false;
    rig.loggedEngineBind = false;
}

void SwfBindLocalLocked(SwordplayRig& rig, const SwfBindAddrs& b) noexcept {
    rig.p1FighterAddr = b.fighter;
    rig.p1ModelAddr = b.model;
    rig.p1InputAddr = b.input;
    rig.p1StagePosAddr = b.stagePos;
    rig.p1MoveAddr = b.move;
    rig.p1SwordColAddr = b.swordCol;
    rig.p1SwordMotionAddr = b.swordMotion;
    rig.p1PhysicsAddr = b.physics;
    rig.p1ActiveSwordAddr = b.activeSword;
    rig.p1Sword0Addr = b.sword0;
    rig.p1Sword1Addr = b.sword1;
}

void SwfBindOppLocked(SwordplayRig& rig, const SwfBindAddrs& b) noexcept {
    rig.oppFighterAddr = b.fighter;
    rig.oppModelAddr = b.model;
    rig.oppInputAddr = b.input;
    rig.oppStagePosAddr = b.stagePos;
    rig.oppMoveAddr = b.move;
    rig.oppSwordColAddr = b.swordCol;
    rig.oppSwordMotionAddr = b.swordMotion;
    rig.oppPhysicsAddr = b.physics;
    rig.oppActiveSwordAddr = b.activeSword;
    rig.oppSword0Addr = b.sword0;
    rig.oppSword1Addr = b.sword1;
}

void SwfMoveP1ToOppLocked(SwordplayRig& rig) noexcept {
    rig.oppFighterAddr = rig.p1FighterAddr;
    rig.oppModelAddr = rig.p1ModelAddr;
    rig.oppInputAddr = rig.p1InputAddr;
    rig.oppStagePosAddr = rig.p1StagePosAddr;
    rig.oppMoveAddr = rig.p1MoveAddr;
    rig.oppSwordColAddr = rig.p1SwordColAddr;
    rig.oppSwordMotionAddr = rig.p1SwordMotionAddr;
    rig.oppPhysicsAddr = rig.p1PhysicsAddr;
    rig.oppActiveSwordAddr = rig.p1ActiveSwordAddr;
    rig.oppSword0Addr = rig.p1Sword0Addr;
    rig.oppSword1Addr = rig.p1Sword1Addr;
    rig.netOppInitFighterAddr = rig.netP1InitFighterAddr;
    rig.netOppInitPos = rig.netP1InitPos;
    rig.netOppInitValid = rig.netP1InitValid;
}

void SwfMoveOppToP1Locked(SwordplayRig& rig) noexcept {
    rig.p1FighterAddr = rig.oppFighterAddr;
    rig.p1ModelAddr = rig.oppModelAddr;
    rig.p1InputAddr = rig.oppInputAddr;
    rig.p1StagePosAddr = rig.oppStagePosAddr;
    rig.p1MoveAddr = rig.oppMoveAddr;
    rig.p1SwordColAddr = rig.oppSwordColAddr;
    rig.p1SwordMotionAddr = rig.oppSwordMotionAddr;
    rig.p1PhysicsAddr = rig.oppPhysicsAddr;
    rig.p1ActiveSwordAddr = rig.oppActiveSwordAddr;
    rig.p1Sword0Addr = rig.oppSword0Addr;
    rig.p1Sword1Addr = rig.oppSword1Addr;
    rig.netP1InitFighterAddr = rig.netOppInitFighterAddr;
    rig.netP1InitPos = rig.netOppInitPos;
    rig.netP1InitValid = rig.netOppInitValid;
}

void SwfSwapP1OppLocked(SwordplayRig& rig) noexcept {
    std::swap(rig.p1FighterAddr, rig.oppFighterAddr);
    std::swap(rig.p1ModelAddr, rig.oppModelAddr);
    std::swap(rig.p1InputAddr, rig.oppInputAddr);
    std::swap(rig.p1StagePosAddr, rig.oppStagePosAddr);
    std::swap(rig.p1MoveAddr, rig.oppMoveAddr);
    std::swap(rig.p1SwordColAddr, rig.oppSwordColAddr);
    std::swap(rig.p1SwordMotionAddr, rig.oppSwordMotionAddr);
    std::swap(rig.p1PhysicsAddr, rig.oppPhysicsAddr);
    std::swap(rig.p1ActiveSwordAddr, rig.oppActiveSwordAddr);
    std::swap(rig.p1Sword0Addr, rig.oppSword0Addr);
    std::swap(rig.p1Sword1Addr, rig.oppSword1Addr);
    std::swap(rig.netP1InitFighterAddr, rig.netOppInitFighterAddr);
    std::swap(rig.netP1InitPos, rig.netOppInitPos);
    std::swap(rig.netP1InitValid, rig.netOppInitValid);
}

}  // namespace

// A round that ends in a draw has no ring-out to recover from, so the game's own round start resets the player too.
// Speed Slice keeps its spot, and Showdown walks on from where it is.
void WsrVRSwordplayRoundStart() noexcept {
    if (g_wsrSceneId.load(std::memory_order_acquire) != 4) {
        return;
    }
    std::lock_guard<std::mutex> lock(g_policy_mutex);
    auto& rig = g_policy.swordplay_rig;
    if (!rig.showdown && !rig.sideBySide) {
        ResetSwordplayRoundState(rig, "round start");
    }
}

// From the "Fight" message to the end of the fight. Kept out of the rig, which can be wiped in the middle of a round.
static std::atomic<bool> g_swfFight{false};

void WsrVRSwordplayFight(bool on) noexcept {
    g_swfFight.store(on, std::memory_order_release);
}

bool SwordplayFightRunning() noexcept {
    return g_swfFight.load(std::memory_order_acquire);
}

float WsrVRSwordplayYawOffset() noexcept {
    std::lock_guard<std::mutex> lock(g_policy_mutex);
    return g_policy.swordplay_rig.yawOffset;
}

// 0 = duel, 1 = Speed Slice, 2 = Showdown (TEMP, for the guest profiler's sample tags). Never blocks:
// when the policy lock is busy it returns the last value read.
int32_t WsrVRSwordplayMode() noexcept {
    static std::atomic<int32_t> s_last{0};
    std::unique_lock<std::mutex> lock(g_policy_mutex, std::try_to_lock);
    if (!lock.owns_lock()) {
        return s_last.load(std::memory_order_relaxed);
    }
    const auto& rig = g_policy.swordplay_rig;
    const int32_t mode = rig.showdown ? 2 : (rig.sideBySide ? 1 : 0);
    s_last.store(mode, std::memory_order_relaxed);
    return mode;
}

void WsrVRRecenterSwordplayRig() noexcept {
    std::lock_guard<std::mutex> lock(g_policy_mutex);
    g_policy.swordplay_rig.locked = false;
    g_policy.swordplay_rig.calmFrames = 0;
    g_policy.swordplay_rig.hasLastGameCam = false;
    g_policy.swordplay_rig.walkOffset = {};
    g_policy.swordplay_rig.hasP1Origin = false;
    g_policy.swordplay_rig.hasBaseYaw = false;
    g_policy.swordplay_rig.yawOffset = 0.0f;
    g_policy.swordplay_rig.snapTurnHeld = false;
    g_policy.swordplay_rig.thumbstickUnlocked = false;
    g_policy.swordplay_rig.prevAHeld = true;
    g_policy.swordplay_rig.unlockArmFrames = 0;
    g_policy.swordplay_rig.wasOppKnockedOff = false;
    g_policy.swordplay_rig.oppPhysicsAddr = 0;
    g_policy.swordplay_rig.hasOppVrSword = false;
    g_policy.swordplay_rig.hasOppPrevVrSwordTip = false;
    g_policy.swordplay_rig.oppVrSwingPower = 0.0f;
    g_policy.swordplay_rig.oppVrHitCooldownFrames = 0;
    g_policy.swordplay_rig.hasSsObject = false;
    g_policy.swordplay_rig.hasSsEye = false;
    g_policy.swordplay_rig.ssGroups = {};
}

// Diagnostic (2026-12-12): Swordplay stage-model census. Logs every non-Mii ScnMdl the first time
// ScnMdlSmpl_CalcPosture (0x8018F6C0) sees it (ResMdl name via MDL0 header +0x48, ScnObj world
// matrix at +0x3C, ScnObj flags at +0xCC), and logs again whenever a stadium/stage model's flags or
// translation change, to find where the victory-screen stands come from and what hides them.
namespace {
struct StageModelSeen {
    uint32_t addr;
    uint32_t flags;
    float tx, ty, tz;
};
std::mutex g_stage_census_mutex;
std::array<StageModelSeen, 128> g_stage_census{};
size_t g_stage_census_count = 0;

struct NodeVisRecord {
    uint32_t resMdl;
    uint64_t lastMask[2];
};
std::array<NodeVisRecord, 16> g_node_vis{};
uint32_t g_node_vis_logs = 0;
uint32_t g_flag_logs = 0;

// ResMdl node group (MDL0 v11 section 1 at ResMdl + 0x14, verified with the WS2_common_island /
// WS2_swf_stadium brres parses): entries are 16 bytes from group + 8 (entry 0 = root), data
// offset at entry + 12 relative to the group; ResNodeData flags at +0x14, FLAG_VISIBLE = 0x100
// (refs/ogws res/g3d_resnode.h). Logs per-node visibility changes (up to 128 nodes) together with
// the hidden node names, so view-dependent hiding of island areas / stadium sections can be mapped.
// (Forcing nodes visible was removed: Wuhu Island has variant chunks that overlapped.)
void LogNodeVisibility(uint32_t resMdl, const char* name) noexcept {
    if (Memory::Read32(resMdl + 8u) != 11u) {
        return;
    }
    const int32_t nodeSec = static_cast<int32_t>(Memory::Read32(resMdl + 0x14u));
    if (nodeSec <= 0) {
        return;
    }
    const uint32_t group = resMdl + static_cast<uint32_t>(nodeSec);
    const uint32_t count = Memory::Read32(group + 4u);
    if (count == 0u || count > 128u || !Memory::Contains(group, 24u + count * 16u)) {
        return;
    }
    uint64_t mask[2] = {0ull, 0ull};
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t entry = group + 8u + (i + 1u) * 16u;
        const uint32_t dataOff = Memory::Read32(entry + 12u);
        if (dataOff != 0u && Memory::Contains(group + dataOff + 0x14u, 4u) &&
            (Memory::Read32(group + dataOff + 0x14u) & 0x100u) != 0u) {
            mask[i / 64u] |= (1ull << (i % 64u));
        }
    }
    NodeVisRecord* rec = nullptr;
    for (auto& r : g_node_vis) {
        if (r.resMdl == resMdl) { rec = &r; break; }
    }
    if (rec == nullptr) {
        for (auto& r : g_node_vis) {
            if (r.resMdl == 0u) { r = {resMdl, {~0ull, ~0ull}}; rec = &r; break; }
        }
    }
    if (rec == nullptr || (mask[0] == rec->lastMask[0] && mask[1] == rec->lastMask[1])) {
        return;
    }
    rec->lastMask[0] = mask[0];
    rec->lastMask[1] = mask[1];
    if (g_node_vis_logs >= 300u) {
        return;
    }
    ++g_node_vis_logs;
    char hidden[640];
    size_t used = 0;
    hidden[0] = '\0';
    for (uint32_t i = 0; i < count && used + 40u < sizeof(hidden); ++i) {
        if ((mask[i / 64u] & (1ull << (i % 64u))) != 0u) {
            continue;
        }
        const uint32_t entry = group + 8u + (i + 1u) * 16u;
        const uint32_t nameOff = Memory::Read32(entry + 8u);
        used += static_cast<size_t>(std::snprintf(hidden + used, sizeof(hidden) - used, "%s", used ? "," : ""));
        for (uint32_t c = 0; c < 32u && used + 2u < sizeof(hidden); ++c) {
            const uint8_t ch = Memory::Read8(group + nameOff + c);
            if (ch < 0x20u || ch > 0x7Eu) {
                break;
            }
            hidden[used++] = static_cast<char>(ch);
        }
        hidden[used] = '\0';
    }
    std::fprintf(stderr, "[wsr-vr] node-vis %s nodes=%u mask=0x%016llX%016llX hidden=[%s]\n", name, count,
                 static_cast<unsigned long long>(mask[1]), static_cast<unsigned long long>(mask[0]), hidden);
}

void CensusStageModel(uint32_t scnMdlAddr, uint32_t resMdl) noexcept {
    if (!Memory::Contains(scnMdlAddr + 0x3Cu, 48u) || !Memory::Contains(scnMdlAddr + 0xCCu, 4u)) {
        return;
    }
    char name[48];
    ReadResMdlName(resMdl, name, sizeof(name));
    if (std::strncmp(name, "WS2_swf_stage", 13) == 0) {
        g_swfDuelStageSeen.store(true, std::memory_order_relaxed);
    }
    float m[12];
    for (uint32_t i = 0; i < 12u; ++i) {
        m[i] = Memory::ReadFloat32(scnMdlAddr + 0x3Cu + i * 4u);
    }
    const uint32_t flags = Memory::Read32(scnMdlAddr + 0xCCu);
    const bool tracked = std::strstr(name, "stadium") != nullptr || std::strstr(name, "stage") != nullptr;
    std::lock_guard<std::mutex> lock(g_stage_census_mutex);
    if (std::strncmp(name, "WS2_common_island", 17) == 0 || std::strcmp(name, "WS2_swf_stadium") == 0) {
        LogNodeVisibility(resMdl, name);
    }
    StageModelSeen* rec = nullptr;
    for (size_t i = 0; i < g_stage_census_count; ++i) {
        if (g_stage_census[i].addr == scnMdlAddr) {
            rec = &g_stage_census[i];
            break;
        }
    }
    const char* why = nullptr;
    if (rec == nullptr) {
        if (g_stage_census_count >= g_stage_census.size()) {
            return;
        }
        rec = &g_stage_census[g_stage_census_count++];
        rec->addr = scnMdlAddr;
        why = "new";
    } else if (((rec->flags ^ flags) & 0xFFu) != 0u && g_flag_logs < 300u) {
        ++g_flag_logs;
        why = "draw-flags";
    } else if (tracked && (rec->flags != flags || std::fabs(rec->tx - m[3]) > 0.5f ||
                           std::fabs(rec->ty - m[7]) > 0.5f || std::fabs(rec->tz - m[11]) > 0.5f)) {
        why = "changed";
    }
    rec->flags = flags;
    rec->tx = m[3];
    rec->ty = m[7];
    rec->tz = m[11];
    if (why != nullptr) {
        std::fprintf(stderr,
                     "[wsr-vr] stage-census %s mdl=0x%08X name=%s flags=0x%08X "
                     "row0=(%.3f,%.3f,%.3f,%.1f) row1=(%.3f,%.3f,%.3f,%.1f) row2=(%.3f,%.3f,%.3f,%.1f)\n",
                     why, scnMdlAddr, name[0] ? name : "?", flags, m[0], m[1], m[2], m[3], m[4], m[5],
                     m[6], m[7], m[8], m[9], m[10], m[11]);
    }
}

}  // namespace

void SwfObservePosture(uint32_t scnMdlAddr, uint32_t parentMtxAddr) noexcept {
    const uint32_t resMdl = Memory::Read32(scnMdlAddr + 0xE8u);
    if (resMdl == 0 || !Memory::Contains(resMdl, 0x80u) || Memory::Read32(resMdl) != 0x4D444C30u) {
        return;
    }
    {
        const float bMinY = Memory::ReadFloat32(resMdl + 0x6Cu);
        const float bMaxY = Memory::ReadFloat32(resMdl + 0x78u);
        const float h = std::fabs(bMaxY - bMinY);
        if (!(h >= 1.55f && h <= 1.75f)) {
            CensusStageModel(scnMdlAddr, resMdl);
        }
    }
    const float minY = Memory::ReadFloat32(resMdl + 0x6Cu);
    const float maxY = Memory::ReadFloat32(resMdl + 0x78u);
    const float bboxH = std::fabs(maxY - minY);
    const bool isMii = (bboxH >= 1.55f && bboxH <= 1.75f);
    if (!isMii) {
        return;
    }

    Mtx34 localMtx{};
    for (uint32_t i = 0; i < 12u; ++i) {
        localMtx[i] = Memory::ReadFloat32(scnMdlAddr + 0x0Cu + i * 4u);
    }
    Mtx34 worldMtx = localMtx;
    if (parentMtxAddr != 0 && Memory::Contains(parentMtxAddr, 48u)) {
        Mtx34 pMtx{};
        for (uint32_t i = 0; i < 12u; ++i) {
            pMtx[i] = Memory::ReadFloat32(parentMtxAddr + i * 4u);
        }
        worldMtx = MulMtx34(pMtx, localMtx);
    }

    detail::Vec3 pos{worldMtx[3], worldMtx[7], worldMtx[11]};
    float posSq = pos.x * pos.x + pos.y * pos.y + pos.z * pos.z;
    if (posSq < 1.0e-4f) {
        const uint32_t worldMtxArr = Memory::Read32(scnMdlAddr + 0xECu);
        if (worldMtxArr != 0 && Memory::Contains(worldMtxArr, 48u)) {
            for (uint32_t i = 0; i < 12u; ++i) {
                worldMtx[i] = Memory::ReadFloat32(worldMtxArr + i * 4u);
            }
            pos = {worldMtx[3], worldMtx[7], worldMtx[11]};
            posSq = pos.x * pos.x + pos.y * pos.y + pos.z * pos.z;
        }
    }

    const float scaleY = std::sqrt(worldMtx[1] * worldMtx[1] + worldMtx[5] * worldMtx[5] + worldMtx[9] * worldMtx[9]);
    if (!detail::IsFiniteFloat(&pos.x) || !detail::IsFiniteFloat(&pos.y) || !detail::IsFiniteFloat(&pos.z) ||
        !detail::IsFiniteFloat(&scaleY) || scaleY < 0.1f || posSq < 1.0e-4f) {
        return;
    }
    if (posSq > 500.0f * 500.0f) {
        // Showdown's course is far from the origin: only P1's own body, which stands exactly on P1 (enemies stay
        // further off than 3 u).
        static uint32_t s_ownBody = 0u;  // body whose draw was switched off here
        bool own = false;
        {
            std::lock_guard<std::mutex> lock(g_policy_mutex);
            const auto& rig = g_policy.swordplay_rig;
            const float dx = pos.x - rig.p1Pos.x, dz = pos.z - rig.p1Pos.z;
            own = rig.showdown && rig.hasP1Mii && dx * dx + dz * dz < 3.0f * 3.0f &&
                  std::fabs(pos.y - rig.p1Pos.y) < 6.0f && g_policy.camera_mode == CameraMode::FirstPerson &&
                  SelectPresentation(g_policy) == VRPresentationMode::ImmersiveRace;
        }
        constexpr uint32_t kNoDraw = (1u << 5) | (1u << 6);
        const uint32_t flags = Memory::Read32(scnMdlAddr + 0xCCu);
        if (own && (s_ownBody == 0u || s_ownBody == scnMdlAddr)) {
            if (s_ownBody == 0u) {
                std::fprintf(stderr, "[wsr-vr] showdown own body 0x%08X hidden at (%.1f,%.1f,%.1f)\n", scnMdlAddr, pos.x,
                             pos.y, pos.z);
            }
            s_ownBody = scnMdlAddr;
            Memory::Write32(scnMdlAddr + 0xCCu, flags | kNoDraw);
        } else if (s_ownBody == scnMdlAddr) {
            s_ownBody = 0u;
            Memory::Write32(scnMdlAddr + 0xCCu, flags & ~kNoDraw);
        }
        return;
    }

    bool hideBody = false;
    bool unhideBody = false;
    bool writeHeldDisc = false;
    Mtx34 heldDiscWorld{};
    {
        std::lock_guard<std::mutex> lock(g_policy_mutex);
        auto& rig = g_policy.swordplay_rig;
        if (!rig.hasP1Mii) {
            if (g_policy.last_scene_view_valid) {
                const Mtx34& v = g_policy.last_scene_view;
                const float tx = v[3], ty = v[7], tz = v[11];
                const float cx = -(v[0] * tx + v[4] * ty + v[8] * tz);
                const float cy = -(v[1] * tx + v[5] * ty + v[9] * tz);
                const float cz = -(v[2] * tx + v[6] * ty + v[10] * tz);
                const float dx = pos.x - cx, dy = pos.y - cy, dz = pos.z - cz;
                const float dSq = dx * dx + dy * dy + dz * dz;
                if (dSq < rig.candMii1DistSq) {
                    if (rig.candMii1Addr != 0 && rig.candMii1Addr != scnMdlAddr) {
                        const float sepX = rig.candMii1Pos.x - pos.x, sepZ = rig.candMii1Pos.z - pos.z;
                        if (sepX * sepX + sepZ * sepZ > 4.0f * scaleY * scaleY &&
                            rig.candMii1DistSq < rig.candMii2DistSq) {
                            rig.candMii2Addr = rig.candMii1Addr;
                            rig.candMii2Pos = rig.candMii1Pos;
                            rig.candMii2DistSq = rig.candMii1DistSq;
                        }
                    }
                    rig.candMii1Addr = scnMdlAddr;
                    rig.candMii1Pos = pos;
                    rig.candMii1Scale = scaleY;
                    rig.candMii1DistSq = dSq;
                } else if (scnMdlAddr != rig.candMii1Addr && dSq < rig.candMii2DistSq) {
                    const float sepX = pos.x - rig.candMii1Pos.x, sepZ = pos.z - rig.candMii1Pos.z;
                    if (sepX * sepX + sepZ * sepZ > 4.0f * scaleY * scaleY) {
                        rig.candMii2Addr = scnMdlAddr;
                        rig.candMii2Pos = pos;
                        rig.candMii2DistSq = dSq;
                    }
                }
            }
        } else {
            if (scnMdlAddr == rig.p1MdlAddr) {
                rig.p1Pos = pos;
                rig.p1ScaleY = scaleY;
            } else if (rig.oppMdlAddr != 0 && scnMdlAddr == rig.oppMdlAddr) {
                rig.oppPos = pos;
                rig.hasOppMii = true;
            } else if (!rig.hasOppMii && scnMdlAddr != rig.p1MdlAddr) {
                const float sepX = pos.x - rig.p1Pos.x, sepZ = pos.z - rig.p1Pos.z;
                const float dSq = sepX * sepX + sepZ * sepZ;
                if (dSq > 4.0f * scaleY * scaleY && dSq < rig.candMii2DistSq) {
                    rig.candMii2Addr = scnMdlAddr;
                    rig.candMii2Pos = pos;
                    rig.candMii2DistSq = dSq;
                }
            }
        }

        if (rig.hasP1Mii && scnMdlAddr != rig.oppMdlAddr) {
            const float sepX = pos.x - rig.p1Pos.x, sepZ = pos.z - rig.p1Pos.z;
            const float d1Sq = sepX * sepX + sepZ * sepZ;
            // Also measure from the VR eye: while P1 is knocked off the eye follows the fall physics
            // (physics + 528..536) but p1Pos keeps the stage position, so the falling body was never
            // hidden and the camera sat inside it.
            float dEyeSq = 1.0e30f;
            if (rig.hasRigPose) {
                const float ex = pos.x - rig.lastEyePos.x, ez = pos.z - rig.lastEyePos.z;
                dEyeSq = ex * ex + ez * ez;
            }
            const float dNearSq = std::min(d1Sq, dEyeSq);
            bool closerToOpp = false;
            if (rig.hasOppMii) {
                const float ox = pos.x - rig.oppPos.x, oz = pos.z - rig.oppPos.z;
                closerToOpp = (ox * ox + oz * oz) <= dNearSq;
            }
            const bool isP1Submesh =
                (scnMdlAddr == rig.p1MdlAddr) || (!closerToOpp && (d1Sq < (12.0f * 12.0f) || dEyeSq < (10.0f * 10.0f)));
            if (g_policy.pass_dump_frames > 0u && g_policy.pass_dump_lines < 2000u) {
                // TEMP: which Mii models are posed near P1 / the eye during ring-outs, and are they hidden.
                ++g_policy.pass_dump_lines;
                std::fprintf(stderr,
                             "[wsr-vr] mii f=%llu mdl=0x%08X pos=(%.2f,%.2f,%.2f) dP1=%.2f dEye=%.2f closerToOpp=%d p1=%d flags=0x%08X\n",
                             static_cast<unsigned long long>(g_policy.guest_frame_counter), scnMdlAddr, pos.x, pos.y,
                             pos.z, std::sqrt(d1Sq), dEyeSq < 1.0e29f ? std::sqrt(dEyeSq) : -1.0f, closerToOpp ? 1 : 0,
                             isP1Submesh ? 1 : 0, Memory::Read32(scnMdlAddr + 0xCCu));
            }
            if (isP1Submesh) {
                if (g_policy.camera_mode == CameraMode::FirstPerson &&
                    SelectPresentation(g_policy) == VRPresentationMode::ImmersiveRace) {
                    hideBody = true;
                } else {
                    unhideBody = true;
                }
            }
        }
    }

    if (hideBody || unhideBody) {
        constexpr uint32_t kDisableDrawMask = (1u << 5) | (1u << 6);
        uint32_t flags = Memory::Read32(scnMdlAddr + 0xCCu);
        if (hideBody) {
            flags |= kDisableDrawMask;
        } else {
            flags &= ~kDisableDrawMask;
        }
        Memory::Write32(scnMdlAddr + 0xCCu, flags);
    }
}

void WsrVRObserveSwfFighterCalc(uint32_t fighterAddr) noexcept {
    const int32_t sceneId = g_wsrSceneId.load(std::memory_order_acquire);
    if (sceneId != 4 || fighterAddr == 0 || !Memory::Contains(fighterAddr, 0x88u)) {
        return;
    }
    const uint32_t modelAddr = Memory::Read32(fighterAddr + 100u);
    const uint32_t inputAddr = Memory::Read32(fighterAddr + 104u);
    const uint32_t stagePosAddr = Memory::Read32(fighterAddr + 108u);
    const uint32_t moveAddr = Memory::Read32(fighterAddr + 112u);
    const uint32_t swordColAddr = Memory::Read32(fighterAddr + 116u);
    const uint32_t swordMotionAddr = Memory::Read32(fighterAddr + 120u);
    const uint32_t physicsAddr = Memory::Read32(fighterAddr + 128u);
    if (modelAddr == 0 || !Memory::Contains(modelAddr, 212u)) {
        return;
    }

    const uint32_t sword0Addr = Memory::Read32(modelAddr + 68u);

    std::lock_guard<std::mutex> lock(g_policy_mutex);
    auto& rig = g_policy.swordplay_rig;
    const bool isLowerSword = (sword0Addr != 0u && rig.p1Sword0Addr != 0u)
                                  ? (sword0Addr < rig.p1Sword0Addr)
                                  : (fighterAddr > rig.p1FighterAddr);
    // Netplay 2P: bind by canonical slot from the initial StagePos (the netP1InitPos/netOppInitPos
    // latch in the rig): Duel slot 0 starts at stagePos.z < 0 and slot 1 at z > 0; Speed Slice
    // (side by side) slot 0 starts at stagePos.x < 0 and slot 1 at x > 0. The fighter whose
    // canonical slot is the local player becomes p1*; the other becomes opp* with its full pointer
    // set. Memory address order (the offline rule below) cannot make that mapping: the two
    // instances allocate the fighters in opposite order. Showdown keeps the offline rule.
    const bool net2p = SwfNet2pActive() && !rig.showdown && stagePosAddr != 0u &&
                       Memory::Contains(stagePosAddr + 12u, 12u);
    if (net2p) {
        const SwfBindAddrs bind{fighterAddr, modelAddr, inputAddr, stagePosAddr, moveAddr, swordColAddr,
                                swordMotionAddr, physicsAddr, Memory::Read32(modelAddr + 64u), sword0Addr,
                                Memory::Read32(modelAddr + 72u)};
        const detail::Vec3 stagePosNow{Memory::ReadFloat32(stagePosAddr + 12u),
                                       Memory::ReadFloat32(stagePosAddr + 16u),
                                       Memory::ReadFloat32(stagePosAddr + 20u)};
        const uint32_t localIdx = mkw::netplay::LocalPlayerIndex();
        const bool isP1 = rig.p1FighterAddr != 0u && fighterAddr == rig.p1FighterAddr;
        const bool isOpp = rig.oppFighterAddr != 0u && fighterAddr == rig.oppFighterAddr;
        if (isP1 && (!rig.netP1InitValid || rig.netP1InitFighterAddr != fighterAddr)) {
            rig.netP1InitFighterAddr = fighterAddr;
            rig.netP1InitPos = stagePosNow;
            rig.netP1InitValid = true;
        }
        if (isOpp && (!rig.netOppInitValid || rig.netOppInitFighterAddr != fighterAddr)) {
            rig.netOppInitFighterAddr = fighterAddr;
            rig.netOppInitPos = stagePosNow;
            rig.netOppInitValid = true;
        }
        const detail::Vec3 myInit = isP1 ? rig.netP1InitPos : (isOpp ? rig.netOppInitPos : stagePosNow);
        // Axis: the recorded initial pair decides side by side (|dz| < 4 and |dx| > 8, the same
        // geometry the policy rig uses); until both marks are recorded, rig.sideBySide decides.
        bool useX = rig.sideBySide;
        if (rig.netP1InitValid && rig.netOppInitValid) {
            const float dx = rig.netP1InitPos.x - rig.netOppInitPos.x;
            const float dz = rig.netP1InitPos.z - rig.netOppInitPos.z;
            useX = std::fabs(dz) < 4.0f && std::fabs(dx) > 8.0f;
        }
        const float along = useX ? myInit.x : myInit.z;
        const float across = useX ? myInit.z : myInit.x;
        const uint32_t mySlot = along < 0.0f ? 0u : (along > 0.0f ? 1u : (across < 0.0f ? 0u : 1u));
        const bool wantLocal = mySlot == localIdx;
        if ((isP1 && wantLocal) || (isOpp && !wantLocal)) {
            if (wantLocal) {
                SwfBindLocalLocked(rig, bind);
            } else {
                SwfBindOppLocked(rig, bind);
            }
        } else if (isP1 || isOpp) {
            // Bound to the wrong slot (the pair axis only became known once both initial marks were
            // recorded): swap the slots, then refresh this fighter's pointers in its own slot.
            if (rig.hasP1Origin) {
                rig.oppPos = rig.p1Origin;
                rig.hasOppMii = true;
            }
            SwfSwapP1OppLocked(rig);
            SwfResetP1TransientLocked(rig);
            if (wantLocal) {
                SwfBindLocalLocked(rig, bind);
            } else {
                SwfBindOppLocked(rig, bind);
            }
        } else if (wantLocal) {
            if (rig.p1FighterAddr != 0u) {
                if (rig.hasP1Origin) {
                    rig.oppPos = rig.p1Origin;
                    rig.hasOppMii = true;
                }
                SwfMoveP1ToOppLocked(rig);
            }
            SwfResetP1TransientLocked(rig);
            SwfBindLocalLocked(rig, bind);
            rig.netP1InitFighterAddr = fighterAddr;
            rig.netP1InitPos = stagePosNow;
            rig.netP1InitValid = true;
        } else {
            if (rig.oppFighterAddr != 0u) {
                SwfMoveOppToP1Locked(rig);
                SwfResetP1TransientLocked(rig);
            }
            SwfBindOppLocked(rig, bind);
            rig.netOppInitFighterAddr = fighterAddr;
            rig.netOppInitPos = stagePosNow;
            rig.netOppInitValid = true;
        }
    } else if (rig.p1FighterAddr == 0u) {
        rig.p1FighterAddr = fighterAddr;
        rig.p1ModelAddr = modelAddr;
        rig.p1InputAddr = inputAddr;
        rig.p1StagePosAddr = stagePosAddr;
        rig.p1MoveAddr = moveAddr;
        rig.p1SwordColAddr = swordColAddr;
        rig.p1SwordMotionAddr = swordMotionAddr;
        rig.p1PhysicsAddr = physicsAddr;
        rig.p1ActiveSwordAddr = Memory::Read32(modelAddr + 64u);
        rig.p1Sword0Addr = sword0Addr;
        rig.p1Sword1Addr = Memory::Read32(modelAddr + 72u);
        rig.hasP1Origin = false;
        rig.hasLastWrittenXZ = false;
        rig.knockbackFrames = 0;
        rig.vrSwingPower = 0.0f;
        rig.vrHitCooldownFrames = 0;
        rig.hasPrevVrSwordTip = false;
    } else if (fighterAddr == rig.p1FighterAddr) {
        rig.p1InputAddr = inputAddr;
        rig.p1MoveAddr = moveAddr;
        rig.p1SwordColAddr = swordColAddr;
        rig.p1SwordMotionAddr = swordMotionAddr;
        rig.p1PhysicsAddr = physicsAddr;
        rig.p1ActiveSwordAddr = Memory::Read32(modelAddr + 64u);
    } else if (isLowerSword) {
        rig.oppFighterAddr = rig.p1FighterAddr;
        rig.oppStagePosAddr = rig.p1StagePosAddr;
        if (rig.hasP1Origin) {
            rig.oppPos = rig.p1Origin;
            rig.hasOppMii = true;
        }
        rig.p1FighterAddr = fighterAddr;
        rig.p1ModelAddr = modelAddr;
        rig.p1InputAddr = inputAddr;
        rig.p1StagePosAddr = stagePosAddr;
        rig.p1MoveAddr = moveAddr;
        rig.p1SwordColAddr = swordColAddr;
        rig.p1SwordMotionAddr = swordMotionAddr;
        rig.p1PhysicsAddr = physicsAddr;
        rig.p1ActiveSwordAddr = Memory::Read32(modelAddr + 64u);
        rig.p1Sword0Addr = sword0Addr;
        rig.p1Sword1Addr = Memory::Read32(modelAddr + 72u);
        rig.hasP1Origin = false;
        rig.hasLastWrittenXZ = false;
        rig.knockbackFrames = 0;
        rig.vrSwingPower = 0.0f;
        rig.vrHitCooldownFrames = 0;
        rig.hasPrevVrSwordTip = false;
        rig.hasBaseYaw = false;
        rig.loggedEngineBind = false;
    } else if (rig.oppFighterAddr == 0u || fighterAddr == rig.oppFighterAddr) {
        rig.oppFighterAddr = fighterAddr;
        rig.oppStagePosAddr = stagePosAddr;
        rig.oppPhysicsAddr = physicsAddr;
    }

    if (fighterAddr != rig.p1FighterAddr && fighterAddr == rig.oppFighterAddr) {
        rig.oppPhysicsAddr = physicsAddr;
        const bool oppKnockedOff =
            (physicsAddr != 0u && Memory::Contains(physicsAddr + 16u, 4u) &&
             Memory::Read32(physicsAddr + 16u) != 0u);
        if (UpdateRingOutLatch(oppKnockedOff, rig.oppKoFrames, rig.oppClearFrames,
                               rig.wasOppKnockedOff) &&
            !rig.showdown) {
            // Showdown: enemies are knocked off all the time; that is progress, not a new round
            // (resetting here re-anchored P1 to the Showdown start mark -> fell through the bridge).
            ResetSwordplayRoundState(rig, "opponent recovered from ring-out");
        }
    }

    if (fighterAddr == rig.p1FighterAddr) {
        if (moveAddr != 0u && Memory::Contains(moveAddr + 168u, 4u)) {
            const float r = Memory::ReadFloat32(moveAddr + 168u);
            if (detail::IsFiniteFloat(&r) && r > 20.0f && r < 300.0f) {
                rig.ringRadius = r;
            }
        }
        const bool knockedOff =
            (physicsAddr != 0u && Memory::Contains(physicsAddr + 16u, 4u) &&
             Memory::Read32(physicsAddr + 16u) != 0u);
        const bool wasLatched = rig.isKnockedOff;
        const bool p1Recovered =
            UpdateRingOutLatch(knockedOff, rig.p1KoFrames, rig.p1ClearFrames, rig.isKnockedOff);
        if (rig.isKnockedOff && !wasLatched &&
            SelectPresentation(g_policy) == VRPresentationMode::ImmersiveRace) {
            std::fprintf(stderr, "[wsr-vr] swordplay P1 knocked off ring! following fall physics\n");
        }
        if (p1Recovered) {
            ResetSwordplayRoundState(rig, "P1 recovered from ring-out");
        }
        if (knockedOff) {
            if (Memory::Contains(physicsAddr + 528u, 12u)) {
                const detail::Vec3 fp{
                    Memory::ReadFloat32(physicsAddr + 528u),
                    Memory::ReadFloat32(physicsAddr + 532u),
                    Memory::ReadFloat32(physicsAddr + 536u),
                };
                if (detail::IsFiniteFloat(&fp.x) && detail::IsFiniteFloat(&fp.y) &&
                    detail::IsFiniteFloat(&fp.z)) {
                    rig.p1FallPos = fp;
                    rig.hasP1FallPos = true;
                }
            }
        }
    }

    if (SelectPresentation(g_policy) == VRPresentationMode::ImmersiveRace &&
        !rig.loggedEngineBind && rig.p1Sword0Addr != 0u) {
        rig.loggedEngineBind = true;
        std::fprintf(stderr,
                     "[wsr-vr] swordplay P1 Fighter=0x%08X Model=0x%08X StagePos=0x%08X Move=0x%08X Col=0x%08X Mot=0x%08X Phys=0x%08X Swords=(0x%08X,0x%08X,active=0x%08X) OppFighter=0x%08X\n",
                     rig.p1FighterAddr, rig.p1ModelAddr, rig.p1StagePosAddr, rig.p1MoveAddr,
                     rig.p1SwordColAddr, rig.p1SwordMotionAddr, rig.p1PhysicsAddr,
                     rig.p1Sword0Addr, rig.p1Sword1Addr, rig.p1ActiveSwordAddr, rig.oppFighterAddr);
    }
}

// Showdown's hand panel: Aurora draws the tagged hearts and percent (WsrGolfLytPaneDraw_801976b0) on the wrist panel's
// quad, over the hand without the sword.
void SwfPublishHandPanelLocked() noexcept {
    static bool s_on = false, s_shown = false;
    const bool on = g_swfShowdown.load(std::memory_order_relaxed);
    if (on != s_on) {
        s_on = on;
        // Layout units: three 36-unit hearts, and the percent's text line.
        constexpr float kLines[4] = {136.0f, 44.0f, 208.0f, 56.0f};
        aurora_set_stereo_watch_lines(on ? kLines : nullptr);
    }
    bool shown = false;
    if (on) {
        const DrivingSnapshot d = OpenXRReadDriving();
        const int hand = g_swfSwordHand.load(std::memory_order_relaxed) == 0 ? 1 : 0;
        float pose[12];
        if (d.cockpit_active && d.hands[hand].grip_valid && WristPanelPose(d, hand, pose)) {
            aurora_set_stereo_watch_quad(pose, 0.05f);  // 10 cm across
            shown = true;
        }
    }
    if (!shown && s_shown) {
        aurora_set_stereo_watch_quad(nullptr, 0.0f);
    }
    if (shown != s_shown) {
        std::fprintf(stderr, "[wsr-vr] showdown hand panel %s\n", shown ? "shown" : "hidden");
    }
    s_shown = shown;
}

bool WsrVRSwfFirstPersonActive() noexcept {
    return g_wsrSceneId.load(std::memory_order_acquire) == 4 && g_swfFirstPerson.load(std::memory_order_relaxed);
}
// Swordplay: `view` (fighter +0x64) is the player's own and must not be drawn.
bool WsrVRSwfHideOwnView(uint32_t view) noexcept {
    if (view == 0u || !WsrVRSwfFirstPersonActive()) {
        return false;
    }
    std::lock_guard<std::mutex> lock(g_policy_mutex);
    return g_policy.swordplay_rig.p1ModelAddr == view;
}
// Swordplay: `fighter` is the player in first person with a tracked sword. swingPower: the sword's own speed measure.
bool WsrVRSwfIsPlayer(uint32_t fighter, float& swingPower) noexcept {
    if (fighter == 0u || !WsrVRSwfFirstPersonActive()) {
        return false;
    }
    std::lock_guard<std::mutex> lock(g_policy_mutex);
    const auto& rig = g_policy.swordplay_rig;
    swingPower = rig.vrSwingPower;
    return rig.p1FighterAddr == fighter && rig.hasRigPose && !rig.sideBySide && rig.hasPrevVrSwordTip;
}
// Swordplay netplay 2P: `fighter` is the remote human (the other canonical slot), with its tracked
// sword's swing power, mirrored from the local check above. Always false offline.
bool WsrVRSwfIsRemoteHuman(uint32_t fighter, float& swingPower) noexcept {
    swingPower = 0.0f;
    if (fighter == 0u || !SwfNet2pActive() || !WsrVRSwfFirstPersonActive()) {
        return false;
    }
    std::lock_guard<std::mutex> lock(g_policy_mutex);
    const auto& rig = g_policy.swordplay_rig;
    swingPower = rig.oppVrSwingPower;
    return rig.oppFighterAddr == fighter && rig.hasRigPose && !rig.sideBySide && rig.hasOppVrSword &&
           rig.hasOppPrevVrSwordTip;
}

void WsrVRObserveSwfStandMiiAtlas(uint32_t thisAddr, uint32_t sdaBase) noexcept {
    // TEMP diagnostic. Gate values read exactly as func_8062A0A4 does: byte at 0x807CF5F0
    // (0x807D0000 - 2576) must be 1 and the word at r13 - 29992 must be 2.
    static std::atomic<uint32_t> s_logs{0};
    static std::atomic<uint32_t> s_lastGate{0xFFFFFFFFu};
    const uint32_t flag = Memory::Read8(0x807CF5F0u);
    const uint32_t pass = Memory::Read32(sdaBase - 29992u);
    const uint32_t gate = (flag << 16) | (pass & 0xFFFFu);
    if (s_lastGate.exchange(gate) == gate && s_logs.load() >= 5u) {
        return;
    }
    if (s_logs.fetch_add(1) >= 40u) {
        return;
    }
    const uint32_t cap = Memory::Contains(thisAddr + 112u, 4u) ? Memory::Read32(thisAddr + 112u) : 0u;
    const uint32_t mdl = Memory::Contains(thisAddr + 104u, 4u) ? Memory::Read32(thisAddr + 104u) : 0u;
    static std::atomic<bool> s_scanPending{false};
    if (flag == 1u && pass == 2u) {
        GxDiagArmAtlasLogging();
        s_scanPending.store(true);
    } else if (s_scanPending.exchange(false)) {
        // TEMP: the write copied the faces into a 512x256 RGB5A3 buffer (0x80E2E420 in run
        // base_1797123395) yet every stand draw still binds the brres placeholder. Find every GXTexObj
        // (SDK layout: word2 = (w-1) | (h-1) << 10 | fmt << 20, word3 = phys >> 5) that now points at
        // a 512x256 RGB5A3 image, so we can see where ReplaceTexture wrote and which one the draws use.
        const uint32_t wantWord2 = 511u | (255u << 10) | (5u << 20);
        uint32_t hits = 0;
        const uint32_t ranges[2][2] = {{0x80000000u, 0x81800000u}, {0x90000000u, 0x98000000u}};
        for (const auto& range : ranges) {
            for (uint32_t base = range[0]; base < range[1] && hits < 32u; base += 0x10000u) {
                if (!Memory::Contains(base, 0x10000u)) {
                    continue;
                }
                for (uint32_t a = base; a < base + 0x10000u - 32u && hits < 32u; a += 4u) {
                    if ((Memory::Read32(a + 8u) & 0x00FFFFFFu) != wantWord2) {
                        continue;
                    }
                    const uint32_t img = (Memory::Read32(a + 12u) & 0x00FFFFFFu) << 5;
                    ++hits;
                    std::fprintf(stderr, "[wsr-vr] atlas texobj-scan obj=0x%08X image=0x%08X word0=0x%08X fmt=%u\n", a,
                                 img, Memory::Read32(a), Memory::Read32(a + 20u));
                }
            }
        }
        std::fprintf(stderr, "[wsr-vr] atlas texobj-scan done hits=%u\n", hits);
        // Raw words of the two texobjs every stand draw bound in run base_1797123395 (layout check).
        for (const uint32_t obj : {0x97330A3Cu, 0x97331644u}) {
            if (Memory::Contains(obj, 32u)) {
                std::fprintf(stderr, "[wsr-vr] atlas stand-texobj 0x%08X = %08X %08X %08X %08X %08X %08X %08X %08X\n", obj,
                             Memory::Read32(obj), Memory::Read32(obj + 4u), Memory::Read32(obj + 8u),
                             Memory::Read32(obj + 12u), Memory::Read32(obj + 16u), Memory::Read32(obj + 20u),
                             Memory::Read32(obj + 24u), Memory::Read32(obj + 28u));
            }
        }
    }
    std::fprintf(stderr,
                 "[wsr-vr] atlas writer this=0x%08X flag=%u pass=%u (%s) cap=0x%08X model=0x%08X scene=%d\n",
                 thisAddr, flag, pass, (flag == 1u && pass == 2u) ? "WRITES" : "skips", cap, mdl,
                 g_wsrSceneId.load(std::memory_order_acquire));
}

void WsrVRObserveSwfFighterHit(uint32_t defenderFighterAddr) noexcept {
    const int32_t sceneId = g_wsrSceneId.load(std::memory_order_acquire);
    if (sceneId != 4 || defenderFighterAddr == 0u) {
        return;
    }
    std::lock_guard<std::mutex> lock(g_policy_mutex);
    auto& rig = g_policy.swordplay_rig;
    if (defenderFighterAddr == rig.p1FighterAddr) {
        rig.knockbackFrames = 32;
        if (!rig.loggedHitKnockback && SelectPresentation(g_policy) == VRPresentationMode::ImmersiveRace) {
            rig.loggedHitKnockback = true;
            std::fprintf(stderr, "[wsr-vr] swordplay P1 hit -> knockback armed (32f)\n");
        }
    }
}

void WsrVRObserveSwfStagePos(uint32_t stagePosAddr) noexcept {
    const int32_t sceneId = g_wsrSceneId.load(std::memory_order_acquire);
    if (sceneId != 4 || stagePosAddr == 0 || !Memory::Contains(stagePosAddr, 76u)) {
        return;
    }
    const detail::Vec3 curPos{
        Memory::ReadFloat32(stagePosAddr + 12u),
        Memory::ReadFloat32(stagePosAddr + 16u),
        Memory::ReadFloat32(stagePosAddr + 20u),
    };
    if (!detail::IsFiniteFloat(&curPos.x) || !detail::IsFiniteFloat(&curPos.y) ||
        !detail::IsFiniteFloat(&curPos.z)) {
        return;
    }

    detail::Vec3 origin{};
    detail::Vec3 walk{};
    float yaw = 0.0f;
    float upm = 10.0f;
    uint32_t moveAddr = 0u;
    bool syncMoveHistory = false;
    bool doOverride = false;
    Mtx34 pubSwordMtx{};
    bool hasPubSword = false;
    float pubSwing = 0.0f;
    uint16_t pubExtraButtons = 0u;

    // Netplay 2P opponent: replicate the remote player's stage XZ (its VR walking/room-scale
    // movement, published with kSportFlagHasStageXz) into its StagePos/Move, exactly as the local
    // override below writes P1's, so the remote Mii stands where its headset is on both boxes.
    // Offline this is the previous one-line oppPos latch.
    {
        uint32_t oppMoveAddr = 0u;
        uint32_t oppPhysicsAddr = 0u;
        bool isOpp = false;
        {
            std::lock_guard<std::mutex> lock(g_policy_mutex);
            auto& rig = g_policy.swordplay_rig;
            if (stagePosAddr == rig.oppStagePosAddr && rig.oppStagePosAddr != 0u) {
                isOpp = true;
                rig.oppPos = curPos;
                rig.hasOppMii = true;
                oppMoveAddr = rig.oppMoveAddr;
                oppPhysicsAddr = rig.oppPhysicsAddr;
            }
        }
        if (isOpp) {
            if (SwfNet2pActive()) {
                mkw::netplay::NetPlayerInput remoteNet{};
                const uint32_t remoteIdx = 1u - static_cast<uint32_t>(mkw::netplay::LocalPlayerIndex());
                if (mkw::netplay::ReadSlotInput(remoteIdx, remoteNet) &&
                    (remoteNet.vr_sport_flags & mkw::netplay::kSportFlagHasStageXz) != 0 &&
                    detail::IsFiniteFloat(&remoteNet.stage_xz[0]) &&
                    detail::IsFiniteFloat(&remoteNet.stage_xz[1])) {
                    const float remoteX = remoteNet.stage_xz[0];
                    const float remoteZ = remoteNet.stage_xz[1];
                    Memory::WriteFloat32(stagePosAddr + 12u, remoteX);
                    Memory::WriteFloat32(stagePosAddr + 20u, remoteZ);
                    Memory::WriteFloat32(stagePosAddr + 60u, 0.0f);
                    Memory::WriteFloat32(stagePosAddr + 64u, 0.0f);
                    Memory::WriteFloat32(stagePosAddr + 68u, 0.0f);
                    if (oppMoveAddr != 0u && Memory::Contains(oppMoveAddr + 12u, 112u)) {
                        Memory::WriteFloat32(oppMoveAddr + 12u, remoteX);
                        Memory::WriteFloat32(oppMoveAddr + 20u, remoteZ);
                        // History only while grounded (not knocked off), as for P1 below.
                        const bool oppGrounded = oppPhysicsAddr != 0u &&
                                                 Memory::Contains(oppPhysicsAddr + 16u, 4u) &&
                                                 Memory::Read32(oppPhysicsAddr + 16u) == 0u;
                        if (oppGrounded) {
                            Memory::WriteFloat32(oppMoveAddr + 72u, remoteX);
                            Memory::WriteFloat32(oppMoveAddr + 80u, remoteZ);
                            Memory::WriteFloat32(oppMoveAddr + 84u, remoteX);
                            Memory::WriteFloat32(oppMoveAddr + 92u, remoteZ);
                            Memory::WriteFloat32(oppMoveAddr + 112u, remoteX);
                            Memory::WriteFloat32(oppMoveAddr + 120u, remoteZ);
                        }
                    }
                    std::lock_guard<std::mutex> lock(g_policy_mutex);
                    auto& rig = g_policy.swordplay_rig;
                    rig.oppPos = {remoteX, curPos.y, remoteZ};
                    rig.hasOppMii = true;
                }
            }
            return;
        }
    }

    {
        std::lock_guard<std::mutex> lock(g_policy_mutex);
        auto& rig = g_policy.swordplay_rig;
        if (stagePosAddr != rig.p1StagePosAddr) {
            return;
        }
        if (rig.showdown) {
            // Showdown: P1 is pinned like a duel (no auto-walk; thumbstick + room-scale move P1).
            // When the game moves P1 to the next area (a jump > 30 u from what we last wrote),
            // re-anchor there. +0x0C is P1's world position once v(+0x3C) is zeroed (see getWorldPos).
            const float jx = curPos.x - rig.lastWrittenX, jz = curPos.z - rig.lastWrittenZ;
            if (!rig.hasP1Origin || (rig.hasLastWrittenXZ && jx * jx + jz * jz > 30.0f * 30.0f)) {
                if (rig.hasP1Origin) {
                    // A new area: face the way the game set P1 down there.
                    rig.hasBaseYaw = false;
                    rig.yawOffset = 0.0f;
                    rig.sdAimFrames = 0;
                    rig.sdAimSteady = 0;
                }
                rig.p1Origin = curPos;
                rig.walkOffset = {};
                rig.hasP1Origin = true;
                rig.hasP1Mii = true;
                std::fprintf(stderr, "[wsr-vr] showdown P1 anchored at (%.2f,%.2f,%.2f)\n", curPos.x, curPos.y, curPos.z);
            }
            rig.p1Origin.y = curPos.y;
        }
        const bool knockedOff =
            (rig.p1PhysicsAddr != 0u && Memory::Contains(rig.p1PhysicsAddr + 16u, 4u) &&
             Memory::Read32(rig.p1PhysicsAddr + 16u) != 0u);

        if (!rig.hasP1Origin) {
            const bool knownStart = g_policy.sp_start_stagepos == stagePosAddr;
            if (!knownStart) {
                g_policy.sp_start_stagepos = stagePosAddr;
                g_policy.sp_start_origin = curPos;
            }
            rig.p1Origin = g_policy.sp_start_origin;
            rig.hasP1Origin = true;
            rig.hasP1Mii = true;
            rig.p1ScaleY = 1.0f;
            if (SelectPresentation(g_policy) == VRPresentationMode::ImmersiveRace) {
                std::fprintf(stderr, "[wsr-vr] swordplay P1 stageOrigin=(%.2f,%.2f,%.2f)%s game=(%.2f,%.2f,%.2f)\n",
                             rig.p1Origin.x, rig.p1Origin.y, rig.p1Origin.z,
                             knownStart ? " (round start mark)" : " (new start mark)", curPos.x, curPos.y, curPos.z);
            }
        }
        if (!knockedOff && g_policy.camera_mode == CameraMode::FirstPerson &&
            SelectPresentation(g_policy) == VRPresentationMode::ImmersiveRace && rig.hasRigPose) {
            moveAddr = rig.p1MoveAddr;
            if (rig.knockbackFrames > 0 && rig.hasLastWrittenXZ && moveAddr != 0u &&
                Memory::Contains(moveAddr + 12u, 12u)) {
                const float mx = Memory::ReadFloat32(moveAddr + 12u);
                const float mz = Memory::ReadFloat32(moveAddr + 20u);
                if (detail::IsFiniteFloat(&mx) && detail::IsFiniteFloat(&mz)) {
                    const float dx = mx - rig.lastWrittenX;
                    const float dz = mz - rig.lastWrittenZ;
                    if (dx * dx + dz * dz < 100.0f) {
                        rig.p1Origin.x += dx;
                        rig.p1Origin.z += dz;
                    }
                }
                if (rig.lastKnockbackFrame != g_policy.guest_frame_counter) {
                    rig.lastKnockbackFrame = g_policy.guest_frame_counter;
                    --rig.knockbackFrames;
                }
            }
            origin = rig.p1Origin;
            walk = rig.walkOffset;
            yaw = rig.lastYaw;
            upm = rig.lastUnitsPerMeter;
            pubSwordMtx = rig.p1VrSwordMtx;
            hasPubSword = rig.hasP1VrSword;
            pubSwing = rig.vrSwingPower;
            pubExtraButtons = rig.p1NetSportExtraButtons;
            syncMoveHistory = (rig.knockbackFrames == 0);
            doOverride = true;
        } else {
            rig.p1Pos = curPos;
            rig.hasLastWrittenXZ = false;
        }
    }

    if (!doOverride) {
        return;
    }

    const DrivingSnapshot driving = OpenXRReadDriving();
    float irlX = 0.0f;
    float irlZ = 0.0f;
    if (driving.cockpit_active && driving.head_tracked) {
        const float hx = driving.seat_from_head[3] * upm;
        const float hz = driving.seat_from_head[11] * upm;
        const float c = std::cos(yaw);
        const float s = std::sin(yaw);
        irlX = c * hx + s * hz;
        irlZ = -s * hx + c * hz;
    }
    float targetX = origin.x + walk.x + irlX;
    float targetZ = origin.z + walk.z + irlZ;

    if (SwfNet2pActive()) {
        // Publish this instance's VR stage XZ for the lockstep packet, then take the echoed
        // (delayed, identical on both instances) value back over our own computed target, so the
        // two boxes write the same StagePos/Move bytes for the local fighter.
        const float stageArr[2] = {targetX, targetZ};
        uint8_t sportFlags = mkw::netplay::kSportFlagHasStageXz;
        if (hasPubSword) {
            sportFlags = static_cast<uint8_t>(sportFlags | mkw::netplay::kSportFlagHasMtx |
                                              mkw::netplay::kSportFlagHasSwing);
        }
        mkw::netplay::PublishLocalVrSportState(sportFlags, hasPubSword ? pubSwordMtx.data() : nullptr, stageArr,
                                               pubSwing, nullptr, yaw, upm, mkw::netplay::kExtraBtnGuard,
                                               static_cast<uint16_t>(pubExtraButtons & mkw::netplay::kExtraBtnGuard));
        mkw::netplay::NetPlayerInput localNet{};
        if (mkw::netplay::ReadSlotInput(mkw::netplay::LocalPlayerIndex(), localNet) &&
            (localNet.vr_sport_flags & mkw::netplay::kSportFlagHasStageXz) != 0 &&
            detail::IsFiniteFloat(&localNet.stage_xz[0]) && detail::IsFiniteFloat(&localNet.stage_xz[1])) {
            targetX = localNet.stage_xz[0];
            targetZ = localNet.stage_xz[1];
        }
    }

    Memory::WriteFloat32(stagePosAddr + 12u, targetX);
    Memory::WriteFloat32(stagePosAddr + 20u, targetZ);
    Memory::WriteFloat32(stagePosAddr + 60u, 0.0f);
    Memory::WriteFloat32(stagePosAddr + 64u, 0.0f);
    Memory::WriteFloat32(stagePosAddr + 68u, 0.0f);
    if (moveAddr != 0u && Memory::Contains(moveAddr + 12u, 112u)) {
        Memory::WriteFloat32(moveAddr + 12u, targetX);
        Memory::WriteFloat32(moveAddr + 20u, targetZ);
        if (syncMoveHistory) {
            Memory::WriteFloat32(moveAddr + 72u, targetX);
            Memory::WriteFloat32(moveAddr + 80u, targetZ);
            Memory::WriteFloat32(moveAddr + 84u, targetX);
            Memory::WriteFloat32(moveAddr + 92u, targetZ);
            Memory::WriteFloat32(moveAddr + 112u, targetX);
            Memory::WriteFloat32(moveAddr + 120u, targetZ);
        }
    }

    std::lock_guard<std::mutex> lock(g_policy_mutex);
    g_policy.swordplay_rig.lastWrittenX = targetX;
    g_policy.swordplay_rig.lastWrittenZ = targetZ;
    g_policy.swordplay_rig.hasLastWrittenXZ = true;
    g_policy.swordplay_rig.p1Pos = {targetX, curPos.y, targetZ};
}

void WsrVRObserveSwfSwordColUpdate(uint32_t swordColAddr) noexcept {
    const int32_t sceneId = g_wsrSceneId.load(std::memory_order_acquire);
    if (sceneId != 4 || swordColAddr == 0u || !Memory::Contains(swordColAddr, 60u)) {
        return;
    }

    detail::Vec3 eyePos{};
    float yaw = 0.0f;
    float upm = 10.0f;
    uint32_t fighterAddr = 0u;
    uint32_t inputAddr = 0u;
    uint32_t swordMotionAddr = 0u;
    float swingPower = 0.0f;
    int32_t hitCooldown = 0;
    detail::Vec3 prevTip{};
    bool hasPrevTip = false;
    bool shouldOverride = false;
    bool speedSlice = false;
    // Netplay 2P: the remote human's sword column and the stage XZ re-published with the sword.
    const bool net2p = SwfNet2pActive();
    const uint32_t localIdx = net2p ? static_cast<uint32_t>(mkw::netplay::LocalPlayerIndex()) : 0u;
    bool isOpp = false;
    uint32_t oppFighterAddr = 0u;
    uint32_t oppInputAddr = 0u;
    uint32_t oppSwordMotionAddr = 0u;
    detail::Vec3 oppPrevTip{};
    bool hasOppPrevTip = false;
    float oppSwingPower = 0.0f;
    int32_t oppHitCooldown = 0;
    float pubStageX = 0.0f;
    float pubStageZ = 0.0f;
    bool hasPubStage = false;

    {
        std::lock_guard<std::mutex> lock(g_policy_mutex);
        auto& rig = g_policy.swordplay_rig;
        if (swordColAddr == rig.p1SwordColAddr && rig.hasRigPose &&
            g_policy.camera_mode == CameraMode::FirstPerson &&
            SelectPresentation(g_policy) == VRPresentationMode::ImmersiveRace) {
            eyePos = rig.lastEyePos;
            yaw = rig.lastYaw;
            upm = rig.lastUnitsPerMeter;
            fighterAddr = rig.p1FighterAddr;
            inputAddr = rig.p1InputAddr;
            swordMotionAddr = rig.p1SwordMotionAddr;
            swingPower = rig.vrSwingPower;
            hitCooldown = rig.vrHitCooldownFrames;
            prevTip = rig.prevVrSwordTip;
            hasPrevTip = rig.hasPrevVrSwordTip;
            speedSlice = rig.sideBySide;
            pubStageX = rig.lastWrittenX;
            pubStageZ = rig.lastWrittenZ;
            hasPubStage = rig.hasLastWrittenXZ;
            shouldOverride = true;
        } else if (net2p && rig.oppSwordColAddr != 0u && swordColAddr == rig.oppSwordColAddr) {
            isOpp = true;
            oppFighterAddr = rig.oppFighterAddr;
            oppInputAddr = rig.oppInputAddr;
            oppSwordMotionAddr = rig.oppSwordMotionAddr;
            oppPrevTip = rig.oppPrevVrSwordTip;
            hasOppPrevTip = rig.hasOppPrevVrSwordTip;
            oppSwingPower = rig.oppVrSwingPower;
            oppHitCooldown = rig.oppVrHitCooldownFrames;
            speedSlice = rig.sideBySide;
        }
    }

    if (isOpp) {
        // Netplay 2P remote sword: apply the remote player's published sword matrix, swing and
        // guard symmetrically to the local path below, so both boxes run identical collision math
        // for the remote fighter's blade.
        mkw::netplay::NetPlayerInput remoteNet{};
        const uint32_t remoteIdx = 1u - localIdx;
        if (!mkw::netplay::ReadSlotInput(remoteIdx, remoteNet) ||
            (remoteNet.vr_sport_flags & mkw::netplay::kSportFlagHasMtx) == 0) {
            return;
        }
        Mtx34 wRemote{};
        for (uint32_t i = 0; i < 12u; ++i) {
            wRemote[i] = remoteNet.world_mtx[i];
        }
        if (!detail::IsFiniteMtx34(wRemote)) {
            return;
        }
        Memory::WriteFloat32(swordColAddr + 12u, wRemote[3]);
        Memory::WriteFloat32(swordColAddr + 16u, wRemote[7]);
        Memory::WriteFloat32(swordColAddr + 20u, wRemote[11]);
        Memory::WriteFloat32(swordColAddr + 24u, wRemote[0]);
        Memory::WriteFloat32(swordColAddr + 28u, wRemote[4]);
        Memory::WriteFloat32(swordColAddr + 32u, wRemote[8]);
        Memory::WriteFloat32(swordColAddr + 36u, wRemote[1]);
        Memory::WriteFloat32(swordColAddr + 40u, wRemote[5]);
        Memory::WriteFloat32(swordColAddr + 44u, wRemote[9]);
        Memory::WriteFloat32(swordColAddr + 48u, wRemote[2]);
        Memory::WriteFloat32(swordColAddr + 52u, wRemote[6]);
        Memory::WriteFloat32(swordColAddr + 56u, wRemote[10]);

        const detail::Vec3 oppCurTip{wRemote[3] + wRemote[2] * 8.87f, wRemote[7] + wRemote[6] * 8.87f,
                                     wRemote[11] + wRemote[10] * 8.87f};
        float oppTipDelta = 0.0f;
        if (hasOppPrevTip) {
            const float dx = oppCurTip.x - oppPrevTip.x;
            const float dy = oppCurTip.y - oppPrevTip.y;
            const float dz = oppCurTip.z - oppPrevTip.z;
            oppTipDelta = std::sqrt(dx * dx + dy * dy + dz * dz);
        }
        float rSwing = detail::IsFiniteFloat(&remoteNet.swing_power)
                           ? std::max(0.0f, remoteNet.swing_power)
                           : oppSwingPower;
        const bool rGuard = (remoteNet.extra_buttons & mkw::netplay::kExtraBtnGuard) != 0;
        const bool rAttacking = !rGuard && (speedSlice ? (oppTipDelta >= 0.10f || rSwing >= 4.0f)
                                                       : (oppTipDelta >= 0.20f || rSwing >= 7.5f));

        if (Memory::Contains(swordColAddr + 236u, 8u)) {
            const uint32_t hitState = Memory::Read32(swordColAddr + 236u);
            const uint32_t hitTarget = Memory::Read32(swordColAddr + 240u);
            if (hitState != 0u || hitTarget != 0u) {
                if (oppHitCooldown <= 0) {
                    oppHitCooldown = 10;
                } else {
                    --oppHitCooldown;
                    if (oppHitCooldown <= 0 || oppTipDelta < 0.08f) {
                        Memory::Write32(swordColAddr + 236u, 0u);
                        Memory::Write32(swordColAddr + 240u, 0u);
                        oppHitCooldown = 0;
                    }
                }
            } else {
                oppHitCooldown = 0;
            }
        }

        if (rAttacking) {
            if (oppInputAddr != 0u && Memory::Contains(oppInputAddr + 12u, 52u)) {
                Memory::Write32(oppInputAddr + 12u, 0u);
                Memory::WriteFloat32(oppInputAddr + 60u, std::max(rSwing, 8.5f));
            }
            if (oppSwordMotionAddr != 0u && Memory::Contains(oppSwordMotionAddr + 260u, 36u)) {
                Memory::Write32(oppSwordMotionAddr + 260u, 1u);
                Memory::WriteFloat32(oppSwordMotionAddr + 292u, 0.25f);
            }
        } else if (speedSlice) {
            if (oppSwordMotionAddr != 0u && Memory::Contains(oppSwordMotionAddr + 260u, 36u)) {
                Memory::Write32(oppSwordMotionAddr + 260u, 0u);
                Memory::WriteFloat32(oppSwordMotionAddr + 292u, 0.0f);
            }
        } else {
            if (oppInputAddr != 0u && Memory::Contains(oppInputAddr + 12u, 4u)) {
                Memory::Write32(oppInputAddr + 12u, 1u);
            }
            if (oppFighterAddr != 0u && Memory::Contains(oppFighterAddr + 28u, 4u)) {
                Memory::Write32(oppFighterAddr + 28u, Memory::Read32(oppFighterAddr + 28u) | 128u);
            }
            if (oppSwordMotionAddr != 0u && Memory::Contains(oppSwordMotionAddr + 260u, 36u)) {
                Memory::Write32(oppSwordMotionAddr + 260u, 0u);
                Memory::WriteFloat32(oppSwordMotionAddr + 292u, 0.0f);
            }
            if (Memory::Contains(swordColAddr + 232u, 4u)) {
                Memory::WriteFloat32(swordColAddr + 232u, 0.0f);
            }
        }

        std::lock_guard<std::mutex> lock(g_policy_mutex);
        auto& rig = g_policy.swordplay_rig;
        rig.oppVrSwordMtx = wRemote;
        rig.hasOppVrSword = true;
        rig.oppPrevVrSwordTip = oppCurTip;
        rig.hasOppPrevVrSwordTip = true;
        rig.oppVrSwingPower = rSwing;
        rig.oppVrHitCooldownFrames = oppHitCooldown;
        return;
    }

    if (!shouldOverride) {
        return;
    }

    Mtx34 wSword{};
    if (!ComputeVrSwordWorldMtx(eyePos, yaw, upm, wSword)) {
        return;
    }

    // Blade length 8.87 along +Z verified from Common.carc WS2_swf_sword. (The matrix itself is
    // written below, after the netplay echo has had its say; the guest write order is unchanged.)
    detail::Vec3 curTip{
        wSword[3] + wSword[2] * 8.87f,
        wSword[7] + wSword[6] * 8.87f,
        wSword[11] + wSword[10] * 8.87f,
    };
    float tipDelta = 0.0f;
    if (hasPrevTip) {
        const float dx = curTip.x - prevTip.x;
        const float dy = curTip.y - prevTip.y;
        const float dz = curTip.z - prevTip.z;
        tipDelta = std::sqrt(dx * dx + dy * dy + dz * dz);
    }

    OpenXRWiiRemoteSample xr{};
    const bool hasXr = OpenXRReadWiiRemote(xr);
    const bool leftSword = g_swfSwordHand.load(std::memory_order_relaxed) == 0;
    // Trigger of the sword hand: optional manual guard. The grip switches hands (a tap) and arms Speed Slice cuts.
    const bool manualGuard =
        !speedSlice && hasXr && (xr.hold & (leftSword ? wii_remote::kButtonZ : wii_remote::kButtonB)) != 0u;
    // Speed Slice (user 2026-12-23: "you should have to hold down grip button to be able to hit to prevent mis-hits").
    const bool armed = !speedSlice || (hasXr && (leftSword ? xr.left_grip : xr.right_grip));
    const float instPower =
        (!manualGuard && tipDelta >= 0.16f && tipDelta < 30.0f) ? (tipDelta * 40.0f) : 0.0f;
    swingPower = manualGuard ? 0.0f : std::min(30.0f, std::max(swingPower * 0.88f, instPower));
    // Speed Slice has no blocking: a deliberate slice through the object can be slower than a duel
    // strike (0.10 u/frame at the tip is 0.6 m/s), and a slow moment must never switch P1 to guard.
    bool isAttacking = armed && !manualGuard && (speedSlice ? (tipDelta >= 0.10f || swingPower >= 4.0f)
                                                         : (tipDelta >= 0.20f || swingPower >= 7.5f));

    // Buttonless guard state (steady sword or the trigger held): published as kExtraBtnGuard so
    // the remote instance guards/attacks this fighter from the same bit, never from its own XR.
    bool guardActive = !speedSlice && !isAttacking;
    if (net2p) {
        float wArr[12];
        for (uint32_t i = 0; i < 12u; ++i) {
            wArr[i] = wSword[i];
        }
        const float stageArr[2] = {pubStageX, pubStageZ};
        uint8_t sportFlags = static_cast<uint8_t>(mkw::netplay::kSportFlagHasMtx |
                                                  mkw::netplay::kSportFlagHasSwing);
        if (hasPubStage) {
            sportFlags = static_cast<uint8_t>(sportFlags | mkw::netplay::kSportFlagHasStageXz);
        }
        mkw::netplay::PublishLocalVrSportState(sportFlags, wArr, stageArr, swingPower, nullptr, yaw, upm,
                                               mkw::netplay::kExtraBtnGuard,
                                               guardActive ? mkw::netplay::kExtraBtnGuard : 0u);
        // Take the echoed (delayed, identical on both instances) local sword back over our own
        // sample, so both boxes execute identical collision math for this fighter.
        mkw::netplay::NetPlayerInput localNet{};
        if (mkw::netplay::ReadSlotInput(localIdx, localNet) &&
            (localNet.vr_sport_flags & mkw::netplay::kSportFlagHasMtx) != 0) {
            Mtx34 netMtx{};
            for (uint32_t i = 0; i < 12u; ++i) {
                netMtx[i] = localNet.world_mtx[i];
            }
            if (detail::IsFiniteMtx34(netMtx) && detail::IsFiniteFloat(&localNet.swing_power)) {
                wSword = netMtx;
                swingPower = std::max(0.0f, localNet.swing_power);
                guardActive = (localNet.extra_buttons & mkw::netplay::kExtraBtnGuard) != 0;
                curTip = {wSword[3] + wSword[2] * 8.87f, wSword[7] + wSword[6] * 8.87f,
                          wSword[11] + wSword[10] * 8.87f};
                tipDelta = 0.0f;
                if (hasPrevTip) {
                    const float dx = curTip.x - prevTip.x;
                    const float dy = curTip.y - prevTip.y;
                    const float dz = curTip.z - prevTip.z;
                    tipDelta = std::sqrt(dx * dx + dy * dy + dz * dz);
                }
                if (guardActive) {
                    isAttacking = false;
                } else if (!speedSlice) {
                    isAttacking = tipDelta >= 0.20f || swingPower >= 7.5f;
                } else {
                    isAttacking = armed && (tipDelta >= 0.10f || swingPower >= 4.0f);
                }
            }
        }
    }

    // Write 1:1 hilt pos (+12..20) and column-major MTX33 (+24..56) consumed by 0x80602768.
    Memory::WriteFloat32(swordColAddr + 12u, wSword[3]);
    Memory::WriteFloat32(swordColAddr + 16u, wSword[7]);
    Memory::WriteFloat32(swordColAddr + 20u, wSword[11]);
    Memory::WriteFloat32(swordColAddr + 24u, wSword[0]);
    Memory::WriteFloat32(swordColAddr + 28u, wSword[4]);
    Memory::WriteFloat32(swordColAddr + 32u, wSword[8]);
    Memory::WriteFloat32(swordColAddr + 36u, wSword[1]);
    Memory::WriteFloat32(swordColAddr + 40u, wSword[5]);
    Memory::WriteFloat32(swordColAddr + 44u, wSword[9]);
    Memory::WriteFloat32(swordColAddr + 48u, wSword[2]);
    Memory::WriteFloat32(swordColAddr + 52u, wSword[6]);
    Memory::WriteFloat32(swordColAddr + 56u, wSword[10]);

    if (Memory::Contains(swordColAddr + 236u, 8u)) {
        const uint32_t hitState = Memory::Read32(swordColAddr + 236u);
        const uint32_t hitTarget = Memory::Read32(swordColAddr + 240u);
        if (hitState != 0u || hitTarget != 0u) {
            if (hitCooldown <= 0) {
                hitCooldown = 10;
            } else {
                --hitCooldown;
                if (hitCooldown <= 0 || tipDelta < 0.08f) {
                    Memory::Write32(swordColAddr + 236u, 0u);
                    Memory::Write32(swordColAddr + 240u, 0u);
                    hitCooldown = 0;
                }
            }
        } else {
            hitCooldown = 0;
        }
    }

    if (isAttacking) {
        if (inputAddr != 0u && Memory::Contains(inputAddr + 12u, 52u)) {
            Memory::Write32(inputAddr + 12u, 0u);
            Memory::WriteFloat32(inputAddr + 60u, std::max(swingPower, 8.5f));
        }
        if (swordMotionAddr != 0u && Memory::Contains(swordMotionAddr + 260u, 36u)) {
            Memory::Write32(swordMotionAddr + 260u, 1u);
            Memory::WriteFloat32(swordMotionAddr + 292u, 0.25f);
        }
    } else if (speedSlice) {
        // Not cutting: the slice test 0x80601E90 needs swordMotion +292 > 0.
        if (swordMotionAddr != 0u && Memory::Contains(swordMotionAddr + 260u, 36u)) {
            Memory::Write32(swordMotionAddr + 260u, 0u);
            Memory::WriteFloat32(swordMotionAddr + 292u, 0.0f);
        }
    } else {
        // Buttonless 6DoF guard: holding the sword steady enables native blade-vs-blade blocking.
        if (inputAddr != 0u && Memory::Contains(inputAddr + 12u, 4u)) {
            Memory::Write32(inputAddr + 12u, 1u);
        }
        if (fighterAddr != 0u && Memory::Contains(fighterAddr + 28u, 4u)) {
            Memory::Write32(fighterAddr + 28u, Memory::Read32(fighterAddr + 28u) | 128u);
        }
        if (swordMotionAddr != 0u && Memory::Contains(swordMotionAddr + 260u, 36u)) {
            Memory::Write32(swordMotionAddr + 260u, 0u);
            Memory::WriteFloat32(swordMotionAddr + 292u, 0.0f);
        }
        // Clear the anti-waggle guard angle penalty (+232) so moving into a block keeps full tolerance.
        if (Memory::Contains(swordColAddr + 232u, 4u)) {
            Memory::WriteFloat32(swordColAddr + 232u, 0.0f);
        }
    }

    std::lock_guard<std::mutex> lock(g_policy_mutex);
    auto& rig = g_policy.swordplay_rig;
    rig.vrHitCooldownFrames = hitCooldown;
    rig.vrSwingPower = swingPower;
    rig.prevVrSwordTip = curTip;
    rig.hasPrevVrSwordTip = true;
    rig.p1VrSwordMtx = wSword;
    rig.hasP1VrSword = true;
    rig.p1NetSportExtraButtons = guardActive ? mkw::netplay::kExtraBtnGuard : 0u;
    if (!rig.loggedSwordColOverride) {
        rig.loggedSwordColOverride = true;
        std::fprintf(stderr, "[wsr-vr] swordplay 1:1 sword HITBOX active! swordCol=0x%08X swordMotion=0x%08X\n",
                     swordColAddr, swordMotionAddr);
    }
}

void WsrVRObserveModelSetMtx(uint32_t modelWrapperAddr, uint32_t mtxAddr) noexcept {
    const int32_t sceneId = g_wsrSceneId.load(std::memory_order_acquire);
    if (sceneId != 4 || modelWrapperAddr == 0u || mtxAddr == 0u || !Memory::Contains(mtxAddr, 48u)) {
        return;
    }

    detail::Vec3 eyePos{};
    float yaw = 0.0f;
    float upm = 10.0f;
    bool shouldOverride = false;
    // Netplay 2P: the remote player's sword model gets its replicated 6DoF matrix instead.
    bool oppShouldOverride = false;
    Mtx34 oppVrSwordMtx{};

    {
        std::lock_guard<std::mutex> lock(g_policy_mutex);
        auto& rig = g_policy.swordplay_rig;
        if (rig.p1ModelAddr != 0u && Memory::Contains(rig.p1ModelAddr + 64u, 4u)) {
            rig.p1ActiveSwordAddr = Memory::Read32(rig.p1ModelAddr + 64u);
        }
        if (rig.oppModelAddr != 0u && Memory::Contains(rig.oppModelAddr + 64u, 4u)) {
            rig.oppActiveSwordAddr = Memory::Read32(rig.oppModelAddr + 64u);
        }
        const bool isP1Sword =
            (rig.p1ActiveSwordAddr != 0u && modelWrapperAddr == rig.p1ActiveSwordAddr) ||
            (rig.p1Sword0Addr != 0u && modelWrapperAddr == rig.p1Sword0Addr) ||
            (rig.p1Sword1Addr != 0u && modelWrapperAddr == rig.p1Sword1Addr);
        if (isP1Sword && rig.hasRigPose &&
            g_policy.camera_mode == CameraMode::FirstPerson &&
            SelectPresentation(g_policy) == VRPresentationMode::ImmersiveRace) {
            eyePos = rig.lastEyePos;
            yaw = rig.lastYaw;
            upm = rig.lastUnitsPerMeter;
            shouldOverride = true;
        }
        const bool isOppSword =
            (rig.oppActiveSwordAddr != 0u && modelWrapperAddr == rig.oppActiveSwordAddr) ||
            (rig.oppSword0Addr != 0u && modelWrapperAddr == rig.oppSword0Addr) ||
            (rig.oppSword1Addr != 0u && modelWrapperAddr == rig.oppSword1Addr);
        if (!isP1Sword && isOppSword && SwfNet2pActive() && rig.hasOppVrSword &&
            detail::IsFiniteMtx34(rig.oppVrSwordMtx)) {
            oppVrSwordMtx = rig.oppVrSwordMtx;
            oppShouldOverride = true;
        }
    }
    if (oppShouldOverride) {
        Mtx34 wOpp = oppVrSwordMtx;
        Mtx34 oppOrigMtx{};
        for (uint32_t i = 0; i < 12u; ++i) {
            oppOrigMtx[i] = Memory::ReadFloat32(mtxAddr + i * 4u);
        }
        const float oppScale =
            std::sqrt(oppOrigMtx[0] * oppOrigMtx[0] + oppOrigMtx[4] * oppOrigMtx[4] + oppOrigMtx[8] * oppOrigMtx[8]);
        if (detail::IsFiniteFloat(&oppScale) && oppScale >= 0.1f && oppScale <= 20.0f &&
            std::fabs(oppScale - 1.0f) > 0.05f) {
            for (int row = 0; row < 3; ++row) {
                wOpp[row * 4 + 0] *= oppScale;
                wOpp[row * 4 + 1] *= oppScale;
                wOpp[row * 4 + 2] *= oppScale;
            }
        }
        for (uint32_t i = 0; i < 12u; ++i) {
            Memory::WriteFloat32(mtxAddr + i * 4u, wOpp[i]);
        }
        return;
    }
    if (!shouldOverride) {
        return;
    }

    Mtx34 wSword{};
    if (!ComputeVrSwordWorldMtx(eyePos, yaw, upm, wSword)) {
        return;
    }

    Mtx34 origMtx{};
    for (uint32_t i = 0; i < 12u; ++i) {
        origMtx[i] = Memory::ReadFloat32(mtxAddr + i * 4u);
    }
    const float origScale =
        std::sqrt(origMtx[0] * origMtx[0] + origMtx[4] * origMtx[4] + origMtx[8] * origMtx[8]);

    if (detail::IsFiniteFloat(&origScale) && origScale >= 0.1f && origScale <= 20.0f &&
        std::fabs(origScale - 1.0f) > 0.05f) {
        for (int row = 0; row < 3; ++row) {
            wSword[row * 4 + 0] *= origScale;
            wSword[row * 4 + 1] *= origScale;
            wSword[row * 4 + 2] *= origScale;
        }
    }

    for (uint32_t i = 0; i < 12u; ++i) {
        Memory::WriteFloat32(mtxAddr + i * 4u, wSword[i]);
    }

    {
        std::lock_guard<std::mutex> lock(g_policy_mutex);
        if (!g_policy.swordplay_rig.loggedSwordOverride) {
            g_policy.swordplay_rig.loggedSwordOverride = true;
            std::fprintf(stderr,
                         "[wsr-vr] swordplay 1:1 sword SetMtx active! wrap=0x%08X scale=%.2f handWorld=(%.2f,%.2f,%.2f) origPos=(%.2f,%.2f,%.2f)\n",
                         modelWrapperAddr, origScale, wSword[3], wSword[7], wSword[11],
                         origMtx[3], origMtx[7], origMtx[11]);
        }
    }
}

// Swordplay: once the round is under way ("Fight" shown; Speed Slice: A pressed) or a ring-out is in progress, split-screen /
// letterboxed replay shots must not drop the headset to the flat virtual screen or wipe the rig;
// the player stays in first person and watches the game's own ring-out sequence around them.
bool SwordplayRoundInProgressLocked() noexcept {
    const auto& rig = g_policy.swordplay_rig;
    return g_wsrSceneId.load(std::memory_order_acquire) == 4 &&
           (rig.thumbstickUnlocked || rig.isKnockedOff || rig.wasOppKnockedOff);
}

// Speed Slice (Makiwari) cut-object piece group draw: 0x8061EA1C / 0x8061EABC, r3 = group.
// Verified in main.dol: both loop i = *(group + 0x48) - 1 .. 0 over pieces *(*(group + 0x40) + 4i),
// skip a piece whose +0x1E4 is non-zero, and draw it through 0x8061ADC0 / 0x8061AEB0, which build
// its world matrix with 0x80328168(out, piece + 0x24 (translation), piece + 0x30 (3x3), scale)
// before concatenating the game view at 0x807CF5F8. A group with exactly one live piece is an uncut
// object; its translation is the object's world position.
namespace {
// Speed Slice slice spot learnt from the CPU's cuts (mirrored onto P1's side), kept across rounds
// for the P1 start mark it was learnt at.
struct SsLearnedSpot {
    detail::Vec3 sum{};
    uint32_t count = 0;
    detail::Vec3 origin{};
};
SsLearnedSpot g_ssLearned{};
}  // namespace

// The spot a round starts from: the one learnt at this start mark, else (match layout, start marks
// at (+-6,0,0)) the CPU's measured cuts in runs base_1797157171 / base_1797158058, which were at
// x = -9.4..-12.0, y = 3.5..10.6, z = 16.4..18.2 for the fighter at x = -6: about 3.6 u outward and
// 17.3 u along +z, mirrored for P1.
bool SpeedSliceInitialSpot(const detail::Vec3& p1Origin, const detail::Vec3& oppOrigin, detail::Vec3& out) {
    const float dx = g_ssLearned.origin.x - p1Origin.x, dz = g_ssLearned.origin.z - p1Origin.z;
    if (g_ssLearned.count != 0u && dx * dx + dz * dz < 1.0f) {
        const float n = static_cast<float>(g_ssLearned.count);
        out = {g_ssLearned.sum.x / n, g_ssLearned.sum.y / n, g_ssLearned.sum.z / n};
        return true;
    }
    if (std::fabs(p1Origin.z) < 1.0f && std::fabs(oppOrigin.z) < 1.0f) {
        const float outward = p1Origin.x >= oppOrigin.x ? 1.0f : -1.0f;
        out = {p1Origin.x + outward * 3.6f, 3.7f, p1Origin.z + 17.3f};
        return true;
    }
    return false;
}

void WsrVRObserveSpeedSliceGroupDraw(uint32_t groupAddr) noexcept {
    if (g_wsrSceneId.load(std::memory_order_acquire) != 4 || groupAddr == 0u ||
        !Memory::Contains(groupAddr + 0x40u, 12u)) {
        return;
    }
    const uint32_t count = Memory::Read32(groupAddr + 0x48u);
    const uint32_t pieces = Memory::Read32(groupAddr + 0x40u);
    if (count == 0u || count > 256u || pieces == 0u || !Memory::Contains(pieces, 4u)) {
        return;
    }
    bool uncutValid = false;
    detail::Vec3 pos{};
    uint32_t piece = 0u;
    if (count == 1u) {
        piece = Memory::Read32(pieces);
        if (piece != 0u && Memory::Contains(piece, 0x1E8u) && Memory::Read32(piece + 0x1E4u) == 0u) {
            pos = {Memory::ReadFloat32(piece + 0x24u), Memory::ReadFloat32(piece + 0x28u),
                   Memory::ReadFloat32(piece + 0x2Cu)};
            uncutValid = detail::IsFiniteFloat(&pos.x) && detail::IsFiniteFloat(&pos.y) &&
                         detail::IsFiniteFloat(&pos.z) && std::fabs(pos.x) < 500.0f && std::fabs(pos.z) < 500.0f;
        }
    }
    std::lock_guard<std::mutex> lock(g_policy_mutex);
    auto& rig = g_policy.swordplay_rig;
    if (!rig.sideBySide || rig.isKnockedOff || !rig.hasP1Origin) {
        return;
    }
    const auto learnedHere = [&] {
        const float dx = g_ssLearned.origin.x - rig.p1Origin.x, dz = g_ssLearned.origin.z - rig.p1Origin.z;
        return g_ssLearned.count != 0u && dx * dx + dz * dz < 1.0f;
    };
    // The anchor is set once per round (no teleporting while slicing): from the spot learnt in an
    // earlier round if there is one, else from the first CPU cut.
    if (!rig.hasSsObject && SpeedSliceInitialSpot(rig.p1Origin, rig.ssOppOrigin, rig.ssObjectPos)) {
        rig.hasSsObject = true;
        rig.ssAnchorDirty = true;
    }

    const uint64_t now = ++rig.ssCallCounter;
    auto* slot = &rig.ssGroups[0];
    for (auto& g : rig.ssGroups) {
        if (g.addr == groupAddr) { slot = &g; break; }
        if (g.lastSeen < slot->lastSeen) slot = &g;
    }
    if (slot->addr != groupAddr) {
        *slot = {};
        slot->addr = groupAddr;
    }
    slot->lastSeen = now;
    if (count == 1u) {
        if (uncutValid) {
            slot->lastUncutPos = pos;
            slot->hasUncut = true;
        }
        return;
    }
    if (!slot->hasUncut) {
        return;
    }
    // The group just split: its object was cut where the uncut piece last was.
    slot->hasUncut = false;
    const detail::Vec3 cut = slot->lastUncutPos;
    const float p1dx = cut.x - rig.p1Origin.x, p1dz = cut.z - rig.p1Origin.z;
    const float opdx = cut.x - rig.ssOppOrigin.x, opdz = cut.z - rig.ssOppOrigin.z;
    const bool oppSide = opdx * opdx + opdz * opdz < p1dx * p1dx + p1dz * p1dz;
    // A cut out of reach (an object shattering on the floor, one still high in the air, or pieces
    // far off to the side: (-25.5,3.0,17.4) in run base_1797158058) is not a slice.
    const float fromOppSq = opdx * opdx + opdz * opdz;
    const bool sliceHeight = cut.y > 2.0f && cut.y < 25.0f && fromOppSq < 25.0f * 25.0f;
    std::fprintf(stderr, "[wsr-vr] speedslice cut group=0x%08X pos=(%.2f,%.2f,%.2f) side=%s%s\n", groupAddr, cut.x,
                 cut.y, cut.z, oppSide ? "opp" : "p1", sliceHeight ? "" : " (ignored: out of reach)");
    if (!oppSide || !sliceHeight) {
        return;
    }
    // Mirror across the plane halfway between the two start marks, perpendicular to the line joining them.
    float ax = rig.p1Origin.x - rig.ssOppOrigin.x, az = rig.p1Origin.z - rig.ssOppOrigin.z;
    const float alen = std::hypot(ax, az);
    if (alen < 1.0f) {
        return;
    }
    ax /= alen;
    az /= alen;
    const float mx = 0.5f * (rig.p1Origin.x + rig.ssOppOrigin.x), mz = 0.5f * (rig.p1Origin.z + rig.ssOppOrigin.z);
    const float d = (cut.x - mx) * ax + (cut.z - mz) * az;
    const detail::Vec3 mirrored{cut.x - 2.0f * d * ax, cut.y, cut.z - 2.0f * d * az};
    if (!learnedHere()) {
        g_ssLearned = {};
        g_ssLearned.origin = rig.p1Origin;
    }
    g_ssLearned.sum.x += mirrored.x;
    g_ssLearned.sum.y += mirrored.y;
    g_ssLearned.sum.z += mirrored.z;
    ++g_ssLearned.count;
    if (!rig.hasSsObject) {
        rig.ssObjectPos = mirrored;
        rig.hasSsObject = true;
        rig.ssAnchorDirty = true;
    }
    std::fprintf(stderr, "[wsr-vr] speedslice spot mirrored=(%.2f,%.2f,%.2f) learnt=%u p1Origin=(%.2f,%.2f) "
                 "oppOrigin=(%.2f,%.2f)\n",
                 mirrored.x, mirrored.y, mirrored.z, g_ssLearned.count, rig.p1Origin.x, rig.p1Origin.z,
                 rig.ssOppOrigin.x, rig.ssOppOrigin.z);
}

bool SwfHideOwnHead(uint32_t charModelAddr) noexcept {
    std::lock_guard<std::mutex> lock(g_policy_mutex);
    const auto& rig = g_policy.swordplay_rig;
    if (rig.showdown) {
        return false;  // the player's own head is never queued (WsrSwfQueueModel_8024e374); enemies come this close
    }
    if (!rig.hasRigPose || !g_policy.last_scene_view_valid || g_policy.camera_mode != CameraMode::FirstPerson ||
        SelectPresentation(g_policy) != VRPresentationMode::ImmersiveRace) {
        return false;
    }
    // RFLiCharModel.posMtx (+0) is the model-view matrix (game camera 0 view * head world); its
    // translation column is the head origin in game view space. Back to world with the captured view.
    const float vx = Memory::ReadFloat32(charModelAddr + 12u);
    const float vy = Memory::ReadFloat32(charModelAddr + 28u);
    const float vz = Memory::ReadFloat32(charModelAddr + 44u);
    if (!detail::IsFiniteFloat(&vx) || !detail::IsFiniteFloat(&vy) || !detail::IsFiniteFloat(&vz)) {
        return false;
    }
    const Mtx34 inv = InvertRigidMtx34(g_policy.last_scene_view);
    const float wx = inv[0] * vx + inv[1] * vy + inv[2] * vz + inv[3];
    const float wy = inv[4] * vx + inv[5] * vy + inv[6] * vz + inv[7];
    const float wz = inv[8] * vx + inv[9] * vy + inv[10] * vz + inv[11];
    const float ex = wx - rig.lastEyePos.x, ez = wz - rig.lastEyePos.z;
    float dEyeSq = ex * ex + ez * ez;
    bool skip = dEyeSq < (10.0f * 10.0f) && std::fabs(wy - rig.lastEyePos.y) < 12.0f;
    if (!skip && rig.hasP1Mii) {
        // Speed Slice moves the eye off P1's own body (speedslice anchor): P1's head is still where
        // the game poses P1.
        const float px = wx - rig.p1Pos.x, pz = wz - rig.p1Pos.z;
        const float dP1Sq = px * px + pz * pz;
        if (dP1Sq < (10.0f * 10.0f) && std::fabs(wy - rig.p1Pos.y) < 12.0f) {
            skip = true;
            dEyeSq = dP1Sq;
        }
    }
    if (skip && rig.hasOppMii) {
        const float ox = wx - rig.oppPos.x, oz = wz - rig.oppPos.z;
        skip = dEyeSq < (ox * ox + oz * oz);
    }
    static uint32_t s_logs = 0;
    if (skip && s_logs < 8u) {
        ++s_logs;
        std::fprintf(stderr, "[wsr-vr] swordplay P1 RFL head skipped model=0x%08X head=(%.2f,%.2f,%.2f) eye=(%.2f,%.2f,%.2f)\n",
                     charModelAddr, wx, wy, wz, rig.lastEyePos.x, rig.lastEyePos.y, rig.lastEyePos.z);
    }
    return skip;
}

}  // namespace mkw::vr
