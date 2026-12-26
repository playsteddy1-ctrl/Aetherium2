#include "overlay.h"

#include "common.h"
#include "input.h"
#include "log.h"
#include "logo_data.h"
#include "mc/bedrock.h"
#include "mc/module.h"
#include "ui.h"

#include "imgui.h"
#include "imgui_impl_dx12.h"
#include "imgui_impl_win32.h"

#include <wrl/client.h>

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstring>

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

// Resolution/DPI-aware UI scale: 1.0 is the 1080p base layout. Higher
// resolutions and high-DPI displays get proportionally larger UI and fonts
// rasterized at the scaled pixel size (crisper text, no blurry upscaling).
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
    const float resolutionScale =
        std::min(static_cast<float>(width) / 1920.0f, static_cast<float>(height) / 1080.0f);
    float dpiScale = 1.0f;
    if (hwnd != nullptr) {
        const UINT dpi = GetDpiForWindow(hwnd);
        if (dpi >= 72 && dpi <= 480) {
            dpiScale = static_cast<float>(dpi) / 96.0f;
        }
    }
    // Never let the ClickGUI exceed the client area at very high DPI scalings.
    const float maxWidthScale = static_cast<float>(width) / 672.0f;
    const float maxHeightScale = static_cast<float>(height) / 680.0f;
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

    if (!sameDevice) {
        // Tear down everything bound to the old device, texture and backend
        // first because they free their SRV descriptors in the old heap.
        ReleaseLogoTexture();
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
    {
        static ULONGLONG lastArmourPollMs = 0;
        static ui::ArmourHudSlot cachedArmour[4] = {};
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
                }
            }
            for (int i = 0; i < 4; ++i) {
                armourSlots[i] = cachedArmour[i];
            }
        } else {
            lastArmourPollMs = 0;
            for (int i = 0; i < 4; ++i) {
                cachedArmour[i] = ui::ArmourHudSlot{};
            }
        }
    }
    ui::SetArmourHudState(armourSlots);

    const bool menuOpen = g_MenuOpen.load(std::memory_order_relaxed);
    const bool closeRequested = ui::DrawFrame(menuOpen, g_InjectTickMs.load(std::memory_order_relaxed), kBadgeDurationMs);
    if (closeRequested) {
        input::SetMenuOpen(false);
    }

    ImGui::Render();
    ImDrawData* drawData = ImGui::GetDrawData();
    if (drawData == nullptr || drawData->DisplaySize.x <= 0.0f || drawData->DisplaySize.y <= 0.0f) {
        return; // minimized or zero-sized client area
    }

    // Nothing visible this frame (badge expired and ClickGUI closed): skip all
    // GPU work so the game's back buffer is presented completely untouched.
    if (drawData->CmdListsCount <= 0 || drawData->TotalVtxCount <= 0) {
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

    // Bind the shader-visible CBV/SRV/UAV heap explicitly right before the draw data.
    ID3D12DescriptorHeap* descriptorHeaps[] = { g_Ov.srvHeap };
    g_Ov.cmdList->SetDescriptorHeaps(1, descriptorHeaps);
    ImGui_ImplDX12_RenderDrawData(drawData, g_Ov.cmdList);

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
    //    if any reference to a back buffer is still alive.
    WaitForOverlayGpu();
    ReleaseBackBufferViews();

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
