#pragma once

#include <d3d12.h>

namespace aetherium::render {

// ---------------------------------------------------------------------------
// Motion Blur - pure DirectX 12 temporal frame accumulation.
//
// Each frame (before the ClickGUI / HUD widgets are drawn, so the UI and its
// text stay razor-sharp) the game's back buffer is blended with the previous
// frame's accumulation texture using exact integer pixel loads:
//
//     blended = lerp(current, history, weight)
//     weight  = pow(intensity, deltaTime * 60.0)
//
// Pixels that did not change stay bit-for-bit sharp; only moving content
// leaves a trail. Blending happens in approximately linear space (squared
// values for 8/10-bit swap chains, linear for FP16), and the time-rescaled
// weight keeps the trail length consistent at any frame rate. The blended
// result is written back into the back buffer and kept as the new history
// (ping-pong accumulation textures - never reading and writing the same
// resource in one pass, no UAVs, no compute shaders, no samplers, so it runs
// cleanly under Blockintosh / GPTK 4 / D3DMetal).
//
// The pass only runs while the master toggle is on, the ClickGUI is closed
// and the player is in a world/server; everything else (main menu, inventory
// browsing with the menu open) bypasses the blur automatically.
// ---------------------------------------------------------------------------

// ---- Settings (written by the ClickGUI, read by the render pipeline; both
// run on the render thread under the overlay's ImGui mutex) ----

bool IsMotionBlurEnabled();
void SetMotionBlurEnabled(bool enabled);

// Blur strength, 0.10 (subtle) .. 0.85 (cinematic). Default 0.45.
float GetMotionBlurIntensity();
void SetMotionBlurIntensity(float intensity); // clamps into the range

// When on, blur strength scales with the camera turn velocity (raw WM_INPUT
// mouse deltas): fast 180-degree PvP flicks smear, standing still stays crisp.
bool IsMotionBlurCameraScalingEnabled();
void SetMotionBlurCameraScalingEnabled(bool enabled);

// True when the blur pass should run this frame: master toggle on, ClickGUI
// closed and the player is in a world/server.
bool ShouldApplyMotionBlur(bool menuOpen);

// Records the temporal accumulation pass onto cmdList. backBuffer must be in
// D3D12_RESOURCE_STATE_RENDER_TARGET on entry and is returned in that state
// holding the blended frame, ready for the UI draw. Returns false without
// recording anything when the resources are not ready (the command list is
// then untouched).
bool ApplyMotionBlur(ID3D12GraphicsCommandList* cmdList, ID3D12Device* device, ID3D12DescriptorHeap* srvHeap,
                     ID3D12Resource* backBuffer, const D3D12_CPU_DESCRIPTOR_HANDLE& backBufferRtv, UINT width,
                     UINT height, DXGI_FORMAT format);

// Drops the accumulated history (ClickGUI opened, left the world, ...) so
// stale frames never ghost when the pass resumes.
void ResetMotionBlurHistory();

// Frees every GPU resource the module owns. Call on ResizeBuffers /
// ResizeBuffers1 and swap-chain rebinds, alongside the back-buffer views;
// pass releasePipeline = true when the underlying D3D12 device changes (or
// the pipeline objects die with it).
void ReleaseMotionBlurResources(bool releasePipeline = false);

} // namespace aetherium::render
