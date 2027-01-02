#pragma once

namespace aetherium::sdk {

// ---------------------------------------------------------------------------
// Fullbright - gamma / ambient brightness override for Minecraft Bedrock 26.71.
//
// Hooks Options::GetGamma (RVA 0x2A8D8A0) with MinHook. When the module is
// enabled while a world is active, the detour returns at least the configured
// brightness floor (gamma 10.0 at 25% up to 25.0 at 100%, default 100%), so
// caves, night skies and underwater areas render fully lit. When disabled (or
// outside a world) the original vanilla gamma value is returned untouched -
// options.txt is never modified and no packets are sent.
//
// Because the override lives purely in the gamma getter response, other
// visual modules (such as Dynamic Lights) keep working normally and regain
// full control as soon as Fullbright is toggled off.
//
// Settings persist in %LOCALAPPDATA%\Aetherium\config.json:
//   fullbright_enabled, fullbright_brightness, fullbright_hotkey
// ---------------------------------------------------------------------------

inline constexpr int kFullbrightMinBrightness = 25;
inline constexpr int kFullbrightMaxBrightness = 100;
inline constexpr int kFullbrightDefaultBrightness = 100;
inline constexpr int kFullbrightDefaultHotkeyVk = 'G'; // 0 = unbound

// Installs the 26.71 Options::GetGamma detour. Must be called after
// MH_Initialize() and before MH_EnableHook(MH_ALL_HOOKS).
bool InstallFullbrightHooks();
bool AreFullbrightHooksInstalled();

// ---- Settings (thread-safe, persisted to JSON config) ----

bool IsFullbrightEnabled();
void SetFullbrightEnabled(bool enabled);

// Brightness percentage in [25, 100]. Default 100.
int GetFullbrightBrightness();
void SetFullbrightBrightness(int percent);

// Win32 virtual-key code for the optional toggle hotkey, or 0 for None.
int GetFullbrightHotkey();
void SetFullbrightHotkey(int virtualKey);

// Call once per rendered frame on the render thread. Edge-triggered toggle,
// gated to active gameplay input so it never fires while typing in chat,
// while the ClickGUI is open, or when the game is not focused/in a world.
void UpdateFullbrightHotkey();

} // namespace aetherium::sdk
