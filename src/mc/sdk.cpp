#include "mc/sdk.h"

#include "log.h"

#include <winver.h>

#include <cstdio>
#include <cstring>
#include <vector>

namespace aetherium::mc {
namespace {

ModuleInfo g_Module;
bool g_ModuleInitAttempted = false;

bool IsPlausibleUserPointer(std::uintptr_t address) {
    return address >= 0x10000ULL && address < 0x00007FFFFFFFFFFFULL;
}

std::string WideToUtf8(const wchar_t* text) {
    if (text == nullptr || *text == L'\0') {
        return {};
    }
    const int needed = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
    if (needed <= 1) {
        return {};
    }
    std::string result(static_cast<std::size_t>(needed - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text, -1, result.data(), needed - 1, nullptr, nullptr);
    return result;
}

void ReadFileVersion(const wchar_t* path, ModuleInfo& info) {
    DWORD ignored = 0;
    const DWORD bytes = GetFileVersionInfoSizeW(path, &ignored);
    if (bytes == 0) {
        return;
    }
    std::vector<unsigned char> buffer(bytes);
    if (!GetFileVersionInfoW(path, 0, bytes, buffer.data())) {
        return;
    }

    VS_FIXEDFILEINFO* fixed = nullptr;
    UINT fixedSize = 0;
    if (!VerQueryValueW(buffer.data(), L"\\", reinterpret_cast<void**>(&fixed), &fixedSize) || fixed == nullptr ||
        fixedSize < sizeof(VS_FIXEDFILEINFO)) {
        return;
    }

    info.versionParts[0] = static_cast<int>(HIWORD(fixed->dwFileVersionMS));
    info.versionParts[1] = static_cast<int>(LOWORD(fixed->dwFileVersionMS));
    info.versionParts[2] = static_cast<int>(HIWORD(fixed->dwFileVersionLS));
    info.versionParts[3] = static_cast<int>(LOWORD(fixed->dwFileVersionLS));
    info.versionValid = true;
    char formatted[64] = {};
    std::snprintf(formatted, sizeof(formatted), "%d.%d.%d.%d", info.versionParts[0], info.versionParts[1],
                  info.versionParts[2], info.versionParts[3]);
    info.version = formatted;
}

bool ParsePattern(const char* pattern, std::vector<int>& bytes) {
    if (pattern == nullptr) {
        return false;
    }
    const char* p = pattern;
    while (*p != '\0') {
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') {
            ++p;
        }
        if (*p == '\0') {
            break;
        }
        if (*p == '?') {
            bytes.push_back(-1);
            ++p;
            if (*p == '?') {
                ++p;
            }
            continue;
        }
        int hi = -1;
        int lo = -1;
        auto hex = [](char c) -> int {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'a' && c <= 'f') return c - 'a' + 10;
            if (c >= 'A' && c <= 'F') return c - 'A' + 10;
            return -1;
        };
        hi = hex(*p);
        ++p;
        if (hi < 0 || *p == '\0') {
            return false;
        }
        lo = hex(*p);
        ++p;
        if (lo < 0) {
            return false;
        }
        bytes.push_back((hi << 4) | lo);
    }
    return !bytes.empty();
}

} // namespace

bool IsReadableMemory(const void* ptr, std::size_t size) {
    if (ptr == nullptr) {
        return false;
    }
    const std::uintptr_t address = reinterpret_cast<std::uintptr_t>(ptr);
    if (!IsPlausibleUserPointer(address) || size > 0x20000000ULL) {
        return false;
    }
    if (size == 0) {
        return true;
    }
    if (address + size < address) {
        return false;
    }
#if defined(_MSC_VER)
    __try {
        volatile const unsigned char* bytes = static_cast<const volatile unsigned char*>(ptr);
        (void)*bytes;
        (void)bytes[size - 1];
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
#else
    return true;
#endif
}

bool SafeReadBytes(const void* src, void* dst, std::size_t size) {
    if (src == nullptr || dst == nullptr) {
        return false;
    }
    const std::uintptr_t address = reinterpret_cast<std::uintptr_t>(src);
    if (!IsPlausibleUserPointer(address) || size > 0x20000000ULL) {
        return false;
    }
    if (size == 0) {
        return true;
    }
    if (address + size < address) {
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

void* SafeReadPointer(const void* src) {
    void* value = nullptr;
    return SafeReadBytes(src, &value, sizeof(value)) ? value : nullptr;
}

bool SafeReadU32(const void* src, std::uint32_t& out) {
    std::uint32_t value = 0;
    if (!SafeReadBytes(src, &value, sizeof(value))) {
        return false;
    }
    out = value;
    return true;
}

bool SafeReadU16(const void* src, std::uint16_t& out) {
    std::uint16_t value = 0;
    if (!SafeReadBytes(src, &value, sizeof(value))) {
        return false;
    }
    out = value;
    return true;
}

bool SafeReadI16(const void* src, std::int16_t& out) {
    std::int16_t value = 0;
    if (!SafeReadBytes(src, &value, sizeof(value))) {
        return false;
    }
    out = value;
    return true;
}

bool SafeReadSize(const void* src, std::size_t& out) {
    std::size_t value = 0;
    if (!SafeReadBytes(src, &value, sizeof(value))) {
        return false;
    }
    out = value;
    return true;
}

bool InitModuleInfo() {
    if (g_ModuleInitAttempted) {
        return g_Module.base != 0 && g_Module.textSize != 0;
    }
    g_ModuleInitAttempted = true;

    HMODULE module = GetModuleHandleW(L"Minecraft.Windows.exe");
    if (module == nullptr) {
        module = GetModuleHandleW(nullptr);
    }
    if (module == nullptr) {
        Log("MC: no host module found");
        return false;
    }

    const std::uintptr_t base = reinterpret_cast<std::uintptr_t>(module);
    wchar_t modulePath[MAX_PATH] = {};
    GetModuleFileNameW(module, modulePath, MAX_PATH);

    IMAGE_DOS_HEADER dos = {};
    if (!SafeReadBytes(reinterpret_cast<const void*>(base), &dos, sizeof(dos)) || dos.e_magic != IMAGE_DOS_SIGNATURE ||
        dos.e_lfanew <= 0) {
        Log("MC: invalid DOS header at %p", reinterpret_cast<void*>(base));
        return false;
    }

    IMAGE_NT_HEADERS64 nt = {};
    const std::uintptr_t ntAddress = base + static_cast<std::uintptr_t>(dos.e_lfanew);
    if (!SafeReadBytes(reinterpret_cast<const void*>(ntAddress), &nt, sizeof(nt)) ||
        nt.Signature != IMAGE_NT_SIGNATURE) {
        Log("MC: invalid NT header at %p", reinterpret_cast<void*>(ntAddress));
        return false;
    }

    g_Module.handle = module;
    g_Module.base = base;
    g_Module.imageSize = nt.OptionalHeader.SizeOfImage;
    g_Module.name = WideToUtf8(modulePath);
    ReadFileVersion(modulePath, g_Module);

    // IMAGE_FIRST_SECTION(&nt) would index off the stack-local copy of the NT
    // headers instead of the mapped image, so read the section table directly
    // from module memory.
    const std::uintptr_t sectionTableAddress =
        ntAddress + offsetof(IMAGE_NT_HEADERS64, OptionalHeader) + nt.FileHeader.SizeOfOptionalHeader;
    std::vector<IMAGE_SECTION_HEADER> sections(nt.FileHeader.NumberOfSections);
    if (sections.empty() ||
        !SafeReadBytes(reinterpret_cast<const void*>(sectionTableAddress), sections.data(),
                       sections.size() * sizeof(IMAGE_SECTION_HEADER))) {
        Log("MC: failed to read section table at %p (%u sections)",
            reinterpret_cast<void*>(sectionTableAddress), nt.FileHeader.NumberOfSections);
        return false;
    }
    for (WORD i = 0; i < nt.FileHeader.NumberOfSections; ++i) {
        const IMAGE_SECTION_HEADER& section = sections[i];
        if (section.Misc.VirtualSize == 0) {
            continue;
        }
        const char* name = reinterpret_cast<const char*>(section.Name);
        if (std::strncmp(name, ".text", 5) != 0) {
            continue;
        }
        g_Module.textStart = base + static_cast<std::uintptr_t>(section.VirtualAddress);
        g_Module.textSize = section.Misc.VirtualSize;
        break;
    }

    Log("MC: module=%s base=%p size=0x%llX .text=%p+0x%llX version=%s", g_Module.name.c_str(),
        reinterpret_cast<void*>(g_Module.base), static_cast<unsigned long long>(g_Module.imageSize),
        reinterpret_cast<void*>(g_Module.textStart), static_cast<unsigned long long>(g_Module.textSize),
        g_Module.versionValid ? g_Module.version.c_str() : "unknown");
    return g_Module.base != 0 && g_Module.textSize != 0;
}

const ModuleInfo& GetModuleInfo() {
    if (!g_ModuleInitAttempted) {
        InitModuleInfo();
    }
    return g_Module;
}

void* FindPattern(const char* pattern, int* matchCount) {
    if (matchCount != nullptr) {
        *matchCount = 0;
    }
    if (!g_ModuleInitAttempted) {
        InitModuleInfo();
    }
    if (g_Module.textStart == 0 || g_Module.textSize == 0) {
        return nullptr;
    }

    std::vector<int> bytes;
    if (!ParsePattern(pattern, bytes)) {
        return nullptr;
    }

    int anchorIndex = -1;
    int anchorByte = 0;
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        if (bytes[i] >= 0) {
            anchorIndex = static_cast<int>(i);
            anchorByte = bytes[i];
            break;
        }
    }
    if (anchorIndex < 0) {
        return nullptr;
    }

    const unsigned char* const start = reinterpret_cast<const unsigned char*>(g_Module.textStart);
    const unsigned char* const end = start + g_Module.textSize;
    const std::size_t patternSize = bytes.size();
    if (g_Module.textSize < patternSize) {
        return nullptr;
    }

    void* firstMatch = nullptr;
    int found = 0;
    const unsigned char* cursor = start;
    const unsigned char* const searchLimit = end - patternSize;
    while (cursor <= searchLimit) {
        const std::size_t remaining = static_cast<std::size_t>(searchLimit - cursor) + 1;
        const void* hit = std::memchr(cursor, anchorByte, remaining);
        if (hit == nullptr) {
            break;
        }
        const unsigned char* hitByte = static_cast<const unsigned char*>(hit);
        if (hitByte - start >= anchorIndex) {
            const unsigned char* candidate = hitByte - anchorIndex;
            if (candidate >= start && candidate + patternSize <= end) {
                bool ok = true;
                for (std::size_t i = 0; i < patternSize; ++i) {
                    if (bytes[i] >= 0 && candidate[i] != static_cast<unsigned char>(bytes[i])) {
                        ok = false;
                        break;
                    }
                }
                if (ok) {
                    ++found;
                    if (firstMatch == nullptr) {
                        firstMatch = const_cast<unsigned char*>(candidate);
                    }
                    if (found > 16) {
                        break;
                    }
                }
            }
        }
        cursor = hitByte + 1;
    }

    if (matchCount != nullptr) {
        *matchCount = found;
    }
    return firstMatch;
}

void* ResolveRel32(void* site, int relOffset, int instructionEnd) {
    if (site == nullptr || relOffset < 0 || instructionEnd < relOffset + 4) {
        return nullptr;
    }
    std::int32_t displacement = 0;
    if (!SafeReadBytes(static_cast<const unsigned char*>(site) + relOffset, &displacement, sizeof(displacement))) {
        return nullptr;
    }
    const std::uintptr_t target = reinterpret_cast<std::uintptr_t>(site) +
                                  static_cast<std::uintptr_t>(instructionEnd) +
                                  static_cast<std::intptr_t>(displacement);
    void* result = reinterpret_cast<void*>(target);
    return IsReadableMemory(result, 16) ? result : nullptr;
}

} // namespace aetherium::mc
