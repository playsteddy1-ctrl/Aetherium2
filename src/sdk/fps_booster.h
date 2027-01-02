// FPS Booster - Entity Culling + VSync Unlock for MCBE 26.71
// Windows x64 DirectX 12 integration
// Ported from concepts: Rizkygamers/leviboost (MIT License)
// https://github.com/Rizkygamers/leviboost
//

// Only the standalone culling logic is included:
//   * Entity distance culling (16-192 blocks, default 64)
//   * Behind-camera dot-product culling
//   * Player protection (Actor::isPlayer equivalent)
//   * Block-entity distance culling (chests, signs, banners, shulkers)
//   * World-only pass guard (inventory paper dolls never culled)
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
#include <atomic>
#include <array>
#include <string>

namespace aetherium::sdk {

// ---------------------------------------------------------------------------
// Runtime culling state (overlay thread)
// ---------------------------------------------------------------------------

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

// Camera/actor offsets – validated at runtime; never trusted blindly.

constexpr std::uint32_t kStateVectorHash = 0x1B5D5238u;
constexpr std::size_t kStateVectorSize = 0x24;
constexpr std::size_t kStateVectorPosOff = 0x00;   // Vec3<float> Pos

constexpr std::uint32_t kActorRotationHash = 0x75DF36B7u;
constexpr std::size_t kActorRotationSize = 0x10; // Vec2<float> rot (pitch, yaw)

constexpr std::uint32_t kActorGameTypeHash = 0x88D3EDDFu;
constexpr std::size_t kActorGameTypeSize = 4; // int32 game type

// Camera chain (from block_outlines.cpp equivalent).
constexpr std::uintptr_t kOffClientMatrices = 0x1D0;
constexpr std::uintptr_t kOffMatrices = 0x1680;
constexpr std::uintptr_t kOffView = 0x3C0;
constexpr std::uintptr_t kOffProjection = 0x440;
constexpr std::uintptr_t kOffClientCamera = 0x1F0;
constexpr std::uintptr_t kOffCamera = 0x488;
constexpr std::uintptr_t kOffOrigin = 0x660;

constexpr float kWorldLimit = 30000000.0f;

// ---------------------------------------------------------------------------
// Settings + JSON config persistence
// ---------------------------------------------------------------------------

extern std::atomic<bool> g_Enabled;
extern std::atomic<int> g_Distance;
extern std::atomic<bool> g_CullPlayers;
extern std::atomic<bool> g_CullBehind;
extern std::atomic<bool> g_UnlockVsync;
extern std::atomic<int> g_FpsCap;

// Config helpers.
bool ParseBool(const std::string& text);
int ClampDistance(int value);
int ClampBlockEntityDistance(int value);
int ClampFpsCap(int value);
std::string FormatInt(int value);

// Config persistence.
void SaveConfig();
void LoadConfigOnce();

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

// State updates (camera + forward + config reload) – called from the per-frame loop.
void UpdateFpsBoostState();

// Statistics.
FpsBoostStats GetFpsBoostStats();

// ---------------------------------------------------------------------------
// Render hook entry points (declared; definitions in fps_booster.cpp)
// ---------------------------------------------------------------------------

void __fastcall Hook_RenderLevel(void* levelRenderer, void* screenContext, void* view);
void __fastcall Hook_ActorRender(void* self, void* renderContext, void* actor,
                                  void* position, void* rotation, void* extra, int flag);

// ---------------------------------------------------------------------------
// Culling decision (actor-level).
// Returns true if the actor should be culled, and sets behind=true if it's
// behind the camera view frustum.
bool ShouldCullActor(void* actor, bool& behind);

// ---------------------------------------------------------------------------
// VSync unlock + FPS limiter definitions (in fps_booster.cpp)
// ---------------------------------------------------------------------------

unsigned int FpsPacerShouldPresent();
void FpsPacerReset();
unsigned int AdjustSyncInterval(unsigned int syncInterval);

} // namespace aetherium::sdk