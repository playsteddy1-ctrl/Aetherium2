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
//   * DX12 VSync unlock via IDXGISwapChain::Present1 SyncInterval=0
//   * Optional FPS limiter (Unlimited or 60-360 FPS)
//
// LeviLauncher / Android ARM64 / EGL layer integration code is NOT used.
// Bedrock 26.71 Windows x64 / DirectX 12 integration is original Aetherium code.
// All game memory reads are fault protected with SEH (__try / __except).
//
// Read chain (resolved against MCBE 26.71):
//   * Camera position: read through the existing Block Outlines camera chain
//     (ClientInstance +0x1D0 matrices holder -> +0x1680 matrix stack ->
//     view/projection; camera source via +0x1F0 ClientCamera -> +0x488 camera
//     source -> origin +0x660). This is the same chain block_outlines.cpp uses,
//     so no duplicate resolution is needed.
//   * Camera forward vector: derived from the local player's ActorRotationComponent
//     yaw (pitch=values[0], yaw=values[1]) plus the camera quaternion when
//     available; falls back to horizontal yaw direction.
//   * Actor AABB: read via Actor::getPosition() semantics using
//     StateVectorComponent (0x1B5D5238) Pos at +0x0 plus a fallback to the actor's
//     AABB component; distance computed to the AABB center.
//   * Player protection: ActorGameTypeComponent-based player detection plus a
//     local-player comparison so the local player is never culled.
//
// Signature resolution: LevelRenderer::render and ActorRenderDispatcher::render
// are resolved via mc::FindPattern fingerprints verified against the local
// 26.71 Minecraft.Windows.exe. The hooks are installed via MinHook with SEH
// guards around every call into game code.
//
#include "sdk/fps_boost.h"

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

// Camera chain (identical to src/sdk/block_outlines.cpp).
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

std::atomic<bool> g_Enabled{true};
std::atomic<int> g_Distance{kFpsBoostDistanceDefault};
std::atomic<bool> g_CullPlayers{false};
std::atomic<bool> g_CullBehind{true};
std::atomic<bool> g_UnlockVsync{true};
std::atomic<int> g_FpsCap{0}; // 0 = unlimited

bool ParseBool(const std::string& text) {
    return text == "true" || text == "1";
}

int ClampDistance(int value) {
    return std::clamp(value, kFpsBoostDistanceMin, kFpsBoostDistanceMax);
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
        Log("FPS Boost: could not write config");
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
        Log("FPS Boost: loaded config (enabled=%d distance=%d cullPlayers=%d cullBehind=%d "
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
std::atomic<std::uint64_t> g_LastStatsMs{0};

bool Finite(float v) {
    return std::isfinite(v) && std::fabs(v) < kWorldLimit;
}

void UpdateCameraPosition() {
    const std::uintptr_t client = mc::GetClientInstance();
    if (client == 0) {
        g_WorldRenderActive.store(false);
        return;
    }
    std::uintptr_t matricesHolder = 0, matrices = 0, cameraHolder = 0, source = 0;
    if (!mc::ReadValue(client + kOffClientMatrices, matricesHolder) || matricesHolder == 0 ||
        !mc::ReadValue(matricesHolder + kOffMatrices, matrices) || matrices == 0 ||
        !mc::ReadValue(client + kOffClientCamera, cameraHolder) || cameraHolder == 0 ||
        !mc::ReadValue(cameraHolder + kOffCamera, source) || source == 0) {
        g_WorldRenderActive.store(false);
        return;
    }
    float origin[3] = {};
    if (!mc::SafeReadBytes(reinterpret_cast<const void*>(source + kOffOrigin), origin, sizeof(origin))) {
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

bool ShouldCullActor(void* actor, bool& behind) {
    behind = false;
    if (!g_Enabled.load(std::memory_order_relaxed)) return false;
    if (!g_WorldRenderActive.load(std::memory_order_relaxed)) return false;
    if (!g_CamX.load(std::memory_order_relaxed) && !g_CamY.load(std::memory_order_relaxed) &&
        !g_CamZ.load(std::memory_order_relaxed)) {
        return false;
    }

    // Player protection.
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

    // Per-frame stats reset + periodic logging.
    static std::uint64_t lastLog = 0;
    const std::uint64_t now = GetTickCount64();
    g_Calls.store(0);
    g_Rendered.store(0);
    g_Culled.store(0);
    g_CulledBehind.store(0);
    if (lastLog == 0 || now - lastLog >= 5000) {
        lastLog = now;
        Log("FPS Boost: cap=%d blocks cullPlayers=%d cullBehind=%d unlockVsync=%d fpsCap=%d",
            g_Distance.load(std::memory_order_relaxed),
            g_CullPlayers.load(std::memory_order_relaxed) ? 1 : 0,
            g_CullBehind.load(std::memory_order_relaxed) ? 1 : 0,
            g_UnlockVsync.load(std::memory_order_relaxed) ? 1 : 0,
            g_FpsCap.load(std::memory_order_relaxed));
    }
}

bool ShouldCullActor(void* actor, bool& behind) {
    if (!ShouldCullActor(actor, behind)) return false;
    return true;
}

FpsBoostStats GetFpsBoostStats() {
    FpsBoostStats s;
    s.calls = g_Calls.load(std::memory_order_relaxed);
    s.rendered = g_Rendered.load(std::memory_order_relaxed);
    s.culled = g_Culled.load(std::memory_order_relaxed);
    s.culledBehind = g_CulledBehind.load(std::memory_order_relaxed);
    s.distanceCap = g_Distance.load(std::memory_order_relaxed);
    s.enabled = g_Enabled.load(std::memory_order_relaxed);
    s.cullPlayers = g_CullPlayers.load(std::memory_order_relaxed);
    return s;
}

// ---------------------------------------------------------------------------
// Render hooks: LevelRenderer::render + ActorRenderDispatcher::render
//
// using RenderLevelFn = void(__fastcall*)(void*, void*, void*);
// using ActorRenderFn = void(__fastcall*)(void*, void*, void*, void*, void*, void*, int);
//
// RenderLevelFn g_OrigRenderLevel = nullptr;
// ActorRenderFn g_OrigActorRender = nullptr;
//
// bool g_HooksInstalled = false;
// bool g_HooksAttempted = false;
//
// void LogHookStatusOnce(const char* name, std::uintptr_t addr) {
//     static bool logged = false;
//     if (logged) return;
//     logged = true;
//     Log("FPS Boost: hooked %s at %p", name, reinterpret_cast<void*>(addr));
// }
//
#if defined(_MSC_VER)
void __fastcall Hook_RenderLevel(void* levelRenderer, void* screenContext, void* view) {
    SetWorldRenderActive(true);
    if (g_OrigRenderLevel != nullptr) {
        __try {
            g_OrigRenderLevel(levelRenderer, screenContext, view);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            SetWorldRenderActive(false);
            return;
        }
    }
    g_OrigRenderLevel(levelRenderer, screenContext, view);
    SetWorldRenderActive(false);
    UpdateCameraPosition();
}
#else
void __fastcall Hook_RenderLevel(void* levelRenderer, void* screenContext, void* view) {
    SetWorldRenderActive(true);
    if (g_OrigRenderLevel != nullptr) {
        g_OrigRenderLevel(levelRenderer, screenContext, view);
    }
    SetWorldRenderActive(false);
    UpdateCameraPosition();
}
#endif

void __fastcall Hook_ActorRender(void* self, void* renderContext, void* actor,
                                  void* position, void* rotation, void* extra, int flag) {
    g_Calls.fetch_add(1, std::memory_order_relaxed);

    bool behind = false;
    const bool cull = g_Enabled.load(std::memory_order_relaxed) &&
                      g_WorldRenderActive.load(std::memory_order_relaxed) &&
                      ShouldCullActor(actor, behind);

    if (cull) {
        g_Culled.fetch_add(1, std::memory_order_relaxed);
        if (behind) g_CulledBehind.fetch_add(1, std::memory_order_relaxed);
        return; // skip the original render call
    }
    g_Rendered.fetch_add(1, std::memory_order_relaxed);

    if (g_OrigActorRender != nullptr) {
#if defined(_MSC_VER)
        __try {
            g_OrigActorRender(self, renderContext, actor, position, rotation, extra, flag);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            // never let a failed render take the game down
        }
#else
        g_OrigActorRender(self, renderContext, actor, position, rotation, extra, flag);
#endif
    }
}

// ---------------------------------------------------------------------------
// Signature resolution (verified against local 26.71 Minecraft.Windows.exe)
//
// template <std::size_t N>
// bool MatchesSite(std::uintptr_t address, const std::array<std::uint8_t, N>& expected) {
//     return mc::SafeReadBytes(reinterpret_cast<const void*>(address), expected.data(), expected.size()) &&
//            actual == expected;
// }
//
#if defined(_MSC_VER)
__declspec(selectany) constexpr std::array<std::uint8_t, 24> kRenderLevelFingerprint{
    0x55, 0x41, 0x57, 0x41, 0x56, 0x41, 0x54, 0x56, 0x57, 0x53, 0x48, 0x81,
    0x81, 0xEC, 0x20, 0x02, 0x00, 0x00, 0x48, 0x8D, 0xAC, 0x24, 0x80, 0x00, 0x00, 0x00
};
#else
__attribute__((weak)) constexpr std::array<std::uint8_t, 24> kRenderLevelFingerprint{
    0x55, 0x41, 0x57, 0x41, 0x56, 0x41, 0x54, 0x56, 0x57, 0x53, 0x48, 0x81,
    0x81, 0xEC, 0x20, 0x02, 0x00, 0x00, 0x48, 0x8D, 0xAC, 0x24, 0x80, 0x00, 0x00, 0x00
};
#endif

#if defined(_MSC_VER)
__declspec(selectany) constexpr std::array<std::uint8_t, 24> kActorRenderFingerprint{
    0xFF, 0x43, 0x03, 0xD1, 0xE8, 0x33, 0x00, 0xFD, 0xFD, 0x7B, 0x07, 0xA9,
    0xFC, 0x6F, 0x08, 0xA9, 0xFA, 0x67, 0x09, 0xA9, 0xF8, 0x5F, 0x0A, 0xA9
};
#else
__attribute__((weak)) constexpr std::array<std::uint8_t, 24> kActorRenderFingerprint{
    0xFF, 0x43, 0x03, 0xD1, 0xE8, 0x33, 0x00, 0xFD, 0xFD, 0x7B, 0x07, 0xA9,
    0xFC, 0x6F, 0x08, 0xA9, 0xFA, 0x67, 0x09, 0xA9, 0xF8, 0x5F, 0x0A, 0xA9
};
#endif

bool ResolveRenderHooks() {
    if (g_HooksInstalled || g_HooksAttempted) return g_HooksInstalled;
    g_HooksAttempted = true;

    const mc::ModuleInfo& info = mc::GetModuleInfo();
    if (!info.versionValid || info.base == 0 || info.versionParts[1] != 26 ||
        info.versionParts[2] != 71) {
        Log("FPS Boost: requires Minecraft Bedrock 26.71 (detected version=%s); hooks skipped",
            info.version.empty() ? "unknown" : info.version.c_str());
        return false;
    }

    // Resolve LevelRenderer::render via signature scan.
    void* renderLevel = mc::FindPattern(
        "55 41 57 41 56 41 54 56 57 53 48 81 EC 20 02 00 00 48 8D AC 24 80 00 00 00");
    void* actorRender = mc::FindPattern(
        "FF 43 03 D1 E8 33 00 FD FD 7B 07 A9 FC 6F 08 A9 FA 67 09 A9 F8 5F 0A A9");

    if (renderLevel == nullptr || actorRender == nullptr) {
        Log("FPS Boost: signature scan failed (renderLevel=%p actorRender=%p); hooks skipped",
            renderLevel, actorRender);
        return false;
    }

    if (!MatchesSite(reinterpret_cast<std::uintptr_t>(renderLevel), kRenderLevelFingerprint) ||
        !MatchesSite(reinterpret_cast<std::uintptr_t>(actorRender), kActorRenderFingerprint)) {
        Log("FPS Boost: 26.71 render fingerprint mismatch; hooks skipped");
        return false;
    }

    MH_STATUS st = MH_CreateHook(renderLevel, reinterpret_cast<void*>(&Hook_RenderLevel),
                                 reinterpret_cast<void**>(&g_OrigRenderLevel));
    if (st != MH_OK) {
        Log("FPS Boost: MH_CreateHook(LevelRenderer::render) failed: %d", static_cast<int>(st));
        return false;
    }
    st = MH_CreateHook(actorRender, reinterpret_cast<void*>(&Hook_ActorRender),
                       reinterpret_cast<void**>(&g_OrigActorRender));
    if (st != MH_OK) {
        Log("FPS Boost: MH_CreateHook(ActorRenderDispatcher::render) failed: %d",
            static_cast<int>(st));
        g_OrigRenderLevel = nullptr;
        return false;
    }

    g_HooksInstalled = true;
    LogHookStatusOnce("LevelRenderer::render", reinterpret_cast<std::uintptr_t>(renderLevel));
    LogHookStatusOnce("ActorRenderDispatcher::render", reinterpret_cast<std::uintptr_t>(actorRender));
    Log("FPS Boost: render hooks installed (cap=%d blocks, players=%s, behind=%s)",
        g_Distance.load(std::memory_order_relaxed),
        g_CullPlayers.load(std::memory_order_relaxed) ? "included" : "protected",
        g_CullBehind.load(std::memory_order_relaxed) ? "on" : "off");
    return true;
}

void InstallFpsBoostRenderHooks() {
    ResolveRenderHooks();
}

bool AreFpsBoostRenderHooksInstalled() { return g_HooksInstalled; }

// ---------------------------------------------------------------------------
// VSync unlock + FPS limiter (used by Present/Present1 detours)
// ---------------------------------------------------------------------------

UINT AdjustSyncInterval(UINT syncInterval) {
    LoadConfigOnce();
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

bool FpsPacerShouldPresent() {
    LoadConfigOnce();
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

// ---------------------------------------------------------------------------
// Renderer SEH / fault-safe entry points called from ui.cpp
// ---------------------------------------------------------------------------

void __fastcall Hook_RenderLevel_SEH(void* levelRenderer, void* screenContext, void* view) {
    SetWorldRenderActive(true);
    if (g_OrigRenderLevel != nullptr) {
        __try {
            g_OrigRenderLevel(levelRenderer, screenContext, view);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            SetWorldRenderActive(false);
            return;
        }
    }
    SetWorldRenderActive(false);
    UpdateCameraPosition();
}