#pragma once

#include "mc/module.h"

namespace aetherium::mc {

// Live hunger sample read from the game (0-20 scale).
struct BetterHungerSample {
    bool valid = false;
    float hunger = 0.0f;
    float saturation = 0.0f;
    float guiScale = 1.0f;  // game's live GUI scale (vanilla bar alignment)
    float rawWidth = 0.0f;  // GuiData framebuffer size (diagnostics)
    float rawHeight = 0.0f;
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
