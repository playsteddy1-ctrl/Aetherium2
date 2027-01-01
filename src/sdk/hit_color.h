#pragma once

namespace aetherium::sdk {

// ---------------------------------------------------------------------------
// Hit Color - customizable RGBA damage flash tint for Minecraft Bedrock 26.71
//
// Hooks ActorRender::Extract's hurt-overlay color path with three MinHook
// mid-instruction detours (OverlayActor / OverlayColor / OverlayStore) and
// overrides the tint only for entities whose MobHurtTimeComponent is > 0.
// When disabled (or the entity is not damaged / filtered out) the original
// vanilla red flash is left untouched.
// ---------------------------------------------------------------------------

inline constexpr float kHitColorMinOpacity = 0.05f;
inline constexpr float kHitColorMaxOpacity = 1.00f;

// Installs the three 26.71 mid-function detours. Must be called after
// MH_Initialize() and before MH_EnableHook(MH_ALL_HOOKS).
bool InstallHitColorHooks();
bool AreHitColorHooksInstalled();

// ---- Settings (thread-safe, persisted to %LOCALAPPDATA%\Aetherium\config.json) ----

bool IsHitColorEnabled();
void SetHitColorEnabled(bool enabled);

bool IsHitColorPlayersOnly();
void SetHitColorPlayersOnly(bool playersOnly);

// RGBA in 0..1. Alpha is clamped to [0.05, 1.00].
void GetHitColor(float outRgba[4]);
void SetHitColor(float r, float g, float b, float a);

float GetHitColorOpacity();
void SetHitColorOpacity(float alpha);

} // namespace aetherium::sdk
