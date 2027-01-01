#pragma once

#include <windows.h>
#include <dxgi1_4.h>
#include <d3d12.h>

namespace aetherium {

using ResizeBuffersFn = HRESULT(WINAPI*)(IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT, UINT);
using ResizeBuffers1Fn = HRESULT(WINAPI*)(IDXGISwapChain3*, UINT, UINT, UINT, DXGI_FORMAT, UINT, const UINT*,
                                          IUnknown* const*);

// Single shared render path for both IDXGISwapChain::Present and
// IDXGISwapChain1::Present1. Must be called with the original Present not yet
// invoked: overlay commands are queued on the captured DIRECT queue first.
void RenderOverlay(IDXGISwapChain3* pSwapChain);

// True once the overlay owns this swap chain (used by the resize detours).
bool IsOverlaySwapChain(IDXGISwapChain* pSwapChain);

// Allocates / frees a slot in the overlay's shared shader-visible
// CBV_SRV_UAV descriptor heap (the same heap the ImGui DX12 backend and the
// sprite pipeline use). Used by render passes that need stable SRVs across
// frames (for example the Motion Blur accumulation textures); the back-buffer
// SRV slot may be rewritten each frame after the overlay's GPU fence wait.
bool AllocOverlaySrvSlot(D3D12_CPU_DESCRIPTOR_HANDLE* outCpu, D3D12_GPU_DESCRIPTOR_HANDLE* outGpu);
void FreeOverlaySrvSlot(D3D12_CPU_DESCRIPTOR_HANDLE cpu);

// Releases all back-buffer references, forwards ResizeBuffers to the game and
// recreates RTVs / format-dependent backend objects afterwards.
HRESULT HandleResizeBuffers(IDXGISwapChain* pSwapChain, UINT bufferCount, UINT width, UINT height,
                            DXGI_FORMAT newFormat, UINT flags, ResizeBuffersFn original);

// Same handling for IDXGISwapChain3::ResizeBuffers1 (vtable index 39), which
// some renderers use when switching to fullscreen or changing display mode.
HRESULT HandleResizeBuffers1(IDXGISwapChain3* pSwapChain, UINT bufferCount, UINT width, UINT height,
                             DXGI_FORMAT newFormat, UINT flags, const UINT* creationNodeMask,
                             IUnknown* const* presentQueue, ResizeBuffers1Fn original);

} // namespace aetherium
