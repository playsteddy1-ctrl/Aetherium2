#pragma once

#include <windows.h>

#include <cstdint>

namespace aetherium::ui {

// Loads fonts and applies the Aetherium "Crimson & Silver" glass theme.
// Must be called once after ImGui::CreateContext() and before the first frame.
void LoadFonts();
void ApplyTheme();

// Registers the Aetherium logo GPU texture (ImGui texture id, typically a
// D3D12 GPU descriptor handle). Pass 0 to fall back to the vector mark.
void SetLogoTexture(std::uint64_t textureId, float aspect);

// Updates the Armour HUD slots (helmet, chestplate, leggings, boots). Pass the
// per-slot presence and remaining durability fraction (0..1); points are
// derived from the slot's max durability. Call from the render thread while
// holding the overlay's ImGui mutex (or between frames).
void SetArmourHudState(const bool present[4], const float durability[4]);

// Draws the 8-second confirmation pill and, when open, the ClickGUI.
// Returns true when the user clicked the ClickGUI close button.
bool DrawFrame(bool menuOpen, ULONGLONG injectTickMs, ULONGLONG badgeDurationMs);

} // namespace aetherium::ui
