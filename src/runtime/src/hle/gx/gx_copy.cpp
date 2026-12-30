// gx_copy.cpp - Framebuffer Copy Operations
#include "gx_internal.h"

#include "runtime_config.h"
#include "settings_overlay.h"
#include "vr/wsr_vr_scene.h"

#include <dolphin/gx/GXAurora.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <map>
#include <set>
#include <tuple>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace {
// Copy destinations stay GPU-only until an explicit/lazy readback. Track the
// guest ranges that own those results so a later data-cache flush over a reused
// allocation can retire the stale GPU texture before it is considered by a
// subsequent GXLoadTexObj. There is at most one live range per destination;
// rewriting the destination replaces its previous extent.
std::mutex g_efbCopyDestinationsMutex;
std::map<uint32_t, uint32_t> g_efbCopyDestinations;
uint32_t g_largestEfbCopyDestination = 0;

// How many destinations touch each 64 KiB bucket of guest RAM. Nearly every DCStoreRange misses all
// destinations, and an empty bucket answers that without walking the map.
constexpr uint32_t kEfbCopyBucketShift = 16;
std::unordered_map<uint32_t, uint32_t> g_efbCopyBuckets;

void CountEfbCopyBucketsLocked(uint64_t start, uint32_t size, int32_t delta) {
    const uint64_t last = (start + size - 1u) >> kEfbCopyBucketShift;
    for (uint64_t bucket = start >> kEfbCopyBucketShift; bucket <= last; ++bucket) {
        g_efbCopyBuckets[static_cast<uint32_t>(bucket)] += static_cast<uint32_t>(delta);
    }
}

bool AnyEfbCopyBucketLocked(uint64_t start, uint32_t size) {
    const uint64_t first = start >> kEfbCopyBucketShift;
    const uint64_t last = (start + size - 1u) >> kEfbCopyBucketShift;
    if (last - first + 1u > g_efbCopyBuckets.size()) {
        return true; // wider than the index; the map walk answers
    }
    for (uint64_t bucket = first; bucket <= last; ++bucket) {
        const auto it = g_efbCopyBuckets.find(static_cast<uint32_t>(bucket));
        if (it != g_efbCopyBuckets.end() && it->second != 0) {
            return true;
        }
    }
    return false;
}

void RememberEfbCopyDestination(uint32_t addr, uint32_t size) {
    if (size == 0) {
        return;
    }
    std::lock_guard<std::mutex> guard(g_efbCopyDestinationsMutex);
    const uint32_t canonical = CanonicalizeGxMainRamAddress(addr);
    const auto [it, inserted] = g_efbCopyDestinations.try_emplace(canonical, size);
    if (inserted) {
        CountEfbCopyBucketsLocked(canonical, size, +1);
    } else if (it->second != size) {
        CountEfbCopyBucketsLocked(canonical, it->second, -1);
        CountEfbCopyBucketsLocked(canonical, size, +1);
        it->second = size;
    }
    // A conservative monotonic maximum lets invalidation jump directly to
    // the only map interval that could overlap instead of walking every copy
    // destination on every DCStoreRange.
    g_largestEfbCopyDestination = std::max(g_largestEfbCopyDestination, size);
}

} // namespace

void InvalidateEfbCopyDestinationsForRange(uint32_t addr, uint32_t size) {
    if (size == 0) {
        return;
    }

    const uint64_t dirtyStart = CanonicalizeGxMainRamAddress(addr);
    const uint64_t dirtyEnd = dirtyStart + size;
    std::vector<uint32_t> retired;
    {
        std::lock_guard<std::mutex> guard(g_efbCopyDestinationsMutex);
        if (!AnyEfbCopyBucketLocked(dirtyStart, size)) {
            return;
        }
        const uint64_t earliestCandidate =
            dirtyStart > g_largestEfbCopyDestination ? dirtyStart - g_largestEfbCopyDestination : 0;
        for (auto it = g_efbCopyDestinations.lower_bound(static_cast<uint32_t>(earliestCandidate));
             it != g_efbCopyDestinations.end() && static_cast<uint64_t>(it->first) < dirtyEnd;) {
            const uint64_t copyStart = it->first;
            const uint64_t copyEnd = copyStart + it->second;
            if (dirtyEnd <= copyStart || dirtyStart >= copyEnd) {
                ++it;
                continue;
            }
            // TEMP stand-Mii atlas diagnostic: report retirement of large copies.
            static uint32_t s_atlasRetireLogs = 0;
            if ((it->second >= 0x10000u || (copyStart >= 0x00E60000u && copyStart < 0x00EA0000u)) && s_atlasRetireLogs < 100u) {
                ++s_atlasRetireLogs;
                std::fprintf(stderr,
                             "[wsr-vr] atlas copy-retire dest=0x%08X size=0x%X by dirty=0x%08llX+0x%X\n",
                             it->first, it->second, static_cast<unsigned long long>(dirtyStart), size);
            }
            retired.push_back(it->first);
            CountEfbCopyBucketsLocked(it->first, it->second, -1);
            it = g_efbCopyDestinations.erase(it);
        }
    }

    // Preserve FIFO ordering: the destroy command is emitted before any later
    // texture load that can consume the freshly flushed RAM bytes.
    for (const uint32_t copyAddr : retired) {
        GxThread::Post(&GxHostDestroyCopyTex_gx, copyAddr);
    }
}

// TEMP stand-Mii atlas diagnostic: armed when 0x8062A0A4 passes its gate; logs the next copies
// and re-opens the 512x256 RGB5A3 texture-load log.
std::atomic<uint32_t> g_atlasCopyArm{0};
std::atomic<uint32_t> g_atlasTexLoadArm{0};
void GxDiagArmAtlasLogging() noexcept {
    g_atlasCopyArm.store(6u);
    g_atlasTexLoadArm.store(48u);
    std::fprintf(stderr, "[wsr-vr] atlas logging armed\n");
}

// TEMP stand-Mii atlas diagnostic: is addr the start of a live (remembered) EFB copy?
bool DebugQueryEfbCopyDestination(uint32_t addr, uint32_t* outSize) {
    std::lock_guard<std::mutex> guard(g_efbCopyDestinationsMutex);
    const auto it = g_efbCopyDestinations.find(CanonicalizeGxMainRamAddress(addr));
    if (it == g_efbCopyDestinations.end()) {
        return false;
    }
    if (outSize) {
        *outSize = it->second;
    }
    return true;
}

void GxHostDestroyCopyTex_gx(uint32_t copyAddr) { GXDestroyCopyTex(GuestToHostPtr(copyAddr)); }

// ============================================================================
// Display Copy Source/Destination
// ============================================================================

static void GX__SetDispCopySrc_80035b80_gx(uint32_t l, uint32_t t, uint32_t w, uint32_t h) {
    GXSetDispCopySrc((u16)l, (u16)t, (u16)w, (u16)h);
}
GX_DEFERRED_OVERRIDE_VOID(80035b80, GX__SetDispCopySrc_80035b80, (uint32_t l, uint32_t t, uint32_t w, uint32_t h), (l, t, w, h));

static void GX__SetDispCopyDst_80035c00_gx(uint32_t w, uint32_t h) { GXSetDispCopyDst((u16)w, (u16)h); }
GX_DEFERRED_OVERRIDE_VOID(80035c00, GX__SetDispCopyDst_80035c00, (uint32_t w, uint32_t h), (w, h));

// ============================================================================
// Texture Copy Source/Destination
// ============================================================================

static void GX__SetTexCopySrc_gx(uint32_t l, uint32_t t, uint32_t w, uint32_t h) {
    GXSetTexCopySrc((u16)l, (u16)t, (u16)w, (u16)h);
}
extern "C" void GX__SetTexCopySrc_80035bc0(uint32_t l, uint32_t t, uint32_t w, uint32_t h) {
    GxThread::Post(&GX__SetTexCopySrc_gx, l, t, w, h);
    g_texCopyState.srcLeft=(u16)l; g_texCopyState.srcTop=(u16)t;
    g_texCopyState.srcWidth=(u16)w; g_texCopyState.srcHeight=(u16)h;
}
PPC_NATIVE_OVERRIDE_VOID(80035bc0, GX__SetTexCopySrc_80035bc0, (uint32_t l, uint32_t t, uint32_t w, uint32_t h), (l, t, w, h));

static void GX__SetTexCopyDst_gx(uint32_t w, uint32_t h, uint32_t f, uint32_t m) {
    GXSetTexCopyDst((u16)w, (u16)h, (GXTexFmt)f, (GXBool)m);
}
extern "C" void GX__SetTexCopyDst_80035c30(uint32_t w, uint32_t h, uint32_t f, uint32_t m) {
    GxThread::Post(&GX__SetTexCopyDst_gx, w, h, f, m);
    g_texCopyState.dstWidth=(u16)w; g_texCopyState.dstHeight=(u16)h;
    g_texCopyState.dstFormat=f; g_texCopyState.dstMipmap=m;
}
PPC_NATIVE_OVERRIDE_VOID(80035c30, GX__SetTexCopyDst_80035c30, (uint32_t w, uint32_t h, uint32_t f, uint32_t m), (w, h, f, m));

struct GxCopyFilterSnapshot {
    uint8_t sp[12][2];
    uint8_t vfb[7];
};
static void GX__SetCopyFilter_gx(uint32_t aa, uint32_t vf, GxCopyFilterSnapshot filter) {
    GXSetCopyFilter((GXBool)aa, filter.sp, (GXBool)vf, filter.vfb);
}
extern "C" void GX__SetCopyFilter_800361a0(uint32_t aa, uint32_t spa, uint32_t vf, uint32_t vfa) {
    GxCopyFilterSnapshot filter{};
    if(spa) std::memcpy(filter.sp, GuestToHostPtr(spa, 24), 24);
    if(vfa) std::memcpy(filter.vfb, GuestToHostPtr(vfa, 7), 7);
    GxThread::Post(&GX__SetCopyFilter_gx, aa, vf, filter);
}
PPC_NATIVE_OVERRIDE_VOID(800361a0, GX__SetCopyFilter_800361a0, (uint32_t aa, uint32_t spa, uint32_t vf, uint32_t vfa), (aa, spa, vf, vfa));

static void GX__SetDispCopyGamma_80036390_gx(uint32_t g) { GXSetDispCopyGamma((GXGamma)g); }
GX_DEFERRED_OVERRIDE_VOID(80036390, GX__SetDispCopyGamma_80036390, (uint32_t g), (g));

// ============================================================================
// Copy Execution
// ============================================================================

static void GX__CopyDisp_gx(uint32_t da, uint32_t c) {
    mkw::vr::WsrVRShapeCensusFrameEnd(); // TEMP shape-draw census (Swordplay): GX-ordered frame boundary
    EnsureAuroraFrameActive();
    // GX copies are FIFO-ordered on hardware. Drain submitted draws before
    // resolving the EFB so high-level copies see the same contents.
    GXDrawDone();
    GXCopyDisp(GuestToHostPtr(da), (GXBool)c);
}
extern "C" void GX__CopyDisp_800363b0(uint32_t da, uint32_t c) {
    GxThread::Post(&GX__CopyDisp_gx, da, c);
    ++g_gxFrameCount;
    VI_HLE_SetXfbReady(da);
    // Present immediately so post-copy draws don't leak into this frame. The
    // overlay draws into the game thread's own ImGui frame, whose draw data
    // the seal copies, so no frame-worker join is needed here.
    settings_overlay::Draw();
    // Seal, pace to the VI retrace boundary (Aurora renders the sealed frame
    // during the wait), and pre-warm the next frame.
    VI_HLE_PresentFrame(/*presentedXfb=*/true, /*paceToRetrace=*/true);
}

PPC_NATIVE_OVERRIDE_VOID(800363b0, GX__CopyDisp_800363b0, (uint32_t da, uint32_t c), (da, c));


static void GX__CopyTex_gx(uint32_t da, uint32_t c, uint32_t srcLeft, uint32_t srcTop, uint32_t srcWidth,
                           uint32_t srcHeight) {
    EnsureAuroraFrameActive();
    // Match GX FIFO ordering: texture copies observe all prior draws.
    GXDrawDone();
    const uint16_t rawSrcLeft = (uint16_t)srcLeft;
    const uint16_t rawSrcTop = (uint16_t)srcTop;
    const uint16_t rawSrcWidth = (uint16_t)srcWidth;
    const uint16_t rawSrcHeight = (uint16_t)srcHeight;

    // Keep the source in guest EFB coordinates. Aurora maps it to the scaled
    // EFB exactly once, matching Dolphin's ConvertEFBRectangle path.
    GXSetTexCopySrc(rawSrcLeft, rawSrcTop, rawSrcWidth, rawSrcHeight);
    // EFB copies stay GPU-only except probe-sized ones (e.g. the 4x4 lens-flare depth probe),
    // which Aurora reads back asynchronously and publishes during the next copy to that buffer.
    // GPU callbacks retain pixels in host memory so a scene restart cannot receive a late write
    // into a freed/reused allocation. RISK: copies above the probe threshold, or on the offscreen list, are not
    // auto-downloaded, so guest reads see stale RAM; call aurora_flush_efb_copies_to_ram if a
    // copy needs reading back.
    GXCopyTex(GuestToHostPtr(da), (GXBool)c);
    GXSetTexCopySrc(rawSrcLeft, rawSrcTop, rawSrcWidth, rawSrcHeight);
}
extern "C" void GX__CopyTex_800364f0(uint32_t da, uint32_t c) {
    static const bool s_copyLogEnabled = RuntimeConfigFile::DiagnosticsWsrShapeCensus();
    if (s_copyLogEnabled) {
        // TEMP stand-Mii atlas diagnostic: log each distinct copy shape once (opt-in via wsr_shape_census).
        static std::mutex s_copyLogMutex;
        static std::set<std::tuple<uint32_t, uint32_t, uint32_t, uint32_t>> s_seen;
        std::lock_guard<std::mutex> guard(s_copyLogMutex);
        const auto key = std::make_tuple(CanonicalizeGxMainRamAddress(da),
                                         static_cast<uint32_t>(g_texCopyState.dstWidth),
                                         static_cast<uint32_t>(g_texCopyState.dstHeight), g_texCopyState.dstFormat);
        const uint32_t armed = g_atlasCopyArm.load();
        if (armed > 0u) {
            g_atlasCopyArm.store(armed - 1u);
        }
        if (armed > 0u || (s_seen.size() < 300u && s_seen.insert(key).second)) {
            std::fprintf(stderr,
                         "[wsr-vr] atlas copytex dest=0x%08X dst=%ux%u fmt=0x%X mip=%u src=(%u,%u %ux%u) clear=%u\n",
                         da, g_texCopyState.dstWidth, g_texCopyState.dstHeight, g_texCopyState.dstFormat,
                         static_cast<uint32_t>(g_texCopyState.dstMipmap), g_texCopyState.srcLeft,
                         g_texCopyState.srcTop, g_texCopyState.srcWidth, g_texCopyState.srcHeight, c);
        }
    }
    GxThread::Post(&GX__CopyTex_gx, da, c, g_texCopyState.srcLeft, g_texCopyState.srcTop,
                   g_texCopyState.srcWidth, g_texCopyState.srcHeight);
    RememberEfbCopyDestination(
        da, GXGetTexBufferSize(g_texCopyState.dstWidth, g_texCopyState.dstHeight,
                               g_texCopyState.dstFormat, GX_FALSE, 0));
}
PPC_NATIVE_OVERRIDE_VOID(800364f0, GX__CopyTex_800364f0, (uint32_t da, uint32_t c), (da, c));
