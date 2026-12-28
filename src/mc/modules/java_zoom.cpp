#include "mc/modules/java_zoom.h"

#include "input.h"
#include "log.h"
#include "mc/bedrock.h"

#include <algorithm>
#include <cmath>

namespace aetherium::mc {
namespace {

float WrapYawDelta(float delta) {
    while (delta > 180.0f) delta -= 360.0f;
    while (delta < -180.0f) delta += 360.0f;
    return delta;
}

} // namespace

JavaZoomModule::JavaZoomModule()
    : Module("Java Zoom", "Hold C to zoom smoothly; wheel adjusts 1.5x-12x.", ModuleCategory::Visual) {}

void JavaZoomModule::OnEnable() {
    active_ = false;
    keyWasDown_ = false;
    baseFovValid_ = false;
    prevRotationValid_ = false;
    loggedFovFailure_ = false;
    zoomFactor_ = 4.0f;
    lastTickMs_ = 0;
    input::SetSwallowWheel(false);
}

void JavaZoomModule::OnDisable() {
    if (active_ && baseFovValid_) {
        WriteClientFov(baseFovX_, baseFovY_);
    }
    active_ = false;
    keyWasDown_ = false;
    prevRotationValid_ = false;
    input::SetSwallowWheel(false);
}

void JavaZoomModule::OnTick() {
    const ULONGLONG now = GetTickCount64();
    float dt = 0.016f;
    if (lastTickMs_ != 0 && now > lastTickMs_) {
        dt = static_cast<float>(now - lastTickMs_) / 1000.0f;
    }
    lastTickMs_ = now;
    dt = std::clamp(dt, 0.0f, 0.1f);

    const bool inWorld = input::IsInWorld();
    const bool foreground = input::IsGameForeground();
    const bool gameplayInput = input::IsGameplayInputActive();
    const bool rawCDown = input::RawKeyDown('C');
    const bool cPressed = rawCDown && !keyWasDown_ && gameplayInput;
    keyWasDown_ = rawCDown;

    const bool wantingZoom = rawCDown && inWorld && foreground && gameplayInput;
    if (!wantingZoom) {
        if (active_) {
            // Smoothly restore the cached base FOV after releasing C.
            const float targetX = baseFovValid_ ? baseFovX_ : currentFovX_;
            const float targetY = baseFovValid_ ? baseFovY_ : currentFovY_;
            const float t = 1.0f - std::exp(-dt * 14.0f);
            currentFovX_ += (targetX - currentFovX_) * t;
            currentFovY_ += (targetY - currentFovY_) * t;
            if (std::fabs(currentFovX_ - targetX) < 0.05f && std::fabs(currentFovY_ - targetY) < 0.05f) {
                currentFovX_ = targetX;
                currentFovY_ = targetY;
                active_ = false;
                input::SetSwallowWheel(false);
            }
            if (baseFovValid_) {
                WriteClientFov(currentFovX_, currentFovY_);
            }
        }
        input::SetSwallowWheel(false);
        prevRotationValid_ = false;
        // Drain accumulated wheel steps so stale scrolling never changes zoom.
        input::ConsumeWheelSteps();
        return;
    }

    if (!active_) {
        float fx = 70.0f;
        float fy = 70.0f;
        if (ReadClientFov(fx, fy) && fx > 10.0f && fy > 10.0f) {
            baseFovX_ = fx;
            baseFovY_ = fy;
            currentFovX_ = fx;
            currentFovY_ = fy;
            baseFovValid_ = true;
            loggedFovFailure_ = false;
        } else if (!loggedFovFailure_) {
            loggedFovFailure_ = true;
            Log("Java Zoom: live Bedrock FOV fields unavailable; zoom input still tracked but FOV unchanged");
        }
        active_ = true;
    }
    input::SetSwallowWheel(true);

    const int wheelSteps = input::ConsumeWheelSteps();
    if (wheelSteps != 0) {
        // Exponential wheel control keeps each notch proportional across the range.
        zoomFactor_ = std::clamp(zoomFactor_ * std::pow(1.15f, static_cast<float>(wheelSteps)), 1.5f, 12.0f);
    }

    if (baseFovValid_) {
        const float targetX = baseFovX_ / zoomFactor_;
        const float targetY = baseFovY_ / zoomFactor_;
        const float t = 1.0f - std::exp(-dt * 14.0f);
        currentFovX_ += (targetX - currentFovX_) * t;
        currentFovY_ += (targetY - currentFovY_) * t;
        WriteClientFov(currentFovX_, currentFovY_);
    }

    // Proportional mouse sensitivity (Java-style): scale the rotation delta
    // the game applied this frame by the current FOV ratio.
    float yaw = 0.0f;
    float pitch = 0.0f;
    if (ReadPlayerRotation(yaw, pitch)) {
        if (!prevRotationValid_) {
            lastYaw_ = yaw;
            lastPitch_ = pitch;
            prevRotationValid_ = true;
        } else {
            const float deltaYaw = WrapYawDelta(yaw - lastYaw_);
            const float deltaPitch = pitch - lastPitch_;
            const float ratio = baseFovY_ > 1.0f ? std::clamp(currentFovY_ / baseFovY_, 0.05f, 1.0f) : 1.0f;
            const float adjustedYaw = lastYaw_ + deltaYaw * ratio;
            const float adjustedPitch = std::clamp(lastPitch_ + deltaPitch * ratio, -90.0f, 90.0f);
            if (std::fabs(deltaYaw) > 0.0001f || std::fabs(deltaPitch) > 0.0001f) {
                WritePlayerRotation(adjustedYaw, adjustedPitch);
            }
            lastYaw_ = adjustedYaw;
            lastPitch_ = adjustedPitch;
        }
    } else {
        prevRotationValid_ = false;
    }
    (void)cPressed;
}

} // namespace aetherium::mc
