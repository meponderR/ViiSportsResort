#pragma once

#include <aurora/aurora.h>
#include <aurora/math.hpp>
#include <webgpu/webgpu_cpp.h>

#include "stereo.hpp"
#include "webgpu/gpu.hpp"

#include <array>
#include <cstdint>

struct ImDrawData;

namespace aurora::gfx {
struct WatchSection;
} // namespace aurora::gfx

// The headset-only panel of aurora_imgui_set_stereo_overlay. Everything here
// belongs to the frame worker, like the eye targets it draws into.
namespace aurora::stereo_overlay {

// Renders the panel's draw data into the panel texture and returns the command
// buffer holding that pass, which the caller submits before recording any other
// ImGui pass: the ImGui backend's projection uniform is shared by every pass, and
// the panel's canvas is not the desktop's size. Null draw data hides the panel,
// and so does any failure; both return a null command buffer.
wgpu::CommandBuffer prepare(ImDrawData* drawData, float widthFraction) noexcept;
// The badge (aurora_imgui_set_stereo_badge): the same, into its own texture. Submit it after the
// panel's and before any other ImGui pass, for the same reason.
wgpu::CommandBuffer prepare_badge(ImDrawData* drawData, float widthFraction, float centerX, float centerY) noexcept;

// Draws the most recently prepared panel over a finished immersive eye, on the
// 2D layer's virtual screen seen through that eye's frustum and view, then the
// badge (which layer mode does not take away).
void composite_immersive(const wgpu::CommandEncoder& encoder, const wgpu::TextureView& eye,
                         const Mat4x4<float>& eyeFrustum, const Mat3x4<float>& viewFromCenter,
                         uint32_t eyeIndex) noexcept;
// unitsPerMeter: the replay frame's world units per metre (viewFromCenter's translation scale),
// which the wrist panel needs to place its seat-space (metre) pose.
// Goes first: what belongs to the sport (the shot window, the wrist panel and the callout), which a recording shows too.
void composite_scene(const wgpu::CommandEncoder& encoder, const wgpu::TextureView& eye,
                     const Mat4x4<float>& eyeFrustum, const Mat3x4<float>& viewFromCenter, uint32_t eyeIndex,
                     float unitsPerMeter) noexcept;

// Darkens a finished eye to black (aurora_set_stereo_fade): 0 = nothing is drawn, 1 = black.
void composite_fade(const wgpu::CommandEncoder& encoder, const wgpu::TextureView& eye, float amount) noexcept;

// The wrist panel (aurora_set_stereo_watch_quad): a small quad posed in seat space showing the
// frame's tagged panel sections (ViiSports Golf's hole, distance and map). Any thread.
void set_watch(const float seatFromQuad[12], float halfWidth) noexcept;
// Immersive replay: flat textured 3D callout quad in seat space (metres), loaded from a PNG file.
void set_callout(const float seatFromQuad[12], float halfWidth, float halfHeight, const char* pngPath) noexcept;
// Frame worker: the sections gfx::render_watch last drew.
// (4 = gfx::kWatchSectionCount: the text lines, the map, the shot view.)
void set_watch_sections(const std::array<gfx::WatchSection, 4>& sections) noexcept;
void reset_watch_sections() noexcept; // frame worker only
// True while the wrist panel is posed (raised and republished within its 200 ms lapse): only then does
// the frame worker draw its sections.
bool watch_raised() noexcept;
// The floating shot window (aurora_set_stereo_shot_window). Any thread.
void set_shot_window(const float seatFromQuad[12], float halfWidth) noexcept;
// True while it is posed (republished within its 200 ms lapse): only then does the frame worker draw it.
bool shot_window_raised() noexcept;
// Frame worker: the texture gfx::render_shot_window last drew.
void set_shot_window_view(const gfx::WatchSection& view) noexcept;
// Live 3D Partner TV / low-opacity floating screen (aurora_set_stereo_partner_pip). Any thread.
void set_partner_pip(const AuroraPartnerPipConfig* config) noexcept;
// True while Partner PiP is enabled (WORLD_TV or HEAD_FLOAT); writes the requested partner player index.
bool partner_pip_active(uint32_t& partnerIndexOut) noexcept;
// Frame worker: the texture gfx::render_partner_pip last drew.
void set_partner_pip_view(const gfx::WatchSection& view) noexcept;
bool has_watch_sections() noexcept;

// Draws it over a virtual-screen eye image, which is shown flat as a quad.
void composite_flat(const wgpu::CommandEncoder& encoder, const wgpu::TextureView& eye, const wgpu::Extent3D& size,
                    uint32_t eyeIndex) noexcept;

// Layer mode: the OpenXR backend shows the panel as its own compositor quad
// layer, sharp at any eye resolution, so it is no longer drawn into the eyes
// (both composite functions do nothing). Any thread; read by the frame worker.
void set_layer_mode(bool enabled) noexcept;
bool layer_mode() noexcept;

// Frame worker, inside a stereo sink: the image to copy into a panel layer of
// width x height in the eyes' format. That is the panel while it is showing at
// exactly that size, and otherwise a transparent image of that size, so a layer
// asked for before the panel's first frame (or after it closed) shows nothing.
// A transparent image is cleared once, by a pass recorded into `encoder`.
// False only when no image can be made.
bool layer_source(const wgpu::CommandEncoder& encoder, uint32_t width, uint32_t height, stereo::EyeImage& out) noexcept;

void shutdown() noexcept;

} // namespace aurora::stereo_overlay
