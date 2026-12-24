#pragma once

namespace aetherium::hooks {

// Bootstraps a throwaway D3D12 device/queue/swap chain solely to read the
// IDXGISwapChain / ID3D12CommandQueue vtables, installs the MinHook detours
// for Present, Present1, ResizeBuffers and ExecuteCommandLists, enables them
// and destroys the throwaway objects again.
bool Install();

} // namespace aetherium::hooks
