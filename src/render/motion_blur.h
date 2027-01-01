#pragma once

#include <d3d12.h>

namespace aetherium::render {

// ---------------------------------------------------------------------------
// Motion Blur - pure DirectX 12 temporal frame accumulation ported from
// sh-ayu/MotionBlur (MIT, https://github.com/sh-ayu/MotionBlur).
//
// Each presented frame is blended with the previously presented frame:
//
//     out = lerp(current, history, w)
//     w   = pow(strength / 100.0, 60.0 * frameSeconds)
//
// Pixels that do not move between frames (the HUD while looking around, a
// still scene, Aetherium's own ClickGUI) stay sharp; only moving content
// leaves a trail. The weight is rescaled by frame time so the trail lasts as
// long at 240 FPS as it does at 60 FPS. Blending happens in approximately
// linear space (squared values) for UNORM swap chains and directly for FP16
// (scRGB) swap chains. The HLSL fullscreen-triangle shaders are compiled at
// runtime via d3dcompiler (no external .cso / dxc).
//
// The pass is recorded inside RenderOverlay BEFORE the ClickGUI / HUD widgets
// are drawn, so Aetherium's UI always renders razor-sharp on top of the
// blurred game frame.
// ---------------------------------------------------------------------------

// ---- Settings (written by the ClickGUI, persisted to JSON config) ----

bool IsMotionBlurEnabled();                 // master toggle, default off
void SetMotionBlurEnabled(bool enabled);

// Strength in percent: how much of the previous frame is kept at 60 FPS
// (0..90, default 50, matching sh-ayu/MotionBlur).
int GetMotionBlurStrength();
void SetMotionBlurStrength(int percent);

// Only blur while in a world/server (bypasses the pass on the main menu,
// loading screens and while the ClickGUI is open). Default on.
bool IsMotionBlurOnlyWhilePlaying();
void SetMotionBlurOnlyWhilePlaying(bool onlyWhilePlaying);

// True when the blur pass should run this frame: master toggle on, strength
// above zero, and (if Only While In-World is enabled) in a world with the
// ClickGUI closed.
bool ShouldApplyMotionBlur(bool menuOpen);

// Records the temporal accumulation pass onto cmdList. On entry the back
// buffer must be in D3D12_RESOURCE_STATE_RENDER_TARGET; on return it is back
// in RENDER_TARGET holding the blended frame, ready for the UI draw. Returns
// false without recording anything when the resources are not ready.
bool ApplyMotionBlur(ID3D12GraphicsCommandList* cmdList, ID3D12Device* device, ID3D12Resource* backBuffer,
                     const D3D12_CPU_DESCRIPTOR_HANDLE& backBufferRtv, UINT width, UINT height, DXGI_FORMAT format);

// Drops the accumulated history so stale frames never ghost when the pass
// resumes.
void ResetMotionBlurHistory();

// Frees the history/current textures and descriptors. Call on ResizeBuffers /
// ResizeBuffers1 and swap-chain rebinds alongside the back-buffer views; pass
// releasePipeline = true when the underlying D3D12 device changes.
void ReleaseMotionBlurResources(bool releasePipeline = false);

} // namespace aetherium::render
