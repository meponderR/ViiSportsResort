#pragma once

#include "netplay/wsr_netplay.h"

#include <aurora/aurora.h>
#include <aurora/event.h>

#include <filesystem>

namespace settings_overlay {
// Apply persistent controller settings once Aurora has discovered host devices.
void InitializeRuntimeSettings() noexcept;
// Run the pre-boot Wuhu Island multiplayer lobby on desktop and (when running)
// on the VR floating stereo panel. Returns true when the user chose Solo or
// completed a Host/Client handshake so the game can boot; returns false when
// the user closed the window or clicked Quit.
// With autoConnect and outConfig.role != Off, the configured Host/Client handshake
// starts by itself right away (still shown on the lobby's waiting card and cancellable);
// used by --netplay-host/--netplay-client and by [netplay] auto_connect = true.
bool RunPreBootLobby(mkw::netplay::Config& outConfig, const std::filesystem::path& nandRoot,
                     bool autoConnect = false);
// Draw the F10 settings bar before each Aurora present.
void HandleEvents(const AuroraEvent* events) noexcept;
void Draw() noexcept;
bool StartupScreenVisible() noexcept;
void NotifyStrapInputAccepted() noexcept;
void AdvancePresentedFrame() noexcept;
// Re-sends the VR virtual screen's placement to Aurora. Its metres are
// converted with the world scale currently in effect, so switching the
// first-person camera on or off has to repeat it.
void RefreshVrHudVirtualScreen() noexcept;
// Switches the race in progress between first person and the game's camera,
// as F10 > Camera > This race does, on the game thread at the next frame; the
// default camera is unchanged. Callable from any thread (the VR controllers'
// right-thumbstick click).
void RequestFirstPersonToggle() noexcept;
// Put host controllers back to a neutral state before the process ends.
void ReleaseControllers() noexcept;
} // namespace settings_overlay
