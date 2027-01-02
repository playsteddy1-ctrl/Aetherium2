#pragma once

#include <cstdint>

// ---------------------------------------------------------------------------
// FPS Boost - Entity Culling + DX12 VSync Unlock for MCBE 26.71.
//
// Ported from Rizkygamers/leviboost (MIT License, 2026)
// https://github.com/Rizkygamers/leviboost
//
// Only the standalone culling logic is ported:
//   * Entity distance culling (16-192 blocks, default 64)
//   * Behind-camera dot-product culling
//   * Player protection (Actor::isPlayer equivalent)
//   * World-only pass guard (inventory paper dolls never culled)
//   * DX12 VSync unlock via IDXGISwapChain::Present / Present1 SyncInterval=0
//   * Optional FPS limiter (Unlimited or 60-360 FPS)
//
// LeviLauncher / Android ARM64 / EGL layer integration code is NOT used.
// Bedrock 26.71 Windows x64 / DirectX 12 integration is original Aetherium code.
// All game memory reads are fault protected with SEH (__try / __except).
//
// Settings persist in %LOCALAPPDATA%\Aetherium\config.json:
//   fps_boost_enabled, fps_boost_distance, fps_boost_cull_players,
//   fps_boost_cull_behind, fps_boost_unlock_vsync, fps_boost_fps_cap
// ---------------------------------------------------------------------------

namespace aetherium::sdk {

inline constexpr int kFpsBoostDistanceMin = 16;   // blocks
inline constexpr int kFpsBoostDistanceMax = 192;  // blocks
inline constexpr int kFpsBoostDistanceDefault = 64;

// ---- Settings (thread-safe, persisted to JSON config) ----

bool IsFpsBoostEnabled();
void SetFpsBoostEnabled(bool enabled);

int GetFpsBoostDistance();
void SetFpsBoostDistance(int blocks);

bool IsFpsBoostCullPlayers();
void SetFpsBoostCullPlayers(bool cullPlayers);

bool IsFpsBoostCullBehind();
void SetFpsBoostCullBehind(bool cullBehind);

bool IsFpsBoostUnlockVsync();
void SetFpsBoostUnlockVsync(bool unlock);

int GetFpsBoostFpsCap();   // 0 = unlimited, otherwise FPS target
void SetFpsBoostFpsCap(int fps);

// ---- Culling filter API (called from render hooks) ----

// True while LevelRenderer::render is running; culling is skipped otherwise.
void SetWorldRenderActive(bool active);
bool IsWorldRenderActive();

// Called once per rendered frame: reads the camera position + forward vector
// from LevelRendererPlayer / local player and updates culling state.
void UpdateFpsBoostState();

// True when the given actor should be culled this frame.
// Sets `behind` to true when culled due to behind-camera test.
// Safe to call with null actor; returns false.
bool ShouldCullActor(void* actor, bool& behind);

// Returns the last frame's stats for ClickGUI readout.
struct FpsBoostStats {
    std::uint64_t calls = 0;       // actor render calls this frame
    std::uint64_t rendered = 0;    // actors actually rendered
    std::uint64_t culled = 0;      // total culled
    std::uint64_t culledBehind = 0;// culled by behind-camera test
    int distanceCap = 0;
    bool enabled = false;
    bool cullPlayers = false;
};
FpsBoostStats GetFpsBoostStats();

// ---- VSync / FPS limiter API (called from Present/Present1 detours) ----

// Adjust the syncInterval passed to IDXGISwapChain::Present / Present1.
// Returns SyncInterval = 0 when VSync unlock is enabled; otherwise the caller's
// original syncInterval unchanged.
UINT AdjustSyncInterval(UINT syncInterval);

// Frame pacer for the optional FPS limiter. Call once per Present frame.
// Returns true when this frame should be skipped (present suppressed) to
// maintain the target FPS cap.
bool FpsPacerShouldPresent();

// Resets the FPS pacer (e.g. on world switch or config change).
void FpsPacerReset();

// Render hook installation (called from hooks.cpp Install()).
void InstallFpsBoostRenderHooks();

// Query whether the render hooks are currently active.
bool AreFpsBoostRenderHooksInstalled();

} // namespace aetherium::sdk
