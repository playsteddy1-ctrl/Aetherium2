#pragma once

#include <windows.h>
#include <dxgi1_4.h>
#include <d3d12.h>

namespace aetherium {

using ResizeBuffersFn = HRESULT(WINAPI*)(IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT, UINT);

// Single shared render path for both IDXGISwapChain::Present and
// IDXGISwapChain1::Present1. Must be called with the original Present not yet
// invoked: overlay commands are queued on the captured DIRECT queue first.
void RenderOverlay(IDXGISwapChain3* pSwapChain);

// True once the overlay owns this swap chain (used by the ResizeBuffers detour).
bool IsOverlaySwapChain(IDXGISwapChain* pSwapChain);

// Releases all back-buffer references, forwards ResizeBuffers to the game and
// recreates RTVs / format-dependent backend objects afterwards.
HRESULT HandleResizeBuffers(IDXGISwapChain* pSwapChain, UINT bufferCount, UINT width, UINT height,
                            DXGI_FORMAT newFormat, UINT flags, ResizeBuffersFn original);

} // namespace aetherium
