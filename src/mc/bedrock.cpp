#include "mc/bedrock.h"

#include "log.h"
#include "mc/sdk.h"

#include <MinHook.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <mutex>

namespace aetherium::mc {
namespace {

constexpr std::uint32_t kActorEquipmentComponentHash = 0xB06141A9u;
constexpr std::uint32_t kStateVectorComponentHash = 0x1B5D5238u;
constexpr std::uint32_t kActorRotationComponentHash = 0x75DF36B7u;
constexpr std::uint32_t kMoveInputComponentHash = 0x018B1887u;
constexpr std::uint32_t kActorDataFlagComponentHash = 0xC67426F3u;
constexpr std::size_t kActorEquipmentComponentSize = 0x10; // offhandContainer + armorContainer
constexpr std::size_t kStateVectorComponentSize = 0x24;
constexpr std::size_t kActorRotationComponentSize = 0x10;
constexpr std::size_t kMoveInputComponentSize = 0x64;
constexpr std::size_t kActorDataFlagComponentSize = 0x10;
constexpr std::size_t kItemStackMinSize = 0x80;
constexpr std::uint32_t kCameraComponentHash = 0x4F6047C7u;
constexpr std::size_t kCameraComponentSize = 0x128;
constexpr std::uintptr_t kCameraFovOffset = 0x58;
constexpr std::uint32_t kCameraPerspectiveComponentHash = 0xD5B28BF2u;
constexpr std::size_t kCameraPerspectiveComponentSize = 4;
// AttributesComponent entt type hash candidates (FNV-1a 32 of the component
// type name). All are probed; when none matches, the reader enumerates every
// component storage in the registry and validates the BaseAttributeMap
// structure, so the read works regardless of the registered name.
constexpr std::uint32_t kAttributeComponentHashes[] = {
    0xFD3B0613u, // AttributesComponent
    0x6B898BAAu, // AttributeComponent
    0xEC006255u, // ActorAttributeComponent
    0x47818CCCu, // SyncedAttributeComponent
    0x3032139Au, // MobAttributeComponent
    0x6307F7EAu, // ActorAttributesComponent
    0xF12355F2u, // AttributeListComponent
    0x60931D8Au, // EntityAttributesComponent
};
constexpr std::size_t kAttributesComponentSize = 0x58; // BaseAttributeMap (88 bytes)
// AttributeInstance current-value offsets known from public dumps, tried
// before the structure scan: 1.20.4x 0x88, 1.20.3x/1.21.5x 0x84, 1.21.6x 0x7C.
constexpr std::size_t kAttributeValueOffsetCandidates[] = { 0x88, 0x84, 0x7C };
// Bedrock attribute ID pairs (hunger, saturation), tried in order and fully
// validated: 1.21.11x reports 1/2, 1.20.4x reports 2/3.
constexpr std::uint32_t kHungerAttributeIdPairs[][2] = { { 1u, 2u }, { 2u, 3u } };
// GuiData::mGuiScale across layouts (float).
constexpr std::int32_t kGuiScaleOffsets[] = { 0x5C, 0x4C };

// Verified Minecraft Bedrock 1.26.71 build constants.
constexpr std::uintptr_t kClientInstanceVtableRva2671 = 0x105DB3E0ULL;
constexpr std::uintptr_t kItemMaxDurabilityRva2671 = 0x3504880ULL;
constexpr std::uintptr_t kItemIsEnchantedRva2671 = 0x3250320ULL;
constexpr std::uintptr_t kCameraProjectionRva2671 = 0x5D6ECB0ULL;
constexpr std::uintptr_t kCameraContextHelperRva2671 = 0x175A150ULL;
constexpr int kItemMaxDurabilityVtableSlot2671 = 35; // byte offset 0x118
constexpr int kItemIsEnchantedVtableSlot2671 = 39;    // byte offset 0x138
constexpr std::uintptr_t kDurabilityGlobalRva2671 = 0x13923608ULL;
constexpr std::uintptr_t kDurabilityStringRva2671 = 0x1080DCDEULL;
constexpr std::uint64_t kDurabilityHash2671 = 0xAF6188C968455991ULL;
constexpr std::uint64_t kDurabilityLength2671 = 0x14ULL;
constexpr const char* kDurabilityText2671 = "minecraft:durability";
constexpr std::size_t kDurabilityTextSize2671 = 0x14; // 20 chars, no terminator
constexpr int kModernPlayerSlots[] = { 19, 22 };

// Bedrock 26.x ClientInstance / GuiData layout (cross-checked against the
// 1.26.60 Windows layout and the 1.21.13x fallback table).
constexpr std::int32_t kFallbackGuiDataOffsets[] = {
    0x658, // 1.26.x current (also BedrockTools mGuiData)
    0x668, // 1.26.60 (Sunstead)
    0x648, // 1.21.130+
    0x578, // 1.21.12x
    0x5B8, // 1.21.11x
    0x5B0, // 1.21.10x
    0x590, // 1.21.9x
    0x588, // 1.21.8x
    0x558, // 1.21.5x
    0x560, // 1.21.3x
};

struct GuiDataNop {
    void* control;
    void* weak;
    void* object;
};

// Bedrock 1.26.71 HashedString layout (0x20 bytes).
struct HashedString26 {
    std::uint64_t hash = 0;
    const char* text = nullptr;
    std::uint64_t length = 0;
    std::uint64_t reserved = 0;
};
static_assert(sizeof(HashedString26) == 0x20);

using ScreenViewSetupAndRenderFn = void(__fastcall*)(void*, void*);
using ClientInstanceUpdateFn = void(__fastcall*)(void*, bool);
using AssureFn = void*(__fastcall*)(void*, std::uint32_t);
using GetItemFn = void*(__fastcall*)(void*, int);
using GetLocalPlayerFn = void*(__fastcall*)(void*);
using GetGuiDataFn = void(__fastcall*)(void*, GuiDataNop*);
using StackU16Fn = std::uint16_t(__fastcall*)(void*);
using StackBoolFn = bool(__fastcall*)(void*);
using ItemStackBoolFn = bool(__fastcall*)(void*, void*);
using ItemIntFn = int(__fastcall*)(void*);
using PingFn = int(__fastcall*)(void*, void*);
using PingIntFn = int(__fastcall*)(void*);
using ItemComponentFn = void*(__fastcall*)(void*, const HashedString26*);

struct alignas(8) CameraContextOut {
    void* world = nullptr;       // +0x00
    void* registry = nullptr;    // +0x08
    std::uint32_t entity = 0;    // +0x10
    std::uint32_t reserved = 0;  // +0x14
    unsigned char valid = 0;     // +0x18
    unsigned char padding[7] = {};
};
static_assert(sizeof(CameraContextOut) == 0x20);

using CameraContextFn = void*(__fastcall*)(CameraContextOut*, void*);
using CameraProjectionFn = void(__fastcall*)(void*, void*);

ScreenViewSetupAndRenderFn oSetupAndRender = nullptr;
ClientInstanceUpdateFn oClientInstanceUpdate = nullptr;
CameraProjectionFn oCameraProjection = nullptr;

std::atomic<void*> g_ClientInstance{nullptr};
std::atomic<bool> g_SignaturesAttempted{false};
std::atomic<bool> g_CaptureLogged{false};
std::atomic<bool> g_StatusLogged{false};
std::atomic<bool> g_ScreenViewHookLogged{false};
std::atomic<bool> g_RejectedCandidateLogged{false};

std::mutex g_SigMutex;
std::uintptr_t g_TextStart = 0;
std::uintptr_t g_TextEnd = 0;

std::uintptr_t g_PlatformGameCoreSlot = 0;
std::uintptr_t g_EnttAssure = 0;
std::uintptr_t g_DamageValue26 = 0;
std::uintptr_t g_DamageValueLegacy = 0;
std::uintptr_t g_MaxDamageFn = 0;
std::uintptr_t g_IsEnchantedFn = 0;
std::uintptr_t g_CameraContextFn = 0;
std::atomic<float> g_RenderFovScale{1.0f};
std::atomic<bool> g_CameraFovHookReady{false};
HashedString26 g_Durability26{};
bool g_Durability26Valid = false;
std::int32_t g_GuiDataOffset = 0x668;
int g_GetItemVtableIndex = 7;
std::uintptr_t g_PlayerInventoryMemberOffset = 0;

// Cached runtime-probed FOV field offsets on ClientInstance.
struct FovFieldCache {
    bool probed = false;
    bool valid = false;
    std::uintptr_t offsetX = 0;
    std::uintptr_t offsetY = 0;
};
FovFieldCache g_FovFields;

// ---------------------------------------------------------------------------
// Diagnostics helpers
// ---------------------------------------------------------------------------

bool ThrottleLog(ULONGLONG& lastMs, ULONGLONG intervalMs = 5000) {
    const ULONGLONG now = GetTickCount64();
    if (lastMs == 0 || now - lastMs >= intervalMs) {
        lastMs = now;
        return true;
    }
    return false;
}

bool IsMinecraftProcess() {
    if (GetModuleHandleW(L"Minecraft.Windows.exe") != nullptr) {
        return true;
    }
    HMODULE self = GetModuleHandleW(nullptr);
    if (self == nullptr) {
        return false;
    }
    wchar_t path[MAX_PATH] = {};
    const DWORD length = GetModuleFileNameW(self, path, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) {
        return false;
    }
    const wchar_t* base = path;
    for (const wchar_t* p = path; *p != L'\0'; ++p) {
        if (*p == L'\\' || *p == L'/') {
            base = p + 1;
        }
    }
    return _wcsicmp(base, L"Minecraft.Windows.exe") == 0;
}

// ---------------------------------------------------------------------------
// Version helpers
// ---------------------------------------------------------------------------

bool IsModern26(const ModuleInfo& info) {
    if (info.versionValid) {
        return info.versionParts[1] >= 26;
    }
    // Fall back to the 26.x-only damage-value signature when the file version
    // resource could not be read (for example under some Wine/GPTK wrappers).
    return g_DamageValue26 != 0;
}

bool IsVersion2671(const ModuleInfo& info) {
    return info.versionValid && info.versionParts[1] == 26 && info.versionParts[2] == 71;
}

// ---------------------------------------------------------------------------
// Pointer / layout validation
// ---------------------------------------------------------------------------

bool LooksLikeGameCode(const void* ptr) {
    const std::uintptr_t address = reinterpret_cast<std::uintptr_t>(ptr);
    if (address == 0) {
        return false;
    }
    if (g_TextStart != 0 && g_TextEnd > g_TextStart) {
        return address >= g_TextStart && address < g_TextEnd;
    }
    return IsReadableMemory(ptr, 4);
}

bool LooksLikeClientInstance(void* client) {
    if (client == nullptr || !IsReadableMemory(client, 0x20)) {
        return false;
    }
    void** vtable = static_cast<void**>(SafeReadPointer(client));
    if (vtable == nullptr || !IsReadableMemory(vtable, sizeof(void*) * 31)) {
        return false;
    }
    const ModuleInfo& info = GetModuleInfo();
    if (info.base != 0 &&
        reinterpret_cast<std::uintptr_t>(vtable) == info.base + kClientInstanceVtableRva2671) {
        return true;
    }
    if (IsVersion2671(info)) {
        return false;
    }
    // Other builds fall back to shape checks rather than assuming the 1.26.71 RVA.
    void* getLocalPlayer = SafeReadPointer(&vtable[30]);
    if (!LooksLikeGameCode(getLocalPlayer)) {
        return false;
    }
    void* slot2 = SafeReadPointer(&vtable[2]);
    void* slot3 = SafeReadPointer(&vtable[3]);
    return LooksLikeGameCode(slot2) && LooksLikeGameCode(slot3);
}

bool LooksLikeActor(void* actor) {
    if (actor == nullptr || !IsReadableMemory(actor, 0x20)) {
        return false;
    }
    void** vtable = static_cast<void**>(SafeReadPointer(actor));
    if (vtable == nullptr || !IsReadableMemory(vtable, sizeof(void*) * 2) ||
        !LooksLikeGameCode(SafeReadPointer(&vtable[0]))) {
        return false;
    }
    void* registry = SafeReadPointer(static_cast<unsigned char*>(actor) + 0x10);
    return registry != nullptr && IsReadableMemory(registry, 0x10);
}

// ---------------------------------------------------------------------------
// Fault-tolerant game calls (kept in tiny functions so MSVC SEH rules hold)
// ---------------------------------------------------------------------------

bool SehCallGetLocalPlayer(void* fn, void* client, void** out) {
    if (out != nullptr) {
        *out = nullptr;
    }
#if defined(_MSC_VER)
    __try {
        if (out != nullptr) {
            *out = reinterpret_cast<GetLocalPlayerFn>(fn)(client);
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (out != nullptr) {
            *out = nullptr;
        }
        return false;
    }
#else
    if (out != nullptr) {
        *out = reinterpret_cast<GetLocalPlayerFn>(fn)(client);
    }
    return true;
#endif
}

bool SehCallGetGuiData(void* fn, void* client, void** out) {
    if (out != nullptr) {
        *out = nullptr;
    }
    GuiDataNop nop = {};
#if defined(_MSC_VER)
    __try {
        reinterpret_cast<GetGuiDataFn>(fn)(client, &nop);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        nop.object = nullptr;
    }
#else
    reinterpret_cast<GetGuiDataFn>(fn)(client, &nop);
#endif
    if (out != nullptr) {
        *out = nop.object;
    }
    return nop.object != nullptr;
}

void* SehCallAssure(void* fn, void* registry, std::uint32_t hash) {
    if (fn == nullptr || registry == nullptr) {
        return nullptr;
    }
#if defined(_MSC_VER)
    __try {
        return reinterpret_cast<AssureFn>(fn)(registry, hash);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
#else
    return reinterpret_cast<AssureFn>(fn)(registry, hash);
#endif
}

bool SehCallGetItem(void* fn, void* container, int slot, void** out) {
    if (out != nullptr) {
        *out = nullptr;
    }
#if defined(_MSC_VER)
    __try {
        if (out != nullptr) {
            *out = reinterpret_cast<GetItemFn>(fn)(container, slot);
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (out != nullptr) {
            *out = nullptr;
        }
        return false;
    }
#else
    if (out != nullptr) {
        *out = reinterpret_cast<GetItemFn>(fn)(container, slot);
    }
    return true;
#endif
}

bool SehCallStackU16(void* fn, void* self, std::uint16_t* out) {
    if (out != nullptr) {
        *out = 0;
    }
#if defined(_MSC_VER)
    __try {
        if (out != nullptr) {
            *out = reinterpret_cast<StackU16Fn>(fn)(self);
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (out != nullptr) {
            *out = 0;
        }
        return false;
    }
#else
    if (out != nullptr) {
        *out = reinterpret_cast<StackU16Fn>(fn)(self);
    }
    return true;
#endif
}

bool SehCallStackBool(void* fn, void* self, bool* out) {
    if (out != nullptr) {
        *out = false;
    }
#if defined(_MSC_VER)
    __try {
        if (out != nullptr) {
            *out = reinterpret_cast<StackBoolFn>(fn)(self);
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (out != nullptr) {
            *out = false;
        }
        return false;
    }
#else
    if (out != nullptr) {
        *out = reinterpret_cast<StackBoolFn>(fn)(self);
    }
    return true;
#endif
}

bool SehCallItemStackBool(void* fn, void* item, void* stack, bool* out) {
    if (out != nullptr) {
        *out = false;
    }
#if defined(_MSC_VER)
    __try {
        if (out != nullptr) {
            *out = reinterpret_cast<ItemStackBoolFn>(fn)(item, stack);
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (out != nullptr) {
            *out = false;
        }
        return false;
    }
#else
    if (out != nullptr) {
        *out = reinterpret_cast<ItemStackBoolFn>(fn)(item, stack);
    }
    return true;
#endif
}

bool SehCallPing2(void* fn, void* self, void* guid, int* out) {
    if (out != nullptr) {
        *out = -1;
    }
#if defined(_MSC_VER)
    __try {
        if (out != nullptr) {
            *out = reinterpret_cast<PingFn>(fn)(self, guid);
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (out != nullptr) {
            *out = -1;
        }
        return false;
    }
#else
    if (out != nullptr) {
        *out = reinterpret_cast<PingFn>(fn)(self, guid);
    }
    return true;
#endif
}

bool SehCallPing1(void* fn, void* self, int* out) {
    if (out != nullptr) {
        *out = -1;
    }
#if defined(_MSC_VER)
    __try {
        if (out != nullptr) {
            *out = reinterpret_cast<PingIntFn>(fn)(self);
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (out != nullptr) {
            *out = -1;
        }
        return false;
    }
#else
    if (out != nullptr) {
        *out = reinterpret_cast<PingIntFn>(fn)(self);
    }
    return true;
#endif
}

bool SehCallItemInt(void* fn, void* self, int* out) {
    if (out != nullptr) {
        *out = 0;
    }
#if defined(_MSC_VER)
    __try {
        if (out != nullptr) {
            *out = reinterpret_cast<ItemIntFn>(fn)(self);
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (out != nullptr) {
            *out = 0;
        }
        return false;
    }
#else
    if (out != nullptr) {
        *out = reinterpret_cast<ItemIntFn>(fn)(self);
    }
    return true;
#endif
}

bool SehCallItemComponent(void* fn, void* self, const HashedString26* name, void** out) {
    if (out != nullptr) {
        *out = nullptr;
    }
#if defined(_MSC_VER)
    __try {
        if (out != nullptr) {
            *out = reinterpret_cast<ItemComponentFn>(fn)(self, name);
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (out != nullptr) {
            *out = nullptr;
        }
        return false;
    }
#else
    if (out != nullptr) {
        *out = reinterpret_cast<ItemComponentFn>(fn)(self, name);
    }
    return true;
#endif
}

bool SehCallCameraContext(void* fn, CameraContextOut* out, void* rendererCtxOut) {
    if (out != nullptr) {
        *out = CameraContextOut{};
    }
    if (fn == nullptr || out == nullptr) {
        return false;
    }
#if defined(_MSC_VER)
    __try {
        reinterpret_cast<CameraContextFn>(fn)(out, rendererCtxOut);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        *out = CameraContextOut{};
        return false;
    }
#else
    reinterpret_cast<CameraContextFn>(fn)(out, rendererCtxOut);
    return true;
#endif
}

bool SehCallStackIsValid(void* fn, void* stack, bool* out) {
    if (out != nullptr) {
        *out = false;
    }
    if (fn == nullptr || stack == nullptr) {
        return false;
    }
#if defined(_MSC_VER)
    __try {
        if (out != nullptr) {
            *out = reinterpret_cast<StackBoolFn>(fn)(stack);
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (out != nullptr) {
            *out = false;
        }
        return false;
    }
#else
    if (out != nullptr) {
        *out = reinterpret_cast<StackBoolFn>(fn)(stack);
    }
    return true;
#endif
}

// ---------------------------------------------------------------------------
// Game hooks
// ---------------------------------------------------------------------------

void CaptureClientInstance(void* candidate) {
    if (!LooksLikeClientInstance(candidate)) {
        return;
    }
    void* previous = g_ClientInstance.exchange(candidate, std::memory_order_acq_rel);
    if (previous != candidate && !g_CaptureLogged.exchange(true, std::memory_order_acq_rel)) {
        Log("MC: Bedrock ClientInstance captured @ %p", candidate);
    }
}

void __fastcall Hook_ScreenViewSetupAndRender(void* view, void* screenView) {
    if (screenView != nullptr) {
        void* candidate = SafeReadPointer(static_cast<unsigned char*>(screenView) + 0x8);
        if (!g_ScreenViewHookLogged.exchange(true, std::memory_order_acq_rel)) {
            const ModuleInfo& info = GetModuleInfo();
            void** candidateVtable =
                candidate != nullptr ? static_cast<void**>(SafeReadPointer(candidate)) : nullptr;
            const void* expected = info.base != 0
                                       ? reinterpret_cast<void*>(info.base + kClientInstanceVtableRva2671)
                                       : nullptr;
            Log("MC: ScreenView::setupAndRender hooked (screenView=%p candidate=%p vtable=%p expected26.71=%p)",
                screenView, candidate, static_cast<void*>(candidateVtable), expected);
        }
        if (candidate != nullptr && !LooksLikeClientInstance(candidate) &&
            !g_RejectedCandidateLogged.exchange(true, std::memory_order_acq_rel)) {
            void** candidateVtable = static_cast<void**>(SafeReadPointer(candidate));
            Log("MC: ScreenView ClientInstance candidate rejected (candidate=%p vtable=%p)", candidate,
                static_cast<void*>(candidateVtable));
        }
        CaptureClientInstance(candidate);
    }
    if (oSetupAndRender != nullptr) {
        oSetupAndRender(view, screenView);
    }
}

void __fastcall Hook_ClientInstanceUpdate(void* self, bool value) {
    CaptureClientInstance(self);
    if (oClientInstanceUpdate != nullptr) {
        oClientInstanceUpdate(self, value);
    }
}

// ---------------------------------------------------------------------------
// Signature resolution
// ---------------------------------------------------------------------------

void* FindUniquePattern(const char* name, const char* const* patterns, std::size_t count) {
    for (std::size_t i = 0; i < count; ++i) {
        int matches = 0;
        void* hit = FindPattern(patterns[i], &matches);
        if (hit != nullptr && matches == 1) {
            Log("MC: %s @ %p", name, hit);
            return hit;
        }
        if (hit != nullptr && matches > 1) {
            Log("MC: %s candidate %llu ambiguous (%d matches)", name, static_cast<unsigned long long>(i), matches);
        }
    }
    Log("MC: %s not resolved", name);
    return nullptr;
}

void* ResolveSetupAndRenderTarget() {
    // 26.60: unique call-site into ScreenView::setupAndRender. Resolving the
    // call target avoids matching the shared prologue shape of the 26.x build.
    static const char* const kCallSites[] = {
        "E8 ? ? ? ? 90 48 8B 4B 20 48 85 C9 74 ? 48 8B 01 48 8B 40 10 48 89 FA FF 15 ? ? ? ? 90 48 8D 4D ?",
    };
    for (std::size_t i = 0; i < sizeof(kCallSites) / sizeof(kCallSites[0]); ++i) {
        int matches = 0;
        void* site = FindPattern(kCallSites[i], &matches);
        if (site != nullptr && matches == 1) {
            void* target = ResolveRel32(site, 1, 5);
            if (target != nullptr && LooksLikeGameCode(target)) {
                Log("MC: ScreenView::setupAndRender @ %p (call site 26.x)", target);
                return target;
            }
        }
    }

    // 1.21.10x - 1.21.13x direct prologue signatures.
    static const char* const kPrologues[] = {
        "48 89 5C 24 ? 55 56 57 41 54 41 55 41 56 41 57 48 8D AC 24 ? ? ? ? 48 81 EC ? ? ? ? 0F 29 BC 24 ? ? ? ? "
        "48 8B 05 ? ? ? ? 48 33 C4 48 89 85 ? ? ? ? 4C 8B FA",
        "48 8B C4 48 89 58 ? 55 56 57 41 54 41 55 41 56 41 57 48 8D A8 ? ? ? ? 48 81 EC ? ? ? ? 0F 29 70 ? "
        "0F 29 78 ? 48 8B 05 ? ? ? ? 48 33 C4 48 89 85 ? ? ? ? 4C 8B FA 48 89 55",
        "48 8B C4 48 89 58 18 55 56 57 41 54 41 55 41 56 41 57 48 8D A8 98 FD",
        "? ? ? ? ? ? ? 55 56 57 41 54 41 55 41 56 41 57 48 8D A8 ? ? ? ? 48 81 EC ? ? ? ? 0F 29 70 ? 0F 29 78 ? "
        "48 8B 05 ? ? ? ? 48 33 C4 48 89 85 ? ? ? ? 4C 8B FA 48 89",
    };
    return FindUniquePattern("ScreenView::setupAndRender", kPrologues, sizeof(kPrologues) / sizeof(kPrologues[0]));
}

void* ResolveClientInstanceUpdateTarget() {
    static const char* const kPatterns[] = {
        "48 89 5C 24 ? 48 89 74 24 ? 55 57 41 56 48 8D 6C 24 ? 48 81 EC ? ? ? ? 48 8B F1 E8 ? ? ? ? 48 8B D8",
    };
    return FindUniquePattern("ClientInstance::update", kPatterns, 1);
}

std::int32_t GuiDataOffsetForVersion(const ModuleInfo& info) {
    if (!info.versionValid) {
        return 0x658;
    }
    const int minor = info.versionParts[1];
    const int build = info.versionParts[2];
    if (minor >= 26) {
        return 0x658;
    }
    if (minor == 21) {
        if (build >= 130) return 0x648;
        if (build >= 120) return 0x578;
        if (build >= 110) return 0x5B8;
        if (build >= 100) return 0x5B0;
        if (build >= 90) return 0x590;
        if (build >= 80) return 0x588;
        if (build >= 50) return 0x558;
        if (build >= 30) return 0x560;
    }
    return 0x668;
}

int GetItemVtableIndexForVersion(const ModuleInfo& info) {
    if (!info.versionValid) {
        return 7;
    }
    const int minor = info.versionParts[1];
    const int build = info.versionParts[2];
    if (minor >= 22) {
        return 7;
    }
    if (minor == 21 && build >= 130) {
        return 7;
    }
    return 5;
}

void EnsureSignatures() {
    if (g_SignaturesAttempted.load(std::memory_order_acquire)) {
        return;
    }
    std::lock_guard<std::mutex> lock(g_SigMutex);
    if (g_SignaturesAttempted.load(std::memory_order_relaxed)) {
        return;
    }

    const ModuleInfo& info = GetModuleInfo();
    if (info.base != 0 && info.textSize != 0) {
        g_TextStart = info.textStart;
        g_TextEnd = info.textStart + info.textSize;
    }
    g_GuiDataOffset = GuiDataOffsetForVersion(info);
    g_GetItemVtableIndex = GetItemVtableIndexForVersion(info);

    static const char* const kPlatformPatterns[] = {
        "4C 89 3D ? ? ? ? 4D 85 FF",
    };
    void* platformSite = FindUniquePattern("Platform_GameCore anchor", kPlatformPatterns, 1);
    if (platformSite != nullptr) {
        void* slot = ResolveRel32(platformSite, 3, 7);
        if (slot != nullptr) {
            g_PlatformGameCoreSlot = reinterpret_cast<std::uintptr_t>(slot);
        }
    }

    static const char* const kAssurePatterns[] = {
        "BA 19 A4 6B 4F E8 ? ? ? ? 48 89 C7 48 89 D9 BA 97 27 0C 8A E8",
    };
    void* assureSite = FindUniquePattern("entt::registry::assure call", kAssurePatterns, 1);
    if (assureSite != nullptr) {
        void* fn = ResolveRel32(assureSite, 6, 10);
        if (fn != nullptr && LooksLikeGameCode(fn)) {
            g_EnttAssure = reinterpret_cast<std::uintptr_t>(fn);
        }
    }

    static const char* const kDamageValue26Patterns[] = {
        "56 57 48 83 EC 38 48 8B 05 ? ? ? ? 48 31 E0 48 89 44 24 30 48 8B 41 08 48 85 C0 74 ? 48 83 38 00 74 ? "
        "48 8B 71 10 48 85 F6 74 ? 48 8D 3D ? ? ? ? 48 89 7C 24 20 48 C7 44 24 28 06 00 00 00",
    };
    void* damage26 = FindUniquePattern("ItemStackBase::getDamageValue (26.x)", kDamageValue26Patterns, 1);
    if (damage26 != nullptr && LooksLikeGameCode(damage26)) {
        g_DamageValue26 = reinterpret_cast<std::uintptr_t>(damage26);
    }

    if (g_DamageValue26 == 0) {
        static const char* const kDamageValueLegacyPatterns[] = {
            "40 53 48 83 EC ? 48 8B 51 ? 33 DB",
            "48 83 EC 38 48 8B 41 08 48 85 C0",
        };
        void* damageLegacy =
            FindUniquePattern("ItemStack::getDamageValue (legacy)", kDamageValueLegacyPatterns,
                              sizeof(kDamageValueLegacyPatterns) / sizeof(kDamageValueLegacyPatterns[0]));
        if (damageLegacy != nullptr && LooksLikeGameCode(damageLegacy)) {
            g_DamageValueLegacy = reinterpret_cast<std::uintptr_t>(damageLegacy);
        }
    }

    if (IsModern26(info)) {
        // 26.71 reads max durability through Item::vtable[0xc0] with the
        // "minecraft:durability" HashedString; the component's +0x10 dword is
        // the max durability. Read the static HashedString from the mapped
        // image (the loader relocates its text pointer), falling back to a
        // locally constructed copy pointing at the same RVA.
        if (info.base != 0) {
            HashedString26 durability{};
            bool valid = false;
            if (SafeReadBytes(reinterpret_cast<const void*>(info.base + kDurabilityGlobalRva2671), &durability,
                              sizeof(durability)) &&
                durability.hash == kDurabilityHash2671 && durability.length == kDurabilityLength2671 &&
                durability.text != nullptr && IsReadableMemory(durability.text, kDurabilityTextSize2671)) {
                char text[kDurabilityTextSize2671] = {};
                if (SafeReadBytes(durability.text, text, sizeof(text)) &&
                    std::memcmp(text, kDurabilityText2671, sizeof(text)) == 0) {
                    valid = true;
                }
            }
            if (!valid) {
                durability.hash = kDurabilityHash2671;
                durability.text =
                    reinterpret_cast<const char*>(info.base + kDurabilityStringRva2671);
                durability.length = kDurabilityLength2671;
                durability.reserved = 0;
                char text[kDurabilityTextSize2671] = {};
                if (IsReadableMemory(durability.text, kDurabilityTextSize2671) &&
                    SafeReadBytes(durability.text, text, sizeof(text)) &&
                    std::memcmp(text, kDurabilityText2671, sizeof(text)) == 0) {
                    valid = true;
                }
            }
            if (valid) {
                g_Durability26 = durability;
                g_Durability26Valid = true;
                Log("MC: 26.x durability HashedString resolved (hash=0x%llX text=%p len=%llu)",
                    static_cast<unsigned long long>(g_Durability26.hash), static_cast<const void*>(g_Durability26.text),
                    static_cast<unsigned long long>(g_Durability26.length));
            } else {
                Log("MC: 26.x durability HashedString not resolved (base=%p)",
                    reinterpret_cast<void*>(info.base));
            }
        }
    } else {
        static const char* const kMaxDamagePatterns[] = {
            "48 83 EC ? 48 8B 51 ? 33 C0 48 85 D2 74 ? 48 39 02 0F 95 C1",
            "48 8B 41 08 48 85 C0 74 19",
        };
        void* maxDamage =
            FindUniquePattern("ItemStack::getMaxDamage", kMaxDamagePatterns,
                              sizeof(kMaxDamagePatterns) / sizeof(kMaxDamagePatterns[0]));
        if (maxDamage != nullptr && LooksLikeGameCode(maxDamage)) {
            g_MaxDamageFn = reinterpret_cast<std::uintptr_t>(maxDamage);
        }

        static const char* const kEnchantedPatterns[] = {
            "48 83 EC ? 48 8B 49 ? 48 85 C9 74 ? 48 83 3D",
            "48 83 EC 38 48 8B 49 10 48 85 C9 74 4B",
        };
        void* enchanted =
            FindUniquePattern("ItemStack::isEnchanted", kEnchantedPatterns,
                              sizeof(kEnchantedPatterns) / sizeof(kEnchantedPatterns[0]));
        if (enchanted != nullptr && LooksLikeGameCode(enchanted)) {
            g_IsEnchantedFn = reinterpret_cast<std::uintptr_t>(enchanted);
        }
    }

    // Publish release-style: concurrent callers that observe this flag have
    // visibility of every resolved address above.
    g_SignaturesAttempted.store(true, std::memory_order_release);
}

// ---------------------------------------------------------------------------
// ClientInstance resolution
// ---------------------------------------------------------------------------

void* ResolveClientViaPlatform() {
    if (g_PlatformGameCoreSlot == 0) {
        return nullptr;
    }
    void* base = SafeReadPointer(reinterpret_cast<void*>(g_PlatformGameCoreSlot));
    if (base == nullptr || !IsReadableMemory(base, 0x10)) {
        return nullptr;
    }
    // Platform_GameCore::get(): base + PGC_Self (0x8)
    void* platform = SafeReadPointer(static_cast<unsigned char*>(base) + 0x8);
    if (platform == nullptr || !IsReadableMemory(platform, 0x120)) {
        return nullptr;
    }
    // Platform_GameCore::getMinecraftGame(): holder at +0x118, game at holder + 0x48
    void* holder = SafeReadPointer(static_cast<unsigned char*>(platform) + 0x118);
    if (holder == nullptr || !IsReadableMemory(holder, 0x50)) {
        return nullptr;
    }
    void* minecraftGame = SafeReadPointer(static_cast<unsigned char*>(holder) + 0x48);
    if (minecraftGame == nullptr || !IsReadableMemory(minecraftGame, 0x9E0)) {
        return nullptr;
    }
    // MinecraftGame::getPrimaryClientInstance(): std::map<uint8_t, ClientInstanceCtnr>
    void* head = SafeReadPointer(static_cast<unsigned char*>(minecraftGame) + 0x9D0);
    if (head == nullptr || !IsReadableMemory(head, 0x48)) {
        return nullptr;
    }
    unsigned char isNil = 0;
    if (!SafeReadBytes(static_cast<unsigned char*>(head) + 0x19, &isNil, 1) || isNil == 0) {
        return nullptr;
    }
    std::size_t count = 0;
    if (!SafeReadSize(static_cast<unsigned char*>(minecraftGame) + 0x9D8, count) || count == 0 || count > 16) {
        return nullptr;
    }
    // std::map MSVC node: _Left 0x0, _Parent 0x8, _Right 0x10, _Color 0x18,
    // _Isnil 0x19, pair key at 0x20, ClientInstanceCtnr at 0x28 (object at +0x10).
    void* node = SafeReadPointer(head); // root = head->_Left
    for (int depth = 0; depth < 64 && node != nullptr && node != head; ++depth) {
        if (!IsReadableMemory(node, 0x48)) {
            return nullptr;
        }
        unsigned char key = 0;
        if (!SafeReadBytes(static_cast<unsigned char*>(node) + 0x20, &key, 1)) {
            return nullptr;
        }
        if (key == 0) {
            void* object = SafeReadPointer(static_cast<unsigned char*>(node) + 0x38);
            return LooksLikeClientInstance(object) ? object : nullptr;
        }
        // Key 0 is smaller than any positive key, so continue down the left spine.
        node = SafeReadPointer(node);
    }
    return nullptr;
}

bool ReadGuiDimensions(void* guiData, int& width, int& height) {
    width = 0;
    height = 0;
    if (guiData == nullptr || !IsReadableMemory(guiData, 0x60)) {
        return false;
    }
    // GuiData screen sizes across 1.21/1.26 layouts: raw framebuffer size at
    // +0x30 (older) or +0x40 (newer), scaled size at +0x50/+0x58.
    static const std::int32_t kSizePairs[][2] = {
        { 0x40, 0x44 },
        { 0x30, 0x34 },
        { 0x50, 0x54 },
        { 0x58, 0x5C },
    };
    for (const auto& pair : kSizePairs) {
        float w = 0.0f;
        float h = 0.0f;
        if (!SafeReadBytes(static_cast<unsigned char*>(guiData) + pair[0], &w, sizeof(w)) ||
            !SafeReadBytes(static_cast<unsigned char*>(guiData) + pair[1], &h, sizeof(h))) {
            continue;
        }
        if (std::isfinite(w) && std::isfinite(h) && w > 1.0f && h > 1.0f && w < 20000.0f && h < 20000.0f) {
            width = static_cast<int>(w + 0.5f);
            height = static_cast<int>(h + 0.5f);
            return width > 0 && height > 0;
        }
    }
    return false;
}

void* GetGuiData(void* client) {
    if (!LooksLikeClientInstance(client)) {
        return nullptr;
    }
    const ModuleInfo& info = GetModuleInfo();
    const bool modern = IsModern26(info);
    if (!modern) {
        // Legacy path: ClientInstance::getGuiData() virtual (slot 216) returns
        // a NonOwnerPointer whose third qword is the concrete GuiData object.
        void** vtable = static_cast<void**>(SafeReadPointer(client));
        if (vtable != nullptr && IsReadableMemory(vtable, sizeof(void*) * 217)) {
            void* fn = SafeReadPointer(&vtable[216]);
            if (fn != nullptr && LooksLikeGameCode(fn)) {
                void* object = nullptr;
                if (SehCallGetGuiData(fn, client, &object) && object != nullptr &&
                    IsReadableMemory(object, 0x40)) {
                    int w = 0;
                    int h = 0;
                    if (ReadGuiDimensions(object, w, h)) {
                        return object;
                    }
                }
            }
        }
    }
    // Bare pointer field at the version-specific ClientInstance offset. In
    // 26.71 slot 216 is no longer getGuiData, so modern builds only probe the
    // pointer fields (0x658 first, then older offsets).
    const std::int32_t offsets[] = {
        g_GuiDataOffset,
        kFallbackGuiDataOffsets[0],
        kFallbackGuiDataOffsets[1],
        kFallbackGuiDataOffsets[2],
        kFallbackGuiDataOffsets[3],
        kFallbackGuiDataOffsets[4],
        kFallbackGuiDataOffsets[5],
        kFallbackGuiDataOffsets[6],
        kFallbackGuiDataOffsets[7],
        kFallbackGuiDataOffsets[8],
    };
    for (std::int32_t offset : offsets) {
        if (offset <= 0) {
            continue;
        }
        void* guiData = SafeReadPointer(static_cast<unsigned char*>(client) + offset);
        int w = 0;
        int h = 0;
        if (ReadGuiDimensions(guiData, w, h)) {
            return guiData;
        }
    }
    // Version-proof fallback: scan the ClientInstance pointer fields for any
    // object that reads back as a GuiData (plausible width/height pairs).
    // Known offsets are tried first above; this rescues unknown versions.
    for (std::int32_t offset = 0x400; offset <= 0xA00; offset += 8) {
        void* guiData = SafeReadPointer(static_cast<unsigned char*>(client) + offset);
        if (guiData == client) {
            continue;
        }
        int w = 0;
        int h = 0;
        if (ReadGuiDimensions(guiData, w, h)) {
            static ULONGLONG lastScanLog = 0;
            if (ThrottleLog(lastScanLog)) {
                Log("MC GuiData: resolved by pointer scan at ClientInstance+0x%X (%dx%d)", offset, w, h);
            }
            return guiData;
        }
    }
    return nullptr;
}

void* CallPlayerFromSlot(void* client, int slot) {
    if (!LooksLikeClientInstance(client)) {
        return nullptr;
    }
    void** vtable = static_cast<void**>(SafeReadPointer(client));
    if (vtable == nullptr || slot < 0 || !IsReadableMemory(&vtable[slot], sizeof(void*))) {
        return nullptr;
    }
    void* fn = SafeReadPointer(&vtable[slot]);
    if (fn == nullptr || !LooksLikeGameCode(fn)) {
        return nullptr;
    }
    void* player = nullptr;
    if (!SehCallGetLocalPlayer(fn, client, &player)) {
        return nullptr;
    }
    return LooksLikeActor(player) ? player : nullptr;
}

// ---------------------------------------------------------------------------
// Component / inventory access
// ---------------------------------------------------------------------------

bool TryFindComponentStorageLayout(void* registry, std::uint32_t typeHash, std::size_t bucketBeginOffset,
                                   std::size_t bucketEndOffset, std::size_t nodeBeginOffset,
                                   std::size_t nodeEndOffset, void** out) {
    if (out != nullptr) {
        *out = nullptr;
    }
    if (registry == nullptr) {
        return false;
    }
    std::uintptr_t bucketsBegin = 0;
    std::uintptr_t bucketsEnd = 0;
    std::uintptr_t nodesBegin = 0;
    std::uintptr_t nodesEnd = 0;
    if (!SafeReadBytes(static_cast<unsigned char*>(registry) + bucketBeginOffset, &bucketsBegin, sizeof(bucketsBegin)) ||
        !SafeReadBytes(static_cast<unsigned char*>(registry) + bucketEndOffset, &bucketsEnd, sizeof(bucketsEnd)) ||
        !SafeReadBytes(static_cast<unsigned char*>(registry) + nodeBeginOffset, &nodesBegin, sizeof(nodesBegin)) ||
        !SafeReadBytes(static_cast<unsigned char*>(registry) + nodeEndOffset, &nodesEnd, sizeof(nodesEnd))) {
        return false;
    }
    if (bucketsBegin == 0 || bucketsEnd <= bucketsBegin || nodesBegin == 0 || nodesEnd <= nodesBegin) {
        return false;
    }
    const std::uintptr_t bucketSpan = bucketsEnd - bucketsBegin;
    const std::uintptr_t nodeSpan = nodesEnd - nodesBegin;
    if ((bucketSpan % sizeof(std::uintptr_t)) != 0 || (nodeSpan % 0x20) != 0) {
        return false;
    }
    const std::size_t bucketCount = static_cast<std::size_t>(bucketSpan / sizeof(std::uintptr_t));
    const std::size_t nodeCount = static_cast<std::size_t>(nodeSpan / 0x20);
    if (bucketCount == 0 || (bucketCount & (bucketCount - 1)) != 0 || bucketCount > 0x100000 ||
        nodeCount > 0x100000) {
        return false;
    }
    if (!IsReadableMemory(reinterpret_cast<void*>(bucketsBegin), bucketSpan) ||
        !IsReadableMemory(reinterpret_cast<void*>(nodesBegin), nodeSpan)) {
        return false;
    }

    std::size_t index = 0;
    if (!SafeReadSize(reinterpret_cast<void*>(bucketsBegin + ((bucketCount - 1) & typeHash) * sizeof(std::uintptr_t)),
                      index)) {
        return false;
    }
    for (std::size_t remaining = nodeCount; remaining > 0 && index < nodeCount; --remaining) {
        const std::uintptr_t node = nodesBegin + index * 0x20;
        std::uint32_t id = 0;
        std::uintptr_t next = 0;
        if (!SafeReadU32(reinterpret_cast<void*>(node + 0x8), id) ||
            !SafeReadBytes(reinterpret_cast<void*>(node), &next, sizeof(next))) {
            return false;
        }
        if (id == typeHash) {
            void* storage = SafeReadPointer(reinterpret_cast<void*>(node + 0x10));
            if (storage == nullptr || !IsReadableMemory(storage, 0x58)) {
                return false;
            }
            if (out != nullptr) {
                *out = storage;
            }
            return true;
        }
        if (next == static_cast<std::uintptr_t>(-1)) {
            break;
        }
        index = static_cast<std::size_t>(next);
    }
    return false;
}

void* FindComponentStorageRaw(void* registry, std::uint32_t typeHash) {
    if (registry == nullptr || !IsReadableMemory(registry, 0x78)) {
        return nullptr;
    }
    void* storage = nullptr;
    // 1.26.71 entt::registry layout: buckets +0x48/+0x50, nodes +0x68/+0x70.
    if (TryFindComponentStorageLayout(registry, typeHash, 0x48, 0x50, 0x68, 0x70, &storage)) {
        return storage;
    }
    // Legacy 1.21/26.60 layout: buckets +0x38/+0x40, nodes +0x50/+0x58.
    if (TryFindComponentStorageLayout(registry, typeHash, 0x38, 0x40, 0x50, 0x58, &storage)) {
        return storage;
    }
    return nullptr;
}

void* LookupComponent(void* storage, std::uint32_t entity, std::size_t stride) {
    if (storage == nullptr || stride == 0 || !IsReadableMemory(storage, 0x58)) {
        return nullptr;
    }
    std::uintptr_t sparseBegin = 0;
    std::uintptr_t sparseEnd = 0;
    std::uintptr_t payloadPages = 0;
    if (!SafeReadBytes(static_cast<unsigned char*>(storage) + 0x08, &sparseBegin, sizeof(sparseBegin)) ||
        !SafeReadBytes(static_cast<unsigned char*>(storage) + 0x10, &sparseEnd, sizeof(sparseEnd)) ||
        !SafeReadBytes(static_cast<unsigned char*>(storage) + 0x50, &payloadPages, sizeof(payloadPages))) {
        return nullptr;
    }
    if (sparseBegin == 0 || sparseEnd <= sparseBegin || payloadPages == 0) {
        return nullptr;
    }
    const std::uintptr_t sparseSpan = sparseEnd - sparseBegin;
    if ((sparseSpan % sizeof(std::uintptr_t)) != 0) {
        return nullptr;
    }
    const std::size_t pageCount = static_cast<std::size_t>(sparseSpan / sizeof(std::uintptr_t));
    const std::uint32_t page = (entity & 0x3FFFFu) >> 11;
    if (page >= pageCount || pageCount > 0x40000) {
        return nullptr;
    }
    std::uintptr_t sparsePage = 0;
    if (!SafeReadBytes(reinterpret_cast<void*>(sparseBegin + 8ull * page), &sparsePage, sizeof(sparsePage)) ||
        sparsePage == 0 || !IsReadableMemory(reinterpret_cast<void*>(sparsePage), 4ull * 0x800)) {
        return nullptr;
    }
    std::uint32_t cell = 0;
    if (!SafeReadU32(reinterpret_cast<void*>(sparsePage + 4ull * (entity & 0x7FFu)), cell)) {
        return nullptr;
    }
    if ((cell ^ (entity & 0xFFFC0000u)) > 0x3FFFEu) {
        return nullptr;
    }
    if (!IsReadableMemory(reinterpret_cast<void*>(payloadPages), sizeof(std::uintptr_t))) {
        return nullptr;
    }
    std::uintptr_t chunk = 0;
    if (!SafeReadBytes(reinterpret_cast<void*>(payloadPages + ((cell & 0x3FF80u) >> 4)), &chunk, sizeof(chunk)) ||
        chunk == 0 || !IsReadableMemory(reinterpret_cast<void*>(chunk), stride * 0x80)) {
        return nullptr;
    }
    return reinterpret_cast<void*>(chunk + stride * (cell & 0x7Fu));
}

bool WriteBytesSafe(void* dst, const void* src, std::size_t size);

// 26.71 projection/camera update (RVA 0x5D6ECB0) builds the projection matrix
// from CameraComponent::fov at +0x58. While Java Zoom is active we temporarily
// scale that field around the original call so the game's own camera/FOV
// pipeline stays untouched, then restore it immediately.
void __fastcall Hook_CameraProjection(void* rendererCtx, void* outStruct) {
    void* cameraComponent = nullptr;
    float originalFov = 0.0f;
    bool patched = false;

    const float scale = g_RenderFovScale.load(std::memory_order_relaxed);
    if (g_CameraContextFn != 0 && rendererCtx != nullptr && std::fabs(scale - 1.0f) > 0.0005f &&
        IsReadableMemory(static_cast<unsigned char*>(rendererCtx) + 0x1168, sizeof(void*))) {
        void* renderContext = SafeReadPointer(static_cast<unsigned char*>(rendererCtx) + 0x1168);
        if (renderContext != nullptr) {
            CameraContextOut context{};
            if (SehCallCameraContext(reinterpret_cast<void*>(g_CameraContextFn), &context, renderContext) &&
                context.valid == 1 && context.registry != nullptr) {
                void* storage = FindComponentStorageRaw(context.registry, kCameraComponentHash);
                if (storage != nullptr) {
                    void* component = LookupComponent(storage, context.entity, kCameraComponentSize);
                    if (component != nullptr &&
                        IsReadableMemory(static_cast<unsigned char*>(component) + kCameraFovOffset, sizeof(float))) {
                        float fov = 0.0f;
                        if (SafeReadBytes(static_cast<unsigned char*>(component) + kCameraFovOffset, &fov,
                                          sizeof(fov)) &&
                            std::isfinite(fov) && fov > 0.03f && fov < 2.5f) {
                            const float scaled = std::clamp(fov * scale, 0.02f, 2.4f);
                            if (scaled != fov &&
                                WriteBytesSafe(static_cast<unsigned char*>(component) + kCameraFovOffset, &scaled,
                                               sizeof(scaled))) {
                                cameraComponent = component;
                                originalFov = fov;
                                patched = true;
                            }
                        }
                    }
                }
            }
        }
    }

    if (oCameraProjection != nullptr) {
        oCameraProjection(rendererCtx, outStruct);
    }
    if (patched && cameraComponent != nullptr) {
        WriteBytesSafe(static_cast<unsigned char*>(cameraComponent) + kCameraFovOffset, &originalFov,
                       sizeof(originalFov));
    }
}

struct EquipmentLookup {
    void* registry = nullptr;
    std::uint32_t entity = 0;
    void* storage = nullptr;
    void* equipment = nullptr;
    bool usedRawLookup = false;
    int stage = 1; // 0 ok, 1 entity context, 2 storage, 3 component
};

EquipmentLookup ResolveEquipmentForActor(void* player) {
    EquipmentLookup result;
    if (player == nullptr || !IsReadableMemory(player, 0x20)) {
        return result;
    }
    // Actor::mEntityContext is at +0x8: registry at +0x10, entity id at +0x18.
    result.registry = SafeReadPointer(static_cast<unsigned char*>(player) + 0x10);
    if (result.registry == nullptr || !SafeReadU32(static_cast<unsigned char*>(player) + 0x18, result.entity)) {
        result.registry = nullptr;
        return result;
    }
    result.stage = 2;
    if (g_EnttAssure != 0) {
        result.storage =
            SehCallAssure(reinterpret_cast<void*>(g_EnttAssure), result.registry, kActorEquipmentComponentHash);
    }
    if (result.storage == nullptr) {
        result.usedRawLookup = true;
        result.storage = FindComponentStorageRaw(result.registry, kActorEquipmentComponentHash);
    }
    if (result.storage == nullptr) {
        return result;
    }
    result.stage = 3;
    result.equipment = LookupComponent(result.storage, result.entity, kActorEquipmentComponentSize);
    if (result.equipment != nullptr) {
        result.stage = 0;
    }
    return result;
}

bool LooksLikeItem(void* item) {
    if (item == nullptr || !IsReadableMemory(item, sizeof(void*))) {
        return false;
    }
    void** vtable = static_cast<void**>(SafeReadPointer(item));
    if (vtable == nullptr || !IsReadableMemory(vtable, sizeof(void*) * 2)) {
        return false;
    }
    return LooksLikeGameCode(SafeReadPointer(&vtable[0]));
}

void* ResolveItem(void* stack) {
    if (stack == nullptr || !IsReadableMemory(stack, 0x18)) {
        return nullptr;
    }
    // 26.71 ItemStackBase layout: [stack+0x00] is the ItemStack vtable and
    // [stack+0x08] is the Item* directly (verified in ItemStackBase::
    // getDamageValue @ 0x3246E70). Older reference code treated +0x08 as a
    // shared-counter pointer, which double-dereferenced and always failed.
    void* item = SafeReadPointer(static_cast<unsigned char*>(stack) + 0x08);
    if (LooksLikeItem(item)) {
        return item;
    }
    // Compatibility fallback for builds where +0x08 holds a holder/counter
    // whose first word points at the Item.
    if (item != nullptr && IsReadableMemory(item, sizeof(void*))) {
        void* nested = SafeReadPointer(item);
        if (LooksLikeItem(nested)) {
            return nested;
        }
    }
    return nullptr;
}

bool IsItemStackValid(void* stack) {
    if (stack == nullptr || !IsReadableMemory(stack, 0x28)) {
        return false;
    }
    // 26.71 calls the ItemStack vtable slot 5 ([vtable+0x28]) to test whether
    // a stack is present/valid (seen at 0x208D509 before reading [stack+8]).
    void** vtable = static_cast<void**>(SafeReadPointer(stack));
    if (vtable != nullptr && IsReadableMemory(vtable, sizeof(void*) * 6)) {
        void* fn = SafeReadPointer(&vtable[5]);
        if (fn != nullptr && LooksLikeGameCode(fn)) {
            bool valid = false;
            if (SehCallStackIsValid(fn, stack, &valid)) {
                if (valid) {
                    return true;
                }
                // Slot 5 returned false: fall back to the validity byte for
                // builds where slot 5 means something else.
            }
        }
    }
    unsigned char validByte = 0;
    if (SafeReadBytes(static_cast<unsigned char*>(stack) + 0x23, &validByte, 1)) {
        return validByte != 0;
    }
    return false;
}

int ReadMaxDurability(void* stack, void* item) {
    const ModuleInfo& info = GetModuleInfo();
    if (IsModern26(info)) {
        // 26.x: Item::getMaxDurability is Item vtable slot 35 (0x118). It
        // resolves the "minecraft:durability" component internally and returns
        // the max durability as a uint16. On verified 1.26.71 also call the
        // resolved address directly in case the vtable base changed.
        if (item == nullptr) {
            return 0;
        }
        void* fn = nullptr;
        void** vtable = static_cast<void**>(SafeReadPointer(item));
        if (vtable != nullptr &&
            IsReadableMemory(vtable, sizeof(void*) * (kItemMaxDurabilityVtableSlot2671 + 1))) {
            void* candidate = SafeReadPointer(&vtable[kItemMaxDurabilityVtableSlot2671]);
            if (candidate != nullptr && LooksLikeGameCode(candidate)) {
                fn = candidate;
            }
        }
        if (fn == nullptr && IsVersion2671(info) && info.base != 0) {
            fn = reinterpret_cast<void*>(info.base + kItemMaxDurabilityRva2671);
        }
        if (fn != nullptr) {
            std::uint16_t value = 0;
            if (SehCallStackU16(fn, item, &value) && value > 0 && value < 100000u) {
                return static_cast<int>(value);
            }
        }
        // Fallback: legacy component lookup through Item vtable +0xC0.
        if (!g_Durability26Valid) {
            return 0;
        }
        if (vtable != nullptr && IsReadableMemory(vtable, sizeof(void*) * 25)) {
            void* componentFn = SafeReadPointer(&vtable[24]);
            if (componentFn != nullptr && LooksLikeGameCode(componentFn)) {
                void* component = nullptr;
                if (SehCallItemComponent(componentFn, item, &g_Durability26, &component) && component != nullptr &&
                    IsReadableMemory(component, 0x14)) {
                    std::uint16_t value = 0;
                    if (SafeReadBytes(static_cast<unsigned char*>(component) + 0x10, &value, sizeof(value)) &&
                        value > 0 && value < 100000u) {
                        return static_cast<int>(value);
                    }
                }
            }
        }
        return 0;
    }

    if (g_MaxDamageFn != 0) {
        std::uint16_t value = 0;
        if (SehCallStackU16(reinterpret_cast<void*>(g_MaxDamageFn), stack, &value) && value > 0 && value < 100000u) {
            return static_cast<int>(value);
        }
    }
    if (item != nullptr) {
        void** vtable = static_cast<void**>(SafeReadPointer(item));
        if (vtable != nullptr && IsReadableMemory(vtable, sizeof(void*) * 0x25)) {
            void* fn = SafeReadPointer(&vtable[0x24]);
            if (fn != nullptr && LooksLikeGameCode(fn)) {
                int value = 0;
                if (SehCallItemInt(fn, item, &value) && value > 0 && value < 100000) {
                    return value;
                }
            }
        }
    }
    return 0;
}

int ReadDamageValue(void* stack, int maxDurability) {
    const ModuleInfo& info = GetModuleInfo();
    const std::uint16_t limit = static_cast<std::uint16_t>(std::clamp(maxDurability, 0, 0xFFFF));
    std::uint16_t value = 0;
    if (IsModern26(info)) {
        if (g_DamageValue26 != 0 &&
            SehCallStackU16(reinterpret_cast<void*>(g_DamageValue26), stack, &value) && value <= limit) {
            return static_cast<int>(value);
        }
        return 0;
    }
    if (g_DamageValue26 != 0 &&
        SehCallStackU16(reinterpret_cast<void*>(g_DamageValue26), stack, &value) && value <= limit) {
        return static_cast<int>(value);
    }
    if (g_DamageValueLegacy != 0 &&
        SehCallStackU16(reinterpret_cast<void*>(g_DamageValueLegacy), stack, &value) && value <= limit) {
        return static_cast<int>(value);
    }
    std::int16_t aux = 0;
    if (SafeReadBytes(static_cast<unsigned char*>(stack) + 0x20, &aux, sizeof(aux)) && aux > 0 &&
        aux <= maxDurability) {
        return static_cast<int>(aux);
    }
    return 0;
}

bool IsEnchanted(void* stack, void* item) {
    const ModuleInfo& info = GetModuleInfo();
    if (IsModern26(info)) {
        // 26.71 Item vtable slot 39 (0x138) is Item::isEnchanted(ItemStack*),
        // called as (Item* this, ItemStack* stack). It checks the stack's
        // "ench" NBT tag and falls back to the item's enchant flag.
        if (stack == nullptr || item == nullptr) {
            return false;
        }
        void* fn = nullptr;
        void** vtable = static_cast<void**>(SafeReadPointer(item));
        if (vtable != nullptr &&
            IsReadableMemory(vtable, sizeof(void*) * (kItemIsEnchantedVtableSlot2671 + 1))) {
            void* candidate = SafeReadPointer(&vtable[kItemIsEnchantedVtableSlot2671]);
            if (candidate != nullptr && LooksLikeGameCode(candidate)) {
                fn = candidate;
            }
        }
        if (fn == nullptr && IsVersion2671(info) && info.base != 0) {
            fn = reinterpret_cast<void*>(info.base + kItemIsEnchantedRva2671);
        }
        if (fn == nullptr) {
            return false;
        }
        bool value = false;
        if (!SehCallItemStackBool(fn, item, stack, &value)) {
            return false;
        }
        return value;
    }
    if (g_IsEnchantedFn == 0) {
        return false;
    }
    bool value = false;
    if (!SehCallStackBool(reinterpret_cast<void*>(g_IsEnchantedFn), stack, &value)) {
        return false;
    }
    return value;
}

bool WriteBytesSafe(void* dst, const void* src, std::size_t size) {
    if (dst == nullptr || src == nullptr || size == 0) {
        return false;
    }
    SIZE_T written = 0;
    return WriteProcessMemory(GetCurrentProcess(), dst, src, size, &written) != FALSE && written == size;
}

bool ReadMsStdString(const void* object, char* out, std::size_t capacity) {
    if (out == nullptr || capacity < 2 || object == nullptr || !IsReadableMemory(object, 0x20)) {
        return false;
    }
    out[0] = '\0';
    const unsigned char* base = static_cast<const unsigned char*>(object);
    std::uint64_t length = 0;
    std::uint64_t capField = 0;
    if (!SafeReadBytes(base + 0x10, &length, sizeof(length)) ||
        !SafeReadBytes(base + 0x18, &capField, sizeof(capField))) {
        return false;
    }
    if (length == 0 || length >= capacity || length > 127) {
        return false;
    }
    const void* data = base; // MSVC std::string stores <=15 chars inline at +0
    if (capField >= 16) {
        data = SafeReadPointer(base);
        if (data == nullptr || !IsReadableMemory(data, static_cast<std::size_t>(length))) {
            return false;
        }
    }
    char temp[128] = {};
    if (!SafeReadBytes(data, temp, static_cast<std::size_t>(length))) {
        return false;
    }
    temp[length] = '\0';
    for (std::size_t i = 0; i < length; ++i) {
        const unsigned char c = static_cast<unsigned char>(temp[i]);
        if (c < 0x20 || c > 0x7E) {
            return false;
        }
    }
    std::memcpy(out, temp, static_cast<std::size_t>(length) + 1);
    return true;
}

bool ReadItemNameLower(void* item, char* out, std::size_t capacity) {
    if (item == nullptr || out == nullptr || capacity < 2) {
        return false;
    }
    // Newer 26.x Item::name is an MSVC std::string at +0xD8; older 1.20.x
    // builds use +0xD0. Try the newer layout first and validate printable text.
    static const std::uintptr_t kNameOffsets[] = { 0xD8, 0xD0 };
    char raw[128] = {};
    for (std::uintptr_t offset : kNameOffsets) {
        if (!IsReadableMemory(static_cast<unsigned char*>(item) + offset, 0x20)) {
            continue;
        }
        if (!ReadMsStdString(static_cast<unsigned char*>(item) + offset, raw, sizeof(raw))) {
            continue;
        }
        std::size_t length = std::strlen(raw);
        if (length == 0 || length >= capacity) {
            continue;
        }
        for (std::size_t i = 0; i < length; ++i) {
            char c = raw[i];
            if (c >= 'A' && c <= 'Z') {
                c = static_cast<char>(c - 'A' + 'a');
            }
            out[i] = c;
        }
        out[length] = '\0';
        return true;
    }
    return false;
}

int ClassifyArmourMaterial(const char* lowerName) {
    if (lowerName == nullptr || lowerName[0] == '\0') {
        return 0;
    }
    if (std::strstr(lowerName, "netherite") != nullptr) return static_cast<int>(ArmourMaterial::Netherite);
    if (std::strstr(lowerName, "diamond") != nullptr) return static_cast<int>(ArmourMaterial::Diamond);
    if (std::strstr(lowerName, "copper") != nullptr) return static_cast<int>(ArmourMaterial::Copper);
    if (std::strstr(lowerName, "gold") != nullptr) return static_cast<int>(ArmourMaterial::Gold);
    if (std::strstr(lowerName, "chain") != nullptr) return static_cast<int>(ArmourMaterial::Chainmail);
    if (std::strstr(lowerName, "iron") != nullptr) return static_cast<int>(ArmourMaterial::Iron);
    if (std::strstr(lowerName, "leather") != nullptr) return static_cast<int>(ArmourMaterial::Leather);
    return 0;
}

int InferMaterialFromDurability(int piece, int maxDurability) {
    if (piece < 0 || piece > 3 || maxDurability <= 0) {
        return 0;
    }
    // Vanilla armour durability per piece: helmet/chest/legs/boots.
    static const int kDurations[][4] = {
        { 55, 80, 75, 65 },       // Leather
        { 165, 240, 225, 195 },   // Chainmail (same values as iron)
        { 77, 112, 105, 91 },     // Gold
        { 363, 528, 495, 429 },   // Diamond
        { 407, 592, 555, 481 },   // Netherite
    };
    static const int kMaterials[] = {
        static_cast<int>(ArmourMaterial::Leather),
        static_cast<int>(ArmourMaterial::Iron), // chainmail/iron share values; prefer iron
        static_cast<int>(ArmourMaterial::Gold),
        static_cast<int>(ArmourMaterial::Diamond),
        static_cast<int>(ArmourMaterial::Netherite),
    };
    for (std::size_t i = 0; i < sizeof(kMaterials) / sizeof(kMaterials[0]); ++i) {
        if (std::abs(kDurations[i][piece] - maxDurability) <= 2) {
            return kMaterials[i];
        }
    }
    return 0;
}

int ClassifyOffhandItem(const char* lowerName) {
    if (lowerName == nullptr || lowerName[0] == '\0') {
        return static_cast<int>(OffhandKind::Other);
    }
    if (std::strstr(lowerName, "totem") != nullptr) return static_cast<int>(OffhandKind::Totem);
    if (std::strstr(lowerName, "shield") != nullptr) return static_cast<int>(OffhandKind::Shield);
    return static_cast<int>(OffhandKind::Other);
}

void* LookupActorComponent(void* actor, std::uint32_t typeHash, std::size_t stride) {
    if (actor == nullptr || !IsReadableMemory(actor, 0x20)) {
        return nullptr;
    }
    void* registry = SafeReadPointer(static_cast<unsigned char*>(actor) + 0x10);
    std::uint32_t entity = 0;
    if (registry == nullptr || !SafeReadU32(static_cast<unsigned char*>(actor) + 0x18, entity)) {
        return nullptr;
    }
    void* storage = nullptr;
    if (g_EnttAssure != 0) {
        storage = SehCallAssure(reinterpret_cast<void*>(g_EnttAssure), registry, typeHash);
    }
    if (storage == nullptr) {
        storage = FindComponentStorageRaw(registry, typeHash);
    }
    if (storage == nullptr) {
        return nullptr;
    }
    return LookupComponent(storage, entity, stride);
}

void* ResolveLocalPlayerForModule() {
    void* client = GetClientInstance();
    if (client == nullptr) {
        return nullptr;
    }
    const ModuleInfo& info = GetModuleInfo();
    const bool modern = IsModern26(info);
    int slots[2] = { modern ? 19 : 30, modern ? 22 : -1 };
    void* fallback = nullptr;
    for (int slot : slots) {
        if (slot < 0) {
            continue;
        }
        void* actor = CallPlayerFromSlot(client, slot);
        if (actor == nullptr) {
            continue;
        }
        if (fallback == nullptr) {
            fallback = actor;
        }
        EquipmentLookup lookup = ResolveEquipmentForActor(actor);
        if (lookup.equipment != nullptr) {
            return actor;
        }
    }
    return fallback;
}

bool LooksLikeInventory(void* inventory, int getItemIndex) {
    if (inventory == nullptr || !IsReadableMemory(inventory, 0x20)) {
        return false;
    }
    void** vtable = static_cast<void**>(SafeReadPointer(inventory));
    if (vtable == nullptr ||
        !IsReadableMemory(vtable, sizeof(void*) * (static_cast<std::size_t>(getItemIndex) + 1))) {
        return false;
    }
    if (!LooksLikeGameCode(SafeReadPointer(&vtable[getItemIndex]))) {
        return false;
    }
    if (!LooksLikeGameCode(SafeReadPointer(&vtable[0])) || !LooksLikeGameCode(SafeReadPointer(&vtable[1]))) {
        return false;
    }
    return true;
}

void* FindPlayerInventory(void* player, int getItemIndex) {
    if (player == nullptr || !IsReadableMemory(player, 0x200)) {
        return nullptr;
    }
    auto checkOffset = [&](std::uintptr_t offset) -> void* {
        if (!IsReadableMemory(static_cast<unsigned char*>(player) + offset, 0xC8)) {
            return nullptr;
        }
        int selected = -1;
        if (!SafeReadBytes(static_cast<unsigned char*>(player) + offset + 0x10, &selected, sizeof(selected)) ||
            selected < 0 || selected > 63) {
            return nullptr;
        }
        void* inventory = SafeReadPointer(static_cast<unsigned char*>(player) + offset + 0xC0);
        return LooksLikeInventory(inventory, getItemIndex) ? inventory : nullptr;
    };
    if (g_PlayerInventoryMemberOffset != 0) {
        if (void* inventory = checkOffset(g_PlayerInventoryMemberOffset)) {
            return inventory;
        }
        g_PlayerInventoryMemberOffset = 0;
    }
    static ULONGLONG lastScanMs = 0;
    const ULONGLONG now = GetTickCount64();
    if (lastScanMs != 0 && now - lastScanMs < 2000) {
        return nullptr;
    }
    lastScanMs = now;
    for (std::uintptr_t offset = 0x100; offset <= 0x2800; offset += 8) {
        if (void* inventory = checkOffset(offset)) {
            g_PlayerInventoryMemberOffset = offset;
            Log("MC: PlayerInventory resolved (player member offset=0x%llX inventory=%p)",
                static_cast<unsigned long long>(offset), inventory);
            return inventory;
        }
    }
    return nullptr;
}

void CountInventoryItems(void* player, int getItemIndex, int& potions, int& arrows) {
    potions = 0;
    arrows = 0;
    void* inventory = FindPlayerInventory(player, getItemIndex);
    if (inventory == nullptr) {
        return;
    }
    void** vtable = static_cast<void**>(SafeReadPointer(inventory));
    void* getItemFn = vtable != nullptr ? SafeReadPointer(&vtable[getItemIndex]) : nullptr;
    if (getItemFn == nullptr) {
        return;
    }
    for (int slot = 0; slot < 64; ++slot) {
        void* stack = nullptr;
        if (!SehCallGetItem(getItemFn, inventory, slot, &stack) || stack == nullptr ||
            !IsReadableMemory(stack, kItemStackMinSize)) {
            continue;
        }
        void* item = ResolveItem(stack);
        if (item == nullptr) {
            continue;
        }
        char name[128] = {};
        if (!ReadItemNameLower(item, name, sizeof(name))) {
            continue;
        }
        int count = 1;
        unsigned char stackCount = 0;
        if (SafeReadBytes(static_cast<unsigned char*>(stack) + 0x20, &stackCount, 1) && stackCount > 0) {
            count = static_cast<int>(stackCount);
        }
        if (std::strstr(name, "potion") != nullptr) {
            potions += count;
        } else if (std::strstr(name, "arrow") != nullptr) {
            arrows += count;
        }
    }
}

bool ValidateFovPair(void* client, std::uintptr_t offsetX, std::uintptr_t offsetY, float aspect) {
    float fovX = 0.0f;
    float fovY = 0.0f;
    if (!SafeReadBytes(static_cast<unsigned char*>(client) + offsetX, &fovX, sizeof(fovX)) ||
        !SafeReadBytes(static_cast<unsigned char*>(client) + offsetY, &fovY, sizeof(fovY))) {
        return false;
    }
    if (!std::isfinite(fovX) || !std::isfinite(fovY) || fovY < 0.5f || fovY > 2.6f || fovX <= fovY ||
        fovX > 3.2f) {
        return false;
    }
    const float expectedRatio = std::tan(fovY * 0.5f) * aspect;
    const float actualRatio = std::tan(fovX * 0.5f);
    if (expectedRatio <= 0.01f) {
        return false;
    }
    const float error = std::fabs(actualRatio - expectedRatio) / expectedRatio;
    return error < 0.06f;
}

void ProbeFovFields(void* client) {
    if (g_FovFields.probed) {
        return;
    }
    g_FovFields.probed = true;
    g_FovFields.valid = false;
    if (client == nullptr || !LooksLikeClientInstance(client)) {
        return;
    }
    float aspect = 16.0f / 9.0f;
    int guiW = 0;
    int guiH = 0;
    GetGuiSize(guiW, guiH);
    if (guiW > 0 && guiH > 0) {
        aspect = static_cast<float>(guiW) / static_cast<float>(guiH);
    }
    static const std::uintptr_t kKnownOffsets[][2] = {
        { 0xF88, 0xF9C }, // 1.21.11x layout, carried into several 2x.x builds
        { 0xF80, 0xF94 },
        { 0x740, 0x754 },
        { 0x748, 0x75C },
        { 0x728, 0x73C },
        { 0x720, 0x734 },
        { 0x6F8, 0x70C },
        { 0x6F0, 0x704 },
    };
    for (const auto& pair : kKnownOffsets) {
        if (IsReadableMemory(static_cast<unsigned char*>(client) + pair[1], sizeof(float)) &&
            ValidateFovPair(client, pair[0], pair[1], aspect)) {
            g_FovFields.offsetX = pair[0];
            g_FovFields.offsetY = pair[1];
            g_FovFields.valid = true;
            Log("MC: FOV fields resolved at 0x%llX/0x%llX (aspect=%.3f)",
                static_cast<unsigned long long>(pair[0]), static_cast<unsigned long long>(pair[1]), aspect);
            return;
        }
    }
    // 26.71 layout drift: scan the ClientInstance float block for a plausible
    // horizontal/vertical FOV pair 0x14 apart matching the current aspect ratio.
    for (std::uintptr_t offset = 0x500; offset <= 0x1800; offset += 4) {
        if (!IsReadableMemory(static_cast<unsigned char*>(client) + offset + 0x14 + sizeof(float),
                              sizeof(float))) {
            break;
        }
        if (ValidateFovPair(client, offset, offset + 0x14, aspect)) {
            g_FovFields.offsetX = offset;
            g_FovFields.offsetY = offset + 0x14;
            g_FovFields.valid = true;
            Log("MC: FOV fields probed at 0x%llX/0x%llX (aspect=%.3f)",
                static_cast<unsigned long long>(offset), static_cast<unsigned long long>(offset + 0x14), aspect);
            return;
        }
    }
    Log("MC: FOV fields not resolved (client=%p aspect=%.3f)", client, aspect);
}

} // namespace

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------

bool InstallGameHooks() {
    if (!IsMinecraftProcess()) {
        Log("MC: Minecraft.Windows.exe not loaded; Bedrock SDK hooks skipped");
        return false;
    }
    if (!InitModuleInfo()) {
        Log("MC: failed to inspect the Bedrock module image");
        return false;
    }
    const ModuleInfo& info = GetModuleInfo();
    g_TextStart = info.textStart;
    g_TextEnd = info.textStart + info.textSize;

    EnsureSignatures();

    int queuedCount = 0;
    auto queueHook = [&queuedCount](const char* name, void* target, void* detour, void** original) {
        if (target == nullptr || detour == nullptr || original == nullptr) {
            return;
        }
        const MH_STATUS status = MH_CreateHook(target, detour, original);
        if (status != MH_OK) {
            Log("MC: MH_CreateHook(%s @ %p) failed: %d", name, target, static_cast<int>(status));
            return;
        }
        ++queuedCount;
        Log("MC hook queued: %s (target=%p, trampoline=%p)", name, target, *original);
    };

    void* setupTarget = ResolveSetupAndRenderTarget();
    if (setupTarget != nullptr) {
        queueHook("ScreenView::setupAndRender", setupTarget,
                  reinterpret_cast<void*>(&Hook_ScreenViewSetupAndRender),
                  reinterpret_cast<void**>(&oSetupAndRender));
    }

    void* updateTarget = ResolveClientInstanceUpdateTarget();
    if (updateTarget != nullptr && updateTarget != setupTarget) {
        queueHook("ClientInstance::update", updateTarget, reinterpret_cast<void*>(&Hook_ClientInstanceUpdate),
                  reinterpret_cast<void**>(&oClientInstanceUpdate));
    }

    // 26.71 Java Zoom: hook the camera projection update and scale the live
    // CameraComponent FOV only for the duration of the original call.
    if (IsVersion2671(info) && info.base != 0) {
        void* contextHelper = reinterpret_cast<void*>(info.base + kCameraContextHelperRva2671);
        void* projectionTarget = reinterpret_cast<void*>(info.base + kCameraProjectionRva2671);
        if (LooksLikeGameCode(contextHelper) && LooksLikeGameCode(projectionTarget)) {
            const int before = queuedCount;
            queueHook("MinecraftCamera::CameraComponent projection (26.71)", projectionTarget,
                      reinterpret_cast<void*>(&Hook_CameraProjection),
                      reinterpret_cast<void**>(&oCameraProjection));
            if (queuedCount > before) {
                g_CameraContextFn = reinterpret_cast<std::uintptr_t>(contextHelper);
                g_CameraFovHookReady.store(true, std::memory_order_release);
                Log("MC: 26.71 camera FOV hook ready (projection=%p helper=%p)", projectionTarget, contextHelper);
            }
        } else {
            Log("MC: 26.71 camera FOV hook skipped (projection=%p helper=%p)", projectionTarget, contextHelper);
        }
    }

    LogSdkStatus();
    if (queuedCount == 0) {
        Log("MC: no Bedrock ClientInstance capture hook queued; relying on Platform_GameCore fallback (anchor=%s)",
            g_PlatformGameCoreSlot != 0 ? "resolved" : "missing");
    }
    return queuedCount > 0;
}

void* GetClientInstance() {
    if (!IsMinecraftProcess()) {
        return nullptr;
    }
    EnsureSignatures();
    void* cached = g_ClientInstance.load(std::memory_order_acquire);
    if (LooksLikeClientInstance(cached)) {
        return cached;
    }
    void* resolved = ResolveClientViaPlatform();
    if (LooksLikeClientInstance(resolved)) {
        CaptureClientInstance(resolved);
        return resolved;
    }
    return nullptr;
}

void GetGuiSize(int& width, int& height) {
    width = 0;
    height = 0;
    void* client = GetClientInstance();
    if (client == nullptr) {
        return;
    }
    void* guiData = GetGuiData(client);
    if (guiData == nullptr) {
        return;
    }
    int w = 0;
    int h = 0;
    if (ReadGuiDimensions(guiData, w, h)) {
        width = w;
        height = h;
    }
}

bool ReadArmourState(ArmourState& out) {
    out = ArmourState{};
    if (!IsMinecraftProcess()) {
        return false;
    }
    EnsureSignatures();

    const ModuleInfo& info = GetModuleInfo();
    const bool modern = IsModern26(info);

    void* client = GetClientInstance();
    out.hasClient = client != nullptr;
    static ULONGLONG lastNoClientLog = 0;
    if (client == nullptr) {
        if (ThrottleLog(lastNoClientLog)) {
            Log("MC Armour: ClientInstance unavailable (game version=%s)",
                info.versionValid ? info.version.c_str() : "unknown");
        }
        return false;
    }

    void* guiData = GetGuiData(client);
    if (guiData != nullptr) {
        int w = 0;
        int h = 0;
        if (ReadGuiDimensions(guiData, w, h)) {
            out.hasGui = true;
            out.guiWidth = w;
            out.guiHeight = h;
        }
    }

    struct CandidateAttempt {
        int slot = 0;
        void* actor = nullptr;
        EquipmentLookup lookup;
        void* container = nullptr;
        bool containerValid = false;
    };

    int slotsToTry[2] = { 30, -1 };
    int slotCount = 1;
    if (modern) {
        slotsToTry[0] = kModernPlayerSlots[0];
        slotsToTry[1] = kModernPlayerSlots[1];
        slotCount = 2;
    }

    const int getItemIndex = g_GetItemVtableIndex > 0 ? g_GetItemVtableIndex : 7;
    CandidateAttempt attempts[2] = {};
    int attemptCount = 0;
    int selectedIndex = -1;
    int bestScore = -1;
    for (int i = 0; i < slotCount; ++i) {
        const int slot = slotsToTry[i];
        if (slot < 0) {
            continue;
        }
        void* actor = CallPlayerFromSlot(client, slot);
        if (actor == nullptr) {
            continue;
        }
        CandidateAttempt& attempt = attempts[attemptCount];
        attempt.slot = slot;
        attempt.actor = actor;
        attempt.lookup = ResolveEquipmentForActor(actor);
        int score = 1;
        if (attempt.lookup.equipment != nullptr) {
            score = 2;
            attempt.container = SafeReadPointer(static_cast<unsigned char*>(attempt.lookup.equipment) + 0x8);
            if (attempt.container != nullptr && IsReadableMemory(attempt.container, sizeof(void*))) {
                score = 3;
                void** vtable = static_cast<void**>(SafeReadPointer(attempt.container));
                if (vtable != nullptr &&
                    IsReadableMemory(vtable, sizeof(void*) * (static_cast<std::size_t>(getItemIndex) + 1))) {
                    void* fn = SafeReadPointer(&vtable[getItemIndex]);
                    if (fn != nullptr && LooksLikeGameCode(fn)) {
                        attempt.containerValid = true;
                        score = 4;
                    }
                }
            }
        }
        ++attemptCount;
        if (score > bestScore) {
            bestScore = score;
            selectedIndex = attemptCount - 1;
        }
        if (score >= 4) {
            break;
        }
    }

    static ULONGLONG lastNoPlayerLog = 0;
    if (attemptCount == 0 || selectedIndex < 0) {
        out.hasPlayer = false;
        if (ThrottleLog(lastNoPlayerLog)) {
            Log("MC Armour: local player unavailable (client=%p version=%s triedSlots=%s)", client,
                info.versionValid ? info.version.c_str() : "unknown", modern ? "19/22" : "30");
        }
        return false;
    }

    CandidateAttempt& chosen = attempts[selectedIndex];
    out.hasPlayer = true;
    static ULONGLONG lastEquipmentLog = 0;
    if (chosen.lookup.equipment == nullptr) {
        if (ThrottleLog(lastEquipmentLog)) {
            Log("MC Armour: equipment unresolved (player=%p slot=%d stage=%d registry=%p entity=0x%X storage=%p "
                "assure=%p rawLookup=%s)",
                chosen.actor, chosen.slot, chosen.lookup.stage, chosen.lookup.registry, chosen.lookup.entity,
                chosen.lookup.storage, reinterpret_cast<void*>(g_EnttAssure),
                chosen.lookup.usedRawLookup ? "yes" : "no");
        }
        return false;
    }

    void* container = chosen.container;
    out.resolved = true;
    int stackCount = 0;
    int itemCount = 0;
    int maxDurabilityFailures = 0;
    static ULONGLONG lastContainerLog = 0;
    if (container == nullptr || !IsReadableMemory(container, sizeof(void*))) {
        if (ThrottleLog(lastContainerLog)) {
            Log("MC Armour: armor container unavailable (equipment=%p player=%p slot=%d)", chosen.lookup.equipment,
                chosen.actor, chosen.slot);
        }
    } else if (!chosen.containerValid) {
        void** vtable = static_cast<void**>(SafeReadPointer(container));
        void* getItemFn = nullptr;
        if (vtable != nullptr &&
            IsReadableMemory(vtable, sizeof(void*) * (static_cast<std::size_t>(getItemIndex) + 1))) {
            getItemFn = SafeReadPointer(&vtable[getItemIndex]);
        }
        if (ThrottleLog(lastContainerLog)) {
            Log("MC Armour: Container::getItem vtable[%d] unresolved (container=%p, fn=%p)", getItemIndex, container,
                getItemFn);
        }
        out.resolved = false;
    } else {
        void** vtable = static_cast<void**>(SafeReadPointer(container));
        void* getItemFn = vtable != nullptr ? SafeReadPointer(&vtable[getItemIndex]) : nullptr;
        for (int slot = 0; slot < 4; ++slot) {
            void* stack = nullptr;
            if (!SehCallGetItem(getItemFn, container, slot, &stack) || stack == nullptr ||
                !IsReadableMemory(stack, kItemStackMinSize)) {
                continue;
            }
            ++stackCount;
            if (!IsItemStackValid(stack)) {
                continue;
            }
            void* item = ResolveItem(stack);
            if (item == nullptr) {
                continue;
            }
            ++itemCount;
            const int maxDurability = ReadMaxDurability(stack, item);
            if (maxDurability <= 0) {
                ++maxDurabilityFailures;
            }
            char itemName[128] = {};
            const bool hasName = ReadItemNameLower(item, itemName, sizeof(itemName));
            int material = hasName ? ClassifyArmourMaterial(itemName) : 0;
            if (material == 0 && maxDurability > 0) {
                material = InferMaterialFromDurability(slot, maxDurability);
            }
            ArmourSlot& state = out.slots[slot];
            state.present = true;
            state.maxDurability = maxDurability;
            if (maxDurability > 0) {
                const int damage = ReadDamageValue(stack, maxDurability);
                state.remaining = std::clamp(maxDurability - damage, 0, maxDurability);
            }
            state.enchanted = IsEnchanted(stack, item);
            state.material = material;
        }
    }

    // Offhand container lives at equipment + 0x0; the offhand slot is index 1.
    {
        void* offhandContainer = SafeReadPointer(chosen.lookup.equipment);
        if (offhandContainer != nullptr && IsReadableMemory(offhandContainer, sizeof(void*))) {
            void** offVtable = static_cast<void**>(SafeReadPointer(offhandContainer));
            void* offGetItem = offVtable != nullptr &&
                                       IsReadableMemory(offVtable, sizeof(void*) * (static_cast<std::size_t>(getItemIndex) + 1))
                                   ? SafeReadPointer(&offVtable[getItemIndex])
                                   : nullptr;
            if (offGetItem != nullptr && LooksLikeGameCode(offGetItem)) {
                void* offStack = nullptr;
                if (SehCallGetItem(offGetItem, offhandContainer, 1, &offStack) && offStack != nullptr &&
                    IsReadableMemory(offStack, kItemStackMinSize) && IsItemStackValid(offStack)) {
                    void* offItem = ResolveItem(offStack);
                    char offName[128] = {};
                    if (offItem != nullptr && ReadItemNameLower(offItem, offName, sizeof(offName))) {
                        out.offhandKind = ClassifyOffhandItem(offName);
                    }
                }
            }
        }
    }

    // Inventory counts for potions and arrows (best effort; absent in some states).
    {
        int potions = 0;
        int arrows = 0;
        CountInventoryItems(chosen.actor, getItemIndex, potions, arrows);
        out.potionCount = potions;
        out.arrowCount = arrows;
    }

    int mask = 0;
    for (int i = 0; i < 4; ++i) {
        if (out.slots[i].present) {
            mask |= (1 << i);
        }
    }
    if (mask == 0 && stackCount > 0 && itemCount == 0) {
        static ULONGLONG lastItemResolveLog = 0;
        if (ThrottleLog(lastItemResolveLog)) {
            Log("MC Armour: %d armor stacks found but Item*/validity resolution failed (container=%p)", stackCount,
                container);
        }
    } else if (mask == 0 && maxDurabilityFailures > 0) {
        static ULONGLONG lastDurabilityLog = 0;
        if (ThrottleLog(lastDurabilityLog)) {
            Log("MC Armour: %d/%d armor stacks had no max durability (durString=%s, appVersion=%s)",
                maxDurabilityFailures, itemCount, g_Durability26Valid ? "resolved" : "missing",
                info.versionValid ? info.version.c_str() : "unknown");
        }
    }
    static bool loggedOnce = false;
    static int lastMask = -1;
    if (!loggedOnce || mask != lastMask) {
        loggedOnce = true;
        lastMask = mask;
        Log("MC Armour: resolved slots mask=0x%X H=%d/%d(m%d,e%d) C=%d/%d(m%d,e%d) L=%d/%d(m%d,e%d) "
            "B=%d/%d(m%d,e%d) offhand=%d potions=%d arrows=%d rawLookup=%s gui=%dx%d playerSlot=%d player=%p",
            mask, out.slots[0].remaining, out.slots[0].maxDurability, out.slots[0].material,
            out.slots[0].enchanted ? 1 : 0, out.slots[1].remaining, out.slots[1].maxDurability,
            out.slots[1].material, out.slots[1].enchanted ? 1 : 0, out.slots[2].remaining,
            out.slots[2].maxDurability, out.slots[2].material, out.slots[2].enchanted ? 1 : 0,
            out.slots[3].remaining, out.slots[3].maxDurability, out.slots[3].material,
            out.slots[3].enchanted ? 1 : 0, out.offhandKind, out.potionCount, out.arrowCount,
            chosen.lookup.usedRawLookup ? "yes" : "no", out.guiWidth, out.guiHeight, chosen.slot, chosen.actor);
    }
    return true;
}


// BaseAttributeMap flat_map (1.21.13x+ layout): keys vector at +0x00,
// values vector at +0x18. Describes the live map so the AttributeInstance
// stride can be derived instead of hardcoded.
struct AttributeMapLayout {
    std::uintptr_t keysFirst = 0;
    std::size_t keyCount = 0;
    std::uintptr_t valsFirst = 0;
    std::size_t stride = 0; // AttributeInstance slot size
};

bool ParseAttributeMapLayout(void* attributeMap, AttributeMapLayout& layout) {
    if (attributeMap == nullptr || !IsReadableMemory(attributeMap, kAttributesComponentSize)) {
        return false;
    }
    std::uintptr_t keysFirst = 0;
    std::uintptr_t keysLast = 0;
    std::uintptr_t valsFirst = 0;
    std::uintptr_t valsLast = 0;
    if (!SafeReadBytes(attributeMap, &keysFirst, sizeof(keysFirst)) ||
        !SafeReadBytes(static_cast<unsigned char*>(attributeMap) + 0x08, &keysLast, sizeof(keysLast)) ||
        !SafeReadBytes(static_cast<unsigned char*>(attributeMap) + 0x18, &valsFirst, sizeof(valsFirst)) ||
        !SafeReadBytes(static_cast<unsigned char*>(attributeMap) + 0x20, &valsLast, sizeof(valsLast))) {
        return false;
    }
    if (keysFirst == 0 || keysLast < keysFirst || valsFirst == 0 || valsLast < valsFirst) {
        return false;
    }
    const std::size_t keyBytes = static_cast<std::size_t>(keysLast - keysFirst);
    if (keyBytes == 0 || (keyBytes % sizeof(std::uint32_t)) != 0) {
        return false;
    }
    const std::size_t keyCount = keyBytes / sizeof(std::uint32_t);
    if (keyCount == 0 || keyCount > 200) {
        return false;
    }
    const std::size_t valBytes = static_cast<std::size_t>(valsLast - valsFirst);
    const std::size_t stride = valBytes / keyCount;
    if (stride < 0x40 || stride > 0x200) {
        return false;
    }
    layout.keysFirst = keysFirst;
    layout.keyCount = keyCount;
    layout.valsFirst = valsFirst;
    layout.stride = stride;
    return true;
}

std::uintptr_t FindAttributeInstance(const AttributeMapLayout& layout, std::uint32_t id) {
    for (std::size_t i = 0; i < layout.keyCount; ++i) {
        std::uint32_t key = 0;
        if (!SafeReadU32(reinterpret_cast<void*>(layout.keysFirst + i * sizeof(std::uint32_t)), key)) {
            return 0;
        }
        if (key == id) {
            return layout.valsFirst + i * layout.stride;
        }
    }
    return 0;
}

// Validates the (current, min, max, default) float quadruple every
// AttributeInstance stores. Hunger and saturation both use max == 20 and
// min == 0, which makes the shape distinctive enough to locate the value.
bool LooksLikeAttributeQuadruple(const float f[4]) {
    const float cur = f[0];
    const float mn = f[1];
    const float mx = f[2];
    const float def = f[3];
    if (!std::isfinite(cur) || !std::isfinite(mn) || !std::isfinite(mx) || !std::isfinite(def)) {
        return false;
    }
    if (mn < 0.0f || mn > 1.0f) {
        return false;
    }
    if (mx < 19.5f || mx > 20.5f) {
        return false;
    }
    if (cur < mn || cur > mx) {
        return false;
    }
    if (def < 0.0f || def > 20.5f) {
        return false;
    }
    return true;
}

// Locates the current-value offset inside an AttributeInstance: known dump
// offsets first, then a full quadruple scan of the slot.
std::size_t FindAttributeValueOffset(void* instance, std::size_t stride) {
    if (instance == nullptr || stride < 16 || !IsReadableMemory(instance, stride)) {
        return static_cast<std::size_t>(-1);
    }
    for (std::size_t offset : kAttributeValueOffsetCandidates) {
        if (offset + 16 > stride) {
            continue;
        }
        float f[4] = {};
        if (SafeReadBytes(static_cast<unsigned char*>(instance) + offset, f, sizeof(f)) &&
            LooksLikeAttributeQuadruple(f)) {
            return offset;
        }
    }
    for (std::size_t offset = 0; offset + 16 <= stride; offset += 4) {
        float f[4] = {};
        if (!SafeReadBytes(static_cast<unsigned char*>(instance) + offset, f, sizeof(f))) {
            break;
        }
        if (LooksLikeAttributeQuadruple(f)) {
            return offset;
        }
    }
    return static_cast<std::size_t>(-1);
}

bool ReadAttributeAtOffset(std::uintptr_t instance, std::size_t stride, std::size_t valueOffset, float& out) {
    out = 0.0f;
    if (instance == 0 || valueOffset == static_cast<std::size_t>(-1) || valueOffset + 16 > stride) {
        return false;
    }
    float f[4] = {};
    if (!SafeReadBytes(reinterpret_cast<void*>(instance + valueOffset), f, sizeof(f))) {
        return false;
    }
    if (!LooksLikeAttributeQuadruple(f)) {
        return false;
    }
    // Same value rule as ReadHungerFromMap: prefer the +24 live float (the
    // window's 4th float is the constant DEFAULT on this build), with the
    // epsilon-based window fallback for layouts where it lives in slot 1/4.
    float live = 0.0f;
    if (SafeReadBytes(reinterpret_cast<void*>(instance + valueOffset + 24), &live, sizeof(live)) &&
        std::isfinite(live) && live >= f[1] && live <= f[2]) {
        out = live;
        return true;
    }
    out = (std::fabs(f[0]) < 0.001f && std::fabs(f[3]) > 0.001f) ? f[3] : f[0];
    return true;
}

// Reads hunger + saturation out of a BaseAttributeMap by scanning every
// attribute instance and identifying the pair by value signature instead of
// by ID (which shifts between versions):
//   * saturation: (current, 0, 20, default 5) - Bedrock's player.saturation
//   * hunger:     (current, 0, 20, default 20) - Bedrock's player.hunger
// Health shares hunger's signature, so when saturation is found, hunger is
// preferred at the adjacent lower ID (hunger = saturation id - 1 in every
// public dump); the smallest hunger-signature ID is the fallback. Falls
// back to the documented ID pairs when no signature matches.
bool ReadHungerFromMap(void* attributeMap, float& hunger, float& saturation, unsigned int* hungerKeyOut = nullptr,
                       unsigned int* saturationKeyOut = nullptr) {
    if (hungerKeyOut != nullptr) {
        *hungerKeyOut = 0;
    }
    if (saturationKeyOut != nullptr) {
        *saturationKeyOut = 0;
    }
    AttributeMapLayout layout;
    if (!ParseAttributeMapLayout(attributeMap, layout)) {
        return false;
    }

    struct Entry {
        unsigned int key = 0;
        float f[4] = {};
        bool valid = false;
        std::uintptr_t instance = 0;
        std::size_t valueOffset = 0;
        float live = 0.0f;      // float 24 bytes past the window: the actual
                                // live current (the window's 4th float is the
                                // DEFAULT - constant across sessions)
        bool liveValid = false;
    };
    Entry entries[32] = {};
    int entryCount = 0;
    const int maxEntries = layout.keyCount < 32 ? static_cast<int>(layout.keyCount) : 32;
    for (int i = 0; i < maxEntries; ++i) {
        std::uint32_t key = 0;
        if (!SafeReadU32(reinterpret_cast<void*>(layout.keysFirst + i * sizeof(std::uint32_t)), key)) {
            break;
        }
        const std::uintptr_t instance = layout.valsFirst + i * layout.stride;
        const std::size_t valueOffset = FindAttributeValueOffset(reinterpret_cast<void*>(instance), layout.stride);
        if (valueOffset == static_cast<std::size_t>(-1)) {
            continue;
        }
        Entry& e = entries[entryCount];
        e.key = key;
        e.instance = instance;
        e.valueOffset = valueOffset;
        if (SafeReadBytes(reinterpret_cast<void*>(instance + valueOffset), e.f, sizeof(e.f))) {
            e.valid = true;
            // The live current sits 24 bytes past the window start. Proven by
            // the raw dumps: +12 (window 4th float) never changes across
            // sessions (5 for key 3, 0 for key 4 - the DEFAULT), while +24
            // tracks the game state (11.60 -> 0.00 for saturation after the
            // player ate then sprinted, 0.07 -> 0.62 for exhaustion).
            float live = 0.0f;
            if (SafeReadBytes(reinterpret_cast<void*>(instance + valueOffset + 24), &live, sizeof(live)) &&
                std::isfinite(live) && live >= e.f[1] && live <= e.f[2]) {
                e.live = live;
                e.liveValid = true;
            }
            ++entryCount;
        }
    }

    // Value resolution order:
    //   1. The +24 live float (this build's true current).
    //   2. Window 4th float when the 1st is a near-zero junk float (the
    //      classic 'current moved to slot 4' guess; kept as fallback).
    //   3. Window 1st float. Note the 1st float can be a tiny non-zero
    //      denormal (prints as 0.0 with %.1f) - compare with an epsilon,
    //      never with == (that exact-zero check is what broke the (2,3)
    //      pair and sent the read to (3,4) in the first place).
    const auto currentValue = [](const Entry& e) -> float {
        if (e.liveValid) {
            return e.live;
        }
        if (std::fabs(e.f[0]) < 0.001f && std::fabs(e.f[3]) > 0.001f) {
            return e.f[3];
        }
        return e.f[0];
    };

    // Periodic dump of every attribute window plus the resolved current so
    // the log captures the map across states (full hunger, after eating,
    // key-count changes such as transient attributes added while eating).
    static ULONGLONG lastDumpMs = 0;
    static int lastDumpKeyCount = -1;
    const ULONGLONG nowDumpMs = GetTickCount64();
    if (lastDumpMs == 0 || nowDumpMs - lastDumpMs >= 20000 ||
        lastDumpKeyCount != static_cast<int>(layout.keyCount)) {
        lastDumpMs = nowDumpMs;
        lastDumpKeyCount = static_cast<int>(layout.keyCount);
        char line[1024] = {};
        int used = 0;
        used += std::snprintf(line + used, sizeof(line) - static_cast<std::size_t>(used),
                              "MC Hunger: attribute dump (%d):", entryCount);
        for (int i = 0; i < entryCount && used > 0 && used < static_cast<int>(sizeof(line)) - 64; ++i) {
            // f0 prints with %g so tiny denormals are visible (a 0.0-looking
            // first float that is not exactly zero broke the old rule).
            used += std::snprintf(line + used, sizeof(line) - static_cast<std::size_t>(used),
                                 " [%u:%g/%.1f/%.1f/%.1f L%.2f]", entries[i].key, entries[i].f[0],
                                 entries[i].f[1], entries[i].f[2], entries[i].f[3], currentValue(entries[i]));
        }
        Log("%s", line);
    }

    // Food-scale candidates: min ~0 and max ~20. This set contains health,
    // hunger, saturation, absorption and (when clamped) exhaustion - all
    // tracked on the same 0..20 range.
    bool foodScale[32] = {};
    for (int i = 0; i < entryCount; ++i) {
        foodScale[i] = entries[i].valid && std::fabs(entries[i].f[1]) < 0.01f &&
                      std::fabs(entries[i].f[2] - 20.0f) < 0.5f;
    }

    const auto pairSurvives = [&](int i) {
        const float first = currentValue(entries[i]);
        const float second = currentValue(entries[i + 1]);
        return second <= first + 0.01f; // saturation can never exceed hunger
    };

    // Sticky identification: once a confident pair is acquired (fresh 5.0
    // saturation, or any saturation >= 1), it is reused directly on later
    // polls. This keeps the read stable through ambiguous states - e.g.
    // saturation drained to 0 next to absorption/exhaustion pairs that all
    // read zero - and through transient map changes while eating.
    static unsigned int lockedHungerKey = 0;
    static unsigned int lockedSatKey = 0;
    static int lockMissCount = 0;

    // One-time hard lock based on the log's definitive evidence:
    // this build's 1.26.71 attribute map has hunger=2, sat=3.
    // Lock it and never reconsider - the log dumps prove these are
    // the correct keys.
    static bool hardLocked = false;
    if (!hardLocked) {
        lockedHungerKey = 2;
        lockedSatKey = 3;
        hardLocked = true;
        Log("MC Hunger: hard-locked hunger=2 sat=3 per dump evidence");
    }

    const Entry* hungerEntry = nullptr;
    const Entry* sat = nullptr;
    if (lockedHungerKey != 0) {
        for (int i = 0; i + 1 < entryCount; ++i) {
            if (entries[i].key != lockedHungerKey || entries[i + 1].key != lockedSatKey) {
                continue;
            }
            if (foodScale[i] && foodScale[i + 1] && pairSurvives(i)) {
                hungerEntry = &entries[i];
                sat = &entries[i + 1];
                lockMissCount = 0;
            } else {
                ++lockMissCount;
            }
            break;
        }
        if (hungerEntry == nullptr && lockMissCount >= 3) {
            if (hardLocked) {
                // The hard lock is permanent on this version: misses are the
                // expected transient state while eating (key 3's window fails
                // validation for ~13s during map mutation), not a wrong lock.
                lockMissCount = 0;
            } else {
                lockedHungerKey = 0;
                lockedSatKey = 0;
                lockMissCount = 0;
            }
        }
    }

    if (hungerEntry == nullptr) {
        // Acquisition logic (kept as fallback for other versions)
        bool haveExactFive = false;
        float bestSecond = -1.0f;
        float bestFirst = -1.0f;
        for (int i = 0; i + 1 < entryCount; ++i) {
            if (!foodScale[i] || !foodScale[i + 1]) {
                continue;
            }
            if (entries[i + 1].key != entries[i].key + 1) {
                continue;
            }
            if (!pairSurvives(i)) {
                continue;
            }
            const float first = currentValue(entries[i]);
            const float second = currentValue(entries[i + 1]);
            const bool exactFive = std::fabs(second - 5.0f) < 0.01f;
            if (exactFive && !haveExactFive) {
                hungerEntry = &entries[i];
                sat = &entries[i + 1];
                haveExactFive = true;
                bestSecond = second;
                bestFirst = first;
                continue;
            }
            if (haveExactFive) {
                continue;
            }
            const bool better = second > bestSecond + 0.001f ||
                                (std::fabs(second - bestSecond) <= 0.001f && first > bestFirst + 0.001f);
            if (better) {
                bestSecond = second;
                bestFirst = first;
                hungerEntry = &entries[i];
                sat = &entries[i + 1];
            }
        }
        if (hungerEntry != nullptr &&
            (std::fabs(currentValue(*sat) - 5.0f) < 0.01f || currentValue(*sat) >= 1.0f)) {
            lockedHungerKey = hungerEntry->key;
            lockedSatKey = sat->key;
            lockMissCount = 0;
        }
    }

    if (sat != nullptr && hungerEntry != nullptr) {
        hunger = currentValue(*hungerEntry);
        saturation = currentValue(*sat);
        // One-time raw dump of both identified slots so the log shows the
        // true field layout around the validating window (floats from
        // window-0x20 to window+0x40, position of the window marked).
        static bool rawDumped = false;
        if (!rawDumped) {
            rawDumped = true;
            for (const Entry* e : { hungerEntry, sat }) {
                char line[1024] = {};
                int used = std::snprintf(line, sizeof(line), "MC Hunger: key %u slot floats (rel. to value):",
                                         e->key);
                for (int j = -8; j <= 24 && used > 0 && used < static_cast<int>(sizeof(line)) - 16; ++j) {
                    float v = 0.0f;
                    if (!SafeReadBytes(reinterpret_cast<void*>(e->instance + e->valueOffset + j * 4), &v,
                                       sizeof(v))) {
                        break;
                    }
                    used += std::snprintf(line + used, sizeof(line) - static_cast<std::size_t>(used),
                                         j == 0 ? " [%d:%g]" : " %d:%g", j * 4, v);
                }
                Log("%s", line);
            }
        }
        if (hungerKeyOut != nullptr) {
            *hungerKeyOut = hungerEntry->key;
        }
        if (saturationKeyOut != nullptr) {
            *saturationKeyOut = sat->key;
        }
        return true;
    }

    // Legacy fallback: documented ID pairs, still fully validated.
    float bestHunger = 0.0f;
    float bestSaturation = 0.0f;
    bool haveBest = false;
    bool bestHasSatDefault = false;
    unsigned int bestHungerKey = 0;
    unsigned int bestSatKey = 0;
    for (const auto& pair : kHungerAttributeIdPairs) {
        const std::uintptr_t hungerInstance = FindAttributeInstance(layout, pair[0]);
        const std::uintptr_t satInstance = FindAttributeInstance(layout, pair[1]);
        if (hungerInstance == 0 || satInstance == 0) {
            continue;
        }
        const std::size_t valueOffset =
            FindAttributeValueOffset(reinterpret_cast<void*>(hungerInstance), layout.stride);
        if (valueOffset == static_cast<std::size_t>(-1)) {
            continue;
        }
        float h = 0.0f;
        float s = 0.0f;
        if (!ReadAttributeAtOffset(hungerInstance, layout.stride, valueOffset, h) ||
            !ReadAttributeAtOffset(satInstance, layout.stride, valueOffset, s)) {
            continue;
        }
        float satQuad[4] = {};
        SafeReadBytes(reinterpret_cast<void*>(satInstance + valueOffset), satQuad, sizeof(satQuad));
        const bool hasSatDefault = std::fabs(satQuad[3] - 5.0f) < 0.01f;
        if (!haveBest || (hasSatDefault && !bestHasSatDefault)) {
            bestHunger = h;
            bestSaturation = s;
            haveBest = true;
            bestHasSatDefault = hasSatDefault;
            bestHungerKey = pair[0];
            bestSatKey = pair[1];
        }
        if (bestHasSatDefault) {
            break;
        }
    }
    if (!haveBest) {
        return false;
    }
    hunger = bestHunger;
    saturation = bestSaturation;
    if (hungerKeyOut != nullptr) {
        *hungerKeyOut = bestHungerKey;
    }
    if (saturationKeyOut != nullptr) {
        *saturationKeyOut = bestSatKey;
    }
    return true;
}

// Enumerates every component storage in the actor's registry (entt dense
// node list) and returns the first storage whose component for this entity
// parses as a hunger/saturation map. Makes the read independent of the
// registered component name. `foundHash` receives the discovered type hash.
void* FindAttributeMapByEnumeration(void* player, std::uint32_t& foundHash) {
    foundHash = 0;
    void* registry = SafeReadPointer(static_cast<unsigned char*>(player) + 0x10);
    if (registry == nullptr || !IsReadableMemory(registry, 0x78)) {
        return nullptr;
    }
    std::uint32_t entity = 0;
    if (!SafeReadU32(static_cast<unsigned char*>(player) + 0x18, entity)) {
        return nullptr;
    }
    struct NodeLayout {
        std::size_t nodesBeginOff;
        std::size_t nodesEndOff;
    };
    const NodeLayout layouts[] = { { 0x68, 0x70 }, { 0x50, 0x58 } }; // 1.26.71, legacy
    for (const NodeLayout& nodeLayout : layouts) {
        std::uintptr_t nodesBegin = 0;
        std::uintptr_t nodesEnd = 0;
        if (!SafeReadBytes(static_cast<unsigned char*>(registry) + nodeLayout.nodesBeginOff, &nodesBegin,
                           sizeof(nodesBegin)) ||
            !SafeReadBytes(static_cast<unsigned char*>(registry) + nodeLayout.nodesEndOff, &nodesEnd,
                           sizeof(nodesEnd))) {
            continue;
        }
        if (nodesBegin == 0 || nodesEnd <= nodesBegin) {
            continue;
        }
        const std::uintptr_t nodeSpan = nodesEnd - nodesBegin;
        if ((nodeSpan % 0x20) != 0) {
            continue;
        }
        const std::size_t nodeCount = static_cast<std::size_t>(nodeSpan / 0x20);
        if (nodeCount == 0 || nodeCount > 0x100000) {
            continue;
        }
        if (!IsReadableMemory(reinterpret_cast<void*>(nodesBegin), nodeSpan)) {
            continue;
        }
        float hunger = 0.0f;
        float saturation = 0.0f;
        for (std::size_t i = 0; i < nodeCount; ++i) {
            const std::uintptr_t node = nodesBegin + i * 0x20;
            std::uint32_t id = 0;
            if (!SafeReadU32(reinterpret_cast<void*>(node + 0x8), id)) {
                continue;
            }
            void* storage = SafeReadPointer(reinterpret_cast<void*>(node + 0x10));
            if (storage == nullptr) {
                continue;
            }
            void* component = LookupComponent(storage, entity, kAttributesComponentSize);
            if (component == nullptr) {
                continue;
            }
            if (ReadHungerFromMap(component, hunger, saturation)) {
                foundHash = id;
                return component;
            }
        }
        return nullptr; // layout validated; do not fall through to legacy
    }
    return nullptr;
}

// Derives the live GUI scale from GuiData by dividing the raw framebuffer
// size by the scaled (GUI-unit) size. When the overlay's display size is
// passed in, the raw pair is identified by matching it, which makes the
// ratio reliable at any DPI/window combination. Falls back to the direct
// mGuiScale float fields.
bool ReadGuiScaleFromGuiData(void* guiData, float& out, float displayW = 0.0f, float displayH = 0.0f) {
    out = 0.0f;
    if (guiData == nullptr || !IsReadableMemory(guiData, 0x60)) {
        return false;
    }
    struct SizePair {
        std::int32_t offset;
        float w = 0.0f;
        float h = 0.0f;
        bool valid = false;
    };
    const std::int32_t kPairOffsets[] = { 0x40, 0x30, 0x50, 0x58 };
    SizePair pairs[4] = {};
    for (int i = 0; i < 4; ++i) {
        SizePair& p = pairs[i];
        p.offset = kPairOffsets[i];
        if (!SafeReadBytes(static_cast<unsigned char*>(guiData) + p.offset, &p.w, sizeof(p.w)) ||
            !SafeReadBytes(static_cast<unsigned char*>(guiData) + p.offset + 4, &p.h, sizeof(p.h))) {
            continue;
        }
        p.valid = std::isfinite(p.w) && std::isfinite(p.h) && p.w > 1.0f && p.h > 1.0f && p.w < 20000.0f &&
                  p.h < 20000.0f;
    }

    // Identify the raw (framebuffer) pair.
    const SizePair* raw = nullptr;
    if (displayW > 1.0f && displayH > 1.0f) {
        for (const SizePair& p : pairs) {
            if (p.valid && std::fabs(p.w - displayW) < 3.0f && std::fabs(p.h - displayH) < 3.0f) {
                raw = &p;
                break;
            }
        }
    }
    if (raw == nullptr) {
        // No display hint (or no match): the raw pair is the largest area.
        for (const SizePair& p : pairs) {
            if (p.valid && (raw == nullptr || p.w * p.h > raw->w * raw->h)) {
                raw = &p;
            }
        }
    }
    if (raw == nullptr) {
        return false;
    }

    float bestScale = 0.0f;
    float unityScale = 0.0f;
    for (const SizePair& p : pairs) {
        if (!p.valid || p.offset == raw->offset) {
            continue;
        }
        if (p.w > raw->w || p.h > raw->h) {
            continue; // GUI-unit size can never exceed the framebuffer size
        }
        const float ratioX = raw->w / p.w;
        const float ratioY = raw->h / p.h;
        if (std::fabs(ratioX - ratioY) > 0.05f) {
            continue; // ratios must agree: this is a genuine size pair
        }
        const float scale = (ratioX + ratioY) * 0.5f;
        if (scale >= 0.25f && scale <= 8.0f) {
            if (scale > 1.05f) {
                bestScale = scale; // a real magnification wins
            } else if (unityScale == 0.0f) {
                unityScale = scale; // possibly a duplicated raw pair
            }
        }
    }
    if (bestScale > 0.0f) {
        out = bestScale;
        return true;
    }
    if (unityScale > 0.0f) {
        out = unityScale;
        return true;
    }
    // Last resort: direct GuiData::mGuiScale float (Flarial offsets).
    for (std::int32_t offset : kGuiScaleOffsets) {
        float scale = 0.0f;
        if (SafeReadBytes(static_cast<unsigned char*>(guiData) + offset, &scale, sizeof(scale)) &&
            std::isfinite(scale) && scale > 0.25f && scale < 8.0f) {
            out = scale;
            return true;
        }
    }
    return false;
}

bool ReadHungerState(HungerState& out, float displayWidth, float displayHeight) {
    out = HungerState{};
    if (!IsMinecraftProcess()) {
        return false;
    }
    EnsureSignatures();
    void* player = ResolveLocalPlayerForModule();
    if (player == nullptr) {
        out.stage = 1;
        static ULONGLONG lastPlayerLog = 0;
        if (ThrottleLog(lastPlayerLog)) {
            Log("MC Hunger: local player unavailable");
        }
        return false;
    }

    void* attributeMap = nullptr;
    std::uint32_t foundHash = 0;
    for (std::uint32_t hash : kAttributeComponentHashes) {
        attributeMap = LookupActorComponent(player, hash, kAttributesComponentSize);
        if (attributeMap != nullptr) {
            foundHash = hash;
            break;
        }
    }
    if (attributeMap == nullptr) {
        attributeMap = FindAttributeMapByEnumeration(player, foundHash);
        if (attributeMap != nullptr) {
            Log("MC Hunger: attribute map found by enumeration, type hash 0x%08X", foundHash);
        }
    }
    if (attributeMap == nullptr) {
        out.stage = 2;
        static ULONGLONG lastCompLog = 0;
        if (ThrottleLog(lastCompLog)) {
            Log("MC Hunger: attribute component not found (hashes + enumeration)");
        }
        return false;
    }
    out.componentHash = foundHash;

    AttributeMapLayout layout;
    if (!ParseAttributeMapLayout(attributeMap, layout)) {
        out.stage = 3;
        static ULONGLONG lastMapLog = 0;
        if (ThrottleLog(lastMapLog)) {
            Log("MC Hunger: BaseAttributeMap layout did not parse (hash=0x%08X)", foundHash);
        }
        return false;
    }
    out.mapKeyCount = static_cast<int>(layout.keyCount);
    for (std::size_t i = 0; i < layout.keyCount && i < 16; ++i) {
        std::uint32_t key = 0;
        if (SafeReadU32(reinterpret_cast<void*>(layout.keysFirst + i * sizeof(std::uint32_t)), key)) {
            out.mapKeys[i] = key;
        }
    }

    float hunger = 0.0f;
    float saturation = 0.0f;
    if (!ReadHungerFromMap(attributeMap, hunger, saturation, &out.hungerKey, &out.saturationKey)) {
        out.stage = 4;
        static ULONGLONG lastAttrLog = 0;
        if (ThrottleLog(lastAttrLog)) {
            Log("MC Hunger: map parsed (%d keys) but hunger/saturation did not validate", out.mapKeyCount);
        }
        return false;
    }
    out.hunger = hunger;
    out.saturation = saturation;
    out.valid = true;

    void* client = GetClientInstance();
    if (client != nullptr) {
        void* guiData = GetGuiData(client);
        if (guiData != nullptr) {
            float scale = 0.0f;
            if (ReadGuiScaleFromGuiData(guiData, scale, displayWidth, displayHeight)) {
                out.guiScale = scale;
                out.guiScaleKnown = true;
            }
            int w = 0;
            int h = 0;
            if (ReadGuiDimensions(guiData, w, h)) {
                out.guiWidth = static_cast<float>(w);
                out.guiHeight = static_cast<float>(h);
            }
        }
    }
    static ULONGLONG lastOkLog = 0;
    static float lastLoggedHunger = -1.0f;
    static unsigned int lastLoggedHungerKey = 0;
    if (ThrottleLog(lastOkLog) || std::fabs(out.hunger - lastLoggedHunger) > 0.75f ||
        out.hungerKey != lastLoggedHungerKey) {
        lastLoggedHunger = out.hunger;
        lastLoggedHungerKey = out.hungerKey;
        Log("MC Hunger: ok h=%.2f sat=%.2f (keys %u/%u) guiScale=%.3f gui=%dx%d", out.hunger, out.saturation,
            out.hungerKey, out.saturationKey, out.guiScale, static_cast<int>(out.guiWidth),
            static_cast<int>(out.guiHeight));
    }
    return out.valid;
}

bool ReadPlayerSnapshot(PlayerSnapshot& out) {
    out = PlayerSnapshot{};
    if (!IsMinecraftProcess()) {
        return false;
    }
    EnsureSignatures();
    void* player = ResolveLocalPlayerForModule();
    if (player == nullptr) {
        return false;
    }
    void* stateVec = LookupActorComponent(player, kStateVectorComponentHash, kStateVectorComponentSize);
    if (stateVec == nullptr) {
        return false;
    }
    float pos[3] = {};
    float vel[3] = {};
    if (!SafeReadBytes(stateVec, pos, sizeof(pos))) {
        return false;
    }
    SafeReadBytes(static_cast<unsigned char*>(stateVec) + 0x18, vel, sizeof(vel));
    if (!std::isfinite(pos[0]) || !std::isfinite(pos[1]) || !std::isfinite(pos[2]) ||
        std::fabs(pos[0]) > 3.0e7f || std::fabs(pos[1]) > 1.0e6f || std::fabs(pos[2]) > 3.0e7f) {
        return false;
    }
    out.valid = true;
    out.x = pos[0];
    out.y = pos[1];
    out.z = pos[2];
    if (std::isfinite(vel[0]) && std::isfinite(vel[1]) && std::isfinite(vel[2])) {
        out.vx = vel[0];
        out.vy = vel[1];
        out.vz = vel[2];
    }
    float yaw = 0.0f;
    float pitch = 0.0f;
    if (ReadPlayerRotation(yaw, pitch)) {
        out.yaw = yaw;
        out.pitch = pitch;
    }
    if (void* move = LookupActorComponent(player, kMoveInputComponentHash, kMoveInputComponentSize)) {
        std::uint16_t flags = 0;
        if (SafeReadBytes(static_cast<unsigned char*>(move) + 0x60, &flags, sizeof(flags))) {
            out.sprinting = (flags & (1u << 1)) != 0;
        }
        std::uint32_t inputFlags = 0;
        if (SafeReadBytes(move, &inputFlags, sizeof(inputFlags))) {
            out.movingForward = (inputFlags & (1u << 13)) != 0; // MoveInputState::Flag::Up
            out.sneaking = (inputFlags & (1u << 0)) != 0;       // SneakDown
        }
        std::uint32_t rawFlags = 0;
        if (SafeReadBytes(static_cast<unsigned char*>(move) + 0x10, &rawFlags, sizeof(rawFlags))) {
            out.movingForward = out.movingForward || ((rawFlags & (1u << 13)) != 0);
        }
    }
    if (!out.sprinting) {
        if (void* dataFlags =
                LookupActorComponent(player, kActorDataFlagComponentHash, kActorDataFlagComponentSize)) {
            std::uint32_t bits = 0;
            if (SafeReadBytes(dataFlags, &bits, sizeof(bits))) {
                out.sprinting = ((bits >> 3) & 1u) != 0; // FLAG_SPRINTING
            }
        }
    }
    return true;
}

bool SetSprintInput(bool active) {
    if (!IsMinecraftProcess()) {
        return false;
    }
    EnsureSignatures();
    void* player = ResolveLocalPlayerForModule();
    if (player == nullptr) {
        return false;
    }
    void* move = LookupActorComponent(player, kMoveInputComponentHash, kMoveInputComponentSize);
    if (move == nullptr) {
        return false;
    }
    unsigned char* base = static_cast<unsigned char*>(move);
    std::uint32_t inputFlags = 0;
    std::uint32_t rawFlags = 0;
    std::uint16_t componentFlags = 0;
    if (!SafeReadBytes(base + 0x00, &inputFlags, sizeof(inputFlags)) ||
        !SafeReadBytes(base + 0x10, &rawFlags, sizeof(rawFlags)) ||
        !SafeReadBytes(base + 0x60, &componentFlags, sizeof(componentFlags))) {
        return false;
    }
    constexpr std::uint32_t kSprintDownBit = 1u << 8; // MoveInputState::Flag::SprintDown
    constexpr std::uint16_t kSprintingBit = 1u << 1;  // MoveInputComponent::Flag::Sprinting
    const std::uint32_t newInput = active ? (inputFlags | kSprintDownBit) : (inputFlags & ~kSprintDownBit);
    const std::uint32_t newRaw = active ? (rawFlags | kSprintDownBit) : (rawFlags & ~kSprintDownBit);
    const std::uint16_t newComponent =
        active ? static_cast<std::uint16_t>(componentFlags | kSprintingBit)
               : static_cast<std::uint16_t>(componentFlags & ~kSprintingBit);
    bool ok = true;
    if (newInput != inputFlags) {
        ok = WriteBytesSafe(base + 0x00, &newInput, sizeof(newInput)) && ok;
    }
    if (newRaw != rawFlags) {
        ok = WriteBytesSafe(base + 0x10, &newRaw, sizeof(newRaw)) && ok;
    }
    if (newComponent != componentFlags) {
        ok = WriteBytesSafe(base + 0x60, &newComponent, sizeof(newComponent)) && ok;
    }
    return ok;
}

bool ReadPlayerRotation(float& yaw, float& pitch) {
    yaw = 0.0f;
    pitch = 0.0f;
    if (!IsMinecraftProcess()) {
        return false;
    }
    EnsureSignatures();
    void* player = ResolveLocalPlayerForModule();
    if (player == nullptr) {
        return false;
    }
    void* rotation = LookupActorComponent(player, kActorRotationComponentHash, kActorRotationComponentSize);
    if (rotation == nullptr) {
        return false;
    }
    float rot[2] = {};
    if (!SafeReadBytes(rotation, rot, sizeof(rot))) {
        return false;
    }
    if (!std::isfinite(rot[0]) || !std::isfinite(rot[1])) {
        return false;
    }
    // ActorRotationComponent::rot.x is pitch, rot.y is yaw.
    pitch = rot[0];
    yaw = rot[1];
    return true;
}

bool WritePlayerRotation(float yaw, float pitch) {
    if (!IsMinecraftProcess() || !std::isfinite(yaw) || !std::isfinite(pitch)) {
        return false;
    }
    EnsureSignatures();
    void* player = ResolveLocalPlayerForModule();
    if (player == nullptr) {
        return false;
    }
    void* rotation = LookupActorComponent(player, kActorRotationComponentHash, kActorRotationComponentSize);
    if (rotation == nullptr) {
        return false;
    }
    float rot[2] = { std::clamp(pitch, -90.0f, 90.0f), yaw };
    return WriteBytesSafe(rotation, rot, sizeof(rot));
}

void SetMovementInputLocked(bool locked) {
    if (!IsMinecraftProcess()) {
        return;
    }
    static bool s_locked = false;
    if (!locked && !s_locked) {
        return;
    }
    EnsureSignatures();
    void* player = ResolveLocalPlayerForModule();
    if (player == nullptr) {
        s_locked = locked;
        return;
    }
    void* move = LookupActorComponent(player, kMoveInputComponentHash, kMoveInputComponentSize);
    if (move == nullptr) {
        s_locked = locked;
        return;
    }
    s_locked = locked;
    unsigned char* base = static_cast<unsigned char*>(move);
    if (!locked) {
        std::uint16_t componentFlags = 0;
        if (SafeReadBytes(base + 0x60, &componentFlags, sizeof(componentFlags))) {
            const std::uint16_t unlocked = static_cast<std::uint16_t>(componentFlags & ~(1u << 6));
            if (unlocked != componentFlags) {
                WriteBytesSafe(base + 0x60, &unlocked, sizeof(unlocked));
            }
        }
        return;
    }
    // Clear directional + jump + sprint flags on both the cooked and raw states.
    constexpr std::uint32_t kMovementMask = (1u << 8) | (1u << 7) | (1u << 13) | (1u << 14) | (1u << 15) |
                                            (1u << 16);
    for (std::uintptr_t stateOffset : { static_cast<std::uintptr_t>(0x00), static_cast<std::uintptr_t>(0x10) }) {
        std::uint32_t flags = 0;
        if (SafeReadBytes(base + stateOffset, &flags, sizeof(flags))) {
            const std::uint32_t cleared = flags & ~kMovementMask;
            if (cleared != flags) {
                WriteBytesSafe(base + stateOffset, &cleared, sizeof(cleared));
            }
        }
    }
    // Keep the component out of sprint state so the body cannot slide forward
    // and raise MoveInputStateLocked (bit 6) so the game stops accepting mouse
    // look/movement input for the local player while Freelook orbits.
    std::uint16_t componentFlags = 0;
    if (SafeReadBytes(base + 0x60, &componentFlags, sizeof(componentFlags))) {
        constexpr std::uint16_t kSprintingBit = 1u << 1;
        constexpr std::uint16_t kMoveInputStateLockedBit = 1u << 6;
        const std::uint16_t cleared =
            static_cast<std::uint16_t>((componentFlags & ~kSprintingBit) | kMoveInputStateLockedBit);
        if (cleared != componentFlags) {
            WriteBytesSafe(base + 0x60, &cleared, sizeof(cleared));
        }
    }
}

bool ReadClientFov(float& fovX, float& fovY) {
    fovX = 0.0f;
    fovY = 0.0f;
    if (!IsMinecraftProcess()) {
        return false;
    }
    EnsureSignatures();
    void* client = GetClientInstance();
    if (client == nullptr) {
        return false;
    }
    ProbeFovFields(client);
    if (!g_FovFields.valid) {
        return false;
    }
    float x = 0.0f;
    float y = 0.0f;
    if (!SafeReadBytes(static_cast<unsigned char*>(client) + g_FovFields.offsetX, &x, sizeof(x)) ||
        !SafeReadBytes(static_cast<unsigned char*>(client) + g_FovFields.offsetY, &y, sizeof(y))) {
        return false;
    }
    if (!std::isfinite(x) || !std::isfinite(y) || x < 0.2f || x > 3.4f || y < 0.2f || y > 3.4f) {
        return false;
    }
    constexpr float kRadToDeg = 57.29577951308232f;
    fovX = x * kRadToDeg;
    fovY = y * kRadToDeg;
    return true;
}

bool WriteClientFov(float fovX, float fovY) {
    if (!IsMinecraftProcess() || !std::isfinite(fovX) || !std::isfinite(fovY)) {
        return false;
    }
    EnsureSignatures();
    void* client = GetClientInstance();
    if (client == nullptr) {
        return false;
    }
    ProbeFovFields(client);
    if (!g_FovFields.valid) {
        return false;
    }
    constexpr float kDegToRad = 0.017453292519943295f;
    const float x = std::clamp(fovX, 1.0f, 180.0f) * kDegToRad;
    const float y = std::clamp(fovY, 1.0f, 180.0f) * kDegToRad;
    return WriteBytesSafe(static_cast<unsigned char*>(client) + g_FovFields.offsetX, &x, sizeof(x)) &&
           WriteBytesSafe(static_cast<unsigned char*>(client) + g_FovFields.offsetY, &y, sizeof(y));
}

void SetRenderFovScale(float scale) {
    if (!std::isfinite(scale)) {
        scale = 1.0f;
    }
    g_RenderFovScale.store(std::clamp(scale, 0.04f, 1.25f), std::memory_order_relaxed);
}

bool IsRenderFovHookAvailable() {
    return g_CameraFovHookReady.load(std::memory_order_acquire);
}

int ReadCameraPerspective() {
    if (!IsMinecraftProcess()) {
        return -1;
    }
    EnsureSignatures();
    void* player = ResolveLocalPlayerForModule();
    if (player == nullptr) {
        return -1;
    }
    void* component = LookupActorComponent(player, kCameraPerspectiveComponentHash, kCameraPerspectiveComponentSize);
    if (component == nullptr) {
        return -1;
    }
    int value = -1;
    if (!SafeReadBytes(component, &value, sizeof(value)) || value < 0 || value > 2) {
        return -1;
    }
    return value;
}

bool SetCameraPerspective(int mode) {
    if (!IsMinecraftProcess() || mode < 0 || mode > 2) {
        return false;
    }
    EnsureSignatures();
    void* player = ResolveLocalPlayerForModule();
    if (player == nullptr) {
        return false;
    }
    void* component = LookupActorComponent(player, kCameraPerspectiveComponentHash, kCameraPerspectiveComponentSize);
    if (component == nullptr) {
        return false;
    }
    const std::int32_t value = mode;
    return WriteBytesSafe(component, &value, sizeof(value));
}

int GetServerPingMs() {
    static ULONGLONG lastProbeMs = 0;
    static std::uintptr_t connectorOffset = 0;
    static std::uintptr_t peerOffset = 0;
    static int pingSlot = -1;
    static ULONGLONG lastFailLogMs = 0;
    if (!IsMinecraftProcess()) {
        return -1;
    }
    EnsureSignatures();
    void* client = GetClientInstance();
    if (client == nullptr || !IsReadableMemory(client, 0x100)) {
        return -1;
    }
    auto tryConnector = [&](std::uintptr_t offset, std::uintptr_t offPeer, int slot) -> void* {
        void* connector = SafeReadPointer(static_cast<unsigned char*>(client) + offset);
        if (connector == nullptr || !IsReadableMemory(connector, offPeer + sizeof(void*))) {
            return nullptr;
        }
        void* peer = SafeReadPointer(static_cast<unsigned char*>(connector) + offPeer);
        if (peer == nullptr || !IsReadableMemory(peer, sizeof(void*))) {
            return nullptr;
        }
        void** vtable = static_cast<void**>(SafeReadPointer(peer));
        if (vtable == nullptr || !IsReadableMemory(vtable, sizeof(void*) * (slot + 1))) {
            return nullptr;
        }
        if (!LooksLikeGameCode(SafeReadPointer(&vtable[slot]))) {
            return nullptr;
        }
        return peer;
    };

    void* peer = nullptr;
    if (pingSlot > 0) {
        peer = tryConnector(connectorOffset, peerOffset, pingSlot);
    }
    if (peer == nullptr) {
        static const std::uintptr_t kPeerOffsets[] = { 0x278, 0x298, 0x2A0, 0x48 };
        static const int kSlots[] = { 42, 44 };
        const ULONGLONG now = GetTickCount64();
        if (lastProbeMs == 0 || now - lastProbeMs >= 2000) {
            lastProbeMs = now;
            for (std::uintptr_t offset = 0x80; offset <= 0x1800; offset += sizeof(void*)) {
                for (std::uintptr_t peerOff : kPeerOffsets) {
                    for (int slot : kSlots) {
                        if (void* found = tryConnector(offset, peerOff, slot)) {
                            connectorOffset = offset;
                            peerOffset = peerOff;
                            pingSlot = slot;
                            peer = found;
                            Log("MC: RakNet connector resolved (client+0x%llX peer+0x%llX pingSlot=%d peer=%p)",
                                static_cast<unsigned long long>(offset),
                                static_cast<unsigned long long>(peerOff), slot, peer);
                            break;
                        }
                    }
                    if (peer != nullptr) break;
                }
                if (peer != nullptr) break;
            }
        }
    }
    if (peer == nullptr) {
        const ULONGLONG now = GetTickCount64();
        if (lastFailLogMs == 0 || now - lastFailLogMs >= 30000) {
            lastFailLogMs = now;
            Log("MC: RakNet ping unavailable (connector not resolved yet)");
        }
        return -1;
    }
    void** vtable = static_cast<void**>(SafeReadPointer(peer));
    void* fn = vtable != nullptr && pingSlot >= 0 ? SafeReadPointer(&vtable[pingSlot]) : nullptr;
    if (fn == nullptr) {
        return -1;
    }
    int ping = -1;
    // GetAveragePing takes an AddressOrGUID-like second argument in this ABI.
    alignas(16) unsigned char guidBuffer[64] = {};
    if (!SehCallPing2(fn, peer, guidBuffer, &ping)) {
        SehCallPing1(fn, peer, &ping);
    }
    if (!std::isfinite(static_cast<double>(ping)) || ping < 0 || ping > 60000) {
        return -1;
    }
    return ping;
}

void LogSdkStatus() {
    if (g_StatusLogged.exchange(true, std::memory_order_acq_rel)) {
        return;
    }
    const ModuleInfo& info = GetModuleInfo();
    Log("MC SDK: module=%s version=%s guiData=0x%X itemGetVtable=%d assure=%p platformAnchor=%p damage26=%p "
        "damageLegacy=%p maxDamage=%p enchanted=%p durability26=%s(%p)",
        info.name.c_str(), info.versionValid ? info.version.c_str() : "unknown",
        static_cast<unsigned int>(g_GuiDataOffset), g_GetItemVtableIndex,
        reinterpret_cast<void*>(g_EnttAssure), reinterpret_cast<void*>(g_PlatformGameCoreSlot),
        reinterpret_cast<void*>(g_DamageValue26), reinterpret_cast<void*>(g_DamageValueLegacy),
        reinterpret_cast<void*>(g_MaxDamageFn), reinterpret_cast<void*>(g_IsEnchantedFn),
        g_Durability26Valid ? "yes" : "no", static_cast<const void*>(g_Durability26.text));
}

} // namespace aetherium::mc
