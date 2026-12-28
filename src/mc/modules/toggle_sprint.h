#pragma once

#include "mc/module.h"

namespace aetherium::mc {

class ToggleSprintModule : public Module {
public:
    ToggleSprintModule();

    void OnEnable() override;
    void OnDisable() override;
    void OnTick() override;

    bool IsEngaged() const { return engaged_; }

private:
    bool engaged_ = false;
    bool applied_ = false;
};

} // namespace aetherium::mc
