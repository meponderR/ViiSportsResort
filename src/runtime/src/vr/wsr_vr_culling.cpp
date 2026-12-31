// SPDX-License-Identifier: GPL-3.0-or-later
//
// Native replacement for Wii Sports Resort (PAL RZTP01) nw4r::math::FRUSTUM::IntersectAABB_Ex
// (0x8013DAA0, verified against projects/wsr/MAP.txt and func_8013DAA0.cpp).
// When VR is active and vr.object_culling is off, every AABB is reported as Partially inside so
// peripheral 3D geometry outside the base camera frustum is still gathered and drawn for stereo eyes.
//
// WSR has a second, RP-level culling path that the frustum override does not reach: an RP view
// sphere-visibility test at 0x801CFB80 (unnamed in projects/wsr/MAP.txt; identified from
// func_801CFB80.cpp). It transforms the sphere centre by the view matrix at *(this + 60)
// (PSMTXMultVec 0x8003F410 inlined) and rejects it against the RPGrpScreen at *(this + 64):
// near Z at +96, far Z at +100 and four side planes at +264..+308 (12 bytes each). That is
// RPGrpView::Clipper::Clip from refs/ogws/src/Pack/RPGraphics/RPGrpView.cpp with the result
// inverted (r3 = 1 visible, 0 culled). Its 8 callers (0x801DFE30, 0x801E0FB8, 0x801E52BC,
// 0x801EB0B0, 0x801F1C1C, 0x801F345C, 0x801FBFF8, 0x801FD2A8) are all in the RP graphics library.
// With culling off it reports every sphere visible; with culling on the game's own code runs.

#include "vr/mkw_vr_culling.h"
#include "vr/wsr_vr_scene.h"
#include "vr/mkw_vr_first_person.h"
#include "vr/mkw_vr_policy.h"
#include "vr/wsr_vr_table_tennis.h"

#include "guest_function_imports.h"
#include "gx_thread.h"
#include "hle_stubs.h"
#include "isa/ppc_isa_context.h"
#include "memory.h"
#include "memory_access.h"
#include "runtime_config.h"
#include "runtime_log.h"

#include <algorithm>
#include <cstdlib>
#include <array>
#include <chrono>
#include <cmath>
#include <mutex>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#if defined(__clang__)
#pragma float_control(push)
#pragma float_control(precise, on)
#endif

namespace mkw::vr {
// TEMP Swordplay culling diagnostics (census, shape-draw, env-draw, node-vis, vis-buffer,
// scn-group, proc-chain, scnobj-option, node-visible, rp-hide, imm-draw). They run on the guest
// thread and cost frame time, so they are off unless WSR_VR_CULL_DIAG=1 is set.
bool WsrVRCullDiagEnabled() noexcept {
    static const bool enabled = [] {
        const char* v = std::getenv("WSR_VR_CULL_DIAG");
        return v != nullptr && v[0] == '1';
    }();
    return enabled;
}
// WSR_VR_CULL_DIAG=shape turns on only the shape-draw census (much cheaper than the full set):
// it lists, per model, the shapes that stop or start reaching GX between frames.
bool WsrVRShapeCensusEnabled() noexcept {
    static const bool enabled = [] {
        const char* v = std::getenv("WSR_VR_CULL_DIAG");
        const bool on = (v != nullptr && (v[0] == '1' || std::strcmp(v, "shape") == 0)) ||
                        RuntimeConfigFile::DiagnosticsWsrShapeCensus();
        std::fprintf(stderr, "[wsr-vr] shape-draw census %s\n", on ? "ON" : "off");
        return on;
    }();
    return enabled;
}
namespace {

std::atomic<bool> g_object_culling{true};
std::atomic<bool> g_vr_enabled{false};
std::atomic<bool> g_logged{false};

void ReadVec3(uint32_t address, float out[3]) noexcept {
    for (uint32_t i = 0; i < 3; ++i) {
        out[i] = MemoryInline::FlatReadFloat32(address + i * 4u);
    }
}

void ReadFrustum(uint32_t frustum, CullingFrustum& out) noexcept {
    ReadVec3(frustum + kFrustumBoxOffset, out.box.min);
    ReadVec3(frustum + kFrustumBoxOffset + 12u, out.box.max);
    for (uint32_t p = 0; p < kFrustumPlaneCount; ++p) {
        const uint32_t plane = frustum + kFrustumPlanesOffset + p * kFrustumPlaneStride;
        ReadVec3(plane, out.planes[p].normal);
        out.planes[p].distance = MemoryInline::FlatReadFloat32(plane + 12u);
    }
}

// TEMP diagnostic (user: "only what was in the original viewport is rendered"): with culling off,
// both bypasses still run the game's own test and count what it would have culled, so a headset
// run shows whether these two paths matter in each scene and where the culled objects are.
struct CullStats {
    uint32_t aabbCalls = 0, aabbCulled = 0, rpCalls = 0, rpCulled = 0, samples = 0, lines = 0;
};
CullStats g_cullStats{};
// TEMP: total calls whatever the culling state, logged at powers of two, to prove the wrappers run.
uint64_t g_aabbTotal = 0, g_rpTotal = 0;
void NoteCall(uint64_t& total, const char* what) noexcept {
    ++total;
    if ((total & (total - 1u)) == 0u && total >= 16u) {
        std::fprintf(stderr, "[wsr-vr] cull-calls %s=%llu\n", what, static_cast<unsigned long long>(total));
    }
}

struct HeadCullFrustumEntry {
    uint32_t addr = 0;
    uint32_t headBits[12]{};
    uint64_t frame = 0;
};
std::array<HeadCullFrustumEntry, 8> g_headCullFrustums{};
uint32_t g_headCullWriteIdx = 0;
std::atomic<uint64_t> g_headCullEpoch{1};

void RecordHeadCullFrustum(uint32_t cf, const float head[12]) noexcept {
    const uint64_t frame = g_headCullEpoch.fetch_add(1, std::memory_order_relaxed);
    for (auto& e : g_headCullFrustums) {
        if (e.addr == cf) {
            std::memcpy(e.headBits, head, sizeof(e.headBits));
            e.frame = frame;
            return;
        }
    }
    auto& e = g_headCullFrustums[g_headCullWriteIdx++ % g_headCullFrustums.size()];
    e.addr = cf;
    std::memcpy(e.headBits, head, sizeof(e.headBits));
    e.frame = frame;
}

bool MatchesHeadCullViewMatrix(uint32_t mtxAddr) noexcept {
    if (!Memory::Contains(mtxAddr, 48u)) {
        return false;
    }
    uint32_t cur[12];
    for (uint32_t i = 0; i < 12u; ++i) {
        cur[i] = MemoryInline::FlatRead32(mtxAddr + i * 4u);
    }
    for (const auto& e : g_headCullFrustums) {
        if (e.addr != 0u && std::memcmp(cur, e.headBits, sizeof(cur)) == 0) {
            return true;
        }
    }
    return false;
}

bool IsHeadCullFrustum(uint32_t cf) noexcept {
    for (const auto& e : g_headCullFrustums) {
        if (e.addr == cf && MatchesHeadCullViewMatrix(cf)) {
            return true;
        }
    }
    return false;
}

void MaybeLogCullStats() noexcept {
    CullStats& s = g_cullStats;
    if (s.aabbCalls + s.rpCalls < 60000u) {
        return;
    }
    if (s.lines < 200u) {
        ++s.lines;
        std::fprintf(stderr, "[wsr-vr] cull-stats g3dAabb culled=%u/%u rpSphere culled=%u/%u (would be hidden by the game)\n",
                     s.aabbCulled, s.aabbCalls, s.rpCulled, s.rpCalls);
    }
    s.aabbCalls = s.aabbCulled = s.rpCalls = s.rpCulled = 0;
    s.samples = 0;
}

} // namespace

void MkwVRSetObjectCulling(bool enabled) noexcept {
    const bool previous = g_object_culling.exchange(enabled, std::memory_order_relaxed);
    if (previous != enabled || !g_logged.exchange(true, std::memory_order_relaxed)) {
        RT_LOG(RT_TAG_RUNTIME) << "[vr] object culling "
                               << (enabled ? "on (the game's own)"
                                           : "off (objects outside the game camera are drawn)")
                               << std::endl;
    }
}

bool MkwVRObjectCullingEnabled() noexcept {
    return g_object_culling.load(std::memory_order_relaxed);
}

void MkwVRObjectCullingApplyConfiguredSettings(bool vr_enabled) noexcept {
    g_vr_enabled.store(vr_enabled, std::memory_order_relaxed);
    MkwVRSetObjectCulling(!vr_enabled || RuntimeConfigFile::VrObjectCulling() ||
                          RuntimeConfigFile::VrFlatScreen());
}

void MkwVRObjectCullingApplyConfiguredSettings() noexcept {
    MkwVRObjectCullingApplyConfiguredSettings(g_vr_enabled.load(std::memory_order_relaxed));
}

} // namespace mkw::vr

extern "C" int32_t WsrNw4rFrustumIntersectAabbEx_8013daa0(uint32_t frustum, uint32_t aabb) {
    mkw::vr::NoteCall(mkw::vr::g_aabbTotal, "g3dAabb");
    mkw::vr::CullingFrustum f{};
    mkw::vr::ReadFrustum(frustum, f);
    mkw::vr::CullingAabb box{};
    mkw::vr::ReadVec3(aabb, box.min);
    mkw::vr::ReadVec3(aabb + 12u, box.max);
    const auto result = mkw::vr::FrustumIntersectAabb(f, box);
    if (!mkw::vr::MkwVRObjectCullingEnabled()) {
        auto& s = mkw::vr::g_cullStats;
        ++s.aabbCalls;
        if (result == mkw::vr::FrustumAabbResult::Outside) {
            ++s.aabbCulled;
            if (s.samples < 4u && s.lines < 200u) {
                ++s.samples;
                std::fprintf(stderr, "[wsr-vr] cull-sample g3dAabb min=(%.1f,%.1f,%.1f) max=(%.1f,%.1f,%.1f)\n", box.min[0],
                             box.min[1], box.min[2], box.max[0], box.max[1], box.max[2]);
            }
        }
        mkw::vr::MaybeLogCullStats();
        return static_cast<int32_t>(mkw::vr::FrustumAabbResult::Partial);
    }
    return static_cast<int32_t>(result);
}

PPC_NATIVE_OVERRIDE(8013DAA0, WsrNw4rFrustumIntersectAabbEx_8013daa0, int32_t,
                    (uint32_t frustum, uint32_t aabb), (frustum, aabb));

// RP view sphere-visibility test (0x801CFB80): r3 = view object, r4 = VEC3* centre,
// f1 = radius; returns r3 = 1 when visible. A raw registration keeps the base translation so
// culling-on (flat screen / vr.object_culling = true) runs the game's exact code.
extern "C" void WsrRpViewSphereVisible_801cfb80(CpuContext* ctx) {
    mkw::vr::NoteCall(mkw::vr::g_rpTotal, "rpSphere");
    if (mkw::vr::MkwVRObjectCullingEnabled()) {
        MKW_GUEST_FUNC(801CFB80)(ctx);
        return;
    }
    const uint32_t viewObj = ctx->gpr[3];
    const uint32_t mtxAddr = Memory::Contains(viewObj + 60u, 4u) ? MemoryInline::FlatRead32(viewObj + 60u) : 0u;
    if (mtxAddr != 0u && mkw::vr::MatchesHeadCullViewMatrix(mtxAddr)) {
        // Already tested against our wide (144 deg) head-tracked cull frustum.
        MKW_GUEST_FUNC(801CFB80)(ctx);
        return;
    }
    // Run the game's test for the TEMP statistics (a pure test: it only reads the view/screen),
    // then report visible.
    const uint32_t centre = ctx->gpr[4];
    const double radius = ctx->fpr[1].d;
    MKW_GUEST_FUNC(801CFB80)(ctx);
    auto& s = mkw::vr::g_cullStats;
    ++s.rpCalls;
    if (ctx->gpr[3] == 0u) {
        ++s.rpCulled;
        if (s.samples < 4u && s.lines < 200u && Memory::Contains(centre, 12u)) {
            ++s.samples;
            float c[3];
            mkw::vr::ReadVec3(centre, c);
            std::fprintf(stderr, "[wsr-vr] cull-sample rpSphere centre=(%.1f,%.1f,%.1f) r=%.1f\n", c[0], c[1], c[2],
                         radius);
        }
    }
    mkw::vr::MaybeLogCullStats();
    ctx->gpr[3] = 1u;
}
REGISTER_NATIVE_FUNCTION_AS(0x801CFB80, WsrRpViewSphereVisible_801cfb80,
                            "WsrRpViewSphereVisible_801cfb80");

// nw4r::g3d::Camera::GetCameraMtx (0x801890A0, MAP.txt; refs/ogws g3d_camera.cpp: updates the
// matrix if needed, then copies CameraData.cameraMtx to *pMtx): r3 = const Camera* (word 0 =
// CameraData*, as func_80188E60 reads it), r4 = MTX34* out. Callers (all resolve through the
// registry; no _traits.h binds 0x801890A0): G3DState::SetCameraProjMtx 0x80182620, ScnRoot::CalcView
// 0x8018E280, ScnRoot::GatherDrawScnObj 0x8018E300, EGG::ScnRootEx::SetCamera 0x801B7F8C,
// func_801B7A3C, func_8024CB48. When the VR policy recognises the game's main view in the result,
// the result is replaced with the headset view; the camera itself is left unchanged.
extern "C" void WsrG3dCameraGetCameraMtx_801890a0(CpuContext* ctx) {
    const uint32_t camObj = ctx->gpr[3];
    const uint32_t outAddr = ctx->gpr[4];
    MKW_GUEST_FUNC(801890A0)(ctx);
    if (outAddr == 0u || !Memory::Contains(camObj, 4u) || !Memory::Contains(outAddr, 48u)) {
        return;
    }
    const uint32_t camData = Memory::Read32(camObj);
    if (camData == 0u) {
        return;
    }
    float in[12];
    float out[12];
    for (uint32_t i = 0; i < 12u; ++i) {
        in[i] = Memory::ReadFloat32(outAddr + i * 4u);
    }
    if (!mkw::vr::WsrVRHeadsetCameraOverride(camData, outAddr, in, out)) {
        return;
    }
    for (uint32_t i = 0; i < 12u; ++i) {
        Memory::WriteFloat32(outAddr + i * 4u, out[i]);
    }
}
REGISTER_NATIVE_FUNCTION_AS(0x801890A0, WsrG3dCameraGetCameraMtx_801890a0, "WsrG3dCameraGetCameraMtx_801890a0");

// RPGrpCamera::calcViewMatrix (0x8024D0E4, verified in func_8024D0E4.cpp):
// r3 = RPGrpCamera*, +0x00 = mViewMtx, +0x30 = mInvViewMtx, +0xC0 (192) = mPos,
// +0xCC (204) = mTarget, +0xF4 (244) = mUp.
// In Title Screen (scene 2), run the guest builder first and then pin the finished view/inverse
// matrices for all upright 3D world cameras (regardless of LookAt/Dir/Anm/Direct mode) to the
// verified Game Select beach view so camera cuts never move the player off the beach.
extern "C" void WsrRpCameraCalcViewMatrix_8024d0e4(CpuContext* ctx) {
    const uint32_t cam = ctx->gpr[3];
    MKW_GUEST_FUNC(8024D0E4)(ctx);
    const int32_t scn = mkw::vr::WsrVRCurrentSceneId();
    if (!mkw::vr::MkwVRPolicySessionActive() || (scn != 2 && scn != 3)) {
        return;
    }
    if (cam == 0u || !Memory::Contains(cam, 0x110u)) {
        return;
    }
    float v[12];
    for (uint32_t i = 0; i < 12u; ++i) {
        v[i] = Memory::ReadFloat32(cam + i * 4u);
        if (!std::isfinite(v[i])) {
            return;
        }
    }
    const float det = v[0] * (v[5] * v[10] - v[6] * v[9]) - v[1] * (v[4] * v[10] - v[6] * v[8]) +
                      v[2] * (v[4] * v[9] - v[5] * v[8]);
    if (!(det > 0.9f && det < 1.1f) || v[5] <= 0.5f) {
        return;
    }
    const float px = -(v[0] * v[3] + v[4] * v[7] + v[8] * v[11]);
    const float py = -(v[1] * v[3] + v[5] * v[7] + v[9] * v[11]);
    const float pz = -(v[2] * v[3] + v[6] * v[7] + v[10] * v[11]);
    if (py <= 0.0f || (px * px + py * py + pz * pz <= 100.0f * 100.0f)) {
        return;
    }

    static uint32_t s_logs = 0;
    if (scn == 2 && s_logs < 8u && (std::fabs(py - 20.0f) > 5.0f || std::fabs(px - 7300.0f) > 50.0f)) {
        ++s_logs;
        std::fprintf(stderr, "[wsr-vr] title-beach-cam cam=0x%08X game=(%.1f,%.1f,%.1f) -> beach=(7300,20,5300)\n",
                     cam, px, py, pz);
    }

    constexpr float kEye[3] = {7300.0f, 20.0f, 5300.0f};
    constexpr float kTarget[3] = {7361.4f, 35.0f, 5222.5f};
    float zx = -0.614f, zy = -0.150f, zz = 0.775f;
    const float zLen = std::sqrt(zx * zx + zy * zy + zz * zz);
    zx /= zLen;
    zy /= zLen;
    zz /= zLen;
    // xAxis = normalize(cross((0, 1, 0), zAxis)) = normalize((zz, 0, -zx))
    float xx = zz, xy = 0.0f, xz = -zx;
    const float xLen = std::sqrt(xx * xx + xz * xz);
    xx /= xLen;
    xz /= xLen;
    // yAxis = cross(zAxis, xAxis)
    const float yx = zy * xz - zz * xy;
    const float yy = zz * xx - zx * xz;
    const float yz = zx * xy - zy * xx;

    const float view[12] = {
        xx, xy, xz, -(xx * kEye[0] + xy * kEye[1] + xz * kEye[2]),
        yx, yy, yz, -(yx * kEye[0] + yy * kEye[1] + yz * kEye[2]),
        zx, zy, zz, -(zx * kEye[0] + zy * kEye[1] + zz * kEye[2]),
    };
    const float inv[12] = {
        xx, yx, zx, kEye[0],
        xy, yy, zy, kEye[1],
        xz, yz, zz, kEye[2],
    };
    for (uint32_t i = 0; i < 12u; ++i) {
        Memory::WriteFloat32(cam + i * 4u, view[i]);
        Memory::WriteFloat32(cam + 0x30u + i * 4u, inv[i]);
    }
    Memory::WriteFloat32(cam + 192u, kEye[0]);
    Memory::WriteFloat32(cam + 196u, kEye[1]);
    Memory::WriteFloat32(cam + 200u, kEye[2]);
    Memory::WriteFloat32(cam + 204u, kTarget[0]);
    Memory::WriteFloat32(cam + 208u, kTarget[1]);
    Memory::WriteFloat32(cam + 212u, kTarget[2]);
    Memory::WriteFloat32(cam + 244u, 0.0f);
    Memory::WriteFloat32(cam + 248u, 1.0f);
    Memory::WriteFloat32(cam + 252u, 0.0f);
}
REGISTER_NATIVE_FUNCTION_AS(0x8024D0E4, WsrRpCameraCalcViewMatrix_8024d0e4, "WsrRpCameraCalcViewMatrix_8024d0e4");

// RPSysBootScene::Calculate (0x802C5C10) and UserDraw (0x802C5B98), verified from vtable
// 0x806BF530 (+0x5C, +0x6C) and func_802C5C10.cpp / func_802C5B98.cpp: skip the Wii Remote
// safety/strap screen on boot by setting mPressed (+112) = 1 and mFrame (+116) >= 1201 so
// Calculate advances to scene 1 as soon as boot/RFL init completes, and UserDraw draws nothing.
extern "C" void WsrBootSceneCalc_802c5c10(CpuContext* ctx) {
    const uint32_t scene = ctx->gpr[3];
    if (scene != 0u && Memory::Contains(scene, 128u)) {
        Memory::Write8(scene + 112u, 1u);
        if (Memory::Read32(scene + 116u) < 1201u) {
            Memory::Write32(scene + 116u, 1201u);
        }
    }
    MKW_GUEST_FUNC(802C5C10)(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x802C5C10, WsrBootSceneCalc_802c5c10, "WsrBootSceneCalc_802c5c10");

extern "C" void WsrBootSceneDraw_802c5b98(CpuContext* /*ctx*/) {
}
REGISTER_NATIVE_FUNCTION_AS(0x802C5B98, WsrBootSceneDraw_802c5b98, "WsrBootSceneDraw_802c5b98");

// The "watch out for people and objects around you" page (layouts 52000..52003_playAdvice, object at r13-0x3430)
// shown while a sport loads, until A is pressed. func_802315E8.cpp runs the wait for a scene load; r3 = scene. It
// shows the page (0x8023ACB4) only for a background load (+0x54 bit 0) in load phase 3 (+0x6C) with byte +0x64 set,
// when the scene before was not a sport (table 0x80665AF0, stride 0x1C, 1 at +4 for scenes 4..17). No other code in
// the scene manager reads that byte. Cleared, the load takes the game's own path without the page.
extern "C" void WsrSceneLoadWait_802315e8(CpuContext* ctx) {
    const uint32_t scene = ctx->gpr[3];
    if (scene != 0u && Memory::Contains(scene, 0x70u) && (Memory::Read32(scene + 0x54u) & 1u) != 0u &&
        Memory::Read32(scene + 0x6Cu) == 3u && Memory::Read8(scene + 0x64u) != 0u) {
        Memory::Write8(scene + 0x64u, 0u);
        std::fprintf(stderr, "[wsr-vr] background scene load without the safety page\n");
    }
    MKW_GUEST_FUNC(802315E8)(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x802315E8, WsrSceneLoadWait_802315e8, "WsrSceneLoadWait_802315e8");

// nw4r::g3d::Camera::SetPerspective (0x80188E60): r3 = Camera*, f1 = fovy (degrees, stored at
// CameraData+172 in func_80188E60), f2 aspect, f3 near, f4 far. Widened only for the camera the
// headset override drives.
extern "C" void WsrG3dCameraSetPerspective_80188e60(CpuContext* ctx) {
    const uint32_t camObj = ctx->gpr[3];
    if (Memory::Contains(camObj, 4u)) {
        float fovy = static_cast<float>(ctx->fpr[1].d);
        if (mkw::vr::WsrVRHeadsetCameraWidenFovy(Memory::Read32(camObj), fovy)) {
            ctx->fpr[1].d = static_cast<double>(fovy);
        }
    }
    MKW_GUEST_FUNC(80188E60)(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x80188E60, WsrG3dCameraSetPerspective_80188e60, "WsrG3dCameraSetPerspective_80188e60");

// RFL::DrawOpaCore (0x80102F28) / RFL::DrawXluCore (0x80103434), MAP.txt; r3 = RFLCharModel*,
// r4 = coordinate data. Reached from RFL::DrawOpa/DrawXlu (0x80102D8C/0x80102D98, via 0x802452A4)
// and directly from 0x8025AD44. Mii heads are drawn here, not as g3d ScnMdl, so the Swordplay body
// hiding (ScnObj draw flags) never reached P1's head; skip the draws the VR policy says are P1's.
extern "C" void WsrRflDrawOpaCore_80102f28(CpuContext* ctx) {
    if (mkw::vr::WsrVRShouldSkipRflHeadDraw(ctx->gpr[3])) {
        return;
    }
    MKW_GUEST_FUNC(80102F28)(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x80102F28, WsrRflDrawOpaCore_80102f28, "WsrRflDrawOpaCore_80102f28");

extern "C" void WsrRflDrawXluCore_80103434(CpuContext* ctx) {
    if (mkw::vr::WsrVRShouldSkipRflHeadDraw(ctx->gpr[3])) {
        return;
    }
    MKW_GUEST_FUNC(80103434)(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x80103434, WsrRflDrawXluCore_80103434, "WsrRflDrawXluCore_80103434");

// (0x80251A58 SetJointVisible wrapper removed 2026-12-12: it never fired for Wuhu Island; see NOTES.md.)

#if defined(__clang__)
#pragma float_control(pop)
#endif

// TEMP diagnostic (user: Miis and Wuhu Island geometry vanish outside the flat camera's view, and
// neither bypass above is reached in Showdown). nw4r::g3d::ScnObj::SetScnObjOption (0x8018C260) and
// ScnLeaf::SetScnObjOption (0x8018C860), MAP.txt; r3 = ScnObj, r4 = option, r5 = value. Options per
// refs/ogws g3d_scnobj.h: 1 DISABLE_GATHER_SCNOBJ, 6 DISABLE_DRAW_OPA, 7 DISABLE_DRAW_XLU, 9 ENABLE_CULLING.
// Both are virtual (no bl callers); LR names the game code that hides or shows an object. Each
// distinct (caller, option, value) is logged once, then at power-of-two counts, in Swordplay only.
namespace {
struct OptionCaller {
    uint32_t lr, option, value, count;
};
std::array<OptionCaller, 128> g_optionCallers{};
uint32_t g_optionCallerCount = 0;

void BowlNoteHallObj(CpuContext* ctx, const char* what, uint32_t obj, uint32_t a, uint32_t b) noexcept;
void CensusModelName(uint32_t obj, char* name, size_t size) noexcept;
int64_t CensusNowMs() noexcept;

void NoteScnObjOption(CpuContext* ctx, const char* which) noexcept {
    if (mkw::vr::WsrVRCurrentSceneId() == 9) {
        BowlNoteHallObj(ctx, which, ctx->gpr[3], ctx->gpr[4], ctx->gpr[5]);
        return;
    }
    if (!mkw::vr::WsrVRCullDiagEnabled()) {
        return;
    }
    const uint32_t option = ctx->gpr[4];
    // All options now (base_1797194021: crowd Miis/protectors/windmill go "gone" = not even updated,
    // which options 1/6/7/9 don't explain).
    if (mkw::vr::WsrVRCurrentSceneId() != 4) {
        return;
    }
    const uint32_t lr = static_cast<uint32_t>(ctx->lr), value = ctx->gpr[5] != 0u ? 1u : 0u;
    OptionCaller* rec = nullptr;
    for (uint32_t i = 0; i < g_optionCallerCount; ++i) {
        auto& c = g_optionCallers[i];
        if (c.lr == lr && c.option == option && c.value == value) {
            rec = &c;
        }
    }
    if (rec == nullptr) {
        if (g_optionCallerCount >= g_optionCallers.size()) {
            return;
        }
        rec = &g_optionCallers[g_optionCallerCount++];
        *rec = OptionCaller{lr, option, value, 0u};
    }
    ++rec->count;
    if ((rec->count & (rec->count - 1u)) != 0u) {
        return;
    }
    const uint32_t obj = ctx->gpr[3];
    char name[40] = "?";
    if (Memory::Contains(obj + 0xE8u, 4u)) {
        const uint32_t resMdl = MemoryInline::FlatRead32(obj + 0xE8u);
        if (Memory::Contains(resMdl, 0x50u) && MemoryInline::FlatRead32(resMdl) == 0x4D444C30u) {
            const int32_t nameOff = static_cast<int32_t>(MemoryInline::FlatRead32(resMdl + 0x48u));
            const uint32_t nameAddr = resMdl + static_cast<uint32_t>(nameOff);
            if (nameOff > 0 && Memory::Contains(nameAddr, sizeof(name))) {
                for (uint32_t i = 0; i + 1 < sizeof(name); ++i) {
                    name[i] = static_cast<char>(MemoryInline::FlatRead8(nameAddr + i));
                    name[i + 1] = 0;
                    if (name[i] == 0) {
                        break;
                    }
                }
            }
        }
    }
    std::fprintf(stderr, "[wsr-vr] scnobj-option %s caller=0x%08X option=%u value=%u count=%u obj=0x%08X name=%s\n",
                 which, lr - 4u, option, value, rec->count, obj, name);
}
} // namespace

namespace {
// TEMP Bowling (scene 9): how the game swaps the hall halves (bwg_field / bwg_field_front, run
// base_1797525830) and whatever else touches hall or lane models: ScnObj/ScnLeaf SetScnObjOption
// (a = option, b = value) and ScnGroup insert/remove (a = group, b = index), with the caller and the game
// camera. Each (caller, what, object, a, b) at power-of-two counts, 200 lines.
void BowlNoteHallObj(CpuContext* ctx, const char* what, uint32_t obj, uint32_t a, uint32_t b) noexcept {
    if (obj == 0u || !Memory::Contains(obj + 0xE8u, 4u)) {
        return;
    }
    char name[40] = "?";
    CensusModelName(obj, name, sizeof(name));
    if (std::strncmp(name, "bwg_field", 9) != 0 && std::strncmp(name, "lane_alpha", 10) != 0) {
        return;
    }
    static std::unordered_map<uint64_t, uint32_t> s_counts;
    static uint32_t s_lines = 0;
    const uint32_t lr = static_cast<uint32_t>(ctx->lr);
    const uint64_t key = (static_cast<uint64_t>(lr) << 32) ^ (static_cast<uint64_t>(obj) << 4) ^
                         (static_cast<uint64_t>(a) << 40) ^ (static_cast<uint64_t>(b != 0u ? 1u : 0u) << 1) ^
                         static_cast<uint64_t>(what[0]);
    const uint32_t n = ++s_counts[key];
    if ((n & (n - 1u)) != 0u || s_lines >= 200u) {
        return;
    }
    ++s_lines;
    float cam[3] = {0.0f, 0.0f, 0.0f};
    mkw::vr::Mtx34 v{};
    if (mkw::vr::MkwVRReadSceneView(v)) {
        cam[0] = -(v[0] * v[3] + v[4] * v[7] + v[8] * v[11]);
        cam[1] = -(v[1] * v[3] + v[5] * v[7] + v[9] * v[11]);
        cam[2] = -(v[2] * v[3] + v[6] * v[7] + v[10] * v[11]);
    }
    std::fprintf(stderr, "[wsr-vr] bwl-hallobj t=%.1fs %s caller=0x%08X obj=0x%08X name=%s a=0x%X b=0x%X n=%u flags=0x%08X "
                         "gameCam=(%.1f,%.1f,%.1f)\n",
                 static_cast<double>(CensusNowMs()) / 1000.0, what, lr - 4u, obj, name, a, b, n,
                 MemoryInline::FlatRead32(obj + 0xCCu), cam[0], cam[1], cam[2]);
}
} // namespace

extern "C" void WsrScnObjSetOption_8018c260(CpuContext* ctx) {
    NoteScnObjOption(ctx, "ScnObj");
    MKW_GUEST_FUNC(8018C260)(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x8018C260, WsrScnObjSetOption_8018c260, "WsrScnObjSetOption_8018c260");

extern "C" void WsrScnLeafSetOption_8018c860(CpuContext* ctx) {
    NoteScnObjOption(ctx, "ScnLeaf");
    MKW_GUEST_FUNC(8018C860)(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x8018C860, WsrScnLeafSetOption_8018c860, "WsrScnLeafSetOption_8018c860");

// TEMP draw census (Swordplay): which g3d models the game updates but doesn't draw, and when.
// "Updated" = visited by ScnMdlSimple::G3dProc (0x8018FCD0) or ScnMdl::G3dProc (0x801930C0) with
// G3DPROC_CALC_WORLD (1, refs/ogws g3d_obj.h); "offered" = G3DPROC_GATHER_SCNOBJ (5) reached it;
// "drawn" = ScnObjGather::Add (0x8018E6D0, r3 = gather, r4 = ScnObj*, r5 opa, r6 xlu) took it.
// All three are reached only indirectly (no bl callers, no _traits.h binding), so the registry
// wrappers below see every call. Every 0.5 s each model's state is re-evaluated over the last
// 0.5 s and changes are logged with the game camera, so objects that stop being drawn as the game
// camera moves are listed by name, address and position.
namespace {
enum class DrawState : uint8_t { Unknown, Drawn, OfferedNotDrawn, NotOffered, Gone };
const char* DrawStateName(DrawState s) noexcept {
    switch (s) {
    case DrawState::Drawn: return "drawn";
    case DrawState::OfferedNotDrawn: return "offered-not-drawn";
    case DrawState::NotOffered: return "not-offered";
    case DrawState::Gone: return "gone";
    default: return "?";
    }
}
struct CensusObj {
    uint32_t obj = 0;
    int64_t lastUpdateMs = -1, lastOfferMs = -1, lastDrawMs = -1;
    DrawState state = DrawState::Unknown;
    uint32_t transitions = 0;
};
std::mutex g_censusMutex;
std::array<CensusObj, 768> g_census{};
uint32_t g_censusCount = 0;
int64_t g_censusLastEvalMs = 0;
int64_t g_censusLastSummaryMs = 0;
uint32_t g_censusLines = 0;
const auto g_censusEpoch = std::chrono::steady_clock::now();

int64_t CensusNowMs() noexcept {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - g_censusEpoch)
        .count();
}

void CensusModelName(uint32_t obj, char* name, size_t size) noexcept {
    std::snprintf(name, size, "?");
    if (!Memory::Contains(obj + 0xE8u, 4u)) {
        return;
    }
    const uint32_t resMdl = MemoryInline::FlatRead32(obj + 0xE8u);
    if (!Memory::Contains(resMdl, 0x50u) || MemoryInline::FlatRead32(resMdl) != 0x4D444C30u) {
        return;
    }
    const int32_t nameOff = static_cast<int32_t>(MemoryInline::FlatRead32(resMdl + 0x48u));
    const uint32_t nameAddr = resMdl + static_cast<uint32_t>(nameOff);
    if (nameOff <= 0 || !Memory::Contains(nameAddr, size)) {
        return;
    }
    for (size_t i = 0; i + 1 < size; ++i) {
        const char ch = static_cast<char>(MemoryInline::FlatRead8(nameAddr + static_cast<uint32_t>(i)));
        name[i] = ch;
        name[i + 1] = 0;
        if (ch == 0) {
            break;
        }
    }
}

CensusObj* CensusFind(uint32_t obj) noexcept {
    for (uint32_t i = 0; i < g_censusCount; ++i) {
        if (g_census[i].obj == obj) {
            return &g_census[i];
        }
    }
    if (g_censusCount >= g_census.size()) {
        return nullptr;
    }
    auto& r = g_census[g_censusCount++];
    r = CensusObj{};
    r.obj = obj;
    return &r;
}

void CensusEvaluate(int64_t now) noexcept {
    if (now - g_censusLastEvalMs < 500) {
        return;
    }
    g_censusLastEvalMs = now;
    float cam[3] = {0.0f, 0.0f, 0.0f}, fwd[3] = {0.0f, 0.0f, 0.0f};
    {
        mkw::vr::Mtx34 v{};
        if (mkw::vr::MkwVRReadSceneView(v)) {
            cam[0] = -(v[0] * v[3] + v[4] * v[7] + v[8] * v[11]);
            cam[1] = -(v[1] * v[3] + v[5] * v[7] + v[9] * v[11]);
            cam[2] = -(v[2] * v[3] + v[6] * v[7] + v[10] * v[11]);
            fwd[0] = -v[8];
            fwd[1] = -v[9];
            fwd[2] = -v[10];
        }
    }
    uint32_t counts[5] = {};
    for (uint32_t i = 0; i < g_censusCount; ++i) {
        auto& r = g_census[i];
        const auto recent = [&](int64_t t) { return t >= 0 && now - t <= 500; };
        DrawState s = DrawState::Gone;
        if (recent(r.lastDrawMs)) {
            s = DrawState::Drawn;
        } else if (recent(r.lastOfferMs)) {
            s = DrawState::OfferedNotDrawn;
        } else if (recent(r.lastUpdateMs)) {
            s = DrawState::NotOffered;
        }
        ++counts[static_cast<int>(s)];
        if (s == r.state) {
            continue;
        }
        const DrawState prev = r.state;
        r.state = s;
        ++r.transitions;
        if (prev == DrawState::Unknown && s == DrawState::Drawn) {
            continue;  // newly seen and drawn: not interesting
        }
        if (g_censusLines >= 3000u || r.transitions > 40u) {
            continue;
        }
        ++g_censusLines;
        char name[40];
        CensusModelName(r.obj, name, sizeof(name));
        float pos[3] = {0.0f, 0.0f, 0.0f};
        if (Memory::Contains(r.obj + 0x3Cu, 48u)) {
            pos[0] = Memory::ReadFloat32(r.obj + 0x3Cu + 12u);
            pos[1] = Memory::ReadFloat32(r.obj + 0x3Cu + 28u);
            pos[2] = Memory::ReadFloat32(r.obj + 0x3Cu + 44u);
        }
        std::fprintf(stderr,
                     "[wsr-vr] draw-census t=%.1fs %s -> %s obj=0x%08X name=%s pos=(%.1f,%.1f,%.1f) "
                     "gameCam=(%.1f,%.1f,%.1f) camFwd=(%.2f,%.2f,%.2f)\n",
                     static_cast<double>(now) / 1000.0, DrawStateName(prev), DrawStateName(s), r.obj, name, pos[0],
                     pos[1], pos[2], cam[0], cam[1], cam[2], fwd[0], fwd[1], fwd[2]);
    }
    if (now - g_censusLastSummaryMs >= 5000 && g_censusLines < 3000u) {
        g_censusLastSummaryMs = now;
        ++g_censusLines;
        std::fprintf(stderr,
                     "[wsr-vr] draw-census summary t=%.1fs models=%u drawn=%u offered-not-drawn=%u not-offered=%u "
                     "gone=%u gameCam=(%.1f,%.1f,%.1f) camFwd=(%.2f,%.2f,%.2f)\n",
                     static_cast<double>(now) / 1000.0, g_censusCount, counts[1], counts[2], counts[3], counts[4],
                     cam[0], cam[1], cam[2], fwd[0], fwd[1], fwd[2]);
    }
}

void CensusNote(uint32_t obj, int kind) noexcept {
    if (obj == 0u || mkw::vr::WsrVRCurrentSceneId() != 4) {
        return;
    }
    const int64_t now = CensusNowMs();
    std::lock_guard<std::mutex> lock(g_censusMutex);
    if (CensusObj* r = CensusFind(obj)) {
        if (kind == 0) {
            r->lastUpdateMs = now;
        } else if (kind == 1) {
            r->lastOfferMs = now;
        } else {
            r->lastDrawMs = now;
        }
    }
    CensusEvaluate(now);
}

// Bowling hall: both halves in first-person. The RP per-frame draw list (run base_1797526866, bwl-hallobj):
// game code queues each RP model it wants drawn this frame through the entry function 0x8024E374
// (often inlined: if the byte at r13-13124 is zero, append r3 to the list, head at r13-13156, tail at
// r13-13152, next pointer at model +36, then set model +8 bit 1), and 0x80252924 drains it, inserting each
// model into its scene's ScnGroup (0x802567C4 -> ScnGroup::Insert 0x8018D450 from 0x80256830). Bowling
// queues bwg_field_front + bwg_field_pin + lane_alpha* while its camera looks down the lane and bwg_field
// while it faces back. Before the drain, while first-person, this appends whichever hall models the game
// left out this frame, exactly as 0x8024E374 does: bwg_field, bwg_field_front and bwg_field_pin always once
// seen; lane_alpha / lane_alpha_etc only if the game queued them in the last 30 s (one lane_alpha_etc,
// the player's lane, is never queued: lane_alpha replaces it). Shapes the halves share are skipped at
// draw time by BowlHallDrawPre.
struct BowlHallRp {
    uint32_t model = 0;
    uint8_t kind = 0;  // 1 = bwg_field / bwg_field_front / bwg_field_pin, 2 = lane_alpha*, 3 = bwg_pin_*
    bool queuedNow = false;
    bool withFront = false;  // pins: queued in the last frame the game queued bwg_field_front
    int64_t lastQueuedMs = 0;
    char name[20] = {};
};
std::array<BowlHallRp, 64> g_bowlHallRp{};
bool g_bowlHallRpValid = false;

uint8_t BowlHallKind(const char* name) noexcept {
    if (std::strcmp(name, "bwg_field") == 0 || std::strcmp(name, "bwg_field_front") == 0 ||
        std::strcmp(name, "bwg_field_pin") == 0) {
        return 1;
    }
    if (std::strcmp(name, "lane_alpha") == 0 || std::strcmp(name, "lane_alpha_etc") == 0) {
        return 2;
    }
    if (std::strncmp(name, "bwg_pin_", 8) == 0) {
        return 3;
    }
    return 0;
}

void BowlHallQueueFill(CpuContext* ctx) noexcept {
    if (mkw::vr::WsrVRCurrentSceneId() != 9) {
        if (g_bowlHallRpValid) {
            g_bowlHallRpValid = false;
            for (auto& h : g_bowlHallRp) {
                h = BowlHallRp{};
            }
        }
        return;
    }
    g_bowlHallRpValid = true;
    const uint32_t sda = ctx->gpr[13];
    const uint32_t headAddr = sda - 13156u, tailAddr = sda - 13152u, enableAddr = sda - 13124u;
    if (!Memory::Contains(headAddr, 8u) || !Memory::Contains(enableAddr, 1u)) {
        return;
    }
    const int64_t now = CensusNowMs();
    for (auto& h : g_bowlHallRp) {
        h.queuedNow = false;
    }
    const uint32_t tail = MemoryInline::FlatRead32(tailAddr);
    uint32_t m = tail != 0u ? MemoryInline::FlatRead32(headAddr) : 0u;
    for (uint32_t steps = 0; m != 0u && steps < 1024u && Memory::Contains(m + 68u, 4u); ++steps) {
        const uint32_t info = MemoryInline::FlatRead32(m + 68u);
        const uint32_t obj = Memory::Contains(info, 4u) ? MemoryInline::FlatRead32(info) : 0u;
        char name[40] = "?";
        if (obj != 0u) {
            CensusModelName(obj, name, sizeof(name));
        }
        const uint8_t kind = BowlHallKind(name);
        if (kind != 0u) {
            BowlHallRp* slot = nullptr;
            for (auto& h : g_bowlHallRp) {
                if (h.model == m) {
                    slot = &h;
                    break;
                }
                if (h.model == 0u && slot == nullptr) {
                    slot = &h;
                }
            }
            if (slot != nullptr) {
                if (slot->model != m) {
                    *slot = BowlHallRp{};
                    slot->model = m;
                    slot->kind = kind;
                    std::snprintf(slot->name, sizeof(slot->name), "%s", name);
                }
                slot->queuedNow = true;
                slot->lastQueuedMs = now;
            }
        }
        if (m == tail) {
            break;
        }
        m = MemoryInline::FlatRead32(m + 36u);
    }
    if (!mkw::vr::WsrVRBowlFirstPersonActive() || mkw::vr::MkwVRObjectCullingEnabled() ||
        MemoryInline::FlatRead8(enableAddr) != 0u) {
        // 0x8024E374 returns without queuing when this byte is non-zero (0x8033AFA8 sets it for catch-up ticks and
        // clears it for the last one). It was tested the wrong way round here until 2026-12-22, so nothing was added.
        return;
    }
    // The player's pins (user, 2026-12-22: "My lane's pins sometimes become invisible"): run base_1797979711 drew them
    // only on frames with bwg_field_front. When the game leaves the front half out, queue the last pins it queued with it.
    bool frontQueued = false;
    for (const auto& h : g_bowlHallRp) {
        frontQueued = frontQueued || (h.queuedNow && std::strcmp(h.name, "bwg_field_front") == 0);
    }
    if (frontQueued) {
        for (auto& h : g_bowlHallRp) {
            h.withFront = h.kind == 3u && h.queuedNow;
        }
    }
    static uint32_t s_lines = 0;
    static uint64_t s_added = 0;
    static int64_t s_statMs = 0;
    for (auto& h : g_bowlHallRp) {
        if (h.model == 0u || h.queuedNow || !Memory::Contains(h.model, 0x48u)) {
            continue;
        }
        if (h.kind == 2u) {
            // The game picks lane_alpha or lane_alpha_etc per lane (WsrBowlHallDraw_804d269c makes it do so every
            // frame). Adding the one it left out drew both on the same lane.
            continue;
        }
        if (h.kind == 3u) {
            const uint32_t info = MemoryInline::FlatRead32(h.model + 68u);
            char pinName[40] = "?";
            if (!frontQueued && h.withFront && Memory::Contains(info, 4u)) {
                CensusModelName(MemoryInline::FlatRead32(info), pinName, sizeof(pinName));
            }
            if (std::strncmp(pinName, "bwg_pin_", 8) != 0) {
                continue;
            }
        }
        // 0x8024E374, natively.
        const uint32_t t = MemoryInline::FlatRead32(tailAddr);
        if (t != 0u) {
            MemoryInline::FlatWrite32(t + 36u, h.model);
        } else {
            MemoryInline::FlatWrite32(headAddr, h.model);
        }
        MemoryInline::FlatWrite32(tailAddr, h.model);
        MemoryInline::FlatWrite16(h.model + 8u, static_cast<uint16_t>(MemoryInline::FlatRead16(h.model + 8u) | 2u));
        h.queuedNow = true;
        ++s_added;
        if (s_lines < 20u) {
            ++s_lines;
            std::fprintf(stderr, "[wsr-vr] bwl-hall queue + %s rp=0x%08X (game left it out this frame)\n", h.name,
                         h.model);
        }
    }
    if (now - s_statMs >= 10000 && s_added != 0u) {
        s_statMs = now;
        std::fprintf(stderr, "[wsr-vr] bwl-hall queue added=%llu\n", static_cast<unsigned long long>(s_added));
    }
}

// TEMP proc-caller chain (base_1797199035: the island variants, crowd avaC1, windmill, bird and hawk
// are never inserted by the per-frame RP draw list 0x80252924 -> 0x802567C4, so a parent forwards
// G3dProc to them). Logs each distinct (model name, task, direct LR, 3 backchain LRs) once.
// Backchain per PPC EABI: the caller's frame is *(r1), its saved LR at frame + 4 (the frame of the
// function that called the caller); verified in the func_8024E174 prologue
// (stores r1 at r1 - 16, then the LR at new r1 + 20 = old r1 + 4).
struct ProcChainRec {
    uint32_t key[6];
};
std::array<ProcChainRec, 400> g_procChains{};
uint32_t g_procChainCount = 0;

void NoteProcChain(CpuContext* ctx, uint32_t task) noexcept {
    if (mkw::vr::WsrVRCurrentSceneId() != 4 || (task != 1u && task != 5u)) {
        return;
    }
    char name[40];
    CensusModelName(ctx->gpr[3], name, sizeof(name));
    uint32_t nameHash = 2166136261u;
    for (const char* c = name; *c; ++c) {
        nameHash = (nameHash ^ static_cast<uint8_t>(*c)) * 16777619u;
    }
    uint32_t chain[4] = {static_cast<uint32_t>(ctx->lr), 0u, 0u, 0u};
    uint32_t sp = ctx->gpr[1];
    for (int i = 1; i < 4; ++i) {
        if (!Memory::Contains(sp, 4u)) {
            break;
        }
        sp = MemoryInline::FlatRead32(sp);
        if (!Memory::Contains(sp + 4u, 4u)) {
            break;
        }
        chain[i] = MemoryInline::FlatRead32(sp + 4u);
    }
    const ProcChainRec rec{{nameHash, task, chain[0], chain[1], chain[2], chain[3]}};
    for (uint32_t i = 0; i < g_procChainCount; ++i) {
        if (std::memcmp(g_procChains[i].key, rec.key, sizeof(rec.key)) == 0) {
            return;
        }
    }
    if (g_procChainCount >= g_procChains.size()) {
        return;
    }
    g_procChains[g_procChainCount++] = rec;
    std::fprintf(stderr, "[wsr-vr] proc-chain name=%s obj=0x%08X task=%u lr=0x%08X 0x%08X 0x%08X 0x%08X\n", name,
                 ctx->gpr[3], task, chain[0] - 4u, chain[1] - 4u, chain[2] - 4u, chain[3] - 4u);
}

// TEMP Showdown enemy watch (always on in Swordplay): which WS2_avaA4 enemy models stop being
// updated (G3dProc task 1, CALC_WORLD) or stop being gathered for drawing (task 5) when the player
// walks ahead of the game's wave. Each enemy is its own ScnMdl, so per-object state is meaningful.
// Logs `[wsr-vr] enemy-watch` on each state change, with the enemy's world position, the game camera
// and their distance, plus a count summary every 5 s. Capped at 1500 lines.
struct EnemyWatchObj {
    uint32_t obj = 0;
    int64_t lastCalcMs = -1, lastGatherMs = -1;
    int state = -1; // 0 gone, 1 updated only, 2 gathered
};
std::mutex g_enemyWatchMutex;
std::array<EnemyWatchObj, 96> g_enemyWatch{};
uint32_t g_enemyWatchCount = 0;
int64_t g_enemyWatchEvalMs = 0;
int64_t g_enemyWatchSummaryMs = 0;
uint32_t g_enemyWatchLines = 0;

bool IsShowdownEnemyModel(uint32_t obj) noexcept {
    char name[16];
    CensusModelName(obj, name, sizeof(name));
    return std::strcmp(name, "WS2_avaA4") == 0;
}

void EnemyWatchEvaluate(int64_t now) noexcept {
    if (now - g_enemyWatchEvalMs < 250) {
        return;
    }
    g_enemyWatchEvalMs = now;
    float cam[3] = {0.0f, 0.0f, 0.0f};
    {
        mkw::vr::Mtx34 v{};
        if (mkw::vr::MkwVRReadSceneView(v)) {
            cam[0] = -(v[0] * v[3] + v[4] * v[7] + v[8] * v[11]);
            cam[1] = -(v[1] * v[3] + v[5] * v[7] + v[9] * v[11]);
            cam[2] = -(v[2] * v[3] + v[6] * v[7] + v[10] * v[11]);
        }
    }
    static const char* kNames[] = {"gone", "updated-only", "gathered"};
    uint32_t counts[3] = {};
    for (uint32_t i = 0; i < g_enemyWatchCount; ++i) {
        auto& e = g_enemyWatch[i];
        int s = 0;
        if (e.lastGatherMs >= 0 && now - e.lastGatherMs <= 250) {
            s = 2;
        } else if (e.lastCalcMs >= 0 && now - e.lastCalcMs <= 250) {
            s = 1;
        }
        ++counts[s];
        if (s == e.state) {
            continue;
        }
        const int prev = e.state;
        e.state = s;
        if (g_enemyWatchLines >= 1500u) {
            continue;
        }
        ++g_enemyWatchLines;
        float pos[3] = {0.0f, 0.0f, 0.0f};
        if (Memory::Contains(e.obj + 0x3Cu, 48u)) {
            pos[0] = Memory::ReadFloat32(e.obj + 0x3Cu + 12u);
            pos[1] = Memory::ReadFloat32(e.obj + 0x3Cu + 28u);
            pos[2] = Memory::ReadFloat32(e.obj + 0x3Cu + 44u);
        }
        const float dx = pos[0] - cam[0], dy = pos[1] - cam[1], dz = pos[2] - cam[2];
        std::fprintf(stderr,
                     "[wsr-vr] enemy-watch t=%.1fs obj=0x%08X %s -> %s pos=(%.1f,%.1f,%.1f) gameCam=(%.1f,%.1f,%.1f) "
                     "dist=%.1f\n",
                     static_cast<double>(now) / 1000.0, e.obj, prev < 0 ? "new" : kNames[prev], kNames[s], pos[0],
                     pos[1], pos[2], cam[0], cam[1], cam[2], std::sqrt(dx * dx + dy * dy + dz * dz));
    }
    if (now - g_enemyWatchSummaryMs >= 5000 && g_enemyWatchCount != 0u && g_enemyWatchLines < 1500u) {
        g_enemyWatchSummaryMs = now;
        ++g_enemyWatchLines;
        std::fprintf(stderr,
                     "[wsr-vr] enemy-watch summary t=%.1fs enemies=%u gathered=%u updated-only=%u gone=%u "
                     "gameCam=(%.1f,%.1f,%.1f)\n",
                     static_cast<double>(now) / 1000.0, g_enemyWatchCount, counts[2], counts[1], counts[0], cam[0],
                     cam[1], cam[2]);
    }
}

void EnemyWatchNote(uint32_t obj, uint32_t task) noexcept {
    if ((task != 1u && task != 5u) || obj == 0u || mkw::vr::WsrVRCurrentSceneId() != 4) {
        return;
    }
    const int64_t now = CensusNowMs();
    std::lock_guard<std::mutex> lock(g_enemyWatchMutex);
    EnemyWatchObj* found = nullptr;
    for (uint32_t i = 0; i < g_enemyWatchCount; ++i) {
        if (g_enemyWatch[i].obj == obj) {
            found = &g_enemyWatch[i];
            break;
        }
    }
    if (found == nullptr && g_enemyWatchCount < g_enemyWatch.size() && IsShowdownEnemyModel(obj)) {
        found = &g_enemyWatch[g_enemyWatchCount++];
        *found = EnemyWatchObj{};
        found->obj = obj;
    }
    if (found != nullptr) {
        (task == 1u ? found->lastCalcMs : found->lastGatherMs) = now;
    }
    EnemyWatchEvaluate(now);
}

void CensusNoteProc(CpuContext* ctx) noexcept {
    EnemyWatchNote(ctx->gpr[3], ctx->gpr[4]);
    if (!mkw::vr::WsrVRCullDiagEnabled()) {
        return;
    }
    const uint32_t task = ctx->gpr[4];
    NoteProcChain(ctx, task);
    if (task == 1u) {
        CensusNote(ctx->gpr[3], 0);
    } else if (task == 5u) {
        CensusNote(ctx->gpr[3], 1);
    }
}
} // namespace

namespace {
void ResNodeVisCheck(uint32_t obj, uint32_t task) noexcept;
// Draw-time probe and fix for environment models (defined after the shape census below).
struct EnvDrawRestore {
    uint32_t addr;
    uint32_t value;  // value before the fix
    uint32_t forced; // value the fix wrote
    uint8_t width;   // 1 or 4 bytes
};
void EnvDrawPre(uint32_t obj, uint32_t task, bool scnMdl, std::vector<EnvDrawRestore>& restore) noexcept;
void EnvDrawPost(const std::vector<EnvDrawRestore>& restore) noexcept;
void BowlDrawProbe(uint32_t obj, uint32_t task, bool scnMdl) noexcept;
void PngDrawProbe(uint32_t obj, uint32_t task, bool scnMdl) noexcept;
bool PngSkipWipeDraw(uint32_t obj, uint32_t task, bool scnMdl) noexcept;
void BowlHallDrawPre(uint32_t obj, uint32_t task, std::vector<EnvDrawRestore>& restore) noexcept;
} // namespace

extern "C" void WsrScnMdlSimpleG3dProc_8018fcd0(CpuContext* ctx) {
    CensusNoteProc(ctx);
    ResNodeVisCheck(ctx->gpr[3], ctx->gpr[4]);
    mkw::vr::WsrVRShapeCensusRegister(ctx->gpr[3]);
    mkw::vr::WsrVRStartGuestProfiler();
    std::vector<EnvDrawRestore> restore;
    BowlDrawProbe(ctx->gpr[3], ctx->gpr[4], false);
    PngDrawProbe(ctx->gpr[3], ctx->gpr[4], false);
    if (PngSkipWipeDraw(ctx->gpr[3], ctx->gpr[4], false)) {
        return;
    }
    BowlHallDrawPre(ctx->gpr[3], ctx->gpr[4], restore);
    EnvDrawPre(ctx->gpr[3], ctx->gpr[4], false, restore);
    if (ctx->gpr[4] == 4u && mkw::vr::WsrVRCurrentSceneId() == 17) {
        mkw::vr::WsrVROmkKeepArms(ctx->gpr[3]);
    } else if (ctx->gpr[4] == 4u && mkw::vr::WsrVRCurrentSceneId() == 12) {
        mkw::vr::WsrVRWkbPoseModel(ctx->gpr[3]);
    } else if (ctx->gpr[4] == 4u) {
        mkw::vr::WsrVRVehPoseModel(ctx->gpr[3]);
    }
    MKW_GUEST_FUNC(8018FCD0)(ctx);
    EnvDrawPost(restore);
}
REGISTER_NATIVE_FUNCTION_AS(0x8018FCD0, WsrScnMdlSimpleG3dProc_8018fcd0, "WsrScnMdlSimpleG3dProc_8018fcd0");

namespace {
void ScnMdlVisBufferCheck(uint32_t obj, uint32_t task) noexcept;
} // namespace

extern "C" void WsrScnMdlG3dProc_801930c0(CpuContext* ctx) {
    CensusNoteProc(ctx);
    ScnMdlVisBufferCheck(ctx->gpr[3], ctx->gpr[4]);
    ResNodeVisCheck(ctx->gpr[3], ctx->gpr[4]);
    mkw::vr::WsrVRShapeCensusRegister(ctx->gpr[3]);
    std::vector<EnvDrawRestore> restore;
    BowlDrawProbe(ctx->gpr[3], ctx->gpr[4], true);
    PngDrawProbe(ctx->gpr[3], ctx->gpr[4], true);
    if (PngSkipWipeDraw(ctx->gpr[3], ctx->gpr[4], true)) {
        return;
    }
    BowlHallDrawPre(ctx->gpr[3], ctx->gpr[4], restore);
    EnvDrawPre(ctx->gpr[3], ctx->gpr[4], true, restore);
    if (ctx->gpr[4] == 4u && mkw::vr::WsrVRCurrentSceneId() == 17) {
        mkw::vr::WsrVROmkKeepArms(ctx->gpr[3]);
    } else if (ctx->gpr[4] == 4u && mkw::vr::WsrVRCurrentSceneId() == 12) {
        mkw::vr::WsrVRWkbPoseModel(ctx->gpr[3]);
    } else if (ctx->gpr[4] == 4u) {
        mkw::vr::WsrVRVehPoseModel(ctx->gpr[3]);
    }
    MKW_GUEST_FUNC(801930C0)(ctx);
    EnvDrawPost(restore);
}
REGISTER_NATIVE_FUNCTION_AS(0x801930C0, WsrScnMdlG3dProc_801930c0, "WsrScnMdlG3dProc_801930c0");

// Sphere-in-frustum test (func_80372F38: view r3, centre r4, radius f1; returns 1 when visible). Bowling's pin sets
// (0x804D02D8) give every pin outside the game camera's frustum an all-zero matrix, so the set is drawn without it:
// the player's pins vanished in the eyes whenever the game camera looked away, as while the pins reset.
extern "C" void WsrSphereInFrustum_80372f38(CpuContext* ctx) {
    if (mkw::vr::WsrVRBowlFirstPersonActive() && !mkw::vr::MkwVRObjectCullingEnabled()) {
        ctx->gpr[3] = 1u;
        return;
    }
    MKW_GUEST_FUNC(80372F38)(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x80372F38, WsrSphereInFrustum_80372f38, "WsrSphereInFrustum_80372f38");

// Update of the player's ten-pin set (func_804D0894, vtable 0x806DF0E0; r3 = set: +8 pins, +0xC floor reflection,
// +0x10 second copy of the pins). While the strength at *(r13-0x27D8)+0x50 is above 0 (0x804C4B7C, inlined there), from
// the pin reset to the throw, it queues the second copy instead of +8. That copy sits in another scene group
// (0x80D050C0, the hall is in 0x80CFAAE0) and the user could not see it in the eyes (2026-12-22, run base_1797986615:
// "pins still invisible"). With +0x10 empty during the call the game's own code queues +8 every frame.
// TEMP bwl-pinrest (user, 2026-12-24: "the pins still jitter"): how far the ten pins of a set move from one game frame
// to the next in the game's own data (matrices of 0x60 bytes from set+0x14, written by 0x804D02D8).
static void BowlPinRestDiag(uint32_t set) {
    struct Rec {
        uint32_t set = 0, frames = 0, moved = 0, pins = 0;
        std::array<std::array<float, 12>, 10> pose{};
        float maxPos = 0.0f, maxRot = 0.0f;
    };
    static std::array<Rec, 8> s_recs{};
    if (!Memory::Contains(set, 0x3DCu)) {
        return;
    }
    for (auto& r : s_recs) {
        if (r.set != 0u && r.set != set) {
            continue;
        }
        const bool first = r.set == 0u;
        r.set = set;
        bool any = false;
        r.pins = 0;
        for (uint32_t i = 0; i < 10u; ++i) {
            std::array<float, 12> m{};
            for (uint32_t k = 0; k < 12u; ++k) {
                m[k] = MemoryInline::FlatReadFloat32(set + 0x14u + i * 0x60u + k * 4u);
            }
            const auto& p = r.pose[i];
            const auto shown = [](const std::array<float, 12>& a) { return a[0] != 0.0f || a[1] != 0.0f || a[2] != 0.0f; };
            r.pins += shown(m) ? 1u : 0u;
            if (!first && shown(m) && shown(p)) {
                const float pos = std::sqrt((m[3] - p[3]) * (m[3] - p[3]) + (m[7] - p[7]) * (m[7] - p[7]) +
                                            (m[11] - p[11]) * (m[11] - p[11]));
                float rot = 0.0f;
                for (const uint32_t k : {0u, 1u, 2u, 4u, 5u, 6u, 8u, 9u, 10u}) {
                    rot = std::max(rot, std::fabs(m[k] - p[k]));
                }
                if (pos < 0.2f && rot < 0.1f) {  // a falling pin is not at rest
                    any = any || pos > 0.001f || rot > 0.0005f;
                    r.maxPos = std::max(r.maxPos, pos);
                    r.maxRot = std::max(r.maxRot, rot);
                }
            }
            r.pose[i] = m;
        }
        r.moved += any ? 1u : 0u;
        if (++r.frames >= 300u) {
            static uint32_t s_lines = 0;
            if (s_lines < 400u) {
                ++s_lines;
                std::fprintf(stderr,
                             "[wsr-vr] bwl-pinrest set=0x%08X pins=%u moved in %u of 300 frames, max %.3f mm, %.3f deg "
                             "pin0=(%.4f,%.4f,%.4f)\n",
                             set, r.pins, r.moved, r.maxPos * 100.0f, r.maxRot * 57.3f, r.pose[0][3], r.pose[0][7],
                             r.pose[0][11]);
            }
            r.frames = r.moved = 0;
            r.maxPos = r.maxRot = 0.0f;
        }
        return;
    }
}

extern "C" void WsrBowlPinSetUpdate_804d0894(CpuContext* ctx) {
    const uint32_t set = ctx->gpr[3];
    BowlPinRestDiag(set);
    uint32_t second = 0u;
    if (mkw::vr::WsrVRBowlFirstPersonActive() && Memory::Contains(set, 0x3DCu)) {
        second = Memory::Read32(set + 0x10u);
        Memory::Write32(set + 0x10u, 0u);
        static uint32_t s_lines = 0u;
        if (second != 0u && s_lines < 2u) {
            ++s_lines;
            std::fprintf(stderr, "[wsr-vr] bwl-pinset 0x%08X keeps its main pins (second copy 0x%08X left out)\n", set, second);
        }
    }
    MKW_GUEST_FUNC(804D0894)(ctx);
    if (second != 0u) {
        Memory::Write32(set + 0x10u, second);
    }
}
REGISTER_NATIVE_FUNCTION_AS(0x804D0894, WsrBowlPinSetUpdate_804d0894, "WsrBowlPinSetUpdate_804d0894");

// Bowling, things behind the player (user, 2026-12-22: "The miis behind the player are not present all the time.
// Also, theres a weird flicker on the things behind the player"). 0x804F323C(scene, hide) runs with hide = 1 while the
// game camera looks down the lane: it clears the byte at r13-10144 (0x804D4B44 then skips every spectator in state 0,
// sitting idle), the shown byte +0x30 of the waiting players and +0x9C of the walking Miis, and sets the hall mask +0x4C
// to 5 (models +0x2C: bit 0 bwg_field_front, bit 2 bwg_field_pin) instead of 8 (bit 3 bwg_field). In first person the
// four draw methods below run as if nothing were hidden, so the game poses and queues everything itself each frame.
// The bytes are put back afterwards.
namespace {
bool BowlShowBehind() noexcept {
    return mkw::vr::WsrVRBowlFirstPersonActive() && !mkw::vr::MkwVRObjectCullingEnabled();
}

// TEMP bwl-behind: how often the game wanted each kind hidden, every 10 s, 60 lines.
struct BowlBehindStats {
    uint32_t hall = 0, hallHalf = 0, spectators = 0, spectatorsHidden = 0;
    uint32_t waiting = 0, waitingShown = 0, walkers = 0, walkersShown = 0, swaps = 0;
    uint32_t lastMask = 0xFFFFFFFFu, lines = 0;
    int64_t lastMs = 0;
} g_bowlBehind;

// ScnObj of an RP model (0x80251E40: *(*(model + 0x44)) unless the model has flag 8, which asks its vtable instead).
uint32_t BowlModelScnObj(uint32_t model) noexcept {
    if (!Memory::Contains(model, 0x4Cu) || (Memory::Read16(model + 8u) & 8u) != 0u) {
        return 0u;
    }
    const uint32_t info = Memory::Read32(model + 0x44u);
    const uint32_t obj = Memory::Contains(info, 4u) ? Memory::Read32(info) : 0u;
    return Memory::Contains(obj, 0xE8u) ? obj : 0u;
}
} // namespace

// Bowling display (func_804C809C, called from the scene update 0x804F5888; r3 = display). In 100-pin (+0x1F4 set, pin set
// +0x14) it draws the pins only while +0x1F9 is set, and 0x804F323C clears that whenever the game camera faces the
// bowler, as at the start of a turn: all 100 pins were gone from the eyes (user, 2026-12-22: "Sometimes pins disappear in
// 100 pin"; run base_1797990972 `pins=0`). 10-pin (+0x1F5, lane pin sets from +0x18) goes through the same gate, so the
// pins of every lane went while the scorecard camera (5.5,4.2,1.0) showed the bowler (user, 2026-12-23; run
// base_1798014575). In first person both are always drawn.
extern "C" void WsrBowlDisplay_804c809c(CpuContext* ctx) {
    const uint32_t disp = ctx->gpr[3];
    const bool force = BowlShowBehind() && Memory::Contains(disp, 0x210u) && Memory::Read8(disp + 0x1F9u) == 0u &&
                       ((Memory::Read8(disp + 0x1F4u) != 0u && Memory::Read32(disp + 0x14u) != 0u) ||
                        (Memory::Read8(disp + 0x1F5u) != 0u && Memory::Read32(disp + 0x18u) != 0u));
    if (force) {
        static uint32_t s_lines = 0u;
        if (s_lines < 3u) {
            ++s_lines;
            std::fprintf(stderr, "[wsr-vr] bwl-pins drawn although the game left them out (100-pin %u, pins enabled %u)\n",
                         Memory::Read8(disp + 0x1F4u), Memory::Read8(disp + 0x1ECu));
        }
        Memory::Write8(disp + 0x1F9u, 1u);
    }
    MKW_GUEST_FUNC(804C809C)(ctx);
    if (force) {
        Memory::Write8(disp + 0x1F9u, 0u);
    }
}
REGISTER_NATIVE_FUNCTION_AS(0x804C809C, WsrBowlDisplay_804c809c, "WsrBowlDisplay_804c809c");

// Hall draw (func_804D269C, vtable 0x806DF1F8 +0x10; r3 = hall).
extern "C" void WsrBowlHallDraw_804d269c(CpuContext* ctx) {
    const uint32_t hall = ctx->gpr[3];
    if (!BowlShowBehind() || !Memory::Contains(hall, 0x60u)) {
        MKW_GUEST_FUNC(804D269C)(ctx);
        return;
    }
    const uint32_t mask = Memory::Read32(hall + 0x4Cu);
    auto& st = g_bowlBehind;
    ++st.hall;
    st.hallHalf += (mask & 0xDu) != 0xDu ? 1u : 0u;
    st.swaps += st.lastMask != mask ? 1u : 0u;
    st.lastMask = mask;
    // Flicker behind the player (run base_1797989173): bwg_field_front's opaque list has z_clear (polygon398, Z compare
    // ALWAYS, a box round the whole hall), which wipes the depth after the floor reflections. The game gives both halves
    // priority 2 (0x804C8F88 / 0x804C8FA0) as it never draws both. Same position, so the sort (0x8018F130: priority
    // ScnObj +0xD0, then view z) was a tie, and on frames where bwg_field came first the wipe removed its depth: things
    // behind it, and our side walls, showed through. bwg_field now sorts after the front half: RP model +3 (opaque) and
    // +4 (translucent) go from 2 to 3 and 0x80251E40's sum (layer base + these) in ScnObj +0xD0 / +0xD1 goes up by one.
    // Everything else in the hall has 0, 1 (reflections), 8 (default, 0x8024E6FC) or 15 (balls).
    const uint32_t field = Memory::Read32(hall + 0x2Cu + 3u * 4u);
    const uint32_t obj = BowlModelScnObj(field);
    if (obj != 0u && Memory::Read8(field + 3u) == 2u) {
        const uint32_t frontObj = BowlModelScnObj(Memory::Read32(hall + 0x2Cu));
        const uint8_t opa = Memory::Read8(obj + 0xD0u), xlu = Memory::Read8(obj + 0xD1u);
        Memory::Write8(field + 3u, 3u);
        Memory::Write8(field + 4u, 3u);
        Memory::Write8(obj + 0xD0u, static_cast<uint8_t>(opa + 1u));
        Memory::Write8(obj + 0xD1u, static_cast<uint8_t>(xlu + 1u));
        char name[40];
        CensusModelName(obj, name, sizeof(name));
        std::fprintf(stderr, "[wsr-vr] bwl-behind %s obj=0x%08X priority opaque %u -> %u, translucent %u -> %u (front %u/%u)\n",
                     name, obj, opa, opa + 1u, xlu, xlu + 1u, frontObj ? Memory::Read8(frontObj + 0xD0u) : 0u,
                     frontObj ? Memory::Read8(frontObj + 0xD1u) : 0u);
    }
    Memory::Write32(hall + 0x4Cu, mask | 0xDu);
    MKW_GUEST_FUNC(804D269C)(ctx);
    Memory::Write32(hall + 0x4Cu, mask);
    const int64_t now = CensusNowMs();
    if (now - st.lastMs >= 10000 && st.lines < 60u) {
        st.lastMs = now;
        ++st.lines;
        std::fprintf(stderr,
                     "[wsr-vr] bwl-behind hall=%u (half %u, swaps %u) spectators=%u (game hid idle %u) waiting=%u "
                     "(shown by us %u) walkers=%u (shown by us %u)\n",
                     st.hall, st.hallHalf, st.swaps, st.spectators, st.spectatorsHidden, st.waiting, st.waitingShown,
                     st.walkers, st.walkersShown);
    }
}
REGISTER_NATIVE_FUNCTION_AS(0x804D269C, WsrBowlHallDraw_804d269c, "WsrBowlHallDraw_804d269c");

// Seated spectator draw (func_804D4B44, vtable 0x806DF2A8 +0x10).
extern "C" void WsrBowlSpectatorDraw_804d4b44(CpuContext* ctx) {
    const uint32_t flag = ctx->gpr[13] - 10144u;
    if (!BowlShowBehind() || !Memory::Contains(flag, 1u)) {
        MKW_GUEST_FUNC(804D4B44)(ctx);
        return;
    }
    const uint8_t shown = Memory::Read8(flag);
    ++g_bowlBehind.spectators;
    g_bowlBehind.spectatorsHidden += shown == 0u ? 1u : 0u;
    Memory::Write8(flag, 1u);
    MKW_GUEST_FUNC(804D4B44)(ctx);
    Memory::Write8(flag, shown);
}
REGISTER_NATIVE_FUNCTION_AS(0x804D4B44, WsrBowlSpectatorDraw_804d4b44, "WsrBowlSpectatorDraw_804d4b44");

// Waiting player draw (func_804D68F8, vtable 0x806DF2E8 +0x10). 0x804F323C shows each one except the current bowler
// and the next; while it hides them all, the last such choice per Mii is used.
extern "C" void WsrBowlWaitingDraw_804d68f8(CpuContext* ctx) {
    const uint32_t mii = ctx->gpr[3];
    const uint32_t flag = ctx->gpr[13] - 10144u;
    if (mkw::vr::WsrVRCurrentSceneId() != 9 || !Memory::Contains(mii, 0x8Cu) || !Memory::Contains(flag, 1u)) {
        MKW_GUEST_FUNC(804D68F8)(ctx);
        return;
    }
    static std::array<uint32_t, 4> s_mii{};
    static std::array<uint8_t, 4> s_shown{};
    const uint32_t slot = Memory::Read32(mii + 0x84u) & 3u; // its index (0..3), the row of the seat table 0x807D4238
    const uint8_t now = Memory::Read8(mii + 0x30u);
    if (s_mii[slot] != mii) {
        s_mii[slot] = mii;
        s_shown[slot] = 0u;
    }
    if (Memory::Read8(flag) != 0u) {
        s_shown[slot] = now;
    }
    const bool force = BowlShowBehind() && now == 0u && s_shown[slot] != 0u;
    ++g_bowlBehind.waiting;
    if (force) {
        ++g_bowlBehind.waitingShown;
        Memory::Write8(mii + 0x30u, 1u);
    }
    MKW_GUEST_FUNC(804D68F8)(ctx);
    if (force) {
        Memory::Write8(mii + 0x30u, now);
    }
}
REGISTER_NATIVE_FUNCTION_AS(0x804D68F8, WsrBowlWaitingDraw_804d68f8, "WsrBowlWaitingDraw_804d68f8");

// Walking Mii draw (func_804CF748, vtable 0x806DF0A8 +0x10). 0x804F323C sets the same +0x9C on all of them.
extern "C" void WsrBowlWalkerDraw_804cf748(CpuContext* ctx) {
    const uint32_t mii = ctx->gpr[3];
    const bool ok = BowlShowBehind() && Memory::Contains(mii, 0xA4u);
    const uint8_t shown = ok ? Memory::Read8(mii + 0x9Cu) : 1u;
    if (ok) {
        ++g_bowlBehind.walkers;
    }
    if (shown == 0u) {
        ++g_bowlBehind.walkersShown;
        Memory::Write8(mii + 0x9Cu, 1u);
    }
    MKW_GUEST_FUNC(804CF748)(ctx);
    if (shown == 0u) {
        Memory::Write8(mii + 0x9Cu, 0u);
    }
}
REGISTER_NATIVE_FUNCTION_AS(0x804CF748, WsrBowlWalkerDraw_804cf748, "WsrBowlWalkerDraw_804cf748");

// Bowler and held ball in first person (user, 2026-12-22: "Make the player mii invisible not just semi transparent and
// make the ball before throwing opaque not semi transparent"). While the player lines up, the game fades both so the
// pins can be seen: 0x804CCA40 / 0x804CCA08 (camera object) give the Mii's and the ball's strength, and 0x804C4BA4
// copies the pin layer and blends it over the picture.

// Bowler draw (func_804D7DC4, called directly by the scene states; r3 = bowler). Character sets at +0xD4 + 8 * player
// (+0xC = current player) + 4 * copy (0 = Mii, 1 = floor reflection), each with models +0xAC, +0xB0, +0xB4, +0xB8; the
// shadow model is at +0x168. The game still poses and queues them (the stance is read from the pose); the draws are
// switched off with ScnObj +0xCC bits 5 (opaque) and 6 (translucent), and on again for everyone else.
extern "C" void WsrBowlBowlerDraw_804d7dc4(CpuContext* ctx) {
    const uint32_t mii = ctx->gpr[3];
    MKW_GUEST_FUNC(804D7DC4)(ctx);
    if (mkw::vr::WsrVRCurrentSceneId() != 9 || !Memory::Contains(mii, 0x16Cu)) {
        return;
    }
    const bool hide = mkw::vr::WsrVRBowlFirstPersonActive();
    const uint32_t player = Memory::Read32(mii + 0xCu);
    static bool s_hid = false;
    uint32_t hidden = 0u, missed = 0u;
    const auto apply = [&](uint32_t model, bool off) {
        const uint32_t obj = BowlModelScnObj(model);
        if (obj == 0u) {
            missed += model != 0u ? 1u : 0u;
            return;
        }
        constexpr uint32_t kDisableDrawMask = (1u << 5) | (1u << 6);
        const uint32_t flags = Memory::Read32(obj + 0xCCu);
        const uint32_t want = off ? (flags | kDisableDrawMask) : (flags & ~kDisableDrawMask);
        if (want != flags) {
            Memory::Write32(obj + 0xCCu, want);
        }
        hidden += off ? 1u : 0u;
    };
    if (hide || s_hid) {
        for (uint32_t p = 0u; p < 4u; ++p) {
            for (uint32_t copy = 0u; copy < 2u; ++copy) {
                const uint32_t set = Memory::Read32(mii + 0xD4u + p * 8u + copy * 4u);
                if (!Memory::Contains(set, 0xBCu)) {
                    continue;
                }
                for (uint32_t off = 0xACu; off <= 0xB8u; off += 4u) {
                    apply(Memory::Read32(set + off), hide && p == player);
                }
            }
        }
        apply(Memory::Read32(mii + 0x168u), hide);
    }
    static uint32_t s_lines = 0u;
    if (s_hid != hide && s_lines < 20u) {
        ++s_lines;
        std::fprintf(stderr, "[wsr-vr] bwl-bowler 0x%08X player %u %s (%u models, %u without a scene object)\n", mii,
                     player, hide ? "hidden" : "shown", hidden, missed);
    }
    s_hid = hide;
}
REGISTER_NATIVE_FUNCTION_AS(0x804D7DC4, WsrBowlBowlerDraw_804d7dc4, "WsrBowlBowlerDraw_804d7dc4");

// Ball draw (func_804D1158, vtable 0x806DF170 +0x10; +0x7C = strength 0..1, times 255 into the material's alpha,
// +0x84 = lane, 0 = the player's). Only the scene tick writes +0x7C (0x804F6114, from 0x804CCA08).
extern "C" void WsrBowlBallDraw_804d1158(CpuContext* ctx) {
    const uint32_t ball = ctx->gpr[3];
    const bool ok = mkw::vr::WsrVRBowlFirstPersonActive() && Memory::Contains(ball, 0x88u) &&
                    Memory::Read32(ball + 0x84u) == 0u;
    const uint32_t strength = ok ? Memory::Read32(ball + 0x7Cu) : 0u;
    if (ok && strength != 0x3F800000u) {
        static uint32_t s_lines = 0u;
        static int64_t s_ms = 0;
        if (s_lines < 20u && CensusNowMs() - s_ms >= 5000) {
            ++s_lines;
            s_ms = CensusNowMs();
            std::fprintf(stderr, "[wsr-vr] bwl-ball-alpha %.3f -> 1\n", MemoryInline::FlatReadFloat32(ball + 0x7Cu));
        }
        Memory::Write32(ball + 0x7Cu, 0x3F800000u);
    }
    MKW_GUEST_FUNC(804D1158)(ctx);
    if (ok && strength != 0x3F800000u) {
        Memory::Write32(ball + 0x7Cu, strength);
    }
}
REGISTER_NATIVE_FUNCTION_AS(0x804D1158, WsrBowlBallDraw_804d1158, "WsrBowlBallDraw_804d1158");

// Bowling scene draw hook (func_804C3A20, vtable +0x10 at 0x806DEA20; runs for every draw layer and stage). It starts
// with 0x804C4BA4, which at strength *(r13-0x27D8)+0x50 above 0 copies the pin layer and later blends it over the
// frame. With 0 during the call it does neither, as the game does while the ball rolls; the pins stay in the hall's own
// layer (0x804D0894 wrapper above).
extern "C" void WsrBowlSceneDraw_804c3a20(CpuContext* ctx) {
    const uint32_t slot = ctx->gpr[13] - 0x27D8u;
    const uint32_t layer =
        mkw::vr::WsrVRBowlFirstPersonActive() && Memory::Contains(slot, 4u) ? Memory::Read32(slot) : 0u;
    const uint32_t strength = Memory::Contains(layer, 0x5Cu) ? Memory::Read32(layer + 0x50u) : 0u;
    if (strength != 0u) {
        static bool s_logged = false;
        if (!s_logged) {
            s_logged = true;
            std::fprintf(stderr, "[wsr-vr] bwl-layer pin copy over the frame left out (layer 0x%08X)\n", layer);
        }
        Memory::Write32(layer + 0x50u, 0u);
    }
    MKW_GUEST_FUNC(804C3A20)(ctx);
    if (strength != 0u) {
        Memory::Write32(layer + 0x50u, strength);
    }
}
REGISTER_NATIVE_FUNCTION_AS(0x804C3A20, WsrBowlSceneDraw_804c3a20, "WsrBowlSceneDraw_804c3a20");

// Bowling aiming (func_804EA754; callers 0x804F42D4 100-pin and 0x804F42EC 10-pin): see WsrVRBowlAim.
extern "C" void WsrBowlAim_804ea754(CpuContext* ctx) {
    mkw::vr::WsrVRBowlAim(ctx->gpr[4], ctx->fpr[1].d);
    const uint32_t controller = ctx->gpr[3];
    MKW_GUEST_FUNC(804EA754)(ctx);
    mkw::vr::WsrVRBowlAimed(controller);
}
REGISTER_NATIVE_FUNCTION_AS(0x804EA754, WsrBowlAim_804ea754, "WsrBowlAim_804ea754");

// Bowling swing analyser (func_804E874C; only caller 0x804E9D20): see WsrVRBowlSwingBefore.
extern "C" void WsrBowlSwingAnalyse_804e874c(CpuContext* ctx) {
    const uint32_t swing = ctx->gpr[3];
    mkw::vr::WsrVRBowlSwingBefore(swing, ctx->gpr[6]);
    MKW_GUEST_FUNC(804E874C)(ctx);
    mkw::vr::WsrVRBowlSwingAfter(swing);
}
REGISTER_NATIVE_FUNCTION_AS(0x804E874C, WsrBowlSwingAnalyse_804e874c, "WsrBowlSwingAnalyse_804e874c");

// Table Tennis (scene 11) racket-controller pose update (func_80467E6C; called from the racket-ball test
// 0x80468730 and the player update 0x8045DCB4, verified in main.dol). The game computes its racket pose
// (+0xFC position, +0x108/+0x114/+0x120 frame); the policy then writes the tracked paddle over the player's.
extern "C" void WsrPngRacketPoseUpdate_80467e6c(CpuContext* ctx) {
    const uint32_t ctl = ctx->gpr[3];
    MKW_GUEST_FUNC(80467E6C)(ctx);
    mkw::vr::WsrVRPngRacketPoseUpdated(ctl);
}
REGISTER_NATIVE_FUNCTION_AS(0x80467E6C, WsrPngRacketPoseUpdate_80467e6c, "WsrPngRacketPoseUpdate_80467e6c");

// TEMP (Golf shadows on Quest, user 2026-12-17: "some shadows move with player head"). func_804023A0 (Golf,
// r3 = owner) builds two materials' projected texture matrices (their +76, flag 0x400): LightOrtho with a fixed
// half size (SDA r13-11420), times a top-down view [right, dir, up | -R.B] centred on B = *(*(owner+60)+76) and
// turned along the XZ direction from A = *(0x806F5B08)+1636 -> +152 to B (0x803EDE4C / 0x803EDD70 normalise,
// 0x8003F820 cross, 0x803F2C6C build). Logs A, B and the direction every 60 calls, 40 lines.
extern "C" void WsrGolfShadowMtx_804023a0(CpuContext* ctx) {
    static uint32_t s_calls = 0u, s_lines = 0u;
    const uint32_t owner = ctx->gpr[3];
    if (s_lines < 40u && (s_calls++ % 60u) == 0u && Memory::Contains(owner, 64u)) {
        float a[3] = {}, b[3] = {};
        uint32_t aAddr = 0u, bAddr = 0u;
        const uint32_t pm = Memory::Read32(0x806F5B08u);
        if (Memory::Contains(pm + 1636u, 4u)) {
            const uint32_t cur = Memory::Read32(pm + 1636u);
            if (Memory::Contains(cur + 152u, 12u)) {
                aAddr = cur + 152u;
            }
        }
        const uint32_t obj = Memory::Read32(owner + 60u);
        if (Memory::Contains(obj + 76u, 4u)) {
            const uint32_t p = Memory::Read32(obj + 76u);
            if (Memory::Contains(p, 12u)) {
                bAddr = p;
            }
        }
        for (int i = 0; i < 3; ++i) {
            a[i] = aAddr ? MemoryInline::FlatReadFloat32(aAddr + 4u * i) : 0.0f;
            b[i] = bAddr ? MemoryInline::FlatReadFloat32(bAddr + 4u * i) : 0.0f;
        }
        const float dx = b[0] - a[0], dz = b[2] - a[2];
        const float len = std::sqrt(dx * dx + dz * dz);
        ++s_lines;
        std::fprintf(stderr,
                     "[wsr-vr] golf-shadow-fit owner=0x%08X A@0x%08X=(%.1f,%.1f,%.1f) B@0x%08X=(%.1f,%.1f,%.1f) "
                     "obj=0x%08X dir=(%.3f,%.3f) len=%.2f\n",
                     owner, aAddr, a[0], a[1], a[2], bAddr, b[0], b[1], b[2], obj, len > 0.0f ? dx / len : 0.0f,
                     len > 0.0f ? dz / len : 0.0f, len);
    }
    MKW_GUEST_FUNC(804023A0)(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x804023A0, WsrGolfShadowMtx_804023a0, "WsrGolfShadowMtx_804023a0");

// Table Tennis player hit (func_8045E718: player r3, ball r4, outgoing velocity r5, spin r6; called only from
// the racket-ball test 0x80468730; r5 is already in world space there, via 0x8045EAA8). Logging, and shot
// guidance for the player's paddle (the velocity at r5 is adjusted before the game applies it).
extern "C" void WsrPngPlayerHit_8045e718(CpuContext* ctx) {
    mkw::vr::WsrVRPngPlayerHit(ctx->gpr[3], ctx->gpr[4], ctx->gpr[5], ctx->gpr[6]);
    MKW_GUEST_FUNC(8045E718)(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x8045E718, WsrPngPlayerHit_8045e718, "WsrPngPlayerHit_8045e718");

// Table Tennis racket-ball swept test (func_80466420; callers 0x80468730 with first stack word 0 and the
// player update 0x8045DCB4 with it nonzero, read at caller r1+8 as the callee's 0x228(r1) after its
// stwu -0x220). For the player's racket the policy's paddle test answers instead.
extern "C" void WsrPngRacketBallTest_80466420(CpuContext* ctx) {
    const uint32_t sp = ctx->gpr[1];
    const bool fromPlayerUpdate = Memory::Contains(sp + 8u, 4u) && Memory::Read32(sp + 8u) != 0u;
    const int result = mkw::vr::WsrVRPngRacketBallTest(ctx->gpr[3], ctx->gpr[4], ctx->gpr[5], ctx->gpr[6], ctx->gpr[7],
                                                        ctx->gpr[8], ctx->gpr[9], fromPlayerUpdate);
    if (result < 0) {
        const uint32_t ctl = ctx->gpr[3];
        MKW_GUEST_FUNC(80466420)(ctx);
        // Debug-only (pngflow telemetry): the game's own racket-ball test result for a non-VR (desktop) player.
        if (mkw::vr::PngTelemetryEnabled() && mkw::vr::WsrVRCurrentSceneId() == 11u) {
            static uint32_t s_lines = 0u;
            const uint32_t gameResult = ctx->gpr[3];
            if (s_lines < 160u && (gameResult != 0u || s_lines < 16u)) {
                ++s_lines;
                const uint32_t plr = Memory::Contains(ctl + 8u, 4u) ? Memory::Read32(ctl + 8u) : 0u;
                const uint32_t s190 = Memory::Contains(ctl + 0x190u, 4u) ? Memory::Read32(ctl + 0x190u) : 0u;
                const uint32_t a1A4 = Memory::Contains(ctl + 0x1A4u, 4u) ? Memory::Read32(ctl + 0x1A4u) : 0u;
                std::fprintf(stderr,
                             "[wsr-vr] pngdbg gametest ctl=%08X player=%08X fromUpdate=%d result=%u s190=%u s1A4=%u\n",
                             ctl, plr, fromPlayerUpdate ? 1 : 0, gameResult, s190, a1A4);
                std::fflush(stderr);
            }
        }
        return;
    }
    ctx->gpr[3] = static_cast<uint32_t>(result);
}
REGISTER_NATIVE_FUNCTION_AS(0x80466420, WsrPngRacketBallTest_80466420, "WsrPngRacketBallTest_80466420");

// Table Tennis match-sequence steps (PTMF table 0x806DB6D8; refined in NOTES). Debug-only flow telemetry for the
// CLI netplay harness (debug.wiicompiled.pngflow=1 / WII_PNGFLOW=1): log each state entry and write png_state.txt
// (the replay step 0x804802E8 has its own wrapper in wsr_vr_policy.cpp, which also counts points).
static uint32_t PngFlowRef(const CpuContext* ctx) {
    return (ctx->gpr[13] != 0u) ? Memory::Read32(ctx->gpr[13] - 0x2988u) : 0u;
}
extern "C" void WsrPngFlow_8047fa8c(CpuContext* ctx) {
    mkw::vr::PngTelemetryFlow(0x8047FA8Cu, "init", ctx->gpr[3], PngFlowRef(ctx));
    MKW_GUEST_FUNC(8047FA8C)(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x8047FA8C, WsrPngFlow_8047fa8c, "WsrPngFlow_8047fa8c");
extern "C" void WsrPngFlow_80480674(CpuContext* ctx) {
    mkw::vr::PngTelemetryFlow(0x80480674u, "serve", ctx->gpr[3], PngFlowRef(ctx));
    MKW_GUEST_FUNC(80480674)(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x80480674, WsrPngFlow_80480674, "WsrPngFlow_80480674");
extern "C" void WsrPngFlow_80480934(CpuContext* ctx) {
    mkw::vr::PngTelemetryFlow(0x80480934u, "end", ctx->gpr[3], PngFlowRef(ctx));
    MKW_GUEST_FUNC(80480934)(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x80480934, WsrPngFlow_80480934, "WsrPngFlow_80480934");
extern "C" void WsrPngFlow_804809b8(CpuContext* ctx) {
    mkw::vr::PngTelemetryFlow(0x804809B8u, "rally", ctx->gpr[3], PngFlowRef(ctx));
    // Debug-only state-machine trace for the rally step (pngflow telemetry): the step moves to state 4 (end)
    // when event 406 is set and vfunc+72 (0x802A6418, "hidden") of *(*(mgr+400)+164) is nonzero. Log every
    // change of the inputs and of the event log of the step object, plus a periodic snapshot.
    if (mkw::vr::PngTelemetryEnabled() && ctx->gpr[13] != 0u) {
        static uint32_t s_calls = 0u, s_lastKey = 0xFFFFFFFFu, s_qsig = 0xFFFFFFFFu, s_lines = 0u;
        const uint32_t callNo = s_calls++;
        const uint32_t mgr = Memory::Read32(ctx->gpr[13] - 10632u);
        const uint32_t self = ctx->gpr[3];
        const uint32_t obj = (self != 0u && Memory::Contains(self + 4u, 4u)) ? Memory::Read32(self + 4u) : 0u;
        const uint32_t m384 = (mgr != 0u && Memory::Contains(mgr + 384u, 4u)) ? Memory::Read32(mgr + 384u) : 0u;
        const uint32_t O = (mgr != 0u && Memory::Contains(mgr + 400u, 4u)) ? Memory::Read32(mgr + 400u) : 0u;
        const uint32_t A = (O != 0u && Memory::Contains(O + 164u, 4u)) ? Memory::Read32(O + 164u) : 0u;
        const uint32_t w24 = (m384 != 0u && Memory::Contains(m384 + 0x18u, 4u)) ? Memory::Read32(m384 + 0x18u) : 0u;
        const int32_t frame = (A != 0u && Memory::Contains(A + 124u, 4u)) ? static_cast<int32_t>(Memory::Read32(A + 124u)) : -1;
        const int32_t endA = (A != 0u && Memory::Contains(A + 104u, 4u)) ? static_cast<int32_t>(Memory::Read32(A + 104u)) : -1;
        const int32_t endB = (A != 0u && Memory::Contains(A + 112u, 4u)) ? static_cast<int32_t>(Memory::Read32(A + 112u)) : -1;
        const uint32_t f21 = (A != 0u && Memory::Contains(A + 121u, 1u)) ? Memory::Read8(A + 121u) : 0u;
        const int hidden = ((frame - 1) == endA) || (((frame - 1) == endB) && f21 != 0u) ? 1 : 0;
        uint32_t qsig = 0u, qn = 0u;
        uint32_t last12[12]{};
        if (obj != 0u && Memory::Contains(obj + 12u, 8u) && Memory::Contains(obj + 252u, 4u)) {
            const uint32_t qend = Memory::Read32(obj + 252u);
            if (qend >= obj + 12u && qend <= obj + 12u + 8u * 64u) {
                for (uint32_t p = obj + 12u; p + 8u <= qend; p += 8u) {
                    const uint32_t id = Memory::Read32(p), val = Memory::Read32(p + 4u);
                    qsig = qsig * 131u + id * 7u + val;
                    last12[qn % 12u] = (id << 16) | (val & 0xFFFFu);
                    ++qn;
                }
            }
        }
        const uint32_t key = (w24 != 0u ? 1u : 0u) | (static_cast<uint32_t>(hidden) << 1) |
                             ((static_cast<uint32_t>(frame) & 0x3FFu) << 2) | (f21 << 12) | ((endB & 0x3FFu) << 13);
        if (key != s_lastKey || qsig != s_qsig) {
            s_lastKey = key;
            s_qsig = qsig;
            if (s_lines++ < 600u) {
                char qbuf[200];
                size_t qo = 0;
                qbuf[0] = 0;
                const uint32_t first = qn > 12u ? qn - 12u : 0u;
                for (uint32_t i = first; i < qn && qo + 14 < sizeof qbuf; ++i) {
                    const uint32_t e = last12[i % 12u];
                    qo += static_cast<size_t>(std::snprintf(qbuf + qo, sizeof qbuf - qo, " %u:%u", e >> 16, e & 0xFFFFu));
                }
                std::fprintf(stderr, "[wsr-vr] pngdbg rally2 call=%u w24=%u hidden=%d frame=%d endA=%d endB=%d f21=%u qn=%u q=[%s ]\n",
                             callNo, w24, hidden, frame, endA, endB, f21, qn, qbuf);
                std::fflush(stderr);
            }
        }
        if ((callNo % 20u) == 0u && s_lines++ < 600u) {
            const uint32_t o200 = (O != 0u && Memory::Contains(O + 200u, 2u)) ? Memory::Read8(O + 200u) : 0u;
            const uint32_t o201 = (O != 0u && Memory::Contains(O + 201u, 2u)) ? Memory::Read8(O + 201u) : 0u;
            const uint32_t a208 = (A != 0u && Memory::Contains(A + 208u, 1u)) ? Memory::Read8(A + 208u) : 0u;
            const uint32_t a252 = (A != 0u && Memory::Contains(A + 252u, 4u)) ? Memory::Read32(A + 252u) : 0u;
            mkw::vr::PngTelemetryTraceBall trace{};
            mkw::vr::PngTelemetryReadTraceBall(trace);
            std::fprintf(stderr,
                         "[wsr-vr] pngdbg rallyS call=%u mgr=%08X m384=%08X w24=%u O=%08X A=%08X frame=%d endA=%d endB=%d "
                         "f21=%u hidden=%d o200=%u o201=%u a208=%u a252=%u ball=(%.2f,%.2f,%.2f) bf=%llu\n",
                         callNo, mgr, m384, w24, O, A, frame, endA, endB, f21, hidden, o200, o201, a208, a252, trace.x,
                         trace.y, trace.z, static_cast<unsigned long long>(trace.frame));
            std::fflush(stderr);
            mkw::vr::PngTelemetryOppSnapshot(callNo);
        }
    }
    MKW_GUEST_FUNC(804809B8)(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x804809B8, WsrPngFlow_804809b8, "WsrPngFlow_804809b8");
extern "C" void WsrPngFlow_80480d08(CpuContext* ctx) {
    mkw::vr::PngTelemetryFlow(0x80480D08u, "point", ctx->gpr[3], PngFlowRef(ctx));
    MKW_GUEST_FUNC(80480D08)(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x80480D08, WsrPngFlow_80480d08, "WsrPngFlow_80480d08");
extern "C" void WsrPngFlow_8048104c(CpuContext* ctx) {
    mkw::vr::PngTelemetryFlow(0x8048104Cu, "result", ctx->gpr[3], PngFlowRef(ctx));
    MKW_GUEST_FUNC(8048104C)(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x8048104C, WsrPngFlow_8048104c, "WsrPngFlow_8048104c");

extern "C" void WsrScnObjGatherAdd_8018e6d0(CpuContext* ctx) {
    const uint32_t obj = ctx->gpr[4];
    MKW_GUEST_FUNC(8018E6D0)(ctx);
    // Status in r3 (refs/ogws g3d_scnobj.h CullingStatus: INTERSECT 0, INSIDE 1, OUTSIDE 2, NOTEST 3):
    // OUTSIDE means it was culled, not added.
    if (ctx->gpr[3] != 2u && mkw::vr::WsrVRCullDiagEnabled()) {
        CensusNote(obj, 2);
    }
    // TEMP Bowling (scene 9): a hall or pin model the ScnRoot gather culls (OUTSIDE), 60 lines.
    if (ctx->gpr[3] == 2u && mkw::vr::WsrVRCurrentSceneId() == 9 && Memory::Contains(obj + 0xE8u, 4u)) {
        static uint32_t s_bwlCullLines = 0;
        if (s_bwlCullLines < 60u) {
            char name[40] = "?";
            CensusModelName(obj, name, sizeof(name));
            ++s_bwlCullLines;
            std::fprintf(stderr, "[wsr-vr] bwl-gather culled obj=0x%08X name=%s flags=0x%08X\n", obj, name,
                         MemoryInline::FlatRead32(obj + 0xCCu));
        }
    }
}
REGISTER_NATIVE_FUNCTION_AS(0x8018E6D0, WsrScnObjGatherAdd_8018e6d0, "WsrScnObjGatherAdd_8018e6d0");

// TEMP node-visibility caller log (Swordplay). func_80251A58 (unnamed in MAP.txt) is the game's
// "set node visible" for an RP model: r3 = model wrapper, r4 = node index, r5 = visible. When
// *(*(r3+68)+4) == 1 it builds ScnMdl::CopiedVisAccess (0x80191EF0) on the ScnMdl *(*(r3+68)) and
// calls 0x80191E20 (between CopiedVisAccess::IsVisible 0x80191DA0 and its ctor; SetVisibilityEx per
// refs/ogws g3d_scnmdl.h). That per-copy visibility buffer (DrawResMdlReplacement.visArray at
// ScnMdl+0x144) is not the ResNode flag node-vis reads, so whole-model census lines can show the
// stadium "drawn" with stands missing. func_80251958 is the matching getter. Reached only
// indirectly (no bl callers, no _traits.h binding). Each distinct (caller, model, node, value) is
// logged once, then at power-of-two counts.
namespace {
struct VisCaller {
    uint32_t lr, model, node, value, count;
};
std::array<VisCaller, 512> g_visCallers{};
uint32_t g_visCallerCount = 0;
uint32_t g_visLines = 0;

void NodeNameOf(uint32_t scnMdl, uint32_t node, char* out, size_t size) noexcept {
    std::snprintf(out, size, "#%u", node);
    if (!Memory::Contains(scnMdl + 0xE8u, 4u)) {
        return;
    }
    const uint32_t resMdl = MemoryInline::FlatRead32(scnMdl + 0xE8u);
    if (!Memory::Contains(resMdl, 0x50u) || MemoryInline::FlatRead32(resMdl) != 0x4D444C30u) {
        return;
    }
    const int32_t nodeSec = static_cast<int32_t>(MemoryInline::FlatRead32(resMdl + 0x14u));
    if (nodeSec <= 0) {
        return;
    }
    const uint32_t group = resMdl + static_cast<uint32_t>(nodeSec);
    const uint32_t count = Memory::Contains(group, 8u) ? MemoryInline::FlatRead32(group + 4u) : 0u;
    if (node >= count || !Memory::Contains(group, 24u + count * 16u)) {
        return;
    }
    const uint32_t entry = group + 8u + (node + 1u) * 16u;
    const uint32_t nameAddr = group + MemoryInline::FlatRead32(entry + 8u);
    if (!Memory::Contains(nameAddr, 32u)) {
        return;
    }
    size_t used = 0;
    for (; used + 1 < size && used < 31u; ++used) {
        const char ch = static_cast<char>(MemoryInline::FlatRead8(nameAddr + static_cast<uint32_t>(used)));
        if (ch < 0x20 || ch > 0x7E) {
            break;
        }
        out[used] = ch;
    }
    out[used] = 0;
}
} // namespace

extern "C" void WsrRpModelSetNodeVisible_80251a58(CpuContext* ctx) {
    const uint32_t self = ctx->gpr[3], node = ctx->gpr[4], value = ctx->gpr[5] & 0xFFu ? 1u : 0u;
    const uint32_t lr = static_cast<uint32_t>(ctx->lr);
    if (mkw::vr::WsrVRCullDiagEnabled() && mkw::vr::WsrVRCurrentSceneId() == 4 && Memory::Contains(self + 68u, 4u)) {
        const uint32_t info = MemoryInline::FlatRead32(self + 68u);
        const uint32_t scnMdl = Memory::Contains(info, 8u) ? MemoryInline::FlatRead32(info) : 0u;
        VisCaller* rec = nullptr;
        for (uint32_t i = 0; i < g_visCallerCount; ++i) {
            auto& c = g_visCallers[i];
            if (c.lr == lr && c.model == scnMdl && c.node == node && c.value == value) {
                rec = &c;
            }
        }
        if (rec == nullptr && g_visCallerCount < g_visCallers.size()) {
            rec = &g_visCallers[g_visCallerCount++];
            *rec = VisCaller{lr, scnMdl, node, value, 0u};
        }
        if (rec != nullptr) {
            ++rec->count;
            if ((rec->count & (rec->count - 1u)) == 0u && g_visLines < 1500u) {
                ++g_visLines;
                char name[40];
                char nodeName[40];
                CensusModelName(scnMdl, name, sizeof(name));
                NodeNameOf(scnMdl, node, nodeName, sizeof(nodeName));
                std::fprintf(stderr,
                             "[wsr-vr] node-visible caller=0x%08X model=%s(0x%08X) node=%u:%s visible=%u count=%u\n",
                             lr - 4u, name, scnMdl, node, nodeName, value, rec->count);
            }
        }
    }
    MKW_GUEST_FUNC(80251A58)(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x80251A58, WsrRpModelSetNodeVisible_80251a58, "WsrRpModelSetNodeVisible_80251a58");

// TEMP ScnMdl per-copy visibility buffer watch (Swordplay). ScnObjGatherExScnMdl::DrawLoop
// (0x80194530) draws each node only if ScnMdl::CopiedVisAccess::IsVisible (0x80191DA0) says so,
// reading DrawResMdlReplacement.visArray (ScnMdl+0x144 + 0, refs/ogws g3d_scnmdl.h: mReplacement at
// 0x144, visArray at +0). The census showed WS2_swf_stadium always gathered with every ResNode
// visible while its stands were missing in the headset, so this logs each ScnMdl's visArray when it
// changes (hidden node names) at G3DPROC_GATHER_SCNOBJ (5). Test fix: WS2_swf_stadium's entries are
// forced to 1 (visible) there, before the draw.
namespace {
struct VisBufRec {
    uint32_t obj = 0;
    uint64_t mask[2] = {~0ull, ~0ull};
};
std::array<VisBufRec, 256> g_visBuf{};
uint32_t g_visBufLines = 0;

void ScnMdlVisBufferCheck(uint32_t obj, uint32_t task) noexcept {
    if (!mkw::vr::WsrVRCullDiagEnabled() || task != 5u || obj == 0u || mkw::vr::WsrVRCurrentSceneId() != 4 || !Memory::Contains(obj + 0x144u, 4u) ||
        !Memory::Contains(obj + 0xE8u, 4u)) {
        return;
    }
    const uint32_t visArray = MemoryInline::FlatRead32(obj + 0x144u);
    const uint32_t resMdl = MemoryInline::FlatRead32(obj + 0xE8u);
    if (visArray == 0u || !Memory::Contains(resMdl, 0x50u) || MemoryInline::FlatRead32(resMdl) != 0x4D444C30u) {
        return;
    }
    const int32_t nodeSec = static_cast<int32_t>(MemoryInline::FlatRead32(resMdl + 0x14u));
    if (nodeSec <= 0) {
        return;
    }
    const uint32_t group = resMdl + static_cast<uint32_t>(nodeSec);
    const uint32_t count = Memory::Contains(group, 8u) ? MemoryInline::FlatRead32(group + 4u) : 0u;
    if (count == 0u || count > 128u || !Memory::Contains(visArray, count)) {
        return;
    }
    char name[40];
    CensusModelName(obj, name, sizeof(name));
    const bool force = std::strcmp(name, "WS2_swf_stadium") == 0 && !mkw::vr::MkwVRObjectCullingEnabled();
    uint64_t mask[2] = {0ull, 0ull};
    for (uint32_t i = 0; i < count; ++i) {
        if (MemoryInline::FlatRead8(visArray + i) != 0u) {
            mask[i / 64u] |= 1ull << (i % 64u);
        }
    }
    std::lock_guard<std::mutex> lock(g_censusMutex);
    VisBufRec* rec = nullptr;
    for (auto& r : g_visBuf) {
        if (r.obj == obj) {
            rec = &r;
            break;
        }
    }
    if (rec == nullptr) {
        for (auto& r : g_visBuf) {
            if (r.obj == 0u) {
                r.obj = obj;
                rec = &r;
                break;
            }
        }
    }
    if (rec != nullptr && (rec->mask[0] != mask[0] || rec->mask[1] != mask[1])) {
        rec->mask[0] = mask[0];
        rec->mask[1] = mask[1];
        if (g_visBufLines < 600u) {
            ++g_visBufLines;
            char hidden[512];
            size_t used = 0;
            hidden[0] = 0;
            for (uint32_t i = 0; i < count && used + 40u < sizeof(hidden); ++i) {
                if ((mask[i / 64u] >> (i % 64u)) & 1ull) {
                    continue;
                }
                char nodeName[40];
                NodeNameOf(obj, i, nodeName, sizeof(nodeName));
                used += static_cast<size_t>(
                    std::snprintf(hidden + used, sizeof(hidden) - used, "%s%s", used ? "," : "", nodeName));
            }
            std::fprintf(stderr, "[wsr-vr] vis-buffer %s obj=0x%08X nodes=%u hidden=[%s]%s\n", name, obj, count, hidden,
                         force ? " (forced visible)" : "");
        }
    }
    if (force) {
        for (uint32_t i = 0; i < count; ++i) {
            MemoryInline::FlatWrite8(visArray + i, 1u);
        }
    }
}
} // namespace

// TEMP RP model hide-flag watch (Swordplay). func_8024E174 (r3 = RP model, r4 = pass) turns bit 0 of
// the model's u16 flags at +8 into nw4r ScnObj option 1 DISABLE_GATHER on *(*(model+68)) via
// 0x801B43A4, every pass (verified in build/generated/functions/func_8024E174.cpp). Game code sets
// that bit through 0x8024DF98 (model, visible; statically bound, so not wrappable) or by direct
// stores. 0x8024E174 is reached only from virtual methods 0x80251C20 / 0x8025B728 and has no
// _traits.h binding, so this registry wrapper sees every model every pass. Each change of the bit
// per model is logged with the model's position relative to the flat game camera (front = dot with
// the camera's forward, so hides with front < 0 mean "hidden because behind the camera").
namespace {
struct HideRec {
    uint32_t model = 0;
    uint8_t hidden = 0xFF;
    uint32_t changes = 0;
};
std::array<HideRec, 512> g_hideRecs{};
uint32_t g_hideLines = 0;
} // namespace

namespace {
// Bowling (scene 9) hall models the game swaps by its camera direction (run base_1797525830, bwl-draw-sum):
// looking down the lane it shows bwg_field_front + bwg_field_pin + lane_alpha* and hides bwg_field (the
// back half: seating, counter, ball return racks, back roof); facing back it does the reverse. Bowling sets
// the RP hide bit through 0x8024DF98 (callers 0x804D4ADC, 0x804D7D20 in the Bowling code range).
bool IsBowlHallModel(const char* name) noexcept {
    return std::strcmp(name, "bwg_field") == 0 || std::strcmp(name, "bwg_field_front") == 0 ||
           std::strcmp(name, "bwg_field_pin") == 0 || std::strcmp(name, "lane_alpha") == 0 ||
           std::strcmp(name, "lane_alpha_etc") == 0;
}
} // namespace

extern "C" void WsrRpModelApplyHideFlag_8024e174(CpuContext* ctx) {
    const uint32_t model = ctx->gpr[3];
    // Bowling hall show-all: in the immersive first-person stance the headset looks every way, so both
    // halves of the hall stay shown whatever the game camera faces. The game's own hide bit (model +8
    // bit 0) is cleared before this pass applies it (as DISABLE_GATHER); the game sets it again when it
    // wants, so this only holds while first-person lasts. Duplicate shapes are skipped at draw time
    // (BowlHallDrawPre). Each change of the game's wish per model is logged (40 lines).
    if (mkw::vr::WsrVRCurrentSceneId() == 9 && Memory::Contains(model + 8u, 2u) && Memory::Contains(model + 68u, 4u)) {
        const uint32_t info = MemoryInline::FlatRead32(model + 68u);
        const uint32_t obj = Memory::Contains(info, 8u) ? MemoryInline::FlatRead32(info) : 0u;
        char name[40] = "?";
        if (obj != 0u) {
            CensusModelName(obj, name, sizeof(name));
        }
        if (IsBowlHallModel(name)) {
            static std::array<uint32_t, 16> s_model{};
            static std::array<uint8_t, 16> s_wish{};
            static uint32_t s_lines = 0;
            const uint16_t flags = MemoryInline::FlatRead16(model + 8u);
            const uint8_t wish = static_cast<uint8_t>(flags & 1u);
            const bool force = mkw::vr::WsrVRBowlFirstPersonActive() && !mkw::vr::MkwVRObjectCullingEnabled();
            for (size_t k = 0; k < s_model.size(); ++k) {
                if (s_model[k] != model && s_model[k] != 0u) {
                    continue;
                }
                if ((s_model[k] == 0u || s_wish[k] != wish) && s_lines < 40u) {
                    ++s_lines;
                    std::fprintf(stderr, "[wsr-vr] bwl-hall %s wants %s (first-person=%d) caller=0x%08X\n", name,
                                 wish ? "HIDDEN" : "shown", force ? 1 : 0, static_cast<uint32_t>(ctx->lr) - 4u);
                }
                s_model[k] = model;
                s_wish[k] = wish;
                break;
            }
            // Forcing was tried in run base_1797526532 and made the whole hall vanish in first-person. Bit 0
            // set is the game's normal state for drawn models here (run base_1797526866: SetScnObjOption
            // from 0x8024E198 is always option 1 value 0 while bit 0 reads 1), so "HIDDEN" in this log
            // line is inverted and clearing it disabled gathering. The halves are swapped by the per-frame
            // RP draw list instead (BowlHallQueueFill). Logging only.
            (void)flags;
        }
    }
    if (mkw::vr::WsrVRCurrentSceneId() == 4 && Memory::Contains(model + 8u, 2u) && Memory::Contains(model + 68u, 4u)) {
        const uint8_t hidden = static_cast<uint8_t>(MemoryInline::FlatRead16(model + 8u) & 1u);
        HideRec* rec = nullptr;
        for (auto& r : g_hideRecs) {
            if (r.model == model) {
                rec = &r;
                break;
            }
            if (r.model == 0u) {
                r.model = model;
                rec = &r;
                break;
            }
        }
        if (rec != nullptr && rec->hidden != hidden) {
            const bool first = rec->hidden == 0xFF;
            rec->hidden = hidden;
            ++rec->changes;
            if (!(first && hidden == 0u) && g_hideLines < 2500u && rec->changes <= 60u) {
                ++g_hideLines;
                const uint32_t info = MemoryInline::FlatRead32(model + 68u);
                const uint32_t obj = Memory::Contains(info, 8u) ? MemoryInline::FlatRead32(info) : 0u;
                char name[40];
                CensusModelName(obj, name, sizeof(name));
                float pos[3] = {0.0f, 0.0f, 0.0f}, cam[3] = {0.0f, 0.0f, 0.0f}, fwd[3] = {0.0f, 0.0f, 0.0f};
                if (Memory::Contains(obj + 0x3Cu, 48u)) {
                    pos[0] = Memory::ReadFloat32(obj + 0x3Cu + 12u);
                    pos[1] = Memory::ReadFloat32(obj + 0x3Cu + 28u);
                    pos[2] = Memory::ReadFloat32(obj + 0x3Cu + 44u);
                }
                mkw::vr::Mtx34 v{};
                if (mkw::vr::MkwVRReadSceneView(v)) {
                    cam[0] = -(v[0] * v[3] + v[4] * v[7] + v[8] * v[11]);
                    cam[1] = -(v[1] * v[3] + v[5] * v[7] + v[9] * v[11]);
                    cam[2] = -(v[2] * v[3] + v[6] * v[7] + v[10] * v[11]);
                    fwd[0] = -v[8];
                    fwd[1] = -v[9];
                    fwd[2] = -v[10];
                }
                const float d[3] = {pos[0] - cam[0], pos[1] - cam[1], pos[2] - cam[2]};
                const float dist = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
                const float front = dist > 1e-3f ? (d[0] * fwd[0] + d[1] * fwd[1] + d[2] * fwd[2]) / dist : 0.0f;
                std::fprintf(stderr,
                             "[wsr-vr] rp-hide t=%.1fs %s model=0x%08X obj=0x%08X name=%s pos=(%.1f,%.1f,%.1f) "
                             "dist=%.1f front=%.2f gameCam=(%.1f,%.1f,%.1f) changes=%u\n",
                             static_cast<double>(CensusNowMs()) / 1000.0, hidden ? "HIDDEN" : "shown", model, obj, name,
                             pos[0], pos[1], pos[2], dist, front, cam[0], cam[1], cam[2], rec->changes);
            }
        }
    }
    MKW_GUEST_FUNC(8024E174)(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x8024E174, WsrRpModelApplyHideFlag_8024e174, "WsrRpModelApplyHideFlag_8024e174");

// RP per-frame draw-list drain (func_80252924, unnamed in MAP.txt; one caller, func_80254650, by bl; the
// build drops the trait for registered addresses so the direct call reaches this wrapper). Bowling only:
// BowlHallQueueFill appends the hall half the game left out before the list is drained.
extern "C" void WsrRpDrawListDrain_80252924(CpuContext* ctx) {
    BowlHallQueueFill(ctx);
    MKW_GUEST_FUNC(80252924)(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x80252924, WsrRpDrawListDrain_80252924, "WsrRpDrawListDrain_80252924");

// TEMP scene-graph membership watch (Swordplay). nw4r::g3d::ScnGroup::Insert(idx, ScnObj*) 0x8018D450,
// Remove(idx) 0x8018D5E0 and Remove(ScnObj*) 0x8018D6A0 (MAP.txt; signatures from riptl/wii-symbols
// RZTP01: Insert__Q34nw4r3g3d8ScnGroupFUlPQ34nw4r3g3d6ScnObj, Remove__...FUl, Remove__...FPQ34nw4r3g3d6ScnObj).
// All three are virtual (no bl callers) with no _traits.h binding. rp-hide (base_1797198423) showed
// the island variants (island_L/R, under, vr_E/N), crowd avaC1, windmill, bird and hawk stop being
// updated without the RP hide bit, so this checks whether game code detaches them from their group.
// Each (caller, op, object) is logged at counts 1, 2, 4, 8... with position relative to the game camera.
namespace {
struct GroupOpRec {
    uint32_t lr = 0, op = 0, obj = 0, count = 0;
};
std::array<GroupOpRec, 1024> g_groupOps{};
uint32_t g_groupOpLines = 0;

void NoteGroupOp(CpuContext* ctx, uint32_t op, uint32_t obj) noexcept {
    if (mkw::vr::WsrVRCurrentSceneId() != 4 || !mkw::vr::WsrVRCullDiagEnabled()) {
        return;
    }
    const uint32_t lr = static_cast<uint32_t>(ctx->lr);
    GroupOpRec* rec = nullptr;
    for (auto& r : g_groupOps) {
        if (r.count != 0u && r.lr == lr && r.op == op && r.obj == obj) {
            rec = &r;
            break;
        }
        if (r.count == 0u) {
            r = GroupOpRec{lr, op, obj, 0u};
            rec = &r;
            break;
        }
    }
    if (rec == nullptr) {
        return;
    }
    ++rec->count;
    if ((rec->count & (rec->count - 1u)) != 0u || g_groupOpLines >= 2500u) {
        return;
    }
    ++g_groupOpLines;
    char name[40];
    CensusModelName(obj, name, sizeof(name));
    float pos[3] = {0.0f, 0.0f, 0.0f}, cam[3] = {0.0f, 0.0f, 0.0f}, fwd[3] = {0.0f, 0.0f, 0.0f};
    if (obj != 0u && Memory::Contains(obj + 0x3Cu, 48u)) {
        pos[0] = Memory::ReadFloat32(obj + 0x3Cu + 12u);
        pos[1] = Memory::ReadFloat32(obj + 0x3Cu + 28u);
        pos[2] = Memory::ReadFloat32(obj + 0x3Cu + 44u);
    }
    mkw::vr::Mtx34 v{};
    if (mkw::vr::MkwVRReadSceneView(v)) {
        cam[0] = -(v[0] * v[3] + v[4] * v[7] + v[8] * v[11]);
        cam[1] = -(v[1] * v[3] + v[5] * v[7] + v[9] * v[11]);
        cam[2] = -(v[2] * v[3] + v[6] * v[7] + v[10] * v[11]);
        fwd[0] = -v[8];
        fwd[1] = -v[9];
        fwd[2] = -v[10];
    }
    const float d[3] = {pos[0] - cam[0], pos[1] - cam[1], pos[2] - cam[2]};
    const float dist = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    const float front = dist > 1e-3f ? (d[0] * fwd[0] + d[1] * fwd[1] + d[2] * fwd[2]) / dist : 0.0f;
    static const char* const kOps[] = {"insert", "remove-idx", "remove-obj"};
    std::fprintf(stderr,
                 "[wsr-vr] scn-group t=%.1fs %s caller=0x%08X group=0x%08X obj=0x%08X idx=%u name=%s "
                 "pos=(%.1f,%.1f,%.1f) dist=%.1f front=%.2f count=%u\n",
                 static_cast<double>(CensusNowMs()) / 1000.0, kOps[op], lr - 4u, ctx->gpr[3], obj,
                 op == 2u ? 0u : ctx->gpr[4], name, pos[0], pos[1], pos[2], dist, front, rec->count);
}
} // namespace

extern "C" void WsrScnGroupInsert_8018d450(CpuContext* ctx) {
    const bool bowl = mkw::vr::WsrVRCurrentSceneId() == 9;
    const uint32_t insObj = ctx->gpr[5];
    if (bowl) {
        BowlNoteHallObj(ctx, "group-insert", ctx->gpr[5], ctx->gpr[3], ctx->gpr[4]);
    }
    NoteGroupOp(ctx, 0u, ctx->gpr[5]);
    MKW_GUEST_FUNC(8018D450)(ctx);
    // TEMP Bowling: a failed insert (bool false in r3, e.g. the group is full) would drop a model the
    // draw list queued, which matters now that BowlHallQueueFill queues extra hall models. 30 lines.
    if (bowl && (ctx->gpr[3] & 0xFFu) == 0u) {
        static uint32_t s_failLines = 0;
        if (s_failLines < 30u) {
            ++s_failLines;
            char name[40] = "?";
            CensusModelName(insObj, name, sizeof(name));
            std::fprintf(stderr, "[wsr-vr] bwl-group insert FAILED obj=0x%08X name=%s\n", insObj, name);
        }
    }
}
REGISTER_NATIVE_FUNCTION_AS(0x8018D450, WsrScnGroupInsert_8018d450, "WsrScnGroupInsert_8018d450");

extern "C" void WsrScnGroupRemoveIdx_8018d5e0(CpuContext* ctx) {
    NoteGroupOp(ctx, 1u, 0u);
    MKW_GUEST_FUNC(8018D5E0)(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x8018D5E0, WsrScnGroupRemoveIdx_8018d5e0, "WsrScnGroupRemoveIdx_8018d5e0");

extern "C" void WsrScnGroupRemoveObj_8018d6a0(CpuContext* ctx) {
    if (mkw::vr::WsrVRCurrentSceneId() == 9) {
        BowlNoteHallObj(ctx, "group-remove", ctx->gpr[4], ctx->gpr[3], 0u);
    }
    NoteGroupOp(ctx, 2u, ctx->gpr[4]);
    MKW_GUEST_FUNC(8018D6A0)(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x8018D6A0, WsrScnGroupRemoveObj_8018d6a0, "WsrScnGroupRemoveObj_8018d6a0");

// TEMP ResNode visibility watch (Swordplay). Headset mirror captures (base_1797201xxx, frame 19)
// show stadium stand segments missing with clean edges while neighbouring segments draw, i.e.
// per-node hiding inside WS2_swf_stadium. nw4r draws a ScnMdlSimple node only while its
// ResNodeData.flags (+0x14) has FLAG_VISIBLE (1 << 8) (refs/ogws g3d_resnode.h). Node data is reached
// through the model's node ResDic: ResMdl+0x14 -> dic; entry i at dic + 8 + (i+1)*16, name offset at
// +8 and data offset at +12, both relative to the dic (same layout NodeNameOf already reads). At
// G3DPROC_GATHER_SCNOBJ (5) each model's VISIBLE mask is compared with the last one and changes are
// logged with the hidden node names and the game camera.
namespace {
struct NodeVisRec {
    uint32_t obj = 0;
    uint64_t mask[2] = {0ull, 0ull};
    bool seen = false;
    uint32_t changes = 0;
};
std::array<NodeVisRec, 256> g_nodeVis{};
uint32_t g_nodeVisLines = 0;

void ResNodeVisCheck(uint32_t obj, uint32_t task) noexcept {
    if (!mkw::vr::WsrVRCullDiagEnabled() || task != 5u || obj == 0u || mkw::vr::WsrVRCurrentSceneId() != 4 || !Memory::Contains(obj + 0xE8u, 4u)) {
        return;
    }
    const uint32_t resMdl = MemoryInline::FlatRead32(obj + 0xE8u);
    if (!Memory::Contains(resMdl, 0x50u) || MemoryInline::FlatRead32(resMdl) != 0x4D444C30u) {
        return;
    }
    const int32_t nodeSec = static_cast<int32_t>(MemoryInline::FlatRead32(resMdl + 0x14u));
    if (nodeSec <= 0) {
        return;
    }
    const uint32_t dic = resMdl + static_cast<uint32_t>(nodeSec);
    const uint32_t count = Memory::Contains(dic, 8u) ? MemoryInline::FlatRead32(dic + 4u) : 0u;
    if (count == 0u || count > 128u || !Memory::Contains(dic, 24u + count * 16u)) {
        return;
    }
    uint64_t mask[2] = {0ull, 0ull};
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t entry = dic + 8u + (i + 1u) * 16u;
        const uint32_t node = dic + MemoryInline::FlatRead32(entry + 12u);
        if (Memory::Contains(node + 0x14u, 4u) && (MemoryInline::FlatRead32(node + 0x14u) & 0x100u) != 0u) {
            mask[i / 64u] |= 1ull << (i % 64u);
        }
    }
    NodeVisRec* rec = nullptr;
    for (auto& r : g_nodeVis) {
        if (r.obj == obj) {
            rec = &r;
            break;
        }
        if (r.obj == 0u) {
            r.obj = obj;
            rec = &r;
            break;
        }
    }
    if (rec == nullptr || (rec->seen && rec->mask[0] == mask[0] && rec->mask[1] == mask[1])) {
        return;
    }
    const bool first = !rec->seen;
    rec->seen = true;
    rec->mask[0] = mask[0];
    rec->mask[1] = mask[1];
    ++rec->changes;
    uint32_t hiddenCount = 0;
    for (uint32_t i = 0; i < count; ++i) {
        hiddenCount += ((mask[i / 64u] >> (i % 64u)) & 1ull) ? 0u : 1u;
    }
    if ((first && hiddenCount == 0u) || g_nodeVisLines >= 1500u || rec->changes > 200u) {
        return;
    }
    ++g_nodeVisLines;
    char name[40];
    CensusModelName(obj, name, sizeof(name));
    char hidden[640];
    size_t used = 0;
    hidden[0] = 0;
    for (uint32_t i = 0; i < count && used + 40u < sizeof(hidden); ++i) {
        if ((mask[i / 64u] >> (i % 64u)) & 1ull) {
            continue;
        }
        char nodeName[40];
        NodeNameOf(obj, i, nodeName, sizeof(nodeName));
        used += static_cast<size_t>(std::snprintf(hidden + used, sizeof(hidden) - used, "%s%s", used ? "," : "", nodeName));
    }
    float cam[3] = {0.0f, 0.0f, 0.0f}, fwd[3] = {0.0f, 0.0f, 0.0f};
    mkw::vr::Mtx34 v{};
    if (mkw::vr::MkwVRReadSceneView(v)) {
        cam[0] = -(v[0] * v[3] + v[4] * v[7] + v[8] * v[11]);
        cam[1] = -(v[1] * v[3] + v[5] * v[7] + v[9] * v[11]);
        cam[2] = -(v[2] * v[3] + v[6] * v[7] + v[10] * v[11]);
        fwd[0] = -v[8];
        fwd[1] = -v[9];
        fwd[2] = -v[10];
    }
    std::fprintf(stderr,
                 "[wsr-vr] node-vis t=%.1fs %s obj=0x%08X nodes=%u hidden=%u [%s] gameCam=(%.1f,%.1f,%.1f) "
                 "camFwd=(%.2f,%.2f,%.2f)\n",
                 static_cast<double>(CensusNowMs()) / 1000.0, name, obj, count, hiddenCount, hidden, cam[0], cam[1],
                 cam[2], fwd[0], fwd[1], fwd[2]);
}
} // namespace

// TEMP shape-draw census (Swordplay). Every stadium ResNode stays visible and the stadium is
// gathered every frame, yet the headset still shows gaps, so this records what actually reaches
// the GPU: for each model resource, which of its shapes' primitive display lists were called in a
// frame. Layout (refs/ogws g3d_resmdl.h / g3d_resshp.h / g3d_rescommon.h, MDL0 v11 as WSR ships it,
// checked against WS2_swf_stadium and WS2_swf_avatarA/B/C from SwfScene/Match.carc): shape ResDic
// at ResMdl+0x38 (entry i at dic + 8 + (i+1)*16, name at +8 and data at +12, relative to the dic),
// ResShpData.toResMdlData at +0x4 (shape + it == ResMdl), tagPrimDL (ResTagDLData) at +0x24 with
// cmdSize at +4 and toDL at +8 relative to the tag. ResShp::CallPrimitiveDisplayList calls
// GXCallDisplayList / GXFastCallDisplayList on tag + toDL; both reach GX__CallDisplayList_gx on the GX
// thread (the fast path through the FIFO CALL_DL packet), in order with GX__CopyDisp_gx.
namespace {
constexpr uint32_t kShapeWords = 4u; // 256 shapes per model
struct ShapeModel {
    uint32_t resMdl = 0;
    uint32_t dic = 0;
    uint32_t shapes = 0;
    char name[40] = {};
    uint64_t cur[kShapeWords] = {};
    uint64_t prev[kShapeWords] = {};
    uint64_t logged[kShapeWords] = {};
    uint64_t ever[kShapeWords] = {};
    bool loggedAny = false;
    uint32_t lines = 0;
};
struct ShapeLog {
    uint32_t model = 0;
    uint64_t cur[kShapeWords] = {};
    uint64_t missing[kShapeWords] = {};
    uint64_t returned[kShapeWords] = {};
};

std::mutex g_shapeMutex;
// Set by WsrVRShapeCensusRegister (G3dProc runs every frame in every scene) whenever the scene is not
// Swordplay, so the census and the shape-visibility wrapper start fresh on the next Swordplay scene
// (duel -> menus -> Showdown keeps scene id 4 at both ends).
std::atomic<bool> g_shapeCensusLeft{false};
std::atomic<bool> g_shapeVisLeft{false};
std::atomic<bool> g_envDrawLeft{false};
std::vector<ShapeModel> g_shapeModels;
std::unordered_map<uint32_t, uint32_t> g_shapeModelByRes;
std::unordered_map<uint32_t, uint32_t> g_shapeByDl; // physical DL address -> model << 8 | shape
int32_t g_shapeScene = -1;
uint32_t g_shapeLines = 0;
uint32_t g_shapeStatLines = 0;
uint64_t g_shapeFrames = 0;
uint64_t g_shapeMatched = 0;
uint64_t g_shapeUnmatched = 0;
int64_t g_shapeLastStatMs = 0;

uint32_t ShapeDlKey(uint32_t addr) noexcept {
    return addr & 0x1FFFFFFFu;
}

uint32_t PopCount(const uint64_t (&m)[kShapeWords]) noexcept {
    uint32_t n = 0;
    for (uint64_t w : m) {
        while (w != 0ull) {
            w &= w - 1ull;
            ++n;
        }
    }
    return n;
}

bool AnyBits(const uint64_t (&m)[kShapeWords]) noexcept {
    for (uint64_t w : m) {
        if (w != 0ull) {
            return true;
        }
    }
    return false;
}

void ResetShapeCensusLocked(int32_t scene) noexcept {
    g_shapeModels.clear();
    g_shapeModelByRes.clear();
    g_shapeByDl.clear();
    g_shapeScene = scene;
}

void AppendShapeNames(const ShapeModel& m, const uint64_t (&mask)[kShapeWords], char* out, size_t size) noexcept {
    size_t used = 0;
    out[0] = 0;
    for (uint32_t i = 0; i < m.shapes && i < kShapeWords * 64u; ++i) {
        if (((mask[i / 64u] >> (i % 64u)) & 1ull) == 0ull) {
            continue;
        }
        if (used + 48u >= size) {
            std::snprintf(out + used, size - used, ",...");
            return;
        }
        const uint32_t entry = m.dic + 8u + (i + 1u) * 16u;
        char shapeName[40] = "?";
        if (Memory::Contains(entry, 16u)) {
            const uint32_t nameAddr = m.dic + MemoryInline::FlatRead32(entry + 8u);
            if (Memory::Contains(nameAddr, 1u)) {
                for (size_t k = 0; k + 1 < sizeof(shapeName); ++k) {
                    const char ch = Memory::Contains(nameAddr + static_cast<uint32_t>(k), 1u)
                                        ? static_cast<char>(MemoryInline::FlatRead8(nameAddr + static_cast<uint32_t>(k)))
                                        : 0;
                    shapeName[k] = ch;
                    shapeName[k + 1] = 0;
                    if (ch == 0) {
                        break;
                    }
                }
            }
        }
        used += static_cast<size_t>(std::snprintf(out + used, size - used, "%s%s", used ? "," : "", shapeName));
    }
}
} // namespace

namespace mkw::vr {

void WsrVRShapeCensusRegister(uint32_t scnObj) noexcept {
    const int32_t scene = WsrVRCurrentSceneId();
    if (scene != 4) {
        g_shapeCensusLeft.store(true, std::memory_order_relaxed);
        g_shapeVisLeft.store(true, std::memory_order_relaxed);
        g_envDrawLeft.store(true, std::memory_order_relaxed);
        return;
    }
    if (!WsrVRShapeCensusEnabled()) {
        return;
    }
    if (scnObj == 0u || !Memory::Contains(scnObj + 0xE8u, 4u)) {
        return;
    }
    const uint32_t resMdl = MemoryInline::FlatRead32(scnObj + 0xE8u);
    if (!Memory::Contains(resMdl, 0x50u) || MemoryInline::FlatRead32(resMdl) != 0x4D444C30u) {
        return;
    }
    std::lock_guard<std::mutex> lock(g_shapeMutex);
    const bool leftSwordplay = g_shapeCensusLeft.exchange(false, std::memory_order_relaxed);
    if (g_shapeScene != scene || leftSwordplay) {
        ResetShapeCensusLocked(scene);
    }
    if (g_shapeModelByRes.count(resMdl) != 0u || g_shapeModels.size() >= 1024u) {
        return;
    }
    // Every ResMdl seen gets a slot (shapes = 0 when its shape table is unreadable) so the slot
    // indices in g_shapeByDl stay in step with g_shapeModels.
    const uint32_t index = static_cast<uint32_t>(g_shapeModels.size());
    g_shapeModelByRes.emplace(resMdl, index);
    g_shapeModels.emplace_back();
    ShapeModel& m = g_shapeModels.back();
    m.resMdl = resMdl;
    CensusModelName(scnObj, m.name, sizeof(m.name));
    const int32_t shpSec = static_cast<int32_t>(MemoryInline::FlatRead32(resMdl + 0x38u));
    if (shpSec <= 0) {
        return;
    }
    const uint32_t dic = resMdl + static_cast<uint32_t>(shpSec);
    const uint32_t count = Memory::Contains(dic, 8u) ? MemoryInline::FlatRead32(dic + 4u) : 0u;
    if (count == 0u || count > 4096u || !Memory::Contains(dic, 24u + count * 16u)) {
        return;
    }
    m.dic = dic;
    m.shapes = std::min<uint32_t>(count, kShapeWords * 64u);
    uint32_t mapped = 0;
    for (uint32_t i = 0; i < m.shapes; ++i) {
        const uint32_t entry = dic + 8u + (i + 1u) * 16u;
        const uint32_t shp = dic + MemoryInline::FlatRead32(entry + 12u);
        if (!Memory::Contains(shp, 0x40u) ||
            shp + MemoryInline::FlatRead32(shp + 0x4u) != resMdl) {
            continue;
        }
        const uint32_t tag = shp + 0x24u;
        const uint32_t dl = tag + MemoryInline::FlatRead32(tag + 0x8u);
        if (!Memory::Contains(dl, 1u)) {
            continue;
        }
        g_shapeByDl[ShapeDlKey(dl)] = (index << 8) | i;
        ++mapped;
    }
    if (g_shapeLines < 2500u) {
        ++g_shapeLines;
        std::fprintf(stderr, "[wsr-vr] shape-draw register %s resMdl=0x%08X shapes=%u mapped=%u\n", m.name, resMdl,
                     count, mapped);
    }
}

void WsrVRShapeCensusNoteDisplayList(uint32_t listAddr) noexcept {
    if (WsrVRCurrentSceneId() != 4 || !WsrVRShapeCensusEnabled()) {
        return;
    }
    std::lock_guard<std::mutex> lock(g_shapeMutex);
    const auto it = g_shapeByDl.find(ShapeDlKey(listAddr));
    if (it == g_shapeByDl.end()) {
        ++g_shapeUnmatched;
        return;
    }
    ++g_shapeMatched;
    const uint32_t model = it->second >> 8;
    const uint32_t shape = it->second & 0xFFu;
    if (model < g_shapeModels.size()) {
        g_shapeModels[model].cur[shape / 64u] |= 1ull << (shape % 64u);
    }
}

void WsrVRShapeCensusFrameEnd() noexcept {
    if (WsrVRCurrentSceneId() != 4 || !WsrVRShapeCensusEnabled()) {
        return;
    }
    std::vector<ShapeLog> logs;
    std::vector<ShapeModel> snapshot;
    bool stat = false;
    uint64_t frames = 0, matched = 0, unmatched = 0;
    size_t models = 0;
    {
        std::lock_guard<std::mutex> lock(g_shapeMutex);
        ++g_shapeFrames;
        for (uint32_t mi = 0; mi < g_shapeModels.size(); ++mi) {
            ShapeModel& m = g_shapeModels[mi];
            const bool any = AnyBits(m.cur);
            for (uint32_t w = 0; w < kShapeWords; ++w) {
                m.ever[w] |= m.cur[w];
            }
            bool stable = true, changed = false;
            for (uint32_t w = 0; w < kShapeWords; ++w) {
                stable = stable && m.cur[w] == m.prev[w];
                changed = changed || m.cur[w] != m.logged[w];
            }
            if (stable && changed && (any || m.loggedAny)) {
                ShapeLog l{};
                l.model = mi;
                bool missingAny = false;
                for (uint32_t w = 0; w < kShapeWords; ++w) {
                    l.cur[w] = m.cur[w];
                    l.missing[w] = m.ever[w] & ~m.cur[w];
                    l.returned[w] = m.loggedAny ? (m.cur[w] & ~m.logged[w]) : 0ull;
                    missingAny = missingAny || l.missing[w] != 0ull;
                }
                // A model's first stable frame is only logged when part of it has already gone.
                if ((m.loggedAny || missingAny) && m.lines < 80u && g_shapeLines < 2500u) {
                    ++m.lines;
                    ++g_shapeLines;
                    logs.push_back(l);
                }
                for (uint32_t w = 0; w < kShapeWords; ++w) {
                    m.logged[w] = m.cur[w];
                }
                m.loggedAny = true;
            }
            for (uint32_t w = 0; w < kShapeWords; ++w) {
                m.prev[w] = m.cur[w];
                m.cur[w] = 0ull;
            }
        }
        const int64_t now = CensusNowMs();
        if (now - g_shapeLastStatMs >= 5000 && g_shapeStatLines < 200u) {
            g_shapeLastStatMs = now;
            ++g_shapeStatLines;
            stat = true;
            frames = g_shapeFrames;
            matched = g_shapeMatched;
            unmatched = g_shapeUnmatched;
            models = g_shapeModels.size();
            g_shapeFrames = 0;
            g_shapeMatched = 0;
            g_shapeUnmatched = 0;
        }
        if (!logs.empty()) {
            snapshot = g_shapeModels;
        }
    }
    if (stat && frames != 0u) {
        std::fprintf(stderr,
                     "[wsr-vr] shape-draw stats frames=%llu shape-DL calls/frame=%.1f other-DL calls/frame=%.1f "
                     "models=%zu\n",
                     static_cast<unsigned long long>(frames), static_cast<double>(matched) / static_cast<double>(frames),
                     static_cast<double>(unmatched) / static_cast<double>(frames), models);
    }
    if (logs.empty()) {
        return;
    }
    float cam[3] = {0.0f, 0.0f, 0.0f}, fwd[3] = {0.0f, 0.0f, 0.0f};
    Mtx34 v{};
    if (MkwVRReadSceneView(v)) {
        cam[0] = -(v[0] * v[3] + v[4] * v[7] + v[8] * v[11]);
        cam[1] = -(v[1] * v[3] + v[5] * v[7] + v[9] * v[11]);
        cam[2] = -(v[2] * v[3] + v[6] * v[7] + v[10] * v[11]);
        fwd[0] = -v[8];
        fwd[1] = -v[9];
        fwd[2] = -v[10];
    }
    for (const ShapeLog& l : logs) {
        const ShapeModel& m = snapshot[l.model];
        char missing[720];
        char returned[480];
        AppendShapeNames(m, l.missing, missing, sizeof(missing));
        AppendShapeNames(m, l.returned, returned, sizeof(returned));
        std::fprintf(stderr,
                     "[wsr-vr] shape-draw t=%.1fs %s resMdl=0x%08X drawn=%u/%u missing=%u [%s] returned=%u [%s] "
                     "gameCam=(%.1f,%.1f,%.1f) camFwd=(%.2f,%.2f,%.2f)\n",
                     static_cast<double>(CensusNowMs()) / 1000.0, m.name, m.resMdl, PopCount(l.cur), m.shapes,
                     PopCount(l.missing), missing, PopCount(l.returned), returned, cam[0], cam[1], cam[2], fwd[0], fwd[1],
                     fwd[2]);
    }
}

} // namespace mkw::vr

// RP model "set shape visible" (func_802511DC, unnamed in MAP.txt; RPGrpModelG3d vtable at
// 0x806BA2F0, slot +0x40, next to the node setter 0x80251A58 at +0x38). r3 = RP model, r4 = shape
// index, r5 = visible. It reads ScnMdl = *(*(r3+68)) when *(*(r3+68)+4) is 0 or 1, ResMdl =
// *(ScnMdl+0xE8) (232), takes ResMdl::GetResShp (0x8016C420) and clears (r5 != 0) or sets (r5 == 0)
// ResShpData.flag bit 1 (FLAG_INVISIBLE, +0x34 = 52; refs/ogws g3d_resshp.h). WSR's
// DrawResMdlLoop (0x80187250) skips a shape whose flag & 2 is set. The shape-draw census
// (base_1797203552) showed the game hiding WS2_swf_stadium (6..54 of 96 drawn), WS2_swf_avatarC
// and WS2_common_island (17..106 of 236) shapes by its flat camera: everything behind or beside
// it, e.g. all of stand section 4 behind the duel camera.
//
// Fix: in Swordplay with VR culling off and a headset session, a hide request for an
// environment model (stadium, crowd, island, sea, backdrop) is turned into a show when the shape
// is visible at the call or the game has shown it before in this scene, so world geometry stays.
// Shapes the game never shows (flagged invisible in the resource and never shown) stay hidden.
// No `_traits.h` binding and no static bl caller (only the vtable), so the registry wrapper sees
// every call. TEMP logging per (caller, model, visible) at power-of-two counts.
namespace {
struct ShapeVisCaller {
    uint32_t lr = 0;
    uint32_t resMdl = 0;
    uint32_t visible = 0;
    uint32_t count = 0;
    uint32_t kept = 0;
};
std::array<ShapeVisCaller, 256> g_shapeVisCallers{};
std::unordered_set<uint64_t> g_shapeVisShown;
int32_t g_shapeVisScene = -1;
uint32_t g_shapeVisLines = 0;

bool IsVrWorldEnvModel(const char* name) noexcept {
    static constexpr const char* kPrefixes[] = {"WS2_swf_stadium", "WS2_swf_avatar", "WS2_common_island",
                                                "WS2_common_sea",  "WS2_common_vr",  "WS2_common_under"};
    for (const char* p : kPrefixes) {
        if (std::strncmp(name, p, std::strlen(p)) == 0) {
            return true;
        }
    }
    return false;
}

uint32_t ShapeAddr(uint32_t resMdl, uint32_t index, uint32_t& dicOut) noexcept {
    dicOut = 0;
    if (!Memory::Contains(resMdl, 0x50u)) {
        return 0;
    }
    const int32_t shpSec = static_cast<int32_t>(MemoryInline::FlatRead32(resMdl + 0x38u));
    if (shpSec <= 0) {
        return 0;
    }
    const uint32_t dic = resMdl + static_cast<uint32_t>(shpSec);
    const uint32_t count = Memory::Contains(dic, 8u) ? MemoryInline::FlatRead32(dic + 4u) : 0u;
    if (index >= count || !Memory::Contains(dic + 8u + (index + 1u) * 16u, 16u)) {
        return 0;
    }
    dicOut = dic;
    const uint32_t entry = dic + 8u + (index + 1u) * 16u;
    const uint32_t shp = dic + MemoryInline::FlatRead32(entry + 12u);
    return Memory::Contains(shp, 0x40u) && shp + MemoryInline::FlatRead32(shp + 0x4u) == resMdl ? shp : 0u;
}
} // namespace

extern "C" void WsrRpModelSetShapeVisible_802511dc(CpuContext* ctx) {
    const int32_t scene = mkw::vr::WsrVRCurrentSceneId();
    const uint32_t model = ctx->gpr[3];
    const uint32_t index = ctx->gpr[4];
    const uint32_t visible = ctx->gpr[5];
    // TEMP (Bowling, scene 9, logging only; user run base_1797482978: player's-lane pins invisible,
    // hall sides black): which models and shapes the game shows/hides through this setter, per
    // (caller, model, shape, visible) at power-of-two counts, 300 lines. Model lookup as below.
    if (scene == 9 && Memory::Contains(model + 68u, 4u)) {
        static std::unordered_map<uint64_t, uint32_t> s_bwlCounts;
        static uint32_t s_bwlLines = 0;
        const uint32_t holder = MemoryInline::FlatRead32(model + 68u);
        const uint32_t kind = Memory::Contains(holder, 8u) ? MemoryInline::FlatRead32(holder + 4u) : 2u;
        const uint32_t scnMdl = kind <= 1u ? MemoryInline::FlatRead32(holder) : 0u;
        char name[40] = "?";
        if (scnMdl != 0u && Memory::Contains(scnMdl + 0xE8u, 4u)) {
            CensusModelName(scnMdl, name, sizeof(name));
        }
        const uint32_t lr = static_cast<uint32_t>(ctx->lr);
        const uint64_t key = (static_cast<uint64_t>(lr) << 32) ^ (static_cast<uint64_t>(scnMdl) << 8) ^
                             (static_cast<uint64_t>(index & 0x7Fu) << 1) ^ (visible != 0u ? 1u : 0u);
        const uint32_t n = ++s_bwlCounts[key];
        if ((n & (n - 1u)) == 0u && n <= 65536u && s_bwlLines < 300u) {
            ++s_bwlLines;
            std::fprintf(stderr, "[wsr-vr] bwl-shapevis lr=0x%08X model=0x%08X scnMdl=0x%08X name=%s shape=%u visible=%u n=%u\n",
                         lr, model, scnMdl, name, index, visible, n);
        }
    }
    if (scene == 4 && Memory::Contains(model + 68u, 4u)) {
        const bool leftSwordplay = g_shapeVisLeft.exchange(false, std::memory_order_relaxed);
        if (g_shapeVisScene != scene || leftSwordplay) {
            g_shapeVisScene = scene;
            g_shapeVisShown.clear();
        }
        const uint32_t holder = MemoryInline::FlatRead32(model + 68u);
        const uint32_t kind = Memory::Contains(holder, 8u) ? MemoryInline::FlatRead32(holder + 4u) : 2u;
        const uint32_t scnMdl = kind <= 1u ? MemoryInline::FlatRead32(holder) : 0u;
        const uint32_t resMdl = Memory::Contains(scnMdl + 0xE8u, 4u) ? MemoryInline::FlatRead32(scnMdl + 0xE8u) : 0u;
        uint32_t dic = 0;
        const uint32_t shp = ShapeAddr(resMdl, index, dic);
        if (shp != 0u) {
            const uint64_t key = (static_cast<uint64_t>(resMdl) << 32) | index;
            const bool visibleNow = (MemoryInline::FlatRead32(shp + 0x34u) & 2u) == 0u;
            char name[40];
            CensusModelName(scnMdl, name, sizeof(name));
            bool kept = false;
            if (visible != 0u) {
                g_shapeVisShown.insert(key);
            } else if (!mkw::vr::MkwVRObjectCullingEnabled() && mkw::vr::MkwVRPolicySessionActive() &&
                       IsVrWorldEnvModel(name) && (visibleNow || g_shapeVisShown.count(key) != 0u)) {
                ctx->gpr[5] = 1u;
                kept = true;
            }
            const uint32_t lr = static_cast<uint32_t>(ctx->lr);
            ShapeVisCaller* rec = nullptr;
            for (auto& r : g_shapeVisCallers) {
                if (r.lr == lr && r.resMdl == resMdl && r.visible == (visible != 0u ? 1u : 0u)) {
                    rec = &r;
                    break;
                }
                if (r.lr == 0u) {
                    r.lr = lr;
                    r.resMdl = resMdl;
                    r.visible = visible != 0u ? 1u : 0u;
                    rec = &r;
                    break;
                }
            }
            if (rec != nullptr) {
                ++rec->count;
                rec->kept += kept ? 1u : 0u;
                if ((rec->count & (rec->count - 1u)) == 0u && rec->count <= 65536u && g_shapeVisLines < 1500u) {
                    ++g_shapeVisLines;
                    uint32_t chain[2] = {0u, 0u};
                    uint32_t frame = static_cast<uint32_t>(ctx->gpr[1]);
                    for (uint32_t& c : chain) {
                        if (!Memory::Contains(frame, 8u)) {
                            break;
                        }
                        frame = MemoryInline::FlatRead32(frame);
                        if (!Memory::Contains(frame + 4u, 4u)) {
                            break;
                        }
                        c = MemoryInline::FlatRead32(frame + 4u);
                    }
                    char shapeName[40] = "?";
                    const uint32_t entry = dic + 8u + (index + 1u) * 16u;
                    const uint32_t nameAddr = dic + MemoryInline::FlatRead32(entry + 8u);
                    for (uint32_t k = 0; k + 1u < sizeof(shapeName) && Memory::Contains(nameAddr + k, 1u); ++k) {
                        shapeName[k] = static_cast<char>(MemoryInline::FlatRead8(nameAddr + k));
                        shapeName[k + 1] = 0;
                        if (shapeName[k] == 0) {
                            break;
                        }
                    }
                    std::fprintf(stderr,
                                 "[wsr-vr] shape-vis t=%.1fs caller=0x%08X <- 0x%08X <- 0x%08X %s shape=%u:%s %s "
                                 "count=%u kept-visible=%u\n",
                                 static_cast<double>(CensusNowMs()) / 1000.0, lr - 4u, chain[0], chain[1], name, index,
                                 shapeName, visible != 0u ? "show" : "hide", rec->count, rec->kept);
                }
            }
        }
    }
    MKW_GUEST_FUNC(802511DC)(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x802511DC, WsrRpModelSetShapeVisible_802511dc, "WsrRpModelSetShapeVisible_802511dc");

// TEMP draw-time probe + fix for environment models (Swordplay). The shape-visible setter
// (0x802511DC) logged 0 calls in base_1797207030 while the census still showed stadium parts
// missing, and no other writer of ResShpData.flag bit 1 runs per frame. So this samples, at the
// moment the model draws (ScnMdlSimple/ScnMdl::G3dProc task 6 DRAW_OPA / 7 DRAW_XLU, refs/ogws
// g3d_obj.h), every input DrawResMdlLoop (0x80187250) and SetUpMdlZ (0x801877D0) use to skip a
// DRAW op (8 bytes: op 4, mat idx at +1, shape idx at +3, node idx at +5; loop stride 8 verified in
// func_80187250):
//   - the bytecode pointer: ScnMdlSimple mpByteCodeDrawOpa +0x110 / DrawXlu +0x114 (refs/ogws
//     g3d_scnmdlsmpl.h; read as r7 = *(obj+272) before bl DrawResMdlDirectly in func_8018FCD0),
//     compared with the ResMdl's own "DrawOpa"/"DrawXlu" bytecode (bytecode ResDic at ResMdl+0x10);
//   - ResNodeData.flags & 0x100 (+0x14) per DRAW node, ResShpData.flag & 2 (+0x34) per DRAW shape;
//   - for ScnMdl, DrawResMdlReplacement.visArray (ScnMdl+0x144) per DRAW node;
//   - the ScnObj callback (mpFuncObjExec +0xD4, timing +0xD8, exec-op mask +0xDA; vtable +0x18
//     DRAW_OPA / +0x1C DRAW_XLU), called by G3dProc just before DrawResMdlDirectly.
// Logs `[wsr-vr] env-draw ...` when that state changes for a (model, task).
// Fix (VR session, culling off, environment model): for the duration of this draw only, a DRAW op
// whose shape is "eligible" (drawn earlier in this Swordplay scene per the shape census, or seen
// passing all three checks at an earlier draw) gets its node flag, shape flag and visArray byte
// forced visible; if the bytecode pointer is outside the ResMdl, the ResMdl's own bytecode is
// used instead. Everything is restored right after the draw (only where the value still equals
// what the fix wrote).
namespace {
struct EnvDrawRec {
    uint32_t obj = 0;
    uint32_t task = 0;
    uint32_t bc = 0;
    uint32_t draws = 0;
    uint32_t byNode = 0;
    uint32_t byShape = 0;
    uint32_t byVis = 0;
    uint32_t cbFn = 0;
    uint32_t lines = 0;
    bool logged = false;
};
std::array<EnvDrawRec, 192> g_envDraw{};
std::unordered_set<uint64_t> g_envEligible;
uint32_t g_envDrawLines = 0;
uint64_t g_envForcedOps = 0;
uint64_t g_envSwappedBc = 0;
int64_t g_envStatMs = 0;

uint32_t ResMdlByteCode(uint32_t resMdl, const char* want) noexcept {
    const int32_t sec = static_cast<int32_t>(MemoryInline::FlatRead32(resMdl + 0x10u));
    if (sec <= 0) {
        return 0;
    }
    const uint32_t dic = resMdl + static_cast<uint32_t>(sec);
    const uint32_t count = Memory::Contains(dic, 8u) ? MemoryInline::FlatRead32(dic + 4u) : 0u;
    for (uint32_t i = 0; i < count && i < 16u; ++i) {
        const uint32_t entry = dic + 8u + (i + 1u) * 16u;
        if (!Memory::Contains(entry, 16u)) {
            return 0;
        }
        const uint32_t nameAddr = dic + MemoryInline::FlatRead32(entry + 8u);
        bool match = true;
        for (uint32_t k = 0;; ++k) {
            if (!Memory::Contains(nameAddr + k, 1u)) {
                match = false;
                break;
            }
            const char c = static_cast<char>(MemoryInline::FlatRead8(nameAddr + k));
            if (c != want[k]) {
                match = false;
                break;
            }
            if (c == 0) {
                break;
            }
        }
        if (match) {
            return dic + MemoryInline::FlatRead32(entry + 12u);
        }
    }
    return 0;
}

uint32_t ResDicData(uint32_t resMdl, uint32_t secOffset, uint32_t index) noexcept {
    const int32_t sec = static_cast<int32_t>(MemoryInline::FlatRead32(resMdl + secOffset));
    if (sec <= 0) {
        return 0;
    }
    const uint32_t dic = resMdl + static_cast<uint32_t>(sec);
    const uint32_t count = Memory::Contains(dic, 8u) ? MemoryInline::FlatRead32(dic + 4u) : 0u;
    const uint32_t entry = dic + 8u + (index + 1u) * 16u;
    if (index >= count || !Memory::Contains(entry, 16u)) {
        return 0;
    }
    return dic + MemoryInline::FlatRead32(entry + 12u);
}

void ResDicName(uint32_t resMdl, uint32_t secOffset, uint32_t index, char* out, size_t size) noexcept {
    out[0] = 0;
    const int32_t sec = static_cast<int32_t>(MemoryInline::FlatRead32(resMdl + secOffset));
    if (sec <= 0) {
        return;
    }
    const uint32_t dic = resMdl + static_cast<uint32_t>(sec);
    const uint32_t entry = dic + 8u + (index + 1u) * 16u;
    if (!Memory::Contains(entry, 16u)) {
        return;
    }
    const uint32_t nameAddr = dic + MemoryInline::FlatRead32(entry + 8u);
    for (uint32_t k = 0; k + 1u < size && Memory::Contains(nameAddr + k, 1u); ++k) {
        out[k] = static_cast<char>(MemoryInline::FlatRead8(nameAddr + k));
        out[k + 1] = 0;
        if (out[k] == 0) {
            break;
        }
    }
}

// Bowling hall show-all, draw side. With both halves shown (WsrRpModelApplyHideFlag_8024e174), shapes
// both models carry would draw twice (z-fighting, doubled reflections and shadows). Shape lists from the
// disc (Stage/BwlScene/Normal.carc, G3D/bwg_field.brres, shape name :: vertex array, vertex bounds):
//   bwg_field (26): the back half (z 27..160: chairs, tables, counter, back roof, carpet, back lights,
//     ball racks, all lanes' ball conveyers) plus the shared lane area.
//   bwg_field_front (18): the lane area plus the pin end (front screen, pin spots, inside wall, front roof,
//     front lights) and only the player's ball conveyer (x 5..13).
// While first-person, bwg_field skips its copies of the shared lane area: polygon4 (ball_return_cap),
// polygon21 (ball_return_cap_mirror), polygon57/58 (floor lane_stand / lane), polygon59 (gater),
// polygon129 (foul line), polygon231 (roof_front_mirror), polygon232 (z_clear); and bwg_field_front skips
// polygon0..3 (the player's conveyer, also in bwg_field's all-lanes conveyer). Hidden by ResShpData
// FLAG_INVISIBLE (+0x34 bit 1, as the RP part culler) for this draw only and restored after.
void BowlHallDrawPre(uint32_t obj, uint32_t task, std::vector<EnvDrawRestore>& restore) noexcept {
    // Both halves are queued in first-person by BowlHallQueueFill (0x80252924 wrapper).
    constexpr bool kBowlHallBothShown = true;
    if (!kBowlHallBothShown || (task != 6u && task != 7u) || obj == 0u || !mkw::vr::WsrVRBowlFirstPersonActive() ||
        mkw::vr::MkwVRObjectCullingEnabled() || !Memory::Contains(obj + 0xE8u, 4u)) {
        return;
    }
    const uint32_t resMdl = MemoryInline::FlatRead32(obj + 0xE8u);
    if (!Memory::Contains(resMdl, 0x50u) || MemoryInline::FlatRead32(resMdl) != 0x4D444C30u) {
        return;
    }
    char name[40];
    CensusModelName(obj, name, sizeof(name));
    static const char* const kField[] = {"polygon4",  "polygon21",  "polygon57",  "polygon58",
                                         "polygon59", "polygon129", "polygon231", "polygon232"};
    static const char* const kFront[] = {"polygon0", "polygon1", "polygon2", "polygon3"};
    const char* const* list = nullptr;
    size_t count = 0;
    if (std::strcmp(name, "bwg_field") == 0) {
        list = kField;
        count = sizeof(kField) / sizeof(kField[0]);
    } else if (std::strcmp(name, "bwg_field_front") == 0) {
        list = kFront;
        count = sizeof(kFront) / sizeof(kFront[0]);
    } else {
        return;
    }
    const int32_t sec = static_cast<int32_t>(MemoryInline::FlatRead32(resMdl + 0x38u));
    if (sec <= 0) {
        return;
    }
    const uint32_t dic = resMdl + static_cast<uint32_t>(sec);
    const uint32_t shapes = Memory::Contains(dic, 8u) ? MemoryInline::FlatRead32(dic + 4u) : 0u;
    uint32_t hidden = 0;
    for (uint32_t i = 0; i < shapes && i < 64u; ++i) {
        char shpName[24];
        ResDicName(resMdl, 0x38u, i, shpName, sizeof(shpName));
        bool match = false;
        for (size_t k = 0; k < count && !match; ++k) {
            match = std::strcmp(shpName, list[k]) == 0;
        }
        const uint32_t shp = match ? ResDicData(resMdl, 0x38u, i) : 0u;
        if (shp == 0u || !Memory::Contains(shp + 0x34u, 4u)) {
            continue;
        }
        const uint32_t flags = MemoryInline::FlatRead32(shp + 0x34u);
        if ((flags & 2u) == 0u) {
            restore.push_back({shp + 0x34u, flags, flags | 2u, 4u});
            MemoryInline::FlatWrite32(shp + 0x34u, flags | 2u);
            ++hidden;
        }
    }
    if (task == 6u) {
        // TEMP: within one draw pass (calls under 4 ms apart) which half came first.
        static bool s_lastFront = false;
        static uint32_t s_right = 0, s_wrong = 0;
        static int64_t s_ms = 0;
        static std::chrono::steady_clock::time_point s_last{};
        const bool front = std::strcmp(name, "bwg_field_front") == 0;
        const auto tNow = std::chrono::steady_clock::now();
        if (tNow - s_last < std::chrono::milliseconds(4) && front != s_lastFront) {
            ++(s_lastFront ? s_right : s_wrong);
        }
        s_last = tNow;
        s_lastFront = front;
        if (CensusNowMs() - s_ms >= 10000) {
            s_ms = CensusNowMs();
            std::fprintf(stderr, "[wsr-vr] bwl-behind opaque order: front first %u, field first %u\n", s_right, s_wrong);
        }
    }
    static uint32_t s_lines = 0;
    if (s_lines < 4u) {
        ++s_lines;
        std::fprintf(stderr, "[wsr-vr] bwl-hall draw %s %s: %u duplicate shapes skipped\n", name,
                     task == 6u ? "OPA" : "XLU", hidden);
    }
}

// TEMP Bowling (scene 9) draw-time probe, logging only. User, runs base_1797482978 / 1797525280: the hall
// beside and behind the bowler is black in the headset, and "throwing the ball backwards renders behind
// the player and partially unrenders the lanes", so something follows the game camera. bwl-shpflag saw
// no ResShp FLAG_INVISIBLE at calc time and bwg_field has only 2 nodes, so this looks at the draw itself:
// per hall/pin model and task (6 OPA, 7 XLU), the draw bytecode (ScnMdl +0x110/+0x114, as EnvDrawPre)
// against the ResMdl's own DrawOpa/DrawXlu, the shapes it draws and how many of them are hidden by node
// (ResNode flag +0x14 bit 0x100 clear), shape (ResShp +0x34 bit 1) or copied vis (ScnMdl +0x144). Logged
// on change, 200 lines; every 2 s a count of draws per model with the game camera position, 120 lines.
// TEMP Table Tennis (scene 11): the ball never reached the posture observer 0x8018F6C0 (run
// base_1797530824: no WS2_png_ball in png-census). At draw time (G3dProc task 6/7 = DRAW_OPA/XLU),
// each (name, obj) with "ball" in its name: first draw, then every 30th, with WORLD (+0x3C) and VIEW
// (+0x6C) translations and the ScnObj class (ScnMdl / ScnMdlSimple wrapper), 200 lines.
void PngDrawProbe(uint32_t obj, uint32_t task, bool scnMdl) noexcept {
    if ((task != 6u && task != 7u) || obj == 0u || mkw::vr::WsrVRCurrentSceneId() != 11 ||
        !Memory::Contains(obj + 0x3Cu, 0x60u) || !Memory::Contains(obj + 0xE8u, 4u)) {
        return;
    }
    const uint32_t resMdl = MemoryInline::FlatRead32(obj + 0xE8u);
    if (!Memory::Contains(resMdl, 0x50u) || MemoryInline::FlatRead32(resMdl) != 0x4D444C30u) {
        return;
    }
    char name[40];
    CensusModelName(obj, name, sizeof(name));
    if (std::strstr(name, "ball") == nullptr && std::strstr(name, "Ball") == nullptr) {
        return;
    }
    static std::mutex s_mutex;
    static std::array<uint32_t, 16> s_obj{};
    static std::array<uint32_t, 16> s_count{};
    static uint32_t s_lines = 0u;
    std::lock_guard<std::mutex> lock(s_mutex);
    for (size_t k = 0; k < s_obj.size(); ++k) {
        if (s_obj[k] != obj && s_obj[k] != 0u) {
            continue;
        }
        s_obj[k] = obj;
        const uint32_t n = s_count[k]++;
        if ((n % 30u) == 0u && s_lines < 200u) {
            ++s_lines;
            std::fprintf(stderr,
                         "[wsr-vr] png-balldraw obj=0x%08X name=%s %s task=%u n=%u world=(%.2f,%.2f,%.2f) "
                         "view=(%.2f,%.2f,%.2f) flags=0x%08X\n",
                         obj, name, scnMdl ? "ScnMdl" : "ScnMdlSimple", task, n, Memory::ReadFloat32(obj + 0x3Cu + 12u),
                         Memory::ReadFloat32(obj + 0x3Cu + 28u), Memory::ReadFloat32(obj + 0x3Cu + 44u),
                         Memory::ReadFloat32(obj + 0x6Cu + 12u), Memory::ReadFloat32(obj + 0x6Cu + 28u),
                         Memory::ReadFloat32(obj + 0x6Cu + 44u), MemoryInline::FlatRead32(obj + 0xCCu));
        }
        return;
    }
}

// Table Tennis (scene 11) replay and point wipes. User, run base_1797531832: "There's some red and black
// floating things sometimes, particularly during replays" (big red/black Mii-like shapes in the sky over the
// opponent's end, at the "2 bounces" / "Game" / "Replay" moments). png-census: wipe_replay (bbox 4.58 u) and
// wipe_slide are posed with Table Tennis's 2D layout camera (identity rotation at (0, 0, 100)), i.e. they are
// screen-space overlays drawn in the 3D pass; in the headset they land in the world around the table's
// centre. While the first-person stance is shown, their opaque and translucent draws (G3dProc task 6/7) are
// skipped; flat frames (the VS card, the menus) still draw them. Also TEMP: the first draw and every 300th
// of each wipe / VS / WS2_ava* model in scene 11 is logged with its VIEW (+0x6C) translation (the layout
// camera gives z ~ -100) and flags, 150 lines, to check what else draws that way.
bool PngSkipWipeDraw(uint32_t obj, uint32_t task, bool scnMdl) noexcept {
    if ((task != 6u && task != 7u) || obj == 0u || mkw::vr::WsrVRCurrentSceneId() != 11 ||
        !Memory::Contains(obj + 0x3Cu, 0x60u) || !Memory::Contains(obj + 0xE8u, 4u)) {
        return false;
    }
    const uint32_t resMdl = MemoryInline::FlatRead32(obj + 0xE8u);
    if (!Memory::Contains(resMdl, 0x50u) || MemoryInline::FlatRead32(resMdl) != 0x4D444C30u) {
        return false;
    }
    char name[40];
    CensusModelName(obj, name, sizeof(name));
    const bool wipe = std::strncmp(name, "wipe_", 5) == 0;
    const bool probe = wipe || std::strcmp(name, "VS") == 0 || std::strncmp(name, "WS2_ava", 7) == 0;
    if (!probe) {
        return false;
    }
    if (std::strcmp(name, "VS") == 0) {
        mkw::vr::WsrVRPngNoteVsCard();
    }
    const bool skip = wipe && mkw::vr::WsrVRPngFirstPersonActive();
    static const bool s_pngOverlayLog = RuntimeConfigFile::DiagnosticsWsrShapeCensus();
    if (s_pngOverlayLog) {
        static std::mutex s_mutex;
        static std::array<uint32_t, 32> s_obj{};
        static std::array<uint32_t, 32> s_count{};
        static uint32_t s_lines = 0u;
        std::lock_guard<std::mutex> lock(s_mutex);
        for (size_t k = 0; k < s_obj.size(); ++k) {
            if (s_obj[k] != obj && s_obj[k] != 0u) {
                continue;
            }
            s_obj[k] = obj;
            const uint32_t n = s_count[k]++;
            if ((n % 300u) == 0u && s_lines < 150u) {
                ++s_lines;
                std::fprintf(stderr,
                             "[wsr-vr] png-overlay obj=0x%08X name=%s %s task=%u n=%u view=(%.2f,%.2f,%.2f) "
                             "world=(%.2f,%.2f,%.2f) flags=0x%08X %s\n",
                             obj, name, scnMdl ? "ScnMdl" : "ScnMdlSimple", task, n,
                             Memory::ReadFloat32(obj + 0x6Cu + 12u), Memory::ReadFloat32(obj + 0x6Cu + 28u),
                             Memory::ReadFloat32(obj + 0x6Cu + 44u), Memory::ReadFloat32(obj + 0x3Cu + 12u),
                             Memory::ReadFloat32(obj + 0x3Cu + 28u), Memory::ReadFloat32(obj + 0x3Cu + 44u),
                             MemoryInline::FlatRead32(obj + 0xCCu), skip ? "SKIPPED" : "drawn");
            }
            break;
        }
    }
    return skip;
}

static float BwlPinF32(uint32_t addr) noexcept {
    if (!Memory::Contains(addr, 4u)) {
        return 0.0f;
    }
    const uint32_t bits = MemoryInline::FlatRead32(addr);
    float f;
    std::memcpy(&f, &bits, 4);
    return f;
}

void BowlDrawProbe(uint32_t obj, uint32_t task, bool scnMdl) noexcept {
    if ((task != 6u && task != 7u) || obj == 0u || mkw::vr::WsrVRCurrentSceneId() != 9 ||
        !Memory::Contains(obj + 0xE8u, 4u) || !Memory::Contains(obj + 0x144u, 4u)) {
        return;
    }
    const uint32_t resMdl = MemoryInline::FlatRead32(obj + 0xE8u);
    if (!Memory::Contains(resMdl, 0x50u) || MemoryInline::FlatRead32(resMdl) != 0x4D444C30u) {
        return;
    }
    char name[40];
    CensusModelName(obj, name, sizeof(name));
    if (std::strncmp(name, "bwg_", 4) != 0 && std::strncmp(name, "lane_alpha", 10) != 0 &&
        std::strncmp(name, "pin_", 4) != 0) {
        return;
    }
    struct Rec {
        uint32_t obj = 0, task = 0, bc = 0, draws = 0, hidden = 0, cbFn = 0, window = 0;
        char name[24] = {};
    };
    static std::array<Rec, 96> s_recs{};
    static uint32_t s_lines = 0, s_sumLines = 0;
    static int64_t s_sumMs = 0;
    const uint32_t bc = MemoryInline::FlatRead32(obj + (task == 6u ? 0x110u : 0x114u));
    const uint32_t resBc = ResMdlByteCode(resMdl, task == 6u ? "DrawOpa" : "DrawXlu");
    const uint32_t resSize = MemoryInline::FlatRead32(resMdl + 4u);
    const bool bcInRes = bc >= resMdl && bc < resMdl + resSize;
    const uint32_t visArray = scnMdl ? MemoryInline::FlatRead32(obj + 0x144u) : 0u;
    const uint32_t cb = MemoryInline::FlatRead32(obj + 0xD4u);
    const uint32_t cbMask = MemoryInline::FlatRead16(obj + 0xDAu);
    uint32_t cbFn = 0;
    if (cb != 0u && (cbMask & (task == 6u ? 0x10u : 0x20u)) != 0u && Memory::Contains(cb, 4u)) {
        const uint32_t vt = MemoryInline::FlatRead32(cb);
        cbFn = Memory::Contains(vt + (task == 6u ? 0x18u : 0x1Cu), 4u)
                   ? MemoryInline::FlatRead32(vt + (task == 6u ? 0x18u : 0x1Cu))
                   : 0xFFFFFFFFu;
    }
    uint32_t draws = 0, hidden = 0, resDraws = 0;
    char hiddenNames[256];
    size_t used = 0;
    hiddenNames[0] = 0;
    for (uint32_t p = bc, n = 0; bc != 0u && n < 1024u && Memory::Contains(p, 8u); p += 8u, ++n) {
        const uint32_t op = MemoryInline::FlatRead8(p);
        if (op == 1u) {
            break;
        }
        if (op != 4u) {
            continue;
        }
        const uint32_t shpIdx = (MemoryInline::FlatRead8(p + 3u) << 8) | MemoryInline::FlatRead8(p + 4u);
        const uint32_t nodeIdx = (MemoryInline::FlatRead8(p + 5u) << 8) | MemoryInline::FlatRead8(p + 6u);
        const uint32_t node = ResDicData(resMdl, 0x14u, nodeIdx);
        const uint32_t shp = ResDicData(resMdl, 0x38u, shpIdx);
        ++draws;
        if (node == 0u || shp == 0u || !Memory::Contains(node + 0x14u, 4u) || !Memory::Contains(shp + 0x34u, 4u)) {
            continue;
        }
        const bool nodeHidden = (MemoryInline::FlatRead32(node + 0x14u) & 0x100u) == 0u;
        const bool shpHidden = (MemoryInline::FlatRead32(shp + 0x34u) & 2u) != 0u;
        const bool visHidden = visArray != 0u && Memory::Contains(visArray + nodeIdx, 1u) &&
                               MemoryInline::FlatRead8(visArray + nodeIdx) == 0u;
        if (nodeHidden || shpHidden || visHidden) {
            ++hidden;
            if (used + 40u < sizeof(hiddenNames)) {
                char shpName[28];
                ResDicName(resMdl, 0x38u, shpIdx, shpName, sizeof(shpName));
                used += static_cast<size_t>(std::snprintf(hiddenNames + used, sizeof(hiddenNames) - used, "%s%s:%s%s%s",
                                                          used ? "," : "", shpName, nodeHidden ? "N" : "",
                                                          shpHidden ? "S" : "", visHidden ? "V" : ""));
            }
        }
    }
    for (uint32_t p = resBc, n = 0; resBc != 0u && n < 1024u && Memory::Contains(p, 8u); p += 8u, ++n) {
        const uint32_t op = MemoryInline::FlatRead8(p);
        if (op == 1u) {
            break;
        }
        resDraws += op == 4u ? 1u : 0u;
    }
    float cam[3] = {0.0f, 0.0f, 0.0f};
    mkw::vr::Mtx34 v{};
    if (mkw::vr::MkwVRReadSceneView(v)) {
        cam[0] = -(v[0] * v[3] + v[4] * v[7] + v[8] * v[11]);
        cam[1] = -(v[1] * v[3] + v[5] * v[7] + v[9] * v[11]);
        cam[2] = -(v[2] * v[3] + v[6] * v[7] + v[10] * v[11]);
    }
    Rec* rec = nullptr;
    for (auto& r : s_recs) {
        if (r.obj == obj && r.task == task) {
            rec = &r;
            break;
        }
        if (r.obj == 0u) {
            r.obj = obj;
            r.task = task;
            std::snprintf(r.name, sizeof(r.name), "%s", name);
            r.bc = 0xFFFFFFFFu;
            rec = &r;
            break;
        }
    }
    if (rec != nullptr) {
        ++rec->window;
        // Pins re-pose and redraw per pin, so log their changes only from the bytecode/hidden view.
        if ((rec->bc != bc || rec->draws != draws || rec->hidden != hidden || rec->cbFn != cbFn) && s_lines < 200u) {
            ++s_lines;
            std::fprintf(stderr,
                         "[wsr-vr] bwl-draw %s %s obj=0x%08X bc=0x%08X %s ops=%u/%u hidden=%u cbFn=0x%08X flags=0x%08X "
                         "gameCam=(%.1f,%.1f,%.1f) [%s]\n",
                         task == 6u ? "OPA" : "XLU", name, obj, bc, bcInRes ? "in-res" : "OUTSIDE-RES", draws, resDraws,
                         hidden, cbFn, MemoryInline::FlatRead32(obj + 0xCCu), cam[0], cam[1], cam[2], hiddenNames);
        }
        rec->bc = bc;
        rec->draws = draws;
        rec->hidden = hidden;
        rec->cbFn = cbFn;
    }
    {
        // TEMP bwl-pinvis (user, 2026-12-22: neighbour-lane pins "pop out as the ball goes down the lane" and are
        // physics bodies): every bwg_pin_* ScnMdl seen drawing (OPA) is registered; once a frame (on the one
        // bwg_field_pin OPA draw) pins that stopped drawing for 3 frames, or came back, are logged with their world
        // position (ScnMdl + 0x3C), ScnObj flags (+0xCC) and the game camera. 120 lines; lane counts every 2 s.
        struct PinVis {
            uint32_t obj = 0, lastFrame = 0;
            bool gone = false;
        };
        static std::array<PinVis, 320> s_pins{};
        static uint32_t s_frame = 0u, s_visLines = 0u, s_laneLines = 0u;
        static int64_t s_laneMs = 0;
        const bool isPinMdl = std::strncmp(name, "bwg_pin_", 8) == 0;
        if (isPinMdl && task == 6u) {
            for (auto& p : s_pins) {
                if (p.obj == obj || p.obj == 0u) {
                    p.obj = obj;
                    p.lastFrame = s_frame;
                    if (p.gone && s_visLines < 120u) {
                        ++s_visLines;
                        p.gone = false;
                        std::fprintf(stderr,
                                     "[wsr-vr] bwl-pinvis back obj=0x%08X %s x=%.1f z=%.1f flags=0x%08X gameCam=(%.1f,%.1f,%.1f)\n",
                                     obj, name, BwlPinF32(obj + 0x3Cu + 12u), BwlPinF32(obj + 0x3Cu + 44u),
                                     MemoryInline::FlatRead32(obj + 0xCCu), cam[0], cam[1], cam[2]);
                    }
                    p.gone = false;
                    break;
                }
            }
        }
        if (std::strcmp(name, "bwg_field_pin") == 0 && task == 6u) {
            ++s_frame;
            int lanes[13]{};
            for (auto& p : s_pins) {
                if (p.obj == 0u) {
                    break;
                }
                const float x = BwlPinF32(p.obj + 0x3Cu + 12u);
                const float z = BwlPinF32(p.obj + 0x3Cu + 44u);
                const bool drawn = s_frame - p.lastFrame <= 3u;
                const int lane = static_cast<int>(std::lround(x / 16.5f));
                if (drawn && lane >= -6 && lane <= 6) {
                    ++lanes[lane + 6];
                }
                if (!drawn && !p.gone) {
                    p.gone = true;
                    if (s_visLines < 120u) {
                        ++s_visLines;
                        std::fprintf(stderr,
                                     "[wsr-vr] bwl-pinvis gone obj=0x%08X x=%.1f z=%.1f flags=0x%08X gameCam=(%.1f,%.1f,%.1f)\n",
                                     p.obj, x, z, MemoryInline::FlatRead32(p.obj + 0xCCu), cam[0], cam[1], cam[2]);
                    }
                }
            }
            const int64_t nowMs = CensusNowMs();
            if (nowMs - s_laneMs >= 2000 && s_laneLines < 60u) {
                s_laneMs = nowMs;
                ++s_laneLines;
                char line[256];
                int u = std::snprintf(line, sizeof(line), "[wsr-vr] bwl-pinvis drawn by lane (x/16.5):");
                for (int i = 0; i < 13 && u > 0 && u < static_cast<int>(sizeof(line)) - 16; ++i) {
                    if (lanes[i] != 0) {
                        u += std::snprintf(line + u, sizeof(line) - u, " %+d:%d", i - 6, lanes[i]);
                    }
                }
                std::fprintf(stderr, "%s gameCam=(%.1f,%.1f,%.1f)\n", line, cam[0], cam[1], cam[2]);
            }
        }
    }
    if (std::strcmp(name, "bwg_field_pin") == 0 && task == 6u) {
        // TEMP bwl-pincam (user, 2026-12-22: side pins "pop out as the ball goes down the lane"): the camera the
        // static all-lanes pin model is drawn with (G3D camera matrix at draw time: 0x807C51F4, index u16 at +2,
        // matrix at +52 + index * 48, verified in func_801826D0), logged when it moves > 2 u, 80 lines.
        static float s_last[3] = {1.0e9f, 1.0e9f, 1.0e9f};
        static uint32_t s_pinCamLines = 0u;
        constexpr uint32_t kCamState = 0x807C51F4u;
        const uint32_t idx = Memory::Contains(kCamState + 2u, 2u) ? MemoryInline::FlatRead16(kCamState + 2u) : 0u;
        const uint32_t m = kCamState + 52u + idx * 48u;
        if (idx < 32u && Memory::Contains(m, 48u) && s_pinCamLines < 80u) {
            float c[12];
            for (uint32_t i = 0; i < 12u; ++i) {
                const uint32_t bits = MemoryInline::FlatRead32(m + i * 4u);
                std::memcpy(&c[i], &bits, 4);
            }
            const float px = -(c[0] * c[3] + c[4] * c[7] + c[8] * c[11]);
            const float py = -(c[1] * c[3] + c[5] * c[7] + c[9] * c[11]);
            const float pz = -(c[2] * c[3] + c[6] * c[7] + c[10] * c[11]);
            if (std::fabs(px - s_last[0]) + std::fabs(py - s_last[1]) + std::fabs(pz - s_last[2]) > 2.0f) {
                ++s_pinCamLines;
                s_last[0] = px;
                s_last[1] = py;
                s_last[2] = pz;
                std::fprintf(stderr,
                             "[wsr-vr] bwl-pincam bwg_field_pin drawn with cam idx %u at (%.1f,%.1f,%.1f) fwd=(%.2f,%.2f,%.2f) "
                             "sceneCam=(%.1f,%.1f,%.1f)\n",
                             idx, px, py, pz, -c[8], -c[9], -c[10], cam[0], cam[1], cam[2]);
            }
        }
    }
    const int64_t now = CensusNowMs();
    if (now - s_sumMs >= 2000 && s_sumLines < 120u) {
        s_sumMs = now;
        ++s_sumLines;
        char line[900];
        size_t n = static_cast<size_t>(std::snprintf(line, sizeof(line), "[wsr-vr] bwl-draw-sum gameCam=(%.1f,%.1f,%.1f)",
                                                     cam[0], cam[1], cam[2]));
        uint32_t pinDraws = 0;
        for (auto& r : s_recs) {
            if (r.obj != 0u && std::strncmp(r.name, "bwg_pin", 7) == 0) {
                pinDraws += r.window;
            }
        }
        n += static_cast<size_t>(std::snprintf(line + n, sizeof(line) - n, " pins=%u", pinDraws));
        for (auto& r : s_recs) {
            if (r.obj == 0u) {
                break;
            }
            if (std::strncmp(r.name, "bwg_pin", 7) != 0 && std::strncmp(r.name, "bwg_throwline", 13) != 0 &&
                std::strncmp(r.name, "bwg_ball", 8) != 0 && n + 40u < sizeof(line)) {
                n += static_cast<size_t>(std::snprintf(line + n, sizeof(line) - n, " %s/%s=%u", r.name,
                                                       r.task == 6u ? "O" : "X", r.window));
            }
            r.window = 0;
        }
        std::fprintf(stderr, "%s\n", line);
    }
}

void EnvDrawPre(uint32_t obj, uint32_t task, bool scnMdl, std::vector<EnvDrawRestore>& restore) noexcept {
    if ((task != 6u && task != 7u) || obj == 0u || mkw::vr::WsrVRCurrentSceneId() != 4 ||
        !Memory::Contains(obj + 0xE8u, 4u) || !Memory::Contains(obj + 0x144u, 4u)) {
        return;
    }
    const uint32_t resMdl = MemoryInline::FlatRead32(obj + 0xE8u);
    if (!Memory::Contains(resMdl, 0x50u) || MemoryInline::FlatRead32(resMdl) != 0x4D444C30u) {
        return;
    }
    char name[40];
    CensusModelName(obj, name, sizeof(name));
    if (!IsVrWorldEnvModel(name) && std::strncmp(name, "WS2_swf_stage", 13) != 0) {
        return;
    }
    if (g_envDrawLeft.exchange(false, std::memory_order_relaxed)) {
        g_envEligible.clear();
        for (auto& r : g_envDraw) {
            r = EnvDrawRec{};
        }
    }
    // The probe (log only) is cheap and stays on; the force-visible fix is superseded by the
    // part-culler bypass (0x802A7E10) and only runs with WSR_VR_CULL_DIAG=1.
    const bool fix = mkw::vr::WsrVRCullDiagEnabled() && !mkw::vr::MkwVRObjectCullingEnabled() &&
                     mkw::vr::MkwVRPolicySessionActive() && IsVrWorldEnvModel(name);
    const uint32_t bcField = obj + (task == 6u ? 0x110u : 0x114u);
    const uint32_t bc = MemoryInline::FlatRead32(bcField);
    const uint32_t resBc = ResMdlByteCode(resMdl, task == 6u ? "DrawOpa" : "DrawXlu");
    const uint32_t resSize = MemoryInline::FlatRead32(resMdl + 4u);
    const bool bcInRes = bc >= resMdl && bc < resMdl + resSize;
    const uint32_t visArray = scnMdl ? MemoryInline::FlatRead32(obj + 0x144u) : 0u;
    const uint32_t cb = MemoryInline::FlatRead32(obj + 0xD4u);
    const uint32_t cbMask = MemoryInline::FlatRead16(obj + 0xDAu);
    const uint32_t cbTiming = MemoryInline::FlatRead8(obj + 0xD8u);
    uint32_t cbFn = 0;
    if (cb != 0u && (cbMask & (task == 6u ? 0x10u : 0x20u)) != 0u && Memory::Contains(cb, 4u)) {
        const uint32_t vt = MemoryInline::FlatRead32(cb);
        cbFn = Memory::Contains(vt + (task == 6u ? 0x18u : 0x1Cu), 4u)
                   ? MemoryInline::FlatRead32(vt + (task == 6u ? 0x18u : 0x1Cu))
                   : 0xFFFFFFFFu;
    }
    uint64_t ever[kShapeWords] = {};
    {
        std::lock_guard<std::mutex> lock(g_shapeMutex);
        const auto it = g_shapeModelByRes.find(resMdl);
        if (it != g_shapeModelByRes.end() && it->second < g_shapeModels.size()) {
            for (uint32_t w = 0; w < kShapeWords; ++w) {
                ever[w] = g_shapeModels[it->second].ever[w];
            }
        }
    }
    // Survey the bytecode that is about to be drawn.
    uint32_t draws = 0, byNode = 0, byShape = 0, byVis = 0;
    char hiddenNames[384];
    size_t used = 0;
    hiddenNames[0] = 0;
    const auto survey = [&](uint32_t code, bool apply) {
        if (code == 0u) {
            return;
        }
        for (uint32_t p = code, n = 0; n < 1024u && Memory::Contains(p, 8u); p += 8u, ++n) {
            const uint32_t op = MemoryInline::FlatRead8(p);
            if (op == 1u) {
                break;
            }
            if (op != 4u) {
                continue;
            }
            const uint32_t shpIdx = (MemoryInline::FlatRead8(p + 3u) << 8) | MemoryInline::FlatRead8(p + 4u);
            const uint32_t nodeIdx = (MemoryInline::FlatRead8(p + 5u) << 8) | MemoryInline::FlatRead8(p + 6u);
            const uint32_t node = ResDicData(resMdl, 0x14u, nodeIdx);
            const uint32_t shp = ResDicData(resMdl, 0x38u, shpIdx);
            if (node == 0u || shp == 0u || !Memory::Contains(node + 0x14u, 4u) || !Memory::Contains(shp + 0x34u, 4u)) {
                continue;
            }
            const uint32_t nodeFlags = MemoryInline::FlatRead32(node + 0x14u);
            const uint32_t shpFlags = MemoryInline::FlatRead32(shp + 0x34u);
            const bool nodeHidden = (nodeFlags & 0x100u) == 0u;
            const bool shpHidden = (shpFlags & 2u) != 0u;
            const bool visHidden = visArray != 0u && Memory::Contains(visArray + nodeIdx, 1u) &&
                                   MemoryInline::FlatRead8(visArray + nodeIdx) == 0u;
            const uint64_t key = (static_cast<uint64_t>(resMdl) << 32) | shpIdx;
            if (!apply) {
                ++draws;
                byNode += nodeHidden ? 1u : 0u;
                byShape += shpHidden ? 1u : 0u;
                byVis += visHidden ? 1u : 0u;
                if (!nodeHidden && !shpHidden && !visHidden) {
                    g_envEligible.insert(key);
                } else if (used + 48u < sizeof(hiddenNames)) {
                    char shpName[40];
                    ResDicName(resMdl, 0x38u, shpIdx, shpName, sizeof(shpName));
                    used += static_cast<size_t>(std::snprintf(hiddenNames + used, sizeof(hiddenNames) - used,
                                                              "%s%s:%s%s%s", used ? "," : "", shpName,
                                                              nodeHidden ? "N" : "", shpHidden ? "S" : "",
                                                              visHidden ? "V" : ""));
                }
                continue;
            }
            const bool eligible = (shpIdx < kShapeWords * 64u && ((ever[shpIdx / 64u] >> (shpIdx % 64u)) & 1ull)) ||
                                  g_envEligible.count(key) != 0u;
            if (!eligible || (!nodeHidden && !shpHidden && !visHidden)) {
                continue;
            }
            ++g_envForcedOps;
            if (nodeHidden) {
                const uint32_t forced = nodeFlags | 0x100u;
                restore.push_back({node + 0x14u, nodeFlags, forced, 4u});
                MemoryInline::FlatWrite32(node + 0x14u, forced);
            }
            if (shpHidden) {
                const uint32_t forced = shpFlags & ~2u;
                restore.push_back({shp + 0x34u, shpFlags, forced, 4u});
                MemoryInline::FlatWrite32(shp + 0x34u, forced);
            }
            if (visHidden) {
                restore.push_back({visArray + nodeIdx, 0u, 1u, 1u});
                MemoryInline::FlatWrite8(visArray + nodeIdx, 1u);
            }
        }
    };
    survey(bc, false);
    uint32_t resDraws = 0;
    for (uint32_t p = resBc, n = 0; resBc != 0u && n < 1024u && Memory::Contains(p, 8u); p += 8u, ++n) {
        const uint32_t op = MemoryInline::FlatRead8(p);
        if (op == 1u) {
            break;
        }
        resDraws += op == 4u ? 1u : 0u;
    }
    // Log on change per (model, task).
    EnvDrawRec* rec = nullptr;
    for (auto& r : g_envDraw) {
        if (r.obj == obj && r.task == task) {
            rec = &r;
            break;
        }
        if (r.obj == 0u) {
            r.obj = obj;
            r.task = task;
            rec = &r;
            break;
        }
    }
    if (rec != nullptr && (!rec->logged || rec->bc != bc || rec->draws != draws || rec->byNode != byNode ||
                           rec->byShape != byShape || rec->byVis != byVis || rec->cbFn != cbFn)) {
        rec->logged = true;
        rec->bc = bc;
        rec->draws = draws;
        rec->byNode = byNode;
        rec->byShape = byShape;
        rec->byVis = byVis;
        rec->cbFn = cbFn;
        ++rec->lines;
        if (rec->lines <= 60u && g_envDrawLines < 2000u) {
            ++g_envDrawLines;
            float cam[3] = {0.0f, 0.0f, 0.0f};
            mkw::vr::Mtx34 v{};
            if (mkw::vr::MkwVRReadSceneView(v)) {
                cam[0] = -(v[0] * v[3] + v[4] * v[7] + v[8] * v[11]);
                cam[1] = -(v[1] * v[3] + v[5] * v[7] + v[9] * v[11]);
                cam[2] = -(v[2] * v[3] + v[6] * v[7] + v[10] * v[11]);
            }
            std::fprintf(stderr,
                         "[wsr-vr] env-draw t=%.1fs %s %s obj=0x%08X %s bc=0x%08X %s resBc=0x%08X ops=%u/%u "
                         "hidden node=%u shape=%u vis=%u cb=0x%08X mask=0x%X timing=0x%X cbFn=0x%08X drawMode=0x%X "
                         "gameCam=(%.1f,%.1f,%.1f) [%s]\n",
                         static_cast<double>(CensusNowMs()) / 1000.0, task == 6u ? "OPA" : "XLU", name, obj,
                         scnMdl ? "ScnMdl" : "ScnMdlSimple", bc, bcInRes ? "in-res" : "OUTSIDE-RES", resBc, draws,
                         resDraws, byNode, byShape, byVis, cb, cbMask, cbTiming, cbFn,
                         MemoryInline::FlatRead32(obj + 0x118u), cam[0], cam[1], cam[2], hiddenNames);
        }
    }
    if (!fix) {
        return;
    }
    uint32_t code = bc;
    if (!bcInRes && resBc != 0u) {
        restore.push_back({bcField, bc, resBc, 4u});
        MemoryInline::FlatWrite32(bcField, resBc);
        code = resBc;
        ++g_envSwappedBc;
    }
    survey(code, true);
    const int64_t now = CensusNowMs();
    if (now - g_envStatMs >= 5000) {
        g_envStatMs = now;
        std::fprintf(stderr, "[wsr-vr] env-draw fix forced-ops=%llu swapped-bytecode=%llu eligible=%zu\n",
                     static_cast<unsigned long long>(g_envForcedOps), static_cast<unsigned long long>(g_envSwappedBc),
                     g_envEligible.size());
    }
}

void EnvDrawPost(const std::vector<EnvDrawRestore>& restore) noexcept {
    for (auto it = restore.rbegin(); it != restore.rend(); ++it) {
        if (it->width == 1u) {
            if (MemoryInline::FlatRead8(it->addr) == static_cast<uint8_t>(it->forced)) {
                MemoryInline::FlatWrite8(it->addr, static_cast<uint8_t>(it->value));
            }
        } else if (MemoryInline::FlatRead32(it->addr) == it->forced) {
            MemoryInline::FlatWrite32(it->addr, it->value);
        }
    }
}
} // namespace

// RP per-part frustum culler (func_802A7E10, unnamed in MAP.txt). This is the culling that hid
// stadium/crowd/island parts in VR, and it is shared RP code: its setup func_802A81D8 is called by
// the island group (0x80275750), Swordplay (0x8062A504) and 0x8038D50C, and func_802A7E10 itself
// by 0x802745A8, 0x80629EB8 and 0x8038D1C4.
// Culler object (r3, built by func_802A81D8): +0 owner pointer (bounds read via *(*(+0)+52)),
// +4 u16 part count, +8 u8* per-part state, +12 u32* per-part pointer to ResShpData.flag
// (shape+52, from ResMdl::GetResShp 0x8016C420). r4 = RP view (same layout the RP sphere test
// 0x801CFB80 reads: near at +96, planes at +264..+308), r5 = view bit.
// For each part: if state & 0x40, an AABB test (0x802A95B4); otherwise a sphere-vs-planes test.
// Visible: *flagPtr &= ~2 (ResShp FLAG_INVISIBLE off, refs/ogws g3d_resshp.h) and
// state |= 1 << r5; culled: *flagPtr |= 2 and state &= ~(1 << r5).
// With VR culling off (vr.object_culling = false) in a headset session, every part is marked
// visible for this view instead of running the test, so nothing is dropped for being outside the
// flat game camera, in any sport that uses this culler. Culling on runs the game's code unchanged.
// It is directly bound by bl; the build drops the trait for registered addresses, so direct calls
// reach this wrapper (as for 0x801CFB80).
extern "C" void WsrRpPartCuller_802a7e10(CpuContext* ctx) {
    if (mkw::vr::MkwVRObjectCullingEnabled() || !mkw::vr::MkwVRPolicySessionActive()) {
        MKW_GUEST_FUNC(802A7E10)(ctx);
        return;
    }
    const uint32_t culler = ctx->gpr[3];
    const uint32_t rpView = ctx->gpr[4];
    if (mkw::vr::IsHeadCullFrustum(rpView)) {
        // r4 is a head-tracked wide frustum built by WsrRpCullFrustumBuild_802a979c; let the game
        // cull parts strictly outside both eyes' combined FOV (e.g. behind the player's back).
        MKW_GUEST_FUNC(802A7E10)(ctx);
        return;
    }
    const uint32_t bit = 1u << (ctx->gpr[5] & 31u);
    if (!Memory::Contains(culler, 16u)) {
        MKW_GUEST_FUNC(802A7E10)(ctx);
        return;
    }
    const uint32_t count = MemoryInline::FlatRead16(culler + 4u);
    const uint32_t state = MemoryInline::FlatRead32(culler + 8u);
    const uint32_t flagPtrs = MemoryInline::FlatRead32(culler + 12u);
    if (count == 0u || !Memory::Contains(state, count) || !Memory::Contains(flagPtrs, count * 4u)) {
        MKW_GUEST_FUNC(802A7E10)(ctx);
        return;
    }
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t flagAddr = MemoryInline::FlatRead32(flagPtrs + i * 4u);
        if (Memory::Contains(flagAddr, 4u)) {
            MemoryInline::FlatWrite32(flagAddr, MemoryInline::FlatRead32(flagAddr) & ~2u);
        }
        MemoryInline::FlatWrite8(state + i, static_cast<uint8_t>(MemoryInline::FlatRead8(state + i) | bit));
    }
    // Log each (culler, view bit, scene) once, naming the model through the first part's ResShp
    // (flag pointer - 52 = ResShpData; + toResMdlData at +4 = ResMdl; name offset at ResMdl+0x48).
    static std::unordered_set<uint64_t> s_seen;
    const int32_t scene = mkw::vr::WsrVRCurrentSceneId();
    const uint64_t key = (static_cast<uint64_t>(culler) << 32) | (static_cast<uint64_t>(ctx->gpr[5] & 0xFFu) << 8) |
                         static_cast<uint64_t>(scene & 0xFF);
    if (s_seen.size() < 512u && s_seen.insert(key).second) {
        char mdlName[40] = "?";
        const uint32_t shp = MemoryInline::FlatRead32(flagPtrs) - 52u;
        if (Memory::Contains(shp, 8u)) {
            const uint32_t resMdl = shp + MemoryInline::FlatRead32(shp + 4u);
            if (Memory::Contains(resMdl, 0x50u) && MemoryInline::FlatRead32(resMdl) == 0x4D444C30u) {
                const uint32_t nameAddr = resMdl + MemoryInline::FlatRead32(resMdl + 0x48u);
                for (uint32_t k = 0; k + 1u < sizeof(mdlName) && Memory::Contains(nameAddr + k, 1u); ++k) {
                    mdlName[k] = static_cast<char>(MemoryInline::FlatRead8(nameAddr + k));
                    mdlName[k + 1] = 0;
                    if (mdlName[k] == 0) {
                        break;
                    }
                }
            }
        }
        std::fprintf(stderr, "[wsr-vr] part-culler bypass culler=0x%08X model=%s parts=%u viewBit=%u scene=%d caller=0x%08X\n",
                     culler, mdlName, count, static_cast<unsigned>(ctx->gpr[5]), scene,
                     static_cast<uint32_t>(ctx->lr) - 4u);
    }
}
REGISTER_NATIVE_FUNCTION_AS(0x802A7E10, WsrRpPartCuller_802a7e10, "WsrRpPartCuller_802a7e10");

// RP cull frustum builder (func_802A979C, unnamed in MAP.txt). The RP cull frustum is a 0x138-byte
// object used only for visibility tests, separate from the camera that renders:
//   +0x00 world-to-view 3x4, +0x30 its inverse (view-to-world; the builder transforms the frustum
//   corners and planes with it), +0x60 near, +0x64 far, +0x68 near/(far-near) (written here),
//   +0x6C aspect, +0x7C/+0x80/+0x84 viewport scale and centre offsets, +0x88 projection scale
//   (half-height at the near plane = near / +0x88, i.e. cot(fovy/2)),
//   +0x90..+0xA4 world AABB of the 8 frustum corners, +0xA8..+0x107 six world planes (n, d),
//   +0x108..+0x134 four view-space side-plane normals.
// Filled by func_802A9C04 (r3 frustum, r4 source matrices, r5 camera params; callers 0x801CFE38
// RP view, 0x8026C5F0 island ambient views, 0x8034EB80, 0x803CE1A4/C4) or copied by func_802A9B38
// (from another frustum; callers 0x8058D430, 0x805A91B0); both then call this builder.
// Tests that read it, all against the flat game camera: the RP sphere test 0x801CFB80 and the part
// culler 0x802A7E10 (both bypassed above), func_8026C510 (island ambient objects: trees, cars,
// parasols, the walking Mii audience; sphere vs near + side planes, then a screen-size LOD
// r * (+0x88) / depth that is negative behind the camera), the AABB test 0x802A95B4, and the
// helpers 0x802965EC, 0x8038879C, 0x80399A70, 0x803CD6A4, 0x803D56D8, 0x805ADB10.
// No frustum with its apex at the flat camera can pass what is behind it, so instead: when the
// frustum is the main camera's in immersive first-person Swordplay with VR culling off
// (WsrVRHeadCullView), it is aimed along the tracked headset (head position and orientation) and
// built with a wide field of view (+0x88 lowered to cot(kCullHalfFovDeg) for the builder only and
// restored after, so the LOD scale is unchanged). The render camera is not touched.
// Directly bound by bl; the build drops the trait for registered addresses.
namespace {
constexpr float kCullHalfFovDeg = 72.0f;
}

extern "C" void WsrRpCullFrustumBuild_802a979c(CpuContext* ctx) {
    const uint32_t cf = ctx->gpr[3];
    if (mkw::vr::MkwVRObjectCullingEnabled() || !mkw::vr::MkwVRPolicySessionActive() ||
        !Memory::Contains(cf, 0x138u)) {
        MKW_GUEST_FUNC(802A979C)(ctx);
        return;
    }
    float game[12];
    for (uint32_t i = 0; i < 12u; ++i) {
        game[i] = Memory::ReadFloat32(cf + i * 4u);
    }
    float head[12];
    if (!mkw::vr::WsrVRHeadCullView(game, head)) {
        MKW_GUEST_FUNC(802A979C)(ctx);
        return;
    }
    // Rigid inverse: R^T and -R^T t.
    float inv[12];
    for (uint32_t r = 0; r < 3u; ++r) {
        for (uint32_t c = 0; c < 3u; ++c) {
            inv[r * 4u + c] = head[c * 4u + r];
        }
        inv[r * 4u + 3u] = -(head[0u * 4u + r] * head[3] + head[1u * 4u + r] * head[7] + head[2u * 4u + r] * head[11]);
    }
    static uint32_t s_logs = 0;
    if (s_logs < 8u) {
        // Check the layout once: (+0x00) * (+0x30) of the game's frustum should be identity.
        float m30[12];
        for (uint32_t i = 0; i < 12u; ++i) {
            m30[i] = Memory::ReadFloat32(cf + 0x30u + i * 4u);
        }
        float err = 0.0f;
        for (uint32_t r = 0; r < 3u; ++r) {
            for (uint32_t c = 0; c < 4u; ++c) {
                float v = c == 3u ? game[r * 4u + 3u] : 0.0f;
                for (uint32_t k = 0; k < 3u; ++k) {
                    v += game[r * 4u + k] * m30[k * 4u + c];
                }
                err = std::max(err, std::fabs(v - (r == c ? 1.0f : 0.0f)));
            }
        }
        ++s_logs;
        std::fprintf(stderr,
                     "[wsr-vr] cull-frustum head override frustum=0x%08X caller=0x%08X near=%.2f far=%.1f "
                     "projScale=%.3f inverseErr=%.4f\n",
                     cf, static_cast<uint32_t>(ctx->lr) - 4u, Memory::ReadFloat32(cf + 0x60u),
                     Memory::ReadFloat32(cf + 0x64u), Memory::ReadFloat32(cf + 0x88u), err);
    }
    for (uint32_t i = 0; i < 12u; ++i) {
        Memory::WriteFloat32(cf + i * 4u, head[i]);
        Memory::WriteFloat32(cf + 0x30u + i * 4u, inv[i]);
    }
    const float projScale = Memory::ReadFloat32(cf + 0x88u);
    const float wideScale = 1.0f / std::tan(kCullHalfFovDeg * 3.14159265f / 180.0f);
    const bool widen = std::isfinite(projScale) && projScale > wideScale;
    if (widen) {
        Memory::WriteFloat32(cf + 0x88u, wideScale);
    }
    MKW_GUEST_FUNC(802A979C)(ctx);
    if (widen) {
        Memory::WriteFloat32(cf + 0x88u, projScale);
    }
    mkw::vr::RecordHeadCullFrustum(cf, head);
}
REGISTER_NATIVE_FUNCTION_AS(0x802A979C, WsrRpCullFrustumBuild_802a979c, "WsrRpCullFrustumBuild_802a979c");

// EGG::CapTexture flush (func_801A5A38: r3 = CapTexture; GXGetTexBufferSize(+4 w, +6 h, +9 mip), then DCFlushRange of
// its buffer *(r3+0x10)). The Mii face icon maker 0x80248AE4 calls it right after CapTexture::copyFromEFB (0x801A5194).
// On the Wii the flush changes nothing there: the GPU wrote the picture. Here an EFB copy lives only on the GPU and a
// flush counts as "the CPU rewrote this memory", so every finished face was thrown away, and the crowd's face sheet
// (0x802A7194: 80 icons drawn into box_avatar_dummy01) came out empty: no heads in the Duel and Showdown crowds (user
// 2026-12-23; run base_1798019821: each copytex followed by copy-retire of the same range, then efbCopy=0 at the
// sheet). The flush is left out for that caller only (return address 0x80248B7C). The other caller, 0x801BDC4C, writes
// its pixels with the CPU and keeps it.
//
// The same place waits for the GX thread. The icon's Mii (display lists, vertices, textures) lives in a heap that
// 0x80248038 creates before drawing and destroys right after this call, so the next icon is built at the same
// addresses. The Wii's GPU had long finished by then; our GX thread can be milliseconds behind (after a scene change
// always: pipelines and textures are made again), and then drew the first Mii from the second one's lists. That was the
// results screen's face without skin and eyes (user 2026-12-23; run base_1798079615: "truncated draw cmd=0x90
// vtxCount=45" on the face list, right after createScene).
extern "C" void WsrCapTextureFlush_801a5a38(CpuContext* ctx) {
    if (static_cast<uint32_t>(ctx->lr) == 0x80248B7Cu) {
        GxThread::Drain();
        return;
    }
    MKW_GUEST_FUNC(801A5A38)(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x801A5A38, WsrCapTextureFlush_801a5a38, "WsrCapTextureFlush_801a5a38");

// RFLiCapture 0x801065F0 draws a Mii's eyes, brows and mouth into its face mask and copies the picture out. Its only
// caller, 0x80104990, runs it four times (one per mask size) and then frees the part textures it drew from (twelve
// RFL::iFree 0x800FF500) with no GXDrawDone. A GX thread that is behind would draw the mask from memory already used
// for something else, so wait for it here. The log shows the first wait and the long ones.
extern "C" void WsrRflCapture_801065f0(CpuContext* ctx) {
    MKW_GUEST_FUNC(801065F0)(ctx);
    const auto started = std::chrono::steady_clock::now();
    GxThread::Drain();
    const float ms = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - started).count();
    static uint32_t s_logs = 0;
    if ((ms > 1.0f || s_logs == 0u) && s_logs < 40u) {
        ++s_logs;
        std::fprintf(stderr, "[wsr-vr] mii face mask waited %.1f ms for the GX thread\n", ms);
    }
}
REGISTER_NATIVE_FUNCTION_AS(0x801065F0, WsrRflCapture_801065f0, "WsrRflCapture_801065f0");

// Table Tennis camera mode (func_80457224: r3 = view controller, *(scene+0x158)+0x44; r4 = mode; camera =
// *(r3 + 0xA8 + 4*mode)). Mode 0 is the play camera (0x80457D3C, set by the play states 0x80480EEC and 0x80481810), mode
// 2 the close-up of a player's Mii (0x80471BC4). The Return Challenge opening 0x80481AC8 (state function, vtable data
// 0x806DB78C) uses mode 2 (call at 0x80481CB0; the translated call sets no lr, so the state function is wrapped to mark
// it). This was tried for the missing net (user 2026-12-23), whose real cause was the shadow rule in push_resolved_draw.
// In VR the opening uses the play camera, as the state after it does. Mode 0 reads only the screen and the table, no
// player, so it is ready by then. The opening itself waits for the player, not for the camera.
static thread_local bool t_pngReturnOpening = false;
extern "C" void WsrPngReturnOpening_80481ac8(CpuContext* ctx) {
    t_pngReturnOpening = true;
    MKW_GUEST_FUNC(80481AC8)(ctx);
    t_pngReturnOpening = false;
}
REGISTER_NATIVE_FUNCTION_AS(0x80481AC8, WsrPngReturnOpening_80481ac8, "WsrPngReturnOpening_80481ac8");

extern "C" void WsrPngCameraMode_80457224(CpuContext* ctx) {
    if (ctx->gpr[4] == 2u && t_pngReturnOpening && mkw::vr::WsrVRCurrentSceneId() == 11 &&
        mkw::vr::MkwVRPolicySessionActive()) {
        static std::atomic<uint32_t> s_logs{0};
        if (s_logs.fetch_add(1u) < 16u) {
            std::fprintf(stderr, "[wsr-vr] png return challenge opening: play camera instead of the Mii close-up\n");
        }
        ctx->gpr[4] = 0u;
    }
    MKW_GUEST_FUNC(80457224)(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x80457224, WsrPngCameraMode_80457224, "WsrPngCameraMode_80457224");

// Swordplay fighter visibility (Showdown enemies). func_805F2750(fighter, view) tests a point on the
// fighter (+0x140) against the view's game camera with this sphere test (r3 = camera params at
// camera+0x5C, r4 = row-major 3x4 view at camera+0x60, r5 = point, f1 = radius; view z goes to
// r3+0x4C, x/y to +0x44/+0x48; near/far, then the four sides). On failure +0x11C (draw level) = 0, and
// func_805F2688 skips the enemy's model entry. It then sizes the enemy as -r * (+0x08) / (+0x4C) and
// enemies (type != 0/1) are drawn only above a size threshold. So the enemies the flat camera (aimed
// at the nearest enemy) can't see vanish in the headset.
// In VR the test is run with a view at the headset's position aimed straight at the point: the side
// tests always pass, near/far and the size use the true distance from the head, so enemies are culled
// only by distance (as small-on-screen), never by direction. Only for the Swordplay caller (lr
// 0x805F282C). The translated callers do not set lr (InvokeDirectCpu), so the caller is recognised by
// its view instead: in scene 4, r4 must be one of func_805F2750's two camera views,
// cam = *(*(*(r13-0x2130)+0x158) + 0x44 + v*4), view = cam+0x60, for v = 0, 1 (loc_805F27F8:
// lwz r3,-0x2130(r13); slwi r0,r27,2; lwz r3,0x158(r3); add r3,r3,r0; lwz r27,0x44(r3); addi r4,r27,0x60).
static bool IsSwfFighterCameraView(uint32_t r13, uint32_t viewAddr) {
    const uint32_t mgrSlot = r13 - 0x2130u;
    if (!Memory::Contains(mgrSlot, 4u)) {
        return false;
    }
    const uint32_t mgr = Memory::Read32(mgrSlot);
    if (mgr == 0u || !Memory::Contains(mgr + 0x158u, 4u)) {
        return false;
    }
    const uint32_t holder = Memory::Read32(mgr + 0x158u);
    if (holder == 0u) {
        return false;
    }
    for (uint32_t v = 0; v < 2u; ++v) {
        if (!Memory::Contains(holder + 0x44u + v * 4u, 4u)) {
            return false;
        }
        const uint32_t cam = Memory::Read32(holder + 0x44u + v * 4u);
        if (cam != 0u && cam + 0x60u == viewAddr) {
            return true;
        }
    }
    return false;
}

extern "C" void WsrSwfCameraSphereTest_8035f238(CpuContext* ctx) {
    const uint32_t viewAddr = ctx->gpr[4];
    const uint32_t pointAddr = ctx->gpr[5];
    if (mkw::vr::WsrVRCurrentSceneId() != 4 || !IsSwfFighterCameraView(ctx->gpr[13], viewAddr) ||
        mkw::vr::MkwVRObjectCullingEnabled() ||
        !mkw::vr::MkwVRPolicySessionActive() || !Memory::Contains(viewAddr, 48u) || !Memory::Contains(pointAddr, 12u)) {
        MKW_GUEST_FUNC(8035F238)(ctx);
        return;
    }
    float game[12];
    for (uint32_t i = 0; i < 12u; ++i) {
        game[i] = Memory::ReadFloat32(viewAddr + i * 4u);
    }
    float head[12];
    static uint32_t s_logs = 0;
    if (!mkw::vr::WsrVRHeadCullView(game, head)) {
        if (s_logs < 4u) {
            ++s_logs;
            std::fprintf(stderr, "[wsr-vr] swf-sphere no head view (game view not the scene camera)\n");
        }
        MKW_GUEST_FUNC(8035F238)(ctx);
        return;
    }
    // Head position: -R^T t.
    float eye[3];
    for (uint32_t c = 0; c < 3u; ++c) {
        eye[c] = -(head[0u * 4u + c] * head[3] + head[1u * 4u + c] * head[7] + head[2u * 4u + c] * head[11]);
    }
    const float p[3] = {Memory::ReadFloat32(pointAddr), Memory::ReadFloat32(pointAddr + 4u),
                        Memory::ReadFloat32(pointAddr + 8u)};
    float f[3] = {p[0] - eye[0], p[1] - eye[1], p[2] - eye[2]};
    float len = std::sqrt(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
    if (!(len > 1e-3f) || !std::isfinite(len)) {
        f[0] = -head[8], f[1] = -head[9], f[2] = -head[10]; // head forward
        len = 1.0f;
    }
    f[0] /= len, f[1] /= len, f[2] /= len;
    // right = f x up(0,1,0), falling back to x when looking straight up or down.
    float r[3] = {-f[2], 0.0f, f[0]};
    float rl = std::sqrt(r[0] * r[0] + r[2] * r[2]);
    if (rl < 1e-4f) {
        r[0] = 1.0f, r[2] = 0.0f, rl = 1.0f;
    }
    r[0] /= rl, r[2] /= rl;
    const float u[3] = {r[1] * f[2] - r[2] * f[1], r[2] * f[0] - r[0] * f[2], r[0] * f[1] - r[1] * f[0]};
    const float* rows[3] = {r, u, nullptr};
    const float back[3] = {-f[0], -f[1], -f[2]};
    rows[2] = back;
    float aimed[12];
    for (uint32_t row = 0; row < 3u; ++row) {
        aimed[row * 4u + 0u] = rows[row][0];
        aimed[row * 4u + 1u] = rows[row][1];
        aimed[row * 4u + 2u] = rows[row][2];
        aimed[row * 4u + 3u] = -(rows[row][0] * eye[0] + rows[row][1] * eye[1] + rows[row][2] * eye[2]);
    }
    const double radius = ctx->fpr[1].d;
    for (uint32_t i = 0; i < 12u; ++i) {
        Memory::WriteFloat32(viewAddr + i * 4u, aimed[i]);
    }
    MKW_GUEST_FUNC(8035F238)(ctx);
    for (uint32_t i = 0; i < 12u; ++i) {
        Memory::WriteFloat32(viewAddr + i * 4u, game[i]);
    }
    if (s_logs < 12u) {
        ++s_logs;
        std::fprintf(stderr,
                     "[wsr-vr] swf-sphere head test point=(%.1f,%.1f,%.1f) head=(%.1f,%.1f,%.1f) dist=%.1f "
                     "radius=%.2f visible=%u\n",
                     p[0], p[1], p[2], eye[0], eye[1], eye[2], len, radius, ctx->gpr[3]);
    }
}
REGISTER_NATIVE_FUNCTION_AS(0x8035F238, WsrSwfCameraSphereTest_8035f238, "WsrSwfCameraSphereTest_8035f238");

// Swordplay, the player's own Mii (user, 2026-12-23: visible at the start, after a ring-out and in Showdown, and "you
// should not be able to see the spherical mii hands"). Each fighter's models hang off its holder (fighter +0x64):
// +0x1C head, +0x28/+0x2C round hands, +0x30 body, +0x40 sword, the rest protector parts. The fighter calc 0x805F4290
// queues them with 0x805F8B1C (body) and 0x805F7FE4 (the rest; 0x8024E374 is inlined there, so it can't be hooked), and 0x805F79FC fills the shared
// instance lists (mgr +0x170: +0x8C and +0xB8 swords, the others body, hands and protectors; +8 begin, +0xC end). In
// first person the player's own are left out except the sword.
namespace {
bool g_swfHideBody = false;  // inside 0x805F8B1C for the player's own holder

bool SwfHideOwn(uint32_t view) {
    return mkw::vr::WsrVRCurrentSceneId() == 4 && Memory::Contains(view, 0xE0u) && mkw::vr::WsrVRSwfHideOwnView(view);
}

// Shortest distance between segments a0-a1 and b0-b1.
float SwfSegmentDistance(const float a0[3], const float a1[3], const float b0[3], const float b1[3]) {
    float u[3], v[3], w[3];
    for (int i = 0; i < 3; ++i) {
        u[i] = a1[i] - a0[i];
        v[i] = b1[i] - b0[i];
        w[i] = a0[i] - b0[i];
    }
    const auto dot = [](const float* x, const float* y) { return x[0] * y[0] + x[1] * y[1] + x[2] * y[2]; };
    const float a = dot(u, u), b = dot(u, v), c = dot(v, v), d = dot(u, w), e = dot(v, w);
    if (a < 1e-6f || c < 1e-6f) {
        return 1.0e9f;
    }
    const float den = a * c - b * b;
    float s = den > 1e-6f ? std::clamp((b * e - c * d) / den, 0.0f, 1.0f) : 0.0f;
    float t = (b * s + e) / c;
    if (t < 0.0f || t > 1.0f) {
        t = std::clamp(t, 0.0f, 1.0f);
        s = std::clamp((b * t - d) / a, 0.0f, 1.0f);
    }
    float q[3];
    for (int i = 0; i < 3; ++i) {
        q[i] = w[i] + s * u[i] - t * v[i];
    }
    return std::sqrt(dot(q, q));
}

// Blade of a FighterSwordCol: hilt and 3x3 (its Z column the blade, 8.87 u long).
void SwfBlade(uint32_t hiltAt, uint32_t axisAt, float hilt[3], float tip[3]) {
    for (uint32_t i = 0; i < 3u; ++i) {
        hilt[i] = Memory::ReadFloat32(hiltAt + i * 4u);
        tip[i] = hilt[i] + 8.87f * Memory::ReadFloat32(axisAt + i * 4u);
    }
}
}  // namespace

extern "C" void WsrSwfViewDraw_805f8b1c(CpuContext* ctx) {
    g_swfHideBody = SwfHideOwn(ctx->gpr[3]);
    MKW_GUEST_FUNC(805F8B1C)(ctx);
    g_swfHideBody = false;
}
REGISTER_NATIVE_FUNCTION_AS(0x805F8B1C, WsrSwfViewDraw_805f8b1c, "WsrSwfViewDraw_805f8b1c");
extern "C" void WsrSwfViewDraw_805f7fe4(CpuContext* ctx) {
    // Without a head (+0x1C, null-checked at 0x805F82F4) and with "real Mii" off in both views (+0xD8 / +0xDC) this
    // queues neither the head nor the hands and protector parts; the sword and its trail stay.
    const uint32_t view = ctx->gpr[3];
    if (!SwfHideOwn(view)) {
        MKW_GUEST_FUNC(805F7FE4)(ctx);
        return;
    }
    const uint32_t head = Memory::Read32(view + 0x1Cu);
    const uint32_t real0 = Memory::Read32(view + 0xD8u), real1 = Memory::Read32(view + 0xDCu);
    Memory::Write32(view + 0x1Cu, 0u);
    Memory::Write32(view + 0xD8u, 0u);
    Memory::Write32(view + 0xDCu, 0u);
    MKW_GUEST_FUNC(805F7FE4)(ctx);
    Memory::Write32(view + 0x1Cu, head);
    Memory::Write32(view + 0xD8u, real0);
    Memory::Write32(view + 0xDCu, real1);
    static uint32_t s_view = 0u, s_logs = 0u;
    if (s_view != view && s_logs < 24u) {
        s_view = view;
        ++s_logs;
        std::fprintf(stderr, "[wsr-vr] swordplay own Mii left out: holder=0x%08X head=0x%08X real=%u/%u\n", view, head, real0,
                     real1);
    }
}
REGISTER_NATIVE_FUNCTION_AS(0x805F7FE4, WsrSwfViewDraw_805f7fe4, "WsrSwfViewDraw_805f7fe4");

// "Is this fighter shown in either view" (0x805F2630). 0x805F8B1C asks it once, only to decide whether to queue the
// body's RP model (0x805F8F58 -> 0x805F8F84).
extern "C" void WsrSwfFighterShown_805f2630(CpuContext* ctx) {
    MKW_GUEST_FUNC(805F2630)(ctx);
    if (g_swfHideBody) {
        ctx->gpr[3] = 0u;
    }
}
REGISTER_NATIVE_FUNCTION_AS(0x805F2630, WsrSwfFighterShown_805f2630, "WsrSwfFighterShown_805f2630");

extern "C" void WsrSwfViewLists_805f79fc(CpuContext* ctx) {
    const uint32_t view = ctx->gpr[3];
    const uint32_t slot = ctx->gpr[13] - 0x2130u;
    uint32_t lists = 0u;
    if (mkw::vr::WsrVRSwfHideOwnView(view) && Memory::Contains(slot, 4u)) {
        const uint32_t mgr = Memory::Read32(slot);
        lists = mgr != 0u && Memory::Contains(mgr + 0x170u, 4u) ? Memory::Read32(mgr + 0x170u) : 0u;
    }
    if (lists == 0u || !Memory::Contains(lists + 0x8Cu, 0x44u)) {
        MKW_GUEST_FUNC(805F79FC)(ctx);
        return;
    }
    std::array<uint32_t, 16> list{}, end{};
    for (uint32_t i = 0; i < 16u; ++i) {
        const uint32_t off = 0x90u + i * 4u;  // +0x90 .. +0xCC
        const uint32_t l = off == 0xB8u ? 0u : Memory::Read32(lists + off);
        if (l != 0u && Memory::Contains(l + 0xCu, 4u)) {
            list[i] = l;
            end[i] = Memory::Read32(l + 0xCu);
        }
    }
    MKW_GUEST_FUNC(805F79FC)(ctx);
    for (uint32_t i = 0; i < 16u; ++i) {
        if (list[i] != 0u) {
            Memory::Write32(list[i] + 0xCu, end[i]);
        }
    }
}
REGISTER_NATIVE_FUNCTION_AS(0x805F79FC, WsrSwfViewLists_805f79fc, "WsrSwfViewLists_805f79fc");

// Fighter draw level, 0x805F2750(fighter, view): +0x11C + 12 * view = 0 none, 1 far (no head) .. 4 near. User,
// 2026-12-23: "in showdown, the miis in the background still do not have heads". Far Miis get level 2, with the head.
//
// It also stores the fighter's depth from the camera, +0x124 + 12 * view. In Showdown an enemy may only attack after that
// depth has been 20 u or more for 30 frames in a row (0x80638AFC: r13-0x4588, r13-0x458C). The game's camera is about
// 16 u behind the player, but WsrSwfCameraSphereTest_8035f238 measures from the head, so an enemy at sword range never
// passed (user, 2026-12-24: "the showdown opponents do not attack the player"). The depth is put back to the game camera's.
namespace {
void SwfRestoreCameraDepth(uint32_t r13, uint32_t fighter, uint32_t view) {
    const uint32_t mgrSlot = r13 - 0x2130u, point = fighter + 0x140u, depthAt = fighter + 0x124u + view * 12u;
    if (view > 1u || !Memory::Contains(mgrSlot, 4u) || !Memory::Contains(point, 12u) || !Memory::Contains(depthAt, 4u)) {
        return;
    }
    const uint32_t mgr = Memory::Read32(mgrSlot);
    const uint32_t holder = mgr != 0u && Memory::Contains(mgr + 0x158u, 4u) ? Memory::Read32(mgr + 0x158u) : 0u;
    const uint32_t camSlot = holder + 0x44u + view * 4u;
    const uint32_t cam = holder != 0u && Memory::Contains(camSlot, 4u) ? Memory::Read32(camSlot) : 0u;
    if (cam == 0u || !Memory::Contains(cam + 0x60u, 48u)) {
        return;
    }
    const uint32_t row = cam + 0x60u + 32u;  // third row: view z
    const float depth = -(Memory::ReadFloat32(row) * Memory::ReadFloat32(point) +
                          Memory::ReadFloat32(row + 4u) * Memory::ReadFloat32(point + 4u) +
                          Memory::ReadFloat32(row + 8u) * Memory::ReadFloat32(point + 8u) + Memory::ReadFloat32(row + 12u));
    if (std::isfinite(depth)) {
        Memory::WriteFloat32(depthAt, depth);
    }
}
}  // namespace

extern "C" void WsrSwfFighterLevel_805f2750(CpuContext* ctx) {
    const uint32_t fighter = ctx->gpr[3], view = ctx->gpr[4], r13 = ctx->gpr[13];
    const uint32_t at = fighter + 0x11Cu + view * 12u;
    MKW_GUEST_FUNC(805F2750)(ctx);
    if (mkw::vr::WsrVRSwfFirstPersonActive()) {
        SwfRestoreCameraDepth(r13, fighter, view);
    }
    if (mkw::vr::WsrVRSwfFirstPersonActive() && Memory::Contains(at, 4u) && Memory::Read32(at) == 1u) {
        Memory::Write32(at, 2u);
        static bool s_logged = false;
        if (!s_logged) {
            s_logged = true;
            std::fprintf(stderr, "[wsr-vr] swordplay far Mii drawn with its head (level 1 -> 2)\n");
        }
    }
}
REGISTER_NATIVE_FUNCTION_AS(0x805F2750, WsrSwfFighterLevel_805f2750, "WsrSwfFighterLevel_805f2750");

// Showdown: who may attack. The game pairs the player with one enemy (the focus, kumite manager +0x24) until it is
// beaten; only that enemy has a target (fighter +0x88), and without a target the CPU never swings and its sword is never
// tested. User, 2026-12-24: the focus "is not always the closest one"; with every enemy in range attacking: "that is
// difficult. Make it so that only the closest mii can attack". In first person:
//   - the focus follows the nearest enemy, but not in the middle of its swing; the one before loses its target;
//   - in fighting range it may attack whatever the game camera sees, and swings after a pause if its own roll did not;
//   - it walks up to the game's fight distance from the player. The game sends both fighters half of the way each
//     (0x806372A0), but the player only moves when you do, so the enemy stopped out of reach. Offsets: NOTES.md.
namespace {
constexpr float kSdAttackRange = 26.0f;  // u, 10 u = 1 m; the game's fight distance is 20
constexpr float kSdTooClose = 14.0f;
constexpr float kSdNearer = 3.0f;         // u, how much nearer another enemy must be to become the focus
constexpr uint32_t kSdFocusTicks = 20u;   // game frames between two changes
struct SdEnemy {
    uint32_t fighter = 0u;
    float inRange = 0.0f, sinceAttack = 0.0f, pause = 120.0f;  // game frames
    bool wasFocus = false;
    bool focused = false;  // has been the focus: the game's sound for a strong enemy plays once
    uint32_t seen = 0u;
};
// Guest thread only.
std::array<SdEnemy, 32> g_sdEnemies{};
uint32_t g_sdTick = 0u, g_sdFocusTick = 0u, g_sdRandom = 0x2545F491u;

struct SdContext {
    uint32_t mgr = 0u, fighters = 0u, kumite = 0u, player = 0u, playerMove = 0u;
    float step = 1.0f;
};
uint32_t SdRead(uint32_t at) noexcept { return at >= 0x80000000u && Memory::Contains(at, 4u) ? Memory::Read32(at) : 0u; }

// False unless a Showdown fight is running in first person.
bool SdGetContext(uint32_t r13, SdContext& c) noexcept {
    if (!mkw::vr::WsrVRSwfFirstPersonActive() || (c.mgr = SdRead(r13 - 0x2130u)) == 0u ||
        SdRead(SdRead(c.mgr + 0x190u) + 8u) != 2u) {
        return false;
    }
    c.kumite = SdRead(c.mgr + 0x184u);
    c.fighters = SdRead(c.mgr + 0x170u);
    c.player = SdRead(c.fighters + 0x20u);
    c.playerMove = SdRead(c.player + 0x70u);
    c.step = Memory::Contains(c.mgr + 0x1BCu, 4u) ? Memory::ReadFloat32(c.mgr + 0x1BCu) : 1.0f;
    if (!(c.step > 0.0f && c.step < 10.0f)) {
        c.step = 1.0f;
    }
    return c.kumite != 0u && c.player != 0u && c.playerMove != 0u && Memory::Contains(c.playerMove, 0x54u) &&
           SdRead(c.kumite + 0x14u) == 1u && SdRead(SdRead(c.player + 0x80u) + 0x10u) == 0u;
}

SdEnemy& SdSlot(uint32_t fighter) noexcept {
    SdEnemy* oldest = &g_sdEnemies[0];
    for (auto& e : g_sdEnemies) {
        if (e.fighter == fighter && g_sdTick - e.seen <= 4u) {
            e.seen = g_sdTick;
            return e;
        }
        if (g_sdTick - e.seen > g_sdTick - oldest->seen || e.fighter == fighter) {
            oldest = &e;
            if (e.fighter == fighter) {
                break;
            }
        }
    }
    *oldest = SdEnemy{};
    oldest->fighter = fighter;
    oldest->seen = g_sdTick;
    return *oldest;
}

float SdRandom01() noexcept {
    g_sdRandom ^= g_sdRandom << 13;
    g_sdRandom ^= g_sdRandom >> 17;
    g_sdRandom ^= g_sdRandom << 5;
    return static_cast<float>(g_sdRandom & 0xFFFFu) / 65535.0f;
}

bool SdLog() noexcept {
    static uint32_t s_logs = 0u;
    return s_logs++ < 400u;
}

// Distance on the ground from the player to an enemy's move object (+0xC position).
float SdDistance(uint32_t move, uint32_t playerMove, float& dx, float& dz) noexcept {
    dx = Memory::ReadFloat32(move + 0xCu) - Memory::ReadFloat32(playerMove + 0xCu);
    dz = Memory::ReadFloat32(move + 0x14u) - Memory::ReadFloat32(playerMove + 0x14u);
    const float dy = Memory::ReadFloat32(move + 0x10u) - Memory::ReadFloat32(playerMove + 0x10u);
    const float d = std::sqrt(dx * dx + dz * dz);
    return std::isfinite(d) && std::fabs(dy) < 25.0f ? d : 1.0e6f;
}

// The CPU's decision object (input +0x5C) is attacking.
bool SdSwinging(uint32_t fighter) noexcept {
    return SdRead(SdRead(SdRead(fighter + 0x68u) + 0x5Cu) + 0xCu) == 1u;
}

// 0x805F2978(fighter, target): sets +0x88, the look-at and the move object's own reaction.
void SdSetTarget(CpuContext* ctx, uint32_t fighter, uint32_t target) {
    ctx->gpr[3] = fighter;
    ctx->gpr[4] = target;
    MKW_GUEST_FUNC(805F2978)(ctx);
}
}  // namespace

// Kumite manager update, 0x80634CD0(kumite), called through its vtable (0x806EE8AC): the focus follows the nearest enemy.
extern "C" void WsrSwfShowdownUpdate_80634cd0(CpuContext* ctx) {
    const uint32_t kumite = ctx->gpr[3];
    ++g_sdTick;
    SdContext c;
    if (SdGetContext(ctx->gpr[13], c) && c.kumite == kumite) {
        const uint32_t focus = SdRead(kumite + 0x24u);
        const uint32_t focusMove = SdRead(focus + 0x70u);
        if (focus != 0u && focusMove != 0u && Memory::Contains(focusMove, 0x174u) && g_sdTick - g_sdFocusTick >= kSdFocusTicks) {
            float dx, dz;
            const float focusDist = SdDistance(focusMove, c.playerMove, dx, dz);
            float best = focusDist - kSdNearer;
            uint32_t nearest = 0u;
            for (const auto& e : g_sdEnemies) {
                const uint32_t move = SdRead(e.fighter + 0x70u);
                if (e.fighter == 0u || e.fighter == focus || g_sdTick - e.seen > 4u || move == 0u ||
                    !Memory::Contains(move, 0x174u) || SdRead(e.fighter + 0x18u) == 0u ||
                    SdRead(SdRead(e.fighter + 0x80u) + 0x10u) != 0u || Memory::Read32(move + 0x138u) > 4u) {
                    continue;
                }
                const float d = SdDistance(move, c.playerMove, dx, dz);
                if (d < best) {
                    best = d;
                    nearest = e.fighter;
                }
            }
            // A beaten or hit focus is left to the game, and a swing it has begun is finished.
            if (nearest != 0u && !SdSwinging(focus) && Memory::Read32(focusMove + 0x138u) <= 4u) {
                g_sdFocusTick = g_sdTick;
                if (SdLog()) {
                    std::fprintf(stderr, "[wsr-vr] showdown focus 0x%08X (%.1f u) -> 0x%08X (%.1f u)\n", focus, focusDist,
                                 nearest, best);
                }
                Memory::Write32(kumite + 0x24u, nearest);
                if (!SdSlot(nearest).focused) {
                    Memory::Write32(kumite + 0x28u, 0u);
                }
                ctx->gpr[3] = c.fighters;
                ctx->gpr[4] = c.player;
                ctx->gpr[5] = nearest;
                MKW_GUEST_FUNC(805FC268)(ctx);
                ctx->gpr[3] = kumite;
            }
        }
    }
    MKW_GUEST_FUNC(80634CD0)(ctx);
}
REGISTER_NATIVE_FUNCTION_AS(0x80634CD0, WsrSwfShowdownUpdate_80634cd0, "WsrSwfShowdownUpdate_80634cd0");

// Fighter manager, 0x805FC268(manager, fighter, fighter): sets the two against each other. The duel calls it once in each
// round start (0x80632490, at 0x80632588) and in its intro (0x80632770).
extern "C" void WsrSwfFightersPaired_805fc268(CpuContext* ctx) {
    MKW_GUEST_FUNC(805FC268)(ctx);
    mkw::vr::WsrVRSwordplayRoundStart();
}
REGISTER_NATIVE_FUNCTION_AS(0x805FC268, WsrSwfFightersPaired_805fc268, "WsrSwfFightersPaired_805fc268");

// Swordplay messages, 0x8060D4BC(ui): shows the "Fight" layout (65000_swf_start, ui + 0xA8), once a round: duel
// 0x806323D8, Showdown 0x80636E18, Speed Slice 0x806302E8.
extern "C" void WsrSwfShowFight_8060d4bc(CpuContext* ctx) {
    MKW_GUEST_FUNC(8060D4BC)(ctx);
    mkw::vr::WsrVRSwordplayFight(true);
}
REGISTER_NATIVE_FUNCTION_AS(0x8060D4BC, WsrSwfShowFight_8060d4bc, "WsrSwfShowFight_8060d4bc");

// Swordplay phase change, 0x806048B0(state, phase): the new phase is at state + 0x174. 6 is the duel's fight, 23
// Showdown's, 2 practice, which has no "Fight" message. Any other phase ends the fight.
extern "C" void WsrSwfSetPhase_806048b0(CpuContext* ctx) {
    const uint32_t phaseAt = ctx->gpr[3] + 0x174u;
    MKW_GUEST_FUNC(806048B0)(ctx);
    if (Memory::Contains(phaseAt, 4u)) {
        const uint32_t phase = Memory::Read32(phaseAt);
        std::fprintf(stderr, "[wsr-vr] swordplay phase %u\n", phase);
        mkw::vr::WsrVRSwordplayFight(phase == 2u || phase == 6u || phase == 23u);
    }
}
REGISTER_NATIVE_FUNCTION_AS(0x806048B0, WsrSwfSetPhase_806048b0, "WsrSwfSetPhase_806048b0");

// Kumite manager draw, 0x80635370(kumite), called through its vtable (0x806EE8F0): with +0x50 bit 0 clear it hides the
// pointers over (+0x5C) and toward (+0x60, +0x64) the focused enemy.
extern "C" void WsrSwfShowdownDraw_80635370(CpuContext* ctx) {
    const uint32_t flagsAt = ctx->gpr[3] + 0x50u;
    if (!mkw::vr::WsrVRSwfFirstPersonActive() || !Memory::Contains(flagsAt, 4u)) {
        MKW_GUEST_FUNC(80635370)(ctx);
        return;
    }
    const uint32_t flags = Memory::Read32(flagsAt);
    Memory::Write32(flagsAt, flags & ~1u);
    MKW_GUEST_FUNC(80635370)(ctx);
    Memory::Write32(flagsAt, (Memory::Read32(flagsAt) & ~1u) | (flags & 1u));
}
REGISTER_NATIVE_FUNCTION_AS(0x80635370, WsrSwfShowdownDraw_80635370, "WsrSwfShowdownDraw_80635370");

// Showdown enemy update, 0x80638AFC(enemy), called through its vtable (0x806EEAC8). +8 fighter, +0xC position, +0x48 goal,
// +0x138 state (4 = fighting stand, 5-9 reactions, 10 = down), +0x170 may attack.
extern "C" void WsrSwfShowdownEnemy_80638afc(CpuContext* ctx) {
    const uint32_t enemy = ctx->gpr[3];
    const uint32_t fighter = SdRead(enemy + 8u);
    SdContext c;
    if (fighter == 0u || !Memory::Contains(enemy, 0x174u) || !Memory::Contains(fighter, 0x14Cu) ||
        !SdGetContext(ctx->gpr[13], c)) {
        MKW_GUEST_FUNC(80638AFC)(ctx);
        return;
    }
    const auto alive = [&] {
        return Memory::Read32(fighter + 0x18u) != 0u && Memory::Read32(enemy + 0x138u) < 10u &&
               SdRead(SdRead(fighter + 0x80u) + 0x10u) == 0u;
    };
    SdEnemy& e = SdSlot(fighter);
    const bool focus = SdRead(c.kumite + 0x24u) == fighter;
    e.focused = e.focused || focus;
    if (focus && !e.wasFocus) {
        e.inRange = 0.0f;
        e.sinceAttack = 0.0f;  // a new focus does not swing at once
    }
    e.wasFocus = focus;
    if (alive() && !focus && Memory::Read32(fighter + 0x88u) != 0u) {
        const uint32_t state = Memory::Read32(enemy + 0x138u);
        if ((state == 3u || state == 4u) && !SdSwinging(fighter)) {
            SdSetTarget(ctx, fighter, 0u);
        }
    }
    // Starting to fight also gives the player's Mii a goal; only the focus may.
    float playerGoal[3];
    for (uint32_t i = 0; i < 3u; ++i) {
        playerGoal[i] = Memory::ReadFloat32(c.playerMove + 0x48u + i * 4u);
    }
    ctx->gpr[3] = enemy;
    MKW_GUEST_FUNC(80638AFC)(ctx);
    if (!focus) {
        for (uint32_t i = 0; i < 3u; ++i) {
            Memory::WriteFloat32(c.playerMove + 0x48u + i * 4u, playerGoal[i]);
        }
    }

    if (!focus) {
        if (alive() && !SdSwinging(fighter)) {
            Memory::Write32(fighter + 0x1Cu, Memory::Read32(fighter + 0x1Cu) & ~3u);
        }
        return;
    }
    float dx, dz;
    const float dist = SdDistance(enemy, c.playerMove, dx, dz);
    if (!alive() || Memory::Read32(fighter + 0x88u) != c.player) {
        e.inRange = 0.0f;
        return;
    }
    if (Memory::Read32(enemy + 0x138u) == 4u && dist > 1.0f && dist < 100.0f) {
        const uint32_t fightDistAt = ctx->gpr[13] - 0x4940u;
        const float fight = Memory::Contains(fightDistAt, 4u) ? Memory::ReadFloat32(fightDistAt) : 20.0f;
        const float want = std::clamp(dist, kSdTooClose, std::clamp(fight, kSdTooClose, kSdAttackRange));
        const float gx = Memory::ReadFloat32(c.playerMove + 0xCu) + dx / dist * want;
        const float gz = Memory::ReadFloat32(c.playerMove + 0x14u) + dz / dist * want;
        if (std::isfinite(gx) && std::isfinite(gz)) {
            Memory::WriteFloat32(enemy + 0x48u, gx);
            Memory::WriteFloat32(enemy + 0x50u, gz);
        }
    }

    e.inRange = dist < kSdAttackRange ? e.inRange + c.step : 0.0f;
    const uint32_t input = SdRead(fighter + 0x68u), decision = SdRead(input + 0x5Cu);
    if (input == 0u || !Memory::Contains(input, 0x90u) || decision == 0u || !Memory::Contains(decision, 0x1Cu)) {
        return;
    }
    const uint32_t doing = Memory::Read32(decision + 0xCu);
    e.sinceAttack = doing == 1u ? 0.0f : e.sinceAttack + c.step;
    if (e.inRange < 20.0f) {
        return;
    }
    Memory::Write32(enemy + 0x170u, 1u);
    Memory::Write32(fighter + 0x1Cu, Memory::Read32(fighter + 0x1Cu) | 3u);
    // The CPU's own conditions for a swing (0x80614EE8) without its roll: no training, may attack, able, not stunned.
    if (doing != 0u || e.sinceAttack < e.pause || Memory::Read32(input + 0x7Cu) != 0u ||
        Memory::Read32(input + 0x8Cu) == 0u) {
        return;
    }
    ctx->gpr[3] = fighter;
    MKW_GUEST_FUNC(805F3B18)(ctx);
    if (ctx->gpr[3] == 0u) {
        return;
    }
    ctx->gpr[3] = fighter;
    MKW_GUEST_FUNC(805F3BAC)(ctx);
    if (ctx->gpr[3] != 0u) {
        return;
    }
    if (SdLog()) {
        std::fprintf(stderr, "[wsr-vr] showdown enemy 0x%08X attacks (%.1f u, %.0f frames after its last)\n", fighter, dist,
                     e.sinceAttack);
    }
    ctx->gpr[3] = decision;
    ctx->gpr[4] = 1u;
    MKW_GUEST_FUNC(806152F0)(ctx);
    e.sinceAttack = 0.0f;
    e.pause = 90.0f + 90.0f * SdRandom01();
}
REGISTER_NATIVE_FUNCTION_AS(0x80638AFC, WsrSwfShowdownEnemy_80638afc, "WsrSwfShowdownEnemy_80638afc");

namespace mkw::vr {
// Netplay 2P: true when `fighterAddr` is the remote human opponent (defined in wsr_vr_swordplay.cpp;
// always false offline).
bool WsrVRSwfIsRemoteHuman(uint32_t fighterAddr, float& outSwingPower) noexcept;
}  // namespace mkw::vr

// Sword hit test, 0x80601240(attacker's FighterSwordCol, defending fighter). User, 2026-12-23: "blocking is quite bad
// ... we should redo how hit detection works". The game blocks only while the defender guards, against its current
// target and with the blades about crossed (50 degrees). For the player the blades themselves decide: if the attacker's
// blade, swept from its last pose to this one, comes within kBlockReach of the player's, the hit is blocked at any angle,
// swinging or still, whoever attacks. Otherwise the game's own test runs. The game does the rest (recoil, sound, stun).
// Netplay 2P: the same blade rule runs symmetrically when the defender is the remote human.
extern "C" void WsrSwfHitTest_80601240(CpuContext* ctx) {
    constexpr float kBlockReach = 2.5f;  // u, 25 cm
    const uint32_t atk = ctx->gpr[3], def = ctx->gpr[4], r13 = ctx->gpr[13];
    float swing = 0.0f;
    const bool localHuman = mkw::vr::WsrVRSwfIsPlayer(def, swing);
    float remoteSwing = 0.0f;
    const bool remoteHuman = !localHuman && mkw::vr::WsrVRSwfIsRemoteHuman(def, remoteSwing);
    if (remoteHuman) {
        swing = remoteSwing;
    }
    if ((!localHuman && !remoteHuman) || !Memory::Contains(atk, 0xFCu) || !Memory::Contains(def, 0x8Cu)) {
        MKW_GUEST_FUNC(80601240)(ctx);
        return;
    }
    const uint32_t attacker = Memory::Read32(atk + 8u);
    const uint32_t input = Memory::Read32(def + 0x68u), col = Memory::Read32(def + 0x74u);
    const uint32_t before = Memory::Read32(atk + 0xECu);
    float dist = 1.0e9f;
    if (input != 0u && col != 0u && Memory::Contains(input, 0x40u) && Memory::Contains(col, 0xFCu)) {
        float ph[3], pt[3], h1[3], t1[3], h0[3], t0[3];
        SwfBlade(col + 0x3Cu, col + 0x60u, ph, pt);
        SwfBlade(atk + 0x3Cu, atk + 0x60u, h1, t1);
        SwfBlade(atk + 0x6Cu, atk + 0x90u, h0, t0);
        for (int step = 0; step <= 4; ++step) {
            const float k = static_cast<float>(step) * 0.25f;
            float h[3], t[3];
            for (int i = 0; i < 3; ++i) {
                h[i] = h0[i] + (h1[i] - h0[i]) * k;
                t[i] = t0[i] + (t1[i] - t0[i]) * k;
            }
            const float d = SwfSegmentDistance(h, t, ph, pt);
            if (std::isfinite(d)) {
                dist = std::min(dist, d);
            }
        }
    }
    const bool meet = dist <= kBlockReach;
    if (meet) {
        const uint32_t radiusAt = r13 - 0x4854u, angleA = r13 - 0x4844u, angleB = r13 - 0x4840u;
        const uint32_t guard = Memory::Read32(input + 0xCu), flags = Memory::Read32(def + 0x1Cu);
        const uint32_t target = Memory::Read32(def + 0x88u);
        const float penalty = Memory::ReadFloat32(col + 0xE8u), radius = Memory::ReadFloat32(radiusAt);
        const float a = Memory::ReadFloat32(angleA), b = Memory::ReadFloat32(angleB);
        Memory::Write32(input + 0xCu, 1u);
        Memory::Write32(def + 0x1Cu, flags | 0x80u);
        Memory::Write32(def + 0x88u, attacker);
        Memory::WriteFloat32(col + 0xE8u, 0.0f);
        Memory::WriteFloat32(radiusAt, kBlockReach);
        Memory::WriteFloat32(angleA, 1000.0f);
        Memory::WriteFloat32(angleB, 1000.0f);
        MKW_GUEST_FUNC(80601240)(ctx);
        Memory::Write32(input + 0xCu, guard);
        Memory::Write32(def + 0x1Cu, (Memory::Read32(def + 0x1Cu) & ~0x80u) | (flags & 0x80u));
        Memory::Write32(def + 0x88u, target);
        Memory::WriteFloat32(col + 0xE8u, penalty);
        Memory::WriteFloat32(radiusAt, radius);
        Memory::WriteFloat32(angleA, a);
        Memory::WriteFloat32(angleB, b);
    } else {
        MKW_GUEST_FUNC(80601240)(ctx);
    }
    const uint32_t after = Memory::Read32(atk + 0xECu);
    static uint32_t s_logs = 0u;
    if (after != before && after != 0u && s_logs < 120u) {
        ++s_logs;
        std::fprintf(stderr, "[wsr-vr] swordplay %s: %s (blades %.1f u apart, own swing %.1f)\n",
                     remoteHuman ? "attack on the remote player" : "attack on the player",
                     after == 1u ? (meet ? "blocked, blades met" : "blocked, game's guard rule") : "HIT",
                     std::min(dist, 999.0f), swing);
    }
}
REGISTER_NATIVE_FUNCTION_AS(0x80601240, WsrSwfHitTest_80601240, "WsrSwfHitTest_80601240");



// TEMP guest-thread sampling profiler (user: Showdown audio lags / drops while the guest loop runs
// at 40-50 fps and the renderer stays at 4-6 ms). Guest threads are fibers on one host thread
// (host_context.cpp ConvertThreadToFiber), so sampling that thread covers all guest code. About
// every millisecond while scene 4 is active: SuspendThread, GetThreadContext, a short
// RtlVirtualUnwind walk (up to 12 frames, no heap use while suspended), ResumeThread. Every 10 s
// (or when the Swordplay mode changes) it prints
//   [wsr-prof] mode=<0 duel|1 slice|2 showdown> secs= samples= fps-ish
//   [wsr-prof] leaf <rva>:<count> ...          (top 30 instruction addresses)
//   [wsr-prof] incl <rva>:<count> ...          (top 60 return addresses, each counted once per sample)
//   [wsr-prof] xleaf <rva>:<count> ...         (samples in a DLL: innermost exe frame, i.e. our caller)
//   [wsr-prof] mods / dleaf <dll>[+off]:<count> (those samples by module, and by 256-byte bucket)
// RVAs are relative to the exe's image base; symbolize offline with llvm-nm on ViiSportsResort.exe.
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <thread>
#include "gx_thread.h"
#include <string>

namespace {
std::atomic<bool> g_profStarted{false};
// WSR_VR_PROFILE=any samples every scene (for testing from the menus); default Swordplay only.
bool ProfileAnyScene() noexcept {
    static const bool any = [] {
        const char* v = std::getenv("WSR_VR_PROFILE");
        return v != nullptr && std::strcmp(v, "any") == 0;
    }();
    return any;
}

void PrintTop(const char* label, const std::unordered_map<uint32_t, uint32_t>& counts, size_t topN) {
    std::vector<std::pair<uint32_t, uint32_t>> v(counts.begin(), counts.end());
    std::sort(v.begin(), v.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
    if (v.size() > topN) {
        v.resize(topN);
    }
    for (size_t i = 0; i < v.size(); i += 10) {
        char line[512];
        size_t used = static_cast<size_t>(std::snprintf(line, sizeof(line), "[wsr-prof] %s", label));
        for (size_t k = i; k < v.size() && k < i + 10 && used + 24 < sizeof(line); ++k) {
            used += static_cast<size_t>(
                std::snprintf(line + used, sizeof(line) - used, " %X:%u", v[k].first, v[k].second));
        }
        std::fprintf(stderr, "%s\n", line);
    }
}

struct ProfSampler {
    HANDLE handle = nullptr;
    const char* tag = "";
    std::unordered_map<uint32_t, uint32_t> leaf;
    std::unordered_map<uint32_t, uint32_t> incl;
    // Samples whose innermost frame is outside the exe (Dawn, libc++, the CRT, ntdll, the driver):
    // the innermost exe frame on the stack (which of our calls into a DLL costs the time), and
    // the raw leaf address (resolved to module+offset at flush, after the thread is resumed).
    std::unordered_map<uint32_t, uint32_t> xleaf;
    std::unordered_map<uint64_t, uint32_t> dleaf;
    uint32_t samples = 0;
};

// "<module>+<offset>" for an address outside the exe, or "?" when no module claims it.
std::string ProfModuleOf(uint64_t addr, uint64_t* offsetOut) {
    HMODULE mod = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(addr), &mod) ||
        mod == nullptr) {
        *offsetOut = addr;
        return "?";
    }
    wchar_t path[MAX_PATH];
    const DWORD len = GetModuleFileNameW(mod, path, MAX_PATH);
    std::string name;
    const wchar_t* base = path;
    for (DWORD i = 0; i < len; ++i) {
        if (path[i] == L'\\' || path[i] == L'/') {
            base = path + i + 1;
        }
    }
    for (const wchar_t* p = base; *p != L'\0' && p < path + len; ++p) {
        name.push_back(*p < 128 ? static_cast<char>(*p) : '_');
    }
    *offsetOut = addr - reinterpret_cast<uint64_t>(mod);
    return name;
}

void PrintDllLeaves(const std::unordered_map<uint64_t, uint32_t>& dleaf) {
    std::unordered_map<std::string, uint32_t> byModule;
    std::unordered_map<std::string, uint32_t> byOffset;
    for (const auto& [addr, count] : dleaf) {
        uint64_t off = 0;
        const std::string mod = ProfModuleOf(addr, &off);
        byModule[mod] += count;
        char key[160];
        // 256-byte buckets: nearby instructions of one hot loop land together.
        std::snprintf(key, sizeof(key), "%s+%llX", mod.c_str(), static_cast<unsigned long long>(off & ~0xFFull));
        byOffset[key] += count;
    }
    const auto print = [](const char* label, std::unordered_map<std::string, uint32_t>& m, size_t topN) {
        std::vector<std::pair<std::string, uint32_t>> v(m.begin(), m.end());
        std::sort(v.begin(), v.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
        if (v.size() > topN) {
            v.resize(topN);
        }
        for (size_t i = 0; i < v.size(); i += 8) {
            std::string line = std::string("[wsr-prof] ") + label;
            for (size_t k = i; k < v.size() && k < i + 8; ++k) {
                line += " " + v[k].first + ":" + std::to_string(v[k].second);
            }
            std::fprintf(stderr, "%s\n", line.c_str());
        }
    };
    print("mods", byModule, 16);
    print("dleaf", byOffset, 40);
}

// One sample of `t`: suspend, read the context, walk up to 16 frames, resume. No heap use while
// the thread is suspended (it may hold the heap lock).
void ProfSampleOnce(ProfSampler& t, uint64_t base) {
    constexpr uint32_t kMaxFrames = 16;
    uint64_t frames[kMaxFrames];
    uint32_t n = 0;
    if (t.handle == nullptr || SuspendThread(t.handle) == static_cast<DWORD>(-1)) {
        return;
    }
    CONTEXT c{};
    c.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
    if (GetThreadContext(t.handle, &c)) {
        frames[n++] = c.Rip;
        CONTEXT u = c;
        while (n < kMaxFrames) {
            DWORD64 imageBase = 0;
            PRUNTIME_FUNCTION fn = RtlLookupFunctionEntry(u.Rip, &imageBase, nullptr);
            if (fn == nullptr) {
                // Only the innermost frame may be a frameless leaf (return address at [rsp]);
                // anything else without unwind data ends the walk rather than guessing.
                if (n > 1u || u.Rsp < c.Rsp || u.Rsp - c.Rsp > (1u << 20)) {
                    break;
                }
                u.Rip = *reinterpret_cast<DWORD64*>(u.Rsp);
                u.Rsp += 8;
            } else {
                PVOID handlerData = nullptr;
                DWORD64 establisher = 0;
                RtlVirtualUnwind(UNW_FLAG_NHANDLER, imageBase, u.Rip, fn, &u, &handlerData, &establisher, nullptr);
            }
            if (u.Rip == 0) {
                break;
            }
            frames[n++] = u.Rip;
        }
    }
    ResumeThread(t.handle);
    if (n == 0u) {
        return;
    }
    ++t.samples;
    const auto rva = [&](uint64_t a) -> uint32_t {
        return a >= base && a - base < 0xFFFFFFFFull ? static_cast<uint32_t>(a - base) : 0xFFFFFFFFu;
    };
    ++t.leaf[rva(frames[0])];
    if (rva(frames[0]) == 0xFFFFFFFFu) {
        ++t.dleaf[frames[0]];
        for (uint32_t i = 1; i < n; ++i) {
            if (rva(frames[i]) != 0xFFFFFFFFu) {
                ++t.xleaf[rva(frames[i])];
                break;
            }
        }
    }
    uint32_t seen[kMaxFrames];
    uint32_t seenCount = 0;
    for (uint32_t i = 1; i < n; ++i) {
        const uint32_t r = rva(frames[i]);
        bool dup = false;
        for (uint32_t k = 0; k < seenCount; ++k) {
            dup = dup || seen[k] == r;
        }
        if (!dup) {
            seen[seenCount++] = r;
            ++t.incl[r];
        }
    }
}

void GuestProfilerLoop(HANDLE guest) {
    const uint64_t base = reinterpret_cast<uint64_t>(GetModuleHandleW(nullptr));
    ProfSampler threads[2];
    threads[0].handle = guest;
    threads[0].tag = "guest";
    threads[1].tag = "gx";
    int32_t mode = -1;
    auto windowStart = std::chrono::steady_clock::now();
    const auto flush = [&](const char* why) {
        const double secs =
            std::chrono::duration<double>(std::chrono::steady_clock::now() - windowStart).count();
        for (ProfSampler& t : threads) {
            if (t.samples >= 200u) {
                std::fprintf(stderr, "[wsr-prof] thread=%s mode=%d secs=%.1f samples=%u (%s) base=0x%llX\n", t.tag, mode,
                             secs, t.samples, why, static_cast<unsigned long long>(base));
                PrintTop("leaf", t.leaf, 30);
                PrintTop("incl", t.incl, 80);
                PrintTop("xleaf", t.xleaf, 40);
                PrintDllLeaves(t.dleaf);
            }
            t.leaf.clear();
            t.incl.clear();
            t.xleaf.clear();
            t.dleaf.clear();
            t.samples = 0;
        }
        windowStart = std::chrono::steady_clock::now();
    };
    for (;;) {
        Sleep(1);
        if (mkw::vr::WsrVRCurrentSceneId() != 4 && !ProfileAnyScene()) {
            if (threads[0].samples != 0u) {
                flush("scene-left");
            }
            continue;
        }
        if (threads[1].handle == nullptr) {
            const uint32_t gxTid = GxThread::NativeThreadId();
            if (gxTid > 1u) {
                threads[1].handle = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION,
                                               FALSE, gxTid);
                std::fprintf(stderr, "[wsr-prof] sampling GX thread tid=%u (%s)\n", gxTid,
                             threads[1].handle != nullptr ? "ok" : "open failed");
            }
        }
        const int32_t m = mkw::vr::WsrVRSwordplayMode();
        if (m != mode) {
            if (threads[0].samples != 0u) {
                flush("mode-change");
            }
            mode = m;
        }
        for (ProfSampler& t : threads) {
            ProfSampleOnce(t, base);
        }
        if (std::chrono::steady_clock::now() - windowStart >= std::chrono::seconds(10)) {
            flush("window");
        }
    }
}
} // namespace

namespace mkw::vr {
void WsrVRStartGuestProfiler() noexcept {
    if (g_profStarted.load(std::memory_order_relaxed) ||
        (mkw::vr::WsrVRCurrentSceneId() != 4 && !ProfileAnyScene()) || g_profStarted.exchange(true)) {
        return;
    }
    const char* v = std::getenv("WSR_VR_PROFILE");
    if (v != nullptr && v[0] == '0') {
        return;
    }
    HANDLE self = nullptr;
    if (!DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &self,
                         THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, 0)) {
        return;
    }
    std::fprintf(stderr, "[wsr-prof] sampling guest thread tid=%lu\n", GetCurrentThreadId());
    std::thread(GuestProfilerLoop, self).detach();
}
} // namespace mkw::vr
#else
namespace mkw::vr {
void WsrVRStartGuestProfiler() noexcept {}
} // namespace mkw::vr
#endif
