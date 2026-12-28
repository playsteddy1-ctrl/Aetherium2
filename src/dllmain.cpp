#include <windows.h>

#include "common.h"
#include "hooks.h"
#include "log.h"
#include "mc/modules/modules.h"

namespace {

DWORD WINAPI BootstrapThread(LPVOID /*unused*/) {
    // Give DllMain time to return so the loader lock is released before any
    // D3D12 / DXGI object is created on this thread.
    Sleep(50);

    const ULONGLONG tick = aetherium::g_InjectTickMs.load(std::memory_order_relaxed);
    aetherium::Log("Aetherium bootstrap started (pid=%lu, injectTick=%llu)",
                   GetCurrentProcessId(), static_cast<unsigned long long>(tick));

    aetherium::mc::RegisterBuiltinModules();

    if (!aetherium::hooks::Install()) {
        aetherium::Log("Hook installation failed - overlay inactive (see messages above).");
    }
    return 0;
}

} // namespace

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID /*reserved*/) {
    switch (reason) {
    case DLL_PROCESS_ATTACH: {
        aetherium::g_InjectTickMs.store(GetTickCount64(), std::memory_order_relaxed);
        DisableThreadLibraryCalls(hModule);
        if (HANDLE thread = CreateThread(nullptr, 0, &BootstrapThread, nullptr, 0, nullptr)) {
            CloseHandle(thread);
        }
        break;
    }
    case DLL_PROCESS_DETACH:
        // Process exit / forced unload: deliberately no heavy teardown inside
        // the loader lock. The DLL stays resident for the game's lifetime.
        break;
    default:
        break;
    }
    return TRUE;
}
