#pragma once

#include "mc/module.h"
#include "mc/modules/modules.h"

namespace aetherium::mc {

class PingCoordinatesModule : public Module {
public:
    PingCoordinatesModule();

    void OnEnable() override;
    void OnDisable() override;
    void OnTick() override;

private:
    CoordinatesSample sample_;
    unsigned long long lastPingMs_ = 0;
};

} // namespace aetherium::mc
