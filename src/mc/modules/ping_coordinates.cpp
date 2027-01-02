#include "mc/modules/ping_coordinates.h"

#include "input.h"
#include "mc/bedrock.h"

#include <algorithm>
#include <cmath>

namespace aetherium::mc {
namespace {
CoordinatesSample g_CoordinatesSample;

float RoundCoordinate(float value) {
    return std::floor(value * 10.0f + 0.5f) / 10.0f;
}

void ResetCoordinatesFields(CoordinatesSample& sample) {
    sample.valid = false;
    sample.x = 0.0f;
    sample.y = 0.0f;
    sample.z = 0.0f;
}
} // namespace

CoordinatesModule::CoordinatesModule()
    : Module("Coordinates", "Live XYZ coordinates widget.", ModuleCategory::Hud) {}

void CoordinatesModule::OnEnable() {
    ResetCoordinatesFields(g_CoordinatesSample);
}

void CoordinatesModule::OnDisable() {
    ResetCoordinatesFields(g_CoordinatesSample);
}

void CoordinatesModule::OnTick() {
    PlayerSnapshot snapshot;
    if (ReadPlayerSnapshot(snapshot) && snapshot.valid && input::IsInWorld()) {
        g_CoordinatesSample.valid = true;
        g_CoordinatesSample.x = RoundCoordinate(snapshot.x);
        // StateVector Pos is the actor eye position; show feet Y like Java F3.
        g_CoordinatesSample.y = RoundCoordinate(snapshot.y - 1.62f);
        g_CoordinatesSample.z = RoundCoordinate(snapshot.z);
    } else {
        g_CoordinatesSample.valid = false;
    }
}

PingModule::PingModule()
    : Module("Ping", "Live server latency widget.", ModuleCategory::Hud) {}

void PingModule::OnEnable() {
    g_CoordinatesSample.pingMs = -1;
    lastPingMs_ = 0;
}

void PingModule::OnDisable() {
    g_CoordinatesSample.pingMs = -1;
    lastPingMs_ = 0;
}

void PingModule::OnTick() {
    if (!input::IsInWorld()) {
        g_CoordinatesSample.pingMs = -1;
        lastPingMs_ = 0;
        return;
    }
    const ULONGLONG now = GetTickCount64();
    if (lastPingMs_ == 0 || now - lastPingMs_ >= 500) {
        lastPingMs_ = now;
        g_CoordinatesSample.pingMs = GetServerPingMs();
    }
}

CoordinatesSample GetCoordinatesSample() {
    return g_CoordinatesSample;
}

} // namespace aetherium::mc
