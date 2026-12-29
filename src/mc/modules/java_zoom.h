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
    bool prevRotationValid_ = false;
    bool loggedHookWarning_ = false;
    float zoomFactor_ = 4.0f;
    float currentScale_ = 1.0f;
    float targetScale_ = 1.0f;
    float lastYaw_ = 0.0f;
    float lastPitch_ = 0.0f;
    unsigned long long lastTickMs_ = 0;
};

} // namespace aetherium::mc
