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
} // namespace

PingCoordinatesModule::PingCoordinatesModule()
    : Module("Ping & Coordinates", "Live XYZ coordinates and RakNet latency widgets.", ModuleCategory::Hud) {}

void PingCoordinatesModule::OnEnable() {
    sample_ = CoordinatesSample{};
    g_CoordinatesSample = sample_;
    lastPingMs_ = 0;
}

void PingCoordinatesModule::OnDisable() {
    sample_ = CoordinatesSample{};
    g_CoordinatesSample = sample_;
    lastPingMs_ = 0;
}

void PingCoordinatesModule::OnTick() {
    PlayerSnapshot snapshot;
    if (ReadPlayerSnapshot(snapshot) && snapshot.valid && input::IsInWorld()) {
        sample_.valid = true;
        sample_.x = RoundCoordinate(snapshot.x);
        // StateVector Pos is the actor eye position; show feet Y like Java F3.
        sample_.y = RoundCoordinate(snapshot.y - 1.62f);
        sample_.z = RoundCoordinate(snapshot.z);
    } else {
        sample_.valid = false;
    }
    const ULONGLONG now = GetTickCount64();
    if (lastPingMs_ == 0 || now - lastPingMs_ >= 500) {
        lastPingMs_ = now;
        sample_.pingMs = input::IsInWorld() ? GetServerPingMs() : -1;
    }
    g_CoordinatesSample = sample_;
}

CoordinatesSample GetCoordinatesSample() {
    return g_CoordinatesSample;
}

} // namespace aetherium::mc
