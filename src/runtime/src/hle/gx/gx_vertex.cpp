// gx_vertex.cpp - Vertex Descriptor and Attribute Functions
#include "gx_internal.h"
#include "netplay/wsr_netplay.h"
#include "gx_stream_common.h"
#include "fiber_manager.h"
#include "guest_interrupt_context.h"
#include "runtime_log.h"
#include "vr/wsr_vr_scene.h"

#include <cstdio>
#include <cstdlib>

// Game-thread mirror for the GXGet* overrides; the parser state in
// g_hleGxState belongs to the GX thread.
GxGameSideVertexState g_gxGameVertexState;

namespace {
uint32_t CanonicalVtxAttr(uint32_t attr) {
    return attr == GX_VA_NBT ? GX_VA_NRM : attr;
}

// There is deliberately no indexed-aurora path here. The immediate begin path
// streams vertex data incrementally, and aurora's indexed-array upload must
// precede the draw carrying the max-index bounds, which cannot be known without
// buffering the whole primitive. Indexed attributes are therefore expanded into
// the packed direct stream below (GX_INDEX8/16 -> GX_DIRECT).
void ApplyAuroraVtxStateForBegin(GXVtxFmt fmt) {
    GxStream::PublishAuroraVtxState(fmt,
                                    GxStream::AuroraVtxPublishOptions{
                                        /*includeNbt=*/false,
                                        /*fmtLoopFirst=*/static_cast<int>(GX_VA_POS),
                                        /*fmtLoopLast=*/static_cast<int>(GX_VA_TEX7)});
}
}

// ============================================================================
// Vertex Descriptor
// ============================================================================

static void GX__ClearVtxDesc_800341f0_gx() {
    bool changed = false;
    for(int i=0; i<26; ++i){
        changed |= g_hleGxState.vtxDesc[i] != GX_NONE;
        g_hleGxState.vtxDesc[i]=GX_NONE;
    }
    if (changed) g_hleGxState.InvalidateVtxLayoutHash();
    // GXClearVtxDesc resets descriptors only; array base/stride state persists.
    GXClearVtxDesc();
}
extern "C" void GX__ClearVtxDesc_800341f0() {
    for (int i = 0; i < 26; ++i) {
        g_gxGameVertexState.vtxDesc[i] = GX_NONE;
    }
    GxThread::Post(&GX__ClearVtxDesc_800341f0_gx);
}
PPC_NATIVE_OVERRIDE_VOID(800341f0, GX__ClearVtxDesc_800341f0, (), ());

static void GX__SetVtxDesc_80033940_gx(uint32_t a, uint32_t t) {
    const uint32_t attr = CanonicalVtxAttr(a);
    if(attr>=26||attr==GX_VA_NULL) return;
    const GXAttrType oldType = g_hleGxState.vtxDesc[attr];
    g_hleGxState.vtxDesc[attr]=(GXAttrType)t;
    if (a == GX_VA_NBT) {
        g_hleGxState.vtxDesc[GX_VA_NBT] = GX_NONE;
    }
    if (g_hleGxState.vtxDesc[attr] != oldType) g_hleGxState.InvalidateVtxLayoutHash();
    if(IsMatrixIndexAttr((GXAttr)attr)) return;
    GXSetVtxDesc((GXAttr)a, (t==GX_INDEX8||t==GX_INDEX16)?GX_DIRECT:(GXAttrType)t);
}
extern "C" void GX__SetVtxDesc_80033940(uint32_t a, uint32_t t) {
    const uint32_t attr = CanonicalVtxAttr(a);
    if (attr < 26 && attr != GX_VA_NULL) {
        g_gxGameVertexState.vtxDesc[attr] = (GXAttrType)t;
        if (a == GX_VA_NBT) {
            g_gxGameVertexState.vtxDesc[GX_VA_NBT] = GX_NONE;
        }
    }
    GxThread::Post(&GX__SetVtxDesc_80033940_gx, a, t);
}
PPC_NATIVE_OVERRIDE_VOID(80033940, GX__SetVtxDesc_80033940, (uint32_t a, uint32_t t), (a, t));

extern "C" void GX__SetVtxDescv_80033bb0(uint32_t la) {
    if(!la) return; uint32_t p=la;
    while(true){
        uint32_t a=Memory::Read32(p);
        if(a==0xFFu) break;
        GX__SetVtxDesc_80033940(a, Memory::Read32(p+4));
        p+=8;
    }
}
PPC_NATIVE_OVERRIDE_VOID(80033bb0, GX__SetVtxDescv_80033bb0, (uint32_t la), (la));

extern "C" void GX__GetVtxDesc_80033fa0(uint32_t a, uint32_t tp) {
    GXAttrType type = GX_NONE;
    const uint32_t attr = CanonicalVtxAttr(a);
    if (attr < GX_VA_MAX_ATTR && attr != GX_VA_NULL) {
        type = g_gxGameVertexState.vtxDesc[attr];
    }
    if (tp) {
        Memory::Write32(tp, static_cast<uint32_t>(type));
    }
}
PPC_NATIVE_OVERRIDE_VOID(80033fa0, GX__GetVtxDesc_80033fa0, (uint32_t a, uint32_t tp), (a, tp));

extern "C" void GX__GetVtxDescv_80034160(uint32_t la) {
    if (!la) {
        return;
    }

    uint32_t p = la;
    for (uint32_t a = GX_VA_PNMTXIDX; a <= GX_VA_TEX7; ++a) {
        Memory::Write32(p, a);
        Memory::Write32(p + 4, static_cast<uint32_t>(g_gxGameVertexState.vtxDesc[a]));
        p += 8;
    }
    Memory::Write32(p, GX_VA_NBT);
    Memory::Write32(p + 4, static_cast<uint32_t>(g_gxGameVertexState.vtxDesc[GX_VA_NRM]));
    p += 8;
    Memory::Write32(p, GX_VA_NULL);
}
PPC_NATIVE_OVERRIDE_VOID(80034160, GX__GetVtxDescv_80034160, (uint32_t la), (la));

// ============================================================================
// Vertex Attribute Format
// ============================================================================

static void GX__SetVtxAttrFmt_80034230_gx(uint32_t vf, uint32_t a, uint32_t c, uint32_t t, uint32_t fr) {
    const uint32_t attr = CanonicalVtxAttr(a);
    if(vf<8&&attr<26){
        const VtxAttrFmt oldFmt = g_hleGxState.vtxAttrFmt[vf][attr];
        g_hleGxState.vtxAttrFmt[vf][attr].cnt=(GXCompCnt)c;
        g_hleGxState.vtxAttrFmt[vf][attr].type=(GXCompType)t;
        g_hleGxState.vtxAttrFmt[vf][attr].frac=(u8)fr;
        if (a == GX_VA_NBT) {
            g_hleGxState.vtxAttrFmt[vf][GX_VA_NBT] = {};
        }
        const auto& newFmt = g_hleGxState.vtxAttrFmt[vf][attr];
        if (oldFmt.cnt != newFmt.cnt || oldFmt.type != newFmt.type || oldFmt.frac != newFmt.frac) {
            g_hleGxState.InvalidateVtxLayoutHash();
        }
    }
    if (vf >= GX_MAX_VTXFMT || a < GX_VA_POS || a >= GX_VA_MAX_ATTR) {
        return;
    }
    GXSetVtxAttrFmt((GXVtxFmt)vf, (GXAttr)a, (GXCompCnt)c, (GXCompType)t, (u8)fr);
}
extern "C" void GX__SetVtxAttrFmt_80034230(uint32_t vf, uint32_t a, uint32_t c, uint32_t t, uint32_t fr) {
    const uint32_t attr = CanonicalVtxAttr(a);
    if (vf < 8 && attr < 26) {
        VtxAttrFmt& fmt = g_gxGameVertexState.vtxAttrFmt[vf][attr];
        fmt.cnt = (GXCompCnt)c;
        fmt.type = (GXCompType)t;
        fmt.frac = (u8)fr;
        if (a == GX_VA_NBT) {
            g_gxGameVertexState.vtxAttrFmt[vf][GX_VA_NBT] = {};
        }
    }
    GxThread::Post(&GX__SetVtxAttrFmt_80034230_gx, vf, a, c, t, fr);
}
PPC_NATIVE_OVERRIDE_VOID(80034230, GX__SetVtxAttrFmt_80034230, (uint32_t vf, uint32_t a, uint32_t c, uint32_t t, uint32_t fr), (vf, a, c, t, fr));

extern "C" void GX__SetVtxAttrFmtv_800343d0(uint32_t vf, uint32_t la) {
    if(!la) return; uint32_t p=la;
    while(true){
        uint32_t a=Memory::Read32(p);
        if(a==0xFFu) break;
        GX__SetVtxAttrFmt_80034230(vf, a, Memory::Read32(p+4), Memory::Read32(p+8), Memory::Read8(p+12));
        p+=16;
    }
}
PPC_NATIVE_OVERRIDE_VOID(800343d0, GX__SetVtxAttrFmtv_800343d0, (uint32_t vf, uint32_t la), (vf, la));

extern "C" void GX__GetVtxAttrFmt_80034620(uint32_t vf, uint32_t a, uint32_t cp, uint32_t tp, uint32_t fp) {
    VtxAttrFmt fmt{};
    const uint32_t attr = CanonicalVtxAttr(a);
    if (vf < 8 && attr < GX_VA_MAX_ATTR && attr != GX_VA_NULL) {
        fmt = g_gxGameVertexState.vtxAttrFmt[vf][attr];
    }
    if (cp) {
        Memory::Write32(cp, static_cast<uint32_t>(fmt.cnt));
    }
    if (tp) {
        Memory::Write32(tp, static_cast<uint32_t>(fmt.type));
    }
    if (fp) {
        Memory::Write8(fp, fmt.frac);
    }
}
PPC_NATIVE_OVERRIDE_VOID(80034620, GX__GetVtxAttrFmt_80034620, (uint32_t vf, uint32_t a, uint32_t cp, uint32_t tp, uint32_t fp), (vf, a, cp, tp, fp));

extern "C" void GX__GetVtxAttrFmtv_80034880(uint32_t vf, uint32_t la) {
    if (!la) {
        return;
    }

    uint32_t p = la;
    for (uint32_t a = GX_VA_POS; a <= GX_VA_TEX7; ++a) {
        VtxAttrFmt fmt{};
        if (vf < 8) {
            fmt = g_gxGameVertexState.vtxAttrFmt[vf][a];
        }
        Memory::Write32(p, a);
        Memory::Write32(p + 4, static_cast<uint32_t>(fmt.cnt));
        Memory::Write32(p + 8, static_cast<uint32_t>(fmt.type));
        Memory::Write8(p + 12, fmt.frac);
        p += 16;
    }
    Memory::Write32(p, GX_VA_NULL);
}
PPC_NATIVE_OVERRIDE_VOID(80034880, GX__GetVtxAttrFmtv_80034880, (uint32_t vf, uint32_t la), (vf, la));

// ============================================================================
// Vertex Arrays
// ============================================================================

static void GX__SetArray_80034900_gx(uint32_t a, uint32_t ba, uint32_t str) {
    const uint32_t attr = CanonicalVtxAttr(a);
    if(attr<26){ g_hleGxState.vtxArray[attr].base=ba; g_hleGxState.vtxArray[attr].stride=str; }
}
GX_DEFERRED_OVERRIDE_VOID(80034900, GX__SetArray_80034900, (uint32_t a, uint32_t ba, uint32_t str), (a, ba, str));

// Switch-artifact entry point for the same SDK function; forwards rather than
// repeating the body.
extern "C" void GX__SetArray_80034788(uint32_t a, uint32_t b, uint32_t s) { GX__SetArray_80034900(a, b, s); }
PPC_NATIVE_OVERRIDE_VOID(80034788, GX__SetArray_80034788, (uint32_t a, uint32_t b, uint32_t s), (a, b, s));

// ============================================================================
// Texture Coordinate Generation
// ============================================================================

static void GX__SetNumTexGens_80034ba0_gx(uint32_t n) {
    GXSetNumTexGens((u8)n);
}
GX_DEFERRED_OVERRIDE_VOID(80034ba0, GX__SetNumTexGens_80034ba0, (uint32_t n), (n));

static void GX__SetTexCoordGen2_80034950_gx(uint32_t dc, uint32_t f, uint32_t sp, uint32_t m, uint32_t n, uint32_t pm) {
    if (sp >= static_cast<uint32_t>(GX_MAX_TEXGENSRC)) {
        uint32_t pc = 0;
        uint32_t lr = 0;
        if (auto* cpu = TryGetCpuContext()) {
            pc = cpu->pc;
            lr = cpu->lr;
        }
        RT_LOGF(RT_TAG_GX,
                "GXSetTexCoordGen2 invalid src=%u dst=%u type=%u mtx=%u norm=%u post=%u PC=0x%08X LR=0x%08X\n",
                sp, dc, f, m, n, pm, pc, lr);
    }
    GXSetTexCoordGen2((GXTexCoordID)dc, (GXTexGenType)f, (GXTexGenSrc)sp, m, (GXBool)n, pm);
}
GX_DEFERRED_OVERRIDE_VOID(80034950, GX__SetTexCoordGen2_80034950, (uint32_t dc, uint32_t f, uint32_t sp, uint32_t m, uint32_t n, uint32_t pm), (dc, f, sp, m, n, pm));

static void GX__EnableTexOffsets_80035a80_gx(uint32_t coord, uint32_t lineEnable, uint32_t pointEnable) {
    GXEnableTexOffsets(static_cast<GXTexCoordID>(coord),
                       lineEnable ? GX_TRUE : GX_FALSE,
                       pointEnable ? GX_TRUE : GX_FALSE);
}
GX_DEFERRED_OVERRIDE_VOID(80035a80, GX__EnableTexOffsets_80035a80, (uint32_t coord, uint32_t lineEnable, uint32_t pointEnable), (coord, lineEnable, pointEnable));

static void GX__SetLineWidth_80035a00_gx(uint32_t width, uint32_t texOffsets) {
    GXSetLineWidth(static_cast<u8>(width), static_cast<GXTexOffset>(texOffsets));
}
GX_DEFERRED_OVERRIDE_VOID(80035a00, GX__SetLineWidth_80035a00, (uint32_t width, uint32_t texOffsets), (width, texOffsets));

static void GX__SetPointSize_80035a40_gx(uint32_t pointSize, uint32_t texOffsets) {
    GXSetPointSize(static_cast<u8>(pointSize), static_cast<GXTexOffset>(texOffsets));
}
GX_DEFERRED_OVERRIDE_VOID(80035a40, GX__SetPointSize_80035a40, (uint32_t pointSize, uint32_t texOffsets), (pointSize, texOffsets));

// ============================================================================
// Begin/End Drawing
// ============================================================================

namespace {
thread_local bool g_inGxBeginOrFifo = false;
thread_local std::chrono::steady_clock::time_point g_nextDeferredTimingPoll{};

void ServiceDeferredTimingDuringGxWork() {
    if (mkw::netplay::IsDeterministicClockActive()) {
        return;
    }
    if (g_inGxBeginOrFifo) {
        return;
    }

    // GX__Begin runs thousands of times a frame, and reading the clock on each one was 2% of the
    // game thread on the Quest. The poll has a 1 ms cadence, so sampling the clock on every
    // sixteenth call keeps it within a few microseconds of that. A plain static: GX runs on the
    // one guest-facing thread, and a thread_local here would cost a resolver call per access.
    static uint32_t s_pollCountdown = 0;
    if (s_pollCountdown != 0) {
        --s_pollCountdown;
        return;
    }
    s_pollCountdown = 15;
    const auto now = std::chrono::steady_clock::now();
    if (now < g_nextDeferredTimingPoll) {
        return;
    }
    g_nextDeferredTimingPoll = now + std::chrono::milliseconds(1);

    g_inGxBeginOrFifo = true;
    try {
        if (Fiber::GuestFiberManager::IsInitialized()) {
            // VI callbacks are what advance EGG::AsyncDisplay on NTSC/PAL60;
            // PAL50 uses an OS alarm. Keep both clocks moving while a slow
            // host frame is still being submitted, but defer fiber switches
            // and Aurora work until the native GX call has unwound.
            VI_HLE_ProcessRetracesDeferred(8);
            OS_HLE_ProcessAlarmsDeferred(8);
        } else if (TryGetCpuContext() != nullptr) {
            // Same interrupt isolation as the deferred paths above: this GX call
            // is mid-execution of a translated function, so the retrace
            // callbacks must not publish their registers into its context.
            GuestInterruptCallbackContext interrupt;
            VI_HLE_PollRetrace(interrupt.get());
        }
    } catch (...) {
        g_inGxBeginOrFifo = false;
        throw;
    }
    g_inGxBeginOrFifo = false;
}
}

void GX__Begin_gx(uint32_t t, uint32_t vf, uint32_t nv) {
    ApplyAuroraVtxStateForBegin(static_cast<GXVtxFmt>(vf));
    g_hleGxState.currentVtxFmt=(GXVtxFmt)vf; g_hleGxState.currentPrim=(GXPrimitive)t;
    g_hleGxState.vertsRemaining=nv; g_hleGxState.inBegin=nv!=0; g_hleGxState.auroraBeginCalled=false;
    g_hleGxState.fifoReadOffset = 0;
    g_hleGxState.fifoByteCount=0; g_hleGxState.ResetVertex();
}
// TEMP immediate-draw census (Swordplay). Headset mirror captures show the stadium's crowd tier
// missing while its scaffolding draws, and every nw4r node of WS2_swf_stadium is visible and
// drawn, so the crowd may be geometry the game builds itself with GXBegin (GX::Begin 0x800357D0,
// MAP.txt) only for sections its flat camera sees. Per calling guest LR (TryGetCpuContext()->lr),
// counts vertices per GX frame (g_gxFrameCount) and logs a caller when first seen and whenever its
// per-frame vertex total changes by more than a quarter, including a drop to zero (a caller that
// stops drawing is flushed with 0 at the next frame boundary). Scene 4 only.
namespace {
struct ImmCaller {
    uint32_t lr = 0;
    uint32_t verts = 0, draws = 0, lastLoggedVerts = 0, lines = 0;
    bool logged = false;
};
ImmCaller g_immCallers[96];
uint32_t g_immLines = 0;
int g_immFrame = -1;

void FlushImmCaller(ImmCaller& c, int frame) {
    if (c.lines >= 40u || g_immLines >= 1500u) {
        return;
    }
    const uint32_t prev = c.lastLoggedVerts;
    const uint32_t diff = c.verts > prev ? c.verts - prev : prev - c.verts;
    if (c.logged && diff * 4u <= prev) {
        return;
    }
    if (!c.logged && c.verts == 0u) {
        return;
    }
    c.logged = true;
    c.lastLoggedVerts = c.verts;
    ++c.lines;
    ++g_immLines;
    std::fprintf(stderr, "[wsr-vr] imm-draw caller=0x%08X frame=%d draws=%u verts=%u (was %u)\n", c.lr - 4u, frame,
                 c.draws, c.verts, prev);
}

void NoteImmediateBegin(uint32_t nv) {
    if (mkw::vr::WsrVRCurrentSceneId() != 4 || !mkw::vr::WsrVRCullDiagEnabled()) {
        return;
    }
    CpuContext* cpu = TryGetCpuContext();
    if (cpu == nullptr) {
        return;
    }
    if (g_immFrame != g_gxFrameCount) {
        // Frame boundary: every known caller reports its last frame's total (0 if it did not draw).
        if (g_immFrame >= 0) {
            for (auto& e : g_immCallers) {
                if (e.lr == 0u) {
                    break;
                }
                FlushImmCaller(e, g_immFrame);
                e.verts = 0;
                e.draws = 0;
            }
        }
        g_immFrame = g_gxFrameCount;
    }
    const uint32_t lr = static_cast<uint32_t>(cpu->lr);
    ImmCaller* c = nullptr;
    for (auto& e : g_immCallers) {
        if (e.lr == lr) {
            c = &e;
            break;
        }
        if (e.lr == 0u) {
            e.lr = lr;
            c = &e;
            break;
        }
    }
    if (c == nullptr) {
        return;
    }
    c->verts += nv;
    ++c->draws;
}
} // namespace

extern "C" void GX__Begin_800357d0(uint32_t t, uint32_t vf, uint32_t nv) {
    NoteImmediateBegin(nv);
    if(IsDisplayListActive()){
        WriteDisplayListData((u8)(t|vf), 1);
        WriteDisplayListData((u16)nv, 2);
        return;
    }
    ServiceDeferredTimingDuringGxWork();
    GxThread::Post(&GX__Begin_gx, t, vf, nv);
}
PPC_NATIVE_OVERRIDE_VOID(800357d0, GX__Begin_800357d0, (uint32_t t, uint32_t vf, uint32_t nv), (t, vf, nv));

static void GX__End_80133a30_gx() { g_hleGxState.inBegin=false; GXEnd(); }
GX_DEFERRED_OVERRIDE_VOID(80133a30, GX__End_80133a30, (), ());

extern "C" void GX__End_80138110() { GX__End_80133a30(); }
PPC_NATIVE_OVERRIDE_VOID(80138110, GX__End_80138110, (), ());

// Runs whole on the GX thread: it edits the parser's descriptor state and
// restores it, so the game-side mirror is unchanged on return.
static void GX__DrawSphere_800393d0_gx(uint32_t numMajor, uint32_t numMinor) {
    constexpr uint32_t kAttrCount = 26;
    constexpr float kSphereRadius = 1.0f;
    constexpr float kPi = 3.14159265358979323846f;
    constexpr float kTwoPi = kPi * 2.0f;

    std::array<GXAttrType, kAttrCount> savedVtxDesc{};
    std::array<VtxAttrFmt, kAttrCount> savedFmt3{};
    for (uint32_t i = 0; i < kAttrCount; ++i) {
        savedVtxDesc[i] = g_hleGxState.vtxDesc[i];
        savedFmt3[i] = g_hleGxState.vtxAttrFmt[GX_VTXFMT3][i];
    }

    const bool hadTex0 = savedVtxDesc[GX_VA_TEX0] != GX_NONE;

    bool drawOpen = false;
    try {
        EnsureAuroraFrameActive();

        for (uint32_t i = 0; i < kAttrCount; ++i) {
            g_hleGxState.vtxDesc[i] = GX_NONE;
        }
        g_hleGxState.InvalidateVtxLayoutHash();
        GXClearVtxDesc();

        GX__SetVtxDesc_80033940_gx(GX_VA_POS, GX_DIRECT);
        GX__SetVtxDesc_80033940_gx(GX_VA_NRM, GX_DIRECT);
        GX__SetVtxAttrFmt_80034230_gx(GX_VTXFMT3, GX_VA_POS, GX_POS_XYZ, GX_F32, 0);
        GX__SetVtxAttrFmt_80034230_gx(GX_VTXFMT3, GX_VA_NRM, GX_NRM_XYZ, GX_F32, 0);
        if (hadTex0) {
            GX__SetVtxDesc_80033940_gx(GX_VA_TEX0, GX_DIRECT);
            GX__SetVtxAttrFmt_80034230_gx(GX_VTXFMT3, GX_VA_TEX0, GX_TEX_ST, GX_F32, 0);
        }

        const float majorStep = kPi / static_cast<float>(numMajor);
        const float minorStep = kTwoPi / static_cast<float>(numMinor);
        const float invRadius = 1.0f / kSphereRadius;

        for (uint32_t major = 0; major < numMajor; ++major) {
            const float major0 = static_cast<float>(major) * majorStep;
            const float major1 = major0 + majorStep;

            const float ring0 = kSphereRadius * std::sin(major0);
            const float ring1 = kSphereRadius * std::sin(major1);
            const float z0 = kSphereRadius * std::cos(major0);
            const float z1 = kSphereRadius * std::cos(major1);

            const uint16_t vertexCount = static_cast<uint16_t>(((numMinor + 1u) * 2u) & 0xFFFEu);
            GXBegin(GX_TRIANGLESTRIP, GX_VTXFMT3, vertexCount);
            drawOpen = true;

            const float nz0 = z0 * invRadius;
            const float nz1 = z1 * invRadius;

            for (uint32_t minor = 0; minor <= numMinor; ++minor) {
                const float minorAngle = static_cast<float>(minor) * minorStep;
                const float c = std::cos(minorAngle);
                const float s = std::sin(minorAngle);

                const float x1 = c * ring1;
                const float y1 = s * ring1;
                GXPosition3f32(x1, y1, z1);
                GXNormal3f32(x1 * invRadius, y1 * invRadius, nz1);
                if (hadTex0) {
                    GXTexCoord2f32(static_cast<float>(minor) / static_cast<float>(numMinor),
                                   static_cast<float>(major + 1u) / static_cast<float>(numMajor));
                }

                const float x0 = c * ring0;
                const float y0 = s * ring0;
                GXPosition3f32(x0, y0, z0);
                GXNormal3f32(x0 * invRadius, y0 * invRadius, nz0);
                if (hadTex0) {
                    GXTexCoord2f32(static_cast<float>(minor) / static_cast<float>(numMinor),
                                   static_cast<float>(major) / static_cast<float>(numMajor));
                }
            }
            GXEnd();
            drawOpen = false;
        }
    } catch (...) {
        if (drawOpen) {
            GXEnd();
            drawOpen = false;
        }
    }

    for (uint32_t i = 0; i < kAttrCount; ++i) {
        g_hleGxState.vtxDesc[i] = GX_NONE;
    }
    g_hleGxState.InvalidateVtxLayoutHash();
    GXClearVtxDesc();
    for (uint32_t attr = 0; attr < kAttrCount; ++attr) {
        const GXAttrType type = savedVtxDesc[attr];
        if (type != GX_NONE) {
            GX__SetVtxDesc_80033940_gx(attr, static_cast<uint32_t>(type));
        }
    }
    for (uint32_t attr = GX_VA_POS; attr <= GX_VA_TEX7; ++attr) {
        const VtxAttrFmt& fmt = savedFmt3[attr];
        GX__SetVtxAttrFmt_80034230_gx(GX_VTXFMT3, attr, static_cast<uint32_t>(fmt.cnt), static_cast<uint32_t>(fmt.type), fmt.frac);
    }
}
GX_DEFERRED_OVERRIDE_VOID(800393d0, GX__DrawSphere_800393d0, (uint32_t numMajor, uint32_t numMinor), (numMajor, numMinor));
