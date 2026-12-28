#include "mc/modules/toggle_sprint.h"

#include "input.h"
#include "mc/bedrock.h"

namespace aetherium::mc {
namespace {
bool g_ToggleSprintEngaged = false;
}

ToggleSprintModule::ToggleSprintModule()
    : Module("Toggle Sprint", "Keeps sprint active while moving forward.", ModuleCategory::Combat) {}

void ToggleSprintModule::OnEnable() {
    engaged_ = false;
    applied_ = false;
    g_ToggleSprintEngaged = false;
}

void ToggleSprintModule::OnDisable() {
    if (applied_) {
        SetSprintInput(false);
    }
    applied_ = false;
    engaged_ = false;
    g_ToggleSprintEngaged = false;
}

void ToggleSprintModule::OnTick() {
    if (!input::IsInWorld() || !input::IsGameForeground()) {
        if (applied_) {
            SetSprintInput(false);
            applied_ = false;
        }
        engaged_ = false;
        g_ToggleSprintEngaged = false;
        return;
    }
    PlayerSnapshot snapshot;
    const bool valid = ReadPlayerSnapshot(snapshot);
    const bool desired = valid && snapshot.movingForward && !snapshot.sneaking;
    engaged_ = desired;
    g_ToggleSprintEngaged = desired;
    // SetSprintInput compares the game's live flags before writing, so the
    // game never sees redundant state changes on steady frames.
    if (desired || applied_ || snapshot.sprinting) {
        if (SetSprintInput(desired)) {
            applied_ = desired;
        }
    }
}

bool IsToggleSprintEngaged() {
    return g_ToggleSprintEngaged;
}

} // namespace aetherium::mc
