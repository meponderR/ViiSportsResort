// gx_transform.cpp - Viewport, Projection, and Matrix Functions
#include "isa/big_endian.h"
#include "gx_internal.h"
#include "vr/wsr_vr_scene.h"
#include "vr/mkw_vr_policy.h"

#include <cstdio>

namespace {
    static inline void SwapBeF32ArrayToHost(const uint32_t* srcBe, float* dst, size_t count) {
        const auto* bytes = reinterpret_cast<const uint8_t*>(srcBe);
        for (size_t i = 0; i < count; ++i) {
            dst[i] = BigEndian::ReadFloat32(bytes + i * sizeof(uint32_t));
        }
    }

    static void UpdateProjectionVectorFromMatrix(const float* mtxRowMajor, GXProjectionType projType) {
        g_projectionVector[0] = (projType == GX_PERSPECTIVE) ? 0.0f : 1.0f;
        g_projectionVector[1] = mtxRowMajor[0];
        g_projectionVector[3] = mtxRowMajor[5];
        g_projectionVector[5] = mtxRowMajor[10];
        g_projectionVector[6] = mtxRowMajor[11];
        if (projType == GX_PERSPECTIVE) {
            g_projectionVector[2] = mtxRowMajor[2];
            g_projectionVector[4] = mtxRowMajor[6];
        } else {
            g_projectionVector[2] = mtxRowMajor[3];
            g_projectionVector[4] = mtxRowMajor[7];
        }
    }

    static void UpdateProjectionVectorFromProjV(const float* projV) {
        std::memcpy(g_projectionVector, projV, sizeof(g_projectionVector));
    }

    // The SDK copies matrices into the FIFO at call time, so immediate loads
    // are snapshotted on the game thread; indexed loads read guest memory when
    // the GX thread reaches them, as the GP does.
    struct GxMtxSnapshot {
        float m[16];
    };

    static void GX__SetViewportJitter_gx(float l, float t, float w, float h, float nz, float fz, uint32_t f) {
        GXSetViewportJitter(l, t, w, h, nz, fz, f);
    }
    static void GX__SetViewport_gx(float l, float t, float w, float h, float nz, float fz) {
        GXSetViewport(l, t, w, h, nz, fz);
    }
    static void GX__SetZScaleOffset_gx(float s, float o) { GXSetZScaleOffset(s, o); }
    static void GX__SetScissorBoxOffset_gx(int32_t xo, int32_t yo) { GXSetScissorBoxOffset(xo, yo); }
    static void GX__SetScissor_gx(uint32_t l, uint32_t t, uint32_t w, uint32_t h) { GXSetScissor(l, t, w, h); }
    static void GX__SetProjection_gx(GxMtxSnapshot proj, uint32_t pt) {
        GXSetProjection(proj.m, (GXProjectionType)pt);
    }
    static void GX__LoadPosMtxImm_gx(GxMtxSnapshot mtx, uint32_t id) { GXLoadPosMtxImm((float(*)[4])mtx.m, id); }
    static void GX__LoadNrmMtxImm_gx(GxMtxSnapshot mtx, uint32_t id) { GXLoadNrmMtxImm((float(*)[4])mtx.m, id); }
    static void GX__LoadTexMtxImm_gx(GxMtxSnapshot mtx, uint32_t id, uint32_t t) {
        GXLoadTexMtxImm(mtx.m, id, (GXTexMtxType)t);
    }
}

// ============================================================================
// Viewport
// ============================================================================

// Viewport and scissor go to aurora in guest EFB coordinates, mapped to the active render target
// exactly once inside gx::map_logical_viewport/map_logical_scissor. A prior VI origin/scale
// transform double-transformed menu viewports and broke 640x480 overscan, so it was removed.
extern "C" void GX__SetViewportJitter_80039D70(float l, float t, float w, float h, float nz, float fz, uint32_t f) {
    g_viewportState[0]=l; g_viewportState[1]=t; g_viewportState[2]=w; g_viewportState[3]=h; g_viewportState[4]=nz; g_viewportState[5]=fz;
    GxThread::Post(&GX__SetViewportJitter_gx, l, t, w, h, nz, fz, f);
}
PPC_NATIVE_OVERRIDE_VOID(80039D70, GX__SetViewportJitter_80039D70, (float l, float t, float w, float h, float nz, float fz, uint32_t f), (l, t, w, h, nz, fz, f));

extern "C" void GX__SetViewport_80039db0(float l, float t, float w, float h, float nz, float fz) {
    g_viewportState[0]=l; g_viewportState[1]=t; g_viewportState[2]=w; g_viewportState[3]=h; g_viewportState[4]=nz; g_viewportState[5]=fz;
    GxThread::Post(&GX__SetViewport_gx, l, t, w, h, nz, fz);
}
PPC_NATIVE_OVERRIDE_VOID(80039db0, GX__SetViewport_80039db0, (float l, float t, float w, float h, float nz, float fz), (l, t, w, h, nz, fz));

extern "C" void GX__GetViewportv_80039de0(uint32_t oa) {
    // EGG::StateGX::GXSetViewport (0x802418D0) reads the current viewport unconditionally, and
    // every offscreen bake reaches it via its clear pass (0x8023DE7C) before building its own
    // projection, so arming the frustum-scale bypass here always beats the bake, including
    // RaceScene::createSubsystems's frame-boundary-less ones. Gated to one walk per GX frame to
    // skip the cross-TU call on repeats, while the first viewport read of each frame stays unthrottled.
    static int lastBypassFrame = -1;
    if (lastBypassFrame != g_gxFrameCount) {
        lastBypassFrame = g_gxFrameCount;
        AssertMkwOffscreenScreenBypass();
    }
    if (!oa) return; for(int i=0; i<6; ++i) WriteGuestFloat(oa + i*4, g_viewportState[i]);
}
PPC_NATIVE_OVERRIDE_VOID(80039de0, GX__GetViewportv_80039de0, (uint32_t oa), (oa));

extern "C" void GX__SetZScaleOffset_80039E00(float s, float o) {
    GxThread::Post(&GX__SetZScaleOffset_gx, s, o);
    try {
        const uint32_t gd = Memory::Read32(kGXDataPtrAddr);
        if (gd) {
            constexpr float kZ24Scale = 16777215.0f;
            Memory::WriteFloat32(gd + 0x55Cu, kZ24Scale * o);
            Memory::WriteFloat32(gd + 0x560u, 1.0f + kZ24Scale * s);
            Memory::Write32(gd + 0x5FCu, Memory::Read32(gd + 0x5FCu) | 0x10000000u);
        }
    } catch (...) {}
}
PPC_NATIVE_OVERRIDE_VOID(80039E00, GX__SetZScaleOffset_80039E00, (float s, float o), (s, o));

extern "C" void GX__SetScissorBoxOffset_80039ef0(int32_t xo, int32_t yo) {
    GxThread::Post(&GX__SetScissorBoxOffset_gx, xo, yo);
    try {
        const uint32_t gd = Memory::Read32(kGXDataPtrAddr);
        if (gd) Memory::Write16(gd + 2, 0);
    } catch (...) {}
}
PPC_NATIVE_OVERRIDE_VOID(80039ef0, GX__SetScissorBoxOffset_80039ef0, (int32_t xo, int32_t yo), (xo, yo));

// ============================================================================
// Scissor
// ============================================================================

extern "C" void GX__SetScissor_80039E30(uint32_t l, uint32_t t, uint32_t w, uint32_t h) {
    g_scissorLeft=(int32_t)l; g_scissorTop=(int32_t)t; g_scissorWidth=(int32_t)w; g_scissorHeight=(int32_t)h;
    try { uint32_t gd=Memory::Read32(kGXDataPtrAddr); if(gd){
        uint32_t r148=Memory::Read32(gd+0x148), r14c=Memory::Read32(gd+0x14c);
        uint32_t sx=g_scissorLeft+0x156, sy=g_scissorTop+0x156, ex=sx+g_scissorWidth-1, ey=sy+g_scissorHeight-1;
        Memory::Write32(gd+0x148, ((sx<<12)&0x7ff000u)|(sy&0x7ffu)|(r148&0xff800800u));
        Memory::Write32(gd+0x14c, ((ex<<12)&0x7ff000u)|(ey&0x7ffu)|(r14c&0xff800800u));
        Memory::Write16(gd+2, 0);
    } } catch(...) {}
    // No viewport replay here: aurora recomputes viewport and scissor together
    // on every scissor change (set_logical_scissor -> apply_logical_render_state),
    // so re-issuing the current viewport would be duplicate work.
    GxThread::Post(&GX__SetScissor_gx, l, t, w, h);
}
PPC_NATIVE_OVERRIDE_VOID(80039E30, GX__SetScissor_80039E30, (uint32_t l, uint32_t t, uint32_t w, uint32_t h), (l, t, w, h));

// ============================================================================
// Projection
// ============================================================================

// VR near-plane clamp. The headset eyes reuse the game projection's depth terms
// (aurora stereo_replay::compose_projection replaces only the four frustum coefficients), so the
// flat camera's near plane, set for a camera standing well back from the fighters, also cut away
// everything that close to the player's head: Miis just behind, the Showdown bridge underfoot,
// nearby stands. GX perspective row 2 is (0, 0, A, B) with A = -n/(f-n), B = -fn/(f-n)
// (MTX::C_MTXPerspective 0x8003F5A0 / C_MTXFrustum 0x8003F500), so n = B/(A-1), f = B/A.
// Only the GPU copy is changed: the guest's projection vector (GXGetProjectionv) keeps the
// game's own values. Applies to main perspective views (viewport >= 560x400, the same test
// WsrVRObserveProjection uses) in the scenes of VrNearClampForScene while an OpenXR session is active.
// Table Tennis (scene 11) too (user, run base_1797531832: "part of the table is cut off": the near end of
// the table, a few units in front of the player, was clipped by the plane of the game camera standing
// ~40 u behind): clamped to 0.5 u there (~7 cm at the player's ~7.5 u/m).
// Archery (scene 6) too (user: "there is a plane that is close to the face that if you bring the bow too close
// to, the bow starts to become invisible"): the bow and the string hand come right up to the eye at full draw,
// so 0.2 u there (~2 cm).
// 0 for a scene that keeps the game's own near plane.
static float VrNearClampForScene(int32_t scene) {
    switch (scene) {
    case 4:
        return 1.0f;  // 10 cm at WSR's 10 units per metre
    case 6:
        return 0.2f;
    case 11:
    case 12:  // Wakeboarding: the handle and the rope's end are in the player's hands
    case 5:   // the vehicles: handlebars, cockpit and paddle are close to the eyes
    case 10:
    case 13:
    case 16:
        return 0.5f;
    default:
        return 0.f;
    }
}

// The near plane ClampVrNearPlane gives main perspective views right now, or 0 when it is not active. The game's
// perspective fog (GXSetFog A = fn/((f-n)(e-s)), B = f/(f-n)) is built for its own near plane, so gx_pixel.cpp
// rebuilds it for this one; otherwise fog starts n/n2 times too close (Table Tennis grass, user 2026-12-17).
float GxVrNearClampUnits() {
    return mkw::vr::MkwVRPolicySessionActive() ? VrNearClampForScene(mkw::vr::WsrVRCurrentSceneId()) : 0.f;
}

static void ClampVrNearPlane(float* m) {
    const float n2 = GxVrNearClampUnits();
    if (!(n2 > 0.f) || g_viewportState[2] < 560.f || g_viewportState[3] < 400.f || m[14] != -1.f) {
        return;
    }
    const float a = m[10], b = m[11];
    if (!(a < 0.f) || !(b < 0.f) || a == 1.f) {
        return;
    }
    const float n = b / (a - 1.f), f = b / a;
    if (!(n > n2) || !(f > n)) {
        return;
    }
    m[10] = -n2 / (f - n2);
    m[11] = -(f * n2) / (f - n2);
    static float s_lastN = 0.f, s_lastF = 0.f;
    static uint32_t s_logs = 0;
    if ((n != s_lastN || f != s_lastF) && s_logs < 200u) {
        ++s_logs;
        s_lastN = n;
        s_lastF = f;
        std::fprintf(stderr, "[wsr-vr] near-clamp game near=%.2f far=%.1f -> near=%.2f (vp %.0fx%.0f)\n", n, f, n2,
                     g_viewportState[2], g_viewportState[3]);
    }
}

extern "C" void GX__SetProjection_800399e0(uint32_t ma, uint32_t pt) {
    const uint32_t* raw=(const uint32_t*)GuestToHostPtr(ma, 64); GxMtxSnapshot proj{};
    SwapBeF32ArrayToHost(raw, proj.m, 16);
    UpdateProjectionVectorFromMatrix(proj.m, (GXProjectionType)pt);
    if (static_cast<GXProjectionType>(pt) == GX_PERSPECTIVE) ClampVrNearPlane(proj.m);
    mkw::vr::WsrVRObserveViewport(static_cast<GXProjectionType>(pt) == GX_PERSPECTIVE, g_viewportState);
    mkw::vr::WsrVRObserveProjection(static_cast<GXProjectionType>(pt) == GX_PERSPECTIVE,
                                    g_viewportState[0], g_viewportState[1], g_viewportState[2], g_viewportState[3]);
    GxThread::Post(&GX__SetProjection_gx, proj, pt);
}
PPC_NATIVE_OVERRIDE_VOID(800399e0, GX__SetProjection_800399e0, (uint32_t ma, uint32_t pt), (ma, pt));

extern "C" void GX__SetProjectionv_80039A50(uint32_t pa) {
    const uint32_t* raw=(const uint32_t*)GuestToHostPtr(pa, 28); float v[7];
    SwapBeF32ArrayToHost(raw, v, 7);
    GXProjectionType pt=(v[0]!=0.f)?GX_ORTHOGRAPHIC:GX_PERSPECTIVE;
    GxMtxSnapshot proj{}; float* m = proj.m; m[0]=v[1]; m[5]=v[3]; m[10]=v[5]; m[11]=v[6];
    if(pt==GX_PERSPECTIVE){ m[2]=v[2]; m[6]=v[4]; m[14]=-1.f; } else { m[3]=v[2]; m[7]=v[4]; m[15]=1.f; }
    UpdateProjectionVectorFromProjV(v);
    if (pt == GX_PERSPECTIVE) ClampVrNearPlane(proj.m);
    mkw::vr::WsrVRObserveViewport(pt == GX_PERSPECTIVE, g_viewportState);
    mkw::vr::WsrVRObserveProjection(pt == GX_PERSPECTIVE, g_viewportState[0], g_viewportState[1],
                                    g_viewportState[2], g_viewportState[3]);
    GxThread::Post(&GX__SetProjection_gx, proj, static_cast<uint32_t>(pt));
}
PPC_NATIVE_OVERRIDE_VOID(80039A50, GX__SetProjectionv_80039A50, (uint32_t pa), (pa));

extern "C" void GX__GetProjectionv_80039aa0(uint32_t pa) {
    uint8_t* out = static_cast<uint8_t*>(GuestToHostPtr(pa, 28));
    for (int i = 0; i < 7; ++i) {
        BigEndian::WriteFloat32(out + i * sizeof(float), g_projectionVector[i]);
    }
}
PPC_NATIVE_OVERRIDE_VOID(80039aa0, GX__GetProjectionv_80039aa0, (uint32_t pa), (pa));

// ============================================================================
// Matrix Loading
// ============================================================================

extern "C" void GX__LoadPosMtxImm_80039ae0(uint32_t ma, uint32_t id) {
    const uint32_t* raw=(const uint32_t*)GuestToHostPtr(ma); GxMtxSnapshot mtx{};
    SwapBeF32ArrayToHost(raw, mtx.m, 12);
    mkw::vr::WsrVRObservePosMtx(mtx.m);  // TEMP glf-mv
    GxThread::Post(&GX__LoadPosMtxImm_gx, mtx, id);
}
PPC_NATIVE_OVERRIDE_VOID(80039ae0, GX__LoadPosMtxImm_80039ae0, (uint32_t ma, uint32_t id), (ma, id));

static void GX__LoadPosMtxIndx_80039b30_gx(uint32_t mi, uint32_t id) {
    const auto& arr=g_hleGxState.vtxArray[GX_POS_MTX_ARRAY];
    if(arr.base==0||arr.stride==0) return;
    const uint32_t* raw=(const uint32_t*)GuestToHostPtr(arr.base+mi*arr.stride, 48);
    if(raw){ float m[12]; SwapBeF32ArrayToHost(raw,m,12); GXLoadPosMtxImm((float(*)[4])m,id); }
}
GX_DEFERRED_OVERRIDE_VOID(80039b30, GX__LoadPosMtxIndx_80039b30, (uint32_t mi, uint32_t id), (mi, id));

extern "C" void GX__LoadNrmMtxImm_80039B60(uint32_t ma, uint32_t id) {
    const uint32_t* raw=(const uint32_t*)GuestToHostPtr(ma, 48); GxMtxSnapshot mtx{};
    SwapBeF32ArrayToHost(raw, mtx.m, 12);
    GxThread::Post(&GX__LoadNrmMtxImm_gx, mtx, id);
}
PPC_NATIVE_OVERRIDE_VOID(80039B60, GX__LoadNrmMtxImm_80039B60, (uint32_t ma, uint32_t id), (ma, id));

static void GX__LoadNrmMtxIndx3x3_80039bc0_gx(uint32_t mi, uint32_t id) {
    const auto& arr=g_hleGxState.vtxArray[GX_NRM_MTX_ARRAY];
    if(arr.base==0||arr.stride==0) return;
    const uint32_t* raw=(const uint32_t*)GuestToHostPtr(arr.base+mi*arr.stride, 36);
    if(raw){
        float src[9]{};
        float m[12]{};
        SwapBeF32ArrayToHost(raw, src, 9);
        for (uint32_t row = 0; row < 3; ++row) {
            for (uint32_t col = 0; col < 3; ++col) {
                m[row * 4 + col] = src[row * 3 + col];
            }
        }
        GXLoadNrmMtxImm((float(*)[4])m, id);
    }
}
GX_DEFERRED_OVERRIDE_VOID(80039bc0, GX__LoadNrmMtxIndx3x3_80039bc0, (uint32_t mi, uint32_t id), (mi, id));

extern "C" void GX__LoadTexMtxImm_80039C20(uint32_t ma, uint32_t id, uint32_t t) {
    size_t c=(t==(uint32_t)GX_MTX3x4)?12:8;
    const uint32_t* raw=(const uint32_t*)GuestToHostPtr(ma,c*4); GxMtxSnapshot mtx{};
    SwapBeF32ArrayToHost(raw, mtx.m, c);
    GxThread::Post(&GX__LoadTexMtxImm_gx, mtx, id, t);
}
PPC_NATIVE_OVERRIDE_VOID(80039C20, GX__LoadTexMtxImm_80039C20, (uint32_t ma, uint32_t id, uint32_t t), (ma, id, t));

static void GX__SetCurrentMtx_80039C00_gx(uint32_t id) { GXSetCurrentMtx(id); }
GX_DEFERRED_OVERRIDE_VOID(80039C00, GX__SetCurrentMtx_80039C00, (uint32_t id), (id));
