#pragma once

#include "mc/module.h"

namespace aetherium::mc {

// AppleSkin-style hunger sample — hunger (0-20) and saturation (0-20).
struct BetterHungerSample {
    int predictedHunger = 20;
    float predictedSaturation = 5.0f;
};

// Latest sample for other modules/UI to query.
const BetterHungerSample& GetBetterHungerSample();

// Icon scale multiplier shared with the ClickGUI settings card.
float* GetBetterHungerScalePtr();

// AppleSkin-style HUD: draws the 10-icon hunger row (hunger_full/hunger_half
// pixel art with saturation_full/saturation_half overlays) above the hotbar,
// anchored bottom-middle exactly like hud_screen.json. Registered under
// ModuleCategory::Hud.
class BetterHungerModule : public Module {
public:
    BetterHungerModule();

    void OnEnable() override;
    void OnDisable() override;
    void OnTick() override;
    void OnRender() override;
};

} // namespace aetherium::mc
