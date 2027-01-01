// Hit Color - customizable RGBA damage flash tint for Minecraft Bedrock 26.71.
//
// Reverse-engineered hook sites in Minecraft.Windows.exe 1.26.71.14:
//   ActorRender::OverlayActor (RVA 0x5F7C00A): RSI = Actor*, reached once per
//     actor extraction before the overlay color is computed.
//   ActorRender::OverlayColor (RVA 0x5F7C7B6): RBP+0x2C0 = overlay float[4] on
//     the stack; R12+0x2B0/+0x2B8 = render-data vector begin/end. When the
//     vector has room the code stores a hardcoded R=0.8 at [RDX]; the grow
//     path copies the stack float[4] directly.
//   ActorRender::OverlayStore (RVA 0x5F7C7F5): completes the append by adding
//     0x10 to R12+0x2B0; on the no-allocation path RDX still points at the
//     just-written color, so the full RGBA tint is stamped there.
//
// All three bytes sequences are fingerprint-verified before hooking. Every
// game-memory access is SEH guarded and the mid-hook stubs save/restore all
// GPRs, flags and XMM registers around the C++ callback.

#include "sdk/hit_color.h"

#include "config.h"
#include "log.h"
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
// 26.71 offsets / fingerprints / component hashes
// ---------------------------------------------------------------------------

constexpr std::uintptr_t kRvaOverlayActor = 0x5F7C00AULL;
constexpr std::uintptr_t kRvaOverlayColor = 0x5F7C7B6ULL;
constexpr std::uintptr_t kRvaOverlayStore = 0x5F7C7F5ULL;

constexpr std::uintptr_t kOverlayColorStackOffset = 0x2C0ULL;
constexpr std::uintptr_t kRenderVectorEndOffset = 0x2B0ULL;
constexpr std::uintptr_t kRenderVectorCapOffset = 0x2B8ULL;
constexpr std::size_t kOverlayColorSize = 16;

// 26.71 entity component registry layout (entt).
constexpr std::uintptr_t kActorRegistryOffset = 0x10;
constexpr std::uintptr_t kActorIdentifierOffset = 0x18;
constexpr std::uintptr_t kRegistryBucketsBegin = 0x48;
constexpr std::uintptr_t kRegistryBucketsEnd = 0x50;
constexpr std::uintptr_t kRegistryNodesBegin = 0x68;
constexpr std::uintptr_t kRegistryNodesEnd = 0x70;
constexpr std::uintptr_t kRegistryNodeSize = 0x20;
constexpr std::uintptr_t kRegistryNodeKey = 0x08;
constexpr std::uintptr_t kRegistryNodeStorage = 0x10;
constexpr std::uintptr_t kStorageSparseBegin = 0x08;
constexpr std::uintptr_t kStorageSparseEnd = 0x10;
constexpr std::uintptr_t kStoragePackedPages = 0x50;
constexpr std::uint32_t kEntityMask = 0x3FFFFu;
constexpr std::uint32_t kVersionMask = 0xFFFC0000u;
constexpr std::uintptr_t kRegistryMinimumSize = 0x78;
constexpr std::uintptr_t kStorageMinimumSize = 0x58;
constexpr int kMaxNodeChain = 64;

// FNV-1a 32 type hashes of the component names used by ActorRender::Extract.
constexpr std::uint32_t kMobHurtTimeHash = 0xD7A3585Cu; // MobHurtTimeComponent (int32)
constexpr std::uint32_t kPlayerHash = 0xF95D258Fu;      // PlayerComponent (presence)
constexpr std::size_t kMobHurtTimeSize = 4;

constexpr std::array<std::uint8_t, 32> kOverlayActorFingerprint{
    0x4c, 0x8b, 0x46, 0x10, 0x8b, 0x56, 0x18, 0x45, 0x8b, 0x48, 0x50,
    0x4d, 0x8b, 0x50, 0x48, 0x45, 0x29, 0xd1, 0x41, 0xc1, 0xe9, 0x03,
    0x41, 0xff, 0xc9, 0x41, 0x81, 0xe1, 0x2e, 0x06, 0x98, 0x00,
};
constexpr std::array<std::uint8_t, 32> kOverlayColorFingerprint{
    0x49, 0x8b, 0x94, 0x24, 0xb0, 0x02, 0x00, 0x00, 0x49, 0x3b, 0x94,
    0x24, 0xb8, 0x02, 0x00, 0x00, 0x74, 0x38, 0xc7, 0x02, 0xcd, 0xcc,
    0x4c, 0x3f, 0xf3, 0x0f, 0x10, 0x85, 0xc4, 0x02, 0x00, 0x00,
};
constexpr std::array<std::uint8_t, 32> kOverlayStoreFingerprint{
    0x49, 0x83, 0x84, 0x24, 0xb0, 0x02, 0x00, 0x00, 0x10, 0xeb, 0x14,
    0x48, 0x8b, 0x8d, 0xd0, 0x02, 0x00, 0x00, 0x4c, 0x8d, 0x85, 0xc0,
    0x02, 0x00, 0x00, 0xe8, 0xed, 0xba, 0x2d, 0xfc, 0x90, 0x48,
};

// ---------------------------------------------------------------------------
// Shared register frame between hit_color_stub.asm and the C++ callbacks
// ---------------------------------------------------------------------------

struct HitColorRegisters {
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
static_assert(offsetof(HitColorRegisters, rax) == 0x00, "register frame layout");
static_assert(offsetof(HitColorRegisters, rbp) == 0x30, "register frame layout");
static_assert(offsetof(HitColorRegisters, r12) == 0x58, "register frame layout");
static_assert(offsetof(HitColorRegisters, rflags) == 0x78, "register frame layout");
static_assert(offsetof(HitColorRegisters, xmm) == 0x80, "register frame layout");
static_assert(sizeof(HitColorRegisters) == 0x180, "register frame layout");

// ---------------------------------------------------------------------------
// Settings + JSON config persistence
// ---------------------------------------------------------------------------

constexpr float kDefaultRed = 239.0f / 255.0f;   // #EF4444 Aetherium Crimson
constexpr float kDefaultGreen = 68.0f / 255.0f;
constexpr float kDefaultBlue = 68.0f / 255.0f;
constexpr float kDefaultAlpha = 0.45f;

std::atomic<bool> g_Enabled{false};
std::atomic<bool> g_PlayersOnly{false};
std::atomic<float> g_Red{kDefaultRed};
std::atomic<float> g_Green{kDefaultGreen};
std::atomic<float> g_Blue{kDefaultBlue};
std::atomic<float> g_Alpha{kDefaultAlpha};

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
    if (clamped < kHitColorMinOpacity) {
        return kHitColorMinOpacity;
    }
    return clamped;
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
        if (config::FindJsonValue(text, "hit_color_enabled", value)) {
            g_Enabled.store(value == "true", std::memory_order_relaxed);
        }
        if (config::FindJsonValue(text, "hit_color_players_only", value)) {
            g_PlayersOnly.store(value == "true", std::memory_order_relaxed);
        }
        float parsed = 0.0f;
        if (config::FindJsonValue(text, "hit_color_r", value) && ParseFloat(value, parsed)) {
            g_Red.store(Clamp01(parsed), std::memory_order_relaxed);
        }
        if (config::FindJsonValue(text, "hit_color_g", value) && ParseFloat(value, parsed)) {
            g_Green.store(Clamp01(parsed), std::memory_order_relaxed);
        }
        if (config::FindJsonValue(text, "hit_color_b", value) && ParseFloat(value, parsed)) {
            g_Blue.store(Clamp01(parsed), std::memory_order_relaxed);
        }
        if (config::FindJsonValue(text, "hit_color_a", value) && ParseFloat(value, parsed)) {
            g_Alpha.store(ClampOpacity(parsed), std::memory_order_relaxed);
        }
        Log("Hit Color: loaded config (enabled=%d playersOnly=%d rgba=%.3f,%.3f,%.3f,%.3f)",
            g_Enabled.load(std::memory_order_relaxed) ? 1 : 0,
            g_PlayersOnly.load(std::memory_order_relaxed) ? 1 : 0, g_Red.load(std::memory_order_relaxed),
            g_Green.load(std::memory_order_relaxed), g_Blue.load(std::memory_order_relaxed),
            g_Alpha.load(std::memory_order_relaxed));
    });
}

std::string FormatFloat(float value) {
    char buffer[32] = {};
    std::snprintf(buffer, sizeof(buffer), "%.6f", static_cast<double>(value));
    return std::string(buffer);
}

void SaveConfig() {
    std::string text = config::LoadText();
    config::SetFlatValue(text, "hit_color_enabled",
                         g_Enabled.load(std::memory_order_relaxed) ? "true" : "false");
    config::SetFlatValue(text, "hit_color_players_only",
                         g_PlayersOnly.load(std::memory_order_relaxed) ? "true" : "false");
    config::SetFlatValue(text, "hit_color_r", FormatFloat(g_Red.load(std::memory_order_relaxed)));
    config::SetFlatValue(text, "hit_color_g", FormatFloat(g_Green.load(std::memory_order_relaxed)));
    config::SetFlatValue(text, "hit_color_b", FormatFloat(g_Blue.load(std::memory_order_relaxed)));
    config::SetFlatValue(text, "hit_color_a", FormatFloat(g_Alpha.load(std::memory_order_relaxed)));
    if (!config::SaveText(text)) {
        Log("Hit Color: could not write config");
    }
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

// ---------------------------------------------------------------------------
// 26.71 component registry lookup (SEH-safe, short-lived per-thread cache)
// ---------------------------------------------------------------------------

struct StorageCacheEntry {
    std::uintptr_t registry = 0;
    std::uint32_t hash = 0;
    std::uintptr_t storage = 0;
    std::uint64_t window = 0;
};

constexpr std::size_t kStorageCacheSlots = 16;
constexpr std::uint64_t kStorageCacheWindowMs = 50;

bool FindStorageRaw(std::uintptr_t registry, std::uint32_t hash, std::uintptr_t& storage) {
    if (!mc::IsReadableMemory(reinterpret_cast<const void*>(registry), kRegistryMinimumSize)) {
        return false;
    }
    std::uintptr_t bucketsBegin = 0;
    std::uintptr_t bucketsEnd = 0;
    std::uintptr_t nodesBegin = 0;
    std::uintptr_t nodesEnd = 0;
    if (!ReadValue(registry + kRegistryBucketsBegin, bucketsBegin) ||
        !ReadValue(registry + kRegistryBucketsEnd, bucketsEnd) ||
        !ReadValue(registry + kRegistryNodesBegin, nodesBegin) ||
        !ReadValue(registry + kRegistryNodesEnd, nodesEnd)) {
        return false;
    }
    if (bucketsBegin == 0 || bucketsEnd <= bucketsBegin || nodesBegin == 0 || nodesEnd <= nodesBegin) {
        return false;
    }
    const std::uintptr_t bucketSpan = bucketsEnd - bucketsBegin;
    const std::uintptr_t nodeSpan = nodesEnd - nodesBegin;
    if ((bucketSpan % sizeof(std::uintptr_t)) != 0 || (nodeSpan % kRegistryNodeSize) != 0) {
        return false;
    }
    const std::uintptr_t bucketCount = bucketSpan / sizeof(std::uintptr_t);
    const std::uintptr_t nodeCount = nodeSpan / kRegistryNodeSize;
    if (bucketCount == 0 || (bucketCount & (bucketCount - 1)) != 0 || bucketCount > 0x100000 ||
        nodeCount == 0 || nodeCount > 0x100000) {
        return false;
    }
    if (!mc::IsReadableMemory(reinterpret_cast<const void*>(bucketsBegin), static_cast<std::size_t>(bucketSpan)) ||
        !mc::IsReadableMemory(reinterpret_cast<const void*>(nodesBegin), static_cast<std::size_t>(nodeSpan))) {
        return false;
    }

    std::uintptr_t index = 0;
    if (!ReadValue(bucketsBegin + ((bucketCount - 1) & hash) * sizeof(std::uintptr_t), index)) {
        return false;
    }
    for (int step = 0; step < kMaxNodeChain && index != static_cast<std::uintptr_t>(-1); ++step) {
        if (index >= nodeCount) {
            return false;
        }
        const std::uintptr_t node = nodesBegin + index * kRegistryNodeSize;
        std::uint32_t key = 0;
        std::uintptr_t next = 0;
        if (!ReadValue(node + kRegistryNodeKey, key) || !ReadValue(node, next)) {
            return false;
        }
        if (key == hash) {
            std::uintptr_t found = 0;
            if (!ReadValue(node + kRegistryNodeStorage, found) || found == 0 ||
                !mc::IsReadableMemory(reinterpret_cast<const void*>(found), kStorageMinimumSize)) {
                return false;
            }
            storage = found;
            return true;
        }
        index = next;
    }
    return false;
}

bool GetStorageCached(std::uintptr_t registry, std::uint32_t hash, std::uintptr_t& storage) {
    thread_local StorageCacheEntry cache[kStorageCacheSlots];
    const std::uint64_t window = GetTickCount64() / kStorageCacheWindowMs;
    const std::size_t slot =
        static_cast<std::size_t>((hash ^ static_cast<std::uint32_t>(registry >> 4)) % kStorageCacheSlots);
    StorageCacheEntry& entry = cache[slot];
    if (entry.window == window && entry.registry == registry && entry.hash == hash) {
        if (entry.storage == 0) {
            return false;
        }
        storage = entry.storage;
        return true;
    }
    std::uintptr_t found = 0;
    const bool ok = FindStorageRaw(registry, hash, found);
    entry.registry = registry;
    entry.hash = hash;
    entry.storage = ok ? found : 0;
    entry.window = window;
    if (!ok) {
        return false;
    }
    storage = found;
    return true;
}

bool LookupSparseIndex(std::uintptr_t storage, std::uint32_t entity, std::uint32_t& index) {
    if (!mc::IsReadableMemory(reinterpret_cast<const void*>(storage), kStorageMinimumSize)) {
        return false;
    }
    std::uintptr_t sparseBegin = 0;
    std::uintptr_t sparseEnd = 0;
    if (!ReadValue(storage + kStorageSparseBegin, sparseBegin) ||
        !ReadValue(storage + kStorageSparseEnd, sparseEnd) || sparseBegin == 0 || sparseEnd <= sparseBegin) {
        return false;
    }
    const std::uintptr_t sparseSpan = sparseEnd - sparseBegin;
    if ((sparseSpan % sizeof(std::uintptr_t)) != 0) {
        return false;
    }
    const std::uintptr_t pageCount = sparseSpan / sizeof(std::uintptr_t);
    const std::uint32_t entityIndex = entity & kEntityMask;
    const std::uintptr_t pageIndex = entityIndex >> 11;
    if (pageIndex >= pageCount || pageCount > 0x40000) {
        return false;
    }
    std::uintptr_t page = 0;
    if (!ReadValue(sparseBegin + pageIndex * sizeof(std::uintptr_t), page) || page == 0) {
        return false;
    }
    std::uint32_t entry = 0;
    if (!ReadValue(page + static_cast<std::uintptr_t>(entityIndex & 0x7FF) * sizeof(std::uint32_t), entry)) {
        return false;
    }
    if ((entry ^ (entity & kVersionMask)) >= kEntityMask) {
        return false;
    }
    index = entry & kEntityMask;
    return true;
}

bool HasComponent(std::uintptr_t registry, std::uint32_t entity, std::uint32_t hash) {
    std::uintptr_t storage = 0;
    std::uint32_t index = 0;
    return GetStorageCached(registry, hash, storage) && LookupSparseIndex(storage, entity, index);
}

bool FindComponentAddress(std::uintptr_t registry, std::uint32_t entity, std::uint32_t hash, std::size_t size,
                          std::uintptr_t& address) {
    std::uintptr_t storage = 0;
    std::uint32_t index = 0;
    if (!GetStorageCached(registry, hash, storage) || !LookupSparseIndex(storage, entity, index)) {
        return false;
    }
    std::uintptr_t pages = 0;
    if (!ReadValue(storage + kStoragePackedPages, pages) || pages == 0) {
        return false;
    }
    std::uintptr_t page = 0;
    if (!ReadValue(pages + static_cast<std::uintptr_t>(index >> 7) * sizeof(std::uintptr_t), page) || page == 0) {
        return false;
    }
    const std::uintptr_t candidate =
        page + static_cast<std::uintptr_t>(index & 0x7F) * static_cast<std::uintptr_t>(size);
    if (!mc::IsReadableMemory(reinterpret_cast<const void*>(candidate), size)) {
        return false;
    }
    address = candidate;
    return true;
}

// ---------------------------------------------------------------------------
// Thread-local selection state + hook callbacks
// ---------------------------------------------------------------------------

thread_local bool t_Selected = false;
thread_local float t_Tint[4] = {0.0f, 0.0f, 0.0f, 0.0f};
thread_local std::uintptr_t t_NoAllocDestination = 0;

void ResetSelection() {
    t_Selected = false;
    t_NoAllocDestination = 0;
}

void EvaluateActor(std::uintptr_t actor) {
    if (!g_Enabled.load(std::memory_order_relaxed)) {
        return;
    }
    if (!mc::IsReadableMemory(reinterpret_cast<const void*>(actor), kActorIdentifierOffset + sizeof(std::uint32_t))) {
        return;
    }
    std::uintptr_t registry = 0;
    std::uint32_t entity = 0;
    if (!ReadValue(actor + kActorRegistryOffset, registry) || registry == 0 ||
        !ReadValue(actor + kActorIdentifierOffset, entity)) {
        return;
    }
    if (g_PlayersOnly.load(std::memory_order_relaxed) &&
        !HasComponent(registry, entity, kPlayerHash)) {
        return;
    }
    std::uintptr_t hurtComponent = 0;
    if (!FindComponentAddress(registry, entity, kMobHurtTimeHash, kMobHurtTimeSize, hurtComponent)) {
        return;
    }
    std::int32_t hurtTime = 0;
    if (!ReadValue(hurtComponent, hurtTime) || hurtTime <= 0) {
        return;
    }
    t_Tint[0] = Clamp01(g_Red.load(std::memory_order_relaxed));
    t_Tint[1] = Clamp01(g_Green.load(std::memory_order_relaxed));
    t_Tint[2] = Clamp01(g_Blue.load(std::memory_order_relaxed));
    t_Tint[3] = ClampOpacity(g_Alpha.load(std::memory_order_relaxed));
    t_Selected = true;
    t_NoAllocDestination = 0;
}

void ProcessOverlayActor(std::uintptr_t actor) {
#if defined(_MSC_VER)
    __try {
        EvaluateActor(actor);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ResetSelection();
    }
#else
    EvaluateActor(actor);
#endif
}

void ApplyOverlayColor(std::uintptr_t rbp, std::uintptr_t renderData) {
    if (!t_Selected) {
        return;
    }
    if (!g_Enabled.load(std::memory_order_relaxed)) {
        ResetSelection();
        return;
    }
    const std::uintptr_t stackColor = rbp + kOverlayColorStackOffset;
    if (!SafeWriteBytes(reinterpret_cast<void*>(stackColor), t_Tint, kOverlayColorSize)) {
        ResetSelection();
        return;
    }

    // Detect the no-allocation path at OverlayColor: end != capacity means
    // the vanilla code will stamp a hardcoded R=0.8 at [end] and copy GBA from
    // the stack local. OverlayStore then completes the append; we restamp the
    // full tint there. On the grow path the stack float[4] we just wrote is
    // copied verbatim by the vector grow helper.
    t_NoAllocDestination = 0;
    if (!mc::IsReadableMemory(reinterpret_cast<const void*>(renderData + kRenderVectorEndOffset),
                              kRenderVectorCapOffset - kRenderVectorEndOffset + sizeof(std::uintptr_t))) {
        return;
    }
    std::uintptr_t end = 0;
    std::uintptr_t capacity = 0;
    if (!ReadValue(renderData + kRenderVectorEndOffset, end) ||
        !ReadValue(renderData + kRenderVectorCapOffset, capacity)) {
        return;
    }
    if (end != capacity && end != 0 &&
        mc::IsReadableMemory(reinterpret_cast<const void*>(end), kOverlayColorSize)) {
        t_NoAllocDestination = end;
    }
}

void ProcessOverlayColor(std::uintptr_t rbp, std::uintptr_t renderData) {
#if defined(_MSC_VER)
    __try {
        ApplyOverlayColor(rbp, renderData);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ResetSelection();
    }
#else
    ApplyOverlayColor(rbp, renderData);
#endif
}

void ApplyOverlayStore() {
    if (!t_Selected) {
        return;
    }
    if (g_Enabled.load(std::memory_order_relaxed) && t_NoAllocDestination != 0) {
        (void)SafeWriteBytes(reinterpret_cast<void*>(t_NoAllocDestination), t_Tint, kOverlayColorSize);
    }
    ResetSelection();
}

void ProcessOverlayStore() {
#if defined(_MSC_VER)
    __try {
        ApplyOverlayStore();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ResetSelection();
    }
#else
    ApplyOverlayStore();
#endif
}

// ---------------------------------------------------------------------------
// Hook installation
// ---------------------------------------------------------------------------

bool g_HooksInstalled = false;

template <std::size_t N>
bool MatchesSite(std::uintptr_t address, const std::array<std::uint8_t, N>& expected) {
    std::array<std::uint8_t, N> actual{};
    return mc::SafeReadBytes(reinterpret_cast<const void*>(address), actual.data(), actual.size()) &&
           actual == expected;
}

} // namespace

bool IsHitColorEnabled() {
    LoadConfigOnce();
    return g_Enabled.load(std::memory_order_relaxed);
}

void SetHitColorEnabled(bool enabled) {
    LoadConfigOnce();
    if (g_Enabled.load(std::memory_order_relaxed) == enabled) {
        return;
    }
    g_Enabled.store(enabled, std::memory_order_relaxed);
    SaveConfig();
    Log("Hit Color: %s", enabled ? "enabled" : "disabled");
}

bool IsHitColorPlayersOnly() {
    LoadConfigOnce();
    return g_PlayersOnly.load(std::memory_order_relaxed);
}

void SetHitColorPlayersOnly(bool playersOnly) {
    LoadConfigOnce();
    if (g_PlayersOnly.load(std::memory_order_relaxed) == playersOnly) {
        return;
    }
    g_PlayersOnly.store(playersOnly, std::memory_order_relaxed);
    SaveConfig();
}

void GetHitColor(float outRgba[4]) {
    LoadConfigOnce();
    if (outRgba == nullptr) {
        return;
    }
    outRgba[0] = g_Red.load(std::memory_order_relaxed);
    outRgba[1] = g_Green.load(std::memory_order_relaxed);
    outRgba[2] = g_Blue.load(std::memory_order_relaxed);
    outRgba[3] = g_Alpha.load(std::memory_order_relaxed);
}

void SetHitColor(float r, float g, float b, float a) {
    LoadConfigOnce();
    const float nr = Clamp01(r);
    const float ng = Clamp01(g);
    const float nb = Clamp01(b);
    const float na = ClampOpacity(a);
    const float eps = 0.0001f;
    if (std::fabs(g_Red.load(std::memory_order_relaxed) - nr) < eps &&
        std::fabs(g_Green.load(std::memory_order_relaxed) - ng) < eps &&
        std::fabs(g_Blue.load(std::memory_order_relaxed) - nb) < eps &&
        std::fabs(g_Alpha.load(std::memory_order_relaxed) - na) < eps) {
        return;
    }
    g_Red.store(nr, std::memory_order_relaxed);
    g_Green.store(ng, std::memory_order_relaxed);
    g_Blue.store(nb, std::memory_order_relaxed);
    g_Alpha.store(na, std::memory_order_relaxed);
    SaveConfig();
}

float GetHitColorOpacity() {
    LoadConfigOnce();
    return g_Alpha.load(std::memory_order_relaxed);
}

void SetHitColorOpacity(float alpha) {
    LoadConfigOnce();
    SetHitColor(g_Red.load(std::memory_order_relaxed), g_Green.load(std::memory_order_relaxed),
                g_Blue.load(std::memory_order_relaxed), alpha);
}

} // namespace aetherium::sdk

// ---------------------------------------------------------------------------
// C-linkage bridge called from hit_color_stub.asm
// ---------------------------------------------------------------------------

extern "C" {

void HitColor_OverlayActorStub();
void HitColor_OverlayColorStub();
void HitColor_OverlayStoreStub();

void* g_TrampolineOverlayActor = nullptr;
void* g_TrampolineOverlayColor = nullptr;
void* g_TrampolineOverlayStore = nullptr;

void HitColor_OnOverlayActor(aetherium::sdk::HitColorRegisters* registers) {
    aetherium::sdk::ResetSelection();
    aetherium::sdk::ProcessOverlayActor(static_cast<std::uintptr_t>(registers->rsi));
}

void HitColor_OnOverlayColor(aetherium::sdk::HitColorRegisters* registers) {
    aetherium::sdk::ProcessOverlayColor(static_cast<std::uintptr_t>(registers->rbp),
                                        static_cast<std::uintptr_t>(registers->r12));
}

void HitColor_OnOverlayStore(aetherium::sdk::HitColorRegisters*) {
    aetherium::sdk::ProcessOverlayStore();
}

} // extern "C"

namespace aetherium::sdk {

bool InstallHitColorHooks() {
    LoadConfigOnce();
    if (g_HooksInstalled) {
        return true;
    }
    const mc::ModuleInfo& info = mc::GetModuleInfo();
    if (!info.versionValid || info.base == 0 || info.versionParts[1] != 26 || info.versionParts[2] != 71) {
        Log("Hit Color: requires Minecraft Bedrock 26.71 (detected version=%s); hooks skipped",
            info.version.empty() ? "unknown" : info.version.c_str());
        return false;
    }

    const std::uintptr_t actorSite = info.base + kRvaOverlayActor;
    const std::uintptr_t colorSite = info.base + kRvaOverlayColor;
    const std::uintptr_t storeSite = info.base + kRvaOverlayStore;
    if (!MatchesSite(actorSite, kOverlayActorFingerprint) ||
        !MatchesSite(colorSite, kOverlayColorFingerprint) ||
        !MatchesSite(storeSite, kOverlayStoreFingerprint)) {
        Log("Hit Color: 26.71 hurt-overlay fingerprints mismatch; hooks skipped");
        return false;
    }

    const MH_STATUS actorStatus = MH_CreateHook(
        reinterpret_cast<void*>(actorSite), reinterpret_cast<void*>(&HitColor_OverlayActorStub),
        reinterpret_cast<void**>(&g_TrampolineOverlayActor));
    if (actorStatus != MH_OK) {
        Log("Hit Color: MH_CreateHook(OverlayActor) failed: %d", static_cast<int>(actorStatus));
        return false;
    }
    const MH_STATUS colorStatus = MH_CreateHook(
        reinterpret_cast<void*>(colorSite), reinterpret_cast<void*>(&HitColor_OverlayColorStub),
        reinterpret_cast<void**>(&g_TrampolineOverlayColor));
    if (colorStatus != MH_OK) {
        Log("Hit Color: MH_CreateHook(OverlayColor) failed: %d", static_cast<int>(colorStatus));
        (void)MH_RemoveHook(reinterpret_cast<void*>(actorSite));
        g_TrampolineOverlayActor = nullptr;
        return false;
    }
    const MH_STATUS storeStatus = MH_CreateHook(
        reinterpret_cast<void*>(storeSite), reinterpret_cast<void*>(&HitColor_OverlayStoreStub),
        reinterpret_cast<void**>(&g_TrampolineOverlayStore));
    if (storeStatus != MH_OK) {
        Log("Hit Color: MH_CreateHook(OverlayStore) failed: %d", static_cast<int>(storeStatus));
        (void)MH_RemoveHook(reinterpret_cast<void*>(colorSite));
        (void)MH_RemoveHook(reinterpret_cast<void*>(actorSite));
        g_TrampolineOverlayColor = nullptr;
        g_TrampolineOverlayActor = nullptr;
        return false;
    }

    g_HooksInstalled = true;
    Log("Hit Color: 26.71 hurt-overlay hooks queued (actor=%p color=%p store=%p)", reinterpret_cast<void*>(actorSite),
        reinterpret_cast<void*>(colorSite), reinterpret_cast<void*>(storeSite));
    return true;
}

bool AreHitColorHooksInstalled() {
    return g_HooksInstalled;
}

} // namespace aetherium::sdk
