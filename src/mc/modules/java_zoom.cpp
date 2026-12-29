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
    prevRotationValid_ = false;
    loggedHookWarning_ = false;
    zoomFactor_ = 4.0f;
    currentScale_ = 1.0f;
    targetScale_ = 1.0f;
    lastTickMs_ = 0;
    SetRenderFovScale(1.0f);
    input::SetSwallowWheel(false);
}

void JavaZoomModule::OnDisable() {
    SetRenderFovScale(1.0f);
    active_ = false;
    keyWasDown_ = false;
    prevRotationValid_ = false;
    currentScale_ = 1.0f;
    targetScale_ = 1.0f;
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
    keyWasDown_ = rawCDown;

    const bool wantingZoom = rawCDown && inWorld && foreground && gameplayInput;
    if (wantingZoom) {
        if (!active_) {
            active_ = true;
            // Fresh press starts from the current smooth scale so there is no
            // pop if C is tapped repeatedly.
            targetScale_ = 1.0f / zoomFactor_;
        }
        if (!IsRenderFovHookAvailable() && !loggedHookWarning_) {
            loggedHookWarning_ = true;
            Log("Java Zoom: 26.71 camera FOV hook unavailable; zoom input tracked but FOV not modified");
        }
        input::SetSwallowWheel(true);
        const int wheelSteps = input::ConsumeWheelSteps();
        if (wheelSteps != 0) {
            // Exponential wheel control keeps each notch proportional across
            // the 1.5x-12x range.
            zoomFactor_ = std::clamp(zoomFactor_ * std::pow(1.15f, static_cast<float>(wheelSteps)), 1.5f, 12.0f);
        }
        targetScale_ = 1.0f / zoomFactor_;
    } else if (active_) {
        // Release: smoothly ease the projection FOV back to its unscaled value.
        targetScale_ = 1.0f;
        input::ConsumeWheelSteps();
    } else {
        // Drain accumulated wheel steps so stale scrolling never changes zoom.
        input::ConsumeWheelSteps();
        input::SetSwallowWheel(false);
        prevRotationValid_ = false;
        if (currentScale_ != 1.0f) {
            currentScale_ = 1.0f;
            SetRenderFovScale(1.0f);
        }
        return;
    }

    const float t = 1.0f - std::exp(-dt * 16.0f);
    currentScale_ += (targetScale_ - currentScale_) * t;
    if (!wantingZoom && std::fabs(currentScale_ - 1.0f) < 0.002f) {
        currentScale_ = 1.0f;
        targetScale_ = 1.0f;
        active_ = false;
        input::SetSwallowWheel(false);
    }
    SetRenderFovScale(currentScale_);

    // Proportional mouse sensitivity (Java-style): scale the live rotation
    // delta by the same factor applied to the projection FOV.
    if (wantingZoom) {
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
                const float ratio = std::clamp(currentScale_, 0.05f, 1.0f);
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
    } else {
        prevRotationValid_ = false;
    }
}

} // namespace aetherium::mc
