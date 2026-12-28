#include "mc/modules/freelook.h"

#include "input.h"
#include "log.h"
#include "mc/bedrock.h"

#include <algorithm>
#include <cmath>

namespace aetherium::mc {

FreelookModule::FreelookModule()
    : Module("Freelook", "Hold V or Left Alt to orbit the camera freely.", ModuleCategory::Visual) {}

void FreelookModule::OnEnable() {
    active_ = false;
    savedRotationValid_ = false;
    perspectiveWarned_ = false;
}

void FreelookModule::OnDisable() {
    EndLook(true);
}

void FreelookModule::BeginLook() {
    if (active_) {
        return;
    }
    float yaw = 0.0f;
    float pitch = 0.0f;
    if (ReadPlayerRotation(yaw, pitch)) {
        savedYaw_ = yaw;
        savedPitch_ = pitch;
        savedRotationValid_ = true;
    } else {
        savedRotationValid_ = false;
    }
    active_ = true;
    SetMovementInputLocked(true);
    // 26.71 perspective getter/setter offsets are not yet resolved; orbit works
    // even if the game stays in first-person. Log once for diagnostics.
    if (!perspectiveWarned_) {
        perspectiveWarned_ = true;
        Log("Freelook: orbiting via locked movement input; automatic third-person perspective is best-effort pending 26.71 offset");
    }
}

void FreelookModule::EndLook(bool restore) {
    if (!active_) {
        SetMovementInputLocked(false);
        return;
    }
    active_ = false;
    SetMovementInputLocked(false);
    if (restore && savedRotationValid_) {
        WritePlayerRotation(savedYaw_, savedPitch_);
    }
    savedRotationValid_ = false;
}

void FreelookModule::OnTick() {
    const bool inWorld = input::IsInWorld();
    const bool foreground = input::IsGameForeground();
    const bool gameplayInput = input::IsGameplayInputActive();
    const bool keyDown = (input::RawKeyDown('V') || input::RawKeyDown(VK_LMENU)) && inWorld && foreground &&
                         gameplayInput;

    if (keyDown) {
        BeginLook();
    } else if (active_) {
        EndLook(true);
        return;
    }
    if (active_) {
        // Keep movement fully locked every frame while the camera is orbited.
        SetMovementInputLocked(true);
        // Allow a full 360-degree yaw orbit while keeping pitch sane.
        float yaw = 0.0f;
        float pitch = 0.0f;
        if (ReadPlayerRotation(yaw, pitch)) {
            if (!std::isfinite(yaw) || !std::isfinite(pitch)) {
                WritePlayerRotation(savedYaw_, savedPitch_);
            }
        }
    }
}

} // namespace aetherium::mc
