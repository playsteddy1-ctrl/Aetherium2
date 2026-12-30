#pragma once

#include <windows.h>

#include <cstdint>
#include <vector>

namespace aetherium::ui {

// Per-slot Armour HUD data (helmet, chestplate, leggings, boots). Values come
// from the live Bedrock game via mc::ReadArmourState(); absent slots render as
// a dim "--" row.
struct ArmourHudSlot {
    bool present = false;
    bool enchanted = false;
    int remaining = 0;
    int maxDurability = 0;
    int material = 0; // mc::ArmourMaterial value (0 = unknown)
};

// One atlas sprite queued by the UI and drawn by the overlay with smooth
// bicubic filtering (vanilla armour/totem/shield art and hotbar slot frames).
struct ArmourSpriteCommand {
    float x = 0.0f;
    float y = 0.0f;
    float w = 0.0f;
    float h = 0.0f;
    int column = 0;
    int row = 0;
    std::uint32_t rgba = 0xFFFFFFFFu;
    float glint = 0.0f;
    bool hasUv = false;
    float u0 = 0.0f;
    float v0 = 0.0f;
    float u1 = 0.0f;
    float v1 = 0.0f;
    // Background sprites (hotbar slot frames) render beneath ImGui draw data
    // so text and durability readouts stay on top of them.
    bool underUi = false;
    // ImGui clip rectangle (logical pixels) active when the sprite was queued.
    float clipX0 = 0.0f;
    float clipY0 = 0.0f;
    float clipX1 = 0.0f;
    float clipY1 = 0.0f;
};

// Base ClickGUI logical size (multiplied by the UI scale).
inline constexpr float kBaseWindowWidth = 940.0f;
inline constexpr float kBaseWindowHeight = 850.0f;

// Loads embedded DM Sans fonts and applies the Aetherium soft "Glacier &
// Graphite" glass theme. Must be called once after ImGui::CreateContext() and
// before the first frame. Fonts are rasterized at the current UI scale (see
// SetUiScale).
void LoadFonts();
void ApplyTheme();

// Resolution/DPI-aware UI scale (1.0 = 1600x900 base layout). Call SetUiScale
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

// Offhand kind (mc::OffhandKind) and potion/arrow inventory counts for the
// Armour HUD footer.
void SetArmourHudInventory(int offhandKind, int potions, int arrows);

// True once the overlay decoded and uploaded the embedded Armour HUD atlas.
void SetArmourAtlasTexture(std::uint64_t textureId);

// Sprite commands queued during the most recent DrawFrame() call.
const std::vector<ArmourSpriteCommand>& GetArmourSprites();

// Draws the 8-second confirmation pill and, when open, the ClickGUI.
// Returns true when the user clicked the ClickGUI close button.
bool DrawFrame(bool menuOpen, ULONGLONG injectTickMs, ULONGLONG badgeDurationMs);

} // namespace aetherium::ui
