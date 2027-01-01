#pragma once

#include "mc/module.h"

namespace aetherium::mc {

// Live hunger sample read from the game (0-20 scale).
struct BetterHungerSample {
    bool valid = false;
    float hunger = 0.0f;
    float saturation = 0.0f;
    float guiScale = 1.0f;  // game's live GUI scale (vanilla bar alignment)
    bool guiScaleKnown = false; // true when the scale was derived from GuiData
    float rawWidth = 0.0f;  // GuiData framebuffer size (diagnostics)
    float rawHeight = 0.0f;
    // Diagnostics mirrored from mc::HungerState (temporary on-screen readout).
    int stage = 0;                    // 0 ok, 1 no player, 2 no component, 3 bad map, 4 no attributes
    unsigned int componentHash = 0;   // entt type hash the map was found under
    int mapKeyCount = 0;              // attribute IDs present in the map
    unsigned int hungerKey = 0;       // attribute ID identified as hunger (0 = none)
    unsigned int saturationKey = 0;   // attribute ID identified as saturation (0 = none)
};

// Latest sample for other modules/UI to query.
const BetterHungerSample& GetBetterHungerSample();

// AppleSkin-style saturation overlay: draws the golden saturation icons
// directly on top of the vanilla hunger bar, aligned through the game's live
// GUI scale (no separate widget, no dragging — it tracks the vanilla bar).
// Registered under ModuleCategory::Hud.
class BetterHungerModule : public Module {
public:
    BetterHungerModule();

    void OnEnable() override;
    void OnDisable() override;
    void OnTick() override;
    void OnRender() override;
};

} // namespace aetherium::mc
