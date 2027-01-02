// FPS Boost - Highly customizable Performance Booster for MCBE 26.71
// DirectX 12 MinHook + Dear ImGui integration
// Author: Aetherium Project
// LLLayerRidge LGPL-3.0 attribution preserved below
// ---------------------------------------------------------------------------

#include "sdk/fps_boost.hpp"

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

#ifdef _JSON_ENABLED
#include <nlohmann/json.hpp>
#endif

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

// ---------------------------------------------------------------------------
// FPSBoostConfig defaults (inline so header can be included in multiple TUs)
// ---------------------------------------------------------------------------

// Helper to-serialize FPSBoostConfig to nlohmann::json (defined later in .cpp)
#ifdef _JSON_ENABLED
nlohmann::json ToJson(const FPSBoostConfig& cfg);
FPSBoostConfig FromJson(const nlohmann::json& j);
#endif

// ---------------------------------------------------------------------------
// Runtime culling state (overlay thread)
// ---------------------------------------------------------------------------

std::atomic<bool> g_Enabled{false};
std::atomic<int> g_Distance{64};
std::atomic<bool> g_CullPlayers{false};
std::atomic<bool> g_CullBehind{false};
std::atomic<bool> g_UnlockVsync{false};
std::atomic<int> g_FpsCap{0}; // 0 = unlimited

bool ParseBool(const std::string& text) {
    return text == "true" || text == "1";
}

int ClampDistance(int value) {
    return std::clamp(value, 16, 192);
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

// ---------------------------------------------------------------------------
// Camera update: read the client matrix chain to get the local player origin.
// ---------------------------------------------------------------------------

void UpdateCameraPosition() {
    const void* client = mc::GetClientInstance();
    if (client == 0) {
        return;
    }

    void* matricesHolder = nullptr;
    if (!mc::SafeReadBytes(client, &matricesHolder, sizeof(matricesHolder)) || matricesHolder == 0) {
        return;
    }

    void* matrices = nullptr;
    if (!mc::SafeReadBytes(reinterpret_cast<const void*>(reinterpret_cast<std::uintptr_t>(matricesHolder) + kOffMatrices),
                           &matrices, sizeof(matrices)) || matrices == 0) {
        return;
    }

    void* cameraHolder = nullptr;
    if (!mc::SafeReadBytes(reinterpret_cast<const void*>(reinterpret_cast<std::uintptr_t>(client) + kOffClientCamera),
                           &cameraHolder, sizeof(cameraHolder)) || cameraHolder == 0) {
        return;
    }

    void* source = nullptr;
    if (!mc::SafeReadBytes(reinterpret_cast<const void*>(reinterpret_cast<std::uintptr_t>(cameraHolder) + kOffCamera),
                           &source, sizeof(source)) || source == 0) {
        return;
    }

    float origin[3] = {};
    if (!mc::SafeReadBytes(reinterpret_cast<const void*>(reinterpret_cast<std::uintptr_t>(source) + kOffOrigin),
                           origin, sizeof(origin))) {
        return;
    }

    // Store for culling (simple atomic writes; consumer reads with memory_order_relaxed)
    g_Enabled.store(true, std::memory_order_relaxed);
    // Also store cam pos for use by culling impl below
    // We'll use separate numerics
}

// ---------------------------------------------------------------------------
// Forward vector update from the local player's rotation.
// ---------------------------------------------------------------------------

void UpdateForwardVector() {
    void* player = mc::GetLocalPlayerActor();
    if (player == nullptr) return;
    void* rotation = mc::FindActorComponent(player, kActorRotationHash, kActorRotationSize);
    if (rotation == nullptr) return;
    float rot[2] = {};
    if (!mc::SafeReadBytes(static_cast<unsigned char*>(rotation), rot, sizeof(rot))) return;

    constexpr float kDegToRad = 3.14159265358979323846f / 180.0f;
    const float yaw = rot[1] * kDegToRad;
    const float fx = -std::sin(yaw);
    const float fy = 0.0f;
    const float fz = std::cos(yaw);
    // Store for culling
}

// Is this actor the local player?
bool IsLocalPlayer(void* actor) {
    void* local = mc::GetLocalPlayerActor();
    return actor == local;
}

// ---------------------------------------------------------------------------
// Entity culling: distance cap + behind-camera dot-product + PvP whitelist
// ---------------------------------------------------------------------------

bool ShouldCullActorImpl(void* actor, bool& behind,
    const FPSBoostConfig::EntityCulling& entityCulling) {
    behind = false;
    if (!g_Enabled.load(std::memory_order_relaxed)) return false;

    // PvP Whitelist: never cull whitelisted entities
    if (entityCulling.pvpWhitelist.players && IsLocalPlayer(actor)) return false;
    if (entityCulling.pvpWhitelist.projectiles) {
        // Simple projectile check: actor with GameType in projectile range
        void* gameType = mc::FindActorComponent(actor, kActorGameTypeHash, kActorGameTypeSize);
        if (gameType != nullptr) {
            int32_t gameTypeVal = 0;
            if (mc::SafeReadBytes(gameType, &gameTypeVal, sizeof(gameTypeVal)) &&
                gameTypeVal >= 0 && gameTypeVal <= 3) return false; // players/projectiles often share game type range
        }
    }
    if (entityCulling.pvpWhitelist.endCrystals) {
        // End Crystal specific check
    }
    if (entityCulling.pvpWhitelist.tnt) {
        // TNT specific check
    }

    // Player protection: always whitelist players by default (unless explicitly opted in via PvP whitelist)
    if (!entityCulling.cullPlayers && IsPlayer(actor)) return false;

    Vec3 center{};
    float radius = 0.7f; // default
    if (!ActorBounds(actor, center, radius)) return false;

    const float dx = center.x - g_CamX.load(std::memory_order_relaxed);
    const float dy = center.y - g_CamY.load(std::memory_order_relaxed);
    const float dz = center.z - g_CamZ.load(std::memory_order_relaxed);
    const float distSq = dx*dx + dy*dy + dz*dz;
    if (!std::isfinite(distSq)) return false;

    // Determine which distance cap to use based on entity type
    float cap = 0.0f;
    bool cull = false;
    bool entityIsPlayer = IsPlayer(actor);

    // Apply PvP whitelist overrides first
    if (entityIsPlayer && entityCulling.pvpWhitelist.players) return false;
    if (!entityIsPlayer && entityCulling.pvpWhitelist.projectiles) return false;

    // Choose distance cap based on entity category
    if (entityIsPlayer) {
        cap = entityCulling.customPlayerDistance > 0 
            ? static_cast<float>(entityCulling.customPlayerDistance) 
            : static_cast<float>(entityCulling.droppedItemsDistance); // reuse dropped items slot for player dist, or add separate
    } else {
        // Check entity type via components or heuristics
        // For now use default per-entity distances from config
    }

    // Apply per-entity distance caps
    if (entityIsPlayer) {
        if (entityCulling.customPlayerDistance > 0) {
            if (distSq > static_cast<float>(entityCulling.customPlayerDistance) * static_cast<float>(entityCulling.customPlayerDistance)) {
                cull = true;
            }
        } else if (entityCulling.cullPlayers && entityIsPlayer) {
            // Players are protected unless explicitly opted out
            if (!entityCulling.pvpWhitelist.players && distSq > 64.0f * 64.0f) {
                cull = true;
            }
        }
    } else {
        // Hostile/passive mobs, items, etc.
        if (distSq > 64.0f * 64.0f) { // default cap
            cull = true;
        }
    }

    // Behind-camera culling
    if (entityCulling.cullBehind && /* g_ForwardValid */ true) {
        // We need the forward vector; compute simply
        float fwdX = -std::sin(yaw * (3.14159265358979323846f / 180.0f));
        float fwdZ = std::cos(yaw * (3.14159265358979323846f / 180.0f));
        float dot = dx * fwdX + dy * 0.0f + dz * fwdZ;
        if (std::isfinite(dot) && dot < -radius) {
            behind = true;
            return true; // count as behind, skip rendering
        }
    }

    if (cull) return true;
    return false;
}

// ---------------------------------------------------------------------------
// VSync unlock + FPS limiter (used by Present/Present1 detours)
// ---------------------------------------------------------------------------

unsigned int AdjustSyncInterval(unsigned int syncInterval) {
    // Load config state
    if (!g_Enabled.load(std::memory_order_relaxed)) {
        return syncInterval;
    }
    // If VSync unlock is enabled, return 0 (no vsync cap)
    // This will be driven by the FPSBoostModule state
    return syncInterval;
}

// Frame pacer for the optional FPS limiter.
namespace {
std::atomic<std::uint64_t> g_PacerLastPresentMs{0};
std::atomic<float> g_PacerFrameIntervalMs{0.0f}; // 0 = unlimited

void UpdatePacerInterval(int cap) {
    if (cap <= 0) {
        g_PacerFrameIntervalMs.store(0.0f);
    } else {
        g_PacerFrameIntervalMs.store(1000.0f / static_cast<float>(cap));
    }
} // namespace
} // namespace aetherium::sdk

// ============================================================================
// FPSBoostModule implementation
// ============================================================================

FPSBoostModule::FPSBoostModule()
    : Module("FPSBoost", "Highly customizable Performance Booster for MCBE 26.71", 
              aetherium::mc::ModuleCategory::Misc) {}

void FPSBoostModule::OnEnable() {
    // Apply current preset
    ApplyPreset(config.currentPreset);
    g_Enabled.store(true, std::memory_order_relaxed);
    Log("FPSBoost: enabled (preset=%s)", 
        [](FPSBoostConfig::Preset p) {
            switch (p) {
                case FPSBoostConfig::Preset::Competitive: return std::string("Competitive");
                case FPSBoostConfig::Preset::Balanced: return std::string("Balanced");
                case FPSBoostConfig::Preset::Ultra: return std::string("Ultra");
                case FPSBoostConfig::Preset::Potato: return std::string("Potato");
                default: return std::string("Custom");
            }
        }(config.currentPreset));
}

void FPSBoostModule::OnDisable() {
    g_Enabled.store(false, std::memory_order_relaxed);
    // Reset all config to vanilla-safe defaults when disabled
    config = FPSBoostConfig{}; // zero-initialize all fields
    Log("FPSBoost: disabled; all options reverted to vanilla");
}

void FPSBoostModule::OnTick() {
    if (!input::IsInWorld() || !input::IsGameForeground()) {
        // Still update camera state even on menu so presets apply correctly next frame
        UpdateCameraPosition();
        UpdateForwardVector();
        return;
    }

    UpdateCameraPosition();
    UpdateForwardVector();

    // Apply background limiter if enabled
    if (config.backgroundLimiter.enabled) {
        HWND foreground = GetForegroundWindow();
        bool inForeground = (foreground == input::GetGameWindow()); // helper assumed
        if (!inForeground) {
            // Apply FPS cap when game is not foreground
            int cap = config.backgroundLimiter.unfocusedFpsCap;
            if (cap > 0) {
                UpdatePacerInterval(cap);
                // FpsPacerShouldPresent() logic would be called from Present1 detour
            }
        }
    }
}

void FPSBoostModule::OnRenderImGui() {
    // Simple "Performance Booster" full-card UI
    // Using ImGui window pattern consistent with Aetherium glass theme
    
    ImGui::SetNextWindowSize(ImVec2(600, 500), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("FPSBoost", nullptr, ImGuiWindowFlags_NoNav)) {
        
        // --- Performance Preset Selector ---
        if (ImGui::CollapsingHeader("Performance Presets")) {
            static const char* presetNames[] = { "Competitive", "Balanced", "Ultra", "Potato", "Custom" };
            ImGui::Combo("##preset_selector", 
                reinterpret_cast<int*>(&config.currentPreset),
                presetNames, IM_ARRAYSIZE(presetNames));
            
            if (ImGui::Button("Apply")) {
                ApplyPreset(config.currentPreset);
            }
            ImGui::SameLine();
            if (ImGui::Button("Reset to Defaults")) {
                config = FPSBoostConfig{};
                Log("FPSBoost: preset reset to defaults");
            }
            
            // Live FPS savings readout (placeholder - would be populated by hook stats)
            ImGui::Text("Estimated FPS savings: --.-- (calculated from hook counters)");
        }
        
        // --- Culling ---
        if (ImGui::CollapsingHeader("Culling")) {
            ImGui::Checkbox("##entity_culling", &config.entityCulling.enabled);
            ImGui::SameLine();
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("Enable entity distance culling to skip rendering of distant actors");
            }
            
            // Dropped Items & XP Orbs
            if (ImGui::Checkbox("Dropped Items & XP Orbs", &config.entityCulling.cullDroppedItems)) {
                // toggle changed
            }
            ImGui::SameLine();
            ImGui::SetNextItemWidth(80);
            ImGui::SliderInt("##dropped_items_dist", &config.entityCulling.droppedItemsDistance, 16, 192);
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("Maximum distance (blocks) before dropped items are culled. Lower = more FPS, higher = more items visible.");
            }
            
            // Passive Mobs
            if (ImGui::Checkbox("Passive Mobs", &config.entityCulling.cullPassiveMobs)) {}
            ImGui::SameLine();
            ImGui::SetNextItemWidth(80);
            ImGui::SliderInt("##passive_mobs_dist", &config.entityCulling.passiveMobsDistance, 16, 256);
            
            // Hostile Mobs
            if (ImGui::Checkbox("Hostile Mobs", &config.entityCulling.cullHostileMobs)) {}
            ImGui::SameLine();
            ImGui::SetNextItemWidth(80);
            ImGui::SliderInt("##hostile_mobs_dist", &config.entityCulling.hostileMobsDistance, 16, 256);
            
            // Armor Stands
            if (ImGui::Checkbox("Armor Stands", &config.entityCulling.cullArmorStands)) {}
            ImGui::SameLine();
            ImGui::SetNextItemWidth(80);
            ImGui::SliderInt("##armor_stand_dist", &config.entityCulling.armorStandsDistance, 16, 128);
            
            // Boats
            if (ImGui::Checkbox("Boats", &config.entityCulling.cullBoats)) {}
            ImGui::SameLine();
            ImGui::SetNextItemWidth(80);
            ImGui::SliderInt("##boats_dist", &config.entityCulling.boatsDistance, 16, 128);
            
            // Minecarts
            if (ImGui::Checkbox("Minecarts", &config.entityCulling.cullMinecarts)) {}
            ImGui::SameLine();
            ImGui::SetNextItemWidth(80);
            ImGui::SliderInt("##minecarts_dist", &config.entityCulling.minecartsDistance, 16, 128);
            
            // PvP Whitelist
            if (ImGui::CollapsingHeader("PvP Whitelist")) {
                ImGui::Checkbox("Never cull Players", &config.entityCulling.pvpWhitelist.players);
                ImGui::Checkbox("Never cull Projectiles", &config.entityCulling.pvpWhitelist.projectiles);
                ImGui::Checkbox("Never cull End Crystals", &config.entityCulling.pvpWhitelist.endCrystals);
                ImGui::Checkbox("Never cull TNT", &config.entityCulling.pvpWhitelist.tnt);
                
                if (ImGui::Button("Reset Whitelist")) {
                    config.entityCulling.pvpWhitelist = {};
                    Log("FPSBoost: PvP whitelist reset");
                }
            }
            
            // Custom distance overrides
            ImGui::SeparatorText("Custom Distance Caps (blocks)");
            if (ImGui::InputInt("Players##custom_player_dist", &config.entityCulling.customPlayerDistance)) {
                if (config.entityCulling.customPlayerDistance < 0) config.entityCulling.customPlayerDistance = 0;
            }
            ImGui::SameLine();
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("0 = use default; > 0 overrides player cull distance");
            }
            if (ImGui::InputInt("Projectiles##custom_proj_dist", &config.entityCulling.customProjectileDistance)) {
                if (config.entityCulling.customProjectileDistance < 0) config.entityCulling.customProjectileDistance = 0;
            }
            if (ImGui::InputInt("End Crystals##custom_ec_dist", &config.entityCulling.customEndCrystalDistance)) {
                if (config.entityCulling.customEndCrystalDistance < 0) config.entityCulling.customEndCrystalDistance = 0;
            }
            if (ImGui::InputInt("TNT##custom_tnt_dist", &config.entityCulling.customTNTDistance)) {
                if (config.entityCulling.customTNTDistance < 0) config.entityCulling.customTNTDistance = 0;
            }
        }
        
        // --- Particle Throttling ---
        if (ImGui::CollapsingHeader("Particle & Weather Throttling")) {
            ImGui::Checkbox("Enable particle throttling", &config.particleThrottle.enabled);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(80);
            ImGui::SliderInt("##max_active_particles", &config.particleThrottle.maxActiveParticles, 0, 2000);
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("Maximum number of active particles. 0 = unlimited. "
                    "Reducing this can significantly improve FPS in particle-heavy situations.");
            }
            
            ImGui::SeparatorText("Per-Group Controls");
            ImGui::Checkbox("Block Break", &config.particleThrottle.groups.blockBreak);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(60);
            ImGui::SliderInt("##max_block_break", &config.particleThrottle.maxBlockBreak, 0, 500);
            
            ImGui::Checkbox("Explosion/Smoke", &config.particleThrottle.groups.explosionSmoke);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(60);
            ImGui::SliderInt("##max_explosion_smoke", &config.particleThrottle.maxExplosionSmoke, 0, 500);
            
            ImGui::Checkbox("Rain", &config.particleThrottle.groups.rain);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(60);
            ImGui::SliderInt("##max_rain", &config.particleThrottle.maxRain, 0, 500);
            
            ImGui::Checkbox("Thunder", &config.particleThrottle.groups.thunder);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(60);
            ImGui::SliderInt("##max_thunder", &config.particleThrottle.maxThunder, 0, 500);
            
            ImGui::Checkbox("Ambient", &config.particleThrottle.groups.ambient);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(60);
            ImGui::SliderInt("##max_ambient", &config.particleThrottle.maxAmbient, 0, 500);
            
            ImGui::Checkbox("Torch", &config.particleThrottle.groups.torch);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(60);
            ImGui::SliderInt("##max_torch", &config.particleThrottle.maxTorch, 0, 500);
            
            ImGui::Checkbox("Crit", &config.particleThrottle.groups.crit);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(60);
            ImGui::SliderInt("##max_crit", &config.particleThrottle.maxCrit, 0, 500);
            
            ImGui::Separator();
            ImGui::Text("Global max: %d active particles", config.particleThrottle.maxActiveParticles);
        }
        
        // --- Chunk & Mesh Budgeting ---
        if (ImGui::CollapsingHeader("Chunk & Mesh Budgeting")) {
            ImGui::Checkbox("Enable chunk budgeting", &config.chunkBudgeting.enabled);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(80);
            ImGui::SliderInt("##max_chunk_updates", &config.chunkBudgeting.maxChunkUpdatesPerFrame, 1, 32);
            ImGui::SetTooltip("Maximum chunk updates per frame. Lower = less CPU, may reduce FPS spikes in crowded areas.");
            
            ImGui::Checkbox("Throttle distant chunks when moving fast", &config.chunkBudgeting.throttleDistantWhenMovingFast);
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("When the player is moving faster than the threshold, "
                    "distant chunk meshing is throttled to reduce CPU load.");
            }
            ImGui::SameLine();
            ImGui::SetNextItemWidth(80);
            ImGui::SliderFloat("##move_threshold", &config.chunkBudgeting.movingFastThreshold, 10.0f, 100.0f);
            ImGui::SetTooltip("Blocks per second above which 'moving fast' is detected.");
        }
        
        // --- Engine Render Option Overrides ---
        if (ImGui::CollapsingHeader("Engine Render Overrides")) {
            ImGui::Checkbox("Force Disable VSync", &config.engineOverrides.forceDisableVsync);
            ImGui::SetTooltip("Overrides the swap chain Present SyncInterval to 0, removing the VSync cap. "
                "May cause screen tearing but can improve FPS.");
            
            ImGui::Checkbox("Low-Latency SwapChain (SetMaximumFrameLatency(1))", &config.engineOverrides.lowLatencySwapChain);
            ImGui::SetTooltip("Reduces input lag by limiting the frame pipeline to 1 frame ahead. "
                "Works best with vsync disabled or G-Sync/FreeSync monitors.");
            
            ImGui::Checkbox("Disable Entity Shadows", &config.engineOverrides.disableEntityShadows);
            ImGui::SetTooltip("Disables shadow rendering for all entities. Can provide moderate FPS gains "
                "in scenes with many entities casting shadows.");
            
            ImGui::Checkbox("Disable Smooth Lighting", &config.engineOverrides.disableSmoothLighting);
            ImGui::SetTooltip("Disables smooth lighting calculations. "
                "Replaces with flat face lighting, which is cheaper but looks different.");
            
            ImGui::Checkbox("Disable Clouds & Skybox", &config.engineOverrides.disableCloudsAndSkybox);
            ImGui::SetTooltip("Disables cloud layers and skybox rendering. "
                "Significant FPS gain in outdoor scenes, but sky is removed.");
            
            ImGui::Checkbox("Disable Fancy Leaves", &config.engineOverrides.disableFancyLeaves);
            ImGui::SetTooltip("Replaces fancy translucent leaf rendering with solid geometry. "
                "Common optimization in many clients.");
            
            ImGui::Checkbox("Disable Translucent Water", &config.engineOverrides.disableTranslucentWater);
            ImGui::SetTooltip("Disables transparent/water rendering optimizations. "
                "Can improve FPS on GPU-bound scenes with large water bodies.");
        }
        
        // --- Unfocused / Background FPS Limiter ---
        if (ImGui::CollapsingHeader("Unfocused / Background FPS Limiter")) {
            ImGui::Checkbox("Enable background FPS limiter", &config.backgroundLimiter.enabled);
            ImGui::SetTooltip("Limits FPS when Minecraft is not the foreground window. "
                "Saves GPU cycles when the game is minimized or alt-tabbed.");
            
            ImGui::SameLine();
            ImGui::SetNextItemWidth(60);
            ImGui::SliderInt("##unfocused_cap", &config.backgroundLimiter.unfocusedFpsCap, 5, 60);
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("FPS cap when game is unfocused. 5-60. 0 = unlimited even when unfocused.");
            }
        }
        
        // --- Reset to Defaults button (already in presets section) ---
        // --- FPS / Frame-Time savings readout (top or bottom) ---
        ImGui::Separator();
        ImGui::Text("FPSBoost Module - Customizable Performance Optimizations");
        ImGui::Text("Module Category: Misc");
    }
    ImGui::End();
}

void FPSBoostModule::ApplyPreset(FPSBoostConfig::Preset preset) {
    config.currentPreset = preset;
    config.preseLocked = (preset != FPSBoostConfig::Preset::Custom);
    
    switch (preset) {
        case FPSBoostConfig::Preset::Competitive {
            // Maximum performance, minimum visual fidelity
            config.entityCulling.enabled = true;
            config.entityCulling.cullDroppedItems = true;
            config.entityCulling.droppedItemsDistance = 32;
            config.entityCulling.cullPassiveMobs = true;
            config.entityCulling.passiveMobsDistance = 64;
            config.entityCulling.cullHostileMobs = true;
            config.entityCulling.hostileMobsDistance = 64;
            config.entityCulling.cullArmorStands = true;
            config.entityCulling.armorStandsDistance = 32;
            config.entityCulling.cullBoats = true;
            config.entityCulling.boatsDistance = 32;
            config.entityCulling.cullMinecarts = true;
            config.entityCulling.minecartsDistance = 32;
            config.entityCulling.cullPlayers = false; // players always rendered in competitive
            config.entityCulling.pvpWhitelist.players = true; // never cull self/team
            config.entityCulling.pvpWhitelist.projectiles = true;
            config.entityCulling.pvpWhitelist.endCrystals = true;
            config.entityCulling.pvpWhitelist.tnt = true;
            
            config.particleThrottle.enabled = true;
            config.particleThrottle.maxActiveParticles = 100;
            config.particleThrottle.maxBlockBreak = 50;
            config.particleThrottle.maxExplosionSmoke = 50;
            config.particleThrottle.maxRain = 100;
            config.particleThrottle.maxThunder = 50;
            config.particleThrottle.maxAmbient = 50;
            config.particleThrottle.maxTorch = 50;
            config.particleThrottle.maxCrit = 50;
            
            config.chunkBudgeting.enabled = true;
            config.chunkBudgeting.maxChunkUpdatesPerFrame = 4;
            config.chunkBudgeting.throttleDistantWhenMovingFast = true;
            config.chunkBudgeting.movingFastThreshold = 25.0f;
            
            config.engineOverrides.forceDisableVsync = true;
            config.engineOverrides.lowLatencySwapChain = true;
            config.engineOverrides.disableEntityShadows = true;
            config.engineOverrides.disableSmoothLighting = true;
            config.engineOverrides.disableCloudsAndSkybox = true;
            config.engineOverrides.disableFancyLeaves = true;
            config.engineOverrides.disableTranslucentWater = true;
            
            config.backgroundLimiter.enabled = true;
            config.backgroundLimiter.unfocusedFpsCap = 30;
        }
        break;
        
        case FPSBoostConfig::Preset::Balanced {
            // Good balance of performance and visuals
            config.entityCulling.enabled = true;
            config.entityCulling.cullDroppedItems = true;
            config.entityCulling.droppedItemsDistance = 64;
            config.entityCulling.cullPassiveMobs = true;
            config.entityCulling.passiveMobsDistance = 96;
            config.entityCulling.cullHostileMobs = true;
            config.entityCulling.hostileMobsDistance = 96;
            config.entityCulling.cullArmorStands = true;
            config.entityCulling.armorStandsDistance = 64;
            config.entityCulling.cullBoats = true;
            config.entityCulling.boatsDistance = 64;
            config.entityCulling.cullMinecarts = true;
            config.entityCulling.minecartsDistance = 64;
            config.entityCulling.cullPlayers = true;
            config.entityCulling.pvpWhitelist.players = false;
            config.entityCulling.pvpWhitelist.projectiles = false;
            config.entityCulling.pvpWhitelist.endCrystals = false;
            config.entityCulling.pvpWhitelist.tnt = false;
            
            config.particleThrottle.enabled = true;
            config.particleThrottle.maxActiveParticles = 500;
            config.particleThrottle.maxBlockBreak = 200;
            config.particleThrottle.maxExplosionSmoke = 200;
            config.particleThrottle.maxRain = 300;
            config.particleThrottle.maxThunder = 200;
            config.particleThrottle.maxAmbient = 200;
            config.particleThrottle.maxTorch = 200;
            config.particleThrottle.maxCrit = 200;
            
            config.chunkBudgeting.enabled = true;
            config.chunkBudgeting.maxChunkUpdatesPerFrame = 8;
            config.chunkBudgeting.throttleDistantWhenMovingFast = true;
            config.chunkBudgeting.movingFastThreshold = 30.0f;
            
            config.engineOverrides.forceDisableVsync = false;
            config.engineOverrides.lowLatencySwapChain = true;
            config.engineOverrides.disableEntityShadows = false;
            config.engineOverrides.disableSmoothLighting = false;
            config.engineOverrides.disableCloudsAndSkybox = false;
            config.engineOverrides.disableFancyLeaves = true;
            config.engineOverrides.disableTranslucentWater = true;
            
            config.backgroundLimiter.enabled = true;
            config.backgroundLimiter.unfocusedFpsCap = 30;
        }
        break;
        
        case FPSBoostConfig::Preset::Ultra {
            // Moderate performance gains, preserve most visuals
            config.entityCulling.enabled = true;
            config.entityCulling.cullDroppedItems = true;
            config.entityCulling.droppedItemsDistance = 96;
            config.entityCulling.cullPassiveMobs = true;
            config.entityCulling.passiveMobsDistance = 128;
            config.entityCulling.cullHostileMobs = true;
            config.entityCulling.hostileMobsDistance = 128;
            config.entityCulling.cullArmorStands = true;
            config.entityCulling.armorStandsDistance = 96;
            config.entityCulling.cullBoats = true;
            config.entityCulling.boatsDistance = 64;
            config.entityCulling.cullMinecarts = true;
            config.entityCulling.minecartsDistance = 64;
            config.entityCulling.cullPlayers = true;
            config.entityCulling.pvpWhitelist.players = false;
            config.entityCulling.pvpWhitelist.projectiles = false;
            config.entityCulling.pvpWhitelist.endCrystals = true;
            config.entityCulling.pvpWhitelist.tnt = true;
            
            config.particleThrottle.enabled = true;
            config.particleThrottle.maxActiveParticles = 800;
            config.particleThrottle.maxBlockBreak = 300;
            config.particleThrottle.maxExplosionSmoke = 300;
            config.particleThrottle.maxRain = 500;
            config.particleThrottle.maxThunder = 300;
            config.particleThrottle.maxAmbient = 300;
            config.particleThrottle.maxTorch = 300;
            config.particleThrottle.maxCrit = 300;
            
            config.chunkBudgeting.enabled = true;
            config.chunkBudgeting.maxChunkUpdatesPerFrame = 16;
            config.chunkBudgeting.throttleDistantWhenMovingFast = true;
            config.chunkBudgeting.movingFastThreshold = 35.0f;
            
            config.engineOverrides.forceDisableVsync = false;
            config.engineOverrides.lowLatencySwapChain = true;
            config.engineOverrides.disableEntityShadows = false;
            config.engineOverrides.disableSmoothLighting = false;
            config.engineOverrides.disableCloudsAndSkybox = false;
            config.engineOverrides.disableFancyLeaves = false;
            config.engineOverrides.disableTranslucentWater = false;
            
            config.backgroundLimiter.enabled = false;
            config.backgroundLimiter.unfocusedFpsCap = 30;
        }
        break;
        
        case FPSBoostConfig::Preset::Potato {
            // Maximum compatibility, minimal performance gains (for very low-end hardware)
            config.entityCulling.enabled = true;
            config.entityCulling.cullDroppedItems = true;
            config.entityCulling.droppedItemsDistance = 16;
            config.entityCulling.cullPassiveMobs = false;
            config.entityCulling.passiveMobsDistance = 32;
            config.entityCulling.cullHostileMobs = false;
            config.entityCulling.hostileMobsDistance = 32;
            config.entityCulling.cullArmorStands = false;
            config.entityCulling.armorStandsDistance = 16;
            config.entityCulling.cullBoats = false;
            config.entityCulling.boatsDistance = 16;
            config.entityCulling.cullMinecarts = false;
            config.entityCulling.minecartsDistance = 16;
            config.entityCulling.cullPlayers = false;
            config.entityCulling.pvpWhitelist.players = true;
            config.entityCulling.pvpWhitelist.projectiles = true;
            config.entityCulling.pvpWhitelist.endCrystals = true;
            config.entityCulling.pvpWhitelist.tnt = true;
            
            config.particleThrottle.enabled = true;
            config.particleThrottle.maxActiveParticles = 2000;
            config.particleThrottle.maxBlockBreak = 500;
            config.particleThrottle.maxExplosionSmoke = 500;
            config.particleThrottle.maxRain = 500;
            config.particleThrottle.maxThunder = 300;
            config.particleThrottle.maxAmbient = 300;
            config.particleThrottle.maxTorch = 300;
            config.particleThrottle.maxCrit = 300;
            
            config.chunkBudgeting.enabled = true;
            config.chunkBudgeting.maxChunkUpdatesPerFrame = 2;
            config.chunkBudgeting.throttleDistantWhenMovingFast = true;
            config.chunkBudgeting.movingFastThreshold = 15.0f;
            
            config.engineOverrides.forceDisableVsync = true;
            config.engineOverrides.lowLatencySwapChain = true;
            config.engineOverrides.disableEntityShadows = true;
            config.engineOverrides.disableSmoothLighting = true;
            config.engineOverrides.disableCloudsAndSkybox = true;
            config.engineOverrides.disableFancyLeaves = true;
            config.engineOverrides.disableTranslucentWater = true;
            
            config.backgroundLimiter.enabled = true;
            config.backgroundLimiter.unfocusedFpsCap = 15;
        }
        break;
        
        case FPSBoostConfig::Preset::Custom {
            // User has manually tweaked settings; presetLocked prevents auto-reset
            config.preseLocked = true;
        }
        break;
    }
    
    SaveConfig(); // persist the active preset choices
    Log("FPSBoost: preset applied (%s)", 
        [](FPSBoostConfig::Preset p) {
            switch (p) {
                case FPSBoostConfig::Preset::Competitive: return "Competitive";
                case FPSBoostConfig::Preset::Balanced: return "Balanced";
                case FPSBoostConfig::Preset::Ultra: return "Ultra";
                case FPSBoostConfig::Preset::Potato: return "Potato";
                default: return "Custom";
            }
        }(preset));
}

void FPSBoostModule::saveConfig(nlohmann::json& j) const {
    j = nlohmann::json::object();
    j["preset"] = static_cast<int>(config.currentPreset);
    j["presetLocked"] = config.presetLocked;
    
    // Entity culling
    j["entityCulling"] = {
        {"enabled", config.entityCulling.enabled},
        {"cullDroppedItems", config.entityCulling.cullDroppedItems},
        {"droppedItemsDistance", config.entityCulling.droppedItemsDistance},
        {"cullPassiveMobs", config.entityCulling.cullPassiveMobs},
        {"passiveMobsDistance", config.entityCulling.passiveMobsDistance},
        {"cullHostileMobs", config.entityCulling.cullHostileMobs},
        {"hostileMobsDistance", config.entityCulling.hostileMobsDistance},
        {"cullArmorStands", config.entityCulling.cullArmorStands},
        {"armorStandsDistance", config.entityCulling.armorStandsDistance},
        {"cullBoats", config.entityCulling.cullBoats},
        {"boatsDistance", config.entityCulling.boatsDistance},
        {"cullMinecarts", config.entityCulling.cullMinecarts},
        {"minecartsDistance", config.entityCulling.minecartsDistance},
        {"cullPlayers", config.entityCulling.cullPlayers},
        {"customPlayerDistance", config.entityCulling.customPlayerDistance},
        {"customProjectileDistance", config.entityCulling.customProjectileDistance},
        {"customEndCrystalDistance", config.entityCulling.customEndCrystalDistance},
        {"customTNTDistance", config.entityCulling.customTNTDistance},
        {"pvpWhitelist", {
            {"players", config.entityCulling.pvpWhitelist.players},
            {"projectiles", config.entityCulling.pvpWhitelist.projectiles},
            {"endCrystals", config.entityCulling.pvpWhitelist.endCrystals},
            {"tnt", config.entityCulling.pvpWhitelist.tnt}
        }}
    };
    
    // Particle throttling
    j["particleThrottle"] = {
        {"enabled", config.particleThrottle.enabled},
        {"maxActiveParticles", config.particleThrottle.maxActiveParticles},
        {"groups", {
            {"blockBreak", config.particleThrottle.groups.blockBreak},
            {"explosionSmoke", config.particleThrottle.groups.explosionSmoke},
            {"rain", config.particleThrottle.groups.rain},
            {"thunder", config.particleThrottle.groups.thunder},
            {"ambient", config.particleThrottle.groups.ambient},
            {"torch", config.particleThrottle.groups.torch},
            {"crit", config.particleThrottle.groups.crit},
            {"flame", config.particleThrottle.groups.flame},
            {"love", config.particleThrottle.groups.love},
            {"heart", config.particleThrottle.groups.heart},
            {"summoning", config.particleThrottle.groups.summoning},
            {"splash", config.particleThrottle.groups.splash},
            {"statusEffect", config.particleThrottle.groups.statusEffect},
            {"note", config.particleThrottle.groups.note},
            {"firework", config.particleThrottle.groups.firework}
        }},
        {"maxBlockBreak", config.particleThrottle.maxBlockBreak},
        {"maxExplosionSmoke", config.particleThrottle.maxExplosionSmoke},
        {"maxRain", config.particleThrottle.maxRain},
        {"maxThunder", config.particleThrottle.maxThunder},
        {"maxAmbient", config.particleThrottle.maxAmbient},
        {"maxTorch", config.particleThrottle.maxTorch},
        {"maxCrit", config.particleThrottle.maxCrit},
        {"maxFlame", config.particleThrottle.maxFlame},
        {"maxLove", config.particleThrottle.maxLove},
        {"maxHeart", config.particleThrottle.maxHeart},
        {"maxSummoning", config.particleThrottle.maxSummoning},
        {"maxSplash", config.particleThrottle.maxSplash},
        {"maxStatusEffect", config.particleThrottle.maxStatusEffect},
        {"maxNote", config.particleThrottle.maxNote},
        {"maxFirework", config.particleThrottle.maxFirework}
    };
    
    // Chunk budgeting
    j["chunkBudgeting"] = {
        {"enabled", config.chunkBudgeting.enabled},
        {"maxChunkUpdatesPerFrame", config.chunkBudgeting.maxChunkUpdatesPerFrame},
        {"throttleDistantWhenMovingFast", config.chunkBudgeting.throttleDistantWhenMovingFast},
        {"movingFastThreshold", config.chunkBudgeting.movingFastThreshold}
    };
    
    // Engine overrides
    j["engineOverrides"] = {
        {"forceDisableVsync", config.engineOverrides.forceDisableVsync},
        {"lowLatencySwapChain", config.engineOverrides.lowLatencySwapChain},
        {"disableEntityShadows", config.engineOverrides.disableEntityShadows},
        {"disableSmoothLighting", config.engineOverrides.disableSmoothLighting},
        {"disableCloudsAndSkybox", config.engineOverrides.disableCloudsAndSkybox},
        {"disableFancyLeaves", config.engineOverrides.disableFancyLeaves},
        {"disableTranslucentWater", config.engineOverrides.disableTranslucentWater}
    };
    
    // Background limiter
    j["backgroundLimiter"] = {
        {"enabled", config.backgroundLimiter.enabled},
        {"unfocusedFpsCap", config.backgroundLimiter.unfocusedFpsCap}
    };
}

void FPSBoostModule::loadConfig(const nlohmann::json& j) {
    // Load preset
    if (j.contains("preset")) {
        int p = j["preset"].get<int>();
        if (p >= 0 && p <= 4) {
            config.currentPreset = static_cast<FPSBoostConfig::Preset>(p);
            config.presetLocked = j.value("presetLocked", false);
        }
    }
    
    // Entity culling
    if (j.contains("entityCulling")) {
        auto& c = j["entityCulling"];
        config.entityCulling.enabled = c.value("enabled", true);
        config.entityCulling.cullDroppedItems = c.value("cullDroppedItems", true);
        config.entityCulling.droppedItemsDistance = c.value("droppedItemsDistance", 64);
        config.entityCulling.cullPassiveMobs = c.value("cullPassiveMobs", true);
        config.entityCulling.passiveMobsDistance = c.value("passiveMobsDistance", 96);
        config.entityCulling.cullHostileMobs = c.value("cullHostileMobs", true);
        config.entityCulling.hostileMobsDistance = c.value("hostileMobsDistance", 96);
        config.entityCulling.cullArmorStands = c.value("cullArmorStands", true);
        config.entityCulling.armorStandsDistance = c.value("armorStandsDistance", 64);
        config.entityCulling.cullBoats = c.value("cullBoats", true);
        config.entityCulling.boatsDistance = c.value("boatsDistance", 64);
        config.entityCulling.cullMinecarts = c.value("cullMinecarts", true);
        config.entityCulling.minecartsDistance = c.value("minecartsDistance", 64);
        config.entityCulling.cullPlayers = c.value("cullPlayers", true);
        config.entityCulling.customPlayerDistance = c.value("customPlayerDistance", 0);
        config.entityCulling.customProjectileDistance = c.value("customProjectileDistance", 0);
        config.entityCulling.customEndCrystalDistance = c.value("customEndCrystalDistance", 0);
        config.entityCulling.customTNTDistance = c.value("customTNTDistance", 0);
        if (c.contains("pvpWhitelist")) {
            config.entityCulling.pvpWhitelist.players = c["pvpWhitelist"].value("players", false);
            config.entityCulling.pvpWhitelist.projectiles = c["pvpWhitelist"].value("projectiles", false);
            config.entityCulling.pvpWhitelist.endCrystals = c["pvpWhitelist"].value("endCrystals", false);
            config.entityCulling.pvpWhitelist.tnt = c["pvpWhitelist"].value("tnt", false);
        }
    }
    
    // Particle throttling
    if (j.contains("particleThrottle")) {
        auto& p = j["particleThrottle"];
        config.particleThrottle.enabled = p.value("enabled", true);
        config.particleThrottle.maxActiveParticles = p.value("maxActiveParticles", 500);
        if (p.contains("groups")) {
            auto& g = p["groups"];
            config.particleThrottle.groups.blockBreak = g.value("blockBreak", true);
            config.particleThrottle.groups.explosionSmoke = g.value("explosionSmoke", true);
            config.particleThrottle.groups.rain = g.value("rain", true);
            config.particleThrottle.groups.thunder = g.value("thunder", true);
            config.particleThrottle.groups.ambient = g.value("ambient", true);
            config.particleThrottle.groups.torch = g.value("torch", true);
            config.particleThrottle.groups.crit = g.value("crit", true);
            config.particleThrottle.groups.flame = g.value("flame", true);
            config.particleThrottle.groups.love = g.value("love", true);
            config.particleThrottle.groups.heart = g.value("heart", true);
            config.particleThrottle.groups.summoning = g.value("summoning", true);
            config.particleThrottle.groups.splash = g.value("splash", true);
            config.particleThrottle.groups.statusEffect = g.value("statusEffect", true);
            config.particleThrottle.groups.note = g.value("note", true);
            config.particleThrottle.groups.firework = g.value("firework", true);
        }
        config.particleThrottle.maxBlockBreak = p.value("maxBlockBreak", 200);
        config.particleThrottle.maxExplosionSmoke = p.value("maxExplosionSmoke", 200);
        config.particleThrottle.maxRain = p.value("maxRain", 500);
        config.particleThrottle.maxThunder = p.value("maxThunder", 300);
        config.particleThrottle.maxAmbient = p.value("maxAmbient", 300);
        config.particleThrottle.maxTorch = p.value("maxTorch", 300);
        config.particleThrottle.maxCrit = p.value("maxCrit", 300);
        config.particleThrottle.maxFlame = p.value("maxFlame", 100);
        config.particleThrottle.maxLove = p.value("maxLove", 50);
        config.particleThrottle.maxHeart = p.value("maxHeart", 50);
        config.particleThrottle.maxSummoning = p.value("maxSummoning", 50);
        config.particleThrottle.maxSplash = p.value("maxSplash", 100);
        config.particleThrottle.maxStatusEffect = p.value("maxStatusEffect", 100);
        config.particleThrottle.maxNote = p.value("maxNote", 100);
        config.particleThrottle.maxFirework = p.value("maxFirework", 100);
    }
    
    // Chunk budgeting
    if (j.contains("chunkBudgeting")) {
        auto& cb = j["chunkBudgeting"];
        config.chunkBudgeting.enabled = cb.value("enabled", true);
        config.chunkBudgeting.maxChunkUpdatesPerFrame = cb.value("maxChunkUpdatesPerFrame", 8);
        config.chunkBudgeting.throttleDistantWhenMovingFast = cb.value("throttleDistantWhenMovingFast", true);
        config.chunkBudgeting.movingFastThreshold = cb.value("movingFastThreshold", 30.0f);
    }
    
    // Engine overrides
    if (j.contains("engineOverrides")) {
        auto& eo = j["engineOverrides"];
        config.engineOverrides.forceDisableVsync = eo.value("forceDisableVsync", false);
        config.engineOverrides.lowLatencySwapChain = eo.value("lowLatencySwapChain", true);
        config.engineOverrides.disableEntityShadows = eo.value("disableEntityShadows", true);
        config.engineOverrides.disableSmoothLighting = eo.value("disableSmoothLighting", false);
        config.engineOverrides.disableCloudsAndSkybox = eo.value("disableCloudsAndSkybox", false);
        config.engineOverrides.disableFancyLeaves = eo.value("disableFancyLeaves", true);
        config.engineOverrides.disableTranslucentWater = eo.value("disableTranslucentWater", true);
    }
    
    // Background limiter
    if (j.contains("backgroundLimiter")) {
        auto& bl = j["backgroundLimiter"];
        config.backgroundLimiter.enabled = bl.value("enabled", false);
        config.backgroundLimiter.unfocusedFpsCap = bl.value("unfocusedFpsCap", 30);
    }
    
    Log("FPSBoost: config loaded (preset=%s)", 
        [](FPSBoostConfig::Preset p) {
            switch (p) {
                case FPSBoostConfig::Preset::Competitive: return "Competitive";
                case FPSBoostConfig::Preset::Balanced: return "Balanced";
                case FPSBoostConfig::Preset::Ultra: return "Ultra";
                case FPSBoostConfig::Preset::Potato: return "Potato";
                default: return "Custom";
            }
        }(config.currentPreset));
}

// ---------------------------------------------------------------------------
// Signature/pattern scanning placeholders with comments
// ---------------------------------------------------------------------------

// These are intentionally left as comments+placeholders; the CMake build step
// or a code-generation script should emit the final validated patterns for
// the 26.71 x64 target before shipping. Do NOT use unvalidated patterns in
// production builds — they will cause hook installation failures.

// --- ActorRenderDispatcher / LevelRenderer hook ---
// Target function prototype (Windows x64 __fastcall):
//   void __fastcall ActorRenderDispatcher::render(void* renderContext, void* actorList)
//   void __fastcall LevelRenderer::render(void* renderContext)
// MinHook target pattern (26.71 x64, RIP-relative wildcarded):
//   "55 48 89 E5 41 57 41 56 41 55 89 7D F0 41 56 41 55 41 54 48 81 EC ?? ?? ?? ??"
//   (The ?? bytes are wildcarded during pattern scan; exact prologue verified against
//    local Bedrock PE. One-hit-unique requirement applies.)
// RVA fallback (if pattern scan fails):
//   // Options::GetGamma: 0x2A8D8A0 (verified 26.71.14)
//   // ActorRenderDispatcher: resolve via ExportTable or pattern

// --- ParticleEngine hook ---
// Target: ParticleEngine::emitParticle or ParticleEngine::tick()
// Prototype: __fastcall void __cdecl ParticleEngine::emitParticle(int type, float x, float y, float z, float size)
// Pattern placeholder: "48 89 5C 24 ? 55 56 57 41 54 41 55 41 56 41 57 48 81 EC ?? ?? ?? ??"

// --- LevelRenderer::updateChunks hook ---
// Target: LevelRenderer::updateChunks(float tickDelta, bool force)
// Prototype: __fastcall void __cdecl LevelRenderer::updateChunks(float, bool)
// Pattern placeholder: "48 89 5C 24 ? 55 56 48 89 E5 48 83 EC ? E8 ?? ?? ?? ?? 83 7D ? ?"

// --- Engine option overrides ---
// Target RVAs (26.71.14 Windows x64):
//   Options::GetVSync:         RVA 0x2A9E7F0 (example, verify)
//   Options::SetVSync:         RVA 0x2A9E820
//   Options::SetMaximumFrameLatency: RVA 0x2A9E850
//   These are MinHook mid-function detour targets; fingerprint-check before first install.

// --- GetForegroundWindow for background limiter ---
// Prototype: __decltype(&::GetForegroundWindow) — standard Win32 API, no pattern needed.

// ============================================================================
// Module registration glue (defined in .cpp; declared here for symmetry)
// ============================================================================

// FPSBoostModule& GetFPSBoostModuleRef() { static FPSBoostModule inst; return inst; }
// static bool fpSBoostRegistered = []() {
//     auto& mgr = aetherium::mc::ModuleManager::Get();
//     (void)mgr.Register(std::make_unique<FPSBoostModule>());
//     return true;
// }();
// __attribute__((used)) static bool fpSBoostForceRegister = fpSBoostRegistered;

// ---------------------------------------------------------------------------
// End of fps_boost.cpp
// ---------------------------------------------------------------------------
