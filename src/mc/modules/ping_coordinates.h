#pragma once

#include "mc/module.h"
#include "mc/modules/modules.h"

namespace aetherium::mc {

class CoordinatesModule : public Module {
public:
    CoordinatesModule();

    void OnEnable() override;
    void OnDisable() override;
    void OnTick() override;
};

class PingModule : public Module {
public:
    PingModule();

    void OnEnable() override;
    void OnDisable() override;
    void OnTick() override;

private:
    unsigned long long lastPingMs_ = 0;
};

} // namespace aetherium::mc
