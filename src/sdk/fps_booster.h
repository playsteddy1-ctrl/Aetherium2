// FPS Booster - Entity Culling + VSync Unlock for MCBE 26.71
// Windows x64 DirectX 12 integration
// Ported from concepts: Rizkygamers/leviboost (MIT License)
// https://github.com/Rizkygamers/leviboost
//
// The 26.71 DataDrivenRenderer hook provides:
//   * Entity distance culling (16-192 blocks, default 64)
//   * Behind-camera dot-product culling
//   * Player protection (Actor::isPlayer equivalent)
//   * UI-rendered actor guard (inventory paper dolls are never culled)
//   * DX12 VSync unlock via IDXGISwapChain::Present1 SyncInterval=0
//   * Optional FPS limiter (Unlimited or 60-360 FPS)
//
// All game memory reads are fault protected with SEH (__try / __except).
// Signature resolution verified against Minecraft Bedrock 26.71 local binary.
//
// Settings persist in %LOCALAPPDATA%\Aetherium\config.json:
//   fps_boost_enabled, fps_boost_distance, fps_boost_cull_players,
//   fps_boost_cull_behind, fps_boost_unlock_vsync, fps_boost_fps_cap
// ---------------------------------------------------------------------------

#pragma once

#include <cstdint>

namespace aetherium::sdk {

struct FpsBoostStats {
    std::uint64_t calls{0};
    std::uint64_t rendered{0};
    std::uint64_t culled{0};
    std::uint64_t culledBehind{0};
    std::uint64_t culledBlockEntities{0};
    int distanceCap{64};
    int blockEntityCap{32};
    bool enabled{false};
    bool cullPlayers{false};
};

// Public settings API.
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
int GetFpsBoostFpsCap();
void SetFpsBoostFpsCap(int fps);

// Render / world state.
void SetWorldRenderActive(bool active);
bool IsWorldRenderActive();
void UpdateFpsBoostState();

// Statistics.
FpsBoostStats GetFpsBoostStats();

// Queues the version-checked 26.71 DataDrivenRenderer::render detour before
// MH_EnableHook(MH_ALL_HOOKS). Returns false when the signature is absent or
// ambiguous; the game renderer is left untouched in that case.
bool InstallFpsBoostRenderHooks();
bool AreFpsBoostRenderHooksInstalled();

// Culling decision. Returns true if the actor should be culled and sets
// behind=true when the actor is behind the camera.
bool ShouldCullActor(void* actor, bool& behind);

// VSync unlock + FPS limiter entry points used by Present/Present1 detours.
unsigned int FpsPacerShouldPresent();
void FpsPacerReset();
unsigned int AdjustSyncInterval(unsigned int syncInterval);

} // namespace aetherium::sdk
