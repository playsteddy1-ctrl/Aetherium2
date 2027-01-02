// Block Outlines - customizable RGBA block selection outline + optional box
// fill for Minecraft Bedrock 26.71.
//
// Reverse-engineered hook sites in Minecraft.Windows.exe 1.26.71.14:
//   LevelRendererPlayer::RenderOutlineSelection (classic, RVA 0x5D56030):
//     5 arguments (rcx renderer, rdx, r8, r9 + 5th stack arg = const BlockPos*,
//     homed to [rbp+0x200] / r12). The tessellator color store at RVA
//     0x5D56DD5 loads the color holder into RAX ([ScreenContext+0x30]), writes
//     the vanilla black float[4] (0,0,0,1) and sets its dirty byte at +0x10;
//     the clean post-store site RVA 0x5D56DE7 (7-byte "mov byte
//     [rbp+0x148],0") still has RAX pointing at the 16-byte color.
//   Non-classic selection path (RVA 0x5D56F30): 7 arguments (4 registers +
//     BlockPos* 5th [rbp+0x620], bool 6th [rbp+0x628], byte 7th [rbp+0x630]).
//     The color store at RVA 0x5D57053 writes white (1,1,1,1) or gray
//     (0.65,0.65,0.65,1) via XMM0 to [RCX] (RCX = [ScreenContext+0x30]) and
//     sets the dirty byte; the clean post-store site RVA 0x5D5705A (9-byte
//     "cmp byte [r12+0x2a0],0") still has RCX pointing at the color.
//   The caller (RVA 0x5D59520) selects the path from the classic-outline
//     options node, passes the BlockPos as the 5th stack argument to both and
//     ignores both return values.
//
// Both entries are plain C++ detours that capture the targeted BlockPos and
// this frame's camera view-projection (the exact matrices the game is about
// to draw the selection box with, read through the 26.71 ClientInstance
// chain). Both color sites are MinHook mid-function detours whose MASM stubs
// save/restore all GPRs, RFLAGS and XMM registers around the C++ callback.
// All four byte sequences are fingerprint-verified before hooking and every
// game-memory access is SEH guarded. When the module is disabled the color
// callbacks do nothing and the vanilla outline passes through untouched.

#include "sdk/block_outlines.h"

#include "config.h"
#include "log.h"
#include "mc/bedrock.h"
#include "mc/sdk.h"

#include <MinHook.h>
#include <windows.h>

#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>

namespace aetherium::sdk {
namespace {

// ---------------------------------------------------------------------------
// 26.71 hook sites / fingerprints
// ---------------------------------------------------------------------------

constexpr std::uintptr_t kRvaClassicEntry = 0x5D56030ULL;
constexpr std::uintptr_t kRvaClassicColor = 0x5D56DE7ULL;
constexpr std::uintptr_t kRvaNonClassicEntry = 0x5D56F30ULL;
constexpr std::uintptr_t kRvaNonClassicColor = 0x5D5705AULL;

constexpr std::array<std::uint8_t, 32> kClassicEntryFingerprint{
    0x55, 0x41, 0x57, 0x41, 0x56, 0x41, 0x54, 0x56, 0x57, 0x53, 0x48, 0x81,
    0xec, 0x20, 0x02, 0x00, 0x00, 0x48, 0x8d, 0xac, 0x24, 0x80, 0x00, 0x00,
    0x00, 0x44, 0x0f, 0x29, 0x85, 0x90, 0x01, 0x00,
};
constexpr std::array<std::uint8_t, 32> kNonClassicEntryFingerprint{
    0x55, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57, 0x53,
    0x48, 0x81, 0xec, 0x38, 0x06, 0x00, 0x00, 0x48, 0x8d, 0xac, 0x24, 0x80,
    0x00, 0x00, 0x00, 0x48, 0xc7, 0x85, 0xb0, 0x05,
};
// "mov byte [rbp+0x148],0" (7 bytes) at the classic post-store site.
constexpr std::array<std::uint8_t, 16> kClassicColorFingerprint{
    0xc6, 0x85, 0x48, 0x01, 0x00, 0x00, 0x00, 0x48, 0x81, 0xc6, 0xf0, 0x10,
    0x00, 0x00, 0x4c, 0x8d,
};
// "cmp byte [r12+0x2a0],0" (9 bytes) at the non-classic post-store site.
constexpr std::array<std::uint8_t, 16> kNonClassicColorFingerprint{
    0x41, 0x80, 0xbc, 0x24, 0xa0, 0x02, 0x00, 0x00, 0x00, 0x0f, 0x85, 0xeb,
    0x00, 0x00, 0x00, 0x41,
};

// ---------------------------------------------------------------------------
// 26.71 camera chain (ClientInstance offsets, verified against the 26.71
// OpenCortisol Layout tables)
// ---------------------------------------------------------------------------

constexpr std::uintptr_t kOffClientMatrices = 0x1D0;  // ClientInstance -> ClientMatrices
constexpr std::uintptr_t kOffMatrices = 0x1680;      // ClientMatrices -> matrix stack
constexpr std::uintptr_t kOffView = 0x3C0;           // matrix stack -> view float[16]
constexpr std::uintptr_t kOffProjection = 0x440;     // matrix stack -> projection float[16]
constexpr std::uintptr_t kOffClientCamera = 0x1F0;   // ClientInstance -> ClientCamera
constexpr std::uintptr_t kOffCamera = 0x488;         // ClientCamera -> camera source
constexpr std::uintptr_t kOffOrigin = 0x660;         // camera source -> origin float[3]
constexpr std::uintptr_t kOffLiveProjection = 0xF58; // camera source -> live projection float[16]

constexpr float kWorldLimit = 30000000.0f;
constexpr std::size_t kOutlineColorSize = 16;

// The fill is dropped shortly after the game stops rendering a selection
// outline (block no longer targeted, world left, video setting off).
constexpr std::uint64_t kSelectionFreshnessMs = 150;

// Near-plane distance for the corner visibility check; the whole box is
// skipped for the frame when any corner falls behind it.
constexpr float kNearPlane = 0.05f;

// ---------------------------------------------------------------------------
// Settings + JSON config persistence
// ---------------------------------------------------------------------------

constexpr float kDefaultRed = 239.0f / 255.0f;   // #EF4444 Aetherium Crimson
constexpr float kDefaultGreen = 68.0f / 255.0f;
constexpr float kDefaultBlue = 68.0f / 255.0f;
constexpr float kDefaultOutlineAlpha = 0.90f;
constexpr float kDefaultFillAlpha = 0.18f;
constexpr float kDefaultChromaSpeed = 1.0f;

std::atomic<bool> g_Enabled{false};
std::atomic<bool> g_FillEnabled{true};
std::atomic<bool> g_Chroma{false};
std::atomic<float> g_OutlineRed{kDefaultRed};
std::atomic<float> g_OutlineGreen{kDefaultGreen};
std::atomic<float> g_OutlineBlue{kDefaultBlue};
std::atomic<float> g_OutlineAlpha{kDefaultOutlineAlpha};
std::atomic<float> g_FillRed{kDefaultRed};
std::atomic<float> g_FillGreen{kDefaultGreen};
std::atomic<float> g_FillBlue{kDefaultBlue};
std::atomic<float> g_FillAlpha{kDefaultFillAlpha};
std::atomic<float> g_ChromaSpeed{kDefaultChromaSpeed};

float Clamp01(float value) {
    if (!(value == value)) { // NaN
        return 0.0f;
    }
    if (value < 0.0f) {
        return 0.0f;
    }
    if (value > 1.0f) {
        return 1.0f;
    }
    return value;
}

float ClampOpacity(float value) {
    const float clamped = Clamp01(value);
    if (clamped < kBlockOutlinesMinOpacity) {
        return kBlockOutlinesMinOpacity;
    }
    return clamped;
}

float ClampFillOpacity(float value) {
    const float clamped = Clamp01(value);
    if (clamped < kBlockOutlinesMinFillOpacity) {
        return kBlockOutlinesMinFillOpacity;
    }
    return clamped;
}

float ClampChromaSpeed(float value) {
    if (!(value == value)) { // NaN
        return kDefaultChromaSpeed;
    }
    if (value < kBlockOutlinesMinChromaSpeed) {
        return kBlockOutlinesMinChromaSpeed;
    }
    if (value > kBlockOutlinesMaxChromaSpeed) {
        return kBlockOutlinesMaxChromaSpeed;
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

void LoadConfigOnce() {
    static std::once_flag once;
    std::call_once(once, []() {
        const std::string text = config::LoadText();
        if (text.empty()) {
            return;
        }
        std::string value;
        if (config::FindJsonValue(text, "block_outlines_enabled", value)) {
            g_Enabled.store(value == "true", std::memory_order_relaxed);
        }
        if (config::FindJsonValue(text, "block_outlines_fill", value)) {
            g_FillEnabled.store(value == "true", std::memory_order_relaxed);
        }
        if (config::FindJsonValue(text, "block_outlines_chroma", value)) {
            g_Chroma.store(value == "true", std::memory_order_relaxed);
        }
        float parsed = 0.0f;
        if (config::FindJsonValue(text, "block_outlines_chroma_speed", value) && ParseFloat(value, parsed)) {
            g_ChromaSpeed.store(ClampChromaSpeed(parsed), std::memory_order_relaxed);
        }
        if (config::FindJsonValue(text, "block_outlines_r", value) && ParseFloat(value, parsed)) {
            g_OutlineRed.store(Clamp01(parsed), std::memory_order_relaxed);
        }
        if (config::FindJsonValue(text, "block_outlines_g", value) && ParseFloat(value, parsed)) {
            g_OutlineGreen.store(Clamp01(parsed), std::memory_order_relaxed);
        }
        if (config::FindJsonValue(text, "block_outlines_b", value) && ParseFloat(value, parsed)) {
            g_OutlineBlue.store(Clamp01(parsed), std::memory_order_relaxed);
        }
        if (config::FindJsonValue(text, "block_outlines_a", value) && ParseFloat(value, parsed)) {
            g_OutlineAlpha.store(ClampOpacity(parsed), std::memory_order_relaxed);
        }
        if (config::FindJsonValue(text, "block_outlines_fill_r", value) && ParseFloat(value, parsed)) {
            g_FillRed.store(Clamp01(parsed), std::memory_order_relaxed);
        }
        if (config::FindJsonValue(text, "block_outlines_fill_g", value) && ParseFloat(value, parsed)) {
            g_FillGreen.store(Clamp01(parsed), std::memory_order_relaxed);
        }
        if (config::FindJsonValue(text, "block_outlines_fill_b", value) && ParseFloat(value, parsed)) {
            g_FillBlue.store(Clamp01(parsed), std::memory_order_relaxed);
        }
        if (config::FindJsonValue(text, "block_outlines_fill_a", value) && ParseFloat(value, parsed)) {
            g_FillAlpha.store(ClampFillOpacity(parsed), std::memory_order_relaxed);
        }
        Log("Block Outlines: loaded config (enabled=%d fill=%d chroma=%d outline=%.3f,%.3f,%.3f,%.3f fill=%.3f,%.3f,%.3f,%.3f)",
            g_Enabled.load(std::memory_order_relaxed) ? 1 : 0,
            g_FillEnabled.load(std::memory_order_relaxed) ? 1 : 0,
            g_Chroma.load(std::memory_order_relaxed) ? 1 : 0, g_OutlineRed.load(std::memory_order_relaxed),
            g_OutlineGreen.load(std::memory_order_relaxed), g_OutlineBlue.load(std::memory_order_relaxed),
            g_OutlineAlpha.load(std::memory_order_relaxed), g_FillRed.load(std::memory_order_relaxed),
            g_FillGreen.load(std::memory_order_relaxed), g_FillBlue.load(std::memory_order_relaxed),
            g_FillAlpha.load(std::memory_order_relaxed));
    });
}

std::string FormatFloat(float value) {
    char buffer[32] = {};
    std::snprintf(buffer, sizeof(buffer), "%.6f", static_cast<double>(value));
    return std::string(buffer);
}

void SaveConfig() {
    std::string text = config::LoadText();
    config::SetFlatValue(text, "block_outlines_enabled",
                         g_Enabled.load(std::memory_order_relaxed) ? "true" : "false");
    config::SetFlatValue(text, "block_outlines_fill",
                         g_FillEnabled.load(std::memory_order_relaxed) ? "true" : "false");
    config::SetFlatValue(text, "block_outlines_chroma",
                         g_Chroma.load(std::memory_order_relaxed) ? "true" : "false");
    config::SetFlatValue(text, "block_outlines_chroma_speed",
                         FormatFloat(g_ChromaSpeed.load(std::memory_order_relaxed)));
    config::SetFlatValue(text, "block_outlines_r", FormatFloat(g_OutlineRed.load(std::memory_order_relaxed)));
    config::SetFlatValue(text, "block_outlines_g", FormatFloat(g_OutlineGreen.load(std::memory_order_relaxed)));
    config::SetFlatValue(text, "block_outlines_b", FormatFloat(g_OutlineBlue.load(std::memory_order_relaxed)));
    config::SetFlatValue(text, "block_outlines_a", FormatFloat(g_OutlineAlpha.load(std::memory_order_relaxed)));
    config::SetFlatValue(text, "block_outlines_fill_r", FormatFloat(g_FillRed.load(std::memory_order_relaxed)));
    config::SetFlatValue(text, "block_outlines_fill_g", FormatFloat(g_FillGreen.load(std::memory_order_relaxed)));
    config::SetFlatValue(text, "block_outlines_fill_b", FormatFloat(g_FillBlue.load(std::memory_order_relaxed)));
    config::SetFlatValue(text, "block_outlines_fill_a", FormatFloat(g_FillAlpha.load(std::memory_order_relaxed)));
    if (!config::SaveText(text)) {
        Log("Block Outlines: could not write config");
    }
}

// ---------------------------------------------------------------------------
// Chroma (rainbow) cycle - smooth HSV hue rotation, configured alpha kept
// ---------------------------------------------------------------------------

void HsvToRgb(float hue, float saturation, float value, float& r, float& g, float& b) {
    hue = std::fmod(hue, 360.0f);
    if (hue < 0.0f) {
        hue += 360.0f;
    }
    const float c = value * saturation;
    const float hp = hue / 60.0f;
    const float x = c * (1.0f - std::fabs(std::fmod(hp, 2.0f) - 1.0f));
    float r0 = 0.0f;
    float g0 = 0.0f;
    float b0 = 0.0f;
    if (hp < 1.0f) {
        r0 = c;
        g0 = x;
    } else if (hp < 2.0f) {
        r0 = x;
        g0 = c;
    } else if (hp < 3.0f) {
        g0 = c;
        b0 = x;
    } else if (hp < 4.0f) {
        g0 = x;
        b0 = c;
    } else if (hp < 5.0f) {
        r0 = x;
        b0 = c;
    } else {
        r0 = c;
        b0 = x;
    }
    const float m = value - c;
    r = Clamp01(r0 + m);
    g = Clamp01(g0 + m);
    b = Clamp01(b0 + m);
}

float ChromaHue() {
    const double seconds = static_cast<double>(GetTickCount64()) / 1000.0;
    const float speed = ClampChromaSpeed(g_ChromaSpeed.load(std::memory_order_relaxed));
    float hue = std::fmod(static_cast<float>(seconds) * speed * 60.0f, 360.0f);
    if (hue < 0.0f) {
        hue += 360.0f;
    }
    return hue;
}

void ResolveColor(float baseRed, float baseGreen, float baseBlue, float alpha, float outRgba[4]) {
    if (g_Chroma.load(std::memory_order_relaxed)) {
        HsvToRgb(ChromaHue(), 0.90f, 1.0f, outRgba[0], outRgba[1], outRgba[2]);
    } else {
        outRgba[0] = Clamp01(baseRed);
        outRgba[1] = Clamp01(baseGreen);
        outRgba[2] = Clamp01(baseBlue);
    }
    outRgba[3] = alpha;
}

void ResolveOutlineTint(float outRgba[4]) {
    ResolveColor(g_OutlineRed.load(std::memory_order_relaxed), g_OutlineGreen.load(std::memory_order_relaxed),
                 g_OutlineBlue.load(std::memory_order_relaxed),
                 ClampOpacity(g_OutlineAlpha.load(std::memory_order_relaxed)), outRgba);
}

void ResolveFillRgba(float outRgba[4]) {
    ResolveColor(g_FillRed.load(std::memory_order_relaxed), g_FillGreen.load(std::memory_order_relaxed),
                 g_FillBlue.load(std::memory_order_relaxed),
                 ClampFillOpacity(g_FillAlpha.load(std::memory_order_relaxed)), outRgba);
}

// ---------------------------------------------------------------------------
// SEH-guarded memory helpers
// ---------------------------------------------------------------------------

bool SafeWriteBytes(void* dst, const void* src, std::size_t size) {
    if (dst == nullptr || src == nullptr || size == 0) {
        return false;
    }
    if (!mc::IsReadableMemory(dst, size)) {
        return false;
    }
#if defined(_MSC_VER)
    __try {
        std::memcpy(dst, src, size);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
#else
    std::memcpy(dst, src, size);
    return true;
#endif
}

template <typename T>
bool ReadValue(std::uintptr_t address, T& out) {
    return mc::SafeReadBytes(reinterpret_cast<const void*>(address), &out, sizeof(out));
}

bool FiniteRange(const float* values, int count, float limit) {
    for (int i = 0; i < count; ++i) {
        if (!std::isfinite(values[i]) || std::fabs(values[i]) > limit) {
            return false;
        }
    }
    return true;
}

// ---------------------------------------------------------------------------
// Selection snapshot: targeted BlockPos + active camera, published by the
// entry detours (game render thread) and read by the overlay (present).
// ---------------------------------------------------------------------------

struct SelectionSnapshot {
    std::int32_t block[3] = { 0, 0, 0 };
    bool cameraValid = false;
    float col0[4] = {};   // combined view-projection column 0 (clip x row)
    float col1[4] = {};   // combined view-projection column 1 (clip y row)
    float col3[4] = {};   // combined view-projection column 3 (clip w row)
    float origin[3] = {}; // camera render origin
};

SelectionSnapshot g_Selection;                              // guarded by g_SelectionSeq
std::atomic<std::uint32_t> g_SelectionSeq{0};
std::atomic<std::uint64_t> g_SelectionStampMs{0};

void PublishSelection(const SelectionSnapshot& snapshot) {
    const std::uint32_t seq = g_SelectionSeq.load(std::memory_order_relaxed);
    g_SelectionSeq.store(seq + 1, std::memory_order_relaxed); // odd = writing
    std::atomic_thread_fence(std::memory_order_release);
    g_Selection = snapshot;
    std::atomic_thread_fence(std::memory_order_release);
    g_SelectionSeq.store(seq + 2, std::memory_order_relaxed); // even = stable
    g_SelectionStampMs.store(GetTickCount64(), std::memory_order_release);
}

bool ReadSelection(SelectionSnapshot& out) {
    for (int attempt = 0; attempt < 4; ++attempt) {
        const std::uint32_t before = g_SelectionSeq.load(std::memory_order_acquire);
        if ((before & 1) != 0) {
            continue; // writer active
        }
        out = g_Selection;
        std::atomic_thread_fence(std::memory_order_acquire);
        if (g_SelectionSeq.load(std::memory_order_acquire) == before) {
            return true;
        }
    }
    return false;
}

bool IsSelectionFresh() {
    const std::uint64_t stamp = g_SelectionStampMs.load(std::memory_order_acquire);
    if (stamp == 0) {
        return false;
    }
    const std::uint64_t now = GetTickCount64();
    return now >= stamp && now - stamp <= kSelectionFreshnessMs;
}

// Reads the active 3D camera's view/projection matrices and render origin
// through the 26.71 ClientInstance chain and combines them exactly like the
// reference world renderer (glm column-major arrays, point transforms as
// (d, 1) * view * projection). All reads go through the SEH-safe mc helpers.
bool ReadCameraInto(SelectionSnapshot& snapshot) {
    const std::uintptr_t client = reinterpret_cast<std::uintptr_t>(mc::GetClientInstance());
    if (client == 0) {
        return false;
    }
    std::uintptr_t matricesHolder = 0;
    std::uintptr_t matrices = 0;
    std::uintptr_t cameraHolder = 0;
    std::uintptr_t source = 0;
    if (!ReadValue(client + kOffClientMatrices, matricesHolder) || matricesHolder == 0 ||
        !ReadValue(matricesHolder + kOffMatrices, matrices) || matrices == 0 ||
        !ReadValue(client + kOffClientCamera, cameraHolder) || cameraHolder == 0 ||
        !ReadValue(cameraHolder + kOffCamera, source) || source == 0) {
        return false;
    }

    float view[16] = {};
    float projection[16] = {};
    float origin[3] = {};
    if (!mc::SafeReadBytes(reinterpret_cast<const void*>(matrices + kOffView), view, sizeof(view)) ||
        !mc::SafeReadBytes(reinterpret_cast<const void*>(matrices + kOffProjection), projection, sizeof(projection)) ||
        !mc::SafeReadBytes(reinterpret_cast<const void*>(source + kOffOrigin), origin, sizeof(origin))) {
        return false;
    }
    if (!FiniteRange(view, 16, 1.0e4f) || !FiniteRange(projection, 16, 1.0e4f) ||
        !FiniteRange(origin, 3, kWorldLimit)) {
        return false;
    }

    // The live projection carries this frame's FOV (zoom, sprint FOV); take
    // only its x/y scale, and only when the aspect still agrees.
    float live[16] = {};
    if (mc::SafeReadBytes(reinterpret_cast<const void*>(source + kOffLiveProjection), live, sizeof(live)) &&
        live[0] > 0.01f && live[5] > 0.01f && live[0] < 1000.0f && live[5] < 1000.0f && projection[0] > 0.01f &&
        projection[5] > 0.01f) {
        const float ratio = live[5] / live[0];
        if (std::fabs(projection[5] / projection[0] - ratio) < ratio * 0.01f) {
            projection[0] = live[0];
            projection[5] = live[5];
        }
    }

    float combined[16] = {};
    for (int row = 0; row < 4; ++row) {
        for (int column = 0; column < 4; ++column) {
            float sum = 0.0f;
            for (int k = 0; k < 4; ++k) {
                sum += view[row * 4 + k] * projection[k * 4 + column];
            }
            combined[row * 4 + column] = sum;
        }
    }
    if (!FiniteRange(combined, 16, 1.0e8f)) {
        return false;
    }
    for (int row = 0; row < 4; ++row) {
        snapshot.col0[row] = combined[row * 4 + 0];
        snapshot.col1[row] = combined[row * 4 + 1];
        snapshot.col3[row] = combined[row * 4 + 3];
    }
    snapshot.origin[0] = origin[0];
    snapshot.origin[1] = origin[1];
    snapshot.origin[2] = origin[2];
    snapshot.cameraValid = true;
    return true;
}

// Tiny SEH copy of the 3 int32 BlockPos coordinates (MSVC requires functions
// containing __try to stay free of unwound objects).
bool CopyBlockPos(const void* blockPos, std::int32_t out[3]) {
    if (blockPos == nullptr || !mc::IsReadableMemory(blockPos, sizeof(std::int32_t) * 3)) {
        return false;
    }
#if defined(_MSC_VER)
    __try {
        const std::int32_t* coords = static_cast<const std::int32_t*>(blockPos);
        out[0] = coords[0];
        out[1] = coords[1];
        out[2] = coords[2];
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
#else
    const std::int32_t* coords = static_cast<const std::int32_t*>(blockPos);
    out[0] = coords[0];
    out[1] = coords[1];
    out[2] = coords[2];
    return true;
#endif
}

void CaptureSelection(const void* blockPos) {
    std::int32_t block[3] = { 0, 0, 0 };
    if (!CopyBlockPos(blockPos, block)) {
        return;
    }
    for (int axis = 0; axis < 3; ++axis) {
        if (std::abs(block[axis]) > kWorldLimit) {
            return; // not a plausible world position
        }
    }
    SelectionSnapshot snapshot;
    snapshot.block[0] = block[0];
    snapshot.block[1] = block[1];
    snapshot.block[2] = block[2];
    (void)ReadCameraInto(snapshot); // cameraValid stays false when unavailable
    PublishSelection(snapshot);
}

// ---------------------------------------------------------------------------
// Entry detours (classic 5-arg / non-classic 7-arg, void return - the caller
// at RVA 0x5D59520 ignores both)
// ---------------------------------------------------------------------------

using ClassicSelectionFn = void(__fastcall*)(void*, void*, void*, void*, const void*);
using NonClassicSelectionFn = void(__fastcall*)(void*, void*, void*, void*, const void*, void*, void*);

ClassicSelectionFn oClassicSelection = nullptr;
NonClassicSelectionFn oNonClassicSelection = nullptr;

void __fastcall Hook_ClassicSelection(void* a1, void* a2, void* a3, void* a4, const void* blockPos) {
    CaptureSelection(blockPos);
    if (oClassicSelection != nullptr) {
        oClassicSelection(a1, a2, a3, a4, blockPos);
    }
}

void __fastcall Hook_NonClassicSelection(void* a1, void* a2, void* a3, void* a4, const void* blockPos, void* arg6,
                                         void* arg7) {
    CaptureSelection(blockPos);
    if (oNonClassicSelection != nullptr) {
        oNonClassicSelection(a1, a2, a3, a4, blockPos, arg6, arg7);
    }
}

// ---------------------------------------------------------------------------
// Register frame shared with block_outlines_stub.asm
// ---------------------------------------------------------------------------

struct BlockOutlinesRegisters {
    std::uint64_t rax;
    std::uint64_t rbx;
    std::uint64_t rcx;
    std::uint64_t rdx;
    std::uint64_t rsi;
    std::uint64_t rdi;
    std::uint64_t rbp;
    std::uint64_t r8;
    std::uint64_t r9;
    std::uint64_t r10;
    std::uint64_t r11;
    std::uint64_t r12;
    std::uint64_t r13;
    std::uint64_t r14;
    std::uint64_t r15;
    std::uint64_t rflags;
    std::uint8_t xmm[16][16];
};
static_assert(offsetof(BlockOutlinesRegisters, rax) == 0x00, "register frame layout");
static_assert(offsetof(BlockOutlinesRegisters, rcx) == 0x10, "register frame layout");
static_assert(offsetof(BlockOutlinesRegisters, rbp) == 0x30, "register frame layout");
static_assert(offsetof(BlockOutlinesRegisters, r12) == 0x58, "register frame layout");
static_assert(offsetof(BlockOutlinesRegisters, rflags) == 0x78, "register frame layout");
static_assert(offsetof(BlockOutlinesRegisters, xmm) == 0x80, "register frame layout");
static_assert(sizeof(BlockOutlinesRegisters) == 0x180, "register frame layout");

// ---------------------------------------------------------------------------
// Color store overrides (mid-function, reached with the tessellator color
// holder still live in RAX / RCX)
// ---------------------------------------------------------------------------

void ApplyOutlineTint(std::uintptr_t colorAddress) {
    if (!g_Enabled.load(std::memory_order_relaxed)) {
        return; // vanilla selection color passes through untouched
    }
    float tint[4] = {};
    ResolveOutlineTint(tint);
    // The vanilla code wrote 17 bytes here immediately before our hook site,
    // so a failed write means the holder went away mid-frame; skip silently.
    (void)SafeWriteBytes(reinterpret_cast<void*>(colorAddress), tint, kOutlineColorSize);
}

void ProcessClassicColor(std::uintptr_t colorAddress) {
#if defined(_MSC_VER)
    __try {
        ApplyOutlineTint(colorAddress);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        // never let a tint write take the game down
    }
#else
    ApplyOutlineTint(colorAddress);
#endif
}

void ProcessNonClassicColor(std::uintptr_t colorAddress) {
#if defined(_MSC_VER)
    __try {
        ApplyOutlineTint(colorAddress);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        // never let a tint write take the game down
    }
#else
    ApplyOutlineTint(colorAddress);
#endif
}

bool g_HooksInstalled = false;

template <std::size_t N>
bool MatchesSite(std::uintptr_t address, const std::array<std::uint8_t, N>& expected) {
    std::array<std::uint8_t, N> actual{};
    return mc::SafeReadBytes(reinterpret_cast<const void*>(address), actual.data(), actual.size()) &&
           actual == expected;
}

} // namespace

// ---------------------------------------------------------------------------
// Public settings API
// ---------------------------------------------------------------------------

bool IsBlockOutlinesEnabled() {
    LoadConfigOnce();
    return g_Enabled.load(std::memory_order_relaxed);
}

void SetBlockOutlinesEnabled(bool enabled) {
    LoadConfigOnce();
    if (g_Enabled.load(std::memory_order_relaxed) == enabled) {
        return;
    }
    g_Enabled.store(enabled, std::memory_order_relaxed);
    SaveConfig();
    Log("Block Outlines: %s", enabled ? "enabled" : "disabled");
}

bool IsBlockOutlinesFillEnabled() {
    LoadConfigOnce();
    return g_FillEnabled.load(std::memory_order_relaxed);
}

void SetBlockOutlinesFillEnabled(bool enabled) {
    LoadConfigOnce();
    if (g_FillEnabled.load(std::memory_order_relaxed) == enabled) {
        return;
    }
    g_FillEnabled.store(enabled, std::memory_order_relaxed);
    SaveConfig();
}

void GetBlockOutlinesOutlineColor(float outRgba[4]) {
    LoadConfigOnce();
    if (outRgba == nullptr) {
        return;
    }
    outRgba[0] = g_OutlineRed.load(std::memory_order_relaxed);
    outRgba[1] = g_OutlineGreen.load(std::memory_order_relaxed);
    outRgba[2] = g_OutlineBlue.load(std::memory_order_relaxed);
    outRgba[3] = g_OutlineAlpha.load(std::memory_order_relaxed);
}

void SetBlockOutlinesOutlineColor(float r, float g, float b, float a) {
    LoadConfigOnce();
    const float nr = Clamp01(r);
    const float ng = Clamp01(g);
    const float nb = Clamp01(b);
    const float na = ClampOpacity(a);
    const float eps = 0.0001f;
    if (std::fabs(g_OutlineRed.load(std::memory_order_relaxed) - nr) < eps &&
        std::fabs(g_OutlineGreen.load(std::memory_order_relaxed) - ng) < eps &&
        std::fabs(g_OutlineBlue.load(std::memory_order_relaxed) - nb) < eps &&
        std::fabs(g_OutlineAlpha.load(std::memory_order_relaxed) - na) < eps) {
        return;
    }
    g_OutlineRed.store(nr, std::memory_order_relaxed);
    g_OutlineGreen.store(ng, std::memory_order_relaxed);
    g_OutlineBlue.store(nb, std::memory_order_relaxed);
    g_OutlineAlpha.store(na, std::memory_order_relaxed);
    SaveConfig();
}

float GetBlockOutlinesOutlineOpacity() {
    LoadConfigOnce();
    return g_OutlineAlpha.load(std::memory_order_relaxed);
}

void SetBlockOutlinesOutlineOpacity(float alpha) {
    LoadConfigOnce();
    SetBlockOutlinesOutlineColor(g_OutlineRed.load(std::memory_order_relaxed),
                                 g_OutlineGreen.load(std::memory_order_relaxed),
                                 g_OutlineBlue.load(std::memory_order_relaxed), alpha);
}

void GetBlockOutlinesFillColor(float outRgba[4]) {
    LoadConfigOnce();
    if (outRgba == nullptr) {
        return;
    }
    outRgba[0] = g_FillRed.load(std::memory_order_relaxed);
    outRgba[1] = g_FillGreen.load(std::memory_order_relaxed);
    outRgba[2] = g_FillBlue.load(std::memory_order_relaxed);
    outRgba[3] = g_FillAlpha.load(std::memory_order_relaxed);
}

void SetBlockOutlinesFillColor(float r, float g, float b, float a) {
    LoadConfigOnce();
    const float nr = Clamp01(r);
    const float ng = Clamp01(g);
    const float nb = Clamp01(b);
    const float na = ClampFillOpacity(a);
    const float eps = 0.0001f;
    if (std::fabs(g_FillRed.load(std::memory_order_relaxed) - nr) < eps &&
        std::fabs(g_FillGreen.load(std::memory_order_relaxed) - ng) < eps &&
        std::fabs(g_FillBlue.load(std::memory_order_relaxed) - nb) < eps &&
        std::fabs(g_FillAlpha.load(std::memory_order_relaxed) - na) < eps) {
        return;
    }
    g_FillRed.store(nr, std::memory_order_relaxed);
    g_FillGreen.store(ng, std::memory_order_relaxed);
    g_FillBlue.store(nb, std::memory_order_relaxed);
    g_FillAlpha.store(na, std::memory_order_relaxed);
    SaveConfig();
}

float GetBlockOutlinesFillOpacity() {
    LoadConfigOnce();
    return g_FillAlpha.load(std::memory_order_relaxed);
}

void SetBlockOutlinesFillOpacity(float alpha) {
    LoadConfigOnce();
    SetBlockOutlinesFillColor(g_FillRed.load(std::memory_order_relaxed),
                              g_FillGreen.load(std::memory_order_relaxed),
                              g_FillBlue.load(std::memory_order_relaxed), alpha);
}

bool IsBlockOutlinesChroma() {
    LoadConfigOnce();
    return g_Chroma.load(std::memory_order_relaxed);
}

void SetBlockOutlinesChroma(bool chroma) {
    LoadConfigOnce();
    if (g_Chroma.load(std::memory_order_relaxed) == chroma) {
        return;
    }
    g_Chroma.store(chroma, std::memory_order_relaxed);
    SaveConfig();
}

float GetBlockOutlinesChromaSpeed() {
    LoadConfigOnce();
    return g_ChromaSpeed.load(std::memory_order_relaxed);
}

void SetBlockOutlinesChromaSpeed(float speed) {
    LoadConfigOnce();
    const float next = ClampChromaSpeed(speed);
    if (std::fabs(g_ChromaSpeed.load(std::memory_order_relaxed) - next) < 0.0005f) {
        return;
    }
    g_ChromaSpeed.store(next, std::memory_order_relaxed);
    SaveConfig();
}

void GetBlockOutlinesResolvedOutlineColor(float outRgba[4]) {
    LoadConfigOnce();
    if (outRgba == nullptr) {
        return;
    }
    ResolveOutlineTint(outRgba);
}

void GetBlockOutlinesResolvedFillColor(float outRgba[4]) {
    LoadConfigOnce();
    if (outRgba == nullptr) {
        return;
    }
    ResolveFillRgba(outRgba);
}

bool IsBlockOutlinesTargetingBlock() {
    LoadConfigOnce();
    if (!g_Enabled.load(std::memory_order_relaxed)) {
        return false;
    }
    return IsSelectionFresh();
}

bool GetBlockOutlinesFill(BlockOutlinesFill& out) {
    LoadConfigOnce();
    if (!g_Enabled.load(std::memory_order_relaxed) || !g_FillEnabled.load(std::memory_order_relaxed)) {
        return false;
    }
    if (!IsSelectionFresh()) {
        return false;
    }
    SelectionSnapshot snapshot;
    if (!ReadSelection(snapshot)) {
        return false;
    }
    if (!snapshot.cameraValid) {
        return false;
    }

    float low[3] = {};
    float high[3] = {};
    for (int axis = 0; axis < 3; ++axis) {
        low[axis] = static_cast<float>(snapshot.block[axis]);
        high[axis] = low[axis] + 1.0f;
    }

    // Skip the whole box for the frame when any corner sits behind the near
    // plane (matches the reference world renderer; no clipped fill faces).
    for (int corner = 0; corner < 8; ++corner) {
        const float point[3] = {
            (corner & 1) != 0 ? high[0] : low[0],
            (corner & 2) != 0 ? high[1] : low[1],
            (corner & 4) != 0 ? high[2] : low[2],
        };
        const float d[3] = { point[0] - snapshot.origin[0], point[1] - snapshot.origin[1],
                             point[2] - snapshot.origin[2] };
        const float w = snapshot.col3[0] * d[0] + snapshot.col3[1] * d[1] + snapshot.col3[2] * d[2] +
                        snapshot.col3[3];
        if (!(w >= kNearPlane)) {
            return false;
        }
    }

    for (int axis = 0; axis < 3; ++axis) {
        out.low[axis] = low[axis];
        out.high[axis] = high[axis];
        out.origin[axis] = snapshot.origin[axis];
    }
    for (int i = 0; i < 4; ++i) {
        out.col0[i] = snapshot.col0[i];
        out.col1[i] = snapshot.col1[i];
        out.col3[i] = snapshot.col3[i];
    }
    ResolveFillRgba(out.rgba);
    return out.rgba[3] > 0.0f;
}

// ---------------------------------------------------------------------------
// C-linkage bridge called from block_outlines_stub.asm
// ---------------------------------------------------------------------------

} // namespace aetherium::sdk

extern "C" {

void BlockOutlines_ClassicColorStub();
void BlockOutlines_NonClassicColorStub();

void* g_TrampolineBlockClassicColor = nullptr;
void* g_TrampolineBlockNonClassicColor = nullptr;

void BlockOutlines_OnClassicColor(aetherium::sdk::BlockOutlinesRegisters* registers) {
    aetherium::sdk::ProcessClassicColor(static_cast<std::uintptr_t>(registers->rax));
}

void BlockOutlines_OnNonClassicColor(aetherium::sdk::BlockOutlinesRegisters* registers) {
    aetherium::sdk::ProcessNonClassicColor(static_cast<std::uintptr_t>(registers->rcx));
}

} // extern "C"

namespace aetherium::sdk {

bool InstallBlockOutlinesHooks() {
    LoadConfigOnce();
    if (g_HooksInstalled) {
        return true;
    }
    const mc::ModuleInfo& info = mc::GetModuleInfo();
    if (!info.versionValid || info.base == 0 || info.versionParts[1] != 26 || info.versionParts[2] != 71) {
        Log("Block Outlines: requires Minecraft Bedrock 26.71 (detected version=%s); hooks skipped",
            info.version.empty() ? "unknown" : info.version.c_str());
        return false;
    }

    const std::uintptr_t classicEntry = info.base + kRvaClassicEntry;
    const std::uintptr_t classicColor = info.base + kRvaClassicColor;
    const std::uintptr_t nonClassicEntry = info.base + kRvaNonClassicEntry;
    const std::uintptr_t nonClassicColor = info.base + kRvaNonClassicColor;
    if (!MatchesSite(classicEntry, kClassicEntryFingerprint) ||
        !MatchesSite(classicColor, kClassicColorFingerprint) ||
        !MatchesSite(nonClassicEntry, kNonClassicEntryFingerprint) ||
        !MatchesSite(nonClassicColor, kNonClassicColorFingerprint)) {
        Log("Block Outlines: 26.71 selection-box fingerprints mismatch; hooks skipped");
        return false;
    }

    const MH_STATUS classicEntryStatus = MH_CreateHook(
        reinterpret_cast<void*>(classicEntry), reinterpret_cast<void*>(&Hook_ClassicSelection),
        reinterpret_cast<void**>(&oClassicSelection));
    if (classicEntryStatus != MH_OK) {
        Log("Block Outlines: MH_CreateHook(classic entry) failed: %d", static_cast<int>(classicEntryStatus));
        return false;
    }
    const MH_STATUS nonClassicEntryStatus = MH_CreateHook(
        reinterpret_cast<void*>(nonClassicEntry), reinterpret_cast<void*>(&Hook_NonClassicSelection),
        reinterpret_cast<void**>(&oNonClassicSelection));
    if (nonClassicEntryStatus != MH_OK) {
        Log("Block Outlines: MH_CreateHook(non-classic entry) failed: %d",
            static_cast<int>(nonClassicEntryStatus));
        (void)MH_RemoveHook(reinterpret_cast<void*>(classicEntry));
        oClassicSelection = nullptr;
        return false;
    }
    const MH_STATUS classicColorStatus = MH_CreateHook(
        reinterpret_cast<void*>(classicColor), reinterpret_cast<void*>(&BlockOutlines_ClassicColorStub),
        reinterpret_cast<void**>(&g_TrampolineBlockClassicColor));
    if (classicColorStatus != MH_OK) {
        Log("Block Outlines: MH_CreateHook(classic color) failed: %d", static_cast<int>(classicColorStatus));
        (void)MH_RemoveHook(reinterpret_cast<void*>(nonClassicEntry));
        (void)MH_RemoveHook(reinterpret_cast<void*>(classicEntry));
        oNonClassicSelection = nullptr;
        oClassicSelection = nullptr;
        return false;
    }
    const MH_STATUS nonClassicColorStatus = MH_CreateHook(
        reinterpret_cast<void*>(nonClassicColor), reinterpret_cast<void*>(&BlockOutlines_NonClassicColorStub),
        reinterpret_cast<void**>(&g_TrampolineBlockNonClassicColor));
    if (nonClassicColorStatus != MH_OK) {
        Log("Block Outlines: MH_CreateHook(non-classic color) failed: %d",
            static_cast<int>(nonClassicColorStatus));
        (void)MH_RemoveHook(reinterpret_cast<void*>(classicColor));
        (void)MH_RemoveHook(reinterpret_cast<void*>(nonClassicEntry));
        (void)MH_RemoveHook(reinterpret_cast<void*>(classicEntry));
        g_TrampolineBlockClassicColor = nullptr;
        oNonClassicSelection = nullptr;
        oClassicSelection = nullptr;
        return false;
    }

    g_HooksInstalled = true;
    Log("Block Outlines: 26.71 selection-box hooks queued (classic=%p/%p non-classic=%p/%p)",
        reinterpret_cast<void*>(classicEntry), reinterpret_cast<void*>(classicColor),
        reinterpret_cast<void*>(nonClassicEntry), reinterpret_cast<void*>(nonClassicColor));
    return true;
}

bool AreBlockOutlinesHooksInstalled() {
    return g_HooksInstalled;
}

} // namespace aetherium::sdk
