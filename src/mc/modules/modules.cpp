#include "mc/modules/modules.h"

#include "mc/module.h"
#include "mc/modules/better_hunger.h"
#include "mc/modules/freelook.h"
#include "mc/modules/java_zoom.h"
#include "mc/modules/ping_coordinates.h"
#include "mc/modules/toggle_sprint.h"

#include <memory>
#include <mutex>

namespace aetherium::mc {

void RegisterBuiltinModules() {
    static std::once_flag once;
    std::call_once(once, []() {
        ModuleManager& mgr = ModuleManager::Get();
        mgr.Register(std::make_unique<JavaZoomModule>());
        mgr.Register(std::make_unique<FreelookModule>());
        mgr.Register(std::make_unique<ToggleSprintModule>());
        mgr.Register(std::make_unique<BetterHungerModule>());
        mgr.Register(std::make_unique<CoordinatesModule>());
        mgr.Register(std::make_unique<PingModule>());
    });
}

} // namespace aetherium::mc
