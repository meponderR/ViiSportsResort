#include "stereo_overlay.hpp"

#include "gfx/common.hpp"
#include "gfx/png_io.hpp"
#include "gfx/stereo_replay.hpp"
#include "imgui.hpp"
#include "internal.hpp"
#include "webgpu/gpu.hpp"

#include <aurora/aurora.h>
#include <imgui.h>

#include "tracy/Tracy.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <mutex>
#include <string>
#include <unordered_map>

namespace aurora::stereo_overlay {
namespace {

using webgpu::g_device;
using webgpu::g_queue;

// Uploaded as-is into a WGSL mat4x4<f32>, like the GX uniforms' matrices.
static_assert(sizeof(Mat4x4<float>) == 64);

// The panel's corners, (-1, 1) top left to (1, -1) bottom right, carried through
// one clip-from-panel matrix per eye. UVs are interpolated perspective-correct,
// so the texture stays straight on a panel seen at an angle. The texture holds
// premultiplied colour, which is what ImGui's blending leaves in a cleared target.
constexpr const char* kShader = R"""(
struct Panel {
    clip_from_panel: mat4x4<f32>,
};
@group(0) @binding(0)
var<uniform> panel: Panel;
@group(0) @binding(1)
var panel_sampler: sampler;
@group(0) @binding(2)
var panel_texture: texture_2d<f32>;

struct VertexOutput {
    @builtin(position) pos: vec4<f32>,
    @location(0) uv: vec2<f32>,
};

var<private> corners: array<vec2<f32>, 4> = array<vec2<f32>, 4>(
    vec2(-1.0, 1.0),
    vec2(-1.0, -1.0),
    vec2(1.0, 1.0),
    vec2(1.0, -1.0),
);

@vertex
fn vs_main(@builtin(vertex_index) vtxIdx: u32) -> VertexOutput {
    let corner = corners[vtxIdx];
    var out: VertexOutput;
    // Row-vector convention, like the GX shaders: m0..m3 are the clip x/y/z/w rows.
    out.pos = vec4<f32>(corner, 0.0, 1.0) * panel.clip_from_panel;
    out.uv = vec2<f32>(0.5 + 0.5 * corner.x, 0.5 - 0.5 * corner.y);
    return out;
}

@fragment
fn fs_main(in: VertexOutput) -> @location(0) vec4<f32> {
    return textureSample(panel_texture, panel_sampler, in.uv);
}
)""";

// The wrist panel (aurora_set_stereo_watch_quad): up to three section textures (gfx::render_watch:
// two text lines, then the map) stacked on one quad, on the sections' own background, with a
// rounded hologram rim, slightly translucent. Sections are sampled with textureSampleLevel, which
// WGSL allows in the non-uniform branches that pick them.
constexpr const char* kWatchShader = R"""(
struct Watch {
    clip_from_quad: mat4x4<f32>,
    // Section rectangles in panel uv (x0, y0, x1, y1).
    rect0: vec4<f32>,
    rect1: vec4<f32>,
    rect2: vec4<f32>,
    rect3: vec4<f32>,
    // x, y, z, w: section 0..3 present.
    valid: vec4<f32>,
    // xy: the panel's half size in layout units; z: corner radius in layout units.
    size: vec4<f32>,
};
@group(0) @binding(0)
var<uniform> watch: Watch;
@group(0) @binding(1)
var watch_sampler: sampler;
@group(0) @binding(2)
var section0: texture_2d<f32>;
@group(0) @binding(3)
var section1: texture_2d<f32>;
@group(0) @binding(4)
var section2: texture_2d<f32>;
@group(0) @binding(5)
var section3: texture_2d<f32>;

struct VertexOutput {
    @builtin(position) pos: vec4<f32>,
    @location(0) local: vec2<f32>,
};

var<private> corners: array<vec2<f32>, 4> = array<vec2<f32>, 4>(
    vec2(-1.0, 1.0),
    vec2(-1.0, -1.0),
    vec2(1.0, 1.0),
    vec2(1.0, -1.0),
);

@vertex
fn vs_main(@builtin(vertex_index) vtxIdx: u32) -> VertexOutput {
    let corner = corners[vtxIdx];
    var out: VertexOutput;
    out.pos = vec4<f32>(corner, 0.0, 1.0) * watch.clip_from_quad;
    out.local = corner;
    return out;
}

fn inside(uv: vec2<f32>, r: vec4<f32>) -> bool {
    return uv.x >= r.x && uv.x <= r.z && uv.y >= r.y && uv.y <= r.w;
}

fn section_uv(uv: vec2<f32>, r: vec4<f32>) -> vec2<f32> {
    return (uv - r.xy) / (r.zw - r.xy);
}

@fragment
fn fs_main(in: VertexOutput) -> @location(0) vec4<f32> {
    let uv = vec2<f32>(0.5 + 0.5 * in.local.x, 0.5 - 0.5 * in.local.y);
    var src = vec3<f32>(0.015, 0.05, 0.065);
    if (watch.valid.x > 0.5 && inside(uv, watch.rect0)) {
        src = textureSampleLevel(section0, watch_sampler, section_uv(uv, watch.rect0), 0.0).rgb;
    } else if (watch.valid.y > 0.5 && inside(uv, watch.rect1)) {
        src = textureSampleLevel(section1, watch_sampler, section_uv(uv, watch.rect1), 0.0).rgb;
    } else if (watch.valid.z > 0.5 && inside(uv, watch.rect2)) {
        src = textureSampleLevel(section2, watch_sampler, section_uv(uv, watch.rect2), 0.0).rgb;
    } else if (watch.valid.w > 0.5 && inside(uv, watch.rect3)) {
        src = textureSampleLevel(section3, watch_sampler, section_uv(uv, watch.rect3), 0.0).rgb;
    }
    // Rounded rectangle in layout units: d < 0 inside, 0 on the edge.
    let p = abs(in.local * watch.size.xy);
    let r = watch.size.z;
    let q = p - (watch.size.xy - vec2<f32>(r, r));
    let d = length(max(q, vec2<f32>(0.0, 0.0))) + min(max(q.x, q.y), 0.0) - r;
    if (d > 0.0) {
        discard;
    }
    let rim = 1.0 - smoothstep(0.0, 3.0, -d);
    let tint = vec3<f32>(0.55, 0.95, 1.0);
    let color = mix(src * vec3<f32>(0.9, 1.0, 1.05) + vec3<f32>(0.0, 0.02, 0.03), tint, rim * 0.85);
    let alpha = mix(0.9, 1.0, rim);
    return vec4<f32>(color * alpha, alpha);
}
)""";

struct WatchUniform {
  Mat4x4<float> clipFromQuad;
  float rects[4][4];
  float valid[4];
  float size[4];
};
static_assert(sizeof(WatchUniform) == 160);

// Set by the producer (aurora_set_stereo_watch_quad), read by the frame worker.
struct WatchRequest {
  float seatFromQuad[12] = {};
  float halfWidth = 0.f;
  float halfHeight = 0.f;
  std::chrono::steady_clock::time_point setAt{};
  bool valid = false;
};
std::mutex g_watchMutex;
WatchRequest g_watchRequest;
std::atomic_bool g_watchActive{false};

struct WatchState {
  wgpu::RenderPipeline pipeline;
  wgpu::BindGroupLayout bindGroupLayout;
  wgpu::TextureFormat pipelineFormat = wgpu::TextureFormat::Undefined;
  wgpu::Sampler sampler;
  std::array<wgpu::Buffer, AURORA_STEREO_EYE_COUNT> uniforms;
  std::array<wgpu::BindGroup, AURORA_STEREO_EYE_COUNT> bindGroups;
  // The sections the frame worker last received (gfx::render_watch) and the views the bind groups hold.
  std::array<gfx::WatchSection, gfx::kWatchSectionCount> sections;
  std::array<wgpu::TextureView, gfx::kWatchSectionCount> boundViews;
};
WatchState g_watch;

struct CalloutRequest {
  float seatFromQuad[12] = {};
  float halfWidth = 0.f;
  float halfHeight = 0.f;
  std::string pngPath;
  std::chrono::steady_clock::time_point setAt{};
  bool valid = false;
};
std::mutex g_calloutMutex;
CalloutRequest g_calloutRequest;
std::atomic_bool g_calloutActive{false};

struct CalloutTex {
  wgpu::Texture texture;
  wgpu::TextureView view;
  std::array<wgpu::BindGroup, AURORA_STEREO_EYE_COUNT> bindGroups;
};
struct CalloutState {
  wgpu::Sampler sampler;
  std::array<wgpu::Buffer, AURORA_STEREO_EYE_COUNT> uniforms;
  std::unordered_map<std::string, CalloutTex> cache;
};
CalloutState g_callout;

// The floating shot window (aurora_set_stereo_shot_window): the frame worker's world-only replay
// (gfx::render_shot_window) on a seat-space quad, over a slightly larger Wii light blue quad (the border).
struct ShotWindowRequest {
  float seatFromQuad[12] = {};
  float halfWidth = 0.f;
  std::chrono::steady_clock::time_point setAt{};
  bool valid = false;
};
std::mutex g_shotWindowMutex;
ShotWindowRequest g_shotWindowRequest;
std::atomic_bool g_shotWindowActive{false};
struct ShotWindowState {
  wgpu::RenderPipeline pipeline;
  wgpu::BindGroupLayout bindGroupLayout;
  wgpu::TextureFormat pipelineFormat = wgpu::TextureFormat::Undefined;
  wgpu::Sampler sampler;
  std::array<wgpu::Buffer, AURORA_STEREO_EYE_COUNT> uniforms;
  std::array<wgpu::BindGroup, AURORA_STEREO_EYE_COUNT> bindGroups;
  gfx::WatchSection view;
  wgpu::TextureView boundView;
};

// The shot window: the picture in a rounded rectangle, a transparent gap, then a rounded Wii light blue
// border, all from signed distances in metres on one quad (the outer rectangle), antialiased, premultiplied.
constexpr const char* kShotWindowShader = R"""(
struct Shot {
    clip_from_quad: mat4x4<f32>,
    // xy: the outer half size (m); z: the outer corner radius.
    outer: vec4<f32>,
    // xy: the picture's half size (m); z: its corner radius; w: the gap before the border.
    inner: vec4<f32>,
};
@group(0) @binding(0)
var<uniform> shot: Shot;
@group(0) @binding(1)
var shot_sampler: sampler;
@group(0) @binding(2)
var shot_texture: texture_2d<f32>;

struct VertexOutput {
    @builtin(position) pos: vec4<f32>,
    @location(0) local: vec2<f32>,
};

var<private> corners: array<vec2<f32>, 4> = array<vec2<f32>, 4>(
    vec2(-1.0, 1.0),
    vec2(-1.0, -1.0),
    vec2(1.0, 1.0),
    vec2(1.0, -1.0),
);

@vertex
fn vs_main(@builtin(vertex_index) vtxIdx: u32) -> VertexOutput {
    let corner = corners[vtxIdx];
    var out: VertexOutput;
    out.pos = vec4<f32>(corner, 0.0, 1.0) * shot.clip_from_quad;
    out.local = corner;
    return out;
}

fn rbox(p: vec2<f32>, b: vec2<f32>, r: f32) -> f32 {
    let q = abs(p) - (b - vec2<f32>(r, r));
    return length(max(q, vec2<f32>(0.0, 0.0))) + min(max(q.x, q.y), 0.0) - r;
}

@fragment
fn fs_main(in: VertexOutput) -> @location(0) vec4<f32> {
    let p = in.local * shot.outer.xy;
    let aa = max(max(fwidth(p.x), fwidth(p.y)), 1e-5);
    let gap = shot.inner.w;
    let dImg = rbox(p, shot.inner.xy, shot.inner.z);
    let dGap = rbox(p, shot.inner.xy + vec2<f32>(gap, gap), shot.inner.z + gap);
    let dOut = rbox(p, shot.outer.xy, shot.outer.z);
    let uv = vec2<f32>(0.5 + 0.5 * p.x / shot.inner.x, 0.5 - 0.5 * p.y / shot.inner.y);
    let img = textureSampleLevel(shot_texture, shot_sampler, clamp(uv, vec2<f32>(0.0, 0.0), vec2<f32>(1.0, 1.0)), 0.0).rgb;
    let aImg = 1.0 - smoothstep(-aa, aa, dImg);
    let aBorder = (1.0 - smoothstep(-aa, aa, dOut)) * smoothstep(-aa, aa, dGap);
    let blue = vec3<f32>(0.55, 0.85, 1.0);
    let alpha = clamp(aImg + aBorder, 0.0, 1.0);
    if (alpha <= 0.001) {
        discard;
    }
    return vec4<f32>(img * aImg + blue * aBorder, alpha);
}
)""";

struct ShotWindowUniform {
  Mat4x4<float> clipFromQuad;
  float outer[4];
  float inner[4];
};
static_assert(sizeof(ShotWindowUniform) == 96);
ShotWindowState g_shotWindow;

// Live 3D Partner TV / low-opacity movable floating screen (aurora_set_stereo_partner_pip).
std::mutex g_partnerPipMutex;
AuroraPartnerPipConfig g_partnerPipConfig{};
std::atomic_bool g_partnerPipActive{false};
struct PartnerPipState {
  wgpu::RenderPipeline pipeline;
  wgpu::BindGroupLayout bindGroupLayout;
  wgpu::TextureFormat pipelineFormat = wgpu::TextureFormat::Undefined;
  wgpu::Sampler sampler;
  std::array<wgpu::Buffer, AURORA_STEREO_EYE_COUNT> uniforms;
  std::array<wgpu::BindGroup, AURORA_STEREO_EYE_COUNT> bindGroups;
  gfx::WatchSection view;
  wgpu::TextureView boundView;
};

// Sleek glossy Wuhu Resort TV / Projector bezel around the live partner feed,
// with pearl-white/light-aqua casing, top-edge glossy specular sheen, dark-navy
// screen recess rim, emerald/cyan live status LED dot, and global opacity control.
constexpr const char* kPartnerPipShader = R"""(
struct PartnerPip {
    clip_from_quad: mat4x4<f32>,
    // xy: outer bezel half size (m); z: outer corner radius (m); w: bezel thickness (m).
    outer: vec4<f32>,
    // xy: inner screen half size (m); z: inner corner radius (m); w: recess rim width (m).
    inner: vec4<f32>,
    // x: opacity (0.12..1.0); y: mode (1=world TV, 2=head float); zw: reserved.
    style: vec4<f32>,
};
@group(0) @binding(0)
var<uniform> pip: PartnerPip;
@group(0) @binding(1)
var pip_sampler: sampler;
@group(0) @binding(2)
var pip_texture: texture_2d<f32>;

struct VertexOutput {
    @builtin(position) pos: vec4<f32>,
    @location(0) local: vec2<f32>,
};

var<private> corners: array<vec2<f32>, 4> = array<vec2<f32>, 4>(
    vec2(-1.0, 1.0),
    vec2(-1.0, -1.0),
    vec2(1.0, 1.0),
    vec2(1.0, -1.0),
);

@vertex
fn vs_main(@builtin(vertex_index) vtxIdx: u32) -> VertexOutput {
    let corner = corners[vtxIdx];
    var out: VertexOutput;
    out.pos = vec4<f32>(corner, 0.0, 1.0) * pip.clip_from_quad;
    out.local = corner;
    return out;
}

fn rbox(p: vec2<f32>, b: vec2<f32>, r: f32) -> f32 {
    let q = abs(p) - (b - vec2<f32>(r, r));
    return length(max(q, vec2<f32>(0.0, 0.0))) + min(max(q.x, q.y), 0.0) - r;
}

@fragment
fn fs_main(in: VertexOutput) -> @location(0) vec4<f32> {
    let p = in.local * pip.outer.xy;
    let aa = max(max(fwidth(p.x), fwidth(p.y)), 1e-5);
    let dOut = rbox(p, pip.outer.xy, pip.outer.z);
    let aOut = 1.0 - smoothstep(-aa, aa, dOut);
    if (aOut <= 0.001) {
        discard;
    }
    let recess = pip.inner.w;
    let dRecess = rbox(p, pip.inner.xy + vec2<f32>(recess, recess), pip.inner.z + recess);
    let dImg = rbox(p, pip.inner.xy, pip.inner.z);
    let aRecess = 1.0 - smoothstep(-aa, aa, dRecess);
    let aImg = 1.0 - smoothstep(-aa, aa, dImg);

    let uv = vec2<f32>(0.5 + 0.5 * p.x / pip.inner.x, 0.5 - 0.5 * p.y / pip.inner.y);
    let img = textureSampleLevel(pip_texture, pip_sampler, clamp(uv, vec2<f32>(0.0, 0.0), vec2<f32>(1.0, 1.0)), 0.0).rgb;

    // Pearl-white to light-aqua Wuhu Resort casing with subtle rounded bevel shading.
    let vGrad = clamp(0.5 + 0.5 * in.local.y, 0.0, 1.0);
    let pearlTop = vec3<f32>(0.95, 0.985, 1.0);
    let aquaBot = vec3<f32>(0.76, 0.91, 0.97);
    var bezel = mix(aquaBot, pearlTop, vGrad);

    let edgeRim = smoothstep(-pip.outer.w * 0.45, 0.0, dOut);
    bezel = mix(bezel, vec3<f32>(0.52, 0.75, 0.86), edgeRim * 0.42);

    // Soft glossy specular sheen along the top edge of the bezel.
    let topBand = smoothstep(0.62, 0.96, vGrad) * (1.0 - smoothstep(0.0, pip.outer.w * 0.85, -dOut));
    let horizFade = 1.0 - 0.55 * abs(in.local.x);
    bezel = mix(bezel, vec3<f32>(1.0, 1.0, 1.0), clamp(topBand * horizFade * 0.65, 0.0, 0.65));

    // Tiny glowing emerald/cyan live status dot in the bottom-right corner of the bezel.
    let bw = pip.outer.w;
    let dotCenter = vec2<f32>(pip.inner.x - bw * 1.15, -(pip.inner.y + bw * 0.52));
    let dotDist = length(p - dotCenter);
    let dotCore = 1.0 - smoothstep(bw * 0.16, bw * 0.25, dotDist);
    let glowScaled = dotDist / max(bw * 0.42, 1e-4);
    let dotGlow = exp(-(glowScaled * glowScaled)) * 0.55;
    let ledColor = vec3<f32>(0.12, 0.96, 0.76);
    let ledCoreColor = vec3<f32>(0.78, 1.0, 0.95);
    bezel = mix(bezel, ledColor, clamp(dotGlow * (1.0 - aRecess), 0.0, 0.85));
    bezel = mix(bezel, ledCoreColor, clamp(dotCore * (1.0 - aRecess), 0.0, 1.0));

    // Subtle dark-navy screen recess rim separating bezel and live partner video.
    let navyRim = vec3<f32>(0.06, 0.13, 0.22);
    var color = mix(bezel, navyRim, aRecess);
    color = mix(color, img, aImg);

    let alpha = clamp(aOut, 0.0, 1.0);
    return vec4<f32>(color, alpha * pip.style.x);
}
)""";

struct PartnerPipUniform {
  Mat4x4<float> clipFromQuad;
  float outer[4];
  float inner[4];
  float style[4];
};
static_assert(sizeof(PartnerPipUniform) == 112);
PartnerPipState g_partnerPip;

struct FadeState {
  wgpu::RenderPipeline pipeline;
  wgpu::TextureFormat pipelineFormat = wgpu::TextureFormat::Undefined;
};
FadeState g_fade;

// One ImGui canvas laid over the eyes: the settings panel or the badge.
struct Slot {
  webgpu::TextureWithSampler texture;
  std::array<wgpu::Buffer, AURORA_STEREO_EYE_COUNT> uniforms;
  std::array<wgpu::BindGroup, AURORA_STEREO_EYE_COUNT> bindGroups;
  float widthFraction = 0.f;
  float centerX = 0.f;
  float centerY = 0.f;
  bool visible = false;
};

struct State {
  Slot panelSlot;
  Slot badgeSlot;
  wgpu::RenderPipeline pipeline;
  wgpu::BindGroupLayout bindGroupLayout;
  wgpu::TextureFormat pipelineFormat = wgpu::TextureFormat::Undefined;
  // Stands in for the panel in a layer while it is not showing.
  webgpu::TextureWithSampler transparent;
  bool transparentCleared = false;
};
State g_state;
std::atomic_bool g_layerMode{false};

bool ensure_pipeline() {
  auto& state = g_state;
  const auto format = webgpu::g_graphicsConfig.surfaceConfiguration.format;
  if (state.pipeline && state.pipelineFormat == format) {
    return true;
  }
  state.pipeline = {};
  state.panelSlot.bindGroups = {};
  state.badgeSlot.bindGroups = {};

  for (auto& [_, entry] : g_callout.cache) {
    entry.bindGroups = {};
  }

  wgpu::ShaderSourceWGSL source{};
  source.code = kShader;
  const wgpu::ShaderModuleDescriptor moduleDescriptor{
      .nextInChain = &source,
      .label = "Headset panel module",
  };
  const auto module = g_device.CreateShaderModule(&moduleDescriptor);

  const std::array layoutEntries{
      wgpu::BindGroupLayoutEntry{
          .binding = 0,
          .visibility = wgpu::ShaderStage::Vertex,
          .buffer =
              wgpu::BufferBindingLayout{
                  .type = wgpu::BufferBindingType::Uniform,
                  .minBindingSize = sizeof(Mat4x4<float>),
              },
      },
      wgpu::BindGroupLayoutEntry{
          .binding = 1,
          .visibility = wgpu::ShaderStage::Fragment,
          .sampler =
              wgpu::SamplerBindingLayout{
                  .type = wgpu::SamplerBindingType::Filtering,
              },
      },
      wgpu::BindGroupLayoutEntry{
          .binding = 2,
          .visibility = wgpu::ShaderStage::Fragment,
          .texture =
              wgpu::TextureBindingLayout{
                  .sampleType = wgpu::TextureSampleType::Float,
                  .viewDimension = wgpu::TextureViewDimension::e2D,
              },
      },
  };
  const wgpu::BindGroupLayoutDescriptor layoutDescriptor{
      .label = "Headset panel bind group layout",
      .entryCount = layoutEntries.size(),
      .entries = layoutEntries.data(),
  };
  state.bindGroupLayout = g_device.CreateBindGroupLayout(&layoutDescriptor);
  const wgpu::PipelineLayoutDescriptor pipelineLayoutDescriptor{
      .label = "Headset panel pipeline layout",
      .bindGroupLayoutCount = 1,
      .bindGroupLayouts = &state.bindGroupLayout,
  };
  const auto pipelineLayout = g_device.CreatePipelineLayout(&pipelineLayoutDescriptor);

  constexpr wgpu::BlendComponent kPremultipliedOver{
      .operation = wgpu::BlendOperation::Add,
      .srcFactor = wgpu::BlendFactor::One,
      .dstFactor = wgpu::BlendFactor::OneMinusSrcAlpha,
  };
  const wgpu::BlendState blend{
      .color = kPremultipliedOver,
      .alpha = kPremultipliedOver,
  };
  const std::array colorTargets{wgpu::ColorTargetState{
      .format = format,
      .blend = &blend,
      .writeMask = wgpu::ColorWriteMask::All,
  }};
  const wgpu::FragmentState fragmentState{
      .module = module,
      .entryPoint = "fs_main",
      .targetCount = colorTargets.size(),
      .targets = colorTargets.data(),
  };
  const wgpu::RenderPipelineDescriptor pipelineDescriptor{
      .label = "Headset panel pipeline",
      .layout = pipelineLayout,
      .vertex =
          wgpu::VertexState{
              .module = module,
              .entryPoint = "vs_main",
          },
      .primitive =
          wgpu::PrimitiveState{
              .topology = wgpu::PrimitiveTopology::TriangleStrip,
              .cullMode = wgpu::CullMode::None,
          },
      .multisample =
          wgpu::MultisampleState{
              .count = 1,
              .mask = UINT32_MAX,
          },
      .fragment = &fragmentState,
  };
  state.pipeline = g_device.CreateRenderPipeline(&pipelineDescriptor);
  if (!state.pipeline) {
    return false;
  }

  for (Slot* slot : {&state.panelSlot, &state.badgeSlot}) {
    for (auto& uniform : slot->uniforms) {
      if (!uniform) {
        const wgpu::BufferDescriptor bufferDescriptor{
            .label = "Headset panel uniform",
            .usage = wgpu::BufferUsage::Uniform | wgpu::BufferUsage::CopyDst,
            .size = sizeof(Mat4x4<float>),
        };
        uniform = g_device.CreateBuffer(&bufferDescriptor);
      }
    }
  }
  state.pipelineFormat = format;
  return true;
}

void composite(Slot& slot, const wgpu::CommandEncoder& encoder, const wgpu::TextureView& target,
               const Mat4x4<float>& clipFromPanel, uint32_t eyeIndex) noexcept {
  auto& state = g_state;
  if (!slot.visible || !state.pipeline || eyeIndex >= AURORA_STEREO_EYE_COUNT || !target) {
    return;
  }
  auto& bindGroup = slot.bindGroups[eyeIndex];
  if (!bindGroup) {
    const std::array entries{
        wgpu::BindGroupEntry{
            .binding = 0,
            .buffer = slot.uniforms[eyeIndex],
            .size = sizeof(Mat4x4<float>),
        },
        wgpu::BindGroupEntry{
            .binding = 1,
            .sampler = slot.texture.sampler,
        },
        wgpu::BindGroupEntry{
            .binding = 2,
            .textureView = slot.texture.view,
        },
    };
    const wgpu::BindGroupDescriptor descriptor{
        .label = "Headset panel bind group",
        .layout = state.bindGroupLayout,
        .entryCount = entries.size(),
        .entries = entries.data(),
    };
    bindGroup = g_device.CreateBindGroup(&descriptor);
  }
  // Each eye has its own uniform, and every pass that reads it is submitted
  // before this worker writes it again.
  g_queue.WriteBuffer(slot.uniforms[eyeIndex], 0, &clipFromPanel, sizeof(clipFromPanel));

  const std::array attachments{
      wgpu::RenderPassColorAttachment{
          .view = target,
          .loadOp = wgpu::LoadOp::Load,
          .storeOp = wgpu::StoreOp::Store,
      },
  };
  const wgpu::RenderPassDescriptor descriptor{
      .label = eyeIndex == 0 ? "Headset panel left eye" : "Headset panel right eye",
      .colorAttachmentCount = attachments.size(),
      .colorAttachments = attachments.data(),
      .timestampWrites = gfx::gpu_timing_pass(gfx::GpuTimingCategory::Panel),
  };
  const auto pass = encoder.BeginRenderPass(&descriptor);
  pass.SetPipeline(state.pipeline);
  pass.SetBindGroup(0, bindGroup, 0, nullptr);
  pass.Draw(4);
  pass.End();
}

bool ensure_watch_pipeline() {
  auto& watch = g_watch;
  const auto format = webgpu::g_graphicsConfig.surfaceConfiguration.format;
  if (watch.pipeline && watch.pipelineFormat == format) {
    return true;
  }
  watch.pipeline = {};
  watch.bindGroups = {};
  watch.boundViews = {};
  wgpu::ShaderSourceWGSL source{};
  source.code = kWatchShader;
  const wgpu::ShaderModuleDescriptor moduleDescriptor{
      .nextInChain = &source,
      .label = "Headset wrist panel module",
  };
  const auto module = g_device.CreateShaderModule(&moduleDescriptor);
  const auto textureEntry = [](uint32_t binding) {
    return wgpu::BindGroupLayoutEntry{
        .binding = binding,
        .visibility = wgpu::ShaderStage::Fragment,
        .texture =
            wgpu::TextureBindingLayout{
                .sampleType = wgpu::TextureSampleType::Float,
                .viewDimension = wgpu::TextureViewDimension::e2D,
            },
    };
  };
  const std::array layoutEntries{
      wgpu::BindGroupLayoutEntry{
          .binding = 0,
          .visibility = wgpu::ShaderStage::Vertex | wgpu::ShaderStage::Fragment,
          .buffer =
              wgpu::BufferBindingLayout{
                  .type = wgpu::BufferBindingType::Uniform,
                  .minBindingSize = sizeof(WatchUniform),
              },
      },
      wgpu::BindGroupLayoutEntry{
          .binding = 1,
          .visibility = wgpu::ShaderStage::Fragment,
          .sampler =
              wgpu::SamplerBindingLayout{
                  .type = wgpu::SamplerBindingType::Filtering,
              },
      },
      textureEntry(2),
      textureEntry(3),
      textureEntry(4),
      textureEntry(5),
  };
  const wgpu::BindGroupLayoutDescriptor layoutDescriptor{
      .label = "Headset wrist panel bind group layout",
      .entryCount = layoutEntries.size(),
      .entries = layoutEntries.data(),
  };
  watch.bindGroupLayout = g_device.CreateBindGroupLayout(&layoutDescriptor);
  const wgpu::PipelineLayoutDescriptor pipelineLayoutDescriptor{
      .label = "Headset wrist panel pipeline layout",
      .bindGroupLayoutCount = 1,
      .bindGroupLayouts = &watch.bindGroupLayout,
  };
  const auto pipelineLayout = g_device.CreatePipelineLayout(&pipelineLayoutDescriptor);
  constexpr wgpu::BlendComponent kPremultipliedOver{
      .operation = wgpu::BlendOperation::Add,
      .srcFactor = wgpu::BlendFactor::One,
      .dstFactor = wgpu::BlendFactor::OneMinusSrcAlpha,
  };
  const wgpu::BlendState blend{
      .color = kPremultipliedOver,
      .alpha = kPremultipliedOver,
  };
  const std::array colorTargets{wgpu::ColorTargetState{
      .format = format,
      .blend = &blend,
      .writeMask = wgpu::ColorWriteMask::All,
  }};
  const wgpu::FragmentState fragmentState{
      .module = module,
      .entryPoint = "fs_main",
      .targetCount = colorTargets.size(),
      .targets = colorTargets.data(),
  };
  const wgpu::RenderPipelineDescriptor pipelineDescriptor{
      .label = "Headset wrist panel pipeline",
      .layout = pipelineLayout,
      .vertex =
          wgpu::VertexState{
              .module = module,
              .entryPoint = "vs_main",
          },
      .primitive =
          wgpu::PrimitiveState{
              .topology = wgpu::PrimitiveTopology::TriangleStrip,
              .cullMode = wgpu::CullMode::None,
          },
      .multisample =
          wgpu::MultisampleState{
              .count = 1,
              .mask = UINT32_MAX,
          },
      .fragment = &fragmentState,
  };
  watch.pipeline = g_device.CreateRenderPipeline(&pipelineDescriptor);
  if (!watch.pipeline) {
    return false;
  }
  if (!watch.sampler) {
    const wgpu::SamplerDescriptor samplerDescriptor{
        .label = "Headset wrist panel sampler",
        .addressModeU = wgpu::AddressMode::ClampToEdge,
        .addressModeV = wgpu::AddressMode::ClampToEdge,
        .magFilter = wgpu::FilterMode::Linear,
        .minFilter = wgpu::FilterMode::Linear,
    };
    watch.sampler = g_device.CreateSampler(&samplerDescriptor);
  }
  for (auto& uniform : watch.uniforms) {
    if (!uniform) {
      const wgpu::BufferDescriptor bufferDescriptor{
          .label = "Headset wrist panel uniform",
          .usage = wgpu::BufferUsage::Uniform | wgpu::BufferUsage::CopyDst,
          .size = sizeof(WatchUniform),
      };
      uniform = g_device.CreateBuffer(&bufferDescriptor);
    }
  }
  watch.pipelineFormat = format;
  return true;
}

// Clip position of a point of the panel quad, as a matrix applied to (x, y, 0, 1), x and y -1..1.
// eye = viewFromCenter's rotation R and its translation t (in units of unitsPerMeter); the seat
// point p (metres) reaches eye space as R p + t / unitsPerMeter, the frustum being scale-free.
Mat4x4<float> watch_projection(const Mat4x4<float>& eyeFrustum, const Mat3x4<float>& viewFromCenter,
                               float unitsPerMeter, const WatchRequest& q) noexcept {
  // Seat point functionals of (x, y, 1): p = c + X hw x + Y hh y.
  float seat[3][3];
  for (int r = 0; r < 3; ++r) {
    seat[r][0] = q.seatFromQuad[r * 4 + 0] * q.halfWidth;
    seat[r][1] = q.seatFromQuad[r * 4 + 1] * q.halfHeight;
    seat[r][2] = q.seatFromQuad[r * 4 + 3];
  }
  float eye[3][3];
  for (int r = 0; r < 3; ++r) {
    const auto& v = *(&viewFromCenter.m0 + r);
    for (int c = 0; c < 3; ++c) {
      eye[r][c] = v[0] * seat[0][c] + v[1] * seat[1][c] + v[2] * seat[2][c];
    }
    eye[r][2] += v[3] / unitsPerMeter;
  }
  Mat4x4<float> out{};
  const int src[4] = {0, 1, -1, 2};  // columns for x, y, (z unused), constant
  for (int i = 0; i < 4; ++i) {
    const int c = src[i];
    if (c < 0) {
      continue;
    }
    out.m0[i] = eyeFrustum.m0[0] * eye[0][c] + eyeFrustum.m0[2] * eye[2][c];
    out.m1[i] = eyeFrustum.m1[1] * eye[1][c] + eyeFrustum.m1[2] * eye[2][c];
    out.m3[i] = -eye[2][c];
    out.m2[i] = 0.5f * out.m3[i];
  }
  return out;
}

void composite_watch(const wgpu::CommandEncoder& encoder, const wgpu::TextureView& target,
                     const Mat4x4<float>& eyeFrustum, const Mat3x4<float>& viewFromCenter, float unitsPerMeter,
                     uint32_t eyeIndex) noexcept {
  if (!g_watchActive.load(std::memory_order_acquire) || !(unitsPerMeter > 0.f) ||
      eyeIndex >= AURORA_STEREO_EYE_COUNT || !target) {
    return;
  }
  WatchRequest q;
  {
    std::lock_guard lock(g_watchMutex);
    if (!g_watchRequest.valid || std::chrono::steady_clock::now() - g_watchRequest.setAt > std::chrono::milliseconds(200)) {
      g_watchActive.store(false, std::memory_order_release);
      return;
    }
    q = g_watchRequest;
  }
  auto& watch = g_watch;
  // Stack the sections that have a picture, centred, in layout units: the shot view (3) on top, then the
  // text lines (0, 1), then the map (2).
  constexpr float kPad = 8.f;
  constexpr float kLineGap = 2.f;
  constexpr float kMapGap = 6.f;
  constexpr float kCornerRadius = 10.f;
  constexpr std::array<int, 4> kOrder{0, 1, 3, 2};
  // The gap above a section that follows another: wide before the map and after the shot view.
  const auto gapBefore = [&](int s, int /*previous*/) { return s == 2 ? kMapGap : kLineGap; };
  float contentW = 0.f;
  float contentH = 0.f;
  int present = 0;
  int previous = -1;
  wgpu::TextureView anyView;
  for (const int s : kOrder) {
    const auto& section = watch.sections[s];
    if (!section.view || !(section.width > 0.f) || !(section.height > 0.f)) {
      continue;
    }
    contentW = std::max(contentW, section.width);
    contentH += section.height + (present == 0 ? 0.f : gapBefore(s, previous));
    ++present;
    previous = s;
    anyView = section.view;
  }
  if (present == 0 || !ensure_watch_pipeline()) {
    return;
  }
  const float panelW = contentW + 2.f * kPad;
  const float panelH = contentH + 2.f * kPad;
  q.halfHeight = q.halfWidth * panelH / panelW;
  WatchUniform uniform{};
  uniform.clipFromQuad = watch_projection(eyeFrustum, viewFromCenter, unitsPerMeter, q);
  float y = kPad;
  previous = -1;
  std::array<wgpu::TextureView, gfx::kWatchSectionCount> views;
  for (const int s : kOrder) {
    const auto& section = watch.sections[s];
    views[s] = anyView;
    if (!section.view || !(section.width > 0.f) || !(section.height > 0.f)) {
      continue;
    }
    views[s] = section.view;
    if (previous >= 0) {
      y += gapBefore(s, previous);
    }
    previous = s;
    const float x = 0.5f * (panelW - section.width);
    uniform.rects[s][0] = x / panelW;
    uniform.rects[s][1] = y / panelH;
    uniform.rects[s][2] = (x + section.width) / panelW;
    uniform.rects[s][3] = (y + section.height) / panelH;
    uniform.valid[s] = 1.f;
    y += section.height;
  }
  uniform.size[0] = 0.5f * panelW;
  uniform.size[1] = 0.5f * panelH;
  uniform.size[2] = kCornerRadius;
  bool viewsChanged = false;
  for (size_t s = 0; s < gfx::kWatchSectionCount; ++s) {
    viewsChanged = viewsChanged || views[s].Get() != watch.boundViews[s].Get();
  }
  if (viewsChanged) {
    watch.boundViews = views;
    watch.bindGroups = {};
  }
  auto& bindGroup = watch.bindGroups[eyeIndex];
  if (!bindGroup) {
    const std::array entries{
        wgpu::BindGroupEntry{
            .binding = 0,
            .buffer = watch.uniforms[eyeIndex],
            .size = sizeof(WatchUniform),
        },
        wgpu::BindGroupEntry{
            .binding = 1,
            .sampler = watch.sampler,
        },
        wgpu::BindGroupEntry{
            .binding = 2,
            .textureView = views[0],
        },
        wgpu::BindGroupEntry{
            .binding = 3,
            .textureView = views[1],
        },
        wgpu::BindGroupEntry{
            .binding = 4,
            .textureView = views[2],
        },
        wgpu::BindGroupEntry{
            .binding = 5,
            .textureView = views[3],
        },
    };
    const wgpu::BindGroupDescriptor descriptor{
        .label = "Headset wrist panel bind group",
        .layout = watch.bindGroupLayout,
        .entryCount = entries.size(),
        .entries = entries.data(),
    };
    bindGroup = g_device.CreateBindGroup(&descriptor);
  }
  g_queue.WriteBuffer(watch.uniforms[eyeIndex], 0, &uniform, sizeof(uniform));
  const std::array attachments{
      wgpu::RenderPassColorAttachment{
          .view = target,
          .loadOp = wgpu::LoadOp::Load,
          .storeOp = wgpu::StoreOp::Store,
      },
  };
  const wgpu::RenderPassDescriptor descriptor{
      .label = eyeIndex == 0 ? "Headset wrist panel left eye" : "Headset wrist panel right eye",
      .colorAttachmentCount = attachments.size(),
      .colorAttachments = attachments.data(),
      .timestampWrites = gfx::gpu_timing_pass(gfx::GpuTimingCategory::Panel),
  };
  const auto pass = encoder.BeginRenderPass(&descriptor);
  pass.SetPipeline(watch.pipeline);
  pass.SetBindGroup(0, bindGroup, 0, nullptr);
  pass.Draw(4);
  pass.End();
}

const CalloutTex* load_callout_tex(const std::string& pngPath) noexcept {
  auto it = g_callout.cache.find(pngPath);
  if (it != g_callout.cache.end()) {
    return it->second.view ? &it->second : nullptr;
  }
  std::filesystem::path resolved(pngPath);
  std::error_code ec;
  if (!std::filesystem::exists(resolved, ec) && resolved.is_relative() && aurora::g_config.userPath != nullptr &&
      aurora::g_config.userPath[0] != '\0') {
    resolved = std::filesystem::path(aurora::g_config.userPath) / resolved;
  }
  auto loaded = aurora::gfx::png::load_png_file(resolved);
  CalloutTex tex{};
  if (loaded && loaded->width > 0 && loaded->height > 0 &&
      loaded->data.size() >= static_cast<size_t>(loaded->width) * loaded->height * 4u) {
    // Premultiply RGB by alpha to match kShader premultiplied blend state.
    auto* px = loaded->data.data();
    const size_t count = static_cast<size_t>(loaded->width) * loaded->height;
    for (size_t i = 0; i < count; ++i) {
      const uint32_t a = px[i * 4u + 3u];
      px[i * 4u + 0u] = static_cast<uint8_t>((static_cast<uint32_t>(px[i * 4u + 0u]) * a + 127u) / 255u);
      px[i * 4u + 1u] = static_cast<uint8_t>((static_cast<uint32_t>(px[i * 4u + 1u]) * a + 127u) / 255u);
      px[i * 4u + 2u] = static_cast<uint8_t>((static_cast<uint32_t>(px[i * 4u + 2u]) * a + 127u) / 255u);
    }
    const wgpu::Extent3D extent{loaded->width, loaded->height, 1};
    const wgpu::TextureDescriptor texDesc{
        .label = "Headset callout texture",
        .usage = wgpu::TextureUsage::TextureBinding | wgpu::TextureUsage::CopyDst,
        .dimension = wgpu::TextureDimension::e2D,
        .size = extent,
        .format = wgpu::TextureFormat::RGBA8Unorm,
        .mipLevelCount = 1,
        .sampleCount = 1,
    };
    tex.texture = g_device.CreateTexture(&texDesc);
    if (tex.texture) {
      const wgpu::TexelCopyTextureInfo dst{
          .texture = tex.texture,
          .mipLevel = 0,
          .origin = {0, 0, 0},
          .aspect = wgpu::TextureAspect::All,
      };
      const wgpu::TexelCopyBufferLayout layout{
          .offset = 0,
          .bytesPerRow = loaded->width * 4u,
          .rowsPerImage = loaded->height,
      };
      g_queue.WriteTexture(&dst, loaded->data.data(), count * 4u, &layout, &extent);
      tex.view = tex.texture.CreateView();
    }
  } else {
    std::fprintf(stderr, "[aurora] aurora_set_stereo_callout_quad: failed to load %s\n", resolved.string().c_str());
  }
  auto [inserted, _] = g_callout.cache.emplace(pngPath, std::move(tex));
  return inserted->second.view ? &inserted->second : nullptr;
}

void composite_callout(const wgpu::CommandEncoder& encoder, const wgpu::TextureView& target,
                       const Mat4x4<float>& eyeFrustum, const Mat3x4<float>& viewFromCenter, float unitsPerMeter,
                       uint32_t eyeIndex) noexcept {
  if (!g_calloutActive.load(std::memory_order_acquire) || !(unitsPerMeter > 0.f) ||
      eyeIndex >= AURORA_STEREO_EYE_COUNT || !target) {
    return;
  }
  CalloutRequest q;
  {
    std::lock_guard lock(g_calloutMutex);
    if (!g_calloutRequest.valid ||
        std::chrono::steady_clock::now() - g_calloutRequest.setAt > std::chrono::milliseconds(200)) {
      g_calloutActive.store(false, std::memory_order_release);
      return;
    }
    q = g_calloutRequest;
  }
  if (!ensure_pipeline()) {
    return;
  }
  if (!g_callout.sampler) {
    const wgpu::SamplerDescriptor samplerDesc{
        .label = "Headset callout sampler",
        .addressModeU = wgpu::AddressMode::ClampToEdge,
        .addressModeV = wgpu::AddressMode::ClampToEdge,
        .magFilter = wgpu::FilterMode::Linear,
        .minFilter = wgpu::FilterMode::Linear,
    };
    g_callout.sampler = g_device.CreateSampler(&samplerDesc);
  }
  for (auto& uniform : g_callout.uniforms) {
    if (!uniform) {
      const wgpu::BufferDescriptor bufDesc{
          .label = "Headset callout uniform",
          .usage = wgpu::BufferUsage::Uniform | wgpu::BufferUsage::CopyDst,
          .size = sizeof(Mat4x4<float>),
      };
      uniform = g_device.CreateBuffer(&bufDesc);
    }
  }
  const CalloutTex* ctex = load_callout_tex(q.pngPath);
  if (ctex == nullptr) {
    return;
  }
  auto* mutableTex = const_cast<CalloutTex*>(ctex);
  auto& bindGroup = mutableTex->bindGroups[eyeIndex];
  if (!bindGroup) {
    const std::array entries{
        wgpu::BindGroupEntry{
            .binding = 0,
            .buffer = g_callout.uniforms[eyeIndex],
            .size = sizeof(Mat4x4<float>),
        },
        wgpu::BindGroupEntry{
            .binding = 1,
            .sampler = g_callout.sampler,
        },
        wgpu::BindGroupEntry{
            .binding = 2,
            .textureView = ctex->view,
        },
    };
    const wgpu::BindGroupDescriptor desc{
        .label = "Headset callout bind group",
        .layout = g_state.bindGroupLayout,
        .entryCount = entries.size(),
        .entries = entries.data(),
    };
    bindGroup = g_device.CreateBindGroup(&desc);
  }
  WatchRequest wr{};
  std::copy(std::begin(q.seatFromQuad), std::end(q.seatFromQuad), std::begin(wr.seatFromQuad));
  wr.halfWidth = q.halfWidth;
  wr.halfHeight = q.halfHeight;
  const Mat4x4<float> clipFromQuad = watch_projection(eyeFrustum, viewFromCenter, unitsPerMeter, wr);
  g_queue.WriteBuffer(g_callout.uniforms[eyeIndex], 0, &clipFromQuad, sizeof(clipFromQuad));
  const std::array attachments{
      wgpu::RenderPassColorAttachment{
          .view = target,
          .loadOp = wgpu::LoadOp::Load,
          .storeOp = wgpu::StoreOp::Store,
      },
  };
  const wgpu::RenderPassDescriptor descriptor{
      .label = eyeIndex == 0 ? "Headset callout left eye" : "Headset callout right eye",
      .colorAttachmentCount = attachments.size(),
      .colorAttachments = attachments.data(),
      .timestampWrites = gfx::gpu_timing_pass(gfx::GpuTimingCategory::Panel),
  };
  const auto pass = encoder.BeginRenderPass(&descriptor);
  pass.SetPipeline(g_state.pipeline);
  pass.SetBindGroup(0, bindGroup, 0, nullptr);
  pass.Draw(4);
  pass.End();
}

bool ensure_shot_window_pipeline() {
  auto& sw = g_shotWindow;
  const auto format = webgpu::g_graphicsConfig.surfaceConfiguration.format;
  if (sw.pipeline && sw.pipelineFormat == format) {
    return true;
  }
  sw.pipeline = {};
  sw.bindGroups = {};
  sw.boundView = {};
  wgpu::ShaderSourceWGSL source{};
  source.code = kShotWindowShader;
  const wgpu::ShaderModuleDescriptor moduleDescriptor{
      .nextInChain = &source,
      .label = "Headset shot window module",
  };
  const auto module = g_device.CreateShaderModule(&moduleDescriptor);
  const std::array layoutEntries{
      wgpu::BindGroupLayoutEntry{
          .binding = 0,
          .visibility = wgpu::ShaderStage::Vertex | wgpu::ShaderStage::Fragment,
          .buffer = wgpu::BufferBindingLayout{.type = wgpu::BufferBindingType::Uniform,
                                              .minBindingSize = sizeof(ShotWindowUniform)},
      },
      wgpu::BindGroupLayoutEntry{
          .binding = 1,
          .visibility = wgpu::ShaderStage::Fragment,
          .sampler = wgpu::SamplerBindingLayout{.type = wgpu::SamplerBindingType::Filtering},
      },
      wgpu::BindGroupLayoutEntry{
          .binding = 2,
          .visibility = wgpu::ShaderStage::Fragment,
          .texture = wgpu::TextureBindingLayout{.sampleType = wgpu::TextureSampleType::Float,
                                                .viewDimension = wgpu::TextureViewDimension::e2D},
      },
  };
  const wgpu::BindGroupLayoutDescriptor layoutDescriptor{
      .label = "Headset shot window bind group layout",
      .entryCount = layoutEntries.size(),
      .entries = layoutEntries.data(),
  };
  sw.bindGroupLayout = g_device.CreateBindGroupLayout(&layoutDescriptor);
  const wgpu::PipelineLayoutDescriptor pipelineLayoutDescriptor{
      .label = "Headset shot window pipeline layout",
      .bindGroupLayoutCount = 1,
      .bindGroupLayouts = &sw.bindGroupLayout,
  };
  const auto pipelineLayout = g_device.CreatePipelineLayout(&pipelineLayoutDescriptor);
  constexpr wgpu::BlendComponent kPremultipliedOver{
      .operation = wgpu::BlendOperation::Add,
      .srcFactor = wgpu::BlendFactor::One,
      .dstFactor = wgpu::BlendFactor::OneMinusSrcAlpha,
  };
  const wgpu::BlendState blend{.color = kPremultipliedOver, .alpha = kPremultipliedOver};
  const std::array colorTargets{wgpu::ColorTargetState{
      .format = format,
      .blend = &blend,
      .writeMask = wgpu::ColorWriteMask::All,
  }};
  const wgpu::FragmentState fragmentState{
      .module = module,
      .entryPoint = "fs_main",
      .targetCount = colorTargets.size(),
      .targets = colorTargets.data(),
  };
  const wgpu::RenderPipelineDescriptor pipelineDescriptor{
      .label = "Headset shot window pipeline",
      .layout = pipelineLayout,
      .vertex = wgpu::VertexState{.module = module, .entryPoint = "vs_main"},
      .primitive = wgpu::PrimitiveState{.topology = wgpu::PrimitiveTopology::TriangleStrip,
                                        .cullMode = wgpu::CullMode::None},
      .multisample = wgpu::MultisampleState{.count = 1, .mask = UINT32_MAX},
      .fragment = &fragmentState,
  };
  sw.pipeline = g_device.CreateRenderPipeline(&pipelineDescriptor);
  if (!sw.pipeline) {
    return false;
  }
  if (!sw.sampler) {
    const wgpu::SamplerDescriptor samplerDesc{
        .label = "Headset shot window sampler",
        .addressModeU = wgpu::AddressMode::ClampToEdge,
        .addressModeV = wgpu::AddressMode::ClampToEdge,
        .magFilter = wgpu::FilterMode::Linear,
        .minFilter = wgpu::FilterMode::Linear,
    };
    sw.sampler = g_device.CreateSampler(&samplerDesc);
  }
  for (auto& uniform : sw.uniforms) {
    if (!uniform) {
      const wgpu::BufferDescriptor bufDesc{
          .label = "Headset shot window uniform",
          .usage = wgpu::BufferUsage::Uniform | wgpu::BufferUsage::CopyDst,
          .size = sizeof(ShotWindowUniform),
      };
      uniform = g_device.CreateBuffer(&bufDesc);
    }
  }
  sw.pipelineFormat = format;
  return true;
}

void composite_shot_window(const wgpu::CommandEncoder& encoder, const wgpu::TextureView& target,
                           const Mat4x4<float>& eyeFrustum, const Mat3x4<float>& viewFromCenter,
                           float unitsPerMeter, uint32_t eyeIndex) noexcept {
  if (!g_shotWindowActive.load(std::memory_order_acquire) || !(unitsPerMeter > 0.f) ||
      eyeIndex >= AURORA_STEREO_EYE_COUNT || !target) {
    return;
  }
  ShotWindowRequest q;
  {
    std::lock_guard lock(g_shotWindowMutex);
    if (!g_shotWindowRequest.valid ||
        std::chrono::steady_clock::now() - g_shotWindowRequest.setAt > std::chrono::milliseconds(200)) {
      g_shotWindowActive.store(false, std::memory_order_release);
      return;
    }
    q = g_shotWindowRequest;
  }
  auto& sw = g_shotWindow;
  if (!sw.view.view || !(sw.view.width > 0.f) || !(sw.view.height > 0.f) || !ensure_shot_window_pipeline()) {
    return;
  }
  if (sw.view.view.Get() != sw.boundView.Get()) {
    sw.boundView = sw.view.view;
    sw.bindGroups = {};
  }
  auto& bindGroup = sw.bindGroups[eyeIndex];
  if (!bindGroup) {
    const std::array entries{
        wgpu::BindGroupEntry{.binding = 0, .buffer = sw.uniforms[eyeIndex], .size = sizeof(ShotWindowUniform)},
        wgpu::BindGroupEntry{.binding = 1, .sampler = sw.sampler},
        wgpu::BindGroupEntry{.binding = 2, .textureView = sw.boundView},
    };
    const wgpu::BindGroupDescriptor desc{
        .label = "Headset shot window bind group",
        .layout = sw.bindGroupLayout,
        .entryCount = entries.size(),
        .entries = entries.data(),
    };
    bindGroup = g_device.CreateBindGroup(&desc);
  }
  // Metres: the picture's half size from the request and the frame's aspect; a gap, then the border.
  const float innerW = q.halfWidth;
  const float innerH = q.halfWidth * sw.view.height / sw.view.width;
  const float gap = 0.03f * innerW;
  const float border = 0.045f * innerW;
  const float radius = 0.10f * innerW;
  WatchRequest outer{};
  std::copy(std::begin(q.seatFromQuad), std::end(q.seatFromQuad), std::begin(outer.seatFromQuad));
  outer.halfWidth = innerW + gap + border;
  outer.halfHeight = innerH + gap + border;
  ShotWindowUniform uniform{};
  uniform.clipFromQuad = watch_projection(eyeFrustum, viewFromCenter, unitsPerMeter, outer);
  uniform.outer[0] = outer.halfWidth;
  uniform.outer[1] = outer.halfHeight;
  uniform.outer[2] = radius + gap + border;
  uniform.inner[0] = innerW;
  uniform.inner[1] = innerH;
  uniform.inner[2] = radius;
  uniform.inner[3] = gap;
  g_queue.WriteBuffer(sw.uniforms[eyeIndex], 0, &uniform, sizeof(uniform));
  const std::array attachments{
      wgpu::RenderPassColorAttachment{
          .view = target,
          .loadOp = wgpu::LoadOp::Load,
          .storeOp = wgpu::StoreOp::Store,
      },
  };
  const wgpu::RenderPassDescriptor descriptor{
      .label = eyeIndex == 0 ? "Headset shot window left eye" : "Headset shot window right eye",
      .colorAttachmentCount = attachments.size(),
      .colorAttachments = attachments.data(),
      .timestampWrites = gfx::gpu_timing_pass(gfx::GpuTimingCategory::Panel),
  };
  const auto pass = encoder.BeginRenderPass(&descriptor);
  pass.SetPipeline(sw.pipeline);
  pass.SetBindGroup(0, bindGroup, 0, nullptr);
  pass.Draw(4);
  pass.End();
}

bool ensure_partner_pip_pipeline() {
  auto& pp = g_partnerPip;
  const auto format = webgpu::g_graphicsConfig.surfaceConfiguration.format;
  if (pp.pipeline && pp.pipelineFormat == format) {
    return true;
  }
  pp.pipeline = {};
  pp.bindGroups = {};
  pp.boundView = {};
  wgpu::ShaderSourceWGSL source{};
  source.code = kPartnerPipShader;
  const wgpu::ShaderModuleDescriptor moduleDescriptor{
      .nextInChain = &source,
      .label = "Headset partner PiP module",
  };
  const auto module = g_device.CreateShaderModule(&moduleDescriptor);
  const std::array layoutEntries{
      wgpu::BindGroupLayoutEntry{
          .binding = 0,
          .visibility = wgpu::ShaderStage::Vertex | wgpu::ShaderStage::Fragment,
          .buffer = wgpu::BufferBindingLayout{.type = wgpu::BufferBindingType::Uniform,
                                              .minBindingSize = sizeof(PartnerPipUniform)},
      },
      wgpu::BindGroupLayoutEntry{
          .binding = 1,
          .visibility = wgpu::ShaderStage::Fragment,
          .sampler = wgpu::SamplerBindingLayout{.type = wgpu::SamplerBindingType::Filtering},
      },
      wgpu::BindGroupLayoutEntry{
          .binding = 2,
          .visibility = wgpu::ShaderStage::Fragment,
          .texture = wgpu::TextureBindingLayout{.sampleType = wgpu::TextureSampleType::Float,
                                                .viewDimension = wgpu::TextureViewDimension::e2D},
      },
  };
  const wgpu::BindGroupLayoutDescriptor layoutDescriptor{
      .label = "Headset partner PiP bind group layout",
      .entryCount = layoutEntries.size(),
      .entries = layoutEntries.data(),
  };
  pp.bindGroupLayout = g_device.CreateBindGroupLayout(&layoutDescriptor);
  const wgpu::PipelineLayoutDescriptor pipelineLayoutDescriptor{
      .label = "Headset partner PiP pipeline layout",
      .bindGroupLayoutCount = 1,
      .bindGroupLayouts = &pp.bindGroupLayout,
  };
  const auto pipelineLayout = g_device.CreatePipelineLayout(&pipelineLayoutDescriptor);
  const wgpu::BlendState blend{
      .color = {.operation = wgpu::BlendOperation::Add,
                .srcFactor = wgpu::BlendFactor::SrcAlpha,
                .dstFactor = wgpu::BlendFactor::OneMinusSrcAlpha},
      .alpha = {.operation = wgpu::BlendOperation::Add,
                .srcFactor = wgpu::BlendFactor::One,
                .dstFactor = wgpu::BlendFactor::OneMinusSrcAlpha},
  };
  const std::array colorTargets{wgpu::ColorTargetState{
      .format = format,
      .blend = &blend,
      .writeMask = wgpu::ColorWriteMask::All,
  }};
  const wgpu::FragmentState fragmentState{
      .module = module,
      .entryPoint = "fs_main",
      .targetCount = colorTargets.size(),
      .targets = colorTargets.data(),
  };
  const wgpu::RenderPipelineDescriptor pipelineDescriptor{
      .label = "Headset partner PiP pipeline",
      .layout = pipelineLayout,
      .vertex = wgpu::VertexState{.module = module, .entryPoint = "vs_main"},
      .primitive = wgpu::PrimitiveState{.topology = wgpu::PrimitiveTopology::TriangleStrip,
                                        .cullMode = wgpu::CullMode::None},
      .multisample = wgpu::MultisampleState{.count = 1, .mask = UINT32_MAX},
      .fragment = &fragmentState,
  };
  pp.pipeline = g_device.CreateRenderPipeline(&pipelineDescriptor);
  if (!pp.pipeline) {
    return false;
  }
  if (!pp.sampler) {
    const wgpu::SamplerDescriptor samplerDesc{
        .label = "Headset partner PiP sampler",
        .addressModeU = wgpu::AddressMode::ClampToEdge,
        .addressModeV = wgpu::AddressMode::ClampToEdge,
        .magFilter = wgpu::FilterMode::Linear,
        .minFilter = wgpu::FilterMode::Linear,
    };
    pp.sampler = g_device.CreateSampler(&samplerDesc);
  }
  for (auto& uniform : pp.uniforms) {
    if (!uniform) {
      const wgpu::BufferDescriptor bufDesc{
          .label = "Headset partner PiP uniform",
          .usage = wgpu::BufferUsage::Uniform | wgpu::BufferUsage::CopyDst,
          .size = sizeof(PartnerPipUniform),
      };
      uniform = g_device.CreateBuffer(&bufDesc);
    }
  }
  pp.pipelineFormat = format;
  return true;
}

// Builds a seat-space 3x4 pose at (offsetX, offsetY, -distanceMeters) gently angled toward the
// player at the origin (0, 0, 0) with zero roll, like a mounted Wuhu arena projector / TV.
void build_partner_world_pose(float offsetX, float offsetY, float distanceMeters, float outSeatFromQuad[12]) noexcept {
  const float cx = offsetX;
  const float cy = offsetY;
  const float cz = -std::max(distanceMeters, 0.25f);
  // +Z of the quad faces toward the player at the origin (0, 0, 0).
  float zx = -cx;
  float zy = -cy;
  float zz = -cz;
  const float zLen = std::sqrt(zx * zx + zy * zy + zz * zz);
  if (zLen > 1e-4f) {
    zx /= zLen;
    zy /= zLen;
    zz /= zLen;
  } else {
    zx = 0.f;
    zy = 0.f;
    zz = 1.f;
  }
  // X = normalize(cross(worldUp=(0,1,0), Z)) = normalize((zz, 0, -zx)).
  float xx = zz;
  float xy = 0.f;
  float xz = -zx;
  const float xLen = std::sqrt(xx * xx + xz * xz);
  if (xLen > 1e-4f) {
    xx /= xLen;
    xz /= xLen;
  } else {
    xx = 1.f;
    xy = 0.f;
    xz = 0.f;
  }
  // Y = cross(Z, X).
  const float yx = zy * xz - zz * xy;
  const float yy = zz * xx - zx * xz;
  const float yz = zx * xy - zy * xx;
  outSeatFromQuad[0] = xx;
  outSeatFromQuad[1] = yx;
  outSeatFromQuad[2] = zx;
  outSeatFromQuad[3] = cx;
  outSeatFromQuad[4] = xy;
  outSeatFromQuad[5] = yy;
  outSeatFromQuad[6] = zy;
  outSeatFromQuad[7] = cy;
  outSeatFromQuad[8] = xz;
  outSeatFromQuad[9] = yz;
  outSeatFromQuad[10] = zz;
  outSeatFromQuad[11] = cz;
}

// Eye/head-locked projection: eyeFrustum * translate(offsetX, offsetY, -distanceMeters) * scale(halfWidth, halfHeight, 1).
Mat4x4<float> head_float_projection(const Mat4x4<float>& eyeFrustum, float offsetX, float offsetY,
                                    float distanceMeters, float halfWidth, float halfHeight) noexcept {
  const float z = -std::max(distanceMeters, 0.25f);
  Mat4x4<float> out{};
  out.m0 = {eyeFrustum.m0[0] * halfWidth, 0.f, 0.f, eyeFrustum.m0[0] * offsetX + eyeFrustum.m0[2] * z};
  out.m1 = {0.f, eyeFrustum.m1[1] * halfHeight, 0.f, eyeFrustum.m1[1] * offsetY + eyeFrustum.m1[2] * z};
  out.m3 = {0.f, 0.f, 0.f, -z};
  out.m2 = {0.f, 0.f, 0.f, 0.5f * (-z)};
  return out;
}

void composite_partner_pip(const wgpu::CommandEncoder& encoder, const wgpu::TextureView& target,
                           const Mat4x4<float>& eyeFrustum, const Mat3x4<float>& viewFromCenter,
                           float unitsPerMeter, uint32_t eyeIndex, uint32_t expectedMode) noexcept {
  if (!g_partnerPipActive.load(std::memory_order_acquire) || eyeIndex >= AURORA_STEREO_EYE_COUNT || !target) {
    return;
  }
  AuroraPartnerPipConfig cfg{};
  {
    std::lock_guard lock(g_partnerPipMutex);
    cfg = g_partnerPipConfig;
  }
  if (cfg.mode != expectedMode) {
    return;
  }
  if (expectedMode == AURORA_PARTNER_PIP_WORLD_TV && !(unitsPerMeter > 0.f)) {
    return;
  }
  auto& pp = g_partnerPip;
  if (!pp.view.view || !(pp.view.width > 0.f) || !(pp.view.height > 0.f) || !ensure_partner_pip_pipeline()) {
    return;
  }
  if (pp.view.view.Get() != pp.boundView.Get()) {
    pp.boundView = pp.view.view;
    pp.bindGroups = {};
  }
  auto& bindGroup = pp.bindGroups[eyeIndex];
  if (!bindGroup) {
    const std::array entries{
        wgpu::BindGroupEntry{.binding = 0, .buffer = pp.uniforms[eyeIndex], .size = sizeof(PartnerPipUniform)},
        wgpu::BindGroupEntry{.binding = 1, .sampler = pp.sampler},
        wgpu::BindGroupEntry{.binding = 2, .textureView = pp.boundView},
    };
    const wgpu::BindGroupDescriptor desc{
        .label = "Headset partner PiP bind group",
        .layout = pp.bindGroupLayout,
        .entryCount = entries.size(),
        .entries = entries.data(),
    };
    bindGroup = g_device.CreateBindGroup(&desc);
  }
  const float widthMeters = (cfg.widthMeters > 0.f) ? std::clamp(cfg.widthMeters, 0.2f, 4.0f) : 0.85f;
  const float distanceMeters = (cfg.distanceMeters > 0.f) ? std::clamp(cfg.distanceMeters, 0.4f, 8.0f) : 1.85f;
  const float opacity = std::clamp(cfg.opacity, 0.12f, 1.0f);
  const float innerW = 0.5f * widthMeters;
  const float innerH = innerW * pp.view.height / pp.view.width;
  const float bezel = 0.068f * innerW;
  const float recess = 0.22f * bezel;
  const float innerRadius = 0.035f * innerW;
  const float outerW = innerW + bezel;
  const float outerH = innerH + bezel;
  const float outerRadius = innerRadius + bezel;

  PartnerPipUniform uniform{};
  if (expectedMode == AURORA_PARTNER_PIP_WORLD_TV) {
    WatchRequest outer{};
    if (cfg.useCustomWorldPose != 0) {
      std::copy(std::begin(cfg.worldSeatFromQuad), std::end(cfg.worldSeatFromQuad), std::begin(outer.seatFromQuad));
    } else {
      build_partner_world_pose(cfg.offsetX, cfg.offsetY, distanceMeters, outer.seatFromQuad);
    }
    outer.halfWidth = outerW;
    outer.halfHeight = outerH;
    uniform.clipFromQuad = watch_projection(eyeFrustum, viewFromCenter, unitsPerMeter, outer);
  } else {
    uniform.clipFromQuad = head_float_projection(eyeFrustum, cfg.offsetX, cfg.offsetY, distanceMeters, outerW, outerH);
  }
  uniform.outer[0] = outerW;
  uniform.outer[1] = outerH;
  uniform.outer[2] = outerRadius;
  uniform.outer[3] = bezel;
  uniform.inner[0] = innerW;
  uniform.inner[1] = innerH;
  uniform.inner[2] = innerRadius;
  uniform.inner[3] = recess;
  uniform.style[0] = opacity;
  uniform.style[1] = static_cast<float>(cfg.mode);
  g_queue.WriteBuffer(pp.uniforms[eyeIndex], 0, &uniform, sizeof(uniform));

  const std::array attachments{
      wgpu::RenderPassColorAttachment{
          .view = target,
          .loadOp = wgpu::LoadOp::Load,
          .storeOp = wgpu::StoreOp::Store,
      },
  };
  const wgpu::RenderPassDescriptor descriptor{
      .label = eyeIndex == 0 ? "Headset partner PiP left eye" : "Headset partner PiP right eye",
      .colorAttachmentCount = attachments.size(),
      .colorAttachments = attachments.data(),
      .timestampWrites = gfx::gpu_timing_pass(gfx::GpuTimingCategory::Panel),
  };
  const auto pass = encoder.BeginRenderPass(&descriptor);
  pass.SetPipeline(pp.pipeline);
  pass.SetBindGroup(0, bindGroup, 0, nullptr);
  pass.Draw(4);
  pass.End();
}

float slot_aspect(const Slot& slot) noexcept {
  const auto& size = slot.texture.size;
  return size.height != 0 ? static_cast<float>(size.width) / static_cast<float>(size.height) : 0.f;
}

wgpu::CommandBuffer prepare_slot(Slot& slot, ImDrawData* drawData, float widthFraction, const char* label) noexcept {
  ZoneScoped;
  auto& state = g_state;
  slot.visible = false;
  if (drawData == nullptr || !(widthFraction > 0.f)) {
    return {};
  }
  const auto width = static_cast<uint32_t>(std::lround(drawData->DisplaySize.x * drawData->FramebufferScale.x));
  const auto height = static_cast<uint32_t>(std::lround(drawData->DisplaySize.y * drawData->FramebufferScale.y));
  if (width == 0 || height == 0 || !ensure_pipeline()) {
    return {};
  }
  const auto format = webgpu::g_graphicsConfig.surfaceConfiguration.format;
  if (!slot.texture.texture || slot.texture.size.width != width || slot.texture.size.height != height ||
      slot.texture.format != format) {
    slot.texture = webgpu::create_render_texture(width, height);
    slot.bindGroups = {};
  }
  // The ImGui backend sets its viewport from the draw data, so a texture the
  // device clamped to a smaller size cannot hold the pass.
  if (slot.texture.size.width != width || slot.texture.size.height != height) {
    return {};
  }

  const wgpu::CommandEncoderDescriptor encoderDescriptor{
      .label = label,
  };
  auto encoder = g_device.CreateCommandEncoder(&encoderDescriptor);
  const std::array attachments{
      wgpu::RenderPassColorAttachment{
          .view = slot.texture.view,
          .loadOp = wgpu::LoadOp::Clear,
          .storeOp = wgpu::StoreOp::Store,
          .clearValue = {.r = 0.0, .g = 0.0, .b = 0.0, .a = 0.0},
      },
  };
  const wgpu::RenderPassDescriptor passDescriptor{
      .label = label,
      .colorAttachmentCount = attachments.size(),
      .colorAttachments = attachments.data(),
      .timestampWrites = gfx::gpu_timing_pass(gfx::GpuTimingCategory::Panel),
  };
  bool drawn = false;
  {
    const auto pass = encoder.BeginRenderPass(&passDescriptor);
    drawn = imgui::render_draw_data(pass, drawData);
    pass.End();
  }
  if (!drawn) {
    return {};
  }
  slot.widthFraction = widthFraction;
  slot.visible = true;
  return encoder.Finish();
}

} // namespace

wgpu::CommandBuffer prepare(ImDrawData* drawData, float widthFraction) noexcept {
  return prepare_slot(g_state.panelSlot, drawData, widthFraction, "Headset panel ImGui pass");
}

wgpu::CommandBuffer prepare_badge(ImDrawData* drawData, float widthFraction, float centerX, float centerY) noexcept {
  auto buffer = prepare_slot(g_state.badgeSlot, drawData, widthFraction, "Headset badge ImGui pass");
  g_state.badgeSlot.centerX = centerX;
  g_state.badgeSlot.centerY = centerY;
  return buffer;
}

void composite_scene(const wgpu::CommandEncoder& encoder, const wgpu::TextureView& eye,
                     const Mat4x4<float>& eyeFrustum, const Mat3x4<float>& viewFromCenter, uint32_t eyeIndex,
                     float unitsPerMeter) noexcept {
  composite_shot_window(encoder, eye, eyeFrustum, viewFromCenter, unitsPerMeter, eyeIndex);
  composite_partner_pip(encoder, eye, eyeFrustum, viewFromCenter, unitsPerMeter, eyeIndex, AURORA_PARTNER_PIP_WORLD_TV);
  composite_watch(encoder, eye, eyeFrustum, viewFromCenter, unitsPerMeter, eyeIndex);
  composite_callout(encoder, eye, eyeFrustum, viewFromCenter, unitsPerMeter, eyeIndex);
}

void composite_immersive(const wgpu::CommandEncoder& encoder, const wgpu::TextureView& eye,
                         const Mat4x4<float>& eyeFrustum, const Mat3x4<float>& viewFromCenter,
                         uint32_t eyeIndex) noexcept {
  composite_partner_pip(encoder, eye, eyeFrustum, viewFromCenter, 1.0f, eyeIndex, AURORA_PARTNER_PIP_HEAD_FLOAT);
  auto& state = g_state;
  if (state.panelSlot.visible && !layer_mode()) {
    float screenWidth = 0.f;
    float screenDistance = 0.f;
    gfx::get_stereo_hud_screen_size(screenWidth, screenDistance);
    const auto panel = gfx::stereo_replay::overlay_panel_on_screen(screenWidth, screenDistance,
                                                                   state.panelSlot.widthFraction,
                                                                   slot_aspect(state.panelSlot));
    if (panel.valid()) {
      composite(state.panelSlot, encoder, eye,
                gfx::stereo_replay::compose_overlay_panel_projection(eyeFrustum, viewFromCenter, panel), eyeIndex);
    }
  }
  if (state.badgeSlot.visible) {
    gfx::stereo_replay::HudScreen screen;
    gfx::get_stereo_window_screen(screen.halfWidth, screen.halfHeight, screen.distance);
    const auto badge = gfx::stereo_replay::overlay_panel_at(screen, state.badgeSlot.widthFraction,
                                                            slot_aspect(state.badgeSlot), state.badgeSlot.centerX,
                                                            state.badgeSlot.centerY);
    if (badge.valid()) {
      composite(state.badgeSlot, encoder, eye,
                gfx::stereo_replay::compose_overlay_panel_projection(eyeFrustum, viewFromCenter, badge), eyeIndex);
    }
  }
}

namespace {
// One triangle over the whole target; the blend constant scales what is there.
constexpr const char* kFadeShader = R"(
@vertex fn vs_main(@builtin(vertex_index) i: u32) -> @builtin(position) vec4f {
  return vec4f(f32(i & 1u) * 4.0 - 1.0, f32(i >> 1u) * 4.0 - 1.0, 0.0, 1.0);
}
@fragment fn fs_main() -> @location(0) vec4f {
  return vec4f(0.0, 0.0, 0.0, 1.0);
}
)";

bool ensure_fade_pipeline() {
  const auto format = webgpu::g_graphicsConfig.surfaceConfiguration.format;
  if (g_fade.pipeline && g_fade.pipelineFormat == format) {
    return true;
  }
  wgpu::ShaderSourceWGSL source{};
  source.code = kFadeShader;
  const wgpu::ShaderModuleDescriptor moduleDescriptor{.nextInChain = &source, .label = "Headset fade module"};
  const auto module = g_device.CreateShaderModule(&moduleDescriptor);
  const wgpu::PipelineLayoutDescriptor layoutDescriptor{.label = "Headset fade pipeline layout"};
  const auto layout = g_device.CreatePipelineLayout(&layoutDescriptor);
  const wgpu::BlendState blend{
      .color = {.operation = wgpu::BlendOperation::Add,
                .srcFactor = wgpu::BlendFactor::Zero,
                .dstFactor = wgpu::BlendFactor::OneMinusConstant},
      .alpha = {.operation = wgpu::BlendOperation::Add,
                .srcFactor = wgpu::BlendFactor::Zero,
                .dstFactor = wgpu::BlendFactor::One},
  };
  const wgpu::ColorTargetState target{.format = format, .blend = &blend, .writeMask = wgpu::ColorWriteMask::All};
  const wgpu::FragmentState fragment{
      .module = module, .entryPoint = "fs_main", .targetCount = 1, .targets = &target};
  const wgpu::RenderPipelineDescriptor descriptor{
      .label = "Headset fade pipeline",
      .layout = layout,
      .vertex = wgpu::VertexState{.module = module, .entryPoint = "vs_main"},
      .primitive = wgpu::PrimitiveState{.topology = wgpu::PrimitiveTopology::TriangleList,
                                        .cullMode = wgpu::CullMode::None},
      .multisample = wgpu::MultisampleState{.count = 1, .mask = UINT32_MAX},
      .fragment = &fragment,
  };
  g_fade.pipeline = g_device.CreateRenderPipeline(&descriptor);
  g_fade.pipelineFormat = format;
  return static_cast<bool>(g_fade.pipeline);
}
} // namespace

void composite_fade(const wgpu::CommandEncoder& encoder, const wgpu::TextureView& eye, float amount) noexcept {
  if (!eye || !ensure_fade_pipeline() || !(amount > 0.f)) { // the pipeline is made on the first eye, not on the first fade
    return;
  }
  const double a = std::min(amount, 1.f);
  const wgpu::RenderPassColorAttachment attachment{
      .view = eye,
      .loadOp = wgpu::LoadOp::Load,
      .storeOp = wgpu::StoreOp::Store,
  };
  const wgpu::RenderPassDescriptor descriptor{
      .label = "Headset fade",
      .colorAttachmentCount = 1,
      .colorAttachments = &attachment,
      .timestampWrites = gfx::gpu_timing_pass(gfx::GpuTimingCategory::Panel),
  };
  const auto pass = encoder.BeginRenderPass(&descriptor);
  pass.SetPipeline(g_fade.pipeline);
  const wgpu::Color constant{a, a, a, a};
  pass.SetBlendConstant(&constant);
  pass.Draw(3);
  pass.End();
}

void composite_flat(const wgpu::CommandEncoder& encoder, const wgpu::TextureView& eye, const wgpu::Extent3D& size,
                    uint32_t eyeIndex) noexcept {
  auto& slot = g_state.panelSlot;
  if (!slot.visible || layer_mode() || size.width == 0 || size.height == 0) {
    return;
  }
  const float imageAspect = static_cast<float>(size.width) / static_cast<float>(size.height);
  composite(slot, encoder, eye,
            gfx::stereo_replay::overlay_panel_flat_projection(slot.widthFraction, slot_aspect(slot), imageAspect),
            eyeIndex);
}

void set_callout(const float seatFromQuad[12], float halfWidth, float halfHeight, const char* pngPath) noexcept {
  std::lock_guard lock(g_calloutMutex);
  if (seatFromQuad == nullptr || pngPath == nullptr || pngPath[0] == '\0' || !(halfWidth > 0.f) ||
      !(halfHeight > 0.f)) {
    g_calloutRequest.valid = false;
    g_calloutActive.store(false, std::memory_order_release);
    return;
  }
  for (int i = 0; i < 12; ++i) {
    g_calloutRequest.seatFromQuad[i] = seatFromQuad[i];
  }
  g_calloutRequest.halfWidth = halfWidth;
  g_calloutRequest.halfHeight = halfHeight;
  g_calloutRequest.pngPath = pngPath;
  g_calloutRequest.setAt = std::chrono::steady_clock::now();
  g_calloutRequest.valid = true;
  g_calloutActive.store(true, std::memory_order_release);
}

void set_watch(const float seatFromQuad[12], float halfWidth) noexcept {
  std::lock_guard lock(g_watchMutex);
  if (seatFromQuad == nullptr || !(halfWidth > 0.f)) {
    g_watchRequest.valid = false;
    g_watchActive.store(false, std::memory_order_release);
    return;
  }
  for (int i = 0; i < 12; ++i) {
    g_watchRequest.seatFromQuad[i] = seatFromQuad[i];
  }
  g_watchRequest.halfWidth = halfWidth;
  g_watchRequest.setAt = std::chrono::steady_clock::now();
  g_watchRequest.valid = true;
  g_watchActive.store(true, std::memory_order_release);
}

static_assert(gfx::kWatchSectionCount == 4);
void set_watch_sections(const std::array<gfx::WatchSection, 4>& sections) noexcept {
  for (size_t i = 0; i < 4; ++i) {
    if (sections[i].view) {
      g_watch.sections[i] = sections[i];
    }
  }
}

void reset_watch_sections() noexcept { g_watch.sections = {}; }

bool watch_raised() noexcept { return g_watchActive.load(std::memory_order_acquire); }

void set_shot_window(const float seatFromQuad[12], float halfWidth) noexcept {
  std::lock_guard lock(g_shotWindowMutex);
  if (seatFromQuad == nullptr || !(halfWidth > 0.f)) {
    g_shotWindowRequest.valid = false;
    g_shotWindowActive.store(false, std::memory_order_release);
    return;
  }
  for (int i = 0; i < 12; ++i) {
    g_shotWindowRequest.seatFromQuad[i] = seatFromQuad[i];
  }
  g_shotWindowRequest.halfWidth = halfWidth;
  g_shotWindowRequest.setAt = std::chrono::steady_clock::now();
  g_shotWindowRequest.valid = true;
  g_shotWindowActive.store(true, std::memory_order_release);
}

bool shot_window_raised() noexcept {
  if (!g_shotWindowActive.load(std::memory_order_acquire)) {
    return false;
  }
  std::lock_guard lock(g_shotWindowMutex);
  return g_shotWindowRequest.valid &&
         std::chrono::steady_clock::now() - g_shotWindowRequest.setAt <= std::chrono::milliseconds(200);
}

void set_shot_window_view(const gfx::WatchSection& view) noexcept {
  if (view.view) {
    g_shotWindow.view = view;
  }
}

void set_partner_pip(const AuroraPartnerPipConfig* config) noexcept {
  std::lock_guard lock(g_partnerPipMutex);
  if (config == nullptr || config->mode == AURORA_PARTNER_PIP_OFF ||
      (config->mode != AURORA_PARTNER_PIP_WORLD_TV && config->mode != AURORA_PARTNER_PIP_HEAD_FLOAT)) {
    g_partnerPipConfig = {};
    g_partnerPipActive.store(false, std::memory_order_release);
    return;
  }
  g_partnerPipConfig = *config;
  g_partnerPipConfig.opacity = std::clamp(config->opacity, 0.12f, 1.0f);
  g_partnerPipActive.store(true, std::memory_order_release);
}

bool partner_pip_active(uint32_t& partnerIndexOut) noexcept {
  if (!g_partnerPipActive.load(std::memory_order_acquire)) {
    return false;
  }
  std::lock_guard lock(g_partnerPipMutex);
  if (g_partnerPipConfig.mode != AURORA_PARTNER_PIP_WORLD_TV &&
      g_partnerPipConfig.mode != AURORA_PARTNER_PIP_HEAD_FLOAT) {
    return false;
  }
  partnerIndexOut = g_partnerPipConfig.partnerIndex;
  return true;
}

void set_partner_pip_view(const gfx::WatchSection& view) noexcept {
  if (view.view) {
    g_partnerPip.view = view;
  }
}
bool has_watch_sections() noexcept { return static_cast<bool>(g_watch.sections[2].view); }

void set_layer_mode(bool enabled) noexcept { g_layerMode.store(enabled, std::memory_order_release); }

bool layer_mode() noexcept { return g_layerMode.load(std::memory_order_acquire); }

bool layer_source(const wgpu::CommandEncoder& encoder, uint32_t width, uint32_t height, stereo::EyeImage& out) noexcept {
  auto& state = g_state;
  const auto format = webgpu::g_graphicsConfig.surfaceConfiguration.format;
  if (width == 0 || height == 0) {
    return false;
  }
  const auto& panel = state.panelSlot;
  if (panel.visible && panel.texture.texture && panel.texture.size.width == width &&
      panel.texture.size.height == height && panel.texture.format == format) {
    out = {.texture = &panel.texture.texture, .view = &panel.texture.view, .size = panel.texture.size, .format = format};
    return true;
  }
  if (!state.transparent.texture || state.transparent.size.width != width ||
      state.transparent.size.height != height || state.transparent.format != format) {
    state.transparent = webgpu::create_render_texture(width, height);
    state.transparentCleared = false;
    if (state.transparent.size.width != width || state.transparent.size.height != height) {
      state.transparent = {};
      return false;
    }
  }
  if (!state.transparentCleared) {
    const std::array attachments{
        wgpu::RenderPassColorAttachment{
            .view = state.transparent.view,
            .loadOp = wgpu::LoadOp::Clear,
            .storeOp = wgpu::StoreOp::Store,
            .clearValue = {.r = 0.0, .g = 0.0, .b = 0.0, .a = 0.0},
        },
    };
    const wgpu::RenderPassDescriptor descriptor{
        .label = "Headset panel layer clear",
        .colorAttachmentCount = attachments.size(),
        .colorAttachments = attachments.data(),
    };
    encoder.BeginRenderPass(&descriptor).End();
    state.transparentCleared = true;
  }
  out = {.texture = &state.transparent.texture, .view = &state.transparent.view, .size = state.transparent.size,
         .format = format};
  return true;
}

void shutdown() noexcept {
  g_state = {};
  g_watch = {};
  g_callout = {};
  g_shotWindow = {};
  g_partnerPip = {};
  g_fade = {};
}

} // namespace aurora::stereo_overlay
