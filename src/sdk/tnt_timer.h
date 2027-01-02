#pragma once

#include <vector>

namespace aetherium::sdk {

// ---------------------------------------------------------------------------
// Primed TNT Timer - floating fuse countdown pills for Minecraft Bedrock 26.71.
//
// Every loaded primed TNT entity gets a floating glass pill above it with its
// remaining fuse time. The scan replicates the entity walk of the game's own
// Level::getRuntimeActorList helper (RVA 0x2B4A130): the runtime actor list
// holder at Level+0x4B0 is an intrusive list whose nodes carry an ActorUniqueID
// at +0x10, resolved through the game's id-to-actor resolver at RVA 0x31FB5C0.
// Both call sites are fingerprint-verified before the first scan, and no
// game-owned heap is ever allocated for Aetherium.
//
// 26.71 read chain (resolved against the local 1.26.71.14 image):
//   * Level from the local player: Actor+0x1D8 (Actor::getLevel).
//   * Primed TNT filter: ActorDefinitionIdentifierComponent (FNV-1a
//     0xDEB6534F, 0xB0 bytes) mFullName std::string at +0x60 == "minecraft:tnt".
//   * Fuse ticks: SynchedActorDataComponent (0xE642016B, 0x48 bytes)
//     mItemsArray std::vector<DataItem*> at +0x00, slot 55
//     (ActorDataIDs::FuseTime), DataItem2<int>::mValue at +0x0C. Vanilla fuse
//     is 80 ticks = 4.00 s at 20 TPS.
//   * World position: StateVectorComponent (0x1B5D5238, 0x24 bytes) Pos at
//     +0x00; the pill anchor floats at Y + 1.15.
//   * Projection: the same ClientInstance camera matrix chain as Block
//     Outlines (view 0x3C0 / projection 0x440, combined as (d, 1) * view *
//     projection with the live-projection FOV refinement).
//
// Every game memory access is fault protected and every call into game code
// is SEH guarded; any fault simply drops that entity (or the whole scan) for
// the frame. The entity list is rescanned at most every 50 ms (the fuse only
// changes at the game's 20 Hz tick rate) while the cached world positions are
// re-projected through the live camera on every call, so pills track the
// camera at full frame rate.
//
// Settings persist in %LOCALAPPDATA%\Aetherium\config.json:
//   tnt_timer_enabled, tnt_timer_max_distance, tnt_timer_progress_bar,
//   tnt_timer_distance_scaling, tnt_timer_precision
// ---------------------------------------------------------------------------

inline constexpr float kTntTimerMinDistance = 8.0f;  // blocks
inline constexpr float kTntTimerMaxDistance = 64.0f; // blocks
inline constexpr float kTntTimerDefaultDistance = 32.0f;

// Decimal precision selector values.
inline constexpr int kTntTimerPrecisionTwoDecimals = 0; // "3.45s"
inline constexpr int kTntTimerPrecisionOneDecimal = 1;  // "3.5s"
inline constexpr int kTntTimerPrecisionTicks = 2;       // "69t"
inline constexpr int kTntTimerPrecisionCount = 3;

// One rendered countdown pill, already projected to native screen coordinates.
struct TntTimerPill {
    float x = 0.0f;            // screen-space center x
    float y = 0.0f;            // screen-space center y
    float secondsLeft = 0.0f;  // max(0, fuseTicks / 20)
    float progress = 0.0f;     // fuseTicks / 80 clamped to [0, 1]
    float distance = 0.0f;     // blocks from the camera origin
};

// ---- Settings (thread-safe, persisted to JSON config) ----

bool IsTntTimerEnabled();
void SetTntTimerEnabled(bool enabled);

float GetTntTimerMaxDistance();
void SetTntTimerMaxDistance(float blocks);

bool IsTntTimerProgressBarEnabled();
void SetTntTimerProgressBarEnabled(bool enabled);

bool IsTntTimerDistanceScalingEnabled();
void SetTntTimerDistanceScalingEnabled(bool enabled);

int GetTntTimerPrecision();
void SetTntTimerPrecision(int precision);

// ---- Per-frame snapshot ----

// Rescans the entity list at most every 50 ms and re-projects the cached
// world positions through the live camera on every call. Call exactly once
// per rendered frame on the overlay thread, passing the current overlay size
// in pixels.
void UpdateTntTimerState(float displayWidth, float displayHeight);

// The pills to draw this frame (already projected; empty while disabled or
// out of world). Sorted far-to-near so nearer pills draw on top.
const std::vector<TntTimerPill>& GetTntTimerPills();

} // namespace aetherium::sdk
