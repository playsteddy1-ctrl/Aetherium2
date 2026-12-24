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

// Edge-triggered L key toggle using GetAsyncKeyState('L'), gated by
// GetForegroundWindow() == g_GameHwnd. Call once per rendered frame.
void UpdateToggle();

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
