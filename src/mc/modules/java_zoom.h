#pragma once

#include "mc/module.h"

namespace aetherium::mc {

class JavaZoomModule : public Module {
public:
    JavaZoomModule();

    void OnEnable() override;
    void OnDisable() override;
    void OnTick() override;

    bool IsZoomActive() const { return active_; }
    float GetZoomFactor() const { return zoomFactor_; }

private:
    bool active_ = false;
    bool keyWasDown_ = false;
    bool baseFovValid_ = false;
    bool prevRotationValid_ = false;
    bool loggedFovFailure_ = false;
    float baseFovX_ = 70.0f;
    float baseFovY_ = 70.0f;
    float currentFovX_ = 70.0f;
    float currentFovY_ = 70.0f;
    float zoomFactor_ = 4.0f;
    float lastYaw_ = 0.0f;
    float lastPitch_ = 0.0f;
    unsigned long long lastTickMs_ = 0;
};

} // namespace aetherium::mc
