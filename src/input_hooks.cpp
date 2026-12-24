#include "input_hooks.h"

#include "common.h"
#include "log.h"

#include <MinHook.h>

#include <cstring>

namespace aetherium::input {
namespace {

using GetAsyncKeyStateFn = SHORT(WINAPI*)(int);
using GetKeyStateFn = SHORT(WINAPI*)(int);
using GetKeyboardStateFn = BOOL(WINAPI*)(PBYTE);
using GetCursorPosFn = BOOL(WINAPI*)(LPPOINT);
using GetPhysicalCursorPosFn = BOOL(WINAPI*)(LPPOINT);
using GetRawInputDataFn = UINT(WINAPI*)(HRAWINPUT, UINT, LPVOID, PUINT, UINT);
using GetRawInputBufferFn = UINT(WINAPI*)(PRAWINPUT, PUINT, UINT);

GetAsyncKeyStateFn oGetAsyncKeyState = nullptr;
GetKeyStateFn oGetKeyState = nullptr;
GetKeyboardStateFn oGetKeyboardState = nullptr;
GetCursorPosFn oGetCursorPos = nullptr;
GetPhysicalCursorPosFn oGetPhysicalCursorPos = nullptr;
GetRawInputDataFn oGetRawInputData = nullptr;
GetRawInputBufferFn oGetRawInputBuffer = nullptr;

bool MenuBlocksInput() {
    return g_MenuOpen.load(std::memory_order_relaxed);
}

// ---------------------------------------------------------------------------
// Game-facing hooks: return "no input" while the ClickGUI is open.
// ---------------------------------------------------------------------------

SHORT WINAPI Hook_GetAsyncKeyState(int virtualKey) {
    if (MenuBlocksInput()) {
        return 0;
    }
    return oGetAsyncKeyState != nullptr ? oGetAsyncKeyState(virtualKey) : 0;
}

SHORT WINAPI Hook_GetKeyState(int virtualKey) {
    if (MenuBlocksInput()) {
        return 0;
    }
    return oGetKeyState != nullptr ? oGetKeyState(virtualKey) : 0;
}

BOOL WINAPI Hook_GetKeyboardState(PBYTE keyState) {
    if (MenuBlocksInput()) {
        if (keyState != nullptr) {
            std::memset(keyState, 0, 256);
        }
        return TRUE;
    }
    return oGetKeyboardState != nullptr ? oGetKeyboardState(keyState) : FALSE;
}

BOOL WINAPI Hook_GetCursorPos(LPPOINT point) {
    if (MenuBlocksInput()) {
        return FALSE;
    }
    return oGetCursorPos != nullptr ? oGetCursorPos(point) : FALSE;
}

BOOL WINAPI Hook_GetPhysicalCursorPos(LPPOINT point) {
    if (MenuBlocksInput()) {
        return FALSE;
    }
    return oGetPhysicalCursorPos != nullptr ? oGetPhysicalCursorPos(point) : FALSE;
}

UINT WINAPI Hook_GetRawInputData(HRAWINPUT rawInput, UINT command, LPVOID data, PUINT size, UINT headerSize) {
    if (MenuBlocksInput()) {
        if (data != nullptr && size != nullptr && *size > 0) {
            std::memset(data, 0, *size);
        }
        return 0;
    }
    return oGetRawInputData != nullptr ? oGetRawInputData(rawInput, command, data, size, headerSize)
                                       : static_cast<UINT>(-1);
}

UINT WINAPI Hook_GetRawInputBuffer(PRAWINPUT data, PUINT size, UINT headerSize) {
    if (MenuBlocksInput()) {
        return 0;
    }
    return oGetRawInputBuffer != nullptr ? oGetRawInputBuffer(data, size, headerSize) : 0;
}

} // namespace

bool InstallInputHooks() {
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (user32 == nullptr) {
        user32 = LoadLibraryW(L"user32.dll");
    }
    if (user32 == nullptr) {
        Log("Input hooks: user32.dll is unavailable");
        return false;
    }

    int queued = 0;
    auto queueHook = [user32, &queued](const char* name, void* detour, void** original) {
        void* target = reinterpret_cast<void*>(GetProcAddress(user32, name));
        if (target == nullptr) {
            Log("Input hook skipped: %s export not found", name);
            return;
        }
        const MH_STATUS status = MH_CreateHook(target, detour, original);
        if (status != MH_OK) {
            Log("MH_CreateHook(%s @ %p) failed: %d", name, target, static_cast<int>(status));
            return;
        }
        ++queued;
        Log("Hook queued: %s (target=%p, trampoline=%p)", name, target, *original);
    };

    queueHook("GetAsyncKeyState", reinterpret_cast<void*>(&Hook_GetAsyncKeyState),
              reinterpret_cast<void**>(&oGetAsyncKeyState));
    queueHook("GetKeyState", reinterpret_cast<void*>(&Hook_GetKeyState),
              reinterpret_cast<void**>(&oGetKeyState));
    queueHook("GetKeyboardState", reinterpret_cast<void*>(&Hook_GetKeyboardState),
              reinterpret_cast<void**>(&oGetKeyboardState));
    queueHook("GetCursorPos", reinterpret_cast<void*>(&Hook_GetCursorPos),
              reinterpret_cast<void**>(&oGetCursorPos));
    queueHook("GetPhysicalCursorPos", reinterpret_cast<void*>(&Hook_GetPhysicalCursorPos),
              reinterpret_cast<void**>(&oGetPhysicalCursorPos));
    queueHook("GetRawInputData", reinterpret_cast<void*>(&Hook_GetRawInputData),
              reinterpret_cast<void**>(&oGetRawInputData));
    queueHook("GetRawInputBuffer", reinterpret_cast<void*>(&Hook_GetRawInputBuffer),
              reinterpret_cast<void**>(&oGetRawInputBuffer));

    Log("Input hooks queued: %d (blocking game input while the ClickGUI is open)", queued);
    return queued > 0;
}

SHORT RawGetAsyncKeyState(int virtualKey) {
    return oGetAsyncKeyState != nullptr ? oGetAsyncKeyState(virtualKey) : ::GetAsyncKeyState(virtualKey);
}

BOOL RawGetCursorPos(LPPOINT point) {
    return oGetCursorPos != nullptr ? oGetCursorPos(point) : ::GetCursorPos(point);
}

} // namespace aetherium::input
