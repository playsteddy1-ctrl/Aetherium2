#include "mc/bedrock.h"

#include "log.h"
#include "mc/sdk.h"

#include <MinHook.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <mutex>

namespace aetherium::mc {
namespace {

constexpr std::uint32_t kActorEquipmentComponentHash = 0xB06141A9u;
constexpr std::size_t kActorEquipmentComponentSize = 0x10; // handContainer + armorContainer
constexpr std::size_t kItemStackMinSize = 0x80;

// Bedrock 26.x ClientInstance / GuiData layout (cross-checked against the
// 1.26.60 Windows layout and the 1.21.13x fallback table).
constexpr std::int32_t kFallbackGuiDataOffsets[] = {
    0x668, // 1.26.x (also Sunstead 26.60)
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

using ScreenViewSetupAndRenderFn = void(__fastcall*)(void*, void*);
using ClientInstanceUpdateFn = void(__fastcall*)(void*, bool);
using AssureFn = void*(__fastcall*)(void*, std::uint32_t);
using GetItemFn = void*(__fastcall*)(void*, int);
using GetLocalPlayerFn = void*(__fastcall*)(void*);
using GetGuiDataFn = void(__fastcall*)(void*, GuiDataNop*);
using StackU16Fn = std::uint16_t(__fastcall*)(void*);
using StackBoolFn = bool(__fastcall*)(void*);
using ItemIntFn = int(__fastcall*)(void*);

ScreenViewSetupAndRenderFn oSetupAndRender = nullptr;
ClientInstanceUpdateFn oClientInstanceUpdate = nullptr;

std::atomic<void*> g_ClientInstance{nullptr};
std::atomic<bool> g_SignaturesAttempted{false};
std::atomic<bool> g_CaptureLogged{false};
std::atomic<bool> g_StatusLogged{false};

std::mutex g_SigMutex;
std::uintptr_t g_TextStart = 0;
std::uintptr_t g_TextEnd = 0;

std::uintptr_t g_PlatformGameCoreSlot = 0;
std::uintptr_t g_EnttAssure = 0;
std::uintptr_t g_DamageValue26 = 0;
std::uintptr_t g_DamageValueLegacy = 0;
std::uintptr_t g_MaxDamageFn = 0;
std::uintptr_t g_IsEnchantedFn = 0;
std::int32_t g_GuiDataOffset = 0x668;
int g_GetItemVtableIndex = 7;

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
    void* getLocalPlayer = SafeReadPointer(&vtable[30]);
    return LooksLikeGameCode(getLocalPlayer);
}

bool LooksLikeActor(void* actor) {
    if (actor == nullptr || !IsReadableMemory(actor, 0x20)) {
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

void __fastcall Hook_ScreenViewSetupAndRender(void* view, void* mcuirc) {
    if (mcuirc != nullptr) {
        void* candidate = SafeReadPointer(static_cast<unsigned char*>(mcuirc) + 0x8);
        CaptureClientInstance(candidate);
    }
    if (oSetupAndRender != nullptr) {
        oSetupAndRender(view, mcuirc);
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
        return 0x668;
    }
    const int minor = info.versionParts[1];
    const int build = info.versionParts[2];
    if (minor >= 26) {
        return 0x668;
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

void* GetGuiData(void* client) {
    if (!LooksLikeClientInstance(client)) {
        return nullptr;
    }
    // Primary path: ClientInstance::getGuiData() virtual (slot 216) returns a
    // NonOwnerPointer whose third qword is the concrete GuiData object.
    void** vtable = static_cast<void**>(SafeReadPointer(client));
    if (vtable != nullptr && IsReadableMemory(vtable, sizeof(void*) * 217)) {
        void* fn = SafeReadPointer(&vtable[216]);
        if (fn != nullptr && LooksLikeGameCode(fn)) {
            void* object = nullptr;
            if (SehCallGetGuiData(fn, client, &object) && object != nullptr && IsReadableMemory(object, 0x40)) {
                return object;
            }
        }
    }
    // Fallback: bare pointer field at the version-specific ClientInstance offset.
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
        if (guiData == nullptr || !IsReadableMemory(guiData, 0x40)) {
            continue;
        }
        float width = 0.0f;
        float height = 0.0f;
        if (SafeReadBytes(static_cast<unsigned char*>(guiData) + 0x30, &width, sizeof(width)) &&
            SafeReadBytes(static_cast<unsigned char*>(guiData) + 0x34, &height, sizeof(height)) &&
            std::isfinite(width) && std::isfinite(height) && width > 1.0f && height > 1.0f && width < 20000.0f &&
            height < 20000.0f) {
            return guiData;
        }
    }
    return nullptr;
}

void* CallGetLocalPlayer(void* client) {
    if (!LooksLikeClientInstance(client)) {
        return nullptr;
    }
    void** vtable = static_cast<void**>(SafeReadPointer(client));
    if (vtable == nullptr) {
        return nullptr;
    }
    void* fn = SafeReadPointer(&vtable[30]);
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

void* FindComponentStorageRaw(void* registry, std::uint32_t typeHash) {
    if (registry == nullptr || !IsReadableMemory(registry, 0x60)) {
        return nullptr;
    }
    std::uintptr_t bucketsBegin = 0;
    std::uintptr_t bucketsEnd = 0;
    std::uintptr_t nodesBegin = 0;
    std::uintptr_t nodesEnd = 0;
    if (!SafeReadBytes(static_cast<unsigned char*>(registry) + 0x38, &bucketsBegin, sizeof(bucketsBegin)) ||
        !SafeReadBytes(static_cast<unsigned char*>(registry) + 0x40, &bucketsEnd, sizeof(bucketsEnd)) ||
        !SafeReadBytes(static_cast<unsigned char*>(registry) + 0x50, &nodesBegin, sizeof(nodesBegin)) ||
        !SafeReadBytes(static_cast<unsigned char*>(registry) + 0x58, &nodesEnd, sizeof(nodesEnd))) {
        return nullptr;
    }
    if (bucketsBegin == 0 || bucketsEnd <= bucketsBegin || nodesBegin == 0 || nodesEnd <= nodesBegin) {
        return nullptr;
    }
    const std::uintptr_t bucketSpan = bucketsEnd - bucketsBegin;
    const std::uintptr_t nodeSpan = nodesEnd - nodesBegin;
    if ((bucketSpan % sizeof(std::uintptr_t)) != 0 || (nodeSpan % 0x20) != 0) {
        return nullptr;
    }
    const std::size_t bucketCount = static_cast<std::size_t>(bucketSpan / sizeof(std::uintptr_t));
    const std::size_t nodeCount = static_cast<std::size_t>(nodeSpan / 0x20);
    if (bucketCount == 0 || (bucketCount & (bucketCount - 1)) != 0 || bucketCount > 0x100000 || nodeCount > 0x100000) {
        return nullptr;
    }
    if (!IsReadableMemory(reinterpret_cast<void*>(bucketsBegin), bucketSpan) ||
        !IsReadableMemory(reinterpret_cast<void*>(nodesBegin), nodeSpan)) {
        return nullptr;
    }

    std::size_t index = 0;
    if (!SafeReadSize(reinterpret_cast<void*>(bucketsBegin + ((bucketCount - 1) & typeHash) * sizeof(std::uintptr_t)),
                      index)) {
        return nullptr;
    }
    for (std::size_t remaining = nodeCount; remaining > 0 && index < nodeCount; --remaining) {
        const std::uintptr_t node = nodesBegin + index * 0x20;
        std::uint32_t id = 0;
        std::uintptr_t next = 0;
        if (!SafeReadU32(reinterpret_cast<void*>(node + 0x8), id) ||
            !SafeReadBytes(reinterpret_cast<void*>(node), &next, sizeof(next))) {
            return nullptr;
        }
        if (id == typeHash) {
            return SafeReadPointer(reinterpret_cast<void*>(node + 0x10));
        }
        index = static_cast<std::size_t>(next);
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

void* ResolveItem(void* stack) {
    if (stack == nullptr || !IsReadableMemory(stack, 0x18)) {
        return nullptr;
    }
    void* raw = SafeReadPointer(static_cast<unsigned char*>(stack) + 0x08);
    if (raw == nullptr || !IsReadableMemory(raw, sizeof(void*))) {
        return nullptr;
    }
    void* item = SafeReadPointer(raw);
    if (item != nullptr && IsReadableMemory(item, sizeof(void*)) && SafeReadPointer(item) != nullptr) {
        return item;
    }
    return SafeReadPointer(raw) != nullptr ? raw : nullptr;
}

int ReadMaxDurability(void* stack, void* item) {
    if (g_MaxDamageFn != 0) {
        std::uint16_t value = 0;
        if (SehCallStackU16(reinterpret_cast<void*>(g_MaxDamageFn), stack, &value) && value > 0 && value < 100000u) {
            return static_cast<int>(value);
        }
    }
    // 26.x Item field Item+0x150 (uint16), then virtual Item::vtable[0x24].
    if (item != nullptr && IsReadableMemory(static_cast<unsigned char*>(item) + 0x150, sizeof(std::uint16_t))) {
        std::uint16_t field = 0;
        if (SafeReadBytes(static_cast<unsigned char*>(item) + 0x150, &field, sizeof(field)) && field > 0 &&
            field < 100000u) {
            return static_cast<int>(field);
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
    const std::uint16_t limit = static_cast<std::uint16_t>(std::clamp(maxDurability, 0, 0xFFFF));
    std::uint16_t value = 0;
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

bool IsEnchanted(void* stack) {
    if (g_IsEnchantedFn == 0) {
        return false;
    }
    bool value = false;
    if (!SehCallStackBool(reinterpret_cast<void*>(g_IsEnchantedFn), stack, &value)) {
        return false;
    }
    return value;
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
    float w = 0.0f;
    float h = 0.0f;
    if (!SafeReadBytes(static_cast<unsigned char*>(guiData) + 0x30, &w, sizeof(w)) ||
        !SafeReadBytes(static_cast<unsigned char*>(guiData) + 0x34, &h, sizeof(h))) {
        return;
    }
    if (!std::isfinite(w) || !std::isfinite(h) || w <= 0.0f || h <= 0.0f || w >= 20000.0f || h >= 20000.0f) {
        return;
    }
    width = static_cast<int>(w + 0.5f);
    height = static_cast<int>(h + 0.5f);
}

bool ReadArmourState(ArmourState& out) {
    out = ArmourState{};
    if (!IsMinecraftProcess()) {
        return false;
    }
    EnsureSignatures();

    void* client = GetClientInstance();
    out.hasClient = client != nullptr;
    static ULONGLONG lastNoClientLog = 0;
    if (client == nullptr) {
        if (ThrottleLog(lastNoClientLog)) {
            const ModuleInfo& info = GetModuleInfo();
            Log("MC Armour: ClientInstance unavailable (game version=%s)",
                info.versionValid ? info.version.c_str() : "unknown");
        }
        return false;
    }

    void* guiData = GetGuiData(client);
    if (guiData != nullptr) {
        float w = 0.0f;
        float h = 0.0f;
        if (SafeReadBytes(static_cast<unsigned char*>(guiData) + 0x30, &w, sizeof(w)) &&
            SafeReadBytes(static_cast<unsigned char*>(guiData) + 0x34, &h, sizeof(h)) && std::isfinite(w) &&
            std::isfinite(h) && w > 0.0f && h > 0.0f && w < 20000.0f && h < 20000.0f) {
            out.hasGui = true;
            out.guiWidth = static_cast<int>(w + 0.5f);
            out.guiHeight = static_cast<int>(h + 0.5f);
        }
    }

    void* player = CallGetLocalPlayer(client);
    out.hasPlayer = player != nullptr;
    static ULONGLONG lastNoPlayerLog = 0;
    if (player == nullptr) {
        if (ThrottleLog(lastNoPlayerLog)) {
            Log("MC Armour: local player unavailable (client=%p)", client);
        }
        return false;
    }

    void* registry = SafeReadPointer(static_cast<unsigned char*>(player) + 0x10);
    std::uint32_t entity = 0;
    if (registry == nullptr || !SafeReadU32(static_cast<unsigned char*>(player) + 0x18, entity)) {
        static ULONGLONG lastContextLog = 0;
        if (ThrottleLog(lastContextLog)) {
            Log("MC Armour: EntityContext unavailable (player=%p registry=%p)", player, registry);
        }
        return false;
    }

    void* storage = nullptr;
    if (g_EnttAssure != 0) {
        storage = SehCallAssure(reinterpret_cast<void*>(g_EnttAssure), registry, kActorEquipmentComponentHash);
    }
    const bool usedRawLookup = storage == nullptr;
    if (storage == nullptr) {
        storage = FindComponentStorageRaw(registry, kActorEquipmentComponentHash);
    }
    static ULONGLONG lastStorageLog = 0;
    if (storage == nullptr) {
        if (ThrottleLog(lastStorageLog)) {
            Log("MC Armour: ActorEquipmentComponent storage unresolved (registry=%p entity=0x%X assure=%p)", registry,
                entity, reinterpret_cast<void*>(g_EnttAssure));
        }
        return false;
    }

    void* equipment = LookupComponent(storage, entity, kActorEquipmentComponentSize);
    static ULONGLONG lastEquipmentLog = 0;
    if (equipment == nullptr) {
        if (ThrottleLog(lastEquipmentLog)) {
            Log("MC Armour: ActorEquipmentComponent missing (entity=0x%X storage=%p rawLookup=%s)", entity, storage,
                usedRawLookup ? "yes" : "no");
        }
        return false;
    }

    void* container = SafeReadPointer(static_cast<unsigned char*>(equipment) + 0x8);
    out.resolved = true;
    if (container != nullptr && IsReadableMemory(container, sizeof(void*))) {
        const int getItemIndex = g_GetItemVtableIndex > 0 ? g_GetItemVtableIndex : 7;
        void** vtable = static_cast<void**>(SafeReadPointer(container));
        void* getItemFn = nullptr;
        if (vtable != nullptr &&
            IsReadableMemory(vtable, sizeof(void*) * (static_cast<std::size_t>(getItemIndex) + 1))) {
            getItemFn = SafeReadPointer(&vtable[getItemIndex]);
        }
        static ULONGLONG lastGetItemLog = 0;
        if (getItemFn == nullptr || !LooksLikeGameCode(getItemFn)) {
            if (ThrottleLog(lastGetItemLog)) {
                Log("MC Armour: Container::getItem vtable[%d] unresolved (container=%p, fn=%p)", getItemIndex,
                    container, getItemFn);
            }
            out.resolved = false;
            return false;
        }
        for (int slot = 0; slot < 4; ++slot) {
            void* stack = nullptr;
            if (!SehCallGetItem(getItemFn, container, slot, &stack) || stack == nullptr ||
                !IsReadableMemory(stack, kItemStackMinSize)) {
                continue;
            }
            void* item = ResolveItem(stack);
            if (item == nullptr) {
                continue;
            }
            const int maxDurability = ReadMaxDurability(stack, item);
            if (maxDurability <= 0) {
                continue;
            }
            const int damage = ReadDamageValue(stack, maxDurability);
            ArmourSlot& state = out.slots[slot];
            state.present = true;
            state.maxDurability = maxDurability;
            state.remaining = std::clamp(maxDurability - damage, 0, maxDurability);
            state.enchanted = IsEnchanted(stack);
        }
    }

    int mask = 0;
    for (int i = 0; i < 4; ++i) {
        if (out.slots[i].present) {
            mask |= (1 << i);
        }
    }
    static bool loggedOnce = false;
    static int lastMask = -1;
    if (!loggedOnce || mask != lastMask) {
        loggedOnce = true;
        lastMask = mask;
        Log("MC Armour: resolved slots mask=0x%X H=%d/%d C=%d/%d L=%d/%d B=%d/%d rawLookup=%s gui=%dx%d", mask,
            out.slots[0].remaining, out.slots[0].maxDurability, out.slots[1].remaining,
            out.slots[1].maxDurability, out.slots[2].remaining, out.slots[2].maxDurability, out.slots[3].remaining,
            out.slots[3].maxDurability, usedRawLookup ? "yes" : "no", out.guiWidth, out.guiHeight);
    }
    return true;
}

void LogSdkStatus() {
    if (g_StatusLogged.exchange(true, std::memory_order_acq_rel)) {
        return;
    }
    const ModuleInfo& info = GetModuleInfo();
    Log("MC SDK: module=%s version=%s guiData=0x%X itemGetVtable=%d assure=%p platformAnchor=%p damage26=%p "
        "damageLegacy=%p maxDamage=%p enchanted=%p",
        info.name.c_str(), info.versionValid ? info.version.c_str() : "unknown",
        static_cast<unsigned int>(g_GuiDataOffset), g_GetItemVtableIndex,
        reinterpret_cast<void*>(g_EnttAssure), reinterpret_cast<void*>(g_PlatformGameCoreSlot),
        reinterpret_cast<void*>(g_DamageValue26), reinterpret_cast<void*>(g_DamageValueLegacy),
        reinterpret_cast<void*>(g_MaxDamageFn), reinterpret_cast<void*>(g_IsEnchantedFn));
}

} // namespace aetherium::mc
