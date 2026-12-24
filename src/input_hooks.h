#pragma once

#include <windows.h>

namespace aetherium::input {

// Queues MinHook detours for the Win32 input polling APIs (GetAsyncKeyState,
// GetKeyState, GetKeyboardState, GetRawInputData, GetRawInputBuffer,
// GetCursorPos, GetPhysicalCursorPos). While the ClickGUI is open the detours
// report no input, so games that poll instead of relying on window messages
// cannot react to the keyboard or mouse behind the menu.
bool InstallInputHooks();

// Unfiltered reads used by Aetherium's own overlay UI (L toggle, ClickGUI
// mouse state, Keystrokes and CPS widgets). They call the original APIs via the
// trampolines and therefore keep working while the game-facing hooks block.
SHORT RawGetAsyncKeyState(int virtualKey);
BOOL RawGetCursorPos(LPPOINT point);

} // namespace aetherium::input
