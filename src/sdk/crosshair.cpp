// Custom Crosshair - 15 x 15 RGBA pixel crosshair for Minecraft Bedrock 26.71.
//
// Reverse-engineered vanilla hook site in Minecraft.Windows.exe 1.26.71.14:
//   CursorRenderer::Render (RVA 0xE66EE90): renders the vanilla HUD crosshair.
//   The 32-byte prologue is verified against the known 26.71 image before the
//   MinHook detour is queued. The detour cancels the vanilla call while the
//   custom crosshair is active and the user enabled Hide Vanilla Crosshair;
//   when the original must run, the call is wrapped in an SEH guard.

#include "sdk/crosshair.h"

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
#include <cstring>
#include <mutex>
#include <string>

namespace aetherium::sdk {
namespace {

// ---------------------------------------------------------------------------
// 26.71 hook site / fingerprint
// ---------------------------------------------------------------------------

constexpr std::uintptr_t kRvaCursorRendererRender = 0xE66EE90ULL;

// First 32 bytes of CursorRenderer::Render (26.71).
constexpr std::array<std::uint8_t, 32> kCursorRendererFingerprint{
    0x55, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57, 0x53, 0x48, 0x81, 0xec, 0xf8,
    0x04, 0x00, 0x00, 0x48, 0x8d, 0xac, 0x24, 0x80, 0x00, 0x00, 0x00, 0x0f, 0x29, 0xb5, 0x60, 0x04,
};

// ---------------------------------------------------------------------------
// Settings + JSON config persistence
// ---------------------------------------------------------------------------

std::atomic<bool> g_Enabled{false};
std::atomic<float> g_PixelSize{kCrosshairDefaultPixelSize};
std::atomic<bool> g_HideVanilla{true};
std::atomic<bool> g_ShowInThirdPerson{false};
std::atomic<bool> g_DynamicAttackScale{false};
std::atomic<int> g_CachedPerspective{-1};
std::array<std::atomic<std::uint32_t>, kCrosshairPixelCount> g_Grid{};

constexpr std::uint32_t PackRgba(std::uint8_t r, std::uint8_t g, std::uint8_t b, std::uint8_t a = 255) {
    return (static_cast<std::uint32_t>(r) << 24) | (static_cast<std::uint32_t>(g) << 16) |
           (static_cast<std::uint32_t>(b) << 8) | static_cast<std::uint32_t>(a);
}

std::uint32_t NormalizePixel(std::uint32_t rgba) {
    return (rgba & 0xFFu) == 0u ? 0u : rgba;
}

void PutPixel(CrosshairGrid& grid, int x, int y, std::uint32_t rgba) {
    if (x < 0 || x >= kCrosshairGridSize || y < 0 || y >= kCrosshairGridSize) {
        return;
    }
    grid[static_cast<std::size_t>(y * kCrosshairGridSize + x)] = NormalizePixel(rgba);
}

void AddOutline(CrosshairGrid& grid, std::uint32_t outlineColor) {
    const CrosshairGrid source = grid;
    for (int y = 0; y < kCrosshairGridSize; ++y) {
        for (int x = 0; x < kCrosshairGridSize; ++x) {
            const std::size_t index = static_cast<std::size_t>(y * kCrosshairGridSize + x);
            if ((source[index] & 0xFFu) != 0u) {
                continue;
            }
            bool adjacent = false;
            for (int dy = -1; dy <= 1 && !adjacent; ++dy) {
                for (int dx = -1; dx <= 1; ++dx) {
                    if (dx == 0 && dy == 0) {
                        continue;
                    }
                    const int nx = x + dx;
                    const int ny = y + dy;
                    if (nx < 0 || nx >= kCrosshairGridSize || ny < 0 || ny >= kCrosshairGridSize) {
                        continue;
                    }
                    if ((source[static_cast<std::size_t>(ny * kCrosshairGridSize + nx)] & 0xFFu) != 0u) {
                        adjacent = true;
                        break;
                    }
                }
            }
            if (adjacent) {
                grid[index] = NormalizePixel(outlineColor);
            }
        }
    }
}

CrosshairGrid BuildCrimsonX() {
    CrosshairGrid grid{};
    const std::uint32_t crimson = PackRgba(0xEF, 0x44, 0x44);
    const int center = kCrosshairGridCenter;
    for (int d = 1; d <= 6; ++d) {
        PutPixel(grid, center - d, center - d, crimson);
        PutPixel(grid, center + d, center - d, crimson);
        PutPixel(grid, center - d, center + d, crimson);
        PutPixel(grid, center + d, center + d, crimson);
    }
    return grid;
}

CrosshairGrid BuildClassicPvpPlus() {
    CrosshairGrid grid{};
    const std::uint32_t white = PackRgba(0xF8, 0xFA, 0xFC);
    const std::uint32_t black = PackRgba(0x09, 0x09, 0x0B);
    const int center = kCrosshairGridCenter;
    for (int i = center - 4; i <= center + 4; ++i) {
        PutPixel(grid, center, i, white);
        PutPixel(grid, i, center, white);
    }
    AddOutline(grid, black);
    return grid;
}

CrosshairGrid BuildPrecisionDotBrackets() {
    CrosshairGrid grid{};
    const std::uint32_t crimson = PackRgba(0xEF, 0x44, 0x44);
    const std::uint32_t silver = PackRgba(0xCB, 0xD5, 0xE1);
    const int center = kCrosshairGridCenter;
    PutPixel(grid, center, center, crimson);

    // Four corner brackets, each a 3-cell arm pair pointing toward the center.
    PutPixel(grid, 2, 2, silver);
    PutPixel(grid, 3, 2, silver);
    PutPixel(grid, 4, 2, silver);
    PutPixel(grid, 2, 3, silver);
    PutPixel(grid, 2, 4, silver);

    PutPixel(grid, 12, 2, silver);
    PutPixel(grid, 11, 2, silver);
    PutPixel(grid, 10, 2, silver);
    PutPixel(grid, 12, 3, silver);
    PutPixel(grid, 12, 4, silver);

    PutPixel(grid, 2, 12, silver);
    PutPixel(grid, 3, 12, silver);
    PutPixel(grid, 4, 12, silver);
    PutPixel(grid, 2, 11, silver);
    PutPixel(grid, 2, 10, silver);

    PutPixel(grid, 12, 12, silver);
    PutPixel(grid, 11, 12, silver);
    PutPixel(grid, 10, 12, silver);
    PutPixel(grid, 12, 11, silver);
    PutPixel(grid, 12, 10, silver);
    return grid;
}

CrosshairGrid BuildHollowDiamond() {
    CrosshairGrid grid{};
    const std::uint32_t white = PackRgba(0xF8, 0xFA, 0xFC);
    const int center = kCrosshairGridCenter;
    // Four pixels surrounding the open (7, 7) center form a compact hollow
    // diamond ring.
    PutPixel(grid, center, center - 1, white);
    PutPixel(grid, center - 1, center, white);
    PutPixel(grid, center + 1, center, white);
    PutPixel(grid, center, center + 1, white);
    return grid;
}

CrosshairGrid BuildTCross() {
    CrosshairGrid grid{};
    const std::uint32_t white = PackRgba(0xF8, 0xFA, 0xFC);
    const int center = kCrosshairGridCenter;
    PutPixel(grid, center, center, white);
    // Open-top T: left, right and bottom arms with a one-cell gap around the dot.
    for (int i = 2; i <= 5; ++i) {
        PutPixel(grid, i, center, white);
        PutPixel(grid, kCrosshairGridSize - 1 - i, center, white);
    }
    for (int i = 9; i <= 12; ++i) {
        PutPixel(grid, center, i, white);
    }
    return grid;
}

CrosshairGrid BuildPreset(int index) {
    switch (index) {
    case 0:
        return BuildCrimsonX();
    case 1:
        return BuildClassicPvpPlus();
    case 2:
        return BuildPrecisionDotBrackets();
    case 3:
        return BuildHollowDiamond();
    case 4:
        return BuildTCross();
    default:
        return BuildCrimsonX();
    }
}

const char* const kPresetNames[] = {
    "Aetherium Crimson X",
    "Classic PvP Plus",
    "Precision Dot & Brackets",
    "Hollow Diamond",
    "T-Cross",
};

float ClampPixelSize(float value) {
    if (!(value == value)) { // NaN
        return kCrosshairDefaultPixelSize;
    }
    if (value < kCrosshairMinPixelSize) {
        return kCrosshairMinPixelSize;
    }
    if (value > kCrosshairMaxPixelSize) {
        return kCrosshairMaxPixelSize;
    }
    return value;
}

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

int HexDigit(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return 10 + (c - 'a');
    }
    if (c >= 'A' && c <= 'F') {
        return 10 + (c - 'A');
    }
    return -1;
}

std::string EncodeGrid(const CrosshairGrid& grid) {
    static const char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(static_cast<std::size_t>(kCrosshairPixelCount) * 8u);
    for (std::size_t i = 0; i < grid.size(); ++i) {
        const std::uint32_t value = grid[i];
        for (int shift = 28; shift >= 0; shift -= 4) {
            out.push_back(kHex[(value >> shift) & 0xFu]);
        }
    }
    return out;
}

bool DecodeGrid(const std::string& text, CrosshairGrid& out) {
    const std::size_t expected = static_cast<std::size_t>(kCrosshairPixelCount) * 8u;
    if (text.size() != expected) {
        return false;
    }
    CrosshairGrid parsed{};
    for (std::size_t i = 0; i < parsed.size(); ++i) {
        std::uint32_t value = 0;
        for (std::size_t digit = 0; digit < 8; ++digit) {
            const int nibble = HexDigit(text[i * 8u + digit]);
            if (nibble < 0) {
                return false;
            }
            value = (value << 4) | static_cast<std::uint32_t>(nibble);
        }
        parsed[i] = NormalizePixel(value);
    }
    out = parsed;
    return true;
}

void StoreGrid(const CrosshairGrid& grid) {
    for (std::size_t i = 0; i < grid.size(); ++i) {
        g_Grid[i].store(NormalizePixel(grid[i]), std::memory_order_relaxed);
    }
}

CrosshairGrid SnapshotGrid() {
    CrosshairGrid grid{};
    for (std::size_t i = 0; i < grid.size(); ++i) {
        grid[i] = g_Grid[i].load(std::memory_order_relaxed);
    }
    return grid;
}

void SaveConfig() {
    std::string text = config::LoadText();
    config::SetFlatValue(text, "crosshair_enabled", g_Enabled.load(std::memory_order_relaxed) ? "true" : "false");
    char sizeText[32] = {};
    std::snprintf(sizeText, sizeof(sizeText), "%.3f",
                  static_cast<double>(g_PixelSize.load(std::memory_order_relaxed)));
    config::SetFlatValue(text, "crosshair_pixel_size", sizeText);
    config::SetFlatValue(text, "crosshair_hide_vanilla",
                         g_HideVanilla.load(std::memory_order_relaxed) ? "true" : "false");
    config::SetFlatValue(text, "crosshair_show_third_person",
                         g_ShowInThirdPerson.load(std::memory_order_relaxed) ? "true" : "false");
    config::SetFlatValue(text, "crosshair_dynamic_attack_scale",
                         g_DynamicAttackScale.load(std::memory_order_relaxed) ? "true" : "false");
    const std::string encoded = EncodeGrid(SnapshotGrid());
    config::SetFlatValue(text, "crosshair_grid", std::string("\"") + encoded + "\"");
    if (!config::SaveText(text)) {
        Log("Crosshair: could not write config");
    }
}

void LoadConfigOnce() {
    static std::once_flag once;
    std::call_once(once, []() {
        bool gridLoaded = false;
        const std::string text = config::LoadText();
        if (!text.empty()) {
            std::string value;
            if (config::FindJsonValue(text, "crosshair_enabled", value)) {
                g_Enabled.store(ParseBool(value), std::memory_order_relaxed);
            }
            if (config::FindJsonValue(text, "crosshair_pixel_size", value)) {
                float parsed = kCrosshairDefaultPixelSize;
                if (ParseFloat(value, parsed)) {
                    g_PixelSize.store(ClampPixelSize(parsed), std::memory_order_relaxed);
                }
            }
            if (config::FindJsonValue(text, "crosshair_hide_vanilla", value)) {
                g_HideVanilla.store(ParseBool(value), std::memory_order_relaxed);
            }
            if (config::FindJsonValue(text, "crosshair_show_third_person", value)) {
                g_ShowInThirdPerson.store(ParseBool(value), std::memory_order_relaxed);
            }
            if (config::FindJsonValue(text, "crosshair_dynamic_attack_scale", value)) {
                g_DynamicAttackScale.store(ParseBool(value), std::memory_order_relaxed);
            }
            if (config::FindJsonValue(text, "crosshair_grid", value)) {
                CrosshairGrid parsed{};
                if (DecodeGrid(value, parsed)) {
                    StoreGrid(parsed);
                    gridLoaded = true;
                }
            }
        }
        if (!gridLoaded) {
            StoreGrid(BuildPreset(0));
        }
        Log("Crosshair: loaded config (enabled=%d pixelSize=%.2f hideVanilla=%d thirdPerson=%d dynamicAttack=%d)",
            g_Enabled.load(std::memory_order_relaxed) ? 1 : 0,
            static_cast<double>(g_PixelSize.load(std::memory_order_relaxed)),
            g_HideVanilla.load(std::memory_order_relaxed) ? 1 : 0,
            g_ShowInThirdPerson.load(std::memory_order_relaxed) ? 1 : 0,
            g_DynamicAttackScale.load(std::memory_order_relaxed) ? 1 : 0);
    });
}

// ---------------------------------------------------------------------------
// CursorRenderer::Render detour (SEH-guarded call into the original)
// ---------------------------------------------------------------------------

using CursorRendererRenderFn = void*(__fastcall*)(void* self, void* renderContext, void* client, void* owner,
                                                  int pass, void* renderAABB);

CursorRendererRenderFn g_OriginalCursorRender = nullptr;

void* __fastcall Hook_CursorRendererRender(void* self, void* renderContext, void* client, void* owner, int pass,
                                           void* renderAABB) {
    if (ShouldSuppressVanillaCrosshair()) {
        return nullptr;
    }
    CursorRendererRenderFn originalFn = g_OriginalCursorRender;
    if (originalFn == nullptr) {
        return nullptr;
    }
#if defined(_MSC_VER)
    __try {
        return originalFn(self, renderContext, client, owner, pass, renderAABB);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
#else
    return originalFn(self, renderContext, client, owner, pass, renderAABB);
#endif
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

bool InstallCrosshairHooks() {
    LoadConfigOnce();
    if (g_HooksInstalled) {
        return true;
    }
    const mc::ModuleInfo& info = mc::GetModuleInfo();
    if (!info.versionValid || info.base == 0 || info.versionParts[1] != 26 || info.versionParts[2] != 71) {
        Log("Crosshair: requires Minecraft Bedrock 26.71 (detected version=%s); hook skipped",
            info.version.empty() ? "unknown" : info.version.c_str());
        return false;
    }

    const std::uintptr_t renderTarget = info.base + kRvaCursorRendererRender;
    if (!MatchesSite(renderTarget, kCursorRendererFingerprint)) {
        Log("Crosshair: 26.71 CursorRenderer::Render fingerprint mismatch; hook skipped");
        return false;
    }

    const MH_STATUS status = MH_CreateHook(reinterpret_cast<void*>(renderTarget),
                                           reinterpret_cast<void*>(&Hook_CursorRendererRender),
                                           reinterpret_cast<void**>(&g_OriginalCursorRender));
    if (status != MH_OK) {
        Log("Crosshair: MH_CreateHook(CursorRenderer::Render) failed: %d", static_cast<int>(status));
        g_OriginalCursorRender = nullptr;
        return false;
    }

    g_HooksInstalled = true;
    Log("Crosshair: 26.71 CursorRenderer::Render hook queued (target=%p, trampoline=%p)",
        reinterpret_cast<void*>(renderTarget), reinterpret_cast<void*>(g_OriginalCursorRender));
    return true;
}

bool AreCrosshairHooksInstalled() {
    return g_HooksInstalled;
}

bool IsCrosshairEnabled() {
    LoadConfigOnce();
    return g_Enabled.load(std::memory_order_relaxed);
}

void SetCrosshairEnabled(bool enabled) {
    LoadConfigOnce();
    if (g_Enabled.load(std::memory_order_relaxed) == enabled) {
        return;
    }
    g_Enabled.store(enabled, std::memory_order_relaxed);
    SaveConfig();
    Log("Crosshair: %s", enabled ? "enabled" : "disabled");
}

float GetCrosshairPixelSize() {
    LoadConfigOnce();
    return g_PixelSize.load(std::memory_order_relaxed);
}

void SetCrosshairPixelSize(float pixelSize) {
    LoadConfigOnce();
    const float clamped = ClampPixelSize(pixelSize);
    if (std::fabs(g_PixelSize.load(std::memory_order_relaxed) - clamped) < 0.0005f) {
        return;
    }
    g_PixelSize.store(clamped, std::memory_order_relaxed);
    SaveConfig();
}

bool IsCrosshairHideVanillaEnabled() {
    LoadConfigOnce();
    return g_HideVanilla.load(std::memory_order_relaxed);
}

void SetCrosshairHideVanillaEnabled(bool enabled) {
    LoadConfigOnce();
    if (g_HideVanilla.load(std::memory_order_relaxed) == enabled) {
        return;
    }
    g_HideVanilla.store(enabled, std::memory_order_relaxed);
    SaveConfig();
}

bool IsCrosshairShowInThirdPerson() {
    LoadConfigOnce();
    return g_ShowInThirdPerson.load(std::memory_order_relaxed);
}

void SetCrosshairShowInThirdPerson(bool enabled) {
    LoadConfigOnce();
    if (g_ShowInThirdPerson.load(std::memory_order_relaxed) == enabled) {
        return;
    }
    g_ShowInThirdPerson.store(enabled, std::memory_order_relaxed);
    SaveConfig();
}

bool IsCrosshairDynamicAttackScaleEnabled() {
    LoadConfigOnce();
    return g_DynamicAttackScale.load(std::memory_order_relaxed);
}

void SetCrosshairDynamicAttackScaleEnabled(bool enabled) {
    LoadConfigOnce();
    if (g_DynamicAttackScale.load(std::memory_order_relaxed) == enabled) {
        return;
    }
    g_DynamicAttackScale.store(enabled, std::memory_order_relaxed);
    SaveConfig();
}

CrosshairGrid GetCrosshairGrid() {
    LoadConfigOnce();
    return SnapshotGrid();
}

void SetCrosshairGrid(const CrosshairGrid& grid) {
    LoadConfigOnce();
    CrosshairGrid normalized{};
    bool changed = false;
    for (std::size_t i = 0; i < grid.size(); ++i) {
        normalized[i] = NormalizePixel(grid[i]);
        if (g_Grid[i].load(std::memory_order_relaxed) != normalized[i]) {
            changed = true;
        }
    }
    if (!changed) {
        return;
    }
    StoreGrid(normalized);
    SaveConfig();
}

std::uint32_t GetCrosshairPixel(int x, int y) {
    LoadConfigOnce();
    if (x < 0 || x >= kCrosshairGridSize || y < 0 || y >= kCrosshairGridSize) {
        return 0u;
    }
    return g_Grid[static_cast<std::size_t>(y * kCrosshairGridSize + x)].load(std::memory_order_relaxed);
}

void SetCrosshairPixel(int x, int y, std::uint32_t rgba) {
    LoadConfigOnce();
    if (x < 0 || x >= kCrosshairGridSize || y < 0 || y >= kCrosshairGridSize) {
        return;
    }
    const std::size_t index = static_cast<std::size_t>(y * kCrosshairGridSize + x);
    const std::uint32_t normalized = NormalizePixel(rgba);
    if (g_Grid[index].load(std::memory_order_relaxed) == normalized) {
        return;
    }
    g_Grid[index].store(normalized, std::memory_order_relaxed);
    SaveConfig();
}

void ClearCrosshairGrid() {
    LoadConfigOnce();
    CrosshairGrid empty{};
    StoreGrid(empty);
    SaveConfig();
}

int GetCrosshairPresetCount() {
    return static_cast<int>(sizeof(kPresetNames) / sizeof(kPresetNames[0]));
}

const char* GetCrosshairPresetName(int index) {
    if (index < 0 || index >= GetCrosshairPresetCount()) {
        return "";
    }
    return kPresetNames[index];
}

void ApplyCrosshairPreset(int index) {
    LoadConfigOnce();
    if (index < 0 || index >= GetCrosshairPresetCount()) {
        return;
    }
    SetCrosshairGrid(BuildPreset(index));
    Log("Crosshair: applied preset '%s'", GetCrosshairPresetName(index));
}

void UpdateCrosshairState() {
    LoadConfigOnce();
    if (!g_Enabled.load(std::memory_order_relaxed) || !input::IsInWorld()) {
        g_CachedPerspective.store(-1, std::memory_order_relaxed);
        return;
    }
    static ULONGLONG lastPollMs = 0;
    const ULONGLONG now = GetTickCount64();
    if (lastPollMs == 0 || now - lastPollMs >= 50) {
        lastPollMs = now;
        g_CachedPerspective.store(mc::ReadCameraPerspective(), std::memory_order_relaxed);
    }
}

namespace {

bool IsCrosshairPerspectiveAllowed() {
    if (g_ShowInThirdPerson.load(std::memory_order_relaxed)) {
        return true;
    }
    const int perspective = g_CachedPerspective.load(std::memory_order_relaxed);
    return perspective != 1 && perspective != 2;
}

} // namespace

bool ShouldRenderCustomCrosshair(bool menuOpen) {
    LoadConfigOnce();
    if (menuOpen || !g_Enabled.load(std::memory_order_relaxed) || !input::IsInWorld()) {
        return false;
    }
    if (!input::IsGameplayInputActive()) {
        return false;
    }
    return IsCrosshairPerspectiveAllowed();
}

bool ShouldSuppressVanillaCrosshair() {
    LoadConfigOnce();
    if (!g_Enabled.load(std::memory_order_relaxed) || !g_HideVanilla.load(std::memory_order_relaxed)) {
        return false;
    }
    if (!input::IsInWorld() || !input::IsGameplayInputActive()) {
        return false;
    }
    // Only suppress the vanilla crosshair when the custom one is actually
    // visible this frame. In third person with Show in Third Person disabled
    // the custom crosshair is hidden, so vanilla stays restored and the two
    // can never overlap.
    return IsCrosshairPerspectiveAllowed();
}

} // namespace aetherium::sdk
