// SPDX-License-Identifier: GPL-3.0-or-later
//
// Table Tennis (scene 11, PngScene): the tracked paddle, its ball contact and the shot guidance. The hooks that call it
// are in wsr_vr_culling.cpp. Addresses: NOTES.md.

#include "vr/mkw_vr_policy.h"
#include "vr/mkw_vr_culling.h"
#include "vr/mkw_vr_first_person.h"
#include "vr/openxr_driving.h"
#include "vr/openxr_wii_remote.h"
#include "vr/wsr_vr_scene.h"
#include "wsr_vr_policy_internal.h"
#include "wsr_vr_table_tennis.h"

#include "netplay/wsr_netplay.h"

#include <aurora/aurora.h>
#include <aurora/gfx.h>

#include "memory.h"
#include "runtime_config.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <mutex>
#include <string>
#if defined(__ANDROID__)
#include <sys/system_properties.h>
#endif

namespace mkw::vr {

PngRig g_png;

// --- debug game-flow telemetry for the CLI netplay harness (see wsr_vr_table_tennis.h) ---
namespace {
std::atomic<uint32_t> g_pngflowPoints{0};
std::atomic<uint32_t> g_pngflowSeq{0};
std::atomic<uint32_t> g_pngflowLastState{0};
const std::chrono::steady_clock::time_point g_pngflowStart = std::chrono::steady_clock::now();

bool PngTelemetryOn() noexcept {
#if defined(__ANDROID__)
    char value[PROP_VALUE_MAX]{};
    return __system_property_get("debug.wiicompiled.pngflow", value) > 0 && value[0] == '1';
#else
    const char* env = std::getenv("WII_PNGFLOW");
    return env != nullptr && env[0] == '1';
#endif
}

void PngTelemetryWriteState(const char* event, uint32_t stateAddr, uint32_t self, uint32_t ref) noexcept {
    const auto now = std::chrono::duration<double>(std::chrono::steady_clock::now() - g_pngflowStart).count();
    const uint32_t points = g_pngflowPoints.load(std::memory_order_relaxed);
    const uint32_t seq = g_pngflowSeq.fetch_add(1u, std::memory_order_relaxed) + 1u;
    // The match object at *(ref+384) holds the two scores at +32 and +36 (state 0x804809B8 reads them
    // against the target of 0x80471368, e.g. 6 for a 6-point match). The replay counter above counts lets too.
    uint32_t score1 = 0u, score2 = 0u;
    if (ref != 0u && Memory::Contains(ref + 384u, 4u)) {
        const uint32_t match = Memory::Read32(ref + 384u);
        if (match != 0u && Memory::Contains(match + 36u, 4u)) {
            score1 = Memory::Read32(match + 32u);
            score2 = Memory::Read32(match + 36u);
        }
    }
    std::fprintf(stderr, "[wsr-vr] pngflow %s seq=%u state=0x%08X points=%u score=%u-%u t=%.2f self=0x%08X ref=0x%08X\n",
                 event, seq, stateAddr, points, score1, score2, now, self, ref);
    std::fflush(stderr);
    const std::filesystem::path path = RuntimeConfigFile::ApplicationDataDirectory() / "png_state.txt";
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (out) {
        out << "event=" << event << " seq=" << seq << " state=0x" << std::hex << stateAddr << std::dec
            << " points=" << points << " score1=" << score1 << " score2=" << score2 << " t=" << std::fixed
            << std::setprecision(2) << now << " self=0x" << std::hex << self << " ref=0x" << ref << std::dec << "\n";
    }
}

void PngTelemetryDumpWords(const char* label, uint32_t addr) noexcept {
    if (addr == 0u || !Memory::Contains(addr, 0x200u)) {
        return;
    }
    for (uint32_t line = 0; line < 16u; ++line) {
        std::fprintf(stderr, "[wsr-vr] pngflow %s +0x%03X:", label, line * 0x20u);
        for (uint32_t i = 0; i < 8u; ++i) {
            const uint32_t off = line * 0x20u + i * 4u;
            std::fprintf(stderr, " %08x", Memory::Read32(addr + off));
        }
        std::fprintf(stderr, "\n");
    }
    std::fflush(stderr);
}
}  // namespace

bool PngTelemetryEnabled() noexcept { return PngTelemetryOn(); }

void PngTelemetryReadTraceBall(PngTelemetryTraceBall& out) noexcept {
    std::lock_guard<std::mutex> lock(g_policy_mutex);
    out.x = g_png.traceBall.x;
    out.y = g_png.traceBall.y;
    out.z = g_png.traceBall.z;
    out.frame = static_cast<unsigned long long>(g_png.traceBallFrame);
}

// Debug-only (pngflow telemetry): state of the remote human's racket controller (+0xFC pose, +0x190/+0x1A4
// swing flags, +0x184/+0x188 swing amounts) while the desktop player is supposed to serve.
void PngTelemetryOppSnapshot(uint32_t callNo) noexcept {
    uint32_t ctl = 0u;
    {
        std::lock_guard<std::mutex> lock(g_policy_mutex);
        ctl = g_png.oppRacketCtl;
    }
    if (ctl == 0u || !Memory::Contains(ctl + 0u, 0x700u)) {
        return;
    }
    const float px = Memory::ReadFloat32(ctl + 0xFCu), py = Memory::ReadFloat32(ctl + 0x100u),
                pz = Memory::ReadFloat32(ctl + 0x104u);
    std::fprintf(stderr,
                 "[wsr-vr] pngdbg opp call=%u ctl=%08X pos=(%.2f,%.2f,%.2f) f190=%u f1A4=%u f184=%.3f f188=%.3f "
                 "f1B0=%u f1E8=%.3f f1EC=%u f0AC=%.3f\n",
                 callNo, ctl, px, py, pz, Memory::Read32(ctl + 0x190u), Memory::Read32(ctl + 0x1A4u),
                 Memory::ReadFloat32(ctl + 0x184u), Memory::ReadFloat32(ctl + 0x188u), Memory::Read32(ctl + 0x1B0u),
                 Memory::ReadFloat32(ctl + 0x1E8u), Memory::Read32(ctl + 0x1ECu), Memory::ReadFloat32(ctl + 0xACu));
    std::fflush(stderr);
}

void PngTelemetryReset() noexcept {
    g_pngflowPoints.store(0u, std::memory_order_relaxed);
    g_pngflowLastState.store(0u, std::memory_order_relaxed);
}

void PngTelemetryFlow(uint32_t stateAddr, const char* tag, uint32_t self, uint32_t ref) noexcept {
    if (!PngTelemetryOn()) {
        return;
    }
    if (g_pngflowLastState.load(std::memory_order_relaxed) == stateAddr) {
        return;
    }
    g_pngflowLastState.store(stateAddr, std::memory_order_relaxed);
    PngTelemetryWriteState(tag, stateAddr, self, ref);
}

void PngTelemetryReplay(uint32_t ref) noexcept {
    if (!PngTelemetryOn()) {
        return;
    }
    // 0x804802E8 runs every frame during non-VR replay playback; count and dump once on replay entry.
    if (g_pngflowLastState.load(std::memory_order_relaxed) == 0x804802E8u) {
        return;
    }
    g_pngflowLastState.store(0x804802E8u, std::memory_order_relaxed);
    g_pngflowPoints.fetch_add(1u, std::memory_order_relaxed);
    PngTelemetryWriteState("point", 0x804802E8u, 0u, ref);
    PngTelemetryDumpWords("refdump", ref);
}
// Set by PngObservePosture from the player's Mii (immersive first person, stance posed). Read lock-free
// by the wipe-draw skip (wsr_vr_culling.cpp) and the D-pad bridge (resort_wiimote_kbm.cpp).
std::atomic<bool> g_pngFirstPerson{false};
std::atomic<bool> g_pngHeightReset{false};
// Set on every createScene; the Table Tennis census (scene 11) clears its tables when it sees it.
std::atomic<bool> g_png_census_reset{false};

bool WsrVRPngFirstPersonActive() noexcept {
    return g_wsrSceneId.load(std::memory_order_acquire) == 11 && g_pngFirstPerson.load(std::memory_order_relaxed);
}

// Table Tennis: Right B (the remote recenter) also resets the player's height at the next rig update.
void WsrVRPngResetHeight() noexcept {
    g_pngHeightReset.store(true, std::memory_order_release);
}

namespace {
std::atomic<int64_t> g_pngVsCardMs{0};  // steady-clock ms of the last "VS" card draw

int64_t SteadyMs() noexcept {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
}  // namespace

bool PngVsCardRecent() noexcept {
    const int64_t at = g_pngVsCardMs.load(std::memory_order_relaxed);
    return at != 0 && SteadyMs() - at < 500;
}

void WsrVRPngNoteVsCard() noexcept { g_pngVsCardMs.store(SteadyMs(), std::memory_order_relaxed); }

namespace {
// TEMP Table Tennis (scene 11, PngScene) milestone-1 census, logging only (nothing is written).
// Disc assets (Stage/PngScene/Common.carc): table top 18.31 x 32.80 u = 1.525 x 2.74 m at 12 u/m,
// table top 5.95 u above the grass, ball 0.80 u, racket WS2_png_racket face 3.29 u wide (node
// hand_position at (-0.02, 0.74, -1.03)). Logs:
//  - png-census new: each new ResMdl name once (WORLD +0x3C, scale, bbox height, rows);
//  - png-obj: Mii-sized models, WS2_png_racket*, WS2_png_ball*, WS2_png_table every 2 s, with the
//    game camera position (from the captured scene view);
//  - png-ball: every posture while a ball moves (> 0.02 u), with the delta (u/frame), up to 900 lines;
//  - png-racket: every racket posture within 6 u of a moving ball, rows + position, up to 400 lines;
//  - png-scan: on the first 3 moving ball postures, every 4-aligned copy of the ball's LOCAL
//    translation in MEM1/MEM2 with 16 words of context, to find the ball physics body (as bwl-scan).
struct PngCensusName {
    char name[40];
    uint32_t mdl;
    std::chrono::steady_clock::time_point last;
};
std::mutex g_png_census_mutex;
std::array<PngCensusName, 192> g_png_census{};
size_t g_png_census_count = 0;
uint32_t g_png_census_lines = 0;
uint32_t g_png_obj_lines = 0;
uint32_t g_png_ball_lines = 0;
uint32_t g_png_racket_lines = 0;
uint32_t g_png_scans = 0;
struct PngBallHist {
    uint32_t mdl = 0u;
    float last[3] = {0.0f, 0.0f, 0.0f};
    float d[3] = {0.0f, 0.0f, 0.0f};
    std::chrono::steady_clock::time_point movedAt{};
};
std::array<PngBallHist, 8> g_png_balls{};

void PngScanForBallBody(uint32_t scnMdlAddr) noexcept {
    const uint32_t lx = Memory::Read32(scnMdlAddr + 0x0Cu + 3u * 4u);
    const uint32_t ly = Memory::Read32(scnMdlAddr + 0x0Cu + 7u * 4u);
    const uint32_t lz = Memory::Read32(scnMdlAddr + 0x0Cu + 11u * 4u);
    struct Region {
        uint32_t base, size;
    };
    const uint32_t mem2Size = Memory::Contains(0x90000000u, 0x08000000u) ? 0x08000000u : 0x04000000u;
    const Region regions[2] = {{0x80000000u, 0x01800000u}, {0x90000000u, mem2Size}};
    uint32_t hits = 0u;
    for (const Region& r : regions) {
        if (!Memory::Contains(r.base, r.size)) {
            continue;
        }
        const uint8_t* p = Memory::GetPointer(r.base, r.size);
        if (p == nullptr) {
            continue;
        }
        for (uint32_t off = 0; off + 12u <= r.size && hits < 16u; off += 4u) {
            const uint32_t a = (uint32_t(p[off]) << 24) | (uint32_t(p[off + 1]) << 16) | (uint32_t(p[off + 2]) << 8) |
                               uint32_t(p[off + 3]);
            if (a != lx) {
                continue;
            }
            const uint32_t addr = r.base + off;
            if (addr >= scnMdlAddr && addr < scnMdlAddr + 0xECu) {
                continue;
            }
            if (Memory::Read32(addr + 4u) != ly || Memory::Read32(addr + 8u) != lz) {
                continue;
            }
            ++hits;
            float c[16];
            for (uint32_t k = 0; k < 16u; ++k) {
                c[k] = Memory::Contains(addr - 0x10u + k * 4u, 4u) ? Memory::ReadFloat32(addr - 0x10u + k * 4u) : 0.0f;
            }
            std::fprintf(stderr,
                         "[wsr-vr] png-scan %u hit=0x%08X pos=(%.3f,%.3f,%.3f) ctx[-0x10..+0x30]=[%.3f %.3f %.3f %.3f | "
                         "%.3f %.3f %.3f %.3f | %.3f %.3f %.3f %.3f | %.3f %.3f %.3f %.3f]\n",
                         g_png_scans, addr, Memory::ReadFloat32(addr), Memory::ReadFloat32(addr + 4u),
                         Memory::ReadFloat32(addr + 8u), c[0], c[1], c[2], c[3], c[4], c[5], c[6], c[7], c[8], c[9],
                         c[10], c[11], c[12], c[13], c[14], c[15]);
        }
    }
    std::fprintf(stderr, "[wsr-vr] png-scan %u done hits=%u ball=0x%08X\n", g_png_scans, hits, scnMdlAddr);
}

}  // namespace

void PingPongPostureCensus(uint32_t scnMdlAddr, uint32_t resMdl) noexcept {
    static const bool s_enabled = RuntimeConfigFile::DiagnosticsWsrShapeCensus();
    if (!s_enabled) {
        return;
    }
    if (!Memory::Contains(scnMdlAddr + 0x0Cu, 0x60u) || !Memory::Contains(scnMdlAddr + 0xCCu, 4u)) {
        return;
    }
    char name[40];
    ReadResMdlName(resMdl, name, sizeof(name));
    if (name[0] == '\0') {
        return;
    }
    float w[12];
    for (uint32_t i = 0; i < 12u; ++i) {
        w[i] = Memory::ReadFloat32(scnMdlAddr + 0x3Cu + i * 4u);
    }
    const float sx = std::sqrt(w[0] * w[0] + w[4] * w[4] + w[8] * w[8]);
    const float sy = std::sqrt(w[1] * w[1] + w[5] * w[5] + w[9] * w[9]);
    const float sz = std::sqrt(w[2] * w[2] + w[6] * w[6] + w[10] * w[10]);
    const float bMinY = Memory::ReadFloat32(resMdl + 0x6Cu);
    const float bMaxY = Memory::ReadFloat32(resMdl + 0x78u);
    const float bboxH = std::fabs(bMaxY - bMinY);
    const bool isMii = bboxH >= 1.55f && bboxH <= 1.75f;
    const bool isBall = std::strncmp(name, "WS2_png_ball", 12) == 0;
    const bool isRacket = std::strncmp(name, "WS2_png_racket", 14) == 0;
    const bool isTable = std::strcmp(name, "WS2_png_table") == 0;
    float cam[3] = {0.0f, 0.0f, 0.0f};
    {
        std::lock_guard<std::mutex> lock(g_policy_mutex);
        if (g_policy.last_scene_view_valid) {
            const Mtx34& v = g_policy.last_scene_view;
            const float tx = v[3], ty = v[7], tz = v[11];
            cam[0] = -(v[0] * tx + v[4] * ty + v[8] * tz);
            cam[1] = -(v[1] * tx + v[5] * ty + v[9] * tz);
            cam[2] = -(v[2] * tx + v[6] * ty + v[10] * tz);
        }
    }
    const auto now = std::chrono::steady_clock::now();
    std::lock_guard<std::mutex> lock(g_png_census_mutex);
    if (g_png_census_reset.exchange(false, std::memory_order_acq_rel)) {
        g_png_census_count = 0;
        g_png_balls = {};
    }
    if (isBall) {
        PngBallHist* h = nullptr;
        for (auto& b : g_png_balls) {
            if (b.mdl == scnMdlAddr || b.mdl == 0u) {
                h = &b;
                break;
            }
        }
        if (h != nullptr) {
            const bool same = h->mdl == scnMdlAddr;
            const float dx = same ? w[3] - h->last[0] : 0.0f, dy = same ? w[7] - h->last[1] : 0.0f,
                        dz = same ? w[11] - h->last[2] : 0.0f;
            const float step = std::sqrt(dx * dx + dy * dy + dz * dz);
            h->mdl = scnMdlAddr;
            h->last[0] = w[3];
            h->last[1] = w[7];
            h->last[2] = w[11];
            if (same && step > 0.02f && step < 20.0f) {
                // A sign flip of the z velocity is a racket hit (the table's long axis is z).
                const bool zFlip = (dz > 0.0f) != (h->d[2] > 0.0f) && std::fabs(h->d[2]) > 0.02f;
                h->d[0] = dx;
                h->d[1] = dy;
                h->d[2] = dz;
                h->movedAt = now;
                if (g_png_scans < 3u) {
                    ++g_png_scans;
                    PngScanForBallBody(scnMdlAddr);
                }
                if (g_png_ball_lines < 900u) {
                    ++g_png_ball_lines;
                    std::fprintf(stderr,
                                 "[wsr-vr] png-ball mdl=0x%08X name=%s pos=(%.2f,%.2f,%.2f) d=(%.3f,%.3f,%.3f) "
                                 "step=%.3f%s scale=%.3f\n",
                                 scnMdlAddr, name, w[3], w[7], w[11], dx, dy, dz, step, zFlip ? " HIT?" : "", sy);
                }
            }
        }
    }
    if (isRacket && g_png_racket_lines < 400u) {
        // Only near a ball that moved within the last 0.3 s.
        for (const auto& b : g_png_balls) {
            if (b.mdl == 0u || now - b.movedAt > std::chrono::milliseconds(300)) {
                continue;
            }
            const float rx = w[3] - b.last[0], ry = w[7] - b.last[1], rz = w[11] - b.last[2];
            if (rx * rx + ry * ry + rz * rz > 6.0f * 6.0f) {
                continue;
            }
            ++g_png_racket_lines;
            std::fprintf(stderr,
                         "[wsr-vr] png-racket mdl=0x%08X name=%s pos=(%.2f,%.2f,%.2f) ball=(%.2f,%.2f,%.2f) "
                         "rows=[%.3f %.3f %.3f | %.3f %.3f %.3f | %.3f %.3f %.3f] scale=%.3f\n",
                         scnMdlAddr, name, w[3], w[7], w[11], b.last[0], b.last[1], b.last[2], w[0], w[1], w[2], w[4],
                         w[5], w[6], w[8], w[9], w[10], sy);
            break;
        }
    }
    PngCensusName* rec = nullptr;
    for (size_t i = 0; i < g_png_census_count; ++i) {
        // Keyed by name + ScnMdl so both players' Miis and rackets are seen.
        if (g_png_census[i].mdl == scnMdlAddr && std::strcmp(g_png_census[i].name, name) == 0) {
            rec = &g_png_census[i];
            break;
        }
    }
    const char* why = nullptr;
    if (rec == nullptr) {
        if (g_png_census_count >= g_png_census.size()) {
            return;
        }
        rec = &g_png_census[g_png_census_count++];
        std::snprintf(rec->name, sizeof(rec->name), "%s", name);
        rec->mdl = scnMdlAddr;
        rec->last = now;
        why = g_png_census_lines < 300u ? "new" : nullptr;
        if (why != nullptr) {
            ++g_png_census_lines;
        }
    } else if ((isMii || isBall || isRacket || isTable || (std::strncmp(name, "WS2_ava", 7) == 0 && name[7] != '_')) &&
               now - rec->last >= std::chrono::seconds(2) &&
               g_png_obj_lines < 400u) {
        rec->last = now;
        ++g_png_obj_lines;
        why = "track";
    }
    if (why == nullptr) {
        return;
    }
    std::fprintf(stderr,
                 "[wsr-vr] png-census %s mdl=0x%08X name=%s bboxH=%.2f worldH=%.2f scale=(%.3f,%.3f,%.3f) "
                 "flags=0x%08X pos=(%.2f,%.2f,%.2f) rows=[%.3f %.3f %.3f | %.3f %.3f %.3f | %.3f %.3f %.3f] "
                 "cam=(%.1f,%.1f,%.1f)\n",
                 why, scnMdlAddr, name, bboxH, bboxH * sy, sx, sy, sz, Memory::Read32(scnMdlAddr + 0xCCu), w[3], w[7],
                 w[11], w[0], w[1], w[2], w[4], w[5], w[6], w[8], w[9], w[10], cam[0], cam[1], cam[2]);
}

namespace {

// Table Tennis paddle (WS2_png_racket, disc vertex profile, scratchpad vtxdump.py): handle along model
// +Z from the butt at z = -1.21 to the blade at z ~ +0.7 (width +-0.35), round blade z 0.6..4.11
// (centre z ~ 2.4, width y +-1.65), thickness along model X (+-0.16): the face normal is model +-X.
// Held like the Swordplay sword: the blade runs along the controller's aim -Z, face normal along the
// controller's X (palm side), grip point at model z = -0.25 on the hand. Model X -> aim X, Y -> -Y,
// Z -> -Z (det +1). The model's blade is 0.27 m wide at 12 u/m (an enlarged bat); it is drawn with a
// kPngPaddleFaceM-wide blade at the player's scale.
constexpr float kPngPaddleModelFace = 3.29f;
// User, run base_1797537734: "Make the paddle bigger" (was 0.17 m).
constexpr float kPngPaddleFaceM = 0.24f;
// Paddle speed (m/s) above which a paddle contact plays the game's hit swing, not a block.
constexpr float kPngSwingSpeedMps = 0.6f;
constexpr float kPngPaddleGripModelZ = -0.25f;

// Racket blade centre in WS2_png_racket model units (round blade z 0.6..4.11, see above).
constexpr float kPngPaddleBladeModelZ = 2.4f;

// Debug-only harness paddles for the unattended netplay CLI (headset controllers asleep/untracked, desktop
// player has no VR controller):
//   which 0 (local VR player):   adb prop debug.wiicompiled.pngpaddle   / env WSR_PNGPADDLE_FILE
//   which 1 (netplay player 2):  adb prop debug.wiicompiled.pngpaddle2  / env WSR_PNGPADDLE2_FILE (desktop file)
// Value "<seq>:x,y,z,nx,ny,nz" (world position, face normal = controller X, the identity-calRel convention;
// nx,ny,nz default to 0,1,0); "off"/empty disables. A new sequence number applies the value.
struct DebugPaddleSpec {
    bool on = false;
    uint32_t seq = 0u;
    detail::Vec3 pos{};
    detail::Vec3 n{0.0f, 1.0f, 0.0f};
};

bool ReadDebugPaddleSpec(int which, DebugPaddleSpec& out) noexcept {
    static long s_seq[2] = {-1, -1};
    static DebugPaddleSpec s_spec[2];
    char value[160]{};
#if defined(__ANDROID__)
    char prop[64];
    std::snprintf(prop, sizeof prop, "debug.wiicompiled.pngpaddle%s", which == 0 ? "" : "2");
    if (__system_property_get(prop, value) <= 0) {
        value[0] = '\0';
    }
#else
    if (which != 1) {
        out = DebugPaddleSpec{};
        return false;
    }
    const char* path = std::getenv("WSR_PNGPADDLE2_FILE");
    if (path != nullptr && path[0] != '\0') {
        std::ifstream f(path, std::ios::binary);
        if (f) {
            std::string line;
            std::getline(f, line);
            std::snprintf(value, sizeof value, "%s", line.c_str());
        }
    }
#endif
    if (value[0] == '\0' || std::strcmp(value, "off") == 0) {
        if (s_spec[which].on) {
            std::fprintf(stderr, "[wsr-vr] png debug%s paddle off\n", which == 0 ? "" : "2");
        }
        s_spec[which] = DebugPaddleSpec{};
        s_seq[which] = -1;
        out = s_spec[which];
        return false;
    }
    char* end = nullptr;
    const long seq = std::strtol(value, &end, 10);
    if (end != value && *end == ':' && seq != s_seq[which]) {
        float p[6] = {0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f};
        if (std::sscanf(end + 1, "%f,%f,%f,%f,%f,%f", &p[0], &p[1], &p[2], &p[3], &p[4], &p[5]) >= 3) {
            s_seq[which] = seq;
            DebugPaddleSpec spec{};
            spec.on = true;
            spec.seq = static_cast<uint32_t>(seq);
            spec.pos = {p[0], p[1], p[2]};
            spec.n = {p[3], p[4], p[5]};
            if (!detail::Normalize(spec.n)) {
                spec.n = {0.0f, 1.0f, 0.0f};
            }
            s_spec[which] = spec;
            std::fprintf(stderr, "[wsr-vr] png debug%s paddle pos=(%.2f,%.2f,%.2f) n=(%.2f,%.2f,%.2f)\n",
                         which == 0 ? "" : "2", spec.pos.x, spec.pos.y, spec.pos.z, spec.n.x, spec.n.y, spec.n.z);
        }
    }
    out = s_spec[which];
    return out.on;
}

// Orthonormal controller frame for a debug paddle: column X = face normal, Y/Z completing a right-handed frame.
void DebugPaddleFrame(const detail::Vec3& n, Mtx34& rot) noexcept {
    const detail::Vec3 x = n;
    const detail::Vec3 helper = std::fabs(x.y) < 0.9f ? detail::Vec3{0.0f, 1.0f, 0.0f} : detail::Vec3{1.0f, 0.0f, 0.0f};
    detail::Vec3 z{x.y * helper.z - x.z * helper.y, x.z * helper.x - x.x * helper.z, x.x * helper.y - x.y * helper.x};
    if (!detail::Normalize(z)) {
        z = {0.0f, 0.0f, 1.0f};
    }
    const detail::Vec3 y{z.y * x.z - z.z * x.y, z.z * x.x - z.x * x.z, z.x * x.y - z.y * x.x};
    rot = Mtx34{x.x, y.x, z.x, 0.0f, x.y, y.y, z.y, 0.0f, x.z, y.z, z.z, 0.0f};
}

// The paddle model's world matrix as drawn (right controller, grip at model z kPngPaddleGripModelZ).
bool PngPaddleModelWorld(const DrivingSnapshot& driving, const detail::Vec3& eyePos, float yaw, float upm, Mtx34& world,
                         float& sc) noexcept {
    sc = kPngPaddleFaceM * upm / kPngPaddleModelFace;
    DebugPaddleSpec dbg{};
    if (ReadDebugPaddleSpec(0, dbg)) {
        Mtx34 rot{};
        DebugPaddleFrame(dbg.n, rot);
        world = Mtx34{rot[0], rot[1], rot[2], dbg.pos.x, rot[4], rot[5], rot[6], dbg.pos.y, rot[8], rot[9], rot[10], dbg.pos.z};
        return true;
    }
    Mtx34 wHand{};
    if (!driving.cockpit_active || !GolfHandWorld(driving, 1, eyePos, yaw, upm, wHand)) {
        return false;
    }
    const Mtx34 handFromModel{sc,   0.0f, 0.0f, 0.0f,                              //
                              0.0f, -sc,  0.0f, 0.0f,                              //
                              0.0f, 0.0f, -sc,  sc * kPngPaddleGripModelZ};        // grip point -> hand
    world = MulMtx34(wHand, handFromModel);
    return true;
}

// Rotation part of an affine matrix with each column scaled to unit length.
Mtx34 PngUnitRotation(const Mtx34& m) noexcept {
    Mtx34 r{};
    for (int c = 0; c < 3; ++c) {
        const float n = std::sqrt(m[c] * m[c] + m[4 + c] * m[4 + c] + m[8 + c] * m[8 + c]);
        const float k = n > 1.0e-6f ? 1.0f / n : 0.0f;
        r[c] = m[c] * k;
        r[4 + c] = m[4 + c] * k;
        r[8 + c] = m[8 + c] * k;
    }
    return r;
}

detail::Vec3 PngReadVec3(uint32_t a) noexcept {
    return {Memory::ReadFloat32(a), Memory::ReadFloat32(a + 4u), Memory::ReadFloat32(a + 8u)};
}

void PngWriteVec3(uint32_t a, const detail::Vec3& v) noexcept {
    Memory::WriteFloat32(a, v.x);
    Memory::WriteFloat32(a + 4u, v.y);
    Memory::WriteFloat32(a + 8u, v.z);
}

// Netplay 2P simultaneous sport rigs: every 2P branch below is gated on this, so offline 1P
// (netplay off, or fewer than two players) keeps its exact previous behaviour.
inline bool PngNet2pActive() noexcept {
    return mkw::netplay::IsNetplayEnabled() && mkw::netplay::PlayerCount() >= 2u;
}

// Canonical WS2_png_racket model-from-controller transform measured from live Quest gameplay
// (`png racket cal locked`). Used for a remote VR player's paddle on a non-VR peer whose local
// rig never runs calibration, so hit-test normal and rendered paddle match across VR <-> non-VR.
inline constexpr Mtx34 kPngCanonicalCalRel{
    0.0f, -1.0f, 0.0f, 0.0f,
    1.0f,  0.0f, 0.0f, 0.0f,
    0.0f,  0.0f, 1.0f, -2.40f,
};

inline uint64_t PngActiveFrame() noexcept {
    return PngNet2pActive() ? static_cast<uint64_t>(mkw::netplay::CurrentFrame()) : g_policy.guest_frame_counter;
}

// The player's frame of 0x8045EAA8: x and z negated when player+0x28 != 0 (its own inverse).
detail::Vec3 PngMirror(bool mirror, detail::Vec3 v) noexcept {
    if (mirror) {
        v.x = -v.x;
        v.z = -v.z;
    }
    return v;
}

// Racket-model calibration sample (caller holds g_policy_mutex): the game's own model matrix for the
// player's racket against the game's racket-controller pose of the same frame.
void PngRacketCalSampleLocked(const Mtx34& gameModelWorld) noexcept {
    auto& pr = g_png;
    if (pr.calLocked || !pr.hasGameCtl || g_policy.guest_frame_counter - pr.gameCtlFrame > 1u) {
        return;
    }
    const Mtx34 rel = MulMtx34(InvertRigidMtx34(pr.gameCtlWorld), gameModelWorld);
    for (float f : rel) {
        if (!detail::IsFiniteFloat(&f)) {
            return;
        }
    }
    bool consistent = pr.calSamples != 0u;
    for (uint32_t i = 0; i < 12u && consistent; ++i) {
        const float tol = (i % 4u == 3u) ? 0.5f : 0.05f;
        consistent = std::fabs(rel[i] - pr.calFirst[i]) < tol;
    }
    if (!consistent) {
        if (pr.calSamples >= 3u && pr.calLogs < 12u) {
            ++pr.calLogs;
            std::fprintf(stderr, "[wsr-vr] png racket cal restart after %u samples: t=(%.2f,%.2f,%.2f) was (%.2f,%.2f,%.2f)\n",
                         pr.calSamples, rel[3], rel[7], rel[11], pr.calFirst[3], pr.calFirst[7], pr.calFirst[11]);
        }
        pr.calFirst = rel;
        pr.calSum = rel;
        pr.calSamples = 1u;
    } else {
        for (uint32_t i = 0; i < 12u; ++i) {
            pr.calSum[i] += rel[i];
        }
        ++pr.calSamples;
    }
    if (pr.calLogs < 12u && (pr.calSamples <= 2u)) {
        ++pr.calLogs;
        std::fprintf(stderr,
                     "[wsr-vr] png racket cal sample n=%u rel=[%.3f %.3f %.3f %.2f | %.3f %.3f %.3f %.2f | %.3f %.3f %.3f %.2f]\n",
                     pr.calSamples, rel[0], rel[1], rel[2], rel[3], rel[4], rel[5], rel[6], rel[7], rel[8], rel[9], rel[10],
                     rel[11]);
    }
    if (pr.calSamples >= 20u) {
        for (uint32_t i = 0; i < 12u; ++i) {
            pr.calRel[i] = pr.calSum[i] / static_cast<float>(pr.calSamples);
        }
        pr.calLocked = true;
        const Mtx34& r = pr.calRel;
        std::fprintf(stderr,
                     "[wsr-vr] png racket cal locked (%u frames): model = controller x [%.3f %.3f %.3f %.2f | %.3f %.3f %.3f %.2f | "
                     "%.3f %.3f %.3f %.2f]\n",
                     pr.calSamples, r[0], r[1], r[2], r[3], r[4], r[5], r[6], r[7], r[8], r[9], r[10], r[11]);
    }
}

}  // namespace

// Table Tennis (scene 11): find the player's end, the player's Mii (WS2_ava* root at that end) and racket;
// hide the Mii's body and hands, and draw the player's racket at the right controller 1:1 while the
// first-person stance is shown (immersive, stance posed). Opponent models are untouched.
void PngObservePosture(uint32_t scnMdlAddr, uint32_t resMdl, uint32_t parentMtxAddr) noexcept {
    char name[40];
    ReadResMdlName(resMdl, name, sizeof(name));
    const bool isAvatarRoot = std::strncmp(name, "WS2_ava", 7) == 0 && name[7] != '_' && name[7] != '\0';
    const bool isAvatarHand = std::strncmp(name, "WS2_ava_hand", 12) == 0;
    const bool isRacket = std::strcmp(name, "WS2_png_racket") == 0;
    if (!isAvatarRoot && !isAvatarHand && !isRacket) {
        return;
    }
    if (!Memory::Contains(scnMdlAddr + 0x0Cu, 0xC4u)) {
        return;
    }
    const detail::Vec3 pos{Memory::ReadFloat32(scnMdlAddr + 0x3Cu + 12u), Memory::ReadFloat32(scnMdlAddr + 0x3Cu + 28u),
                           Memory::ReadFloat32(scnMdlAddr + 0x3Cu + 44u)};
    if (!detail::IsFiniteFloat(&pos.x) || !detail::IsFiniteFloat(&pos.y) || !detail::IsFiniteFloat(&pos.z) ||
        (pos.x * pos.x + pos.y * pos.y + pos.z * pos.z) < 1.0e-4f) {
        return;  // not posed yet (every model sits at the origin during the intro)
    }
    bool hide = false;
    bool unhide = false;
    bool writePaddle = false;
    // Netplay 2P: the remote player's racket gets its replicated paddle pose drawn (its Mii and
    // hands stay visible; only the local avatar/hands are hidden).
    bool writeOppPaddle = false;
    Mtx34 oppWorld{};
    Mtx34 oppCal{};
    bool oppCalLocked = false;
    detail::Vec3 eyePos{};
    float yaw = 0.0f, upm = 7.5f;
    const auto now = std::chrono::steady_clock::now();
    {
        std::lock_guard<std::mutex> lock(g_policy_mutex);
        auto& pr = g_png;
        // The player's end: the game camera stands behind it during play. Taken once it holds for 1 s.
        if (pr.side == 0 && g_policy.last_scene_view_valid) {
            const Mtx34& v = g_policy.last_scene_view;
            const detail::Vec3 cp{-(v[0] * v[3] + v[4] * v[7] + v[8] * v[11]), -(v[1] * v[3] + v[5] * v[7] + v[9] * v[11]),
                                  -(v[2] * v[3] + v[6] * v[7] + v[10] * v[11])};
            const int cand = (std::fabs(cp.x) < 30.0f && std::fabs(cp.z) > 40.0f && cp.y > 0.0f) ? (cp.z < 0.0f ? -1 : 1) : 0;
            if (cand != pr.sideCand) {
                pr.sideCand = cand;
                pr.sideCandSince = now;
            } else if (cand != 0 && now - pr.sideCandSince >= std::chrono::seconds(1)) {
                pr.side = cand;
                pr.yaw = cand < 0 ? 3.14159265f : 0.0f;  // face the table: +Z from the -Z end
                std::fprintf(stderr, "[wsr-vr] png player end z%c (game cam (%.1f,%.1f,%.1f))\n", cand < 0 ? '-' : '+',
                             cp.x, cp.y, cp.z);
            }
        }
        if (pr.side == 0) {
            return;
        }
        const bool atPlayerEnd = (pos.z < 0.0f ? -1 : 1) == pr.side;
        if (isAvatarRoot) {
            // The player's Mii: at the player's end, behind the table edge, not a spectator.
            if (!atPlayerEnd || std::fabs(pos.z) < kPngTableHalfLen - 2.0f || std::fabs(pos.z) > 60.0f ||
                std::fabs(pos.x) > 25.0f) {
                return;
            }
            if (pr.avatarMdl != scnMdlAddr) {
                std::fprintf(stderr, "[wsr-vr] png avatar mdl=0x%08X name=%s pos=(%.2f,%.2f,%.2f)\n", scnMdlAddr, name,
                             pos.x, pos.y, pos.z);
            }
            pr.avatarMdl = scnMdlAddr;
            pr.avatarPos = pos;
            pr.hasAvatar = true;
        } else if (isAvatarHand) {
            if (!pr.hasAvatar) {
                return;
            }
            const float hx = pos.x - pr.avatarPos.x, hz = pos.z - pr.avatarPos.z;
            if (hx * hx + hz * hz > 8.0f * 8.0f) {
                return;  // the opponent's hands
            }
        } else {
            if (!atPlayerEnd) {
                if (PngNet2pActive() && pr.hasOppPaddleWorld) {
                    writeOppPaddle = true;
                    oppWorld = pr.oppPaddleWorld;
                    oppCal = pr.calLocked ? pr.calRel : kPngCanonicalCalRel;
                    oppCalLocked = true;
                } else {
                    return;  // the opponent's racket (CPU in 1P: untouched)
                }
            }
        }
        const bool firstPerson = g_policy.camera_mode == CameraMode::FirstPerson &&
                                 SelectPresentation(g_policy) == VRPresentationMode::ImmersiveRace && pr.hasRigPose;
        if (isAvatarRoot) {
            g_pngFirstPerson.store(firstPerson, std::memory_order_relaxed);
            // TEMP (grass flicker, user 2026-12-17: "a weird shading issue on the grass area surrounding the
            // table. Its dark but it glitches to be bright and then flickers"): Aurora frame-structure dumps
            // (passes, copies, and the fresh EFB copies each draw samples), 2 frames at 10 s of first person and
            // every 20 s after, 6 times.
            static uint32_t s_dumps = 0u;
            static auto s_nextDump = std::chrono::steady_clock::time_point{};
            const auto nowD = std::chrono::steady_clock::now();
            if (!firstPerson) {
                s_nextDump = {};
            } else if (s_dumps < 6u) {
                if (s_nextDump == std::chrono::steady_clock::time_point{}) {
                    s_nextDump = nowD + std::chrono::seconds(10);
                } else if (nowD >= s_nextDump) {
                    ++s_dumps;
                    s_nextDump = nowD + std::chrono::seconds(20);
                    aurora_request_frame_structure_dump(2u);
                    std::fprintf(stderr, "[wsr-vr] png frame-structure dump %u requested f=%llu\n", s_dumps,
                                 static_cast<unsigned long long>(g_policy.guest_frame_counter));
                }
            }
        }
        if (isRacket && !writeOppPaddle) {
            writePaddle = firstPerson;
            eyePos = pr.lastEyePos;
            yaw = pr.yaw;
            upm = pr.upm;
            // The game's own matrix for this racket (LOCAL, under its parent), unless it is still the one
            // we wrote last frame (the game did not pose it this frame).
            Mtx34 local{};
            for (uint32_t i = 0; i < 12u; ++i) {
                local[i] = Memory::ReadFloat32(scnMdlAddr + 0x0Cu + i * 4u);
            }
            if (!(pr.hasWrittenLocal && local == pr.lastWrittenLocal)) {
                Mtx34 gameWorld = local;
                if (parentMtxAddr != 0u && Memory::Contains(parentMtxAddr, 48u)) {
                    Mtx34 parent{};
                    for (uint32_t i = 0; i < 12u; ++i) {
                        parent[i] = Memory::ReadFloat32(parentMtxAddr + i * 4u);
                    }
                    gameWorld = MulMtx34(parent, local);
                }
                PngRacketCalSampleLocked(gameWorld);
            }
        } else if (firstPerson) {
            hide = true;
        } else {
            unhide = true;
        }
    }
    if (isRacket) {
        if (writeOppPaddle) {
            // Remote racket model = replicated controller world x the calibrated model offset
            // (the same calRel the local racket uses; the controller pose itself before calibration).
            const Mtx34 world = oppCalLocked ? MulMtx34(oppWorld, oppCal) : oppWorld;
            if (!detail::IsFiniteMtx34(world)) {
                return;
            }
            Mtx34 local = world;
            bool hasParent = false;
            if (parentMtxAddr != 0u && Memory::Contains(parentMtxAddr, 48u)) {
                Mtx34 parent{};
                for (uint32_t i = 0; i < 12u; ++i) {
                    parent[i] = Memory::ReadFloat32(parentMtxAddr + i * 4u);
                }
                Mtx34 inv{};
                if (InvertAffineMtx34(parent, inv)) {
                    local = MulMtx34(inv, world);
                    hasParent = true;
                }
            }
            for (uint32_t i = 0; i < 12u; ++i) {
                Memory::WriteFloat32(scnMdlAddr + 0x0Cu + i * 4u, local[i]);
                Memory::WriteFloat32(scnMdlAddr + 0x3Cu + i * 4u, world[i]);
            }
            std::lock_guard<std::mutex> lock(g_policy_mutex);
            if (g_png.paddleLogs < 6u) {
                ++g_png.paddleLogs;
                std::fprintf(stderr, "[wsr-vr] png opp paddle 1:1 mdl=0x%08X parent=0x%08X(%s) pos=(%.2f,%.2f,%.2f)\n",
                             scnMdlAddr, parentMtxAddr, hasParent ? "used" : "none", world[3], world[7], world[11]);
            }
            return;
        }
        if (!writePaddle) {
            return;
        }
        const DrivingSnapshot driving = OpenXRReadDriving();
        Mtx34 world{};
        float sc = 1.0f;
        if (!PngPaddleModelWorld(driving, eyePos, yaw, upm, world, sc)) {
            return;
        }
        // WORLD = parent x LOCAL in CalcPosture; write LOCAL so that holds, and WORLD for this frame.
        Mtx34 local = world;
        bool hasParent = false;
        if (parentMtxAddr != 0u && Memory::Contains(parentMtxAddr, 48u)) {
            Mtx34 parent{};
            for (uint32_t i = 0; i < 12u; ++i) {
                parent[i] = Memory::ReadFloat32(parentMtxAddr + i * 4u);
            }
            Mtx34 inv{};
            if (InvertAffineMtx34(parent, inv)) {
                local = MulMtx34(inv, world);
                hasParent = true;
            }
        }
        for (uint32_t i = 0; i < 12u; ++i) {
            Memory::WriteFloat32(scnMdlAddr + 0x0Cu + i * 4u, local[i]);
            Memory::WriteFloat32(scnMdlAddr + 0x3Cu + i * 4u, world[i]);
        }
        {
            std::lock_guard<std::mutex> lock(g_policy_mutex);
            g_png.lastWrittenLocal = local;
            g_png.hasWrittenLocal = true;
            if (g_png.paddleLogs < 6u) {
                ++g_png.paddleLogs;
                std::fprintf(stderr, "[wsr-vr] png paddle 1:1 mdl=0x%08X parent=0x%08X(%s) pos=(%.2f,%.2f,%.2f) scale=%.3f\n",
                             scnMdlAddr, parentMtxAddr, hasParent ? "used" : "none", world[3], world[7], world[11], sc);
            }
        }
        return;
    }
    constexpr uint32_t kDisableDrawMask = (1u << 5) | (1u << 6);
    const uint32_t flags = Memory::Read32(scnMdlAddr + 0xCCu);
    const uint32_t want = hide ? (flags | kDisableDrawMask) : (unhide ? (flags & ~kDisableDrawMask) : flags);
    if (want != flags) {
        Memory::Write32(scnMdlAddr + 0xCCu, want);
    }
}

// Table Tennis 6DoF paddle hits: called by the 0x80467E6C wrapper (wsr_vr_culling.cpp) after the game has
// updated a racket controller's pose. For the player's controller, once first person is up and the racket
// model's frame relative to the controller is known (PngRacketCalSampleLocked, or the model frame itself
// after 8 s), the tracked paddle is written over the game's pose, so the game's own swept ball test
// (0x80466420, from 0x80468730 and the player update 0x8045DCB4) and hit (0x8045E718) use the paddle.
// The blade centre is matched (the game's hit face keeps its own size); the shot itself stays the game's.
void PngGuideCheckTick() noexcept;

void WsrVRPngRacketPoseUpdated(uint32_t ctl) noexcept {
    if (g_wsrSceneId.load(std::memory_order_acquire) != 11 || ctl == 0u || !Memory::Contains(ctl, 0x200u)) {
        return;
    }
    const uint32_t player = Memory::Read32(ctl + 8u);
    if (player == 0u || !Memory::Contains(player, 0x30u)) {
        return;
    }
    const bool mirror = Memory::Read32(player + 0x28u) != 0u;
    const detail::Vec3 gp = PngMirror(mirror, PngReadVec3(ctl + 0xFCu));
    const detail::Vec3 gx = PngMirror(mirror, PngReadVec3(ctl + 0x108u));
    const detail::Vec3 gy = PngMirror(mirror, PngReadVec3(ctl + 0x114u));
    const detail::Vec3 gz = PngMirror(mirror, PngReadVec3(ctl + 0x120u));
    const Mtx34 game{gx.x, gy.x, gz.x, gp.x, gx.y, gy.y, gz.y, gp.y, gx.z, gy.z, gz.z, gp.z};
    for (float f : game) {
        if (!detail::IsFiniteFloat(&f)) {
            return;
        }
    }
    detail::Vec3 eyePos{};
    float yaw = 0.0f, upm = 7.5f;
    Mtx34 rel{};
    bool resetPrev = false;
    bool logIt = false;
    uint64_t frame = 0u;
    // Netplay 2P canonical slot: the mirrored player (player +0x28) is slot 1, the other slot 0.
    // The local slot's controller is the tracked paddle; the other slot's is the remote human's.
    const bool net2p = PngNet2pActive();
    const uint32_t localIdx = net2p ? static_cast<uint32_t>(mkw::netplay::LocalPlayerIndex()) : 0u;
    const uint32_t slot = mirror ? 1u : 0u;
    // Debug-only harness paddle for netplay player 2 (slot 1): the desktop client drives P2 with a virtual
    // Wii Remote and the Quest's controllers are idle, so both peers write the same synthetic pose (prop
    // debug.wiicompiled.pngpaddle2 on the Quest host's P2 controller, file WSR_PNGPADDLE2_FILE on the desktop
    // client's own P2 controller). Controller X is the face normal (see WsrVRPngRacketBallTest).
    if (net2p && slot == 1u) {
        DebugPaddleSpec p2{};
        if (ReadDebugPaddleSpec(1, p2)) {
            Mtx34 rot{};
            DebugPaddleFrame(p2.n, rot);
            const detail::Vec3 cx = PngMirror(mirror, {rot[0], rot[4], rot[8]});
            const detail::Vec3 cy = PngMirror(mirror, {rot[1], rot[5], rot[9]});
            const detail::Vec3 cz = PngMirror(mirror, {rot[2], rot[6], rot[10]});
            const detail::Vec3 cp = PngMirror(mirror, p2.pos);
            const uint64_t dFrame = PngActiveFrame();
            bool dReset = true;
            {
                std::lock_guard<std::mutex> lock(g_policy_mutex);
                const auto& pr = g_png;
                dReset = pr.dbgCtl != ctl || pr.dbgCtlFrame == 0u || dFrame - pr.dbgCtlFrame > 1u;
            }
            PngWriteVec3(ctl + 0xFCu, cp);
            PngWriteVec3(ctl + 0x108u, cx);
            PngWriteVec3(ctl + 0x114u, cy);
            PngWriteVec3(ctl + 0x120u, cz);
            if (dReset) {
                PngWriteVec3(ctl + 0x138u, cp);
                PngWriteVec3(ctl + 0x144u, cx);
                PngWriteVec3(ctl + 0x150u, cy);
                PngWriteVec3(ctl + 0x15Cu, cz);
            }
            std::lock_guard<std::mutex> lock(g_policy_mutex);
            auto& pr = g_png;
            pr.dbgCtl = ctl;
            pr.dbgCtlFrame = dFrame;
            if (slot != localIdx) {
                pr.oppRacketCtl = ctl;
            } else {
                pr.racketCtl = ctl;
            }
            if (pr.dbgLogs < 8u) {
                ++pr.dbgLogs;
                std::fprintf(stderr, "[wsr-vr] png debug2 paddle ctl=%08X pos=(%.2f,%.2f,%.2f) n=(%.2f,%.2f,%.2f)\n",
                             ctl, p2.pos.x, p2.pos.y, p2.pos.z, p2.n.x, p2.n.y, p2.n.z);
            }
            return;
        }
    }
    bool isOppCtl = false;
    float hitFaceArr[3] = {0.0f, 0.0f, 0.0f};
    float pubHitSpeed = 0.0f;
    bool pubHitFresh = false;
    {
        std::lock_guard<std::mutex> lock(g_policy_mutex);
        auto& pr = g_png;
        if (pr.side == 0) {
            return;
        }
        if (net2p && slot != localIdx) {
            // Remote human's controller: latch it and replicate its pose below (outside the lock).
            // It never feeds the local calibration sample.
            if (pr.oppRacketCtl == 0u) {
                pr.oppRacketCtl = ctl;
                std::fprintf(stderr, "[wsr-vr] png net opp racket ctl=0x%08X player=0x%08X mirror=%d pos=(%.2f,%.2f,%.2f)\n",
                             ctl, player, mirror ? 1 : 0, gp.x, gp.y, gp.z);
            }
            if (pr.oppRacketCtl != ctl) {
                return;
            }
            isOppCtl = true;
            frame = PngActiveFrame();
        } else {
        if (ctl == pr.racketCtl) {
            PngGuideCheckTick();  // once per guest frame: where a guided shot really bounces
        }
        if (pr.racketCtl != ctl) {
            // The player's racket is the one on the player's end of the table.
            if (pr.racketCtl != 0u || gp.z * static_cast<float>(pr.side) < 5.0f) {
                return;
            }
            pr.racketCtl = ctl;
            std::fprintf(stderr, "[wsr-vr] png racket ctl=0x%08X player=0x%08X mirror=%d pos=(%.2f,%.2f,%.2f) swing=%u\n", ctl,
                         player, mirror ? 1 : 0, gp.x, gp.y, gp.z, Memory::Read32(ctl + 0x190u));
        }
        frame = PngActiveFrame();
        pr.gameCtlWorld = game;
        pr.gameCtlFrame = frame;
        pr.hasGameCtl = true;
        if (!(g_pngFirstPerson.load(std::memory_order_relaxed) && pr.hasRigPose)) {
            pr.ctlOverrideFrame = 0u;
            return;
        }
        const auto now = std::chrono::steady_clock::now();
        if (!pr.calLocked) {
            if (!pr.hasFpSince) {
                pr.hasFpSince = true;
                pr.fpSince = now;
            } else if (now - pr.fpSince > std::chrono::seconds(8)) {
                pr.calRel = {1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f};
                pr.calLocked = true;
                pr.calFallback = true;
                std::fprintf(stderr, "[wsr-vr] png racket cal FALLBACK (no steady game racket matrix in 8 s, %u samples): "
                                     "model = controller frame\n", pr.calSamples);
            }
        }
        if (!pr.calLocked) {
            return;
        }
        eyePos = pr.lastEyePos;
        yaw = pr.yaw;
        upm = pr.upm;
        rel = pr.calRel;
        // (Fixed 2026-12-30: ctlOverrideFrame used to be stamped here, before the write. A frame where the
        // override bailed out (no tracked grip: PngPaddleModelWorld false) then left prev (+0x138) holding the
        // game's own racket pose, and the next written frame swept the ball from the game racket to the VR
        // paddle: phantom contacts. It is stamped after the write now; any gap resets prev to the current pose.)
        resetPrev = pr.ctlOverrideFrame == 0u || frame - pr.ctlOverrideFrame > 1u;
        ++pr.ctlOverrides;
        logIt = pr.ctlLogs < 24u && (pr.ctlOverrides <= 3u || pr.ctlOverrides % 300u == 0u);
        if (logIt) {
            ++pr.ctlLogs;
        }
        if (net2p) {
            pubHitFresh = pr.hitFaceFrame != 0u && frame - pr.hitFaceFrame <= 1u;
            hitFaceArr[0] = pr.hitFaceN.x;
            hitFaceArr[1] = pr.hitFaceN.y;
            hitFaceArr[2] = pr.hitFaceN.z;
            pubHitSpeed = pr.hitSpeedMps;
        }
        }
    }
    if (isOppCtl) {
        // Netplay 2P remote paddle: write the remote player's published world pose into its
        // controller (mirrored back into that player's frame), exactly as the local paddle below
        // writes the tracked one, current and previous poses included.
        mkw::netplay::NetPlayerInput remoteNet{};
        if (!mkw::netplay::ReadSlotInput(slot, remoteNet) ||
            (remoteNet.vr_sport_flags & mkw::netplay::kSportFlagHasMtx) == 0) {
            return;
        }
        Mtx34 remoteWorld{};
        for (uint32_t i = 0; i < 12u; ++i) {
            remoteWorld[i] = remoteNet.world_mtx[i];
        }
        if (!detail::IsFiniteMtx34(remoteWorld)) {
            return;
        }
        bool oppResetPrev = false;
        {
            std::lock_guard<std::mutex> lock(g_policy_mutex);
            auto& pr = g_png;
            if (ctl != pr.oppRacketCtl) {
                return;
            }
            oppResetPrev = pr.oppOverrideFrame == 0u || frame - pr.oppOverrideFrame > 1u;
            pr.oppPaddleWorld = remoteWorld;
            pr.hasOppPaddleWorld = true;
            if (detail::IsFiniteFloat(&remoteNet.upm) && remoteNet.upm > 0.1f) {
                pr.oppUpm = remoteNet.upm;
            }
            if ((remoteNet.vr_sport_flags & mkw::netplay::kSportFlagHasHitFace) != 0 &&
                detail::IsFiniteFloat(&remoteNet.hit_face_n[0]) &&
                detail::IsFiniteFloat(&remoteNet.hit_face_n[1]) &&
                detail::IsFiniteFloat(&remoteNet.hit_face_n[2]) &&
                detail::IsFiniteFloat(&remoteNet.swing_power)) {
                pr.oppHitFaceN = {remoteNet.hit_face_n[0], remoteNet.hit_face_n[1], remoteNet.hit_face_n[2]};
                pr.oppHitFaceFrame = frame;
                pr.oppHitFaceSwing = remoteNet.swing_power >= kPngSwingSpeedMps;
                pr.oppHitSpeedMps = std::max(0.0f, remoteNet.swing_power);
            }
        }
        const detail::Vec3 rcp = PngMirror(mirror, {remoteWorld[3], remoteWorld[7], remoteWorld[11]});
        const detail::Vec3 rcx = PngMirror(mirror, {remoteWorld[0], remoteWorld[4], remoteWorld[8]});
        const detail::Vec3 rcy = PngMirror(mirror, {remoteWorld[1], remoteWorld[5], remoteWorld[9]});
        const detail::Vec3 rcz = PngMirror(mirror, {remoteWorld[2], remoteWorld[6], remoteWorld[10]});
        for (const detail::Vec3* v : {&rcx, &rcy, &rcz, &rcp}) {
            if (!detail::IsFiniteFloat(&v->x) || !detail::IsFiniteFloat(&v->y) || !detail::IsFiniteFloat(&v->z)) {
                return;
            }
        }
        PngWriteVec3(ctl + 0xFCu, rcp);
        PngWriteVec3(ctl + 0x108u, rcx);
        PngWriteVec3(ctl + 0x114u, rcy);
        PngWriteVec3(ctl + 0x120u, rcz);
        if (oppResetPrev) {
            PngWriteVec3(ctl + 0x138u, rcp);
            PngWriteVec3(ctl + 0x144u, rcx);
            PngWriteVec3(ctl + 0x150u, rcy);
            PngWriteVec3(ctl + 0x15Cu, rcz);
        }
        {
            std::lock_guard<std::mutex> lock(g_policy_mutex);
            g_png.oppOverrideFrame = frame;
        }
        return;
    }
    const DrivingSnapshot driving = OpenXRReadDriving();
    Mtx34 paddle{};
    float sc = 1.0f;
    if (!PngPaddleModelWorld(driving, eyePos, yaw, upm, paddle, sc)) {
        return;
    }
    // Controller rotation: paddle rotation x (model-from-controller rotation)^T. Position: the game's hit
    // face (controller x rel, game size) centred on the drawn blade centre.
    const Mtx34 ro = PngUnitRotation(paddle);
    const Mtx34 rr = PngUnitRotation(rel);
    Mtx34 rc{};  // mutable: the netplay echo below can replace the sampled pose
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) {
            rc[i * 4 + j] = ro[i * 4 + 0] * rr[j * 4 + 0] + ro[i * 4 + 1] * rr[j * 4 + 1] + ro[i * 4 + 2] * rr[j * 4 + 2];
        }
    }
    const float bz = kPngPaddleBladeModelZ;
    const detail::Vec3 blade{paddle[2] * bz + paddle[3], paddle[6] * bz + paddle[7], paddle[10] * bz + paddle[11]};
    const detail::Vec3 relBlade{rel[2] * bz + rel[3], rel[6] * bz + rel[7], rel[10] * bz + rel[11]};
    detail::Vec3 pc{blade.x - (rc[0] * relBlade.x + rc[1] * relBlade.y + rc[2] * relBlade.z),
                    blade.y - (rc[4] * relBlade.x + rc[5] * relBlade.y + rc[6] * relBlade.z),
                    blade.z - (rc[8] * relBlade.x + rc[9] * relBlade.y + rc[10] * relBlade.z)};
    if (net2p) {
        // Publish the paddle's world pose (row-major affine, the game's controller pose layout)
        // plus a fresh contact's face/speed, then take the echoed (delayed, identical on both
        // instances) pose back over our sample, as in Swordplay.
        const float wArr[12] = {rc[0], rc[1], rc[2], pc.x, rc[4], rc[5], rc[6], pc.y, rc[8], rc[9], rc[10], pc.z};
        uint8_t sportFlags = mkw::netplay::kSportFlagHasMtx;
        if (pubHitFresh) {
            sportFlags = static_cast<uint8_t>(sportFlags | mkw::netplay::kSportFlagHasHitFace |
                                              mkw::netplay::kSportFlagHasSwing);
        }
        mkw::netplay::PublishLocalVrSportState(sportFlags, wArr, nullptr, pubHitFresh ? pubHitSpeed : 0.0f,
                                               hitFaceArr, yaw, upm);
        mkw::netplay::NetPlayerInput localNet{};
        if (mkw::netplay::ReadSlotInput(localIdx, localNet) &&
            (localNet.vr_sport_flags & mkw::netplay::kSportFlagHasMtx) != 0) {
            Mtx34 netWorld{};
            for (uint32_t i = 0; i < 12u; ++i) {
                netWorld[i] = localNet.world_mtx[i];
            }
            if (detail::IsFiniteMtx34(netWorld)) {
                pc = {netWorld[3], netWorld[7], netWorld[11]};
                rc = {netWorld[0], netWorld[1], netWorld[2], 0.0f, netWorld[4], netWorld[5], netWorld[6], 0.0f,
                      netWorld[8], netWorld[9], netWorld[10], 0.0f};
            }
        }
    }
    const detail::Vec3 cx = PngMirror(mirror, {rc[0], rc[4], rc[8]});
    const detail::Vec3 cy = PngMirror(mirror, {rc[1], rc[5], rc[9]});
    const detail::Vec3 cz = PngMirror(mirror, {rc[2], rc[6], rc[10]});
    const detail::Vec3 cp = PngMirror(mirror, pc);
    for (const detail::Vec3* v : {&cx, &cy, &cz, &cp}) {
        if (!detail::IsFiniteFloat(&v->x) || !detail::IsFiniteFloat(&v->y) || !detail::IsFiniteFloat(&v->z)) {
            return;
        }
    }
    PngWriteVec3(ctl + 0xFCu, cp);
    PngWriteVec3(ctl + 0x108u, cx);
    PngWriteVec3(ctl + 0x114u, cy);
    PngWriteVec3(ctl + 0x120u, cz);
    if (resetPrev) {
        // First frame (or after a gap): no sweep from the game's racket to the paddle.
        PngWriteVec3(ctl + 0x138u, cp);
        PngWriteVec3(ctl + 0x144u, cx);
        PngWriteVec3(ctl + 0x150u, cy);
        PngWriteVec3(ctl + 0x15Cu, cz);
    }
    {
        // Stamp the write frame only once the override really landed (see resetPrev above).
        std::lock_guard<std::mutex> lock(g_policy_mutex);
        g_png.ctlOverrideFrame = frame;
    }
    if (logIt) {
        std::fprintf(stderr,
                     "[wsr-vr] png racket 1:1 f=%llu game=(%.2f,%.2f,%.2f) paddle=(%.2f,%.2f,%.2f) blade=(%.2f,%.2f,%.2f) "
                     "swing=%u active=%u blend=%.2f%s\n",
                     static_cast<unsigned long long>(frame), gp.x, gp.y, gp.z, pc.x, pc.y, pc.z, blade.x, blade.y, blade.z,
                     Memory::Read32(ctl + 0x190u), Memory::Read32(ctl + 0x1A4u), Memory::ReadFloat32(ctl + 0x1E8u),
                     resetPrev ? " (prev reset)" : "");
    }
}

// Table Tennis: the game's hit-swing state, written as its swing start's hit branch 0x80465FBC..0x804660D4 writes it:
// +0x1B0 = +0x190 = 1, +0x1F0 = +0x1EC, swing amounts +0x188 / +0x184 = sum of the last 30 entries (+0 / +4) of the
// remote-motion history ring (12-byte entries at +0x220..+0x6C4, write pointer +0x6D0), copied to +0x20C /
// +0x210, +0x214 = +0xAC. False when the history pointer is out of range (amounts left 0).
bool PngWriteHitSwing(uint32_t ctl, float& s188, float& s184) noexcept {
    uint32_t e = Memory::Read32(ctl + 0x6D0u);
    s188 = 0.0f;
    s184 = 0.0f;
    const bool ringOk = e >= ctl + 0x220u && e <= ctl + 0x6D0u;
    for (int i = 0; ringOk && i < 30; ++i) {
        e -= 0xCu;
        if (e < ctl + 0x220u) {
            e = ctl + 0x6C4u;
        }
        s188 += Memory::ReadFloat32(e);
        s184 += Memory::ReadFloat32(e + 4u);
    }
    Memory::Write32(ctl + 0x1B0u, 1u);
    Memory::Write32(ctl + 0x190u, 1u);
    Memory::Write32(ctl + 0x1F0u, Memory::Read32(ctl + 0x1ECu));
    Memory::WriteFloat32(ctl + 0x188u, s188);
    Memory::WriteFloat32(ctl + 0x184u, s184);
    Memory::WriteFloat32(ctl + 0x20Cu, s188);
    Memory::WriteFloat32(ctl + 0x210u, s184);
    Memory::WriteFloat32(ctl + 0x214u, Memory::ReadFloat32(ctl + 0xACu));
    return ringOk;
}

// Table Tennis 6DoF paddle contact, replacing the game's racket-ball test 0x80466420 for the player's racket
// while the paddle is written into it (user, run base_1797535000: "The hitbox is too small and not quite
// right for the paddle"; the game's own hit shape is set up at run time and only tested during its swing
// window). Arguments as the game passes them (0x80468730 / 0x8045DCB4, main.dol): r3 racket controller,
// r4 / r5 the ball's previous / current position in the player's frame, r6 out contact point (ball position
// at contact, the caller moves the ball there), r7 out normal, r8 out racket position, r9 out racket frame
// (3 vec3), r10 steps, first stack word: nonzero from the player update 0x8045DCB4. Returns -1 when the game's
// test should run; else 0 (no contact), 1 (contact during the game's swing: the game's own shot, spin and
// placement from the swing, 0x80467350) or 2 (contact with a still paddle: the game's bounce off the racket
// normal, 0x8046B550). Our test: the ball's path against the drawn blade (a disc on the paddle's face),
// both moving over the frame, in 16 steps.
int WsrVRPngRacketBallTest(uint32_t ctl, uint32_t prevBall, uint32_t curBall, uint32_t outContact, uint32_t outNormal,
                           uint32_t outRacketPos, uint32_t outFrame, bool fromPlayerUpdate) noexcept {
    if (g_wsrSceneId.load(std::memory_order_acquire) != 11) {
        return -1;
    }
    float upm = 7.5f;
    detail::Vec3 faceN{1.0f, 0.0f, 0.0f};
    uint64_t frame = 0u;
    bool isOppCtl = false;
    {
        std::lock_guard<std::mutex> lock(g_policy_mutex);
        auto& pr = g_png;
        const uint64_t nowFrame = PngActiveFrame();
        const bool localFresh = ctl != 0u && ctl == pr.racketCtl && pr.ctlOverrideFrame != 0u &&
                                nowFrame - pr.ctlOverrideFrame <= 1u;
        if (ctl != 0u && ctl == pr.racketCtl && Memory::Contains(curBall, 12u)) {
            pr.traceBall = PngReadVec3(curBall);
            pr.traceBallFrame = nowFrame;
            ++pr.traceBallCount;
        }
        // Netplay 2P: the remote human's replicated controller answers its ball test the same way.
        const bool oppFresh = PngNet2pActive() && ctl != 0u && ctl == pr.oppRacketCtl &&
                              pr.oppOverrideFrame != 0u && nowFrame - pr.oppOverrideFrame <= 1u;
        // Harness paddle for netplay player 2 (written by the debug override in WsrVRPngRacketPoseUpdated on
        // both peers): answers the ball test as the remote-human paddle with identity face convention.
        const bool dbgFresh = ctl != 0u && ctl == pr.dbgCtl && pr.dbgCtlFrame != 0u &&
                              nowFrame - pr.dbgCtlFrame <= 1u;
        if (!localFresh && !oppFresh && !dbgFresh) {
            if (ctl != 0u && ctl == pr.racketCtl && !fromPlayerUpdate && g_png.staleLogs < 20u) {
                ++g_png.staleLogs;
                std::fprintf(stderr, "[wsr-vr] png paddle test -> game's own (paddle not written: last f=%llu now f=%llu)\n",
                             static_cast<unsigned long long>(pr.ctlOverrideFrame),
                             static_cast<unsigned long long>(nowFrame));
            }
            return -1;
        }
        isOppCtl = (oppFresh && !localFresh) || (dbgFresh && !localFresh);
        upm = (isOppCtl && pr.oppUpm > 0.1f) ? pr.oppUpm : pr.upm;
        // The face normal is model X; in the controller's frame that is calRel's first column.
        // Fall back to the canonical racket model transform on non-VR peers that never calibrate.
        // A harness paddle (dbgFresh) always uses controller X on both peers (identity convention).
        const Mtx34 rr = dbgFresh ? Mtx34{1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f}
                                  : PngUnitRotation(pr.calLocked ? pr.calRel : kPngCanonicalCalRel);
        faceN = {rr[0], rr[4], rr[8]};
        frame = nowFrame;
    }
    if (fromPlayerUpdate) {
        return 0;  // the paddle's contact is taken once, in the hit test 0x80468730
    }
    // Not gated on the game's racket-active flag +0x1A4 (its own test returns 0 without it): the caller
    // 0x80468730 has already checked that the ball is in play and not last hit by this player (0x80469E3C,
    // ball +0x198), so the paddle answers whenever the ball can be returned.
    if (!Memory::Contains(ctl, 0x200u) || !Memory::Contains(prevBall, 12u) || !Memory::Contains(curBall, 12u)) {
        return 0;
    }
    const detail::Vec3 bp = PngReadVec3(prevBall), bc = PngReadVec3(curBall);
    const detail::Vec3 pp = PngReadVec3(ctl + 0x138u), pc = PngReadVec3(ctl + 0xFCu);
    const detail::Vec3 axp[3] = {PngReadVec3(ctl + 0x144u), PngReadVec3(ctl + 0x150u), PngReadVec3(ctl + 0x15Cu)};
    const detail::Vec3 axc[3] = {PngReadVec3(ctl + 0x108u), PngReadVec3(ctl + 0x114u), PngReadVec3(ctl + 0x120u)};
    const auto lerp = [](const detail::Vec3& a, const detail::Vec3& b, float t) {
        return detail::Vec3{a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t};
    };
    const auto dot = [](const detail::Vec3& a, const detail::Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; };
    const auto normalAt = [&](float t) {
        detail::Vec3 ax[3];
        for (int i = 0; i < 3; ++i) {
            ax[i] = lerp(axp[i], axc[i], t);
        }
        detail::Vec3 n{ax[0].x * faceN.x + ax[1].x * faceN.y + ax[2].x * faceN.z,
                       ax[0].y * faceN.x + ax[1].y * faceN.y + ax[2].y * faceN.z,
                       ax[0].z * faceN.x + ax[1].z * faceN.y + ax[2].z * faceN.z};
        if (!detail::Normalize(n)) {
            n = {0.0f, 0.0f, 1.0f};
        }
        return n;
    };
    // Sizes: the game's ball is 0.80 u across; the drawn blade kPngPaddleFaceM across. User, run
    // base_1797536017 (contacts at r 0.91 and 1.25 of 1.25 only): "Make it a little stabler and with a larger
    // hitbox. WSR table tennis isnt normally that difficult to hit the ball". The contact disc now adds the
    // ball radius and 13 cm to the blade's radius (about 26 cm in all), and the face counts within the ball
    // radius plus 7 cm on either side, so a ball that only grazes past near the face still counts.
    const float ballR = 0.40f;
    // Run base_1797538882 (user: "Sometimes hits dont register"): balls passed 2.2-3.2 u off the blade centre
    // (about 30-40 cm), so 18 cm is added now (was 13), and the face slab is 10 cm (was 7).
    const float hitR = 0.5f * kPngPaddleFaceM * upm + ballR + 0.18f * upm;
    const float slab = ballR + 0.10f * upm;
    float missR = 1e9f, missD = 0.0f;  // closest in-plane approach while within the slab (miss log)
    constexpr int kSteps = 16;
    float dPrev = dot(detail::Vec3{bp.x - pp.x, bp.y - pp.y, bp.z - pp.z}, normalAt(0.0f));
    for (int k = 1; k <= kSteps; ++k) {
        const float t = static_cast<float>(k) / kSteps;
        const detail::Vec3 b = lerp(bp, bc, t), p = lerp(pp, pc, t), n = normalAt(t);
        const float d = dot(detail::Vec3{b.x - p.x, b.y - p.y, b.z - p.z}, n);
        const bool crossed = (dPrev > 0.0f) != (d > 0.0f);
        const bool closing = std::fabs(d) <= slab && std::fabs(d) < std::fabs(dPrev);  // closing in on the face
        if (crossed || closing) {
            const float s = crossed ? dPrev / (dPrev - d) : 1.0f;
            const float tc = (static_cast<float>(k - 1) + s) / kSteps;
            const detail::Vec3 bt = lerp(bp, bc, tc), ptc = lerp(pp, pc, tc), nt = normalAt(tc);
            const detail::Vec3 q{bt.x - ptc.x, bt.y - ptc.y, bt.z - ptc.z};
            const float qd = dot(q, nt);
            const detail::Vec3 inPlane{q.x - qd * nt.x, q.y - qd * nt.y, q.z - qd * nt.z};
            const float r = std::sqrt(dot(inPlane, inPlane));
            if (r <= hitR) {
                const float side = dPrev >= 0.0f ? 1.0f : -1.0f;  // the side the ball came from
                const detail::Vec3 ns{nt.x * side, nt.y * side, nt.z * side};
                const detail::Vec3 contact{ptc.x + inPlane.x + ns.x * ballR, ptc.y + inPlane.y + ns.y * ballR,
                                           ptc.z + inPlane.z + ns.z * ballR};
                // Vanilla WSR: a detected swing whose timing the game judges good (0x80465DD8 → 0x80466C20 nonzero)
                // sets the swing state +0x190 = 1 and the game plays its full shot (0x80467350). A contact with
                // the paddle moving (or the game's hit swing already set) gets that hit-swing state, written as
                // the game's hit branch 0x80465FBC writes it (PngWriteHitSwing); a still paddle blocks (2).
                // Run base_1797537734 ran the game's own swing start 0x80465DD8 at each contact instead; the user:
                // "This new hit code is awful ... go back to old code", so this is the run-base_1797536760 code.
                const uint32_t gameSwing = Memory::Read32(ctl + 0x190u);
                const float pSpeed =
                    std::sqrt((pc.x - pp.x) * (pc.x - pp.x) + (pc.y - pp.y) * (pc.y - pp.y) + (pc.z - pp.z) * (pc.z - pp.z)) *
                    60.0f / upm;  // m/s, one guest frame
                // A serve (player +0x18 == 0, the serve path of 0x8045E718) is always a swing: a block on the
                // tossed ball only dropped it (user, run base_1797538882: serves "go backwards with minimal velocity").
                const uint32_t plr = Memory::Read32(ctl + 8u);
                const bool serving = plr != 0u && Memory::Contains(plr, 0x20u) && Memory::Read32(plr + 0x18u) == 0u;
                const bool swing = gameSwing == 1u || pSpeed >= kPngSwingSpeedMps || serving;
                if (swing && gameSwing != 1u) {
                    float s188 = 0.0f, s184 = 0.0f;
                    const bool ringOk = PngWriteHitSwing(ctl, s188, s184);
                    std::lock_guard<std::mutex> lock(g_policy_mutex);
                    if (g_png.swingLogs < 60u) {
                        ++g_png.swingLogs;
                        std::fprintf(stderr,
                                     "[wsr-vr] png paddle swing f=%llu speed=%.2f m/s game swing=%u type=%u amounts=(%.2f,%.2f,%.2f)%s\n",
                                     static_cast<unsigned long long>(frame), pSpeed, gameSwing, Memory::Read32(ctl + 0x168u),
                                     s188, s184, Memory::ReadFloat32(ctl + 0xACu), ringOk ? "" : " (history pointer out of range)");
                    }
                }
                {
                    std::lock_guard<std::mutex> lock(g_policy_mutex);
                    if (isOppCtl) {
                        g_png.oppHitFaceN = ns;
                        g_png.oppHitFaceFrame = frame;
                        g_png.oppHitFaceSwing = swing;
                        g_png.oppHitSpeedMps = pSpeed;
                    } else {
                        g_png.hitFaceN = ns;
                        g_png.hitFaceFrame = frame;
                        g_png.hitFaceSwing = swing;
                        g_png.hitSpeedMps = pSpeed;
                    }
                }
                if (!isOppCtl) {
                    // Safe VR hit-stop feel: crisp local right-hand haptic pulse scaled by contact speed.
                    const float amp = swing ? (0.35f + 0.50f * std::clamp(pSpeed / 6.0f, 0.0f, 1.0f)) : 0.22f;
                    const int64_t durNs = swing
                        ? static_cast<int64_t>((20.0f + 20.0f * std::clamp(pSpeed / 6.0f, 0.0f, 1.0f)) * 1.0e6f)
                        : 12'000'000LL;
                    OpenXRQueueWiiRemoteHitPulse(1u, amp, durNs);
                }
                PngWriteVec3(outContact, contact);
                PngWriteVec3(outNormal, gameSwing == 1u ? PngReadVec3(ctl + 0x1CCu) : ns);
                PngWriteVec3(outRacketPos, ptc);
                for (int i = 0; i < 3; ++i) {
                    PngWriteVec3(outFrame + 12u * static_cast<uint32_t>(i), lerp(axp[i], axc[i], tc));
                }
                std::lock_guard<std::mutex> lock(g_policy_mutex);
                if (g_png.testLogs < 60u) {
                    ++g_png.testLogs;
                    std::fprintf(stderr,
                                 "[wsr-vr] png paddle contact f=%llu t=%.2f r=%.2f/%.2f d=%.2f->%.2f %s -> %s ball=(%.2f,%.2f,%.2f) "
                                 "blade=(%.2f,%.2f,%.2f)\n",
                                 static_cast<unsigned long long>(frame), tc, r, hitR, dPrev, d, crossed ? "crossed" : "near",
                                 swing ? "1 (game swing shot)" : "2 (block bounce, paddle still)", contact.x, contact.y, contact.z, ptc.x,
                                 ptc.y, ptc.z);
                }
                return swing ? 1 : 2;
            }
            if (crossed) {
                // Passed the face's plane outside the blade: a miss on this side; keep testing from here.
                std::lock_guard<std::mutex> lock(g_policy_mutex);
                if (g_png.testLogs < 60u && r < hitR + 2.0f * upm * 0.1f) {
                    ++g_png.testLogs;
                    std::fprintf(stderr, "[wsr-vr] png paddle near miss f=%llu r=%.2f/%.2f swing=%u\n",
                                 static_cast<unsigned long long>(frame), r, hitR, Memory::Read32(ctl + 0x190u));
                }
            }
        }
        {
            const detail::Vec3 q{b.x - p.x, b.y - p.y, b.z - p.z};
            const detail::Vec3 inPlane{q.x - d * n.x, q.y - d * n.y, q.z - d * n.z};
            const float r = std::sqrt(dot(inPlane, inPlane));
            if (std::fabs(d) <= 3.0f * slab && r < missR) {
                missR = r;
                missD = d;
            }
        }
        dPrev = d;
    }
    if (missR < 2.0f * hitR) {
        std::lock_guard<std::mutex> lock(g_policy_mutex);
        if (g_png.missLogs < 80u) {
            ++g_png.missLogs;
            std::fprintf(stderr, "[wsr-vr] png paddle miss f=%llu closest r=%.2f/%.2f at d=%.2f (slab %.2f) swing=%u\n",
                         static_cast<unsigned long long>(frame), missR, hitR, missD, slab, Memory::Read32(ctl + 0x190u));
        }
    }
    return 0;
}

// Table Tennis shot guidance. The ball step 0x8046BB54 (main.dol) per time step h (= ball +0x21C x +0x220):
// v and spin (+0x44) x 0.9986^h (sda2 0x1088), vy += -0.00221181 h (sda2 0x108C), v += (spin x v) 1e-4 h
// (sda2 0x1090, PSVECCrossProduct 0x8003F820), then the position moves by v h. Table at the origin, top y 0,
// 32.80 x 18.31 u, net top y 1.873, ball radius 0.40 u. The table bounce is 0x8046B550 with restitution 0.82
// (sda2 0x1094) and friction 0.2 (sda2 0x1098), called from the ball step at 0x8046BD94; the guidance models it
// as vy' = -0.82 vy and the horizontal speed reduced by up to 0.2 x 1.82 x |vy| (spin coupling left out).
constexpr float kPngBallDrag = 0.9986f;
constexpr float kPngBallGravity = -0.00221181f;
constexpr float kPngBallMagnus = 0.0001f;
constexpr float kPngBallRadius = 0.40f;
constexpr float kPngNetTopY = 1.873f;
constexpr float kPngTableRestitution = 0.82f;
constexpr float kPngTableFriction = 0.2f;
// Run base_1797538882 (user: "its still way too easy to hit it off the table. Add more table guidence"):
// wider margins (were 1.6 / 3.5 u), and every landing is also pulled kPngGuideCenterPull of the way toward
// the middle of the far half.
constexpr float kPngGuideEdgeMargin = 2.6f;   // landing kept this far inside the side lines
constexpr float kPngGuideEndMargin = 3.2f;    // and the end line
// User 2026-12-17: "Get rid of some of the stabilization so that the paddle orientation actually directs the
// ball like in vanilla WSR". The player's swing shots now leave along the paddle face's horizontal heading
// (PngGuideShot faceDir), are not pulled toward the middle, and are only kept this far inside the table.
constexpr float kPngGuideFaceEdgeMargin = 0.9f;
constexpr float kPngGuideFaceEndMargin = 1.2f;
// Face aiming (no landing correction): yaw gain and limit, and how much the face tilt adds to the vertical speed
// (per unit of horizontal speed, times the normal's y component).
// User (2026-12-17): "Sometimes balls go at angles that are not normal to the paddle": no yaw amplification, and the
// landing assist below keeps the face heading (it changes only the horizontal speed and the lift).
constexpr float kPngFaceYawGain = 0.5f;  // share of the face's yaw in the heading (the rest: the game's swing)
// User (2026-12-17): "Add a little more stabilization": this share of the full landing correction (table margins
// 0.9 / 1.2 / 2 u, no centre pull, net lift) is applied to face-aimed shots.
constexpr float kPngFaceAssist = 0.6f;  // user: "Make it a little easier" (was 0.4)
constexpr float kPngFaceYawMax = 1.2f;  // ~69 degrees
// Horizontal speed scale of a face-aimed shot from the paddle speed (m/s) at contact: 0.75 at a 0.6 m/s tap,
// 1.0 at about 3.5 m/s, capped at 1.15.
constexpr float kPngSpeedScaleBase = 0.70f;
constexpr float kPngSpeedScalePerMps = 0.086f;
constexpr float kPngSpeedScaleMin = 0.70f;
constexpr float kPngSpeedScaleMax = 1.15f;
constexpr float kPngGuideNetMargin = 4.0f;    // and at least this far past the net
constexpr float kPngGuideNetClear = 0.35f;    // ball bottom above the net top when crossing
constexpr float kPngGuideMinForward = 0.70f;  // forward share of the horizontal speed at least this
constexpr float kPngGuideCenterPull = 0.30f;

struct PngFlight {
    bool landed = false;     // the (last) landing below was reached
    bool netOk = false;
    float netClr = -100.0f;  // ball bottom above the net top when crossing the net plane
    bool bounced = false;    // serve: the first bounce happened on our half
    float b1X = 0.0f, b1Z = 0.0f;  // serve: first bounce
    float landX = 0.0f;
    float landZ = 0.0f;
    float time = 0.0f;       // to the first landing (returns) or the first bounce (serves)
    float time2 = 0.0f;      // serve: first bounce to the landing
};

// Flies the ball (fwd = +1 toward +z) until it comes down to the table top height (a serve bounces once on
// our half first) or falls below the floor.
PngFlight PngSimulateFlight(detail::Vec3 p, detail::Vec3 v, detail::Vec3 w, float fwd, bool serve) noexcept {
    PngFlight out{};
    constexpr float h = 0.5f;
    const float decay = std::pow(kPngBallDrag, h);
    bool crossed = (p.z * fwd) > 0.0f;
    out.netOk = crossed;
    float t = 0.0f;
    for (int i = 0; i < 9000; ++i) {
        v.x *= decay; v.y *= decay; v.z *= decay;
        w.x *= decay; w.y *= decay; w.z *= decay;
        v.y += kPngBallGravity * h;
        const detail::Vec3 c{w.y * v.z - w.z * v.y, w.z * v.x - w.x * v.z, w.x * v.y - w.y * v.x};
        v.x += c.x * kPngBallMagnus * h; v.y += c.y * kPngBallMagnus * h; v.z += c.z * kPngBallMagnus * h;
        const detail::Vec3 prev = p;
        p.x += v.x * h; p.y += v.y * h; p.z += v.z * h;
        t += h;
        if (!crossed && (p.z * fwd) > 0.0f) {
            const float s = (prev.z * fwd) / ((prev.z - p.z) * fwd);
            const float yAt = prev.y + (p.y - prev.y) * s;
            crossed = true;
            out.netClr = yAt - kPngBallRadius - kPngNetTopY;
            out.netOk = out.netClr >= kPngGuideNetClear;
        }
        if (v.y < 0.0f && p.y <= kPngBallRadius) {
            if (serve && !out.bounced && (p.z * fwd) < 0.0f && std::fabs(p.x) <= kPngTableHalfWidth &&
                std::fabs(p.z) <= kPngTableHalfLen) {
                out.bounced = true;
                out.b1X = p.x;
                out.b1Z = p.z;
                out.time = t;
                t = 0.0f;
                const float vn = -v.y;
                v.y = vn * kPngTableRestitution;
                p.y = kPngBallRadius;
                const float vt = std::sqrt(v.x * v.x + v.z * v.z);
                if (vt > 1e-6f) {
                    const float k = std::max(0.0f, vt - kPngTableFriction * (1.0f + kPngTableRestitution) * vn) / vt;
                    v.x *= k;
                    v.z *= k;
                }
                continue;
            }
            out.landed = true;
            out.landX = p.x;
            out.landZ = p.z;
            if (serve && out.bounced) {
                out.time2 = t;
            } else {
                out.time = t;
            }
            return out;
        }
        if (p.y < -8.0f) {
            break;
        }
    }
    return out;
}

// After a guided shot: where the ball really bounces (checked once per guest frame from the racket update).
struct PngGuideCheck {
    uint32_t ball = 0u;
    int bounces = 0;
    int frames = 0;
    float prevVy = 0.0f;
    float predX[2] = {0.0f, 0.0f};
    float predZ[2] = {0.0f, 0.0f};
    int predCount = 0;
};
PngGuideCheck g_pngGuideCheck;  // guest thread only
uint32_t g_pngGuideCheckLogs = 0u;

void PngGuideCheckTick() noexcept {
    PngGuideCheck& c = g_pngGuideCheck;
    if (c.ball == 0u || !Memory::Contains(c.ball, 0x20u)) {
        return;
    }
    const detail::Vec3 p = PngReadVec3(c.ball + 8u);
    const detail::Vec3 v = PngReadVec3(c.ball + 0x14u);
    ++c.frames;
    if (c.frames > 1 && c.prevVy < 0.0f && v.y > 0.0f && p.y < 3.0f) {
        const int i = c.bounces++;
        if (g_pngGuideCheckLogs < 240u) {
            ++g_pngGuideCheckLogs;
            const bool has = i < c.predCount;
            std::fprintf(stderr, "[wsr-vr] png guide check bounce %d at (%.2f,%.2f,%.2f) predicted %s(%.2f,%.2f)%s\n", i + 1,
                         p.x, p.y, p.z, has ? "" : "-", has ? c.predX[i] : 0.0f, has ? c.predZ[i] : 0.0f,
                         (std::fabs(p.x) <= kPngTableHalfWidth && std::fabs(p.z) <= kPngTableHalfLen) ? " ON TABLE" : " OFF TABLE");
        }
    }
    c.prevVy = v.y;
    if (c.bounces >= c.predCount + 1 || c.frames > 240) {
        c.ball = 0u;
    }
}

// Returns true when the velocity was changed. Logs `png guide`.
// cpu: the opponent's return, aimed so the ball comes to (aimX, aimZ), the player's paddle (run base_1797539886,
// user: "you end up needing a very large playspace for roomscale").
bool PngGuideShot(uint32_t ball, uint32_t velAddr, uint32_t spinAddr, bool serve, bool cpu = false, float aimX = 0.0f,
                  float aimZ = 0.0f, const detail::Vec3* faceDir = nullptr, float paddleMps = -1.0f) noexcept {
    if (ball == 0u || !Memory::Contains(ball, 0x20u) || !Memory::Contains(velAddr, 12u) ||
        !Memory::Contains(spinAddr, 12u)) {
        return false;
    }
    const detail::Vec3 p = PngReadVec3(ball + 8u);
    const detail::Vec3 w = PngReadVec3(spinAddr);
    const detail::Vec3 v0 = PngReadVec3(velAddr);
    if (!std::isfinite(v0.x) || !std::isfinite(v0.y) || !std::isfinite(v0.z) || !std::isfinite(w.x) ||
        !std::isfinite(w.y) || !std::isfinite(w.z)) {
        return false;
    }
    const float fwd = p.z < 0.0f ? 1.0f : -1.0f;
    detail::Vec3 v = v0;
    float hSpeed = std::sqrt(v.x * v.x + v.z * v.z);
    float speed = std::sqrt(hSpeed * hSpeed + v.y * v.y);
    // A serve touched with the back of the paddle or barely moving: give it a plain serve speed (the game's
    // serves leave at about 0.25 u per step, run base_1797538882) toward the far end.
    if (serve && (speed < 0.12f || v.z * fwd < 0.0f)) {
        v = {0.0f, 0.02f, 0.25f * fwd};
        hSpeed = 0.25f;
        speed = std::sqrt(hSpeed * hSpeed + v.y * v.y);
    }
    if (speed < 1e-4f) {
        return false;
    }
    // 0. The paddle aims: the horizontal heading comes from the face normal (world frame), the game's
    //    horizontal speed and vertical speed are kept.
    bool faced = false;
    if (faceDir != nullptr && !serve && hSpeed > 1e-4f) {
        float fx = faceDir->x, fz = faceDir->z;
        const float fl = std::sqrt(fx * fx + fz * fz);
        if (fl > 0.2f) {
            // User (2026-12-17, run base_1797554062: "Paddle still has too much stabilization. It should be possible
            // to get an out of bounds and the angle of paddle should impact more"): the face's yaw from straight
            // ahead is amplified, and its tilt raises (open face) or lowers (closed face) the shot.
            // Run base_1797555579 (user: "It's still too easy to hit out of bounds"): the face at contact was 30-45
            // degrees off straight while the game's swing heading was ~8, and all 5 face shots landed wide. A real
            // ball leaves between the face normal and the stroke, so the heading is a mix of the two.
            const float faceYaw = std::atan2(fx, fz * fwd);
            const float gameYaw = std::atan2(v.x, v.z * fwd);
            const float yaw = kPngFaceYawGain * faceYaw + (1.0f - kPngFaceYawGain) * gameYaw;
            const float amp = std::clamp(yaw, -kPngFaceYawMax, kPngFaceYawMax);
            // Run base_1797555962 (user: "ball speed is too high ... Minimum hit hits the very back of table"): the
            // game's own shots landed ~6 u deep at about the same speed for 0.9 and 5.8 m/s swings, and the face
            // tilt term (the face sits tilted up) added ~0.06 lift to every shot, sending them 14-17 u deep. No
            // tilt term now; the horizontal speed follows the paddle speed instead.
            if (paddleMps >= 0.0f) {
                hSpeed *= std::clamp(kPngSpeedScaleBase + kPngSpeedScalePerMps * paddleMps, kPngSpeedScaleMin,
                                     kPngSpeedScaleMax);
            }
            v.x = std::sin(amp) * hSpeed;
            v.z = fwd * std::cos(amp) * hSpeed;
            faced = true;
        }
    }
    // 1. Never backwards: at least kPngGuideMinForward of the horizontal speed goes toward the far half.
    bool turned = false;
    const float minFwd = kPngGuideMinForward * std::max(hSpeed, 0.35f * speed);
    if (!faced && v.z * fwd < minFwd) {  // (face-aimed shots are already forward: |amp| <= kPngFaceYawMax)
        const float side = std::clamp(v.x, -0.5f * minFwd, 0.5f * minFwd);
        v.z = fwd * std::max(std::fabs(v.z), minFwd);
        v.x = side;
        turned = true;
    }
    const PngFlight before = PngSimulateFlight(p, v0, w, fwd, serve);
    // 2. Land on the far half: aim the landing point (clamped inside the margins and pulled toward the middle
    //    of the far half), and lift over the net. A serve first bounces on our half (aimed at its middle third).
    const float xLim = kPngTableHalfWidth - (faced ? kPngGuideFaceEdgeMargin : kPngGuideEdgeMargin);
    const float zNear = faced ? 2.0f : kPngGuideNetMargin;
    const float zFar = kPngTableHalfLen - (faced ? kPngGuideFaceEndMargin : kPngGuideEndMargin);
    const float zMid = 0.5f * (zNear + zFar);
    PngFlight f = PngSimulateFlight(p, v, w, fwd, serve);
    float goalX = 0.0f, goalD = zMid;  // fixed after the first usable landing
    bool goalSet = false;
    int iters = 0;
    // Swing shots aimed by the face get only part of the landing correction (kPngFaceAssist, applied after the
    // loop): wild shots still go long, wide or into the net, near misses are pulled onto the table.
    const detail::Vec3 vFace = v;
    for (; iters < 24; ++iters) {
        const float depth = f.landZ * fwd;
        if (serve && !f.bounced) {
            // Never reached our half (or went long at once): steer the first bounce toward our half's middle.
            const float tgtD = -0.5f * kPngTableHalfLen;
            if (!f.landed || f.time < 1.0f) {
                v.y += 0.01f;
            } else {
                v.x += (std::clamp(f.landX, -xLim, xLim) - f.landX) / f.time;
                v.z += (fwd * tgtD - f.landZ) / f.time;
                if (depth > 0.0f) {
                    v.y -= 0.01f;  // too long: aim down
                }
            }
            f = PngSimulateFlight(p, v, w, fwd, serve);
            continue;
        }
        if (f.landed && !goalSet && f.netOk && depth > 0.0f) {
            goalX = std::clamp(f.landX, -xLim, xLim);
            goalD = std::clamp(depth, zNear, zFar);
            if (!faced) {
                goalX += (0.0f - goalX) * kPngGuideCenterPull;
                goalD += (zMid - goalD) * kPngGuideCenterPull;
            }
            if (cpu) {
                // Bounce in the middle third of our half, on the straight line (in plan) from the hit point to
                // the paddle, so the ball rises to the paddle's side position.
                goalD = std::clamp(depth, zMid - 2.5f, zMid + 2.0f);
                const float zl = fwd * goalD;
                if (std::fabs(aimZ - p.z) > 4.0f) {
                    goalX = std::clamp(p.x + (aimX - p.x) * (zl - p.z) / (aimZ - p.z), -xLim, xLim);
                }
            }
            goalSet = true;
        }
        const bool inX = std::fabs(f.landX - goalX) <= 0.5f;
        const bool inZ = std::fabs(depth - goalD) <= 0.6f;
        if (f.landed && f.netOk && goalSet && inX && inZ) {
            break;
        }
        if (!f.landed || (serve ? f.time2 : f.time) < 1.0f) {
            v.y += 0.02f * speed + 0.01f;  // dropping into the floor at once: lift
            f = PngSimulateFlight(p, v, w, fwd, serve);
            continue;
        }
        if (!f.netOk || depth < 0.0f) {
            // Into the net or short: more lift (returns) or a deeper first bounce (serves), and push it deeper.
            if (serve) {
                v.z += fwd * 0.012f;
                v.y += 0.004f;
            } else {
                v.y += 0.04f * speed + 0.01f;
                v.z += fwd * (zNear + 2.0f - depth) / f.time * 0.5f;
            }
            f = PngSimulateFlight(p, v, w, fwd, serve);
            continue;
        }
        if (!goalSet) {
            goalSet = true;  // landed past the net but the net check failed before: use the defaults
        }
        if (serve) {
            // Over the whole flight; the bounce keeps most of the horizontal speed.
            const float tt = f.time + f.time2;
            v.x += (goalX - f.landX) / tt;
            v.z += (fwd * goalD - f.landZ) / tt;
        } else {
            v.x += (goalX - f.landX) / f.time;
            v.z += (fwd * goalD - f.landZ) / f.time;
        }
        f = PngSimulateFlight(p, v, w, fwd, serve);
        if (!f.netOk && !serve) {
            v.y += 0.03f * speed + 0.01f;
            f = PngSimulateFlight(p, v, w, fwd, serve);
        }
    }
    if (faced) {
        // The loop moves the sideways aim only for shots landing wide (goalX is the landing clamped to the table,
        // no centre pull), so in-bounds shots keep their heading. Net misses get more help than long/wide ones
        // (user: "it's too easy and common to hit the net"): if the partial correction still leaves the ball in
        // the net or short of it, step the assist up to the full correction.
        const detail::Vec3 vFull = v;
        const float assists[] = {kPngFaceAssist, 0.8f, 1.0f};
        for (const float a : assists) {
            v = detail::Vec3{vFace.x + (vFull.x - vFace.x) * a, vFace.y + (vFull.y - vFace.y) * a,
                             vFace.z + (vFull.z - vFace.z) * a};
            f = PngSimulateFlight(p, v, w, fwd, serve);
            if (serve || (f.netOk && f.landZ * fwd > 0.0f)) {
                break;
            }
        }
    }
    // Serve fallback (2026-12-30): a low contact (ball met near the table top after the toss, e.g. y ~ 1.3 u)
    // leaves the iterative loop with a serve that clips the net (measured live: predicted netOk=0 after all 24
    // iterations, actual ball bounced twice on our own half -> fault). The iterative lift is too fine for that
    // geometry, so when the tuned serve is not a legal one, scan (vy, vz) for a serve that bounces on our half,
    // clears the net and lands on the far half, steering vx to the middle.
    bool serveSearch = false;
    // A measured serve (run 2026-12-30 20:47) that the simulator accepted with only 0.46 u of net clearance
    // touched the net in the match (let: 0-0, replay). Prefer serves that clear the net by at least 0.70 u.
    constexpr float kServeNetClr = 0.70f;
    const bool serveLegal = f.bounced && f.netOk && f.landed && f.landZ * fwd > 0.6f &&
                            std::fabs(f.landX) <= kPngTableHalfWidth - 1.0f &&
                            std::fabs(f.landZ) <= kPngTableHalfLen - 1.0f;
    if (serve && !(serveLegal && f.netClr >= kServeNetClr)) {
        constexpr float kServeGoalD = 0.5f * (kPngGuideNetMargin + (kPngTableHalfLen - kPngGuideEndMargin));
        float bestErr = 1e9f;
        detail::Vec3 bestV = v;
        PngFlight bestF = f;
        bool found = false;
        // Pass 0 wants the safer net clearance; pass 1 falls back to any serve the simulator accepts.
        for (int pass = 0; pass < 2 && !found; ++pass) {
            for (int vyi = 2; vyi <= 30; ++vyi) {
                const float vy = static_cast<float>(vyi) * 0.01f;
                for (int vzi = 2; vzi <= 45; ++vzi) {
                    const float vz = static_cast<float>(vzi) * 0.01f * fwd;
                    float tvx = 0.0f;
                    for (int k = 0; k < 3; ++k) {
                        const PngFlight t = PngSimulateFlight(p, detail::Vec3{tvx, vy, vz}, w, fwd, true);
                        if (!(t.bounced && t.netOk && t.landed && t.landZ * fwd > 0.6f &&
                              std::fabs(t.landX) <= kPngTableHalfWidth - 1.0f &&
                              std::fabs(t.landZ) <= kPngTableHalfLen - 1.0f &&
                              (pass != 0 || t.netClr >= kServeNetClr))) {
                            break;
                        }
                        const float b1 = t.b1Z * fwd;
                        const float err = std::fabs(t.landZ * fwd - kServeGoalD) + 1.5f * std::fabs(t.landX) +
                                          ((b1 > -(kPngTableHalfLen - 1.5f) && b1 < -1.0f) ? 0.0f : 6.0f);
                        if (err < bestErr) {
                            bestErr = err;
                            bestV = detail::Vec3{tvx, vy, vz};
                            bestF = t;
                            found = true;
                        }
                        const float tt = t.time + t.time2;
                        if (tt <= 1e-4f) {
                            break;
                        }
                        const float dvx = (0.0f - t.landX) / tt;
                        if (std::fabs(dvx) < 0.01f) {
                            break;
                        }
                        tvx += dvx;
                    }
                }
            }
        }
        if (found) {
            v = bestV;
            f = bestF;
            serveSearch = true;
        }
    }
    const bool changed = v.x != v0.x || v.y != v0.y || v.z != v0.z;
    if (changed) {
        Memory::WriteFloat32(velAddr, v.x);
        Memory::WriteFloat32(velAddr + 4u, v.y);
        Memory::WriteFloat32(velAddr + 8u, v.z);
    }
    PngGuideCheck& c = g_pngGuideCheck;
    c = PngGuideCheck{};
    c.ball = ball;
    if (serve && f.bounced) {
        c.predX[c.predCount] = f.b1X;
        c.predZ[c.predCount++] = f.b1Z;
    }
    if (f.landed) {
        c.predX[c.predCount] = f.landX;
        c.predZ[c.predCount++] = f.landZ;
    }
    static uint32_t s_logs = 0;
    if (s_logs < 160u) {
        ++s_logs;
        const float dtStep = Memory::Contains(ball + 0x21Cu, 8u)
                                 ? Memory::ReadFloat32(ball + 0x21Cu) * Memory::ReadFloat32(ball + 0x220u)
                                 : 0.0f;
        std::fprintf(stderr,
                     "[wsr-vr] png guide%s pos=(%.2f,%.2f,%.2f) v=(%.3f,%.3f,%.3f)->(%.3f,%.3f,%.3f) spin=(%.2f,%.2f,%.2f) "
                     "land %s(%.2f,%.2f)%s -> %s(%.2f,%.2f)%s bounce1=(%.2f,%.2f)%s iters=%d step=%.3f clr=%.2f%s\n",
                     serve ? " SERVE" : (cpu ? " CPU" : ""), p.x, p.y, p.z, v0.x, v0.y, v0.z, v.x, v.y, v.z, w.x, w.y, w.z,
                     before.landed ? "" : "none ", before.landX, before.landZ, before.netOk ? "" : " NET",
                     f.landed ? "" : "none ", f.landX, f.landZ, f.netOk ? "" : " NET", f.b1X, f.b1Z,
                     turned ? " TURNED (was backwards)" : (faced ? " FACE-AIMED" : ""), iters, dtStep, f.netClr,
                     serveSearch ? " (serve search)" : "");
    }
    return changed;
}

// Table Tennis: the player hit 0x8045E718 (player r3, ball r4, velocity r5, spin r6) is about to run (wrapper in
// wsr_vr_culling.cpp). Our paddle's returns and serves get the shot guidance.
void WsrVRPngPlayerHit(uint32_t player, uint32_t ball, uint32_t vel, uint32_t spin) noexcept {
    if (g_wsrSceneId.load(std::memory_order_acquire) != 11) {
        return;
    }
    uint32_t ctl = 0u;
    uint32_t oppCtl = 0u;
    {
        std::lock_guard<std::mutex> lock(g_policy_mutex);
        ctl = g_png.racketCtl;
        oppCtl = g_png.oppRacketCtl;
    }
    const bool net2p = PngNet2pActive();
    const bool localFp = g_pngFirstPerson.load(std::memory_order_acquire);
    if (Memory::Contains(player, 0x90u) && (localFp || net2p)) {
        bool guided = false;
        const uint64_t nowFrame = PngActiveFrame();
        if (localFp && ctl != 0u && Memory::Contains(ctl, 0x200u) && Memory::Read32(ctl + 8u) == player) {
            // player +0x18 == 0: the serve path 0x80469FFC (the ball must bounce on our half first).
            detail::Vec3 face{};
            bool haveFace = false;
            float paddleMps = -1.0f;
            {
                std::lock_guard<std::mutex> lock(g_policy_mutex);
                // Taken in the hit test of this or the previous guest frame; only for swing shots (a still-paddle
                // block keeps the game's own bounce off the face).
                haveFace = g_png.hitFaceFrame != 0u && nowFrame - g_png.hitFaceFrame <= 1u &&
                           g_png.hitFaceSwing;
                face = g_png.hitFaceN;
                paddleMps = g_png.hitSpeedMps;
            }
            const bool mirrorMe = Memory::Contains(player, 0x30u) && Memory::Read32(player + 0x28u) != 0u;
            const detail::Vec3 faceW = PngMirror(mirrorMe, face);
            guided = PngGuideShot(ball, vel, spin, Memory::Read32(player + 0x18u) == 0u, false, 0.0f, 0.0f,
                                  haveFace ? &faceW : nullptr, paddleMps);
        } else if (net2p && oppCtl != 0u && Memory::Contains(oppCtl, 0x200u) &&
                   Memory::Read32(oppCtl + 8u) == player) {
            // Netplay 2P remote human: runs on BOTH VR and non-VR peers so a VR opponent's hit gets
            // the exact same shot guidance and hitCtl +0x204 clear on every instance.
            detail::Vec3 face{};
            bool haveFace = false;
            float paddleMps = -1.0f;
            {
                std::lock_guard<std::mutex> lock(g_policy_mutex);
                haveFace = g_png.oppHitFaceFrame != 0u && nowFrame - g_png.oppHitFaceFrame <= 1u &&
                           g_png.oppHitFaceSwing;
                face = g_png.oppHitFaceN;
                paddleMps = g_png.oppHitSpeedMps;
            }
            const bool mirrorMe = Memory::Contains(player, 0x30u) && Memory::Read32(player + 0x28u) != 0u;
            const detail::Vec3 faceW = PngMirror(mirrorMe, face);
            guided = PngGuideShot(ball, vel, spin, Memory::Read32(player + 0x18u) == 0u, false, 0.0f, 0.0f,
                                  haveFace ? &faceW : nullptr, paddleMps);
        } else if (net2p && ctl != 0u && Memory::Contains(ctl, 0x200u) && Memory::Read32(ctl + 8u) == player) {
            // Netplay 2P, non-VR peer's own player controller (the desktop client's P2 driven by the harness
            // paddle): same guidance as the remote-human branch so both instances compute the identical shot.
            detail::Vec3 face{};
            bool haveFace = false;
            float paddleMps = -1.0f;
            {
                std::lock_guard<std::mutex> lock(g_policy_mutex);
                haveFace = g_png.oppHitFaceFrame != 0u && nowFrame - g_png.oppHitFaceFrame <= 1u &&
                           g_png.oppHitFaceSwing;
                face = g_png.oppHitFaceN;
                paddleMps = g_png.oppHitSpeedMps;
            }
            const bool mirrorMe = Memory::Contains(player, 0x30u) && Memory::Read32(player + 0x28u) != 0u;
            const detail::Vec3 faceW = PngMirror(mirrorMe, face);
            guided = PngGuideShot(ball, vel, spin, Memory::Read32(player + 0x18u) == 0u, false, 0.0f, 0.0f,
                                  haveFace ? &faceW : nullptr, paddleMps);
        } else if (localFp && ctl != 0u && Memory::Contains(ctl, 0x200u) && Memory::Read32(player + 0x18u) != 0u) {
            // The opponent's return: aimed at the player's paddle (ctl +0xFC, the player's frame; x and z
            // negated when the player's +0x28 is set, as 0x8045EAA8).
            const uint32_t me = Memory::Read32(ctl + 8u);
            const bool mirror = me != 0u && Memory::Contains(me, 0x30u) && Memory::Read32(me + 0x28u) != 0u;
            const detail::Vec3 pad = PngMirror(mirror, PngReadVec3(ctl + 0xFCu));
            guided = PngGuideShot(ball, vel, spin, false, true, pad.x, pad.z);
        }
        // After a shot 0x80468730 re-runs the hitter's shot 0x80467350 and re-sets the ball (0x8046A198) every
        // frame while ctl +0x204 (30 at the hit, 0x80468910) counts down and the ball is still on the hitter's
        // half (0x80468A84..0x80468B28), which replaced the guided velocity (run base_1797539886: sideways
        // shots bounced where the game's own shot was aimed). The hitter's controller is player +0x88 (read
        // as such by 0x8045E718); its counter is cleared after a guided shot.
        const uint32_t hitCtl = Memory::Read32(player + 0x88u);
        if (guided && hitCtl != 0u && Memory::Contains(hitCtl + 0x204u, 8u) && Memory::Read32(hitCtl + 8u) == player) {
            Memory::Write32(hitCtl + 0x204u, 0u);
        }
    }
    static uint32_t s_logs = 0;
    if (s_logs >= 60u) {
        return;
    }
    const bool ours = ctl != 0u && Memory::Contains(ctl, 0x200u) && Memory::Read32(ctl + 8u) == player;
    detail::Vec3 bp{};
    if (ball != 0u && Memory::Contains(ball, 0x20u)) {
        bp = PngReadVec3(ball + 8u);
    }
    ++s_logs;
    std::fprintf(stderr, "[wsr-vr] png hit player=0x%08X (%s) ball=0x%08X pos=(%.2f,%.2f,%.2f)\n", player,
                 ours ? "player 1, paddle" : "other", ball, bp.x, bp.y, bp.z);
}

}  // namespace mkw::vr
