#include "input.h"

#include "common.h"
#include "log.h"

#include "imgui.h"
#include "imgui_impl_win32.h"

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

bool IsKeyDown(int virtualKey) {
    return (GetAsyncKeyState(virtualKey) & 0x8000) != 0;
}

// True when the game owns the foreground window. The primary check is the
// tracked game HWND; the same-process fallback keeps the L keybind working
// while the game swaps its top-level window during windowed/fullscreen changes.
bool IsGameForeground() {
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

// Mouse / raw-input messages that must never reach the game while the ClickGUI
// is open. They are still forwarded to ImGui before being swallowed.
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

        if (IsSwallowedInputMessage(msg)) {
            // Mouse clicks, wheel, movement deltas and raw HID reports stop here.
            return 0;
        }
    }
    // Closed menu: every message passes straight through to the game. Open
    // menu: non-mouse messages (keyboard, focus, sizing, ...) still pass through.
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
        Log("ClickGUI closed");
    }
}

void UpdateToggle() {
    // Raw state is sampled every rendered frame even while unfocused, so
    // holding L through an alt-tab can never synthesize a press on refocus.
    const bool rawDown = IsKeyDown('L');
    const bool foreground = IsGameForeground();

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
    if (!IsGameForeground()) {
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
    if (coordHwnd != nullptr && GetCursorPos(&cursor) && ScreenToClient(coordHwnd, &cursor)) {
        io.AddMousePosEvent(static_cast<float>(cursor.x), static_cast<float>(cursor.y));
    }
    io.AddMouseButtonEvent(0, IsKeyDown(VK_LBUTTON));
    io.AddMouseButtonEvent(1, IsKeyDown(VK_RBUTTON));
    io.AddMouseButtonEvent(2, IsKeyDown(VK_MBUTTON));
}

} // namespace aetherium::input
