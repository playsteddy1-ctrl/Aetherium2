#pragma once

namespace aetherium::mc {

// Registers Aetherium's built-in modules once (idempotent).
void RegisterBuiltinModules();

// Latest live sample from the Coordinates and Ping modules (positions are in
// world blocks, Y adjusted for eye height to show the player's feet).
struct CoordinatesSample {
    bool valid = false;
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    int pingMs = -1;
};

CoordinatesSample GetCoordinatesSample();

// True while Toggle Sprint currently has sprint engaged on the local player.
bool IsToggleSprintEngaged();

} // namespace aetherium::mc
