#include "settings_overlay.h"
#include "audio_backend.h"
#include "aurora_events.h"
#include "controller_button_names.h"
#include "controller_mapping_wizard.h"
#include "input_bindings.h"
#include "game_graphics_options.h"
#include "log_export.h"
#include "music_attenuation.h"
#include "netplay/wsr_netplay.h"
#include "runtime_config.h"
#include "runtime_log.h"
#include "vr/camera_toggle.h"
#include "vr/mkw_vr_culling.h"
#include "vr/mkw_vr_first_person.h"
#include "vr/mkw_vr_policy.h"
#include "vr/openxr_diagnostics.h"
#include "vr/openxr_driving.h"
#include "vr/openxr_integration.h"
#include "vr/openxr_settings_panel.h"
#include "vr/openxr_wii_remote.h"
#include "wii_remote_input.h"
#include "resort_wiimote.h"

#include <aurora/imgui.h>
#include <imgui.h>
#include <SDL3/SDL_dialog.h>
#include <SDL3/SDL_error.h>
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_mouse.h>
#include <SDL3/SDL_scancode.h>
#include <SDL3/SDL_surface.h>
#include <SDL3/SDL_timer.h>
#include <SDL3/SDL_video.h>

#include <array>
#include <algorithm>
#include <atomic>
#include <unordered_map>
#include <cctype>
#include <cfloat>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <exception>
#include <cstdio>
#include <filesystem>
#include <iomanip>
#include <limits>
#include <locale>
#include <iostream>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#else
#include <unistd.h>
#endif

#include <dolphin/pad.h>

extern "C" void PAD_HLE_SetRumbleEnabled(bool enabled);
#include <dolphin/vi.h>
#include <aurora/aurora.h>
#include <aurora/gfx.h>

extern "C" int g_gxFrameCount;

// Defined in runtime/src/hle/audio/ax_mix.cpp. That header is private to the HLE
// directory and is not on this target's include path.
namespace AxDspHle {
void SetMixWorkerEnabled(bool enabled);
}

namespace settings_overlay {
namespace {

const char* GraphicsApiDisplayName() {
    switch (aurora_get_backend()) {
    case BACKEND_D3D11: return "Direct3D 11";
    case BACKEND_D3D12: return "Direct3D 12";
    case BACKEND_METAL: return "Metal";
    case BACKEND_VULKAN: return "Vulkan";
    case BACKEND_OPENGL: return "OpenGL";
    case BACKEND_OPENGLES: return "OpenGL ES";
    case BACKEND_WEBGPU: return "WebGPU";
    case BACKEND_NULL: return "Null";
    case BACKEND_AUTO: return "Automatic";
    }
    return "Unknown";
}

// Fixed widths in the menus are written for the desktop bar's 13 px font. The
// headset's settings panel draws the same menus with a larger one.
float Scaled(float pixels) {
    return pixels * ImGui::GetFontSize() / 13.0f;
}

bool g_topBarVisible = false;
bool g_exitPromptOpen = false;
bool g_rumbleEnabled = RuntimeConfigFile::RumbleEnabled(true);
int g_controllerPort = 0;
float g_resolutionScale = RuntimeConfigFile::ResolutionMultiplier(1.0f);
int g_audioVolumePercent = static_cast<int>(std::lround(RuntimeConfigFile::AudioVolume(1.0f) * 100.0f));
int g_musicVolumePercent = static_cast<int>(std::lround(RuntimeConfigFile::MusicVolume(1.0f) * 100.0f));
int g_soundEffectsVolumePercent =
    static_cast<int>(std::lround(RuntimeConfigFile::SoundEffectsVolume(1.0f) * 100.0f));
int g_uiVolumePercent = static_cast<int>(std::lround(RuntimeConfigFile::UiVolume(1.0f) * 100.0f));
int g_voicesVolumePercent = static_cast<int>(std::lround(RuntimeConfigFile::VoicesVolume(1.0f) * 100.0f));
bool g_audioMuted = RuntimeConfigFile::AudioMuted(false);
int32_t g_muteHotkey = RuntimeConfigFile::MuteHotkey(SDL_SCANCODE_BACKSLASH);
bool g_audioMixWorker = RuntimeConfigFile::AudioMixWorkerEnabled(true);
bool g_attenuateMusicWhenMediaPlays = RuntimeConfigFile::AttenuateMusicWhenMediaPlays(false);
int g_frameInterpolationMode = [] {
    switch (RuntimeConfigFile::FrameInterpolationFps(0)) {
    case 120:
        return 1;
    case 180:
        return 2;
    default:
        return 0;
    }
}();
int g_displayMode = [] {
    const std::string mode = RuntimeConfigFile::DisplayMode("windowed");
    if (mode == "borderless") {
        return static_cast<int>(AURORA_DISPLAY_MODE_BORDERLESS);
    }
    if (mode == "exclusive") {
        return static_cast<int>(AURORA_DISPLAY_MODE_EXCLUSIVE);
    }
    return static_cast<int>(AURORA_DISPLAY_MODE_WINDOWED);
}();
bool g_skipUnreadyPipelines = RuntimeConfigFile::SkipUnreadyPipelines(true);
bool g_vsync = RuntimeConfigFile::Vsync();
bool g_disableCopyFilter = RuntimeConfigFile::DisableCopyFilter(true);
bool g_showFps = RuntimeConfigFile::ShowFps();
bool g_vrHudVirtualScreen = RuntimeConfigFile::VrHudVirtualScreen(true);
// Race view: Immersive, Immersive window or Flat screen (RuntimeConfigFile::VrRaceView), and
// Flat Screen mode as the flag the race view rows below are disabled by.
int g_vrRaceView = static_cast<int>(RuntimeConfigFile::GetVrRaceView());
bool g_vrFlatScreen = g_vrRaceView == static_cast<int>(RuntimeConfigFile::VrRaceView::FlatScreen);
constexpr std::array<const char*, 3> kVrRaceViewLabels{"Immersive", "Immersive window", "Flat screen"};
#if defined(MKW_PLATFORM_VISIONOS)
// The Vision Pro shows the room through a mixed-immersion space (the provider blends the layers
// over the surroundings). Passthrough is off on the Quest.
bool g_vrPassthrough = RuntimeConfigFile::VrPassthrough();
#endif
#if defined(__ANDROID__) || defined(MKW_PLATFORM_VISIONOS)
bool g_vrHandTracking = RuntimeConfigFile::VrHandTracking();
#endif
#if defined(__ANDROID__)
// Menu labels for the foveation levels, index-matched to RuntimeConfigFile::kVrFoveationLevels and to
// aurora_set_stereo_foveation.
constexpr std::array<const char*, 4> kVrFoveationLabels{"Off", "Low", "Medium", "High"};
static_assert(kVrFoveationLabels.size() == RuntimeConfigFile::kVrFoveationLevels.size());
int g_vrFoveation = static_cast<int>(RuntimeConfigFile::VrFoveationLevelIndex(RuntimeConfigFile::VrFoveation()));
#endif
// Menu labels for the cameras, index-matched to mkw::vr::CameraMode.
constexpr std::array<const char*, 2> kVrCameraModeLabels{"Game camera", "First person"};
static_assert(static_cast<int>(mkw::vr::CameraMode::Game) == 0);
static_assert(static_cast<int>(mkw::vr::CameraMode::FirstPerson) == 1);
bool g_vrRealArms = RuntimeConfigFile::VrRealArms();
bool g_vrFirstPersonToggleClick = RuntimeConfigFile::VrFirstPersonToggleClick();
// Set from any thread by the right-thumbstick click, applied on the game thread.
std::atomic<bool> g_firstPersonToggleRequested{false};
// Per physical gamepad; the VR controllers keep theirs on the XR side.
std::unordered_map<SDL_JoystickID, mkw::vr::ClickToggle> g_gamepadFirstPersonClicks;
bool g_vrObjectCulling = RuntimeConfigFile::VrObjectCulling();
constexpr std::array<uint32_t, 6> kVrInterpolationFps{0, 1, 72, 80, 90, 120};
constexpr std::array<const char*, 6> kVrInterpolationLabels{"Off", "Auto", "72", "80", "90", "120"};
int VrFrameInterpolationModeFromConfig() {
    const auto value = RuntimeConfigFile::VrFrameInterpolationFps();
    return static_cast<int>(std::find(kVrInterpolationFps.begin(), kVrInterpolationFps.end(), value) -
                            kVrInterpolationFps.begin());
}
int g_vrFrameInterpolationMode = VrFrameInterpolationModeFromConfig();
// [vr] refresh_rate as the menu offers it; 0 is the headset's own rate.
constexpr std::array<uint32_t, 5> kVrRefreshRates{0, 72, 80, 90, 120};
constexpr std::array<const char*, 5> kVrRefreshRateLabels{"Headset default", "72 Hz", "80 Hz", "90 Hz", "120 Hz"};
int VrRefreshRateFromConfig() {
    const auto value = RuntimeConfigFile::VrRefreshRate();
    const auto it = std::find(kVrRefreshRates.begin(), kVrRefreshRates.end(), value);
    return it == kVrRefreshRates.end() ? 0 : static_cast<int>(it - kVrRefreshRates.begin());
}
int g_vrRefreshRate = VrRefreshRateFromConfig();
bool g_openxrDiagnosticsLogging = RuntimeConfigFile::DiagnosticsOpenXRLogging(false);
// Config spellings and menu labels for the desktop mirror, index-matched to
// AuroraStereoMirrorView so the combo selection converts to either directly.
constexpr std::array<const char*, 5> kVrMirrorViewNames{"normal", "both", "left", "right", "none"};
constexpr std::array<const char*, 5> kVrMirrorViewLabels{"Normal", "Both eyes", "Left eye", "Right eye", "None"};
static_assert(kVrMirrorViewNames.size() == kVrMirrorViewLabels.size());
static_assert(static_cast<int>(AURORA_STEREO_MIRROR_NORMAL) == 0);
static_assert(static_cast<int>(AURORA_STEREO_MIRROR_BOTH_EYES) == 1);
static_assert(static_cast<int>(AURORA_STEREO_MIRROR_LEFT_EYE) == 2);
static_assert(static_cast<int>(AURORA_STEREO_MIRROR_RIGHT_EYE) == 3);
static_assert(static_cast<int>(AURORA_STEREO_MIRROR_NONE) == 4);
int VrMirrorViewFromConfig() {
    const std::string mode = RuntimeConfigFile::VrMirrorView();
    for (size_t i = 0; i < kVrMirrorViewNames.size(); ++i) {
        if (mode == kVrMirrorViewNames[i]) {
            return static_cast<int>(i);
        }
    }
    return 0;
}
int g_vrMirrorView = VrMirrorViewFromConfig();
#if !defined(__ANDROID__)
bool g_vrRecordingMode = RuntimeConfigFile::VrRecordingMode();
bool g_vrRecordingSteady = RuntimeConfigFile::VrRecordingSteady();
int g_vrRecordingHeightPercent = static_cast<int>(std::lround(RuntimeConfigFile::VrRecordingHeight() * 100.0f));
#endif
// The settings recording mode lowers, and its desktop picture.
void ApplyVrRecordingMode() {
    mkw::vr::OpenXRSetRenderScale(RuntimeConfigFile::VrActiveRenderScale());
    mkw::vr::OpenXRSetFrameInterpolationFps(RuntimeConfigFile::VrActiveFrameInterpolationFps());
    aurora_set_stereo_recording(RuntimeConfigFile::VrRecordingMode(), RuntimeConfigFile::VrRecordingHeight(),
                                RuntimeConfigFile::VrRecordingSteady());
}
// Config spellings and menu labels for the VR controllers, index-matched to
// mkw::vr::OpenXRControllerMode.
constexpr std::array<const char*, 3> kVrControllerModeNames{"wii_remote", "gamepad", "none"};
constexpr std::array<const char*, 3> kVrControllerModeLabels{"Wii Remote + Nunchuk", "Gamepad", "None"};
static_assert(static_cast<int>(mkw::vr::OpenXRControllerMode::WiiRemote) == 0);
static_assert(static_cast<int>(mkw::vr::OpenXRControllerMode::Gamepad) == 1);
static_assert(static_cast<int>(mkw::vr::OpenXRControllerMode::None) == 2);
int g_vrControllerMode = [] {
    const std::string mode = RuntimeConfigFile::VrControllerMode();
    for (size_t i = 0; i < kVrControllerModeNames.size(); ++i) {
        if (mode == kVrControllerModeNames[i]) {
            return static_cast<int>(i);
        }
    }
    return 0;
}();
// [netplay] settings-panel edits, seeded from Config.toml with the same
// role-aware defaults RuntimeMain uses (host listens on 27888 as player 0;
// client on 27889 as player 1). The live session (mkw::netplay::GetConfig())
// is only read for the status readout; edits are saved to Config.toml and
// apply on the next launch, when RuntimeMain reads the section again.
// Config spellings and menu labels are index-matched to mkw::netplay::Role.
constexpr std::array<const char*, 3> kNetplayRoleNames{"off", "host", "client"};
constexpr std::array<const char*, 3> kNetplayRoleLabels{"Off", "Host", "Client"};
static_assert(static_cast<int>(mkw::netplay::Role::Off) == 0);
static_assert(static_cast<int>(mkw::netplay::Role::Host) == 1);
static_assert(static_cast<int>(mkw::netplay::Role::Client) == 2);
int NetplayRoleFromConfig() {
    const std::string role = RuntimeConfigFile::NetplayRole("off");
    for (size_t i = 0; i < kNetplayRoleNames.size(); ++i) {
        if (role == kNetplayRoleNames[i]) {
            return static_cast<int>(i);
        }
    }
    return 0;
}
int g_netplayRole = NetplayRoleFromConfig();
std::string g_netplayPeerHost = RuntimeConfigFile::NetplayPeerHost();
int g_netplayLocalPort =
    static_cast<int>(RuntimeConfigFile::NetplayLocalPort(g_netplayRole == 2 ? 27889 : 27888));
int g_netplayPeerPort =
    static_cast<int>(RuntimeConfigFile::NetplayPeerPort(g_netplayRole == 2 ? 27888 : 27889));
int g_netplayPlayerIndex =
    static_cast<int>(RuntimeConfigFile::NetplayPlayerIndex(g_netplayRole == 2 ? 1 : 0));
int g_netplayPlayerCount =
    static_cast<int>(RuntimeConfigFile::NetplayPlayerCount(g_netplayRole == 0 ? 1 : 2));
int g_netplayInputDelay = static_cast<int>(RuntimeConfigFile::NetplayInputDelay(2));
std::string DefaultNetplayRoomName() {
    std::string configured = RuntimeConfigFile::NetplayRoomName("");
    if (!configured.empty()) {
        return configured;
    }
#if defined(_WIN32)
    char hostBuf[64]{};
    DWORD hostLen = static_cast<DWORD>(sizeof(hostBuf));
    if (::GetComputerNameA(hostBuf, &hostLen) && hostLen > 0) {
        std::string name = std::string("Cabina ") + std::string(hostBuf, hostLen);
        if (name.size() > 28) {
            name.resize(28);
        }
        return name;
    }
#endif
    return mkw::netplay::LocalPlatformKind() == mkw::netplay::PlatformKind::Quest
               ? "Cabina Quest"
               : "Cabina PC VR";
}
std::string g_netplayRoomName = DefaultNetplayRoomName();
int g_netplayChannel = static_cast<int>(
    std::min<uint32_t>(RuntimeConfigFile::NetplayChannel(0), mkw::netplay::kChannelCount - 1u));
bool g_netplayShowLobby = RuntimeConfigFile::NetplayShowLobby(true);
std::string g_netplaySaveStatus;
int g_partnerTvMode = static_cast<int>(
    std::min<uint32_t>(RuntimeConfigFile::NetplayPartnerTvMode(0u), 2u));
float g_partnerTvOpacity = std::clamp(RuntimeConfigFile::NetplayPartnerTvOpacity(0.55f), 0.15f, 1.0f);
float g_partnerTvWidth = std::clamp(RuntimeConfigFile::NetplayPartnerTvWidth(0.85f), 0.35f, 2.50f);
float g_partnerTvDistance = std::clamp(RuntimeConfigFile::NetplayPartnerTvDistance(1.85f), 0.80f, 5.00f);
float g_partnerTvOffsetX = std::clamp(RuntimeConfigFile::NetplayPartnerTvOffsetX(0.62f), -2.00f, 2.00f);
float g_partnerTvOffsetY = std::clamp(RuntimeConfigFile::NetplayPartnerTvOffsetY(0.38f), -1.20f, 1.50f);
std::string g_vrPerfBoostStatus;
ImFont* g_wuhuDesktopFont = nullptr;
ImFont* g_wuhuVrFont = nullptr;
ImTextureID g_wuhuBgTexture = 0;
uint32_t g_wuhuBgWidth = 0;
uint32_t g_wuhuBgHeight = 0;
bool g_wuhuBgLoadedAttempted = false;
ImTextureID g_wuhuEmblemTexture = 0;
uint32_t g_wuhuEmblemWidth = 0;
uint32_t g_wuhuEmblemHeight = 0;
bool g_wuhuEmblemLoadedAttempted = false;

std::string FormatConfigFloat(float value, int precision = 2) {
    std::ostringstream oss;
    oss.imbue(std::locale::classic());
    oss << std::fixed << std::setprecision(precision) << value;
    return oss.str();
}

template <typename Cfg, typename = void>
struct HasNetplayPartnerTvFields : std::false_type {};

template <typename Cfg>
struct HasNetplayPartnerTvFields<
    Cfg, std::void_t<decltype(std::declval<Cfg&>().netplayPartnerTvMode),
                     decltype(std::declval<Cfg&>().netplayPartnerTvOpacity),
                     decltype(std::declval<Cfg&>().netplayPartnerTvWidth),
                     decltype(std::declval<Cfg&>().netplayPartnerTvDistance),
                     decltype(std::declval<Cfg&>().netplayPartnerTvOffsetX),
                     decltype(std::declval<Cfg&>().netplayPartnerTvOffsetY)>> : std::true_type {};

template <typename Cfg>
void MirrorPartnerTvIntoConfig(Cfg& config, uint32_t mode, float opacity, float width,
                               float distance, float offsetX, float offsetY) {
    if constexpr (HasNetplayPartnerTvFields<Cfg>::value) {
        config.netplayPartnerTvMode = mode;
        config.netplayPartnerTvOpacity = opacity;
        config.netplayPartnerTvWidth = width;
        config.netplayPartnerTvDistance = distance;
        config.netplayPartnerTvOffsetX = offsetX;
        config.netplayPartnerTvOffsetY = offsetY;
    } else {
        (void)config;
        (void)mode;
        (void)opacity;
        (void)width;
        (void)distance;
        (void)offsetX;
        (void)offsetY;
    }
}

void PushPartnerTvToAurora(bool forceOff = false) noexcept {
    AuroraPartnerPipConfig cfg{};
    if (forceOff || g_partnerTvMode <= 0) {
        cfg.mode = AURORA_PARTNER_PIP_OFF;
    } else {
        cfg.mode = (g_partnerTvMode == 1)
                       ? static_cast<uint32_t>(AURORA_PARTNER_PIP_WORLD_TV)
                       : static_cast<uint32_t>(AURORA_PARTNER_PIP_HEAD_FLOAT);
    }
    cfg.partnerIndex = mkw::netplay::IsNetplayEnabled()
                           ? (mkw::netplay::LocalPlayerIndex() == 0 ? 1u : 0u)
                           : 1u;
    cfg.opacity = std::clamp(g_partnerTvOpacity, 0.15f, 1.0f);
    cfg.widthMeters = std::clamp(g_partnerTvWidth, 0.35f, 2.50f);
    cfg.distanceMeters = std::clamp(g_partnerTvDistance, 0.80f, 5.00f);
    cfg.offsetX = std::clamp(g_partnerTvOffsetX, -2.00f, 2.00f);
    cfg.offsetY = std::clamp(g_partnerTvOffsetY, -1.20f, 1.50f);
    cfg.useCustomWorldPose = 0u;
    aurora_set_stereo_partner_pip(&cfg);
}

bool SavePartnerTvConfig() {
    const uint32_t clampedMode = static_cast<uint32_t>(std::clamp(g_partnerTvMode, 0, 2));
    const float clampedOpacity = std::clamp(g_partnerTvOpacity, 0.15f, 1.0f);
    const float clampedWidth = std::clamp(g_partnerTvWidth, 0.35f, 2.50f);
    const float clampedDistance = std::clamp(g_partnerTvDistance, 0.80f, 5.00f);
    const float clampedOffsetX = std::clamp(g_partnerTvOffsetX, -2.00f, 2.00f);
    const float clampedOffsetY = std::clamp(g_partnerTvOffsetY, -1.20f, 1.50f);
    g_partnerTvMode = static_cast<int>(clampedMode);
    g_partnerTvOpacity = clampedOpacity;
    g_partnerTvWidth = clampedWidth;
    g_partnerTvDistance = clampedDistance;
    g_partnerTvOffsetX = clampedOffsetX;
    g_partnerTvOffsetY = clampedOffsetY;

    const bool saved = RuntimeConfigFile::EditConfigFile(
        [&](const std::string& text) -> std::optional<std::string> {
            std::optional<std::string> updated = text;
            const auto set = [&updated](const char* key, const std::string& value) {
                if (updated) {
                    updated = RuntimeConfigFile::UpdateSettingText(*updated, "netplay", key, value);
                }
            };
            set("partner_tv_mode", std::to_string(clampedMode));
            set("partner_tv_opacity", FormatConfigFloat(clampedOpacity, 2));
            set("partner_tv_width", FormatConfigFloat(clampedWidth, 2));
            set("partner_tv_distance", FormatConfigFloat(clampedDistance, 2));
            set("partner_tv_offset_x", FormatConfigFloat(clampedOffsetX, 2));
            set("partner_tv_offset_y", FormatConfigFloat(clampedOffsetY, 2));
            return updated;
        });
    if (saved) {
        MirrorPartnerTvIntoConfig(RuntimeConfigFile::Mutable(), clampedMode, clampedOpacity,
                                  clampedWidth, clampedDistance, clampedOffsetX, clampedOffsetY);
    }
    return saved;
}

ImFont* TryAddWuhuFont(ImFontAtlas* atlas, float sizePixels) {
    if (atlas == nullptr) {
        return nullptr;
    }
    static constexpr std::array<const char*, 6> kCandidates = {{
#if defined(_WIN32)
        "C:\\Windows\\Fonts\\segoeuib.ttf",
        "C:\\Windows\\Fonts\\segoeui.ttf",
        "C:\\Windows\\Fonts\\arialbd.ttf",
        "C:\\Windows\\Fonts\\calibrib.ttf",
        "C:\\Windows\\Fonts\\verdanab.ttf",
        "C:\\Windows\\Fonts\\arial.ttf",
#elif defined(__ANDROID__)
        "/system/fonts/Roboto-Bold.ttf",
        "/system/fonts/Roboto-Medium.ttf",
        "/system/fonts/Roboto-Regular.ttf",
        "/system/fonts/DroidSans-Bold.ttf",
        "/system/fonts/DroidSans.ttf",
        "",
#elif defined(__APPLE__)
        "/System/Library/Fonts/Supplemental/Arial Rounded Bold.ttf",
        "/System/Library/Fonts/HelveticaNeue.ttc",
        "/System/Library/Fonts/SFNSRounded.ttf",
        "/System/Library/Fonts/Supplemental/Arial Bold.ttf",
        "",
        "",
#else
        "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
        "/usr/share/fonts/truetype/liberation/LiberationSans-Bold.ttf",
        "/usr/share/fonts/TTF/DejaVuSans-Bold.ttf",
        "",
        "",
        "",
#endif
    }};
    std::error_code ec;
    for (const char* path : kCandidates) {
        if (path == nullptr || *path == '\0') {
            continue;
        }
        if (std::filesystem::is_regular_file(path, ec)) {
            ImFontConfig cfg;
            cfg.OversampleH = 2;
            cfg.OversampleV = 2;
            if (ImFont* loaded = atlas->AddFontFromFileTTF(path, sizePixels, &cfg)) {
                return loaded;
            }
        }
    }
    return nullptr;
}

bool SaveNetplayConfigFields(const std::string& roomName, int channel, bool showLobby,
                             const std::string& peerHost, int localPort, int peerPort,
                             int playerCount, int inputDelay,
                             std::optional<int> roleOverride = std::nullopt,
                             std::optional<int> playerIndexOverride = std::nullopt) {
    const int clampedChannel =
        std::clamp(channel, 0, static_cast<int>(mkw::netplay::kChannelCount) - 1);
    const int clampedLocalPort = std::clamp(localPort, 1, 65535);
    const int clampedPeerPort = std::clamp(peerPort, 1, 65535);
    const int clampedPlayers = std::clamp(playerCount, 1, 4);
    const int clampedDelay = std::clamp(inputDelay, 1, 6);
    const std::string safeRoomName = roomName.empty() ? DefaultNetplayRoomName() : roomName;
    const std::string safePeerHost = peerHost.empty() ? "127.0.0.1" : peerHost;
    const bool saved = RuntimeConfigFile::EditConfigFile(
        [&](const std::string& text) -> std::optional<std::string> {
            std::optional<std::string> updated = text;
            const auto set = [&updated](const char* key, const std::string& value) {
                if (updated) {
                    updated = RuntimeConfigFile::UpdateSettingText(*updated, "netplay", key, value);
                }
            };
            if (roleOverride) {
                const int r = std::clamp(*roleOverride, 0, 2);
                set("role", RuntimeConfigFile::FormatString(kNetplayRoleNames[static_cast<size_t>(r)]));
            }
            if (playerIndexOverride) {
                set("player_index", std::to_string(std::clamp(*playerIndexOverride, 0, 3)));
            }
            set("room_name", RuntimeConfigFile::FormatString(safeRoomName));
            set("channel", std::to_string(clampedChannel));
            set("show_lobby", showLobby ? "true" : "false");
            set("peer_host", RuntimeConfigFile::FormatString(safePeerHost));
            set("local_port", std::to_string(clampedLocalPort));
            set("peer_port", std::to_string(clampedPeerPort));
            set("player_count", std::to_string(clampedPlayers));
            set("input_delay_frames", std::to_string(clampedDelay));
            return updated;
        });
    if (saved) {
        auto& config = RuntimeConfigFile::Mutable();
        if (roleOverride) {
            const int r = std::clamp(*roleOverride, 0, 2);
            config.netplayRole = kNetplayRoleNames[static_cast<size_t>(r)];
            g_netplayRole = r;
        }
        if (playerIndexOverride) {
            const int idx = std::clamp(*playerIndexOverride, 0, 3);
            config.netplayPlayerIndex = static_cast<uint32_t>(idx);
            g_netplayPlayerIndex = idx;
        }
        config.netplayPeerHost = safePeerHost;
        config.netplayLocalPort = static_cast<uint32_t>(clampedLocalPort);
        config.netplayPeerPort = static_cast<uint32_t>(clampedPeerPort);
        config.netplayPlayerCount = static_cast<uint32_t>(clampedPlayers);
        config.netplayInputDelay = static_cast<uint32_t>(clampedDelay);
        g_netplayRoomName = safeRoomName;
        g_netplayChannel = clampedChannel;
        g_netplayShowLobby = showLobby;
        g_netplayPeerHost = safePeerHost;
        g_netplayLocalPort = clampedLocalPort;
        g_netplayPeerPort = clampedPeerPort;
        g_netplayPlayerCount = clampedPlayers;
        g_netplayInputDelay = clampedDelay;
    }
    return saved;
}

int DetectChannelFromPorts(uint16_t localPort, uint16_t peerPort, mkw::netplay::Role role) noexcept {
    for (uint32_t ch = 0; ch < mkw::netplay::kChannelCount; ++ch) {
        const uint16_t hp = mkw::netplay::ChannelHostPort(ch);
        const uint16_t cp = mkw::netplay::ChannelClientPort(ch);
        if (role == mkw::netplay::Role::Host && localPort == hp) {
            return static_cast<int>(ch);
        }
        if (role == mkw::netplay::Role::Client && peerPort == hp && localPort == cp) {
            return static_cast<int>(ch);
        }
    }
    return -1;
}
// SDL_SCANCODE_UNKNOWN means unbound, which is also what an unrecognised
// name in the config file resolves to rather than silently picking a key.
SDL_Scancode VrRecenterScancodeFromConfig() {
    const std::string name = RuntimeConfigFile::VrRecenterKey();
    return name.empty() ? SDL_SCANCODE_UNKNOWN
                        : SDL_GetScancodeFromName(name.c_str());
}
SDL_Scancode g_vrRecenterScancode = VrRecenterScancodeFromConfig();
bool g_vrRecenterRebinding = false;
// "Reset VR settings" was clicked and waits for its confirmation.
bool g_vrResetArmed = false;
float g_vrLeanBackDegrees = RuntimeConfigFile::VrLeanBackDegrees();
// [vr] render_scale as the slider shows it, in percent of the headset's recommended size.
int g_vrRenderScalePercent = static_cast<int>(std::lround(RuntimeConfigFile::VrRenderScale() * 100.0f));
bool g_forceAspect = RuntimeConfigFile::ForceAspectEnabled();
bool g_widescreen = RuntimeConfigFile::WidescreenEnabled(true);
#if defined(__APPLE__)
bool g_metalFxSpatialUpscaling = RuntimeConfigFile::MetalFxSpatialUpscaling(false);
#endif
uint32_t g_disabledPostProcessingPaths = RuntimeConfigFile::DisabledPostProcessingPaths();
std::array<int32_t, PAD_MAX_CONTROLLERS> g_configuredControllerIndices = [] {
    std::array<int32_t, PAD_MAX_CONTROLLERS> indices{};
    indices.fill(std::numeric_limits<int32_t>::min());
    return indices;
}();

using ControllerNames::kNativeButtons;
using ControllerNames::NativeButtonItem;
constexpr const auto& kControllerButtons = ControllerNames::kGameCubeButtons;

// Classic Controller Pro layout, indexed like kControllerButtons: the SNES-style
// diamond (A right, B bottom, X top, Y left) with digital bumpers driving the GC
// triggers and Z on Back/Select (the same home the NSO GC default gives it).
constexpr std::array<const char*, PAD_BUTTON_COUNT> kClassicProPreset = {
    "east",           // A
    "south",          // B
    "north",          // X
    "west",           // Y
    "start",          // Start
    "back",           // Z
    "left_shoulder",  // L
    "right_shoulder", // R
    "dpad_up", "dpad_down", "dpad_left", "dpad_right",
};

// PlayStation layout: bumpers drive the GC triggers, Z moves to Create/Share.
constexpr std::array<const char*, PAD_BUTTON_COUNT> kPlayStationPreset = {
    "south", "east", "west", "north", "start", "back",
    "left_shoulder", "right_shoulder",
    "dpad_up", "dpad_down", "dpad_left", "dpad_right",
};

struct ResolutionItem {
    const char* label;
    float scale;
};

using Clock = std::chrono::steady_clock;

constexpr auto kCursorAutoHideDelay = std::chrono::seconds(5);
Clock::time_point g_lastMouseActivity{Clock::now()};
bool g_cursorHidden = false;

constexpr std::array<std::string_view, 3> kDisplayModeConfigNames = {
    "windowed", "borderless", "exclusive",
};

uint64_t g_presentedFrame = 0;
std::atomic_bool g_strapInputAccepted = true;
std::atomic_uint64_t g_startupDismissFrame = 0;
constexpr uint64_t kStrapTransitionCoverFrames = 60;
std::atomic_bool g_bootShadersReady = false;
bool g_bootShaderNotice = false;
uint32_t g_bootShaderFewestQueued = UINT32_MAX;
Clock::time_point g_bootShaderLastProgress{};
constexpr uint32_t kBootShaderNoticeThreshold = 100;
// However long a first start on the Quest compiles, only a queue that stopped shrinking ends the wait early.
constexpr auto kBootShaderStallLimit = std::chrono::minutes(1);

constexpr std::array<ResolutionItem, 8> kResolutions = {{
    {"Auto (window size)", 0.0f}, {"Native (1x)", 1.0f}, {"1.5x", 1.5f}, {"2x", 2.0f},
    {"3x", 3.0f}, {"4x", 4.0f}, {"6x", 6.0f}, {"8x", 8.0f},
}};

constexpr std::array<uint32_t, 3> kFrameInterpolationTargetFps{0, 120, 180};

bool IsHighResolutionScale(float scale) {
    return std::fabs(scale - 6.0f) < 0.001f || std::fabs(scale - 8.0f) < 0.001f;
}

bool IsHighFrameRateMode() {
    return kFrameInterpolationTargetFps[static_cast<size_t>(g_frameInterpolationMode)] > 60;
}

void SetResolutionScale(float scale) {
    g_resolutionScale = scale;
    VISetFrameBufferScale(scale);
    RuntimeConfigFile::SetResolutionMultiplier(scale);
}

void LimitResolutionForFrameRate() {
    if (IsHighFrameRateMode() && IsHighResolutionScale(g_resolutionScale)) {
        SetResolutionScale(4.0f);
    }
}

using ControllerNames::FindNativeButton;

uint32_t ConfiguredNativeButton(const NativeButtonItem& item, const std::string& token) {
    if (!PADIsAxisButton(item.nativeButton)) return item.nativeButton;
    const size_t separator = token.find('@');
    if (separator == std::string::npos) return item.nativeButton;
    uint32_t threshold = 0;
    const char* end = token.data() + token.size();
    const auto parsed = std::from_chars(token.data() + separator + 1, end, threshold);
    if (parsed.ec != std::errc{} || parsed.ptr != end || threshold < 1 || threshold > 100)
        return item.nativeButton;
    return PADAxisButtonIdentity(item.nativeButton) | (threshold << 8);
}

struct ControllerBindingPair {
    std::string primary;
    std::string secondary;
};


// Config values hold up to two comma-separated button names ("dpad_up" or
// "dpad_up,left_shoulder"); pressing either one counts as the GC button.
ControllerBindingPair SplitControllerBinding(const std::string& value) {
    const size_t comma = value.find(',');
    if (comma == std::string::npos) {
        return {ControllerNames::TrimToken(value), {}};
    }
    return {ControllerNames::TrimToken(value.substr(0, comma)), ControllerNames::TrimToken(value.substr(comma + 1))};
}

using ControllerNames::NativeButtonForValue;

std::string NativeBindingConfig(uint32_t binding) {
    std::string value = NativeButtonForValue(binding).configName;
    if (PADIsAxisButton(binding)) value += '@' + std::to_string(PADAxisButtonThreshold(binding));
    return value;
}


void SetTopBarVisible(bool visible) {
    if (g_topBarVisible == visible) {
        return;
    }
    g_topBarVisible = visible;
}

void ApplyConfiguredMappings() {
    for (uint32_t port = 0; port < PAD_MAX_CONTROLLERS; ++port) {
        const int32_t controllerIndex = PADGetIndexForPort(port);
        if (controllerIndex == g_configuredControllerIndices[port]) {
            continue;
        }
        g_configuredControllerIndices[port] = controllerIndex;
        if (controllerIndex < 0) {
            continue;
        }
        // The [controller] bindings are positional and shared by every port, so
        // they describe whatever pad the user set them up with (usually an Xbox
        // layout: a = south). A Wii U Pro Controller has a fixed, known layout
        // (A on the east position) that aurora already maps by name; applying
        // the shared bindings on top swaps A/B and X/Y. (Wii Remotes with any
        // extension never reach the PAD layer: the game reads them through KPAD.)
        if (WiiRemoteInput::KindForPort(port) == WiiRemoteInput::Kind::WiiUPro) {
            continue;
        }

        uint32_t count = 0;
        if (PADGetButtonMappings(port, &count) == nullptr || count != PAD_BUTTON_COUNT) {
            continue;
        }
        for (size_t i = 0; i < kControllerButtons.size(); ++i) {
            const auto& configured = RuntimeConfigFile::ControllerButton(i);
            if (!configured) {
                continue;
            }
            const ControllerBindingPair binding = SplitControllerBinding(*configured);
            if (const NativeButtonItem* native = FindNativeButton(binding.primary)) {
                PADSetButtonMapping(port, PADButtonMapping{ConfiguredNativeButton(*native, binding.primary), kControllerButtons[i].padButton});
            } else {
                RT_LOG(RT_TAG_CONFIG) << "Unknown controller." << kControllerButtons[i].configKey
                          << " button '" << binding.primary << "'" << std::endl;
            }
            uint32_t altNative = PAD_NATIVE_BUTTON_INVALID;
            if (!binding.secondary.empty()) {
                if (const NativeButtonItem* native = FindNativeButton(binding.secondary)) {
                    altNative = ConfiguredNativeButton(*native, binding.secondary);
                } else {
                    RT_LOG(RT_TAG_CONFIG) << "Unknown controller." << kControllerButtons[i].configKey
                              << " secondary button '" << binding.secondary << "'" << std::endl;
                }
            }
            PADSetAltButtonMapping(port, PADButtonMapping{altNative, kControllerButtons[i].padButton});
        }
    }
}

bool g_wiiRemotesEnabled = RuntimeConfigFile::WiiRemotesEnabled(true);
bool g_wiiContinuousScan = RuntimeConfigFile::WiiContinuousScanEnabled(false);

// Accelerometer readout and zero-point calibration for a bare remote / remote + Nunchuk.
void DrawWiiRemoteAccelerometer(uint32_t port) {
    ImGui::SeparatorText("Accelerometer");
    float sdlG[3] = {};
    float kpad[3] = {};
    if (WiiRemoteInput::ReadAccelDebug(port, sdlG, kpad)) {
        ImGui::Text("KPAD acc: x %+.2f  y %+.2f  z %+.2f g", kpad[0], kpad[1], kpad[2]);
        ImGui::TextDisabled("Flat, buttons up: (0, -1, 0). Sideways as a wheel: (1, 0, 0); z follows the turn.");
    } else {
        ImGui::TextDisabled("No accelerometer data yet.");
    }
    // Residual per-axis bias left after SDL's factory-calibrated decode, measured
    // here with the remote at rest.
    if (WiiRemoteInput::IsAccelCalibrating(port)) {
        ImGui::ProgressBar(WiiRemoteInput::AccelCalibrationProgress(), ImVec2(Scaled(220.0f), 0.0f), "Hold still...");
    } else if (ImGui::Button("Calibrate (remote lying flat, buttons up)")) {
        WiiRemoteInput::StartAccelCalibration(port);
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Put the remote down on a flat surface with the buttons facing up and do not touch it\n"
                          "for about two seconds. Corrects the steering offset of a remote held sideways.");
    }
    ImGui::SameLine();
    const auto stored = WiiRemoteInput::ReadAccelOffset(port);
    const std::array<double, 3> offset = stored.value_or(std::array<double, 3>{});
    const bool calibrated = offset[0] != 0.0 || offset[1] != 0.0 || offset[2] != 0.0;
    ImGui::BeginDisabled(!calibrated || WiiRemoteInput::IsAccelCalibrating(port));
    if (ImGui::Button("Clear calibration")) {
        WiiRemoteInput::ClearAccelCalibration(port);
    }
    ImGui::EndDisabled();
    if (const char* message = WiiRemoteInput::AccelCalibrationMessage(port)) {
        ImGui::TextWrapped("%s", message);
    } else if (calibrated) {
        ImGui::TextDisabled("Stored offset: x %+.3f  y %+.3f  z %+.3f g", offset[0], offset[1], offset[2]);
    } else {
        ImGui::TextDisabled("No trim stored.");
    }
}

// Wii Remotes (Bluetooth) menu: driver switch, pairing help, continuous scanning and the port's controller kind.
void DrawWiiRemoteSettings(uint32_t selectedGamePort) {
    if (!ImGui::BeginMenu("Wii Remotes (Bluetooth)")) {
        return;
    }
    if (ImGui::Checkbox("Use Wii Remotes / Wii U Pro Controllers", &g_wiiRemotesEnabled)) {
        RuntimeConfigFile::SetWiiRemotesEnabled(g_wiiRemotesEnabled);
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Takes effect on the next launch. Turn this off if you use a Mayflash DolphinBar.");
    }
    ImGui::TextDisabled("Pairing: Windows Settings > Bluetooth > Add device, then press 1+2");
    ImGui::TextDisabled("(or the red SYNC button) on the remote. Leave the PIN empty.");
    ImGui::TextDisabled("A remote that was paired before also needs to be turned on with 1+2/SYNC.");
    if (ImGui::Checkbox("Keep scanning for Wii Remotes (like Dolphin's Continuous Scanning)",
                        &g_wiiContinuousScan)) {
        RuntimeConfigFile::SetWiiContinuousScanEnabled(g_wiiContinuousScan);
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("While no Wii controller is connected, re-check Bluetooth every 2 seconds so a\n"
                          "remote that dropped out (\"Communications with the controller have been\n"
                          "interrupted\") or was turned on after launch comes back by itself.");
    }
    // The driver hint is only read at launch, so a rescan after the user turned
    // the setting off would still re-enumerate Wii devices in this session.
    ImGui::BeginDisabled(!g_wiiRemotesEnabled);
    if (ImGui::Button("Rescan now")) {
        WiiRemoteInput::RescanNow();
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (WiiRemoteInput::IsScanning()) {
        ImGui::TextDisabled("Scanning... (%u so far) - press 1+2 on the remote", WiiRemoteInput::ScanCount());
    } else {
        ImGui::TextDisabled("Not scanning");
    }
    ImGui::Separator();

    const WiiRemoteInput::Kind kind = WiiRemoteInput::KindForPort(selectedGamePort);
    ImGui::Text("Port %u: %s", static_cast<unsigned>(selectedGamePort + 1), WiiRemoteInput::KindLabel(kind));
    if (kind == WiiRemoteInput::Kind::RemoteWithClassic) {
        WiiRemoteInput::KpadSample sample;
        if (WiiRemoteInput::ReadKpadSample(selectedGamePort, sample)) {
            // WPAD_CL_BUTTON_* bits, in the game's own layout (no mapping involved).
            const auto held = [&](uint32_t bit, const char* on, const char* off) { return (sample.clHold & bit) ? on : off; };
            ImGui::Text("Classic: %s %s %s %s  %s %s  %s %s  %s %s  %s %s %s %s", held(0x0010, "A", "a"),
                        held(0x0040, "B", "b"), held(0x0008, "X", "x"), held(0x0020, "Y", "y"), held(0x2000, "L", "l"),
                        held(0x0200, "R", "r"), held(0x0080, "ZL", "zl"), held(0x0004, "ZR", "zr"),
                        held(0x0400, "PLUS", "plus"), held(0x1000, "MINUS", "minus"), held(0x0001, "UP", "up"),
                        held(0x4000, "DOWN", "down"), held(0x0002, "LEFT", "left"), held(0x8000, "RIGHT", "right"));
            ImGui::Text("Sticks: L %+.2f %+.2f (WPAD %+d %+d)  R %+.2f %+.2f (WPAD %+d %+d)", sample.clLStick[0],
                        sample.clLStick[1], static_cast<int>(sample.clLStickRaw[0]),
                        static_cast<int>(sample.clLStickRaw[1]), sample.clRStick[0], sample.clRStick[1],
                        static_cast<int>(sample.clRStickRaw[0]), static_cast<int>(sample.clRStickRaw[1]));
            ImGui::TextDisabled("Capitals = held. The game reads this Classic Controller through KPAD, as on the");
            ImGui::TextDisabled("console: its buttons mean what the game says they mean, no mapping applies.");
        }
    }
    if (kind == WiiRemoteInput::Kind::WiiUPro) {
        if (SDL_Gamepad* gamepad = SDL_GetGamepadFromPlayerIndex(static_cast<int>(selectedGamePort))) {
            // SDL's Wii driver posts the D-pad as joystick buttons 11-14 (the
            // SDL_GAMEPAD_BUTTON_DPAD_* values) while its default HIDAPI mapping
            // expects a hat, so SDL_GetGamepadButton never sees them; read the
            // joystick directly, like the fallback in aurora's PADRead does.
            SDL_Joystick* joystick = SDL_GetGamepadJoystick(gamepad);
            const auto rawButton = [&](int index) {
                return joystick != nullptr && SDL_GetJoystickButton(joystick, index);
            };
            ImGui::Text("Raw D-pad: %s %s %s %s", rawButton(SDL_GAMEPAD_BUTTON_DPAD_UP) ? "UP" : "up",
                        rawButton(SDL_GAMEPAD_BUTTON_DPAD_DOWN) ? "DOWN" : "down",
                        rawButton(SDL_GAMEPAD_BUTTON_DPAD_LEFT) ? "LEFT" : "left",
                        rawButton(SDL_GAMEPAD_BUTTON_DPAD_RIGHT) ? "RIGHT" : "right");
            ImGui::Text("Raw face buttons: %s %s %s %s", rawButton(SDL_GAMEPAD_BUTTON_EAST) ? "A" : "a",
                        rawButton(SDL_GAMEPAD_BUTTON_SOUTH) ? "B" : "b", rawButton(SDL_GAMEPAD_BUTTON_NORTH) ? "X" : "x",
                        rawButton(SDL_GAMEPAD_BUTTON_WEST) ? "Y" : "y");
            ImGui::Text("Raw ZL/ZR: %d / %d (pressed above 0)",
                        SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER),
                        SDL_GetGamepadAxis(gamepad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER));
            ImGui::TextDisabled("Capitals = held. If a button never turns to capitals while physically held,");
            ImGui::TextDisabled("that press is not reaching SDL at all (a driver-level issue, not a mapping one).");
            ImGui::TextDisabled("This pad uses Nintendo's own layout (a/b/x/y as labelled); the shared");
            ImGui::TextDisabled("button mapping above does not apply to it.");
        }
    }
    if (kind == WiiRemoteInput::Kind::Remote || kind == WiiRemoteInput::Kind::RemoteWithNunchuk ||
        kind == WiiRemoteInput::Kind::RemoteWithClassic) {
        DrawWiiRemoteAccelerometer(selectedGamePort);
    }

    ImGui::EndMenu();
}

const char* KeyBindingName(int scancode) {
    switch (scancode) {
    case PAD_KEY_MOUSE_LEFT: return "Mouse left";
    case PAD_KEY_MOUSE_RIGHT: return "Mouse right";
    case PAD_KEY_MOUSE_MIDDLE: return "Mouse middle";
    case PAD_KEY_MOUSE_X1: return "Mouse side 1";
    case PAD_KEY_MOUSE_X2: return "Mouse side 2";
    case PAD_KEY_INVALID: return "Unmapped";
    default:
        return scancode >= 0 && scancode < SDL_SCANCODE_COUNT
            ? SDL_GetScancodeName(static_cast<SDL_Scancode>(scancode)) : "Unknown";
    }
}

enum class RebindKind { KeyboardButton, KeyboardAxis, Controller, MuteHotkey };
struct RebindState {
    bool active = false;
    bool openPopup = false;
    RebindKind kind{};
    uint32_t port = 0;
    uint16_t target = 0;
    bool secondary = false;
    SDL_JoystickID instance = 0;
    Clock::time_point deadline{};
    std::string label;
    std::array<bool, SDL_SCANCODE_COUNT> keys{};
    uint32_t mouse = 0;
    std::array<bool, SDL_GAMEPAD_BUTTON_COUNT> buttons{};
    std::array<bool, SDL_GAMEPAD_AXIS_COUNT> axesReady{};
} g_rebind;

void BeginRebind(RebindKind kind, uint16_t target, const char* label, bool secondary = false) {
    g_rebind = {};
    g_rebind.active = true;
    g_rebind.openPopup = true;
    g_rebind.kind = kind;
    g_rebind.port = static_cast<uint32_t>(g_controllerPort);
    g_rebind.target = target;
    g_rebind.secondary = secondary;
    g_rebind.label = label;
    g_rebind.deadline = Clock::now() + std::chrono::seconds(10);
    int count = 0;
    const bool* keys = SDL_GetKeyboardState(&count);
    std::copy_n(keys, std::min(count, static_cast<int>(g_rebind.keys.size())), g_rebind.keys.begin());
    g_rebind.mouse = SDL_GetMouseState(nullptr, nullptr);
    const int index = PADGetIndexForPort(g_rebind.port);
    if (kind == RebindKind::Controller && index >= 0) {
        if (auto* pad = PADGetSDLGamepadForIndex(index)) {
            g_rebind.instance = SDL_GetGamepadID(pad);
            for (int i = 0; i < SDL_GAMEPAD_BUTTON_COUNT; ++i)
                g_rebind.buttons[i] = SDL_GetGamepadButton(pad, static_cast<SDL_GamepadButton>(i));
            for (int i = 0; i < SDL_GAMEPAD_AXIS_COUNT; ++i)
                g_rebind.axesReady[i] = std::abs(static_cast<int>(SDL_GetGamepadAxis(pad, static_cast<SDL_GamepadAxis>(i)))) < 8000;
        }
    }
}

void CompleteRebind(uint32_t value) {
    const auto& capture = g_rebind;
    if (capture.kind == RebindKind::Controller) {
        const int index = PADGetIndexForPort(capture.port);
        auto* pad = index >= 0 ? PADGetSDLGamepadForIndex(index) : nullptr;
        if (pad == nullptr || SDL_GetGamepadID(pad) != capture.instance) {
            g_rebind.active = false;
            return;
        }
        if (capture.secondary) PADSetAltButtonMapping(capture.port, {value, capture.target});
        else PADSetButtonMapping(capture.port, {value, capture.target});
        uint32_t count = 0, altCount = 0;
        auto* primary = PADGetButtonMappings(capture.port, &count);
        auto* alternate = PADGetAltButtonMappings(capture.port, &altCount);
        uint32_t primaryValue = PAD_NATIVE_BUTTON_INVALID, alternateValue = PAD_NATIVE_BUTTON_INVALID;
        for (uint32_t i = 0; i < count; ++i)
            if (primary[i].padButton == capture.target) primaryValue = primary[i].nativeButton;
        for (uint32_t i = 0; i < altCount; ++i)
            if (alternate[i].padButton == capture.target) alternateValue = alternate[i].nativeButton;
        std::string config = NativeBindingConfig(primaryValue);
        if (alternateValue != PAD_NATIVE_BUTTON_INVALID) config += ',' + NativeBindingConfig(alternateValue);
        for (size_t i = 0; i < kControllerButtons.size(); ++i)
            if (kControllerButtons[i].padButton == capture.target) RuntimeConfigFile::SetControllerButton(i, config);
    } else if (capture.kind == RebindKind::MuteHotkey) {
        g_muteHotkey = static_cast<int32_t>(value);
        RuntimeConfigFile::SetMuteHotkey(g_muteHotkey);
        g_rebind.active = false;
        return;
    } else if (capture.kind == RebindKind::KeyboardButton) {
        PADSetKeyButtonBinding(capture.port, {static_cast<int32_t>(value), capture.target});
    } else {
        PADSetKeyAxisBinding(capture.port, {static_cast<int32_t>(value), capture.target, 1});
    }
    PADSerializeMappings();
    g_rebind.active = false;
}

void DrawRebindPrompt() {
    if (g_rebind.openPopup) {
        ImGui::OpenPopup("Rebind input");
        g_rebind.openPopup = false;
    }
    if (!ImGui::BeginPopupModal("Rebind input", &g_rebind.active, ImGuiWindowFlags_AlwaysAutoResize)) {
        g_rebind.active = false;
        return;
    }
    if (g_rebind.active) {
        ImGui::Text("Rebind: %s", g_rebind.label.c_str());
        ImGui::TextUnformatted(g_rebind.kind == RebindKind::Controller
            ? "Press a controller button, pull a trigger, or move a stick."
            : g_rebind.kind == RebindKind::MuteHotkey
                ? "Press a keyboard key."
                : "Press a keyboard key or click a mouse button.");
        ImGui::TextUnformatted("Release any held input first. Backspace or Delete clears the mapping.");
        ImGui::TextUnformatted("Escape can be bound. F10 is reserved for settings.");
        const float remaining = std::chrono::duration<float>(g_rebind.deadline - Clock::now()).count();
        ImGui::Text("Unmapped in %d seconds", std::max(0, static_cast<int>(std::ceil(remaining))));
        const bool clear = ImGui::Button("Clear mapping");
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) g_rebind.active = false;
        // UI clicks must not become mouse bindings (buttons activate on release).
        const bool overControl = ImGui::IsAnyItemHovered();
        if (g_rebind.active && (clear || remaining <= 0.0f)) {
            CompleteRebind(g_rebind.kind == RebindKind::Controller ? PAD_NATIVE_BUTTON_DISABLED
                                                                  : static_cast<uint32_t>(PAD_KEY_INVALID));
        } else if (g_rebind.active && SDL_GetKeyboardFocus() != nullptr && g_rebind.kind != RebindKind::Controller) {
            int count = 0;
            const bool* keys = SDL_GetKeyboardState(&count);
            for (int i = 1; i < std::min(count, static_cast<int>(SDL_SCANCODE_COUNT)) && g_rebind.active; ++i) {
                if (keys[i] && !g_rebind.keys[i] && i != SDL_SCANCODE_F10) CompleteRebind(i);
                g_rebind.keys[i] = keys[i];
            }
            const uint32_t mouse = SDL_GetMouseState(nullptr, nullptr);
            for (int i = 1; i <= 5 && g_rebind.active; ++i)
                if (!overControl && g_rebind.kind != RebindKind::MuteHotkey &&
                    (mouse & ~g_rebind.mouse & (1u << (i - 1))) != 0) CompleteRebind(static_cast<uint32_t>(-i - 1));
            g_rebind.mouse = mouse;
        } else if (g_rebind.active && SDL_GetKeyboardFocus() != nullptr && g_rebind.kind == RebindKind::Controller) {
            auto* pad = SDL_GetGamepadFromID(g_rebind.instance);
            if (pad != nullptr) {
                for (int i = 0; i < SDL_GAMEPAD_BUTTON_COUNT && g_rebind.active; ++i) {
                    const bool pressed = SDL_GetGamepadButton(pad, static_cast<SDL_GamepadButton>(i));
                    if (pressed && !g_rebind.buttons[i]) CompleteRebind(i);
                    g_rebind.buttons[i] = pressed;
                }
                for (int i = 0; i < SDL_GAMEPAD_AXIS_COUNT && g_rebind.active; ++i) {
                    const int value = SDL_GetGamepadAxis(pad, static_cast<SDL_GamepadAxis>(i));
                    if (std::abs(value) < 8000) g_rebind.axesReady[i] = true;
                    if (g_rebind.axesReady[i] && std::abs(value) >= 16384)
                        CompleteRebind(PADEncodeAxisButton(i, value < 0));
                }
            }
        }
    }
    if (!g_rebind.active) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

void DrawKeyBinding(const char* label, int scancode, RebindKind kind, uint16_t target,
                    float width = 220.0f) {
    const std::string caption = std::string(KeyBindingName(scancode)) + "##binding";
    if (ImGui::Button(caption.c_str(), ImVec2(width, 0.0f))) BeginRebind(kind, target, label);
    ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
    ImGui::TextUnformatted(label);

}

bool DrawKeyboardSettings(uint32_t port) {
    uint32_t count = 0;
    auto* buttons = PADGetKeyButtonBindings(port, &count);
    bool enabled = buttons != nullptr;
    bool usePreset = false;
    if (ImGui::Checkbox("Keyboard and mouse", &enabled)) {
        PADSetKeyboardActive(port, enabled);
        PADSerializeMappings();
        buttons = PADGetKeyButtonBindings(port, &count);
        usePreset = enabled && std::all_of(buttons, buttons + count, [](const auto& binding) {
            return binding.scancode == PAD_KEY_INVALID;
        });
    }
    if (!enabled) return false;
    ImGui::TextDisabled("Replaces the gamepad on this port. F10 opens settings.");
    if (ImGui::Button("Use WASD + mouse preset") || usePreset) {
        const std::array<int, PAD_BUTTON_COUNT> keys = {
            PAD_KEY_MOUSE_LEFT, SDL_SCANCODE_SPACE, SDL_SCANCODE_E, SDL_SCANCODE_Q,
            SDL_SCANCODE_RETURN, PAD_KEY_MOUSE_MIDDLE, SDL_SCANCODE_LSHIFT, PAD_KEY_MOUSE_RIGHT,
            SDL_SCANCODE_UP, SDL_SCANCODE_DOWN, SDL_SCANCODE_LEFT, SDL_SCANCODE_RIGHT,
        };
        for (size_t i = 0; i < keys.size(); ++i)
            PADSetKeyButtonBinding(port, {keys[i], kControllerButtons[i].padButton});
        const std::array<int, PAD_AXIS_COUNT> axes = {
            SDL_SCANCODE_D, SDL_SCANCODE_A, SDL_SCANCODE_W, SDL_SCANCODE_S,
            SDL_SCANCODE_L, SDL_SCANCODE_J, SDL_SCANCODE_I, SDL_SCANCODE_K,
            SDL_SCANCODE_LSHIFT, PAD_KEY_MOUSE_RIGHT,
        };
        uint32_t axisCount = 0;
        auto* mappings = PADGetKeyAxisBindings(port, &axisCount);
        for (uint32_t i = 0; i < axisCount; ++i)
            PADSetKeyAxisBinding(port, {axes[i], mappings[i].padAxis, 1});
        PADSerializeMappings();
    }
    ImGui::SeparatorText("Button mapping");
    for (uint32_t i = 0; i < count; ++i) {
        int key = buttons[i].scancode;
        ImGui::PushID(static_cast<int>(i));
        ImGui::SetNextItemWidth(220.0f);
        DrawKeyBinding(PADGetButtonName(buttons[i].padButton), key, RebindKind::KeyboardButton, buttons[i].padButton);
        ImGui::PopID();
    }
    ImGui::SeparatorText("Stick and trigger mapping");
    uint32_t axisCount = 0;
    auto* axes = PADGetKeyAxisBindings(port, &axisCount);
    for (uint32_t i = 0; i < axisCount; ++i) {
        int key = axes[i].scancode;
        ImGui::PushID(static_cast<int>(count + i));
        const char* direction = PADGetAxisDirectionLabel(axes[i].padAxis);
        const std::string label = std::string(PADGetAxisName(axes[i].padAxis)) + " " +
                                  (direction != nullptr ? direction : "");
        ImGui::SetNextItemWidth(220.0f);
        DrawKeyBinding(label.c_str(), key, RebindKind::KeyboardAxis, axes[i].padAxis);
        ImGui::PopID();
    }
    return true;
}

// Controller settings menu: port selection, controller assignment and button mapping.
int ExpressionResizeCallback(ImGuiInputTextCallbackData* data) {
    if (data->EventFlag == ImGuiInputTextFlags_CallbackResize) {
        auto* text = static_cast<std::string*>(data->UserData);
        text->resize(static_cast<size_t>(data->BufTextLen));
        data->Buf = text->data();
    }
    return 0;
}

void DrawExpressionSettings() {
    ImGui::SeparatorText("Expressions (Dolphin syntax)");
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + Scaled(440.0f));
    ImGui::TextDisabled(
        "Optional. An expression overrides nothing: its result is combined with the "
        "button mapping above. Operators ! & | ^ and functions if, min, max, clamp, "
        "timer, toggle, hold, tap, pulse, smooth, deadzone behave as they do in Dolphin.");
    ImGui::PopTextWrapPos();

    static std::array<std::string, InputBindings::kControls.size()> errors;
    static std::array<std::string, InputBindings::kControls.size()> buffers;
    static std::string importStatus;
    static int loadedPort = -1;
    static bool reloadBuffers = true;
    const auto port = static_cast<uint32_t>(g_controllerPort);

    if (loadedPort != g_controllerPort || reloadBuffers) {
        for (size_t i = 0; i < buffers.size(); ++i) {
            buffers[i] = InputBindings::GetExpression(port, i);
        }
        errors.fill(std::string());
        loadedPort = g_controllerPort;
        reloadBuffers = false;
    }

    if (ImGui::Button("Import from Dolphin")) {
        const std::string path = InputBindings::DefaultDolphinConfigPath();
        std::string summary;
        std::string error;
        if (InputBindings::ImportDolphinConfig(path, g_controllerPort + 1, port, summary, error) < 0) {
            importStatus = error;
        } else {
            importStatus = summary;
            errors.fill(std::string());
            reloadBuffers = true;
        }
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Reads [GCPad%d] from %%APPDATA%%\\Dolphin Emulator\\Config\\GCPadNew.ini,\n"
                          "or GCPadNew.ini next to the executable.", g_controllerPort + 1);
    }
    if (!importStatus.empty()) {
        ImGui::TextDisabled("%s", importStatus.c_str());
    }

    for (size_t i = 0; i < InputBindings::kControls.size(); ++i) {
        ImGui::PushID(static_cast<int>(i) + 2000);
        std::string& text = buffers[i];
        ImGui::SetNextItemWidth(Scaled(300.0f));
        if (ImGui::InputText(InputBindings::kControls[i].label, text.data(), text.capacity() + 1,
                             ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CallbackResize,
                             ExpressionResizeCallback, &text)) {
            std::string error;
            errors[i] = InputBindings::SetExpression(port, i, text, error) ? std::string() : error;
        }
        if (InputBindings::IsActive(port, i)) {
            ImGui::SameLine();
            ImGui::TextColored(ImVec4(0.4f, 0.9f, 0.4f, 1.0f), "active");
        }
        if (!errors[i].empty()) {
            ImGui::TextColored(ImVec4(1.0f, 0.65f, 0.3f, 1.0f), "%s", errors[i].c_str());
        }
        ImGui::PopID();
    }
}

void DrawRumbleSettings() {
    ImGui::SeparatorText("Vibration");
    if (ImGui::Checkbox("Controller vibration", &g_rumbleEnabled)) {
        PAD_HLE_SetRumbleEnabled(g_rumbleEnabled);
        RuntimeConfigFile::SetRumbleEnabled(g_rumbleEnabled);
        if (!g_rumbleEnabled) {
            // Stop whatever is already running: the game will not send another
            // motor command until its own state machine decides to.
            constexpr std::array<uint32_t, PAD_MAX_CONTROLLERS> stopAll{
                PAD_MOTOR_STOP_HARD, PAD_MOTOR_STOP_HARD, PAD_MOTOR_STOP_HARD, PAD_MOTOR_STOP_HARD,
            };
            PADControlAllMotors(stopAll.data());
            mkw::vr::OpenXRSetWiiRemoteRumble(false);
        }
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Applies to every port.");
    }
}

// What the headset's controllers are to the game. One choice for the pair, whichever port they
// land on, and live like the rest of the VR settings: without a session it is what the next starts on.
void DrawVrControllerSettings() {
    if (ImGui::Combo("VR controllers", &g_vrControllerMode, kVrControllerModeLabels.data(),
                     static_cast<int>(kVrControllerModeLabels.size()))) {
        mkw::vr::OpenXRSetControllerMode(static_cast<mkw::vr::OpenXRControllerMode>(g_vrControllerMode));
        RuntimeConfigFile::SetVrControllerMode(kVrControllerModeNames[static_cast<size_t>(g_vrControllerMode)]);
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip(
            "Wii Remote + Nunchuk: the right controller is a Wii Remote, with motion and a pointer "
            "that lands where you aim on the virtual screen; the left one is the Nunchuk.\n"
            "  Right: A = A, trigger = B, B = C (look behind), stick up/down = 1/2\n"
            "  Left: stick = Nunchuk stick, trigger = Z, X or menu = +, Y = settings panel\n"
            "  The grips press nothing; they are read by the sports themselves.\n"
            "Gamepad: both controllers are one ordinary controller, read as a GameCube pad.\n"
            "None: the game does not see the VR controllers at all and they take no controller port,\n"
            "so a desktop gamepad or a Wii Remote plays instead. Left Y still opens the settings panel.\n"
            "Applies immediately; the game sees the controller change as a reconnection.");
    }
    if (mkw::vr::OpenXRIsRunning() &&
        mkw::vr::OpenXRGetControllerMode() == mkw::vr::OpenXRControllerMode::WiiRemote) {
        mkw::vr::OpenXRWiiRemoteSample remote;
        if (mkw::vr::OpenXRReadWiiRemote(remote)) {
            if (remote.pointer_valid) {
                ImGui::TextDisabled("Pointer %+.2f %+.2f | Remote %+.2f %+.2f %+.2f g", remote.pointer[0],
                                    remote.pointer[1], remote.acc[0], remote.acc[1], remote.acc[2]);
            } else {
                ImGui::TextDisabled("Pointer off screen | Remote %+.2f %+.2f %+.2f g", remote.acc[0],
                                    remote.acc[1], remote.acc[2]);
            }
        }
    }
}

void DrawControllerSettings() {
    // First, since the per-port settings below stop early when a port has nothing to show.
    DrawVrControllerSettings();
    ImGui::Separator();
    for (int port = 0; port < PAD_MAX_CONTROLLERS; ++port) {
        const std::string label = "Port " + std::to_string(port + 1);
        ImGui::RadioButton(label.c_str(), &g_controllerPort, port);
        if (port + 1 < PAD_MAX_CONTROLLERS) {
            ImGui::SameLine();
        }
    }

    ImGui::Separator();
    const uint32_t selectedGamePort = static_cast<uint32_t>(g_controllerPort);
    if (DrawKeyboardSettings(selectedGamePort)) {
        return;
    }
    ImGui::Separator();
    const char* currentName = PADGetName(selectedGamePort);
    ImGui::Text("Assigned: %s", currentName != nullptr ? currentName : "None");
    if (ImGui::MenuItem("Unassign controller")) {
        PADClearPort(selectedGamePort);
        g_configuredControllerIndices.fill(std::numeric_limits<int32_t>::min());
    }
    ImGui::Separator();
    controller_mapping_wizard::DrawSetupList();
    DrawWiiRemoteSettings(selectedGamePort);
    const uint32_t controllerCount = PADCount();
    if (controllerCount == 0) {
        ImGui::TextDisabled("No controller connected");
        return;
    }

    if (ImGui::BeginMenu("Assign connected controller")) {
        for (uint32_t index = 0; index < controllerCount; ++index) {
            const char* name = PADGetNameForControllerIndex(index);
            std::string label = name != nullptr ? name : "Unknown controller";
            for (int port = 0; port < PAD_MAX_CONTROLLERS; ++port) {
                if (PADGetIndexForPort(port) == static_cast<s32>(index)) {
                    label += " (Port " + std::to_string(port + 1) + ")";
                    break;
                }
            }
            ImGui::PushID(static_cast<int>(index));
            if (ImGui::MenuItem(label.c_str())) {
                PADSetPortForIndex(index, selectedGamePort);
                g_configuredControllerIndices.fill(std::numeric_limits<int32_t>::min());
                ApplyConfiguredMappings();
            }
            ImGui::PopID();
        }
        ImGui::EndMenu();
    }

    if (WiiRemoteInput::IsRemoteChannel(selectedGamePort)) {
        ImGui::TextDisabled("The game reads this controller as a Wii Remote, so the button mapping does not apply.");
        DrawRumbleSettings();
        return;
    }

    uint32_t mappingCount = 0;
    PADButtonMapping* mappings = PADGetButtonMappings(static_cast<uint32_t>(g_controllerPort), &mappingCount);
    if (mappings == nullptr || mappingCount != PAD_BUTTON_COUNT) {
        ImGui::TextDisabled("Assign a controller to edit its buttons");
        return;
    }

    uint32_t altMappingCount = 0;
    PADButtonMapping* altMappings =
        PADGetAltButtonMappings(static_cast<uint32_t>(g_controllerPort), &altMappingCount);

    const auto writeBinding = [](size_t index, uint32_t primaryNative, uint32_t altNative) {
        std::string value = NativeBindingConfig(primaryNative);
        if (altNative != PAD_NATIVE_BUTTON_INVALID) {
            value += ',';
            value += NativeBindingConfig(altNative);
        }
        RuntimeConfigFile::SetControllerButton(index, value);
    };

    // Which rows show the second-binding combo without one being bound yet;
    // reset when the user switches ports so a stale "+" click doesn't linger.
    static std::array<bool, PAD_BUTTON_COUNT> altRowExpanded{};
    static int altRowExpandedPort = -1;
    if (altRowExpandedPort != g_controllerPort) {
        altRowExpandedPort = g_controllerPort;
        altRowExpanded.fill(false);
    }

    ImGui::SeparatorText("Presets");
    if (ImGui::Button("GameCube")) {
        const uint32_t port = static_cast<uint32_t>(g_controllerPort);
        PADRestoreDefaultMapping(port);
        uint32_t restoredCount = 0;
        if (PADButtonMapping* restored = PADGetButtonMappings(port, &restoredCount)) {
            for (size_t i = 0; i < kControllerButtons.size(); ++i) {
                const auto it = std::find_if(restored, restored + restoredCount, [&](const PADButtonMapping& mapping) {
                    return mapping.padButton == kControllerButtons[i].padButton;
                });
                if (it != restored + restoredCount) {
                    RuntimeConfigFile::SetControllerButton(i, NativeButtonForValue(it->nativeButton).configName);
                }
            }
        }
        altRowExpanded.fill(false);
        PADSerializeMappings();
        mappings = PADGetButtonMappings(port, &mappingCount);
    }
    const auto applyPreset = [&](const std::array<const char*, PAD_BUTTON_COUNT>& preset) {
        const uint32_t port = static_cast<uint32_t>(g_controllerPort);
        for (size_t i = 0; i < kControllerButtons.size(); ++i) {
            if (const NativeButtonItem* native = FindNativeButton(preset[i])) {
                PADSetButtonMapping(port, PADButtonMapping{native->nativeButton, kControllerButtons[i].padButton});
                PADSetAltButtonMapping(port,
                                       PADButtonMapping{PAD_NATIVE_BUTTON_INVALID, kControllerButtons[i].padButton});
                RuntimeConfigFile::SetControllerButton(i, preset[i]);
            }
        }
        altRowExpanded.fill(false);
        PADSerializeMappings();
        mappings = PADGetButtonMappings(port, &mappingCount);
    };

    ImGui::SameLine();
    if (ImGui::Button("Classic Controller Pro")) {
        applyPreset(kClassicProPreset);
    }
    ImGui::SameLine();
    if (ImGui::Button("PlayStation")) {
        applyPreset(kPlayStationPreset);
    }

    ImGui::SeparatorText("Button mapping");
    ImGui::TextDisabled("LT / L2 = left trigger. RT / R2 = right trigger.");
    ImGui::TextDisabled("LB / L1 = left shoulder. RB / R1 = right shoulder.");
    ImGui::TextDisabled("Click a binding, then press an input. No input for 10 seconds clears it.");
    const float bindingWidth = ImGui::CalcTextSize("Right shoulder (RB / R1)").x +
                               ImGui::GetFrameHeight() + ImGui::GetStyle().FramePadding.x * 2.0f;
    for (size_t i = 0; i < kControllerButtons.size(); ++i) {
        auto mappingIt = std::find_if(mappings, mappings + mappingCount, [&](const PADButtonMapping& mapping) {
            return mapping.padButton == kControllerButtons[i].padButton;
        });
        if (mappingIt == mappings + mappingCount) {
            continue;
        }
        PADButtonMapping* altIt = nullptr;
        if (altMappings != nullptr && altMappingCount == PAD_BUTTON_COUNT) {
            const auto it = std::find_if(altMappings, altMappings + altMappingCount, [&](const PADButtonMapping& mapping) {
                return mapping.padButton == kControllerButtons[i].padButton;
            });
            if (it != altMappings + altMappingCount) {
                altIt = it;
            }
        }

        const NativeButtonItem& current = NativeButtonForValue(mappingIt->nativeButton);
        ImGui::PushID(static_cast<int>(i));
        const auto drawThreshold = [&](PADButtonMapping* mapping, bool secondary) {
            if (!PADIsAxisButton(mapping->nativeButton)) return;
            int threshold = static_cast<int>(PADAxisButtonThreshold(mapping->nativeButton));
            ImGui::SetNextItemWidth(bindingWidth);
            if (ImGui::SliderInt(secondary ? "##altThreshold" : "##primaryThreshold", &threshold,
                                 1, 100, "Threshold: %d%%", ImGuiSliderFlags_AlwaysClamp)) {
                const PADButtonMapping updated = {
                    PADAxisButtonIdentity(mapping->nativeButton) | (static_cast<uint32_t>(threshold) << 8),
                    mapping->padButton,
                };
                if (secondary) PADSetAltButtonMapping(selectedGamePort, updated);
                else PADSetButtonMapping(selectedGamePort, updated);
            }
            if (ImGui::IsItemDeactivatedAfterEdit()) {
                writeBinding(i, mappingIt->nativeButton,
                             altIt != nullptr ? altIt->nativeButton : PAD_NATIVE_BUTTON_INVALID);
                PADSerializeMappings();
            }
        };
        ImGui::BeginGroup();
        ImGui::SetNextItemWidth(bindingWidth);
        const std::string primaryCaption = std::string(current.label) + "##primary";
        if (ImGui::Button(primaryCaption.c_str(), ImVec2(bindingWidth, 0.0f))) {
            BeginRebind(RebindKind::Controller, kControllerButtons[i].padButton, kControllerButtons[i].label);
        }
        drawThreshold(mappingIt, false);
        ImGui::EndGroup();
        if (altIt != nullptr) {
            const bool altBound = altIt->nativeButton != PAD_NATIVE_BUTTON_INVALID;
            if (!altBound && !altRowExpanded[i]) {
                ImGui::SameLine();
                if (ImGui::SmallButton("+")) {
                    altRowExpanded[i] = true;
                    BeginRebind(RebindKind::Controller, kControllerButtons[i].padButton, kControllerButtons[i].label, true);
                }
                if (ImGui::IsItemHovered()) {
                    ImGui::SetTooltip("Add a second binding; pressing either one works");
                }
            } else {
                ImGui::SameLine();
                ImGui::TextUnformatted("or");
                ImGui::SameLine();
                ImGui::BeginGroup();
                const char* altLabel = altBound ? NativeButtonForValue(altIt->nativeButton).label : "None";
                ImGui::SetNextItemWidth(bindingWidth);
                const std::string altCaption = std::string(altLabel) + "##alt";
                if (ImGui::Button(altCaption.c_str(), ImVec2(bindingWidth, 0.0f))) {
                    BeginRebind(RebindKind::Controller, kControllerButtons[i].padButton, kControllerButtons[i].label, true);
                }
                drawThreshold(altIt, true);
                ImGui::EndGroup();
            }
        }
        ImGui::SameLine();
        ImGui::TextUnformatted(kControllerButtons[i].label);
        ImGui::PopID();
    }
    DrawExpressionSettings();
    DrawRumbleSettings();
}

void DrawAudioSettings() {
    ImGui::SetNextItemWidth(Scaled(220.0f));
    if (ImGui::SliderInt("Master", &g_audioVolumePercent, 0, 100, "%d%%")) {
        const float volume = static_cast<float>(g_audioVolumePercent) / 100.0f;
        AudioBackend::Instance().SetMasterVolume(volume);
        RuntimeConfigFile::SetAudioVolume(volume);
    }
    if (ImGui::SliderInt("Music", &g_musicVolumePercent, 0, 100, "%d%%")) {
        const float volume = static_cast<float>(g_musicVolumePercent) / 100.0f;
        MusicAttenuation::SetMusicVolume(volume);
        RuntimeConfigFile::SetMusicVolume(volume);
    }
    if (ImGui::SliderInt("Sound Effects", &g_soundEffectsVolumePercent, 0, 100, "%d%%")) {
        const float volume = static_cast<float>(g_soundEffectsVolumePercent) / 100.0f;
        MusicAttenuation::SetSoundEffectsVolume(volume);
        RuntimeConfigFile::SetSoundEffectsVolume(volume);
    }
    if (ImGui::SliderInt("UI", &g_uiVolumePercent, 0, 100, "%d%%")) {
        const float volume = static_cast<float>(g_uiVolumePercent) / 100.0f;
        MusicAttenuation::SetUiVolume(volume);
        RuntimeConfigFile::SetUiVolume(volume);
    }
    if (ImGui::SliderInt("Voices", &g_voicesVolumePercent, 0, 100, "%d%%")) {
        const float volume = static_cast<float>(g_voicesVolumePercent) / 100.0f;
        MusicAttenuation::SetVoicesVolume(volume);
        RuntimeConfigFile::SetVoicesVolume(volume);
    }
    const float labelColumn = ImGui::GetCursorPosX() + ImGui::CalcItemWidth();
    if (ImGui::Checkbox("Mute", &g_audioMuted)) {
        AudioBackend::Instance().SetMuted(g_audioMuted);
        RuntimeConfigFile::SetAudioMuted(g_audioMuted);
    }
    ImGui::SameLine();
    DrawKeyBinding("Mute shortcut", g_muteHotkey, RebindKind::MuteHotkey, 0,
                   std::max(60.0f, labelColumn - ImGui::GetCursorPosX()));
    ImGui::Separator();
    if (ImGui::Checkbox("Mix audio on a worker thread", &g_audioMixWorker)) {
        // Applies immediately: SetMixWorkerEnabled joins any in-flight mix
        // before switching, so the change never lands mid-frame.
        AxDspHle::SetMixWorkerEnabled(g_audioMixWorker);
        RuntimeConfigFile::SetAudioMixWorker(g_audioMixWorker);
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip(
            "Runs the AX/DSP voice mix off the game thread. Turn this off if you "
            "suspect an audio problem; the mix then runs inline as it used to.");
    }
    ImGui::Separator();
    if (ImGui::Checkbox("Mute game music while external media is playing",
                        &g_attenuateMusicWhenMediaPlays)) {
        MusicAttenuation::SetEnabled(g_attenuateMusicWhenMediaPlays);
        RuntimeConfigFile::SetAttenuateMusicWhenMediaPlays(g_attenuateMusicWhenMediaPlays);
    }
#if defined(__APPLE__)
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip(
            "Detects other apps with active audio output on macOS 14.2 or later. "
            "Apps that keep an output stream running silently may keep game music muted.");
    }
#endif
    if (g_attenuateMusicWhenMediaPlays) {
        if (MusicAttenuation::IsExternalMediaPlaying()) {
            ImGui::TextDisabled("External media is playing; game music is muted.");
        } else if (!MusicAttenuation::IsMediaControlInitializationComplete()) {
            ImGui::TextDisabled("Checking external audio...");
        } else if (!MusicAttenuation::IsMediaControlAvailable()) {
#if defined(__APPLE__)
            ImGui::TextDisabled("External audio detection unavailable (requires macOS 14.2 or later).");
#else
            ImGui::TextDisabled("Media controls are unavailable.");
#endif
        } else {
            ImGui::TextDisabled("No external media is currently playing.");
        }
    }
}

// The virtual screen's placement comes from the launch-time [vr] geometry, the
// same metres the menu quad is built from, converted into the world units the
// eye replay works in. Those units follow the camera: the first-person view
// renders at its own scale, and the screen has to be sized at the same one or
// it would not stay 2 m across in front of the player.
void ApplyVrHudVirtualScreen() {
    const float unitsPerMeter = mkw::vr::MkwVRPolicyGetSnapshot().EffectiveUnitsPerMeter();
    aurora_set_stereo_hud_screen(g_vrHudVirtualScreen,
                                 RuntimeConfigFile::VrHudWidthMeters() * unitsPerMeter,
                                 RuntimeConfigFile::VrHudDistanceMeters(2.0f) * unitsPerMeter);
}

#if defined(__ANDROID__) || defined(MKW_PLATFORM_VISIONOS)
// The drawn hands follow the headset's hand tracking.
void DrawVrHandTrackingSettings() {
#if defined(MKW_PLATFORM_VISIONOS)
    // The Vision Pro has nothing but hands, and shows the wearer's own.
    if (ImGui::Checkbox("Play with your hands", &g_vrHandTracking)) {
        RuntimeConfigFile::SetVrHandTracking(g_vrHandTracking);
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("The finger pinches are the Wii Remote's buttons; a pinch is A. Flicking a hand up "
                          "shakes the remote.");
    }
#else
    if (ImGui::Checkbox("Tracked hands", &g_vrHandTracking)) {
        RuntimeConfigFile::SetVrHandTracking(g_vrHandTracking);
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("The drawn hands follow your own, from the controllers' touch sensors or, with the "
                          "controllers put down, the headset's cameras. In menus, a right pinch is A. Needs "
                          "hand tracking on in the headset's settings.");
    }
#endif
    if (g_vrHandTracking) {
        const mkw::vr::DrivingSnapshot driving = mkw::vr::OpenXRReadDriving();
        const auto hand = [&](size_t side) {
            const auto& state = driving.hands[side];
            return std::string(mkw::vr::hand_tracking::SourceLabel(state.source)) + (state.bare ? " (bare)" : "") +
                   (state.pinch ? ", pinch" : "");
        };
        ImGui::TextDisabled("Hands: left %s, grasp %.2f | right %s, grasp %.2f", hand(0).c_str(),
                            driving.hands[0].grasp, hand(1).c_str(), driving.hands[1].grasp);
    }
}
#endif

void DrawGraphicsSettings() {
    g_displayMode = static_cast<int>(aurora_get_display_mode());
    if (ImGui::BeginCombo("Aspect ratio (restart required)", g_widescreen ? "16:9" : "4:3")) {
        if (ImGui::Selectable("16:9", g_widescreen)) {
            g_widescreen = true;
            RuntimeConfigFile::SetWidescreen(true);
        }
        if (ImGui::Selectable("4:3", !g_widescreen)) {
            g_widescreen = false;
            RuntimeConfigFile::SetWidescreen(false);
        }
        ImGui::EndCombo();
    }
    if (ImGui::Checkbox("Force aspect ratio", &g_forceAspect)) {
        SetMkwForceAspect(g_forceAspect);
        RuntimeConfigFile::SetForceAspect(g_forceAspect);
    }
    ImGui::TextDisabled("Keep the current aspect ratio with black bars when the window has another shape.");
    ImGui::Separator();
    struct EffectFlag {
        const char* label;
        uint32_t flag;
    };
    static constexpr std::array<EffectFlag, 1> kEffectFlags = {{
        {"Disable bloom", RuntimeConfigFile::kPostProcessingBloomPath},
    }};

    for (const auto& effect : kEffectFlags) {
        bool disabled = (g_disabledPostProcessingPaths & effect.flag) != 0;
        if (ImGui::Checkbox(effect.label, &disabled)) {
            if (disabled) {
                g_disabledPostProcessingPaths |= effect.flag;
            } else {
                g_disabledPostProcessingPaths &= ~effect.flag;
            }
            RuntimeGameGraphicsOptions::SetDisabledPostProcessingPaths(g_disabledPostProcessingPaths);
            RuntimeConfigFile::SetDisabledPostProcessingPaths(g_disabledPostProcessingPaths);
        }
    }
    ImGui::TextDisabled("Applied when the next scene renderer is created.");
    ImGui::Separator();
    static constexpr const char* kDisplayModes[] = {
        "Windowed",
        "Borderless fullscreen",
        "Exclusive fullscreen",
    };
    if (ImGui::Combo("Display mode", &g_displayMode, kDisplayModes, static_cast<int>(std::size(kDisplayModes)))) {
        const auto mode = static_cast<AuroraDisplayMode>(g_displayMode);
        aurora_set_display_mode(mode);
        const AuroraDisplayMode activeMode = aurora_get_display_mode();
        if (activeMode == mode) {
            RuntimeConfigFile::SetDisplayMode(std::string(kDisplayModeConfigNames[static_cast<size_t>(g_displayMode)]));
        } else {
            g_displayMode = static_cast<int>(activeMode);
        }
    }
    if (g_displayMode == AURORA_DISPLAY_MODE_EXCLUSIVE) {
        ImGui::TextDisabled(
            "Requests the closest native-resolution display mode to the output frame "
            "rate (60 Hz, or the frame interpolation target).");
    }
    constexpr std::array<const char*, 3> kFrameInterpolationModes{
        "Off", "120 FPS", "180 FPS",
    };
    const char* currentFrameInterpolationMode =
        kFrameInterpolationModes[static_cast<size_t>(g_frameInterpolationMode)];
    bool frameInterpolationModeChanged = false;
    if (ImGui::BeginCombo("Frame interpolation (experimental)", currentFrameInterpolationMode)) {
        for (int mode = 0; mode < static_cast<int>(kFrameInterpolationModes.size()); ++mode) {
            const bool selected = g_frameInterpolationMode == mode;
            if (ImGui::Selectable(kFrameInterpolationModes[static_cast<size_t>(mode)], selected)) {
                g_frameInterpolationMode = mode;
                frameInterpolationModeChanged = true;
            }
            if (selected) {
                ImGui::SetItemDefaultFocus();
            }
        }
        ImGui::EndCombo();
    }
    if (frameInterpolationModeChanged) {
        const uint32_t targetFps = kFrameInterpolationTargetFps[static_cast<size_t>(g_frameInterpolationMode)];
        aurora_set_frame_interpolation_fps(targetFps);
        RuntimeConfigFile::SetFrameInterpolationFps(targetFps);
        LimitResolutionForFrameRate();
        if (aurora_get_display_mode() == AURORA_DISPLAY_MODE_EXCLUSIVE) {
            // Re-apply exclusive mode so the display refresh tracks the new target.
            aurora_set_display_mode(AURORA_DISPLAY_MODE_EXCLUSIVE);
        }
    }
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + Scaled(380.0f));
    ImGui::TextDisabled("Frame interpolation is experimental, you might find visual artifacts");
    ImGui::PopTextWrapPos();
#if defined(__APPLE__)
    const bool metalFxSupported = aurora_is_metalfx_spatial_supported();
    ImGui::BeginDisabled(!metalFxSupported);
    if (ImGui::Checkbox("MetalFX spatial upscaling", &g_metalFxSpatialUpscaling)) {
        aurora_set_metalfx_spatial(g_metalFxSpatialUpscaling);
        RuntimeConfigFile::SetMetalFxSpatialUpscaling(g_metalFxSpatialUpscaling);
    }
    ImGui::EndDisabled();
    switch (aurora_get_metalfx_status()) {
    case AURORA_METALFX_ACTIVE:
        ImGui::TextDisabled("Active: upscaling the game image before the overlay.");
        break;
    case AURORA_METALFX_NOT_UPSCALING:
        ImGui::TextDisabled("Choose a lower internal resolution to use MetalFX.");
        break;
    case AURORA_METALFX_UNSUPPORTED:
        ImGui::TextDisabled("Requires macOS 13+, Metal, and a MetalFX-capable GPU.");
        break;
    case AURORA_METALFX_ERROR:
        ImGui::TextDisabled("Unavailable after a renderer error; toggle off and on to retry.");
        break;
    case AURORA_METALFX_DISABLED:
        if (metalFxSupported) {
            ImGui::TextDisabled("Render below output resolution for sharper lower-cost output.");
        } else {
            ImGui::TextDisabled("MetalFX spatial upscaling is unavailable on this device.");
        }
        break;
    }
#endif
    if (ImGui::Checkbox("Disable copy filter", &g_disableCopyFilter)) {
        aurora_set_disable_copy_filter(g_disableCopyFilter);
        RuntimeConfigFile::SetDisableCopyFilter(g_disableCopyFilter);
    }
    if (ImGui::Checkbox("Skip draws while shaders compile", &g_skipUnreadyPipelines)) {
        aurora_set_skip_unready_pipelines(g_skipUnreadyPipelines);
        RuntimeConfigFile::SetSkipUnreadyPipelines(g_skipUnreadyPipelines);
    }
    if (ImGui::Checkbox("VSync", &g_vsync)) {
        aurora_enable_vsync(g_vsync);
        RuntimeConfigFile::SetVsync(g_vsync);
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("The desktop window only. A headset paces itself and is never affected.");
    }
    if (ImGui::Checkbox("Show FPS", &g_showFps)) {
        RuntimeConfigFile::SetShowFps(g_showFps);
    }
    ImGui::Separator();
    ImGui::Text("Graphics API: %s", GraphicsApiDisplayName());
}

// "Reset VR settings": every setting of the VR and Camera tabs back to its default and applied at
// once, as each row applies its own. The config forgets them (ResetVrPreferences), so the defaults
// are the runtime's own for this platform, and the rows read them back from there. The Enable
// OpenXR switch and the controllers keep theirs.
void ResetVrSettings() {
    RuntimeConfigFile::ResetVrPreferences();
    g_vrHudVirtualScreen = RuntimeConfigFile::VrHudVirtualScreen(true);
    g_vrRaceView = static_cast<int>(RuntimeConfigFile::GetVrRaceView());
    g_vrFlatScreen = g_vrRaceView == static_cast<int>(RuntimeConfigFile::VrRaceView::FlatScreen);
#if defined(MKW_PLATFORM_VISIONOS)
    g_vrPassthrough = RuntimeConfigFile::VrPassthrough();
#endif
#if defined(__ANDROID__) || defined(MKW_PLATFORM_VISIONOS)
    g_vrHandTracking = RuntimeConfigFile::VrHandTracking();
#endif
#if defined(__ANDROID__)
    g_vrFoveation = static_cast<int>(RuntimeConfigFile::VrFoveationLevelIndex(RuntimeConfigFile::VrFoveation()));
#endif
    g_vrRealArms = RuntimeConfigFile::VrRealArms();
    g_vrFirstPersonToggleClick = RuntimeConfigFile::VrFirstPersonToggleClick();
    g_vrObjectCulling = RuntimeConfigFile::VrObjectCulling();
    g_vrFrameInterpolationMode = VrFrameInterpolationModeFromConfig();
    g_vrRefreshRate = VrRefreshRateFromConfig();
    g_vrMirrorView = VrMirrorViewFromConfig();
#if !defined(__ANDROID__)
    g_vrRecordingMode = RuntimeConfigFile::VrRecordingMode();
    g_vrRecordingSteady = RuntimeConfigFile::VrRecordingSteady();
    g_vrRecordingHeightPercent = static_cast<int>(std::lround(RuntimeConfigFile::VrRecordingHeight() * 100.0f));
#endif
    g_vrRecenterScancode = VrRecenterScancodeFromConfig();
    g_vrRecenterRebinding = false;
    g_vrLeanBackDegrees = RuntimeConfigFile::VrLeanBackDegrees();
    g_vrRenderScalePercent = static_cast<int>(std::lround(RuntimeConfigFile::VrRenderScale() * 100.0f));

    const auto view = static_cast<RuntimeConfigFile::VrRaceView>(g_vrRaceView);
    mkw::vr::MkwVRPolicySetImmersiveRaces(!g_vrFlatScreen);
    mkw::vr::OpenXRSetImmersiveWindow(view == RuntimeConfigFile::VrRaceView::ImmersiveWindow);
#if defined(MKW_PLATFORM_VISIONOS)
    mkw::vr::OpenXRSetPassthrough(g_vrPassthrough);
#endif
#if defined(__ANDROID__)
    aurora_set_stereo_foveation(static_cast<uint32_t>(g_vrFoveation));
#endif
    mkw::vr::OpenXRSetDisplayRefreshRate(kVrRefreshRates[static_cast<size_t>(g_vrRefreshRate)]);
    ApplyVrRecordingMode();
    aurora_set_stereo_mirror_view(static_cast<AuroraStereoMirrorView>(g_vrMirrorView));
    mkw::vr::OpenXRSetLeanBackDegrees(g_vrLeanBackDegrees);
    mkw::vr::MkwVRObjectCullingApplyConfiguredSettings();
    ApplyVrHudVirtualScreen();
    RT_LOG(RT_TAG_RUNTIME) << "[settings] VR and Camera settings reset to their defaults" << std::endl;
}

bool ApplyVrFluidoPerformanceBoost() {
    const bool saved = RuntimeConfigFile::EditConfigFile(
        [](const std::string& text) -> std::optional<std::string> {
            std::optional<std::string> updated = text;
            const auto set = [&updated](const char* section, const char* key, const std::string& value) {
                if (updated) {
                    updated = RuntimeConfigFile::UpdateSettingText(*updated, section, key, value);
                }
            };
            set("vr", "antialiasing", "false");
            set("vr", "render_scale", "0.85");
            set("video", "gx_overlap_frames", "true");
            set("video", "deindex_vertices", "true");
            set("video", "geometry_cache_mb", "32");
            set("video", "native_vertex_input", "true");
            return updated;
        });
    auto& config = RuntimeConfigFile::Mutable();
    config.vrAntialiasing = false;
    config.vrRenderScale = 0.85f;
    config.gxOverlapFrames = true;
    config.deindexVertices = true;
    config.geometryCacheMb = 32u;
    config.nativeVertexInput = true;
    g_vrRenderScalePercent = 85;
    mkw::vr::OpenXRSetRenderScale(0.85f);
    if (saved) {
        g_vrPerfBoostStatus = "Aplicado! Reinicia para desactivar MSAA 4x si estaba activo.";
    } else {
        g_vrPerfBoostStatus =
            "Aplicado en sesion (escala 85%), pero no se pudo escribir Config.toml.";
    }
    return saved;
}

void DrawVrPerfBoostControl() {
    ImGui::PushID("VrPerfBoost");
    ImGui::SeparatorText("Rendimiento VR");
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.11f, 0.64f, 0.38f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.15f, 0.74f, 0.45f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.08f, 0.54f, 0.31f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 1.0f, 1.0f, 1.0f));
    const float btnH = ImGui::GetFrameHeight() * 1.28f;
    if (ImGui::Button("Modo Fluido VR (80/90 FPS)", ImVec2(0.0f, btnH))) {
        ApplyVrFluidoPerformanceBoost();
    }
    ImGui::PopStyleColor(4);
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip(
            "Desactiva MSAA 4x, ajusta render_scale a 85%% en vivo y activa\n"
            "gx_overlap_frames, deindex_vertices, geometry_cache_mb = 32 y native_vertex_input.");
    }
    ImGui::TextDisabled("MSAA 4x Off | Escala 85%% | GX Overlap + Geometry Cache 32 MB");
    if (!g_vrPerfBoostStatus.empty()) {
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + std::max(Scaled(360.0f), ImGui::GetContentRegionAvail().x));
        ImGui::TextColored(ImVec4(0.12f, 0.72f, 0.38f, 1.0f), "%s", g_vrPerfBoostStatus.c_str());
        ImGui::PopTextWrapPos();
    }
    ImGui::PopID();
}

// The VR settings live in their own top-bar menu: they are a self-contained
// group, and keeping them out of Graphics stops that menu from running off the
// bottom of the screen.
void DrawVrSettings() {
    const auto xrError = mkw::vr::OpenXRLastError();
    if (!xrError.empty()) {
        ImGui::TextWrapped("OpenXR unavailable: %s", xrError.c_str());
        ImGui::TextWrapped("Check your headset and active OpenXR runtime, then restart.");
    }
    // Everything below is live. The lean-back angle is on the Camera tab.
    if (ImGui::Combo("Sport view", &g_vrRaceView, kVrRaceViewLabels.data(),
                     static_cast<int>(kVrRaceViewLabels.size()))) {
        const auto view = static_cast<RuntimeConfigFile::VrRaceView>(g_vrRaceView);
        g_vrFlatScreen = view == RuntimeConfigFile::VrRaceView::FlatScreen;
        RuntimeConfigFile::SetVrRaceView(view);
        mkw::vr::MkwVRPolicySetImmersiveRaces(!g_vrFlatScreen);
        mkw::vr::OpenXRSetImmersiveWindow(view == RuntimeConfigFile::VrRaceView::ImmersiveWindow);
        mkw::vr::MkwVRObjectCullingApplyConfiguredSettings();
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip(
            "Immersive plays the sports all around you in stereo. Immersive window keeps that "
            "stereo view but shows it only through a window where the menu screen sits; look "
            "through it from another angle and the view shifts as through a real window. Flat "
            "screen plays them on the menu screen through the game's own camera; the Camera "
            "settings do not apply to it. Applies immediately.");
    }
    ImGui::Separator();
    // Applied when the slider is let go rather than at every step of a drag, since each new size
    // means new eye swapchains.
    ImGui::SliderInt("Render resolution", &g_vrRenderScalePercent,
                     static_cast<int>(RuntimeConfigFile::kVrRenderScaleMin * 100.0f),
                     static_cast<int>(RuntimeConfigFile::kVrRenderScaleMax * 100.0f), "%d%%",
                     ImGuiSliderFlags_AlwaysClamp);
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        const float scale = static_cast<float>(g_vrRenderScalePercent) / 100.0f;
        RuntimeConfigFile::SetVrRenderScale(scale);
        ApplyVrRecordingMode();
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip(
            "How many pixels each eye is rendered with, as a share of what your headset's OpenXR "
            "runtime recommends. Lower is faster, higher is sharper, and the GPU's work grows with the "
            "pixel count: 150%% draws about 2.25 times as many as 100%%.\n"
            "Applies when you let go of the slider, without restarting; the headset keeps showing "
            "the game while the eyes change size.");
    }
    if (const auto eyes = mkw::vr::OpenXRGetEyeResolution(static_cast<float>(g_vrRenderScalePercent) / 100.0f);
        eyes.width != 0 && !RuntimeConfigFile::VrRecordingMode()) {
        if (eyes.width == eyes.scaled_width && eyes.height == eyes.scaled_height) {
            ImGui::TextDisabled("Each eye: %u x %u", eyes.width, eyes.height);
        } else {
            ImGui::TextDisabled("Each eye: %u x %u now, %u x %u at %d%%", eyes.width, eyes.height, eyes.scaled_width,
                                eyes.scaled_height, g_vrRenderScalePercent);
        }
    } else if (eyes.width != 0) {
        ImGui::TextDisabled("Each eye: %u x %u, lowered by Recording mode", eyes.width, eyes.height);
    }
#if defined(MKW_PLATFORM_VISIONOS)
    if (ImGui::Checkbox("Passthrough around the menu screen", &g_vrPassthrough)) {
        mkw::vr::OpenXRSetPassthrough(g_vrPassthrough);
        RuntimeConfigFile::SetVrPassthrough(g_vrPassthrough);
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip(
            "Shows your room through the headset's cameras around the menu screen and every "
            "other screen outside an immersive sport, instead of black. Immersive sports stay "
            "fully virtual; the immersive window and the Flat screen view have the room "
            "around them too. Applies immediately.");
    }
#endif
#if defined(__ANDROID__)
    // Shows the live level Aurora holds.
    g_vrFoveation = static_cast<int>(aurora_get_stereo_foveation());
    if (ImGui::Combo("Foveated rendering", &g_vrFoveation, kVrFoveationLabels.data(),
                     static_cast<int>(kVrFoveationLabels.size()))) {
        aurora_set_stereo_foveation(static_cast<uint32_t>(g_vrFoveation));
        RuntimeConfigFile::SetVrFoveation(
            std::string(RuntimeConfigFile::kVrFoveationLevels[static_cast<size_t>(g_vrFoveation)]));
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip(
            "%s", aurora_stereo_foveation_available()
                      ? "Shades the edges of the view in 2x2, then 4x4 pixel blocks, where the "
                        "lenses blur the picture anyway, to free GPU time for a higher render scale or a "
                        "steadier frame rate. Higher levels start closer to the centre; High also "
                        "coarsens the corners of the HUD. Menus are never foveated. Applies immediately."
                      : "Shades the edges of the view in 2x2, then 4x4 pixel blocks, where the "
                        "lenses blur the picture anyway, to free GPU time. This session started with it "
                        "off, or without a GPU that supports it: a new level applies after a restart.");
    }
#endif
    if (ImGui::Combo("Display refresh rate", &g_vrRefreshRate, kVrRefreshRateLabels.data(),
                     static_cast<int>(kVrRefreshRateLabels.size()))) {
        const auto hz = kVrRefreshRates[static_cast<size_t>(g_vrRefreshRate)];
        mkw::vr::OpenXRSetDisplayRefreshRate(hz);
        RuntimeConfigFile::SetVrRefreshRate(hz);
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip(
            "The headset's refresh rate. With VR frame interpolation every refresh gets a new image, so a "
            "higher rate is smoother and costs the GPU more. Without it the 60 Hz game frames are repeated: "
            "at 72 Hz one frame in five is shown twice, at 120 Hz every frame twice. Meta runtimes only "
            "(the Quest, Quest Link); elsewhere set the rate in your VR runtime. Applies immediately.");
    }
    if (ImGui::Combo("VR frame interpolation (experimental)", &g_vrFrameInterpolationMode,
                     kVrInterpolationLabels.data(), static_cast<int>(kVrInterpolationLabels.size()))) {
        const auto target = kVrInterpolationFps[static_cast<size_t>(g_vrFrameInterpolationMode)];
        RuntimeConfigFile::SetVrFrameInterpolationFps(target);
        ApplyVrRecordingMode();
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip(
            "Auto matches the headset refresh rate. 72, 80, 90 and 120 cap the scene rendering rate; "
            "set the headset's refresh rate in Virtual Desktop or your VR runtime. "
            "The game stays at 60 Hz. Adds one game frame of scene latency; head tracking stays current. "
            "Needs GPU headroom and may show interpolation artifacts. Applies immediately.");
    }
    const auto xrTiming = mkw::vr::OpenXRGetFrameTiming();
    if (mkw::vr::OpenXRIsRunning()) {
        ImGui::TextDisabled("Headset: %.1f Hz | New VR frames: %.1f FPS", xrTiming.headset_hz, xrTiming.rendered_fps);
        if (g_vrFrameInterpolationMode != 0 && !mkw::vr::OpenXRFrameInterpolationAvailable()) {
            ImGui::TextWrapped("The OpenXR runtime does not provide the clock conversion needed for interpolation.");
        }
    }

    DrawVrPerfBoostControl();

    ImGui::Separator();
    if (ImGui::Combo("Desktop view", &g_vrMirrorView, kVrMirrorViewLabels.data(),
                     static_cast<int>(kVrMirrorViewLabels.size()))) {
        aurora_set_stereo_mirror_view(static_cast<AuroraStereoMirrorView>(g_vrMirrorView));
        RuntimeConfigFile::SetVrMirrorView(kVrMirrorViewNames[static_cast<size_t>(g_vrMirrorView)]);
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip(
            "What this window shows while the headset is running. Normal keeps the ordinary "
            "desktop view, the eye choices mirror what you are actually seeing in the headset, "
            "and None leaves the window black. Menus reach the headset as a screen showing this "
            "same desktop image, so the eye choices only differ from Normal during a sport.");
    }
#if !defined(__ANDROID__)
    if (ImGui::Checkbox("Recording mode", &g_vrRecordingMode)) {
        RuntimeConfigFile::SetVrRecordingMode(g_vrRecordingMode);
        ApplyVrRecordingMode();
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip(
            "For OBS and other recorders. This window becomes 16:9 and shows one eye's view, without the "
            "headset's settings panel or the frame rate. The headset gets a softer picture (80%% of Render "
            "resolution, at most 72 new frames a second), which leaves the graphics card time to record. "
            "Turn it on before you start recording. Applies immediately.");
    }
    if (g_vrRecordingMode) {
        ImGui::Indent();
        if (ImGui::SliderInt("Picture height", &g_vrRecordingHeightPercent, -100, 100, "%d%%",
                             ImGuiSliderFlags_AlwaysClamp)) {
            aurora_set_stereo_recording(true, static_cast<float>(g_vrRecordingHeightPercent) / 100.0f,
                                        g_vrRecordingSteady);
        }
        if (ImGui::IsItemDeactivatedAfterEdit()) {
            RuntimeConfigFile::SetVrRecordingHeight(static_cast<float>(g_vrRecordingHeightPercent) / 100.0f);
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Your view is taller than a video. 0 records straight ahead, lower shows more of your hands.");
        }
        if (ImGui::Checkbox("Steady picture", &g_vrRecordingSteady)) {
            RuntimeConfigFile::SetVrRecordingSteady(g_vrRecordingSteady);
            ApplyVrRecordingMode();
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Evens out small head movements in the recording and shows a little less at the edges. "
                              "The headset is not affected.");
        }
        ImGui::Unindent();
    }
#endif

    ImGui::Separator();
    if (ImGui::Button("Recenter view")) {
        mkw::vr::OpenXRRequestRecenter();
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip(
            "Makes where you are sitting right now the centre of the view, and brings "
            "the menu screen back upright in front of you. The sport view moves in "
            "position only, so the horizon stays level and forward is unchanged; use "
            "your headset's own recenter to change forward.");
    }
    ImGui::SameLine();
    // Click to arm, then the next key press is captured in HandleEvents.
    if (g_vrRecenterRebinding) {
        if (ImGui::Button("Press a key... (Esc to cancel)###VrRecenterKey")) {
            g_vrRecenterRebinding = false;
        }
    } else {
        const char* name = g_vrRecenterScancode == SDL_SCANCODE_UNKNOWN
                               ? nullptr
                               : SDL_GetScancodeName(g_vrRecenterScancode);
        const std::string label =
            std::string("Hotkey: ") + ((name && *name) ? name : "unbound") +
            "###VrRecenterKey";
        if (ImGui::Button(label.c_str())) {
            g_vrRecenterRebinding = true;
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Click to rebind. Esc cancels, Backspace unbinds.");
        }
    }

    ImGui::Separator();
    ImGui::BeginDisabled(
        g_vrFlatScreen || g_vrRaceView == static_cast<int>(RuntimeConfigFile::VrRaceView::ImmersiveWindow));
    if (ImGui::Checkbox("2D layer on a virtual screen", &g_vrHudVirtualScreen)) {
        ApplyVrHudVirtualScreen();
        RuntimeConfigFile::SetVrHudVirtualScreen(g_vrHudVirtualScreen);
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip(
            "Puts the game's own 2D layer (scores, prompts, the pointer) on a screen fixed ahead "
            "of the camera. Turn off to leave it stretched across the whole view. Its size and "
            "distance are the [vr] hud_width_meters and hud_distance_meters read at launch. The "
            "immersive window is that screen, and always carries it.");
    }
    ImGui::BeginDisabled(!mkw::vr::OpenXRIsRunning());
    bool settingsPanelOpen = mkw::vr::OpenXRSettingsPanelOpen();
    if (ImGui::Checkbox("Show these settings in the headset", &settingsPanelOpen)) {
        mkw::vr::OpenXRSetSettingsPanelOpen(settingsPanelOpen);
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip(
            "Opens these settings on a panel in front of you, in menus and sports alike.\n"
            "In the headset, left Y opens and closes it too (with Gamepad VR controllers,\n"
            "click both thumbsticks together instead).\n"
            "Aim at it and pull a trigger to change a setting; push a thumbstick to scroll.\n"
            "While it is open the game does not see the VR controllers.");
    }

    ImGui::Separator();
    // Asks once more before anything changes: the button turns into the choice.
    if (!g_vrResetArmed) {
        if (ImGui::Button("Reset VR settings")) {
            g_vrResetArmed = true;
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip(
                "Puts every setting on the VR and Camera tabs back to its default, at once. Enable "
                "OpenXR VR and the controllers keep theirs.");
        }
    } else {
        ImGui::TextUnformatted("Reset every VR and Camera setting to its default?");
        if (ImGui::Button("Reset###VrResetConfirm")) {
            ResetVrSettings();
            g_vrResetArmed = false;
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel###VrResetCancel")) {
            g_vrResetArmed = false;
        }
    }
}

// For the log lines of a camera change.
const char* CameraModeLogName(mkw::vr::CameraMode mode) {
    return mode == mkw::vr::CameraMode::FirstPerson ? "first person" : "game camera";
}

// The view inside the sports: the F10 bar's Camera menu and the headset panel's Camera tab.
void DrawVrCameraSettings() {
    // All of it shapes the immersive race view, which Flat Screen mode (VR > Race view) replaces.
    if (g_vrFlatScreen) {
        ImGui::TextDisabled("Sport view (under VR) is Flat screen: these apply to the immersive views.");
    }
    ImGui::BeginDisabled(g_vrFlatScreen);
    if (ImGui::SliderFloat("Lean back angle (deg)", &g_vrLeanBackDegrees,
                           -RuntimeConfigFile::kVrLeanBackDegreesLimit,
                           RuntimeConfigFile::kVrLeanBackDegreesLimit, "%.1f")) {
        mkw::vr::OpenXRSetLeanBackDegrees(g_vrLeanBackDegrees);
        RuntimeConfigFile::SetVrLeanBackDegrees(g_vrLeanBackDegrees);
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip(
            "Tilts the game camera back with you when you play reclined, so set it to "
            "roughly how far back your seat is and the track comes back in front of you "
            "instead of above. 0 applies no tilt. Unlike recentering (under VR), this "
            "deliberately does pitch the view, and looking sideways while it is set will "
            "roll the horizon the way a real recline would.");
    }
    ImGui::Separator();
    // The sport in progress: switched here or by the click below, never saved.
    if (mkw::vr::MkwVRInRace()) {
        const bool switchable = mkw::vr::MkwVRCameraSwitchAvailable();
        int camera = static_cast<int>(mkw::vr::MkwVRSelectedCameraMode());
        ImGui::BeginDisabled(!switchable);
        if (ImGui::Combo(g_vrFlatScreen ? "This sport (not in Flat screen)###VrSportCamera"
                         : !switchable  ? "This sport (not here)###VrSportCamera"
                                        : "This sport###VrSportCamera",
                         &camera, kVrCameraModeLabels.data(), static_cast<int>(kVrCameraModeLabels.size()))) {
            const auto mode = static_cast<mkw::vr::CameraMode>(camera);
            if (mkw::vr::MkwVRSetCameraMode(mode)) {
                RT_LOG(RT_TAG_RUNTIME) << "[mkw-vr] this sport's camera: " << CameraModeLogName(mode)
                                       << " (settings)" << std::endl;
            }
        }
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            ImGui::SetTooltip("The camera of the sport in progress: your player's own view or the game's camera. "
                              "It is not saved.");
        }
    }
    if (ImGui::Checkbox("Right thumbstick click switches camera", &g_vrFirstPersonToggleClick)) {
        RuntimeConfigFile::SetVrFirstPersonToggleClick(g_vrFirstPersonToggleClick);
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip(
            "Clicking the right thumbstick, on the VR controllers or on a gamepad, switches the "
            "sport's camera between the game's and first person.");
    }
#if defined(MKW_PLATFORM_VISIONOS)
    // The app follows it live (mkw_visionos_real_arms), turning the headset's
    // upperLimbVisibility on or off.
    if (ImGui::Checkbox("Show my real arms", &g_vrRealArms)) {
        RuntimeConfigFile::SetVrRealArms(g_vrRealArms);
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip(
            "The headset shows your own arms and hands over the sport. Off, your arms are hidden "
            "and the VR hands are drawn.");
    }
#endif
#if defined(__ANDROID__) || defined(MKW_PLATFORM_VISIONOS)
    DrawVrHandTrackingSettings();
#endif
    ImGui::Separator();
    constexpr std::array<const char*, 2> kObjectCullingLabels{"Enabled", "Disabled"};
    int objectCulling = g_vrObjectCulling ? 0 : 1;
    if (ImGui::Combo("Object culling", &objectCulling, kObjectCullingLabels.data(),
                     static_cast<int>(kObjectCullingLabels.size()))) {
        g_vrObjectCulling = objectCulling == 0;
        RuntimeConfigFile::SetVrObjectCulling(g_vrObjectCulling);
        mkw::vr::MkwVRObjectCullingApplyConfiguredSettings();
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip(
            "Enabled keeps the game's own culling: characters and objects outside its own camera's "
            "view are not drawn, so a head turn finds them missing. Disabled draws them anyway, at "
            "some GPU cost, and is the PC's default. The draw distance is unchanged, and the Flat "
            "screen view always keeps the game's culling. Applies immediately.");
    }
    ImGui::EndDisabled();
}

// The right-thumbstick click: switches the sport in progress between the game's
// camera and first person, as the "This sport" choice does, never saving it. It
// does nothing in Flat Screen mode (it does in the immersive window, which is
// still the stereo view) and is refused outside the sports, with one log line
// per click. Game thread.
void ToggleFirstPersonCamera() {
    if (g_vrFlatScreen) {
        return;
    }
    const mkw::vr::CameraMode mode = mkw::vr::NextCameraMode(mkw::vr::MkwVRSelectedCameraMode());
    if (!mkw::vr::MkwVRSetCameraMode(mode)) {
        RT_LOG(RT_TAG_RUNTIME) << "[mkw-vr] right thumbstick click ignored: "
                               << (mkw::vr::MkwVRInRace() ? "no first person here" : "not in a sport")
                               << std::endl;
        return;
    }
    RT_LOG(RT_TAG_RUNTIME) << "[mkw-vr] this sport's camera: " << CameraModeLogName(mode)
                           << " (right thumbstick click)" << std::endl;
}

// A gamepad whose right thumbstick click reaches the game (bound to a
// GameCube control on its port) keeps it; toggling the camera as well would
// fire both.
bool RightStickDrivesGame(SDL_Gamepad* gamepad) {
    if (gamepad == nullptr) {
        return false;
    }
    for (uint32_t port = 0; port < PAD_MAX_CONTROLLERS; ++port) {
        const s32 index = PADGetIndexForPort(port);
        if (index < 0 || PADGetSDLGamepadForIndex(static_cast<u32>(index)) != gamepad) {
            continue;
        }
        for (auto* mappings : {&PADGetButtonMappings, &PADGetAltButtonMappings}) {
            u32 count = 0;
            const PADButtonMapping* list = (*mappings)(port, &count);
            for (u32 i = 0; list != nullptr && i < count; ++i) {
                if (list[i].nativeButton == SDL_GAMEPAD_BUTTON_RIGHT_STICK) {
                    return true;
                }
            }
        }
        for (size_t control = 0; control < InputBindings::kControls.size(); ++control) {
            const std::string expression = InputBindings::GetExpression(port, control);
            if (expression.find("Thumb R") != std::string::npos || expression.find("Button 11") != std::string::npos) {
                return true;
            }
        }
    }
    return false;
}

// A physical gamepad's right-thumbstick click, while VR runs.
void HandleGamepadFirstPersonClick(const SDL_GamepadButtonEvent& event) {
    const bool right = event.button == SDL_GAMEPAD_BUTTON_RIGHT_STICK;
    const bool left = event.button == SDL_GAMEPAD_BUTTON_LEFT_STICK;
    if ((!right && !left) || mkw::vr::OpenXRIsControllerGamepad(event.which)) {
        return;
    }
    SDL_Gamepad* gamepad = SDL_GetGamepadFromID(event.which);
    auto& click = g_gamepadFirstPersonClicks[event.which];
    const bool held = right ? event.down : click.Held();
    const bool partner = left ? event.down : gamepad != nullptr && SDL_GetGamepadButton(gamepad, SDL_GAMEPAD_BUTTON_LEFT_STICK);
    const bool blocked = g_rebind.active || InputBindings::InputBlocked();
    if (click.Update(held, partner, blocked) && g_vrFirstPersonToggleClick && mkw::vr::OpenXRIsRunning() &&
        !RightStickDrivesGame(gamepad)) {
        ToggleFirstPersonCamera();
    }
}

// Export Logs. SDL shows the folder picker without blocking the game and calls
// back on a thread of its choosing (its own dialog thread on Windows), where the
// copy then runs; the menu only reads the outcome through this state.
struct LogExportState {
    std::mutex mutex;
    std::string note;
    std::string message;
    bool failed = false;
};
LogExportState g_logExport;
std::atomic_bool g_logExportInProgress{false};

void SetLogExportMessage(std::string message, bool failed) {
    std::lock_guard lock(g_logExport.mutex);
    g_logExport.message = std::move(message);
    g_logExport.failed = failed;
}

// Captured on the click, so the export describes the moment the player asked.
std::string BuildLogExportNote() {
#if defined(_WIN32)
    const unsigned long pid = ::GetCurrentProcessId();
#else
    const auto pid = static_cast<unsigned long>(::getpid());
#endif
    std::ostringstream note;
    note << "Exported by process " << pid << "; its run folder under Logs ends in _pid" << pid << ".\n"
         << "OpenXR diagnostic logging: " << (g_openxrDiagnosticsLogging ? "on" : "off") << '\n'
         << "OpenXR running: " << (mkw::vr::OpenXRIsRunning() ? "yes" : "no") << '\n';
    if (const auto xrError = mkw::vr::OpenXRLastError(); !xrError.empty()) {
        note << "OpenXR last error: " << xrError << '\n';
    }
    return note.str();
}

void SDLCALL OnLogExportFolderChosen(void*, const char* const* filelist, int) {
    // SDL's C caller must never see an exception.
    try {
        if (filelist == nullptr) {
            SetLogExportMessage(std::string("Could not open the folder picker: ") + SDL_GetError(), true);
        } else if (filelist[0] == nullptr) {
            SetLogExportMessage("Export canceled.", false);
        } else {
            std::string note;
            {
                std::lock_guard lock(g_logExport.mutex);
                note = g_logExport.note;
            }
            SetLogExportMessage("Exporting...", false);
            const auto result = log_export::ExportLogs(
                RuntimeConfigFile::ApplicationDataDirectory() / "Logs", RuntimeConfigFile::ResolveConfigPath(),
                RuntimeConfigFile::PathFromUtf8(filelist[0]), note, std::chrono::system_clock::now());
            const std::string destination = RuntimeConfigFile::PathToUtf8(result.destination);
            if (result.Succeeded()) {
                SetLogExportMessage("Exported " + std::to_string(result.files_copied) + " files to " + destination,
                                    false);
            } else if (!result.destination.empty()) {
                SetLogExportMessage("Exported " + std::to_string(result.files_copied) + " files to " + destination +
                                        ", but " + std::to_string(result.files_failed) +
                                        " could not be copied: " + result.error,
                                    true);
            } else {
                SetLogExportMessage("Export failed: " + result.error, true);
            }
            RT_LOG(RT_TAG_RUNTIME) << "Log export to " << destination << ": " << result.files_copied
                                   << " file(s) copied, " << result.files_failed << " failed"
                                   << (result.error.empty() ? "" : " (" + result.error + ")") << std::endl;
        }
    } catch (const std::exception& exception) {
        SetLogExportMessage(std::string("Export failed: ") + exception.what(), true);
    } catch (...) {
        SetLogExportMessage("Export failed.", true);
    }
    g_logExportInProgress.store(false, std::memory_order_release);
}

void StartLogExport() {
    bool expected = false;
    if (!g_logExportInProgress.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
        return;
    }
    {
        std::lock_guard lock(g_logExport.mutex);
        g_logExport.note = BuildLogExportNote();
    }
    SetLogExportMessage("Choose the folder to export the logs into.", false);
    // Parented to the game window so the picker opens in front of it. SDL may
    // call back before returning if the dialog cannot be shown at all.
    SDL_ShowOpenFolderDialog(&OnLogExportFolderChosen, nullptr, SDL_GetKeyboardFocus(), nullptr, false);
}

void DrawDiagnosticsSettings() {
    if (ImGui::Checkbox("OpenXR diagnostic logging", &g_openxrDiagnosticsLogging)) {
        mkw::vr::diagnostics::SetEnabled(g_openxrDiagnosticsLogging);
        RuntimeConfigFile::SetDiagnosticsOpenXRLogging(g_openxrDiagnosticsLogging);
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip(
            "Writes VR frame timing to console.log once per second: late, skipped, repeated and\n"
            "empty (black) frames, how long each frame waited for the game and for rendering,\n"
            "head-tracking loss, reference-space changes, and the headset's view layout.\n"
            "Turn it on to report stutter or black frames in VR, and off again afterwards.\n"
            "Off by default. Applies immediately and is remembered.");
    }
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + Scaled(380.0f));
    if (g_openxrDiagnosticsLogging && !mkw::vr::OpenXRIsRunning()) {
        ImGui::TextDisabled("OpenXR is not running, so nothing is logged until a VR session starts.");
    }
    ImGui::PopTextWrapPos();
    ImGui::Separator();
    const bool exporting = g_logExportInProgress.load(std::memory_order_acquire);
    ImGui::BeginDisabled(exporting);
    if (ImGui::Button("Export Logs")) {
        StartLogExport();
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip(
            "Choose a folder, and the logs of recent sessions (the last four days, this one\n"
            "included) are copied into a new ViiSportsResort-logs folder there, together with\n"
            "Config.toml. Zip that folder to attach it to a bug report.");
    }
    std::string message;
    bool failed = false;
    {
        std::lock_guard lock(g_logExport.mutex);
        message = g_logExport.message;
        failed = g_logExport.failed;
    }
    if (!message.empty()) {
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + Scaled(380.0f));
        if (failed) {
            ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.35f, 1.0f), "%s", message.c_str());
        } else {
            ImGui::TextDisabled("%s", message.c_str());
        }
        ImGui::PopTextWrapPos();
    }
}

void DrawPartnerTvControls(bool livePush = true) {
    ImGui::PushID("PartnerTvControls");
    ImGui::SeparatorText("TV 3D del Companero / Pantalla Movible (VR)");

    const float modeBtnH = ImGui::GetFrameHeight() * 1.25f;
    const auto drawModeButton = [&](const char* label, int modeValue, bool sameLine) {
        if (sameLine) {
            ImGui::SameLine();
        }
        const bool selected = (g_partnerTvMode == modeValue);
        if (selected) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.06f, 0.56f, 0.88f, 1.0f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.12f, 0.65f, 0.96f, 1.0f));
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.04f, 0.48f, 0.78f, 1.0f));
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 1.0f, 1.0f, 1.0f));
        }
        const bool clicked = ImGui::Button(label, ImVec2(0.0f, modeBtnH));
        if (selected) {
            ImGui::PopStyleColor(4);
        }
        if (clicked) {
            g_partnerTvMode = modeValue;
            if (livePush) {
                PushPartnerTvToAurora(false);
            }
            SavePartnerTvConfig();
        }
    };

    drawModeButton("Apagado", 0, false);
    drawModeButton("TV Proyector 3D (Mundo)", 1, true);
    drawModeButton("Flotante Movible", 2, true);

    ImGui::Spacing();
    ImGui::TextDisabled("Posicion rapida (1 clic):");
    const float presetH = ImGui::GetFrameHeight() * 1.15f;
    const float regionMaxX = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
    const float spacingX = ImGui::GetStyle().ItemSpacing.x;
    const auto drawPreset = [&](const char* label, int modeVal, float x, float y, float dist, float w, float op,
                                bool first) {
        if (!first) {
            const float needed =
                ImGui::CalcTextSize(label).x + ImGui::GetStyle().FramePadding.x * 2.0f + spacingX;
            const float nextX = ImGui::GetItemRectMax().x + needed;
            if (nextX <= regionMaxX) {
                ImGui::SameLine();
            }
        }
        if (ImGui::Button(label, ImVec2(0.0f, presetH))) {
            g_partnerTvMode = modeVal;
            g_partnerTvOffsetX = x;
            g_partnerTvOffsetY = y;
            g_partnerTvDistance = dist;
            g_partnerTvWidth = w;
            g_partnerTvOpacity = op;
            if (livePush) {
                PushPartnerTvToAurora(false);
            }
            SavePartnerTvConfig();
        }
    };

    drawPreset("Arriba-Izq", 2, -0.62f, 0.38f, 1.80f, 0.72f, 0.55f, true);
    drawPreset("Arriba-Der", 2, 0.62f, 0.38f, 1.80f, 0.72f, 0.55f, false);
    drawPreset("Abajo-Izq", 2, -0.58f, -0.34f, 1.75f, 0.68f, 0.55f, false);
    drawPreset("Abajo-Der", 2, 0.58f, -0.34f, 1.75f, 0.68f, 0.55f, false);
    drawPreset("Proyector Arena", 1, 0.00f, 0.95f, 3.20f, 1.75f, 0.90f, false);

    ImGui::Spacing();
    const float sliderW = std::min(ImGui::GetContentRegionAvail().x * 0.58f, Scaled(260.0f));
    bool liveChanged = false;
    bool commitSave = false;

    int opacityPercent = static_cast<int>(std::lround(g_partnerTvOpacity * 100.0f));
    ImGui::SetNextItemWidth(sliderW);
    if (ImGui::SliderInt("Opacidad (%)", &opacityPercent, 15, 100, "%d%%", ImGuiSliderFlags_AlwaysClamp)) {
        g_partnerTvOpacity = static_cast<float>(opacityPercent) / 100.0f;
        liveChanged = true;
    }
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        commitSave = true;
    }

    ImGui::SetNextItemWidth(sliderW);
    if (ImGui::SliderFloat("Posicion Horizontal (X)", &g_partnerTvOffsetX, -1.80f, 1.80f, "%.2f m",
                           ImGuiSliderFlags_AlwaysClamp)) {
        liveChanged = true;
    }
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        commitSave = true;
    }

    ImGui::SetNextItemWidth(sliderW);
    if (ImGui::SliderFloat("Posicion Vertical (Y)", &g_partnerTvOffsetY, -1.00f, 1.40f, "%.2f m",
                           ImGuiSliderFlags_AlwaysClamp)) {
        liveChanged = true;
    }
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        commitSave = true;
    }

    ImGui::SetNextItemWidth(sliderW);
    if (ImGui::SliderFloat("Distancia (m)", &g_partnerTvDistance, 0.80f, 4.80f, "%.2f m",
                           ImGuiSliderFlags_AlwaysClamp)) {
        liveChanged = true;
    }
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        commitSave = true;
    }

    ImGui::SetNextItemWidth(sliderW);
    if (ImGui::SliderFloat("Tama\xC3\xB1o (m)", &g_partnerTvWidth, 0.35f, 2.40f, "%.2f m",
                           ImGuiSliderFlags_AlwaysClamp)) {
        liveChanged = true;
    }
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        commitSave = true;
    }

    if (liveChanged && livePush) {
        PushPartnerTvToAurora(false);
    }
    if (commitSave) {
        SavePartnerTvConfig();
    }
    ImGui::PopID();
}

// Multiplayer (Netplay) menu: the live lockstep status, plus the [netplay]
// section of Config.toml as it will be read on the next launch. Editing the
// controls below never touches the running session (the UDP socket, ports
// and player slots were fixed at startup); Save writes the whole section in
// one parse-and-rewrite of Config.toml, the same EditConfigFile pattern the
// per-setting RuntimeConfigFile setters use.
void DrawNetplaySettings() {
    ImGui::SeparatorText("Status");
    if (mkw::netplay::IsNetplayEnabled()) {
        const auto& cfg = mkw::netplay::GetConfig();
        const mkw::netplay::PeerStatus peer = mkw::netplay::GetPeerStatus();
        ImGui::Text("Role: %s", kNetplayRoleLabels[static_cast<int>(cfg.role)]);
        ImGui::Text("Local player: %u of %u players", static_cast<unsigned>(mkw::netplay::LocalPlayerIndex() + 1u),
                    static_cast<unsigned>(mkw::netplay::PlayerCount()));
        const int activeCh = DetectChannelFromPorts(cfg.local_port, cfg.peer_port, cfg.role);
        if (activeCh >= 0) {
            ImGui::Text("Channel: CH %d (local :%u / peer :%u)", activeCh + 1,
                        static_cast<unsigned>(cfg.local_port), static_cast<unsigned>(cfg.peer_port));
        } else {
            ImGui::Text("Ports: Custom (local :%u / peer :%u)",
                        static_cast<unsigned>(cfg.local_port), static_cast<unsigned>(cfg.peer_port));
        }
        if (peer.peer_lost) {
            ImGui::TextColored(ImVec4(0.95f, 0.35f, 0.35f, 1.0f),
                               "Connection: Peer desconectado (stall %u ms)", peer.stall_ms);
        } else if (peer.connected) {
            ImGui::TextColored(ImVec4(0.25f, 0.90f, 0.55f, 1.0f),
                               "Connection: Conectado | Ping (RTT): %u ms", peer.rtt_ms);
        } else {
            ImGui::TextColored(ImVec4(0.95f, 0.78f, 0.30f, 1.0f), "Connection: Esperando peer...");
        }
        ImGui::Spacing();
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.78f, 0.22f, 0.22f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.90f, 0.28f, 0.28f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.68f, 0.16f, 0.16f, 1.0f));
        if (ImGui::Button("Salir de la partida")) {
            SDL_Event quit{};
            quit.type = SDL_EVENT_QUIT;
            if (SDL_PushEvent(&quit)) {
                RT_LOG(RT_TAG_RUNTIME) << "[netplay] Match exit requested from Multiplayer settings\n";
            }
        }
        ImGui::PopStyleColor(3);
    } else if (mkw::netplay::IsDeterministicClockActive()) {
        ImGui::TextDisabled("Deterministic clock only: no peer session is running.");
    } else {
        ImGui::TextDisabled("Netplay is off. Use the Wuhu Lobby at startup or set a role below.");
    }
    ImGui::Text("Lockstep frame: %u", mkw::netplay::CurrentFrame());
    ImGui::Text("Last sync hash: 0x%016llX", static_cast<unsigned long long>(mkw::netplay::LastSyncHash()));
    ImGui::Text("Desyncs: %u", mkw::netplay::DesyncCount());
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("The sync hash is compared every desync-check interval; a desync count above\n"
                          "zero means the peers' guest RAM diverged (different build, different\n"
                          "inputs, or non-deterministic floating point). Both peers must run the\n"
                          "same build.");
    }

    DrawPartnerTvControls(/*livePush=*/true);

    ImGui::SeparatorText("Settings (apply on restart)");
    ImGui::Checkbox("Show Wuhu Multiplayer Lobby on startup", &g_netplayShowLobby);
    ImGui::SetNextItemWidth(Scaled(220.0f));
    ImGui::InputText("Room / Station Name", g_netplayRoomName.data(), g_netplayRoomName.capacity() + 1,
                     ImGuiInputTextFlags_CallbackResize, ExpressionResizeCallback, &g_netplayRoomName);
    int displayChannel = g_netplayChannel + 1;
    ImGui::SetNextItemWidth(Scaled(220.0f));
    if (ImGui::SliderInt("Preferred Channel (1-10)", &displayChannel, 1,
                         static_cast<int>(mkw::netplay::kChannelCount))) {
        g_netplayChannel = displayChannel - 1;
    }
    if (ImGui::Combo("Role", &g_netplayRole, kNetplayRoleLabels.data(),
                     static_cast<int>(kNetplayRoleLabels.size()))) {
        if (g_netplayRole == 2) {
            g_netplayLocalPort = 27889;
            g_netplayPeerPort = 27888;
            g_netplayPlayerIndex = 1;
        } else {
            g_netplayLocalPort = 27888;
            g_netplayPeerPort = 27889;
            g_netplayPlayerIndex = 0;
        }
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Host: this side listens and is player 0. Client: this side connects to\n"
                          "the peer IP below and is player 1. Off: single-player. Both peers\n"
                          "must use the same game build.");
    }
    ImGui::SetNextItemWidth(Scaled(220.0f));
    ImGui::InputText("Peer IP / host", g_netplayPeerHost.data(), g_netplayPeerHost.capacity() + 1,
                     ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CallbackResize,
                     ExpressionResizeCallback, &g_netplayPeerHost);
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Where a client sends its lockstep inputs: the host's IP address on\n"
                          "your LAN, or a Tailscale / VPN address. Ignored while hosting.");
    }
    ImGui::SetNextItemWidth(Scaled(220.0f));
    ImGui::InputInt("Local Port", &g_netplayLocalPort);
    ImGui::SetNextItemWidth(Scaled(220.0f));
    ImGui::InputInt("Peer Port", &g_netplayPeerPort);
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("UDP ports, mirrored on the two peers: the host's local port is the\n"
                          "client's peer port and vice versa (27888 <-> 27889 by default).\n"
                          "Two processes on one PC also need distinct --user-data dirs.");
    }
    ImGui::SliderInt("Player Index", &g_netplayPlayerIndex, 0, 3);
    ImGui::SliderInt("Players", &g_netplayPlayerCount, 1, 4);
    ImGui::SliderInt("Input Delay (frames)", &g_netplayInputDelay, 1, 6);
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Lockstep input delay in frames. Higher hides network jitter at the cost\n"
                          "of input latency; 2 suits LAN / Tailscale, use 3+ on lossy links.");
    }

    if (ImGui::Button("Save Netplay Config (applies on restart)")) {
        const bool saved = SaveNetplayConfigFields(
            g_netplayRoomName, g_netplayChannel, g_netplayShowLobby,
            g_netplayPeerHost, g_netplayLocalPort, g_netplayPeerPort,
            g_netplayPlayerCount, g_netplayInputDelay,
            g_netplayRole, g_netplayPlayerIndex);
        if (saved) {
            g_netplaySaveStatus = "Saved to Config.toml. Restart the game on both peers to apply.";
        } else {
            g_netplaySaveStatus = "Could not save: Config.toml did not parse or is not writable (see console.log).";
        }
    }
    if (!g_netplaySaveStatus.empty()) {
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + Scaled(380.0f));
        if (g_netplaySaveStatus.rfind("Saved", 0) == 0) {
            ImGui::TextColored(ImVec4(0.4f, 0.9f, 0.4f, 1.0f), "%s", g_netplaySaveStatus.c_str());
        } else {
            ImGui::TextColored(ImVec4(1.0f, 0.65f, 0.3f, 1.0f), "%s", g_netplaySaveStatus.c_str());
        }
        ImGui::PopTextWrapPos();
    }
}

void DrawNetplayPeerLostToast() {
    if (!mkw::netplay::IsNetplayEnabled()) {
        return;
    }
    const mkw::netplay::PeerStatus peer = mkw::netplay::GetPeerStatus();
    if (!peer.peer_lost) {
        return;
    }
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const float s = std::clamp(std::min(viewport->Size.x / 1280.0f, viewport->Size.y / 720.0f), 0.72f, 1.4f);
    ImFont* font = g_wuhuDesktopFont ? g_wuhuDesktopFont : ImGui::GetFont();
    const float fontSize = std::max(13.0f, 16.5f * s);
    char toastText[160];
    std::snprintf(toastText, sizeof(toastText),
                  "Conexion perdida con el otro jugador - esperando reconexion... (F10 / Y para salir)  [%.1fs]",
                  static_cast<double>(peer.stall_ms) / 1000.0);
    const ImVec2 textSz = font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, toastText);
    const float padX = 20.0f * s;
    const float padY = 10.0f * s;
    const float dotSpace = 18.0f * s;
    const float pillW = std::min(viewport->Size.x - 24.0f, textSz.x + padX * 2.0f + dotSpace);
    const float pillH = textSz.y + padY * 2.0f;
    const float topY = viewport->Pos.y + (g_topBarVisible ? ImGui::GetFrameHeight() + 14.0f : 14.0f);
    const ImVec2 p0(viewport->Pos.x + (viewport->Size.x - pillW) * 0.5f, topY);
    const ImVec2 p1(p0.x + pillW, p0.y + pillH);
    const float rounding = pillH * 0.5f;

    ImDrawList* dl = ImGui::GetForegroundDrawList();
    dl->AddRectFilled(ImVec2(p0.x + 2.0f, p0.y + 4.0f), ImVec2(p1.x + 2.0f, p1.y + 4.0f),
                      IM_COL32(10, 42, 74, 95), rounding);
    dl->AddRectFilled(p0, p1, IM_COL32(236, 249, 255, 228), rounding);
    dl->AddRectFilled(ImVec2(p0.x + 2.0f, p0.y + 2.0f), ImVec2(p1.x - 2.0f, p0.y + pillH * 0.48f),
                      IM_COL32(255, 255, 255, 115), rounding * 0.85f, ImDrawFlags_RoundCornersTop);
    dl->AddRect(p0, p1, IM_COL32(255, 255, 255, 240), rounding, 0, 2.5f);
    dl->AddRect(ImVec2(p0.x + 2.0f, p0.y + 2.0f), ImVec2(p1.x - 2.0f, p1.y - 2.0f),
                IM_COL32(232, 75, 75, 210), rounding - 2.0f, 0, 1.5f);

    const float pulse = 0.55f + 0.45f * std::sin(static_cast<float>(ImGui::GetTime()) * 6.0f);
    const ImVec2 dotCenter(p0.x + padX + 4.0f * s, (p0.y + p1.y) * 0.5f);
    dl->AddCircleFilled(dotCenter, 7.5f * s, IM_COL32(232, 75, 75, static_cast<int>(80 + 90 * pulse)));
    dl->AddCircleFilled(dotCenter, 4.5f * s, IM_COL32(232, 75, 75, 255));
    dl->AddText(font, fontSize, ImVec2(dotCenter.x + 12.0f * s, p0.y + (pillH - textSz.y) * 0.5f),
                IM_COL32(30, 58, 84, 255), toastText);
}

void DrawFpsOverlay() {
    AuroraPresentTiming presentTiming{};
    aurora_get_present_timing(&presentTiming);
    if (!g_showFps || (RuntimeConfigFile::VrRecordingMode() && mkw::vr::OpenXRIsRunning())) {
        return;
    }

    const ImGuiIO& io = ImGui::GetIO();
    constexpr float kMargin = 10.0f;
    const float top = g_topBarVisible ? ImGui::GetFrameHeight() + kMargin : kMargin;
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x - kMargin, top), ImGuiCond_Always, ImVec2(1.0f, 0.0f));
    ImGui::SetNextWindowBgAlpha(0.55f);
    constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_AlwaysAutoResize |
                                         ImGuiWindowFlags_NoDecoration |
                                         ImGuiWindowFlags_NoFocusOnAppearing |
                                         ImGuiWindowFlags_NoInputs |
                                         ImGuiWindowFlags_NoMove |
                                         ImGuiWindowFlags_NoNav |
                                         ImGuiWindowFlags_NoSavedSettings;
    if (ImGui::Begin("FPS Overlay", nullptr, kFlags)) {
        if (presentTiming.sampleCount == 0) {
            ImGui::TextUnformatted("FPS: --");
        } else {
            // Present timing includes the additional frames produced by
            // interpolation, so this remains the actual displayed FPS.
            ImGui::Text("FPS: %.1f", presentTiming.framesPerSecond);
            // Replay-unsafe frames hold the presented cadence with duplicated
            // slots, so the counter alone reads 180 while the motion on screen
            // is 60 Hz. Surface the divergence instead of hiding it.
            if (presentTiming.effectiveFramesPerSecond <
                presentTiming.framesPerSecond * 0.95) {
                ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.25f, 1.0f), "Motion: %.1f",
                                   presentTiming.effectiveFramesPerSecond);
            }
        }
    }
    ImGui::End();
}

void DrawShaderCompilationStatus() {
    const uint32_t queuedPipelines = aurora_get_queued_pipeline_count();
    if (queuedPipelines == 0) {
        return;
    }

    constexpr float kMargin = 10.0f;
    const float top = g_topBarVisible ? ImGui::GetFrameHeight() + kMargin : kMargin;
    ImGui::SetNextWindowPos(ImVec2(kMargin, top), ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.55f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(7.0f, 4.0f));
    constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_AlwaysAutoResize |
                                        ImGuiWindowFlags_NoDecoration |
                                        ImGuiWindowFlags_NoFocusOnAppearing |
                                        ImGuiWindowFlags_NoInputs |
                                        ImGuiWindowFlags_NoMove |
                                        ImGuiWindowFlags_NoNav |
                                        ImGuiWindowFlags_NoSavedSettings;
    if (ImGui::Begin("Shader Compilation Status", nullptr, kFlags)) {
        ImGui::SetWindowFontScale(0.85f);
        ImGui::Text("%u shader%s compiling", queuedPipelines, queuedPipelines == 1 ? "" : "s");
    }
    ImGui::End();
    ImGui::PopStyleVar();
}

void DrawStartupScreen() {
    if (!StartupScreenVisible()) {
        return;
    }

    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->Pos, ImGuiCond_Always);
    ImGui::SetNextWindowSize(viewport->Size, ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(1.0f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, IM_COL32(0, 0, 0, 255));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_NoDecoration |
                                        ImGuiWindowFlags_NoFocusOnAppearing |
                                        ImGuiWindowFlags_NoInputs |
                                        ImGuiWindowFlags_NoMove |
                                        ImGuiWindowFlags_NoNav |
                                        ImGuiWindowFlags_NoSavedSettings |
                                        ImGuiWindowFlags_NoBringToFrontOnFocus;
    if (ImGui::Begin("ViiSports Resort Startup", nullptr, kFlags)) {
        ImGui::SetWindowFontScale(1.25f);
        constexpr const char* kTitle = "ViiSports Resort";
        const ImVec2 titleSize = ImGui::CalcTextSize(kTitle);
        const float titleX = std::max(0.0f, (viewport->Size.x - titleSize.x) * 0.5f);
        const float startY = std::max(0.0f, (viewport->Size.y - titleSize.y) * 0.5f);
        ImGui::SetCursorPos(ImVec2(titleX, startY));
        ImGui::TextUnformatted(kTitle);
        float nextY = startY + titleSize.y + 12.0f;
        if (g_bootShaderNotice && !g_bootShadersReady.load(std::memory_order_relaxed)) {
            ImGui::SetWindowFontScale(0.9f);
            char line[96];
            std::snprintf(line, sizeof(line), "Compiling shaders, please hold on: %u remaining",
                          aurora_get_queued_pipeline_count());
            const float lineX = std::max(0.0f, (viewport->Size.x - ImGui::CalcTextSize(line).x) * 0.5f);
            ImGui::SetCursorPos(ImVec2(lineX, startY + titleSize.y * 1.8f));
            ImGui::TextUnformatted(line);
            nextY = ImGui::GetCursorPosY() + 4.0f;
        }
#if defined(__ANDROID__)
        const char* const kHint =
            g_bootShaderNotice ? "The first start takes longer. The controllers work when this is done." : "";
#else
        constexpr const char* kHint = "Press F10 to open settings";
#endif
        ImGui::SetWindowFontScale(0.8f);
        const ImVec2 hintSize = ImGui::CalcTextSize(kHint);
        ImGui::SetCursorPos(ImVec2(std::max(0.0f, (viewport->Size.x - hintSize.x) * 0.5f), nextY));
        ImGui::TextUnformatted(kHint);
    }
    ImGui::End();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
}

void UpdateBootShaderState() {
    if (g_bootShadersReady.load(std::memory_order_relaxed)) {
        return;
    }
    const auto now = Clock::now();
    const uint32_t queued = aurora_get_queued_pipeline_count();
    if (queued < g_bootShaderFewestQueued) {
        g_bootShaderFewestQueued = queued;
        g_bootShaderLastProgress = now;
    }
    g_bootShaderNotice |= queued > kBootShaderNoticeThreshold;
    if (queued == 0 || now - g_bootShaderLastProgress > kBootShaderStallLimit) {
        g_bootShadersReady.store(true, std::memory_order_release);
    }
}

void DrawExitPrompt() {
    constexpr const char* kTitle = "Exit";
    if (g_exitPromptOpen && !ImGui::IsPopupOpen(kTitle)) ImGui::OpenPopup(kTitle);
    if (!ImGui::BeginPopupModal(kTitle, &g_exitPromptOpen, ImGuiWindowFlags_AlwaysAutoResize)) return;
    ImGui::TextUnformatted("Quit the game?");
    if (ImGui::Button("Exit", ImVec2(120.0f, 0.0f))) ExitForAuroraWindowClose();
    ImGui::SameLine();
    if (ImGui::Button("Cancel", ImVec2(120.0f, 0.0f))) g_exitPromptOpen = false;
    if (!g_exitPromptOpen) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

void DrawResolutionMenu() {
    const auto resolutionIt = std::find_if(kResolutions.begin(), kResolutions.end(), [](const ResolutionItem& item) {
        return std::fabs(item.scale - g_resolutionScale) < 0.001f;
    });
    const char* resolutionLabel = resolutionIt != kResolutions.end() ? resolutionIt->label : "Custom";
    const std::string resolutionMenuLabel = std::string("Resolution: ") + resolutionLabel;
    if (ImGui::BeginMenu(resolutionMenuLabel.c_str())) {
        for (const auto& resolution : kResolutions) {
            const bool selected = std::fabs(resolution.scale - g_resolutionScale) < 0.001f;
            const bool disabled = IsHighFrameRateMode() && IsHighResolutionScale(resolution.scale);
            ImGui::BeginDisabled(disabled);
            const bool clicked = ImGui::MenuItem(resolution.label, nullptr, selected);
            ImGui::EndDisabled();
            if (clicked) {
                SetResolutionScale(resolution.scale);
            }
        }
        ImGui::EndMenu();
    }
}

void DrawTopBar() {
    if (!g_topBarVisible) {
        return;
    }

    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::GetBackgroundDrawList()->AddRectFilled(viewport->Pos,
        ImVec2(viewport->Pos.x + viewport->Size.x, viewport->Pos.y + viewport->Size.y),
        IM_COL32(0, 0, 0, 70));
    constexpr float kHintMargin = 10.0f;
    ImGui::SetNextWindowPos(ImVec2(viewport->Pos.x + viewport->Size.x * 0.5f,
                                 viewport->Pos.y + ImGui::GetFrameHeight() + kHintMargin),
                            ImGuiCond_Always, ImVec2(0.5f, 0.0f));
    ImGui::SetNextWindowBgAlpha(0.55f);
    if (ImGui::Begin("Settings input hint", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                     ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoFocusOnAppearing)) {
        for (const char* line : {"Settings open - game controls disabled.",
                                 "Press F10 to return to the game."}) {
            ImGui::SetCursorPosX((ImGui::GetWindowWidth() - ImGui::CalcTextSize(line).x) * 0.5f);
            ImGui::TextUnformatted(line);
        }
    }
    ImGui::End();
    if (!ImGui::BeginMainMenuBar()) return;

    ImGui::TextUnformatted("ViiSports Resort");
    ImGui::Separator();
    DrawResolutionMenu();

    if (ImGui::BeginMenu("Graphics")) {
        DrawGraphicsSettings();
        ImGui::EndMenu();
    }

    if (ImGui::BeginMenu("VR")) {
        DrawVrSettings();
        ImGui::EndMenu();
    }

    if (ImGui::BeginMenu("Camera")) {
        DrawVrCameraSettings();
        ImGui::EndMenu();
    }

    ImGui::SetNextWindowSizeConstraints(ImVec2(0.0f, 0.0f), ImVec2(FLT_MAX, ImGui::GetMainViewport()->Size.y * 0.75f));
    if (ImGui::BeginMenu("Controller settings")) {
        DrawControllerSettings();
        // Nest capture under this menu so opening/closing the modal preserves
        // the settings popup and its current port and scroll position.
        DrawRebindPrompt();
        ImGui::EndMenu();
    }

    const std::string audioLabel = g_audioMuted
        ? "Audio: Muted"
        : "Audio: " + std::to_string(g_audioVolumePercent) + "%";
    // Keep the popup ID stable while the Master slider changes the visible
    // label. Without the ### suffix, ImGui treats every new percentage as a
    // different menu and closes the popup on the first drag update.
    const std::string audioMenuLabel = audioLabel + "###AudioSettingsMenu";
    if (ImGui::BeginMenu(audioMenuLabel.c_str())) {
        DrawAudioSettings();
        DrawRebindPrompt();
        ImGui::EndMenu();
    }

    if (ImGui::BeginMenu("Diagnostics")) {
        DrawDiagnosticsSettings();
        ImGui::EndMenu();
    }

    if (ImGui::BeginMenu("Multiplayer (Netplay)")) {
        DrawNetplaySettings();
        ImGui::EndMenu();
    }

    const ImGuiStyle& style = ImGui::GetStyle();
    const float hideWidth = ImGui::CalcTextSize("Hide (F10)").x + style.FramePadding.x * 2.0f;
    const float exitWidth = ImGui::CalcTextSize("X").x + style.FramePadding.x * 2.0f;
    ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(),
                                  ImGui::GetWindowWidth() - hideWidth - exitWidth - style.ItemSpacing.x - 8.0f));
    if (ImGui::MenuItem("Hide (F10)")) {
        SetTopBarVisible(false);
    }
    if (ImGui::MenuItem("X")) {
        g_exitPromptOpen = true;
    }
    ImGui::EndMainMenuBar();
}

// Steam's desktop layout maps B to Escape on Valve controllers.
bool ValveControllerConnected() {
    int count = 0;
    SDL_JoystickID* ids = SDL_GetJoysticks(&count);
    bool found = false;
    for (int i = 0; ids != nullptr && i < count && !found; ++i) {
        found = SDL_GetJoystickVendorForID(ids[i]) == 0x28DE && SDL_GetJoystickProductForID(ids[i]) != 0x11FF;
    }
    SDL_free(ids);
    return found;
}

bool IsToggleKey(const SDL_Event& event, SDL_Scancode code) {
    return event.type == SDL_EVENT_KEY_DOWN && !event.key.repeat && event.key.scancode == code;
}

// Consumes the next key press into the recenter binding while the menu
// button is armed. Esc leaves the existing binding alone, Backspace clears
// it; anything else becomes the new hotkey.
bool CaptureVrRecenterBinding(const SDL_Event& event) {
    if (!g_vrRecenterRebinding || event.type != SDL_EVENT_KEY_DOWN || event.key.repeat) {
        return false;
    }
    g_vrRecenterRebinding = false;
    if (event.key.scancode == SDL_SCANCODE_ESCAPE) {
        return true;
    }
    g_vrRecenterScancode = event.key.scancode == SDL_SCANCODE_BACKSPACE
                               ? SDL_SCANCODE_UNKNOWN
                               : event.key.scancode;
    const char* name = g_vrRecenterScancode == SDL_SCANCODE_UNKNOWN
                           ? nullptr
                           : SDL_GetScancodeName(g_vrRecenterScancode);
    RuntimeConfigFile::SetVrRecenterKey(name ? name : "");
    return true;
}

bool IsMouseActivity(const SDL_Event& event) {
    switch (event.type) {
    case SDL_EVENT_MOUSE_MOTION:
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP:
    case SDL_EVENT_MOUSE_WHEEL:
        return true;
    default:
        return false;
    }
}

// Runs on the thread that pumps SDL events (the same one that calls Draw), so
// the SDL cursor calls are safe here.
void UpdateCursorAutoHide() {
#if defined(__ANDROID__)
    // No pointer icon to manage on a headset, and SDL changes it through Java,
    // which ART aborts on from a guest fiber's stack: Draw runs on whichever
    // guest thread advances the retrace. InitializeRuntimeSettings keeps
    // ImGui's SDL backend off the cursor for the same reason.
#else
    const bool shouldGrab = ResortWiimote::MouseShouldGrab();
    static bool g_mouseGrabbed = false;
    static SDL_Window* g_grabWindow = nullptr;
    static SDL_Rect g_lastMouseRect{0, 0, 0, 0};
    SDL_Window* focusedWindow = SDL_GetKeyboardFocus();
    if (shouldGrab && focusedWindow != nullptr) {
        int winW = 0;
        int winH = 0;
        SDL_GetWindowSize(focusedWindow, &winW, &winH);
        SDL_Rect rect{};
        ResortWiimote::ComputePointerViewportRect(winW, winH, rect.x, rect.y, rect.w, rect.h);
        if (!g_mouseGrabbed || g_grabWindow != focusedWindow ||
            rect.x != g_lastMouseRect.x || rect.y != g_lastMouseRect.y ||
            rect.w != g_lastMouseRect.w || rect.h != g_lastMouseRect.h) {
            SDL_SetWindowMouseRect(focusedWindow, &rect);
            SDL_SetWindowMouseGrab(focusedWindow, true);
            g_mouseGrabbed = true;
            g_grabWindow = focusedWindow;
            g_lastMouseRect = rect;
        }
    } else if (g_mouseGrabbed) {
        if (g_grabWindow != nullptr) {
            SDL_SetWindowMouseRect(g_grabWindow, nullptr);
            SDL_SetWindowMouseGrab(g_grabWindow, false);
        }
        g_mouseGrabbed = false;
        g_lastMouseRect = {0, 0, 0, 0};
    }

    const bool shouldHide =
        ResortWiimote::CursorShouldHide() ||
        (!g_topBarVisible && Clock::now() - g_lastMouseActivity >= kCursorAutoHideDelay);
    if (shouldHide == g_cursorHidden) {
        return;
    }
    g_cursorHidden = shouldHide;
    // ImGui_ImplSDL3_NewFrame calls SDL_ShowCursor every frame unless this flag is set.
    if (shouldHide) {
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
        SDL_HideCursor();
    } else {
        ImGui::GetIO().ConfigFlags &= ~ImGuiConfigFlags_NoMouseCursorChange;
        SDL_ShowCursor();
    }
#endif
}

// Alt+Enter toggles the display mode inside aurora without going through the
// F10 combo, so the active mode is compared against the last persisted one
// every frame and written back on change.
void PersistDisplayModeIfChanged() {
    const int active = static_cast<int>(aurora_get_display_mode());
    if (active == g_displayMode) {
        return;
    }
    g_displayMode = active;
    RuntimeConfigFile::SetDisplayMode(std::string(kDisplayModeConfigNames[static_cast<size_t>(active)]));
}

// The headset's settings panel (vr/openxr_settings_panel.h): the same menus as
// the F10 bar, drawn with an ImGui context of its own at a size fixed in panel
// pixels, operated by the VR controllers' pointer and handed to Aurora, which
// lays it over the eyes. The desktop context is untouched, so the F10 bar and
// the panel can both be open.
struct VrSettingsPanel {
    ImGuiContext* context = nullptr;
    Clock::time_point lastFrame{};
    bool selectHeld = false;
    // Quit game asks first, in place of the tabs; closing the panel answers no.
    bool quitPromptOpen = false;
    bool quitRequested = false;
};
VrSettingsPanel g_vrSettingsPanel;

ImGuiContext* CreateVrSettingsPanelContext() {
    ImGuiContext* const desktop = ImGui::GetCurrentContext();
    const ImGuiIO& desktopIo = ImGui::GetIO();
    ImGuiContext* const context = ImGui::CreateContext();
    ImGui::SetCurrentContext(context);
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    // ImGui's current context is one process-wide pointer, and Aurora's frame
    // worker renders draw data (the desktop overlay, this panel) while this
    // thread may have switched to this context to draw the panel. The WebGPU
    // backend finds its device objects through the current context's IO, so
    // this context carries the desktop's: without them, a render on the worker
    // during the switch reads through a null backend.
    io.BackendRendererUserData = desktopIo.BackendRendererUserData;
    io.BackendRendererName = desktopIo.BackendRendererName;
    // No platform backend draws a cursor for it, and nothing else shows where
    // the controller is aiming.
    io.MouseDrawCursor = true;
    // Aurora's WebGPU backend, which renders this context's draw data, honours it.
    io.BackendFlags |= ImGuiBackendFlags_RendererHasVtxOffset;
    // The default font rasterised at the panel's scale rather than magnified,
    // with an atlas of its own so the desktop font texture is left alone.
    ImFontConfig font;
    font.SizePixels = 13.0f * mkw::vr::kSettingsPanelUiScale;
    io.Fonts->AddFontDefault(&font);
    g_wuhuVrFont = TryAddWuhuFont(io.Fonts, 40.0f);
    unsigned char* pixels = nullptr;
    int width = 0;
    int height = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
    io.Fonts->SetTexID(aurora_imgui_add_texture(static_cast<uint32_t>(width), static_cast<uint32_t>(height), pixels));
    io.Fonts->ClearTexData();
    ImGui::StyleColorsDark();
    ImGuiStyle& style = ImGui::GetStyle();
    style.ScaleAllSizes(mkw::vr::kSettingsPanelUiScale);
    // Nothing behind the panel is meant to be read through it.
    style.Colors[ImGuiCol_WindowBg].w = 0.97f;
    style.Colors[ImGuiCol_PopupBg].w = 0.98f;
    ImGui::SetCurrentContext(desktop);
    return context;
}

// The panel is drawn on a guest fiber, where the Quest's ART aborts on anything that reaches Java,
// and ExitForAuroraWindowClose releases the controllers through SDL. So the button only queues
// SDL's quit event, the request the Quest system menu's Quit and a closed desktop window make:
// Aurora turns it into AURORA_EXIT, which the event pump handles on a safe stack.
void DrawVrQuitPrompt() {
    VrSettingsPanel& panel = g_vrSettingsPanel;
    constexpr const char* kQuestion = "Quit the game?";
    constexpr const char* kNote = "Anything the game has not saved yet is lost.";
    const ImGuiStyle& style = ImGui::GetStyle();
    const float buttonWidth = 120.0f * mkw::vr::kSettingsPanelUiScale;
    const float regionWidth = ImGui::GetContentRegionAvail().x;
    const auto centreNext = [regionWidth](float width) {
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, (regionWidth - width) * 0.5f));
    };
    ImGui::Dummy(ImVec2(0.0f, ImGui::GetContentRegionAvail().y * 0.3f));
    centreNext(ImGui::CalcTextSize(kQuestion).x);
    ImGui::TextUnformatted(kQuestion);
    centreNext(ImGui::CalcTextSize(kNote).x);
    ImGui::TextDisabled("%s", kNote);
    ImGui::Spacing();
    ImGui::Spacing();
    if (panel.quitRequested) {
        // Storing the pipeline caches on the way out can take a moment.
        centreNext(ImGui::CalcTextSize("Quitting...").x);
        ImGui::TextUnformatted("Quitting...");
        return;
    }
    centreNext(buttonWidth * 2.0f + style.ItemSpacing.x);
    if (ImGui::Button("Quit", ImVec2(buttonWidth, 0.0f))) {
        SDL_Event quit{};
        quit.type = SDL_EVENT_QUIT;
        if (SDL_PushEvent(&quit)) {
            RT_LOG(RT_TAG_RUNTIME) << "Quit requested from the headset settings panel\n";
            panel.quitRequested = true;
        } else {
            RT_LOG(RT_TAG_RUNTIME) << "Could not queue the panel's quit request: " << SDL_GetError() << '\n';
        }
    }
    ImGui::SameLine();
    if (ImGui::Button("Cancel", ImVec2(buttonWidth, 0.0f))) {
        panel.quitPromptOpen = false;
    }
}

void DrawVrSettingsPanelWindow() {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->Pos, ImGuiCond_Always);
    ImGui::SetNextWindowSize(viewport->Size, ImGuiCond_Always);
    constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus;
    if (ImGui::Begin("ViiSports Resort settings", nullptr, kFlags)) {
        ImGui::TextUnformatted("ViiSports Resort settings");
        const ImGuiStyle& style = ImGui::GetStyle();
        const float quitWidth = ImGui::CalcTextSize("Quit game").x + style.FramePadding.x * 2.0f;
        const float recenterWidth = ImGui::CalcTextSize("Recenter view").x + style.FramePadding.x * 2.0f;
        const float closeWidth = ImGui::CalcTextSize("Close").x + style.FramePadding.x * 2.0f;
        ImGui::SameLine(ImGui::GetContentRegionMax().x - quitWidth - recenterWidth - closeWidth -
                        style.ItemSpacing.x * 2.0f);
        if (ImGui::Button("Quit game")) {
            g_vrSettingsPanel.quitPromptOpen = true;
        }
        ImGui::SameLine();
        if (ImGui::Button("Recenter view")) {
            mkw::vr::OpenXRRequestRecenter();
        }
        ImGui::SameLine();
        if (ImGui::Button("Close")) {
            mkw::vr::OpenXRSetSettingsPanelOpen(false);
        }
        ImGui::TextDisabled("Aim and pull a trigger to change a setting, push a thumbstick to scroll.");
        ImGui::TextDisabled("%s to close. The game does not see the controllers meanwhile.",
                            mkw::vr::OpenXRGetControllerMode() == mkw::vr::OpenXRControllerMode::Gamepad
                                ? "Click both thumbsticks or press Menu"
                                : "Press left Y or Menu");
        ImGui::Separator();
        if (g_vrSettingsPanel.quitPromptOpen) {
            DrawVrQuitPrompt();
        } else if (ImGui::BeginTabBar("Settings")) {
            const auto tab = [](const char* label, void (*draw)()) {
                if (ImGui::BeginTabItem(label)) {
                    // Its own scrolling region, so the header stays in view.
                    ImGui::BeginChild("Contents");
                    draw();
                    ImGui::EndChild();
                    ImGui::EndTabItem();
                }
            };
            tab("VR", DrawVrSettings);
            tab("Camera", DrawVrCameraSettings);
            tab("Graphics", [] {
                DrawResolutionMenu();
                ImGui::Separator();
                DrawGraphicsSettings();
            });
            tab("Controllers", DrawControllerSettings);
            tab("Audio", DrawAudioSettings);
            tab("Diagnostics", DrawDiagnosticsSettings);
            tab("Multiplayer", DrawNetplaySettings);
            ImGui::EndTabBar();
        }
    }
    ImGui::End();
}

// Called once per presented frame after the desktop menus, with the frame
// worker done: the draw data handed to Aurora must stay put until the next
// frame is encoded, and only the next call here rebuilds it.
void DrawVrSettingsPanel() {
    VrSettingsPanel& panel = g_vrSettingsPanel;
    if (!mkw::vr::OpenXRIsRunning() || !mkw::vr::OpenXRSettingsPanelOpen()) {
        panel.quitPromptOpen = false;
        aurora_imgui_set_stereo_overlay(nullptr, 0.0f);
        return;
    }
    if (panel.context == nullptr) {
        panel.context = CreateVrSettingsPanelContext();
    }
    const mkw::vr::OpenXRSettingsPanelPointer pointer = mkw::vr::OpenXRTakeSettingsPanelPointer();
    const Clock::time_point now = Clock::now();
    float deltaSeconds = 1.0f / 60.0f;
    if (panel.lastFrame != Clock::time_point{}) {
        deltaSeconds = std::clamp(std::chrono::duration<float>(now - panel.lastFrame).count(), 1.0e-4f, 0.25f);
    }
    panel.lastFrame = now;

    ImGuiContext* const desktop = ImGui::GetCurrentContext();
    ImGui::SetCurrentContext(panel.context);
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(mkw::vr::kSettingsPanelWidthPixels, mkw::vr::kSettingsPanelHeightPixels);
    io.DeltaTime = deltaSeconds;
    if (pointer.valid) {
        io.AddMousePosEvent(pointer.x, pointer.y);
    } else {
        io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
    }
    if (pointer.select != panel.selectHeld) {
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, pointer.select);
        panel.selectHeld = pointer.select;
    }
    if (pointer.wheel != 0.0f) {
        io.AddMouseWheelEvent(0.0f, pointer.wheel);
    }
    ImGui::NewFrame();
    DrawVrSettingsPanelWindow();
    ImGui::Render();
    ImDrawData* const drawData = ImGui::GetDrawData();
    ImGui::SetCurrentContext(desktop);
    aurora_imgui_set_stereo_overlay(drawData, mkw::vr::kSettingsPanelWidthFraction);
}

void ApplyInputBlockState() {
    const bool blocked = controller_mapping_wizard::IsActive() || g_rebind.active ||
                         g_exitPromptOpen || g_topBarVisible || StartupScreenVisible();
    PADBlockInput(blocked);
    InputBindings::SetInputBlocked(blocked);
}

// ============================================================================
// Native Wuhu Island Glossy VR & Desktop Pre-Boot Multiplayer Lobby
// ============================================================================
namespace wuhu_lobby {

// Palette from docs/wsr_native_ui_spec.json (2009 Frutiger-Aero Wuhu Island)
constexpr ImU32 kSkyZenith = IM_COL32(11, 102, 212, 255);        // #0B66D4
constexpr ImU32 kSkyMid = IM_COL32(53, 167, 255, 255);           // #35A7FF
constexpr ImU32 kSkyHorizon = IM_COL32(158, 232, 255, 255);      // #9EE8FF
constexpr ImU32 kOceanAqua = IM_COL32(30, 200, 232, 255);        // #1EC8E8
constexpr ImU32 kResortBlue = IM_COL32(0, 136, 214, 255);        // #0088D6
constexpr ImU32 kWhite = IM_COL32(255, 255, 255, 255);           // #FFFFFF
constexpr ImU32 kCardInnerTint = IM_COL32(234, 248, 255, 245);   // #EAF8FF
constexpr ImU32 kAquaRim = IM_COL32(94, 205, 245, 255);          // #5ECDF5
constexpr ImU32 kShadowBlue = IM_COL32(26, 109, 168, 255);       // #1A6DA8
constexpr ImU32 kPillTop = IM_COL32(248, 254, 255, 255);         // #F8FEFF
constexpr ImU32 kPillMid = IM_COL32(216, 244, 255, 255);         // #D8F4FF
constexpr ImU32 kPillBot = IM_COL32(157, 224, 250, 255);         // #9DE0FA
constexpr ImU32 kHeroTop = IM_COL32(72, 198, 255, 255);          // bright aqua top
constexpr ImU32 kHeroMid = IM_COL32(34, 168, 248, 255);          // #32B5FF feel
constexpr ImU32 kHeroBot = IM_COL32(10, 134, 220, 255);          // #0A86DC
constexpr ImU32 kTextHeaderCyan = IM_COL32(21, 153, 216, 255);   // #1599D8
constexpr ImU32 kTextNavy = IM_COL32(30, 58, 84, 255);           // #1E3A54
constexpr ImU32 kTextSlate = IM_COL32(91, 120, 144, 255);        // #5B7890
constexpr ImU32 kSelectedOrange = IM_COL32(255, 155, 26, 255);   // #FF9B1A
constexpr ImU32 kEmerald = IM_COL32(36, 201, 122, 255);          // #24C97A
constexpr ImU32 kAmber = IM_COL32(245, 166, 35, 255);            // #F5A623
constexpr ImU32 kCoral = IM_COL32(232, 75, 75, 255);             // #E84B4B
constexpr ImU32 kFrostedGlassBg = IM_COL32(235, 249, 255, 222);  // rgba(235,249,255,0.87)

enum class PillStyle {
    AquaWhite,
    HeroBlue,
    Emerald,
    Coral,
    Muted,
};

enum class MedallionIcon {
    None,
    Solo,
    Host,
    Network,
    Refresh,
    Gear,
    Exit,
    Join,
    Cancel,
    Ping,
};

enum class LobbyAction {
    None,
    Solo,
    Host,
    JoinRoom,
    JoinDirectIp,
    CancelHandshake,
    Quit,
};

struct LobbyState {
    std::string roomName;
    std::string remoteIp;
    int selectedChannel = 0; // 0..9
    bool useCustomPorts = false;
    int customLocalPort = 27888;
    int customPeerPort = 27889;
    int playerCount = 2;
    int inputDelay = 2;
    bool showLobby = true;
    uint32_t desyncInterval = 300;
    std::string userDataDir;

    bool configModalOpen = false;
    bool inHandshake = false;
    bool hostingHandshake = false;
    std::string connectingTitle;
    std::string connectingDetail;
    std::string errorBanner;
    std::string modalFeedback;
    bool modalFeedbackError = false;
    double lastProbeClickTime = -10.0;

    mkw::netplay::Config activeConfig{};
    LobbyAction pendingAction = LobbyAction::None;
    mkw::netplay::DiscoveredRoom joinTarget{};
};

void EnsureBackdropTextureLoaded() {
    if (g_wuhuBgLoadedAttempted) {
        return;
    }
    g_wuhuBgLoadedAttempted = true;

    std::vector<std::filesystem::path> candidates;
    if (const auto exeDir = RuntimeConfigFile::ExecutableDirectory()) {
        candidates.push_back(*exeDir / "wuhu_lobby_bg.bmp");
    }
    candidates.push_back(RuntimeConfigFile::ApplicationDataDirectory() / "wuhu_lobby_bg.bmp");
    candidates.push_back(std::filesystem::path("wuhu_lobby_bg.bmp"));

    std::error_code ec;
    for (const auto& candidate : candidates) {
        if (!std::filesystem::is_regular_file(candidate, ec)) {
            continue;
        }
        const std::string utf8 = RuntimeConfigFile::PathToUtf8(candidate);
        SDL_Surface* raw = SDL_LoadBMP(utf8.c_str());
        if (raw == nullptr) {
            RT_LOG(RT_TAG_RUNTIME) << "[lobby] SDL_LoadBMP failed for " << utf8 << ": " << SDL_GetError() << std::endl;
            continue;
        }
        SDL_Surface* rgba = SDL_ConvertSurface(raw, SDL_PIXELFORMAT_RGBA32);
        SDL_DestroySurface(raw);
        if (rgba == nullptr) {
            RT_LOG(RT_TAG_RUNTIME) << "[lobby] SDL_ConvertSurface(RGBA32) failed: " << SDL_GetError() << std::endl;
            continue;
        }
        const uint32_t w = static_cast<uint32_t>(rgba->w);
        const uint32_t h = static_cast<uint32_t>(rgba->h);
        if (w > 0 && h > 0 && rgba->pixels != nullptr) {
            const uint32_t rowBytes = w * 4u;
            if (static_cast<uint32_t>(rgba->pitch) == rowBytes) {
                g_wuhuBgTexture = aurora_imgui_add_texture(w, h, rgba->pixels);
            } else {
                std::vector<uint8_t> packed(static_cast<size_t>(rowBytes) * static_cast<size_t>(h));
                const auto* src = static_cast<const uint8_t*>(rgba->pixels);
                for (uint32_t y = 0; y < h; ++y) {
                    std::memcpy(packed.data() + static_cast<size_t>(y) * rowBytes,
                                src + static_cast<size_t>(y) * static_cast<size_t>(rgba->pitch), rowBytes);
                }
                g_wuhuBgTexture = aurora_imgui_add_texture(w, h, packed.data());
            }
            g_wuhuBgWidth = w;
            g_wuhuBgHeight = h;
            RT_LOG(RT_TAG_RUNTIME) << "[lobby] Loaded Wuhu backdrop " << utf8 << " (" << w << "x" << h << ")"
                                   << std::endl;
        }
        SDL_DestroySurface(rgba);
        if (g_wuhuBgTexture != 0) {
            return;
        }
    }
    RT_LOG(RT_TAG_RUNTIME) << "[lobby] wuhu_lobby_bg.bmp not found; using Wuhu tropical sky gradient fallback"
                           << std::endl;
}

void EnsureEmblemTextureLoaded() {
    if (g_wuhuEmblemLoadedAttempted) {
        return;
    }
    g_wuhuEmblemLoadedAttempted = true;

    std::vector<std::filesystem::path> candidates;
    const auto addDir = [&candidates](const std::filesystem::path& dir) {
        candidates.push_back(dir / "wuhu_emblem_rgba.bmp");
        candidates.push_back(dir / "wuhu_emblem.bmp");
    };
    if (const auto exeDir = RuntimeConfigFile::ExecutableDirectory()) {
        addDir(*exeDir);
    }
    addDir(RuntimeConfigFile::ApplicationDataDirectory());
    candidates.push_back(std::filesystem::path("wuhu_emblem_rgba.bmp"));
    candidates.push_back(std::filesystem::path("wuhu_emblem.bmp"));

    std::error_code ec;
    for (const auto& candidate : candidates) {
        if (!std::filesystem::is_regular_file(candidate, ec)) {
            continue;
        }
        const std::string utf8 = RuntimeConfigFile::PathToUtf8(candidate);
        SDL_Surface* raw = SDL_LoadBMP(utf8.c_str());
        if (raw == nullptr) {
            RT_LOG(RT_TAG_RUNTIME) << "[lobby] SDL_LoadBMP failed for emblem " << utf8 << ": " << SDL_GetError()
                                   << std::endl;
            continue;
        }
        SDL_Surface* rgba = SDL_ConvertSurface(raw, SDL_PIXELFORMAT_RGBA32);
        SDL_DestroySurface(raw);
        if (rgba == nullptr) {
            RT_LOG(RT_TAG_RUNTIME) << "[lobby] SDL_ConvertSurface(RGBA32) failed for emblem: " << SDL_GetError()
                                   << std::endl;
            continue;
        }
        const uint32_t w = static_cast<uint32_t>(rgba->w);
        const uint32_t h = static_cast<uint32_t>(rgba->h);
        if (w > 0 && h > 0 && rgba->pixels != nullptr) {
            const uint32_t rowBytes = w * 4u;
            std::vector<uint8_t> packed(static_cast<size_t>(rowBytes) * static_cast<size_t>(h));
            const auto* src = static_cast<const uint8_t*>(rgba->pixels);
            for (uint32_t y = 0; y < h; ++y) {
                std::memcpy(packed.data() + static_cast<size_t>(y) * rowBytes,
                            src + static_cast<size_t>(y) * static_cast<size_t>(rgba->pitch), rowBytes);
            }

            // Detect whether the BMP already carried an alpha channel with transparency;
            // if opaque (e.g., 24-bit BMP), apply smooth-feathered magenta (#FF00FF) chroma-key.
            bool hasExistingAlpha = false;
            const size_t pixelCount = static_cast<size_t>(w) * static_cast<size_t>(h);
            for (size_t i = 0; i < pixelCount; ++i) {
                if (packed[i * 4u + 3u] < 250u) {
                    hasExistingAlpha = true;
                    break;
                }
            }
            if (!hasExistingAlpha) {
                for (size_t i = 0; i < pixelCount; ++i) {
                    uint8_t& r = packed[i * 4u + 0u];
                    uint8_t& g = packed[i * 4u + 1u];
                    uint8_t& b = packed[i * 4u + 2u];
                    uint8_t& a = packed[i * 4u + 3u];
                    if (r > 215u && g < 55u && b > 215u) {
                        r = 0u;
                        g = 0u;
                        b = 0u;
                        a = 0u;
                    } else if (r > 155u && b > 155u && g < 130u) {
                        const int minRB = static_cast<int>(std::min(r, b));
                        const int magentaExcess = minRB - static_cast<int>(g);
                        if (magentaExcess > 60) {
                            const float keep = std::clamp((175.0f - static_cast<float>(magentaExcess)) / 115.0f,
                                                          0.0f, 1.0f);
                            const float despill = 1.0f - keep;
                            r = static_cast<uint8_t>(std::clamp(
                                std::lround(static_cast<float>(r) * keep + static_cast<float>(g) * despill), 0L, 255L));
                            b = static_cast<uint8_t>(std::clamp(
                                std::lround(static_cast<float>(b) * keep + static_cast<float>(g) * despill), 0L, 255L));
                            a = static_cast<uint8_t>(std::clamp(std::lround(keep * 255.0f), 0L, 255L));
                        }
                    }
                }
            }

            g_wuhuEmblemTexture = aurora_imgui_add_texture(w, h, packed.data());
            g_wuhuEmblemWidth = w;
            g_wuhuEmblemHeight = h;
            RT_LOG(RT_TAG_RUNTIME) << "[lobby] Loaded Wuhu emblem " << utf8 << " (" << w << "x" << h
                                   << ", chromaKey=" << (hasExistingAlpha ? "off" : "magenta") << ")" << std::endl;
        }
        SDL_DestroySurface(rgba);
        if (g_wuhuEmblemTexture != 0) {
            return;
        }
    }
}

// Fit font size cleanly inside maxWidth so NO label can ever clip or overflow a box.
// The minSize floor used to override maxWidth and clip glyphs mid-letter; the floor now
// only guards against absurd widths, and callers pair this with FitTextEllipsis for the
// hard guarantee.
float FitFontSize(ImFont* font, const char* text, float maxWidth, float idealSize, float minSize) {
    if (text == nullptr || *text == '\0' || maxWidth <= 4.0f) {
        return idealSize;
    }
    const ImVec2 sz = font->CalcTextSizeA(idealSize, FLT_MAX, 0.0f, text);
    if (sz.x <= maxWidth) {
        return idealSize;
    }
    const float scaled = idealSize * (maxWidth / std::max(1.0f, sz.x));
    return std::clamp(scaled, std::min(6.0f, minSize * 0.55f), idealSize);
}

// Hard guarantee: truncate text with a trailing ellipsis so it fits maxWidth at fontSize.
// Never amputates mid-glyph (backs off to a UTF-8 lead byte). Returns text unchanged when it fits.
std::string FitTextEllipsis(ImFont* font, const char* text, float fontSize, float maxWidth) {
    if (text == nullptr || *text == '\0' || maxWidth <= 8.0f) {
        return text ? text : "";
    }
    const ImVec2 sz = font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, text);
    if (sz.x <= maxWidth) {
        return text;
    }
    const char* kEllipsis = "\xE2\x80\xA6"; // U+2026 HORIZONTAL ELLIPSIS in UTF-8
    const float ellW = font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, kEllipsis).x;
    if (ellW >= maxWidth) {
        return "";
    }
    size_t len = std::strlen(text);
    while (len > 0) {
        // Back off to a UTF-8 lead byte so we never split a multi-byte glyph.
        while (len > 0 && (static_cast<unsigned char>(text[len - 1]) & 0xC0) == 0x80) {
            --len;
        }
        if (len > 0) {
            --len;
        }
        std::string cand = std::string(text, len) + kEllipsis;
        if (font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, cand.c_str()).x <= maxWidth) {
            return cand;
        }
    }
    return kEllipsis;
}

// Vertical 2-stop gradient for a sub-band rect. AddRectFilled only emits perimeter vertices,
// so a full-height rect has NO interior vertices at intermediate stops: gradients must be
// drawn as stacked bands so each stop lands on real vertices.
void AddVerticalGradientBand(ImDrawList* dl, ImVec2 p0, ImVec2 p1, float rounding,
                             ImU32 colTop, ImU32 colBot, ImDrawFlags flags) {
    if (p1.x <= p0.x || p1.y <= p0.y) {
        return;
    }
    const int vtxStart = dl->VtxBuffer.Size;
    dl->AddRectFilled(p0, p1, IM_COL32_WHITE, rounding, flags);
    const int vtxEnd = dl->VtxBuffer.Size;
    const float h = std::max(1.0f, p1.y - p0.y);
    const ImVec4 c0 = ImGui::ColorConvertU32ToFloat4(colTop);
    const ImVec4 c1 = ImGui::ColorConvertU32ToFloat4(colBot);
    for (int i = vtxStart; i < vtxEnd; ++i) {
        const float t = std::clamp((dl->VtxBuffer[i].pos.y - p0.y) / h, 0.0f, 1.0f);
        const ImVec4 c(c0.x + (c1.x - c0.x) * t, c0.y + (c1.y - c0.y) * t,
                       c0.z + (c1.z - c0.z) * t, c0.w + (c1.w - c0.w) * t);
        dl->VtxBuffer[i].col = ImGui::ColorConvertFloat4ToU32(c);
    }
}

// 4-stop glossy liquid-glass fill (authentic 2009 Wii Sports Resort Frutiger-Aero curvature:
// bright top tint -> rich jewel mid-band -> luminous bottom caustic bounce glow).
void AddAeroLiquidGlassRect(ImDrawList* dl, ImVec2 p0, ImVec2 p1, float rounding,
                            ImU32 colTop, ImU32 colMid, ImU32 colDeep, ImU32 colBounce,
                            ImDrawFlags flags = ImDrawFlags_RoundCornersAll) {
    if (p1.x <= p0.x || p1.y <= p0.y) {
        return;
    }
    // Base + 3 stacked bands so all 4 stops land on real vertices (see AddVerticalGradientBand).
    dl->AddRectFilled(p0, p1, colDeep, rounding, flags);
    const float hgt = p1.y - p0.y;
    const float yA = p0.y + hgt * 0.44f;
    const float yB = p0.y + hgt * 0.78f;
    const ImDrawFlags topFlags = static_cast<ImDrawFlags>(flags & ImDrawFlags_RoundCornersTop);
    const ImDrawFlags botFlags = static_cast<ImDrawFlags>(flags & ImDrawFlags_RoundCornersBottom);
    AddVerticalGradientBand(dl, p0, ImVec2(p1.x, yA + 1.0f), rounding, colTop, colMid, topFlags);
    AddVerticalGradientBand(dl, ImVec2(p0.x, yA), ImVec2(p1.x, yB + 1.0f), 0.0f, colMid, colDeep, 0);
    AddVerticalGradientBand(dl, ImVec2(p0.x, yB), p1, rounding, colDeep, colBounce, botFlags);
}

void AddRoundedRectGradientV(ImDrawList* dl, ImVec2 p0, ImVec2 p1, float rounding,
                             ImU32 colTop, ImU32 colMid, ImU32 colBot,
                             ImDrawFlags flags = ImDrawFlags_RoundCornersAll) {
    if (p1.x <= p0.x || p1.y <= p0.y) {
        return;
    }
    // Base + 2 stacked bands so the middle stop lands on real vertices.
    dl->AddRectFilled(p0, p1, colMid, rounding, flags);
    const float yM = p0.y + (p1.y - p0.y) * 0.5f;
    const ImDrawFlags topFlags = static_cast<ImDrawFlags>(flags & ImDrawFlags_RoundCornersTop);
    const ImDrawFlags botFlags = static_cast<ImDrawFlags>(flags & ImDrawFlags_RoundCornersBottom);
    AddVerticalGradientBand(dl, p0, ImVec2(p1.x, yM + 1.0f), rounding, colTop, colMid, topFlags);
    AddVerticalGradientBand(dl, ImVec2(p0.x, yM), p1, rounding, colMid, colBot, botFlags);
}

void AddSoftDropShadow(ImDrawList* dl, ImVec2 p0, ImVec2 p1, float rounding, float s) {
    dl->AddRectFilled(ImVec2(p0.x - 2.0f * s, p0.y + 5.0f * s),
                      ImVec2(p1.x + 2.0f * s, p1.y + 9.0f * s),
                      IM_COL32(8, 62, 118, 28), rounding + 3.0f * s);
    dl->AddRectFilled(ImVec2(p0.x - 0.5f * s, p0.y + 2.5f * s),
                      ImVec2(p1.x + 0.5f * s, p1.y + 5.0f * s),
                      IM_COL32(8, 62, 118, 46), rounding + 1.5f * s);
}

// Draws the iconic Wii Sports Resort upper liquid-glass specular dome + subtle bottom caustic rim.
void AddAeroSpecularOverlay(ImDrawList* dl, ImVec2 p0, ImVec2 p1, float rounding,
                            int topGlossAlpha, int bounceAlpha, float s) {
    const float h = p1.y - p0.y;
    const float insetX = std::max(3.0f, 4.0f * s);
    const float insetY = std::max(2.0f, 3.0f * s);
    const ImVec2 sheen0(p0.x + insetX, p0.y + insetY);
    const ImVec2 sheen1(p1.x - insetX, p0.y + h * 0.34f);
    if (sheen1.x > sheen0.x + 4.0f && sheen1.y > sheen0.y + 4.0f) {
        const float sheenR = std::min(rounding - insetY, (sheen1.y - sheen0.y) * 0.92f);
        AddRoundedRectGradientV(dl, sheen0, sheen1, std::max(4.0f, sheenR),
                                IM_COL32(255, 255, 255, topGlossAlpha),
                                IM_COL32(255, 255, 255, (topGlossAlpha * 42) / 100),
                                IM_COL32(255, 255, 255, 10),
                                ImDrawFlags_RoundCornersTop);
    }
    if (bounceAlpha > 0 && h > 20.0f) {
        const ImVec2 b0(p0.x + insetX * 1.5f, p1.y - h * 0.22f);
        const ImVec2 b1(p1.x - insetX * 1.5f, p1.y - insetY);
        if (b1.x > b0.x + 4.0f && b1.y > b0.y + 3.0f) {
            AddRoundedRectGradientV(dl, b0, b1, std::max(3.0f, (b1.y - b0.y) * 0.85f),
                                    IM_COL32(230, 252, 255, 0),
                                    IM_COL32(230, 252, 255, bounceAlpha / 2),
                                    IM_COL32(255, 255, 255, bounceAlpha),
                                    ImDrawFlags_RoundCornersBottom);
        }
    }
}

void DrawBackdrop(ImDrawList* dl, ImVec2 vpPos, ImVec2 vpSize, double timeSec) {
    const ImVec2 vpEnd(vpPos.x + vpSize.x, vpPos.y + vpSize.y);
    if (g_wuhuBgTexture != 0 && g_wuhuBgWidth > 0 && g_wuhuBgHeight > 0) {
        const float imgAspect = static_cast<float>(g_wuhuBgWidth) / static_cast<float>(g_wuhuBgHeight);
        const float vpAspect = vpSize.x / std::max(1.0f, vpSize.y);
        ImVec2 uv0(0.0f, 0.0f);
        ImVec2 uv1(1.0f, 1.0f);
        if (vpAspect > imgAspect) {
            const float keepV = imgAspect / vpAspect;
            uv0.y = (1.0f - keepV) * 0.5f;
            uv1.y = 1.0f - uv0.y;
        } else {
            const float keepU = vpAspect / imgAspect;
            uv0.x = (1.0f - keepU) * 0.5f;
            uv1.x = 1.0f - uv0.x;
        }
        dl->AddImage(g_wuhuBgTexture, vpPos, vpEnd, uv0, uv1, IM_COL32(255, 255, 255, 255));
        // Subtle tropical sunlight veil so the floating glass panel reads cleanly
        dl->AddRectFilledMultiColor(vpPos, vpEnd,
                                    IM_COL32(11, 102, 212, 34), IM_COL32(11, 102, 212, 34),
                                    IM_COL32(220, 249, 255, 42), IM_COL32(220, 249, 255, 42));
        return;
    }

    // Lush Wuhu Island sky-to-ocean gradient fallback
    const float horizonY = vpPos.y + vpSize.y * 0.62f;
    dl->AddRectFilledMultiColor(vpPos, ImVec2(vpEnd.x, horizonY),
                                kSkyZenith, kSkyZenith, kSkyHorizon, kSkyHorizon);
    dl->AddRectFilledMultiColor(ImVec2(vpPos.x, horizonY), vpEnd,
                                kOceanAqua, kOceanAqua, IM_COL32(12, 118, 186, 255), IM_COL32(12, 118, 186, 255));
    // Soft drifting tropical clouds
    const float drift = static_cast<float>(std::fmod(timeSec * 12.0, static_cast<double>(vpSize.x + 260.0f)));
    for (int i = 0; i < 4; ++i) {
        const float cx = vpPos.x + std::fmod(drift + static_cast<float>(i) * vpSize.x * 0.28f, vpSize.x + 240.0f) - 120.0f;
        const float cy = vpPos.y + vpSize.y * (0.14f + 0.08f * static_cast<float>(i % 2));
        dl->AddCircleFilled(ImVec2(cx, cy), vpSize.y * 0.075f, IM_COL32(255, 255, 255, 58), 24);
        dl->AddCircleFilled(ImVec2(cx + vpSize.y * 0.07f, cy + vpSize.y * 0.015f), vpSize.y * 0.055f,
                            IM_COL32(255, 255, 255, 48), 24);
    }
    dl->AddRectFilledMultiColor(ImVec2(vpPos.x, horizonY - 22.0f), ImVec2(vpEnd.x, horizonY + 18.0f),
                                IM_COL32(255, 255, 255, 0), IM_COL32(255, 255, 255, 0),
                                IM_COL32(221, 249, 255, 110), IM_COL32(221, 249, 255, 110));
}

void DrawWuhuScenicBackdropOnly(double nowSec) {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const ImVec2 vpPos = viewport->Pos;
    const ImVec2 vpSize = viewport->Size;
    const ImVec2 vpEnd(vpPos.x + vpSize.x, vpPos.y + vpSize.y);

    ImGui::SetNextWindowPos(vpPos, ImGuiCond_Always);
    ImGui::SetNextWindowSize(vpSize, ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    constexpr ImGuiWindowFlags kBackdropFlags =
        ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground |
        ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus |
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
    if (ImGui::Begin("##WuhuScenicBackdropOnly", nullptr, kBackdropFlags)) {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        DrawBackdrop(dl, vpPos, vpSize, nowSec);
        // Subtle warm tropical sunlight glow across the upper sky
        const float sunPulse = 0.92f + 0.08f * std::sin(static_cast<float>(nowSec) * 0.7f);
        const ImVec2 sunCenter(vpPos.x + vpSize.x * 0.80f, vpPos.y + vpSize.y * 0.16f);
        const float sunBaseR = std::min(vpSize.x, vpSize.y) * 0.24f * sunPulse;
        dl->AddCircleFilled(sunCenter, sunBaseR * 1.45f, IM_COL32(255, 246, 214, 18), 40);
        dl->AddCircleFilled(sunCenter, sunBaseR * 0.90f, IM_COL32(255, 248, 224, 28), 36);
        dl->AddCircleFilled(sunCenter, sunBaseR * 0.42f, IM_COL32(255, 252, 238, 38), 32);
        dl->AddRectFilledMultiColor(vpPos, ImVec2(vpEnd.x, vpPos.y + vpSize.y * 0.28f),
                                    IM_COL32(255, 244, 205, 24), IM_COL32(255, 240, 190, 38),
                                    IM_COL32(255, 244, 205, 0), IM_COL32(255, 244, 205, 0));
    }
    ImGui::End();
    ImGui::PopStyleVar(2);
}

void DrawOutlinedTitle(ImDrawList* dl, ImFont* font, float fontSize, ImVec2 pos,
                       ImU32 fillCol, ImU32 outlineCol, ImU32 shadowCol, const char* text, float strokePx) {
    dl->AddText(font, fontSize, ImVec2(pos.x, pos.y + strokePx * 1.4f), shadowCol, text);
    const float d = std::max(1.0f, strokePx);
    static constexpr std::array<ImVec2, 8> kOffsets = {{
        {-1.0f, 0.0f}, {1.0f, 0.0f}, {0.0f, -1.0f}, {0.0f, 1.0f},
        {-0.7f, -0.7f}, {0.7f, -0.7f}, {-0.7f, 0.7f}, {0.7f, 0.7f},
    }};
    for (const ImVec2& o : kOffsets) {
        dl->AddText(font, fontSize, ImVec2(pos.x + o.x * d, pos.y + o.y * d), outlineCol, text);
    }
    dl->AddText(font, fontSize, pos, fillCol, text);
}

void DrawMedallionIcon(ImDrawList* dl, ImVec2 c, float r, MedallionIcon icon, ImU32 fg, float s) {
    const float lw = std::max(1.5f, 2.2f * s);
    switch (icon) {
    case MedallionIcon::None:
        break;
    case MedallionIcon::Solo: {
        // Stylized Mii silhouette
        dl->AddCircleFilled(ImVec2(c.x, c.y - r * 0.24f), r * 0.28f, fg, 20);
        dl->AddRectFilled(ImVec2(c.x - r * 0.44f, c.y + r * 0.12f),
                          ImVec2(c.x + r * 0.44f, c.y + r * 0.56f), fg, r * 0.26f,
                          ImDrawFlags_RoundCornersTop);
        break;
    }
    case MedallionIcon::Host: {
        // VR headset visor + crisp '+' badge
        dl->AddRectFilled(ImVec2(c.x - r * 0.50f, c.y - r * 0.28f),
                          ImVec2(c.x + r * 0.34f, c.y + r * 0.28f), fg, r * 0.18f);
        dl->AddRectFilled(ImVec2(c.x - r * 0.36f, c.y - r * 0.13f),
                          ImVec2(c.x + r * 0.20f, c.y + r * 0.13f), IM_COL32(230, 248, 255, 220), r * 0.08f);
        const ImVec2 plusC(c.x + r * 0.38f, c.y - r * 0.32f);
        const float pr = r * 0.22f;
        dl->AddLine(ImVec2(plusC.x - pr, plusC.y), ImVec2(plusC.x + pr, plusC.y), fg, lw * 1.15f);
        dl->AddLine(ImVec2(plusC.x, plusC.y - pr), ImVec2(plusC.x, plusC.y + pr), fg, lw * 1.15f);
        break;
    }
    case MedallionIcon::Network: {
        // Globe with equator and meridians
        const float gr = r * 0.52f;
        dl->AddCircle(c, gr, fg, 24, lw);
        dl->AddLine(ImVec2(c.x - gr, c.y), ImVec2(c.x + gr, c.y), fg, lw * 0.85f);
        dl->AddLine(ImVec2(c.x, c.y - gr), ImVec2(c.x, c.y + gr), fg, lw * 0.85f);
        dl->AddEllipse(c, ImVec2(gr * 0.52f, gr), fg, 0.0f, 20, lw * 0.8f);
        break;
    }
    case MedallionIcon::Refresh: {
        const float ar = r * 0.48f;
        dl->PathArcTo(c, ar, -2.5f, 0.35f, 14);
        dl->PathStroke(fg, 0, lw);
        dl->PathArcTo(c, ar, 0.65f, 3.45f, 14);
        dl->PathStroke(fg, 0, lw);
        const ImVec2 tip1(c.x + ar * std::cos(0.35f), c.y + ar * std::sin(0.35f));
        dl->AddTriangleFilled(ImVec2(tip1.x + r * 0.16f, tip1.y - r * 0.08f),
                              ImVec2(tip1.x - r * 0.16f, tip1.y - r * 0.08f),
                              ImVec2(tip1.x + r * 0.02f, tip1.y + r * 0.18f), fg);
        break;
    }
    case MedallionIcon::Gear: {
        const float gr = r * 0.36f;
        dl->AddCircle(c, gr, fg, 18, lw * 1.15f);
        for (int i = 0; i < 6; ++i) {
            const float a = static_cast<float>(i) * 1.0471975f;
            dl->AddLine(ImVec2(c.x + std::cos(a) * gr * 0.95f, c.y + std::sin(a) * gr * 0.95f),
                        ImVec2(c.x + std::cos(a) * r * 0.58f, c.y + std::sin(a) * r * 0.58f), fg, lw * 1.1f);
        }
        break;
    }
    case MedallionIcon::Exit: {
        const float e = r * 0.34f;
        dl->AddLine(ImVec2(c.x - e, c.y - e), ImVec2(c.x + e, c.y + e), fg, lw * 1.2f);
        dl->AddLine(ImVec2(c.x + e, c.y - e), ImVec2(c.x - e, c.y + e), fg, lw * 1.2f);
        break;
    }
    case MedallionIcon::Join: {
        const float t = r * 0.40f;
        dl->AddTriangleFilled(ImVec2(c.x - t * 0.65f, c.y - t * 0.85f),
                              ImVec2(c.x - t * 0.65f, c.y + t * 0.85f),
                              ImVec2(c.x + t * 0.95f, c.y), fg);
        break;
    }
    case MedallionIcon::Cancel: {
        const float e = r * 0.36f;
        dl->AddLine(ImVec2(c.x - e, c.y - e), ImVec2(c.x + e, c.y + e), fg, lw * 1.25f);
        dl->AddLine(ImVec2(c.x + e, c.y - e), ImVec2(c.x - e, c.y + e), fg, lw * 1.25f);
        break;
    }
    case MedallionIcon::Ping: {
        dl->AddCircleFilled(c, r * 0.18f, fg, 12);
        dl->AddCircle(c, r * 0.36f, fg, 16, lw * 0.85f);
        dl->AddCircle(c, r * 0.56f, fg, 18, lw * 0.7f);
        break;
    }
    }
}

bool DrawWuhuGlossPill(ImDrawList* dl, ImFont* font, const char* id, ImVec2 pos, ImVec2 size,
                       const char* title, const char* subtitle, MedallionIcon icon,
                       PillStyle style, bool selected, bool disabled, bool blockInput, float s) {
    bool clicked = false;
    bool hovered = false;
    bool held = false;
    if (!disabled && !blockInput) {
        ImGui::SetCursorScreenPos(pos);
        clicked = ImGui::InvisibleButton(id, size);
        hovered = ImGui::IsItemHovered();
        held = ImGui::IsItemActive();
    }

    const float liftY = (hovered && !held && !disabled) ? -2.0f * s : (held ? 1.0f * s : 0.0f);
    const ImVec2 p0(pos.x, pos.y + liftY);
    const ImVec2 p1(pos.x + size.x, pos.y + size.y + liftY);
    const float h = size.y;
    const float rounding = h * 0.5f;

    ImU32 topCol = IM_COL32(248, 254, 255, 224);
    ImU32 midCol = IM_COL32(214, 244, 255, 218);
    ImU32 deepCol = IM_COL32(146, 220, 250, 226);
    ImU32 bounceCol = IM_COL32(218, 248, 255, 232);
    ImU32 titleCol = kTextNavy;
    ImU32 subCol = IM_COL32(42, 92, 130, 245);
    ImU32 rimCol = kWhite;
    ImU32 bevelCol = IM_COL32(72, 194, 244, 220);
    ImU32 medallionBg = IM_COL32(255, 255, 255, 242);
    ImU32 medallionFg = kResortBlue;

    switch (style) {
    case PillStyle::AquaWhite:
        break;
    case PillStyle::HeroBlue:
        topCol = IM_COL32(122, 224, 255, 242);
        midCol = IM_COL32(34, 178, 248, 242);
        deepCol = IM_COL32(4, 126, 218, 248);
        bounceCol = IM_COL32(76, 208, 255, 246);
        titleCol = kWhite;
        subCol = IM_COL32(232, 250, 255, 248);
        bevelCol = IM_COL32(16, 122, 206, 235);
        medallionBg = IM_COL32(255, 255, 255, 245);
        medallionFg = kResortBlue;
        break;
    case PillStyle::Emerald:
        topCol = IM_COL32(128, 245, 186, 240);
        midCol = IM_COL32(44, 212, 134, 242);
        deepCol = IM_COL32(18, 162, 94, 248);
        bounceCol = IM_COL32(114, 240, 178, 242);
        titleCol = kWhite;
        subCol = IM_COL32(234, 255, 245, 248);
        bevelCol = IM_COL32(16, 134, 78, 235);
        medallionBg = IM_COL32(255, 255, 255, 240);
        medallionFg = IM_COL32(20, 152, 90, 255);
        break;
    case PillStyle::Coral:
        topCol = IM_COL32(255, 152, 152, 242);
        midCol = IM_COL32(242, 88, 88, 244);
        deepCol = IM_COL32(198, 42, 46, 248);
        bounceCol = IM_COL32(255, 142, 142, 242);
        titleCol = kWhite;
        subCol = IM_COL32(255, 238, 238, 248);
        bevelCol = IM_COL32(168, 36, 36, 235);
        medallionBg = IM_COL32(255, 255, 255, 240);
        medallionFg = kCoral;
        break;
    case PillStyle::Muted:
        topCol = IM_COL32(234, 242, 248, 205);
        midCol = IM_COL32(210, 224, 234, 205);
        deepCol = IM_COL32(186, 204, 218, 210);
        bounceCol = IM_COL32(218, 232, 242, 208);
        titleCol = IM_COL32(112, 132, 148, 230);
        subCol = IM_COL32(128, 148, 162, 220);
        rimCol = IM_COL32(255, 255, 255, 195);
        bevelCol = IM_COL32(166, 186, 200, 190);
        medallionBg = IM_COL32(244, 248, 252, 200);
        medallionFg = IM_COL32(132, 150, 164, 220);
        break;
    }

    if (disabled) {
        topCol = IM_COL32(232, 240, 246, 195);
        midCol = IM_COL32(212, 224, 234, 195);
        deepCol = IM_COL32(190, 206, 218, 200);
        bounceCol = IM_COL32(214, 228, 238, 195);
        titleCol = IM_COL32(120, 140, 156, 220);
        subCol = IM_COL32(134, 152, 166, 210);
        medallionFg = IM_COL32(134, 152, 166, 210);
    }

    // No per-pill drop shadow: WSR glass has one candy rim only (shadows stay on big cards).

    // Warm orange-gold Wuhu selection/hover aura (double outer bloom)
    if ((hovered || selected) && !disabled) {
        dl->AddRect(ImVec2(p0.x - 5.0f * s, p0.y - 5.0f * s),
                    ImVec2(p1.x + 5.0f * s, p1.y + 5.0f * s),
                    IM_COL32(255, 168, 42, selected ? 135 : 95), rounding + 5.0f * s, 0, 5.5f * s);
        dl->AddRect(ImVec2(p0.x - 2.2f * s, p0.y - 2.2f * s),
                    ImVec2(p1.x + 2.2f * s, p1.y + 2.2f * s),
                    kSelectedOrange, rounding + 2.2f * s, 0, 2.6f * s);
    }

    // 4-zone liquid-glass convex fill + specular dome + bottom caustic bounce
    AddAeroLiquidGlassRect(dl, p0, p1, rounding, topCol, midCol, deepCol, bounceCol);
    const int glossAlpha = (style == PillStyle::AquaWhite) ? 165 : 135;
    const int bounceAlpha = (style == PillStyle::AquaWhite) ? 80 : 70;
    AddAeroSpecularOverlay(dl, p0, p1, rounding, glossAlpha, bounceAlpha, s);

    // Single bright white candy rim (WSR liquid glass: one rim + top specular, no double hairlines)
    dl->AddRect(p0, p1, rimCol, rounding, 0, std::max(2.0f, 2.2f * s));
    (void)bevelCol;

    // Left circular embossed glass medallion icon (optional)
    const bool hasText = (title != nullptr && *title != '\0');
    const float sidePad = std::max(10.0f, 14.0f * s);
    float textLeft = p0.x + sidePad;
    if (icon != MedallionIcon::None) {
        const float medR = std::min(h * 0.35f, 29.0f * s);
        const ImVec2 medC(hasText ? (p0.x + std::max(h * 0.48f, medR + 10.0f * s)) : ((p0.x + p1.x) * 0.5f),
                          (p0.y + p1.y) * 0.5f);
        dl->AddCircleFilled(ImVec2(medC.x, medC.y + 2.0f * s), medR + 1.2f * s, IM_COL32(10, 66, 122, 58), 28);
        dl->AddCircleFilled(medC, medR, medallionBg, 28);
        // Subtle top glass sheen on the circular medallion
        dl->AddCircleFilled(ImVec2(medC.x, medC.y - medR * 0.24f), medR * 0.62f, IM_COL32(255, 255, 255, 110), 20);
        dl->AddCircle(medC, medR, kAquaRim, 28, std::max(1.2f, 1.6f * s));
        DrawMedallionIcon(dl, medC, medR, icon, medallionFg, s);
        textLeft = medC.x + medR + std::max(8.0f, 11.0f * s);
    }

    if (hasText) {
        const bool hasSub = (subtitle != nullptr && *subtitle != '\0');
        const float textRight = p1.x - sidePad;
        const float availW = std::max(12.0f, textRight - textLeft);
        const float idealTitle = std::clamp(h * (hasSub ? 0.33f : 0.43f), 12.5f, 30.0f * s);
        const float idealSub = std::clamp(h * 0.21f, 10.5f, 19.0f * s);
        const float titleSize = FitFontSize(font, title, availW, idealTitle, 10.0f);
        const float subSize = hasSub ? FitFontSize(font, subtitle, availW, idealSub, 9.5f) : 0.0f;
        // Ellipsis-truncate as the hard guarantee so glyphs are never amputated mid-letter.
        const std::string titleFit = FitTextEllipsis(font, title, titleSize, availW);
        const std::string subFit = hasSub ? FitTextEllipsis(font, subtitle, subSize, availW) : std::string();
        const ImVec2 titleSz = font->CalcTextSizeA(titleSize, FLT_MAX, 0.0f, titleFit.c_str());
        const ImVec2 subSz = hasSub ? font->CalcTextSizeA(subSize, FLT_MAX, 0.0f, subFit.c_str())
                                    : ImVec2(0.0f, 0.0f);

        dl->PushClipRect(ImVec2(p0.x + 4.0f, p0.y + 2.0f), ImVec2(p1.x - 4.0f, p1.y - 2.0f), true);
        if (hasSub) {
            const float gap = std::max(2.0f, 3.0f * s);
            const float totalH = titleSz.y + gap + subSz.y;
            const float startY = p0.y + (h - totalH) * 0.5f;
            // Center title+subtitle as ONE block on a shared axis (not each line independently).
            float tx = textLeft, sx = textLeft;
            if (icon == MedallionIcon::None) {
                const float blockW = std::max(titleSz.x, subSz.x);
                const float blockX = textLeft + std::max(0.0f, (availW - blockW) * 0.5f);
                tx = blockX + (blockW - titleSz.x) * 0.5f;
                sx = blockX + (blockW - subSz.x) * 0.5f;
            }
            if (style != PillStyle::AquaWhite && style != PillStyle::Muted && !disabled) {
                dl->AddText(font, titleSize, ImVec2(tx, startY + 1.5f * s), IM_COL32(8, 52, 96, 130), titleFit.c_str());
            }
            dl->AddText(font, titleSize, ImVec2(tx, startY), titleCol, titleFit.c_str());
            dl->AddText(font, subSize, ImVec2(sx, startY + titleSz.y + gap), subCol, subFit.c_str());
        } else {
            // Center cleanly inside the available text region (even with a left medallion!)
            const float tx = (icon == MedallionIcon::None)
                                 ? (p0.x + std::max(4.0f, (size.x - titleSz.x) * 0.5f))
                                 : (textLeft + std::max(0.0f, (availW - titleSz.x) * 0.5f));
            const float ty = p0.y + (h - titleSz.y) * 0.5f;
            if (style != PillStyle::AquaWhite && style != PillStyle::Muted && !disabled) {
                dl->AddText(font, titleSize, ImVec2(tx, ty + 1.5f * s), IM_COL32(8, 52, 96, 130), titleFit.c_str());
            }
            dl->AddText(font, titleSize, ImVec2(tx, ty), titleCol, titleFit.c_str());
        }
        dl->PopClipRect();
    }

    return clicked;
}

float DrawWuhuBadge(ImDrawList* dl, ImFont* font, ImVec2 pos, const char* text,
                    ImU32 bgTop, ImU32 bgBot, ImU32 textCol, float fontSize, float s) {
    const ImVec2 ts = font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, text);
    const float padX = std::max(9.0f, 11.0f * s);
    const float padY = std::max(3.5f, 4.5f * s);
    const float w = ts.x + padX * 2.0f;
    const float h = ts.y + padY * 2.0f;
    const ImVec2 p1(pos.x + w, pos.y + h);
    const float rounding = h * 0.5f;
    AddRoundedRectGradientV(dl, pos, p1, rounding, bgTop, bgTop, bgBot);
    // Subtle top specular highlight on badges too
    AddRoundedRectGradientV(dl, ImVec2(pos.x + 2.0f, pos.y + 1.5f),
                            ImVec2(p1.x - 2.0f, pos.y + h * 0.48f), rounding * 0.8f,
                            IM_COL32(255, 255, 255, 135), IM_COL32(255, 255, 255, 45),
                            IM_COL32(255, 255, 255, 0), ImDrawFlags_RoundCornersTop);
    dl->AddRect(pos, p1, IM_COL32(255, 255, 255, 230), rounding, 0, std::max(1.2f, 1.6f * s));
    dl->AddText(font, fontSize, ImVec2(pos.x + (w - ts.x) * 0.5f, pos.y + (h - ts.y) * 0.5f), textCol, text);
    return w;
}

const char* PlatformLabel(mkw::netplay::PlatformKind kind) noexcept {
    switch (kind) {
    case mkw::netplay::PlatformKind::PcVr:
        return "PC VR";
    case mkw::netplay::PlatformKind::Quest:
        return "Quest";
    default:
        return "Otro";
    }
}

std::string UnicastDiscoveryTarget(const LobbyState& st) {
    if (st.remoteIp.empty() || st.remoteIp == "127.0.0.1" || st.remoteIp == "0.0.0.0") {
        return {};
    }
    return st.remoteIp;
}

void StartPassiveLobbyDiscovery(const LobbyState& st) {
    const uint32_t ch = static_cast<uint32_t>(
        std::clamp(st.selectedChannel, 0, static_cast<int>(mkw::netplay::kChannelCount) - 1));
    const uint16_t port = st.useCustomPorts
                              ? static_cast<uint16_t>(std::clamp(st.customLocalPort, 1, 65535))
                              : mkw::netplay::ChannelHostPort(ch);
    mkw::netplay::StartDiscovery(false, st.roomName,
                                 st.useCustomPorts ? static_cast<uint8_t>(0xFF) : static_cast<uint8_t>(ch),
                                 port, static_cast<uint8_t>(std::clamp(st.playerCount, 2, 4)),
                                 static_cast<uint8_t>(std::clamp(st.inputDelay, 1, 6)),
                                 UnicastDiscoveryTarget(st));
    mkw::netplay::TriggerFastChannelProbeNow();
}

void DrawLobbyModalSheet(ImDrawList* dl, ImFont* font, LobbyState& st,
                         ImVec2 panelPos, ImVec2 panelSize, bool isVrPanel, float s, double nowSec) {
    const ImVec2 panelEnd(panelPos.x + panelSize.x, panelPos.y + panelSize.y);
    dl->AddRectFilled(panelPos, panelEnd, IM_COL32(10, 56, 102, 132), 20.0f * s);

    const float modalW = std::clamp(panelSize.x * (isVrPanel ? 0.80f : 0.72f),
                                    std::min(panelSize.x - 20.0f, 520.0f), isVrPanel ? 1140.0f : 880.0f);
    const float modalH = std::clamp(panelSize.y * (isVrPanel ? 0.88f : 0.86f),
                                    std::min(panelSize.y - 20.0f, 360.0f), isVrPanel ? 920.0f : 760.0f);
    const ImVec2 m0(panelPos.x + (panelSize.x - modalW) * 0.5f, panelPos.y + (panelSize.y - modalH) * 0.5f);
    const ImVec2 m1(m0.x + modalW, m0.y + modalH);
    const float rounding = 18.0f * s;

    AddSoftDropShadow(dl, m0, m1, rounding, s * 1.3f);
    AddRoundedRectGradientV(dl, m0, m1, rounding,
                            IM_COL32(248, 254, 255, 250),
                            IM_COL32(236, 250, 255, 250),
                            IM_COL32(214, 242, 255, 250));
    dl->AddRect(m0, m1, kWhite, rounding, 0, std::max(2.5f, 3.5f * s));

    const float pad = 18.0f * s;
    const float headerH = 38.0f * s;
    const float closeSz = 30.0f * s;
    const float titleIdeal = std::max(14.5f, 21.0f * s);
    const float titleMaxW = (m1.x - pad - closeSz - 10.0f * s) - (m0.x + pad);
    const float titleFont = FitFontSize(font, "Configuracion, Red y TV 3D del Companero", titleMaxW,
                                        titleIdeal, 11.0f);
    const std::string titleFit = FitTextEllipsis(font, "Configuracion, Red y TV 3D del Companero",
                                                 titleFont, std::max(16.0f, titleMaxW));
    dl->AddText(font, titleFont, ImVec2(m0.x + pad, m0.y + pad * 0.85f), kResortBlue, titleFit.c_str());
    if (DrawWuhuGlossPill(dl, font, "##ModalCloseX",
                          ImVec2(m1.x - pad - closeSz, m0.y + pad * 0.65f), ImVec2(closeSz, closeSz),
                          "", nullptr, MedallionIcon::Exit, PillStyle::AquaWhite, false, false, false, s)) {
        st.configModalOpen = false;
        st.modalFeedback.clear();
    }
    dl->AddLine(ImVec2(m0.x + pad, m0.y + pad + headerH), ImVec2(m1.x - pad, m0.y + pad + headerH),
                IM_COL32(94, 205, 245, 160), 1.5f);

    // Light Wuhu theme for native ImGui inputs inside the modal
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(kTextNavy));
    ImGui::PushStyleColor(ImGuiCol_TextDisabled, ImGui::ColorConvertU32ToFloat4(kTextSlate));
    ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(1.0f, 1.0f, 1.0f, 0.96f));
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, ImVec4(0.92f, 0.98f, 1.0f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, ImVec4(0.86f, 0.96f, 1.0f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImGui::ColorConvertU32ToFloat4(kAquaRim));
    ImGui::PushStyleColor(ImGuiCol_CheckMark, ImGui::ColorConvertU32ToFloat4(kResortBlue));
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.84f, 0.95f, 1.0f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.68f, 0.90f, 1.0f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.45f, 0.80f, 0.98f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_SliderGrab, ImGui::ColorConvertU32ToFloat4(kResortBlue));
    ImGui::PushStyleColor(ImGuiCol_SliderGrabActive, ImGui::ColorConvertU32ToFloat4(kHeroBot));
    ImGui::PushStyleColor(ImGuiCol_Separator, ImGui::ColorConvertU32ToFloat4(kAquaRim));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 8.0f * s);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.5f);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(8.0f * s, 5.0f * s));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8.0f * s, 6.0f * s));

    const float footerH = 54.0f * s;
    const float bodyTop = m0.y + pad + headerH + 8.0f * s;
    const float bodyH = std::max(80.0f, (m1.y - footerH - pad * 0.7f) - bodyTop);
    ImGui::SetCursorScreenPos(ImVec2(m0.x + pad, bodyTop));
    ImGui::BeginChild("##WuhuModalBody", ImVec2(modalW - pad * 2.0f, bodyH), false,
                      ImGuiWindowFlags_NoBackground);
    ImDrawList* childDl = ImGui::GetWindowDrawList();

    const float inputW = std::min(ImGui::GetContentRegionAvail().x * 0.62f, 360.0f * s);
    ImGui::TextUnformatted("Nombre de Sala / Cabina");
    ImGui::SetNextItemWidth(inputW);
    ImGui::InputText("##LobbyRoomName", st.roomName.data(), st.roomName.capacity() + 1,
                     ImGuiInputTextFlags_CallbackResize, ExpressionResizeCallback, &st.roomName);
    if (st.roomName.size() > 30) {
        st.roomName.resize(30);
    }

    ImGui::Spacing();
    ImGui::TextUnformatted("IP Remota / Tailscale (Host)");
    ImGui::SetNextItemWidth(inputW);
    ImGui::InputText("##LobbyRemoteIp", st.remoteIp.data(), st.remoteIp.capacity() + 1,
                     ImGuiInputTextFlags_CallbackResize, ExpressionResizeCallback, &st.remoteIp);
    ImGui::SameLine();
    const ImVec2 probePos = ImGui::GetCursorScreenPos();
    const float probeW = std::max(96.0f, 122.0f * s);
    const float probeH = ImGui::GetFrameHeight() + 2.0f;
    if (DrawWuhuGlossPill(childDl, font, "##BtnTestIp", probePos, ImVec2(probeW, probeH),
                          "Probar IP", nullptr, MedallionIcon::Ping, PillStyle::HeroBlue,
                          false, st.remoteIp.empty(), false, s * 0.85f)) {
        mkw::netplay::UpdateDiscoveryTargetIp(UnicastDiscoveryTarget(st));
        mkw::netplay::TriggerFastChannelProbeNow();
        st.lastProbeClickTime = nowSec;
        st.modalFeedback = "Sondeando " + st.remoteIp + " en :27887 y Canales 1-10...";
        st.modalFeedbackError = false;
    }

    ImGui::Spacing();
    if (ImGui::Checkbox("Usar puerto personalizado (si el puerto del canal esta ocupado)", &st.useCustomPorts)) {
        if (!st.useCustomPorts) {
            st.customLocalPort = static_cast<int>(mkw::netplay::ChannelHostPort(static_cast<uint32_t>(st.selectedChannel)));
            st.customPeerPort = static_cast<int>(mkw::netplay::ChannelClientPort(static_cast<uint32_t>(st.selectedChannel)));
        }
    }
    if (st.useCustomPorts) {
        ImGui::SetNextItemWidth(130.0f * s);
        ImGui::InputInt("Puerto Local", &st.customLocalPort);
        st.customLocalPort = std::clamp(st.customLocalPort, 1, 65535);
        ImGui::SameLine();
        const bool portFree = mkw::netplay::IsLocalUdpPortFree(static_cast<uint16_t>(st.customLocalPort));
        ImGui::TextColored(portFree ? ImVec4(0.10f, 0.62f, 0.34f, 1.0f) : ImVec4(0.84f, 0.22f, 0.22f, 1.0f),
                           portFree ? "[Libre]" : "[Ocupado]");
        ImGui::SetNextItemWidth(130.0f * s);
        ImGui::InputInt("Puerto Remoto (Peer)", &st.customPeerPort);
        st.customPeerPort = std::clamp(st.customPeerPort, 1, 65535);
    } else {
        const uint32_t ch = static_cast<uint32_t>(st.selectedChannel);
        ImGui::TextDisabled("Canal activo CH %u: Host :%u  |  Cliente :%u", ch + 1u,
                            static_cast<unsigned>(mkw::netplay::ChannelHostPort(ch)),
                            static_cast<unsigned>(mkw::netplay::ChannelClientPort(ch)));
    }

    ImGui::Spacing();
    // Players stepper (VR-friendly tap buttons)
    ImGui::TextUnformatted("Jugadores:");
    ImGui::SameLine();
    if (ImGui::Button(" - ##PlayersDec") && st.playerCount > 2) {
        --st.playerCount;
    }
    ImGui::SameLine();
    ImGui::Text(" %dP ", st.playerCount);
    ImGui::SameLine();
    if (ImGui::Button(" + ##PlayersInc") && st.playerCount < 4) {
        ++st.playerCount;
    }

    ImGui::SameLine(0.0f, 22.0f * s);
    ImGui::TextUnformatted("Input Delay:");
    ImGui::SameLine();
    if (ImGui::Button(" - ##DelayDec") && st.inputDelay > 1) {
        --st.inputDelay;
    }
    ImGui::SameLine();
    ImGui::Text(" %df (%s) ", st.inputDelay, st.inputDelay <= 2 ? "LAN" : "Wi-Fi/VPN");
    ImGui::SameLine();
    if (ImGui::Button(" + ##DelayInc") && st.inputDelay < 6) {
        ++st.inputDelay;
    }

    ImGui::Checkbox("Mostrar este Lobby al iniciar el juego", &st.showLobby);

    ImGui::Spacing();
    DrawPartnerTvControls(/*livePush=*/false);
    ImGui::Spacing();
    DrawVrPerfBoostControl();

    if (!st.modalFeedback.empty()) {
        ImGui::Spacing();
        ImGui::TextColored(st.modalFeedbackError ? ImVec4(0.84f, 0.22f, 0.22f, 1.0f)
                                                 : ImVec4(0.08f, 0.52f, 0.78f, 1.0f),
                           "%s", st.modalFeedback.c_str());
    }
    ImGui::EndChild();

    ImGui::PopStyleVar(4);
    ImGui::PopStyleColor(13);

    // Bottom glossy action pills
    const float btnY = m1.y - footerH + 4.0f * s;
    const float btnH = std::max(34.0f, 40.0f * s);
    const float gap = 10.0f * s;
    const float availW = modalW - pad * 2.0f;
    // Measured widths (same method as header/dial) instead of fixed fractions.
    const float footFont = std::clamp(40.0f * s * 0.9f * 0.43f, 11.5f, 20.0f * s);
    float wConnect = std::max(120.0f, font->CalcTextSizeA(footFont, FLT_MAX, 0.0f, "Conectar por IP").x + 86.0f * s);
    float wSave = std::max(150.0f, font->CalcTextSizeA(footFont, FLT_MAX, 0.0f, "Guardar en Config.toml").x + 36.0f * s);
    float wClose = std::max(90.0f, font->CalcTextSizeA(footFont, FLT_MAX, 0.0f, "Cerrar").x + 36.0f * s);
    const float footTotal = wConnect + wSave + wClose + gap * 2.0f;
    if (footTotal > availW && footTotal > 0.0f) {
        const float k = availW / footTotal;
        wConnect *= k; wSave *= k; wClose *= k; // pill-internal fit shrinks text to match
    }

    if (DrawWuhuGlossPill(dl, font, "##ModalConnectIp", ImVec2(m0.x + pad, btnY), ImVec2(wConnect, btnH),
                          "Conectar por IP", nullptr, MedallionIcon::Join, PillStyle::HeroBlue,
                          false, st.remoteIp.empty(), false, s * 0.9f)) {
        st.configModalOpen = false;
        st.pendingAction = LobbyAction::JoinDirectIp;
    }
    if (DrawWuhuGlossPill(dl, font, "##ModalSaveCfg", ImVec2(m0.x + pad + wConnect + gap, btnY),
                          ImVec2(wSave, btnH), "Guardar en Config.toml", nullptr, MedallionIcon::None,
                          PillStyle::Emerald, false, false, false, s * 0.9f)) {
        const uint32_t ch = static_cast<uint32_t>(st.selectedChannel);
        const int saveLocal = st.useCustomPorts ? st.customLocalPort : static_cast<int>(mkw::netplay::ChannelHostPort(ch));
        const int savePeer = st.useCustomPorts ? st.customPeerPort : static_cast<int>(mkw::netplay::ChannelClientPort(ch));
        if (SaveNetplayConfigFields(st.roomName, st.selectedChannel, st.showLobby, st.remoteIp,
                                    saveLocal, savePeer, st.playerCount, st.inputDelay)) {
            st.modalFeedback = "Guardado en Config.toml.";
            st.modalFeedbackError = false;
        } else {
            st.modalFeedback = "No se pudo guardar Config.toml (revisa console.log).";
            st.modalFeedbackError = true;
        }
    }
    if (DrawWuhuGlossPill(dl, font, "##ModalCloseBtn",
                          ImVec2(m0.x + pad + wConnect + wSave + gap * 2.0f, btnY),
                          ImVec2(wClose, btnH), "Cerrar", nullptr, MedallionIcon::None,
                          PillStyle::AquaWhite, false, false, false, s * 0.9f)) {
        st.configModalOpen = false;
        st.modalFeedback.clear();
    }
}

void DrawWuhuLobbyFrame(LobbyState& st, bool isVrPanel, double nowSec) {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const ImVec2 vpPos = viewport->Pos;
    const ImVec2 vpSize = viewport->Size;
    const float s = isVrPanel
                        ? std::clamp(std::min(vpSize.x / 1060.0f, vpSize.y / 760.0f), 0.72f, 1.48f)
                        : std::clamp(std::min(vpSize.x / 1280.0f, vpSize.y / 720.0f), 0.65f, 1.50f);
    ImFont* font = isVrPanel ? (g_wuhuVrFont ? g_wuhuVrFont : ImGui::GetFont())
                             : (g_wuhuDesktopFont ? g_wuhuDesktopFont : ImGui::GetFont());

    ImGui::SetNextWindowPos(vpPos, ImGuiCond_Always);
    ImGui::SetNextWindowSize(vpSize, ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, IM_COL32(0, 0, 0, 0));
    constexpr ImGuiWindowFlags kCanvasFlags =
        ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
        ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollbar |
        ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoBackground;
    if (!ImGui::Begin(isVrPanel ? "##WuhuLobbyVr" : "##WuhuLobbyDesktop", nullptr, kCanvasFlags)) {
        ImGui::End();
        ImGui::PopStyleColor();
        ImGui::PopStyleVar(2);
        return;
    }

    ImDrawList* dl = ImGui::GetWindowDrawList();
    // In VR, the scenic Wuhu Island vista lives on the wide background VirtualScreen behind this
    // floating panel, so leave the area outside the rounded frosted-aqua glass card 100% transparent.
    if (!isVrPanel) {
        DrawBackdrop(dl, vpPos, vpSize, nowSec);
    }

    // Floating Translucent Frosted-Aqua Glass Board (airy Wii Sports Resort Frutiger-Aero glass:
    // lets Wuhu Island's turquoise bay, sunlit sky & palm trees breathe softly through the glass).
    const float marginX = isVrPanel ? 20.0f : std::max(24.0f, vpSize.x * 0.048f);
    const float marginY = isVrPanel ? 20.0f : std::max(18.0f, vpSize.y * 0.044f);
    const ImVec2 panelPos(vpPos.x + marginX, vpPos.y + marginY);
    const ImVec2 panelSize(vpSize.x - marginX * 2.0f, vpSize.y - marginY * 2.0f);
    const ImVec2 panelEnd(panelPos.x + panelSize.x, panelPos.y + panelSize.y);
    const float panelRounding = 28.0f * s;

    AddSoftDropShadow(dl, panelPos, panelEnd, panelRounding, s * (isVrPanel ? 1.3f : 1.6f));
    AddAeroLiquidGlassRect(dl, panelPos, panelEnd, panelRounding,
                           IM_COL32(236, 250, 255, isVrPanel ? 198 : 132),
                           IM_COL32(214, 243, 255, isVrPanel ? 188 : 114),
                           IM_COL32(184, 232, 252, isVrPanel ? 190 : 120),
                           IM_COL32(214, 246, 255, isVrPanel ? 200 : 136));
    // Luminous top glass highlight band + subtle lower caustic reflection
    AddAeroSpecularOverlay(dl, panelPos, panelEnd, panelRounding, 118, 56, s * 1.15f);
    // Single white candy shell (no inner aqua hairline: one rim reads as clean WSR glass)
    dl->AddRect(panelPos, panelEnd, IM_COL32(255, 255, 255, 246), panelRounding, 0, std::max(3.0f, 3.8f * s));

    const float pad = 20.0f * s;
    const float innerX = panelPos.x + pad;
    const float innerW = panelSize.x - pad * 2.0f;
    const bool blockBgInput = st.configModalOpen;

    // ------------------------------------------------------------------------
    // 1. HEADER BAR (airy, clean, zero clipped labels)
    // ------------------------------------------------------------------------
    const float headerH = isVrPanel ? std::clamp(panelSize.y * 0.115f, 72.0f, 108.0f)
                                    : std::clamp(panelSize.y * 0.130f, 52.0f, 88.0f);
    const float headerY = panelPos.y + pad * 0.72f;
    float badgeX = innerX;
    if (g_wuhuEmblemTexture != 0 && g_wuhuEmblemWidth > 0 && g_wuhuEmblemHeight > 0) {
        const float aspect = static_cast<float>(g_wuhuEmblemWidth) / static_cast<float>(g_wuhuEmblemHeight);
        const float maxEmbH = headerH * 1.08f;
        const float maxEmbW = innerW * 0.34f;
        float embH = maxEmbH;
        float embW = embH * aspect;
        if (embW > maxEmbW) {
            embW = maxEmbW;
            embH = embW / std::max(0.1f, aspect);
        }
        const ImVec2 e0(innerX, headerY + (headerH - embH) * 0.5f);
        const ImVec2 e1(e0.x + embW, e0.y + embH);
        dl->AddImage(g_wuhuEmblemTexture, e0, e1, ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f),
                     IM_COL32(255, 255, 255, 255));
        badgeX = e1.x + 14.0f * s;
    } else {
        const float logoFontSize = std::clamp(headerH * 0.56f, 18.0f, isVrPanel ? 48.0f : 38.0f);
        const char* kLogo = "ViiSports Resort VR";
        const ImVec2 logoSz = font->CalcTextSizeA(logoFontSize, FLT_MAX, 0.0f, kLogo);
        const float logoY = headerY + (headerH - logoSz.y) * 0.5f;
        DrawOutlinedTitle(dl, font, logoFontSize, ImVec2(innerX, logoY),
                          kResortBlue, kWhite, IM_COL32(11, 102, 212, 85), kLogo, std::max(1.5f, 2.2f * s));
        badgeX = innerX + logoSz.x + 14.0f * s;
    }

    // No MULTIJUGADOR badge: it duplicated the browser title and crowded the header
    // (WSR headers are logo + at most the right-side actions). mpBadgeW kept for the
    // device-pill collision guard below.
    const float mpBadgeW = 0.0f;

    // Right side of header: concise, optically balanced pills (NEVER clipped!)
    const float hdrBtnH = std::clamp(headerH * 0.68f, 34.0f, isVrPanel ? 62.0f : 50.0f);
    const float hdrBtnY = headerY + (headerH - hdrBtnH) * 0.5f;
    const float hdrTitleIdeal = std::clamp(hdrBtnH * 0.43f, 12.5f, 28.0f * s);
    const float exitLabelW = font->CalcTextSizeA(hdrTitleIdeal, FLT_MAX, 0.0f, "Salir").x;
    const float exitW = std::max(84.0f, exitLabelW + 38.0f * s);
    const float cfgLabelW = font->CalcTextSizeA(hdrTitleIdeal, FLT_MAX, 0.0f, "Ajustes").x;
    const float cfgW = std::max(126.0f, hdrBtnH + cfgLabelW + 38.0f * s);
    const float exitX = innerX + innerW - exitW;
    const float cfgX = exitX - 10.0f * s - cfgW;

    if (DrawWuhuGlossPill(dl, font, "##HdrExit", ImVec2(exitX, hdrBtnY), ImVec2(exitW, hdrBtnH),
                          "Salir", nullptr, MedallionIcon::None, PillStyle::Coral,
                          false, false, blockBgInput, s * 0.88f)) {
        st.pendingAction = LobbyAction::Quit;
    }
    if (DrawWuhuGlossPill(dl, font, "##HdrCfg", ImVec2(cfgX, hdrBtnY), ImVec2(cfgW, hdrBtnH),
                          "Ajustes", nullptr, MedallionIcon::Gear, PillStyle::AquaWhite,
                          st.configModalOpen, st.inHandshake, blockBgInput, s * 0.88f)) {
        st.configModalOpen = !st.configModalOpen;
        st.modalFeedback.clear();
    }

    // Live device / LAN glass status capsule (shown whenever there's clean breathing room)
    const char* deviceStatus =
        mkw::netplay::LocalPlatformKind() == mkw::netplay::PlatformKind::Quest
            ? "Quest · LAN"
            : "PC VR · LAN";
    const float devFont = std::max(12.5f, 15.0f * s);
    const ImVec2 devTextSz = font->CalcTextSizeA(devFont, FLT_MAX, 0.0f, deviceStatus);
    const float devPillW = devTextSz.x + 54.0f * s; // symmetric 27s LED zone + 27s right pad
    const float devPillH = hdrBtnH * 0.86f;
    const float devX = cfgX - 12.0f * s - devPillW;
    if (devX > badgeX + mpBadgeW + 18.0f * s) {
        const ImVec2 d0(devX, headerY + (headerH - devPillH) * 0.5f);
        const ImVec2 d1(d0.x + devPillW, d0.y + devPillH);
        AddSoftDropShadow(dl, d0, d1, devPillH * 0.5f, s * 0.6f);
        AddAeroLiquidGlassRect(dl, d0, d1, devPillH * 0.5f,
                               IM_COL32(252, 255, 255, 224), IM_COL32(226, 246, 255, 212),
                               IM_COL32(194, 234, 252, 216), IM_COL32(236, 252, 255, 224));
        AddAeroSpecularOverlay(dl, d0, d1, devPillH * 0.5f, 155, 65, s * 0.6f);
        dl->AddRect(d0, d1, kWhite, devPillH * 0.5f, 0, std::max(1.8f, 2.2f * s));
        const float pulse = 0.55f + 0.45f * std::sin(static_cast<float>(nowSec) * 3.5f);
        const ImVec2 led(d0.x + 17.0f * s, (d0.y + d1.y) * 0.5f);
        dl->AddCircleFilled(led, 7.2f * s, IM_COL32(36, 201, 122, static_cast<int>(70 + 75 * pulse)));
        dl->AddCircleFilled(led, 4.4f * s, kEmerald);
        dl->AddCircleFilled(ImVec2(led.x - 1.2f * s, led.y - 1.3f * s), 1.5f * s, IM_COL32(255, 255, 255, 225));
        const float txtAreaX = led.x + 10.0f * s;
        const float txtAreaW = (d1.x - 27.0f * s) - txtAreaX;
        dl->AddText(font, devFont,
                    ImVec2(txtAreaX + std::max(0.0f, (txtAreaW - devTextSz.x) * 0.5f),
                           d0.y + (devPillH - devTextSz.y) * 0.5f),
                    kTextNavy, deviceStatus);
    }

    const float headerBottomY = headerY + headerH + 6.0f * s;

    // Query live network discovery snapshot once per frame
    const auto rooms = mkw::netplay::GetDiscoveredRooms();
    const auto channels = mkw::netplay::GetChannelStatuses();

    // ------------------------------------------------------------------------
    // 3. BOTTOM 10-CHANNEL NATIVE GLOSSY GLASS DOCK (balanced proportions!)
    // ------------------------------------------------------------------------
    const float dialH = isVrPanel ? std::clamp(panelSize.y * 0.175f, 154.0f, 184.0f)
                                  : std::clamp(panelSize.y * 0.205f, 100.0f, 156.0f);
    const float dialY = panelEnd.y - pad * 0.85f - dialH;
    const ImVec2 dial0(innerX, dialY);
    const ImVec2 dial1(innerX + innerW, dialY + dialH);
    const float dialRounding = 20.0f * s;

    AddSoftDropShadow(dl, dial0, dial1, dialRounding, s * 0.8f);
    AddAeroLiquidGlassRect(dl, dial0, dial1, dialRounding,
                           IM_COL32(246, 253, 255, isVrPanel ? 204 : 184),
                           IM_COL32(228, 247, 255, isVrPanel ? 196 : 174),
                           IM_COL32(204, 238, 252, isVrPanel ? 200 : 178),
                           IM_COL32(232, 250, 255, isVrPanel ? 208 : 188));
    AddAeroSpecularOverlay(dl, dial0, dial1, dialRounding, 92, 42, s * 0.8f);
    dl->AddRect(dial0, dial1, IM_COL32(255, 255, 255, 242), dialRounding, 0, std::max(2.2f, 2.8f * s));

    const float dialPad = 12.0f * s;
    const float smallBtnH = std::max(26.0f, 30.0f * s);
    const float dialHdrH = smallBtnH + 4.0f * s;
    const float dialHdrFont = std::max(13.5f, 17.5f * s);
    const char* kDialHdr = "Canales 1 - 10";
    const ImVec2 dialHdrSz = font->CalcTextSizeA(dialHdrFont, FLT_MAX, 0.0f, kDialHdr);
    const float smallBtnY = dial0.y + dialPad * 0.52f;
    dl->AddText(font, dialHdrFont,
                ImVec2(dial0.x + dialPad + 2.0f * s, smallBtnY + (smallBtnH - dialHdrSz.y) * 0.5f),
                kResortBlue, kDialHdr);

    // Right controls in dial header: exact measured widths so text never clips!
    char customBadgeText[32];
    if (st.useCustomPorts) {
        std::snprintf(customBadgeText, sizeof(customBadgeText), "Custom :%d", st.customLocalPort);
    } else {
        std::snprintf(customBadgeText, sizeof(customBadgeText), "CH %d · :%u", st.selectedChannel + 1,
                      static_cast<unsigned>(mkw::netplay::ChannelHostPort(static_cast<uint32_t>(st.selectedChannel))));
    }
    const float dialTitleRightX = dial0.x + dialPad + 2.0f * s + dialHdrSz.x;
    const float smallBtnIdealFont = std::clamp(smallBtnH * 0.43f, 11.5f, 20.0f * s);
    const float customW = std::max(98.0f, font->CalcTextSizeA(smallBtnIdealFont, FLT_MAX, 0.0f, customBadgeText).x + 28.0f * s);
    const float pingW = std::max(78.0f, smallBtnH + font->CalcTextSizeA(smallBtnIdealFont, FLT_MAX, 0.0f, "Ping").x + 24.0f * s);
    const float customX = dial1.x - dialPad - customW;
    const float pingX = customX - 8.0f * s - pingW;

    if (DrawWuhuGlossPill(dl, font, "##DialCustomBadge", ImVec2(customX, smallBtnY),
                          ImVec2(customW, smallBtnH), customBadgeText, nullptr, MedallionIcon::None,
                          st.useCustomPorts ? PillStyle::HeroBlue : PillStyle::AquaWhite,
                          st.useCustomPorts, st.inHandshake, blockBgInput, s * 0.72f)) {
        st.configModalOpen = true;
    }
    // Collision guard: on narrow windows the right cluster must clear the dial title.
    if (pingX >= dialTitleRightX + 8.0f * s &&
        DrawWuhuGlossPill(dl, font, "##DialPingBtn", ImVec2(pingX, smallBtnY),
                          ImVec2(pingW, smallBtnH), "Ping", nullptr, MedallionIcon::Ping,
                          PillStyle::AquaWhite, (nowSec - st.lastProbeClickTime) < 0.6,
                          st.inHandshake, blockBgInput, s * 0.72f)) {
        mkw::netplay::TriggerFastChannelProbeNow();
        st.lastProbeClickTime = nowSec;
    }

    // If selected channel is Waiting & compatible, show one-click Join CTA right beside Ping!
    if (!st.useCustomPorts && !st.inHandshake &&
        st.selectedChannel >= 0 && st.selectedChannel < static_cast<int>(mkw::netplay::kChannelCount)) {
        const auto& selCh = channels[static_cast<size_t>(st.selectedChannel)];
        if (selCh.state == mkw::netplay::RoomState::Waiting && selCh.compatible &&
            selCh.current_players < selCh.max_players && !selCh.host_ip.empty()) {
            char joinChLabel[48];
            std::snprintf(joinChLabel, sizeof(joinChLabel), "Unirse CH %d", st.selectedChannel + 1);
            const float joinCtaW = std::max(122.0f, smallBtnH + font->CalcTextSizeA(smallBtnIdealFont, FLT_MAX, 0.0f, joinChLabel).x + 28.0f * s);
            const float joinCtaX = pingX - 8.0f * s - joinCtaW;
            if (joinCtaX >= dialTitleRightX + 16.0f * s &&
                DrawWuhuGlossPill(dl, font, "##DialQuickJoin", ImVec2(joinCtaX, smallBtnY),
                                  ImVec2(joinCtaW, smallBtnH), joinChLabel, nullptr, MedallionIcon::Join,
                                  PillStyle::HeroBlue, false, false, blockBgInput, s * 0.74f)) {
                mkw::netplay::DiscoveredRoom target{};
                target.ip = selCh.host_ip;
                target.name = selCh.room_name.empty() ? ("Canal " + std::to_string(st.selectedChannel + 1)) : selCh.room_name;
                target.host_port = selCh.host_port;
                target.client_port = selCh.client_port;
                target.channel_index = selCh.channel_index;
                target.current_players = selCh.current_players;
                target.max_players = selCh.max_players > 0 ? selCh.max_players : 2;
                target.input_delay_frames = static_cast<uint8_t>(st.inputDelay);
                target.state = selCh.state;
                target.platform = selCh.platform;
                target.compatible = selCh.compatible;
                st.joinTarget = target;
                st.pendingAction = LobbyAction::JoinRoom;
            }
        }
    }

    // 10 true Frutiger-Aero liquid-glass channel tiles
    const float stripY = smallBtnY + dialHdrH + 3.0f * s;
    const float stripH = std::max(46.0f, (dial1.y - dialPad * 0.75f) - stripY);
    const float stripW = (dial1.x - dial0.x) - dialPad * 2.0f;
    const float chGap = std::max(5.0f, 8.0f * s);
    const float chW = (stripW - chGap * static_cast<float>(mkw::netplay::kChannelCount - 1u)) /
                      static_cast<float>(mkw::netplay::kChannelCount);

    for (uint32_t i = 0; i < mkw::netplay::kChannelCount; ++i) {
        const auto& ch = channels[i];
        const ImVec2 c0(dial0.x + dialPad + static_cast<float>(i) * (chW + chGap), stripY);
        const ImVec2 c1(c0.x + chW, c0.y + stripH);
        const bool isSelected = (!st.useCustomPorts && st.selectedChannel == static_cast<int>(i));

        bool chClicked = false;
        bool chHovered = false;
        if (!st.inHandshake && !blockBgInput) {
            ImGui::SetCursorScreenPos(c0);
            char chId[24];
            std::snprintf(chId, sizeof(chId), "##ChPill%u", i);
            chClicked = ImGui::InvisibleButton(chId, ImVec2(chW, stripH));
            chHovered = ImGui::IsItemHovered();
        }

        // Pale frosted-aqua fills; saturation lives in the dot + text only (WSR: one accent at a time)
        ImU32 topC = IM_COL32(236, 255, 246, 232);
        ImU32 midC = IM_COL32(198, 246, 226, 232);
        ImU32 deepC = IM_COL32(152, 232, 198, 240);
        ImU32 bounceC = IM_COL32(216, 252, 236, 236);
        ImU32 dotC = kEmerald;
        ImU32 txtC = IM_COL32(12, 68, 44, 255);
        char line2[28];

        if (!ch.compatible || ch.state == mkw::netplay::RoomState::BuildMismatch) {
            topC = IM_COL32(255, 238, 238, 236);
            midC = IM_COL32(252, 206, 206, 236);
            deepC = IM_COL32(244, 160, 160, 244);
            bounceC = IM_COL32(255, 222, 222, 238);
            dotC = kCoral;
            txtC = IM_COL32(112, 20, 24, 255);
            std::snprintf(line2, sizeof(line2), "Build !=");
        } else if (ch.state == mkw::netplay::RoomState::LocalPortBusy) {
            topC = IM_COL32(255, 238, 238, 236);
            midC = IM_COL32(252, 206, 206, 236);
            deepC = IM_COL32(244, 160, 160, 244);
            bounceC = IM_COL32(255, 222, 222, 238);
            dotC = kCoral;
            txtC = IM_COL32(112, 20, 24, 255);
            std::snprintf(line2, sizeof(line2), "Ocupado");
        } else if (ch.state == mkw::netplay::RoomState::Waiting) {
            topC = IM_COL32(216, 243, 255, 240);
            midC = IM_COL32(152, 217, 253, 242);
            deepC = IM_COL32(86, 179, 240, 248);
            bounceC = IM_COL32(198, 237, 255, 244);
            dotC = kResortBlue;
            txtC = IM_COL32(10, 64, 110, 255);
            const unsigned maxP = ch.max_players > 0 ? ch.max_players : 2u;
            if (ch.ping_ms > 0) {
                std::snprintf(line2, sizeof(line2), "%u/%u · %ums", ch.current_players, maxP, ch.ping_ms);
            } else {
                std::snprintf(line2, sizeof(line2), "%u/%u Esp.", ch.current_players, maxP);
            }
        } else if (ch.state == mkw::netplay::RoomState::InMatch) {
            topC = IM_COL32(255, 247, 224, 236);
            midC = IM_COL32(253, 229, 166, 238);
            deepC = IM_COL32(248, 197, 112, 244);
            bounceC = IM_COL32(255, 239, 198, 240);
            dotC = kAmber;
            txtC = IM_COL32(96, 54, 8, 255);
            std::snprintf(line2, sizeof(line2), "En Juego");
        } else {
            std::snprintf(line2, sizeof(line2), "Libre");
        }

        const float lift = (chHovered && !st.inHandshake) ? -2.5f * s : 0.0f;
        const ImVec2 p0(c0.x, c0.y + lift);
        const ImVec2 p1(c1.x, c1.y + lift);
        const float chRound = std::min(15.0f * s, stripH * 0.34f);

        if (isSelected || chHovered) {
            dl->AddRect(ImVec2(p0.x - 4.0f * s, p0.y - 4.0f * s),
                        ImVec2(p1.x + 4.0f * s, p1.y + 4.0f * s),
                        IM_COL32(255, 168, 42, isSelected ? 135 : 95),
                        chRound + 4.0f * s, 0, 4.5f * s);
            dl->AddRect(ImVec2(p0.x - 2.0f * s, p0.y - 2.0f * s),
                        ImVec2(p1.x + 2.0f * s, p1.y + 2.0f * s),
                        kSelectedOrange, chRound + 2.0f * s, 0, isSelected ? 2.6f * s : 1.8f * s);
        }
        AddAeroLiquidGlassRect(dl, p0, p1, chRound, topC, midC, deepC, bounceC);
        AddAeroSpecularOverlay(dl, p0, p1, chRound, 150, 70, s * 0.72f);
        dl->AddRect(p0, p1, kWhite, chRound, 0, std::max(2.0f, 2.5f * s));

        char chTitle[12];
        std::snprintf(chTitle, sizeof(chTitle), "CH %u", i + 1u);
        const float idealTitle = isVrPanel ? std::clamp(stripH * 0.27f, 15.0f, 26.0f)
                                           : std::clamp(stripH * 0.31f, 12.0f, 20.0f);
        const float idealSub = isVrPanel ? std::clamp(stripH * 0.19f, 12.5f, 18.0f)
                                         : std::clamp(stripH * 0.22f, 10.5f, 14.5f);
        const float dotR = isVrPanel ? std::max(4.4f, 4.2f * s) : std::max(3.2f, 3.6f * s);
        const float dotGap = 5.0f * s;
        const float maxTitleW = std::max(18.0f, chW - 12.0f - dotR * 2.0f - dotGap);
        const float chTitleFont = FitFontSize(font, chTitle, maxTitleW, idealTitle, 10.0f);
        const ImVec2 tSz = font->CalcTextSizeA(chTitleFont, FLT_MAX, 0.0f, chTitle);

        const float pillMaxW = std::max(22.0f, chW - 12.0f);
        const float pillPadX = std::max(6.0f, 8.0f * s);
        const float chSubFont = FitFontSize(font, line2, std::max(14.0f, pillMaxW - pillPadX * 2.0f), idealSub, 9.0f);
        const ImVec2 sSz = font->CalcTextSizeA(chSubFont, FLT_MAX, 0.0f, line2);

        dl->PushClipRect(ImVec2(p0.x + 2.0f, p0.y + 2.0f), ImVec2(p1.x - 2.0f, p1.y - 2.0f), true);

        // Mathematically centered 2-row stack inside the tile
        const float stPillW = std::min(pillMaxW, sSz.x + pillPadX * 2.0f);
        const float stPillH = std::min(stripH * 0.38f, sSz.y + std::max(4.0f, 6.0f * s));
        const float rowGap = std::max(4.0f, stripH * 0.09f);
        const float stackH = tSz.y + rowGap + stPillH;
        const float stackY = p0.y + (stripH - stackH) * 0.5f;

        const float row1W = dotR * 2.0f + dotGap + tSz.x;
        const float row1X = p0.x + (chW - row1W) * 0.5f;
        const ImVec2 dotCPos(row1X + dotR, stackY + tSz.y * 0.5f);
        dl->AddCircleFilled(dotCPos, dotR * 1.85f, (dotC & 0x00FFFFFFu) | (115u << 24), 16);
        dl->AddCircleFilled(dotCPos, dotR, (txtC == kWhite) ? kWhite : dotC, 14);
        dl->AddCircleFilled(ImVec2(dotCPos.x - dotR * 0.25f, dotCPos.y - dotR * 0.28f),
                            std::max(1.0f, dotR * 0.34f), IM_COL32(255, 255, 255, 225), 8);
        if (txtC == kWhite) {
            dl->AddText(font, chTitleFont, ImVec2(row1X + dotR * 2.0f + dotGap, stackY + 1.2f * s),
                        IM_COL32(8, 52, 96, 130), chTitle);
        }
        dl->AddText(font, chTitleFont, ImVec2(row1X + dotR * 2.0f + dotGap, stackY), txtC, chTitle);

        // Centered glossy white inner status badge
        const ImVec2 sp0(p0.x + (chW - stPillW) * 0.5f, stackY + tSz.y + rowGap);
        const ImVec2 sp1(sp0.x + stPillW, sp0.y + stPillH);
        dl->AddRectFilled(sp0, sp1, IM_COL32(255, 255, 255, 226), stPillH * 0.5f);
        dl->AddRect(sp0, sp1, (dotC & 0x00FFFFFFu) | (175u << 24), stPillH * 0.5f, 0, std::max(1.0f, 1.3f * s));
        const ImU32 badgeTxtC = (txtC == kWhite) ? kResortBlue : txtC;
        dl->AddText(font, chSubFont,
                    ImVec2(sp0.x + (stPillW - sSz.x) * 0.5f, sp0.y + (stPillH - sSz.y) * 0.5f),
                    badgeTxtC, line2);
        dl->PopClipRect();

        if (chClicked) {
            const bool alreadySelectedWaiting =
                isSelected && ch.state == mkw::netplay::RoomState::Waiting && ch.compatible &&
                ch.current_players < ch.max_players && !ch.host_ip.empty();
            st.selectedChannel = static_cast<int>(i);
            st.useCustomPorts = false;
            st.errorBanner.clear();
            if (alreadySelectedWaiting) {
                mkw::netplay::DiscoveredRoom target{};
                target.ip = ch.host_ip;
                target.name = ch.room_name.empty() ? ("Canal " + std::to_string(i + 1u)) : ch.room_name;
                target.host_port = ch.host_port;
                target.client_port = ch.client_port;
                target.channel_index = ch.channel_index;
                target.current_players = ch.current_players;
                target.max_players = ch.max_players > 0 ? ch.max_players : 2;
                target.input_delay_frames = static_cast<uint8_t>(st.inputDelay);
                target.state = ch.state;
                target.platform = ch.platform;
                target.compatible = ch.compatible;
                st.joinTarget = target;
                st.pendingAction = LobbyAction::JoinRoom;
            }
        }

        if (chHovered) {
            ImGui::BeginTooltip();
            ImGui::Text("Canal %u  (Host :%u / Cliente :%u)", i + 1u,
                        static_cast<unsigned>(ch.host_port), static_cast<unsigned>(ch.client_port));
            if (!ch.room_name.empty()) {
                ImGui::Text("Sala: %s (%s)", ch.room_name.c_str(), ch.host_ip.c_str());
            }
            if (ch.state == mkw::netplay::RoomState::Free) {
                ImGui::TextUnformatted("Estado: Libre - clic para seleccionar y hostear");
            } else if (ch.state == mkw::netplay::RoomState::Waiting && ch.compatible) {
                ImGui::Text("Estado: Esperando (%u/%u, %u ms) - clic de nuevo para unirte",
                            ch.current_players, ch.max_players, ch.ping_ms);
            } else if (ch.state == mkw::netplay::RoomState::InMatch) {
                ImGui::TextUnformatted("Estado: Partida en curso");
            } else {
                ImGui::TextUnformatted("Estado: Puerto ocupado o build distinto");
            }
            ImGui::EndTooltip();
        }
    }

    // ------------------------------------------------------------------------
    // 2. MIDDLE WORK AREA (Action Column + Room Browser OR Connecting Overlay)
    // ------------------------------------------------------------------------
    float midTopY = headerBottomY + 12.0f * s;
    const float midBotY = dialY - 12.0f * s;

    if (!st.errorBanner.empty()) {
        const float errH = std::max(28.0f, 34.0f * s);
        const ImVec2 e0(innerX, midTopY);
        const ImVec2 e1(innerX + innerW, midTopY + errH);
        AddRoundedRectGradientV(dl, e0, e1, errH * 0.5f,
                                IM_COL32(255, 224, 224, 245), IM_COL32(255, 198, 198, 245),
                                IM_COL32(248, 170, 170, 245));
        dl->AddRect(e0, e1, kCoral, errH * 0.5f, 0, 1.8f);
        const float errIdeal = std::max(12.0f, 14.5f * s);
        const float errMaxW = (e1.x - errH - 2.0f) - 14.0f * s - (e0.x + 14.0f * s);
        const float errFont = FitFontSize(font, st.errorBanner.c_str(), errMaxW, errIdeal, 10.5f);
        const std::string errFit = FitTextEllipsis(font, st.errorBanner.c_str(), errFont,
                                                   std::max(16.0f, errMaxW));
        const ImVec2 errSz = font->CalcTextSizeA(errFont, FLT_MAX, 0.0f, errFit.c_str());
        dl->AddText(font, errFont, ImVec2(e0.x + 14.0f * s, e0.y + (errH - errSz.y) * 0.5f),
                    IM_COL32(132, 22, 22, 255), errFit.c_str());
        if (DrawWuhuGlossPill(dl, font, "##DismissErr", ImVec2(e1.x - errH - 2.0f, e0.y + 3.0f),
                              ImVec2(errH - 6.0f, errH - 6.0f), "", nullptr, MedallionIcon::Exit,
                              PillStyle::Coral, false, false, blockBgInput, s * 0.65f)) {
            st.errorBanner.clear();
        }
        midTopY += errH + 8.0f * s;
    }

    const float midH = std::max(120.0f, midBotY - midTopY);

    if (st.inHandshake) {
        // Live Connecting / Syncing Overlay inside the Wuhu panel
        const mkw::netplay::HandshakeStatus hs = mkw::netplay::GetHandshakeStatus();
        const float cardW = std::min(innerW * 0.78f, 760.0f * s);
        const float cardH = std::min(midH * 0.92f, 360.0f * s);
        const ImVec2 c0(innerX + (innerW - cardW) * 0.5f, midTopY + (midH - cardH) * 0.5f);
        const ImVec2 c1(c0.x + cardW, c0.y + cardH);
        const float cardRound = 20.0f * s;

        AddSoftDropShadow(dl, c0, c1, cardRound, s * 1.2f);
        AddRoundedRectGradientV(dl, c0, c1, cardRound, kWhite, kCardInnerTint, kPillMid);
        dl->AddRect(c0, c1, kWhite, cardRound, 0, 3.0f * s);

        // Spinning aqua ring
        const ImVec2 spinC(c0.x + cardW * 0.5f, c0.y + cardH * 0.22f);
        const float spinR = std::clamp(cardH * 0.11f, 16.0f, 32.0f);
        dl->AddCircle(spinC, spinR, IM_COL32(157, 224, 250, 150), 32, 4.0f * s);
        const float ang = static_cast<float>(nowSec) * 4.2f;
        dl->PathArcTo(spinC, spinR, ang, ang + 2.2f, 20);
        dl->PathStroke(kResortBlue, 0, 4.5f * s);

        std::string statusTitle = st.connectingTitle;
        std::string statusSub = hs.message.empty() ? st.connectingDetail : hs.message;
        if (hs.stage == mkw::netplay::HandshakeStage::SyncingFile) {
            statusTitle = "Sincronizando Miis y partida...";
            char fileBuf[160];
            std::snprintf(fileBuf, sizeof(fileBuf), "Archivo %d/%d (setting.txt / RFL_DB.dat / Sports2.dat)  %s",
                          std::max(1, hs.file_index), std::max(1, hs.total_files),
                          hs.message.c_str());
            statusSub = fileBuf;
        }

        const float tIdeal = std::clamp(cardH * 0.085f, 15.0f, 26.0f);
        const float sIdeal = std::clamp(cardH * 0.058f, 12.0f, 17.5f);
        const float hsMaxW = cardW - 48.0f * s;
        const float tFont = FitFontSize(font, statusTitle.c_str(), hsMaxW, tIdeal, 12.0f);
        const float sFont = FitFontSize(font, statusSub.c_str(), hsMaxW, sIdeal, 10.5f);
        const std::string tFit = FitTextEllipsis(font, statusTitle.c_str(), tFont, hsMaxW);
        const std::string sFit = FitTextEllipsis(font, statusSub.c_str(), sFont, hsMaxW);
        const ImVec2 tSz = font->CalcTextSizeA(tFont, FLT_MAX, 0.0f, tFit.c_str());
        const ImVec2 sSz = font->CalcTextSizeA(sFont, FLT_MAX, 0.0f, sFit.c_str());
        const float hsGap = std::max(4.0f, 6.0f * s);
        const float hsStartY = c0.y + cardH * 0.45f - (tSz.y + hsGap + sSz.y) * 0.5f;
        dl->AddText(font, tFont, ImVec2(c0.x + std::max(24.0f * s, (cardW - tSz.x) * 0.5f), hsStartY),
                    kResortBlue, tFit.c_str());
        dl->AddText(font, sFont, ImVec2(c0.x + std::max(24.0f * s, (cardW - sSz.x) * 0.5f), hsStartY + tSz.y + hsGap),
                    kTextSlate, sFit.c_str());

        // Glossy aqua progress bar
        const float barW = cardW * 0.78f;
        const float barH = std::clamp(cardH * 0.085f, 14.0f, 24.0f);
        const ImVec2 b0(c0.x + (cardW - barW) * 0.5f, c0.y + cardH * 0.62f);
        const ImVec2 b1(b0.x + barW, b0.y + barH);
        const float bRound = barH * 0.5f;
        dl->AddRectFilled(b0, b1, IM_COL32(212, 236, 248, 255), bRound);
        dl->AddRect(b0, b1, kAquaRim, bRound, 0, 1.5f);

        if (hs.stage == mkw::netplay::HandshakeStage::SyncingFile) {
            const float prog = std::clamp(hs.file_progress, 0.05f, 1.0f);
            const ImVec2 f1(b0.x + std::max(barH, barW * prog), b1.y);
            AddRoundedRectGradientV(dl, b0, f1, bRound, kHeroTop, kHeroMid, kHeroBot);
            AddRoundedRectGradientV(dl, ImVec2(b0.x + 2.0f, b0.y + 2.0f),
                                    ImVec2(f1.x - 2.0f, b0.y + barH * 0.48f), bRound * 0.7f,
                                    IM_COL32(255, 255, 255, 165), IM_COL32(255, 255, 255, 65),
                                    IM_COL32(255, 255, 255, 10), ImDrawFlags_RoundCornersTop);
        } else {
            // Smooth oscillating shimmer pill while waiting for peer
            const float segW = barW * 0.30f;
            const float phase = 0.5f - 0.5f * std::cos(static_cast<float>(nowSec) * 2.8f);
            const ImVec2 f0(b0.x + (barW - segW) * phase, b0.y);
            const ImVec2 f1(f0.x + segW, b1.y);
            AddRoundedRectGradientV(dl, f0, f1, bRound, kHeroTop, kHeroMid, kHeroBot);
        }

        // Big glossy Cancel button
        const float cancelW = std::clamp(cardW * 0.36f, 150.0f, 260.0f);
        const float cancelH = std::clamp(cardH * 0.17f, 38.0f, 56.0f);
        if (DrawWuhuGlossPill(dl, font, "##CancelHandshake",
                              ImVec2(c0.x + (cardW - cancelW) * 0.5f, c1.y - cancelH - 18.0f * s),
                              ImVec2(cancelW, cancelH), "Cancelar", nullptr, MedallionIcon::Cancel,
                              PillStyle::Coral, false, false, false, s)) {
            st.pendingAction = LobbyAction::CancelHandshake;
        }
    } else {
        // Left Action Column (~35% width, generous airy spacing)
        const float leftW = innerW * 0.35f;
        const float colGap = 24.0f * s;
        const float pillGap = 24.0f * s;
        const float pillH = std::clamp((midH - pillGap * 2.0f) / 3.0f, 54.0f, isVrPanel ? 150.0f : 104.0f);
        const float totalPillsH = pillH * 3.0f + pillGap * 2.0f;
        const float leftStartY = midTopY + std::max(0.0f, (midH - totalPillsH) * 0.5f);

        // 1. Jugar Solo
        if (DrawWuhuGlossPill(dl, font, "##BtnSolo", ImVec2(innerX, leftStartY), ImVec2(leftW, pillH),
                              "Jugar Solo", "1 Jugador Offline", MedallionIcon::Solo,
                              PillStyle::AquaWhite, false, false, blockBgInput, s)) {
            st.pendingAction = LobbyAction::Solo;
        }

        // 2. Crear Sala (Hero Sky-Blue with glowing orange accent)
        char hostSub[64];
        if (st.useCustomPorts) {
            std::snprintf(hostSub, sizeof(hostSub), "Anfitrion · Puerto :%d", st.customLocalPort);
        } else {
            const uint32_t ch = static_cast<uint32_t>(st.selectedChannel);
            std::snprintf(hostSub, sizeof(hostSub), "Anfitrion · Canal %u · %dP", ch + 1u, st.playerCount);
        }
        if (DrawWuhuGlossPill(dl, font, "##BtnHost", ImVec2(innerX, leftStartY + pillH + pillGap),
                              ImVec2(leftW, pillH), "Crear Sala", hostSub, MedallionIcon::Host,
                              PillStyle::HeroBlue, true, false, blockBgInput, s)) {
            st.pendingAction = LobbyAction::Host;
        }

        // 3. IP y Puertos (clean, short, zero crowding)
        char ipSub[64];
        if (!st.remoteIp.empty() && st.remoteIp != "127.0.0.1") {
            std::snprintf(ipSub, sizeof(ipSub), "Tailscale · %s", st.remoteIp.c_str());
        } else {
            std::snprintf(ipSub, sizeof(ipSub), "Tailscale · Puerto Custom");
        }
        if (DrawWuhuGlossPill(dl, font, "##BtnIpPorts", ImVec2(innerX, leftStartY + (pillH + pillGap) * 2.0f),
                              ImVec2(leftW, pillH), "IP y Puertos", ipSub, MedallionIcon::Network,
                              PillStyle::AquaWhite, st.configModalOpen, false, blockBgInput, s)) {
            st.configModalOpen = true;
            st.modalFeedback.clear();
        }

        // Right Multi-Room Browser (~65% width — airy translucent frosted glass card)
        const float rightX = innerX + leftW + colGap;
        const float rightW = innerW - leftW - colGap;
        const ImVec2 br0(rightX, midTopY);
        const ImVec2 br1(rightX + rightW, midBotY);
        const float brRound = 20.0f * s;

        AddSoftDropShadow(dl, br0, br1, brRound, s * 0.9f);
        AddAeroLiquidGlassRect(dl, br0, br1, brRound,
                               IM_COL32(250, 254, 255, isVrPanel ? 204 : 184),
                               IM_COL32(232, 248, 255, isVrPanel ? 196 : 174),
                               IM_COL32(210, 240, 253, isVrPanel ? 200 : 178),
                               IM_COL32(236, 251, 255, isVrPanel ? 208 : 188));
        AddAeroSpecularOverlay(dl, br0, br1, brRound, 96, 40, s * 0.85f);
        dl->AddRect(br0, br1, IM_COL32(255, 255, 255, 244), brRound, 0, std::max(2.4f, 3.0f * s));

        // Browser header strip (airy, centered vertically)
        const float brHdrH = std::max(40.0f, 50.0f * s);
        AddRoundedRectGradientV(dl, ImVec2(br0.x + 2.5f, br0.y + 2.5f),
                                ImVec2(br1.x - 2.5f, br0.y + brHdrH),
                                brRound - 2.5f,
                                IM_COL32(255, 255, 255, 185),
                                IM_COL32(232, 248, 255, 145),
                                IM_COL32(210, 240, 255, 110),
                                ImDrawFlags_RoundCornersTop);
        dl->AddLine(ImVec2(br0.x + 14.0f * s, br0.y + brHdrH),
                    ImVec2(br1.x - 14.0f * s, br0.y + brHdrH),
                    IM_COL32(110, 210, 246, 150), 1.4f);

        const float brTitleFont = std::max(15.0f, 20.5f * s);
        const char* kBrowserTitle = "Salas Activas";
        const ImVec2 btSz = font->CalcTextSizeA(brTitleFont, FLT_MAX, 0.0f, kBrowserTitle);
        dl->AddText(font, brTitleFont,
                    ImVec2(br0.x + 18.0f * s, br0.y + (brHdrH - btSz.y) * 0.5f),
                    kResortBlue, kBrowserTitle);

        char countBuf[24];
        std::snprintf(countBuf, sizeof(countBuf), "%zu %s", rooms.size(), rooms.size() == 1 ? "sala" : "salas");
        const float cntFont = std::max(12.0f, 14.5f * s);
        const ImVec2 cntTs = font->CalcTextSizeA(cntFont, FLT_MAX, 0.0f, countBuf);
        const float cntH = cntTs.y + std::max(3.5f, 4.5f * s) * 2.0f;
        DrawWuhuBadge(dl, font,
                      ImVec2(br0.x + 18.0f * s + btSz.x + 12.0f * s, br0.y + (brHdrH - cntH) * 0.5f),
                      countBuf, kPillTop, kPillBot, kTextNavy, cntFont, s * 0.92f);

        // Circular glossy Refresh button
        const float refSz = std::max(30.0f, brHdrH - 12.0f * s);
        if (DrawWuhuGlossPill(dl, font, "##BtnRefreshRooms",
                              ImVec2(br1.x - refSz - 12.0f * s, br0.y + (brHdrH - refSz) * 0.5f),
                              ImVec2(refSz, refSz), "", nullptr, MedallionIcon::Refresh,
                              PillStyle::AquaWhite, (nowSec - st.lastProbeClickTime) < 0.6,
                              false, blockBgInput, s * 0.85f)) {
            mkw::netplay::TriggerFastChannelProbeNow();
            st.lastProbeClickTime = nowSec;
        }

        // Scrollable Room List
        const float listPad = 14.0f * s;
        const ImVec2 listPos(br0.x + listPad, br0.y + brHdrH + listPad * 0.75f);
        const ImVec2 listSize(rightW - listPad * 2.0f, std::max(40.0f, (br1.y - listPad) - listPos.y));
        ImGui::SetCursorScreenPos(listPos);
        ImGui::BeginChild("##WuhuRoomBrowserList", listSize, false, ImGuiWindowFlags_NoBackground);
        ImDrawList* listDl = ImGui::GetWindowDrawList();

        if (rooms.empty()) {
            // Optically centered, airy water-ripple radar empty state
            const char* kEmptyMain = "Buscando salas en red...";
            const char* kEmptyTip = "Crea una sala o elige un canal libre abajo";
            const float emFont = FitFontSize(font, kEmptyMain, listSize.x - 24.0f, std::max(15.0f, 20.5f * s), 12.0f);
            const float tipFont = FitFontSize(font, kEmptyTip, listSize.x - 24.0f, std::max(12.5f, 15.5f * s), 10.5f);
            const ImVec2 emSz = font->CalcTextSizeA(emFont, FLT_MAX, 0.0f, kEmptyMain);
            const ImVec2 tipSz = font->CalcTextSizeA(tipFont, FLT_MAX, 0.0f, kEmptyTip);
            const float baseR = std::clamp(listSize.y * 0.145f, 20.0f, 38.0f);
            const float gapIconText = std::max(14.0f, 18.0f * s);
            const float gapLines = std::max(5.0f, 7.0f * s);
            const float blockH = baseR * 2.0f + gapIconText + emSz.y + gapLines + tipSz.y;
            const float topY = listPos.y + std::max(8.0f, (listSize.y - blockH) * 0.5f);
            const ImVec2 emptyCenter(listPos.x + listSize.x * 0.5f, topY + baseR);

            const float phase1 = static_cast<float>(std::fmod(nowSec * 0.62, 1.0));
            const float phase2 = static_cast<float>(std::fmod(nowSec * 0.62 + 0.5, 1.0));
            listDl->AddCircle(emptyCenter, baseR * (0.72f + phase1 * 1.45f),
                              IM_COL32(21, 153, 216, static_cast<int>((1.0f - phase1) * 155.0f)), 36, 2.4f * s);
            listDl->AddCircle(emptyCenter, baseR * (0.72f + phase2 * 1.45f),
                              IM_COL32(30, 200, 232, static_cast<int>((1.0f - phase2) * 155.0f)), 36, 2.4f * s);
            listDl->AddCircleFilled(ImVec2(emptyCenter.x, emptyCenter.y + 3.0f * s), baseR * 0.78f,
                                    IM_COL32(10, 68, 124, 48), 32);
            listDl->AddCircleFilled(emptyCenter, baseR * 0.76f, IM_COL32(252, 255, 255, 245), 32);
            listDl->AddCircle(emptyCenter, baseR * 0.76f, kAquaRim, 32, 2.4f * s);
            DrawMedallionIcon(listDl, emptyCenter, baseR * 0.76f, MedallionIcon::Network, kResortBlue, s);

            const float textY = topY + baseR * 2.0f + gapIconText;
            listDl->AddText(font, emFont,
                            ImVec2(listPos.x + (listSize.x - emSz.x) * 0.5f, textY),
                            kTextNavy, kEmptyMain);
            listDl->AddText(font, tipFont,
                            ImVec2(listPos.x + (listSize.x - tipSz.x) * 0.5f, textY + emSz.y + gapLines),
                            kTextSlate, kEmptyTip);
        } else {
            const float rowW = std::max(160.0f, ImGui::GetContentRegionAvail().x - 4.0f);
            const float rowH = std::clamp(78.0f * s, 56.0f, isVrPanel ? 116.0f : 92.0f);
            const float rowGap = 8.0f * s;

            for (size_t idx = 0; idx < rooms.size(); ++idx) {
                const auto& r = rooms[idx];
                const ImVec2 r0 = ImGui::GetCursorScreenPos();
                const ImVec2 r1(r0.x + rowW, r0.y + rowH);
                const float rRound = 14.0f * s;

                AddRoundedRectGradientV(listDl, r0, r1, rRound, kWhite, IM_COL32(246, 252, 255, 255), kPillMid);
                listDl->AddRect(r0, r1, kWhite, rRound, 0, 2.2f * s);

                // Join button on the right
                const bool isFull = r.max_players > 0 && r.current_players >= r.max_players;
                const bool joinable =
                    r.compatible && r.state == mkw::netplay::RoomState::Waiting && !isFull;
                const char* btnLabel = joinable ? "Unirse"
                                                : (!r.compatible || r.state == mkw::netplay::RoomState::BuildMismatch)
                                                      ? "Build !="
                                                      : (r.state == mkw::netplay::RoomState::InMatch) ? "En Juego"
                                                                                                      : "Llena";
                const float joinW = std::clamp(rowW * 0.24f, 84.0f, isVrPanel ? 180.0f : 134.0f);
                const float joinH = std::clamp(rowH * 0.62f, 32.0f, isVrPanel ? 62.0f : 48.0f);
                const ImVec2 joinPos(r1.x - joinW - 10.0f * s, r0.y + (rowH - joinH) * 0.5f);

                char joinId[32];
                std::snprintf(joinId, sizeof(joinId), "##JoinRoom%zu", idx);
                if (DrawWuhuGlossPill(listDl, font, joinId, joinPos, ImVec2(joinW, joinH),
                                      btnLabel, nullptr, joinable ? MedallionIcon::Join : MedallionIcon::None,
                                      joinable ? PillStyle::HeroBlue : PillStyle::Muted,
                                      false, !joinable, blockBgInput, s * 0.85f)) {
                    st.joinTarget = r;
                    st.pendingAction = LobbyAction::JoinRoom;
                }

                // Left content clipped cleanly away from the Join button
                const float textAreaRight = joinPos.x - 10.0f * s;
                listDl->PushClipRect(ImVec2(r0.x + 8.0f * s, r0.y + 4.0f),
                                     ImVec2(textAreaRight, r1.y - 4.0f), true);

                // Top row: Room Name + Channel badge + Platform pill.
                // Badge widths are PRE-MEASURED and reserved: the name fits (then ellipsis-
                // truncates) inside what remains, so badges can never be pushed into the clip.
                const float nameFont = std::clamp(rowH * 0.28f, 13.0f, isVrPanel ? 28.0f : 21.0f);
                const float metaFont = std::clamp(rowH * 0.20f, 11.0f, isVrPanel ? 20.0f : 15.0f);
                const char* displayName = r.name.empty() ? "Sala Wuhu" : r.name.c_str();
                const float nameX = r0.x + 12.0f * s;
                const float badgeFont = metaFont * 0.9f;
                const float badgePadX = std::max(9.0f, 11.0f * s * 0.8f);
                const float badgePadY = std::max(3.5f, 4.5f * s * 0.8f);
                char chBadge[24];
                if (r.channel_index < mkw::netplay::kChannelCount) {
                    std::snprintf(chBadge, sizeof(chBadge), "CH %u", static_cast<unsigned>(r.channel_index + 1u));
                } else {
                    std::snprintf(chBadge, sizeof(chBadge), "Custom :%u", static_cast<unsigned>(r.host_port));
                }
                const char* platLabel = PlatformLabel(r.platform);
                const float chBadgeW = font->CalcTextSizeA(badgeFont, FLT_MAX, 0.0f, chBadge).x + badgePadX * 2.0f;
                const float platBadgeW = font->CalcTextSizeA(badgeFont, FLT_MAX, 0.0f, platLabel).x + badgePadX * 2.0f;
                const float badgeH = font->CalcTextSizeA(badgeFont, FLT_MAX, 0.0f, chBadge).y + badgePadY * 2.0f;
                const float nameBudget = textAreaRight - nameX - 8.0f * s - chBadgeW - 6.0f * s - platBadgeW;
                const float nameFontFit = FitFontSize(font, displayName, nameBudget, nameFont, 11.0f);
                const std::string nameFit = FitTextEllipsis(font, displayName, nameFontFit,
                                                            std::max(20.0f, nameBudget));
                const ImVec2 nameSz = font->CalcTextSizeA(nameFontFit, FLT_MAX, 0.0f, nameFit.c_str());
                // Measured vertical stack (name line + badges), centered in the row.
                const float topGap = std::max(4.0f, 6.0f * s);
                const float topStackH = nameSz.y + topGap + badgeH;
                const float topRowY = r0.y + std::max(4.0f, (rowH - topStackH) * 0.5f);
                listDl->AddText(font, nameFontFit, ImVec2(nameX, topRowY), kTextNavy, nameFit.c_str());

                const float badgeY = topRowY + (nameSz.y - badgeH) * 0.5f;
                float badgeCursorX = nameX + nameSz.x + 8.0f * s;
                badgeCursorX += DrawWuhuBadge(listDl, font, ImVec2(badgeCursorX, badgeY), chBadge,
                                              kHeroTop, kHeroBot, kWhite, badgeFont, s * 0.8f) +
                                6.0f * s;
                DrawWuhuBadge(listDl, font, ImVec2(badgeCursorX, badgeY), platLabel,
                              kPillTop, kPillBot, kTextNavy, badgeFont, s * 0.8f);

                // Bottom row: Status badge + Players + Ping + Host IP (measured centering)
                const float stBadgeFont = metaFont * 0.88f;
                const float botRowY = r0.y + topRowY - r0.y + topStackH + std::max(3.0f, 5.0f * s);
                const char* statusText = "Esperando";
                ImU32 stTop = IM_COL32(72, 224, 148, 255);
                ImU32 stBot = kEmerald;
                if (!r.compatible || r.state == mkw::netplay::RoomState::BuildMismatch) {
                    statusText = "Build distinto";
                    stTop = IM_COL32(252, 114, 114, 255);
                    stBot = kCoral;
                } else if (r.state == mkw::netplay::RoomState::InMatch) {
                    statusText = "En Partida";
                    stTop = IM_COL32(255, 198, 86, 255);
                    stBot = kAmber;
                } else if (r.state == mkw::netplay::RoomState::LocalPortBusy) {
                    statusText = "Ocupado";
                    stTop = IM_COL32(252, 114, 114, 255);
                    stBot = kCoral;
                }
                const float stBadgeH = font->CalcTextSizeA(stBadgeFont, FLT_MAX, 0.0f, statusText).y +
                                       std::max(3.5f, 4.5f * s * 0.78f) * 2.0f;
                const float stW = DrawWuhuBadge(listDl, font, ImVec2(r0.x + 12.0f * s, botRowY), statusText,
                                                stTop, stBot, kWhite, stBadgeFont, s * 0.78f);

                char metaBuf[96];
                if (r.ping_ms > 0) {
                    std::snprintf(metaBuf, sizeof(metaBuf), "%u/%u  |  %u ms  |  %s",
                                  static_cast<unsigned>(r.current_players),
                                  static_cast<unsigned>(r.max_players > 0 ? r.max_players : 2u),
                                  r.ping_ms, r.ip.c_str());
                } else {
                    std::snprintf(metaBuf, sizeof(metaBuf), "%u/%u  |  LAN  |  %s",
                                  static_cast<unsigned>(r.current_players),
                                  static_cast<unsigned>(r.max_players > 0 ? r.max_players : 2u),
                                  r.ip.c_str());
                }
                const float metaX = r0.x + 12.0f * s + stW + 10.0f * s;
                const float metaFontFit = FitFontSize(font, metaBuf, textAreaRight - metaX, metaFont, 10.0f);
                const std::string metaFit = FitTextEllipsis(font, metaBuf, metaFontFit,
                                                            std::max(16.0f, textAreaRight - metaX));
                const ImVec2 metaSz = font->CalcTextSizeA(metaFontFit, FLT_MAX, 0.0f, metaFit.c_str());
                listDl->AddText(font, metaFontFit,
                                ImVec2(metaX, botRowY + (stBadgeH - metaSz.y) * 0.5f),
                                kTextSlate, metaFit.c_str());

                listDl->PopClipRect();
                ImGui::SetCursorScreenPos(r0);
                ImGui::Dummy(ImVec2(rowW, rowH + rowGap));
            }
        }
        ImGui::EndChild();
    }

    // ------------------------------------------------------------------------
    // 4. MODAL SHEET OVERLAY (IP / Tailscale, Partner TV & VR Perf Boost)
    // ------------------------------------------------------------------------
    if (st.configModalOpen && !st.inHandshake) {
        DrawLobbyModalSheet(dl, font, st, panelPos, panelSize, isVrPanel, s, nowSec);
    }

    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
}

void DrawLobbyVrPanel(LobbyState& st, double nowSec) {
    VrSettingsPanel& panel = g_vrSettingsPanel;
    if (!mkw::vr::OpenXRIsRunning()) {
        aurora_imgui_set_stereo_overlay(nullptr, 0.0f);
        return;
    }
    if (!mkw::vr::OpenXRSettingsPanelOpen()) {
        mkw::vr::OpenXRSetSettingsPanelOpen(true);
    }
    if (panel.context == nullptr) {
        panel.context = CreateVrSettingsPanelContext();
    }
    const mkw::vr::OpenXRSettingsPanelPointer pointer = mkw::vr::OpenXRTakeSettingsPanelPointer();
    const Clock::time_point now = Clock::now();
    float deltaSeconds = 1.0f / 60.0f;
    if (panel.lastFrame != Clock::time_point{}) {
        deltaSeconds = std::clamp(std::chrono::duration<float>(now - panel.lastFrame).count(), 1.0e-4f, 0.25f);
    }
    panel.lastFrame = now;

    ImGuiContext* const desktop = ImGui::GetCurrentContext();
    ImGui::SetCurrentContext(panel.context);
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(mkw::vr::kSettingsPanelWidthPixels, mkw::vr::kSettingsPanelHeightPixels);
    io.DeltaTime = deltaSeconds;
    if (pointer.valid) {
        io.AddMousePosEvent(pointer.x, pointer.y);
    } else {
        io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
    }
    if (pointer.select != panel.selectHeld) {
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, pointer.select);
        panel.selectHeld = pointer.select;
    }
    if (pointer.wheel != 0.0f) {
        io.AddMouseWheelEvent(0.0f, pointer.wheel);
    }
    ImGui::NewFrame();
    DrawWuhuLobbyFrame(st, /*isVrPanel=*/true, nowSec);
    ImGui::Render();
    ImDrawData* const drawData = ImGui::GetDrawData();
    ImGui::SetCurrentContext(desktop);
    aurora_imgui_set_stereo_overlay(drawData, mkw::vr::kSettingsPanelWidthFraction);
}

} // namespace wuhu_lobby
} // namespace

bool RunPreBootLobby(mkw::netplay::Config& outConfig, const std::filesystem::path& nandRoot, bool autoConnect) {
    wuhu_lobby::EnsureBackdropTextureLoaded();
    wuhu_lobby::EnsureEmblemTextureLoaded();
    PushPartnerTvToAurora(/*forceOff=*/true);

#if !defined(__ANDROID__)
    // Ensure desktop cursor is visible while interacting with the pre-boot lobby.
    if (ImGui::GetCurrentContext() != nullptr) {
        ImGui::GetIO().ConfigFlags &= ~ImGuiConfigFlags_NoMouseCursorChange;
    }
    SDL_ShowCursor();
    g_cursorHidden = false;
#endif

    wuhu_lobby::LobbyState st{};
    st.roomName = g_netplayRoomName.empty() ? DefaultNetplayRoomName() : g_netplayRoomName;
    st.remoteIp = !outConfig.peer_host.empty() ? outConfig.peer_host : g_netplayPeerHost;
    st.selectedChannel = std::clamp(g_netplayChannel, 0, static_cast<int>(mkw::netplay::kChannelCount) - 1);
    st.customLocalPort = static_cast<int>(outConfig.local_port);
    st.customPeerPort = static_cast<int>(outConfig.peer_port);
    st.playerCount = std::clamp(static_cast<int>(outConfig.player_count < 2 ? 2 : outConfig.player_count), 2, 4);
    st.inputDelay = std::clamp(static_cast<int>(outConfig.input_delay_frames), 1, 6);
    st.showLobby = g_netplayShowLobby;
    st.desyncInterval = outConfig.desync_check_interval;
    st.userDataDir = outConfig.user_data_dir;
    // Auto-started connections (CLI --netplay-host/--netplay-client or [netplay] auto_connect)
    // use the exact ports/IP from the config instead of the channel defaults.
    const mkw::netplay::Role autoRole = autoConnect ? outConfig.role : mkw::netplay::Role::Off;
    bool autoConnectPending = autoRole != mkw::netplay::Role::Off;
    if (autoConnectPending) {
        st.useCustomPorts = true;
        st.customLocalPort = outConfig.local_port;
        st.customPeerPort = outConfig.peer_port;
    }

    wuhu_lobby::StartPassiveLobbyDiscovery(st);
    if (mkw::vr::OpenXRIsRunning()) {
        mkw::vr::OpenXRSetSettingsPanelOpen(true);
    }

    const Clock::time_point startTime = Clock::now();
    bool running = true;
    bool bootGame = false;

    while (running) {
        const Clock::time_point frameStart = Clock::now();
        const double nowSec = std::chrono::duration<double>(frameStart - startTime).count();

        // 1. Pump Aurora/SDL events
        if (const AuroraEvent* events = aurora_update()) {
            for (const AuroraEvent* ev = events; ev->type != AURORA_NONE; ++ev) {
                switch (ev->type) {
                case AURORA_EXIT:
                    running = false;
                    bootGame = false;
                    break;
                case AURORA_WINDOW_MOVED:
                    if (aurora_get_display_mode() == AURORA_DISPLAY_MODE_WINDOWED) {
                        WindowPlacementPersistence::x = ev->windowPos.x;
                        WindowPlacementPersistence::y = ev->windowPos.y;
                        WindowPlacementPersistence::positionDirty = true;
                        WindowPlacementPersistence::changedAt = Clock::now();
                    }
                    break;
                case AURORA_WINDOW_RESIZED:
#if !defined(__ANDROID__) && !defined(MKW_PLATFORM_VISIONOS)
                    if (aurora_get_display_mode() == AURORA_DISPLAY_MODE_WINDOWED &&
                        !aurora_window_aspect_locked() &&
                        ev->windowSize.width != 0 && ev->windowSize.height != 0) {
                        WindowPlacementPersistence::width = ev->windowSize.width;
                        WindowPlacementPersistence::height = ev->windowSize.height;
                        WindowPlacementPersistence::sizeDirty = true;
                        WindowPlacementPersistence::changedAt = Clock::now();
                    }
#endif
                    g_mkwDynamicAspectSurfacePending.store(true, std::memory_order_release);
                    break;
                case AURORA_DISPLAY_SCALE_CHANGED:
                    g_mkwDynamicAspectSurfacePending.store(true, std::memory_order_release);
                    break;
                case AURORA_SDL_EVENT:
                    if (IsToggleKey(ev->sdl, SDL_SCANCODE_ESCAPE)) {
                        if (st.configModalOpen) {
                            st.configModalOpen = false;
                        } else if (st.inHandshake) {
                            st.pendingAction = wuhu_lobby::LobbyAction::CancelHandshake;
                        }
                    }
                    break;
                default:
                    break;
                }
            }
            WindowPlacementPersistence::Flush();
        }
        if (!running) {
            break;
        }

        // 2. Render Desktop + VR Lobby frames
        if (aurora_begin_frame()) {
            // Ensure Aurora's frame worker finished reading any previous VR panel ImDrawData
            aurora_wait_for_frame_worker();
            PushPartnerTvToAurora(/*forceOff=*/true);
            const bool vrActive = mkw::vr::OpenXRIsRunning();
            aurora_imgui_host_frame_begin();
            if (vrActive) {
                wuhu_lobby::DrawWuhuScenicBackdropOnly(nowSec);
            } else {
                wuhu_lobby::DrawWuhuLobbyFrame(st, /*isVrPanel=*/false, nowSec);
            }
            void* hostImguiFrame = aurora_imgui_host_frame_end();
            wuhu_lobby::DrawLobbyVrPanel(st, nowSec);
            mkw::vr::OpenXRServiceProducerFrameBoundary();
            aurora_end_frame_ex(AURORA_STEREO_CONTENT_TAG_UNKNOWN, hostImguiFrame);
        }

        // 3. Process queued user action (once per frame, shared between Desktop & VR)
        if (autoConnectPending && !st.inHandshake) {
            st.pendingAction = autoRole == mkw::netplay::Role::Host ? wuhu_lobby::LobbyAction::Host
                                                                    : wuhu_lobby::LobbyAction::JoinDirectIp;
            autoConnectPending = false;
        }
        const wuhu_lobby::LobbyAction action = std::exchange(st.pendingAction, wuhu_lobby::LobbyAction::None);
        switch (action) {
        case wuhu_lobby::LobbyAction::None:
            break;
        case wuhu_lobby::LobbyAction::Quit:
            if (st.inHandshake) {
                mkw::netplay::CancelAsyncHandshake();
            }
            running = false;
            bootGame = false;
            break;
        case wuhu_lobby::LobbyAction::Solo:
            mkw::netplay::StopDiscovery();
            outConfig.role = mkw::netplay::Role::Off;
            outConfig.deterministic_clock = false;
            outConfig.local_player_index = 0;
            outConfig.player_count = 1;
            running = false;
            bootGame = true;
            break;
        case wuhu_lobby::LobbyAction::Host: {
            const uint32_t ch = static_cast<uint32_t>(
                std::clamp(st.selectedChannel, 0, static_cast<int>(mkw::netplay::kChannelCount) - 1));
            const uint16_t hostPort = st.useCustomPorts
                                          ? static_cast<uint16_t>(std::clamp(st.customLocalPort, 1, 65535))
                                          : mkw::netplay::ChannelHostPort(ch);
            const uint16_t clientPort = st.useCustomPorts
                                            ? static_cast<uint16_t>(std::clamp(st.customPeerPort, 1, 65535))
                                            : mkw::netplay::ChannelClientPort(ch);
            if (!mkw::netplay::IsLocalUdpPortFree(hostPort)) {
                char errBuf[140];
                std::snprintf(errBuf, sizeof(errBuf),
                              "El puerto UDP %u esta ocupado localmente. Elige otro canal verde o un puerto personalizado.",
                              static_cast<unsigned>(hostPort));
                st.errorBanner = errBuf;
                break;
            }
            mkw::netplay::Config cfg{};
            cfg.role = mkw::netplay::Role::Host;
            cfg.deterministic_clock = true;
            cfg.local_player_index = 0;
            cfg.player_count = static_cast<uint8_t>(std::clamp(st.playerCount, 2, 4));
            cfg.peer_host = st.remoteIp.empty() ? "127.0.0.1" : st.remoteIp;
            cfg.local_port = hostPort;
            cfg.peer_port = clientPort;
            cfg.input_delay_frames = static_cast<uint32_t>(std::clamp(st.inputDelay, 1, 6));
            cfg.desync_check_interval = st.desyncInterval;
            cfg.user_data_dir = st.userDataDir;
            cfg.channel_index = st.useCustomPorts ? static_cast<uint8_t>(0xFF) : static_cast<uint8_t>(ch);
            cfg.room_name = st.roomName;

            mkw::netplay::StopDiscovery();
            if (!mkw::netplay::Initialize(cfg)) {
                st.errorBanner = "No se pudo abrir el socket UDP del anfitrion. Intenta otro canal.";
                wuhu_lobby::StartPassiveLobbyDiscovery(st);
                break;
            }
            mkw::netplay::StartDiscovery(true, st.roomName,
                                         st.useCustomPorts ? static_cast<uint8_t>(0xFF) : static_cast<uint8_t>(ch),
                                         hostPort, cfg.player_count,
                                         static_cast<uint8_t>(cfg.input_delay_frames),
                                         wuhu_lobby::UnicastDiscoveryTarget(st));
            if (!mkw::netplay::BeginAsyncHandshake(nandRoot)) {
                st.errorBanner = "No se pudo iniciar la espera de conexion (handshake).";
                mkw::netplay::Shutdown();
                wuhu_lobby::StartPassiveLobbyDiscovery(st);
                break;
            }
            st.activeConfig = cfg;
            st.inHandshake = true;
            st.hostingHandshake = true;
            st.errorBanner.clear();
            char titleBuf[128];
            if (st.useCustomPorts) {
                std::snprintf(titleBuf, sizeof(titleBuf),
                              "Esperando Jugador 2 en Puerto Custom :%u...", static_cast<unsigned>(hostPort));
            } else {
                std::snprintf(titleBuf, sizeof(titleBuf),
                              "Esperando Jugador 2 en Canal %u (puerto %u)...", ch + 1u, static_cast<unsigned>(hostPort));
            }
            st.connectingTitle = titleBuf;
            st.connectingDetail = "Sala '" + st.roomName + "' visible en LAN (:27887) y Canales 1-10";
            break;
        }
        case wuhu_lobby::LobbyAction::JoinRoom: {
            const auto& r = st.joinTarget;
            mkw::netplay::Config cfg{};
            cfg.role = mkw::netplay::Role::Client;
            cfg.deterministic_clock = true;
            cfg.local_player_index = 1;
            cfg.player_count = r.max_players >= 2 ? r.max_players : static_cast<uint8_t>(st.playerCount);
            cfg.peer_host = r.ip;
            cfg.local_port = r.client_port != 0 ? r.client_port : static_cast<uint16_t>(r.host_port + 1u);
            cfg.peer_port = r.host_port;
            cfg.input_delay_frames = r.input_delay_frames > 0
                                         ? static_cast<uint32_t>(r.input_delay_frames)
                                         : static_cast<uint32_t>(std::clamp(st.inputDelay, 1, 6));
            cfg.desync_check_interval = st.desyncInterval;
            cfg.user_data_dir = st.userDataDir;
            cfg.channel_index = r.channel_index;
            cfg.room_name = r.name;

            mkw::netplay::StopDiscovery();
            if (!mkw::netplay::Initialize(cfg) || !mkw::netplay::BeginAsyncHandshake(nandRoot)) {
                st.errorBanner = "No se pudo conectar a la sala seleccionada (puerto local ocupado o red no disponible).";
                mkw::netplay::Shutdown();
                wuhu_lobby::StartPassiveLobbyDiscovery(st);
                break;
            }
            st.activeConfig = cfg;
            st.remoteIp = r.ip;
            if (r.channel_index < mkw::netplay::kChannelCount) {
                st.selectedChannel = static_cast<int>(r.channel_index);
                st.useCustomPorts = false;
            }
            st.inHandshake = true;
            st.hostingHandshake = false;
            st.errorBanner.clear();
            st.connectingTitle = "Conectando a " + (r.name.empty() ? r.ip : r.name) + "...";
            st.connectingDetail = "Host " + r.ip + ":" + std::to_string(r.host_port);
            break;
        }
        case wuhu_lobby::LobbyAction::JoinDirectIp: {
            const uint32_t ch = static_cast<uint32_t>(
                std::clamp(st.selectedChannel, 0, static_cast<int>(mkw::netplay::kChannelCount) - 1));
            const uint16_t localPort = st.useCustomPorts
                                           ? static_cast<uint16_t>(std::clamp(st.customLocalPort, 1, 65535))
                                           : mkw::netplay::ChannelClientPort(ch);
            const uint16_t peerPort = st.useCustomPorts
                                          ? static_cast<uint16_t>(std::clamp(st.customPeerPort, 1, 65535))
                                          : mkw::netplay::ChannelHostPort(ch);
            mkw::netplay::Config cfg{};
            cfg.role = mkw::netplay::Role::Client;
            cfg.deterministic_clock = true;
            cfg.local_player_index = 1;
            cfg.player_count = static_cast<uint8_t>(std::clamp(st.playerCount, 2, 4));
            cfg.peer_host = st.remoteIp;
            cfg.local_port = localPort;
            cfg.peer_port = peerPort;
            cfg.input_delay_frames = static_cast<uint32_t>(std::clamp(st.inputDelay, 1, 6));
            cfg.desync_check_interval = st.desyncInterval;
            cfg.user_data_dir = st.userDataDir;
            cfg.channel_index = st.useCustomPorts ? static_cast<uint8_t>(0xFF) : static_cast<uint8_t>(ch);
            cfg.room_name = st.roomName;

            mkw::netplay::StopDiscovery();
            if (!mkw::netplay::Initialize(cfg) || !mkw::netplay::BeginAsyncHandshake(nandRoot)) {
                st.errorBanner = "No se pudo iniciar la conexion directa a " + st.remoteIp + ".";
                mkw::netplay::Shutdown();
                wuhu_lobby::StartPassiveLobbyDiscovery(st);
                break;
            }
            st.activeConfig = cfg;
            st.inHandshake = true;
            st.hostingHandshake = false;
            st.errorBanner.clear();
            st.connectingTitle = "Conectando a " + st.remoteIp + "...";
            st.connectingDetail = "Puerto remoto :" + std::to_string(peerPort) +
                                  "  |  Puerto local :" + std::to_string(localPort);
            break;
        }
        case wuhu_lobby::LobbyAction::CancelHandshake:
            mkw::netplay::CancelAsyncHandshake();
            mkw::netplay::StopDiscovery();
            mkw::netplay::Shutdown();
            st.inHandshake = false;
            st.hostingHandshake = false;
            wuhu_lobby::StartPassiveLobbyDiscovery(st);
            break;
        }

        // 4. Poll async handshake progress while connecting/syncing
        if (running && st.inHandshake) {
            const mkw::netplay::HandshakeStatus hs = mkw::netplay::GetHandshakeStatus();
            if (hs.stage == mkw::netplay::HandshakeStage::Ready) {
                if (st.hostingHandshake) {
                    mkw::netplay::SetDiscoveryRoomState(mkw::netplay::RoomState::InMatch,
                                                        st.activeConfig.player_count);
                } else {
                    mkw::netplay::StopDiscovery();
                }
                SaveNetplayConfigFields(st.roomName, st.selectedChannel, st.showLobby,
                                        st.activeConfig.peer_host,
                                        static_cast<int>(st.activeConfig.local_port),
                                        static_cast<int>(st.activeConfig.peer_port),
                                        static_cast<int>(st.activeConfig.player_count),
                                        static_cast<int>(st.activeConfig.input_delay_frames));
                outConfig = st.activeConfig;
                running = false;
                bootGame = true;
            } else if (hs.stage == mkw::netplay::HandshakeStage::Failed) {
                st.errorBanner = hs.message.empty()
                                     ? "Fallo el handshake o la sincronizacion NAND. Reintenta o cambia de canal."
                                     : hs.message;
                mkw::netplay::CancelAsyncHandshake();
                mkw::netplay::StopDiscovery();
                mkw::netplay::Shutdown();
                st.inHandshake = false;
                st.hostingHandshake = false;
                wuhu_lobby::StartPassiveLobbyDiscovery(st);
            } else if (hs.stage == mkw::netplay::HandshakeStage::Cancelled) {
                st.inHandshake = false;
                st.hostingHandshake = false;
            }
        }

        if (running && !mkw::vr::OpenXRIsRunning()) {
            const auto nextFrame = frameStart + std::chrono::milliseconds(16);
            if (Clock::now() < nextFrame) {
                std::this_thread::sleep_until(nextFrame);
            }
        }
    }

    // Quiesce Aurora's frame worker before clearing the VR overlay pointer and
    // handing off to GxThread::Start().
    aurora_quiesce_frame_worker();
    aurora_imgui_set_stereo_overlay(nullptr, 0.0f);
    if (mkw::vr::OpenXRIsRunning()) {
        mkw::vr::OpenXRSetSettingsPanelOpen(false);
    }
    return bootGame;
}

void InitializeRuntimeSettings() noexcept {
    if (ImGui::GetCurrentContext() != nullptr) {
        ImGuiIO& io = ImGui::GetIO();
        if (io.Fonts != nullptr && !io.Fonts->IsBuilt()) {
            if (io.Fonts->Fonts.empty()) {
                io.Fonts->AddFontDefault();
            }
            g_wuhuDesktopFont = TryAddWuhuFont(io.Fonts, 28.0f);
        }
    }
#if defined(__ANDROID__)
    // ImGui_ImplSDL3_NewFrame would otherwise call SDL_SetCursor/SDL_HideCursor
    // (Java on Android) from the guest fiber that starts the next host frame.
    ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
#endif
    PAD_HLE_SetRumbleEnabled(g_rumbleEnabled);
    InputBindings::Reload();
    controller_mapping_wizard::LoadPersistedMappings();
    ApplyConfiguredMappings();
    AudioBackend::Instance().SetMasterVolume(static_cast<float>(g_audioVolumePercent) / 100.0f);
    AudioBackend::Instance().SetMuted(g_audioMuted);
    MusicAttenuation::SetMusicVolume(static_cast<float>(g_musicVolumePercent) / 100.0f);
    MusicAttenuation::SetSoundEffectsVolume(static_cast<float>(g_soundEffectsVolumePercent) / 100.0f);
    MusicAttenuation::SetUiVolume(static_cast<float>(g_uiVolumePercent) / 100.0f);
    MusicAttenuation::SetVoicesVolume(static_cast<float>(g_voicesVolumePercent) / 100.0f);
    MusicAttenuation::SetEnabled(g_attenuateMusicWhenMediaPlays);
    RuntimeGameGraphicsOptions::SetDisabledPostProcessingPaths(g_disabledPostProcessingPaths);
#if defined(__APPLE__)
    aurora_set_metalfx_spatial(g_metalFxSpatialUpscaling);
#endif
    const uint32_t targetFps = kFrameInterpolationTargetFps[static_cast<size_t>(g_frameInterpolationMode)];
    LimitResolutionForFrameRate();
    aurora_set_frame_interpolation_fps(targetFps);
    aurora_set_display_mode(static_cast<AuroraDisplayMode>(g_displayMode));
    g_displayMode = static_cast<int>(aurora_get_display_mode());
    aurora_set_disable_copy_filter(g_disableCopyFilter);
#if defined(__ANDROID__)
    aurora_set_stereo_foveation(static_cast<uint32_t>(g_vrFoveation));
#endif
    aurora_set_stereo_mirror_view(static_cast<AuroraStereoMirrorView>(g_vrMirrorView));
    ApplyVrRecordingMode();
    mkw::vr::OpenXRSetControllerMode(static_cast<mkw::vr::OpenXRControllerMode>(g_vrControllerMode));
    ApplyVrHudVirtualScreen();
    PushPartnerTvToAurora(/*forceOff=*/false);
    aurora_set_skip_unready_pipelines(g_skipUnreadyPipelines);
    mkw::vr::diagnostics::SetEnabled(g_openxrDiagnosticsLogging);
    g_strapInputAccepted.store(true, std::memory_order_relaxed);
    g_startupDismissFrame.store(0, std::memory_order_relaxed);
    g_bootShadersReady.store(false, std::memory_order_relaxed);
    g_bootShaderNotice = false;
    g_bootShaderFewestQueued = UINT32_MAX;
    g_bootShaderLastProgress = {};
    mkw::vr::MkwVRPolicySetStartupCover(true);
    PADBlockInput(false);
    InputBindings::SetInputBlocked(false);
}

void RefreshVrHudVirtualScreen() noexcept { ApplyVrHudVirtualScreen(); }

void RequestFirstPersonToggle() noexcept { g_firstPersonToggleRequested.store(true, std::memory_order_release); }

void HandleEvents(const AuroraEvent* events) noexcept {
    if (!events) {
        return;
    }
    for (const AuroraEvent* ev = events; ev->type != AURORA_NONE; ++ev) {
        if (ev->type == AURORA_CONTROLLER_ADDED || ev->type == AURORA_CONTROLLER_REMOVED) {
            g_configuredControllerIndices.fill(std::numeric_limits<int32_t>::min());
        }
        if (ev->type != AURORA_SDL_EVENT) {
            continue;
        }
        ResortWiimote::HandleSdlEvent(ev->sdl);
        controller_mapping_wizard::HandleSdlEvent(ev->sdl);
        if (CaptureVrRecenterBinding(ev->sdl)) {
            continue;
        }
        if (g_rebind.active && (IsToggleKey(ev->sdl, SDL_SCANCODE_BACKSPACE) ||
                                IsToggleKey(ev->sdl, SDL_SCANCODE_DELETE))) {
            CompleteRebind(g_rebind.kind == RebindKind::Controller ? PAD_NATIVE_BUTTON_DISABLED
                                                                  : static_cast<uint32_t>(PAD_KEY_INVALID));
        }
        if (ev->sdl.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN || ev->sdl.type == SDL_EVENT_GAMEPAD_BUTTON_UP) {
            HandleGamepadFirstPersonClick(ev->sdl.gbutton);
        }
        if (!g_rebind.active && IsToggleKey(ev->sdl, SDL_SCANCODE_F10)) {
            SetTopBarVisible(!g_topBarVisible);
            ApplyInputBlockState();
        }
        if (!g_rebind.active && g_vrRecenterScancode != SDL_SCANCODE_UNKNOWN &&
            IsToggleKey(ev->sdl, g_vrRecenterScancode)) {
            mkw::vr::OpenXRRequestRecenter();
        }
        if (!g_rebind.active && g_muteHotkey != PAD_KEY_INVALID &&
            IsToggleKey(ev->sdl, static_cast<SDL_Scancode>(g_muteHotkey))) {
            g_audioMuted = !g_audioMuted;
            AudioBackend::Instance().SetMuted(g_audioMuted);
            RuntimeConfigFile::SetAudioMuted(g_audioMuted);
        }
        if (!g_rebind.active && IsToggleKey(ev->sdl, SDL_SCANCODE_ESCAPE)) {
            if (g_exitPromptOpen) {
                g_exitPromptOpen = false;
            } else if (g_topBarVisible) {
                SetTopBarVisible(false);
            } else if (!ValveControllerConnected()) {
                g_exitPromptOpen = true;
            }
            ApplyInputBlockState();
        }
        if (IsMouseActivity(ev->sdl)) {
            g_lastMouseActivity = Clock::now();
        }
    }
}

void ReleaseControllers() noexcept {
    // Aurora drives the LED white on first PADRead and never clears it, and the
    // exit paths terminate the process outright, so do it here.
    bool queued = false;
    for (uint32_t port = 0; port < PAD_MAX_CONTROLLERS; ++port) {
        const s32 index = PADGetIndexForPort(port);
        if (index < 0) continue;
        if (SDL_Gamepad* pad = PADGetSDLGamepadForIndex(static_cast<u32>(index))) {
            SDL_SetGamepadLED(pad, 0, 0, 0);
            queued = true;
        }
    }
    constexpr std::array<uint32_t, PAD_MAX_CONTROLLERS> stopAll{
        PAD_MOTOR_STOP_HARD, PAD_MOTOR_STOP_HARD, PAD_MOTOR_STOP_HARD, PAD_MOTOR_STOP_HARD};
    PADControlAllMotors(stopAll.data());
    // SDL hands LED and rumble reports to its own HIDAPI sender thread rather
    // than writing them here, so without this the process dies before the
    // controller ever receives them.
    if (queued) SDL_Delay(120);
}

void Draw() noexcept {
    // The overlay draws into the game thread's own ImGui frame
    // (aurora_imgui_host_frame_begin); the worker replays a copy of the draw
    // data, so there is nothing to wait for here.
    // Explain fallback without interrupting gameplay or capturing input.
    static std::string shownXrError;
    static double xrNoticeUntil = 0.0;
    const auto xrError = mkw::vr::OpenXRLastError();
    if (!xrError.empty() && xrError != shownXrError) {
        shownXrError = xrError;
        xrNoticeUntil = ImGui::GetTime() + 15.0;
    }
    if (!shownXrError.empty() && ImGui::GetTime() < xrNoticeUntil) {
        ImGui::SetNextWindowPos(ImVec2(16.0f, 60.0f), ImGuiCond_Always);
        ImGui::SetNextWindowBgAlpha(0.9f);
        if (ImGui::Begin("OpenXR desktop fallback", nullptr,
                ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoSavedSettings |
                ImGuiWindowFlags_NoFocusOnAppearing)) {
            ImGui::PushTextWrapPos(440.0f);
            ImGui::TextUnformatted("OpenXR unavailable - playing on the desktop.");
            ImGui::TextUnformatted(shownXrError.c_str());
            ImGui::TextUnformatted("Check your headset and active OpenXR runtime, then restart. Details: F10 > VR.");
            ImGui::PopTextWrapPos();
        }
        ImGui::End();
    }
    // Also drive the Wii Remote rescan from here: PADRead runs it too, but this
    // runs once per presented frame whatever the game is doing (e.g. sitting in
    // its "communications interrupted" prompt without polling pads). Same guest
    // thread as PADRead, so no concurrent access to the scanner's state.
    WiiRemoteInput::Poll();
    // Likewise for the VR controllers' gamepad, so it keeps being written even
    // while the game is not reading pads.
    mkw::vr::OpenXRApplyControllerState();
    if (g_firstPersonToggleRequested.exchange(false, std::memory_order_acq_rel)) {
        ToggleFirstPersonCamera();
    }
    ApplyConfiguredMappings();
    PersistDisplayModeIfChanged();
    UpdateCursorAutoHide();
    UpdateBootShaderState();
    if (!StartupScreenVisible()) {
        DrawShaderCompilationStatus();
    }
    DrawFpsOverlay();
    DrawNetplayPeerLostToast();
    DrawTopBar();
    DrawExitPrompt();
    controller_mapping_wizard::Draw();
    ApplyInputBlockState();
    mkw::vr::MkwVRPolicySetStartupCover(StartupScreenVisible());
    DrawStartupScreen();
    DrawVrSettingsPanel();
    PushPartnerTvToAurora(/*forceOff=*/false);
}

bool StartupScreenVisible() noexcept {
    return !g_strapInputAccepted.load(std::memory_order_acquire) ||
           !g_bootShadersReady.load(std::memory_order_acquire) ||
           g_presentedFrame < g_startupDismissFrame.load(std::memory_order_relaxed);
}

void NotifyStrapInputAccepted() noexcept {
    bool expected = false;
    if (g_strapInputAccepted.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
        g_startupDismissFrame.store(g_presentedFrame + kStrapTransitionCoverFrames,
                                    std::memory_order_release);
    }
}

void AdvancePresentedFrame() noexcept { ++g_presentedFrame; }
} // namespace settings_overlay
