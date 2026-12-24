#include "log.h"

#include <windows.h>
#include <cstdarg>
#include <cstdio>
#include <mutex>
#include <string>

namespace aetherium {
namespace {

std::mutex g_LogMutex;
FILE* g_LogFile = nullptr;
bool g_LogOpenAttempted = false;

void OpenLogLocked() {
    if (g_LogOpenAttempted) {
        return;
    }
    g_LogOpenAttempted = true;

    wchar_t tempPath[MAX_PATH] = {};
    const DWORD length = GetTempPathW(MAX_PATH, tempPath);
    if (length == 0 || length >= MAX_PATH) {
        return;
    }

    std::wstring path(tempPath);
    path += L"Aetherium.log";
    // "w": keep only the current injection session in the log.
    if (_wfopen_s(&g_LogFile, path.c_str(), L"w") != 0) {
        g_LogFile = nullptr;
    }
}

} // namespace

void Log(const char* fmt, ...) {
    char message[1024] = {};
    va_list args;
    va_start(args, fmt);
    _vsnprintf_s(message, sizeof(message), _TRUNCATE, fmt, args);
    va_end(args);

    SYSTEMTIME now = {};
    GetLocalTime(&now);

    char line[1200] = {};
    _snprintf_s(line, sizeof(line), _TRUNCATE, "[Aetherium %02u:%02u:%02u.%03u] %s\n",
                now.wHour, now.wMinute, now.wSecond, now.wMilliseconds, message);

    OutputDebugStringA(line);

    std::lock_guard<std::mutex> lock(g_LogMutex);
    OpenLogLocked();
    if (g_LogFile != nullptr) {
        fputs(line, g_LogFile);
        fflush(g_LogFile);
    }
}

} // namespace aetherium
