#pragma once

#include <cstdint>

namespace aetherium::sdk {

// ---------------------------------------------------------------------------
// PvP Combo Counter - consecutive-hit tracker for Minecraft Bedrock 26.71.
//
// Hit registration hooks GameMode::attack(Actor&): the local player's
// Gamemode object is resolved from the resolved local Player at runtime
// (candidate Player::gamemode offsets are scanned and structurally validated:
// the candidate pointer must be a readable object whose vtable lives in the
// game image), and vtable slot 14 (Actor::hurtTime-era GameMode::attack per
// the Flarial offset tables, byte offset 0x70) is MinHook-detoured. The
// detour is SEH guarded and fires only for the local player's own attacks,
// so every increment is provably a hit we landed.
//
// 26.71 reads (all fault protected):
//   * LocalPlayer: mc::GetLocalPlayerActor() (ClientInstance vtable slot
//     probe, SEH guarded).
//   * Gamemode: Player::gamemode candidate offset scan (0xEC8/0xEB0/0xAD0/
//     0xAD8/0xB00/0xB18/0xB28), vtable slot 14 = attack.
//   * Target RuntimeID: ActorUniqueIDComponent (FNV-1a 0x18F957AF, 8 bytes,
//     int64 mActorUniqueID at +0x0).
//   * Player-vs-mob filter: ActorDefinitionIdentifierComponent (0xDEB6534F)
//     mFullName std::string at +0x60 == "minecraft:player".
//   * LocalPlayer hurtTime for the self-damage break: best-effort candidate
//     offset scan (0x1F4/0x19C/0x204/0x20C/0x214/0x22C/0x234); an offset is
//     accepted only while its int16 stays in the plausible [0, 160] range, so
//     a wrong offset silently disables self-damage breaks instead of causing
//     spurious resets.
//
// Combo rules:
//   * Same target RuntimeID within the reset timeout: m_CurrentCombo++.
//   * New target: m_CurrentCombo = 1, m_LastTargetId updated.
//   * LocalPlayer takes damage (hurtTime 0 -> >0): m_CurrentCombo = 0.
//   * No hit before the reset timeout expires (default 3.0s): m_CurrentCombo = 0.
//   * Leaving a world (LocalPlayer* == nullptr): m_CurrentCombo = 0.
//   * m_SessionBestCombo = max ever this session.
//
// Settings persist in %LOCALAPPDATA%\Aetherium\config.json:
//   combo_counter_enabled, combo_counter_reset_timeout,
//   combo_counter_players_only, combo_counter_session_best,
//   combo_counter_hide_zero
// ---------------------------------------------------------------------------

inline constexpr float kComboCounterResetTimeoutMin = 1.5f; // seconds
inline constexpr float kComboCounterResetTimeoutMax = 6.0f; // seconds
inline constexpr float kComboCounterResetTimeoutDefault = 3.0f;

// ---- Settings (thread-safe, persisted to JSON config) ----

bool IsComboCounterEnabled();
void SetComboCounterEnabled(bool enabled);

float GetComboCounterResetTimeout();
void SetComboCounterResetTimeout(float seconds);

bool IsComboCounterPlayersOnly();
void SetComboCounterPlayersOnly(bool playersOnly);

bool IsComboCounterShowSessionBest();
void SetComboCounterShowSessionBest(bool show);

bool IsComboCounterHideWhenZero();
void SetComboCounterHideWhenZero(bool hide);

// Installs the GameMode::attack detour as soon as the local player's Gamemode
// can be resolved (retried each frame until it succeeds). Safe to call every
// frame; no-ops once installed.
void EnsureGamemodeHookInstalled();

// ---- Combat event integration (called from the GameMode::attack detour) ----

// Register a hit the local player just landed on `targetActor`. The detour
// passes the target; this classifies it (players only, RuntimeID identity)
// and updates the combo state. Safe to call with null/invalid actors.
void OnLocalPlayerAttacked(void* targetActor);

// ---- Per-frame update (overlay thread, once per frame) ----

// Applies timeout and self-damage breaks. Call once per rendered frame while
// in a world; no-ops when disabled or out of a world.
void UpdateComboCounterState();

// ---- Render state ----

struct ComboCounterRenderState {
    bool enabled = false;
    int combo = 0;              // current streak
    int sessionBest = 0;        // best streak this session
    int lastTargetRuntimeIdLow = 0; // low 32 bits of the last target's RuntimeID
    bool inWorld = false;
};

ComboCounterRenderState GetComboCounterRenderState();

} // namespace aetherium::sdk
