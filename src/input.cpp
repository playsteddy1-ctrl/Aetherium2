#include "input.h"

#include "common.h"
#include "input_hooks.h"
#include "log.h"

#include "imgui.h"
#include "imgui_impl_win32.h"

#include <algorithm>

// imgui_impl_win32.h intentionally leaves this declaration inside an `#if 0`
// block (to avoid pulling <windows.h> into the header). Forward declare it here
// exactly as the Dear ImGui examples do.
extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace aetherium::input {
namespace {

// Written by the render thread when (re)subclassing, read by OverlayWndProc on
// the game's window thread, so both are atomic.
std::atomic<WNDPROC> g_OriginalWndProc{nullptr};
std::atomic<HWND> g_SubclassedHwnd{nullptr};

// True when the game had hidden the cursor before we opened the ClickGUI, so
// closing it can restore the hidden state instead of leaving a stray cursor.
bool g_CursorWasHiddenBeforeMenu = false;
bool g_LKeyWasDown = false;

// Mouse wheel accumulation for modules (Java Zoom). OverlayWndProc runs on the
// game's window thread; ConsumeWheelSteps runs on the render thread.
std::atomic<int> g_WheelDelta{0};
std::atomic<bool> g_SwallowWheel{false};

// Raw mouse movement tapped from WM_INPUT (relative mode only) for the Motion
// Blur camera-velocity scaling. OverlayWndProc accumulates on the window
// thread; ConsumeRawMouseDelta exchanges on the render thread.
std::atomic<long long> g_RawMouseDx{0};
std::atomic<long long> g_RawMouseDy{0};

// Passive tap on a WM_INPUT report: extracts the relative mouse delta and
// accumulates it. The message itself is still delivered to the game - the
// game's own GetRawInputData call reads the same report independently.
void AccumulateRawMouseDelta(WPARAM wParam, LPARAM lParam) {
    if (GET_RAWINPUT_CODE_WPARAM(wParam) != RIM_INPUT) {
        return; // RIM_INPUTSINK (background) is ignored: not gameplay input
    }
    UINT size = 0;
    if (GetRawInputData(reinterpret_cast<HRAWINPUT>(lParam), RID_INPUT, nullptr, &size, sizeof(RAWINPUTHEADER)) ==
            static_cast<UINT>(-1) ||
        size == 0) {
        return;
    }
    // A RAWINPUT mouse report is ~48 bytes; 256 covers every raw HID header
    // shape seen in practice while staying trivially stack-allocated.
    alignas(RAWINPUT) BYTE buffer[256] = {};
    if (size > sizeof(buffer)) {
        return; // never a mouse report; do not read past the buffer
    }
    if (GetRawInputData(reinterpret_cast<HRAWINPUT>(lParam), RID_INPUT, buffer, &size, sizeof(RAWINPUTHEADER)) ==
        static_cast<UINT>(-1)) {
        return;
    }
    const RAWINPUT* raw = reinterpret_cast<const RAWINPUT*>(buffer);
    if (raw->header.dwType != RIM_TYPEMOUSE) {
        return;
    }
    const RAWMOUSE& mouse = raw->data.mouse;
    if ((mouse.usFlags & MOUSE_MOVE_ABSOLUTE) != 0) {
        return; // absolute pointing (tablet / remote); not camera turn speed
    }
    g_RawMouseDx.fetch_add(mouse.lLastX, std::memory_order_relaxed);
    g_RawMouseDy.fetch_add(mouse.lLastY, std::memory_order_relaxed);
}

// World/server activity tracking. Gameplay hides or clips the OS cursor; main
// menus leave it visible and free. The state is latched for a grace period so
// opening an in-game inventory/pause menu does not immediately hide the HUD.
std::atomic<bool> g_InWorld{false};
ULONGLONG g_LastWorldSignalMs = 0;
constexpr ULONGLONG kWorldGraceMs = 4000;

// True when the game owns the foreground window. The primary check is the
// tracked game HWND; the same-process fallback keeps the L keybind working
// while the game swaps its top-level window during windowed/fullscreen changes.
bool IsGameForegroundInternal() {
    const HWND foreground = GetForegroundWindow();
    if (foreground == nullptr) {
        return false;
    }
    const HWND gameHwnd = g_GameHwnd;
    if (gameHwnd != nullptr && foreground == gameHwnd) {
        return true;
    }
    DWORD foregroundPid = 0;
    GetWindowThreadProcessId(foreground, &foregroundPid);
    return foregroundPid != 0 && foregroundPid == GetCurrentProcessId();
}

// True when the game appears to have captured the mouse for gameplay: the
// cursor is hidden, or clipped to a region meaningfully smaller than the
// window's client area. Both are false on a typical main menu (visible cursor,
// no clip or clipped only to the full window).
bool CursorLooksCaptured(HWND foreground) {
    CURSORINFO cursorInfo = {};
    cursorInfo.cbSize = sizeof(cursorInfo);
    if (GetCursorInfo(&cursorInfo) && (cursorInfo.flags & CURSOR_SHOWING) == 0) {
        return true;
    }

    RECT clip = {};
    if (foreground == nullptr || !GetClipCursor(&clip)) {
        return false;
    }
    RECT client = {};
    if (!GetClientRect(foreground, &client)) {
        return false;
    }
    POINT topLeft = { client.left, client.top };
    POINT bottomRight = { client.right, client.bottom };
    if (!ClientToScreen(foreground, &topLeft) || !ClientToScreen(foreground, &bottomRight)) {
        return false;
    }

    const LONG clientW = bottomRight.x - topLeft.x;
    const LONG clientH = bottomRight.y - topLeft.y;
    const LONG clipW = clip.right - clip.left;
    const LONG clipH = clip.bottom - clip.top;
    if (clientW <= 0 || clientH <= 0 || clipW <= 0 || clipH <= 0) {
        return false;
    }
    const bool insideClient = clip.left >= topLeft.x - 2 && clip.top >= topLeft.y - 2 &&
                              clip.right <= bottomRight.x + 2 && clip.bottom <= bottomRight.y + 2;
    return insideClient && (clipW < clientW - 16 || clipH < clientH - 16);
}

// Keeps the OS cursor visible without permanently drifting the ShowCursor
// display counter: probes once, finishes the reveal if the cursor was hidden,
// and undoes the probe if it was already visible.
// Returns true when the cursor had been hidden (counter < 0) before the call.
bool EnsureCursorVisibleProbe() {
    int count = ShowCursor(TRUE);
    if (count < 0) {
        do {
            count = ShowCursor(TRUE);
        } while (count < 0);
        return true;
    }
    if (count > 0) {
        ShowCursor(FALSE); // undo probe; cursor was already visible
    }
    return false;
}

void HideCursorAgain() {
    // Drive the counter to -1, matching the usual "cursor captured by game" state.
    while (ShowCursor(FALSE) >= 0) {
    }
}

// Keyboard, mouse, touch, IME and raw-input messages that must never reach the
// game while the ClickGUI is open. They are still forwarded to ImGui before
// being swallowed.
bool IsSwallowedInputMessage(UINT msg) {
    switch (msg) {
    case WM_MOUSEMOVE:
    case WM_NCMOUSEMOVE:
    case WM_MOUSELEAVE:
    case WM_NCMOUSELEAVE:
    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP:
    case WM_LBUTTONDBLCLK:
    case WM_RBUTTONDOWN:
    case WM_RBUTTONUP:
    case WM_RBUTTONDBLCLK:
    case WM_MBUTTONDOWN:
    case WM_MBUTTONUP:
    case WM_MBUTTONDBLCLK:
    case WM_XBUTTONDOWN:
    case WM_XBUTTONUP:
    case WM_XBUTTONDBLCLK:
    case WM_MOUSEWHEEL:
    case WM_MOUSEHWHEEL:
    case WM_INPUT:
    case WM_KEYDOWN:
    case WM_KEYUP:
    case WM_SYSKEYDOWN:
    case WM_SYSKEYUP:
    case WM_CHAR:
    case WM_UNICHAR:
    case WM_DEADCHAR:
    case WM_SYSCHAR:
    case WM_SYSDEADCHAR:
    case WM_IME_STARTCOMPOSITION:
    case WM_IME_ENDCOMPOSITION:
    case WM_IME_COMPOSITION:
    case WM_IME_CHAR:
    case WM_IME_KEYDOWN:
    case WM_IME_KEYUP:
    case WM_TOUCH:
    case WM_GESTURE:
    case WM_POINTERDOWN:
    case WM_POINTERUPDATE:
    case WM_POINTERUP:
        return true;
    default:
        return false;
    }
}

// Installs OverlayWndProc on hwnd. The original procedure is published before
// the subclass is installed so OverlayWndProc never observes a stale pointer.
bool SubclassWindow(HWND hwnd) {
    const LONG_PTR existing = GetWindowLongPtrW(hwnd, GWLP_WNDPROC);
    if (existing == 0) {
        Log("GetWindowLongPtrW(GWLP_WNDPROC) failed on hwnd=%p", static_cast<void*>(hwnd));
        return false;
    }

    g_OriginalWndProc.store(reinterpret_cast<WNDPROC>(existing), std::memory_order_release);
    g_SubclassedHwnd.store(hwnd, std::memory_order_release);

    SetLastError(0);
    const LONG_PTR previous = SetWindowLongPtrW(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&OverlayWndProc));
    if (previous == 0 && GetLastError() != 0) {
        Log("SetWindowLongPtrW(GWLP_WNDPROC) failed on hwnd=%p: %lu", static_cast<void*>(hwnd), GetLastError());
        g_OriginalWndProc.store(nullptr, std::memory_order_release);
        g_SubclassedHwnd.store(nullptr, std::memory_order_release);
        return false;
    }
    if (previous != existing) {
        // Another subclass changed the window procedure in between: trust the
        // value actually returned by SetWindowLongPtrW.
        g_OriginalWndProc.store(reinterpret_cast<WNDPROC>(previous), std::memory_order_release);
    }
    return true;
}

} // namespace

LRESULT CALLBACK OverlayWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    const bool menuOpen = g_MenuOpen.load(std::memory_order_relaxed);

    if (menuOpen && msg == WM_SETCURSOR && LOWORD(lParam) == HTCLIENT) {
        // Keep the standard arrow cursor while the ClickGUI is open; the game
        // never gets a chance to swap in its hidden or captured cursor.
        SetCursor(LoadCursorW(nullptr, IDC_ARROW));
        return TRUE;
    }

    if (menuOpen) {
        // Feed ImGui first (serialized with the render thread), then decide
        // whether the game is allowed to see the message at all.
        {
            std::lock_guard<std::recursive_mutex> lock(g_ImGuiMutex);
            if (ImGui::GetCurrentContext() != nullptr) {
                ImGui_ImplWin32_WndProcHandler(hwnd, msg, wParam, lParam);
            }
        }

        const bool allowAltF4 = (msg == WM_SYSKEYDOWN || msg == WM_SYSKEYUP) && wParam == VK_F4;
        if (!allowAltF4 && IsSwallowedInputMessage(msg)) {
            // Mouse clicks, movement, keyboard, touch, IME and raw HID reports
            // stop here: the game behind the ClickGUI is non-interactive.
            return 0;
        }
    }
    if (!menuOpen && msg == WM_MOUSEWHEEL) {
        const int delta = GET_WHEEL_DELTA_WPARAM(wParam);
        if (delta != 0) {
            g_WheelDelta.fetch_add(delta, std::memory_order_relaxed);
        }
        if (g_SwallowWheel.load(std::memory_order_relaxed)) {
            return 0;
        }
    }
    if (!menuOpen && msg == WM_MOUSEHWHEEL && g_SwallowWheel.load(std::memory_order_relaxed)) {
        return 0;
    }

    if (!menuOpen && msg == WM_INPUT) {
        // Passive tap for the camera-turn velocity (Motion Blur); the message
        // still falls through to the original WndProc for the game.
        AccumulateRawMouseDelta(wParam, lParam);
    }

    // Closed menu: every message passes straight through to the game. Open
    // menu: only non-input messages (focus, sizing, close, ...) pass through.
    const WNDPROC original = g_OriginalWndProc.load(std::memory_order_acquire);
    if (original != nullptr) {
        return CallWindowProcW(original, hwnd, msg, wParam, lParam);
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

bool InstallWndProc(HWND hwnd) {
    if (hwnd == nullptr || !IsWindow(hwnd)) {
        return false;
    }
    const HWND current = g_SubclassedHwnd.load(std::memory_order_acquire);
    if (current == hwnd) {
        return true;
    }
    if (current != nullptr) {
        return false;
    }
    if (!SubclassWindow(hwnd)) {
        return false;
    }
    Log("WndProc subclass installed on hwnd=%p", static_cast<void*>(hwnd));
    return true;
}

void RebindWindow(HWND newHwnd) {
    if (newHwnd == nullptr || !IsWindow(newHwnd)) {
        return;
    }

    const HWND oldHwnd = g_SubclassedHwnd.load(std::memory_order_acquire);
    if (oldHwnd == newHwnd) {
        return;
    }

    // Restore the old window's procedure first; it may still be alive while the
    // game tears it down.
    const WNDPROC oldProc = g_OriginalWndProc.load(std::memory_order_acquire);
    if (oldHwnd != nullptr && oldProc != nullptr && IsWindow(oldHwnd) &&
        GetWindowLongPtrW(oldHwnd, GWLP_WNDPROC) == reinterpret_cast<LONG_PTR>(&OverlayWndProc)) {
        SetWindowLongPtrW(oldHwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(oldProc));
    }
    if (oldHwnd != nullptr && GetCapture() == oldHwnd) {
        ReleaseCapture();
    }

    if (!SubclassWindow(newHwnd)) {
        Log("RebindWindow: failed to subclass new hwnd=%p", static_cast<void*>(newHwnd));
        return;
    }
    Log("WndProc subclass moved to hwnd=%p (was %p)", static_cast<void*>(newHwnd), static_cast<void*>(oldHwnd));
}

void RemoveWndProc() {
    const HWND hwnd = g_SubclassedHwnd.load(std::memory_order_acquire);
    const WNDPROC original = g_OriginalWndProc.load(std::memory_order_acquire);
    if (hwnd == nullptr) {
        return;
    }
    if (original != nullptr && IsWindow(hwnd) &&
        GetWindowLongPtrW(hwnd, GWLP_WNDPROC) == reinterpret_cast<LONG_PTR>(&OverlayWndProc)) {
        SetWindowLongPtrW(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(original));
    }
    g_SubclassedHwnd.store(nullptr, std::memory_order_release);
    g_OriginalWndProc.store(nullptr, std::memory_order_release);
}

void SetMenuOpen(bool open) {
    const bool wasOpen = g_MenuOpen.exchange(open, std::memory_order_relaxed);
    if (wasOpen == open) {
        return;
    }

    if (open) {
        g_CursorWasHiddenBeforeMenu = EnsureCursorVisibleProbe();
        ReleaseCapture();    // detach the cursor from the game's mouse-look capture
        ClipCursor(nullptr); // drop any clip rectangle the game applied
        Log("ClickGUI opened (cursor was hidden before: %s)", g_CursorWasHiddenBeforeMenu ? "yes" : "no");
    } else {
        if (g_CursorWasHiddenBeforeMenu) {
            HideCursorAgain();
        }
        g_CursorWasHiddenBeforeMenu = false;
        // Give the game a fresh grace window to recapture the mouse after the
        // menu releases the cursor, so the HUD does not flicker on close.
        if (g_InWorld.load(std::memory_order_relaxed)) {
            g_LastWorldSignalMs = GetTickCount64();
        }
        Log("ClickGUI closed");
    }
}

bool IsGameForeground() {
    return IsGameForegroundInternal();
}

bool IsInWorld() {
    return g_InWorld.load(std::memory_order_relaxed);
}

bool RawKeyDown(int virtualKey) {
    return (RawGetAsyncKeyState(virtualKey) & 0x8000) != 0;
}

bool IsGameplayInputActive() {
    if (g_MenuOpen.load(std::memory_order_relaxed) || !IsGameForegroundInternal()) {
        return false;
    }
    return CursorLooksCaptured(GetForegroundWindow());
}

void SetSwallowWheel(bool swallow) {
    g_SwallowWheel.store(swallow, std::memory_order_relaxed);
}

int ConsumeWheelSteps() {
    int current = g_WheelDelta.load(std::memory_order_relaxed);
    const int steps = current / WHEEL_DELTA;
    if (steps != 0) {
        g_WheelDelta.fetch_sub(steps * WHEEL_DELTA, std::memory_order_relaxed);
    }
    // Avoid unbounded growth from horizontal/partial wheel noise.
    if (current > WHEEL_DELTA * 60) {
        g_WheelDelta.store(0, std::memory_order_relaxed);
    } else if (current < -WHEEL_DELTA * 60) {
        g_WheelDelta.store(0, std::memory_order_relaxed);
    }
    return steps;
}

void ConsumeRawMouseDelta(long& dx, long& dy) {
    const long long rawDx = g_RawMouseDx.exchange(0, std::memory_order_relaxed);
    const long long rawDy = g_RawMouseDy.exchange(0, std::memory_order_relaxed);
    // Clamp into LONG range (practically unreachable; guards the cast).
    dx = static_cast<long>(std::clamp(rawDx, static_cast<long long>(LONG_MIN), static_cast<long long>(LONG_MAX)));
    dy = static_cast<long>(std::clamp(rawDy, static_cast<long long>(LONG_MIN), static_cast<long long>(LONG_MAX)));
}

void UpdateGameplayState() {
    if (g_MenuOpen.load(std::memory_order_relaxed)) {
        // The open ClickGUI forces the cursor visible and unclipped, so keep
        // the last gameplay state instead of mistaking the menu for a main menu.
        return;
    }

    const HWND foreground = GetForegroundWindow();
    const bool gameForeground = IsGameForegroundInternal();
    const ULONGLONG now = GetTickCount64();
    if (gameForeground && CursorLooksCaptured(foreground)) {
        g_LastWorldSignalMs = now;
        if (!g_InWorld.exchange(true, std::memory_order_relaxed)) {
            Log("World state: active (gameplay mouse capture detected)");
        }
        return;
    }

    if (g_InWorld.load(std::memory_order_relaxed) && now - g_LastWorldSignalMs > kWorldGraceMs) {
        g_InWorld.store(false, std::memory_order_relaxed);
        Log("World state: idle (waiting for a world or server)");
    }
}

void UpdateToggle() {
    // Raw state is sampled every rendered frame even while unfocused, so
    // holding L through an alt-tab can never synthesize a press on refocus.
    const bool rawDown = (RawGetAsyncKeyState('L') & 0x8000) != 0;
    const bool foreground = IsGameForegroundInternal();

    if (foreground && rawDown && !g_LKeyWasDown) {
        SetMenuOpen(!g_MenuOpen.load(std::memory_order_relaxed));
    }
    g_LKeyWasDown = rawDown;
}

void EnforceOpenState() {
    if (!g_MenuOpen.load(std::memory_order_relaxed)) {
        return;
    }
    // The game may call ShowCursor(FALSE) / ClipCursor every frame; counter both.
    EnsureCursorVisibleProbe();
    ClipCursor(nullptr);
}

void PollImGuiMouse() {
    if (!g_MenuOpen.load(std::memory_order_relaxed)) {
        return;
    }

    ImGuiIO& io = ImGui::GetIO();
    const HWND gameHwnd = g_GameHwnd;
    if (!IsGameForegroundInternal()) {
        // Game is not focused: never leave a button "held" in ImGui's view.
        io.AddMouseButtonEvent(0, false);
        io.AddMouseButtonEvent(1, false);
        io.AddMouseButtonEvent(2, false);
        return;
    }

    // These events are appended right before ImGui::NewFrame(), after the Win32
    // backend's NewFrame(), so they are the authoritative mouse state each frame.
    // Convert against the foreground window of this process (normally g_GameHwnd)
    // so coordinates stay correct even if the game swapped its window.
    HWND coordHwnd = gameHwnd;
    const HWND foreground = GetForegroundWindow();
    if (foreground != nullptr && foreground != gameHwnd) {
        DWORD foregroundPid = 0;
        GetWindowThreadProcessId(foreground, &foregroundPid);
        if (foregroundPid == GetCurrentProcessId()) {
            coordHwnd = foreground;
        }
    }
    POINT cursor = {};
    if (coordHwnd != nullptr && RawGetCursorPos(&cursor) && ScreenToClient(coordHwnd, &cursor)) {
        io.AddMousePosEvent(static_cast<float>(cursor.x), static_cast<float>(cursor.y));
    }
    io.AddMouseButtonEvent(0, (RawGetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0);
    io.AddMouseButtonEvent(1, (RawGetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0);
    io.AddMouseButtonEvent(2, (RawGetAsyncKeyState(VK_MBUTTON) & 0x8000) != 0);
}

} // namespace aetherium::input
