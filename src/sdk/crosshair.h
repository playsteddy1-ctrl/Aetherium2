#pragma once

#include <array>
#include <cstdint>

namespace aetherium::sdk {

// ---------------------------------------------------------------------------
// Custom Crosshair - 15 x 15 per-pixel crosshair for Minecraft Bedrock 26.71.
//
// The crosshair is a 15 x 15 RGBA grid stored as 0xRRGGBBAA per cell, with
// 0x00000000 meaning fully transparent. Cell (7, 7) is the exact screen center.
// The active grid is rendered by the overlay with pixel-snapped, un-antialiased
// ImDrawList::AddRectFilled quads (no texture, no blur).
//
// Vanilla HUD crosshair suppression hooks CursorRenderer::Render at RVA
// 0xE66EE90 in Minecraft.Windows.exe 1.26.71.14 through MinHook. The prologue
// is fingerprint-verified before hooking and the original call is SEH-guarded.
// When custom rendering is active (in-world, ClickGUI closed, Hide Vanilla
// Crosshair enabled) the vanilla renderer call is skipped so the two crosshairs
// can never overlap.
//
// Settings and the painted grid persist in %LOCALAPPDATA%\Aetherium\config.json:
//   crosshair_enabled, crosshair_pixel_size, crosshair_hide_vanilla,
//   crosshair_show_third_person, crosshair_dynamic_attack_scale,
//   crosshair_grid (15*15*8 hex digits, 0xRRGGBBAA per pixel)
// ---------------------------------------------------------------------------

inline constexpr int kCrosshairGridSize = 15;
inline constexpr int kCrosshairGridCenter = 7;
inline constexpr int kCrosshairPixelCount = kCrosshairGridSize * kCrosshairGridSize;
using CrosshairGrid = std::array<std::uint32_t, kCrosshairPixelCount>;

inline constexpr float kCrosshairMinPixelSize = 1.0f;
inline constexpr float kCrosshairMaxPixelSize = 4.0f;
inline constexpr float kCrosshairDefaultPixelSize = 2.0f;

// Installs the 26.71 CursorRenderer::Render detour. Must be called after
// MH_Initialize() and before MH_EnableHook(MH_ALL_HOOKS).
bool InstallCrosshairHooks();
bool AreCrosshairHooksInstalled();

// ---- Master toggle ----

bool IsCrosshairEnabled();
void SetCrosshairEnabled(bool enabled);

// ---- Settings (thread-safe, persisted to JSON config) ----

float GetCrosshairPixelSize();
void SetCrosshairPixelSize(float pixelSize);

bool IsCrosshairHideVanillaEnabled();
void SetCrosshairHideVanillaEnabled(bool enabled);

bool IsCrosshairShowInThirdPerson();
void SetCrosshairShowInThirdPerson(bool enabled);

bool IsCrosshairDynamicAttackScaleEnabled();
void SetCrosshairDynamicAttackScaleEnabled(bool enabled);

// ---- Pixel grid ----

CrosshairGrid GetCrosshairGrid();
void SetCrosshairGrid(const CrosshairGrid& grid);

// Row-major access: (0,0) is top-left, (7,7) is the exact center.
std::uint32_t GetCrosshairPixel(int x, int y);
void SetCrosshairPixel(int x, int y, std::uint32_t rgba);
void ClearCrosshairGrid();

// ---- Built-in presets ----

int GetCrosshairPresetCount();
const char* GetCrosshairPresetName(int index);
void ApplyCrosshairPreset(int index);

// ---- Runtime state (called from the overlay render path) ----

// Call once per rendered frame before drawing the crosshair / UI. Refreshes
// the cached camera perspective used for third-person visibility gating.
void UpdateCrosshairState();

// True when the custom crosshair should be drawn this frame.
bool ShouldRenderCustomCrosshair(bool menuOpen);

// True when the vanilla CursorRenderer::Render call should be suppressed.
bool ShouldSuppressVanillaCrosshair();

} // namespace aetherium::sdk
