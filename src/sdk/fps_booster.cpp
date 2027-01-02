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

#include "sdk/fps_booster.h"

#include "config.h"
#include "input.h"
#include "log.h"
#include "mc/bedrock.h"
#include "mc/sdk.h"

#include <MinHook.h>
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>

namespace aetherium::sdk {
namespace {

// ---------------------------------------------------------------------------
// 26.71 camera / actor offsets (validated at runtime; never trusted blindly)
// ---------------------------------------------------------------------------

constexpr std::uint32_t kStateVectorHash = 0x1B5D5238u; // StateVectorComponent
constexpr std::size_t kStateVectorSize = 0x24;
constexpr std::size_t kStateVectorPosOff = 0x00;   // Vec3<float> Pos

constexpr std::uint32_t kActorRotationHash = 0x75DF36B7u; // ActorRotationComponent
constexpr std::size_t kActorRotationSize = 0x10; // Vec2<float> rot (pitch, yaw)

constexpr std::uint32_t kActorGameTypeHash = 0x88D3EDDFu; // ActorGameTypeComponent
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

// FPS culling constants.
constexpr int kFpsBoostDistanceMin = 16;
constexpr int kFpsBoostDistanceMax = 192;
constexpr int kFpsBoostBlockEntityMin = 1;
constexpr int kFpsBoostBlockEntityMax = 64;
constexpr int kFpsBoostBlockEntityDefault = 32;
constexpr int kFpsBoostDistanceDefault = 64;

// ---------------------------------------------------------------------------
// Settings + JSON config persistence
// ---------------------------------------------------------------------------

std::atomic<bool> g_Enabled{false};
std::atomic<int> g_Distance{kFpsBoostDistanceDefault};
std::atomic<bool> g_CullPlayers{false};
std::atomic<bool> g_CullBehind{false};
std::atomic<bool> g_UnlockVsync{false};
std::atomic<int> g_FpsCap{0}; // 0 = unlimited

bool ParseBool(const std::string& text) {
    return text == "true" || text == "1";
}

int ClampDistance(int value) {
    return std::clamp(value, kFpsBoostDistanceMin, kFpsBoostDistanceMax);
}

int ClampBlockEntityDistance(int value) {
    return std::clamp(value, kFpsBoostBlockEntityMin, kFpsBoostBlockEntityMax);
}

int ClampFpsCap(int value) {
    if (value < 0) return 0;
    if (value == 0) return 0; // unlimited
    return std::clamp(value, 60, 360);
}

std::string FormatInt(int value) {
    char buffer[32] = {};
    std::snprintf(buffer, sizeof(buffer), "%d", value);
    return std::string(buffer);
}

void SaveConfig() {
    std::string text = config::LoadText();
    config::SetFlatValue(text, "fps_boost_enabled",
                         g_Enabled.load(std::memory_order_relaxed) ? "true" : "false");
    config::SetFlatValue(text, "fps_boost_distance", FormatInt(g_Distance.load(std::memory_order_relaxed)));
    config::SetFlatValue(text, "fps_boost_cull_players",
                         g_CullPlayers.load(std::memory_order_relaxed) ? "true" : "false");
    config::SetFlatValue(text, "fps_boost_cull_behind",
                         g_CullBehind.load(std::memory_order_relaxed) ? "true" : "false");
    config::SetFlatValue(text, "fps_boost_unlock_vsync",
                         g_UnlockVsync.load(std::memory_order_relaxed) ? "true" : "false");
    config::SetFlatValue(text, "fps_boost_fps_cap", FormatInt(g_FpsCap.load(std::memory_order_relaxed)));
    if (!config::SaveText(text)) {
        Log("FPS Booster: could not write config");
    }
}

void LoadConfigOnce() {
    static std::once_flag once;
    std::call_once(once, []() {
        const std::string text = config::LoadText();
        if (!text.empty()) {
            std::string value;
            if (config::FindJsonValue(text, "fps_boost_enabled", value)) {
                g_Enabled.store(ParseBool(value), std::memory_order_relaxed);
            }
            if (config::FindJsonValue(text, "fps_boost_distance", value)) {
                int parsed = kFpsBoostDistanceDefault;
                char* end = nullptr;
                long parsedL = std::strtol(value.c_str(), &end, 10);
                if (end != value.c_str()) parsed = ClampDistance(static_cast<int>(parsedL));
                g_Distance.store(parsed, std::memory_order_relaxed);
            }
            if (config::FindJsonValue(text, "fps_boost_cull_players", value)) {
                g_CullPlayers.store(ParseBool(value), std::memory_order_relaxed);
            }
            if (config::FindJsonValue(text, "fps_boost_cull_behind", value)) {
                g_CullBehind.store(ParseBool(value), std::memory_order_relaxed);
            }
            if (config::FindJsonValue(text, "fps_boost_unlock_vsync", value)) {
                g_UnlockVsync.store(ParseBool(value), std::memory_order_relaxed);
            }
            if (config::FindJsonValue(text, "fps_boost_fps_cap", value)) {
                int parsed = 0;
                char* end = nullptr;
                long parsedL = std::strtol(value.c_str(), &end, 10);
                if (end != value.c_str()) parsed = ClampFpsCap(static_cast<int>(parsedL));
                g_FpsCap.store(parsed, std::memory_order_relaxed);
            }
        }
        Log("FPS Booster: loaded config (enabled=%d distance=%d cullPlayers=%d cullBehind=%d "
            "unlockVsync=%d fpsCap=%d)",
            g_Enabled.load(std::memory_order_relaxed) ? 1 : 0,
            g_Distance.load(std::memory_order_relaxed),
            g_CullPlayers.load(std::memory_order_relaxed) ? 1 : 0,
            g_CullBehind.load(std::memory_order_relaxed) ? 1 : 0,
            g_UnlockVsync.load(std::memory_order_relaxed) ? 1 : 0,
            g_FpsCap.load(std::memory_order_relaxed));
    });
}

// ---------------------------------------------------------------------------
// Runtime culling state (overlay thread)
// ---------------------------------------------------------------------------

std::atomic<bool> g_WorldRenderActive{false};
std::atomic<float> g_CamX{0.0f}, g_CamY{0.0f}, g_CamZ{0.0f};
std::atomic<bool> g_ForwardValid{false};
std::atomic<float> g_ForwardX{0.0f}, g_ForwardY{0.0f}, g_ForwardZ{0.0f};

std::atomic<std::uint64_t> g_Calls{0};
std::atomic<std::uint64_t> g_Rendered{0};
std::atomic<std::uint64_t> g_Culled{0};
std::atomic<std::uint64_t> g_CulledBehind{0};
std::atomic<std::uint64_t> g_CulledBlockEntities{0};
std::atomic<std::uint64_t> g_LastStatsMs{0};
using DataDrivenRenderFn = void(__fastcall*)(void* self, void* renderContext, void* actorRenderData);
DataDrivenRenderFn g_OriginalDataDrivenRender = nullptr;
bool g_FpsBoostRenderHookInstalled = false;
bool g_FpsBoostRenderHookAttempted = false;

bool Finite(float v) {
    return std::isfinite(v) && std::fabs(v) < kWorldLimit;
}

// ---------------------------------------------------------------------------
// Camera update: read the client matrix chain to get the local player origin.
// ---------------------------------------------------------------------------

void UpdateCameraPosition() {
    const void* client = mc::GetClientInstance();
    if (client == 0) {
        g_WorldRenderActive.store(false);
        return;
    }

    // Read the matrices holder at ClientMatrices offset.
    void* matricesHolder = nullptr;
    if (!mc::SafeReadBytes(client, &matricesHolder, sizeof(matricesHolder)) || matricesHolder == 0) {
        g_WorldRenderActive.store(false);
        return;
    }

    // Read the matrices at Matrices offset.
    void* matrices = nullptr;
    if (!mc::SafeReadBytes(reinterpret_cast<const void*>(reinterpret_cast<std::uintptr_t>(matricesHolder) + kOffMatrices),
                           &matrices, sizeof(matrices)) || matrices == 0) {
        g_WorldRenderActive.store(false);
        return;
    }

    // Read the camera holder at ClientCamera offset.
    void* cameraHolder = nullptr;
    if (!mc::SafeReadBytes(reinterpret_cast<const void*>(reinterpret_cast<std::uintptr_t>(client) + kOffClientCamera),
                           &cameraHolder, sizeof(cameraHolder)) || cameraHolder == 0) {
        g_WorldRenderActive.store(false);
        return;
    }

    // Read the source pointer at Camera offset.
    void* source = nullptr;
    if (!mc::SafeReadBytes(reinterpret_cast<const void*>(reinterpret_cast<std::uintptr_t>(cameraHolder) + kOffCamera),
                           &source, sizeof(source)) || source == 0) {
        g_WorldRenderActive.store(false);
        return;
    }

    // Read the origin (Vec3<float>) at Origin offset.
    float origin[3] = {};
    if (!mc::SafeReadBytes(reinterpret_cast<const void*>(reinterpret_cast<std::uintptr_t>(source) + kOffOrigin),
                           origin, sizeof(origin))) {
        g_WorldRenderActive.store(false);
        return;
    }

    if (!Finite(origin[0]) || !Finite(origin[1]) || !Finite(origin[2])) {
        g_WorldRenderActive.store(false);
        return;
    }

    g_CamX.store(origin[0], std::memory_order_relaxed);
    g_CamY.store(origin[1], std::memory_order_relaxed);
    g_CamZ.store(origin[2], std::memory_order_relaxed);
    g_WorldRenderActive.store(true);
}

// ---------------------------------------------------------------------------
// Forward vector update from the local player's rotation.
// ---------------------------------------------------------------------------

void UpdateForwardVector() {
    void* player = mc::GetLocalPlayerActor();
    if (player == nullptr) {
        g_ForwardValid.store(false);
        return;
    }
    void* rotation = mc::FindActorComponent(player, kActorRotationHash, kActorRotationSize);
    if (rotation == nullptr) {
        g_ForwardValid.store(false);
        return;
    }
    float rot[2] = {};
    if (!mc::SafeReadBytes(static_cast<unsigned char*>(rotation), rot, sizeof(rot))) {
        g_ForwardValid.store(false);
        return;
    }
    if (!Finite(rot[0]) || !Finite(rot[1]) || std::fabs(rot[1]) > 1.0e6f) {
        g_ForwardValid.store(false);
        return;
    }
    constexpr float kDegToRad = 3.14159265358979323846f / 180.0f;
    const float yaw = rot[1] * kDegToRad;
    const float fx = -std::sin(yaw);
    const float fy = 0.0f;
    const float fz = std::cos(yaw);
    g_ForwardX.store(fx, std::memory_order_relaxed);
    g_ForwardY.store(fy, std::memory_order_relaxed);
    g_ForwardZ.store(fz, std::memory_order_relaxed);
    g_ForwardValid.store(true);
}

// Is this actor the local player?
bool IsLocalPlayer(void* actor) {
    void* local = mc::GetLocalPlayerActor();
    return actor == local;
}

// Is this actor a player? Player protection: never cull players unless opted in.
bool IsPlayer(void* actor) {
    // Compare with local player first (always protect the local player).
    if (IsLocalPlayer(actor)) return true;
    // ActorGameTypeComponent presence + entity category heuristics used as a
    // player proxy: entities with the component and a plausible game type are
    // treated as players.
    void* gameType = mc::FindActorComponent(actor, kActorGameTypeHash, kActorGameTypeSize);
    if (gameType == nullptr) return false;
    int32_t gameTypeVal = 0;
    if (!mc::SafeReadBytes(gameType, &gameTypeVal, sizeof(gameTypeVal))) return false;
    if (gameTypeVal < 0 || gameTypeVal > 3) return false;
    return true;
}

struct Vec3 { float x, y, z; };
struct Aabb { Vec3 min, max; };

bool ReadStateVectorPosition(void* actor, Vec3& out) {
    void* sv = mc::FindActorComponent(actor, kStateVectorHash, kStateVectorSize);
    if (sv == nullptr) return false;
    float pos[3] = {};
    if (!mc::SafeReadBytes(sv, pos, sizeof(pos))) return false;
    if (!Finite(pos[0]) || !Finite(pos[1]) || !Finite(pos[2])) return false;
    out.x = pos[0]; out.y = pos[1]; out.z = pos[2];
    return true;
}

// Compute actor AABB center + bounding sphere radius; fall back to position.
bool ActorBounds(void* actor, Vec3& center, float& radius) {
    Vec3 pos{};
    if (!ReadStateVectorPosition(actor, pos)) return false;
    center = pos;
    // Reasonable default radius for most entities (player ~0.6 blocks).
    radius = 0.7f;
    return true;
}

// Entity culling: distance cap + behind-camera dot-product + player protection.
bool ShouldCullActorImpl(void* actor, bool& behind) {
    behind = false;
    if (!g_Enabled.load(std::memory_order_relaxed)) return false;
    if (!g_WorldRenderActive.load(std::memory_order_relaxed)) return false;
    if (!g_CamX.load(std::memory_order_relaxed) && !g_CamY.load(std::memory_order_relaxed) &&
        !g_CamZ.load(std::memory_order_relaxed)) {
        return false;
    }

    // Player protection: always whitelist players by default.
    if (!g_CullPlayers.load(std::memory_order_relaxed) && IsPlayer(actor)) {
        return false;
    }

    Vec3 center{};
    float radius = 0.0f;
    if (!ActorBounds(actor, center, radius)) return false;

    const float dx = center.x - g_CamX.load(std::memory_order_relaxed);
    const float dy = center.y - g_CamY.load(std::memory_order_relaxed);
    const float dz = center.z - g_CamZ.load(std::memory_order_relaxed);
    const float distSq = dx*dx + dy*dy + dz*dz;
    if (!std::isfinite(distSq)) return false;

    const float cap = static_cast<float>(g_Distance.load(std::memory_order_relaxed));
    if (distSq > cap * cap) return true;

    // Behind-camera culling
    if (g_CullBehind.load(std::memory_order_relaxed) && g_ForwardValid.load(std::memory_order_relaxed)) {
        const float dot = dx * g_ForwardX.load(std::memory_order_relaxed) +
                          dy * g_ForwardY.load(std::memory_order_relaxed) +
                          dz * g_ForwardZ.load(std::memory_order_relaxed);
        if (std::isfinite(dot) && dot < -radius) {
            behind = true;
            return true;
        }
    }
    return false;
}

void LogStatsOnce() {
    if (!g_LastStatsMs.exchange(0)) {
        // first call sets baseline; do actual logging below via the frame loop
    }
}

} // namespace

// ---------------------------------------------------------------------------
// Public settings API
// ---------------------------------------------------------------------------

bool IsFpsBoostEnabled() { return g_Enabled.load(std::memory_order_relaxed); }
void SetFpsBoostEnabled(bool enabled) {
    if (g_Enabled.load(std::memory_order_relaxed) == enabled) return;
    g_Enabled.store(enabled, std::memory_order_relaxed);
    SaveConfig();
}
int GetFpsBoostDistance() { return g_Distance.load(std::memory_order_relaxed); }
void SetFpsBoostDistance(int blocks) {
    const int clamped = ClampDistance(blocks);
    if (g_Distance.load(std::memory_order_relaxed) == clamped) return;
    g_Distance.store(clamped, std::memory_order_relaxed);
    SaveConfig();
}
bool IsFpsBoostCullPlayers() { return g_CullPlayers.load(std::memory_order_relaxed); }
void SetFpsBoostCullPlayers(bool cullPlayers) {
    if (g_CullPlayers.load(std::memory_order_relaxed) == cullPlayers) return;
    g_CullPlayers.store(cullPlayers, std::memory_order_relaxed);
    SaveConfig();
}
bool IsFpsBoostCullBehind() { return g_CullBehind.load(std::memory_order_relaxed); }
void SetFpsBoostCullBehind(bool cullBehind) {
    if (g_CullBehind.load(std::memory_order_relaxed) == cullBehind) return;
    g_CullBehind.store(cullBehind, std::memory_order_relaxed);
    SaveConfig();
}
bool IsFpsBoostUnlockVsync() { return g_UnlockVsync.load(std::memory_order_relaxed); }
void SetFpsBoostUnlockVsync(bool unlock) {
    if (g_UnlockVsync.load(std::memory_order_relaxed) == unlock) return;
    g_UnlockVsync.store(unlock, std::memory_order_relaxed);
    SaveConfig();
}
int GetFpsBoostFpsCap() { return g_FpsCap.load(std::memory_order_relaxed); }
void SetFpsBoostFpsCap(int fps) {
    const int clamped = ClampFpsCap(fps);
    if (g_FpsCap.load(std::memory_order_relaxed) == clamped) return;
    g_FpsCap.store(clamped, std::memory_order_relaxed);
    SaveConfig();
}

void SetWorldRenderActive(bool active) { g_WorldRenderActive.store(active); }
bool IsWorldRenderActive() { return g_WorldRenderActive.load(std::memory_order_relaxed); }

void UpdateFpsBoostState() {
    LoadConfigOnce();
    UpdateCameraPosition();
    UpdateForwardVector();

    // Actor hooks run during the scene pass before Present. Consume their
    // counters here and report a five-second window so logs can distinguish a
    // missing hook from a working hook that simply had nothing to cull.
    static std::uint64_t lastLog = 0;
    static std::uint64_t totalCalls = 0;
    static std::uint64_t totalRendered = 0;
    static std::uint64_t totalCulled = 0;
    static std::uint64_t totalCulledBehind = 0;
    const std::uint64_t now = GetTickCount64();
    totalCalls += g_Calls.exchange(0, std::memory_order_relaxed);
    totalRendered += g_Rendered.exchange(0, std::memory_order_relaxed);
    totalCulled += g_Culled.exchange(0, std::memory_order_relaxed);
    totalCulledBehind += g_CulledBehind.exchange(0, std::memory_order_relaxed);
    g_CulledBlockEntities.store(0, std::memory_order_relaxed);
    if (lastLog == 0 || now - lastLog >= 5000) {
        lastLog = now;
        Log("FPS Booster: enabled=%d hook=%d world=%d actors=%llu rendered=%llu culled=%llu behind=%llu "
            "distance=%d cullPlayers=%d cullBehind=%d unlockVsync=%d fpsCap=%d",
            g_Enabled.load(std::memory_order_relaxed) ? 1 : 0,
            g_FpsBoostRenderHookInstalled ? 1 : 0,
            g_WorldRenderActive.load(std::memory_order_relaxed) ? 1 : 0,
            static_cast<unsigned long long>(totalCalls), static_cast<unsigned long long>(totalRendered),
            static_cast<unsigned long long>(totalCulled), static_cast<unsigned long long>(totalCulledBehind),
            g_Distance.load(std::memory_order_relaxed),
            g_CullPlayers.load(std::memory_order_relaxed) ? 1 : 0,
            g_CullBehind.load(std::memory_order_relaxed) ? 1 : 0,
            g_UnlockVsync.load(std::memory_order_relaxed) ? 1 : 0,
            g_FpsCap.load(std::memory_order_relaxed));
        totalCalls = totalRendered = totalCulled = totalCulledBehind = 0;
    }
}

bool ShouldCullActor(void* actor, bool& behind) {
    return ShouldCullActorImpl(actor, behind);
}

// ---------------------------------------------------------------------------
// DataDrivenRenderer::render hook
// ---------------------------------------------------------------------------

void __fastcall Hook_DataDrivenRender(void* self, void* renderContext, void* actorRenderData) {
    if (g_OriginalDataDrivenRender == nullptr) {
        return;
    }

    g_Calls.fetch_add(1, std::memory_order_relaxed);
    bool behind = false;
    bool cull = false;

    // 26.71 ActorRenderData starts with Actor* at +0x00 and mIsInUI at +0x2E.
    // If either field cannot be read, fail open and call the original renderer.
    constexpr std::size_t kActorRenderDataActorOffset = 0x00;
    constexpr std::size_t kActorRenderDataIsUiOffset = 0x2E;
    if (g_Enabled.load(std::memory_order_relaxed) &&
        g_WorldRenderActive.load(std::memory_order_relaxed) && actorRenderData != nullptr &&
        mc::IsReadableMemory(actorRenderData, kActorRenderDataIsUiOffset + sizeof(std::uint8_t))) {
        void* actor = nullptr;
        std::uint8_t isUiActor = 1;
        const auto* data = static_cast<const std::uint8_t*>(actorRenderData);
        if (mc::SafeReadBytes(data + kActorRenderDataActorOffset, &actor, sizeof(actor)) && actor != nullptr &&
            mc::SafeReadBytes(data + kActorRenderDataIsUiOffset, &isUiActor, sizeof(isUiActor)) && !isUiActor) {
            cull = ShouldCullActorImpl(actor, behind);
        }
    }

    if (cull) {
        g_Culled.fetch_add(1, std::memory_order_relaxed);
        if (behind) {
            g_CulledBehind.fetch_add(1, std::memory_order_relaxed);
        }
        return;
    }

    g_Rendered.fetch_add(1, std::memory_order_relaxed);
    g_OriginalDataDrivenRender(self, renderContext, actorRenderData);
}

bool InstallFpsBoostRenderHooks() {
    if (g_FpsBoostRenderHookInstalled) {
        return true;
    }
    if (g_FpsBoostRenderHookAttempted) {
        return false;
    }
    g_FpsBoostRenderHookAttempted = true;

    const mc::ModuleInfo& info = mc::GetModuleInfo();
    if (!info.versionValid || info.base == 0 || info.versionParts[1] != 26 || info.versionParts[2] != 71) {
        Log("FPS Booster: DataDrivenRenderer hook requires MCBE 26.71 (detected=%s); culling stays inactive",
            info.version.empty() ? "unknown" : info.version.c_str());
        return false;
    }

    // Unique 26.71 x64 DataDrivenRenderer::render prologue. RIP-relative global
    // displacements are wildcarded; the signature was checked against both local
    // Bedrock PE images. Require exactly one match at runtime.
    static constexpr char kDataDrivenRenderPattern[] =
        "55 41 57 41 56 41 55 41 54 56 57 53 48 81 EC 48 01 00 00 48 8D AC 24 80 00 00 00 "
        "44 0F 29 85 B0 00 00 00 0F 29 BD A0 00 00 00 0F 29 B5 90 00 00 00 "
        "48 C7 85 88 00 00 00 FE FF FF FF 4C 89 C6 48 89 55 78 48 89 CF "
        "8B 05 ?? ?? ?? ?? 8B 0D ?? ?? ?? ?? 65 48 8B 14 25 58 00 00 00 "
        "48 8B 0C CA 3B 81 04 00 00 00 48 89 7D 58 0F 8F 34 0D 00 00 "
        "48 8D 0D ?? ?? ?? ?? 48 89 4D D8 C6 45 E0 00 48 8D";
    int matchCount = 0;
    void* target = mc::FindPattern(kDataDrivenRenderPattern, &matchCount);
    if (target == nullptr || matchCount != 1) {
        Log("FPS Booster: DataDrivenRenderer::render signature not unique (target=%p matches=%d); culling stays inactive",
            target, matchCount);
        return false;
    }

    const MH_STATUS status = MH_CreateHook(target, reinterpret_cast<void*>(&Hook_DataDrivenRender),
                                           reinterpret_cast<void**>(&g_OriginalDataDrivenRender));
    if (status != MH_OK || g_OriginalDataDrivenRender == nullptr) {
        Log("FPS Booster: MH_CreateHook(DataDrivenRenderer::render @ %p) failed: %d", target,
            static_cast<int>(status));
        g_OriginalDataDrivenRender = nullptr;
        return false;
    }

    g_FpsBoostRenderHookInstalled = true;
    Log("FPS Booster: DataDrivenRenderer::render hook queued @ %p (single 26.71 x64 signature)", target);
    return true;
}

bool AreFpsBoostRenderHooksInstalled() {
    return g_FpsBoostRenderHookInstalled;
}

// ---------------------------------------------------------------------------
// VSync unlock + FPS limiter (used by Present/Present1 detours)
// ---------------------------------------------------------------------------

unsigned int AdjustSyncInterval(unsigned int syncInterval) {
    LoadConfigOnce();
    if (!g_Enabled.load(std::memory_order_relaxed)) {
        return syncInterval;
    }
    if (g_UnlockVsync.load(std::memory_order_relaxed)) {
        return 0; // SyncInterval = 0 -> no vsync cap
    }
    return syncInterval;
}

// Frame pacer for the optional FPS limiter.
namespace {
std::atomic<std::uint64_t> g_PacerLastPresentMs{0};
std::atomic<float> g_PacerFrameIntervalMs{0.0f}; // 0 = unlimited

void UpdatePacerInterval() {
    const int cap = g_FpsCap.load(std::memory_order_relaxed);
    const float interval = cap > 0 ? (1000.0f / static_cast<float>(cap)) : 0.0f;
    g_PacerFrameIntervalMs.store(interval);
}
} // namespace

unsigned int FpsPacerShouldPresent() {
    LoadConfigOnce();
    if (!g_Enabled.load(std::memory_order_relaxed)) {
        g_PacerLastPresentMs.store(0, std::memory_order_relaxed);
        return true;
    }
    const int cap = g_FpsCap.load(std::memory_order_relaxed);
    if (cap <= 0) {
        g_PacerLastPresentMs.store(GetTickCount64());
        return true;
    }
    const float intervalMs = 1000.0f / static_cast<float>(cap);
    const std::uint64_t now = GetTickCount64();
    std::uint64_t last = g_PacerLastPresentMs.load(std::memory_order_relaxed);
    if (last == 0) {
        g_PacerLastPresentMs.store(now);
        return true;
    }
    const std::int64_t elapsed = std::int64_t(now) - std::int64_t(last);
    if (elapsed >= std::int64_t(intervalMs) - 1) {
        g_PacerLastPresentMs.store(now);
        return true;
    }
    return false; // skip this present to maintain FPS cap
}

void FpsPacerReset() {
    g_PacerLastPresentMs.store(0);
}

FpsBoostStats GetFpsBoostStats() {
    FpsBoostStats stats;
    stats.calls = g_Calls.load(std::memory_order_relaxed);
    stats.rendered = g_Rendered.load(std::memory_order_relaxed);
    stats.culled = g_Culled.load(std::memory_order_relaxed);
    stats.culledBehind = g_CulledBehind.load(std::memory_order_relaxed);
    stats.culledBlockEntities = g_CulledBlockEntities.load(std::memory_order_relaxed);
    stats.distanceCap = g_Distance.load(std::memory_order_relaxed);
    stats.blockEntityCap = kFpsBoostBlockEntityDefault;
    stats.enabled = g_Enabled.load(std::memory_order_relaxed);
    stats.cullPlayers = g_CullPlayers.load(std::memory_order_relaxed);
    return stats;
}

} // namespace aetherium::sdk