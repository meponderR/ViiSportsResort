// SPDX-License-Identifier: GPL-3.0-or-later
//
// State and helpers shared by wsr_vr_policy.cpp and the per-sport files split out of it (wsr_vr_<sport>.cpp).
// Not for other code: the public interface is vr/wsr_vr_scene.h and vr/mkw_vr_policy.h.

#pragma once

#include "vr/mkw_vr_first_person.h"
#include "vr/mkw_vr_policy.h"
#include "vr/openxr_driving.h"
#include "wsr_vr_swordplay.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mutex>

namespace mkw::vr {

inline constexpr MkwVRPolicyConfig kDefaultConfig{};
inline constexpr Mtx34 kIdentityView{
    1.0f, 0.0f, 0.0f, 0.0f,
    0.0f, 1.0f, 0.0f, 0.0f,
    0.0f, 0.0f, 1.0f, 0.0f,
};

struct PolicyState {
    MkwVRPolicyConfig config = kDefaultConfig;
    MkwVRSceneObservation scene{};
    MkwVRCameraObservation camera{};
    uint32_t available_bindings = MkwVRBindingNone;
    bool session_active = false;
    bool startup_cover = false;  // the start-up screen is up; it is only drawn on the flat picture
    bool first_person_engaged = false;
    CameraMode camera_mode = CameraMode::FirstPerson;
    uint32_t race_serial = 0;
    uint64_t safety_generation = 1;

    // WSR projection/camera observation state synchronized under g_policy_mutex.
    bool saw_main_perspective = false;
    bool saw_split_perspective = false;
    // Swordplay viewport diagnostics: distinct perspective viewport sizes seen this frame.
    float frame_vp[4][2] = {};
    uint32_t frame_vp_count = 0;
    int last_frame_class = -1;
    uint32_t vp_class_logs = 0;
    // Swordplay picture-in-picture insets (sub-frame viewports offset from the frame origin, e.g. the
    // ring-out close-up at (336,224) 272x232 and the (488,376) 120x80 inset), normalized to the frame;
    // kept for kSubviewHoldFrames after last use so a PIP never flickers back into the eyes.
    struct SubviewSlot {
        float rect[4];
        uint32_t ttl;
    };
    std::array<SubviewSlot, 4> subviews{};
    // Swordplay P1 round-start mark: the stage position the game gave P1's FighterStagePos when it
    // was first bound this scene. The rig survives between rounds and keeps overriding the stage
    // position with origin + walk, so a new round re-anchors to this mark instead of wherever P1
    // stood when the ring-out ended. Survives rig wipes; cleared on scene change.
    uint32_t sp_start_stagepos = 0;
    detail::Vec3 sp_start_origin{};
    std::array<float, 16> published_subviews{};
    uint32_t published_subview_count = 0;
    uint32_t subview_logs = 0;
    // TEMP ring-out pass-structure diagnostic (see WsrVRObserveViewport).
    uint32_t pass_dump_frames = 0;
    uint32_t pass_dump_events = 0;
    uint32_t pass_dump_lines = 0;
    bool pass_dump_prev_ko = false;
    bool pass_dump_prev_unlocked = false;
    uint32_t pass_dump_ko_age = 0;
    bool captured_cam_this_frame = false;
    uint32_t perspective_hold_frames = 0;
    uint64_t guest_frame_counter = 0;
    Mtx34 last_scene_view = kIdentityView;
    uint32_t last_cam_addr = 0;
    bool last_scene_view_valid = false;
    // Netplay split-screen panes (Phase 4): per-pane camera captured this guest frame
    // (pane_captured reset each frame in MkwVRFirstPersonCommit). split_axis: 1 = vertical
    // left/right (the WSR 2P default), 0 = horizontal top/bottom; updated from viewport geometry.
    Mtx34 pane_view[2] = {kIdentityView, kIdentityView};
    uint32_t pane_addr[2] = {};
    bool pane_captured[2] = {};
    uint32_t split_axis = 1;
    // Archery (scene 6) turn tracking (Phase 3): distinct non-zero avatar pointers
    // (*(0x806F6210) + 0x54) in first-seen order; cleared on scene change.
    std::array<uint32_t, 4> arc_turn_avatars{};
    // Headset-driven game camera (WsrVRHeadsetCameraOverride): the game's own main camera as the
    // game set it (before the override), the frame it was last seen and its CameraData*.
    Mtx34 orig_main_view = kIdentityView;
    uint64_t orig_main_view_frame = 0;
    bool orig_main_view_valid = false;
    uint32_t main_cam_data = 0;
    uint64_t main_cam_data_frame = 0;
    uint32_t cam_override_count = 0;
    std::array<uint32_t, 32> slot_cam_data{};  // CameraData* last written into each G3DState camera slot

    SwordplayRig swordplay_rig{};
};

// Guards g_policy and every sport's rig.
extern std::mutex g_policy_mutex;
extern PolicyState g_policy;
extern std::atomic<int32_t> g_wsrSceneId;
extern std::atomic<uint32_t> g_blinkSceneSerial;
extern std::atomic<uint32_t> g_blinkStanceSerial;

VRPresentationMode SelectPresentation(const PolicyState& state) noexcept;

inline uint32_t FloatBits(const float* value) noexcept {
    uint32_t bits = 0;
    std::memcpy(&bits, value, sizeof(bits));
    return bits;
}

inline bool IsFiniteFloat(const float* value) noexcept {
    return (FloatBits(value) & 0x7F800000u) != 0x7F800000u;
}

inline Mtx34 MulMtx34(const Mtx34& a, const Mtx34& b) noexcept {
    return {
        a[0] * b[0] + a[1] * b[4] + a[2] * b[8],
        a[0] * b[1] + a[1] * b[5] + a[2] * b[9],
        a[0] * b[2] + a[1] * b[6] + a[2] * b[10],
        a[0] * b[3] + a[1] * b[7] + a[2] * b[11] + a[3],

        a[4] * b[0] + a[5] * b[4] + a[6] * b[8],
        a[4] * b[1] + a[5] * b[5] + a[6] * b[9],
        a[4] * b[2] + a[5] * b[6] + a[6] * b[10],
        a[4] * b[3] + a[5] * b[7] + a[6] * b[11] + a[7],

        a[8] * b[0] + a[9] * b[4] + a[10] * b[8],
        a[8] * b[1] + a[9] * b[5] + a[10] * b[9],
        a[8] * b[2] + a[9] * b[6] + a[10] * b[10],
        a[8] * b[3] + a[9] * b[7] + a[10] * b[11] + a[11],
    };
}
Mtx34 InvertRigidMtx34(const Mtx34& m) noexcept;
Mtx34 InvertAffineMtx34(const Mtx34& m) noexcept;
bool InvertAffineMtx34(const Mtx34& m, Mtx34& out) noexcept;  // false when singular

// Model name from a ResMdl (MDL0 header +0x48); empty when it has none.
void ReadResMdlName(uint32_t resMdl, char* out, size_t cap) noexcept;

// World pose of a controller for a rig standing at eyePos and facing yaw, used by several sports.
bool GolfHandWorld(const DrivingSnapshot& driving, int hand, const detail::Vec3& eyePos, float yaw, float upm,
                   Mtx34& out) noexcept;

}  // namespace mkw::vr
