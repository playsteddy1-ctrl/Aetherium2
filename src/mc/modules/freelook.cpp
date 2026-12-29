#include "mc/modules/freelook.h"

#include "input.h"
#include "log.h"
#include "mc/bedrock.h"

#include <cmath>

namespace aetherium::mc {

FreelookModule::FreelookModule()
    : Module("Freelook", "Hold V or Left Alt to orbit the camera freely.", ModuleCategory::Visual) {}

void FreelookModule::OnEnable() {
    active_ = false;
    savedRotationValid_ = false;
    perspectiveWarned_ = false;
    perspectiveChanged_ = false;
    savedPerspective_ = -1;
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

    // Automatically switch to third-person back while freelooking; remember
    // the pre-existing mode and restore it as soon as the key is released.
    // The perspective option component is best-effort on 26.71.
    savedPerspective_ = ReadCameraPerspective();
    perspectiveChanged_ = false;
    if (savedPerspective_ != 1) {
        if (SetCameraPerspective(1)) {
            perspectiveChanged_ = true;
        } else if (!perspectiveWarned_) {
            perspectiveWarned_ = true;
            Log("Freelook: third-person perspective switch unavailable; orbiting with locked movement");
        }
    }

    active_ = true;
    SetMovementInputLocked(true);
}

void FreelookModule::EndLook(bool restore) {
    if (perspectiveChanged_) {
        const int target = savedPerspective_ >= 0 && savedPerspective_ != 1 ? savedPerspective_ : 0;
        SetCameraPerspective(target);
    }
    perspectiveChanged_ = false;
    savedPerspective_ = -1;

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
        // Allow a full 360-degree yaw orbit while keeping rotation finite.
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
