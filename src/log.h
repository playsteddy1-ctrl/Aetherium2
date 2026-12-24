#pragma once

namespace aetherium {

// Lightweight diagnostic logger. Mirrors to OutputDebugStringA and appends to
// %TEMP%\Aetherium.log so hook/overlay state can be inspected on systems
// without a debugger (for example Blockintosh / GPTK 4).
void Log(const char* fmt, ...);

} // namespace aetherium
