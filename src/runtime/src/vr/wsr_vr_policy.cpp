// SPDX-License-Identifier: GPL-3.0-or-later
//
// Wii Sports Resort (PAL RZTP01) VR presentation policy and 3D scene/camera
// observation bridge for Aurora OpenXR stereo + floating 2D HUD + VR interpolation.

#include "vr/mkw_vr_policy.h"
#include "vr/mkw_vr_culling.h"
#include "vr/mkw_vr_first_person.h"
#include "vr/openxr_driving.h"
#include "vr/openxr_wii_remote.h"
#include "vr/wsr_vr_scene.h"
#include "vr/wsr_vr_throw.h"
#include "wsr_vr_basketball.h"
#include "wsr_vr_frisbee_dog.h"
#include "wsr_vr_frisbee_golf.h"
#include "wsr_vr_bowling.h"
#include "wsr_vr_golf.h"
#include "wsr_vr_archery.h"
#include "wsr_vr_policy_internal.h"
#include "wsr_vr_skydiving.h"
#include "wsr_vr_wakeboarding.h"
#include "wsr_vr_vehicles.h"
#include "wsr_vr_swordplay.h"
#include "wsr_vr_table_tennis.h"

#include <aurora/aurora.h>
#include <aurora/gfx.h>

#include "guest_function_imports.h"
#include "hle_stubs.h"
#include "guest_interrupt_context.h"
#include "memory.h"
#include "netplay/wsr_netplay.h"
#include "runtime_config.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>
#if defined(__ANDROID__)
#include <sys/system_properties.h>
#endif

namespace mkw::vr {
std::mutex g_policy_mutex;
PolicyState g_policy;
std::atomic<int32_t> g_wsrSceneId{-1};
std::atomic<uint32_t> g_blinkSceneSerial{0u};   // sport scenes created (a new golf hole re-creates scene 14)
std::atomic<uint32_t> g_blinkStanceSerial{0u};  // golf / frisbee golf / archery stance locks

namespace {

// Verified against PAL RZTP01 nw4r::g3d::G3DState::GetCameraMtxPtr (0x801826D0 / func_801826D0.cpp):
// base = 0x807C51F4 (0x807C0000 + 20980), active index = *(u16*)(base + 2),
// matrix ptr = base + idx * 48 + 52.
constexpr uint32_t kG3dCamMtxStateAddr = 0x807C51F4u;

// Scene-change blink (WsrVRTeleportFade). Presented frames are counted there; the guest's fader and freeze draws leave
// the count of the frame they belong to, so a stale value is ignored.
std::atomic<uint32_t> g_blinkPresent{1u};
std::atomic<uint32_t> g_blinkFaderAt{0u};    // g_blinkPresent when the scene fader was last drawn
std::atomic<uint32_t> g_blinkFaderAlpha{0u};
std::atomic<uint32_t> g_blinkFreezeAt{0u};   // ... when the frozen-picture wipe (mgr +0x44) was last active
bool IsSceneImmersiveAllowed(int32_t id) noexcept {
    const auto& allowed = RuntimeConfigFile::VrImmersiveScenes();
    if (!allowed.empty()) {
        return std::find(allowed.begin(), allowed.end(), id) != allowed.end();
    }
    // Verified PAL RZTP01 scene IDs: 0=Boot, 1=Title, 2=SportSelect, 3=MiiSelect, 4=Swordplay, 9=Bowling.
    // Keep Strap/SaveDataLoad (0..1) on the flat virtual screen and run Title/Select + sport scenes
    // (id >= 2) in immersive 3D stereo.
    return id >= 2;
}

bool IsFinitePositive(const float* value) noexcept {
    const uint32_t bits = FloatBits(value);
    return (bits & 0x80000000u) == 0 && (bits & 0x7FFFFFFFu) != 0 &&
           (bits & 0x7F800000u) != 0x7F800000u;
}

MkwVRPolicyConfig SanitizeConfig(const MkwVRPolicyConfig& config) noexcept {
    MkwVRPolicyConfig sanitized = config;
    if (!IsFinitePositive(&sanitized.world_units_per_meter)) {
        sanitized.world_units_per_meter = kDefaultConfig.world_units_per_meter;
    }
    if (!IsFinitePositive(&sanitized.hud_distance_meters)) {
        sanitized.hud_distance_meters = kDefaultConfig.hud_distance_meters;
    }
    if (!IsFinitePositive(&sanitized.hud_width_meters)) {
        sanitized.hud_width_meters = kDefaultConfig.hud_width_meters;
    }
    if (!IsFinitePositive(&sanitized.hud_scale)) {
        sanitized.hud_scale = kDefaultConfig.hud_scale;
    }
    if (!IsFinitePositive(&sanitized.first_person_units_per_meter)) {
        sanitized.first_person_units_per_meter = kDefaultConfig.first_person_units_per_meter;
    }
    return sanitized;
}

bool IsFiniteCamera(const MkwVRCameraObservation& camera) noexcept {
    return camera.valid &&
           std::all_of(camera.view_from_world.begin(), camera.view_from_world.end(),
                       [](const float& value) { return IsFiniteFloat(&value); });
}

bool ObservationsAreCoherent(const MkwVRSceneObservation& scene,
                             const MkwVRCameraObservation& camera) noexcept {
    const uint64_t newer = std::max(scene.guest_frame_index, camera.guest_frame_index);
    const uint64_t older = std::min(scene.guest_frame_index, camera.guest_frame_index);
    return newer - older <= 1;
}

}  // namespace

VRPresentationMode SelectPresentation(const PolicyState& state) noexcept {
    if (!state.config.enabled || !state.session_active) {
        return VRPresentationMode::Desktop;
    }

    if ((state.available_bindings & kMkwVRRequiredImmersiveBindings) !=
            kMkwVRRequiredImmersiveBindings ||
        !state.config.immersive_races || state.startup_cover ||
        !IsSceneImmersiveAllowed(g_wsrSceneId.load(std::memory_order_acquire)) ||
        state.scene.mode != VRSceneMode::Race ||
        (state.scene.local_player_count < 1 || state.scene.local_player_count > 4) ||
        !IsFiniteCamera(state.camera) ||
        !ObservationsAreCoherent(state.scene, state.camera)) {
        return VRPresentationMode::VirtualScreen;
    }

    return VRPresentationMode::ImmersiveRace;
}

namespace {

VRPresentationMode SelectStablePresentation(const PolicyState& state) noexcept {
    if (!state.config.enabled || !state.session_active) {
        return VRPresentationMode::Desktop;
    }

    if ((state.available_bindings & kMkwVRRequiredImmersiveBindings) !=
            kMkwVRRequiredImmersiveBindings ||
        !state.config.immersive_races || state.startup_cover ||
        !IsSceneImmersiveAllowed(g_wsrSceneId.load(std::memory_order_acquire)) ||
        state.scene.mode != VRSceneMode::Race ||
        (state.scene.local_player_count < 1 || state.scene.local_player_count > 4) ||
        !IsFiniteCamera(state.camera)) {
        return VRPresentationMode::VirtualScreen;
    }

    return VRPresentationMode::ImmersiveRace;
}

void AdvanceSafetyGeneration(PolicyState& state) noexcept {
    constexpr uint64_t kMaxSafetyGeneration = (UINT64_MAX >> 2) - 1;
    if (state.safety_generation >= kMaxSafetyGeneration) {
        state.safety_generation = 1;
    } else {
        ++state.safety_generation;
    }
}

template <typename Mutation>
void ApplyPolicyMutation(Mutation&& mutation) noexcept {
    const VRPresentationMode previous = SelectStablePresentation(g_policy);
    mutation();
    if (SelectStablePresentation(g_policy) != previous) {
        AdvanceSafetyGeneration(g_policy);
    }
}

uint64_t MakeContentTag(const PolicyState& state, VRPresentationMode presentation) noexcept {
    static_assert(static_cast<uint64_t>(VRPresentationMode::ImmersiveRace) < 4,
                  "VRPresentationMode must fit in the content tag's reserved bits");
    return (state.safety_generation << 2) | static_cast<uint64_t>(presentation);
}

constexpr MkwVRHookPoint kHookPoints[] = {
    {0x800399E0u, "GX::SetProjection", MkwVRHookCapability::DrawClassification,
     "Observe perspective vs orthographic draws and active nw4r::g3d camera view matrix."},
    {0x8013DAA0u, "nw4r::math::FRUSTUM::IntersectAABB_Ex", MkwVRHookCapability::Culling,
     "Replaced natively (wsr_vr_culling.cpp): reports AABBs partially inside when vr.object_culling is off."},
    {0x801CFB80u, "RP view sphere visibility (RPGrpView::Clipper::Clip equivalent)", MkwVRHookCapability::Culling,
     "Wrapped natively (wsr_vr_culling.cpp): reports every sphere visible when vr.object_culling is off."},
    {0x80102F28u, "RFL::DrawOpaCore", MkwVRHookCapability::DrawClassification,
     "Wrapped natively (wsr_vr_culling.cpp): skips P1's own Mii head in first-person Swordplay."},
    {0x80103434u, "RFL::DrawXluCore", MkwVRHookCapability::DrawClassification,
     "Wrapped natively (wsr_vr_culling.cpp): skips P1's own Mii head in first-person Swordplay."},
};

}  // namespace

Mtx34 InvertRigidMtx34(const Mtx34& m) noexcept {
    const float tx = m[3];
    const float ty = m[7];
    const float tz = m[11];
    return {
        m[0], m[4], m[8], -(m[0] * tx + m[4] * ty + m[8] * tz),
        m[1], m[5], m[9], -(m[1] * tx + m[5] * ty + m[9] * tz),
        m[2], m[6], m[10], -(m[2] * tx + m[6] * ty + m[10] * tz),
    };
}

namespace {

bool TryInvertAffine3x4Double(const Mtx34& m, double out[12]) noexcept {
    const double a = m[0], b = m[1], c = m[2];
    const double d = m[4], e = m[5], f = m[6];
    const double g = m[8], h = m[9], k = m[10];
    const double det = a * (e * k - f * h) - b * (d * k - f * g) + c * (d * h - e * g);
    if (!(std::fabs(det) > 1e-6)) {
        return false;
    }
    const double invDet = 1.0 / det;
    out[0] = (e * k - f * h) * invDet;
    out[1] = (c * h - b * k) * invDet;
    out[2] = (b * f - c * e) * invDet;
    out[4] = (f * g - d * k) * invDet;
    out[5] = (a * k - c * g) * invDet;
    out[6] = (c * d - a * f) * invDet;
    out[8] = (d * h - e * g) * invDet;
    out[9] = (b * g - a * h) * invDet;
    out[10] = (a * e - b * d) * invDet;
    const double tx = m[3], ty = m[7], tz = m[11];
    out[3] = -(out[0] * tx + out[1] * ty + out[2] * tz);
    out[7] = -(out[4] * tx + out[5] * ty + out[6] * tz);
    out[11] = -(out[8] * tx + out[9] * ty + out[10] * tz);
    return true;
}

}  // namespace

Mtx34 InvertAffineMtx34(const Mtx34& m) noexcept {
    double inv[12];
    if (!TryInvertAffine3x4Double(m, inv)) {
        return InvertRigidMtx34(m);
    }
    Mtx34 out{};
    for (int i = 0; i < 12; ++i) {
        out[i] = static_cast<float>(inv[i]);
    }
    return out;
}

namespace {

Mtx34 ComposeAnchorMtx34(const Mtx34& vVr, const Mtx34& vGame) noexcept {
    double inv[12];
    if (!TryInvertAffine3x4Double(vGame, inv)) {
        return MulMtx34(vVr, InvertRigidMtx34(vGame));
    }
    Mtx34 out{};
    for (int r = 0; r < 3; ++r) {
        const double r0 = vVr[r * 4 + 0];
        const double r1 = vVr[r * 4 + 1];
        const double r2 = vVr[r * 4 + 2];
        const double rt = vVr[r * 4 + 3];
        out[r * 4 + 0] = static_cast<float>(r0 * inv[0] + r1 * inv[4] + r2 * inv[8]);
        out[r * 4 + 1] = static_cast<float>(r0 * inv[1] + r1 * inv[5] + r2 * inv[9]);
        out[r * 4 + 2] = static_cast<float>(r0 * inv[2] + r1 * inv[6] + r2 * inv[10]);
        out[r * 4 + 3] = static_cast<float>(r0 * inv[3] + r1 * inv[7] + r2 * inv[11] + rt);
    }
    return out;
}

// World pose of each controller, placed with the Golf stance exactly like ComputeVrSwordWorldMtx
// places the Swordplay hand: rotation from the AIM pose (its -Z is the controller's pointing
// direction), position from the grip. The club shaft runs along aim -Z, as the sword blade does
// (user, run base_1797303020: the axis learned from the two controllers' positions pointed the shaft
// differently on every grab).
}  // namespace

bool GolfHandWorld(const DrivingSnapshot& driving, int hand, const detail::Vec3& eyePos, float yaw, float upm,
                   Mtx34& out) noexcept {
    const auto& h = driving.hands[hand];
    if (!h.grip_valid) {
        return false;
    }
    const auto& r = h.aim_valid ? h.seat_from_aim : h.seat_from_grip;
    const auto& g = h.seat_from_grip;
    const Mtx34 seatFromHand{r[0], r[1], r[2], g[3] * upm, r[4], r[5], r[6], g[7] * upm,
                             r[8], r[9], r[10], g[11] * upm};
    const float c = std::cos(yaw);
    const float s = std::sin(yaw);
    const Mtx34 vVrInv{c, 0.0f, s, eyePos.x, 0.0f, 1.0f, 0.0f, eyePos.y, -s, 0.0f, c, eyePos.z};
    out = MulMtx34(vVrInv, seatFromHand);
    return true;
}

namespace {

bool TryReadActiveG3dCameraView(Mtx34& outView, uint32_t& outAddr) noexcept {
    if (!Memory::Contains(kG3dCamMtxStateAddr, 4u)) {
        return false;
    }
    const uint16_t camIdx = Memory::Read16(kG3dCamMtxStateAddr + 2u);
    if (camIdx >= 32u) {
        return false;
    }
    const uint32_t mtxAddr = kG3dCamMtxStateAddr + static_cast<uint32_t>(camIdx) * 48u + 52u;
    if (!Memory::Contains(mtxAddr, 48u)) {
        return false;
    }
    Mtx34 candidate{};
    for (uint32_t i = 0; i < 12u; ++i) {
        candidate[i] = Memory::ReadFloat32(mtxAddr + i * 4u);
        if (!IsFiniteFloat(&candidate[i])) {
            return false;
        }
    }
    const float row0Sq = candidate[0] * candidate[0] + candidate[1] * candidate[1] + candidate[2] * candidate[2];
    const float row1Sq = candidate[4] * candidate[4] + candidate[5] * candidate[5] + candidate[6] * candidate[6];
    const float row2Sq = candidate[8] * candidate[8] + candidate[9] * candidate[9] + candidate[10] * candidate[10];
    if ((row0Sq + row1Sq + row2Sq) <= 0.1f) {
        return false;
    }
    const float tx = candidate[3];
    const float ty = candidate[7];
    const float tz = candidate[11];
    if ((tx * tx + ty * ty + tz * tz) < 1.0e-4f) {
        return false;
    }
    const float cx = -(candidate[0] * tx + candidate[4] * ty + candidate[8] * tz);
    const float cy = -(candidate[1] * tx + candidate[5] * ty + candidate[9] * tz);
    const float cz = -(candidate[2] * tx + candidate[6] * ty + candidate[10] * tz);
    // Plausibility bound only. Showdown's camera follows P1 across the island (P1 at
    // (1378,799,-7494) and (-585,739,-1456) in run base_1797158625); the old 400 u bound rejected
    // every Showdown camera, leaving a stale view at (0,0,100) and the player in the sky.
    // Skydiving picked in Sport Select starts 24000 u up and up to 41400 u from the origin (the opening's: 14000 u up):
    // with the old bound the eyes kept the view of the scene's first frame for most of the fall.
    const float bound = g_wsrSceneId.load(std::memory_order_acquire) == 17 ? 100000.0f : 20000.0f;
    if ((cx * cx + cy * cy + cz * cz) > (bound * bound)) {
        return false;
    }
    outView = candidate;
    outAddr = mtxAddr;
    return true;
}

} // namespace

void MkwVRPolicyReset() noexcept {
    std::lock_guard<std::mutex> lock(g_policy_mutex);
    g_policy = PolicyState{};
}

void MkwVRPolicyConfigure(const MkwVRPolicyConfig& config) noexcept {
    std::lock_guard<std::mutex> lock(g_policy_mutex);
    ApplyPolicyMutation([&] { g_policy.config = SanitizeConfig(config); });
}

void MkwVRPolicySetSessionActive(bool active) noexcept {
    std::lock_guard<std::mutex> lock(g_policy_mutex);
    ApplyPolicyMutation([&] { g_policy.session_active = active; });
}

void MkwVRPolicyNoteRaceEntered() noexcept {
    std::lock_guard<std::mutex> lock(g_policy_mutex);
    ++g_policy.race_serial;
}

bool MkwVRPolicyImmersiveWanted(const MkwVRPolicySnapshot& snapshot) noexcept {
    return snapshot.config.enabled && snapshot.config.immersive_races &&
           snapshot.scene.mode == VRSceneMode::Race && snapshot.scene.local_human &&
           snapshot.scene.local_player_count >= 1 && snapshot.scene.local_player_count <= 4;
}

bool MkwVRPolicySessionActive() noexcept {
    std::lock_guard<std::mutex> lock(g_policy_mutex);
    return g_policy.session_active;
}

void MkwVRPolicySetAvailableBindings(uint32_t bindings) noexcept {
    std::lock_guard<std::mutex> lock(g_policy_mutex);
    ApplyPolicyMutation([&] { g_policy.available_bindings = bindings; });
}

void MkwVRPolicyPublishScene(const MkwVRSceneObservation& scene) noexcept {
    std::lock_guard<std::mutex> lock(g_policy_mutex);
    if (scene.local_player_count != g_policy.scene.local_player_count) {
        AdvanceSafetyGeneration(g_policy);
    }
    ApplyPolicyMutation([&] {
        if (scene.mode != VRSceneMode::Race || g_policy.scene.mode != VRSceneMode::Race) {
            g_policy.camera.valid = false;
        }
        g_policy.scene = scene;
    });
}

void MkwVRPolicyPublishRaceCamera(const MkwVRCameraObservation& camera) noexcept {
    std::lock_guard<std::mutex> lock(g_policy_mutex);
    ApplyPolicyMutation([&] {
        g_policy.camera = camera;
        g_policy.camera.valid = IsFiniteCamera(camera);
    });
}

void MkwVRPolicyInvalidateRaceCamera() noexcept {
    std::lock_guard<std::mutex> lock(g_policy_mutex);
    ApplyPolicyMutation([&] { g_policy.camera.valid = false; });
}

void MkwVRPolicySetFirstPersonEngaged(bool engaged) noexcept {
    std::lock_guard<std::mutex> lock(g_policy_mutex);
    g_policy.first_person_engaged = engaged;
}

void MkwVRPolicySetFirstPersonUnitsPerMeter(float units_per_meter) noexcept {
    std::lock_guard<std::mutex> lock(g_policy_mutex);
    if (IsFinitePositive(&units_per_meter)) {
        g_policy.config.first_person_units_per_meter = units_per_meter;
    }
}

void MkwVRPolicySetImmersiveRaces(bool enabled) noexcept {
    std::lock_guard<std::mutex> lock(g_policy_mutex);
    ApplyPolicyMutation([&] { g_policy.config.immersive_races = enabled; });
}

void MkwVRPolicySetStartupCover(bool visible) noexcept {
    std::lock_guard<std::mutex> lock(g_policy_mutex);
    if (g_policy.startup_cover != visible) {
        ApplyPolicyMutation([&] { g_policy.startup_cover = visible; });
    }
}

MkwVRPolicySnapshot MkwVRPolicyGetSnapshot() noexcept {
    std::lock_guard<std::mutex> lock(g_policy_mutex);
    MkwVRPolicySnapshot snapshot;
    snapshot.presentation = SelectPresentation(g_policy);
    snapshot.config = g_policy.config;
    snapshot.scene = g_policy.scene;
    snapshot.camera = g_policy.camera;
    snapshot.available_bindings = g_policy.available_bindings;
    snapshot.session_active = g_policy.session_active;
    snapshot.race_serial = g_policy.race_serial;
    snapshot.first_person_engaged =
        g_policy.first_person_engaged && snapshot.presentation == VRPresentationMode::ImmersiveRace;
    snapshot.safety_generation = g_policy.safety_generation;
    snapshot.content_tag = MakeContentTag(g_policy, snapshot.presentation);
    return snapshot;
}

VRDrawClass MkwVRPolicyClassifyDraw(const MkwVRDrawObservation& draw) noexcept {
    if (draw.pass == VRDrawPass::PostProcess) {
        return VRDrawClass::PostProcess;
    }
    switch (draw.projection) {
    case VRProjectionKind::Perspective:
        return VRDrawClass::PerspectiveWorld;
    case VRProjectionKind::Orthographic:
        return VRDrawClass::OrthographicHud;
    case VRProjectionKind::Unknown:
        return VRDrawClass::Unknown;
    }
    return VRDrawClass::Unknown;
}

VRDrawRoute MkwVRPolicyRouteDraw(VRDrawClass draw_class,
                                 const MkwVRPolicySnapshot& snapshot) noexcept {
    switch (snapshot.presentation) {
    case VRPresentationMode::Desktop:
        return VRDrawRoute::DesktopPassthrough;
    case VRPresentationMode::VirtualScreen:
        return VRDrawRoute::VirtualScreen;
    case VRPresentationMode::ImmersiveRace:
        break;
    }

    switch (draw_class) {
    case VRDrawClass::PerspectiveWorld:
        return VRDrawRoute::StereoWorld;
    case VRDrawClass::OrthographicHud:
        return VRDrawRoute::HeadLockedHud;
    case VRDrawClass::PostProcess:
        return VRDrawRoute::PerEyePostProcess;
    case VRDrawClass::Unknown:
        return VRDrawRoute::Unclassified;
    }
    return VRDrawRoute::Unclassified;
}

const MkwVRHookPoint* MkwVRPolicyHookPoints(std::size_t* count) noexcept {
    if (count != nullptr) {
        *count = sizeof(kHookPoints) / sizeof(kHookPoints[0]);
    }
    return kHookPoints;
}

void MkwVRInstrumentationInitialize() noexcept {
    MkwVRPolicySetAvailableBindings(kMkwVRRequiredImmersiveBindings | MkwVRBindingCulling);
}

int32_t WsrVRCurrentSceneId() noexcept {
    return g_wsrSceneId.load(std::memory_order_acquire);
}

void WsrVRObserveSceneCreate(int32_t id) noexcept {
    std::fprintf(stderr, "[wsr-vr] createScene id=%d\n", id);
    const int32_t prev = g_wsrSceneId.load(std::memory_order_acquire);
    if (prev != id) {
        PngTelemetryReset();
    }
    if (prev != id) {
        std::fprintf(stderr, "[wsr-vr] scene %d -> %s\n", id,
                     IsSceneImmersiveAllowed(id) ? "immersive" : "virtual-screen");
    }
    if (id >= 4) {
        g_blinkSceneSerial.fetch_add(1u, std::memory_order_acq_rel);
    }
    aurora_set_stereo_hud_follow(id != 2 && id != 3);
    // User, 2026-12-22: "lock the hud in place for bowling"; 2026-12-24, in Archery: "lock the HUD in place".
    // Same day: "Lock the HUD on both Frisbee Golf and Frisbee dog. Make sure the HUD rotates with the direction change
    // in Frisbee Golf" (DglPublishHudYawLocked).
    aurora_set_stereo_hud_follow_locked(id == 9 || id == 6 || id == 7 || id == 12 || id == 15 || IsVehScene(id));
    aurora_set_stereo_hud_locked_yaw(0.0f);
    // User, 2026-12-24, in Archery: "the wind 3d arrow is invisible" (WS2_arc_windArrow, a small view over the HUD).
    aurora_set_stereo_hud_models(id == 6);
    std::lock_guard<std::mutex> lock(g_policy_mutex);
    if (prev != id) {
        g_policy.swordplay_rig = {};
        g_policy.sp_start_stagepos = 0;
        g_policy.arc_turn_avatars.fill(0);
        g_golf = {};
        g_bowl = {};
        g_bowlFirstPerson.store(false, std::memory_order_relaxed);
        g_bowlWideHalf.store(0.0f, std::memory_order_relaxed);
        g_bowlLineAngle.store(0.0f, std::memory_order_relaxed);
        g_png_census_reset.store(true, std::memory_order_release);
        g_png = {};
        if (id == 11) {
            // Table Tennis starts at the player's normal spot (user 2026-12-23: "starts in a third person view").
            // The player's end is z- and the Mii stands at (0,-6,-26) facing +Z in every logged run.
            g_png.side = -1;
            g_png.yaw = 3.14159265f;
            g_png.stancePos = {0.0f, -6.0f, -26.0f};
            g_png.hasStance = true;
        }
        g_pngFirstPerson.store(false, std::memory_order_relaxed);
        g_fld = {};
        g_fldBlockPickupB.store(false, std::memory_order_release);
        g_fldForceCenterPtr.store(false, std::memory_order_release);
        g_fldHidePointer.store(0, std::memory_order_relaxed);
        g_fldMenuPointer.store(false, std::memory_order_relaxed);
        g_dgl = {};
        g_arc = {};
        g_bsk = {};
        g_bskFirstPerson.store(false, std::memory_order_relaxed);
        g_bskHoldsBall.store(false, std::memory_order_relaxed);
        g_omk = {};
        g_omkFirstPerson.store(false, std::memory_order_relaxed);
        g_wkb = {};
        g_wkbFirstPerson.store(false, std::memory_order_relaxed);
        VehSceneReset();
    }
    if (id == 4) {
        // A rematch creates scene 4 again with new fighters.
        g_policy.swordplay_rig = {};
        g_policy.sp_start_stagepos = 0;
        g_swfDuelStageSeen.store(false, std::memory_order_relaxed);
        WsrVRSwordplayFight(false);
        g_swfViewReady.store(false, std::memory_order_relaxed);
    }
    // TEMP (Table Tennis shadows, user 2026-12-17 screenshot: a dark soft-edged circle of grass around the table
    // and the hidden player Mii's shadow): leave out the EGG ShadowTexture ground overlays in scene 11 (user,
    // run base_1797555962: "Shadows are fixed"; only the 4-vertex overlay quads are dropped).
    aurora_set_skip_shadow_overlays(id == 11);
    // The skydive draws its far and near layers with a depth reset between them.
    aurora_set_stereo_layered_world(id == 17);
    // Quest memory (run 2026-12-17: graphics memory stepped up at every scene change until lmkd killed the game):
    // drop the previous scene's cached texture conversions.
    aurora_request_texture_cache_trim();
    ApplyPolicyMutation([&] { g_wsrSceneId.store(id, std::memory_order_release); });
}

void ReadResMdlName(uint32_t resMdl, char* out, size_t cap) noexcept {
    out[0] = '\0';
    const uint32_t nameOff = Memory::Read32(resMdl + 0x48u);
    if (nameOff == 0u || nameOff > 0x02000000u || !Memory::Contains(resMdl + nameOff, 1u)) {
        return;
    }
    size_t i = 0;
    for (; i + 1 < cap; ++i) {
        const uint8_t c = Memory::Read8(resMdl + nameOff + static_cast<uint32_t>(i));
        if (c < 0x20u || c > 0x7Eu) {
            break;
        }
        out[i] = static_cast<char>(c);
    }
    out[i] = '\0';
}

// General affine 3x4 inverse (rotation may carry scale). False when singular.
bool InvertAffineMtx34(const Mtx34& m, Mtx34& out) noexcept {
    const float a = m[0], b = m[1], c = m[2], d = m[4], e = m[5], f = m[6], g = m[8], h = m[9], i = m[10];
    const float A = e * i - f * h, B = -(d * i - f * g), C = d * h - e * g;
    const float det = a * A + b * B + c * C;
    if (!(std::fabs(det) > 1e-8f)) {
        return false;
    }
    const float r = 1.0f / det;
    out = {A * r, -(b * i - c * h) * r, (b * f - c * e) * r, 0.0f,
           B * r, (a * i - c * g) * r,  -(a * f - c * d) * r, 0.0f,
           C * r, -(a * h - b * g) * r, (a * e - b * d) * r,  0.0f};
    out[3] = -(out[0] * m[3] + out[1] * m[7] + out[2] * m[11]);
    out[7] = -(out[4] * m[3] + out[5] * m[7] + out[6] * m[11]);
    out[11] = -(out[8] * m[3] + out[9] * m[7] + out[10] * m[11]);
    return true;
}

void WsrVRObserveScnMdlPosture(uint32_t scnMdlAddr, uint32_t parentMtxAddr) noexcept {
    const int32_t sceneId = g_wsrSceneId.load(std::memory_order_acquire);
    if (sceneId == 7 && scnMdlAddr != 0u && Memory::Contains(scnMdlAddr, 0xECu)) {
        const uint32_t fldResMdl = Memory::Read32(scnMdlAddr + 0xE8u);
        if (fldResMdl != 0u && Memory::Contains(fldResMdl, 0x80u) && Memory::Read32(fldResMdl) == 0x4D444C30u) {
            FldObservePosture(scnMdlAddr, fldResMdl, parentMtxAddr);
        }
        return;
    }
    if (sceneId == 17 && scnMdlAddr != 0u && Memory::Contains(scnMdlAddr, 0xECu)) {
        const uint32_t omkResMdl = Memory::Read32(scnMdlAddr + 0xE8u);
        if (omkResMdl != 0u && Memory::Contains(omkResMdl, 0x80u) && Memory::Read32(omkResMdl) == 0x4D444C30u) {
            OmkObservePosture(scnMdlAddr, omkResMdl);
        }
        return;
    }
    if (sceneId == 8 && scnMdlAddr != 0u && Memory::Contains(scnMdlAddr, 0xECu)) {
        const uint32_t bskResMdl = Memory::Read32(scnMdlAddr + 0xE8u);
        if (bskResMdl != 0u && Memory::Contains(bskResMdl, 0x80u) && Memory::Read32(bskResMdl) == 0x4D444C30u) {
            BskObservePosture(scnMdlAddr, bskResMdl, parentMtxAddr);
        }
        return;
    }
    if (sceneId == 15 && scnMdlAddr != 0u && Memory::Contains(scnMdlAddr, 0xECu)) {
        const uint32_t dglResMdl = Memory::Read32(scnMdlAddr + 0xE8u);
        if (dglResMdl != 0u && Memory::Contains(dglResMdl, 0x80u) && Memory::Read32(dglResMdl) == 0x4D444C30u) {
            DglObservePosture(scnMdlAddr, dglResMdl, parentMtxAddr);
        }
        return;
    }
    if (sceneId == 6 && scnMdlAddr != 0u && Memory::Contains(scnMdlAddr, 0xECu)) {
        const uint32_t arcResMdl = Memory::Read32(scnMdlAddr + 0xE8u);
        if (arcResMdl != 0u && Memory::Contains(arcResMdl, 0x80u) && Memory::Read32(arcResMdl) == 0x4D444C30u) {
            ArcObservePosture(scnMdlAddr, arcResMdl, parentMtxAddr);
        }
        return;
    }
    if (sceneId == 14 && scnMdlAddr != 0u && Memory::Contains(scnMdlAddr, 0xECu)) {
        const uint32_t glfResMdl = Memory::Read32(scnMdlAddr + 0xE8u);
        if (glfResMdl != 0u && Memory::Contains(glfResMdl, 0x80u) && Memory::Read32(glfResMdl) == 0x4D444C30u) {
            GolfPostureCensus(scnMdlAddr, glfResMdl);
            GolfObservePosture(scnMdlAddr, glfResMdl);
        }
        return;
    }
    if (sceneId == 9 && scnMdlAddr != 0u && Memory::Contains(scnMdlAddr, 0xECu)) {
        const uint32_t bwlResMdl = Memory::Read32(scnMdlAddr + 0xE8u);
        if (bwlResMdl != 0u && Memory::Contains(bwlResMdl, 0x80u) && Memory::Read32(bwlResMdl) == 0x4D444C30u) {
            BowlingPostureCensus(scnMdlAddr, bwlResMdl);
            BowlObservePosture(scnMdlAddr, bwlResMdl);
            BowlDriveBall(scnMdlAddr, bwlResMdl, parentMtxAddr);
        }
        return;
    }
    if (sceneId == 11 && scnMdlAddr != 0u && Memory::Contains(scnMdlAddr, 0xECu)) {
        const uint32_t pngResMdl = Memory::Read32(scnMdlAddr + 0xE8u);
        if (pngResMdl != 0u && Memory::Contains(pngResMdl, 0x80u) && Memory::Read32(pngResMdl) == 0x4D444C30u) {
            PingPongPostureCensus(scnMdlAddr, pngResMdl);
            PngObservePosture(scnMdlAddr, pngResMdl, parentMtxAddr);
        }
        return;
    }
    if (sceneId != 4 || scnMdlAddr == 0 || !Memory::Contains(scnMdlAddr, 0xECu)) {
        return;
    }
    SwfObservePosture(scnMdlAddr, parentMtxAddr);
}

} // namespace mkw::vr

// No replays in VR Table Tennis or Swordplay (user 2026-12-17: "let's remove replays, they're really buggy in
// every sport in vr"). Both sports run the replay as one step of their match sequence (main.dol):
//  - Table Tennis 0x804802E8 (PTMF in the match-sequence table at 0x806DB6E0; referee *(r13-0x2988)).
//  - Swordplay 0x80630EB0 (referee *(r13-0x2130)).
// Each step's first call (label 0x21C / 0x35C) starts the playback; when it is done it ends the same way:
// camera +0x40 = an sda2 float, the wipe 0x80267084(*(r13-0x32C8), 6, 2, 1, 0), 0x802B7528(0x3C), then the next
// state: Table Tennis 0x80461854(*(this+4), 0x80471318(*(ref+0x180)) ? 7 : 3) (0x804805E4..0x8048065C);
// Swordplay 0x806048B0(*(this+4), *(*(ref+0x17C)+0x10) == 3 ? 0xA : 4) (0x80631264..0x806312D8).
// In a VR session the wrappers run only that ending, on the step's first call, so no playback is shown.
namespace {
bool WsrReplaySkipEnding(CpuContext* ctx, uint32_t ref, uint32_t camFloatSda2, const char* sport) {
    const uint32_t wipe = Memory::Read32(ctx->gpr[13] - 0x32C8u);
    if (ref == 0u || !Memory::Contains(ref, 0x200u)) {
        return false;
    }
    const uint32_t cam = Memory::Read32(ref + 0x158u);
    if (cam != 0u && Memory::Contains(cam + 0x40u, 4u)) {
        Memory::WriteFloat32(cam + 0x40u, Memory::ReadFloat32(ctx->gpr[2] + camFloatSda2));
    }
    // The vanilla ending's wipe (type 6) is left out: in VR every type-6 wipe is skipped (WsrWipeStart_80267084).
    (void)wipe;
    ctx->gpr[3] = 0x3Cu;
    MKW_GUEST_FUNC(802B7528)(ctx);
    static std::atomic<uint32_t> s_logs{0};
    if (s_logs.fetch_add(1u) < 16u) {
        std::fprintf(stderr, "[wsr-vr] %s replay skipped (VR)\n", sport);
    }
    return true;
}
}  // namespace

extern "C" void WsrPngReplay_804802e8(CpuContext* ctx) {
    if (mkw::vr::WsrVRCurrentSceneId() == 11 && ctx->gpr[13] != 0u) {
        const uint32_t replayRef = Memory::Read32(ctx->gpr[13] - 0x2988u);
        mkw::vr::PngTelemetryReplay(replayRef);
    }
    // Diagnostic toe-hold for the live flow: debug.viisports.skip_png_replay=0 (Android) / WSR_PNG_REPLAY_SKIP=0
    // runs the vanilla replay instead of the VR skip (used to A/B the post-point state machine).
    static const bool replaySkipOn = [] {
#if defined(__ANDROID__)
        return [] {
            char value[PROP_VALUE_MAX]{};
            const int n = __system_property_get("debug.viisports.skip_png_replay", value);
            return n == 0 || value[0] != '0';
        }();
#else
        const char* env = std::getenv("WSR_PNG_REPLAY_SKIP");
        return env == nullptr || env[0] != '0';
#endif
    }();
    if (replaySkipOn && mkw::vr::WsrVRCurrentSceneId() == 11 && mkw::vr::MkwVRPolicySessionActive()) {
        const CpuContext saved = *ctx;
        const uint32_t self = ctx->gpr[3];
        const uint32_t ref = Memory::Read32(ctx->gpr[13] - 0x2988u);
        if (self != 0u && Memory::Contains(self, 8u) && WsrReplaySkipEnding(ctx, ref, 0x14C0u, "png")) {
            ctx->gpr[3] = Memory::Read32(ref + 0x180u);
            MKW_GUEST_FUNC(80471318)(ctx);
            const uint32_t next = ctx->gpr[3] != 0u ? 7u : 3u;
            ctx->gpr[3] = Memory::Read32(self + 4u);
            ctx->gpr[4] = next;
            MKW_GUEST_FUNC(80461854)(ctx);
            *ctx = saved;
            return;
        }
        *ctx = saved;
    }
    MKW_GUEST_FUNC(804802E8)(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x804802E8, WsrPngReplay_804802e8, "WsrPngReplay_804802e8");

extern "C" void WsrSwfReplay_80630eb0(CpuContext* ctx) {
    if (mkw::vr::WsrVRCurrentSceneId() == 4 && mkw::vr::MkwVRPolicySessionActive()) {
        const CpuContext saved = *ctx;
        const uint32_t self = ctx->gpr[3];
        const uint32_t ref = Memory::Read32(ctx->gpr[13] - 0x2130u);
        const uint32_t match = ref != 0u && Memory::Contains(ref, 0x200u) ? Memory::Read32(ref + 0x17Cu) : 0u;
        if (self != 0u && Memory::Contains(self, 8u) && match != 0u && Memory::Contains(match, 0x20u) &&
            WsrReplaySkipEnding(ctx, ref, 0x6EDCu, "swf")) {
            ctx->gpr[3] = Memory::Read32(self + 4u);
            ctx->gpr[4] = Memory::Read32(match + 0x10u) == 3u ? 0xAu : 4u;
            MKW_GUEST_FUNC(806048B0)(ctx);
            *ctx = saved;
            return;
        }
        *ctx = saved;
    }
    MKW_GUEST_FUNC(80630EB0)(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x80630EB0, WsrSwfReplay_80630eb0, "WsrSwfReplay_80630eb0");

// No type-6 screen wipes in VR Table Tennis or Swordplay (user 2026-12-17, run base_1797543221: "Both sports still
// do a weird fade on the overlay plane. Also, the play Mii is visible in both sports": at the end of a point or
// round, on the overlay plane, only around the fade). 0x80267084(mgr *(r13-0x32C8), type r4, colour/speed r5,
// duration r6, fader slot r7) starts a wipe: 0x802671C0 finds or takes the manager's entry for the type
// (3 entries of 12 bytes at mgr+0x18, type byte +0x1C, flags +0x1E), then fader slot mgr+0x3C+4*r7 vtable +0x18
// starts it (mode byte sda2-0x4198[r5], duration halfword 0x80667478[6*r5 + 2*r6], colour 0x807CF810[r5]).
// Type 6 (only calls with r4 = 6 in main.dol: Table Tennis 0x804801F4..0x80481DB8, Swordplay
// 0x8062F5F0..0x8064CA10, shared 0x8038F404..0x803911BC) copies the full 608x456 flat frame (atlas copytex
// 608x456 fmt 4, logged just before "png replay skipped") and fades it out: that copy is the game camera's
// view, the player's Mii included, and it lands on the flat overlay plane. In a VR session in scenes 4 and 11
// the call is skipped, so the fader stays idle; the game's waits (0x80267000 "fading" = 0, 0x80267050
// "done" = 1) pass at once.
extern "C" void WsrWipeStart_80267084(CpuContext* ctx) {
    const int scene = mkw::vr::WsrVRCurrentSceneId();
    if (ctx->gpr[4] == 6u && (scene == 4 || scene == 11) && mkw::vr::MkwVRPolicySessionActive()) {
        static std::atomic<uint32_t> s_logs{0};
        if (s_logs.fetch_add(1u) < 24u) {
            std::fprintf(stderr, "[wsr-vr] wipe type 6 skipped (VR) scene=%d r5=%u r6=%u slot=%u lr=0x%08X\n", scene,
                         ctx->gpr[5], ctx->gpr[6], ctx->gpr[7], static_cast<uint32_t>(ctx->lr));
        }
        return;
    }
    // Basketball's cut to its shooting camera (call at 0x80505F50 in the Pickup carrier state 0x80505E60): the headset
    // keeps its own view, and the player is aiming by then.
    if (scene == 8 && static_cast<uint32_t>(ctx->lr) == 0x80505F54u && mkw::vr::WsrVRBskFirstPersonActive()) {
        return;
    }
    MKW_GUEST_FUNC(80267084)(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x80267084, WsrWipeStart_80267084, "WsrWipeStart_80267084");

// User, 2026-12-23: "There's a flat plane that shows up right before teleporting in some sports ... It shows the vanilla
// view for just a split second", and "on the main menu it has a white out transition ... Remove those". The wipe
// manager's draw 0x80267228 draws its faders through vtable +0x14: slots +0x3C / +0x40 (vtable 0x806BAAA8, draw
// 0x80265D08: a copy of the flat picture, faded to a colour or cross-faded) and +0x44 (vtable 0x806BAA80, draw
// 0x8026576C: the frozen flat picture). In VR neither is drawn. They still run: their calc (vtable +0x0C) sets the
// "covered" bytes that Golf 0x803F7E48, the menus 0x80279BBC and others wait for, and the draws store nothing.
extern "C" void WsrWipeDraw_80265d08(CpuContext* ctx) {
    const int scene = mkw::vr::WsrVRCurrentSceneId();
    if (scene >= 2 && mkw::vr::MkwVRPolicySessionActive()) {
        static std::atomic<uint32_t> s_logs{0};
        const uint32_t obj = ctx->gpr[3];
        if (Memory::Read8(obj + 4u) != 0u && s_logs.fetch_add(1u) < 12u) {
            std::fprintf(stderr, "[wsr-vr] wipe picture hidden (VR) scene=%d obj=0x%08X mode=%u\n", scene, obj,
                         Memory::Read8(obj + 0x16u));
        }
        return;
    }
    MKW_GUEST_FUNC(80265D08)(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x80265D08, WsrWipeDraw_80265d08, "WsrWipeDraw_80265d08");

extern "C" void WsrFreezeDraw_8026576c(CpuContext* ctx) {
    const int scene = mkw::vr::WsrVRCurrentSceneId();
    if (scene >= 2 && mkw::vr::MkwVRPolicySessionActive()) {
        if (Memory::Read8(ctx->gpr[3] + 4u) == 1u) {
            // The game draws little or no 3D under the frozen picture: the eyes go black instead.
            mkw::vr::g_blinkFreezeAt.store(mkw::vr::g_blinkPresent.load(std::memory_order_relaxed),
                                           std::memory_order_release);
        }
        return;
    }
    MKW_GUEST_FUNC(8026576C)(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x8026576C, WsrFreezeDraw_8026576c, "WsrFreezeDraw_8026576c");

// Scene-change fader (vtable 0x806B98B8, draw 0x8023BC78; colour bytes +0x10..+0x12, alpha +0x13). The game makes it
// white for some changes (0x8022F074 with colour 0xFFFFFFFF, e.g. 0x801CF28C, 0x801E72C8; set by 0x80230888). In VR a
// white one is not drawn, and in the sports its alpha also darkens the eyes, so every change out of or into a sport
// goes through black.
extern "C" void WsrSceneFaderDraw_8023bc78(CpuContext* ctx) {
    const int scene = mkw::vr::WsrVRCurrentSceneId();
    if (scene >= 2 && mkw::vr::MkwVRPolicySessionActive()) {
        const uint32_t obj = ctx->gpr[3];
        const uint32_t alpha = Memory::Read8(obj + 0x13u);
        const bool white = Memory::Read8(obj + 0x10u) >= 0x80u && Memory::Read8(obj + 0x11u) >= 0x80u &&
                           Memory::Read8(obj + 0x12u) >= 0x80u;
        if (alpha != 0u && scene >= 4) {
            const uint32_t present = mkw::vr::g_blinkPresent.load(std::memory_order_relaxed);
            // Two faders may be drawn in one frame: keep the darker.
            const uint32_t before = mkw::vr::g_blinkFaderAt.load(std::memory_order_relaxed) == present
                                        ? mkw::vr::g_blinkFaderAlpha.load(std::memory_order_relaxed)
                                        : 0u;
            mkw::vr::g_blinkFaderAlpha.store(std::max(before, alpha), std::memory_order_relaxed);
            mkw::vr::g_blinkFaderAt.store(present, std::memory_order_release);
        }
        if (scene >= 4) {
            // In VR sports, composite/teleport fade darkens both eyes smoothly. Still drawing the
            // guest's flat 2D fade quad onto hudScreen puts an opaque black box in the middle of the FOV.
            return;
        }
        if (white) {
            static std::atomic<uint32_t> s_logs{0};
            if (alpha != 0u && s_logs.fetch_add(1u) < 40u) {
                std::fprintf(stderr, "[wsr-vr] white scene fade hidden (VR) scene=%d alpha=%u\n", scene, alpha);
            }
            return;
        }
    }
    MKW_GUEST_FUNC(8023BC78)(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x8023BC78, WsrSceneFaderDraw_8023bc78, "WsrSceneFaderDraw_8023bc78");

namespace mkw::vr {
// The controller that plays the Wii Remote (0 left, 1 right): the left one for a left-handed Basketball player, the
// sword hand in Swordplay.
int WsrVRRemoteHand() noexcept {
    if (WsrVRSwfFirstPersonActive()) {
        return g_swfSwordHand.load(std::memory_order_relaxed) == 0 ? 0 : 1;
    }
    return WsrVRBskFirstPersonActive() && g_bskLeftHanded.load(std::memory_order_relaxed) ? 0 : 1;
}

// TEMP diagnostic: while armed (ring-out start, periodically during a ring-out, and once after A
// unlocks a round), log every projection set in the frame with its viewport and, for perspective,
// the active g3d camera index/position (G3DState camera table at 0x807C51F4, see
// TryReadActiveG3dCameraView). Used to see which views/cameras the ring-out sequence draws.
void WsrVRObserveViewport(bool perspective, const float* vp) noexcept {
    std::lock_guard<std::mutex> lock(g_policy_mutex);
    const int insetScene = g_wsrSceneId.load(std::memory_order_acquire);
    if (insetScene == 2 || insetScene == 3 || insetScene == 14 || insetScene == 9 || insetScene == 11 ||
        insetScene == 6 || insetScene == 7 || insetScene == 8 || insetScene == 12 || insetScene == 15 || IsVehScene(insetScene)) {
        // TEMP (Golf watch): each distinct viewport once (cap 40), to place the hole map.
        // Also Bowling (scene 9): the pin ScnMdls are drawn from several cameras (bwl-pin VIEW z -16, -199,
        // -229, and from y +117), so which viewports the frame draws into.
        static float s_seen[40][4];
        static uint32_t s_seenCount = 0;
        bool seen = false;
        for (uint32_t i = 0; i < s_seenCount && !seen; ++i) {
            seen = std::fabs(s_seen[i][0] - vp[0]) < 0.5f && std::fabs(s_seen[i][1] - vp[1]) < 0.5f &&
                   std::fabs(s_seen[i][2] - vp[2]) < 0.5f && std::fabs(s_seen[i][3] - vp[3]) < 0.5f;
        }
        if (!seen && s_seenCount < 40u) {
            std::copy(vp, vp + 4, s_seen[s_seenCount++]);
            std::fprintf(stderr, "[wsr-vr] %s viewport (%.0f,%.0f %.0fx%.0f) persp=%d f=%llu\n",
                         (insetScene == 2 || insetScene == 3)
                             ? "menu"
                             : (insetScene == 9
                                    ? "bwl"
                                    : (insetScene == 11 ? "png"
                                                        : (insetScene == 8 ? "bsk" : insetScene == 6 ? "arc" : insetScene == 7 ? "fld" : insetScene == 12 ? "wkb" : IsVehScene(insetScene) ? "veh"
                                                                           : (insetScene == 15 ? "dgl" : "golf")))),
                         vp[0], vp[1], vp[2], vp[3], perspective ? 1 : 0,
                         static_cast<unsigned long long>(g_policy.guest_frame_counter));
        }
    }
    if (insetScene == 2 || insetScene == 3 || insetScene == 4 || insetScene == 14 || insetScene == 11 ||
        insetScene == 6 || insetScene == 7 || insetScene == 8 || insetScene == 12 || insetScene == 15 || IsVehScene(insetScene)) {
        // Guest frame is 608x456 in every Swordplay and Golf log (main viewport (0,0 608x456)). A viewport that
        // starts inside the frame away from its origin and covers less than it is a PIP inset; render-to-
        // texture bakes always start at (0,0) and the letterbox band starts below the frame, so neither matches.
        // Golf only takes small insets (its 120x80 / 59x80 hole map passes, glf-pass), not the 608x72 band.
        constexpr float kFrameW = 608.0f;
        constexpr float kFrameH = 456.0f;
        float l = vp[0], t = vp[1];
        float r = std::min(vp[0] + vp[2], kFrameW), b = std::min(vp[1] + vp[3], kFrameH);
        const float clampedW = r - l;
        const float clampedH = b - t;
        // Netplay 2P split-screen panes (vertical 304x456 / widescreen 341x456, or horizontal 608x228)
        // must never be excluded as PIP insets or offscreen bakes, otherwise the local eye loses its entire 3D world.
        const bool netplay2p = mkw::netplay::IsNetplayEnabled() && mkw::netplay::PlayerCount() >= 2u;
        const bool isSplitPane =
            netplay2p && clampedW >= 200.0f && clampedH >= 200.0f &&
            ((clampedW < 450.0f && clampedH >= 350.0f) || (clampedH < 300.0f && clampedW >= 400.0f));
        // Golf: only the 2D hole map (ortho viewport (432,168 145x250) in runs base_1797303020 / 303578).
        // The 59x80 (at (0..25,19) and (529,108)) and 120x80 (at (488,376)) insets are the wind and lie
        // gauges, which stay in the HUD; they set ortho projections in their viewports too, so the map is
        // told apart by its height (at least 30 % of the frame).
        // Also the top-left wind gauge's 59x80 viewport ((0..25,19) as it slides in), whose 2D part
        // N_wind_00 WsrGolfLytPaneDraw_801976b0 already leaves out (user 2026-12-16: the wind is on the
        // wrist panel's map); the eyes leave out its 3D arrow too. Lie gauges (529,108) / (488,376) stay.
        // Golf and Frisbee Golf bakes at the EFB origin (400x400 in run base_1798014575, and smaller): the red shape at
        // the top right (user 2026-12-23), as in Table Tennis and Swordplay. One viewport-only rect covers them all.
        const bool golfBake = (insetScene == 14 || insetScene == 15) && vp[0] < 1.0f && vp[1] < 1.0f && vp[2] >= 16.0f &&
                              vp[3] >= 16.0f && vp[2] <= 400.0f && vp[3] <= 400.0f;
        const bool golfWindGauge = !golfBake && l <= 40.0f && t <= 40.0f && (r - l) <= 80.0f && (b - t) <= 100.0f;
        if (golfBake) {
            l = t = 0.0f;
            r = b = 400.0f;
        } else if (golfWindGauge && (insetScene == 14 || insetScene == 15)) {
            // It slides in from x = 0 to 25: one rect over the whole slide, as each step used to take one of the four
            // slots and left none for the hole map.
            l = 0.0f;
            t = 19.0f;
            r = 84.0f;
            b = 99.0f;
        }
        // Table Tennis (scene 11): the small perspective pass (120x80 in glf-pass, every match frame, drawn with
        // the main camera slot 0x807C5228) is replayed by the eyes as black/red Mii-and-racket silhouettes about
        // 20 % x 18 % of the view, floating over the court (user screenshots, run base_1797531832; still there in
        // run base_1797532933 after the wipe skip). The flat frame (and any texture copied from it) keeps it.
        // Wherever it starts, including (0,0): every real 3D view in this sport is the full 608x456 frame.
        const bool pngSmall = !isSplitPane && insetScene == 11 && perspective && (r - l) <= 0.5f * kFrameW && (b - t) <= 0.5f * kFrameH;
        // Run base_1797535000: the shapes stayed. That run's scene-11 viewports also include offscreen bakes at the
        // EFB origin, perspective (0,0 128x128) / (0,0 256x256) and orthographic (0,0 512x512), which the eyes
        // replayed too. Any pass at (0,0) that is not the full 608x456 frame (and not a 2P split pane) is left out,
        // by its whole (unclamped) viewport.
        const bool pngBake = !isSplitPane && insetScene == 11 && vp[0] < 1.0f && vp[1] < 1.0f && vp[2] >= 16.0f && vp[3] >= 16.0f &&
                             !(vp[2] >= 600.0f && vp[3] >= 450.0f);
        // Frisbee Dog (scene 7) & Title/Game Select (scenes 2/3): exclude sub-frame PIP insets and (0,0)
        // offscreen bakes, keeping the full 608x456 view, 2P split panes, and ignoring the 608x72 letterbox band at y >= 450.
        // Archery (scene 6): the 64x88 view at (446,60) is the wind arrow, which belongs to the HUD and stays.
        const bool arcWindArrow = insetScene == 6 && vp[0] >= 1.0f && vp[1] >= 1.0f && vp[2] <= 80.0f && vp[3] <= 100.0f;
        const bool fldInset = !isSplitPane && !arcWindArrow && (insetScene == 6 || insetScene == 7 || insetScene == 8 || insetScene == 12 || IsVehScene(insetScene) || insetScene == 2 || insetScene == 3) && vp[2] >= 16.0f &&
                              vp[3] >= 16.0f && !(vp[2] >= 600.0f && vp[3] >= 450.0f) &&
                              !(vp[0] < 1.0f && vp[1] >= 450.0f);
        // Swordplay (user 2026-12-23: black and red shapes at the top right, as in Table Tennis). Its frames hold
        // orthographic bakes at (0,0), 200x200 and 256x256 (run base_1798013169). One 256x256 rect covers them all,
        // so they take a single slot; the 304x456 split views and the full frame are larger.
        const bool swfBake = insetScene == 4 && vp[0] < 1.0f && vp[1] < 1.0f && vp[2] >= 16.0f && vp[3] >= 16.0f &&
                             vp[2] <= 256.0f && vp[3] <= 256.0f;
        if (swfBake) {
            r = 256.0f;
            b = 256.0f;
        }
        if (pngBake || (fldInset && vp[0] < 1.0f && vp[1] < 1.0f)) {
            r = vp[2];
            b = vp[3];
        }
        const bool sizeOk = insetScene == 11 ? (pngSmall || pngBake)
                            : (insetScene == 6 || insetScene == 7 || insetScene == 8 || insetScene == 12 || IsVehScene(insetScene) || insetScene == 2 || insetScene == 3) ? fldInset
                            : insetScene == 4 ? (r - l) * (b - t) < 0.5f * kFrameW * kFrameH
                                            : golfBake || golfWindGauge || (!perspective && (r - l) <= 0.4f * kFrameW &&
                                                                (b - t) >= 0.3f * kFrameH && (b - t) <= 0.6f * kFrameH);
        if ((l >= 1.0f || t >= 1.0f || pngSmall || pngBake || fldInset || swfBake || golfBake) && l < kFrameW - 1.0f &&
            t < kFrameH - 1.0f && r - l >= 16.0f && b - t >= 16.0f && sizeOk) {
            // Scene 11, 7, 2, 3: viewport-only (negative width, aurora common.cpp), so HUD draws lying on
            // screen inside the rect stay in the eyes. Scene 14 & 15 use +1.0f for Golf's watch map/wind gauge.
            const float wSign = (swfBake || golfBake || insetScene == 11 || insetScene == 6 || insetScene == 7 || insetScene == 8 || insetScene == 12 || IsVehScene(insetScene) || insetScene == 2 || insetScene == 3) ? -1.0f : 1.0f;
            const float n[4] = {l / kFrameW, t / kFrameH, wSign * (r - l) / kFrameW, (b - t) / kFrameH};
            constexpr uint32_t kSubviewHoldFrames = 30u;
            PolicyState::SubviewSlot* hit = nullptr;
            PolicyState::SubviewSlot* freeSlot = nullptr;
            for (auto& slot : g_policy.subviews) {
                if (slot.ttl != 0u && std::fabs(slot.rect[0] - n[0]) < 0.004f && std::fabs(slot.rect[1] - n[1]) < 0.004f &&
                    std::fabs(slot.rect[2] - n[2]) < 0.004f && std::fabs(slot.rect[3] - n[3]) < 0.004f) {
                    hit = &slot;
                } else if (slot.ttl == 0u && freeSlot == nullptr) {
                    freeSlot = &slot;
                }
            }
            if (hit == nullptr && freeSlot != nullptr) {
                hit = freeSlot;
                std::copy(n, n + 4, hit->rect);
                if (g_policy.subview_logs < 40u) {
                    ++g_policy.subview_logs;
                    std::fprintf(stderr, "[wsr-vr] %s PIP inset (%.0f,%.0f %.0fx%.0f) -> excluded from eyes\n",
                                 (insetScene == 2 || insetScene == 3)
                                     ? "menu"
                                     : (insetScene == 4 ? "swordplay"
                                                        : (insetScene == 11 ? "png"
                                                                            : (insetScene == 8 ? "bsk" : insetScene == 6 ? "arc" : insetScene == 7 ? "fld" : insetScene == 12 ? "wkb" : IsVehScene(insetScene) ? "veh"
                                                                                               : (insetScene == 15 ? "dgl" : "golf")))),
                                 l, t, r - l, b - t);
                }
            }
            if (hit != nullptr) {
                hit->ttl = kSubviewHoldFrames;
            }
        }
    }
    if (g_policy.pass_dump_frames == 0u || g_policy.pass_dump_lines >= 2000u ||
        g_wsrSceneId.load(std::memory_order_acquire) != 4) {
        return;
    }
    ++g_policy.pass_dump_lines;
    if (!perspective) {
        std::fprintf(stderr, "[wsr-vr] pass f=%llu ortho vp=(%.0f,%.0f %.0fx%.0f)\n",
                     static_cast<unsigned long long>(g_policy.guest_frame_counter), vp[0], vp[1], vp[2], vp[3]);
        return;
    }
    const uint16_t camIdx = Memory::Contains(kG3dCamMtxStateAddr, 4u) ? Memory::Read16(kG3dCamMtxStateAddr + 2u) : 0xFFFFu;
    Mtx34 v{};
    uint32_t addr = 0;
    if (TryReadActiveG3dCameraView(v, addr)) {
        const float cx = -(v[0] * v[3] + v[4] * v[7] + v[8] * v[11]);
        const float cy = -(v[1] * v[3] + v[5] * v[7] + v[9] * v[11]);
        const float cz = -(v[2] * v[3] + v[6] * v[7] + v[10] * v[11]);
        std::fprintf(stderr,
                     "[wsr-vr] pass f=%llu persp vp=(%.0f,%.0f %.0fx%.0f) cam=%u pos=(%.2f,%.2f,%.2f) fwd=(%.2f,%.2f,%.2f) captured=%d\n",
                     static_cast<unsigned long long>(g_policy.guest_frame_counter), vp[0], vp[1], vp[2], vp[3],
                     camIdx, cx, cy, cz, -v[8], -v[9], -v[10], g_policy.captured_cam_this_frame ? 1 : 0);
    } else {
        std::fprintf(stderr, "[wsr-vr] pass f=%llu persp vp=(%.0f,%.0f %.0fx%.0f) cam=%u (unreadable)\n",
                     static_cast<unsigned long long>(g_policy.guest_frame_counter), vp[0], vp[1], vp[2], vp[3],
                     camIdx);
    }
}

// Headset-driven game camera. WSR was made for one flat view, and whatever it skips outside that
// view (Miis, island pieces behind the player) is spread through game code that doesn't use the
// two culling tests wsr_vr_culling.cpp bypasses (cull-calls never reached 16 in run
// base_1797165978). So the main g3d camera is pointed where the headset looks and given a wide
// field of view: every camera-relative test the game makes then keeps what the headset can see.
// The stereo replay replaces the projection's frustum coefficients with the eye's
// (stereo_replay::compose_projection) and the anchor composes with the view the draws used
// (last_scene_view), so the image itself doesn't depend on the game camera.
namespace {
constexpr float kHeadsetCameraFovyDeg = 110.0f;
// Attempt 1 (override written into CameraData by SetCameraMtxDirectly 0x80188E10) broke the image
// in run base_1797190068: the opponent's Mii head floated away from its body. Attempt 2 overrides
// the OUTPUT of Camera::GetCameraMtx (0x801890A0) instead, the one read every g3d path makes:
// G3DState::SetCameraProjMtx (the table the VR capture reads), ScnRoot::CalcView (every ScnObj
// view matrix, Mii heads included), ScnRoot::GatherDrawScnObj, EGG::ScnRootEx::SetCamera,
// func_801B7A3C, func_8024CB48. Each camera whose matrix is the game's main view gets the headset
// view, so a second camera holding the same view can no longer disagree. The stored camera is
// never changed. [vr] headset_camera = false turns it off.
bool HeadsetCameraEnabled() noexcept {
    // Off by default everywhere. Golf default-on (build base_1797289556) lost first person: the world
    // stayed fixed to the headset (user, 2026-12-14), so the anchor and the overridden view cancel.
    return RuntimeConfigFile::VrHeadsetCamera();
}

// CameraData* that returned the headset view recently (for SetPerspective widening).
struct MatchedCam {
    uint32_t addr = 0;
    uint64_t frame = 0;
};
std::array<MatchedCam, 4> g_matchedCams{};

detail::Vec3 RigidViewCamPos(const Mtx34& v) noexcept {
    return {-(v[0] * v[3] + v[4] * v[7] + v[8] * v[11]), -(v[1] * v[3] + v[5] * v[7] + v[9] * v[11]),
            -(v[2] * v[3] + v[6] * v[7] + v[10] * v[11])};
}

// The first-person rig the headset camera stands on: Swordplay (scene 4) or Golf (scene 14,
// stance eye / yaw / player-height scale from the scene-14 branch of MkwVRFirstPersonGetAnchor).
struct HeadRig {
    float lastUnitsPerMeter = 10.0f;
    float lastYaw = 0.0f;
    detail::Vec3 lastEyePos{};
};

// Game Select beach camera verified in base_1797757431_pid420772:
// camPos=(7300.00, 20.00, 5300.00), fwd=(0.614, 0.150, -0.775).
constexpr detail::Vec3 kMenuBeachEye{7300.0f, 20.0f, 5300.0f};
constexpr float kMenuBeachYaw = -0.669971f;  // atan2(-0.614, 0.775)

bool HeadRigLocked(int32_t sceneId, HeadRig& out) noexcept {
    if (sceneId == 17) {
        if (!OmkRigFreshLocked()) {
            return false;
        }
        out.lastUnitsPerMeter = g_omk.upm;
        out.lastYaw = g_omk.yaw;
        out.lastEyePos = g_omk.lastEyePos;
        return true;
    }
    if (IsVehScene(sceneId)) {
        if (!g_veh.hasRigPose) {
            return false;
        }
        out.lastUnitsPerMeter = g_veh.upm;
        out.lastYaw = g_veh.yaw;
        out.lastEyePos = g_veh.lastEyePos;
        return true;
    }
    if (sceneId == 12) {
        if (!g_wkb.hasRigPose) {
            return false;
        }
        out.lastUnitsPerMeter = g_wkb.upm;
        out.lastYaw = g_wkb.yaw;
        out.lastEyePos = g_wkb.lastEyePos;
        return true;
    }
    if (sceneId == 2 || sceneId == 3) {
        out.lastUnitsPerMeter = 10.0f;
        out.lastYaw = kMenuBeachYaw;
        out.lastEyePos = kMenuBeachEye;
        return true;
    }
    if (sceneId == 4) {
        const auto& rig = g_policy.swordplay_rig;
        if (!rig.hasRigPose) {
            return false;
        }
        out.lastUnitsPerMeter = rig.lastUnitsPerMeter;
        out.lastYaw = rig.lastYaw;
        out.lastEyePos = rig.lastEyePos;
        return true;
    }
    if (sceneId == 14) {
        if (!g_golf.hasRigPose) {
            return false;
        }
        out.lastUnitsPerMeter = g_golf.upm;
        out.lastYaw = GolfActiveYaw(g_golf);
        out.lastEyePos = g_golf.lastEyePos;
        return true;
    }
    if (sceneId == 9) {
        if (!g_bowl.hasRigPose) {
            return false;
        }
        out.lastUnitsPerMeter = g_bowl.upm;
        out.lastYaw = 0.0f;
        out.lastEyePos = g_bowl.lastEyePos;
        return true;
    }
    if (sceneId == 7) {
        if (!g_fld.hasRigPose) {
            return false;
        }
        out.lastUnitsPerMeter = g_fld.upm;
        out.lastYaw = g_fld.stanceYaw;
        out.lastEyePos = g_fld.lastEyePos;
        return true;
    }
    if (sceneId == 8) {
        if (!g_bsk.hasRigPose) {
            return false;
        }
        out.lastUnitsPerMeter = g_bsk.upm;
        out.lastYaw = g_bsk.yaw;
        out.lastEyePos = g_bsk.lastEyePos;
        return true;
    }
    if (sceneId == 6) {
        if (!g_arc.hasRigPose) {
            return false;
        }
        out.lastUnitsPerMeter = g_arc.upm;
        out.lastYaw = g_arc.stanceYaw;
        out.lastEyePos = g_arc.lastEyePos;
        return true;
    }
    if (sceneId == 15) {
        if (!g_dgl.hasRigPose) {
            return false;
        }
        out.lastUnitsPerMeter = g_dgl.upm;
        out.lastYaw = g_dgl.stanceYaw;
        out.lastEyePos = g_dgl.lastEyePos;
        return true;
    }
    if (sceneId == 11) {
        if (!g_png.hasRigPose) {
            return false;
        }
        out.lastUnitsPerMeter = g_png.upm;
        out.lastYaw = g_png.yaw;
        out.lastEyePos = g_png.lastEyePos;
        return true;
    }
    return false;
}

// Golf's 2D layout camera: identity rotation at (0, 0, 100) (glf-pass f=2700, run base_1797283593).
// Also any other identity-rotation view: camera-locked layers wrote identity views into the main
// slot in Swordplay attempt 3 (run base_1797192372), and must never get the headset view.
bool IsGolfLayoutView(const Mtx34& v) noexcept {
    return std::fabs(v[0] - 1.0f) < 1e-4f && std::fabs(v[5] - 1.0f) < 1e-4f && std::fabs(v[10] - 1.0f) < 1e-4f;
}

// World-to-head view of the tracked headset in game units (caller holds g_policy_mutex):
// world_from_head = world_from_seat (inverse of the rig's vVr) * seat_from_head, as
// ComputeVrSwordWorldMtx does for the hand.
template <typename Rig>
Mtx34 HeadWorldViewLocked(const Rig& rig, const DrivingSnapshot& driving) noexcept {
    const float upm = rig.lastUnitsPerMeter > 0.0f ? rig.lastUnitsPerMeter : 10.0f;
    const auto& h = driving.seat_from_head;
    const Mtx34 seatFromHead{h[0], h[1], h[2],  h[3] * upm, h[4], h[5], h[6],  h[7] * upm,
                             h[8], h[9], h[10], h[11] * upm};
    const float c = std::cos(rig.lastYaw), s = std::sin(rig.lastYaw);
    const Mtx34 worldFromSeat{c, 0.0f, s, rig.lastEyePos.x, 0.0f, 1.0f, 0.0f, rig.lastEyePos.y,
                              -s, 0.0f, c, rig.lastEyePos.z};
    return InvertRigidMtx34(MulMtx34(worldFromSeat, seatFromHead));
}

// Last view handed out by WsrVRHeadCullView, so a cull frustum copied from an overridden one
// (func_802A9B38 copies another frustum's matrices) is recognised as main too.
Mtx34 g_cullHeadView = kIdentityView;
uint64_t g_cullHeadViewFrame = 0;
bool g_cullHeadViewValid = false;
uint32_t g_cullHeadViewCount = 0;

bool ViewsMatch(const Mtx34& a, const Mtx34& b, float maxDist, float minDot) noexcept {
    const detail::Vec3 pa = RigidViewCamPos(a), pb = RigidViewCamPos(b);
    const float dx = pa.x - pb.x, dy = pa.y - pb.y, dz = pa.z - pb.z;
    const float dot = a[8] * b[8] + a[9] * b[9] + a[10] * b[10];
    return dx * dx + dy * dy + dz * dz < maxDist * maxDist && dot > minDot;
}
} // namespace

bool WsrVRHeadCullView(const float gameView[12], float outView[12]) noexcept {
    // (Scenes 4 and 9: the RP cull view is not gated by [vr] headset_camera, so Golf stays on the game
    // camera here until the headset camera is proven for Golf. Bowling (user, run base_1797482978:
    // "the sides are still all black"): the hall beside and above the game camera's view was missing.)
    const int32_t headScene = g_wsrSceneId.load(std::memory_order_acquire);
    // Table Tennis (scene 11) needs it: run base_1797549020 left scene 11 out to test the grass flicker; the grass
    // was unchanged and the trees and the side audience vanished (user 2026-12-17), so it is back.
    if (MkwVRObjectCullingEnabled() ||
        (headScene != 2 && headScene != 4 && headScene != 6 && headScene != 7 && headScene != 8 && headScene != 9 &&
         headScene != 11 && headScene != 12 && headScene != 15 && headScene != 17 && !IsVehScene(headScene))) {
        return false;
    }
    Mtx34 v{};
    for (uint32_t i = 0; i < 12u; ++i) {
        v[i] = gameView[i];
        if (!detail::IsFiniteFloat(&v[i])) {
            return false;
        }
    }
    const float det = v[0] * (v[5] * v[10] - v[6] * v[9]) - v[1] * (v[4] * v[10] - v[6] * v[8]) +
                      v[2] * (v[4] * v[9] - v[5] * v[8]);
    if (!(det > 0.9f && det < 1.1f)) {
        return false;  // mirrored (reflection) or scaled view: not the main camera
    }
    const DrivingSnapshot driving = OpenXRReadDriving();
    if (!driving.cockpit_active || !driving.head_tracked) {
        return false;
    }
    std::lock_guard<std::mutex> lock(g_policy_mutex);
    if (SelectPresentation(g_policy) != VRPresentationMode::ImmersiveRace ||
        g_policy.camera_mode != CameraMode::FirstPerson) {
        return false;
    }
    HeadRig rig;
    if (!HeadRigLocked(headScene, rig) ||
        ((headScene == 2 || headScene == 3 || headScene == 6 || headScene == 14 || headScene == 15) && IsGolfLayoutView(v))) {
        return false;
    }
    // The main camera: the view the stereo capture last read from the main perspective pass
    // (last_scene_view, one frame old while the game computes the next frame, so allow camera motion),
    // or a frustum copied from one this function already overrode (exact copy).
    const bool isMain = g_policy.last_scene_view_valid && ViewsMatch(v, g_policy.last_scene_view, 6.0f, 0.97f);
    const bool isCopy = g_cullHeadViewValid && g_policy.guest_frame_counter - g_cullHeadViewFrame <= 1u &&
                        ViewsMatch(v, g_cullHeadView, 0.05f, 0.9999f);
    if (!isMain && !isCopy) {
        return false;
    }
    const Mtx34 view = isCopy ? g_cullHeadView : HeadWorldViewLocked(rig, driving);
    for (uint32_t i = 0; i < 12u; ++i) {
        outView[i] = view[i];
    }
    g_cullHeadView = view;
    g_cullHeadViewFrame = g_policy.guest_frame_counter;
    g_cullHeadViewValid = true;
    ++g_cullHeadViewCount;
    if ((g_cullHeadViewCount & (g_cullHeadViewCount - 1u)) == 0u && g_cullHeadViewCount <= 65536u) {
        const detail::Vec3 gp = RigidViewCamPos(v), hp = RigidViewCamPos(view);
        std::fprintf(stderr,
                     "[wsr-vr] cull-view n=%u %s game=(%.1f,%.1f,%.1f) fwd=(%.2f,%.2f,%.2f) -> head=(%.1f,%.1f,%.1f) "
                     "fwd=(%.2f,%.2f,%.2f)\n",
                     g_cullHeadViewCount, isCopy ? "copy" : "main", gp.x, gp.y, gp.z, -v[8], -v[9], -v[10], hp.x,
                     hp.y, hp.z, -view[8], -view[9], -view[10]);
    }
    return true;
}

bool WsrVRHeadsetCameraOverride(uint32_t cameraData, uint32_t outAddr, const float in[12], float out[12]) noexcept {
    const int32_t headScene = g_wsrSceneId.load(std::memory_order_acquire);
    // Table Tennis (scene 11, user 2026-12-17: "The whole game slides when the rg is held"): the eye anchor
    // composes with the game's moving rally camera (vVr x inverse(last_scene_view)), so the world slid while
    // that camera moved (it moved during the grip holds of run base_1797552425). In scene 11 the main camera
    // is held at the player's stance view (the rig's eye without head tracking), on by default: the anchor is
    // then identity, the camera cannot move under the player, and the game's culling and shadow placement
    // work around the player. (Not the head view: Golf's run base_1797289640 showed that anchor and override
    // then cancel and head tracking is lost.)
    // Run base_1797553387 (user: "Everything's position is shifted now. Ball, shadows, some background Miis.
    // RG still slides"): some draws keep the game's own camera, so they no longer matched; and the slide was
    // the leftover kart wheel grab (openxr_input.cpp UpdateDriving), not the camera. Off.
    constexpr bool kPngStanceCamEnabled = false;
    const bool pngStanceCam = kPngStanceCamEnabled && headScene == 11;
    if (MkwVRObjectCullingEnabled() || (!pngStanceCam && (!HeadsetCameraEnabled() || (headScene != 4 && headScene != 14)))) {
        return false;
    }
    Mtx34 v{};
    for (uint32_t i = 0; i < 12u; ++i) {
        v[i] = in[i];
        if (!detail::IsFiniteFloat(&v[i])) {
            return false;
        }
    }
    const float det = v[0] * (v[5] * v[10] - v[6] * v[9]) - v[1] * (v[4] * v[10] - v[6] * v[8]) +
                      v[2] * (v[4] * v[9] - v[5] * v[8]);
    if (!(det > 0.9f && det < 1.1f)) {
        return false;  // mirrored (reflection) or scaled camera: not the main view
    }
    const DrivingSnapshot driving = OpenXRReadDriving();
    if (!driving.cockpit_active || !driving.head_tracked) {
        return false;
    }

    std::lock_guard<std::mutex> lock(g_policy_mutex);
    if (SelectPresentation(g_policy) != VRPresentationMode::ImmersiveRace ||
        g_policy.camera_mode != CameraMode::FirstPerson) {
        return false;
    }
    HeadRig rig;
    if (!HeadRigLocked(headScene, rig) || ((headScene == 6 || headScene == 14 || headScene == 11 || headScene == 15) && IsGolfLayoutView(v))) {
        return false;  // (Golf: never the 2D layout camera, which shares the main slot)
    }
    // Is this the main camera? G3DState::SetCameraProjMtx (0x80182620) calls GetCameraMtx with the
    // G3DState camera-table slot itself as the output (func_80182620: r4 = 0x807C51F4 + idx*48 + 52,
    // lr 0x80182660), and the VR capture reads its view from that table (last_cam_addr = the main
    // perspective pass's slot). So the main camera is the CameraData last written into that slot.
    // Similarity matching (attempt 2, run base_1797191798) locked onto camera 0x807CF450, which kept
    // the duel intro view after the cut, while the real main camera 0x80D59C58 was never overridden.
    const detail::Vec3 p = RigidViewCamPos(v);
    const uint32_t slotBase = kG3dCamMtxStateAddr + 52u;
    if (outAddr >= slotBase && outAddr < slotBase + 32u * 48u && (outAddr - slotBase) % 48u == 0u) {
        g_policy.slot_cam_data[(outAddr - slotBase) / 48u] = cameraData;
    }
    uint32_t mainCam = 0;
    if (g_policy.last_cam_addr >= slotBase && g_policy.last_cam_addr < slotBase + 32u * 48u &&
        (g_policy.last_cam_addr - slotBase) % 48u == 0u) {
        mainCam = g_policy.slot_cam_data[(g_policy.last_cam_addr - slotBase) / 48u];
    }
    const bool isMain = mainCam != 0u && cameraData == mainCam;
    bool isCopy = false;
    if (!isMain && g_policy.orig_main_view_valid &&
        g_policy.guest_frame_counter - g_policy.orig_main_view_frame <= 1u) {
        // Another camera holding the main view this frame (a copy): give it the same view so no
        // draw can disagree with the anchor. A camera left at an old view doesn't qualify.
        const detail::Vec3 rp = RigidViewCamPos(g_policy.orig_main_view);
        const float dx = p.x - rp.x, dy = p.y - rp.y, dz = p.z - rp.z;
        const float dot = v[8] * g_policy.orig_main_view[8] + v[9] * g_policy.orig_main_view[9] +
                          v[10] * g_policy.orig_main_view[10];
        isCopy = dx * dx + dy * dy + dz * dz < 2.0f * 2.0f && dot > 0.995f;
    }
    if (!isMain && !isCopy) {
        return false;
    }
    if (isMain) {
        g_policy.orig_main_view = v;
        g_policy.orig_main_view_frame = g_policy.guest_frame_counter;
        g_policy.orig_main_view_valid = true;
    }
    g_policy.main_cam_data = cameraData;
    g_policy.main_cam_data_frame = g_policy.guest_frame_counter;
    {
        MatchedCam* slot = nullptr;
        for (auto& m : g_matchedCams) {
            if (m.addr == cameraData) {
                slot = &m;
                break;
            }
        }
        if (slot == nullptr) {
            slot = &g_matchedCams[0];
            for (auto& m : g_matchedCams) {
                if (m.frame < slot->frame) {
                    slot = &m;
                }
            }
            std::fprintf(stderr, "[wsr-vr] headset-camera new camera camData=0x%08X\n", cameraData);
            slot->addr = cameraData;
        }
        slot->frame = g_policy.guest_frame_counter;
    }

    Mtx34 view{};
    if (pngStanceCam) {
        const float c = std::cos(rig.lastYaw), s = std::sin(rig.lastYaw);
        const Mtx34 worldFromSeat{c, 0.0f, s, rig.lastEyePos.x, 0.0f, 1.0f, 0.0f, rig.lastEyePos.y,
                                  -s, 0.0f, c, rig.lastEyePos.z};
        view = InvertRigidMtx34(worldFromSeat);
    } else {
        view = HeadWorldViewLocked(rig, driving);
    }
    for (uint32_t i = 0; i < 12u; ++i) {
        out[i] = view[i];
    }
    ++g_policy.cam_override_count;
    if ((g_policy.cam_override_count & (g_policy.cam_override_count - 1u)) == 0u &&
        g_policy.cam_override_count >= 1u && g_policy.cam_override_count <= 4096u) {
        const detail::Vec3 np = RigidViewCamPos(view);
        std::fprintf(stderr,
                     "[wsr-vr] headset-camera n=%u camData=0x%08X game=(%.1f,%.1f,%.1f) fwd=(%.2f,%.2f,%.2f) "
                     "-> head=(%.1f,%.1f,%.1f) fwd=(%.2f,%.2f,%.2f)\n",
                     g_policy.cam_override_count, cameraData, p.x, p.y, p.z, -v[8], -v[9], -v[10], np.x, np.y,
                     np.z, -view[8], -view[9], -view[10]);
    }
    return true;
}

bool WsrVRHeadsetCameraWidenFovy(uint32_t cameraData, float& fovy) noexcept {
    const int32_t fovScene = g_wsrSceneId.load(std::memory_order_acquire);
    if (MkwVRObjectCullingEnabled() ||
        (!HeadsetCameraEnabled() || (fovScene != 4 && fovScene != 14))) {
        return false;
    }
    std::lock_guard<std::mutex> lock(g_policy_mutex);
    bool matched = false;
    for (const auto& m : g_matchedCams) {
        if (cameraData != 0u && m.addr == cameraData && g_policy.guest_frame_counter - m.frame <= 2u) {
            matched = true;
        }
    }
    if (!matched) {
        return false;
    }
    if (!(fovy > 1.0f && fovy < kHeadsetCameraFovyDeg)) {
        return false;
    }
    static uint32_t s_logs = 0;
    if (s_logs < 4u) {
        ++s_logs;
        std::fprintf(stderr, "[wsr-vr] headset-camera fovy %.1f -> %.1f camData=0x%08X\n", fovy,
                     kHeadsetCameraFovyDeg, cameraData);
    }
    fovy = kHeadsetCameraFovyDeg;
    return true;
}

// TEMP glf-mv (user, 2026-12-18: the world jumps between two positions while aiming with the left stick):
// the first model-view matrix loaded after each frame's main perspective projection. Its frame-to-frame
// rotation change (a static model: the change of the view the draws were built with) is compared at the
// frame end with the change of the captured camera this frame and last frame, to see which camera the
// draws used.
// Run base_1797645745: the first matrix was camera-fixed (the golfer). Now every model-view matrix of the
// frame after the capture (up to kGlfMvMax, in draw order) is kept and matched by index with last frame's.
static std::atomic<bool> g_glfMvArmed{false};
constexpr size_t kGlfMvMax = 256;
static std::array<std::array<float, 12>, kGlfMvMax> g_glfMvThis{};
static size_t g_glfMvCount = 0;
static bool g_glfMvTaken = false;
void WsrVRObservePosMtx(const float* m12) noexcept {
    if (!g_glfMvArmed.load(std::memory_order_relaxed) || g_glfMvCount >= kGlfMvMax) {
        return;
    }
    auto& out = g_glfMvThis[g_glfMvCount];
    std::copy(m12, m12 + 12, out.begin());
    // Run base_1797646189: about half the matrices carry a model scale, which broke the rotation-angle
    // metric (trace clamped: every scaled matrix matched both cameras). Normalize the 3x3 columns.
    for (int c = 0; c < 3; ++c) {
        const float len = std::sqrt(out[c] * out[c] + out[4 + c] * out[4 + c] + out[8 + c] * out[8 + c]);
        if (len > 1e-6f) {
            out[c] /= len;
            out[4 + c] /= len;
            out[8 + c] /= len;
        }
    }
    ++g_glfMvCount;
    g_glfMvTaken = true;
}

void WsrVRObserveProjection(bool perspective, float vpLeft, float vpTop, float vpWidth, float vpHeight) noexcept {
    if (!perspective) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(g_policy_mutex);
        if (g_wsrSceneId.load(std::memory_order_acquire) == 4) {
            bool known = false;
            for (uint32_t i = 0; i < g_policy.frame_vp_count; ++i) {
                if (g_policy.frame_vp[i][0] == vpWidth && g_policy.frame_vp[i][1] == vpHeight) {
                    known = true;
                }
            }
            if (!known && g_policy.frame_vp_count < 4u) {
                g_policy.frame_vp[g_policy.frame_vp_count][0] = vpWidth;
                g_policy.frame_vp[g_policy.frame_vp_count][1] = vpHeight;
                ++g_policy.frame_vp_count;
            }
        }
        const bool inProgress = SwordplayRoundInProgressLocked();
        if (vpWidth >= 200.0f && vpHeight >= 200.0f && (vpWidth < 560.0f || vpHeight < 400.0f)) {
            // Netplay split-screen (Phase 4): capture each pane's active G3D camera so the
            // local player's pane can drive the VR eyes instead of flattening to FrontEnd.
            if (mkw::netplay::IsNetplayEnabled() && mkw::netplay::PlayerCount() >= 2) {
                uint32_t paneIdx = 0;
                bool isPane = false;
                if (vpWidth < 400.0f && vpHeight >= 350.0f) {
                    // Vertical left/right split.
                    g_policy.split_axis = 1;
                    paneIdx = (vpLeft >= 200.0f) ? 1u : 0u;
                    isPane = true;
                } else if (vpHeight < 300.0f && vpWidth >= 400.0f) {
                    // Horizontal top/bottom split.
                    g_policy.split_axis = 0;
                    paneIdx = (vpTop >= 180.0f) ? 1u : 0u;
                    isPane = true;
                }
                if (isPane) {
                    Mtx34 paneView{};
                    uint32_t paneAddr = 0;
                    if (TryReadActiveG3dCameraView(paneView, paneAddr)) {
                        g_policy.pane_view[paneIdx] = paneView;
                        g_policy.pane_addr[paneIdx] = paneAddr;
                        g_policy.pane_captured[paneIdx] = true;
                        if (paneIdx == static_cast<uint32_t>(mkw::netplay::LocalPlayerIndex())) {
                            g_policy.last_scene_view = paneView;
                            g_policy.last_cam_addr = paneAddr;
                            g_policy.last_scene_view_valid = true;
                            g_policy.captured_cam_this_frame = true;
                            g_policy.saw_main_perspective = true;
                        }
                    }
                }
            }
            if (inProgress) {
                g_policy.saw_main_perspective = true;
            } else {
                g_policy.saw_split_perspective = true;
            }
            return;
        }
    }
    // TEMP (Golf jitter, scene 14): opt-in via [diagnostics] wsr_shape_census = true.
    static const bool s_passLogEnabled = RuntimeConfigFile::DiagnosticsWsrShapeCensus();
    bool golfPassLog = false;
    uint64_t golfPassFrame = 0;
    if (s_passLogEnabled) {
        static uint32_t s_golfPassLines = 0;
        // (Also Table Tennis, scene 11, every 60 frames: which cameras draw the black "VS" intro.)
        const int32_t passScene = g_wsrSceneId.load(std::memory_order_acquire);
        if ((passScene == 14 || passScene == 11 || passScene == 6 || passScene == 7 || passScene == 8 || passScene == 15) && s_golfPassLines < 240u) {
            std::lock_guard<std::mutex> lock(g_policy_mutex);
            golfPassFrame = g_policy.guest_frame_counter;
            golfPassLog = (golfPassFrame % (passScene == 11 ? 60u : 300u)) == 0u;
            if (golfPassLog) {
                ++s_golfPassLines;
            }
        }
    }
    if (golfPassLog) {
        Mtx34 pv{};
        uint32_t pa = 0;
        const bool ok = TryReadActiveG3dCameraView(pv, pa);
        const float cx = -(pv[0] * pv[3] + pv[4] * pv[7] + pv[8] * pv[11]);
        const float cy = -(pv[1] * pv[3] + pv[5] * pv[7] + pv[9] * pv[11]);
        const float cz = -(pv[2] * pv[3] + pv[6] * pv[7] + pv[10] * pv[11]);
        const int32_t curPassScene = g_wsrSceneId.load(std::memory_order_acquire);
        std::fprintf(stderr, "[wsr-vr] %s f=%llu vp=%.0fx%.0f cam=%d slot=0x%08X camPos=(%.3f,%.3f,%.3f) fwd=(%.3f,%.3f,%.3f)\n",
                     curPassScene == 8 ? "bsk-pass" : curPassScene == 6 ? "arc-pass" : curPassScene == 7 ? "fld-pass" : (curPassScene == 15 ? "dgl-pass" : "glf-pass"),
                     static_cast<unsigned long long>(golfPassFrame), vpWidth, vpHeight, ok ? 1 : 0, pa, cx, cy, cz,
                     -pv[8], -pv[9], -pv[10]);
    }
    if (vpWidth < 560.0f || vpHeight < 400.0f) {
        return;
    }
    Mtx34 camView{};
    uint32_t camAddr = 0;
    bool hasCam = TryReadActiveG3dCameraView(camView, camAddr);
    const int32_t projScene = g_wsrSceneId.load(std::memory_order_acquire);
    if (hasCam && (projScene == 2 || projScene == 3 || projScene == 14 || projScene == 11 || projScene == 6 || projScene == 7 || projScene == 8 || projScene == 15 ||
                   projScene == 12 || projScene == 17 || IsVehScene(projScene))) {
        // Golf draws its 2D layout with a perspective camera in the SAME slot (0x807C5228) at
        // (0, 0, 100) looking down -Z, as the first full-size passes of every frame before the
        // aim view (glf-pass f=2700, run base_1797283593). When the anchor is published between
        // those passes and the course passes, it pairs with the layout camera: the jitter before
        // tee-up. Never take the layout camera as the scene view.
        const bool layoutCam = std::fabs(camView[0] - 1.0f) < 1e-4f && std::fabs(camView[5] - 1.0f) < 1e-4f &&
                               std::fabs(camView[10] - 1.0f) < 1e-4f && std::fabs(camView[3]) < 1e-3f &&
                               std::fabs(camView[7]) < 1e-3f && std::fabs(camView[11] + 100.0f) < 1e-2f;
        if (layoutCam) {
            hasCam = false;
            // Table Tennis (user, run base_1797530824: "when it starts the view is all black"): the
            // "VS" intro card is drawn only through this layout camera (census: every model posed at
            // cam (0, 0, 100) before play). Not a 3D view: with no other main pass the frame goes to
            // the flat virtual screen (perspective_hold_frames runs out), as menus do.
            if (projScene == 11) {
                return;
            }
        }
        // Archery draws a helper view first in every frame, and at times last, from a fixed camera at
        // (0, 69.25, 128.36), far from the field (its cameras stand over 1000 u away), in the same slot.
        if (projScene == 6 && hasCam) {
            const detail::Vec3 p = RigidViewCamPos(camView);
            if (std::fabs(p.x) < 1.0f && std::fabs(p.y - 69.25f) < 1.0f && std::fabs(p.z - 128.36f) < 1.0f) {
                return;
            }
        }
    }
    if (projScene == 11) {
        // Table Tennis "VS" card (user, run base_1797531832: "Theres still the black screen on the vs
        // screen"). glf-pass f=1740: its full-size passes are drawn with no active G3D camera (cam=0) or
        // with the Mii portrait cameras at (-7.68, 4.01, -/+6.24), inside the table's footprint, in slots
        // 0x807C5228 / 0x807C5258. The match, flyover and replay cameras all stand well outside it
        // (census cam = (+-13, 7.5, -64), (60, 20, 0), (50, 20, +-50), (37, 75, -80), (8, 1.2, -45),
        // orbit radius ~85). Neither is a 3D view: such a frame goes to the flat virtual screen.
        if (!hasCam) {
            return;
        }
        const float cx = -(camView[0] * camView[3] + camView[4] * camView[7] + camView[8] * camView[11]);
        const float cy = -(camView[1] * camView[3] + camView[5] * camView[7] + camView[9] * camView[11]);
        const float cz = -(camView[2] * camView[3] + camView[6] * camView[7] + camView[10] * camView[11]);
        // The Return Challenge has no VS card: there the same camera looks at the player's own Mii for over 20 s (run
        // base_1798018192, f=33761..35181), so without the card the frame stays in first person at the table.
        if (std::fabs(cx) < 12.0f && std::fabs(cz) < 12.0f && cy < 10.0f && PngVsCardRecent()) {
            return;
        }
    }

    std::lock_guard<std::mutex> lock(g_policy_mutex);
    g_policy.saw_main_perspective = true;
    // TEMP glf-cam (user, 2026-12-18: "when aiming with left stick, the whole world jumps between two
    // positions when at certain angle ranges"): a full-size pass whose camera differs from the one
    // already taken this frame (same or another slot), capped at 80 lines.
    if (projScene == 14 && hasCam && g_policy.captured_cam_this_frame) {
        static uint32_t s_glfCamLines = 0u;
        const Mtx34& a = g_policy.last_scene_view;
        float diff = 0.0f;
        for (int i = 0; i < 12; ++i) {
            diff = std::max(diff, std::fabs(a[i] - camView[i]));
        }
        if (diff > 1e-3f && s_glfCamLines < 80u) {
            ++s_glfCamLines;
            const auto pos = [](const Mtx34& m) {
                return detail::Vec3{-(m[0] * m[3] + m[4] * m[7] + m[8] * m[11]), -(m[1] * m[3] + m[5] * m[7] + m[9] * m[11]),
                                    -(m[2] * m[3] + m[6] * m[7] + m[10] * m[11])};
            };
            const detail::Vec3 pa = pos(a), pb = pos(camView);
            std::fprintf(stderr, "[wsr-vr] glf-cam f=%llu mid-frame slot 0x%08X->0x%08X vp=%.0fx%.0f maxdiff=%.4f pos (%.2f,%.2f,%.2f)->(%.2f,%.2f,%.2f) fwd (%.3f,%.3f)->(%.3f,%.3f)\n",
                         static_cast<unsigned long long>(g_policy.guest_frame_counter), g_policy.last_cam_addr, camAddr,
                         vpWidth, vpHeight, diff, pa.x, pa.y, pa.z, pb.x, pb.y, pb.z, -a[8], -a[10], -camView[8], -camView[10]);
        }
    }
    if (hasCam && g_policy.captured_cam_this_frame && camAddr == g_policy.last_cam_addr) {
        // Same camera slot later in the frame: keep its latest value. Showdown's follow camera is
        // updated after the frame's first main perspective pass (pass dump f=9703 in run
        // base_1797160436: first pass at z=-7477.27, every later pass at z=-7476.80), so the first
        // read was a frame stale for nearly all draws and the world jittered against the head
        // whenever the camera moved. The anchor is built at the frame's end (PublishVrSceneAnchor).
        g_policy.last_scene_view = camView;
    }
    if (hasCam && !g_policy.captured_cam_this_frame) {
        g_policy.captured_cam_this_frame = true;
        if (projScene == 14) {
            g_glfMvTaken = false;
            g_glfMvCount = 0;
            g_glfMvArmed.store(true, std::memory_order_release);
        }
        const bool wasValid = g_policy.last_scene_view_valid;
        g_policy.last_scene_view = camView;
        g_policy.last_cam_addr = camAddr;
        g_policy.last_scene_view_valid = true;
        static int32_t s_camLoggedScene = -1;
        static detail::Vec3 s_camLoggedPos{};
        static uint32_t s_menuCamLogs = 0u;
        const int32_t sceneId = g_wsrSceneId.load(std::memory_order_acquire);
        const float cx = -(camView[0] * camView[3] + camView[4] * camView[7] + camView[8] * camView[11]);
        const float cy = -(camView[1] * camView[3] + camView[5] * camView[7] + camView[9] * camView[11]);
        const float cz = -(camView[2] * camView[3] + camView[6] * camView[7] + camView[10] * camView[11]);
        const float dx = cx - s_camLoggedPos.x, dy = cy - s_camLoggedPos.y, dz = cz - s_camLoggedPos.z;
        const bool menuCamJump = (sceneId == 2 || sceneId == 3) && s_menuCamLogs < 16u &&
                                 (dx * dx + dy * dy + dz * dz > 50.0f * 50.0f);
        if ((sceneId >= 2 && (!wasValid || s_camLoggedScene != sceneId)) || menuCamJump) {
            if (s_camLoggedScene != sceneId) {
                s_menuCamLogs = 0u;
            }
            s_camLoggedScene = sceneId;
            s_camLoggedPos = {cx, cy, cz};
            ++s_menuCamLogs;
            std::fprintf(stderr, "[wsr-vr] scn=%d camPos=(%.2f,%.2f,%.2f) fwd=(%.3f,%.3f,%.3f)\n", sceneId, cx, cy,
                         cz, -camView[8], -camView[9], -camView[10]);
        }
    }
}

uint32_t WsrVRGetSplitAxis() noexcept {
    std::lock_guard<std::mutex> lock(g_policy_mutex);
    return g_policy.split_axis;
}

void MkwVRFirstPersonCommit() noexcept {
    const int32_t commitScene = g_wsrSceneId.load(std::memory_order_acquire);
    if (commitScene == 14) {
        GolfUpdateGroundProfile();
    } else if (commitScene == 15) {
        DglUpdateGroundProfile();
    }
    std::lock_guard<std::mutex> lock(g_policy_mutex);
    ++g_policy.guest_frame_counter;
    const uint64_t frame = g_policy.guest_frame_counter;
    const int32_t sceneId = g_wsrSceneId.load(std::memory_order_acquire);
    {
        // TEMP (user: Showdown audio stutter and slow Miis while the eyes stay smooth): guest frame
        // pacing, once a second in the sport menu (scene 2; user 2026-12-23: "weird stuttering on the sport menu")
        // and the sports.
        using Clock = std::chrono::steady_clock;
        static Clock::time_point s_last{}, s_windowStart{};
        static uint32_t s_frames = 0, s_slow = 0;
        static double s_maxMs = 0.0;
        const auto now = Clock::now();
        if (s_last.time_since_epoch().count() != 0) {
            const double ms = std::chrono::duration<double, std::milli>(now - s_last).count();
            s_maxMs = std::max(s_maxMs, ms);
            s_slow += ms > 20.0 ? 1u : 0u;
            ++s_frames;
        } else {
            s_windowStart = now;
        }
        s_last = now;
        const double windowMs = std::chrono::duration<double, std::milli>(now - s_windowStart).count();
        if (windowMs >= 1000.0) {
            if (sceneId == 2 || sceneId >= 4) {
                std::fprintf(stderr, "[wsr-vr] guest-pace scn=%d frames=%u in %.0fms (%.1f fps) slow>20ms=%u max=%.1fms\n",
                             sceneId, s_frames, windowMs, s_frames * 1000.0 / windowMs, s_slow, s_maxMs);
            }
            // TEMP (Golf shadows on Quest, user 2026-12-17: "some shadows move with player head some do not", hard
            // dark edge on the fairway): Aurora frame-structure dumps (passes, copies, and the fresh EFB copies each
            // draw samples with its texgens), 2 frames every 20 s of scene 14, 8 times.
            static uint32_t s_golfDumpSeconds = 0u, s_golfDumps = 0u;
            if (sceneId == 14 && s_golfDumps < 8u && ++s_golfDumpSeconds % 20u == 0u) {
                ++s_golfDumps;
                aurora_request_frame_structure_dump(2u);
                std::fprintf(stderr, "[wsr-vr] golf frame-structure dump %u requested f=%llu\n", s_golfDumps,
                             static_cast<unsigned long long>(g_policy.guest_frame_counter));
            }
            s_frames = s_slow = 0;
            s_maxMs = 0.0;
            s_windowStart = now;
        }
    }
    // Basketball's versus card (user, run base_1798003703: "still black on vs screen"): two 341x456 halves drawn at the
    // EFB origin and copied to textures, which the eyes leave out, plus full-size passes that made the frame count as a
    // 3D view. Taken from the game's own state, renewed each frame by BskPreStep and running out 3 frames after it stops.
    const bool bskVsCard = sceneId == 8 && g_bsk.vsCard > 0u;
    if (g_bsk.vsCard > 0u) {
        --g_bsk.vsCard;
    }
    // Cycling's stage map (user: "the cycling map view is glitchy asf"): a full-screen picture with its own camera, which
    // from the saddle left a huge slab of island on the road. It goes to the flat screen while the game shows it.
    const bool bikeMap = sceneId == kSceneBike && VehBikeMapOpen();
    // Netplay split-screen (Phase 4): the local player's own pane was captured this frame, so
    // a split pass must not flatten the frame (no swordplay_rig wipe, no drop to FrontEnd).
    const bool netplay2P = mkw::netplay::IsNetplayEnabled() && mkw::netplay::PlayerCount() >= 2;
    const uint32_t localPlayerIdx = static_cast<uint32_t>(mkw::netplay::LocalPlayerIndex());
    // Basketball's vs card / the cycling stage map still flatten, pane or not.
    const bool localPaneCaptured = netplay2P && !bskVsCard && !bikeMap && localPlayerIdx < 2u &&
                                   g_policy.pane_captured[localPlayerIdx];
    const bool forceFlatSplit =
        bskVsCard || bikeMap || (!localPaneCaptured && sceneId != 2 && sceneId != 3 && sceneId != 6 && sceneId != 14 && sceneId != 15 &&
                      g_policy.saw_split_perspective && (sceneId == 4 || !g_policy.saw_main_perspective));
    if (sceneId == 4) {
        const int frameClass = forceFlatSplit ? 2 : (g_policy.saw_main_perspective ? 1 : 0);
        if (frameClass != g_policy.last_frame_class && g_policy.vp_class_logs < 200u) {
            ++g_policy.vp_class_logs;
            char sizes[96];
            size_t used = 0;
            sizes[0] = '\0';
            for (uint32_t i = 0; i < g_policy.frame_vp_count && used + 20u < sizeof(sizes); ++i) {
                used += static_cast<size_t>(std::snprintf(sizes + used, sizeof(sizes) - used, "%s%.0fx%.0f",
                                                          i ? "," : "", g_policy.frame_vp[i][0],
                                                          g_policy.frame_vp[i][1]));
            }
            static const char* kClass[] = {"none", "main", "split->flat"};
            std::fprintf(stderr, "[wsr-vr] swordplay frame view=%s viewports=[%s] roundInProgress=%d\n",
                         kClass[frameClass], sizes, SwordplayRoundInProgressLocked() ? 1 : 0);
        }
        g_policy.last_frame_class = frameClass;
        {
            // TEMP pass-structure dump arming.
            const auto& rig = g_policy.swordplay_rig;
            const bool ko = rig.isKnockedOff || rig.wasOppKnockedOff;
            if (g_policy.pass_dump_frames > 0u) {
                --g_policy.pass_dump_frames;
            }
            bool arm = false;
            const char* why = "";
            if (ko && !g_policy.pass_dump_prev_ko) {
                arm = true;
                why = rig.isKnockedOff ? "P1 ring-out start" : "opponent ring-out start";
                g_policy.pass_dump_ko_age = 0;
            } else if (ko && ++g_policy.pass_dump_ko_age % 90u == 0u) {
                arm = true;
                why = "ring-out +90f";
            } else if (rig.thumbstickUnlocked && !g_policy.pass_dump_prev_unlocked) {
                arm = true;
                why = "round unlocked (reference)";
            }
            g_policy.pass_dump_prev_ko = ko;
            g_policy.pass_dump_prev_unlocked = rig.thumbstickUnlocked;
            if (arm && g_policy.pass_dump_events < 16u) {
                ++g_policy.pass_dump_events;
                g_policy.pass_dump_frames = 2u;
                if (rig.sideBySide) {
                    // TEMP (Speed Slice neighbour): Aurora's per-pass copy / composite structure.
                    aurora_request_frame_structure_dump(2u);
                }
                std::fprintf(stderr, "[wsr-vr] pass dump armed (%s) f=%llu eye=(%.2f,%.2f,%.2f) knockedOff=%d oppKO=%d\n", why,
                             static_cast<unsigned long long>(frame), rig.lastEyePos.x, rig.lastEyePos.y,
                             rig.lastEyePos.z, rig.isKnockedOff ? 1 : 0, rig.wasOppKnockedOff ? 1 : 0);
            }
        }
    }
    g_policy.frame_vp_count = 0;
    {
        // Publish this frame's PIP insets (immersive Swordplay only) and age them.
        g_policy.published_subview_count = 0;
        const bool immersive =
            (sceneId == 2 || sceneId == 3 || sceneId == 4 || sceneId == 14 || sceneId == 11 || sceneId == 6 || sceneId == 7 ||
             sceneId == 8 || sceneId == 12 || sceneId == 15 || sceneId == 17 || IsVehScene(sceneId)) &&
            SelectPresentation(g_policy) == VRPresentationMode::ImmersiveRace;
        g_swfFirstPerson.store(sceneId == 4 && immersive && g_policy.camera_mode == CameraMode::FirstPerson,
                               std::memory_order_relaxed);
        g_swfShowdown.store(sceneId == 4 && immersive && g_policy.camera_mode == CameraMode::FirstPerson &&
                                g_policy.swordplay_rig.showdown,
                            std::memory_order_relaxed);
        SwfPublishHandPanelLocked();
        g_omkFirstPerson.store(sceneId == 17 && immersive && g_policy.camera_mode == CameraMode::FirstPerson,
                               std::memory_order_relaxed);
        g_wkbFirstPerson.store(sceneId == 12 && immersive && g_policy.camera_mode == CameraMode::FirstPerson,
                               std::memory_order_relaxed);
        g_vehFirstPerson.store(IsVehScene(sceneId) && immersive && g_policy.camera_mode == CameraMode::FirstPerson,
                               std::memory_order_relaxed);
        for (auto& slot : g_policy.subviews) {
            if (slot.ttl == 0u) {
                continue;
            }
            if (sceneId != 2 && sceneId != 3 && sceneId != 4 && sceneId != 14 && sceneId != 11 && sceneId != 6 && sceneId != 7 &&
                sceneId != 8 && sceneId != 12 && sceneId != 15 && sceneId != 17 && !IsVehScene(sceneId)) {
                slot.ttl = 0u;
                continue;
            }
            if (immersive && g_policy.published_subview_count < 4u) {
                std::copy(slot.rect, slot.rect + 4,
                          g_policy.published_subviews.begin() + g_policy.published_subview_count * 4u);
                ++g_policy.published_subview_count;
            }
            --slot.ttl;
        }
        ArcPublishAimRingLocked(sceneId == 6 && immersive);
        g_golfHideHudBar.store((sceneId == 14 || sceneId == 15) && immersive && g_policy.camera_mode == CameraMode::FirstPerson,
                               std::memory_order_relaxed);
        if (sceneId == 14) {
            GolfPublishWatchLocked(immersive);
            GolfPublishAimLineLocked(immersive);
            GolfPublishMeterLocked(immersive);
            GolfPublishTrailLocked(immersive);
        } else if (sceneId == 15) {
            GolfPublishWatchLocked(immersive);
            DglPublishAimCorridorLocked(immersive);
            DglPublishHudYawLocked();
            FldPublishDogCalloutLocked(false);
        } else if (sceneId == 7) {
            FldPublishDogCalloutLocked(immersive);
            DglPublishAimCorridorLocked(false);
        } else if (sceneId == 9) {
            // The shared immersive flag above leaves scene 9 out (its subview handling), so it never drew the
            // walls in run base_1797924282.
            BowlPublishHallWallsLocked(SelectPresentation(g_policy) == VRPresentationMode::ImmersiveRace);
            BowlThrowSampleLocked();
            FldPublishDogCalloutLocked(false);
            DglPublishAimCorridorLocked(false);
        } else {
            FldPublishDogCalloutLocked(false);
            DglPublishAimCorridorLocked(false);
        }
        // Shot window: from Golf's club contact until the next lie re-locks the stance (GolfRig::meterHitAt),
        // and from a Frisbee Golf release until the next throw spot (DglState::inFlight).
        {
            const bool fp = immersive && g_policy.camera_mode == CameraMode::FirstPerson;
            const bool golfArmed = fp && sceneId == 14 && g_golf.meterHitAt != std::chrono::steady_clock::time_point{};
            const bool dglArmed = fp && sceneId == 15 && g_dgl.inFlight;
            // Seat-space horizontal direction of the shot (world direction turned by the stance yaw).
            float dirX = 0.0f, dirZ = 0.0f;
            if (golfArmed) {
                const float yaw = GolfActiveYaw(g_golf), cr = std::cos(yaw), sr = std::sin(yaw);
                const detail::Vec3& d = g_golf.launchDir;
                dirX = cr * d.x - sr * d.z;
                dirZ = sr * d.x + cr * d.z;
            } else if (dglArmed) {
                const float cr = std::cos(g_dgl.stanceYaw), sr = std::sin(g_dgl.stanceYaw);
                const detail::Vec3& d = g_dgl.flightDir;
                dirX = cr * d.x - sr * d.z;
                dirZ = sr * d.x + cr * d.z;
            }
            ShotWindowPublishLocked(golfArmed ? 14 : dglArmed ? 15 : 0, dirX, dirZ,
                                    sceneId == 15 ? g_dgl.upm : g_golf.upm);
        }
    }
    // TEMP glf-cam: the frame's scene view against the last one, while Golf aims (camera moved > 0.5 u or
    // turned > 3 degrees in one frame), capped at 120 lines.
    if (sceneId == 14 && g_policy.last_scene_view_valid) {
        static Mtx34 s_prevView = kIdentityView;
        static uint32_t s_jumpLines = 0u;
        const Mtx34& v = g_policy.last_scene_view;
        const auto pos = [](const Mtx34& m) {
            return detail::Vec3{-(m[0] * m[3] + m[4] * m[7] + m[8] * m[11]), -(m[1] * m[3] + m[5] * m[7] + m[9] * m[11]),
                                -(m[2] * m[3] + m[6] * m[7] + m[10] * m[11])};
        };
        const detail::Vec3 pn = pos(v), pp = pos(s_prevView);
        const float dp = std::sqrt((pn.x - pp.x) * (pn.x - pp.x) + (pn.y - pp.y) * (pn.y - pp.y) + (pn.z - pp.z) * (pn.z - pp.z));
        const float dot = std::clamp(v[8] * s_prevView[8] + v[9] * s_prevView[9] + v[10] * s_prevView[10], -1.0f, 1.0f);
        const float dAngDeg = std::acos(dot) * 57.29578f;
        if (g_golf.hasStance && (dp > 0.5f || dAngDeg > 3.0f) && s_jumpLines < 120u) {
            ++s_jumpLines;
            std::fprintf(stderr, "[wsr-vr] glf-cam f=%llu jump dpos=%.2f dang=%.2f pos=(%.2f,%.2f,%.2f) fwd=(%.3f,%.3f,%.3f) slot=0x%08X\n",
                         static_cast<unsigned long long>(g_policy.guest_frame_counter), dp, dAngDeg, pn.x, pn.y, pn.z, -v[8],
                         -v[9], -v[10], g_policy.last_cam_addr);
        }
        // TEMP glf-cammode (2026-12-21, shot window: does the game's flight camera move?). Golf camera manager
        // M = *(0x806F5B58) (r13 - 11368, built by func_8040F368): mode objects at M+4 and M+24..M+56, active mode
        // *(M+8) with its id at +60; func_8040F1B8 picks the flight modes (M+40 / M+28 / M+36 via 0x8040EC58).
        // Logs every mode change, and the game camera every 15 frames while the ball flies.
        {
            static uint32_t s_prevMode = 0u;
            static uint32_t s_modeLines = 0u;
            static uint32_t s_flyCamLines = 0u;
            const uint32_t mgr = Memory::Contains(0x806F5B58u, 4u) ? Memory::Read32(0x806F5B58u) : 0u;
            if (mgr != 0u && Memory::Contains(mgr, 60u)) {
                const uint32_t mode = Memory::Read32(mgr + 8u);
                int slot = -1;
                for (uint32_t off = 4u; off <= 56u; off += 4u) {
                    if (off == 8u || off == 12u || off == 16u || off == 20u) {
                        continue;
                    }
                    if (Memory::Read32(mgr + off) == mode) {
                        slot = static_cast<int>(off);
                        break;
                    }
                }
                const uint32_t ballMgrC = Memory::Read32(0x806F5B80u);
                const uint32_t ballC = (ballMgrC != 0u && Memory::Contains(ballMgrC + 4804u, 4u)) ? Memory::Read32(ballMgrC + 4804u) : 0u;
                const bool flying = ballC != 0u && Memory::Contains(ballC, 200u) && Memory::Read8(ballC + 96u) != 0u;
                if (mode != s_prevMode && s_modeLines < 80u) {
                    ++s_modeLines;
                    const uint32_t id = (mode != 0u && Memory::Contains(mode, 64u)) ? Memory::Read32(mode + 60u) : 0xFFFFFFFFu;
                    const uint32_t vt = (mode != 0u && Memory::Contains(mode, 4u)) ? Memory::Read32(mode) : 0u;
                    std::fprintf(stderr, "[wsr-vr] glf-cammode f=%llu mode=0x%08X slot=M+%d id=%u vt=0x%08X ball %s cam=(%.1f,%.1f,%.1f)\n",
                                 static_cast<unsigned long long>(g_policy.guest_frame_counter), mode, slot, id, vt,
                                 flying ? "flying" : "still", pn.x, pn.y, pn.z);
                    s_prevMode = mode;
                }
                if (flying && (g_policy.guest_frame_counter % 15u) == 0u && s_flyCamLines < 160u) {
                    ++s_flyCamLines;
                    // Landing-camera inputs read by 0x8040CCC4 / 0x8040D85C: flight frame +92, predicted landing
                    // frame +316 (point +252), +328, +344, +348, +364, +349.
                    const bool pr = Memory::Contains(ballC, 368u);
                    std::fprintf(stderr, "[wsr-vr] glf-flycam f=%llu slot=M+%d cam=(%.1f,%.1f,%.1f) fwd=(%.3f,%.3f,%.3f) ball=(%.1f,%.1f,%.1f)"
                                 " fr=%d land@%d (%.1f,%.1f,%.1f) +328=%d +344=%d +348=%u +349=%u +364=0x%08X\n",
                                 static_cast<unsigned long long>(g_policy.guest_frame_counter), slot, pn.x, pn.y, pn.z, -v[8], -v[9],
                                 -v[10], Memory::ReadFloat32(ballC + 0x30u), Memory::ReadFloat32(ballC + 0x34u),
                                 Memory::ReadFloat32(ballC + 0x38u), static_cast<int32_t>(Memory::Read32(ballC + 92u)),
                                 pr ? static_cast<int32_t>(Memory::Read32(ballC + 316u)) : -9999,
                                 pr ? Memory::ReadFloat32(ballC + 252u) : 0.0f, pr ? Memory::ReadFloat32(ballC + 256u) : 0.0f,
                                 pr ? Memory::ReadFloat32(ballC + 260u) : 0.0f, pr ? static_cast<int32_t>(Memory::Read32(ballC + 328u)) : 0,
                                 pr ? static_cast<int32_t>(Memory::Read32(ballC + 344u)) : 0, pr ? Memory::Read8(ballC + 348u) : 0u,
                                 pr ? Memory::Read8(ballC + 349u) : 0u, pr ? Memory::Read32(ballC + 364u) : 0u);
                }
            }
        }
        // glf-mv: rotation deltas. D(a, b) = Ra * Rb^T; err(x, y) = angle of Dx * Dy^T.
        static std::array<std::array<float, 12>, kGlfMvMax> s_mvPrev{};
        static size_t s_mvPrevCount = 0;
        static bool s_mvPrevValid = false;
        static Mtx34 s_camPrev2 = kIdentityView;
        static uint32_t s_mvLines = 0u;
        g_glfMvArmed.store(false, std::memory_order_relaxed);
        const auto delta = [](const float* a, const float* b, float* d) {
            for (int r = 0; r < 3; ++r)
                for (int c = 0; c < 3; ++c)
                    d[r * 3 + c] = a[r * 4 + 0] * b[c * 4 + 0] + a[r * 4 + 1] * b[c * 4 + 1] + a[r * 4 + 2] * b[c * 4 + 2];
        };
        const auto angleBetween = [](const float* x, const float* y) {
            // M = X * Y^T; angle = atan2(|skew(M)|, (tr M - 1) / 2), precise for small angles.
            double m[9];
            for (int r = 0; r < 3; ++r)
                for (int c = 0; c < 3; ++c)
                    m[r * 3 + c] = double(x[r * 3 + 0]) * y[c * 3 + 0] + double(x[r * 3 + 1]) * y[c * 3 + 1] +
                                   double(x[r * 3 + 2]) * y[c * 3 + 2];
            const double sx = m[7] - m[5], sy = m[2] - m[6], sz = m[3] - m[1];
            const double s = 0.5 * std::sqrt(sx * sx + sy * sy + sz * sz);
            const double co = (m[0] + m[4] + m[8] - 1.0) * 0.5;
            return static_cast<float>(std::atan2(s, co) * 57.29577951308232);
        };
        // Every frame while the stance is held (also frames where the camera stood still: a draw that still
        // turns then is a frame behind). Per index: "now" = turned like the camera this frame, "prev" =
        // like the camera last frame (draws one frame stale against the anchor), "fixed" = did not turn
        // (camera-fixed or 2D), "other" = neither (moving objects or a changed draw order).
        if (g_golf.hasStance && g_glfMvTaken && s_mvPrevValid && dAngDeg < 10.0f && s_mvLines < 600u) {
            float dCamNow[9], dCamPrev[9];
            delta(v.data(), s_prevView.data(), dCamNow);
            delta(s_prevView.data(), s_camPrev2.data(), dCamPrev);
            const float id9[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
            const float camNowDeg = angleBetween(dCamNow, id9), camPrevDeg = angleBetween(dCamPrev, id9);
            if (camNowDeg > 0.1f || camPrevDeg > 0.1f) {
                uint32_t nNow = 0, nPrev = 0, nFixed = 0, nOther = 0, nBoth = 0;
                int firstPrev = -1, firstNow = -1;
                const size_t n = std::min(g_glfMvCount, s_mvPrevCount);
                for (size_t i = 0; i < n; ++i) {
                    float dMv[9];
                    delta(g_glfMvThis[i].data(), s_mvPrev[i].data(), dMv);
                    const float mvDeg = angleBetween(dMv, id9);
                    const float eNow = angleBetween(dMv, dCamNow), ePrev = angleBetween(dMv, dCamPrev);
                    const bool okNow = eNow < 0.04f, okPrev = ePrev < 0.04f;
                    if (okNow && okPrev) {
                        ++nBoth;
                    } else if (okNow) {
                        ++nNow;
                        if (firstNow < 0) firstNow = static_cast<int>(i);
                    } else if (okPrev) {
                        ++nPrev;
                        if (firstPrev < 0) firstPrev = static_cast<int>(i);
                    } else if (mvDeg < 0.02f) {
                        ++nFixed;
                    } else {
                        ++nOther;
                    }
                }
                ++s_mvLines;
                const auto& fp = g_glfMvThis[firstPrev >= 0 ? firstPrev : 0];
                std::fprintf(stderr,
                             "[wsr-vr] glf-mv f=%llu camNow=%.3f camPrev=%.3f mtx=%zu/%zu now=%u prev=%u both=%u fixed=%u other=%u firstNow=%d firstPrev=%d prevT=(%.1f,%.1f,%.1f)\n",
                             static_cast<unsigned long long>(g_policy.guest_frame_counter), camNowDeg, camPrevDeg,
                             g_glfMvCount, s_mvPrevCount, nNow, nPrev, nBoth, nFixed, nOther, firstNow, firstPrev,
                             fp[3], fp[7], fp[11]);
            }
        }
        g_glfMvArmed.store(false, std::memory_order_relaxed);
        if (g_glfMvTaken) {
            s_mvPrev = g_glfMvThis;
            s_mvPrevCount = g_glfMvCount;
            s_mvPrevValid = true;
        } else {
            s_mvPrevValid = false;
        }
        g_glfMvTaken = false;
        g_glfMvCount = 0;
        s_camPrev2 = s_prevView;
        s_prevView = v;
    }
    g_policy.saw_split_perspective = false;
    g_policy.captured_cam_this_frame = false;
    g_policy.pane_captured[0] = false;
    g_policy.pane_captured[1] = false;
    if (forceFlatSplit) {
        g_policy.saw_main_perspective = false;
        g_policy.perspective_hold_frames = 0u;
        g_policy.swordplay_rig = {};
    } else if (g_policy.saw_main_perspective) {
        // Golf (14) and Frisbee Golf (15) skip 3D perspective for 5-7 guest frames during the
        // shot/hole transition fade before teleporting; hold ImmersiveRace across that brief gap
        // so VirtualScreen never flashes for 2-4 frames right before teleporting.
        g_policy.perspective_hold_frames =
            (sceneId == 2 || sceneId == 3 || sceneId == 6 || sceneId == 12 || sceneId == 14 || sceneId == 15 || sceneId == 17 || IsVehScene(sceneId)) ? 15u : 3u;
        g_policy.saw_main_perspective = false;
    } else if (g_policy.perspective_hold_frames > 0u) {
        --g_policy.perspective_hold_frames;
    }

    if (sceneId == 4) {
        auto& rig = g_policy.swordplay_rig;
        if (!rig.hasP1Mii && rig.candMii1Addr != 0) {
            rig.p1MdlAddr = rig.candMii1Addr;
            rig.p1Pos = rig.candMii1Pos;
            rig.p1ScaleY = rig.candMii1Scale;
            rig.hasP1Mii = true;
            if (rig.candMii2Addr != 0) {
                rig.oppMdlAddr = rig.candMii2Addr;
                rig.oppPos = rig.candMii2Pos;
                rig.hasOppMii = true;
            }
        }
        if (rig.hasP1Mii && !rig.hasOppMii && rig.candMii2Addr != 0) {
            rig.oppMdlAddr = rig.candMii2Addr;
            rig.oppPos = rig.candMii2Pos;
            rig.hasOppMii = true;
        }
        if (rig.hasP1Mii && !rig.loggedMii) {
            rig.loggedMii = true;
            std::fprintf(stderr,
                         "[wsr-vr] swordplay P1 Mii mdl=0x%08X pos=(%.2f,%.2f,%.2f) scaleY=%.2f opp=0x%08X oppPos=(%.2f,%.2f,%.2f)\n",
                         rig.p1MdlAddr, rig.p1Pos.x, rig.p1Pos.y, rig.p1Pos.z, rig.p1ScaleY,
                         rig.oppMdlAddr, rig.oppPos.x, rig.oppPos.y, rig.oppPos.z);
        }
        rig.candMii1Addr = 0;
        rig.candMii1DistSq = 1.0e30f;
        rig.candMii2Addr = 0;
        rig.candMii2DistSq = 1.0e30f;
    }

    // Title / Game Select (2/3), Golf (14), and Frisbee Golf (15) stay in ImmersiveRace across
    // course loads and transitions (2D loading/banners/menus render on the stereo HUD quad), while
    // exiting to Strap/SaveDataLoad (0/1) still returns to VirtualScreen.
    if (g_policy.perspective_hold_frames > 0u || sceneId == 2 || sceneId == 3 || sceneId == 6 || sceneId == 14 || sceneId == 15 ||
        localPaneCaptured) {
        MkwVRSceneObservation scene{};
        scene.mode = VRSceneMode::Race;
        scene.local_player_count = localPaneCaptured ? static_cast<uint32_t>(mkw::netplay::PlayerCount()) : 1u;
        scene.guest_frame_index = frame;
        scene.local_human = true;

        MkwVRCameraObservation cam{};
        cam.view_from_world = g_policy.last_scene_view_valid ? g_policy.last_scene_view : kIdentityView;
        cam.guest_camera_address = g_policy.last_cam_addr;
        cam.guest_frame_index = frame;
        cam.valid = true;

        ApplyPolicyMutation([&] {
            g_policy.scene = scene;
            g_policy.camera = cam;
        });
    } else {
        MkwVRSceneObservation scene{};
        scene.mode = VRSceneMode::FrontEnd;
        scene.local_player_count = 0u;
        scene.guest_frame_index = frame;
        scene.local_human = false;

        ApplyPolicyMutation([&] {
            g_policy.scene = scene;
            g_policy.camera.valid = false;
        });
    }
}

bool WsrVRShouldSkipRflHeadDraw(uint32_t charModelAddr) noexcept {
    const int32_t rflScene = g_wsrSceneId.load(std::memory_order_acquire);
    if (rflScene == 17) {
        return OmkHideHead(charModelAddr);
    }
    if ((rflScene == 12 || IsVehScene(rflScene)) && charModelAddr != 0u && Memory::Contains(charModelAddr, 48u)) {
        std::lock_guard<std::mutex> lock(g_policy_mutex);
        if (!g_policy.last_scene_view_valid) {
            return false;
        }
        const float vx = Memory::ReadFloat32(charModelAddr + 12u);
        const float vy = Memory::ReadFloat32(charModelAddr + 28u);
        const float vz = Memory::ReadFloat32(charModelAddr + 44u);
        const Mtx34 inv = InvertAffineMtx34(g_policy.last_scene_view);
        const detail::Vec3 head{inv[0] * vx + inv[1] * vy + inv[2] * vz + inv[3],
                                 inv[4] * vx + inv[5] * vy + inv[6] * vz + inv[7],
                                 inv[8] * vx + inv[9] * vy + inv[10] * vz + inv[11]};
        return rflScene == 12 ? WkbOwnHeadLocked(head) : VehOwnHeadLocked(head);
    }
    if (rflScene == 14 && charModelAddr != 0u && Memory::Contains(charModelAddr, 48u)) {
        // Golf: skip the golfer's own Mii head while the first-person stance is shown.
        // Same posMtx-to-world conversion as the Swordplay path below.
        std::lock_guard<std::mutex> lock(g_policy_mutex);
        if (!g_golf.hasRigPose || !g_golf.hasAvatar || !g_policy.last_scene_view_valid ||
            g_policy.camera_mode != CameraMode::FirstPerson ||
            SelectPresentation(g_policy) != VRPresentationMode::ImmersiveRace) {
            return false;
        }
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
        const float dx = wx - g_golf.avatarPos.x, dz = wz - g_golf.avatarPos.z;
        return dx * dx + dz * dz < (6.0f * 6.0f) && wy > g_golf.avatarPos.y - 2.0f &&
               wy < g_golf.avatarPos.y + 25.0f;
    }
    if (rflScene == 11 && charModelAddr != 0u && Memory::Contains(charModelAddr, 48u)) {
        // Table Tennis (user 2026-12-17: "You can still see the Mii head right after a rally finishes"). The
        // body and hands are hidden by their ScnObj draw-disable bits; the RFL head is drawn on its own
        // (RFL::DrawOpaCore 0x80102F28 / DrawXluCore 0x80103434). During a rally it sits inside the near clip
        // at the eye; after the point the game walks its Mii back while the view stays at the stance, so the
        // head came into view. Skip the player's head while first person is shown: any head on the player's
        // end within 10 u (about 1.3 m) of the player's Mii or of the eye, sideways.
        if (!g_pngFirstPerson.load(std::memory_order_relaxed)) {
            return false;
        }
        std::lock_guard<std::mutex> lock(g_policy_mutex);
        const auto& pr = g_png;
        if (pr.side == 0 || !pr.hasAvatar || !pr.hasRigPose || !g_policy.last_scene_view_valid) {
            return false;
        }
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
        if ((wz < 0.0f ? -1 : 1) != pr.side) {
            return false;  // the opponent's end
        }
        const float ax = wx - pr.avatarPos.x, az = wz - pr.avatarPos.z;
        const float ex = wx - pr.lastEyePos.x, ez = wz - pr.lastEyePos.z;
        const bool nearMii = ax * ax + az * az < 10.0f * 10.0f && wy > pr.avatarPos.y - 2.0f &&
                             wy < pr.avatarPos.y + 25.0f;
        const bool nearEye = ex * ex + ez * ez < 10.0f * 10.0f && std::fabs(wy - pr.lastEyePos.y) < 12.0f;
        const bool skip = nearMii || nearEye;
        static uint32_t s_pngLogs = 0;
        if (skip && s_pngLogs < 8u) {
            ++s_pngLogs;
            std::fprintf(stderr,
                         "[wsr-vr] png player RFL head skipped model=0x%08X head=(%.2f,%.2f,%.2f) mii=(%.2f,%.2f,%.2f) "
                         "eye=(%.2f,%.2f,%.2f)\n",
                         charModelAddr, wx, wy, wz, pr.avatarPos.x, pr.avatarPos.y, pr.avatarPos.z, pr.lastEyePos.x,
                         pr.lastEyePos.y, pr.lastEyePos.z);
        }
        return skip;
    }
    if (rflScene == 8 && charModelAddr != 0u && Memory::Contains(charModelAddr, 48u)) {
        std::lock_guard<std::mutex> lock(g_policy_mutex);
        if (!g_bsk.hasPlayer || !g_bsk.hasRigPose || !g_policy.last_scene_view_valid ||
            !g_bskFirstPerson.load(std::memory_order_relaxed)) {
            return false;
        }
        const float vx = Memory::ReadFloat32(charModelAddr + 12u);
        const float vy = Memory::ReadFloat32(charModelAddr + 28u);
        const float vz = Memory::ReadFloat32(charModelAddr + 44u);
        const Mtx34 inv = InvertAffineMtx34(g_policy.last_scene_view);
        const float dx = inv[0] * vx + inv[1] * vy + inv[2] * vz + inv[3] - g_bsk.bodyPos.x;
        const float dz = inv[8] * vx + inv[9] * vy + inv[10] * vz + inv[11] - g_bsk.bodyPos.z;
        const bool own = dx * dx + dz * dz < 4.0f * 4.0f;  // teammates and defenders stand close: only our own head
        if (own && g_bsk.headLogs < 5u) {
            ++g_bsk.headLogs;
            std::fprintf(stderr, "[wsr-vr] bsk own Mii head %.1f u above its feet, eye %.1f u, upm %.2f\n",
                         inv[4] * vx + inv[5] * vy + inv[6] * vz + inv[7] - g_bsk.bodyPos.y,
                         g_bsk.lastEyePos.y - g_bsk.bodyPos.y, g_bsk.upm);
        }
        return own;
    }
    if ((rflScene == 6 || rflScene == 7 || rflScene == 15) && charModelAddr != 0u && Memory::Contains(charModelAddr, 48u)) {
        std::lock_guard<std::mutex> lock(g_policy_mutex);
        const bool isDgl = (rflScene == 15);
        const bool isArc = (rflScene == 6);
        const bool hasAvatar = isArc ? g_arc.hasAvatar : isDgl ? g_dgl.hasAvatar : g_fld.hasAvatar;
        const bool hasRigPose = isArc ? g_arc.hasRigPose : isDgl ? g_dgl.hasRigPose : g_fld.hasRigPose;
        const detail::Vec3 avatarPos = isArc ? g_arc.avatarPos : isDgl ? g_dgl.avatarPos : g_fld.avatarPos;
        const detail::Vec3 lastEyePos = isArc ? g_arc.lastEyePos : isDgl ? g_dgl.lastEyePos : g_fld.lastEyePos;
        if (!hasAvatar || !hasRigPose || !g_policy.last_scene_view_valid ||
            g_policy.camera_mode != CameraMode::FirstPerson ||
            SelectPresentation(g_policy) != VRPresentationMode::ImmersiveRace) {
            return false;
        }
        const float vx = Memory::ReadFloat32(charModelAddr + 12u);
        const float vy = Memory::ReadFloat32(charModelAddr + 28u);
        const float vz = Memory::ReadFloat32(charModelAddr + 44u);
        if (!detail::IsFiniteFloat(&vx) || !detail::IsFiniteFloat(&vy) || !detail::IsFiniteFloat(&vz)) {
            return false;
        }
        const Mtx34 inv = InvertAffineMtx34(g_policy.last_scene_view);
        const float wx = inv[0] * vx + inv[1] * vy + inv[2] * vz + inv[3];
        const float wy = inv[4] * vx + inv[5] * vy + inv[6] * vz + inv[7];
        const float wz = inv[8] * vx + inv[9] * vy + inv[10] * vz + inv[11];
        const float ax = wx - avatarPos.x, az = wz - avatarPos.z;
        const float ex = wx - lastEyePos.x, ez = wz - lastEyePos.z;
        const bool nearMii = ax * ax + az * az < 10.0f * 10.0f && wy > avatarPos.y - 2.0f &&
                             wy < avatarPos.y + 25.0f;
        const bool nearEye = ex * ex + ez * ez < 10.0f * 10.0f && std::fabs(wy - lastEyePos.y) < 12.0f;
        return nearMii || nearEye;
    }
    if (rflScene != 4 || charModelAddr == 0u ||
        !Memory::Contains(charModelAddr, 48u)) {
        return false;
    }
    return SwfHideOwnHead(charModelAddr);
}

uint32_t WsrVRGetStereoExcludedSubviews(float* outRects16) noexcept {
    std::lock_guard<std::mutex> lock(g_policy_mutex);
    const uint32_t n = g_policy.published_subview_count;
    std::copy(g_policy.published_subviews.begin(), g_policy.published_subviews.begin() + n * 4u, outRects16);
    return n;
}

bool MkwVRReadSceneView(Mtx34& view) noexcept {
    std::lock_guard<std::mutex> lock(g_policy_mutex);
    if (!g_policy.last_scene_view_valid) {
        return false;
    }
    view = g_policy.last_scene_view;
    return true;
}

bool MkwVRInRace() noexcept {
    std::lock_guard<std::mutex> lock(g_policy_mutex);
    return SelectPresentation(g_policy) == VRPresentationMode::ImmersiveRace;
}

bool MkwVRCameraSwitchAvailable() noexcept {
    return MkwVRInRace();
}

CameraMode MkwVRSelectedCameraMode() noexcept {
    std::lock_guard<std::mutex> lock(g_policy_mutex);
    return g_policy.camera_mode;
}

CameraMode MkwVRGetCameraMode() noexcept {
    std::lock_guard<std::mutex> lock(g_policy_mutex);
    if (SelectPresentation(g_policy) != VRPresentationMode::ImmersiveRace) {
        return CameraMode::Game;
    }
    return g_policy.camera_mode;
}

bool MkwVRSetCameraMode(CameraMode mode) noexcept {
    std::lock_guard<std::mutex> lock(g_policy_mutex);
    if (g_policy.camera_mode == mode) {
        return false;
    }
    g_policy.camera_mode = mode;
    std::fprintf(stderr, "[wsr-vr] camera mode -> %s\n",
                 mode == CameraMode::FirstPerson ? "first-person" : "game");
    return true;
}

// Teleport blink (user, 2026-12-23: "darken the screen on teleport like most vr games do. This goes for any time we
// teleport in any sport, even if its only a few inches or degrees"). Every sport's view reaches the eyes as
// anchor x scene view = world-to-seat, so one check on that pose covers all of them: a step in one frame that no
// walking, jumping or fall explains is a teleport. That frame is drawn black, held, then faded in.
float WsrVRTeleportFade(const float* anchorFromScene, float unitsPerMeter) noexcept {
    using Clock = std::chrono::steady_clock;
    constexpr float kHoldS = 0.10f, kFadeInS = 0.20f;
    struct State {
        bool has = false;
        int32_t scene = -1;
        detail::Vec3 eye{};
        float yaw = 0.0f, upm = 1.0f;
        float lastStep = 0.0f, lastTurn = 0.0f;  // m, rad: a steady motion is no teleport
        bool hasHead = false;
        float headX = 0.0f, headZ = 0.0f, headYaw = 0.0f;  // seat frame
        float headUp[2] = {};    // the head's own height in the world, m: one and two frames ago
        uint32_t headUps = 0;    // how many of the two are known
        bool lost = false;       // the player's view was away (flat screen) since the last frame with one
        // TEMP bwl-steady: how far the pins (0, 0, -187) move against the seat from frame to frame.
        detail::Vec3 pin{};
        float pinMax = 0.0f, roundMax = 0.0f;
        uint32_t pinMoves = 0, pinFrames = 0;
        Clock::time_point at{}, movedAt{}, darkAt{}, darkSince{};
        bool dark = false;
        uint32_t logs = 0;
        // Scene change: black from the new scene until the player's own view stands (or kSceneMaxS of its frames).
        uint32_t sceneSerial = 0, stanceSerial = 0;
        bool waiting = false, waitTimed = false;
        Clock::time_point waitSince{}, freezeSince{}, freezeAt{};
        bool covered = false;  // last frame's cover, for the log
    };
    constexpr float kSceneMaxS = 2.5f, kFreezeMaxS = 1.5f;
    static State s;  // guest thread only
    const auto now = Clock::now();
    const auto seconds = [](Clock::duration d) { return std::chrono::duration<float>(d).count(); };
    const uint32_t present = g_blinkPresent.fetch_add(1u, std::memory_order_acq_rel);
    const int32_t sceneNow = g_wsrSceneId.load(std::memory_order_acquire);
    const uint32_t stanceNow = g_blinkStanceSerial.load(std::memory_order_acquire);
    if (const uint32_t serial = g_blinkSceneSerial.load(std::memory_order_acquire); serial != s.sceneSerial) {
        s.sceneSerial = serial;
        s.stanceSerial = stanceNow;
        s.waiting = true;
        s.waitTimed = false;
    }
    bool cover = false;
    if (s.waiting) {
        const bool needsStance = sceneNow == 6 || sceneNow == 14 || sceneNow == 15;
        if (anchorFromScene != nullptr && !s.waitTimed) {
            s.waitTimed = true;
            s.waitSince = now;
        }
        const bool timeout = s.waitTimed && seconds(now - s.waitSince) > (sceneNow == 4 ? 10.0f : kSceneMaxS);
        const bool ready = needsStance ? stanceNow != s.stanceSerial
                                       : anchorFromScene != nullptr &&
                                             (sceneNow != 4 || g_swfViewReady.load(std::memory_order_relaxed));
        if (sceneNow < 4 || ready || timeout) {
            s.waiting = false;
            std::fprintf(stderr, "[wsr-vr] scene blink ends scene=%d (%s) after %.2f s\n", sceneNow,
                         sceneNow < 4 ? "left" : ready ? "view ready" : "time",
                         s.waitTimed ? seconds(now - s.waitSince) : 0.0f);
        }
        cover = sceneNow >= 4;
    }
    if (sceneNow >= 4 && g_blinkFreezeAt.load(std::memory_order_acquire) == present) {
        if (s.freezeAt == Clock::time_point{} || seconds(now - s.freezeAt) > 0.5f) {
            s.freezeSince = now;
        }
        s.freezeAt = now;
        // Bowling: the game starts this wipe when the last pin falls (0x804F4C98 / 0x804F4CAC) and keeps drawing the
        // whole hall under it, so the eyes keep their view (user, 2026-12-24: "blacks out like when hitting a strike").
        cover = cover || (sceneNow != 9 && seconds(now - s.freezeSince) < kFreezeMaxS);
    }
    const float fader = sceneNow >= 4 && g_blinkFaderAt.load(std::memory_order_acquire) == present
                            ? static_cast<float>(g_blinkFaderAlpha.load(std::memory_order_relaxed)) / 255.0f
                            : 0.0f;
    cover = cover || fader > 0.98f;
    if (cover != s.covered) {
        static uint32_t s_coverLogs = 0;
        if (s_coverLogs < 80u) {
            ++s_coverLogs;
            std::fprintf(stderr, "[wsr-vr] eyes %s scene=%d (waiting=%d wipe=%d fader=%.2f)%s\n",
                         cover ? "black" : "back", sceneNow, s.waiting ? 1 : 0, s.freezeAt == now ? 1 : 0, fader,
                         sceneNow == 9 ? " bowling" : "");
        }
        s.covered = cover;
    }
    if (anchorFromScene != nullptr && unitsPerMeter > 0.0f) {
        const DrivingSnapshot d = OpenXRReadDriving();
        OpenXRWiiRemoteSample xr{};
        const bool hasXr = OpenXRReadWiiRemote(xr);
        std::lock_guard<std::mutex> lock(g_policy_mutex);
        const int32_t scene = g_wsrSceneId.load(std::memory_order_acquire);
        double m[12];
        const Mtx34& v = g_policy.last_scene_view;
        for (int r = 0; r < 3; ++r) {
            for (int c = 0; c < 4; ++c) {
                m[r * 4 + c] = static_cast<double>(anchorFromScene[r * 4 + 0]) * v[c] +
                               static_cast<double>(anchorFromScene[r * 4 + 1]) * v[4 + c] +
                               static_cast<double>(anchorFromScene[r * 4 + 2]) * v[8 + c] +
                               (c == 3 ? static_cast<double>(anchorFromScene[r * 4 + 3]) : 0.0);
            }
        }
        // Rigid view: eye = -R^T t; seat back axis = row 2.
        const detail::Vec3 eye{static_cast<float>(-(m[0] * m[3] + m[4] * m[7] + m[8] * m[11])),
                               static_cast<float>(-(m[1] * m[3] + m[5] * m[7] + m[9] * m[11])),
                               static_cast<float>(-(m[2] * m[3] + m[6] * m[7] + m[10] * m[11]))};
        const float yaw = static_cast<float>(std::atan2(m[8], m[10]));
        const float gap = s.has ? seconds(now - s.at) : 1.0e3f;
        const float dt = std::clamp(gap, 1.0f / 60.0f, 0.05f);

        // Motion the player sees as movement: the stick where it walks, jumps, dunks, knockback and falls.
        const auto& rig = g_policy.swordplay_rig;
        const bool walks = scene == 4 || scene == 8 || scene == 11;
        const bool stick = walks && hasXr && (std::fabs(xr.stick[0]) > 0.10f || std::fabs(xr.stick[1]) > 0.10f);
        const bool thrown = scene == 4 && (rig.isKnockedOff || rig.knockbackFrames > 0);
        const bool jump = scene == 8 && (g_bsk.jumping || g_bsk.dunk);
        if (stick || thrown || jump || (scene == 4 && rig.showdown)) {
            s.movedAt = now;
        }
        const bool moving = s.movedAt != Clock::time_point{} && seconds(now - s.movedAt) < 0.15f;
        // The skydive, the tow and the vehicles move the player all the time.
        const float allowed = scene == 17 || scene == 12 || IsVehScene(scene) ? 1.0f
                              : !moving   ? (scene == 8 ? 0.06f : 0.035f)
                                          : (thrown ? 30.0f : jump ? 14.0f : 8.0f) * dt;
        // Eye height follows the measured floor in small steps. Skydiving falls 2 to 3.2 u (up to 0.44 m) a frame.
        const float allowedUp = std::max(allowed, 0.12f);

        // The runtime moves its LOCAL and STAGE origins when the headset is put back on. The seat's height then
        // changes and the head's height in the seat changes by the opposite, in this frame or the next: the player
        // sees no step (run base_1798111817: three black blinks of up=0.208 to 0.382 m, step 0). So the height is
        // judged by where the head is in the world, against each of the last two frames.
        const float headUp = eye.y / unitsPerMeter + d.seat_from_head[7];

        const char* why = nullptr;
        float step = 0.0f, turn = 0.0f, up = 0.0f;
        // A slow frame is no new view: after a hitch the pose is compared as usual (same run: a 280 ms hitch blinked).
        if (!s.has || s.lost || gap > 2.0f || s.scene != scene) {
            why = scene >= 4 ? "new view" : nullptr;
        } else {
            step = std::hypot(eye.x - s.eye.x, eye.z - s.eye.z) / unitsPerMeter;
            up = std::fabs(eye.y - s.eye.y) / unitsPerMeter;
            for (uint32_t i = 0; d.head_tracked && i < s.headUps; ++i) {
                up = std::min(up, std::fabs(headUp - s.headUp[i]));
            }
            turn = std::fabs(std::remainder(yaw - s.yaw, 6.2831853f));
            if ((step > allowed && step > 2.0f * s.lastStep) || up > allowedUp) {
                why = "moved";
            } else if (turn > 0.0175f && turn > 2.0f * s.lastTurn) {
                why = "turned";
            } else if (std::fabs(unitsPerMeter - s.upm) > 0.05f * s.upm) {
                why = "rescaled";
            }
        }
        // A recenter moves the seat under the head instead: the head jumps within the seat.
        bool hasHead = false;
        float hx = 0.0f, hz = 0.0f, hyaw = 0.0f;
        if (d.head_tracked) {
            hasHead = true;
            hx = d.seat_from_head[3];
            hz = d.seat_from_head[11];
            hyaw = std::atan2(-d.seat_from_head[8], d.seat_from_head[0]);  // from the right axis: steady looking down
            if (why == nullptr && s.hasHead && gap < 0.10f && scene >= 4 &&
                (std::hypot(hx - s.headX, hz - s.headZ) > 0.20f ||
                 std::fabs(std::remainder(hyaw - s.headYaw, 6.2831853f)) > 0.60f)) {
                why = "recentred";
            }
        }
        if (why != nullptr) {
            // Never dark for long: something that keeps jumping is let through after a second.
            const bool stillDark = s.dark && seconds(now - s.darkAt) < kHoldS + kFadeInS;
            if (!stillDark) {
                s.darkSince = now;
            }
            if (!stillDark || seconds(now - s.darkSince) < 1.0f) {
                s.dark = true;
                s.darkAt = now;
            }
            if (s.logs < 200u) {
                ++s.logs;
                std::fprintf(stderr, "[wsr-vr] teleport blink (%s) scene=%d step=%.3f m up=%.3f m turn=%.1f deg f=%llu\n", why,
                             scene, step, up, turn * 57.29578f,
                             static_cast<unsigned long long>(g_policy.guest_frame_counter));
            }
        }
        if (scene == 9) {
            const detail::Vec3 pin{static_cast<float>(m[3] - 187.0 * m[2]), static_cast<float>(m[7] - 187.0 * m[6]),
                                   static_cast<float>(m[11] - 187.0 * m[10])};
            // What the transposed inverse used until 2026-12-24 added: (R^T R - I) p.
            float rounding = 0.0f;
            for (int c = 0; c < 3; ++c) {
                const float dot = v[c] * v[2] + v[4 + c] * v[6] + v[8 + c] * v[10];
                rounding = std::max(rounding, 187.0f * std::fabs(dot - (c == 2 ? 1.0f : 0.0f)));
            }
            s.roundMax = std::max(s.roundMax, rounding / unitsPerMeter);
            if (s.has && s.scene == scene && why == nullptr) {
                const float moved = std::hypot(pin.x - s.pin.x, pin.y - s.pin.y, pin.z - s.pin.z) / unitsPerMeter;
                s.pinMax = std::max(s.pinMax, moved);
                s.pinMoves += moved > 0.002f;
            }
            s.pin = pin;
            if (++s.pinFrames >= 300u) {
                std::fprintf(stderr, "[wsr-vr] bwl-steady 300 frames: pins moved over 2 mm in %u, max %.1f mm; old inverse up to %.1f mm\n",
                             s.pinMoves, s.pinMax * 1000.0f, s.roundMax * 1000.0f);
                s.pinFrames = s.pinMoves = 0;
                s.pinMax = s.roundMax = 0.0f;
            }
        }
        if (!d.head_tracked || !s.has || s.lost || s.scene != scene) {
            s.headUps = 0;
        }
        if (d.head_tracked) {
            s.headUp[1] = s.headUp[0];
            s.headUp[0] = headUp;
            s.headUps = std::min(s.headUps + 1u, 2u);
        }
        s.lost = false;
        s.has = true;
        s.scene = scene;
        s.eye = eye;
        s.yaw = yaw;
        s.upm = unitsPerMeter;
        s.lastStep = step;
        s.lastTurn = turn;
        s.hasHead = hasHead;
        s.headX = hx;
        s.headZ = hz;
        s.headYaw = hyaw;
        s.at = now;
    }
    if (cover) {
        if (!s.dark) {
            s.darkSince = now;
        }
        s.dark = true;
        s.darkAt = now;
    }
    if (anchorFromScene == nullptr) {
        s.lost = true;
        return 0.0f;  // the flat screen (versus cards, loading) stays visible
    }
    if (!s.dark) {
        return fader;
    }
    const float t = (seconds(now - s.darkAt) - kHoldS) / kFadeInS;
    if (t >= 1.0f) {
        s.dark = false;
        return fader;
    }
    const float x = std::clamp(t, 0.0f, 1.0f);
    return std::max(fader, 1.0f - x * x * (3.0f - 2.0f * x));
}

namespace {

// Netplay turn-based spectating (Phase 3). Caller holds g_policy_mutex.
// Golf (14) / Frisbee Golf (15): current player (*(*(0x806F5B08) + 1636)) of the player
// count at +1644. Archery (6): the archer whose turn it is (*(*(0x806F6210) + 0x54));
// distinct avatars are indexed in first-seen order (0 for the first, then 1..3 once a
// second distinct avatar has been seen), in g_policy.arc_turn_avatars (cleared on scene
// change). Any other scene (incl. Bowling 9): -1, no spectating.
int32_t ActiveTurnPlayerIndexLocked(int32_t sceneId) noexcept {
    if (sceneId == 14 || sceneId == 15) {
        if (!Memory::Contains(0x806F5B08u, 4u)) {
            return -1;
        }
        const uint32_t mgr = Memory::Read32(0x806F5B08u);
        if (mgr == 0u || !Memory::Contains(mgr, 1648u)) {
            return -1;
        }
        const uint32_t cur = Memory::Read32(mgr + 1636u);
        const uint32_t cnt = Memory::Read32(mgr + 1644u);
        if (cnt >= 2u && cur < cnt) {
            return static_cast<int32_t>(cur);
        }
        return -1;
    }
    if (sceneId == 6) {
        if (!Memory::Contains(0x806F6210u, 4u)) {
            return -1;
        }
        const uint32_t mgr = Memory::Read32(0x806F6210u);
        if (mgr == 0u || !Memory::Contains(mgr, 0x58u)) {
            return -1;
        }
        const uint32_t avatar = Memory::Read32(mgr + 0x54u);
        if (avatar == 0u) {
            return -1;
        }
        auto& seen = g_policy.arc_turn_avatars;
        for (uint32_t i = 0; i < seen.size(); ++i) {
            if (seen[i] == avatar) {
                return static_cast<int32_t>(i);
            }
        }
        for (uint32_t i = 0; i < seen.size(); ++i) {
            if (seen[i] == 0u) {
                seen[i] = avatar;
                return static_cast<int32_t>(i);
            }
        }
        return -1;
    }
    return -1;
}

}  // namespace

FirstPersonAnchor MkwVRFirstPersonGetAnchor() noexcept {
    std::lock_guard<std::mutex> lock(g_policy_mutex);
    if (SelectPresentation(g_policy) != VRPresentationMode::ImmersiveRace ||
        g_policy.camera_mode != CameraMode::FirstPerson) {
        return {};
    }

    const int32_t sceneId = g_wsrSceneId.load(std::memory_order_acquire);
    float unitsPerMeter = g_policy.config.world_units_per_meter;

    // Turn-based 2P sports (Phase 3): while it is the other player's turn, return an
    // invalid anchor so this player cleanly spectates on the VirtualScreen.
    if (mkw::netplay::IsNetplayEnabled() && mkw::netplay::PlayerCount() >= 2) {
        const int32_t active = ActiveTurnPlayerIndexLocked(sceneId);
        if (active >= 0 && active != static_cast<int32_t>(mkw::netplay::LocalPlayerIndex())) {
            FirstPersonAnchor anchor{};
            anchor.valid = false;
            return anchor;
        }
    }

    // Mii-anchored Swordplay VR rig: places headset eyes directly at Player 1 Mii's head,
    // cancels random game camera orbit/sway, hides P1's body, and applies Left/Right Stick smooth locomotion.
    if (sceneId == 4 && g_policy.last_scene_view_valid) {
        const Mtx34& vGame = g_policy.last_scene_view;
        // vGame is the view the draws used (the headset-aligned override while it is active), so
        // the anchor below composes with it. Game-camera position/direction for rig decisions come
        // from the game's own camera as it set it.
        const bool origFresh = g_policy.orig_main_view_valid &&
                               g_policy.guest_frame_counter - g_policy.orig_main_view_frame <= 2u;
        const Mtx34& vCam = origFresh ? g_policy.orig_main_view : vGame;
        const Mtx34 vCamInv = InvertRigidMtx34(vCam);
        const detail::Vec3 camPos{vCamInv[3], vCamInv[7], vCamInv[11]};
        detail::Vec3 fwd{-vCam[8], 0.0f, -vCam[10]};
        if (!detail::Normalize(fwd)) {
            fwd = {0.0f, 0.0f, -1.0f};
        }

        const auto now = std::chrono::steady_clock::now();
        auto& rig = g_policy.swordplay_rig;
        const float rawDt = rig.hasLastGameCam
                                ? std::chrono::duration<float>(now - rig.lastStepTime).count()
                                : (1.0f / 60.0f);
        const float dt = std::clamp(rawDt, 0.0f, 0.05f);
        rig.lastStepTime = now;
        rig.hasLastGameCam = true;

        float rigUnitsPerMeter = 1.0f;
        detail::Vec3 eyePos{};
        float yaw = 0.0f;
        // P1's own facing: FighterMove +0x18 is a column-major 3x3, its Z axis (+0x30..+0x38) the way P1 faces.
        const auto p1Facing = [&rig](float& out) {
            const uint32_t mv = rig.p1MoveAddr;
            if (mv == 0u || !Memory::Contains(mv + 0x30u, 12u)) {
                return false;
            }
            const float fx = Memory::ReadFloat32(mv + 0x30u), fz = Memory::ReadFloat32(mv + 0x38u);
            if (!detail::IsFiniteFloat(&fx) || !detail::IsFiniteFloat(&fz) || fx * fx + fz * fz < 0.25f) {
                return false;
            }
            out = std::atan2(-fx, -fz);
            return true;
        };
        const bool duelStage = g_swfDuelStageSeen.load(std::memory_order_relaxed);
        g_swfViewReady.store(rig.hasP1Mii || duelStage, std::memory_order_relaxed);

        if (rig.hasP1Mii) {
            rigUnitsPerMeter = 10.0f * std::clamp(rig.p1ScaleY, 0.5f, 5.0f);
            if (!rig.hasP1Origin) {
                // Same rule as WsrVRObserveSwfStagePos: re-anchor to P1's recorded start mark.
                // Showdown: re-anchor where P1 is now (the start mark is far behind on the path).
                rig.p1Origin = rig.showdown ? rig.p1Pos
                             : (rig.p1StagePosAddr != 0u && g_policy.sp_start_stagepos == rig.p1StagePosAddr)
                                   ? g_policy.sp_start_origin
                                   : rig.p1Pos;
                rig.hasP1Origin = true;
            }
            if (!rig.hasBaseYaw) {
                float initialYaw = std::atan2(-fwd.x, -fwd.z);
                bool usedOpp = false;
                rig.sideBySide = false;
                rig.showdown = std::fabs(rig.p1Origin.x) > 200.0f || std::fabs(rig.p1Origin.z) > 200.0f ||
                               std::fabs(rig.p1Origin.y) > 50.0f;
                if (rig.showdown) {
                    // Face the way the stage sets P1 down (user 2026-12-23: "read the built in direction for the
                    // stage"); the game camera only when that can't be read.
                    float facing = 0.0f;
                    const bool read = p1Facing(facing);
                    std::fprintf(stderr, "[wsr-vr] showdown start facing: P1 yaw=%.2f (read=%d) game camera yaw=%.2f\n",
                                 facing, read ? 1 : 0, initialYaw);
                    if (read) {
                        initialYaw = facing;
                    }
                    usedOpp = true;
                } else if (rig.hasOppMii) {
                    const float dx = rig.oppPos.x - rig.p1Origin.x;
                    const float dz = rig.oppPos.z - rig.p1Origin.z;
                    if (std::fabs(dz) < 4.0f && std::fabs(dx) > 8.0f) {
                        // Side by side: face the ring's centre line (z = 0), 90 degrees left of the
                        // other fighter for P1 on the -x side (user report: table 90 deg CCW).
                        rig.sideBySide = true;
                        rig.ssOppOrigin = rig.oppPos;
                        initialYaw = (rig.p1Origin.z > 0.0f) ? 0.0f : 3.14159265f;
                        rig.ssTableYaw = initialYaw;
                        usedOpp = true;
                    } else if (dx * dx + dz * dz > 16.0f) {
                        initialYaw = std::atan2(-dx, -dz);
                        usedOpp = true;
                    }
                }
                if (!usedOpp && (rig.p1Origin.x * rig.p1Origin.x + rig.p1Origin.z * rig.p1Origin.z) > 1.0f) {
                    // Fallback: face from Player 1's position toward the center of the ring (0, 0).
                    initialYaw = std::atan2(rig.p1Origin.x, rig.p1Origin.z);
                }
                rig.baseYaw = initialYaw;
                rig.hasBaseYaw = true;
                std::fprintf(stderr, "[wsr-vr] swordplay baseYaw=%.2f (oppValid=%d sideBySide=%d showdown=%d)\n",
                             rig.baseYaw, usedOpp ? 1 : 0, rig.sideBySide ? 1 : 0, rig.showdown ? 1 : 0);
            }

            if (rig.showdown && !rig.thumbstickUnlocked && rig.yawOffset == 0.0f && rig.sdAimFrames < 300u) {
                // The game may still turn P1 onto the course after setting it down: follow once it has settled.
                ++rig.sdAimFrames;
                float facing = 0.0f;
                if (p1Facing(facing) && std::fabs(std::remainder(facing - rig.baseYaw, 6.2831853f)) > 0.1745f) {
                    if (++rig.sdAimSteady >= 10u) {
                        std::fprintf(stderr, "[wsr-vr] showdown start facing %.2f -> %.2f\n", rig.baseYaw, facing);
                        rig.baseYaw = facing;
                        rig.sdAimSteady = 0;
                    }
                } else {
                    rig.sdAimSteady = 0;
                }
            }

            OpenXRWiiRemoteSample xr{};
            if (OpenXRReadWiiRemote(xr)) {
                // Tap the empty hand's grip (under 0.25 s, no swing in it): that hand takes the sword. The sword hand's
                // own grip does nothing: squeezing it in a fight threw the sword across (run base_1798018192).
                const bool grip = g_swfSwordHand.load(std::memory_order_relaxed) == 0 ? xr.right_grip : xr.left_grip;
                if (grip && !rig.gripWasHeld) {
                    rig.gripDownAt = now;
                    rig.gripSwung = false;
                }
                rig.gripSwung = rig.gripSwung || rig.vrSwingPower >= 12.0f;
                if (!grip && rig.gripWasHeld && !rig.gripSwung &&
                    now - rig.gripDownAt < std::chrono::milliseconds(250)) {
                    const int hand = g_swfSwordHand.load(std::memory_order_relaxed) == 0 ? 1 : 0;
                    g_swfSwordHand.store(hand, std::memory_order_relaxed);
                    rig.hasPrevVrSwordTip = false;
                    rig.vrSwingPower = 0.0f;
                    std::fprintf(stderr, "[wsr-vr] swordplay sword -> %s hand\n", hand == 0 ? "left" : "right");
                    // The other grip is watched from now on; one already held must be let go first.
                    rig.gripWasHeld = hand == 0 ? xr.right_grip : xr.left_grip;
                    rig.gripSwung = true;
                } else {
                    rig.gripWasHeld = grip;
                }
                // ~0.5 s of settled first-person play before a fresh A press counts (Speed Slice).
                constexpr uint32_t kUnlockArmFrames = 30u;
                if (!rig.isKnockedOff && rig.unlockArmFrames < kUnlockArmFrames) {
                    ++rig.unlockArmFrames;
                }
                const bool aHeld = (xr.hold & wii_remote::kButtonA) != 0u;
                // Walking opens with the game's "Fight" message (user, 2026-12-26) and stays open for as long as the
                // fight runs, so a recentre or a new rig in the middle of a round does not lock it again.
                if (!rig.sideBySide && !rig.thumbstickUnlocked && !rig.isKnockedOff && SwordplayFightRunning()) {
                    rig.thumbstickUnlocked = true;
                    std::fprintf(stderr, "[wsr-vr] swordplay fight on -> thumbstick unlocked\n");
                }
                // Speed Slice has no walking; there the A press only marks the round as under way.
                if (rig.sideBySide && aHeld && !rig.prevAHeld && !rig.thumbstickUnlocked && !rig.isKnockedOff &&
                    rig.unlockArmFrames >= kUnlockArmFrames) {
                    rig.thumbstickUnlocked = true;
                    std::fprintf(stderr, "[wsr-vr] swordplay A pressed -> round under way\n");
                }
                rig.prevAHeld = aHeld;
                constexpr float kSnapRad = 0.78539816f;
                constexpr float kTwoPi = 6.2831853f;
                if (!rig.snapTurnHeld && !rig.sideBySide) { // no snap-turn in Speed Slice
                    if (xr.right_stick[0] > 0.65f) {
                        rig.yawOffset = std::remainder(rig.yawOffset - kSnapRad, kTwoPi);
                        rig.snapTurnHeld = true;
                    } else if (xr.right_stick[0] < -0.65f) {
                        rig.yawOffset = std::remainder(rig.yawOffset + kSnapRad, kTwoPi);
                        rig.snapTurnHeld = true;
                    }
                } else if (std::fabs(xr.right_stick[0]) < 0.30f) {
                    rig.snapTurnHeld = false;
                }

                const float curYaw = rig.baseYaw + rig.yawOffset;
                const float cy = std::cos(curYaw);
                const float syYaw = std::sin(curYaw);
                detail::Vec3 forward{-syYaw, 0.0f, -cy};
                const DrivingSnapshot driving = OpenXRReadDriving();
                if (driving.cockpit_active && driving.head_tracked) {
                    const float hfx = -driving.seat_from_head[2];
                    const float hfz = -driving.seat_from_head[10];
                    detail::Vec3 headFwd{cy * hfx + syYaw * hfz, 0.0f, -syYaw * hfx + cy * hfz};
                    if (detail::Normalize(headFwd)) {
                        forward = headFwd;
                    }
                }
                const detail::Vec3 right{-forward.z, 0.0f, forward.x};

                // Speed Slice (side-by-side fighters): no thumbstick walking at all; room-scale only.
                // Showdown: the game walks P1 along the course itself.
                if (rig.thumbstickUnlocked && !rig.isKnockedOff && !rig.sideBySide) {
                    const float sx = std::fabs(xr.stick[0]) > 0.12f ? xr.stick[0] : 0.0f;
                    const float sy = std::fabs(xr.stick[1]) > 0.12f ? xr.stick[1] : 0.0f;
                    if (sx != 0.0f || sy != 0.0f) {
                        const detail::Vec3 moveVec{right.x * sx + forward.x * sy, 0.0f,
                                                   right.z * sx + forward.z * sy};
                        detail::Vec3 moveDir = moveVec;
                        detail::Vec3 toOpp = forward;
                        if (rig.sideBySide) {
                            // Speed Slice: the cone faces the table, the start facing.
                            toOpp = {-std::sin(rig.baseYaw), 0.0f, -std::cos(rig.baseYaw)};
                        } else if (rig.hasOppMii) {
                            const float dx = rig.oppPos.x - rig.p1Pos.x;
                            const float dz = rig.oppPos.z - rig.p1Pos.z;
                            const float oppLen = std::hypot(dx, dz);
                            if (oppLen > 1.0f) {
                                toOpp = {dx / oppLen, 0.0f, dz / oppLen};
                            }
                        }
                        // Restrict thumbstick movement to a 90-degree cone aimed at the opponent.
                        // Showdown: any direction.
                        if (detail::Normalize(moveDir) &&
                            (rig.showdown || (moveDir.x * toOpp.x + moveDir.z * toOpp.z) >= 0.70710678f)) {
                            const float moveScale = 3.5f * rigUnitsPerMeter * dt;
                            const float stepX = moveVec.x * moveScale;
                            const float stepZ = moveVec.z * moveScale;
                            const float oldX = rig.p1Origin.x + rig.walkOffset.x;
                            const float oldZ = rig.p1Origin.z + rig.walkOffset.z;
                            const float oldDist = std::hypot(oldX, oldZ);
                            float newWalkX = rig.walkOffset.x + stepX;
                            float newWalkZ = rig.walkOffset.z + stepZ;
                            const float newX = rig.p1Origin.x + newWalkX;
                            const float newZ = rig.p1Origin.z + newWalkZ;
                            const float newDist = std::hypot(newX, newZ);
                            const float maxR = rig.ringRadius - 1.0f;
                            if (!rig.showdown && rig.ringRadius > 20.0f && newDist > maxR && newDist > oldDist) {
                                if (oldDist <= maxR && newDist > 1.0e-4f) {
                                    const float s = maxR / newDist;
                                    newWalkX = newX * s - rig.p1Origin.x;
                                    newWalkZ = newZ * s - rig.p1Origin.z;
                                } else {
                                    newWalkX = rig.walkOffset.x;
                                    newWalkZ = rig.walkOffset.z;
                                }
                            }
                            rig.walkOffset.x = newWalkX;
                            rig.walkOffset.z = newWalkZ;
                        }
                    }
                }
            }

            if (rig.sideBySide && !rig.hasSsObject &&
                SpeedSliceInitialSpot(rig.p1Origin, rig.ssOppOrigin, rig.ssObjectPos)) {
                // From the round's first frame, so P1 never starts at the start mark and then moves.
                rig.hasSsObject = true;
                rig.ssAnchorDirty = true;
            }
            if (rig.sideBySide && rig.hasSsObject) {
                // Speed Slice: stand a comfortable sword reach (1.2 m) from the object, on the side of
                // P1's own start mark, facing it. Room-scale head motion still applies on top.
                // Recomputed every frame (a round reset re-derives baseYaw); logged when it changes.
                const bool logAnchor = rig.ssAnchorDirty;
                rig.ssAnchorDirty = false;
                // Straight back from the spot along the table facing (user: standing back toward the start
                // mark put P1 too far to the right).
                float dx = std::sin(rig.ssTableYaw);
                float dz = std::cos(rig.ssTableYaw);
                float len = std::hypot(dx, dz);
                if (len < 1.0e-3f) {
                    dx = std::sin(rig.baseYaw);
                    dz = std::cos(rig.baseYaw);
                    len = 1.0f;
                }
                dx /= len;
                dz /= len;
                const float reach = 1.2f * rigUnitsPerMeter;
                rig.ssEyeXZ = {rig.ssObjectPos.x + dx * reach, 0.0f, rig.ssObjectPos.z + dz * reach};
                rig.hasSsEye = true;
                // Facing -(dx,dz): yaw convention forward = (-sin, -cos).
                rig.baseYaw = std::atan2(dx, dz);
                rig.yawOffset = 0.0f;
                if (logAnchor) std::fprintf(stderr,
                             "[wsr-vr] speedslice anchor object=(%.2f,%.2f,%.2f) eye=(%.2f,%.2f) baseYaw=%.2f "
                             "p1Origin=(%.2f,%.2f) reach=%.2f\n",
                             rig.ssObjectPos.x, rig.ssObjectPos.y, rig.ssObjectPos.z, rig.ssEyeXZ.x, rig.ssEyeXZ.z,
                             rig.baseYaw, rig.p1Origin.x, rig.p1Origin.z, reach);
            }
            if (rig.showdown) {
                eyePos = {rig.p1Origin.x + rig.walkOffset.x, rig.p1Origin.y + 12.0f, rig.p1Origin.z + rig.walkOffset.z};
                // TEMP diagnostic (Showdown "in the sky" with P1 on the ground): the captured game
                // camera against the eye and P1.
                static uint32_t s_sdCamLogs = 0;
                if ((g_policy.guest_frame_counter % 120u) == 0u && s_sdCamLogs < 120u) {
                    ++s_sdCamLogs;
                    std::fprintf(stderr,
                                 "[wsr-vr] showdown eye=(%.2f,%.2f,%.2f) gameCam=(%.2f,%.2f,%.2f) camFwd=(%.2f,%.2f) "
                                 "p1=(%.2f,%.2f,%.2f) yaw=%.2f\n",
                                 eyePos.x, eyePos.y, eyePos.z, camPos.x, camPos.y, camPos.z, fwd.x, fwd.z, rig.p1Pos.x,
                                 rig.p1Pos.y, rig.p1Pos.z, rig.baseYaw + rig.yawOffset);
                }
            } else if (rig.isKnockedOff && rig.hasP1FallPos) {
                eyePos = {rig.p1FallPos.x, rig.p1FallPos.y + 4.0f, rig.p1FallPos.z};
            } else if (rig.sideBySide && rig.hasSsEye) {
                const float eyeHeight = (rig.p1StagePosAddr != 0u) ? 12.0f : 1.5f;
                eyePos = {rig.ssEyeXZ.x, rig.p1Origin.y + eyeHeight, rig.ssEyeXZ.z};
            } else {
                const float eyeHeight = (rig.p1StagePosAddr != 0u) ? 12.0f : 1.5f;
                eyePos = {rig.p1Origin.x + rig.walkOffset.x,
                          rig.p1Origin.y + eyeHeight,
                          rig.p1Origin.z + rig.walkOffset.z};
            }
            yaw = rig.baseYaw + rig.yawOffset;
            // This frame's sword (and headset camera) were placed with the previous stand point, so the frame is shown
            // from it too; the new one counts from the next frame. Otherwise the sword slides out of the hand by one
            // step whenever the player walks, turns or is moved (user 2026-12-23, Showdown).
            const bool hadPose = rig.hasRigPose;
            const detail::Vec3 shownEye = hadPose ? rig.lastEyePos : eyePos;
            const float shownYaw = hadPose ? rig.lastYaw : yaw;
            rig.lastEyePos = eyePos;
            rig.lastYaw = yaw;
            rig.lastUnitsPerMeter = rigUnitsPerMeter;
            rig.hasRigPose = true;
            eyePos = shownEye;
            yaw = shownYaw;
        } else if (duelStage) {
            // Duel intro, before the fighters are placed (about 2 s, run base_1798014575): already at P1's start mark
            // (0,0,-43), facing the ring, instead of the game's aerial camera (user 2026-12-23).
            rigUnitsPerMeter = 10.0f;
            eyePos = {0.0f, 12.0f, -43.0f};
            yaw = 3.14159265f;
        } else {
            // Fallback before first P1 Mii posture sample arrives (behind the scene-change blink).
            eyePos = {camPos.x + fwd.x * 1.60f, camPos.y + 0.10f, camPos.z + fwd.z * 1.60f};
            yaw = std::atan2(-fwd.x, -fwd.z);
        }

        const detail::Vec3 right{std::cos(yaw), 0.0f, -std::sin(yaw)};
        const detail::Vec3 back{std::sin(yaw), 0.0f, std::cos(yaw)};
        const Mtx34 vVr{
            right.x, 0.0f, right.z, -(right.x * eyePos.x + right.z * eyePos.z),
            0.0f,    1.0f, 0.0f,    -eyePos.y,
            back.x,  0.0f, back.z,  -(back.x * eyePos.x + back.z * eyePos.z),
        };

        FirstPersonAnchor anchor{};
        anchor.valid = true;
        anchor.cockpit = true;
        anchor.guest_frame_index = g_policy.guest_frame_counter;
        anchor.units_per_meter = rigUnitsPerMeter;
        // Exact inverse in double, as Golf (run base_1797656253): the Wii view matrix is not quite orthonormal, and at
        // Showdown's coordinates (thousands of units) the transposed inverse shifted the whole world every frame.
        anchor.anchor_from_scene = ComposeAnchorMtx34(vVr, vGame);
        return anchor;
    }

    // Golf (scene 14) first-person tee stance: the eye stands on the golfer avatar (feet = ScnMdl
    // WORLD translation, eye 12 u = 1.2 m above, 10 u/m from the club/ball measurements in NOTES.md)
    // and faces the ball at address. The stance is locked and ignores the game's moving camera; it
    // re-locks only when the golfer is moved to a new lie.
    if (sceneId == 14 && g_policy.last_scene_view_valid && g_golf.hasAvatar) {
        auto& gr = g_golf;
        const Mtx34 vGameInv = InvertAffineMtx34(g_policy.last_scene_view);
        // Re-lock when the golfer has moved > 0.3 u and has stood still (< 0.1 u) for 0.4 s. Run
        // base_1797371214: a fixed 0.5 u threshold re-locked 9 times while the golfer walked to the ball
        // (0.5 u steps back and forth), snapping the view each time.
        constexpr float kRelockDist = 0.3f;
        constexpr float kSettleDist = 0.1f;
        constexpr auto kSettleTime = std::chrono::milliseconds(400);
        constexpr float kAddressBallMaxDist = 25.0f;
        constexpr float kEyeHeight = 12.0f;
        const auto nowStance = std::chrono::steady_clock::now();
        {
            const float sx = gr.avatarPos.x - gr.stableRef.x, sy = gr.avatarPos.y - gr.stableRef.y,
                        sz = gr.avatarPos.z - gr.stableRef.z;
            if (sx * sx + sy * sy + sz * sz > kSettleDist * kSettleDist) {
                gr.stableRef = gr.avatarPos;
                gr.stableSince = nowStance;
            }
        }
        const bool settled = nowStance - gr.stableSince >= kSettleTime;
        const float mdx = gr.avatarPos.x - gr.stancePos.x;
        const float mdz = gr.avatarPos.z - gr.stancePos.z;
        const auto horizDist = [](const detail::Vec3& a, const detail::Vec3& b) {
            return std::sqrt((a.x - b.x) * (a.x - b.x) + (a.z - b.z) * (a.z - b.z));
        };
        // An aim turn (left stick = D-pad left/right) swings the golfer about a ball that stays put, at
        // the same address distance. The view then stays where it is and the aim line turns, so the
        // player turns their own body to it (user, 2026-12-15). A new lie moves the ball; a walk to the
        // ball or a step changes the distance.
        const bool ballMoved = gr.hasBall && gr.lockBallDist >= 0.0f && horizDist(gr.ballPos, gr.lockBall) > 1.0f;
        const bool distChanged = gr.hasBall && gr.lockBallDist >= 0.0f &&
                                 std::fabs(horizDist(gr.avatarPos, gr.ballPos) - gr.lockBallDist) > kRelockDist;
        const bool aimTurnOnly = gr.lockBallDist >= 0.0f && !ballMoved && !distChanged;
        // No re-lock while the current ball moves (flight byte +96 set and |v| > 0; ballMgr *(0x806F5B80), ball
        // *(ballMgr+4804), see NOTES). Run base_1797451898: after each shot the game steps the golfer ~3 u
        // and back (follow-through), and the stance re-locked 2-3 times while the ball flew or rolled, so
        // the view jumped as the player watched the shot. The next lie re-locks once the ball is at rest.
        bool ballInMotion = false;
        {
            const uint32_t mgr = Memory::Read32(0x806F5B80u);
            const uint32_t b = Memory::Contains(mgr + 4804u, 4u) ? Memory::Read32(mgr + 4804u) : 0u;
            // ... and still moving (|v| at +0x94 > 0), so a ball parked with the byte set (if OB or water
            // ever leave it so) never blocks A or the next lie.
            ballInMotion = b != 0u && Memory::Contains(b, 0x1C0u) && Memory::Read8(b + 96u) != 0u &&
                           Memory::ReadFloat32(b + 0x94u) > 1e-4f;
        }
        // Aim re-line-up (user, 2026-12-18: "lock non physical movement positioning while holding left stick,
        // then after a 500ms wait (in case you need to switch directions or stop for a brief time), then it
        // lines you up with the new direction"). While the stick swings the golfer about the ball the view
        // stays put; once the golfer has stood still (< 0.1 u) for 500 ms, having orbited more than
        // kAimRelockDeg about the ball from the locked spot, the stance re-locks there, facing the ball.
        // User, 2026-12-18: "increase the angle range that you can move without teleporting" (was ~0.5 deg); then "Change to be 10deg".
        constexpr auto kAimRelockSettle = std::chrono::milliseconds(500);
        constexpr float kAimRelockDeg = 10.0f;
        float aimOrbitDeg = 0.0f;
        if (aimTurnOnly && gr.hasBall) {
            const float ax = gr.stancePos.x - gr.ballPos.x, az = gr.stancePos.z - gr.ballPos.z;
            const float bx = gr.avatarPos.x - gr.ballPos.x, bz = gr.avatarPos.z - gr.ballPos.z;
            aimOrbitDeg = std::fabs(std::atan2(ax * bz - az * bx, ax * bx + az * bz)) * 57.29578f;
        }
        const bool aimRelock = aimTurnOnly && !ballInMotion && nowStance - gr.stableSince >= kAimRelockSettle &&
                               aimOrbitDeg > kAimRelockDeg;
        if (aimRelock) {
            std::fprintf(stderr, "[wsr-vr] golf aim re-line-up: golfer orbited %.1f deg about the ball\n", aimOrbitDeg);
        }
        if (!gr.hasStance || aimRelock ||
            (settled && !aimTurnOnly && !ballInMotion &&
             (mdx * mdx + mdz * mdz > kRelockDist * kRelockDist ||
              std::fabs(gr.avatarPos.y - gr.stancePos.y) > kRelockDist))) {
            gr.stancePos = gr.avatarPos;
            gr.stanceYaw = std::atan2(-gr.avatarFwd.x, -gr.avatarFwd.z);
            gr.yawFromBall = false;
            gr.hasStance = true;
            g_blinkStanceSerial.fetch_add(1u, std::memory_order_acq_rel);
            gr.lockBallDist = -1.0f;
            gr.stepUpActive = false;  // a new lie: the step-up offset was for the old one
            gr.stepGuard = false;
            gr.stepUpShotTaken = false;
            gr.addressFaceValid = false;
            gr.stepUpOffset = {};
            gr.hasPrevHead = false;
            gr.meterHitAt = {};  // the ground meter holds the last shot until this next lie
            if (gr.hasBall && horizDist(gr.ballPos, gr.avatarPos) < kAddressBallMaxDist) {
                gr.lockBall = gr.ballPos;
                gr.lockBallDist = horizDist(gr.ballPos, gr.avatarPos);
            }
            std::fprintf(stderr, "[wsr-vr] golf stance lock pos=(%.2f,%.2f,%.2f) yaw=%.2f (avatar facing) ball dist=%.2f\n",
                         gr.stancePos.x, gr.stancePos.y, gr.stancePos.z, gr.stanceYaw, gr.lockBallDist);
        } else if (gr.lockBallDist < 0.0f && gr.hasBall && horizDist(gr.ballPos, gr.stancePos) < kAddressBallMaxDist) {
            // The ball appeared after the lock (hole start): remember it now.
            gr.lockBall = gr.ballPos;
            gr.lockBallDist = horizDist(gr.ballPos, gr.stancePos);
        }
        if (!gr.yawFromBall && gr.hasBall) {
            const float bx = gr.ballPos.x - gr.stancePos.x;
            const float bz = gr.ballPos.z - gr.stancePos.z;
            const float bd2 = bx * bx + bz * bz;
            if (bd2 > 1.0f && bd2 < kAddressBallMaxDist * kAddressBallMaxDist &&
                std::fabs(gr.ballPos.y - gr.stancePos.y) < 8.0f) {
                gr.stanceYaw = std::atan2(-bx, -bz);
                gr.yawFromBall = true;
                std::fprintf(stderr, "[wsr-vr] golf stance faces ball=(%.2f,%.2f,%.2f) dist=%.2f yaw=%.2f\n",
                             gr.ballPos.x, gr.ballPos.y, gr.ballPos.z, std::sqrt(bd2), gr.stanceYaw);
            }
        }
        const float scale = std::clamp(gr.avatarScale, 0.5f, 5.0f);
        // Real player height (user, 2026-12-14: "the Mii is the real height of the player"): the
        // tracking origin's height above the floor = headset height in STAGE minus headset height
        // in the seat frame. The Mii eye (12 u x scale above the feet) is mapped onto it, so the
        // feet sit on the real floor and the world is scaled to the player.
        // Run base_1797371942: this STAGE floor read 2.28-2.30 m below the head (1.64 m in earlier runs),
        // and the old code took it after a pause and kept smoothing toward each new reading, so the world
        // shrank mid-hole (ball out of reach, ground far below). Now:
        //  - scale: the first reading inside 1.20-2.05 m (a standing adult's eye height), else 1.65 m;
        //    frozen after that.
        //  - height: the immersive base re-latches at the head on every return from the pause screen
        //    or recenter, so the seat origin's height above the floor (origin) changes by how much
        //    lower or higher the head was at that moment. The eye moves by that change (eyeDropM), so
        //    a resume while bent over the ball no longer lifts the world. A STAGE error cancels out (only
        //    differences are used); a jump > 0.8 m is taken as a new floor and resets the reference.
        {
            const DrivingSnapshot hs = OpenXRReadDriving();
            if (hs.head_tracked && hs.head_floor_valid) {
                const float originM = hs.head_floor_height - hs.seat_from_head[7];
                if (std::isfinite(originM) && originM > 0.3f && originM < 3.5f) {
                    if (!gr.hasPlayerEye) {
                        gr.hasPlayerEye = true;
                        const bool plausible = originM >= 1.20f && originM <= 2.05f;
                        if (plausible) {
                            gr.playerEyeM = originM;
                        }
                        std::fprintf(stderr, "[wsr-vr] golf player eye height %.3f m (stage head %.3f, seat head %.3f)%s\n",
                                     gr.playerEyeM, hs.head_floor_height, hs.seat_from_head[7],
                                     plausible ? "" : " -- STAGE reading implausible, default 1.65 m kept");
                    }
                    if (!gr.hasOriginRef || std::fabs(originM - gr.originRefM) > 0.8f) {
                        if (gr.hasOriginRef) {
                            std::fprintf(stderr, "[wsr-vr] golf floor reference reset %.3f -> %.3f m\n", gr.originRefM,
                                         originM);
                        }
                        gr.originRefM = originM;
                        gr.hasOriginRef = true;
                        gr.eyeDropM = 0.0f;
                    }
                    const float drop = originM - gr.originRefM;
                    // TEMP glf-eye: each change of the seat origin's height (cap 40 lines).
                    static uint32_t s_eyeLogs = 0u;
                    if (std::fabs(drop - gr.eyeDropM) > 0.05f && s_eyeLogs < 40u) {
                        ++s_eyeLogs;
                        std::fprintf(stderr, "[wsr-vr] glf-eye origin=%.3f m ref=%.3f m -> eye offset %.3f m (stage head %.3f)\n",
                                     originM, gr.originRefM, drop, hs.head_floor_height);
                    }
                    // The re-latch is one step; filtering only hides single-frame STAGE noise.
                    gr.eyeDropM = std::fabs(drop - gr.eyeDropM) > 0.05f ? drop : gr.eyeDropM + (drop - gr.eyeDropM) * 0.1f;
                }
            }
        }
        const float upm = kEyeHeight * scale / gr.playerEyeM;
        gr.upm = upm;
        detail::Vec3 eyePos{gr.stancePos.x, gr.stancePos.y + kEyeHeight * scale + gr.eyeDropM * upm,
                            gr.stancePos.z};
        // Hold-A step-up (user, 2026-12-15; revamped 2026-12-18): on the A press at address with the ball at rest,
        // rotate and shift the view so the player's current head facing is squared to the target line and positioned
        // at a club-matched distance behind and laterally aligned with the ball without needing to step or turn.
        // ball to make it easier to hit like in the original game"). The Mii addresses the ball from
        // ~12 u (~1.65 m at this scale), out of a real player's reach. On the A press, at address with
        // the ball at rest, the view is shifted horizontally so the player's own head (seat_from_head) is
        // kStepUpHeadM behind the ball, square to the target line (the golfer's side). The shift is
        // latched for the whole hold (the swing moves the head; the world must not follow it) and
        // dropped when A is released or the stance re-locks. A still reaches the game as before.
        {
            OpenXRWiiRemoteSample rs{};
            const bool aHeld = OpenXRReadWiiRemote(rs) && (rs.hold & wii_remote::kButtonA) != 0u;
            const uint32_t ballMgr = Memory::Read32(0x806F5B80u);
            const uint32_t ball = Memory::Contains(ballMgr + 4804u, 4u) ? Memory::Read32(ballMgr + 4804u) : 0u;
            const bool atRest = ball != 0u && Memory::Contains(ball, 0x1C0u) && Memory::Read8(ball + 96u) == 0u;
            // Run base_1797375710: the stance locks during the hole start, before the game hands over
            // control (it waits for A; the address calc 0x803F8558 never ran). Taking A there blocked
            // the hole start, so A is ours only while the address state is running.
            const bool inAddressState =
                std::chrono::steady_clock::now() - gr.addressCalcAt < std::chrono::milliseconds(150);
            const bool atAddress = inAddressState && gr.hasBall && gr.lockBallDist >= 0.0f &&
                                   horizDist(gr.ballPos, gr.stancePos) < kAddressBallMaxDist;
            if (aHeld && !gr.prevAHeld && atRest && atAddress) {
                const DrivingSnapshot hd = OpenXRReadDriving();
                if (hd.head_tracked) {
                    // Head-to-ball distance back from ball (-f) and forward-in-stance lateral offset (-t),
                    // scaled by player height (1.65 m baseline): WD1, WD3, IR3, IR5, IR7, IR9, SW, PT.
                    constexpr float kStepUpHeadM[] = {0.65f, 0.60f, 0.56f, 0.54f, 0.52f, 0.50f, 0.48f, 0.25f};
                    constexpr float kStepUpBallFwdM[] = {0.10f, 0.08f, 0.06f, 0.04f, 0.02f, 0.00f, 0.00f, 0.02f};
                    const float heightScale = gr.playerEyeM / 1.65f;
                    const float headM = (gr.clubLenIndex >= 0 ? kStepUpHeadM[gr.clubLenIndex] : 0.52f) * heightScale;
                    const float ballFwdM = (gr.clubLenIndex >= 0 ? kStepUpBallFwdM[gr.clubLenIndex] : 0.02f) * heightScale;
                    const detail::Vec3 t = GolfTargetLine(gr);
                    // Golfer -> ball direction: t = (fz, -fx) right-handed, (-fz, fx) left-handed.
                    const detail::Vec3 f = gr.clubIsRight ? detail::Vec3{-t.z, 0.0f, t.x} : detail::Vec3{t.z, 0.0f, -t.x};
                    // Align current horizontal head facing (+X_head in seat_from_head avoids gimbal lock when looking down)
                    // with f (square to GolfTargetLine).
                    const float targetFaceYaw = std::atan2(-f.x, -f.z);
                    const float rx = hd.seat_from_head[0], rz = hd.seat_from_head[8];
                    const float headYawSeat = (rx * rx + rz * rz > 1e-4f) ? std::atan2(-rz, rx) : 0.0f;
                    const float stepYaw = targetFaceYaw - headYawSeat;
                    const float c = std::cos(stepYaw), s = std::sin(stepYaw);
                    const float hx = hd.seat_from_head[3], hz = hd.seat_from_head[11];
                    // Seat -> world (inverse of GolfPublishAimLineLocked's toSeat): dx = c sx + s sz,
                    // dz = -s sx + c sz.
                    const float headX = eyePos.x + (c * hx + s * hz) * upm;
                    const float headZ = eyePos.z + (-s * hx + c * hz) * upm;
                    const float wantX = gr.ballPos.x - (f.x * headM + t.x * ballFwdM) * upm;
                    const float wantZ = gr.ballPos.z - (f.z * headM + t.z * ballFwdM) * upm;
                    // Height (user, 2026-12-18: "also move to it in height in case of a large bank"): the
                    // view drops or rises by how far the ball sits off the golfer's feet level. Ball
                    // centres -0.5..+1.0 u above the feet read as level (logged stance locks: fairway
                    // -0.30..+0.51, tee +0.95), so only the excess beyond that band moves the eye.
                    const float ballAboveFeet = gr.ballPos.y - gr.stancePos.y;
                    const float dy = ballAboveFeet > kStepUpLevelHiU   ? ballAboveFeet - kStepUpLevelHiU
                                     : ballAboveFeet < kStepUpLevelLoU ? ballAboveFeet - kStepUpLevelLoU
                                                                       : 0.0f;
                    gr.stepUpYaw = stepYaw;
                    gr.stepUpOffset = {wantX - headX, dy, wantZ - headZ};
                    gr.stepUpActive = true;
                    gr.stepUpShotTaken = false;
                    gr.addressFaceValid = false;  // a fresh address face for this hold
                    gr.hasPrevHead = false;  // the club jumps with the view: no contact across the jump
                    gr.stepGuard = true;     // and no stroke until the club rests at the ball or is drawn back
                    gr.stepGuardAt = std::chrono::steady_clock::now();
                    float yawTurnDeg = (stepYaw - gr.stanceYaw) * 57.29578f;
                    while (yawTurnDeg > 180.0f) yawTurnDeg -= 360.0f;
                    while (yawTurnDeg < -180.0f) yawTurnDeg += 360.0f;
                    std::fprintf(stderr,
                                 "[wsr-vr] golf step-up: A held, view moved (%.2f, %.2f) u = %.2f m, height %.2f u "
                                 "(ball %.2f u above feet), yaw turn %.1f deg; head %.2f m back, %.2f m fwd-stance\n",
                                 gr.stepUpOffset.x, gr.stepUpOffset.z,
                                 std::sqrt(gr.stepUpOffset.x * gr.stepUpOffset.x + gr.stepUpOffset.z * gr.stepUpOffset.z) / upm,
                                 gr.stepUpOffset.y, ballAboveFeet, yawTurnDeg, headM, ballFwdM);
                }
            } else if (!aHeld && gr.stepUpActive && !gr.stepUpShotTaken) {
                // After a launch the step-up stays until the next lie's stance lock (or a new press).
                gr.stepUpActive = false;
                gr.stepGuard = false;
                gr.stepUpOffset = {};
                gr.hasPrevHead = false;
                std::fprintf(stderr, "[wsr-vr] golf step-up released\n");
            }
            gr.prevAHeld = aHeld;
            // Run base_1797375079: the game's own A at address steps the golfer ~3 u toward the ball
            // (stance lock ball dist 12.10 -> 9.11 on each press, back on release). That re-locked our
            // stance, which dropped the step-up, so the view jumped twice per press. A is now kept from
            // the game while it is ours (StepOpenXR, WsrVRGolfOwnsAButton).
            // While the ball moves A is kept from the game too (an A press mid-flight did odd things,
            // user run base_1797451898); once it rests the game gets A again (result screens, next lie).
            gr.ownsA = (gr.stepUpActive && !gr.stepUpShotTaken) || (atRest && atAddress) || ballInMotion;
            gr.ownsAAt = std::chrono::steady_clock::now();
            if (gr.stepUpActive) {
                eyePos.x += gr.stepUpOffset.x;
                eyePos.y += gr.stepUpOffset.y;
                eyePos.z += gr.stepUpOffset.z;
            }
        }
        const float yaw = GolfActiveYaw(gr);
        const detail::Vec3 right{std::cos(yaw), 0.0f, -std::sin(yaw)};
        const detail::Vec3 back{std::sin(yaw), 0.0f, std::cos(yaw)};
        const Mtx34 vVr{
            right.x, 0.0f, right.z, -(right.x * eyePos.x + right.z * eyePos.z),
            0.0f,    1.0f, 0.0f,    -eyePos.y,
            back.x,  0.0f, back.z,  -(back.x * eyePos.x + back.z * eyePos.z),
        };
        gr.lastEyePos = eyePos;
        gr.hasRigPose = true;
        {
            // TEMP (Golf jitter): the paired game camera for 10 consecutive frames every 10 s.
            static uint32_t s_golfCamLines = 0;
            const uint64_t f = g_policy.guest_frame_counter;
            if ((f % 600u) < 10u && s_golfCamLines < 200u) {
                ++s_golfCamLines;
                const Mtx34& v = g_policy.last_scene_view;
                std::fprintf(stderr, "[wsr-vr] glf-anchor f=%llu slot=0x%08X camPos=(%.3f,%.3f,%.3f) fwd=(%.3f,%.3f,%.3f) eye=(%.2f,%.2f,%.2f) yaw=%.3f\n",
                             static_cast<unsigned long long>(f), g_policy.last_cam_addr, vGameInv[3], vGameInv[7],
                             vGameInv[11], -v[8], -v[9], -v[10], eyePos.x, eyePos.y, eyePos.z, yaw);
            }
        }

        FirstPersonAnchor anchor{};
        anchor.valid = true;
        anchor.cockpit = true;
        anchor.guest_frame_index = g_policy.guest_frame_counter;
        anchor.units_per_meter = upm;
        anchor.anchor_from_scene = ComposeAnchorMtx34(vVr, g_policy.last_scene_view);
        return anchor;
    }

    // Archery (scene 6, ArcScene): at the archer's place, facing the target.
    if (sceneId == 6 && g_policy.last_scene_view_valid) {
        Mtx34 vVr{};
        float upm = 0.0f;
        if (ArcAnchorLocked(vVr, upm)) {
            FirstPersonAnchor anchor{};
            anchor.valid = true;
            anchor.cockpit = true;
            anchor.guest_frame_index = g_policy.guest_frame_counter;
            anchor.units_per_meter = upm;
            anchor.anchor_from_scene = ComposeAnchorMtx34(vVr, g_policy.last_scene_view);
            return anchor;
        }
    }

    // Frisbee Golf (scene 15, DglScene) first-person Mii-anchored VR stance.
    if (sceneId == 15 && g_policy.last_scene_view_valid && g_dgl.hasAvatar) {
        auto& dr = g_dgl;
        constexpr float kRelockDist = 0.5f;
        constexpr float kRelockYawRad = 0.14f;
        constexpr float kSettleDist = 0.1f;
        constexpr auto kSettleTime = std::chrono::milliseconds(400);
        constexpr float kEyeHeight = 12.0f;
        const auto nowStance = std::chrono::steady_clock::now();
        const float curYaw = std::atan2(-dr.avatarFwd.x, -dr.avatarFwd.z);
        dr.aimYaw = curYaw;
        auto wrapAngle = [](float a) {
            while (a > 3.14159265f) {
                a -= 6.2831853f;
            }
            while (a < -3.14159265f) {
                a += 6.2831853f;
            }
            return a;
        };
        const float sx = dr.avatarPos.x - dr.stableRef.x, sy = dr.avatarPos.y - dr.stableRef.y,
                    sz = dr.avatarPos.z - dr.stableRef.z;
        if (dr.stableSerial != dr.avatarSerial ||
            sx * sx + sy * sy + sz * sz > kSettleDist * kSettleDist ||
            std::fabs(wrapAngle(curYaw - dr.stableYawRef)) > 0.03f) {
            dr.stableRef = dr.avatarPos;
            dr.stableYawRef = curYaw;
            dr.stableSince = nowStance;
            dr.stableFrame = g_policy.guest_frame_counter;
            dr.stableSerial = dr.avatarSerial;
        }
        const bool settled = nowStance - dr.stableSince >= kSettleTime;
        const float mdx = dr.avatarPos.x - dr.stancePos.x;
        const float mdz = dr.avatarPos.z - dr.stancePos.z;
        // Every new scene places the player anew once its Mii has stood still for a few frames, even on the spot of
        // the scene before: the game builds a hole twice, and the black (WsrVRTeleportFade) lasts until this lock.
        constexpr uint64_t kPlaceFrames = 6;
        const uint32_t sceneSerial = g_blinkSceneSerial.load(std::memory_order_acquire);
        const bool placed = dr.placedSerial == sceneSerial;
        const bool place = !placed && dr.avatarSerial == sceneSerial &&
                           g_policy.guest_frame_counter - dr.stableFrame >= kPlaceFrames;
        if (place ||
            (placed && settled &&
             (mdx * mdx + mdz * mdz > kRelockDist * kRelockDist ||
              std::fabs(dr.avatarPos.y - dr.stancePos.y) > kRelockDist ||
              std::fabs(wrapAngle(curYaw - dr.stanceYaw)) > kRelockYawRad))) {
            dr.stancePos = dr.avatarPos;
            dr.stanceYaw = curYaw;
            dr.placedSerial = sceneSerial;
            dr.hasStance = true;
            g_blinkStanceSerial.fetch_add(1u, std::memory_order_acq_rel);
            dr.inFlight = false;
            std::fprintf(stderr, "[wsr-vr] dgl stance lock pos=(%.2f,%.2f,%.2f) yaw=%.2f scale=%.2f\n",
                         dr.stancePos.x, dr.stancePos.y, dr.stancePos.z, dr.stanceYaw, dr.avatarScale);
        }
        if (dr.hasStance) {
            const float scale = std::clamp(dr.avatarScale, 0.5f, 5.0f);
            {
                const DrivingSnapshot hs = OpenXRReadDriving();
                if (hs.head_tracked && hs.head_floor_valid) {
                    const float originM = hs.head_floor_height - hs.seat_from_head[7];
                    if (std::isfinite(originM) && originM > 0.3f && originM < 3.5f) {
                        if (!dr.hasPlayerEye) {
                            dr.hasPlayerEye = true;
                            if (originM >= 1.20f && originM <= 2.05f) {
                                dr.playerEyeM = originM;
                            }
                        }
                        if (!dr.hasOriginRef || std::fabs(originM - dr.originRefM) > 0.8f) {
                            dr.originRefM = originM;
                            dr.hasOriginRef = true;
                            dr.eyeDropM = 0.0f;
                        }
                        const float drop = originM - dr.originRefM;
                        dr.eyeDropM = std::fabs(drop - dr.eyeDropM) > 0.05f ? drop : dr.eyeDropM + (drop - dr.eyeDropM) * 0.1f;
                    }
                }
            }
            const float upm = kEyeHeight * scale / dr.playerEyeM;
            dr.upm = upm;
            const detail::Vec3 eyePos{dr.stancePos.x, dr.stancePos.y + kEyeHeight * scale + dr.eyeDropM * upm,
                                      dr.stancePos.z};
            const float yaw = dr.stanceYaw;
            const detail::Vec3 right{std::cos(yaw), 0.0f, -std::sin(yaw)};
            const detail::Vec3 back{std::sin(yaw), 0.0f, std::cos(yaw)};
            const Mtx34 vVr{
                right.x, 0.0f, right.z, -(right.x * eyePos.x + right.z * eyePos.z),
                0.0f,    1.0f, 0.0f,    -eyePos.y,
                back.x,  0.0f, back.z,  -(back.x * eyePos.x + back.z * eyePos.z),
            };
            dr.lastEyePos = eyePos;
            dr.hasRigPose = true;

            FirstPersonAnchor anchor{};
            anchor.valid = true;
            anchor.cockpit = true;
            anchor.guest_frame_index = g_policy.guest_frame_counter;
            anchor.units_per_meter = upm;
            anchor.anchor_from_scene = ComposeAnchorMtx34(vVr, g_policy.last_scene_view);
            return anchor;
        }
    }

    // Bowling (scene 9) first-person approach stance (user, run base_1797482211: "we need to get rid of
    // the teleport when it teleports to the remaining pins"). The old scene-9 anchor sat 1.5 m ahead of
    // the game camera, so every game camera cut (pin cam, result, replay) moved the player. Now the eye
    // is world-fixed at the bowler's start spot, life-size (10 u/m), facing down the lane (-Z, yaw 0),
    // and composes with whatever camera the game draws with (vVr x vGameInv), as Golf does.
    // Lock: the bowler (BowlObservePosture) has stood still (< 0.1 u) for 0.4 s, at least 14 u behind
    // the foul line area (z >= 14: the address spot, run base_1797482211 held ball z = 17..21; the
    // approach ends near z = 0..9), and the player's ball is not rolling. The first lock takes any
    // settled spot. Moving the bowler sideways with the stick re-locks once it settles.
    if (sceneId == 9 && g_policy.last_scene_view_valid && g_bowl.hasAvatar) {
        auto& br = g_bowl;
        // Run base_1797483505: the bowler steps between x = 0 and 0.5 around every throw (19 re-locks), so
        // a re-lock needs > 0.6 u; a left-stick step moved it 2.9-4.1 u.
        constexpr float kRelockDist = 0.6f;
        constexpr float kSettleDist = 0.1f;
        constexpr float kStanceMinZ = 14.0f;
        constexpr auto kSettleTime = std::chrono::milliseconds(400);
        const auto nowStance = std::chrono::steady_clock::now();
        {
            const float sx = br.avatarPos.x - br.stableRef.x, sy = br.avatarPos.y - br.stableRef.y,
                        sz = br.avatarPos.z - br.stableRef.z;
            if (sx * sx + sy * sy + sz * sz > kSettleDist * kSettleDist) {
                br.stableRef = br.avatarPos;
                br.stableSince = nowStance;
            }
        }
        const bool settled = nowStance - br.stableSince >= kSettleTime;
        const float mdx = br.avatarPos.x - br.stancePos.x, mdz = br.avatarPos.z - br.stancePos.z;
        const bool moved = mdx * mdx + mdz * mdz > kRelockDist * kRelockDist;
        // The bowler stands at the address spot (0, 0, 20) one frame before the scene is first drawn (runs base_1797992074
        // and base_1797992521), while the game shows its opening pin shot (phase 0, 0x804F5558; camera states OPENING_*
        // / 100PIN_OPENING_*). Waiting 0.4 s for the first lock let that shot into the headset (user, 2026-12-22: "It
        // shows a short cinematic view of the pins at the start of bowling").
        const bool atAddress = br.avatarPos.z >= kStanceMinZ && br.avatarPos.z <= 26.0f && std::fabs(br.avatarPos.x) < 1.0f;
        if ((!br.hasStance && (settled || atAddress)) ||
            (br.hasStance && settled && moved && br.avatarPos.z >= kStanceMinZ && !br.ballRolling)) {
            br.stancePos = br.avatarPos;
            br.hasStance = true;
            std::fprintf(stderr, "[wsr-vr] bowl stance lock pos=(%.2f,%.2f,%.2f) ball=(%.2f,%.2f,%.2f) rolling=%d frame=%llu\n",
                         br.stancePos.x, br.stancePos.y, br.stancePos.z, br.ballPos.x, br.ballPos.y, br.ballPos.z,
                         br.ballRolling ? 1 : 0, static_cast<unsigned long long>(g_policy.guest_frame_counter));
        }
        if (br.hasStance) {
            // Real eye height above the STAGE floor (Golf's rule: first plausible reading 1.20-2.05 m, else
            // 1.65 m, then frozen; a seat re-latch (pause, recenter) moves the eye by the change).
            const DrivingSnapshot hs = OpenXRReadDriving();
            if (hs.head_tracked && hs.head_floor_valid) {
                const float originM = hs.head_floor_height - hs.seat_from_head[7];
                if (std::isfinite(originM) && originM > 0.3f && originM < 3.5f) {
                    if (!br.hasPlayerEye) {
                        br.hasPlayerEye = true;
                        const bool plausible = originM >= 1.20f && originM <= 2.05f;
                        if (plausible) {
                            br.playerEyeM = originM;
                        }
                        std::fprintf(stderr, "[wsr-vr] bowl player eye height %.3f m (stage head %.3f, seat head %.3f)%s\n",
                                     br.playerEyeM, hs.head_floor_height, hs.seat_from_head[7],
                                     plausible ? "" : " -- implausible, default 1.65 m kept");
                    }
                    if (!br.hasOriginRef || std::fabs(originM - br.originRefM) > 0.8f) {
                        br.originRefM = originM;
                        br.hasOriginRef = true;
                        br.eyeDropM = 0.0f;
                    }
                    const float drop = originM - br.originRefM;
                    br.eyeDropM = std::fabs(drop - br.eyeDropM) > 0.05f ? drop : br.eyeDropM + (drop - br.eyeDropM) * 0.1f;
                }
            }
            // User, run base_1797482978: "It puts me too tall" with life-size 10 u/m (eye 16 u above the
            // feet). As Golf and Swordplay ("the Mii is the real height of the player"): the Mii eye,
            // 12 u above the feet, is the player's real eye, so the world scales by 12 / eye height
            // (7.5 u/m at 1.60 m). Lane, ball and pins are then ~1.34x life-size, matching the Miis.
            constexpr float kMiiEyeUnits = 12.0f;
            const float upm = kMiiEyeUnits / br.playerEyeM;
            br.upm = upm;
            // User, 2026-12-22: "move me closer to the lane". The bowler's address spot is z 20 and the foul line z 0;
            // the eye stands 12 u (about 1.6 m) further forward.
            constexpr float kStanceForward = 12.0f;
            const detail::Vec3 eyePos{br.stancePos.x, br.stancePos.y + kMiiEyeUnits + br.eyeDropM * upm,
                                      br.stancePos.z - kStanceForward};
            // yaw 0: view forward = -Z (down the lane).
            const Mtx34 vVr{
                1.0f, 0.0f, 0.0f, -eyePos.x,
                0.0f, 1.0f, 0.0f, -eyePos.y,
                0.0f, 0.0f, 1.0f, -eyePos.z,
            };
            br.lastEyePos = eyePos;
            br.hasRigPose = true;
            FirstPersonAnchor anchor{};
            anchor.valid = true;
            anchor.cockpit = true;
            anchor.guest_frame_index = g_policy.guest_frame_counter;
            anchor.units_per_meter = upm;
            anchor.anchor_from_scene = ComposeAnchorMtx34(vVr, g_policy.last_scene_view);
            return anchor;
        }
    }

    // Table Tennis (scene 11) first-person stance (user, run base_1797530824: "in the match we are way
    // back and high up ... Ideally, we will be at the position of the mii, with automovement disabled").
    // The eye is world-fixed at the player's Mii's first settled spot at the player's end (PngObservePosture),
    // facing the table, and composes with whatever camera the game draws with (vVr x vGameInv), as Bowling
    // does: the game's camera cuts, replays and the Mii's own running no longer move the player.
    // Scale: the Mii-height rule (Mii eye 12 u = the player's real eye), so the table top (5.95 u above
    // the grass) sits at 0.79 m for a 1.60 m eye (real tables: 0.76 m).
    if (sceneId == 11 && g_policy.last_scene_view_valid && (g_png.hasAvatar || g_png.hasStance) && g_png.side != 0) {
        auto& pr = g_png;
        const Mtx34 vGameInv = InvertAffineMtx34(g_policy.last_scene_view);
        constexpr float kSettleDist = 0.1f;
        constexpr auto kSettleTime = std::chrono::milliseconds(400);
        const auto nowStance = std::chrono::steady_clock::now();
        {
            const float sx = pr.avatarPos.x - pr.stableRef.x, sy = pr.avatarPos.y - pr.stableRef.y,
                        sz = pr.avatarPos.z - pr.stableRef.z;
            if (sx * sx + sy * sy + sz * sz > kSettleDist * kSettleDist) {
                pr.stableRef = pr.avatarPos;
                pr.stableSince = nowStance;
            }
        }
        if (!pr.hasStance && nowStance - pr.stableSince >= kSettleTime) {
            pr.stancePos = pr.avatarPos;
            pr.hasStance = true;
            std::fprintf(stderr, "[wsr-vr] png stance lock pos=(%.2f,%.2f,%.2f) yaw=%.2f\n", pr.stancePos.x,
                         pr.stancePos.y, pr.stancePos.z, pr.yaw);
        }
        if (pr.hasStance) {
            // Height: the eye sits at the Mii's eye plus how far the real head is above or below heightRefM
            // (a head-above-floor height), so it follows only the head's height over the floor. A recenter or
            // seat re-latch moves the seat origin, but the eye is rebuilt from the floor height each frame, so
            // it no longer moves the world. Only differences of the STAGE floor reading are used (Golf found it
            // up to 0.6 m off); a jump of more than 0.5 m in one frame is taken as a new floor and carried into
            // the reference. Right B (WsrVRPngResetHeight) takes the current head as the Mii's standing eye and
            // re-measures the scale from it when plausible (1.20-2.05 m).
            const bool resetHeight = g_pngHeightReset.exchange(false, std::memory_order_acq_rel);
            const DrivingSnapshot hs = OpenXRReadDriving();
            if (hs.head_tracked && hs.head_floor_valid && std::isfinite(hs.head_floor_height) &&
                std::isfinite(hs.seat_from_head[7])) {
                const float floorHead = hs.head_floor_height;
                const float originM = floorHead - hs.seat_from_head[7];
                if (pr.hasLastFloorHead && std::fabs(floorHead - pr.lastFloorHeadM) > 0.5f) {
                    pr.heightRefM += floorHead - pr.lastFloorHeadM;
                    std::fprintf(stderr, "[wsr-vr] png height: floor reading jumped %.2f m, reference moved\n",
                                 floorHead - pr.lastFloorHeadM);
                }
                pr.lastFloorHeadM = floorHead;
                pr.hasLastFloorHead = true;
                if (!pr.hasPlayerEye) {
                    pr.hasPlayerEye = true;
                    const bool plausible = originM >= 1.20f && originM <= 2.05f;
                    if (plausible) {
                        pr.playerEyeM = originM;
                    }
                    std::fprintf(stderr, "[wsr-vr] png player eye height %.3f m (stage head %.3f, seat head %.3f)%s\n",
                                 pr.playerEyeM, hs.head_floor_height, hs.seat_from_head[7],
                                 plausible ? "" : " -- implausible, default 1.65 m kept");
                }
                if (!pr.hasHeightRef || resetHeight) {
                    pr.heightRefM = floorHead;
                    pr.hasHeightRef = true;
                    bool rescaled = false;
                    if (resetHeight && floorHead >= 1.20f && floorHead <= 2.05f) {
                        pr.playerEyeM = floorHead;
                        rescaled = true;
                    }
                    if (pr.heightLogs < 20u) {
                        ++pr.heightLogs;
                        std::fprintf(stderr, "[wsr-vr] png height %s: head %.3f m above floor = Mii eye%s (eye %.3f m)\n",
                                     resetHeight ? "reset (Right B)" : "first reading", floorHead,
                                     rescaled ? ", scale re-measured" : "", pr.playerEyeM);
                    }
                }
                // Rendered head = rig eye + seat head height; the rig eye offset (origin - ref) makes it ref-relative.
                const float target = originM - pr.heightRefM;
                pr.eyeDropM = std::fabs(target - pr.eyeDropM) > 0.02f ? target : pr.eyeDropM + (target - pr.eyeDropM) * 0.2f;
            }
            constexpr float kMiiEyeUnits = 12.0f;
            const float upm = kMiiEyeUnits / pr.playerEyeM;
            pr.upm = upm;
            const float yaw = pr.yaw;
            {
                // Left-stick walk, head-relative, 4 m/s (2 m/s was too slow, user 2026-12-17), inside a box behind the player's end: the stance
                // point stays at least 0.35 m behind the table's end line, at most 4 m behind it, and within
                // 2.5 m sideways of the table's long edges. The stance is the feet; real head movement
                // (room-scale) is not limited.
                float dt = 0.0f;
                if (pr.hasWalkTime) {
                    dt = std::chrono::duration<float>(nowStance - pr.lastWalkTime).count();
                    dt = std::clamp(dt, 0.0f, 0.05f);
                }
                pr.lastWalkTime = nowStance;
                pr.hasWalkTime = true;
                OpenXRWiiRemoteSample xr{};
                if (g_pngFirstPerson.load(std::memory_order_relaxed) && dt > 0.0f && OpenXRReadWiiRemote(xr)) {
                    const float sx = std::fabs(xr.stick[0]) > 0.15f ? xr.stick[0] : 0.0f;
                    const float sy = std::fabs(xr.stick[1]) > 0.15f ? xr.stick[1] : 0.0f;
                    if (sx != 0.0f || sy != 0.0f) {
                        const float cy = std::cos(yaw), syw = std::sin(yaw);
                        detail::Vec3 fwd{-syw, 0.0f, -cy};
                        const DrivingSnapshot hd = OpenXRReadDriving();
                        if (hd.cockpit_active && hd.head_tracked) {
                            const float hfx = -hd.seat_from_head[2];
                            const float hfz = -hd.seat_from_head[10];
                            detail::Vec3 headFwd{cy * hfx + syw * hfz, 0.0f, -syw * hfx + cy * hfz};
                            if (detail::Normalize(headFwd)) {
                                fwd = headFwd;
                            }
                        }
                        const detail::Vec3 rgt{-fwd.z, 0.0f, fwd.x};
                        const float step = kPngWalkSpeedMps * upm * dt;
                        const float nx = pr.stancePos.x + pr.walk.x + (rgt.x * sx + fwd.x * sy) * step;
                        const float nz = pr.stancePos.z + pr.walk.z + (rgt.z * sx + fwd.z * sy) * step;
                        const float sideZ = static_cast<float>(pr.side);
                        const float depthMin = kPngTableHalfLen + 0.35f * upm;
                        const float depthMax = kPngTableHalfLen + 4.0f * upm;
                        const float halfX = kPngTableHalfWidth + 2.5f * upm;
                        const float cx = std::clamp(nx, -halfX, halfX);
                        const float depth = std::clamp(nz * sideZ, depthMin, depthMax);
                        pr.walk.x = cx - pr.stancePos.x;
                        pr.walk.z = depth * sideZ - pr.stancePos.z;
                        if (pr.walkLogs < 6u) {
                            ++pr.walkLogs;
                            std::fprintf(stderr, "[wsr-vr] png walk stance=(%.2f,%.2f) box x=+-%.1f depth=%.1f..%.1f\n", cx,
                                         depth * sideZ, halfX, depthMin, depthMax);
                        }
                    }
                }
            }
            const detail::Vec3 eyePos{pr.stancePos.x + pr.walk.x, pr.stancePos.y + kMiiEyeUnits + pr.eyeDropM * upm,
                                      pr.stancePos.z + pr.walk.z};
            const detail::Vec3 right{std::cos(yaw), 0.0f, -std::sin(yaw)};
            const detail::Vec3 back{std::sin(yaw), 0.0f, std::cos(yaw)};
            const Mtx34 vVr{
                right.x, 0.0f, right.z, -(right.x * eyePos.x + right.z * eyePos.z),
                0.0f,    1.0f, 0.0f,    -eyePos.y,
                back.x,  0.0f, back.z,  -(back.x * eyePos.x + back.z * eyePos.z),
            };
            {
                // TEMP (user 2026-12-17: "right grip randomly moves me"): log right-grip presses/releases and any
                // frame where the eye or the game camera jumps, with the head pose, to find what moves the player.
                static bool s_prevGrip = false;
                static bool s_havePrev = false;
                static detail::Vec3 s_prevEye{}, s_prevCam{};
                static uint32_t s_gripLogs = 0, s_jumpLogs = 0;
                OpenXRWiiRemoteSample gs{};
                const bool grip = OpenXRReadWiiRemote(gs) && gs.right_grip;
                const DrivingSnapshot hd = OpenXRReadDriving();
                const detail::Vec3 cam{vGameInv[3], vGameInv[7], vGameInv[11]};
                const float hx = hd.seat_from_head[3], hy = hd.seat_from_head[7], hz = hd.seat_from_head[11];
                if (grip != s_prevGrip && s_gripLogs < 40u) {
                    ++s_gripLogs;
                    std::fprintf(stderr,
                                 "[wsr-vr] png right grip %s eye=(%.2f,%.2f,%.2f) walk=(%.2f,%.2f) cam=(%.1f,%.1f,%.1f) "
                                 "head=(%.3f,%.3f,%.3f) tracked=%d hold=0x%X\n",
                                 grip ? "pressed" : "released", eyePos.x, eyePos.y, eyePos.z, pr.walk.x, pr.walk.z,
                                 cam.x, cam.y, cam.z, hx, hy, hz, hd.head_tracked ? 1 : 0, gs.hold);
                }
                s_prevGrip = grip;
                if (s_havePrev && s_jumpLogs < 40u) {
                    const float de = std::sqrt((eyePos.x - s_prevEye.x) * (eyePos.x - s_prevEye.x) +
                                               (eyePos.y - s_prevEye.y) * (eyePos.y - s_prevEye.y) +
                                               (eyePos.z - s_prevEye.z) * (eyePos.z - s_prevEye.z));
                    const float dc = std::sqrt((cam.x - s_prevCam.x) * (cam.x - s_prevCam.x) +
                                               (cam.y - s_prevCam.y) * (cam.y - s_prevCam.y) +
                                               (cam.z - s_prevCam.z) * (cam.z - s_prevCam.z));
                    if (de > 0.6f || dc > 6.0f) {
                        ++s_jumpLogs;
                        std::fprintf(stderr,
                                     "[wsr-vr] png jump eye %.2f u cam %.1f u grip=%d eye=(%.2f,%.2f,%.2f) cam=(%.1f,%.1f,%.1f) "
                                     "head=(%.3f,%.3f,%.3f)\n",
                                     de, dc, grip ? 1 : 0, eyePos.x, eyePos.y, eyePos.z, cam.x, cam.y, cam.z, hx, hy,
                                     hz);
                    }
                }
                s_prevEye = eyePos;
                s_prevCam = cam;
                s_havePrev = true;
            }
            pr.lastEyePos = eyePos;
            pr.hasRigPose = true;
            FirstPersonAnchor anchor{};
            anchor.valid = true;
            anchor.cockpit = true;
            anchor.guest_frame_index = g_policy.guest_frame_counter;
            anchor.units_per_meter = upm;
            anchor.anchor_from_scene = ComposeAnchorMtx34(vVr, g_policy.last_scene_view);
            return anchor;
        }
    }

    // Basketball (scene 8, BskScene): the rig BskPreStep keeps on the controlled Mii.
    if (sceneId == 8 && g_policy.last_scene_view_valid && g_bsk.hasPlayer && g_bsk.hasRigPose) {
        const detail::Vec3 eyePos = g_bsk.lastEyePos;
        const float yaw = g_bsk.yaw;
        const detail::Vec3 right{std::cos(yaw), 0.0f, -std::sin(yaw)};
        const detail::Vec3 back{std::sin(yaw), 0.0f, std::cos(yaw)};
        const Mtx34 vVr{
            right.x, 0.0f, right.z, -(right.x * eyePos.x + right.z * eyePos.z),
            0.0f,    1.0f, 0.0f,    -eyePos.y,
            back.x,  0.0f, back.z,  -(back.x * eyePos.x + back.z * eyePos.z),
        };
        FirstPersonAnchor anchor{};
        anchor.valid = true;
        anchor.cockpit = true;
        anchor.guest_frame_index = g_policy.guest_frame_counter;
        anchor.units_per_meter = g_bsk.upm;
        anchor.anchor_from_scene = ComposeAnchorMtx34(vVr, g_policy.last_scene_view);
        return anchor;
    }

    // Wakeboarding (scene 12, WkbScene): on the board, level, facing where the boat goes.
    // The vehicles (scenes 5, 10, 13, 16) work the same way: level, facing where the vehicle goes.
    if ((sceneId == 12 || IsVehScene(sceneId)) && g_policy.last_scene_view_valid) {
        Mtx34 vVr{};
        float upm = 0.0f;
        if (sceneId == 12 ? WkbAnchorLocked(vVr, upm) : VehAnchorLocked(vVr, upm)) {
            FirstPersonAnchor anchor{};
            anchor.valid = true;
            anchor.cockpit = true;
            anchor.guest_frame_index = g_policy.guest_frame_counter;
            anchor.units_per_meter = upm;
            anchor.anchor_from_scene = ComposeAnchorMtx34(vVr, g_policy.last_scene_view);
            return anchor;
        }
    }

    // Skydiving (scene 17, OmkScene): the rig OmkFlowStep keeps on the player, level and never turned by the Mii.
    if (sceneId == 17 && g_policy.last_scene_view_valid && OmkRigFreshLocked()) {
        const detail::Vec3 eyePos = g_omk.lastEyePos;
        const float c = std::cos(g_omk.yaw), sn = std::sin(g_omk.yaw);
        const Mtx34 vVr{
            c,    0.0f, -sn,  -(c * eyePos.x - sn * eyePos.z),
            0.0f, 1.0f, 0.0f, -eyePos.y,
            sn,   0.0f, c,    -(sn * eyePos.x + c * eyePos.z),
        };
        FirstPersonAnchor anchor{};
        anchor.valid = true;
        anchor.cockpit = true;
        anchor.guest_frame_index = g_policy.guest_frame_counter;
        anchor.units_per_meter = g_omk.upm;
        anchor.anchor_from_scene = ComposeAnchorMtx34(vVr, g_policy.last_scene_view);
        return anchor;
    }

    // Frisbee Dog (scene 7, FldScene) first-person Mii-anchored VR stance (no intro cinematic camera movement).
    if (sceneId == 7 && g_policy.last_scene_view_valid) {
        auto& fr = g_fld;
        constexpr float kRelockDist = 1.0f;
        constexpr float kSettleDist = 0.1f;
        constexpr auto kSettleTime = std::chrono::milliseconds(400);
        constexpr float kEyeHeight = 12.0f;
        const auto nowStance = std::chrono::steady_clock::now();
        if (!fr.hasStance) {
            fr.stancePos = {0.0f, 5.0f, 0.0f};
            fr.stanceYaw = 3.14159265f;  // +Z down the beach
            fr.hasStance = true;
            std::fprintf(stderr, "[wsr-vr] fld stance lock pos=(%.2f,%.2f,%.2f) yaw=%.2f scale=%.2f\n",
                         fr.stancePos.x, fr.stancePos.y, fr.stancePos.z, fr.stanceYaw, fr.avatarScale);
        }
        if (fr.hasAvatar && (std::fabs(fr.avatarPos.x) > 0.01f || std::fabs(fr.avatarPos.y) > 0.01f ||
                             std::fabs(fr.avatarPos.z) > 0.01f)) {
            const float sx = fr.avatarPos.x - fr.stableRef.x, sy = fr.avatarPos.y - fr.stableRef.y,
                        sz = fr.avatarPos.z - fr.stableRef.z;
            if (sx * sx + sy * sy + sz * sz > kSettleDist * kSettleDist) {
                fr.stableRef = fr.avatarPos;
                fr.stableSince = nowStance;
            }
            const bool settled = nowStance - fr.stableSince >= kSettleTime;
            const float mdx = fr.avatarPos.x - fr.stancePos.x;
            const float mdz = fr.avatarPos.z - fr.stancePos.z;
            if (settled && fr.avatarPos.z < 6.0f && std::fabs(fr.avatarPos.x) < 10.0f &&
                (mdx * mdx + mdz * mdz > kRelockDist * kRelockDist ||
                 std::fabs(fr.avatarPos.y - fr.stancePos.y) > kRelockDist)) {
                fr.stancePos = fr.avatarPos;
                fr.stanceYaw = 3.14159265f;
                std::fprintf(stderr, "[wsr-vr] fld stance lock pos=(%.2f,%.2f,%.2f) yaw=%.2f scale=%.2f\n",
                             fr.stancePos.x, fr.stancePos.y, fr.stancePos.z, fr.stanceYaw, fr.avatarScale);
            }
        }
        const float scale = std::clamp(fr.avatarScale, 0.5f, 5.0f);
        {
            const DrivingSnapshot hs = OpenXRReadDriving();
            if (hs.head_tracked && hs.head_floor_valid) {
                const float originM = hs.head_floor_height - hs.seat_from_head[7];
                if (std::isfinite(originM) && originM > 0.3f && originM < 3.5f) {
                    if (!fr.hasPlayerEye) {
                        fr.hasPlayerEye = true;
                        if (originM >= 1.20f && originM <= 2.05f) {
                            fr.playerEyeM = originM;
                        }
                    }
                    if (!fr.hasOriginRef || std::fabs(originM - fr.originRefM) > 0.8f) {
                        fr.originRefM = originM;
                        fr.hasOriginRef = true;
                        fr.eyeDropM = 0.0f;
                    }
                    const float drop = originM - fr.originRefM;
                    fr.eyeDropM = std::fabs(drop - fr.eyeDropM) > 0.05f ? drop : fr.eyeDropM + (drop - fr.eyeDropM) * 0.1f;
                }
            }
        }
        const float upm = kEyeHeight * scale / fr.playerEyeM;
        fr.upm = upm;
        const detail::Vec3 eyePos{fr.stancePos.x, fr.stancePos.y + kEyeHeight * scale + fr.eyeDropM * upm,
                                  fr.stancePos.z};
        const float yaw = fr.stanceYaw;
        const detail::Vec3 right{std::cos(yaw), 0.0f, -std::sin(yaw)};
        const detail::Vec3 back{std::sin(yaw), 0.0f, std::cos(yaw)};
        const Mtx34 vVr{
            right.x, 0.0f, right.z, -(right.x * eyePos.x + right.z * eyePos.z),
            0.0f,    1.0f, 0.0f,    -eyePos.y,
            back.x,  0.0f, back.z,  -(back.x * eyePos.x + back.z * eyePos.z),
        };
        fr.lastEyePos = eyePos;
        fr.hasRigPose = true;

        FirstPersonAnchor anchor{};
        anchor.valid = true;
        anchor.cockpit = true;
        anchor.guest_frame_index = g_policy.guest_frame_counter;
        anchor.units_per_meter = upm;
        anchor.anchor_from_scene = ComposeAnchorMtx34(vVr, g_policy.last_scene_view);
        return anchor;
    }

    // Title Screen (scene 2) & Game Select (scene 3): 1:1 immersive Wuhu Island / beach view with
    // tan sphere hands (cockpit) and pointer raycast onto the floating 2D menu quad.
    if (sceneId == 2 || sceneId == 3) {
        FirstPersonAnchor anchor{};
        anchor.valid = true;
        anchor.cockpit = true;
        anchor.guest_frame_index = g_policy.guest_frame_counter;
        anchor.units_per_meter = 10.0f;
        if (g_policy.last_scene_view_valid) {
            const Mtx34& v = g_policy.last_scene_view;
            const float cx = kMenuBeachEye.x;
            const float cy = kMenuBeachEye.y;
            const float cz = kMenuBeachEye.z;
            const float yaw = kMenuBeachYaw;
            const float cs = std::cos(yaw), sn = std::sin(yaw);
            const Mtx34 vVr{
                cs,  0.0f, -sn, -(cs * cx - sn * cz),
                0.0f, 1.0f, 0.0f, -cy,
                sn,  0.0f,  cs, -(sn * cx + cs * cz),
            };
            anchor.anchor_from_scene = ComposeAnchorMtx34(vVr, v);
        } else {
            anchor.anchor_from_scene = kIdentityView;
        }
        return anchor;
    }

    // Per-sport 1:1 world scale & eye offsets in metres relative to the game's 3rd-person camera.
    // Verified from base_1797078532_pid621888: Swordplay Miis are 1.65 units, swords 0.78 units -> 1.0 u/m.
    // Bowling 10.0 u/m, measured from the WSR disc assets (NOTES.md "Phase 3 · Bowling", milestone 1):
    // ball 2.18 u (0.218 m), pin 3.82 u tall (0.381 m), pin deck 182.3 u past the lane start (18.29 m).
    float forwardMeters = 1.00f;
    float upMeters = 0.00f;
    float rightMeters = 0.00f;
    if (sceneId == 4) {
        unitsPerMeter = 1.0f;
        forwardMeters = 1.60f;
        upMeters = 0.10f;
    } else if (sceneId == 9) {
        unitsPerMeter = 10.0f;
        forwardMeters = 1.50f;
        upMeters = 0.10f;
    }

    // Horizon-leveling (YawOnly): align anchor Y with world +Y mapped into scene view space.
    detail::Vec3 yLvl{0.0f, 1.0f, 0.0f};
    if (g_policy.last_scene_view_valid) {
        detail::Vec3 worldUpInScene{
            g_policy.last_scene_view[1],
            g_policy.last_scene_view[5],
            g_policy.last_scene_view[9],
        };
        if (detail::Normalize(worldUpInScene)) {
            yLvl = worldUpInScene;
        }
    }
    detail::Vec3 xLvl = detail::Cross(yLvl, detail::Vec3{0.0f, 0.0f, 1.0f});
    if (!detail::Normalize(xLvl)) {
        xLvl = {1.0f, 0.0f, 0.0f};
        yLvl = {0.0f, 1.0f, 0.0f};
    }
    detail::Vec3 zLvl = detail::Cross(xLvl, yLvl);
    if (!detail::Normalize(zLvl)) {
        zLvl = {0.0f, 0.0f, 1.0f};
    }

    FirstPersonAnchor anchor{};
    anchor.valid = true;
    anchor.cockpit = true;
    anchor.guest_frame_index = g_policy.guest_frame_counter;
    anchor.units_per_meter = unitsPerMeter;
    anchor.anchor_from_scene = {
        xLvl.x, xLvl.y, xLvl.z, -rightMeters * unitsPerMeter,
        yLvl.x, yLvl.y, yLvl.z, -upMeters * unitsPerMeter,
        zLvl.x, zLvl.y, zLvl.z, forwardMeters * unitsPerMeter,
    };
    return anchor;
}

} // namespace mkw::vr
