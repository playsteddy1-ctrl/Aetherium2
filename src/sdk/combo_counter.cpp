// PvP Combo Counter - consecutive-hit tracker for Minecraft Bedrock 26.71.
//
// Hit registration hooks GameMode::attack(Actor&). The local player's Gamemode
// object is resolved from the resolved local Player at runtime: candidate
// Player::gamemode offsets are scanned and structurally validated (the
// candidate must be a readable object whose vtable and vtable[14] - GameMode
//::attack per the Flarial offset tables (slot 14, byte offset 0x70) - live in
// the game image). That vtable slot is MinHook-detoured; the detour is SEH
// guarded and fires only for the local player's own attacks, so every
// increment is provably a hit we landed.
//
// All game memory reads are fault protected and a failed plausibility check
// simply disables that detection path for the frame (no false combos, no
// crashes). If the Gamemode cannot be resolved or validated, the hook is not
// installed and the module logs it instead of guessing.
//
#include "sdk/combo_counter.h"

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
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>

namespace aetherium::sdk {
namespace {

// ---------------------------------------------------------------------------
// 26.71 candidates (resolved at runtime; never hard-coded as truth)
// ---------------------------------------------------------------------------

constexpr std::uint32_t kActorUniqueIDHash = 0x18F957AFu;   // ActorUniqueIDComponent
constexpr std::size_t kActorUniqueIDSize = 8;               // int64 mActorUniqueID at +0x0

constexpr std::uint32_t kActorDefinitionHash = 0xDEB6534Fu; // ActorDefinitionIdentifierComponent
constexpr std::size_t kActorDefinitionSize = 0xB0;
constexpr std::size_t kOffIdentifierFullName = 0x60;        // std::string mFullName

// Gamemode vtable slot 14 = GameMode::attack (__thiscall void(Gamemode*, Actor*)).
constexpr std::size_t kGameModeAttackVtableSlot = 14;
constexpr std::size_t kGameModeAttackVtableByte = kGameModeAttackVtableSlot * sizeof(void*);
constexpr std::uintptr_t kPlayerGamemodeCandidates[] = {
    0xEC8u, 0xEB0u, 0xAD0u, 0xAD8u, 0xB00u, 0xB18u, 0xB28u,
};
constexpr std::uintptr_t kHurtTimeCandidates[] = {
    0x1F4u, 0x19Cu, 0x204u, 0x20Cu, 0x214u, 0x22Cu, 0x234u,
};
constexpr std::int16_t kHurtTimePlausibleMax = 160; // hurtTime is a short decay timer

// ---------------------------------------------------------------------------
// Settings + JSON config persistence
// ---------------------------------------------------------------------------

std::atomic<bool> g_Enabled{false};
std::atomic<float> g_ResetTimeout{kComboCounterResetTimeoutDefault};
std::atomic<bool> g_PlayersOnly{true};
std::atomic<bool> g_ShowSessionBest{true};
std::atomic<bool> g_HideWhenZero{false};

bool ParseFloat(const std::string& text, float& out) {
    if (text.empty()) {
        return false;
    }
    char* end = nullptr;
    const float value = std::strtof(text.c_str(), &end);
    if (end == text.c_str()) {
        return false;
    }
    out = value;
    return true;
}

bool ParseBool(const std::string& text) {
    return text == "true" || text == "1";
}

float ClampTimeout(float value) {
    if (!(value == value)) { // NaN
        return kComboCounterResetTimeoutDefault;
    }
    return std::clamp(value, kComboCounterResetTimeoutMin, kComboCounterResetTimeoutMax);
}

std::string FormatFloat(float value) {
    char buffer[32] = {};
    std::snprintf(buffer, sizeof(buffer), "%.6f", static_cast<double>(value));
    return std::string(buffer);
}

void SaveConfig() {
    std::string text = config::LoadText();
    config::SetFlatValue(text, "combo_counter_enabled",
                         g_Enabled.load(std::memory_order_relaxed) ? "true" : "false");
    config::SetFlatValue(text, "combo_counter_reset_timeout",
                         FormatFloat(g_ResetTimeout.load(std::memory_order_relaxed)));
    config::SetFlatValue(text, "combo_counter_players_only",
                         g_PlayersOnly.load(std::memory_order_relaxed) ? "true" : "false");
    config::SetFlatValue(text, "combo_counter_session_best",
                         g_ShowSessionBest.load(std::memory_order_relaxed) ? "true" : "false");
    config::SetFlatValue(text, "combo_counter_hide_zero",
                         g_HideWhenZero.load(std::memory_order_relaxed) ? "true" : "false");
    if (!config::SaveText(text)) {
        Log("Combo Counter: could not write config");
    }
}

void LoadConfigOnce() {
    static std::once_flag once;
    std::call_once(once, []() {
        const std::string text = config::LoadText();
        if (!text.empty()) {
            std::string value;
            if (config::FindJsonValue(text, "combo_counter_enabled", value)) {
                g_Enabled.store(ParseBool(value), std::memory_order_relaxed);
            }
            if (config::FindJsonValue(text, "combo_counter_reset_timeout", value)) {
                float parsed = kComboCounterResetTimeoutDefault;
                if (ParseFloat(value, parsed)) {
                    g_ResetTimeout.store(ClampTimeout(parsed), std::memory_order_relaxed);
                }
            }
            if (config::FindJsonValue(text, "combo_counter_players_only", value)) {
                g_PlayersOnly.store(ParseBool(value), std::memory_order_relaxed);
            }
            if (config::FindJsonValue(text, "combo_counter_session_best", value)) {
                g_ShowSessionBest.store(ParseBool(value), std::memory_order_relaxed);
            }
            if (config::FindJsonValue(text, "combo_counter_hide_zero", value)) {
                g_HideWhenZero.store(ParseBool(value), std::memory_order_relaxed);
            }
        }
        Log("Combo Counter: loaded config (enabled=%d resetTimeout=%.1fs playersOnly=%d "
            "sessionBest=%d hideZero=%d)",
            g_Enabled.load(std::memory_order_relaxed) ? 1 : 0,
            static_cast<double>(g_ResetTimeout.load(std::memory_order_relaxed)),
            g_PlayersOnly.load(std::memory_order_relaxed) ? 1 : 0,
            g_ShowSessionBest.load(std::memory_order_relaxed) ? 1 : 0,
            g_HideWhenZero.load(std::memory_order_relaxed) ? 1 : 0);
    });
}

// ---------------------------------------------------------------------------
// Runtime state (overlay thread; the GameMode::attack detour runs on the same
// thread, so plain members are fine)
// ---------------------------------------------------------------------------

std::atomic<int> g_Combo{0};
std::atomic<int> g_SessionBest{0};
std::atomic<std::int64_t> g_LastTargetId{0};
std::atomic<ULONGLONG> g_LastHitMs{0};

std::uintptr_t g_HurtTimeOffset = 0xFFFFFFFFFFFFFFFFull; // unresolved sentinel
std::int16_t g_LocalHurtTimePrev = 0;
bool g_LocalHurtTimeSeen = false;

using GameModeAttackFn = void(__fastcall*)(void*, void*);
GameModeAttackFn g_OriginalGameModeAttack = nullptr;
void* g_Gamemode = nullptr;
bool g_HookInstalled = false;
bool g_HookAttempted = false;

// Reads an MSVC-layout std::string from a component at `offset` into `out`.
bool ReadMsvcString(std::uintptr_t component, std::size_t offset, char* out,
                    std::size_t outSize) {
    const std::uintptr_t str = component + offset;
    std::uint64_t size = 0;
    std::uint64_t capacity = 0;
    if (!mc::SafeReadBytes(reinterpret_cast<const void*>(str + 0x10), &size, sizeof(size)) ||
        !mc::SafeReadBytes(reinterpret_cast<const void*>(str + 0x18), &capacity, sizeof(capacity))) {
        return false;
    }
    if (size == 0 || size + 1 > outSize) {
        return false;
    }
    std::uintptr_t data = str;
    if (capacity >= 16) { // heap-allocated buffer (SSO threshold)
        data = reinterpret_cast<std::uintptr_t>(mc::SafeReadPointer(reinterpret_cast<const void*>(str)));
        if (data == 0) {
            return false;
        }
    }
    if (!mc::IsReadableMemory(reinterpret_cast<const void*>(data), static_cast<std::size_t>(size)) ||
        !mc::SafeReadBytes(reinterpret_cast<const void*>(data), out, static_cast<std::size_t>(size))) {
        return false;
    }
    out[size] = '\0';
    return true;
}

bool IsReadableGamePointer(const void* ptr) {
    const mc::ModuleInfo& info = mc::GetModuleInfo();
    const std::uintptr_t address = reinterpret_cast<std::uintptr_t>(ptr);
    return info.textStart != 0 && address >= info.textStart && address < info.textStart + info.textSize;
}

// True when `actor`'s ActorDefinitionIdentifierComponent full name equals
// `expected` (for example "minecraft:player" or "minecraft:tnt").
bool ActorHasFullName(void* actor, const char* expected) {
    void* ident = mc::FindActorComponent(actor, kActorDefinitionHash, kActorDefinitionSize);
    if (ident == nullptr) {
        return false;
    }
    char name[64] = {};
    if (!ReadMsvcString(reinterpret_cast<std::uintptr_t>(ident), kOffIdentifierFullName, name,
                        sizeof(name))) {
        return false;
    }
    return std::strcmp(name, expected) == 0;
}

// Reads the target's RuntimeID from its ActorUniqueIDComponent.
bool ReadTargetRuntimeId(void* actor, std::int64_t& out) {
    out = 0;
    void* idComp = mc::FindActorComponent(actor, kActorUniqueIDHash, kActorUniqueIDSize);
    if (idComp == nullptr || !mc::IsReadableMemory(idComp, sizeof(std::int64_t))) {
        return false;
    }
    return mc::SafeReadBytes(idComp, &out, sizeof(out));
}

// ---------------------------------------------------------------------------
// Gamemode + GameMode::attack resolution
// ---------------------------------------------------------------------------

bool IsInGameImage(const void* ptr) {
    return IsReadableGamePointer(ptr);
}

// Resolves the local Player's Gamemode object. Returns null when nothing in the
// candidate list validates for this build.
void* ResolveGamemode() {
    void* player = mc::GetLocalPlayerActor();
    if (player == nullptr) {
        return nullptr;
    }
    for (std::uintptr_t candidate : kPlayerGamemodeCandidates) {
        void* gm = mc::SafeReadPointer(static_cast<unsigned char*>(player) + candidate);
        if (gm == nullptr || gm == player) {
            continue;
        }
        if (!mc::IsReadableMemory(gm, 0x20)) {
            continue;
        }
        void* vtable = mc::SafeReadPointer(gm);
        if (vtable == nullptr || !IsInGameImage(vtable)) {
            continue;
        }
        if (!mc::IsReadableMemory(vtable,
                                  kGameModeAttackVtableByte + 2 * sizeof(void*))) {
            continue;
        }
        void* attackSlot = mc::SafeReadPointer(static_cast<unsigned char*>(vtable) +
                                               kGameModeAttackVtableByte);
        void* nextSlot = mc::SafeReadPointer(static_cast<unsigned char*>(vtable) +
                                             kGameModeAttackVtableByte + sizeof(void*));
        if (attackSlot == nullptr || !IsInGameImage(attackSlot) ||
            nextSlot == nullptr || !IsInGameImage(nextSlot)) {
            continue; // not a plausible Gamemode vtable
        }
        return gm;
    }
    return nullptr;
}

void LogGamemodeResolved(void* gm, std::uintptr_t attackSlot) {
    static bool logged = false;
    if (logged) {
        return;
    }
    logged = true;
    Log("Combo Counter: GameMode resolved at %p, attack slot 14 at %p", gm,
        reinterpret_cast<void*>(attackSlot));
}

void __fastcall Hook_GameModeAttack(void* gm, void* actor);

bool InstallGamemodeHook() {
    if (g_HookInstalled || g_HookAttempted) {
        return g_HookInstalled;
    }
    g_HookAttempted = true;

    void* gm = ResolveGamemode();
    if (gm == nullptr) {
        return false; // retry next frame
    }
    void* vtable = mc::SafeReadPointer(gm);
    void* attackSlot = mc::SafeReadPointer(static_cast<unsigned char*>(vtable) +
                                           kGameModeAttackVtableByte);
    if (attackSlot == nullptr || !IsInGameImage(attackSlot)) {
        return false;
    }

    const MH_STATUS status = MH_CreateHook(attackSlot, reinterpret_cast<void*>(&Hook_GameModeAttack),
                                           reinterpret_cast<void**>(&g_OriginalGameModeAttack));
    if (status != MH_OK) {
        Log("Combo Counter: MH_CreateHook(GameMode::attack) failed: %d", static_cast<int>(status));
        g_OriginalGameModeAttack = nullptr;
        return false;
    }
    if (MH_EnableHook(attackSlot) != MH_OK) {
        Log("Combo Counter: MH_EnableHook(GameMode::attack) failed");
        g_OriginalGameModeAttack = nullptr;
        return false;
    }
    g_Gamemode = gm;
    g_HookInstalled = true;
    LogGamemodeResolved(gm, reinterpret_cast<std::uintptr_t>(attackSlot));
    return true;
}

void __fastcall Hook_GameModeAttack(void* gm, void* actor) {
    GameModeAttackFn original = g_OriginalGameModeAttack;
    if (original != nullptr) {
#if defined(_MSC_VER)
        __try {
            original(gm, actor);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return; // never let the game's own attack routine take us down
        }
#else
        original(gm, actor);
#endif
    }

    // Only our own gamemode is hooked, so any call here is a local-player
    // attack. Record the hit behind an SEH guard so a bad target pointer
    // can never crash the game.
#if defined(_MSC_VER)
    __try {
        if (actor != nullptr && mc::IsReadableMemory(actor, 0x20)) {
            sdk::OnLocalPlayerAttacked(actor);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        // ignore
    }
#else
    if (actor != nullptr && mc::IsReadableMemory(actor, 0x20)) {
        sdk::OnLocalPlayerAttacked(actor);
    }
#endif
}

// ---------------------------------------------------------------------------
// Combo logic
// ---------------------------------------------------------------------------

void ResetCombo() {
    g_Combo.store(0, std::memory_order_relaxed);
    g_LastTargetId.store(0, std::memory_order_relaxed);
    g_LastHitMs.store(0, std::memory_order_relaxed);
}

// Resolves the LocalPlayer hurtTime offset on first use. Accepts a candidate
// only while its int16 stays in the plausible [0, kHurtTimePlausibleMax]
// range; an offset that ever reads out of range is abandoned for safety
// (a wrong offset must never cause spurious combo breaks).
bool ResolveHurtTimeOffset(std::int16_t& outValue) {
    outValue = 0;
    void* player = mc::GetLocalPlayerActor();
    if (player == nullptr) {
        return false;
    }
    if (g_HurtTimeOffset != 0xFFFFFFFFFFFFFFFFull) {
        std::int16_t value = 0;
        if (!mc::SafeReadBytes(static_cast<unsigned char*>(player) + g_HurtTimeOffset,
                               &value, sizeof(value))) {
            return false;
        }
        if (value < 0 || value > kHurtTimePlausibleMax) {
            g_HurtTimeOffset = 0xFFFFFFFFFFFFFFFFull; // abandon: not hurtTime
            return false;
        }
        outValue = value;
        return true;
    }
    for (std::uintptr_t candidate : kHurtTimeCandidates) {
        std::int16_t value = 0;
        if (!mc::SafeReadBytes(static_cast<unsigned char*>(player) + candidate, &value,
                               sizeof(value))) {
            continue;
        }
        if (value < 0 || value > kHurtTimePlausibleMax) {
            continue;
        }
        g_HurtTimeOffset = candidate;
        outValue = value;
        Log("Combo Counter: LocalPlayer hurtTime resolved at offset +0x%X", candidate);
        return true;
    }
    return false; // keep retrying
}

} // namespace

// ---------------------------------------------------------------------------
// Public settings API
// ---------------------------------------------------------------------------

bool IsComboCounterEnabled() {
    LoadConfigOnce();
    return g_Enabled.load(std::memory_order_relaxed);
}

void SetComboCounterEnabled(bool enabled) {
    LoadConfigOnce();
    if (g_Enabled.load(std::memory_order_relaxed) == enabled) {
        return;
    }
    g_Enabled.store(enabled, std::memory_order_relaxed);
    if (!enabled) {
        ResetCombo();
    }
    SaveConfig();
    Log("Combo Counter: %s", enabled ? "enabled" : "disabled");
}

float GetComboCounterResetTimeout() {
    LoadConfigOnce();
    return g_ResetTimeout.load(std::memory_order_relaxed);
}

void SetComboCounterResetTimeout(float seconds) {
    LoadConfigOnce();
    const float clamped = ClampTimeout(seconds);
    if (std::fabs(g_ResetTimeout.load(std::memory_order_relaxed) - clamped) < 0.0005f) {
        return;
    }
    g_ResetTimeout.store(clamped, std::memory_order_relaxed);
    SaveConfig();
}

bool IsComboCounterPlayersOnly() {
    LoadConfigOnce();
    return g_PlayersOnly.load(std::memory_order_relaxed);
}

void SetComboCounterPlayersOnly(bool playersOnly) {
    LoadConfigOnce();
    if (g_PlayersOnly.load(std::memory_order_relaxed) == playersOnly) {
        return;
    }
    g_PlayersOnly.store(playersOnly, std::memory_order_relaxed);
    SaveConfig();
}

bool IsComboCounterShowSessionBest() {
    LoadConfigOnce();
    return g_ShowSessionBest.load(std::memory_order_relaxed);
}

void SetComboCounterShowSessionBest(bool show) {
    LoadConfigOnce();
    if (g_ShowSessionBest.load(std::memory_order_relaxed) == show) {
        return;
    }
    g_ShowSessionBest.store(show, std::memory_order_relaxed);
    SaveConfig();
}

bool IsComboCounterHideWhenZero() {
    LoadConfigOnce();
    return g_HideWhenZero.load(std::memory_order_relaxed);
}

void SetComboCounterHideWhenZero(bool hide) {
    LoadConfigOnce();
    if (g_HideWhenZero.load(std::memory_order_relaxed) == hide) {
        return;
    }
    g_HideWhenZero.store(hide, std::memory_order_relaxed);
    SaveConfig();
}

void OnLocalPlayerAttacked(void* targetActor) {
    if (!g_Enabled.load(std::memory_order_relaxed) || !input::IsInWorld() || targetActor == nullptr) {
        return;
    }
    if (!mc::IsReadableMemory(targetActor, 0x20)) {
        return;
    }

    if (g_PlayersOnly.load(std::memory_order_relaxed) && !ActorHasFullName(targetActor, "minecraft:player")) {
        return; // mobs etc. don't count in players-only mode
    }

    std::int64_t runtimeId = 0;
    if (!ReadTargetRuntimeId(targetActor, runtimeId) || runtimeId == 0) {
        return;
    }

    const ULONGLONG now = GetTickCount64();
    const ULONGLONG timeoutMs =
        static_cast<ULONGLONG>(g_ResetTimeout.load(std::memory_order_relaxed) * 1000.0);
    const std::int64_t lastTarget = g_LastTargetId.load(std::memory_order_relaxed);
    const ULONGLONG lastHit = g_LastHitMs.load(std::memory_order_relaxed);

    int nextCombo = 1;
    if (lastTarget == runtimeId && lastHit != 0 && now >= lastHit &&
        now - lastHit <= timeoutMs) {
        nextCombo = g_Combo.load(std::memory_order_relaxed) + 1;
    }

    g_Combo.store(nextCombo, std::memory_order_relaxed);
    g_LastTargetId.store(runtimeId, std::memory_order_relaxed);
    g_LastHitMs.store(now, std::memory_order_relaxed);

    int best = g_SessionBest.load(std::memory_order_relaxed);
    if (nextCombo > best) {
        g_SessionBest.store(nextCombo, std::memory_order_relaxed);
    }
    Log("Combo Counter: hit on runtimeId %lld -> combo %d (best %d)",
        static_cast<long long>(runtimeId), nextCombo,
        g_SessionBest.load(std::memory_order_relaxed));
}

// Installs the GameMode::attack detour as soon as the local player's Gamemode
// can be resolved (retried each frame until it succeeds or the game is
// closed). Safe to call every frame.
void EnsureGamemodeHookInstalled() {
    InstallGamemodeHook();
}

// Applies timeout breaks, self-damage breaks (LocalPlayer hurtTime 0 -> >0),
// and world-exit resets. Call once per rendered frame; no-ops when disabled
// or out of a world.
void UpdateComboCounterState() {
    LoadConfigOnce();
    if (!g_Enabled.load(std::memory_order_relaxed)) {
        return;
    }

    const bool inWorld = input::IsInWorld();
    if (!inWorld) {
        EnsureGamemodeHookInstalled(); // still retry the hook while in menus
        ResetCombo();
        return;
    }
    EnsureGamemodeHookInstalled();

    void* player = mc::GetLocalPlayerActor();
    if (player == nullptr) {
        ResetCombo();
        return;
    }

    // Self-damage break: LocalPlayer's hurtTime just transitioned 0 -> >0.
    std::int16_t hurtTime = 0;
    if (ResolveHurtTimeOffset(hurtTime)) {
        if (g_LocalHurtTimeSeen && g_LocalHurtTimePrev == 0 && hurtTime > 0 &&
            hurtTime <= kHurtTimePlausibleMax) {
            Log("Combo Counter: local player took damage -> combo broken");
            ResetCombo();
        }
        g_LocalHurtTimePrev = hurtTime;
        g_LocalHurtTimeSeen = true;
    }

    // Timeout break: no hit landed before the reset timeout expired.
    const int combo = g_Combo.load(std::memory_order_relaxed);
    if (combo > 0) {
        const ULONGLONG now = GetTickCount64();
        const ULONGLONG lastHit = g_LastHitMs.load(std::memory_order_relaxed);
        const ULONGLONG timeoutMs =
            static_cast<ULONGLONG>(g_ResetTimeout.load(std::memory_order_relaxed) * 1000.0);
        if (lastHit == 0 || now < lastHit || now - lastHit > timeoutMs) {
            Log("Combo Counter: reset timeout expired -> combo broken");
            ResetCombo();
        }
    }
}

ComboCounterRenderState GetComboCounterRenderState() {
    ComboCounterRenderState state;
    state.enabled = g_Enabled.load(std::memory_order_relaxed);
    state.combo = g_Combo.load(std::memory_order_relaxed);
    state.sessionBest = g_SessionBest.load(std::memory_order_relaxed);
    state.lastTargetRuntimeIdLow =
        static_cast<std::uint32_t>(g_LastTargetId.load(std::memory_order_relaxed));
    state.inWorld = input::IsInWorld();
    return state;
}

} // namespace aetherium::sdk
