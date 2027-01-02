#pragma once

namespace aetherium::sdk {

// ---------------------------------------------------------------------------
// Block Outlines - customizable RGBA block selection outline + optional
// translucent box fill for Minecraft Bedrock 26.71.
//
// Hooks both 26.71 selection-box render paths of the vanilla
// LevelRendererPlayer:
//   * classic RenderOutlineSelection (RVA 0x5D56030, 5 args) and the
//     non-classic path (RVA 0x5D56F30, 7 args) at their function entries to
//     capture the targeted BlockPos (5th stack argument) plus this frame's
//     active camera view-projection through the ClientInstance matrix chain;
//   * both tessellator color stores (classic RVA 0x5D56DE7 where RAX points
//     at the 16-byte outline color, non-classic RVA 0x5D5705A where RCX does)
//     to replace the vanilla black / white / gray selection color with the
//     configured RGBA.
//
// When the module is disabled the vanilla selection outline is left
// completely untouched. The optional box fill is drawn by the overlay's pure
// DirectX 12 pass (src/overlay.cpp) from the captured block AABB projected
// through the active 3D camera.
//
// Note: like any selection-outline mod, the vanilla "Outline Selection" video
// setting must be enabled in the game for the hooked renderer to run.
// ---------------------------------------------------------------------------

inline constexpr float kBlockOutlinesMinOpacity = 0.05f;
inline constexpr float kBlockOutlinesMinFillOpacity = 0.00f;
inline constexpr float kBlockOutlinesMaxOpacity = 1.00f;
inline constexpr float kBlockOutlinesMinChromaSpeed = 0.10f;
inline constexpr float kBlockOutlinesMaxChromaSpeed = 5.00f;

// Installs the four 26.71 detours. Must be called after MH_Initialize() and
// before MH_EnableHook(MH_ALL_HOOKS).
bool InstallBlockOutlinesHooks();
bool AreBlockOutlinesHooksInstalled();

// ---- Settings (thread-safe, persisted to %LOCALAPPDATA%\Aetherium\config.json) ----

bool IsBlockOutlinesEnabled();
void SetBlockOutlinesEnabled(bool enabled);

bool IsBlockOutlinesFillEnabled();
void SetBlockOutlinesFillEnabled(bool enabled);

// RGBA in 0..1. Outline alpha is clamped to [0.05, 1.00]; fill alpha to [0.00, 1.00].
void GetBlockOutlinesOutlineColor(float outRgba[4]);
void SetBlockOutlinesOutlineColor(float r, float g, float b, float a);
float GetBlockOutlinesOutlineOpacity();
void SetBlockOutlinesOutlineOpacity(float alpha);

void GetBlockOutlinesFillColor(float outRgba[4]);
void SetBlockOutlinesFillColor(float r, float g, float b, float a);
float GetBlockOutlinesFillOpacity();
void SetBlockOutlinesFillOpacity(float alpha);

bool IsBlockOutlinesChroma();
void SetBlockOutlinesChroma(bool chroma);

float GetBlockOutlinesChromaSpeed();
void SetBlockOutlinesChromaSpeed(float speed);

// Live colors with the chroma cycle applied (used by the ClickGUI preview
// swatch; the plain getters above return the configured static color).
void GetBlockOutlinesResolvedOutlineColor(float outRgba[4]);
void GetBlockOutlinesResolvedFillColor(float outRgba[4]);

// True while the module is enabled and the game is currently rendering a
// selection outline for a targeted block (fresh capture).
bool IsBlockOutlinesTargetingBlock();

// ---- Overlay fill frame ---------------------------------------------------
// One snapshot of everything the overlay needs to draw the box fill: the
// targeted block AABB, the resolved fill RGBA and the combined
// view-projection columns + camera origin captured during the game's own
// selection-box render call.
struct BlockOutlinesFill {
    float low[3] = {};    // block min corner (world coordinates)
    float high[3] = {};   // block max corner (world coordinates)
    float rgba[4] = {};   // resolved fill color (chroma applied)
    float col0[4] = {};   // combined view-projection column 0 (clip x row)
    float col1[4] = {};   // combined view-projection column 1 (clip y row)
    float col3[4] = {};   // combined view-projection column 3 (clip w row)
    float origin[3] = {}; // camera render origin
};

// Returns true when the fill should be drawn this frame: module + fill
// enabled, the captured selection snapshot is fresh, the camera is valid and
// every block corner lies in front of the near plane. Otherwise false (the
// overlay records nothing this frame).
bool GetBlockOutlinesFill(BlockOutlinesFill& out);

} // namespace aetherium::sdk
