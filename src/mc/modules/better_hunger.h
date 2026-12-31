#pragma once

#include "mc/module.h"

namespace aetherium::mc {

// AppleSkin-style hunger sample — predicted hunger and saturation levels.
struct BetterHungerSample {
    int predictedHunger = 20;
    float predictedSaturation = 0.0f;
};

// Latest sample for other modules/UI to query.
const BetterHungerSample& GetBetterHungerSample();

// AppleSkin-style HUD widget: shows hunger, saturation and exhaustion with a
// draggable, scalable ImGui panel. Registered under ModuleCategory::Hud.
class BetterHungerModule : public Module {
public:
    BetterHungerModule();

    void OnEnable() override;
    void OnDisable() override;
    void OnTick() override;
    void OnRender() override;
};

} // namespace aetherium::mc
