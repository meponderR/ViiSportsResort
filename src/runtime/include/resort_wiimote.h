#pragma once
// Virtual Wii Remote with keyboard/mouse and DualSense input (src/resort_wiimote_kbm.cpp).
#include <cstdint>

union SDL_Event;

namespace ResortWiimote {
// WPADProbe for the virtual remote; false when `chan` is not served by it.
// Offline only channel 0 is virtual; with netplay every active slot (0..3) is,
// stepped from its lockstep-synchronized input (see netplay/wsr_netplay.h).
bool Probe(uint32_t chan, uint32_t typePtr, int32_t& result);
bool IsVirtualRemote(uint32_t chan);
// Channel driven by this process's own headset/keyboard: the netplay local
// player index, or 0 when netplay is off. Local-only cursor/input policy
// (CursorShouldHide, MouseShouldGrab, DualSenseActive) keys off this channel.
uint32_t LocalChannel();
bool IsLocalChannel(uint32_t chan);
// True when an assigned DualSense with a gyroscope drives player 1.
bool DualSenseActive();
const char* ActiveInputName();
// Mouse wheel (roll) and focus changes; called from the settings overlay's event loop.
void HandleSdlEvent(const SDL_Event& ev);
// True while the game window has focus, no overlay owns input and the virtual remote is in use.
bool CursorShouldHide();
// True while mouse cursor should stay captured inside the game viewport.
bool MouseShouldGrab();
// Computes the letterboxed/pillarboxed content rect inside a window of winW x winH.
void ComputePointerViewportRect(int winW, int winH, int& outX, int& outY, int& outW, int& outH);
}  // namespace ResortWiimote
