// FPS Boost - Highly customizable Performance Booster for MCBE 26.71
// DirectX 12 MinHook + Dear ImGui integration
// Author: Aetherium Project
// LLLayerRidge LGPL-3.0 attribution preserved below
// ---------------------------------------------------------------------------

#pragma once

#include "mc/module.h"

#include <cstdint>
#include <string>
#include <vector>

namespace aetherium::sdk {

// ---------------------------------------------------------------------------
// FPSBoostConfig - All customizable parameters with sensible defaults
// ---------------------------------------------------------------------------

struct FPSBoostConfig {
    // --- Performance Presets ---
    enum class Preset { Competitive, Balanced, Ultra, Potato, Custom };
    Preset currentPreset{Preset::Balanced};
    bool presetLocked{false}; // become Custom when user manually tweaks

    // --- Entity & Block Entity Culling ---
    struct EntityCulling {
        bool enabled{true};

        // Dropped Items & XP Orbs
        bool cullDroppedItems{true};
        int droppedItemsDistance{48};

        // Passive Mobs
        bool cullPassiveMobs{true};
        int passiveMobsDistance{96};

        // Hostile Mobs
        bool cullHostileMobs{true};
        int hostileMobsDistance{96};

        // Armor Stands
        bool cullArmorStands{true};
        int armorStandsDistance{64};

        // Boats
        bool cullBoats{true};
        int boatsDistance{64};

        // Minecarts
        bool cullMinecarts{true};
        int minecartsDistance{64};

        // PvP Whitelist - never cull these
        struct PvPWhitelist {
            bool players{false};
            bool projectiles{false};
            bool endCrystals{false};
            bool tnt{false};
        } pvpWhitelist;

        // Per-entity distance caps (overrides defaults when > 0)
        int customPlayerDistance{0};
        int customProjectileDistance{0};
        int customEndCrystalDistance{0};
        int customTNTDistance{0};
    } entityCulling;

    // --- Particle & Weather Throttling ---
    struct ParticleThrottle {
        bool enabled{true};
        int maxActiveParticles{500}; // 0 = unlimited

        // Individual particle group toggles
        struct Groups {
            bool blockBreak{true};
            bool explosionSmoke{true};
            bool rain{true};
            bool thunder{true};
            bool ambient{true};
            bool torch{true};
            bool crit{true};
            bool flame{true};
            bool love{true};
            bool heart{true};
            bool summoning{true};
            bool splash{true};
            bool statusEffect{true};
            bool note{true};
            bool firework{true};
        } groups;

        // Max particles per group (0 = use global max)
        int maxBlockBreak{200};
        int maxExplosionSmoke{200};
        int maxRain{500};
        int maxThunder{300};
        int maxAmbient{300};
        int maxTorch{300};
        int maxCrit{300};
        int maxFlame{100};
        int maxLove{50};
        int maxHeart{50};
        int maxSummoning{50};
        int maxSplash{100};
        int maxStatusEffect{100};
        int maxNote{100};
        int maxFirework{100};
    } particleThrottle;

    // --- Chunk & Mesh Update Budgeting ---
    struct ChunkBudgeting {
        bool enabled{true};
        int maxChunkUpdatesPerFrame{8}; // 1-32, higher = more chunks but less CPU
        bool throttleDistantWhenMovingFast{true};
        float movingFastThreshold{30.0f}; // blocks/sec - above this, throttle distant chunks
    } chunkBudgeting;

    // --- Engine Render Option Overrides ---
    struct EngineOverrides {
        bool forceDisableVsync{false};
        bool lowLatencySwapChain{true};       // SetMaximumFrameLatency(1)
        bool disableEntityShadows{true};
        bool disableSmoothLighting{false};
        bool disableCloudsAndSkybox{false};
        bool disableFancyLeaves{true};
        bool disableTranslucentWater{true};
    } engineOverrides;

    // --- Unfocused / Background FPS Limiter ---
    struct BackgroundLimiter {
        bool enabled{false};
        int unfocusedFpsCap{30}; // 5-60 FPS, 0 = unlimited even when unfocused
    } backgroundLimiter;

    // --- JSON Serialization ---
    // Converts config to nlohmann::json (caller links json dependency)
    // nlohmann::json toJson() const;
    // static FPSBoostConfig fromJson(const nlohmann::json& j);
};

// ---------------------------------------------------------------------------
// FPSBoostModule - Module subclass with onRenderImGui, saveConfig, loadConfig
// ---------------------------------------------------------------------------

class FPSBoostModule : public aetherium::mc::Module {
public:
    FPSBoostModule();

    // Module lifecycle
    void OnEnable() override;
    void OnDisable() override;
    void OnTick() override;
    void OnRenderImGui() override;

    // Config persistence
    void saveConfig(nlohmann::json& j) const;
    void loadConfig(const nlohmann::json& j);

    // --- Performance Presets ---
    void ApplyPreset(FPSBoostConfig::Preset preset);
    FPSBoostConfig::Preset GetCurrentPreset() const { return config.currentPreset; }

    // --- Culling query helpers (used by UI / other modules) ---
    bool IsCullingEnabled() const { return config.entityCulling.enabled; }
    bool ShouldCullDroppedItems() const { return config.entityCulling.cullDroppedItems; }
    int GetDroppedItemsDistance() const { return config.entityCulling.droppedItemsDistance; }
    // ... similar accessors for other entity types ...

private:
    FPSBoostConfig config;

    // Signature/pattern scanning placeholders
    // Each placeholder documents the target prototype, calling convention,
    // and the expected RIP-relative pattern or RVA for the 26.71 x64 build.
    // See the implementation comments in fps_boost.cpp for full details.

    // --- Entity rendering hooks ---
    // Target: ActorRenderDispatcher::render (or LevelRenderer::render)
    // Prototype: __fastcall void __cdecl ActorRenderDispatcher::render(void* renderContext, void* actorList)
    // Pattern (26.71 x64 wildcarded): "XX XX XX XX XX XX ..."

    // --- Particle engine hook ---
    // Target: ParticleEngine::emitParticle or similar
    // Prototype: __fastcall void __cdecl ParticleEngine::emitParticle(ParticleType type, const Vec3& pos, const Vec3& velocity, float size)

    // --- Chunk budget hook ---
    // Target: LevelRenderer::updateChunks or similar
    // Prototype: __fastcall void __cdecl LevelRenderer::updateChunks(float tickDelta, bool force)

    // --- Engine option overrides ---
    // Target: Options::GetVSync, Options::SetMaximumFrameLatency, etc.
    // These are RVAs or MinHook detours; see impl for prototypes.

    // --- Background FPS limiter ---
    // Target: GetForegroundWindow, Present1 detour
    // Prototype: __decltype(&::GetForegroundWindow)
};

// ============================================================================
// Inline accessor definitions (kept in header for simplicity; definitions in .cpp)
// ============================================================================

inline const FPSBoostConfig& GetFPSBoostConfig() { return FPSBoostModule::GetConfig(); }
inline FPSBoostConfig& GetFPSBoostConfigRef() { return FPSBoostModule::GetConfigRef(); }

} // namespace aetherium::sdk

// ---------------------------------------------------------------------------
// Global accessor - safe to call from UI code before the module is fully initialized
// ---------------------------------------------------------------------------
namespace aetherium::mc {
    FPSBoostModule* GetFPSBoostModule();
}

// ---------------------------------------------------------------------------
// Signature/pattern scanning dummies - to be filled by the build pipeline
// ---------------------------------------------------------------------------
// The following are placeholders; the CMake build step or a code-gen script
// should replace them with validated 26.71 x64 patterns before shipping.

namespace aetherium::sdk {
    // Example pattern placeholder - replace with actual 26.71 x64 signature:
    // constexpr char kActorRenderDispatcherPattern[] = "55 48 89 E5 41 57 41 56 41 55 41 54 48 81 EC ?? ?? ?? ?? ...";
    // Example RVA placeholder:
    // constexpr uintptr_t kActorRenderDispatcherRva = 0x12345678; // to be resolved at link/runtime
} // namespace aetherium::sdk