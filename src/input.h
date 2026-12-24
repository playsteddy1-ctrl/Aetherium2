#pragma once

#include <windows.h>

namespace aetherium::input {

// Subclasses the game window (GWLP_WNDPROC) so mouse input can be routed to
// Dear ImGui and kept away from the game while the ClickGUI is open.
bool InstallWndProc(HWND hwnd);
// Moves the WndProc subclass to a replacement game window (fullscreen / swap
// chain recreation can create a new HWND). Releases any old capture.
void RebindWindow(HWND newHwnd);
void RemoveWndProc();

// Edge-triggered L key toggle using the raw GetAsyncKeyState('L') state, gated
// by the game owning the foreground window. Call once per rendered frame.
void UpdateToggle();

// Tracks whether the game is in an active world/server by watching for
// gameplay mouse capture (hidden or clipped cursor). Keeps the last state for a
// short grace period so inventories/pause menus do not flicker, and is frozen
// while the ClickGUI is open (the menu forces the cursor visible/unclipped).
// Call once per rendered frame before UpdateToggle().
void UpdateGameplayState();
bool IsInWorld();

// True when the tracked game window, or any window owned by the game process,
// is the foreground window.
bool IsGameForeground();

// Unfiltered keyboard read for Aetherium's own UI (Keystrokes, CPS).
bool RawKeyDown(int virtualKey);

// While the ClickGUI is open: neutral ShowCursor probe that keeps the OS cursor
// visible and unclips it. No-op while closed.
void EnforceOpenState();

// Feeds authoritative cursor position + mouse button state into ImGui on the
// render thread while the ClickGUI is open (independent of message delivery).
void PollImGuiMouse();

// Updates g_MenuOpen and performs cursor/capture transitions on open/close.
void SetMenuOpen(bool open);

LRESULT CALLBACK OverlayWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

} // namespace aetherium::input
