#ifndef AURORA_AURORA_H
#define AURORA_AURORA_H

#ifdef __cplusplus
#include <cstddef>
#include <cstdint>

extern "C" {
#else
#include "stdbool.h"
#include "stddef.h"
#include "stdint.h"
#endif

typedef enum {
  BACKEND_AUTO,
  BACKEND_D3D11,
  BACKEND_D3D12,
  BACKEND_METAL,
  BACKEND_VULKAN,
  BACKEND_OPENGL,
  BACKEND_OPENGLES,
  BACKEND_WEBGPU,
  BACKEND_NULL,
} AuroraBackend;

typedef enum {
  LOG_DEBUG,
  LOG_INFO,
  LOG_WARNING,
  LOG_ERROR,
  LOG_FATAL,
} AuroraLogLevel;

typedef enum {
  AURORA_DISPLAY_MODE_WINDOWED,
  AURORA_DISPLAY_MODE_BORDERLESS,
  AURORA_DISPLAY_MODE_EXCLUSIVE,
} AuroraDisplayMode;

typedef struct {
  int32_t x;
  int32_t y;
} AuroraWindowPos;

typedef struct {
  uint32_t width;
  uint32_t height;

  /**
   * Width of the main GX framebuffer.
   */
  uint32_t fb_width;

  /**
   * Height of the main GX framebuffer.
   */
  uint32_t fb_height;

  /**
   * The size of the framebuffer used to present to the operating system.
   * May differ from fb_width if Aurora is instructed to force an aspect ratio or resolution configuration.
   */
  uint32_t native_fb_width;

  /**
   * The size of the framebuffer used to present to the operating system.
   * May differ from fb_height if Aurora is instructed to force an aspect ratio or resolution configuration.
   */
  uint32_t native_fb_height;
  float scale;
} AuroraWindowSize;

typedef struct SDL_Window SDL_Window;
typedef struct AuroraEvent AuroraEvent;

typedef void (*AuroraLogCallback)(AuroraLogLevel level, const char* module, const char* message, unsigned int len);
typedef void (*AuroraImGuiInitCallback)(const AuroraWindowSize* size);

enum { AURORA_STEREO_EYE_COUNT = 2 };

/**
 * One eye of a stereo frame supplied by the host application.
 *
 * projection is row-major and supplies the OpenXR frustum's X/Y scale and
 * asymmetric-center terms at [0][0], [0][2], [1][1], and [1][2]. Aurora
 * applies those four values to each perspective GX draw while preserving the
 * draw's own depth mapping and renderer depth-range adjustment.
 *
 * viewFromCenter is a row-major affine 3x4 transform from the center-eye view
 * space into this eye's view space. Identity keeps the recorded view and is
 * useful when the game has already applied the eye transform before issuing GX
 * commands. That center-eye space is the game's recorded view space unless
 * aurora_set_stereo_scene_anchor() relocated the camera for the sealed frame,
 * in which case the anchor is composed in for world draws only.
 *
 * Both transforms are ignored in AURORA_STEREO_FRAME_VIRTUAL_SCREEN mode.
 */
typedef struct {
  uint32_t width;
  uint32_t height;
  float projection[16];
  float viewFromCenter[12];
} AuroraStereoEye;

typedef enum {
  // Replay perspective GX draws with the supplied per-eye transforms.
  AURORA_STEREO_FRAME_IMMERSIVE_REPLAY = 0,
  // Copy the completed mono present source to both eye outputs. The OpenXR
  // backend can present these images as a compositor quad layer.
  AURORA_STEREO_FRAME_VIRTUAL_SCREEN = 1,
} AuroraStereoFrameMode;

// aurora_end_frame() uses this sentinel when its caller cannot associate a
// sealed frame with an application safety state. Immersive providers are only
// accepted through aurora_end_frame_tagged() with an exact matching tag.
#define AURORA_STEREO_CONTENT_TAG_UNKNOWN UINT64_MAX

/**
 * VR cockpit overlay: tracked hands and guide lines. Everything is in metres
 * in a seated frame (+X right, +Y up, -Z forward) whose origin is the headset's
 * immersive base position. Aurora draws it per eye after the scene, depth-tested
 * against the scene with the scene's own depth mapping.
 */
enum { AURORA_VR_HAND_JOINT_COUNT = 26 };

typedef struct {
  bool tracked;
  // The headset shows the wearer's own hand, so none is drawn here.
  bool hidden;
  // The hand-tracking joints below are valid: the hand is drawn from them
  // instead of curling from squeeze at seatFromGrip.
  bool jointsValid;
  float squeeze;
  float seatFromGrip[12];
  // XR_EXT_hand_tracking joints in XR_HAND_JOINT_* order, each a row-major 3x4
  // in the seated frame, and their radii in metres.
  float seatFromJoint[AURORA_VR_HAND_JOINT_COUNT][12];
  float jointRadii[AURORA_VR_HAND_JOINT_COUNT];
} AuroraCockpitHand;

typedef struct {
  bool active;
  // World units per metre used to build this packet's eye transforms.
  float unitsPerMeter;
  float eyeFromSeat[AURORA_STEREO_EYE_COUNT][12];
  AuroraCockpitHand hands[2];
} AuroraCockpit;

typedef struct {
  float position[3];
  int16_t joints[4];
  float weights[4];
} AuroraVRHandVertex;

/**
 * Shows the headset settings panel (aurora_imgui_set_stereo_overlay) as the
 * OpenXR backend's own compositor quad layer instead of drawing it into the
 * eyes, so the eye resolution no longer limits its text. The backend then asks
 * for the panel image as an extra stereo target. Any thread.
 */
void aurora_set_stereo_panel_layer(bool enabled);

// Copies optional runtime-provided hand meshes (XR_FB_hand_tracking_mesh, 26
// joints). Null clears to the procedural glove. Bind poses: x,y,z,w,px,py,pz,
// in the space of the mesh's vertices, as xrLocateHandJointsEXT reports poses:
// a hand with tracked joints is skinned with seatFromJoint * inverse(bind).
void aurora_set_vr_hand_mesh(uint32_t hand, const AuroraVRHandVertex* vertices, uint32_t vertexCount,
                             const uint16_t* indices, uint32_t indexCount, const float* bindPoses,
                             const int32_t* parents, uint32_t jointCount);

/**
 * Stereo data for one sealed GX frame. frameToken is opaque to Aurora and is
 * forwarded unchanged to the internal stereo output sink. contentTag must
 * match the tag latched by aurora_end_frame_tagged() for immersive replay.
 */
typedef struct {
  uint64_t frameToken;
  AuroraStereoEye eyes[AURORA_STEREO_EYE_COUNT];
  // Appended to preserve the frameToken/eyes prefix used by older providers.
  AuroraStereoFrameMode mode;
  uint64_t contentTag;
  // Predicted display time converted to std::chrono::steady_clock nanoseconds, 0 when
  // unknown. With VR interpolation, scene playback advances by its steps between
  // packets, never by its absolute value: the eye poses remain predicted for this time
  // even when the runtime looks several game frames ahead.
  uint64_t displayTimeNanos;
  // Optional; inactive when zero-initialised.
  AuroraCockpit cockpit;
  // Immersive replay only: shows the race through a window rather than all
  // around. Each eye keeps what it sees through the 2D layer's screen
  // (aurora_set_stereo_hud_screen's rectangle, on which the 2D layer is then
  // always placed), with premultiplied alpha 1 there, and is transparent black
  // everywhere else, for the host's compositor to show its own background
  // (the room, on a headset with passthrough) around it.
  bool window;
  // The compositor's predicted display period in nanoseconds, 0 when unknown. Scene
  // playback trusts a step between display times only when it is whole periods.
  uint64_t displayPeriodNanos;
  // displayTimeNanos is the compositor's presentation slot for this image (visionOS's
  // CompositorServices), not a prediction whose horizon can move (Virtual Desktop's):
  // scene playback follows its steps even for an image rendered late.
  bool exactDisplayTimes;
} AuroraStereoFrame;

/**
 * Called on Aurora's frame worker immediately before a GX frame is sealed.
 * Return false to render that logical frame in mono only. The callback must
 * be non-blocking and must not call back into Aurora.
 */
typedef bool (*AuroraStereoFrameProvider)(uint32_t logicalFrame, AuroraStereoFrame* frame, void* userdata);

// Wake retained stereo replay after publishing a packet. The provider remains
// non-blocking, and all OpenXR calls stay on the application's pacing thread.
void aurora_notify_stereo_frame();

typedef struct {
  const char* appName;
  const char* userPath;
  const char* cachePath;
  // Read-only application resources. Defaults to SDL_GetBasePath(), which is
  // where release builds place initial_pipeline_cache.db.
  const char* resourcesPath;
  AuroraBackend desiredBackend;
  uint32_t msaa;
  // Samples per pixel of the stereo eye images only (1 or 4; 0 = 1). The game's own framebuffer stays at msaa:
  // its depth copies cannot read a multisampled target.
  uint32_t eyeMsaa;
  uint16_t maxTextureAnisotropy;
  // Desktop window only: present with Fifo, at most once per display refresh, dropping surplus
  // frames instead of blocking the producer. Off keeps the non-blocking mode (Immediate, else
  // Mailbox; see best_present_mode). Never applies while a stereo frame provider (an OpenXR
  // session) is registered: the headset paces itself and its eyes share the queue with the mirror.
  bool vsync;
  bool startFullscreen;
  bool allowJoystickBackgroundEvents;
  bool pauseOnFocusLost;
  bool allowTextureReplacements;
  bool allowTextureDumps;
  bool disableCopyFilter;
  // When false, Aurora centers the first window. When true, windowPosX/Y are restored verbatim,
  // including negative coordinates on monitors left of or above the primary display.
  bool hasWindowPosition;
  int32_t windowPosX;
  int32_t windowPosY;
  uint32_t windowWidth;
  uint32_t windowHeight;
  void* iconRGBA8;
  uint32_t iconWidth;
  uint32_t iconHeight;
  AuroraLogCallback logCallback;
  AuroraLogLevel logLevel;
  AuroraImGuiInitCallback imGuiInitCallback;

  /*
   * The size of the GameCube's main memory, or MEM1 on the Wii.
   * Note that it will not be allocated at the exact 0x80000000 address, as that cannot be guaranteed.
   * This can be set to 0 to disable allocating this region.
   */
  uint32_t mem1Size;

  /*
   * The size of the GameCube's ARAM, or MEM2 on the Wii.
   * This can be set to 0 to disable allocating this region.
   */
  uint32_t mem2Size;

  // Optional directory for the portable GX pipeline database. When null, the
  // database is stored in cachePath with Dawn's machine-specific cache.
  const char* pipelineCachePath;

  // Enables renderer features needed by an external XR compositor. The normal
  // desktop path is unchanged when false.
  bool xrInterop;
  // Asks for fragment density maps on the Vulkan device, for foveated eye
  // rendering (aurora_set_stereo_foveation). Only a Dawn built with Aurora's
  // patches has them (the Quest build). Every render pipeline is then built to
  // run under a density map, so set it only when foveation may be used.
  bool xrFragmentDensityMap;
  // Optional OpenXR-selected D3D adapter. Supplying the runtime's LUID before
  // device creation keeps Dawn and the compositor on the same physical GPU.
  bool hasD3D12AdapterLuid;
  uint32_t d3d12AdapterLuidLow;
  int32_t d3d12AdapterLuidHigh;

  // Keeps the window hidden for the whole run without pausing rendering.
  bool startHidden;
} AuroraConfig;

typedef enum {
  AURORA_INITIALIZATION_SUCCESS = 0,
  AURORA_INITIALIZATION_GRAPHICS_UNAVAILABLE = 1,
} AuroraInitializationStatus;

typedef struct {
  AuroraBackend backend;
  const char* userPath;
  const char* cachePath;
  SDL_Window* window;
  AuroraWindowSize windowSize;
  AuroraInitializationStatus initializationStatus;
  // On failure, owned by SDL on the calling thread. Copy before another SDL call.
  const char* initializationError;
} AuroraInfo;

AuroraInfo aurora_initialize(int argc, char* argv[], const AuroraConfig* config);
void aurora_shutdown();
const AuroraEvent* aurora_update();
bool aurora_begin_frame();
void aurora_end_frame();
// Seal the current frame with an opaque application safety tag. Aurora rejects
// an immersive provider packet unless its contentTag matches this exact frame.
void aurora_end_frame_tagged(uint64_t contentTag);
// aurora_end_frame_tagged() plus the host-owned ImGui frame to present with it (the handle from
// aurora_imgui_host_frame_end(), which this call consumes; NULL presents no host ImGui frame).
void aurora_end_frame_ex(uint64_t contentTag, void* imguiFrame);
// When the host pumps SDL events itself (aurora_update() on the window's thread) and drives
// begin/end frame from another thread, this stops those calls from pumping events.
void aurora_set_host_event_pump(bool hostPumps);
typedef void (*AuroraFrameLogCallback)(char* buffer, uint32_t bufferSize, double windowSeconds,
                                       uint32_t frames);
// Called with each five-second frame-rate log window (where that log is enabled); a non-empty
// buffer is logged as one extra line.
void aurora_set_frame_log_callback(AuroraFrameLogCallback callback);
/**
 * Relocates the immersive camera for the frame about to be sealed.
 *
 * anchorFromScene is a row-major affine 3x4 transform from the game's recorded
 * view space into the view space the headset should render from, in world
 * units. Identity keeps the recorded camera, which is the default and the
 * behaviour of every frame that does not call this.
 *
 * Perspective draws carry the recorded camera in their own position matrices,
 * so they are replayed through viewFromCenter * anchorFromScene. The 2D virtual
 * screen is defined in the relocated camera's space and keeps viewFromCenter.
 *
 * This is latched by the next aurora_end_frame*(), then cleared: the anchor
 * belongs to the guest frame that produced the GX content, so it must be
 * published per frame from the producer thread rather than by the stereo
 * provider, which cannot know which frame will consume its packet.
 */
void aurora_set_stereo_scene_anchor(const float anchorFromScene[12]);
// As above, also naming the world units per metre the anchor was built with.
// The sealed frame then owns that scale: each eye's head/IPD translation is
// rescaled from the packet's AuroraCockpit::unitsPerMeter to it.
void aurora_set_stereo_scene_anchor_scaled(const float anchorFromScene[12], float unitsPerMeter);

// Recorded world-to-view camera, copied on the GX thread beside the scene anchor.
// Null disables camera-separated interpolation for this frame.
void aurora_set_stereo_scene_view(const float viewFromWorld[12]);
// Select Player 1's subview for immersive replay of 2-4 local screens.
// Producer-thread, per-frame metadata, consumed by the next end_frame call.
// One (the default) keeps full-frame replay. Desktop rendering is unaffected.
void aurora_set_stereo_local_player_count(uint32_t count);
// Select which local player's subview immersive replay shows (0..3, default 0). Producer-thread,
// per-frame metadata, consumed by the next end_frame call, like the player count above.
void aurora_set_stereo_local_player_index(uint32_t index);
// Split axis for 2 local players (default 0): 0 = horizontal top/bottom (MKW), 1 = vertical
// left/right (WSR 2P). Producer-thread, per-frame metadata, consumed by the next end_frame call.
void aurora_set_stereo_split_axis(uint32_t axis);
// Producer-thread, per-frame metadata, consumed by the next end_frame call: up to 4 rectangles
// (left, top, width, height as fractions of the displayed frame) whose draws are left out of the
// immersive per-eye replay (picture-in-picture insets that would otherwise be re-projected into the
// world). Desktop rendering is unaffected. count 0 clears.
void aurora_set_stereo_excluded_subviews(const float* rects, uint32_t count);
// Whether the eyes show 3D models that the game draws in a small viewport of its own once its 2D HUD has begun (a
// gauge's arrow), at their place on the HUD. Off (the default) leaves such views out. Kept until changed.
void aurora_set_stereo_hud_models(bool shown);
// Producer-thread, per-frame metadata, consumed by the next end_frame call: how far this frame's immersive eyes are
// darkened to black after everything else was drawn into them (0 = not at all, 1 = black). For teleports.
void aurora_set_stereo_fade(float amount);
// Immersive replay: the wrist panel, a hologram-tinted quad over each eye showing the draws the game
// tagged for it (GX_LOAD_AURORA_DRAW_TAG, see AURORA_WATCH_TAG_*): the two text lines on top, the map
// below. Each section is rendered on its own into an offscreen texture (gfx::render_watch), so nothing
// else of the frame shows through, and keeps its last picture while the game does not draw it.
// seatFromQuad: row-major 3x4, in the seated frame of the cockpit hands (metres); the quad spans
// +-halfWidth along its X column and its height follows the sections' aspect. Republish every frame;
// it lapses 200 ms after the last call, and null clears it. Any thread.
void aurora_set_stereo_watch_quad(const float seatFromQuad[12], float halfWidthMeters);
// The boxes of the wrist panel's two line sections, in layout units: { width1, height1, width2, height2 }; null =
// the default 232 x 34 for both (ViiSports Golf). A change also drops the panel's kept pictures. Any thread.
void aurora_set_stereo_watch_lines(const float sizes[4]);
// Immersive replay: a flat textured 3D quad in the seated frame (metres), loaded from a PNG file
// (cached by path; relative paths are resolved under AuroraConfig::userPath if not found in CWD).
// seatFromQuad: row-major 3x4; quad spans +-halfWidth along X and +-halfHeight along Y.
// Republish every frame; lapses 200 ms after the last call, and null clears it. Any thread.
void aurora_set_stereo_callout_quad(const float seatFromQuad[12], float halfWidthMeters, float halfHeightMeters,
                                    const char* pngPath);
// The wrist panel's shot view (ViiSports Golf, 2026-12-18): while enabled, the top of the panel shows the
// frame as the flat screen would (every recorded EFB pass replayed with its own mono transforms into a
// small texture), above the text lines and the map. Costs a second replay of the frame while it is on and
// the panel is raised, so enable it only when wanted. Any thread.
void aurora_set_stereo_watch_shot_view(bool enabled);
// The floating shot window (ViiSports Golf / Frisbee Golf, 2026-12-21): a quad posed in seat space (metres,
// row-major 3x4, spans +-halfWidth along X; its height follows the frame's aspect) showing the frame's
// full-screen perspective draws through the game's own camera (no 2D HUD, no inset map), framed by a
// Wii light blue border. Costs a second replay of the frame while shown. Republish every frame; lapses
// 200 ms after the last call, and null clears it. Any thread.
void aurora_set_stereo_shot_window(const float seatFromQuad[12], float halfWidthMeters);

typedef enum AuroraPartnerPipMode {
  AURORA_PARTNER_PIP_OFF = 0,
  AURORA_PARTNER_PIP_WORLD_TV = 1,
  AURORA_PARTNER_PIP_HEAD_FLOAT = 2,
} AuroraPartnerPipMode;

typedef struct AuroraPartnerPipConfig {
  uint32_t mode;
  uint32_t partnerIndex;
  float opacity;
  float widthMeters;
  float distanceMeters;
  float offsetX;
  float offsetY;
  float worldSeatFromQuad[12];
  uint32_t useCustomWorldPose;
} AuroraPartnerPipConfig;

void aurora_set_stereo_partner_pip(const AuroraPartnerPipConfig* config);
// Draw tags (the u8 after GX_LOAD_AURORA_DRAW_TAG): the panel's map, its first and second text line.
// The map section also takes the untagged draws whose viewport lies inside the tagged map's bounds.
#define AURORA_WATCH_TAG_MAP 1u
#define AURORA_WATCH_TAG_LINE1 2u
#define AURORA_WATCH_TAG_LINE2 3u
#define AURORA_WATCH_TAG_LINE3 4u
// Immersive replay: flat ribbons drawn with the cockpit hands (depth-tested against the scene), e.g. a
// golf aim line on the ground. seatPoints: segmentCount pairs of points (x,y,z, x,y,z) in the seated
// frame of the cockpit hands (metres), at most 64 segments; each ribbon lies flat in that frame's
// horizontal plane, halfWidthMeters to either side. color: RGB 0..1, opaque. Republish every frame; it
// lapses 200 ms after the last call, and null or a count of 0 clears it. Any thread.
void aurora_set_stereo_guide_segments(const float* seatPoints, uint32_t segmentCount, float halfWidthMeters,
                                      const float color[3]);
// The same flat ribbons with a colour per segment (colors: segmentCount RGB triples), on their own
// channel: 0 is the one aurora_set_stereo_guide_segments uses, 1..7 are free (e.g. a golf power meter; ViiSports
// uses 6 for the menu pointer beam and 7 for the Bowling hall walls).
// At most 96 segments per channel; each channel lapses 200 ms after its last call.
// flags: AURORA_GUIDE_TUBE draws thin tubes instead of flat ribbons (seen from any side), with a radius
// of halfWidthMeters radians times the segment's distance from the seat origin (at least 4 mm).
#define AURORA_GUIDE_TUBE 1u
// AURORA_GUIDE_LIFT: flat ribbons moved 5 cm toward the viewer along each line of sight, so uneven
// ground up to that much above them does not cut into them (their place on screen is unchanged).
#define AURORA_GUIDE_LIFT 2u
// AURORA_GUIDE_ON_TOP: drawn last in the overlay at the nearest depth, never hidden by the scene.
#define AURORA_GUIDE_ON_TOP 4u
// AURORA_GUIDE_TRANSLUCENT: alpha-blended guide tube/ribbon (no depth write, no stencil write;
// when combined with AURORA_GUIDE_TUBE, halfWidthMeters is the constant tube radius in metres).
#define AURORA_GUIDE_TRANSLUCENT 8u
// AURORA_GUIDE_QUAD: each segment's two points are opposite corners of a solid two-sided quad (ViiSports
// Bowling hall walls). Corners at different heights: a vertical quad on the line between them. Same height:
// a horizontal quad with edges along the seat's X and Z. halfWidthMeters is unused.
#define AURORA_GUIDE_QUAD 16u
// AURORA_GUIDE_WOOD (with AURORA_GUIDE_QUAD): the quads are shaded with a procedural striped wood pattern (like the
// Bowling hall ceiling) instead of their colour.
#define AURORA_GUIDE_WOOD 32u
// AURORA_GUIDE_SMOOTH (with AURORA_GUIDE_TUBE): the segments form one line (each starts where the one before ends),
// drawn as a single smooth curved tube with blended colours instead of separate tubes.
#define AURORA_GUIDE_SMOOTH 64u
void aurora_set_stereo_guide_ribbons(uint32_t channel, const float* seatPoints, const float* colors,
                                     uint32_t segmentCount, float halfWidthMeters, uint32_t flags);
// ViiSports (Wii Sports Resort's skydive, scene 17): the game draws the far world, resets the depth buffer with a
// full-screen depth-only quad, then draws the near world with the same camera. With this on, the stereo eyes
// clear their depth there and keep the second layer in the world, instead of taking the quad for the start of
// the 2D layer; full-frame perspective draws with another projection (lens flare, placed for the game's
// camera) are left out of the eyes.
void aurora_set_stereo_layered_world(bool layered);
// TEMP diagnostics: log the render-pass structure of the next `frames` frames (max 8).
void aurora_request_frame_structure_dump(uint32_t frames);
// TEMP (ViiSports Table Tennis shadows): skip perspective draws that sample a fresh 128x128 R8 EFB copy (the
// EGG ShadowTexture overlays laid on the ground), to tell whether they draw the dark circle.
void aurora_set_skip_shadow_overlays(bool skip);
// ViiSports (Quest memory): ask the GX thread to drop its cached texture conversions at its next texture
// invalidation (call on a scene change). Textures still in use are converted again on their next use.
void aurora_request_texture_cache_trim(void);
// TEMP (ViiSports Quest memory): live GPU textures (count, bytes) and texture cache sizes.
void aurora_texture_memory_stats(int64_t* liveCount, int64_t* liveBytes, uint32_t* texObjCache,
                                 uint32_t* staticCache, uint32_t* copyCache);
typedef void (*AuroraFrameWorkerWaitCallback)();
// Called from the producer thread at bounded intervals while Aurora waits for
// the asynchronous frame worker. The callback must not enter Aurora.
void aurora_set_frame_worker_wait_callback(AuroraFrameWorkerWaitCallback callback);
// Registering nullptr restores the ordinary mono-only render path. Replace or
// unregister a provider only while Aurora's frame worker is idle.
void aurora_set_stereo_frame_provider(AuroraStereoFrameProvider provider, void* userdata);
void aurora_wait_for_frame_worker();
bool aurora_wait_for_frame_worker_for(uint32_t timeoutMicros);
// Producer-thread shutdown barrier. If an asynchronous cycle is waiting for
// the next begin-frame permission, grant that permission and wait until the
// worker is fully done. Unlike aurora_wait_for_frame_worker(), this is safe in
// the gap between aurora_end_frame() and aurora_begin_frame().
void aurora_quiesce_frame_worker();
// Persists the renderer's pipeline caches now (Dawn's Vulkan pipeline cache, then the queued
// pipeline recipes) and returns once they are on disk. Dawn holds the GPU device while it
// serializes its cache, so a race would see that part as a stall: call it at a race exit, when
// the session loses focus, or before ending the process.
void aurora_store_pipeline_caches();
// The same store on a background thread, returning at once, for a caller that must not wait
// (the XR pacing thread at a race exit). The device is still held while Dawn serializes.
void aurora_request_pipeline_cache_store();
// Allows the pipeline compiler to store the caches itself, rate-limited, whenever a first-use
// burst completes. Off by default; enable it while a stall is acceptable, such as in menus.
void aurora_set_pipeline_cache_idle_store(bool allowed);
// The Linux thread id of Aurora's frame worker, or 0 before it runs and where there is none.
// Android's OpenXR runtime takes it as a scheduling hint (XR_KHR_android_thread_settings).
uint32_t aurora_get_frame_worker_native_thread_id(void);
// Absolute schedule for the next sealed frame, on steady_clock: baseNanos anchors the group and
// intervalNanos is the period, so slot k of N+1 fires at base + k*interval/(N+1). Zeros clear it.
void aurora_set_present_schedule(uint64_t baseNanos, uint64_t intervalNanos);
// Reports whether the frame about to be sealed met its display boundary. Interpolation sizes its
// slot group from this, backing off after misses. Only paced presents may report.
void aurora_report_producer_paced(bool paced);
void aurora_request_frame_capture(uint32_t frame, const char* outputPath);
bool aurora_flush_efb_copies_to_ram();
bool aurora_flush_efb_copy_to_ram(void* dest);

void aurora_set_log_level(AuroraLogLevel level);
void aurora_set_pause_on_focus_lost(bool value);
void aurora_set_background_input(bool value);
void aurora_set_display_mode(AuroraDisplayMode mode);
AuroraDisplayMode aurora_get_display_mode();
// The window has the shape of the mirrored headset view; its size is not the player's choice.
bool aurora_window_aspect_locked();
// See AuroraConfig.vsync. Takes effect at the next frame boundary.
void aurora_enable_vsync(bool enabled);
SDL_Window* aurora_get_window();

typedef enum {
  AURORA_METALFX_DISABLED,
  AURORA_METALFX_UNSUPPORTED,
  AURORA_METALFX_NOT_UPSCALING,
  AURORA_METALFX_ACTIVE,
  AURORA_METALFX_ERROR,
} AuroraMetalFXStatus;

// Changes are consumed at the next sealed frame boundary. MetalFX only applies
// when both source dimensions are smaller than the aspect-fitted output.
void aurora_set_metalfx_spatial(bool enabled);
bool aurora_get_metalfx_spatial();
bool aurora_is_metalfx_spatial_supported();
AuroraMetalFXStatus aurora_get_metalfx_status();

AuroraBackend aurora_get_backend();
const AuroraBackend* aurora_get_available_backends(size_t* count);

#ifdef __cplusplus
}
#endif

#endif
