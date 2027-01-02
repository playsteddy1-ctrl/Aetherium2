// Fullbright - gamma / ambient brightness override for Minecraft Bedrock 26.71.
//
// Reverse-engineered hook site in Minecraft.Windows.exe 1.26.71.14:
//   Options::GetGamma (RVA 0x2A8D8A0): looks up option slot 0x32 through the
//   Options vtable slot 1, walks the override chain at +0x238 and loads the
//   float value from +0x18 into XMM0. The prologue (stack cookie + vtable
//   lookup) is fingerprint-verified before hooking.
//
// The detour never mutates game memory or options.txt. It simply raises the
// returned gamma to the configured floor while Fullbright is enabled and a
// world is active, and otherwise returns the original vanilla value.

#include "sdk/fullbright.h"

#include "config.h"
#include "input.h"
#include "log.h"
#include "mc/bedrock.h"
#include "mc/sdk.h"

#include <MinHook.h>
#include <windows.h>

#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>

namespace aetherium::sdk {
namespace {

// ---------------------------------------------------------------------------
// 26.71 hook site / fingerprint
// ---------------------------------------------------------------------------

constexpr std::uintptr_t kRvaOptionsGetGamma = 0x2A8D8A0ULL;

// First 32 bytes of Options::GetGamma (26.71).
constexpr std::array<std::uint8_t, 32> kGetGammaFingerprint{
    0x48, 0x83, 0xec, 0x38, 0x48, 0x8b, 0x05, 0xd5, 0xf9, 0xe5, 0x10, 0x48,
    0x31, 0xe0, 0x48, 0x89, 0x44, 0x24, 0x30, 0x48, 0x8b, 0x01, 0x48, 0x8b,
    0x40, 0x08, 0x48, 0x8d, 0x54, 0x24, 0x28, 0x41,
};

// Slider 25% -> gamma 10.0, slider 100% -> gamma 25.0 (linear).
constexpr float kMinOverrideGamma = 10.0f;
constexpr float kMaxOverrideGamma = 25.0f;

// ---------------------------------------------------------------------------
// Settings + JSON config persistence
// ---------------------------------------------------------------------------

std::atomic<bool> g_Enabled{false};
std::atomic<int> g_BrightnessPercent{kFullbrightDefaultBrightness};
std::atomic<int> g_HotkeyVk{kFullbrightDefaultHotkeyVk};

int ClampBrightness(int percent) {
    if (percent < kFullbrightMinBrightness) {
        return kFullbrightMinBrightness;
    }
    if (percent > kFullbrightMaxBrightness) {
        return kFullbrightMaxBrightness;
    }
    return percent;
}

bool IsBindableHotkey(int virtualKey) {
    if (virtualKey <= 0 || virtualKey > 255) {
        return false;
    }
    // Exclude mouse buttons (VK_LBUTTON..VK_XBUTTON2).
    if (virtualKey >= VK_LBUTTON && virtualKey <= VK_XBUTTON2) {
        return false;
    }
    return true;
}

bool ParseInt(const std::string& text, int& out) {
    if (text.empty()) {
        return false;
    }
    char* end = nullptr;
    const long value = std::strtol(text.c_str(), &end, 10);
    if (end == text.c_str()) {
        return false;
    }
    out = static_cast<int>(value);
    return true;
}

void LoadConfigOnce() {
    static std::once_flag once;
    std::call_once(once, []() {
        const std::string text = config::LoadText();
        if (text.empty()) {
            return;
        }
        std::string value;
        if (config::FindJsonValue(text, "fullbright_enabled", value)) {
            g_Enabled.store(value == "true", std::memory_order_relaxed);
        }
        int parsed = 0;
        if (config::FindJsonValue(text, "fullbright_brightness", value) && ParseInt(value, parsed)) {
            g_BrightnessPercent.store(ClampBrightness(parsed), std::memory_order_relaxed);
        }
        if (config::FindJsonValue(text, "fullbright_hotkey", value) && ParseInt(value, parsed)) {
            g_HotkeyVk.store(IsBindableHotkey(parsed) ? parsed : 0, std::memory_order_relaxed);
        }
        Log("Fullbright: loaded config (enabled=%d brightness=%d%% hotkey=%d)",
            g_Enabled.load(std::memory_order_relaxed) ? 1 : 0,
            g_BrightnessPercent.load(std::memory_order_relaxed),
            g_HotkeyVk.load(std::memory_order_relaxed));
    });
}

void SaveConfig() {
    std::string text = config::LoadText();
    config::SetFlatValue(text, "fullbright_enabled",
                         g_Enabled.load(std::memory_order_relaxed) ? "true" : "false");
    config::SetFlatValue(text, "fullbright_brightness",
                         std::to_string(g_BrightnessPercent.load(std::memory_order_relaxed)));
    config::SetFlatValue(text, "fullbright_hotkey", std::to_string(g_HotkeyVk.load(std::memory_order_relaxed)));
    if (!config::SaveText(text)) {
        Log("Fullbright: could not write config");
    }
}

float TargetGammaForPercent(int percent) {
    const int clamped = ClampBrightness(percent);
    const float t = static_cast<float>(clamped - kFullbrightMinBrightness) /
                    static_cast<float>(kFullbrightMaxBrightness - kFullbrightMinBrightness);
    return kMinOverrideGamma + t * (kMaxOverrideGamma - kMinOverrideGamma);
}

// ---------------------------------------------------------------------------
// Options::GetGamma detour (SEH-guarded call into the original game function)
// ---------------------------------------------------------------------------

using GetGammaFn = float(__fastcall*)(void*);

GetGammaFn g_OriginalGetGamma = nullptr;

float __fastcall Hook_OptionsGetGamma(void* options) {
    GetGammaFn originalFn = g_OriginalGetGamma;
    float original = 0.0f;
    bool originalOk = false;
#if defined(_MSC_VER)
    __try {
        if (originalFn != nullptr) {
            original = originalFn(options);
            originalOk = true;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        originalOk = false;
    }
#else
    if (originalFn != nullptr) {
        original = originalFn(options);
        originalOk = true;
    }
#endif

    const bool enabled = g_Enabled.load(std::memory_order_relaxed);
    if (!enabled || !input::IsInWorld()) {
        return originalOk ? original : 0.0f;
    }

    const float target = TargetGammaForPercent(g_BrightnessPercent.load(std::memory_order_relaxed));
    if (!originalOk || !std::isfinite(original)) {
        return target;
    }
    return original > target ? original : target;
}

template <std::size_t N>
bool MatchesSite(std::uintptr_t address, const std::array<std::uint8_t, N>& expected) {
    std::array<std::uint8_t, N> actual{};
    return mc::SafeReadBytes(reinterpret_cast<const void*>(address), actual.data(), actual.size()) &&
           actual == expected;
}

bool g_HooksInstalled = false;

} // namespace

// ---------------------------------------------------------------------------
// Public settings API
// ---------------------------------------------------------------------------

bool IsFullbrightEnabled() {
    LoadConfigOnce();
    return g_Enabled.load(std::memory_order_relaxed);
}

void SetFullbrightEnabled(bool enabled) {
    LoadConfigOnce();
    if (g_Enabled.load(std::memory_order_relaxed) == enabled) {
        return;
    }
    g_Enabled.store(enabled, std::memory_order_relaxed);
    SaveConfig();
    Log("Fullbright: %s", enabled ? "enabled" : "disabled");
}

int GetFullbrightBrightness() {
    LoadConfigOnce();
    return g_BrightnessPercent.load(std::memory_order_relaxed);
}

void SetFullbrightBrightness(int percent) {
    LoadConfigOnce();
    const int clamped = ClampBrightness(percent);
    if (g_BrightnessPercent.load(std::memory_order_relaxed) == clamped) {
        return;
    }
    g_BrightnessPercent.store(clamped, std::memory_order_relaxed);
    SaveConfig();
}

int GetFullbrightHotkey() {
    LoadConfigOnce();
    return g_HotkeyVk.load(std::memory_order_relaxed);
}

void SetFullbrightHotkey(int virtualKey) {
    LoadConfigOnce();
    const int normalized = IsBindableHotkey(virtualKey) ? virtualKey : 0;
    if (g_HotkeyVk.load(std::memory_order_relaxed) == normalized) {
        return;
    }
    g_HotkeyVk.store(normalized, std::memory_order_relaxed);
    SaveConfig();
    Log("Fullbright: hotkey set to VK 0x%02X", normalized);
}

void UpdateFullbrightHotkey() {
    LoadConfigOnce();
    const int vk = g_HotkeyVk.load(std::memory_order_relaxed);
    static int lastVk = -1;
    static bool wasDown = false;

    if (!IsBindableHotkey(vk)) {
        lastVk = vk;
        wasDown = false;
        return;
    }

    const bool down = input::RawKeyDown(vk);
    if (vk != lastVk) {
        // Freshly bound or loaded key: remember its current state so a held
        // key cannot synthesize an immediate toggle.
        lastVk = vk;
        wasDown = down;
        return;
    }

    const bool canToggle = input::IsGameplayInputActive() && input::IsInWorld();
    if (canToggle && down && !wasDown) {
        const bool next = !g_Enabled.load(std::memory_order_relaxed);
        g_Enabled.store(next, std::memory_order_relaxed);
        SaveConfig();
        Log("Fullbright: %s (hotkey)", next ? "enabled" : "disabled");
    }
    wasDown = down;
}

bool InstallFullbrightHooks() {
    LoadConfigOnce();
    if (g_HooksInstalled) {
        return true;
    }
    const mc::ModuleInfo& info = mc::GetModuleInfo();
    if (!info.versionValid || info.base == 0 || info.versionParts[1] != 26 || info.versionParts[2] != 71) {
        Log("Fullbright: requires Minecraft Bedrock 26.71 (detected version=%s); hook skipped",
            info.version.empty() ? "unknown" : info.version.c_str());
        return false;
    }

    const std::uintptr_t getGamma = info.base + kRvaOptionsGetGamma;
    if (!MatchesSite(getGamma, kGetGammaFingerprint)) {
        Log("Fullbright: 26.71 Options::GetGamma fingerprint mismatch; hook skipped");
        return false;
    }

    const MH_STATUS status = MH_CreateHook(
        reinterpret_cast<void*>(getGamma), reinterpret_cast<void*>(&Hook_OptionsGetGamma),
        reinterpret_cast<void**>(&g_OriginalGetGamma));
    if (status != MH_OK) {
        Log("Fullbright: MH_CreateHook(Options::GetGamma) failed: %d", static_cast<int>(status));
        g_OriginalGetGamma = nullptr;
        return false;
    }

    g_HooksInstalled = true;
    Log("Fullbright: 26.71 Options::GetGamma hook queued (target=%p, trampoline=%p)",
        reinterpret_cast<void*>(getGamma), reinterpret_cast<void*>(g_OriginalGetGamma));
    return true;
}

bool AreFullbrightHooksInstalled() {
    return g_HooksInstalled;
}

} // namespace aetherium::sdk
