// Primed TNT Timer - floating fuse countdown pills for Minecraft Bedrock 26.71.
//
// Resolved 26.71 read chain (all offsets verified against the local
// 1.26.71.14 image; no detours are installed, everything is read-only):
//   * Actor::getLevel() = Actor+0x1D8 (tiny getter at RVA 0x3772D0:
//     "48 8B 81 D8 01 00 00 C3").
//   * The game's Level::getRuntimeActorList helper (RVA 0x2B4A130) reads the
//     runtime actor list holder at Level+0x4B0, walks its intrusive list
//     (sentinel node at holder+0x10; node layout: next +0x00, prev +0x08,
//     ActorUniqueID +0x10) and resolves every id through RVA 0x31FB5C0.
//     Aetherium replicates exactly that walk so no game-owned std::vector is
//     ever allocated for us, and stops the moment a node stops validating
//     (the list was mutated mid-walk by the server thread).
//   * RVA 0x31FB5C0: ActorUniqueID -> Actor* resolver, ABI
//     (rcx=list holder, rdx=uint64 id, r8=fetchPlayerOnly); the game's own
//     list walk passes false.
// Primed TNT filter: ActorDefinitionIdentifierComponent (FNV-1a 0xDEB6534F,
// 0xB0 bytes) mFullName std::string at +0x60 == "minecraft:tnt".
// Fuse ticks: SynchedActorDataComponent (0xE642016B, 0x48 bytes) mItemsArray
// std::vector<DataItem*> at +0x00, slot 55 (ActorDataIDs::FuseTime) with
// DataItem2<int>::mValue at +0x0C. Position: StateVectorComponent
// (0x1B5D5238, 0x24 bytes) Pos at +0x00. Projection reuses the Block
// Outlines ClientInstance matrix chain. Every read is SEH/fault guarded and a
// failed plausibility check just drops the entity for that scan.

#include "sdk/tnt_timer.h"

#include "config.h"
#include "input.h"
#include "log.h"
#include "mc/bedrock.h"
#include "mc/sdk.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

namespace aetherium::sdk {
namespace {

// ---------------------------------------------------------------------------
// 26.71 call sites / fingerprints
// ---------------------------------------------------------------------------

constexpr std::uintptr_t kRvaLevelActorList = 0x2B4A130ULL;    // Level::getRuntimeActorList helper
constexpr std::uintptr_t kRvaRuntimeActorResolve = 0x31FB5C0ULL; // id -> Actor* resolver

// First 30 bytes of the Level actor-list helper (includes the
// "mov rsi,[rcx+0x4B0]" list-holder load).
constexpr std::array<std::uint8_t, 30> kLevelActorListFingerprint{
    0x55, 0x41, 0x56, 0x56, 0x57, 0x53, 0x48, 0x83, 0xEC, 0x40, 0x48, 0x8D,
    0x6C, 0x24, 0x40, 0x48, 0xC7, 0x45, 0xF8, 0xFE, 0xFF, 0xFF, 0xFF, 0x48,
    0x8B, 0xB1, 0xB0, 0x04, 0x00, 0x00,
};
// First 29 bytes of the id -> Actor* resolver.
constexpr std::array<std::uint8_t, 29> kRuntimeActorResolveFingerprint{
    0x55, 0x41, 0x56, 0x56, 0x57, 0x53, 0x48, 0x81, 0xEC, 0xC0, 0x00, 0x00,
    0x00, 0x48, 0x8D, 0xAC, 0x24, 0x80, 0x00, 0x00, 0x00, 0x48, 0xC7, 0x45,
    0x38, 0xFE, 0xFF, 0xFF, 0xFF,
};

constexpr std::uintptr_t kOffActorLevel = 0x1D8;     // Actor -> Level
constexpr std::uintptr_t kOffLevelActorList = 0x4B0; // Level -> runtime list holder
constexpr std::uintptr_t kOffListSentinel = 0x10;    // holder -> sentinel node
constexpr std::uintptr_t kOffListNodeValue = 0x10;    // node -> ActorUniqueID

constexpr std::uint32_t kSynchedActorDataHash = 0xE642016Bu; // SynchedActorDataComponent
constexpr std::size_t kSynchedActorDataSize = 0x48;
constexpr std::size_t kFuseDataSlot = 55;                   // ActorDataIDs::FuseTime
constexpr std::size_t kFuseValueOffset = 0x0C;               // DataItem2<int>::mValue
constexpr std::size_t kFuseMaxVectorBytes = 136 * 8;         // 136 data item slots
constexpr int kFuseTickLimit = 40000;                        // plausible fuse upper bound

constexpr std::uint32_t kActorDefinitionHash = 0xDEB6534Fu; // ActorDefinitionIdentifierComponent
constexpr std::size_t kActorDefinitionSize = 0xB0;
constexpr std::size_t kOffIdentifierFullName = 0x60;        // std::string mFullName

constexpr std::uint32_t kStateVectorHash = 0x1B5D5238u; // StateVectorComponent
constexpr std::size_t kStateVectorSize = 0x24;
constexpr std::size_t kOffStateVectorPos = 0x00;        // Vec3<float> Pos

// Camera chain (identical to src/sdk/block_outlines.cpp).
constexpr std::uintptr_t kOffClientMatrices = 0x1D0;
constexpr std::uintptr_t kOffMatrices = 0x1680;
constexpr std::uintptr_t kOffView = 0x3C0;
constexpr std::uintptr_t kOffProjection = 0x440;
constexpr std::uintptr_t kOffClientCamera = 0x1F0;
constexpr std::uintptr_t kOffCamera = 0x488;
constexpr std::uintptr_t kOffOrigin = 0x660;
constexpr std::uintptr_t kOffLiveProjection = 0xF58;

constexpr float kWorldLimit = 30000000.0f;
constexpr float kTntAnchorY = 1.15f;  // pill anchor floats above the TNT center
constexpr float kFuseTicksVanilla = 80.0f;
// Hard bounds for the scan: intrusive-list walk length and published pills.
constexpr std::size_t kMaxNodesPerScan = 400;
constexpr std::size_t kMaxPills = 64;
// Entity refresh cadence; the fuse only changes at the game's 20 Hz tick rate.
constexpr ULONGLONG kEntityScanIntervalMs = 50;

// ---------------------------------------------------------------------------
// Settings + JSON config persistence
// ---------------------------------------------------------------------------

std::atomic<bool> g_Enabled{false};
std::atomic<float> g_MaxDistance{kTntTimerDefaultDistance};
std::atomic<bool> g_ProgressBar{true};
std::atomic<bool> g_DistanceScaling{true};
std::atomic<int> g_Precision{kTntTimerPrecisionTwoDecimals};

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

int ParseInt(const std::string& text, int fallback) {
    if (text.empty()) {
        return fallback;
    }
    char* end = nullptr;
    const long value = std::strtol(text.c_str(), &end, 10);
    if (end == text.c_str()) {
        return fallback;
    }
    return static_cast<int>(value);
}

float ClampDistance(float value) {
    if (!(value == value)) { // NaN
        return kTntTimerDefaultDistance;
    }
    return std::clamp(value, kTntTimerMinDistance, kTntTimerMaxDistance);
}

int ClampPrecision(int value) {
    if (value < 0 || value >= kTntTimerPrecisionCount) {
        return kTntTimerPrecisionTwoDecimals;
    }
    return value;
}

std::string FormatFloat(float value) {
    char buffer[32] = {};
    std::snprintf(buffer, sizeof(buffer), "%.6f", static_cast<double>(value));
    return std::string(buffer);
}

void SaveConfig() {
    std::string text = config::LoadText();
    config::SetFlatValue(text, "tnt_timer_enabled",
                         g_Enabled.load(std::memory_order_relaxed) ? "true" : "false");
    config::SetFlatValue(text, "tnt_timer_max_distance",
                         FormatFloat(g_MaxDistance.load(std::memory_order_relaxed)));
    config::SetFlatValue(text, "tnt_timer_progress_bar",
                         g_ProgressBar.load(std::memory_order_relaxed) ? "true" : "false");
    config::SetFlatValue(text, "tnt_timer_distance_scaling",
                         g_DistanceScaling.load(std::memory_order_relaxed) ? "true" : "false");
    char precisionText[16] = {};
    std::snprintf(precisionText, sizeof(precisionText), "%d", g_Precision.load(std::memory_order_relaxed));
    config::SetFlatValue(text, "tnt_timer_precision", precisionText);
    if (!config::SaveText(text)) {
        Log("TNT Timer: could not write config");
    }
}

void LoadConfigOnce() {
    static std::once_flag once;
    std::call_once(once, []() {
        const std::string text = config::LoadText();
        if (!text.empty()) {
            std::string value;
            if (config::FindJsonValue(text, "tnt_timer_enabled", value)) {
                g_Enabled.store(ParseBool(value), std::memory_order_relaxed);
            }
            if (config::FindJsonValue(text, "tnt_timer_max_distance", value)) {
                float parsed = kTntTimerDefaultDistance;
                if (ParseFloat(value, parsed)) {
                    g_MaxDistance.store(ClampDistance(parsed), std::memory_order_relaxed);
                }
            }
            if (config::FindJsonValue(text, "tnt_timer_progress_bar", value)) {
                g_ProgressBar.store(ParseBool(value), std::memory_order_relaxed);
            }
            if (config::FindJsonValue(text, "tnt_timer_distance_scaling", value)) {
                g_DistanceScaling.store(ParseBool(value), std::memory_order_relaxed);
            }
            if (config::FindJsonValue(text, "tnt_timer_precision", value)) {
                g_Precision.store(ClampPrecision(ParseInt(value, kTntTimerPrecisionTwoDecimals)),
                                  std::memory_order_relaxed);
            }
        }
        Log("TNT Timer: loaded config (enabled=%d maxDistance=%.0f progressBar=%d distanceScaling=%d precision=%d)",
            g_Enabled.load(std::memory_order_relaxed) ? 1 : 0,
            static_cast<double>(g_MaxDistance.load(std::memory_order_relaxed)),
            g_ProgressBar.load(std::memory_order_relaxed) ? 1 : 0,
            g_DistanceScaling.load(std::memory_order_relaxed) ? 1 : 0,
            g_Precision.load(std::memory_order_relaxed));
    });
}

// ---------------------------------------------------------------------------
// Runtime snapshot (overlay thread only)
// ---------------------------------------------------------------------------

struct TntWorldEntry {
    float x = 0.0f; // world anchor (already includes the +1.15 Y offset)
    float y = 0.0f;
    float z = 0.0f;
    float secondsLeft = 0.0f;
    float progress = 0.0f;
    float distance = 0.0f;
};

std::vector<TntWorldEntry> g_WorldEntries;
std::vector<TntTimerPill> g_Pills;
ULONGLONG g_LastScanMs = 0;
ULONGLONG g_LastFaultLogMs = 0;

std::atomic<bool> g_ScanReady{false};
std::uintptr_t g_ResolveFn = 0;

bool IsGameCode(const void* ptr) {
    const mc::ModuleInfo& info = mc::GetModuleInfo();
    const std::uintptr_t address = reinterpret_cast<std::uintptr_t>(ptr);
    return info.textStart != 0 && address >= info.textStart && address < info.textStart + info.textSize;
}

template <std::size_t N>
bool MatchesSite(std::uintptr_t address, const std::array<std::uint8_t, N>& expected) {
    std::array<std::uint8_t, N> actual{};
    return mc::SafeReadBytes(reinterpret_cast<const void*>(address), actual.data(), actual.size()) &&
           actual == expected;
}

void LogScanFaultOnce(ULONGLONG& lastLogMs) {
    const ULONGLONG now = GetTickCount64();
    if (lastLogMs == 0 || now - lastLogMs >= 5000) {
        lastLogMs = now;
        Log("TNT Timer: entity scan aborted (list mutated mid-walk or resolver fault)");
    }
}

// SEH thunk for the id -> Actor* resolver. Raw pointers only: MSVC requires
// functions containing __try to stay free of unwound objects.
using RuntimeActorResolveFn = void*(__fastcall*)(void*, std::uint64_t, bool);

bool SehCallRuntimeActorResolve(std::uintptr_t fn, void* holder, std::uint64_t id, void** out) {
    if (out != nullptr) {
        *out = nullptr;
    }
#if defined(_MSC_VER)
    __try {
        if (out != nullptr) {
            *out = reinterpret_cast<RuntimeActorResolveFn>(fn)(holder, id, false);
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
#else
    if (out != nullptr) {
        *out = reinterpret_cast<RuntimeActorResolveFn>(fn)(holder, id, false);
    }
    return true;
#endif
}

// Reads an MSVC-layout std::string from a component at `offset` into `out`
// (outSize bytes including room for the terminator). Returns false on any
// implausible layout; callers treat that as "not this component".
bool ReadMsvcString(std::uintptr_t component, std::size_t offset, char* out, std::size_t outSize) {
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
    if (capacity >= 16) { // heap-allocated buffer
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

// True when the actor's ActorDefinitionIdentifierComponent full name is
// exactly "minecraft:tnt" (the primed TNT entity).
bool IsPrimedTntActor(void* actor) {
    void* ident = mc::FindActorComponent(actor, kActorDefinitionHash, kActorDefinitionSize);
    if (ident == nullptr) {
        return false;
    }
    char name[48] = {};
    if (!ReadMsvcString(reinterpret_cast<std::uintptr_t>(ident), kOffIdentifierFullName, name,
                        sizeof(name))) {
        return false;
    }
    return std::strcmp(name, "minecraft:tnt") == 0;
}

// Reads the remaining fuse ticks (DataItem slot 55) and the world position.
bool ReadTntFuseAndPosition(void* actor, int& fuseTicks, float pos[3]) {
    void* synched = mc::FindActorComponent(actor, kSynchedActorDataHash, kSynchedActorDataSize);
    if (synched == nullptr) {
        return false;
    }
    const std::uintptr_t itemsBegin =
        reinterpret_cast<std::uintptr_t>(mc::SafeReadPointer(synched));
    const std::uintptr_t itemsEnd = reinterpret_cast<std::uintptr_t>(
        mc::SafeReadPointer(static_cast<unsigned char*>(synched) + 0x08));
    if (itemsBegin == 0 || itemsEnd < itemsBegin) {
        return false;
    }
    const std::size_t span = static_cast<std::size_t>(itemsEnd - itemsBegin);
    if ((span % 8) != 0 || span < (kFuseDataSlot + 1) * 8 || span > kFuseMaxVectorBytes) {
        return false; // not a plausible DataItem* array
    }
    void* item = mc::SafeReadPointer(reinterpret_cast<const void*>(itemsBegin + kFuseDataSlot * 8));
    if (item == nullptr || !mc::IsReadableMemory(item, 0x10)) {
        return false; // slot empty: no fuse on this entity
    }
    if (!IsGameCode(mc::SafeReadPointer(item))) {
        return false; // DataItem must start with a game vtable
    }
    int value = 0;
    if (!mc::SafeReadBytes(static_cast<unsigned char*>(item) + kFuseValueOffset, &value, sizeof(value))) {
        return false;
    }
    if (value < 0 || value > kFuseTickLimit) {
        return false;
    }
    void* stateVec = mc::FindActorComponent(actor, kStateVectorHash, kStateVectorSize);
    if (stateVec == nullptr) {
        return false;
    }
    float p[3] = {};
    if (!mc::SafeReadBytes(static_cast<unsigned char*>(stateVec) + kOffStateVectorPos, p, sizeof(p))) {
        return false;
    }
    if (!std::isfinite(p[0]) || !std::isfinite(p[1]) || !std::isfinite(p[2]) ||
        std::fabs(p[0]) > kWorldLimit || std::fabs(p[1]) > 1.0e6f || std::fabs(p[2]) > kWorldLimit) {
        return false;
    }
    fuseTicks = value;
    pos[0] = p[0];
    pos[1] = p[1];
    pos[2] = p[2];
    return true;
}

// Walks the Level's runtime actor list (bounded) and refreshes g_WorldEntries
// with every primed TNT inside maxDistance of the camera origin.
void CollectWorldEntries(const float origin[3], float maxDistance) {
    g_WorldEntries.clear();
    void* player = mc::GetLocalPlayerActor();
    if (player == nullptr) {
        return;
    }
    const std::uintptr_t level = reinterpret_cast<std::uintptr_t>(
        mc::SafeReadPointer(static_cast<unsigned char*>(player) + kOffActorLevel));
    if (level == 0 || !mc::IsReadableMemory(reinterpret_cast<const void*>(level), kOffLevelActorList + 8)) {
        return;
    }
    const std::uintptr_t holder = reinterpret_cast<std::uintptr_t>(
        mc::SafeReadPointer(reinterpret_cast<const void*>(level + kOffLevelActorList)));
    if (holder == 0 || !mc::IsReadableMemory(reinterpret_cast<const void*>(holder), 0x18)) {
        return;
    }
    const std::uintptr_t sentinel = reinterpret_cast<std::uintptr_t>(
        mc::SafeReadPointer(reinterpret_cast<const void*>(holder + kOffListSentinel)));
    if (sentinel == 0) {
        return;
    }
    std::uintptr_t node = reinterpret_cast<std::uintptr_t>(mc::SafeReadPointer(reinterpret_cast<const void*>(sentinel)));
    std::size_t walked = 0;
    while (node != 0 && node != sentinel && walked < kMaxNodesPerScan) {
        ++walked;
        if (!mc::IsReadableMemory(reinterpret_cast<const void*>(node), 0x18)) {
            LogScanFaultOnce(g_LastFaultLogMs);
            return; // torn list; the next 20 Hz scan retries
        }
        const std::uint64_t id = mc::ReadOr<std::uint64_t>(
            reinterpret_cast<const void*>(node + kOffListNodeValue), 0);
        if (id != 0) {
            void* actor = nullptr;
            if (SehCallRuntimeActorResolve(g_ResolveFn, reinterpret_cast<void*>(holder), id, &actor) &&
                actor != nullptr && mc::IsReadableMemory(actor, 0x20) && IsPrimedTntActor(actor)) {
                int fuseTicks = 0;
                float pos[3] = {};
                if (ReadTntFuseAndPosition(actor, fuseTicks, pos)) {
                    const float dx = pos[0] - origin[0];
                    const float dy = pos[1] + kTntAnchorY - origin[1];
                    const float dz = pos[2] - origin[2];
                    const float distance = std::sqrt(dx * dx + dy * dy + dz * dz);
                    if (std::isfinite(distance) && distance <= maxDistance) {
                        TntWorldEntry entry;
                        entry.x = pos[0];
                        entry.y = pos[1] + kTntAnchorY;
                        entry.z = pos[2];
                        entry.secondsLeft = std::max(0.0f, static_cast<float>(fuseTicks) / 20.0f);
                        entry.progress =
                            std::clamp(static_cast<float>(fuseTicks) / kFuseTicksVanilla, 0.0f, 1.0f);
                        entry.distance = distance;
                        g_WorldEntries.push_back(entry);
                    }
                }
            }
        }
        node = reinterpret_cast<std::uintptr_t>(mc::SafeReadPointer(reinterpret_cast<const void*>(node)));
        if (node != 0 && (node & 7) != 0) {
            LogScanFaultOnce(g_LastFaultLogMs);
            return; // unaligned next pointer: stop the walk
        }
    }
}

// ---------------------------------------------------------------------------
// Camera projection (same chain as src/sdk/block_outlines.cpp)
// ---------------------------------------------------------------------------

struct TntCamera {
    bool valid = false;
    float col0[4] = {};   // combined view-projection column 0 (clip x row)
    float col1[4] = {};   // combined view-projection column 1 (clip y row)
    float col3[4] = {};   // combined view-projection column 3 (clip w row)
    float origin[3] = {}; // camera render origin
};

bool FiniteRange(const float* values, int count, float limit) {
    for (int i = 0; i < count; ++i) {
        if (!std::isfinite(values[i]) || std::fabs(values[i]) > limit) {
            return false;
        }
    }
    return true;
}

template <typename T>
bool ReadValue(std::uintptr_t address, T& out) {
    return mc::SafeReadBytes(reinterpret_cast<const void*>(address), &out, sizeof(T));
}

bool ReadTntCamera(TntCamera& out) {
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
        !mc::SafeReadBytes(reinterpret_cast<const void*>(matrices + kOffProjection), projection,
                           sizeof(projection)) ||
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
        live[0] > 0.01f && live[5] > 0.01f && live[0] < 1000.0f && live[5] < 1000.0f &&
        projection[0] > 0.01f && projection[5] > 0.01f) {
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
        out.col0[row] = combined[row * 4 + 0];
        out.col1[row] = combined[row * 4 + 1];
        out.col3[row] = combined[row * 4 + 3];
    }
    out.origin[0] = origin[0];
    out.origin[1] = origin[1];
    out.origin[2] = origin[2];
    out.valid = true;
    return true;
}

// ---------------------------------------------------------------------------
// 26.71 availability gate (version + fingerprints, resolved once)
// ---------------------------------------------------------------------------

bool EnsureScanReady() {
    if (g_ScanReady.load(std::memory_order_acquire)) {
        return true;
    }
    static std::once_flag once;
    std::call_once(once, []() {
        const mc::ModuleInfo& info = mc::GetModuleInfo();
        if (!info.versionValid || info.base == 0 || info.versionParts[1] != 26 ||
            info.versionParts[2] != 71) {
            Log("TNT Timer: requires Minecraft Bedrock 26.71 (detected version=%s); scan disabled",
                info.version.empty() ? "unknown" : info.version.c_str());
            return;
        }
        const std::uintptr_t listHelper = info.base + kRvaLevelActorList;
        const std::uintptr_t resolver = info.base + kRvaRuntimeActorResolve;
        if (!MatchesSite(listHelper, kLevelActorListFingerprint) ||
            !MatchesSite(resolver, kRuntimeActorResolveFingerprint)) {
            Log("TNT Timer: 26.71 runtime actor list fingerprint mismatch; scan disabled");
            return;
        }
        g_ResolveFn = resolver;
        g_ScanReady.store(true, std::memory_order_release);
        Log("TNT Timer: 26.71 runtime actor list ready (helper=%p resolver=%p)",
            reinterpret_cast<void*>(listHelper), reinterpret_cast<void*>(resolver));
    });
    return g_ScanReady.load(std::memory_order_acquire);
}

} // namespace

// ---------------------------------------------------------------------------
// Public settings API
// ---------------------------------------------------------------------------

bool IsTntTimerEnabled() {
    LoadConfigOnce();
    return g_Enabled.load(std::memory_order_relaxed);
}

void SetTntTimerEnabled(bool enabled) {
    LoadConfigOnce();
    if (g_Enabled.load(std::memory_order_relaxed) == enabled) {
        return;
    }
    g_Enabled.store(enabled, std::memory_order_relaxed);
    SaveConfig();
    Log("TNT Timer: %s", enabled ? "enabled" : "disabled");
}

float GetTntTimerMaxDistance() {
    LoadConfigOnce();
    return g_MaxDistance.load(std::memory_order_relaxed);
}

void SetTntTimerMaxDistance(float blocks) {
    LoadConfigOnce();
    const float clamped = ClampDistance(blocks);
    if (std::fabs(g_MaxDistance.load(std::memory_order_relaxed) - clamped) < 0.0005f) {
        return;
    }
    g_MaxDistance.store(clamped, std::memory_order_relaxed);
    SaveConfig();
}

bool IsTntTimerProgressBarEnabled() {
    LoadConfigOnce();
    return g_ProgressBar.load(std::memory_order_relaxed);
}

void SetTntTimerProgressBarEnabled(bool enabled) {
    LoadConfigOnce();
    if (g_ProgressBar.load(std::memory_order_relaxed) == enabled) {
        return;
    }
    g_ProgressBar.store(enabled, std::memory_order_relaxed);
    SaveConfig();
}

bool IsTntTimerDistanceScalingEnabled() {
    LoadConfigOnce();
    return g_DistanceScaling.load(std::memory_order_relaxed);
}

void SetTntTimerDistanceScalingEnabled(bool enabled) {
    LoadConfigOnce();
    if (g_DistanceScaling.load(std::memory_order_relaxed) == enabled) {
        return;
    }
    g_DistanceScaling.store(enabled, std::memory_order_relaxed);
    SaveConfig();
}

int GetTntTimerPrecision() {
    LoadConfigOnce();
    return g_Precision.load(std::memory_order_relaxed);
}

void SetTntTimerPrecision(int precision) {
    LoadConfigOnce();
    const int clamped = ClampPrecision(precision);
    if (g_Precision.load(std::memory_order_relaxed) == clamped) {
        return;
    }
    g_Precision.store(clamped, std::memory_order_relaxed);
    SaveConfig();
}

// ---------------------------------------------------------------------------
// Per-frame snapshot
// ---------------------------------------------------------------------------

void UpdateTntTimerState(float displayWidth, float displayHeight) {
    LoadConfigOnce();
    g_Pills.clear();
    if (!g_Enabled.load(std::memory_order_relaxed) || !input::IsInWorld() ||
        !(displayWidth > 1.0f) || !(displayHeight > 1.0f)) {
        return;
    }
    if (!EnsureScanReady()) {
        return;
    }
    TntCamera camera;
    if (!ReadTntCamera(camera)) {
        return;
    }
    const float maxDistance = g_MaxDistance.load(std::memory_order_relaxed);
    const ULONGLONG now = GetTickCount64();
    if (g_LastScanMs == 0 || now - g_LastScanMs >= kEntityScanIntervalMs) {
        g_LastScanMs = now;
        CollectWorldEntries(camera.origin, maxDistance);
    }
    for (const TntWorldEntry& entry : g_WorldEntries) {
        const float dx = entry.x - camera.origin[0];
        const float dy = entry.y - camera.origin[1];
        const float dz = entry.z - camera.origin[2];
        const float clipX = dx * camera.col0[0] + dy * camera.col0[1] + dz * camera.col0[2] + camera.col0[3];
        const float clipY = dx * camera.col1[0] + dy * camera.col1[1] + dz * camera.col1[2] + camera.col1[3];
        const float clipW = dx * camera.col3[0] + dy * camera.col3[1] + dz * camera.col3[2] + camera.col3[3];
        if (!(clipW > 0.0f)) {
            continue; // behind the camera (or exactly on the near plane)
        }
        const float ndcX = clipX / clipW;
        const float ndcY = clipY / clipW;
        const float px = (ndcX * 0.5f + 0.5f) * displayWidth;
        const float py = (0.5f - ndcY * 0.5f) * displayHeight;
        if (!std::isfinite(px) || !std::isfinite(py)) {
            continue;
        }
        TntTimerPill pill;
        pill.x = px;
        pill.y = py;
        pill.secondsLeft = entry.secondsLeft;
        pill.progress = entry.progress;
        pill.distance = entry.distance;
        g_Pills.push_back(pill);
        if (g_Pills.size() >= kMaxPills) {
            break;
        }
    }
    // Far-to-near so nearer pills draw on top of distant ones.
    std::sort(g_Pills.begin(), g_Pills.end(), [](const TntTimerPill& a, const TntTimerPill& b) {
        return a.distance > b.distance;
    });
}

const std::vector<TntTimerPill>& GetTntTimerPills() {
    return g_Pills;
}

} // namespace aetherium::sdk
