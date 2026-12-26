#pragma once

#include <windows.h>

#include <cstddef>
#include <cstdint>
#include <string>

namespace aetherium::mc {

// Information about the loaded game executable (Minecraft.Windows.exe when
// present, otherwise the host process image).
struct ModuleInfo {
    HMODULE handle = nullptr;
    std::uintptr_t base = 0;
    std::size_t imageSize = 0;
    std::uintptr_t textStart = 0;
    std::size_t textSize = 0;
    std::string name;
    std::string version;
    int versionParts[4] = { 0, 0, 0, 0 };
    bool versionValid = false;
};

// Resolves the game module, its .text range and file version once. Safe to
// call repeatedly; returns false when no readable module could be found.
const ModuleInfo& GetModuleInfo();
bool InitModuleInfo();

// Fault-tolerant memory helpers. Every helper validates the address range and
// catches access violations with SEH, so a stale game pointer can never take
// the overlay down.
bool IsReadableMemory(const void* ptr, std::size_t size);
bool SafeReadBytes(const void* src, void* dst, std::size_t size);
void* SafeReadPointer(const void* src);
bool SafeReadU32(const void* src, std::uint32_t& out);
bool SafeReadU16(const void* src, std::uint16_t& out);
bool SafeReadI16(const void* src, std::int16_t& out);
bool SafeReadSize(const void* src, std::size_t& out);

template <typename T>
inline T ReadOr(const void* address, T fallback = T{}) {
    T value{};
    return SafeReadBytes(address, &value, sizeof(T)) ? value : fallback;
}

// Parses a hex byte pattern with '?' / '??' wildcards (for example
// "48 8B 05 ? ? ? ?") and scans the game module's .text section. If multiple
// locations match, the first one is returned and matchCount reports how many
// were seen (the caller logs ambiguity).
void* FindPattern(const char* pattern, int* matchCount = nullptr);

// Resolves a RIP-relative 32-bit displacement at `site + relOffset`. The
// instruction containing the displacement ends at `site + instructionEnd`.
void* ResolveRel32(void* site, int relOffset, int instructionEnd);

} // namespace aetherium::mc
