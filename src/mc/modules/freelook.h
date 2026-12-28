#pragma once

#include "mc/module.h"

namespace aetherium::mc {

class FreelookModule : public Module {
public:
    FreelookModule();

    void OnEnable() override;
    void OnDisable() override;
    void OnTick() override;

    bool IsLooking() const { return active_; }

private:
    void BeginLook();
    void EndLook(bool restore);

    bool active_ = false;
    bool savedRotationValid_ = false;
    bool perspectiveWarned_ = false;
    float savedYaw_ = 0.0f;
    float savedPitch_ = 0.0f;
};

} // namespace aetherium::mc
