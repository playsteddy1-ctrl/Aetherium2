#pragma once

#include <windows.h>

#include <cstdint>

namespace aetherium::ui {

// Per-slot Armour HUD data (helmet, chestplate, leggings, boots). Values come
// from the live Bedrock game via mc::ReadArmourState(); absent slots render as
// a dim "--" row.
struct ArmourHudSlot {
    bool present = false;
    bool enchanted = false;
    int remaining = 0;
    int maxDurability = 0;
};

// Loads fonts and applies the Aetherium "Crimson & Silver" glass theme.
// Must be called once after ImGui::CreateContext() and before the first frame.
// Fonts are rasterized at the current UI scale (see SetUiScale).
void LoadFonts();
void ApplyTheme();

// Resolution/DPI-aware UI scale (1.0 = 1080p base layout). Call SetUiScale
// before LoadFonts to bake fonts at the desired size; all custom ClickGUI/HUD
// metrics are multiplied by the scale.
void SetUiScale(float scale);
float GetUiScale();

// Rebuilds the font atlas at the current UI scale after a runtime scale
// change. The caller must shut down / recreate its own font texture (for the
// DX12 backend: ImGui_ImplDX12_Shutdown + Init) around this call.
void ReloadFonts();

// Registers the Aetherium logo GPU texture (ImGui texture id, typically a
// D3D12 GPU descriptor handle). Pass 0 to fall back to the vector mark.
void SetLogoTexture(std::uint64_t textureId, float aspect);

// Updates the Armour HUD slots with real remaining/max durability and the
// enchantment state. Call from the render thread while holding the overlay's
// ImGui mutex (or between frames).
void SetArmourHudState(const ArmourHudSlot slots[4]);

// Draws the 8-second confirmation pill and, when open, the ClickGUI.
// Returns true when the user clicked the ClickGUI close button.
bool DrawFrame(bool menuOpen, ULONGLONG injectTickMs, ULONGLONG badgeDurationMs);

} // namespace aetherium::ui
