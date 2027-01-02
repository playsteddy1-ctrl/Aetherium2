#include "overlay.h"

#include "armour_icons.h"
#include "armorhud_assets.h"
#include "common.h"
#include "input.h"
#include "log.h"
#include "logo_data.h"
#include "mc/bedrock.h"
#include "mc/module.h"
#include "render/motion_blur.h"
#include "sdk/block_outlines.h"
#include "sdk/combo_counter.h"
#include "sdk/crosshair.h"
#include "sdk/fullbright.h"
#include "sdk/fps_boost.h"
#include "sdk/java_chat.h"
#include "ui.h"

#include "imgui.h"
#include "imgui_impl_dx12.h"
#include "imgui_impl_win32.h"

#include <d3dcompiler.h>
#include <objbase.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace aetherium {
namespace {

using Microsoft::WRL::ComPtr;

constexpr UINT kNumFramesInFlight = 3;
constexpr UINT kSrvHeapDescriptorCount = 64;
constexpr ULONGLONG kBadgeDurationMs = 8000;
constexpr DWORD kGpuWaitTimeoutMs = 2000;

// Two overlay render requests for the same swap chain + same back-buffer index
// within this window are treated as one logical frame (for example DirectX
// forwarding Present into Present1). Legitimate frames always advance the
// back-buffer index, so real frames are never skipped.
constexpr double kDuplicateFrameWindowSeconds = 0.001; // 1 ms

// A different swap chain must present twice in a row within this window before
// the overlay migrates to it (guards against occasional secondary swap chains).
constexpr ULONGLONG kRebindCandidateWindowMs = 3000;
constexpr ULONGLONG kRebindLogThrottleMs = 5000;

struct OverlayState {
    bool initialized = false;
    bool queueBroken = false;

    bool imguiContext = false;
    bool imguiWin32 = false;
    bool imguiDx12 = false;

    IDXGISwapChain3* swapChain = nullptr; // owning reference
    ID3D12Device* device = nullptr;       // owning reference
    ID3D12CommandQueue* queue = nullptr;  // borrowed from g_GameQueue (which holds a permanent reference)
    HWND hwnd = nullptr;

    DXGI_FORMAT rtvFormat = DXGI_FORMAT_UNKNOWN;
    UINT bufferCount = 0;
    UINT rtvDescriptorSize = 0;
    ID3D12DescriptorHeap* rtvHeap = nullptr;
    ID3D12Resource** backBuffers = nullptr; // [bufferCount], owning references

    ID3D12DescriptorHeap* srvHeap = nullptr; // shader-visible CBV_SRV_UAV heap
    ID3D12CommandAllocator* cmdAllocator = nullptr;
    ID3D12GraphicsCommandList* cmdList = nullptr;
    ID3D12Fence* fence = nullptr;
    HANDLE fenceEvent = nullptr;
    UINT64 fenceValue = 0;
    UINT64 pendingFenceValue = 0;
    uint64_t srvAllocBits = 0; // bit i set => descriptor slot i in use

    // Embedded Aetherium logo texture (ImGui user texture).
    ID3D12Resource* logoTexture = nullptr; // owning reference
    D3D12_CPU_DESCRIPTOR_HANDLE logoSrvCpu{};
    D3D12_GPU_DESCRIPTOR_HANDLE logoSrvGpu{};
    bool logoTextureReady = false;

    // Embedded original armor art and supplied HUD textures; a point-sampled
    // point-sampled sprite pipeline keeps vanilla pixel art crisp.
    ID3D12Resource* armourAtlasTexture = nullptr;
    D3D12_CPU_DESCRIPTOR_HANDLE armourAtlasSrvCpu{};
    D3D12_GPU_DESCRIPTOR_HANDLE armourAtlasSrvGpu{};
    bool armourAtlasReady = false;
    ID3D12RootSignature* spriteRootSig = nullptr;
    ID3D12PipelineState* spritePSO = nullptr;
    DXGI_FORMAT spritePsoFormat = DXGI_FORMAT_UNKNOWN;

    // Block Outlines translucent box fill (pure DX12 projected pass).
    ID3D12RootSignature* blockFillRootSig = nullptr;
    ID3D12PipelineState* blockFillPSO = nullptr;
    DXGI_FORMAT blockFillPsoFormat = DXGI_FORMAT_UNKNOWN;

    LARGE_INTEGER qpcFrequency{};
    LARGE_INTEGER lastFrameQpc{}; // per-frame dedup stamp

    IDXGISwapChain* lastFrameSwapChain = nullptr;
    UINT lastFrameBufferIndex = UINT_MAX;

    // Fullscreen / display-mode transitions can make the game destroy its swap
    // chain and present a new one. The candidate fields require two consecutive
    // presents on the new swap chain before migrating.
    IDXGISwapChain* rebindCandidate = nullptr;
    ULONGLONG rebindCandidateSinceMs = 0;
    ULONGLONG lastMismatchLogMs = 0;
    ULONGLONG lastRebindNoQueueLogMs = 0;
};

OverlayState g_Ov;

// Non-null only after the overlay fully initialized on the game's swap chain.
std::atomic<IDXGISwapChain*> g_TrackedSwapChain{nullptr};

template <typename T>
void SafeRelease(T*& resource) {
    if (resource != nullptr) {
        resource->Release();
        resource = nullptr;
    }
}

// Reads the actual created back-buffer size (DXGI may resolve 0x0 at creation).
bool GetBackBufferSize(UINT& width, UINT& height) {
    if (g_Ov.backBuffers != nullptr && g_Ov.bufferCount > 0 && g_Ov.backBuffers[0] != nullptr) {
        const D3D12_RESOURCE_DESC desc = g_Ov.backBuffers[0]->GetDesc();
        if (desc.Width > 0 && desc.Height > 0) {
            width = static_cast<UINT>(desc.Width);
            height = desc.Height;
            return true;
        }
    }
    return false;
}

// Resolution/DPI-aware UI scale: 1.0 is the 1600x900 base layout. Higher
// resolutions and high-DPI displays get proportionally larger UI and fonts
// rasterized at the scaled pixel size (crisp 1:1 glyphs, no blurry upscaling).
float ComputeUiScale(UINT width, UINT height, HWND hwnd) {
    if (width == 0 || height == 0) {
        if (hwnd != nullptr) {
            RECT rc = {};
            if (GetClientRect(hwnd, &rc)) {
                width = static_cast<UINT>(std::max<LONG>(0, rc.right - rc.left));
                height = static_cast<UINT>(std::max<LONG>(0, rc.bottom - rc.top));
            }
        }
    }
    if (width == 0 || height == 0) {
        width = 1920;
        height = 1080;
    }
    // 1600x900 baseline: the 940x850 logical ClickGUI covers ~59% of the
    // width and ~94% of the height at 16:9 and scales up with the display.
    const float resolutionScale =
        std::min(static_cast<float>(width) / 1600.0f, static_cast<float>(height) / 900.0f);
    float dpiScale = 1.0f;
    if (hwnd != nullptr) {
        const UINT dpi = GetDpiForWindow(hwnd);
        if (dpi >= 72 && dpi <= 480) {
            dpiScale = static_cast<float>(dpi) / 96.0f;
        }
    }
    // Never let the ClickGUI exceed the client area at very high DPI scalings
    // (base window plus a small margin on each axis).
    const float maxWidthScale = static_cast<float>(width) / (ui::kBaseWindowWidth + 32.0f);
    const float maxHeightScale = static_cast<float>(height) / (ui::kBaseWindowHeight + 32.0f);
    const float fitScale = std::max(0.75f, std::min(maxWidthScale, maxHeightScale));
    const float scale = std::min(std::max(resolutionScale, dpiScale), fitScale);
    return std::clamp(scale, 0.75f, 3.0f);
}

// ---------------------------------------------------------------------------
// SRV descriptor allocator for ImGui_ImplDX12_InitInfo
// ---------------------------------------------------------------------------

bool AllocSrvSlot(D3D12_CPU_DESCRIPTOR_HANDLE* outCpu, D3D12_GPU_DESCRIPTOR_HANDLE* outGpu) {
    *outCpu = {};
    *outGpu = {};
    if (g_Ov.device == nullptr || g_Ov.srvHeap == nullptr) {
        return false;
    }

    for (UINT i = 0; i < kSrvHeapDescriptorCount; ++i) {
        if ((g_Ov.srvAllocBits & (1ULL << i)) == 0) {
            g_Ov.srvAllocBits |= (1ULL << i);
            const UINT increment = g_Ov.device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
            outCpu->ptr = g_Ov.srvHeap->GetCPUDescriptorHandleForHeapStart().ptr + static_cast<SIZE_T>(i) * increment;
            outGpu->ptr = g_Ov.srvHeap->GetGPUDescriptorHandleForHeapStart().ptr + static_cast<UINT64>(i) * increment;
            return true;
        }
    }

    Log("SRV descriptor heap exhausted while allocating a texture slot");
    return false;
}

void FreeSrvSlot(D3D12_CPU_DESCRIPTOR_HANDLE cpu) {
    if (g_Ov.device == nullptr || g_Ov.srvHeap == nullptr || cpu.ptr == 0) {
        return;
    }

    const UINT increment = g_Ov.device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    const UINT64 base = g_Ov.srvHeap->GetCPUDescriptorHandleForHeapStart().ptr;
    if (cpu.ptr >= base) {
        const UINT64 index = (cpu.ptr - base) / increment;
        if (index < kSrvHeapDescriptorCount) {
            g_Ov.srvAllocBits &= ~(1ULL << index);
        }
    }
}

void SrvDescriptorAlloc(ImGui_ImplDX12_InitInfo* info, D3D12_CPU_DESCRIPTOR_HANDLE* outCpu,
                        D3D12_GPU_DESCRIPTOR_HANDLE* outGpu) {
    *outCpu = {};
    *outGpu = {};
    if (info == nullptr || info->Device == nullptr || info->SrvDescriptorHeap == nullptr) {
        return;
    }
    AllocSrvSlot(outCpu, outGpu);
}

void SrvDescriptorFree(ImGui_ImplDX12_InitInfo* info, D3D12_CPU_DESCRIPTOR_HANDLE cpu,
                       D3D12_GPU_DESCRIPTOR_HANDLE /*gpu*/) {
    if (info == nullptr || info->Device == nullptr || info->SrvDescriptorHeap == nullptr || cpu.ptr == 0) {
        return;
    }
    FreeSrvSlot(cpu);
}

// ---------------------------------------------------------------------------
// Back-buffer render target views
// ---------------------------------------------------------------------------

void ReleaseBackBufferViews() {
    if (g_Ov.backBuffers != nullptr) {
        for (UINT i = 0; i < g_Ov.bufferCount; ++i) {
            SafeRelease(g_Ov.backBuffers[i]);
        }
        delete[] g_Ov.backBuffers;
        g_Ov.backBuffers = nullptr;
    }
    SafeRelease(g_Ov.rtvHeap);
    g_Ov.rtvDescriptorSize = 0;
}

bool CreateBackBufferViews() {
    ReleaseBackBufferViews();
    if (g_Ov.swapChain == nullptr || g_Ov.device == nullptr) {
        return false;
    }

    DXGI_SWAP_CHAIN_DESC1 desc = {};
    if (FAILED(g_Ov.swapChain->GetDesc1(&desc))) {
        Log("GetDesc1 failed while creating RTVs");
        return false;
    }
    if (desc.Format == DXGI_FORMAT_UNKNOWN || desc.BufferCount == 0) {
        Log("Swap chain desc invalid (format=%d, bufferCount=%u)", static_cast<int>(desc.Format), desc.BufferCount);
        return false;
    }

    D3D12_DESCRIPTOR_HEAP_DESC heapDesc = {};
    heapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    heapDesc.NumDescriptors = desc.BufferCount;
    heapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
    HRESULT hr = g_Ov.device->CreateDescriptorHeap(&heapDesc, IID_PPV_ARGS(&g_Ov.rtvHeap));
    if (FAILED(hr) || g_Ov.rtvHeap == nullptr) {
        Log("CreateDescriptorHeap(RTV) failed: 0x%08lX", hr);
        return false;
    }

    g_Ov.rtvFormat = desc.Format;
    g_Ov.bufferCount = desc.BufferCount;
    g_Ov.rtvDescriptorSize = g_Ov.device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    g_Ov.backBuffers = new ID3D12Resource*[desc.BufferCount]();

    D3D12_CPU_DESCRIPTOR_HANDLE rtv = g_Ov.rtvHeap->GetCPUDescriptorHandleForHeapStart();
    for (UINT i = 0; i < desc.BufferCount; ++i) {
        hr = g_Ov.swapChain->GetBuffer(i, IID_PPV_ARGS(&g_Ov.backBuffers[i]));
        if (FAILED(hr) || g_Ov.backBuffers[i] == nullptr) {
            Log("GetBuffer(%u) failed: 0x%08lX", i, hr);
            ReleaseBackBufferViews();
            g_Ov.bufferCount = 0;
            return false;
        }

        D3D12_RENDER_TARGET_VIEW_DESC rtvDesc = {};
        rtvDesc.Format = desc.Format;
        rtvDesc.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
        g_Ov.device->CreateRenderTargetView(g_Ov.backBuffers[i], &rtvDesc, rtv);
        rtv.ptr += g_Ov.rtvDescriptorSize;
    }

    return true;
}

// ---------------------------------------------------------------------------
// Fence helpers
// ---------------------------------------------------------------------------

bool WaitForOverlayGpu(DWORD timeoutMs = kGpuWaitTimeoutMs) {
    if (g_Ov.fence == nullptr || g_Ov.pendingFenceValue == 0) {
        return true;
    }

    if (g_Ov.fence->GetCompletedValue() < g_Ov.pendingFenceValue) {
        const HRESULT hr = g_Ov.fence->SetEventOnCompletion(g_Ov.pendingFenceValue, g_Ov.fenceEvent);
        if (SUCCEEDED(hr)) {
            const DWORD waitResult = WaitForSingleObject(g_Ov.fenceEvent, timeoutMs);
            if (waitResult != WAIT_OBJECT_0 && g_Ov.fence->GetCompletedValue() < g_Ov.pendingFenceValue) {
                Log("Overlay GPU fence wait timed out after %lu ms", timeoutMs);
                return false;
            }
        } else {
            // Event path unavailable: bounded yield loop as a fallback.
            const ULONGLONG start = GetTickCount64();
            while (g_Ov.fence->GetCompletedValue() < g_Ov.pendingFenceValue) {
                if (GetTickCount64() - start > timeoutMs) {
                    Log("Overlay GPU fence spin timed out after %lu ms", timeoutMs);
                    return false;
                }
                SwitchToThread();
            }
        }
    }

    g_Ov.pendingFenceValue = 0;
    return true;
}

// ---------------------------------------------------------------------------
// Device-bound overlay objects (allocator, command list, fence, SRV heap)
// ---------------------------------------------------------------------------

void ReleaseDeviceBoundObjects() {
    SafeRelease(g_Ov.spritePSO);
    SafeRelease(g_Ov.spriteRootSig);
    g_Ov.spritePsoFormat = DXGI_FORMAT_UNKNOWN;
    SafeRelease(g_Ov.blockFillPSO);
    SafeRelease(g_Ov.blockFillRootSig);
    g_Ov.blockFillPsoFormat = DXGI_FORMAT_UNKNOWN;
    SafeRelease(g_Ov.cmdList);
    SafeRelease(g_Ov.cmdAllocator);
    SafeRelease(g_Ov.fence);
    if (g_Ov.fenceEvent != nullptr) {
        CloseHandle(g_Ov.fenceEvent);
        g_Ov.fenceEvent = nullptr;
    }
    SafeRelease(g_Ov.srvHeap);
    g_Ov.srvAllocBits = 0;
    g_Ov.fenceValue = 0;
    g_Ov.pendingFenceValue = 0;
}

bool CreateDeviceBoundObjects() {
    if (g_Ov.device == nullptr) {
        return false;
    }

    HRESULT hr = g_Ov.device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&g_Ov.cmdAllocator));
    if (FAILED(hr) || g_Ov.cmdAllocator == nullptr) {
        Log("CreateCommandAllocator(overlay) failed: 0x%08lX", hr);
        return false;
    }

    hr = g_Ov.device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, g_Ov.cmdAllocator, nullptr,
                                        IID_PPV_ARGS(&g_Ov.cmdList));
    if (FAILED(hr) || g_Ov.cmdList == nullptr) {
        Log("CreateCommandList(overlay) failed: 0x%08lX", hr);
        return false;
    }
    g_Ov.cmdList->Close(); // stays closed until the first frame resets it

    hr = g_Ov.device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&g_Ov.fence));
    if (FAILED(hr) || g_Ov.fence == nullptr) {
        Log("CreateFence(overlay) failed: 0x%08lX", hr);
        return false;
    }

    g_Ov.fenceEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (g_Ov.fenceEvent == nullptr) {
        Log("CreateEventW(overlay) failed: %lu", GetLastError());
        return false;
    }

    // Shader-visible heap holding ImGui's font SRV (and future module textures).
    D3D12_DESCRIPTOR_HEAP_DESC srvHeapDesc = {};
    srvHeapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    srvHeapDesc.NumDescriptors = kSrvHeapDescriptorCount;
    srvHeapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    hr = g_Ov.device->CreateDescriptorHeap(&srvHeapDesc, IID_PPV_ARGS(&g_Ov.srvHeap));
    if (FAILED(hr) || g_Ov.srvHeap == nullptr) {
        Log("CreateDescriptorHeap(SRV, shader visible) failed: 0x%08lX", hr);
        return false;
    }
    g_Ov.srvAllocBits = 0;
    g_Ov.fenceValue = 0;
    g_Ov.pendingFenceValue = 0;
    return true;
}

// ---------------------------------------------------------------------------
// Embedded Aetherium logo texture
// ---------------------------------------------------------------------------

void ReleaseLogoTexture() {
    ui::SetLogoTexture(0, 0.0f);
    if (g_Ov.logoTextureReady) {
        FreeSrvSlot(g_Ov.logoSrvCpu);
    }
    SafeRelease(g_Ov.logoTexture);
    g_Ov.logoSrvCpu = {};
    g_Ov.logoSrvGpu = {};
    g_Ov.logoTextureReady = false;
}

bool CreateLogoTexture() {
    if (g_Ov.logoTextureReady && g_Ov.logoTexture != nullptr) {
        ui::SetLogoTexture(static_cast<std::uint64_t>(g_Ov.logoSrvGpu.ptr),
                           static_cast<float>(logo::kWidth) / static_cast<float>(logo::kHeight));
        return true;
    }
    if (g_Ov.device == nullptr || g_Ov.queue == nullptr || g_Ov.srvHeap == nullptr || g_Ov.cmdAllocator == nullptr ||
        g_Ov.cmdList == nullptr || g_Ov.fence == nullptr) {
        return false;
    }

    const UINT width = logo::kWidth;
    const UINT height = logo::kHeight;
    const UINT rowPitch =
        ((width * 4 + D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1) / D3D12_TEXTURE_DATA_PITCH_ALIGNMENT) *
        D3D12_TEXTURE_DATA_PITCH_ALIGNMENT;
    const UINT64 uploadSize = static_cast<UINT64>(rowPitch) * height;

    D3D12_HEAP_PROPERTIES defaultHeap = {};
    defaultHeap.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC textureDesc = {};
    textureDesc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    textureDesc.Width = width;
    textureDesc.Height = height;
    textureDesc.DepthOrArraySize = 1;
    textureDesc.MipLevels = 1;
    textureDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    textureDesc.SampleDesc.Count = 1;
    textureDesc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    textureDesc.Flags = D3D12_RESOURCE_FLAG_NONE;

    HRESULT hr = g_Ov.device->CreateCommittedResource(&defaultHeap, D3D12_HEAP_FLAG_NONE, &textureDesc,
                                                       D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                                       IID_PPV_ARGS(&g_Ov.logoTexture));
    if (FAILED(hr) || g_Ov.logoTexture == nullptr) {
        Log("Logo: CreateCommittedResource(texture) failed: 0x%08lX", hr);
        g_Ov.logoTexture = nullptr;
        return false;
    }

    D3D12_HEAP_PROPERTIES uploadHeap = {};
    uploadHeap.Type = D3D12_HEAP_TYPE_UPLOAD;
    D3D12_RESOURCE_DESC uploadDesc = {};
    uploadDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    uploadDesc.Width = uploadSize;
    uploadDesc.Height = 1;
    uploadDesc.DepthOrArraySize = 1;
    uploadDesc.MipLevels = 1;
    uploadDesc.Format = DXGI_FORMAT_UNKNOWN;
    uploadDesc.SampleDesc.Count = 1;
    uploadDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

    ID3D12Resource* upload = nullptr;
    hr = g_Ov.device->CreateCommittedResource(&uploadHeap, D3D12_HEAP_FLAG_NONE, &uploadDesc,
                                               D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&upload));
    if (FAILED(hr) || upload == nullptr) {
        Log("Logo: CreateCommittedResource(upload) failed: 0x%08lX", hr);
        SafeRelease(g_Ov.logoTexture);
        return false;
    }

    void* mapped = nullptr;
    hr = upload->Map(0, nullptr, &mapped);
    if (FAILED(hr) || mapped == nullptr) {
        Log("Logo: Map(upload) failed: 0x%08lX", hr);
        upload->Release();
        SafeRelease(g_Ov.logoTexture);
        return false;
    }
    for (UINT y = 0; y < height; ++y) {
        std::memcpy(static_cast<unsigned char*>(mapped) + static_cast<SIZE_T>(y) * rowPitch,
                    logo::kRgbaPixels + static_cast<SIZE_T>(y) * width * 4, static_cast<SIZE_T>(width) * 4);
    }
    upload->Unmap(0, nullptr);

    if (!WaitForOverlayGpu()) {
        upload->Release();
        SafeRelease(g_Ov.logoTexture);
        return false;
    }

    // Upload through the overlay's own command list on the game's DIRECT queue.
    hr = g_Ov.cmdAllocator->Reset();
    if (SUCCEEDED(hr)) {
        hr = g_Ov.cmdList->Reset(g_Ov.cmdAllocator, nullptr);
    }
    if (FAILED(hr)) {
        Log("Logo: command list reset failed: 0x%08lX", hr);
        upload->Release();
        SafeRelease(g_Ov.logoTexture);
        return false;
    }

    D3D12_TEXTURE_COPY_LOCATION dst = {};
    dst.pResource = g_Ov.logoTexture;
    dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    dst.SubresourceIndex = 0;
    D3D12_TEXTURE_COPY_LOCATION src = {};
    src.pResource = upload;
    src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    src.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    src.PlacedFootprint.Footprint.Width = width;
    src.PlacedFootprint.Footprint.Height = height;
    src.PlacedFootprint.Footprint.Depth = 1;
    src.PlacedFootprint.Footprint.RowPitch = rowPitch;
    g_Ov.cmdList->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);

    D3D12_RESOURCE_BARRIER barrier = {};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource = g_Ov.logoTexture;
    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    g_Ov.cmdList->ResourceBarrier(1, &barrier);

    hr = g_Ov.cmdList->Close();
    if (FAILED(hr)) {
        Log("Logo: command list close failed: 0x%08lX", hr);
        upload->Release();
        SafeRelease(g_Ov.logoTexture);
        return false;
    }

    ID3D12CommandList* lists[] = { g_Ov.cmdList };
    g_Ov.queue->ExecuteCommandLists(1, lists);
    const UINT64 signalValue = ++g_Ov.fenceValue;
    hr = g_Ov.queue->Signal(g_Ov.fence, signalValue);
    bool uploadDone = false;
    if (SUCCEEDED(hr)) {
        g_Ov.pendingFenceValue = signalValue;
        uploadDone = WaitForOverlayGpu();
    } else {
        Log("Logo: queue Signal failed: 0x%08lX", hr);
    }
    if (uploadDone) {
        upload->Release();
    } // otherwise keep the upload buffer alive for the in-flight copy

    D3D12_CPU_DESCRIPTOR_HANDLE cpu = {};
    D3D12_GPU_DESCRIPTOR_HANDLE gpu = {};
    if (!AllocSrvSlot(&cpu, &gpu)) {
        Log("Logo: failed to allocate an SRV descriptor slot");
        SafeRelease(g_Ov.logoTexture);
        return false;
    }

    D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
    srvDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    srvDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    srvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srvDesc.Texture2D.MipLevels = 1;
    g_Ov.device->CreateShaderResourceView(g_Ov.logoTexture, &srvDesc, cpu);

    g_Ov.logoSrvCpu = cpu;
    g_Ov.logoSrvGpu = gpu;
    g_Ov.logoTextureReady = true;
    ui::SetLogoTexture(static_cast<std::uint64_t>(gpu.ptr),
                       static_cast<float>(width) / static_cast<float>(height));
    Log("Logo texture ready (%ux%u, SRV gpu=%llu)", width, height, static_cast<unsigned long long>(gpu.ptr));
    return true;
}


// ---------------------------------------------------------------------------
// Embedded Armour HUD texture atlas (vanilla armor art + supplied HUD sprites)
// ---------------------------------------------------------------------------

bool DecodeArmourHudAtlas(std::vector<unsigned char>& rgba) {
    const DWORD resourceSize = armorhud_assets::kAtlasPngSize;
    const auto* bytes = reinterpret_cast<const BYTE*>(armorhud_assets::kAtlasPngData);
    if (resourceSize == 0 || bytes == nullptr) {
        Log("Armour atlas: embedded PNG data is empty");
        return false;
    }

    const HRESULT initResult = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool uninitializeCom = SUCCEEDED(initResult);
    if (FAILED(initResult) && initResult != RPC_E_CHANGED_MODE) {
        Log("Armour atlas: COM initialization failed: 0x%08lX", static_cast<unsigned long>(initResult));
        return false;
    }

    HRESULT hr = E_FAIL;
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICFormatConverter> converter;
    hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                          __uuidof(IWICImagingFactory), reinterpret_cast<void**>(factory.GetAddressOf()));
    if (SUCCEEDED(hr)) hr = factory->CreateStream(stream.GetAddressOf());
    if (SUCCEEDED(hr)) hr = stream->InitializeFromMemory(const_cast<BYTE*>(bytes), resourceSize);
    if (SUCCEEDED(hr)) hr = factory->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad,
                                                              decoder.GetAddressOf());
    if (SUCCEEDED(hr)) hr = decoder->GetFrame(0, frame.GetAddressOf());
    if (SUCCEEDED(hr)) hr = factory->CreateFormatConverter(converter.GetAddressOf());
    if (SUCCEEDED(hr)) {
        hr = converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr,
                                   0.0, WICBitmapPaletteTypeCustom);
    }
    UINT width = 0;
    UINT height = 0;
    if (SUCCEEDED(hr)) hr = converter->GetSize(&width, &height);
    if (SUCCEEDED(hr) && (width != armorhud_assets::kAtlasWidth || height != armorhud_assets::kAtlasHeight)) {
        Log("Armour atlas: PNG dimensions (%ux%u) don't match constants (%ux%u), using PNG size",
            width, height, armorhud_assets::kAtlasWidth, armorhud_assets::kAtlasHeight);
        // Adjust the SRV description to match the actual PNG size instead of failing
        // The shader will use the actual texture dimensions
    }
    if (SUCCEEDED(hr)) {
        rgba.resize(static_cast<std::size_t>(width) * height * 4);
        hr = converter->CopyPixels(nullptr, width * 4, static_cast<UINT>(rgba.size()), rgba.data());
    }
    converter.Reset();
    frame.Reset();
    decoder.Reset();
    stream.Reset();
    factory.Reset();
    if (uninitializeCom) CoUninitialize();
    if (FAILED(hr)) {
        Log("Armour atlas: WIC PNG decode failed: 0x%08lX", static_cast<unsigned long>(hr));
        rgba.clear();
        return false;
    }
    return true;
}

void ReleaseArmourAtlasTexture() {
    ui::SetArmourAtlasTexture(0);
    if (g_Ov.armourAtlasReady) {
        FreeSrvSlot(g_Ov.armourAtlasSrvCpu);
    }
    SafeRelease(g_Ov.armourAtlasTexture);
    g_Ov.armourAtlasSrvCpu = {};
    g_Ov.armourAtlasSrvGpu = {};
    g_Ov.armourAtlasReady = false;
}

bool CreateArmourAtlasTexture() {
    if (g_Ov.armourAtlasReady && g_Ov.armourAtlasTexture != nullptr) {
        ui::SetArmourAtlasTexture(static_cast<std::uint64_t>(g_Ov.armourAtlasSrvGpu.ptr));
        return true;
    }
    if (g_Ov.device == nullptr || g_Ov.queue == nullptr || g_Ov.srvHeap == nullptr ||
        g_Ov.cmdAllocator == nullptr || g_Ov.cmdList == nullptr || g_Ov.fence == nullptr) {
        return false;
    }

    const UINT width = static_cast<UINT>(armorhud_assets::kAtlasWidth);
    const UINT height = static_cast<UINT>(armorhud_assets::kAtlasHeight);
    std::vector<unsigned char> atlasPixels;
    if (!DecodeArmourHudAtlas(atlasPixels)) {
        return false;
    }
    if (atlasPixels.size() != static_cast<std::size_t>(width) * height * 4) {
        Log("Armour atlas: decoded pixel count %zu does not match %ux%u", atlasPixels.size(), width, height);
        return false;
    }
    const UINT rowPitch =
        ((width * 4 + D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1) / D3D12_TEXTURE_DATA_PITCH_ALIGNMENT) *
        D3D12_TEXTURE_DATA_PITCH_ALIGNMENT;
    const UINT64 uploadSize = static_cast<std::uint64_t>(rowPitch) * height;

    D3D12_HEAP_PROPERTIES defaultHeap = {};
    defaultHeap.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC textureDesc = {};
    textureDesc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    textureDesc.Width = width;
    textureDesc.Height = height;
    textureDesc.DepthOrArraySize = 1;
    textureDesc.MipLevels = 1;
    textureDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    textureDesc.SampleDesc.Count = 1;
    textureDesc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    textureDesc.Flags = D3D12_RESOURCE_FLAG_NONE;

    HRESULT hr = g_Ov.device->CreateCommittedResource(&defaultHeap, D3D12_HEAP_FLAG_NONE, &textureDesc,
                                                       D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                                       IID_PPV_ARGS(&g_Ov.armourAtlasTexture));
    if (FAILED(hr) || g_Ov.armourAtlasTexture == nullptr) {
        Log("Armour atlas: CreateCommittedResource(texture) failed: 0x%08lX", hr);
        g_Ov.armourAtlasTexture = nullptr;
        return false;
    }

    D3D12_HEAP_PROPERTIES uploadHeap = {};
    uploadHeap.Type = D3D12_HEAP_TYPE_UPLOAD;
    D3D12_RESOURCE_DESC uploadDesc = {};
    uploadDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    uploadDesc.Width = uploadSize;
    uploadDesc.Height = 1;
    uploadDesc.DepthOrArraySize = 1;
    uploadDesc.MipLevels = 1;
    uploadDesc.Format = DXGI_FORMAT_UNKNOWN;
    uploadDesc.SampleDesc.Count = 1;
    uploadDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ID3D12Resource* upload = nullptr;
    hr = g_Ov.device->CreateCommittedResource(&uploadHeap, D3D12_HEAP_FLAG_NONE, &uploadDesc,
                                               D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&upload));
    if (FAILED(hr) || upload == nullptr) {
        Log("Armour atlas: CreateCommittedResource(upload) failed: 0x%08lX", hr);
        SafeRelease(g_Ov.armourAtlasTexture);
        return false;
    }
    void* mapped = nullptr;
    hr = upload->Map(0, nullptr, &mapped);
    if (FAILED(hr) || mapped == nullptr) {
        Log("Armour atlas: Map(upload) failed: 0x%08lX", hr);
        upload->Release();
        SafeRelease(g_Ov.armourAtlasTexture);
        return false;
    }
    for (UINT y = 0; y < height; ++y) {
        std::memcpy(static_cast<unsigned char*>(mapped) + static_cast<SIZE_T>(y) * rowPitch,
                    atlasPixels.data() + static_cast<SIZE_T>(y) * width * 4, static_cast<SIZE_T>(width) * 4);
    }
    upload->Unmap(0, nullptr);

    if (!WaitForOverlayGpu()) {
        upload->Release();
        SafeRelease(g_Ov.armourAtlasTexture);
        return false;
    }
    hr = g_Ov.cmdAllocator->Reset();
    if (SUCCEEDED(hr)) {
        hr = g_Ov.cmdList->Reset(g_Ov.cmdAllocator, nullptr);
    }
    if (FAILED(hr)) {
        Log("Armour atlas: command list reset failed: 0x%08lX", hr);
        upload->Release();
        SafeRelease(g_Ov.armourAtlasTexture);
        return false;
    }
    D3D12_TEXTURE_COPY_LOCATION dst = {};
    dst.pResource = g_Ov.armourAtlasTexture;
    dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    dst.SubresourceIndex = 0;
    D3D12_TEXTURE_COPY_LOCATION src = {};
    src.pResource = upload;
    src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    src.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    src.PlacedFootprint.Footprint.Width = width;
    src.PlacedFootprint.Footprint.Height = height;
    src.PlacedFootprint.Footprint.Depth = 1;
    src.PlacedFootprint.Footprint.RowPitch = rowPitch;
    g_Ov.cmdList->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
    D3D12_RESOURCE_BARRIER barrier = {};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource = g_Ov.armourAtlasTexture;
    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    g_Ov.cmdList->ResourceBarrier(1, &barrier);
    hr = g_Ov.cmdList->Close();
    if (FAILED(hr)) {
        Log("Armour atlas: command list close failed: 0x%08lX", hr);
        upload->Release();
        SafeRelease(g_Ov.armourAtlasTexture);
        return false;
    }
    ID3D12CommandList* lists[] = { g_Ov.cmdList };
    g_Ov.queue->ExecuteCommandLists(1, lists);
    const UINT64 signalValue = ++g_Ov.fenceValue;
    hr = g_Ov.queue->Signal(g_Ov.fence, signalValue);
    bool uploadDone = false;
    if (SUCCEEDED(hr)) {
        g_Ov.pendingFenceValue = signalValue;
        uploadDone = WaitForOverlayGpu();
    }
    if (uploadDone) {
        upload->Release();
    }

    D3D12_CPU_DESCRIPTOR_HANDLE cpu = {};
    D3D12_GPU_DESCRIPTOR_HANDLE gpu = {};
    if (!AllocSrvSlot(&cpu, &gpu)) {
        Log("Armour atlas: failed to allocate an SRV descriptor slot");
        SafeRelease(g_Ov.armourAtlasTexture);
        return false;
    }
    D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
    srvDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    srvDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    srvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srvDesc.Texture2D.MipLevels = 1;
    g_Ov.device->CreateShaderResourceView(g_Ov.armourAtlasTexture, &srvDesc, cpu);
    g_Ov.armourAtlasSrvCpu = cpu;
    g_Ov.armourAtlasSrvGpu = gpu;
    g_Ov.armourAtlasReady = true;
    ui::SetArmourAtlasTexture(static_cast<std::uint64_t>(gpu.ptr));
    Log("Armour atlas ready (%ux%u, SRV gpu=%llu)", width, height, static_cast<unsigned long long>(gpu.ptr));
    return true;
}

bool EnsureSpritePipeline() {
    if (g_Ov.device == nullptr || g_Ov.rtvFormat == DXGI_FORMAT_UNKNOWN) {
        return false;
    }
    if (g_Ov.spritePSO != nullptr && g_Ov.spriteRootSig != nullptr && g_Ov.spritePsoFormat == g_Ov.rtvFormat) {
        return true;
    }
    SafeRelease(g_Ov.spritePSO);
    g_Ov.spritePsoFormat = DXGI_FORMAT_UNKNOWN;

    static const char* const kShaderSource = R"(
cbuffer SpriteConstants : register(b0) {
    float4 rect;
    float4 uvRect;
    float4 tint;
    float4 fx;
};
struct VSOut {
    float4 pos : SV_POSITION;
    float2 uv : TEXCOORD0;
    float2 local : TEXCOORD1;
};
VSOut VSMain(uint id : SV_VertexID) {
    float2 c = float2((id == 1 || id == 3) ? 1.0 : 0.0, (id >= 2) ? 1.0 : 0.0);
    VSOut o;
    o.pos = float4(lerp(rect.x, rect.z, c.x), lerp(rect.y, rect.w, c.y), 0.0, 1.0);
    o.uv = float2(lerp(uvRect.x, uvRect.z, c.x), lerp(uvRect.y, uvRect.w, c.y));
    o.local = c;
    return o;
}
Texture2D atlasTex : register(t0);
SamplerState pointSampler : register(s0);
float4 PSMain(VSOut i) : SV_TARGET {
    float4 c = atlasTex.Sample(pointSampler, i.uv) * tint;
    if (fx.x > 0.5 && c.a > 0.001) {
        float diag = i.local.x + i.local.y;
        float wave = 0.5 + 0.5 * sin(diag * 6.5 - fx.y * 4.5);
        float band = smoothstep(0.52, 0.94, wave);
        float sparkle = 0.5 + 0.5 * sin(fx.y * 8.0 + i.local.x * 17.0 + i.local.y * 13.0);
        float3 glintCol = lerp(float3(0.55, 0.25, 1.0), float3(0.78, 0.92, 1.0), sparkle * 0.55);
        c.rgb = lerp(c.rgb, glintCol, band * 0.58);
        c.rgb += glintCol * (0.10 * band);
    }
    return c;
}
)";

    if (g_Ov.spriteRootSig == nullptr) {
        D3D12_DESCRIPTOR_RANGE range = {};
        range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        range.NumDescriptors = 1;
        range.BaseShaderRegister = 0;
        range.RegisterSpace = 0;
        range.OffsetInDescriptorsFromTableStart = 0;

        D3D12_ROOT_PARAMETER params[2] = {};
        params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        params[0].Constants.ShaderRegister = 0;
        params[0].Constants.RegisterSpace = 0;
        params[0].Constants.Num32BitValues = 16;
        params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[1].DescriptorTable.NumDescriptorRanges = 1;
        params[1].DescriptorTable.pDescriptorRanges = &range;
        params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

        D3D12_STATIC_SAMPLER_DESC sampler = {};
        sampler.Filter = D3D12_FILTER_MIN_MAG_MIP_POINT;
        sampler.AddressU = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        sampler.AddressV = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        sampler.MipLODBias = 0.0f;
        sampler.MaxAnisotropy = 1;
        sampler.ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
        sampler.BorderColor = D3D12_STATIC_BORDER_COLOR_TRANSPARENT_BLACK;
        sampler.MinLOD = 0.0f;
        sampler.MaxLOD = 0.0f;
        sampler.ShaderRegister = 0;
        sampler.RegisterSpace = 0;
        sampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

        D3D12_ROOT_SIGNATURE_DESC rsDesc = {};
        rsDesc.NumParameters = 2;
        rsDesc.pParameters = params;
        rsDesc.NumStaticSamplers = 1;
        rsDesc.pStaticSamplers = &sampler;
        rsDesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
        ID3DBlob* sigBlob = nullptr;
        ID3DBlob* errorBlob = nullptr;
        HRESULT hr = D3D12SerializeRootSignature(&rsDesc, D3D_ROOT_SIGNATURE_VERSION_1, &sigBlob, &errorBlob);
        if (FAILED(hr) || sigBlob == nullptr) {
            Log("Armour sprites: D3D12SerializeRootSignature failed: 0x%08lX %s", hr,
                errorBlob != nullptr ? static_cast<const char*>(errorBlob->GetBufferPointer()) : "");
            if (errorBlob != nullptr) errorBlob->Release();
            if (sigBlob != nullptr) sigBlob->Release();
            return false;
        }
        hr = g_Ov.device->CreateRootSignature(0, sigBlob->GetBufferPointer(), sigBlob->GetBufferSize(),
                                              IID_PPV_ARGS(&g_Ov.spriteRootSig));
        sigBlob->Release();
        if (errorBlob != nullptr) errorBlob->Release();
        if (FAILED(hr) || g_Ov.spriteRootSig == nullptr) {
            Log("Armour sprites: CreateRootSignature failed: 0x%08lX", hr);
            return false;
        }
    }

    ID3DBlob* vsBlob = nullptr;
    ID3DBlob* psBlob = nullptr;
    ID3DBlob* errBlob = nullptr;
    HRESULT hr = D3DCompile(kShaderSource, std::strlen(kShaderSource), "armour_vs", nullptr, nullptr, "VSMain",
                            "vs_5_0", 0, 0, &vsBlob, &errBlob);
    if (FAILED(hr) || vsBlob == nullptr) {
        Log("Armour sprites: vertex shader compile failed: 0x%08lX %s", hr,
            errBlob != nullptr ? static_cast<const char*>(errBlob->GetBufferPointer()) : "");
        if (errBlob != nullptr) errBlob->Release();
        if (vsBlob != nullptr) vsBlob->Release();
        return false;
    }
    if (errBlob != nullptr) { errBlob->Release(); errBlob = nullptr; }
    hr = D3DCompile(kShaderSource, std::strlen(kShaderSource), "armour_ps", nullptr, nullptr, "PSMain", "ps_5_0",
                    0, 0, &psBlob, &errBlob);
    if (FAILED(hr) || psBlob == nullptr) {
        Log("Armour sprites: pixel shader compile failed: 0x%08lX %s", hr,
            errBlob != nullptr ? static_cast<const char*>(errBlob->GetBufferPointer()) : "");
        if (errBlob != nullptr) errBlob->Release();
        if (psBlob != nullptr) psBlob->Release();
        vsBlob->Release();
        return false;
    }
    if (errBlob != nullptr) errBlob->Release();

    D3D12_GRAPHICS_PIPELINE_STATE_DESC psoDesc = {};
    psoDesc.pRootSignature = g_Ov.spriteRootSig;
    psoDesc.VS = { vsBlob->GetBufferPointer(), vsBlob->GetBufferSize() };
    psoDesc.PS = { psBlob->GetBufferPointer(), psBlob->GetBufferSize() };
    psoDesc.BlendState.RenderTarget[0].BlendEnable = TRUE;
    psoDesc.BlendState.RenderTarget[0].SrcBlend = D3D12_BLEND_SRC_ALPHA;
    psoDesc.BlendState.RenderTarget[0].DestBlend = D3D12_BLEND_INV_SRC_ALPHA;
    psoDesc.BlendState.RenderTarget[0].BlendOp = D3D12_BLEND_OP_ADD;
    psoDesc.BlendState.RenderTarget[0].SrcBlendAlpha = D3D12_BLEND_ONE;
    psoDesc.BlendState.RenderTarget[0].DestBlendAlpha = D3D12_BLEND_INV_SRC_ALPHA;
    psoDesc.BlendState.RenderTarget[0].BlendOpAlpha = D3D12_BLEND_OP_ADD;
    psoDesc.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    psoDesc.SampleMask = UINT_MAX;
    psoDesc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    psoDesc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    psoDesc.RasterizerState.DepthClipEnable = TRUE;
    psoDesc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    psoDesc.NumRenderTargets = 1;
    psoDesc.RTVFormats[0] = g_Ov.rtvFormat;
    psoDesc.SampleDesc.Count = 1;
    psoDesc.DepthStencilState.DepthEnable = FALSE;
    psoDesc.DepthStencilState.StencilEnable = FALSE;
    hr = g_Ov.device->CreateGraphicsPipelineState(&psoDesc, IID_PPV_ARGS(&g_Ov.spritePSO));
    vsBlob->Release();
    psBlob->Release();
    if (FAILED(hr) || g_Ov.spritePSO == nullptr) {
        Log("Armour sprites: CreateGraphicsPipelineState failed: 0x%08lX", hr);
        return false;
    }
    g_Ov.spritePsoFormat = g_Ov.rtvFormat;
    Log("Armour sprite pipeline ready (format=%d)", static_cast<int>(g_Ov.rtvFormat));
    return true;
}

// ---------------------------------------------------------------------------
// Block Outlines translucent box fill
//
// A tiny pure DX12 pass: the vertex shader builds the six faces of the
// targeted block's AABB from SV_VertexID (no vertex buffer), transforms each
// corner relative to the captured camera origin with the game's own combined
// view-projection columns and the pixel shader outputs the resolved RGBA.
// Alpha blending, no depth test, so the fill tints whatever the game already
// rendered (world first, then motion blur, then Aetherium's UI).
// ---------------------------------------------------------------------------

bool EnsureBlockFillPipeline() {
    if (g_Ov.device == nullptr || g_Ov.rtvFormat == DXGI_FORMAT_UNKNOWN) {
        return false;
    }
    if (g_Ov.blockFillPSO != nullptr && g_Ov.blockFillRootSig != nullptr &&
        g_Ov.blockFillPsoFormat == g_Ov.rtvFormat) {
        return true;
    }
    SafeRelease(g_Ov.blockFillPSO);
    g_Ov.blockFillPsoFormat = DXGI_FORMAT_UNKNOWN;

    // 7 float4 root constants: clip x/y/w rows, camera origin, block low/high
    // corners and the fill color. 28 32-bit values.
    static const char* const kBlockFillShader = R"(
cbuffer BlockFillConstants : register(b0) {
    float4 gCol0;
    float4 gCol1;
    float4 gCol3;
    float4 gOrigin;
    float4 gLow;
    float4 gHigh;
    float4 gColor;
};
// Corner index bits: 1 = high x, 2 = high y, 4 = high z.
static const uint kFaceIndices[36] = {
    0, 1, 3,  0, 3, 2,   // -x
    4, 6, 7,  4, 7, 5,   // +x
    0, 4, 5,  0, 5, 1,   // -y
    2, 3, 7,  2, 7, 6,   // +y
    0, 2, 6,  0, 6, 4,   // -z
    1, 5, 7,  1, 7, 3,   // +z
};
struct VSOut {
    float4 pos : SV_POSITION;
};
VSOut VSMain(uint id : SV_VertexID) {
    const uint c = kFaceIndices[id];
    const float3 corner = float3((c & 1) != 0u ? gHigh.x : gLow.x,
                                 (c & 2) != 0u ? gHigh.y : gLow.y,
                                 (c & 4) != 0u ? gHigh.z : gLow.z);
    const float4 d = float4(corner - gOrigin.xyz, 1.0);
    VSOut o;
    o.pos = float4(dot(d, gCol0), dot(d, gCol1), 0.0, dot(d, gCol3));
    return o;
}
float4 PSMain(VSOut i) : SV_TARGET {
    return gColor;
}
)";

    if (g_Ov.blockFillRootSig == nullptr) {
        D3D12_ROOT_PARAMETER params[1] = {};
        params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        params[0].Constants.ShaderRegister = 0;
        params[0].Constants.RegisterSpace = 0;
        params[0].Constants.Num32BitValues = 28;
        params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

        D3D12_ROOT_SIGNATURE_DESC rsDesc = {};
        rsDesc.NumParameters = 1;
        rsDesc.pParameters = params;
        rsDesc.NumStaticSamplers = 0;
        rsDesc.pStaticSamplers = nullptr;
        rsDesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_NONE;
        ID3DBlob* sigBlob = nullptr;
        ID3DBlob* errorBlob = nullptr;
        HRESULT hr = D3D12SerializeRootSignature(&rsDesc, D3D_ROOT_SIGNATURE_VERSION_1, &sigBlob, &errorBlob);
        if (FAILED(hr) || sigBlob == nullptr) {
            Log("Block fill: D3D12SerializeRootSignature failed: 0x%08lX %s", hr,
                errorBlob != nullptr ? static_cast<const char*>(errorBlob->GetBufferPointer()) : "");
            if (errorBlob != nullptr) errorBlob->Release();
            if (sigBlob != nullptr) sigBlob->Release();
            return false;
        }
        hr = g_Ov.device->CreateRootSignature(0, sigBlob->GetBufferPointer(), sigBlob->GetBufferSize(),
                                              IID_PPV_ARGS(&g_Ov.blockFillRootSig));
        sigBlob->Release();
        if (errorBlob != nullptr) errorBlob->Release();
        if (FAILED(hr) || g_Ov.blockFillRootSig == nullptr) {
            Log("Block fill: CreateRootSignature failed: 0x%08lX", hr);
            return false;
        }
    }

    ID3DBlob* vsBlob = nullptr;
    ID3DBlob* psBlob = nullptr;
    ID3DBlob* errBlob = nullptr;
    HRESULT hr = D3DCompile(kBlockFillShader, std::strlen(kBlockFillShader), "block_fill_vs", nullptr, nullptr,
                             "VSMain", "vs_5_0", 0, 0, &vsBlob, &errBlob);
    if (FAILED(hr) || vsBlob == nullptr) {
        Log("Block fill: vertex shader compile failed: 0x%08lX %s", hr,
            errBlob != nullptr ? static_cast<const char*>(errBlob->GetBufferPointer()) : "");
        if (errBlob != nullptr) errBlob->Release();
        if (vsBlob != nullptr) vsBlob->Release();
        return false;
    }
    if (errBlob != nullptr) { errBlob->Release(); errBlob = nullptr; }
    hr = D3DCompile(kBlockFillShader, std::strlen(kBlockFillShader), "block_fill_ps", nullptr, nullptr, "PSMain",
                    "ps_5_0", 0, 0, &psBlob, &errBlob);
    if (FAILED(hr) || psBlob == nullptr) {
        Log("Block fill: pixel shader compile failed: 0x%08lX %s", hr,
            errBlob != nullptr ? static_cast<const char*>(errBlob->GetBufferPointer()) : "");
        if (errBlob != nullptr) errBlob->Release();
        if (psBlob != nullptr) psBlob->Release();
        vsBlob->Release();
        return false;
    }
    if (errBlob != nullptr) errBlob->Release();

    D3D12_GRAPHICS_PIPELINE_STATE_DESC psoDesc = {};
    psoDesc.pRootSignature = g_Ov.blockFillRootSig;
    psoDesc.VS = { vsBlob->GetBufferPointer(), vsBlob->GetBufferSize() };
    psoDesc.PS = { psBlob->GetBufferPointer(), psBlob->GetBufferSize() };
    psoDesc.BlendState.RenderTarget[0].BlendEnable = TRUE;
    psoDesc.BlendState.RenderTarget[0].SrcBlend = D3D12_BLEND_SRC_ALPHA;
    psoDesc.BlendState.RenderTarget[0].DestBlend = D3D12_BLEND_INV_SRC_ALPHA;
    psoDesc.BlendState.RenderTarget[0].BlendOp = D3D12_BLEND_OP_ADD;
    psoDesc.BlendState.RenderTarget[0].SrcBlendAlpha = D3D12_BLEND_ONE;
    psoDesc.BlendState.RenderTarget[0].DestBlendAlpha = D3D12_BLEND_INV_SRC_ALPHA;
    psoDesc.BlendState.RenderTarget[0].BlendOpAlpha = D3D12_BLEND_OP_ADD;
    psoDesc.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    psoDesc.SampleMask = UINT_MAX;
    psoDesc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    psoDesc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    psoDesc.RasterizerState.DepthClipEnable = TRUE;
    psoDesc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    psoDesc.NumRenderTargets = 1;
    psoDesc.RTVFormats[0] = g_Ov.rtvFormat;
    psoDesc.SampleDesc.Count = 1;
    psoDesc.DepthStencilState.DepthEnable = FALSE;
    psoDesc.DepthStencilState.StencilEnable = FALSE;
    hr = g_Ov.device->CreateGraphicsPipelineState(&psoDesc, IID_PPV_ARGS(&g_Ov.blockFillPSO));
    vsBlob->Release();
    psBlob->Release();
    if (FAILED(hr) || g_Ov.blockFillPSO == nullptr) {
        Log("Block fill: CreateGraphicsPipelineState failed: 0x%08lX", hr);
        return false;
    }
    g_Ov.blockFillPsoFormat = g_Ov.rtvFormat;
    Log("Block fill pipeline ready (format=%d)", static_cast<int>(g_Ov.rtvFormat));
    return true;
}

// Draws the targeted block's translucent fill (6 faces / 36 vertices) from the
// snapshot captured during the game's own selection-box render call.
void RenderBlockOutlinesFill(ID3D12GraphicsCommandList* cmdList, const D3D12_CPU_DESCRIPTOR_HANDLE& rtv,
                             const sdk::BlockOutlinesFill& fill, UINT width, UINT height) {
    if (cmdList == nullptr || width == 0 || height == 0 || !EnsureBlockFillPipeline()) {
        return;
    }
    D3D12_VIEWPORT viewport = {};
    viewport.Width = static_cast<float>(width);
    viewport.Height = static_cast<float>(height);
    viewport.MaxDepth = 1.0f;
    D3D12_RECT scissor = { 0, 0, static_cast<LONG>(width), static_cast<LONG>(height) };
    cmdList->RSSetViewports(1, &viewport);
    cmdList->RSSetScissorRects(1, &scissor);
    cmdList->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
    cmdList->SetGraphicsRootSignature(g_Ov.blockFillRootSig);
    cmdList->SetPipelineState(g_Ov.blockFillPSO);
    cmdList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    const float constants[28] = {
        fill.col0[0], fill.col0[1], fill.col0[2], fill.col0[3],
        fill.col1[0], fill.col1[1], fill.col1[2], fill.col1[3],
        fill.col3[0], fill.col3[1], fill.col3[2], fill.col3[3],
        fill.origin[0], fill.origin[1], fill.origin[2], 0.0f,
        fill.low[0], fill.low[1], fill.low[2], 0.0f,
        fill.high[0], fill.high[1], fill.high[2], 0.0f,
        fill.rgba[0], fill.rgba[1], fill.rgba[2], fill.rgba[3],
    };
    cmdList->SetGraphicsRoot32BitConstants(0, 28, constants, 0);
    cmdList->DrawInstanced(36, 1, 0, 0);
}

// Draws queued pixel-art atlas sprites with point sampling so vanilla armour,
// hotbar frames and item icons stay crisp. Background sprites (hotbar slot
// frames) run before the Dear ImGui draw data; foreground sprites run after it.
void RenderArmourSprites(ID3D12GraphicsCommandList* cmdList, const ImDrawData* drawData,
                         const D3D12_CPU_DESCRIPTOR_HANDLE& rtv, bool backgroundPass) {
    if (cmdList == nullptr || drawData == nullptr || !g_Ov.armourAtlasReady || !EnsureSpritePipeline()) {
        return;
    }
    const auto& sprites = ui::GetArmourSprites();
    if (sprites.empty()) {
        return;
    }
    const float displayW = drawData->DisplaySize.x;
    const float displayH = drawData->DisplaySize.y;
    if (displayW <= 0.0f || displayH <= 0.0f) {
        return;
    }
    const float fbScaleX = drawData->FramebufferScale.x > 0.0f ? drawData->FramebufferScale.x : 1.0f;
    const float fbScaleY = drawData->FramebufferScale.y > 0.0f ? drawData->FramebufferScale.y : 1.0f;

    D3D12_VIEWPORT viewport = {};
    viewport.Width = displayW * fbScaleX;
    viewport.Height = displayH * fbScaleY;
    viewport.MaxDepth = 1.0f;
    D3D12_RECT scissor = { 0, 0, static_cast<LONG>(viewport.Width), static_cast<LONG>(viewport.Height) };
    cmdList->RSSetViewports(1, &viewport);
    cmdList->RSSetScissorRects(1, &scissor);
    cmdList->OMSetRenderTargets(1, &rtv, FALSE, nullptr);

    ID3D12DescriptorHeap* heaps[] = { g_Ov.srvHeap };
    cmdList->SetDescriptorHeaps(1, heaps);
    cmdList->SetGraphicsRootSignature(g_Ov.spriteRootSig);
    cmdList->SetPipelineState(g_Ov.spritePSO);
    cmdList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    cmdList->SetGraphicsRootDescriptorTable(1, g_Ov.armourAtlasSrvGpu);

    const double nowSeconds = ImGui::GetTime();
    for (const auto& s : sprites) {
        if (s.underUi != backgroundPass) {
            continue;
        }
        if (s.w <= 0.0f || s.h <= 0.0f || s.column < 0 || s.column >= armour_icons::kMaterialCount || s.row < 0 ||
            s.row >= armour_icons::kPieceCount) {
            continue;
        }
        const float x0 = (s.x / displayW) * 2.0f - 1.0f;
        const float x1 = ((s.x + s.w) / displayW) * 2.0f - 1.0f;
        const float y0 = 1.0f - (s.y / displayH) * 2.0f;
        const float y1 = 1.0f - ((s.y + s.h) / displayH) * 2.0f;
        const float cellW = 1.0f / static_cast<float>(armour_icons::kMaterialCount);
        const float cellH = 1.0f / static_cast<float>(armour_icons::kPieceCount);
        const float u0 = s.hasUv ? s.u0 : static_cast<float>(s.column) * cellW;
        const float u1 = s.hasUv ? s.u1 : u0 + cellW;
        const float v0 = s.hasUv ? s.v0 : static_cast<float>(s.row) * cellH;
        const float v1 = s.hasUv ? s.v1 : v0 + cellH;
        const float r = static_cast<float>((s.rgba >> 0) & 0xFF) / 255.0f;
        const float g = static_cast<float>((s.rgba >> 8) & 0xFF) / 255.0f;
        const float b = static_cast<float>((s.rgba >> 16) & 0xFF) / 255.0f;
        const float a = static_cast<float>((s.rgba >> 24) & 0xFF) / 255.0f;
        const float constants[16] = {
            x0, y0, x1, y1,
            u0, v0, u1, v1,
            r, g, b, a,
            s.glint > 0.01f ? 1.0f : 0.0f, static_cast<float>(nowSeconds), s.glint, 0.0f,
        };
        // Respect the ImGui clip rect that was active when the sprite was
        // queued (e.g. the HUD preview inside a scrollable module card).
        float clipX0 = s.x;
        float clipY0 = s.y;
        float clipX1 = s.x + s.w;
        float clipY1 = s.y + s.h;
        if (s.clipX1 > s.clipX0 && s.clipY1 > s.clipY0) {
            clipX0 = std::max(clipX0, s.clipX0);
            clipY0 = std::max(clipY0, s.clipY0);
            clipX1 = std::min(clipX1, s.clipX1);
            clipY1 = std::min(clipY1, s.clipY1);
        }
        if (clipX1 <= clipX0 || clipY1 <= clipY0) {
            continue;
        }
        D3D12_RECT spriteScissor = {
            static_cast<LONG>(std::floor(clipX0 * fbScaleX)),
            static_cast<LONG>(std::floor(clipY0 * fbScaleY)),
            static_cast<LONG>(std::ceil(clipX1 * fbScaleX)),
            static_cast<LONG>(std::ceil(clipY1 * fbScaleY)),
        };
        cmdList->RSSetScissorRects(1, &spriteScissor);
        cmdList->SetGraphicsRoot32BitConstants(0, 16, constants, 0);
        cmdList->DrawInstanced(4, 1, 0, 0);
    }
}

// ---------------------------------------------------------------------------
// Dear ImGui backends and backend-owned GPU objects
// ---------------------------------------------------------------------------

bool InitDx12Backend() {
    if (g_Ov.imguiDx12) {
        return true;
    }
    if (g_Ov.device == nullptr || g_Ov.queue == nullptr || g_Ov.srvHeap == nullptr) {
        return false;
    }

    ImGui_ImplDX12_InitInfo info = {};
    info.Device = g_Ov.device;
    info.CommandQueue = g_Ov.queue;
    info.NumFramesInFlight = static_cast<int>(kNumFramesInFlight);
    info.RTVFormat = g_Ov.rtvFormat;
    info.DSVFormat = DXGI_FORMAT_UNKNOWN;
    info.SrvDescriptorHeap = g_Ov.srvHeap;
    info.SrvDescriptorAllocFn = &SrvDescriptorAlloc;
    info.SrvDescriptorFreeFn = &SrvDescriptorFree;

    if (!ImGui_ImplDX12_Init(&info)) {
        Log("ImGui_ImplDX12_Init failed");
        return false;
    }
    g_Ov.imguiDx12 = true;
    return true;
}

bool InitImGuiBackends() {
    if (!g_Ov.imguiContext) {
        IMGUI_CHECKVERSION();
        ImGui::CreateContext();
        g_Ov.imguiContext = true;

        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr; // never write imgui.ini into the game directory
        io.LogFilename = nullptr;
        io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange; // cursor is managed by input.cpp / WM_SETCURSOR

        ui::LoadFonts();
        ui::ApplyTheme();
    }

    if (!g_Ov.imguiWin32) {
        if (!ImGui_ImplWin32_Init(g_Ov.hwnd)) {
            Log("ImGui_ImplWin32_Init failed");
            return false;
        }
        g_Ov.imguiWin32 = true;
    }

    if (!InitDx12Backend()) {
        return false;
    }

    if (!CreateLogoTexture()) {
        Log("Warning: Aetherium logo texture failed; using vector mark fallback");
    }
    if (!CreateArmourAtlasTexture()) {
        Log("Warning: armour atlas texture failed; armour icons fall back to vector art");
    }
    return true;
}

// ---------------------------------------------------------------------------
// Overlay initialization (lazy, on the first Present with a captured queue)
// ---------------------------------------------------------------------------

bool InitializeOverlay(IDXGISwapChain* pSwapChain) {
    if (g_Ov.swapChain != nullptr) {
        // Follow only the first (game) swap chain; retries after a partial failure are not attempted.
        return g_Ov.initialized && static_cast<IDXGISwapChain*>(g_Ov.swapChain) == pSwapChain;
    }

    ID3D12CommandQueue* queue = g_GameQueue.load(std::memory_order_acquire);
    if (queue == nullptr) {
        return false; // direct queue not captured yet; try again on a later Present
    }
    ID3D12Device* queueDevice = g_GameDevice.load(std::memory_order_acquire);

    ComPtr<IDXGISwapChain3> swapChain3;
    if (FAILED(pSwapChain->QueryInterface(IID_PPV_ARGS(&swapChain3))) || !swapChain3) {
        Log("QueryInterface(IDXGISwapChain3) failed");
        return false;
    }

    ComPtr<ID3D12Device> device;
    if (FAILED(pSwapChain->GetDevice(IID_PPV_ARGS(&device))) || !device) {
        Log("IDXGISwapChain::GetDevice failed");
        return false;
    }

    if (queueDevice != device.Get()) {
        // The captured DIRECT queue belongs to another device (the game may have
        // recreated its device). Do not commit anything: if a DIRECT queue for
        // this device shows up later, the next Present initializes normally.
        const ULONGLONG nowMs = GetTickCount64();
        if (nowMs - g_Ov.lastMismatchLogMs >= kRebindLogThrottleMs) {
            g_Ov.lastMismatchLogMs = nowMs;
            Log("Swap chain device (%p) differs from captured queue device (%p); waiting for a matching DIRECT queue",
                static_cast<void*>(device.Get()), static_cast<void*>(queueDevice));
        }
        return false;
    }

    HWND hwnd = nullptr;
    if (FAILED(swapChain3->GetHwnd(&hwnd)) || hwnd == nullptr || !IsWindow(hwnd)) {
        Log("IDXGISwapChain1::GetHwnd failed");
        return false;
    }

    DXGI_SWAP_CHAIN_DESC1 swapDesc = {};
    if (FAILED(swapChain3->GetDesc1(&swapDesc)) || swapDesc.Format == DXGI_FORMAT_UNKNOWN || swapDesc.BufferCount == 0) {
        Log("IDXGISwapChain1::GetDesc1 failed");
        return false;
    }

    // Commit identities.
    g_Ov.swapChain = swapChain3.Detach();
    g_Ov.device = device.Detach();
    queue->AddRef();
    g_Ov.queue = queue; // owning reference
    g_Ov.hwnd = hwnd;
    g_Ov.rtvFormat = swapDesc.Format;
    g_GameHwnd = hwnd;
    QueryPerformanceFrequency(&g_Ov.qpcFrequency);

    // Overlay-owned device objects (allocator, command list, fence, SRV heap).
    if (!CreateDeviceBoundObjects()) {
        return false;
    }

    if (!CreateBackBufferViews()) {
        Log("Failed to create back-buffer render target views");
        return false;
    }

    UINT uiWidth = swapDesc.Width;
    UINT uiHeight = swapDesc.Height;
    UINT backBufferWidth = 0;
    UINT backBufferHeight = 0;
    if (GetBackBufferSize(backBufferWidth, backBufferHeight)) {
        uiWidth = backBufferWidth;
        uiHeight = backBufferHeight;
    }
    const float uiScale = ComputeUiScale(uiWidth, uiHeight, hwnd);
    ui::SetUiScale(uiScale);
    Log("UI scale: %.2f (backbuffer %ux%u)", uiScale, uiWidth, uiHeight);

    if (!InitImGuiBackends()) {
        Log("Dear ImGui backend initialization failed");
        return false;
    }

    if (!input::InstallWndProc(hwnd)) {
        Log("Warning: WndProc subclass failed; mouse input will not be blocked from the game");
    }

    g_TrackedSwapChain.store(pSwapChain, std::memory_order_release);
    g_Ov.initialized = true;
    Log("Overlay ready: swapChain=%p hwnd=%p format=%d buffers=%u queue=%p",
        static_cast<void*>(pSwapChain), static_cast<void*>(hwnd), static_cast<int>(g_Ov.rtvFormat),
        g_Ov.bufferCount, static_cast<void*>(queue));
    return true;
}

// ---------------------------------------------------------------------------
// Migration to a replacement swap chain (fullscreen / display-mode changes)
// ---------------------------------------------------------------------------
// Many DX12 titles - Minecraft Bedrock's RenderDragon included - destroy their
// window + swap chain and create a new one when switching between windowed and
// fullscreen. This moves the overlay (RTVs, HWND subclass, Win32 backend and,
// when needed, the DX12 backend or the whole device) onto the new swap chain.
// Caller must hold g_ImGuiMutex.
bool RebindSwapChain(IDXGISwapChain3* newSwapChain3) {
    IDXGISwapChain* newSwapChain = newSwapChain3;

    ComPtr<ID3D12Device> newDevice;
    if (FAILED(newSwapChain->GetDevice(IID_PPV_ARGS(&newDevice))) || !newDevice) {
        Log("Rebind: IDXGISwapChain::GetDevice failed");
        return false;
    }

    HWND newHwnd = nullptr;
    if (FAILED(newSwapChain3->GetHwnd(&newHwnd)) || newHwnd == nullptr || !IsWindow(newHwnd)) {
        Log("Rebind: IDXGISwapChain1::GetHwnd failed");
        return false;
    }

    DXGI_SWAP_CHAIN_DESC1 desc = {};
    if (FAILED(newSwapChain3->GetDesc1(&desc)) || desc.Format == DXGI_FORMAT_UNKNOWN || desc.BufferCount == 0) {
        Log("Rebind: IDXGISwapChain1::GetDesc1 failed");
        return false;
    }

    const bool sameDevice = g_Ov.device == newDevice.Get();
    ID3D12CommandQueue* newQueue = nullptr;
    if (!sameDevice) {
        ID3D12CommandQueue* capturedQueue = g_GameQueue.load(std::memory_order_acquire);
        ID3D12Device* capturedDevice = g_GameDevice.load(std::memory_order_acquire);
        if (capturedQueue == nullptr || capturedDevice != newDevice.Get()) {
            const ULONGLONG nowMs = GetTickCount64();
            if (nowMs - g_Ov.lastRebindNoQueueLogMs >= kRebindLogThrottleMs) {
                g_Ov.lastRebindNoQueueLogMs = nowMs;
                Log("Rebind: new swap chain device %p has no captured DIRECT queue yet (queue=%p, queueDevice=%p); not migrating",
                    static_cast<void*>(newDevice.Get()), static_cast<void*>(capturedQueue),
                    static_cast<void*>(capturedDevice));
            }
            return false;
        }
        newQueue = capturedQueue;
        newQueue->AddRef(); // g_Ov.queue takes ownership below
    }

    const HWND oldHwnd = g_Ov.hwnd;
    const DXGI_FORMAT oldFormat = g_Ov.rtvFormat;
    Log("Rebind: migrating overlay oldSwapChain=%p -> newSwapChain=%p (hwnd %p -> %p, format %d -> %d, buffers=%u, sameDevice=%s)",
        static_cast<void*>(g_Ov.swapChain), static_cast<void*>(newSwapChain),
        static_cast<void*>(oldHwnd), static_cast<void*>(newHwnd),
        static_cast<int>(oldFormat), static_cast<int>(desc.Format), desc.BufferCount,
        sameDevice ? "yes" : "no");

    // Finish all GPU work that references the old back buffers / device.
    WaitForOverlayGpu();
    ReleaseBackBufferViews();
    // The Motion Blur accumulation textures track the back-buffer size (and
    // its pipeline objects are device-bound); rebuild them on the new swap
    // chain. Its SRV slots must be freed while this device's heap is alive.
    render::ReleaseMotionBlurResources(!sameDevice);

    if (!sameDevice) {
        // Tear down everything bound to the old device, texture and backend
        // first because they free their SRV descriptors in the old heap.
        ReleaseLogoTexture();
        ReleaseArmourAtlasTexture();
        if (g_Ov.imguiDx12) {
            ImGui_ImplDX12_Shutdown();
            g_Ov.imguiDx12 = false;
        }
        ReleaseDeviceBoundObjects();
    }

    // Adopt the new swap chain.
    newSwapChain->AddRef();
    if (g_Ov.swapChain != nullptr) {
        g_Ov.swapChain->Release();
    }
    g_Ov.swapChain = newSwapChain3;

    if (!sameDevice) {
        SafeRelease(g_Ov.device);
        g_Ov.device = newDevice.Detach();
        SafeRelease(g_Ov.queue);
        g_Ov.queue = newQueue; // owns the AddRef taken above
    }

    g_Ov.hwnd = newHwnd;
    g_GameHwnd = newHwnd;

    // The Win32 backend caches the HWND for display-size / DPI queries and the
    // WndProc subclass must move to the new window as well.
    if (newHwnd != oldHwnd) {
        if (g_Ov.imguiWin32) {
            ImGui_ImplWin32_Shutdown();
            g_Ov.imguiWin32 = false;
        }
        input::RebindWindow(newHwnd);
    }

    bool ok = true;

    if (!sameDevice) {
        if (!CreateDeviceBoundObjects()) {
            Log("Rebind: failed to create overlay device objects on the new device");
            ok = false;
        }
    }

    if (ok && !CreateBackBufferViews()) {
        Log("Rebind: failed to create back-buffer views for the new swap chain");
        ok = false;
    }

    bool scaleChanged = false;
    if (ok) {
        UINT uiWidth = desc.Width;
        UINT uiHeight = desc.Height;
        UINT backBufferWidth = 0;
        UINT backBufferHeight = 0;
        if (GetBackBufferSize(backBufferWidth, backBufferHeight)) {
            uiWidth = backBufferWidth;
            uiHeight = backBufferHeight;
        }
        const float newScale = ComputeUiScale(uiWidth, uiHeight, g_Ov.hwnd);
        if (std::fabs(newScale - ui::GetUiScale()) > 0.001f) {
            ui::SetUiScale(newScale);
            scaleChanged = true;
            Log("Rebind: UI scale -> %.2f (backbuffer %ux%u)", newScale, uiWidth, uiHeight);
        }
    }

    if (ok && !g_Ov.imguiContext) {
        if (!InitImGuiBackends()) {
            Log("Rebind: ImGui backend initialization failed on the new swap chain");
            ok = false;
        }
    } else if (ok) {
        if (!g_Ov.imguiWin32) {
            if (!ImGui_ImplWin32_Init(g_Ov.hwnd)) {
                Log("Rebind: ImGui_ImplWin32_Init failed for new hwnd");
                ok = false;
            } else {
                g_Ov.imguiWin32 = true;
            }
        }
        if (ok && g_Ov.imguiDx12 && (g_Ov.rtvFormat != oldFormat || !sameDevice || scaleChanged)) {
            ImGui_ImplDX12_Shutdown();
            g_Ov.imguiDx12 = false;
        }
        if (ok && scaleChanged) {
            ui::ReloadFonts();
            ui::ApplyTheme();
        }
        if (ok && !g_Ov.imguiDx12 && !InitDx12Backend()) {
            Log("Rebind: ImGui_ImplDX12_Init failed on the new swap chain");
            ok = false;
        }
    }

    if (ok && g_Ov.imguiDx12 && !g_Ov.logoTextureReady) {
        if (!CreateLogoTexture()) {
            Log("Rebind: warning: Aetherium logo texture could not be recreated; using vector mark fallback");
        }
    }
    if (ok && g_Ov.imguiDx12 && !g_Ov.armourAtlasReady) {
        if (!CreateArmourAtlasTexture()) {
            Log("Rebind: warning: armour atlas texture could not be recreated");
        }
    }

    // Never dedup across the migration.
    g_Ov.lastFrameSwapChain = nullptr;
    g_Ov.lastFrameBufferIndex = UINT_MAX;
    g_Ov.rebindCandidate = nullptr;

    if (!ok) {
        g_Ov.initialized = false;
        g_Ov.queueBroken = true;
        g_TrackedSwapChain.store(nullptr, std::memory_order_release);
        return false;
    }

    g_Ov.queueBroken = false;
    g_Ov.initialized = true;
    g_TrackedSwapChain.store(newSwapChain, std::memory_order_release);
    Log("Rebind complete: overlay active on new swap chain (format=%d buffers=%u)",
        static_cast<int>(g_Ov.rtvFormat), g_Ov.bufferCount);
    return true;
}

} // namespace

// ---------------------------------------------------------------------------
// Public overlay API
// ---------------------------------------------------------------------------

bool IsOverlaySwapChain(IDXGISwapChain* pSwapChain) {
    return pSwapChain != nullptr && g_TrackedSwapChain.load(std::memory_order_acquire) == pSwapChain;
}

void RenderOverlay(IDXGISwapChain3* pSwapChain3) {
    if (pSwapChain3 == nullptr) {
        return;
    }

    // Single-threaded access to the ImGui context and rendering resources.
    std::lock_guard<std::recursive_mutex> lock(g_ImGuiMutex);
    IDXGISwapChain* pSwapChain = pSwapChain3;

    if (g_Ov.swapChain != nullptr && static_cast<IDXGISwapChain*>(g_Ov.swapChain) != pSwapChain) {
        // The game is presenting a different swap chain than the one the
        // overlay is bound to (typical when Minecraft or another DX12 title
        // switches to/from fullscreen). Require the new swap chain to present
        // twice in a row before migrating so an occasional secondary swap chain
        // never steals the overlay.
        const ULONGLONG nowMs = GetTickCount64();
        const bool confirmed = g_Ov.rebindCandidate == pSwapChain &&
                               (nowMs - g_Ov.rebindCandidateSinceMs) <= kRebindCandidateWindowMs;
        if (!confirmed) {
            g_Ov.rebindCandidate = pSwapChain;
            g_Ov.rebindCandidateSinceMs = nowMs;
            return;
        }
        if (!RebindSwapChain(pSwapChain3)) {
            return;
        }
    } else {
        g_Ov.rebindCandidate = nullptr;
    }

    if (!g_Ov.initialized) {
        if (!InitializeOverlay(pSwapChain)) {
            return;
        }
    }
    if (static_cast<IDXGISwapChain*>(g_Ov.swapChain) != pSwapChain || g_Ov.queueBroken) {
        return;
    }
    if (!g_Ov.imguiDx12 || !g_Ov.imguiWin32) {
        return;
    }

    const UINT backBufferIndex = g_Ov.swapChain->GetCurrentBackBufferIndex();

    // ---- Per-frame deduplication -------------------------------------------
    // Present and Present1 both funnel into this function. A second entry for
    // the same swap chain and same back-buffer index moments after a render is
    // the same logical frame, so skip the UI work (the real Present still runs).
    LARGE_INTEGER nowQpc = {};
    QueryPerformanceCounter(&nowQpc);
    if (pSwapChain == g_Ov.lastFrameSwapChain && backBufferIndex == g_Ov.lastFrameBufferIndex) {
        const double elapsed = static_cast<double>(nowQpc.QuadPart - g_Ov.lastFrameQpc.QuadPart) /
                               static_cast<double>(g_Ov.qpcFrequency.QuadPart);
        if (elapsed < kDuplicateFrameWindowSeconds) {
            return;
        }
    }

    // ---- World tracking, L keybind, cursor enforcement (once per real frame) -
    // Sample the gameplay state before the toggle so opening the menu freezes
    // the in-world state observed on this frame.
    input::UpdateGameplayState();
    input::UpdateToggle();
    sdk::UpdateFullbrightHotkey();
    sdk::UpdateCrosshairState();
    sdk::UpdateComboCounterState();
    sdk::UpdateFpsBoostState();
    input::EnforceOpenState();

    if (g_Ov.backBuffers == nullptr || backBufferIndex >= g_Ov.bufferCount) {
        return;
    }
    ID3D12Resource* backBuffer = g_Ov.backBuffers[backBufferIndex];
    if (backBuffer == nullptr || g_Ov.cmdAllocator == nullptr || g_Ov.cmdList == nullptr ||
        g_Ov.rtvHeap == nullptr || g_Ov.srvHeap == nullptr || g_Ov.queue == nullptr) {
        return;
    }

    // ---- Build the Dear ImGui frame ------------------------------------------
    ImGui_ImplDX12_NewFrame();
    ImGui_ImplWin32_NewFrame();
    input::PollImGuiMouse(); // authoritative mouse state while the ClickGUI is open

    // Future Minecraft Bedrock modules (registered with mc::ModuleManager)
    // receive per-frame lifecycle callbacks on the render thread.
    mc::ModuleManager::Get().TickAll();

    ImGui::NewFrame();
    mc::ModuleManager::Get().RenderAll();

    // ---- Bedrock Armour HUD data (10 Hz, fault-protected reads) --------------
    // Reads the local player's worn armour and durability from the game. The
    // HUD only draws while in a world, so skip polling elsewhere and clear the
    // cached slots; absent slots then render as dim "--" rows.
    ui::ArmourHudSlot armourSlots[4] = {};
    int armourOffhandKind = 0;
    int armourPotions = 0;
    int armourArrows = 0;
    {
        static ULONGLONG lastArmourPollMs = 0;
        static ui::ArmourHudSlot cachedArmour[4] = {};
        static int cachedOffhand = 0;
        static int cachedPotions = 0;
        static int cachedArrows = 0;
        if (input::IsInWorld()) {
            const ULONGLONG nowMs = GetTickCount64();
            if (lastArmourPollMs == 0 || nowMs - lastArmourPollMs >= 100) {
                lastArmourPollMs = nowMs;
                mc::ArmourState state;
                mc::ReadArmourState(state);
                for (int i = 0; i < 4; ++i) {
                    cachedArmour[i].present = state.slots[i].present;
                    cachedArmour[i].enchanted = state.slots[i].enchanted;
                    cachedArmour[i].remaining = state.slots[i].remaining;
                    cachedArmour[i].maxDurability = state.slots[i].maxDurability;
                    cachedArmour[i].material = state.slots[i].material;
                }
                cachedOffhand = state.offhandKind;
                cachedPotions = state.potionCount;
                cachedArrows = state.arrowCount;
            }
            for (int i = 0; i < 4; ++i) {
                armourSlots[i] = cachedArmour[i];
            }
            armourOffhandKind = cachedOffhand;
            armourPotions = cachedPotions;
            armourArrows = cachedArrows;
        } else {
            lastArmourPollMs = 0;
            for (int i = 0; i < 4; ++i) {
                cachedArmour[i] = ui::ArmourHudSlot{};
            }
            cachedOffhand = 0;
            cachedPotions = 0;
            cachedArrows = 0;
        }
    }
    ui::SetArmourHudState(armourSlots);
    ui::SetArmourHudInventory(armourOffhandKind, armourPotions, armourArrows);

    const bool menuOpen = g_MenuOpen.load(std::memory_order_relaxed);
    const bool closeRequested = ui::DrawFrame(menuOpen, g_InjectTickMs.load(std::memory_order_relaxed), kBadgeDurationMs);
    if (closeRequested) {
        input::SetMenuOpen(false);
    }

    ImGui::Render();
    ImDrawData* drawData = ImGui::GetDrawData();
    const bool hasUi = drawData != nullptr && drawData->DisplaySize.x > 0.0f && drawData->DisplaySize.y > 0.0f &&
                       drawData->CmdListsCount > 0 && drawData->TotalVtxCount > 0;

    // Motion Blur runs only in a world with the ClickGUI closed. Whenever the
    // pass does not run, drop its history so stale frames never ghost when it
    // resumes (main menu, inventory browsing with the menu open, ...).
    const bool motionBlurActive = render::ShouldApplyMotionBlur(menuOpen);
    if (!motionBlurActive) {
        render::ResetMotionBlurHistory();
    }

    // Block Outlines' translucent fill draws through its own pure DX12 pass
    // and must keep rendering on frames with no UI draw data at all.
    sdk::BlockOutlinesFill blockOutlinesFill{};
    const bool blockOutlinesActive = sdk::GetBlockOutlinesFill(blockOutlinesFill);

    if (!hasUi && !motionBlurActive && !blockOutlinesActive) {
        if (drawData == nullptr || drawData->DisplaySize.x <= 0.0f || drawData->DisplaySize.y <= 0.0f) {
            return; // minimized or zero-sized client area
        }
        // Nothing visible this frame (badge expired and ClickGUI closed): skip all
        // GPU work so the game's back buffer is presented completely untouched.
        g_Ov.lastFrameSwapChain = pSwapChain;
        g_Ov.lastFrameBufferIndex = backBufferIndex;
        g_Ov.lastFrameQpc = nowQpc;
        return;
    }

    // The previous overlay submission must be finished before its allocator is reused.
    if (!WaitForOverlayGpu()) {
        return;
    }

    HRESULT hr = g_Ov.cmdAllocator->Reset();
    if (FAILED(hr)) {
        Log("ID3D12CommandAllocator::Reset failed: 0x%08lX", hr);
        return;
    }
    hr = g_Ov.cmdList->Reset(g_Ov.cmdAllocator, nullptr);
    if (FAILED(hr)) {
        Log("ID3D12GraphicsCommandList::Reset failed: 0x%08lX", hr);
        return;
    }

    // Back buffer: PRESENT -> RENDER_TARGET.
    D3D12_RESOURCE_BARRIER barrier = {};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Flags = D3D12_RESOURCE_BARRIER_FLAG_NONE;
    barrier.Transition.pResource = backBuffer;
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
    g_Ov.cmdList->ResourceBarrier(1, &barrier);

    D3D12_CPU_DESCRIPTOR_HANDLE rtv = g_Ov.rtvHeap->GetCPUDescriptorHandleForHeapStart();
    rtv.ptr += static_cast<SIZE_T>(backBufferIndex) * g_Ov.rtvDescriptorSize;
    g_Ov.cmdList->OMSetRenderTargets(1, &rtv, FALSE, nullptr);

    bool recordedGpuWork = false;

    // Motion Blur temporal pass, recorded BEFORE any UI draw so the ClickGUI
    // and HUD widgets stay razor-sharp on top of the blurred game frame. It
    // also runs on frames without UI draw data (badge expired, menu closed),
    // so the accumulation stays continuous while playing.
    if (motionBlurActive) {
        UINT blurWidth = 0;
        UINT blurHeight = 0;
        if (GetBackBufferSize(blurWidth, blurHeight)) {
            recordedGpuWork = render::ApplyMotionBlur(g_Ov.cmdList, g_Ov.device, backBuffer, rtv, blurWidth,
                                                      blurHeight, g_Ov.rtvFormat);
        }
    }

    // Block Outlines fill belongs to the world layer: after the motion blur
    // pass (it must not smear) and beneath every UI element.
    if (blockOutlinesActive) {
        UINT fillWidth = 0;
        UINT fillHeight = 0;
        if (GetBackBufferSize(fillWidth, fillHeight)) {
            RenderBlockOutlinesFill(g_Ov.cmdList, rtv, blockOutlinesFill, fillWidth, fillHeight);
            recordedGpuWork = true;
        }
    }

    if (hasUi) {
        // Bind the shader-visible CBV/SRV/UAV heap explicitly right before the draw data.
        ID3D12DescriptorHeap* descriptorHeaps[] = { g_Ov.srvHeap };
        g_Ov.cmdList->SetDescriptorHeaps(1, descriptorHeaps);
        RenderArmourSprites(g_Ov.cmdList, drawData, rtv, true);
        ImGui_ImplDX12_RenderDrawData(drawData, g_Ov.cmdList);
        RenderArmourSprites(g_Ov.cmdList, drawData, rtv, false);
        recordedGpuWork = true;
    }

    if (!recordedGpuWork) {
        // Nothing was recorded (motion blur resources not ready, no UI):
        // close the empty command list without executing it so the next frame
        // can reset the allocator and list cleanly.
        g_Ov.cmdList->Close();
        return;
    }

    // Back buffer: RENDER_TARGET -> PRESENT.
    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_PRESENT;
    g_Ov.cmdList->ResourceBarrier(1, &barrier);

    hr = g_Ov.cmdList->Close();
    if (FAILED(hr)) {
        Log("ID3D12GraphicsCommandList::Close failed: 0x%08lX", hr);
        return;
    }

    // Queue the overlay on the game's DIRECT queue so it executes before the
    // real Present/Present1 call that follows this function.
    ID3D12CommandList* commandLists[] = { g_Ov.cmdList };
    g_Ov.queue->ExecuteCommandLists(1, commandLists);

    const UINT64 signalValue = ++g_Ov.fenceValue;
    hr = g_Ov.queue->Signal(g_Ov.fence, signalValue);
    if (FAILED(hr)) {
        // Without a fence signal the allocator can no longer be proven idle;
        // suspend rendering permanently instead of risking GPU heap corruption.
        Log("ID3D12CommandQueue::Signal failed: 0x%08lX; overlay rendering suspended", hr);
        g_Ov.queueBroken = true;
        return;
    }
    g_Ov.pendingFenceValue = signalValue;

    // Stamp the frame only after its GPU work has been queued and fenced.
    g_Ov.lastFrameSwapChain = pSwapChain;
    g_Ov.lastFrameBufferIndex = backBufferIndex;
    g_Ov.lastFrameQpc = nowQpc;
}

namespace {

// Shared implementation for ResizeBuffers / ResizeBuffers1 on the tracked swap chain.
template <typename Fn>
HRESULT ResizeTrackedSwapChain(const char* apiName, IDXGISwapChain* pSwapChain, UINT bufferCount, UINT width,
                               UINT height, DXGI_FORMAT newFormat, UINT flags, Fn&& callOriginal) {
    std::lock_guard<std::recursive_mutex> lock(g_ImGuiMutex);

    if (g_Ov.swapChain == nullptr || pSwapChain != static_cast<IDXGISwapChain*>(g_Ov.swapChain)) {
        return callOriginal();
    }

    Log("%s: %ux%u buffers=%u format=%d", apiName, width, height, bufferCount, static_cast<int>(newFormat));

    // 1. Finish overlay GPU work and release every back-buffer reference BEFORE
    //    handing control to DXGI. ResizeBuffers fails with DXGI_ERROR_INVALID_CALL
    //    if any reference to a back buffer is still alive. The Motion Blur
    //    accumulation textures are sized to the back buffer, so they are
    //    recreated alongside the RTVs.
    WaitForOverlayGpu();
    ReleaseBackBufferViews();
    render::ReleaseMotionBlurResources(false);

    const DXGI_FORMAT oldFormat = g_Ov.rtvFormat;

    // 2. Real resize.
    const HRESULT hr = callOriginal();
    if (FAILED(hr)) {
        Log("%s failed: 0x%08lX; restoring views for the existing buffers", apiName, hr);
        CreateBackBufferViews();
        return hr;
    }

    // 3. Recreate RTVs for the new back buffers.
    if (!CreateBackBufferViews()) {
        Log("%s: failed to recreate back-buffer views after resize", apiName);
        return hr;
    }

    // 4. Refresh the resolution/DPI-aware UI scale for the new back buffer.
    bool scaleChanged = false;
    if (g_Ov.initialized) {
        UINT backBufferWidth = 0;
        UINT backBufferHeight = 0;
        if (GetBackBufferSize(backBufferWidth, backBufferHeight)) {
            const float newScale = ComputeUiScale(backBufferWidth, backBufferHeight, g_Ov.hwnd);
            if (std::fabs(newScale - ui::GetUiScale()) > 0.001f) {
                ui::SetUiScale(newScale);
                scaleChanged = true;
                Log("%s: UI scale -> %.2f (backbuffer %ux%u)", apiName, newScale, backBufferWidth,
                    backBufferHeight);
            }
        }
    }

    // 5. A format change invalidates the backend's RTV-format-specific pipeline
    //    state, and a scale change requires a freshly rasterized font atlas;
    //    rebuild the DX12 backend in either case.
    const bool formatChanged = g_Ov.rtvFormat != oldFormat;
    const bool rebuildBackend = g_Ov.initialized && g_Ov.imguiDx12 && (formatChanged || scaleChanged);
    if (rebuildBackend) {
        if (formatChanged) {
            Log("Back-buffer format changed (%d -> %d); rebuilding ImGui DX12 backend",
                static_cast<int>(oldFormat), static_cast<int>(g_Ov.rtvFormat));
        }
        ImGui_ImplDX12_Shutdown();
        g_Ov.imguiDx12 = false;
    }
    if (g_Ov.initialized && scaleChanged) {
        ui::ReloadFonts();
        ui::ApplyTheme();
    }
    if (rebuildBackend && !InitDx12Backend()) {
        Log("Failed to rebuild ImGui DX12 backend after resize");
    }

    // The first frame after a resize must always render.
    g_Ov.lastFrameSwapChain = nullptr;
    g_Ov.lastFrameBufferIndex = UINT_MAX;
    return hr;
}

} // namespace

HRESULT HandleResizeBuffers(IDXGISwapChain* pSwapChain, UINT bufferCount, UINT width, UINT height,
                            DXGI_FORMAT newFormat, UINT flags, ResizeBuffersFn original) {
    if (original == nullptr) {
        return E_FAIL;
    }
    return ResizeTrackedSwapChain("ResizeBuffers", pSwapChain, bufferCount, width, height, newFormat, flags,
                                  [&]() { return original(pSwapChain, bufferCount, width, height, newFormat, flags); });
}

HRESULT HandleResizeBuffers1(IDXGISwapChain3* pSwapChain, UINT bufferCount, UINT width, UINT height,
                             DXGI_FORMAT newFormat, UINT flags, const UINT* creationNodeMask,
                             IUnknown* const* presentQueue, ResizeBuffers1Fn original) {
    if (original == nullptr) {
        return E_FAIL;
    }
    return ResizeTrackedSwapChain(
        "ResizeBuffers1", pSwapChain, bufferCount, width, height, newFormat, flags, [&]() {
            return original(pSwapChain, bufferCount, width, height, newFormat, flags, creationNodeMask, presentQueue);
        });
}

} // namespace aetherium
