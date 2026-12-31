#include "gx_internal.h"
#include "runtime_log.h"
#include "timebase_contract.h"
#include "runtime_config.h"
#include "netplay/wsr_netplay.h"
#include "vr/wsr_vr_scene.h"
#include <thread>
#include <cstdlib>
#include <cstring>
#include <chrono>

extern "C" void __GXSetSUTexRegs();

// The FIFO write helpers (GX_HLE_FIFO_Write*) live in gx_fifo.cpp.

extern "C" void GX__SetDrawSync_800353bc(uint32_t token) {
    (void)token;
    try { uint32_t gd = Memory::Read32(kGXDataPtrAddr); if (gd) {
        if (Memory::Read32(gd + 0x5FCu)) GX__SetDirtyState_80035550();
        Memory::Write16(gd + 2, 0);
    } } catch (...) {}
}

extern "C" void GX__SetDrawSync_80035020(uint32_t token) { GX__SetDrawSync_800353bc(token); }
PPC_NATIVE_OVERRIDE_VOID(80035020, GX__SetDrawSync_80035020, (uint32_t token), (token));

extern "C" void GX__FinishInterruptHandler_80035460() {
    try {
        uint32_t gd = Memory::Read32(kGXDataPtrAddr);
        if (gd) Memory::Write16(gd + 0x0Au, static_cast<uint16_t>(Memory::Read16(gd + 0x0Au) | 0x0008u));
        Memory::Write8(kGxDrawDoneFlagAddr, 1);
    } catch (...) {}
}
PPC_NATIVE_OVERRIDE_VOID(80035460, GX__FinishInterruptHandler_80035460, (), ());

static void GX__DrawDone_gx() { GXDrawDone(); }

extern "C" void OS__SleepTicks_HLE_8004f180(CpuContext* ctx);

namespace {
// WSR_GX_DRAWDONE_SLEEP=0 restores the old blocking drain.
bool DrawDoneSleepEnabled() {
    static const bool enabled = [] {
        const char* v = std::getenv("WSR_GX_DRAWDONE_SLEEP");
        return v == nullptr || v[0] != '0';
    }();
    return enabled;
}

// [video] gx_overlap_frames (runtime_config.h GxOverlapFrames; env WSR_GX_OVERLAP=0/1 overrides).
// Run base_1797265049: in Showdown the game thread computes ~8 ms a frame, then sleeps in
// DrawDone while the GX thread processes that frame's commands (~11 ms); the two never overlap,
// so frames take ~20 ms (45..50 fps) and the headset motion judders. In overlap mode DrawDone
// waits for the fence posted by the previous DrawDone instead of its own, so the game computes
// frame N+1 while the GX thread still draws N. The frame's VR anchor, camera and present
// schedule travel through the GX ring (vi.cpp GxPresentRecord), so they stay paired with its
// commands. What the GX thread reads from guest memory when it runs (display lists, indexed
// matrices, vertex arrays, textures) can be one frame newer. Sport scenes only (id >= 4); the
// first DrawDone after a scene change waits for everything.
bool OverlapConfigured() {
    static const bool enabled = [] {
        const char* v = std::getenv("WSR_GX_OVERLAP");
        const bool on = (v != nullptr && v[0] != '\0') ? v[0] != '0' : RuntimeConfigFile::GxOverlapFrames();
        RT_LOGF(RT_TAG_GX, "GXDrawDone frame overlap %s (sport scenes)\n", on ? "ON" : "off");
        return on;
    }();
    return enabled;
}

// WSR_GX_OVERLAP=any also overlaps outside sport scenes (testing from the menus).
bool OverlapAnyScene() {
    static const bool any = [] {
        const char* v = std::getenv("WSR_GX_OVERLAP");
        return v != nullptr && std::strcmp(v, "any") == 0;
    }();
    return any;
}

// Guest thread only. Fences of the DrawDone calls: the latest of the frame being built, and the
// latest of the frame before it (latched at each present, GxDrawDoneFrameBoundary).
uint64_t g_overlapPrevCallFence = 0;
uint64_t g_overlapFrameFence = 0;
uint64_t g_overlapPrevFrameFence = 0;
uint32_t g_overlapCallsThisFrame = 0;

// TEMP DrawDone wait statistics, every 5 s while the GX thread path runs:
//   [gx] drawdone 5.0s calls= overlapped= waited= wait-ms avg/max= scene=
struct DrawDoneStats {
    std::chrono::steady_clock::time_point windowStart{};
    uint32_t calls = 0, overlapped = 0, waited = 0;
    double waitMs = 0.0, maxWaitMs = 0.0;
} g_ddStats;

void NoteDrawDone(bool overlapped, double waitMs) {
    using Clock = std::chrono::steady_clock;
    auto& st = g_ddStats;
    const auto now = Clock::now();
    if (st.calls == 0u) {
        st.windowStart = now;
    }
    ++st.calls;
    st.overlapped += overlapped ? 1u : 0u;
    if (waitMs > 0.05) {
        ++st.waited;
        st.waitMs += waitMs;
        st.maxWaitMs = waitMs > st.maxWaitMs ? waitMs : st.maxWaitMs;
    }
    const double secs = std::chrono::duration<double>(now - st.windowStart).count();
    if (secs >= 5.0) {
        int64_t texLive = 0, texBytes = 0;
        uint32_t texObj = 0, texStatic = 0, texCopy = 0;
        aurora_texture_memory_stats(&texLive, &texBytes, &texObj, &texStatic, &texCopy);
        RT_LOGF(RT_TAG_GX,
                "drawdone %.1fs calls=%u overlapped=%u waited=%u wait-ms avg=%.2f max=%.2f scene=%d "
                "tex live=%lld (%lld MiB) texObj=%u static=%u copies=%u\n",
                secs, st.calls, st.overlapped, st.waited, st.waited ? st.waitMs / st.waited : 0.0, st.maxWaitMs,
                static_cast<int>(mkw::vr::WsrVRCurrentSceneId()), static_cast<long long>(texLive),
                static_cast<long long>(texBytes >> 20), texObj, texStatic, texCopy);
        st = DrawDoneStats{};
    }
}
int32_t g_overlapScene = -1;

// The fence this DrawDone waits for: its own, or (overlap mode, same sport scene as the last call)
// the last DrawDone of the previous presented frame, 0 meaning nothing to wait for. Games call
// DrawDone more than once a frame (the menus twice), so "previous call" could be this same frame.
// Without presents (loading loops) the target falls back to the previous call's fence after
// 4 calls, so the queue never runs more than about a frame ahead.
uint64_t DrawDoneWaitTarget(uint64_t fence) {
    const int32_t scene = mkw::vr::WsrVRCurrentSceneId();
    const bool overlap = OverlapConfigured() && (scene >= 4 || OverlapAnyScene()) && scene == g_overlapScene;
    g_overlapScene = scene;
    const uint64_t prevCall = g_overlapPrevCallFence;
    g_overlapPrevCallFence = fence;
    g_overlapFrameFence = fence;
    ++g_overlapCallsThisFrame;
    if (!overlap) {
        g_overlapPrevFrameFence = 0;
        return fence;
    }
    return g_overlapCallsThisFrame > 4u ? prevCall : g_overlapPrevFrameFence;
}
} // namespace

// vi.cpp, on the game thread as it posts a frame's present record.
void GxDrawDoneFrameBoundary() noexcept {
    g_overlapPrevFrameFence = g_overlapFrameFence;
    g_overlapCallsThisFrame = 0;
}

extern "C" void GX__DrawDone_800350e0(CpuContext* ctx) {
    try { Memory::Write8(kGxDrawDoneFlagAddr, 0); } catch (...) {}
    // Hardware blocks here until the GP has consumed the FIFO: post the drain
    // and wait for the GX thread to reach it before raising the finish flags.
    GxThread::Post(&GX__DrawDone_gx);
    const uint64_t fence = (ctx != nullptr && DrawDoneSleepEnabled()) ? GxThread::PostFence() : 0u;
    if (fence == 0u) {
        GxThread::Drain();
        GX__FinishInterruptHandler_80035460();
        return;
    }
    // The SDK's GXDrawDone sleeps the calling thread on the GX finish queue, so other guest
    // threads (the NW4R sound thread above all) run while the GP works. A host-side Drain() would
    // hold every guest thread (they are fibers on this one host thread) for the whole wait; with
    // the game waiting on the GX thread for ~10 ms a frame in VR Swordplay that starved the sound
    // thread (user: Showdown audio laggy or missing). Instead spin briefly, then sleep this guest
    // thread in 0.25 ms steps (OSSleepTicks) until the GX thread passes the fence.
    using Clock = std::chrono::steady_clock;
    const uint64_t target = DrawDoneWaitTarget(fence);
    const bool overlapped = target != fence;
    if (target == 0u || GxThread::FenceDone(target)) {
        NoteDrawDone(overlapped, 0.0);
        GX__FinishInterruptHandler_80035460();
        return;
    }
    if (mkw::netplay::IsDeterministicClockActive()) {
        // Lockstep determinism: do not park the guest thread on OSSleepTicks here. The
        // idle/scheduler path would advance virtual frames and run other guest threads for a
        // number of slices that depends on how fast the host GX thread drains, shifting NW4R
        // heap layout and thread timing between peers (boot desync). Wait on the host thread
        // for the same fence overlap mode waits for; guest-visible state stays identical.
        GxThread::WaitFence(target);
        NoteDrawDone(overlapped, 0.0);
        GX__FinishInterruptHandler_80035460();
        return;
    }
    const auto waitStarted = Clock::now();
    const auto spinUntil = Clock::now() + std::chrono::microseconds(200);
    while (!GxThread::FenceDone(target) && Clock::now() < spinUntil) {
        std::this_thread::yield();
    }
    constexpr uint32_t kSleepTicks =
        static_cast<uint32_t>(TimeBaseContract::kTicksPerSecond / 4000u); // 0.25 ms
    const uint32_t savedR3 = ctx->gpr[3];
    const uint32_t savedR4 = ctx->gpr[4];
    while (!GxThread::FenceDone(target)) {
        const auto before = Clock::now();
        ctx->gpr[3] = 0u;
        ctx->gpr[4] = kSleepTicks;
        OS__SleepTicks_HLE_8004f180(ctx);
        // OSSleepTicks returns at once when this thread cannot park (scheduler disabled around a
        // deferred callback batch); fall back to the blocking drain, which services guest timing.
        if (Clock::now() - before < std::chrono::microseconds(50) && !GxThread::FenceDone(target)) {
            GxThread::Drain();
            break;
        }
    }
    ctx->gpr[3] = savedR3;
    ctx->gpr[4] = savedR4;
    NoteDrawDone(overlapped, std::chrono::duration<double, std::milli>(Clock::now() - waitStarted).count());
    GX__FinishInterruptHandler_80035460();
}
PPC_NATIVE_OVERRIDE_VOID(800350e0, GX__DrawDone_800350e0, (CpuContext* ctx), (ctx));

static void GX__PixModeSync_gx() { GXPixModeSync(); }
extern "C" void GX__PixModeSync_800351b0() {
    try { uint32_t gd = Memory::Read32(kGXDataPtrAddr); if (gd) Memory::Write16(gd + 2, 0); } catch (...) {}
    GxThread::Post(&GX__PixModeSync_gx);
}
PPC_NATIVE_OVERRIDE_VOID(800351b0, GX__PixModeSync_800351b0, (), ());

// ============================================================================
// Hardware Revision / Thread Query - No-ops
// ============================================================================

extern "C" void __GX__InitRevisionBits_80031cb0() {}
PPC_NATIVE_OVERRIDE_VOID(80031cb0, __GX__InitRevisionBits_80031cb0, (), ());

// ============================================================================
// Texture State Management - Aurora handles internally
// ============================================================================

static void __GX__SetSUTexRegs_gx() { __GXSetSUTexRegs(); }
extern "C" void __GX__SetSUTexRegs_80037c00() {
    GxThread::Post(&__GX__SetSUTexRegs_gx);
    try { uint32_t gd = Memory::Read32(kGXDataPtrAddr); if (gd) Memory::Write16(gd + 2, 0); } catch (...) {}
}
PPC_NATIVE_OVERRIDE_VOID(80037c00, __GX__SetSUTexRegs_80037c00, (), ());

extern "C" void __GX__SetTmemConfig_80037D70(uint32_t mode) {
    // TMEM layout configuration - Aurora manages internally
    (void)mode;
}
PPC_NATIVE_OVERRIDE_VOID(80037D70, __GX__SetTmemConfig_80037D70, (uint32_t mode), (mode));

extern "C" void __GX__FlushTextureState_80038550() {
    // BP texture state flush - Aurora handles via API
    try { uint32_t gd = Memory::Read32(kGXDataPtrAddr); if (gd) Memory::Write16(gd + 2, 0); } catch (...) {}
}
PPC_NATIVE_OVERRIDE_VOID(80038550, __GX__FlushTextureState_80038550, (), ());

// ============================================================================
// Copy Configuration - No-ops for features Aurora doesn't use
// ============================================================================

static void GX__SetDispCopyFrame2Field_gx(uint32_t f) { GXSetDispCopyFrame2Field(f); }
extern "C" void GX__SetDispCopyFrame2Field_80035d40(uint32_t f) {
    GxThread::Post(&GX__SetDispCopyFrame2Field_gx, f);
    try {
        const uint32_t gd = Memory::Read32(kGXDataPtrAddr);
        if (gd) {
            Memory::Write32(gd + 0x23Cu, (Memory::Read32(gd + 0x23Cu) & 0xFFFFCFFFu) | ((f & 3u) << 12));
            Memory::Write32(gd + 0x24Cu, Memory::Read32(gd + 0x24Cu) & 0xFFFFCFFFu);
        }
    } catch (...) {}
}
PPC_NATIVE_OVERRIDE_VOID(80035d40, GX__SetDispCopyFrame2Field_80035d40, (uint32_t f), (f));

static void GX__SetCopyClamp_gx(uint32_t c) { GXSetCopyClamp(static_cast<GXFBClamp>(c)); }
extern "C" void GX__SetCopyClamp_80035d60(uint32_t c) {
    GxThread::Post(&GX__SetCopyClamp_gx, c);
    try {
        const uint32_t gd = Memory::Read32(kGXDataPtrAddr);
        if (gd) {
            const uint32_t clamp = c & 3u;
            Memory::Write32(gd + 0x23Cu, (Memory::Read32(gd + 0x23Cu) & 0xFFFFFFFCu) | clamp);
            Memory::Write32(gd + 0x24Cu, (Memory::Read32(gd + 0x24Cu) & 0xFFFFFFFCu) | clamp);
        }
    } catch (...) {}
}
PPC_NATIVE_OVERRIDE_VOID(80035d60, GX__SetCopyClamp_80035d60, (uint32_t c), (c));

static void GX__ClearBoundingBox_gx() { GXClearBoundingBox(); }
extern "C" void GX__ClearBoundingBox_80036650() {
    GxThread::Post(&GX__ClearBoundingBox_gx);
    try {
        const uint32_t gd = Memory::Read32(kGXDataPtrAddr);
        if (gd) Memory::Write16(gd + 2, 0);
    } catch (...) {}
}
PPC_NATIVE_OVERRIDE_VOID(80036650, GX__ClearBoundingBox_80036650, (), ());

// ============================================================================
// FIFO/State Management - No-ops
// ============================================================================

extern "C" void GX__SetDirtyState_80035550() {
    try { uint32_t gd = Memory::Read32(kGXDataPtrAddr); if (gd) Memory::Write32(gd + 0x5FCu, 0); } catch (...) {}
}
PPC_NATIVE_OVERRIDE_VOID(80035550, GX__SetDirtyState_80035550, (), ());

extern "C" void GX__ResetWriteGatherPipe_80034cb0() {
    // WPAR reset - not needed on host
}
PPC_NATIVE_OVERRIDE_VOID(80034cb0, GX__ResetWriteGatherPipe_80034cb0, (), ());
