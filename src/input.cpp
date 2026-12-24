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

WNDPROC g_OriginalWndProc = nullptr;
HWND g_SubclassedHwnd = nullptr;

// True when the game had hidden the cursor before we opened the ClickGUI, so
// closing it can restore the hidden state instead of leaving a stray cursor.
bool g_CursorWasHiddenBeforeMenu = false;
bool g_LKeyWasDown = false;

bool IsKeyDown(int virtualKey) {
    return (GetAsyncKeyState(virtualKey) & 0x8000) != 0;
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
    if (g_OriginalWndProc != nullptr) {
        return CallWindowProcW(g_OriginalWndProc, hwnd, msg, wParam, lParam);
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

bool InstallWndProc(HWND hwnd) {
    if (hwnd == nullptr || !IsWindow(hwnd)) {
        return false;
    }
    if (g_SubclassedHwnd == hwnd) {
        return true;
    }
    if (g_SubclassedHwnd != nullptr) {
        return false;
    }

    SetLastError(0);
    const LONG_PTR previous = SetWindowLongPtrW(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&OverlayWndProc));
    if (previous == 0 && GetLastError() != 0) {
        Log("SetWindowLongPtrW(GWLP_WNDPROC) failed: %lu", GetLastError());
        return false;
    }

    g_OriginalWndProc = reinterpret_cast<WNDPROC>(previous);
    g_SubclassedHwnd = hwnd;
    Log("WndProc subclass installed on hwnd=%p (previous=%p)", static_cast<void*>(hwnd), reinterpret_cast<void*>(previous));
    return true;
}

void RemoveWndProc() {
    if (g_SubclassedHwnd == nullptr) {
        return;
    }
    if (IsWindow(g_SubclassedHwnd) &&
        GetWindowLongPtrW(g_SubclassedHwnd, GWLP_WNDPROC) == reinterpret_cast<LONG_PTR>(&OverlayWndProc)) {
        SetWindowLongPtrW(g_SubclassedHwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(g_OriginalWndProc));
    }
    g_SubclassedHwnd = nullptr;
    g_OriginalWndProc = nullptr;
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
    const HWND gameHwnd = g_GameHwnd;
    const bool foreground = gameHwnd != nullptr && GetForegroundWindow() == gameHwnd;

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
    const bool foreground = gameHwnd != nullptr && GetForegroundWindow() == gameHwnd;
    if (!foreground) {
        // Game is not focused: never leave a button "held" in ImGui's view.
        io.AddMouseButtonEvent(0, false);
        io.AddMouseButtonEvent(1, false);
        io.AddMouseButtonEvent(2, false);
        return;
    }

    // These events are appended right before ImGui::NewFrame(), after the Win32
    // backend's NewFrame(), so they are the authoritative mouse state each frame.
    POINT cursor = {};
    if (GetCursorPos(&cursor) && ScreenToClient(gameHwnd, &cursor)) {
        io.AddMousePosEvent(static_cast<float>(cursor.x), static_cast<float>(cursor.y));
    }
    io.AddMouseButtonEvent(0, IsKeyDown(VK_LBUTTON));
    io.AddMouseButtonEvent(1, IsKeyDown(VK_RBUTTON));
    io.AddMouseButtonEvent(2, IsKeyDown(VK_MBUTTON));
}

} // namespace aetherium::input
