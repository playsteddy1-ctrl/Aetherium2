#include "hooks.h"

#include "common.h"
#include "input_hooks.h"
#include "log.h"
#include "mc/bedrock.h"
#include "overlay.h"
#include "sdk/block_outlines.h"
#include "sdk/crosshair.h"
#include "sdk/fullbright.h"
#include "sdk/fps_booster.h"

#include <MinHook.h>

#include <dxgi1_2.h>
#include <wrl/client.h>

#include <mutex>

namespace aetherium::hooks {
namespace {

using Microsoft::WRL::ComPtr;

using PresentFn = HRESULT(WINAPI*)(IDXGISwapChain*, UINT, UINT);
using Present1Fn = HRESULT(WINAPI*)(IDXGISwapChain1*, UINT, UINT, const DXGI_PRESENT_PARAMETERS*);
using ResizeBuffersFnLocal = HRESULT(WINAPI*)(IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT, UINT);
using ResizeBuffers1FnLocal = HRESULT(WINAPI*)(IDXGISwapChain3*, UINT, UINT, UINT, DXGI_FORMAT, UINT, const UINT*,
                                               IUnknown* const*);
using ExecuteCommandListsFn = void(WINAPI*)(ID3D12CommandQueue*, UINT, ID3D12CommandList* const*);

PresentFn oPresent = nullptr;
Present1Fn oPresent1 = nullptr;
ResizeBuffersFnLocal oResizeBuffers = nullptr;
ResizeBuffers1FnLocal oResizeBuffers1 = nullptr;
ExecuteCommandListsFn oExecuteCommandLists = nullptr;

std::mutex g_CaptureMutex;

// True from just before the overlay render until the real Present/Present1
// returns. If the real Present internally forwards to Present1 (or vice
// versa), the nested detour sees this flag and only forwards the call - the
// UI is never rendered twice for one present.
thread_local bool t_InPresentChain = false;

// Caller must hold g_CaptureMutex and have verified the queue is DIRECT.
// Keeps the first DIRECT queue per device. If a DIRECT queue belonging to a
// different device shows up (the game recreated its D3D12 device, e.g. during a
// display-mode change), the capture target switches to that newer device so the
// overlay can migrate to it. Old references are intentionally kept alive.
void CaptureDirectQueueLocked(ID3D12CommandQueue* queue) {
    if (g_GameQueue.load(std::memory_order_relaxed) == queue) {
        return;
    }
    const bool hadQueue = g_GameQueue.load(std::memory_order_relaxed) != nullptr;

    ComPtr<ID3D12Device> device;
    const HRESULT hr = queue->GetDevice(IID_PPV_ARGS(&device));
    if (FAILED(hr) || !device) {
        Log("ExecuteCommandLists: queue->GetDevice failed: 0x%08lX", hr);
        return;
    }

    if (hadQueue && g_GameDevice.load(std::memory_order_relaxed) == device.Get()) {
        // Another DIRECT queue on the device we already track: keep the first.
        return;
    }

    ID3D12Device* devicePtr = device.Detach(); // owns the reference from GetDevice
    queue->AddRef();
    g_GameDevice.store(devicePtr, std::memory_order_release);
    g_GameQueue.store(queue, std::memory_order_release); // owns the AddRef above
    if (hadQueue) {
        Log("Captured newer DIRECT graphics queue %p (new device %p)",
            static_cast<void*>(queue), static_cast<void*>(devicePtr));
    } else {
        Log("Captured DIRECT graphics queue %p (device %p)",
            static_cast<void*>(queue), static_cast<void*>(devicePtr));
    }
}

void WINAPI Hook_ExecuteCommandLists(ID3D12CommandQueue* pCommandQueue, UINT numCommandLists,
                                     ID3D12CommandList* const* ppCommandLists) {
    if (pCommandQueue != nullptr && g_GameQueue.load(std::memory_order_relaxed) != pCommandQueue) {
        // STRICT capture rule: inspect the queue type every time before capture
        // and accept D3D12_COMMAND_LIST_TYPE_DIRECT only. Copy, Compute, Video
        // and other queues are never captured.
        const D3D12_COMMAND_QUEUE_DESC desc = pCommandQueue->GetDesc();
        if (desc.Type == D3D12_COMMAND_LIST_TYPE_DIRECT) {
            std::lock_guard<std::mutex> lock(g_CaptureMutex);
            CaptureDirectQueueLocked(pCommandQueue);
        }
    }

    oExecuteCommandLists(pCommandQueue, numCommandLists, ppCommandLists);
}

HRESULT WINAPI Hook_Present(IDXGISwapChain* pSwapChain, UINT syncInterval, UINT flags) {
    if (pSwapChain != nullptr && !t_InPresentChain) {
        t_InPresentChain = true;

        // FPS limiter frame pacer: skip this present when over the target FPS.
        if (!sdk::FpsPacerShouldPresent()) {
            t_InPresentChain = false;
            return S_OK;
        }

        // Both Present and Present1 route into the single shared RenderOverlay.
        ComPtr<IDXGISwapChain3> swapChain3;
        if (SUCCEEDED(pSwapChain->QueryInterface(IID_PPV_ARGS(&swapChain3))) && swapChain3) {
            RenderOverlay(swapChain3.Get());
        }

        // VSync unlock: force SyncInterval = 0 when enabled.
        const unsigned int adjustedSync = sdk::AdjustSyncInterval(syncInterval);
        const HRESULT hr = oPresent(pSwapChain, adjustedSync, flags);
        t_InPresentChain = false;
        return hr;
    }
    return oPresent(pSwapChain, syncInterval, flags);
}

HRESULT WINAPI Hook_Present1(IDXGISwapChain1* pSwapChain, UINT syncInterval, UINT presentFlags,
                             const DXGI_PRESENT_PARAMETERS* pPresentParameters) {
    if (pSwapChain != nullptr && !t_InPresentChain) {
        t_InPresentChain = true;

        // FPS limiter frame pacer: skip this present when over the target FPS.
        if (!sdk::FpsPacerShouldPresent()) {
            t_InPresentChain = false;
            return S_OK;
        }

        // Same shared render path as Present above.
        ComPtr<IDXGISwapChain3> swapChain3;
        if (SUCCEEDED(pSwapChain->QueryInterface(IID_PPV_ARGS(&swapChain3))) && swapChain3) {
            RenderOverlay(swapChain3.Get());
        }

        // VSync unlock: force SyncInterval = 0 when enabled.
        const unsigned int adjustedSync = sdk::AdjustSyncInterval(syncInterval);
        const HRESULT hr = oPresent1(pSwapChain, adjustedSync, presentFlags, pPresentParameters);
        t_InPresentChain = false;
        return hr;
    }
    return oPresent1(pSwapChain, syncInterval, presentFlags, pPresentParameters);
}

HRESULT WINAPI Hook_ResizeBuffers(IDXGISwapChain* pSwapChain, UINT bufferCount, UINT width, UINT height,
                                  DXGI_FORMAT newFormat, UINT swapChainFlags) {
    if (pSwapChain != nullptr && IsOverlaySwapChain(pSwapChain)) {
        return HandleResizeBuffers(pSwapChain, bufferCount, width, height, newFormat, swapChainFlags, oResizeBuffers);
    }
    return oResizeBuffers(pSwapChain, bufferCount, width, height, newFormat, swapChainFlags);
}

HRESULT WINAPI Hook_ResizeBuffers1(IDXGISwapChain3* pSwapChain, UINT bufferCount, UINT width, UINT height,
                                   DXGI_FORMAT newFormat, UINT swapChainFlags, const UINT* creationNodeMask,
                                   IUnknown* const* presentQueue) {
    if (pSwapChain != nullptr && IsOverlaySwapChain(pSwapChain)) {
        return HandleResizeBuffers1(pSwapChain, bufferCount, width, height, newFormat, swapChainFlags, creationNodeMask,
                                    presentQueue, oResizeBuffers1);
    }
    return oResizeBuffers1(pSwapChain, bufferCount, width, height, newFormat, swapChainFlags, creationNodeMask,
                           presentQueue);
}

// ---------------------------------------------------------------------------
// Vtable bootstrap
// ---------------------------------------------------------------------------

constexpr wchar_t kDummyClassName[] = L"AetheriumBootstrapWindow";

LRESULT CALLBACK DummyWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

bool CreateDummyObjects(HWND hwnd, ComPtr<ID3D12Device>& device, ComPtr<ID3D12CommandQueue>& queue,
                        ComPtr<IDXGISwapChain1>& swapChain1) {
    ComPtr<IDXGIFactory4> factory;
    HRESULT hr = CreateDXGIFactory1(IID_PPV_ARGS(&factory));
    if (FAILED(hr) || !factory) {
        Log("CreateDXGIFactory1(dummy) failed: 0x%08lX", hr);
        return false;
    }

    hr = D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device));
    if (FAILED(hr) || !device) {
        Log("D3D12CreateDevice(dummy) failed: 0x%08lX", hr);
        return false;
    }

    D3D12_COMMAND_QUEUE_DESC queueDesc = {};
    queueDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    queueDesc.Priority = D3D12_COMMAND_QUEUE_PRIORITY_NORMAL;
    queueDesc.Flags = D3D12_COMMAND_QUEUE_FLAG_NONE;
    hr = device->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&queue));
    if (FAILED(hr) || !queue) {
        Log("CreateCommandQueue(dummy) failed: 0x%08lX", hr);
        return false;
    }

    // Flip-model swap chain first (what modern RenderDragon-style renderers use).
    DXGI_SWAP_CHAIN_DESC1 swapDesc = {};
    swapDesc.Width = 8;
    swapDesc.Height = 8;
    swapDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    swapDesc.SampleDesc.Count = 1;
    swapDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    swapDesc.BufferCount = 2;
    swapDesc.Scaling = DXGI_SCALING_STRETCH;
    swapDesc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    swapDesc.AlphaMode = DXGI_ALPHA_MODE_UNSPECIFIED;

    hr = factory->CreateSwapChainForHwnd(queue.Get(), hwnd, &swapDesc, nullptr, nullptr, &swapChain1);
    if (FAILED(hr) || !swapChain1) {
        Log("CreateSwapChainForHwnd(FLIP_DISCARD dummy) failed: 0x%08lX; trying legacy blt model", hr);

        DXGI_SWAP_CHAIN_DESC legacyDesc = {};
        legacyDesc.BufferDesc.Width = 8;
        legacyDesc.BufferDesc.Height = 8;
        legacyDesc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        legacyDesc.SampleDesc.Count = 1;
        legacyDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        legacyDesc.BufferCount = 2;
        legacyDesc.OutputWindow = hwnd;
        legacyDesc.Windowed = TRUE;
        legacyDesc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

        ComPtr<IDXGISwapChain> baseSwapChain;
        hr = factory->CreateSwapChain(queue.Get(), &legacyDesc, &baseSwapChain);
        if (FAILED(hr) || !baseSwapChain) {
            Log("CreateSwapChain(legacy dummy) failed: 0x%08lX", hr);
            return false;
        }
        swapChain1.Reset();
        hr = baseSwapChain.As(&swapChain1);
        if (FAILED(hr) || !swapChain1) {
            Log("QI IDXGISwapChain1(dummy) failed: 0x%08lX", hr);
            return false;
        }
    }

    return true;
}

} // namespace

bool Install() {
    WNDCLASSEXW windowClass = {};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.lpfnWndProc = &DummyWndProc;
    windowClass.hInstance = GetModuleHandleW(nullptr);
    windowClass.lpszClassName = kDummyClassName;

    const ATOM classAtom = RegisterClassExW(&windowClass);
    if (classAtom == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        Log("RegisterClassExW(dummy) failed: %lu", GetLastError());
        return false;
    }

    HWND dummyHwnd = CreateWindowExW(0, kDummyClassName, L"", WS_OVERLAPPEDWINDOW, 0, 0, 64, 64,
                                     nullptr, nullptr, windowClass.hInstance, nullptr);
    if (dummyHwnd == nullptr) {
        Log("CreateWindowExW(dummy) failed: %lu", GetLastError());
        if (classAtom != 0) {
            UnregisterClassW(kDummyClassName, windowClass.hInstance);
        }
        return false;
    }

    ComPtr<ID3D12Device> dummyDevice;
    ComPtr<ID3D12CommandQueue> dummyQueue;
    ComPtr<IDXGISwapChain1> dummySwapChain;
    bool installed = false;

    do {
        if (!CreateDummyObjects(dummyHwnd, dummyDevice, dummyQueue, dummySwapChain)) {
            break;
        }

        void** swapChainVTable = *reinterpret_cast<void***>(dummySwapChain.Get());
        void** queueVTable = *reinterpret_cast<void***>(dummyQueue.Get());
        if (swapChainVTable == nullptr || queueVTable == nullptr) {
            Log("Failed to read dummy vtables");
            break;
        }

        MH_STATUS status = MH_Initialize();
        if (status != MH_OK && status != MH_ERROR_ALREADY_INITIALIZED) {
            Log("MH_Initialize failed: %d", static_cast<int>(status));
            break;
        }

        auto createHook = [](void* target, void* detour, void** original, const char* name) -> bool {
            const MH_STATUS result = MH_CreateHook(target, detour, original);
            if (result != MH_OK) {
                Log("MH_CreateHook(%s @ %p) failed: %d", name, target, static_cast<int>(result));
                return false;
            }
            Log("Hook queued: %s (target=%p, trampoline=%p)", name, target, *original);
            return true;
        };

        if (!createHook(swapChainVTable[kPresentVTableIndex], reinterpret_cast<void*>(&Hook_Present),
                        reinterpret_cast<void**>(&oPresent), "IDXGISwapChain::Present")) {
            break;
        }
        if (!createHook(swapChainVTable[kPresent1VTableIndex], reinterpret_cast<void*>(&Hook_Present1),
                        reinterpret_cast<void**>(&oPresent1), "IDXGISwapChain1::Present1")) {
            break;
        }
        if (!createHook(swapChainVTable[kResizeBuffersVTableIndex], reinterpret_cast<void*>(&Hook_ResizeBuffers),
                        reinterpret_cast<void**>(&oResizeBuffers), "IDXGISwapChain::ResizeBuffers")) {
            break;
        }
        if (!createHook(swapChainVTable[kResizeBuffers1VTableIndex], reinterpret_cast<void*>(&Hook_ResizeBuffers1),
                        reinterpret_cast<void**>(&oResizeBuffers1), "IDXGISwapChain3::ResizeBuffers1")) {
            break;
        }
        if (!createHook(queueVTable[kExecuteCommandListsVTableIndex],
                        reinterpret_cast<void*>(&Hook_ExecuteCommandLists),
                        reinterpret_cast<void**>(&oExecuteCommandLists),
                        "ID3D12CommandQueue::ExecuteCommandLists")) {
            break;
        }

        // Queue the Win32 input polling hooks before enabling everything.
        // Failure to hook one of these is non-fatal: message swallowing in
        // input.cpp still blocks input delivered through the window procedure.
        input::InstallInputHooks();

        // Queue Bedrock game hooks (ScreenView::setupAndRender /
        // ClientInstance::update) before enabling all hooks so the live
        // ClientInstance can be captured for the SDK/Armour HUD reads.
        mc::InstallGameHooks();

        // Queue the 26.71 selection-box hooks for Block Outlines (both
        // entry detours and the two tessellator color mid-hooks).
        sdk::InstallBlockOutlinesHooks();

        // Queue the 26.71 Options::GetGamma detour for Fullbright.
        sdk::InstallFullbrightHooks();

        // Queue the 26.71 CursorRenderer::Render detour for Custom Crosshair.
        sdk::InstallCrosshairHooks();

        // Queue the unique, version-checked 26.71 DataDrivenRenderer::render
        // detour before enabling the hook set. Failure leaves rendering intact.
        sdk::InstallFpsBoostRenderHooks();

        status = MH_EnableHook(MH_ALL_HOOKS);
        if (status != MH_OK) {
            Log("MH_EnableHook(MH_ALL_HOOKS) failed: %d", static_cast<int>(status));
            break;
        }
        installed = true;
    } while (false);

    // The hooks reference the shared vtable entries, not these throwaway
    // objects, so the bootstrap device/queue/swap chain can be released now.
    dummySwapChain.Reset();
    dummyQueue.Reset();
    dummyDevice.Reset();
    if (dummyHwnd != nullptr) {
        DestroyWindow(dummyHwnd);
    }
    if (classAtom != 0) {
        UnregisterClassW(kDummyClassName, windowClass.hInstance);
    }

    if (installed) {
        Log("Present, Present1, ResizeBuffers, ResizeBuffers1, ExecuteCommandLists and input-blocking hooks are active");
    }
    return installed;
}

} // namespace aetherium::hooks
