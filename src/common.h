#pragma once

#include <windows.h>
#include <d3d12.h>

#include <atomic>
#include <mutex>

namespace aetherium {

// ---------------------------------------------------------------------------
// Static vtable slots (used for MinHook targets)
// ---------------------------------------------------------------------------
// IDXGISwapChain : IUnknown(0-2) -> IDXGIObject(3-6) -> IDXGIDeviceSubObject(7)
inline constexpr UINT kPresentVTableIndex = 8;
inline constexpr UINT kResizeBuffersVTableIndex = 13;
// IDXGISwapChain1 adds GetDesc1(18), GetFullscreenDesc(19), GetHwnd(20),
// GetCoreWindow(21), Present1(22).
inline constexpr UINT kPresent1VTableIndex = 22;
// IDXGISwapChain2 adds 7 methods (29-35); IDXGISwapChain3 adds
// GetCurrentBackBufferIndex(36), CheckColorSpaceSupport(37), SetColorSpace1(38),
// ResizeBuffers1(39).
inline constexpr UINT kResizeBuffers1VTableIndex = 39;
// ID3D12CommandQueue : IUnknown(0-2) -> ID3D12Object(3-6) ->
// ID3D12DeviceChild(GetDevice = 7) -> ID3D12Pageable -> UpdateTileMappings(8),
// CopyTileMappings(9), ExecuteCommandLists(10).
inline constexpr UINT kExecuteCommandListsVTableIndex = 10;

// ---------------------------------------------------------------------------
// Global state shared between hooks, overlay, input and UI
// ---------------------------------------------------------------------------

// GetTickCount64() taken in DllMain; drives the 8-second confirmation badge.
inline std::atomic<ULONGLONG> g_InjectTickMs{0};

// ClickGUI visibility. Read by OverlayWndProc on the window thread and written
// by the L-key handler on the render thread.
inline std::atomic<bool> g_MenuOpen{false};

// Serializes every touch of the Dear ImGui context / backends. Held while
// rendering in RenderOverlay and while ImGui_ImplWin32_WndProcHandler runs.
// Recursive so a same-thread nested message can never deadlock.
inline std::recursive_mutex g_ImGuiMutex;

// Game graphics queue/device captured in the ExecuteCommandLists hook. Both
// hold one AddRef and intentionally live for the rest of the process lifetime.
inline std::atomic<ID3D12CommandQueue*> g_GameQueue{nullptr};
inline std::atomic<ID3D12Device*> g_GameDevice{nullptr};

// Game HWND obtained from the swap chain once, under g_ImGuiMutex.
inline HWND g_GameHwnd = nullptr;

} // namespace aetherium
