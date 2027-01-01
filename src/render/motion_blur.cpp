#include "render/motion_blur.h"

#include "input.h"
#include "log.h"
#include "overlay.h"

#include <d3dcompiler.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace aetherium::render {
namespace {

// Settings. Only touched on the render thread (ClickGUI drawing and the
// Present hook both run under the overlay's ImGui mutex).
bool g_Enabled = false;          // master toggle, default off
float g_Intensity = 0.45f;        // 0.10 subtle .. 0.85 cinematic
bool g_CameraScaling = true;     // scale strength with camera turn velocity

constexpr float kMinIntensity = 0.10f;
constexpr float kMaxIntensity = 0.85f;
// Raw mouse speed (px/s) that reaches full intensity with camera scaling on.
constexpr float kCameraFullSpeedPxPerSec = 1400.0f;
// Exponential smoothing rate (per second) for the camera motion factor.
constexpr float kCameraSmoothingPerSec = 10.0f;

// GPU-owned state. The two accumulation textures ping-pong: one holds the
// previous frames' blend (history), the other receives this frame's blend
// (scratch) and becomes the next history after the copy back to the back
// buffer. Both rest in D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE between
// frames, so a pass only ever transitions its own targets.
struct MotionBlurGpu {
    ID3D12Resource* tex[2] = {};       // accumulation textures (owning refs)
    ID3D12DescriptorHeap* rtvHeap = nullptr;
    D3D12_CPU_DESCRIPTOR_HANDLE rtvCpu[2] = {};
    // Persistent per-texture SRVs (slots in the overlay's shader-visible heap).
    D3D12_CPU_DESCRIPTOR_HANDLE texSrvCpu[2] = {};
    D3D12_GPU_DESCRIPTOR_HANDLE texSrvGpu[2] = {};
    bool texSrvAllocated = false;
    // Rewritten every frame for the current back buffer (safe: the overlay
    // waits for its previous submission before recording a new one).
    D3D12_CPU_DESCRIPTOR_HANDLE backBufferSrvCpu{};
    D3D12_GPU_DESCRIPTOR_HANDLE backBufferSrvGpu{};
    bool backBufferSrvAllocated = false;

    ID3D12RootSignature* rootSig = nullptr; // device-bound
    ID3D12PipelineState* pso = nullptr;     // device- and format-bound
    ID3D12Device* psoDevice = nullptr;
    DXGI_FORMAT psoFormat = DXGI_FORMAT_UNKNOWN;
    bool pipelineFailed = false;

    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
    UINT width = 0;
    UINT height = 0;
    int historyIndex = 0;  // tex[historyIndex] holds the current history
    bool historyValid = false;
};

MotionBlurGpu g_Gpu;

// Camera-motion factor, exponentially smoothed in [0, 1].
float g_MotionFactorSmooth = 0.0f;

LARGE_INTEGER g_QpcFrequency = {};
LARGE_INTEGER g_LastFrameQpc = {};
bool g_QpcInitialized = false;

// Frame-rate independent history weight: the fraction of the previous frame's
// accumulated image kept this frame. At 60 FPS this equals the slider value
// (0.10 subtle .. 0.85 cinematic); at any other frame rate the per-frame weight
// is rescaled so the trail lasts the same amount of real time:
//     weight(dt) = intensity ^ (dt * 60)
// After t seconds the retained history is intensity ^ (t * 60), independent of
// how many frames were rendered in that time.
float ComputeHistoryWeight(float intensity, double deltaTimeSeconds) {
    const float clamped = std::clamp(intensity, 0.0f, 0.99f);
    if (clamped <= 0.0001f) {
        return 0.0f;
    }
    return std::pow(clamped, static_cast<float>(deltaTimeSeconds * 60.0));
}

void SafeReleaseResource(ID3D12Resource*& resource) {
    if (resource != nullptr) {
        resource->Release();
        resource = nullptr;
    }
}

void ReleaseTexturesOnly() {
    SafeReleaseResource(g_Gpu.tex[0]);
    SafeReleaseResource(g_Gpu.tex[1]);
    if (g_Gpu.rtvHeap != nullptr) {
        g_Gpu.rtvHeap->Release();
        g_Gpu.rtvHeap = nullptr;
    }
    for (int i = 0; i < 2; ++i) {
        g_Gpu.rtvCpu[i] = {};
    }
    // Free the persistent SRV slots before dropping their CPU handles.
    if (g_Gpu.texSrvAllocated) {
        for (int i = 0; i < 2; ++i) {
            aetherium::FreeOverlaySrvSlot(g_Gpu.texSrvCpu[i]);
            g_Gpu.texSrvCpu[i] = {};
            g_Gpu.texSrvGpu[i] = {};
        }
        g_Gpu.texSrvAllocated = false;
    }
    g_Gpu.width = 0;
    g_Gpu.height = 0;
    g_Gpu.format = DXGI_FORMAT_UNKNOWN;
    g_Gpu.historyIndex = 0;
    g_Gpu.historyValid = false;
}

// ---------------------------------------------------------------------------
// Runtime-compiled HLSL: one fullscreen triangle, current + history in, one
// blended color out. Compiled on first use with D3DCompile, exactly like the
// overlay's sprite pipeline (no offline fxc step, no external shader files).
// ---------------------------------------------------------------------------

constexpr const char* const kBlurShaderSource = R"(
cbuffer BlurConstants : register(b0) {
    // x = history weight (0..1), y = linear swap-chain flag,
    // z = copy-only mode (pass 2), w = hasHistory
    float4 params;
};
Texture2D<float4> currentTex : register(t0);
Texture2D<float4> historyTex : register(t1);
struct VSOut {
    float4 pos : SV_POSITION;
};
VSOut VSMain(uint id : SV_VertexID) {
    // Fullscreen triangle covering the viewport: (-1,-1), (3,-1), (-1,3).
    float2 p = float2(id == 1 ? 3.0 : -1.0, id == 2 ? 3.0 : -1.0);
    VSOut o;
    o.pos = float4(p, 0.0, 1.0);
    return o;
}
float4 PSMain(float4 pos : SV_POSITION) : SV_TARGET {
    // SV_POSITION is the pixel center (x + 0.5, y + 0.5): truncating gives the
    // exact integer pixel coordinate. Texture.Load samples that pixel 1:1 with
    // no filtering or half-pixel offset, so pixels that do not change between
    // frames stay bit-for-bit sharp (no whole-screen softening).
    int3 p = int3((int2)pos.xy, 0);
    float4 cur = currentTex.Load(p);
    if (params.z > 0.5) {
        return cur; // pass 2: copy the blended scratch back to the back buffer
    }
    if (params.w < 0.5) {
        return cur; // no valid history yet: seed with the current frame
    }
    float4 hist = historyTex.Load(p);
    float w = saturate(params.x);
    if (params.y > 0.5) {
        // FP16 / scRGB swap chains are already linear.
        return float4(lerp(cur.rgb, hist.rgb, w), cur.a);
    }
    // 8/10-bit UNORM swap chains: blend in approximately linear space
    // (gamma 2.0) so moving edges keep their brightness instead of leaving
    // dark halos the way naive gamma-space accumulation does.
    float3 blended = lerp(cur.rgb * cur.rgb, hist.rgb * hist.rgb, w);
    return float4(sqrt(saturate(blended)), cur.a);
}
)";

bool EnsureBlurPipeline(ID3D12Device* device, DXGI_FORMAT format) {
    if (device == nullptr || format == DXGI_FORMAT_UNKNOWN) {
        return false;
    }
    if (g_Gpu.pso != nullptr && g_Gpu.rootSig != nullptr && g_Gpu.psoDevice == device &&
        g_Gpu.psoFormat == format) {
        return true;
    }

    // Root signature: [0] 4 root constants, [1] t0 table, [2] t1 table. The
    // shader uses Texture.Load (exact integer pixel reads), so no sampler is
    // needed at all.
    if (g_Gpu.rootSig == nullptr || g_Gpu.psoDevice != device) {
        if (g_Gpu.rootSig != nullptr) {
            g_Gpu.rootSig->Release();
            g_Gpu.rootSig = nullptr;
        }
        if (g_Gpu.pso != nullptr) {
            g_Gpu.pso->Release();
            g_Gpu.pso = nullptr;
        }

        D3D12_DESCRIPTOR_RANGE ranges[2] = {};
        ranges[0].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        ranges[0].NumDescriptors = 1;
        ranges[0].BaseShaderRegister = 0;
        ranges[0].RegisterSpace = 0;
        ranges[0].OffsetInDescriptorsFromTableStart = 0;
        ranges[1].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        ranges[1].NumDescriptors = 1;
        ranges[1].BaseShaderRegister = 1;
        ranges[1].RegisterSpace = 0;
        ranges[1].OffsetInDescriptorsFromTableStart = 0;

        D3D12_ROOT_PARAMETER params[3] = {};
        params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        params[0].Constants.ShaderRegister = 0;
        params[0].Constants.RegisterSpace = 0;
        params[0].Constants.Num32BitValues = 4;
        params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[1].DescriptorTable.NumDescriptorRanges = 1;
        params[1].DescriptorTable.pDescriptorRanges = &ranges[0];
        params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        params[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[2].DescriptorTable.NumDescriptorRanges = 1;
        params[2].DescriptorTable.pDescriptorRanges = &ranges[1];
        params[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

        D3D12_ROOT_SIGNATURE_DESC rsDesc = {};
        rsDesc.NumParameters = 3;
        rsDesc.pParameters = params;
        rsDesc.NumStaticSamplers = 0;
        rsDesc.pStaticSamplers = nullptr;
        rsDesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_NONE; // no input assembler input layout

        ID3DBlob* sigBlob = nullptr;
        ID3DBlob* errorBlob = nullptr;
        HRESULT hr = D3D12SerializeRootSignature(&rsDesc, D3D_ROOT_SIGNATURE_VERSION_1, &sigBlob, &errorBlob);
        if (FAILED(hr) || sigBlob == nullptr) {
            Log("Motion blur: D3D12SerializeRootSignature failed: 0x%08lX %s", hr,
                errorBlob != nullptr ? static_cast<const char*>(errorBlob->GetBufferPointer()) : "");
            if (errorBlob != nullptr) errorBlob->Release();
            if (sigBlob != nullptr) sigBlob->Release();
            return false;
        }
        hr = device->CreateRootSignature(0, sigBlob->GetBufferPointer(), sigBlob->GetBufferSize(),
                                         IID_PPV_ARGS(&g_Gpu.rootSig));
        sigBlob->Release();
        if (errorBlob != nullptr) errorBlob->Release();
        if (FAILED(hr) || g_Gpu.rootSig == nullptr) {
            Log("Motion blur: CreateRootSignature failed: 0x%08lX", hr);
            return false;
        }
    }

    if (g_Gpu.pso != nullptr) {
        g_Gpu.pso->Release();
        g_Gpu.pso = nullptr;
    }

    ID3DBlob* vsBlob = nullptr;
    ID3DBlob* psBlob = nullptr;
    ID3DBlob* errBlob = nullptr;
    HRESULT hr = D3DCompile(kBlurShaderSource, std::strlen(kBlurShaderSource), "motion_blur_vs", nullptr, nullptr,
                            "VSMain", "vs_5_0", 0, 0, &vsBlob, &errBlob);
    if (FAILED(hr) || vsBlob == nullptr) {
        Log("Motion blur: vertex shader compile failed: 0x%08lX %s", hr,
            errBlob != nullptr ? static_cast<const char*>(errBlob->GetBufferPointer()) : "");
        if (errBlob != nullptr) errBlob->Release();
        if (vsBlob != nullptr) vsBlob->Release();
        return false;
    }
    if (errBlob != nullptr) {
        errBlob->Release();
        errBlob = nullptr;
    }
    hr = D3DCompile(kBlurShaderSource, std::strlen(kBlurShaderSource), "motion_blur_ps", nullptr, nullptr, "PSMain",
                    "ps_5_0", 0, 0, &psBlob, &errBlob);
    if (FAILED(hr) || psBlob == nullptr) {
        Log("Motion blur: pixel shader compile failed: 0x%08lX %s", hr,
            errBlob != nullptr ? static_cast<const char*>(errBlob->GetBufferPointer()) : "");
        if (errBlob != nullptr) errBlob->Release();
        if (psBlob != nullptr) psBlob->Release();
        if (vsBlob != nullptr) vsBlob->Release();
        return false;
    }
    if (errBlob != nullptr) errBlob->Release();

    D3D12_GRAPHICS_PIPELINE_STATE_DESC psoDesc = {};
    psoDesc.pRootSignature = g_Gpu.rootSig;
    psoDesc.VS = { vsBlob->GetBufferPointer(), vsBlob->GetBufferSize() };
    psoDesc.PS = { psBlob->GetBufferPointer(), psBlob->GetBufferSize() };
    // The pass fully overwrites its render target each draw - no blending.
    psoDesc.BlendState.RenderTarget[0].BlendEnable = FALSE;
    psoDesc.BlendState.RenderTarget[0].SrcBlend = D3D12_BLEND_ONE;
    psoDesc.BlendState.RenderTarget[0].DestBlend = D3D12_BLEND_ZERO;
    psoDesc.BlendState.RenderTarget[0].BlendOp = D3D12_BLEND_OP_ADD;
    psoDesc.BlendState.RenderTarget[0].SrcBlendAlpha = D3D12_BLEND_ONE;
    psoDesc.BlendState.RenderTarget[0].DestBlendAlpha = D3D12_BLEND_ZERO;
    psoDesc.BlendState.RenderTarget[0].BlendOpAlpha = D3D12_BLEND_OP_ADD;
    psoDesc.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    psoDesc.SampleMask = UINT_MAX;
    psoDesc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    psoDesc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    psoDesc.RasterizerState.DepthClipEnable = TRUE;
    psoDesc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    psoDesc.NumRenderTargets = 1;
    psoDesc.RTVFormats[0] = format;
    psoDesc.SampleDesc.Count = 1;
    psoDesc.DepthStencilState.DepthEnable = FALSE;
    psoDesc.DepthStencilState.StencilEnable = FALSE;
    hr = device->CreateGraphicsPipelineState(&psoDesc, IID_PPV_ARGS(&g_Gpu.pso));
    vsBlob->Release();
    psBlob->Release();
    if (FAILED(hr) || g_Gpu.pso == nullptr) {
        Log("Motion blur: CreateGraphicsPipelineState failed: 0x%08lX", hr);
        return false;
    }

    g_Gpu.psoDevice = device;
    g_Gpu.psoFormat = format;
    Log("Motion blur: pipeline ready (format=%d)", static_cast<int>(format));
    return true;
}

bool EnsureAccumulationTextures(ID3D12Device* device, ID3D12DescriptorHeap* srvHeap, UINT width, UINT height,
                                DXGI_FORMAT format) {
    if (device == nullptr || srvHeap == nullptr || width == 0 || height == 0 || format == DXGI_FORMAT_UNKNOWN) {
        return false;
    }
    if (g_Gpu.tex[0] != nullptr && g_Gpu.tex[1] != nullptr && g_Gpu.width == width && g_Gpu.height == height &&
        g_Gpu.format == format) {
        return true;
    }

    ReleaseTexturesOnly();

    // The accumulation buffer must match the swap chain's back buffer exactly
    // so the pass can sample it 1:1 and copy the blend back.
    D3D12_HEAP_PROPERTIES defaultHeap = {};
    defaultHeap.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC texDesc = {};
    texDesc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    texDesc.Width = width;
    texDesc.Height = height;
    texDesc.DepthOrArraySize = 1;
    texDesc.MipLevels = 1;
    texDesc.Format = format;
    texDesc.SampleDesc.Count = 1;
    texDesc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    texDesc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;

    for (int i = 0; i < 2; ++i) {
        HRESULT hr = device->CreateCommittedResource(&defaultHeap, D3D12_HEAP_FLAG_NONE, &texDesc,
                                                     D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, nullptr,
                                                     IID_PPV_ARGS(&g_Gpu.tex[i]));
        if (FAILED(hr) || g_Gpu.tex[i] == nullptr) {
            Log("Motion blur: CreateCommittedResource(accumulation %d, %ux%u fmt=%d) failed: 0x%08lX", i, width,
                height, static_cast<int>(format), hr);
            ReleaseTexturesOnly();
            return false;
        }
    }

    D3D12_DESCRIPTOR_HEAP_DESC rtvHeapDesc = {};
    rtvHeapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    rtvHeapDesc.NumDescriptors = 2;
    rtvHeapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
    HRESULT hr = device->CreateDescriptorHeap(&rtvHeapDesc, IID_PPV_ARGS(&g_Gpu.rtvHeap));
    if (FAILED(hr) || g_Gpu.rtvHeap == nullptr) {
        Log("Motion blur: CreateDescriptorHeap(RTV) failed: 0x%08lX", hr);
        ReleaseTexturesOnly();
        return false;
    }

    const UINT rtvIncrement = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    for (int i = 0; i < 2; ++i) {
        g_Gpu.rtvCpu[i].ptr = g_Gpu.rtvHeap->GetCPUDescriptorHandleForHeapStart().ptr +
                              static_cast<SIZE_T>(i) * rtvIncrement;
        D3D12_RENDER_TARGET_VIEW_DESC rtvDesc = {};
        rtvDesc.Format = format;
        rtvDesc.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
        device->CreateRenderTargetView(g_Gpu.tex[i], &rtvDesc, g_Gpu.rtvCpu[i]);
    }

    // Persistent SRVs for both textures, allocated from the overlay's shared
    // shader-visible heap (the same heap ImGui and the sprite pass use).
    if (!g_Gpu.texSrvAllocated) {
        bool bothAllocated = true;
        for (int i = 0; i < 2; ++i) {
            if (!aetherium::AllocOverlaySrvSlot(&g_Gpu.texSrvCpu[i], &g_Gpu.texSrvGpu[i])) {
                bothAllocated = false;
                break;
            }
        }
        if (!bothAllocated) {
            Log("Motion blur: failed to allocate SRV descriptor slots");
            for (int i = 0; i < 2; ++i) {
                if (g_Gpu.texSrvCpu[i].ptr != 0) {
                    aetherium::FreeOverlaySrvSlot(g_Gpu.texSrvCpu[i]);
                    g_Gpu.texSrvCpu[i] = {};
                    g_Gpu.texSrvGpu[i] = {};
                }
            }
            ReleaseTexturesOnly();
            return false;
        }
        g_Gpu.texSrvAllocated = true;
    }
    D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
    srvDesc.Format = format;
    srvDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    srvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srvDesc.Texture2D.MipLevels = 1;
    for (int i = 0; i < 2; ++i) {
        device->CreateShaderResourceView(g_Gpu.tex[i], &srvDesc, g_Gpu.texSrvCpu[i]);
    }

    if (!g_Gpu.backBufferSrvAllocated) {
        if (!aetherium::AllocOverlaySrvSlot(&g_Gpu.backBufferSrvCpu, &g_Gpu.backBufferSrvGpu)) {
            Log("Motion blur: failed to allocate the back-buffer SRV slot");
            ReleaseTexturesOnly();
            return false;
        }
        g_Gpu.backBufferSrvAllocated = true;
    }

    g_Gpu.width = width;
    g_Gpu.height = height;
    g_Gpu.format = format;
    g_Gpu.historyIndex = 0;
    g_Gpu.historyValid = false; // fresh texture: seed with the current frame
    Log("Motion blur: accumulation textures ready (%ux%u fmt=%d)", width, height, static_cast<int>(format));
    return true;
}

} // namespace

// ---------------------------------------------------------------------------
// Settings
// ---------------------------------------------------------------------------

bool IsMotionBlurEnabled() {
    return g_Enabled;
}

void SetMotionBlurEnabled(bool enabled) {
    if (g_Enabled == enabled) {
        return;
    }
    g_Enabled = enabled;
    ResetMotionBlurHistory();
    Log("Motion blur: %s", enabled ? "enabled" : "disabled");
}

float GetMotionBlurIntensity() {
    return g_Intensity;
}

void SetMotionBlurIntensity(float intensity) {
    g_Intensity = std::clamp(intensity, kMinIntensity, kMaxIntensity);
}

bool IsMotionBlurCameraScalingEnabled() {
    return g_CameraScaling;
}

void SetMotionBlurCameraScalingEnabled(bool enabled) {
    g_CameraScaling = enabled;
}

bool ShouldApplyMotionBlur(bool menuOpen) {
    return g_Enabled && !menuOpen && input::IsInWorld();
}

void ResetMotionBlurHistory() {
    g_Gpu.historyValid = false;
    g_MotionFactorSmooth = 0.0f;
}

// ---------------------------------------------------------------------------
// Render pass
// ---------------------------------------------------------------------------

bool ApplyMotionBlur(ID3D12GraphicsCommandList* cmdList, ID3D12Device* device, ID3D12DescriptorHeap* srvHeap,
                     ID3D12Resource* backBuffer, const D3D12_CPU_DESCRIPTOR_HANDLE& backBufferRtv, UINT width,
                     UINT height, DXGI_FORMAT format) {
    if (cmdList == nullptr || device == nullptr || srvHeap == nullptr || backBuffer == nullptr ||
        backBufferRtv.ptr == 0 || width == 0 || height == 0 || format == DXGI_FORMAT_UNKNOWN) {
        return false;
    }
    if (g_Gpu.pipelineFailed) {
        return false;
    }
    if (!EnsureBlurPipeline(device, format)) {
        g_Gpu.pipelineFailed = true; // do not retry the compile every frame
        return false;
    }
    if (!EnsureAccumulationTextures(device, srvHeap, width, height, format)) {
        return false;
    }

    // Frame delta time, clamped so hitches can never collapse the trail to a
    // single frame or freeze it into a permanent ghost.
    double deltaTime = 1.0 / 60.0;
    if (!g_QpcInitialized) {
        QueryPerformanceFrequency(&g_QpcFrequency);
        g_QpcInitialized = true;
    } else if (g_QpcFrequency.QuadPart > 0) {
        LARGE_INTEGER now = {};
        QueryPerformanceCounter(&now);
        const double elapsed = static_cast<double>(now.QuadPart - g_LastFrameQpc.QuadPart) /
                               static_cast<double>(g_QpcFrequency.QuadPart);
        deltaTime = std::clamp(elapsed, 0.001, 0.25);
    }
    QueryPerformanceCounter(&g_LastFrameQpc);

    // Effective intensity: optionally scaled by the smoothed camera turn
    // velocity so fast flicks smear while standing still stays crisp. The
    // mouse delta is consumed every frame even when scaling is off so stale
    // movement never accumulates into a burst when the toggle is re-enabled.
    long dx = 0;
    long dy = 0;
    input::ConsumeRawMouseDelta(dx, dy);
    float intensity = g_Intensity;
    if (g_CameraScaling) {
        const double dxSq = static_cast<double>(dx) * static_cast<double>(dx);
        const double dySq = static_cast<double>(dy) * static_cast<double>(dy);
        const float speed = static_cast<float>(std::sqrt(dxSq + dySq) / std::max(deltaTime, 0.0001));
        const float target = std::clamp(speed / kCameraFullSpeedPxPerSec, 0.0f, 1.0f);
        const float rate = std::min(1.0f, static_cast<float>(deltaTime) * kCameraSmoothingPerSec);
        g_MotionFactorSmooth += (target - g_MotionFactorSmooth) * rate;
        intensity *= g_MotionFactorSmooth;
    } else {
        g_MotionFactorSmooth = 0.0f;
    }

    // History weight this frame. Without valid history the pass seeds the
    // accumulation buffer with the untouched current frame.
    const bool hasHistory = g_Gpu.historyValid;
    const float historyWeight = hasHistory ? ComputeHistoryWeight(intensity, deltaTime) : 0.0f;
    const float linearSwapChain =
        (format == DXGI_FORMAT_R16G16B16A16_FLOAT || format == DXGI_FORMAT_R32G32B32A32_FLOAT) ? 1.0f : 0.0f;

    const int historyIndex = g_Gpu.historyIndex;
    const int scratchIndex = 1 - historyIndex;
    ID3D12Resource* const scratch = g_Gpu.tex[scratchIndex];

    // SRV for this frame's back buffer. Safe to rewrite: the overlay waited
    // for its previous GPU submission before recording this command list.
    D3D12_SHADER_RESOURCE_VIEW_DESC bbSrvDesc = {};
    bbSrvDesc.Format = format;
    bbSrvDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    bbSrvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    bbSrvDesc.Texture2D.MipLevels = 1;
    device->CreateShaderResourceView(backBuffer, &bbSrvDesc, g_Gpu.backBufferSrvCpu);

    // Pass 1 barriers: back buffer RENDER_TARGET -> SRV (sampled), scratch
    // SRV -> RENDER_TARGET (destination). The history stays in SRV state.
    D3D12_RESOURCE_BARRIER prePassBarriers[2] = {};
    prePassBarriers[0].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    prePassBarriers[0].Transition.pResource = backBuffer;
    prePassBarriers[0].Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
    prePassBarriers[0].Transition.StateAfter = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    prePassBarriers[0].Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    prePassBarriers[1].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    prePassBarriers[1].Transition.pResource = scratch;
    prePassBarriers[1].Transition.StateBefore = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    prePassBarriers[1].Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
    prePassBarriers[1].Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    cmdList->ResourceBarrier(2, prePassBarriers);

    D3D12_VIEWPORT viewport = {};
    viewport.Width = static_cast<float>(width);
    viewport.Height = static_cast<float>(height);
    viewport.MaxDepth = 1.0f;
    D3D12_RECT scissor = { 0, 0, static_cast<LONG>(width), static_cast<LONG>(height) };
    cmdList->RSSetViewports(1, &viewport);
    cmdList->RSSetScissorRects(1, &scissor);
    cmdList->SetDescriptorHeaps(1, &srvHeap);
    cmdList->SetGraphicsRootSignature(g_Gpu.rootSig);
    cmdList->SetPipelineState(g_Gpu.pso);
    cmdList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

    // Pass 1: blended = lerp(current, history, historyWeight) -> scratch.
    cmdList->OMSetRenderTargets(1, &g_Gpu.rtvCpu[scratchIndex], FALSE, nullptr);
    const float pass1Constants[4] = { historyWeight, linearSwapChain, 0.0f, hasHistory ? 1.0f : 0.0f };
    cmdList->SetGraphicsRoot32BitConstants(0, 4, pass1Constants, 0);
    cmdList->SetGraphicsRootDescriptorTable(1, g_Gpu.backBufferSrvGpu);
    cmdList->SetGraphicsRootDescriptorTable(2, g_Gpu.texSrvGpu[historyIndex]);
    cmdList->DrawInstanced(3, 1, 0, 0);

    // Between the passes: scratch RENDER_TARGET -> SRV (it is sampled next),
    // back buffer SRV -> RENDER_TARGET (it receives the blend). Draw order
    // within the list guarantees pass 1 finished reading/writing first.
    D3D12_RESOURCE_BARRIER midPassBarriers[2] = {};
    midPassBarriers[0].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    midPassBarriers[0].Transition.pResource = scratch;
    midPassBarriers[0].Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
    midPassBarriers[0].Transition.StateAfter = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    midPassBarriers[0].Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    midPassBarriers[1].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    midPassBarriers[1].Transition.pResource = backBuffer;
    midPassBarriers[1].Transition.StateBefore = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    midPassBarriers[1].Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
    midPassBarriers[1].Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    cmdList->ResourceBarrier(2, midPassBarriers);

    // Pass 2: copy the blend (scratch) back over the back buffer with exact
    // pixel Loads. Copy mode lets the same PSO do it without a CopyResource
    // (one PSO, two fullscreen draws, tiled-GPU friendly under D3DMetal).
    cmdList->OMSetRenderTargets(1, &backBufferRtv, FALSE, nullptr);
    const float pass2Constants[4] = { 0.0f, linearSwapChain, 1.0f, 0.0f };
    cmdList->SetGraphicsRoot32BitConstants(0, 4, pass2Constants, 0);
    cmdList->SetGraphicsRootDescriptorTable(1, g_Gpu.texSrvGpu[scratchIndex]);
    cmdList->SetGraphicsRootDescriptorTable(2, g_Gpu.texSrvGpu[scratchIndex]);
    cmdList->DrawInstanced(3, 1, 0, 0);

    // The scratch now holds the freshest blend: it becomes the next history.
    // Both textures rest in PIXEL_SHADER_RESOURCE, matching next frame's
    // expectations, and the back buffer is back in RENDER_TARGET for the UI.
    g_Gpu.historyIndex = scratchIndex;
    g_Gpu.historyValid = true;
    return true;
}

void ReleaseMotionBlurResources(bool releasePipeline) {
    ReleaseTexturesOnly();
    if (g_Gpu.backBufferSrvAllocated) {
        aetherium::FreeOverlaySrvSlot(g_Gpu.backBufferSrvCpu);
        g_Gpu.backBufferSrvCpu = {};
        g_Gpu.backBufferSrvGpu = {};
        g_Gpu.backBufferSrvAllocated = false;
    }
    if (releasePipeline) {
        if (g_Gpu.pso != nullptr) {
            g_Gpu.pso->Release();
            g_Gpu.pso = nullptr;
        }
        if (g_Gpu.rootSig != nullptr) {
            g_Gpu.rootSig->Release();
            g_Gpu.rootSig = nullptr;
        }
        g_Gpu.psoDevice = nullptr;
        g_Gpu.psoFormat = DXGI_FORMAT_UNKNOWN;
        g_Gpu.pipelineFailed = false;
    }
}

} // namespace aetherium::render
