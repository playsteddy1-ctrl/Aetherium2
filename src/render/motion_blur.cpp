// Motion Blur - pure DirectX 12 temporal frame accumulation.
//
// Ported from sh-ayu/MotionBlur (MIT License, Copyright (c) 2026 sh-ayu,
// https://github.com/sh-ayu/MotionBlur). The standalone D3D12 renderer
// (root signature, PSO, HLSL shader, history back-buffer copy and barrier
// transitions) is adapted to Aetherium's captured ID3D12Device and DIRECT
// queue, running inside RenderOverlay before the ClickGUI / HUD UI draw.
// LeviLamina / xmake / ModMenuBE dependencies are stripped.

#include "render/motion_blur.h"

#include "input.h"
#include "log.h"

#include <d3dcompiler.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <mutex>
#include <string>

namespace aetherium::render {
namespace {

// ---------------------------------------------------------------------------
// Settings + JSON config persistence
// ---------------------------------------------------------------------------

// Defaults match the spec: master toggle off, 50% strength (as in
// sh-ayu/MotionBlur), only-while-in-world on.
bool g_Enabled = false;
int g_Strength = 50;
bool g_OnlyWhilePlaying = true;

constexpr int kMaxStrength = 90;

// Exact shader/HLSL from sh-ayu/MotionBlur: integer pixel loads, squared-space
// blend for UNORM swap chains, linear for FP16.
constexpr char kShader[] = R"(
Texture2D<float4> gCur  : register(t0);
Texture2D<float4> gHist : register(t1);
cbuffer Params : register(b0) { float gWeight; float gLinear; float2 gPad; };

float4 VSMain(uint id : SV_VertexID) : SV_Position {
    float2 uv = float2((id << 1) & 2, id & 2);
    return float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}

float4 PSMain(float4 pos : SV_Position) : SV_Target {
    int3   p = int3(pos.xy, 0);
    float4 c = gCur.Load(p);
    float3 h = gHist.Load(p).rgb;
    float3 o = gLinear > 0.5 ? lerp(c.rgb, h, gWeight)
                             : sqrt(lerp(c.rgb * c.rgb, h * h, gWeight));
    return float4(o, c.a);
}
)";

// Weight of the accumulated history for a frame that took `frameSeconds`.
// strength/100 is the weight at 60 FPS; w = s^(60*dt) keeps the decay per
// second constant (identical trail length at 60 / 120 / 240 FPS).
float HistoryWeight(int strengthPercent, double frameSeconds) {
    const int clamped = std::clamp(strengthPercent, 0, kMaxStrength);
    const double s = clamped / 100.0;
    if (s <= 0.0) {
        return 0.0f;
    }
    const double dt = std::clamp(frameSeconds, 1.0 / 1000.0, 0.1);
    return static_cast<float>(std::pow(s, 60.0 * dt));
}

std::wstring ConfigPath() {
    wchar_t localAppData[MAX_PATH] = {};
    const DWORD length = GetEnvironmentVariableW(L"LOCALAPPDATA", localAppData, MAX_PATH);
    if (length > 0 && length < MAX_PATH) {
        std::wstring dir(localAppData);
        dir += L"\\Aetherium";
        CreateDirectoryW(dir.c_str(), nullptr);
        return dir + L"\\config.json";
    }
    wchar_t tempPath[MAX_PATH] = {};
    const DWORD tempLength = GetTempPathW(MAX_PATH, tempPath);
    if (tempLength > 0 && tempLength < MAX_PATH) {
        std::wstring path(tempPath);
        return path + L"Aetherium.json";
    }
    return L"Aetherium.json";
}

// Minimal JSON value extraction for our own flat keys. The config file is
// written by SaveConfig() below, so a full parser is unnecessary.
bool FindJsonValue(const std::string& text, const char* key, std::string& value) {
    const std::string needle = std::string("\"") + key + "\"";
    size_t pos = text.find(needle);
    while (pos != std::string::npos) {
        pos += needle.size();
        while (pos < text.size() && (text[pos] == ' ' || text[pos] == '\t' || text[pos] == '\r' || text[pos] == '\n')) {
            ++pos;
        }
        if (pos >= text.size() || text[pos] != ':') {
            pos = text.find(needle, pos);
            continue;
        }
        ++pos;
        while (pos < text.size() && (text[pos] == ' ' || text[pos] == '\t' || text[pos] == '\r' || text[pos] == '\n')) {
            ++pos;
        }
        const size_t start = pos;
        while (pos < text.size() && text[pos] != ',' && text[pos] != '}' && text[pos] != '\n' && text[pos] != '\r') {
            ++pos;
        }
        size_t end = pos;
        while (end > start && (text[end - 1] == ' ' || text[end - 1] == '\t')) {
            --end;
        }
        if (end > start) {
            value = text.substr(start, end - start);
            return true;
        }
        pos = text.find(needle, pos);
    }
    return false;
}

void LoadConfigOnce() {
    static std::once_flag once;
    std::call_once(once, []() {
        const std::wstring path = ConfigPath();
        std::ifstream file(path.c_str(), std::ios::binary);
        if (!file.is_open()) {
            return; // first run: keep defaults
        }
        std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        file.close();

        std::string value;
        if (FindJsonValue(text, "motion_blur_enabled", value)) {
            g_Enabled = value == "true";
        }
        if (FindJsonValue(text, "motion_blur_strength", value)) {
            try {
                g_Strength = std::clamp(std::stoi(value), 0, kMaxStrength);
            } catch (...) {
                g_Strength = 50;
            }
        }
        if (FindJsonValue(text, "motion_blur_only_while_playing", value)) {
            g_OnlyWhilePlaying = value == "true";
        }
        Log("Motion blur: loaded config (enabled=%d strength=%d onlyWhilePlaying=%d)", g_Enabled ? 1 : 0,
            g_Strength, g_OnlyWhilePlaying ? 1 : 0);
    });
}

void SaveConfig() {
    const std::wstring path = ConfigPath();
    std::ofstream file(path.c_str(), std::ios::binary | std::ios::trunc);
    if (!file.is_open()) {
        Log("Motion blur: could not write config");
        return;
    }
    file << "{\n"
         << "  \"motion_blur_enabled\": " << (g_Enabled ? "true" : "false") << ",\n"
         << "  \"motion_blur_strength\": " << g_Strength << ",\n"
         << "  \"motion_blur_only_while_playing\": " << (g_OnlyWhilePlaying ? "true" : "false") << "\n"
         << "}\n";
    file.close();
}

// ---------------------------------------------------------------------------
// GPU state (device-bound pipeline objects + swap-chain-sized history)
// ---------------------------------------------------------------------------

struct MotionBlurGpu {
    ID3D12Device* device = nullptr;

    ID3D12RootSignature* rootSig = nullptr;
    ID3D12PipelineState* pso = nullptr;
    DXGI_FORMAT psoFormat = DXGI_FORMAT_UNKNOWN;

    // Private shader-visible heap with the two SRVs (cur = t0, hist = t1) in
    // one contiguous descriptor table, matching the reference root signature.
    ID3D12DescriptorHeap* srvHeap = nullptr;
    UINT srvStride = 0;

    // Current frame copy and history accumulation, matching the swap chain's
    // exact format and resolution. Created in COPY_DEST like the reference.
    ID3D12Resource* cur = nullptr;
    ID3D12Resource* hist = nullptr;
    D3D12_RESOURCE_STATES curState = D3D12_RESOURCE_STATE_COPY_DEST;
    D3D12_RESOURCE_STATES histState = D3D12_RESOURCE_STATE_COPY_DEST;
    UINT width = 0;
    UINT height = 0;
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;

    bool historyValid = false;
    LARGE_INTEGER lastTime = {};

    bool failed = false; // do not retry a broken pipeline every frame
};

MotionBlurGpu g_Gpu;

ID3DBlob* g_VS = nullptr;
ID3DBlob* g_PS = nullptr;

void SafeReleaseResource(ID3D12Resource*& resource) {
    if (resource != nullptr) {
        resource->Release();
        resource = nullptr;
    }
}

void ReleaseTargets() {
    SafeReleaseResource(g_Gpu.cur);
    SafeReleaseResource(g_Gpu.hist);
    g_Gpu.curState = D3D12_RESOURCE_STATE_COPY_DEST;
    g_Gpu.histState = D3D12_RESOURCE_STATE_COPY_DEST;
    g_Gpu.width = 0;
    g_Gpu.height = 0;
    g_Gpu.format = DXGI_FORMAT_UNKNOWN;
    g_Gpu.historyValid = false;
    g_Gpu.lastTime = {};
}

bool CompileShaders() {
    if (g_VS != nullptr && g_PS != nullptr) {
        return true;
    }
    auto compile = [](const char* entry, const char* target, ID3DBlob** out) {
        ID3DBlob* errors = nullptr;
        const HRESULT hr = D3DCompile(kShader, sizeof(kShader) - 1, "MotionBlur", nullptr, nullptr, entry, target,
                                      D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, out, &errors);
        if (FAILED(hr)) {
            Log("Motion blur: shader compile failed (%s): %s", entry,
                errors != nullptr ? static_cast<const char*>(errors->GetBufferPointer()) : "unknown error");
            if (errors != nullptr) {
                errors->Release();
            }
            return false;
        }
        if (errors != nullptr) {
            errors->Release();
        }
        return true;
    };
    return compile("VSMain", "vs_5_0", &g_VS) && compile("PSMain", "ps_5_0", &g_PS);
}

void ReleaseDeviceObjects() {
    if (g_Gpu.pso != nullptr) {
        g_Gpu.pso->Release();
        g_Gpu.pso = nullptr;
    }
    if (g_Gpu.rootSig != nullptr) {
        g_Gpu.rootSig->Release();
        g_Gpu.rootSig = nullptr;
    }
    if (g_Gpu.srvHeap != nullptr) {
        g_Gpu.srvHeap->Release();
        g_Gpu.srvHeap = nullptr;
    }
    g_Gpu.srvStride = 0;
    g_Gpu.device = nullptr;
    g_Gpu.psoFormat = DXGI_FORMAT_UNKNOWN;
    g_Gpu.failed = false;
}

bool CreatePipeline(ID3D12Device* device, DXGI_FORMAT format) {
    D3D12_GRAPHICS_PIPELINE_STATE_DESC desc = {};
    desc.pRootSignature = g_Gpu.rootSig;
    desc.VS = { g_VS->GetBufferPointer(), g_VS->GetBufferSize() };
    desc.PS = { g_PS->GetBufferPointer(), g_PS->GetBufferSize() };

    D3D12_RENDER_TARGET_BLEND_DESC& blend = desc.BlendState.RenderTarget[0];
    blend.BlendEnable = FALSE;
    blend.SrcBlend = D3D12_BLEND_ONE;
    blend.DestBlend = D3D12_BLEND_ZERO;
    blend.BlendOp = D3D12_BLEND_OP_ADD;
    blend.SrcBlendAlpha = D3D12_BLEND_ONE;
    blend.DestBlendAlpha = D3D12_BLEND_ZERO;
    blend.BlendOpAlpha = D3D12_BLEND_OP_ADD;
    blend.LogicOp = D3D12_LOGIC_OP_NOOP;
    blend.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;

    desc.SampleMask = UINT_MAX;
    desc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    desc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    desc.RasterizerState.DepthClipEnable = TRUE;
    desc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    desc.NumRenderTargets = 1;
    desc.RTVFormats[0] = format;
    desc.SampleDesc.Count = 1;
    desc.DepthStencilState.DepthEnable = FALSE;
    desc.DepthStencilState.StencilEnable = FALSE;

    if (g_Gpu.pso != nullptr) {
        g_Gpu.pso->Release();
        g_Gpu.pso = nullptr;
    }
    const HRESULT hr = device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&g_Gpu.pso));
    if (FAILED(hr) || g_Gpu.pso == nullptr) {
        Log("Motion blur: CreateGraphicsPipelineState failed for format %d: 0x%08lX", static_cast<int>(format), hr);
        return false;
    }
    g_Gpu.psoFormat = format;
    return true;
}

bool EnsureDeviceObjects(ID3D12Device* device, DXGI_FORMAT format) {
    if (device == nullptr || format == DXGI_FORMAT_UNKNOWN) {
        return false;
    }
    if (g_Gpu.device != nullptr && g_Gpu.device != device) {
        // Device changed: drop everything bound to the old device.
        ReleaseTargets();
        ReleaseDeviceObjects();
    }
    if (g_Gpu.device == nullptr) {
        g_Gpu.device = device;
    }
    if (!CompileShaders()) {
        return false;
    }

    if (g_Gpu.srvHeap == nullptr) {
        D3D12_DESCRIPTOR_HEAP_DESC srv = {};
        srv.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
        srv.NumDescriptors = 2;
        srv.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        const HRESULT hr = device->CreateDescriptorHeap(&srv, IID_PPV_ARGS(&g_Gpu.srvHeap));
        if (FAILED(hr) || g_Gpu.srvHeap == nullptr) {
            Log("Motion blur: could not create descriptor heap: 0x%08lX", hr);
            return false;
        }
        g_Gpu.srvStride = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    }

    if (g_Gpu.rootSig == nullptr) {
        // Exact reference root signature: one descriptor table holding the two
        // SRVs (t0 = current, t1 = history) plus 4 root constants for the
        // blend params. No samplers (the shader uses Texture.Load).
        D3D12_DESCRIPTOR_RANGE range = {};
        range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        range.NumDescriptors = 2;
        range.BaseShaderRegister = 0;
        range.RegisterSpace = 0;
        range.OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;

        D3D12_ROOT_PARAMETER params[2] = {};
        params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[0].DescriptorTable.NumDescriptorRanges = 1;
        params[0].DescriptorTable.pDescriptorRanges = &range;
        params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        params[1].Constants.ShaderRegister = 0;
        params[1].Constants.RegisterSpace = 0;
        params[1].Constants.Num32BitValues = 4;
        params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

        D3D12_ROOT_SIGNATURE_DESC rsDesc = {};
        rsDesc.NumParameters = 2;
        rsDesc.pParameters = params;
        rsDesc.NumStaticSamplers = 0;
        rsDesc.pStaticSamplers = nullptr;
        rsDesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_NONE;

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

    if (g_Gpu.pso == nullptr || g_Gpu.psoFormat != format) {
        if (!CreatePipeline(device, format)) {
            return false;
        }
        Log("Motion blur: pipeline ready (format=%d)", static_cast<int>(format));
    }
    return true;
}

bool EnsureTargets(ID3D12Device* device, UINT width, UINT height, DXGI_FORMAT format) {
    if (g_Gpu.cur != nullptr && g_Gpu.hist != nullptr && g_Gpu.width == width && g_Gpu.height == height &&
        g_Gpu.format == format) {
        return true;
    }
    ReleaseTargets();

    D3D12_HEAP_PROPERTIES heap = {};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC desc = {};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = width;
    desc.Height = height;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.Format = format;
    desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    desc.Flags = D3D12_RESOURCE_FLAG_NONE;

    for (ID3D12Resource** target : { &g_Gpu.cur, &g_Gpu.hist }) {
        const HRESULT hr = device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                                                           D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                                           IID_PPV_ARGS(target));
        if (FAILED(hr) || *target == nullptr) {
            Log("Motion blur: could not create %ux%u blur texture (format %d): 0x%08lX", width, height,
                static_cast<int>(format), hr);
            ReleaseTargets();
            return false;
        }
    }

    D3D12_SHADER_RESOURCE_VIEW_DESC srv = {};
    srv.Format = format;
    srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srv.Texture2D.MipLevels = 1;
    D3D12_CPU_DESCRIPTOR_HANDLE handle = g_Gpu.srvHeap->GetCPUDescriptorHandleForHeapStart();
    device->CreateShaderResourceView(g_Gpu.cur, &srv, handle);
    handle.ptr += g_Gpu.srvStride;
    device->CreateShaderResourceView(g_Gpu.hist, &srv, handle);

    g_Gpu.curState = D3D12_RESOURCE_STATE_COPY_DEST;
    g_Gpu.histState = D3D12_RESOURCE_STATE_COPY_DEST;
    g_Gpu.width = width;
    g_Gpu.height = height;
    g_Gpu.format = format;
    g_Gpu.historyValid = false;
    g_Gpu.lastTime = {};
    Log("Motion blur: targets ready (%ux%u, format=%d)", width, height, static_cast<int>(format));
    return true;
}

// Compact barrier helper matching the reference's state-transition pattern.
void Barrier(ID3D12GraphicsCommandList* list, ID3D12Resource* resource, D3D12_RESOURCE_STATES before,
             D3D12_RESOURCE_STATES after) {
    if (before == after) {
        return;
    }
    D3D12_RESOURCE_BARRIER barrier = {};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Flags = D3D12_RESOURCE_BARRIER_FLAG_NONE;
    barrier.Transition.pResource = resource;
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    barrier.Transition.StateBefore = before;
    barrier.Transition.StateAfter = after;
    list->ResourceBarrier(1, &barrier);
}

} // namespace

// ---------------------------------------------------------------------------
// Settings API
// ---------------------------------------------------------------------------

bool IsMotionBlurEnabled() {
    LoadConfigOnce();
    return g_Enabled;
}

void SetMotionBlurEnabled(bool enabled) {
    LoadConfigOnce();
    if (g_Enabled == enabled) {
        return;
    }
    g_Enabled = enabled;
    ResetMotionBlurHistory();
    SaveConfig();
    Log("Motion blur: %s", enabled ? "enabled" : "disabled");
}

int GetMotionBlurStrength() {
    LoadConfigOnce();
    return g_Strength;
}

void SetMotionBlurStrength(int percent) {
    LoadConfigOnce();
    const int clamped = std::clamp(percent, 0, kMaxStrength);
    if (g_Strength == clamped) {
        return;
    }
    g_Strength = clamped;
    SaveConfig();
}

bool IsMotionBlurOnlyWhilePlaying() {
    LoadConfigOnce();
    return g_OnlyWhilePlaying;
}

void SetMotionBlurOnlyWhilePlaying(bool onlyWhilePlaying) {
    LoadConfigOnce();
    if (g_OnlyWhilePlaying == onlyWhilePlaying) {
        return;
    }
    g_OnlyWhilePlaying = onlyWhilePlaying;
    ResetMotionBlurHistory();
    SaveConfig();
}

bool ShouldApplyMotionBlur(bool menuOpen) {
    LoadConfigOnce();
    if (!g_Enabled || g_Strength <= 0) {
        return false;
    }
    if (g_OnlyWhilePlaying) {
        return !menuOpen && input::IsInWorld();
    }
    return true;
}

void ResetMotionBlurHistory() {
    g_Gpu.historyValid = false;
    g_Gpu.lastTime = {};
}

// ---------------------------------------------------------------------------
// Render pass
// ---------------------------------------------------------------------------

bool ApplyMotionBlur(ID3D12GraphicsCommandList* cmdList, ID3D12Device* device, ID3D12Resource* backBuffer,
                     const D3D12_CPU_DESCRIPTOR_HANDLE& backBufferRtv, UINT width, UINT height, DXGI_FORMAT format) {
    if (cmdList == nullptr || device == nullptr || backBuffer == nullptr || backBufferRtv.ptr == 0 || width == 0 ||
        height == 0 || format == DXGI_FORMAT_UNKNOWN) {
        return false;
    }
    if (g_Gpu.failed) {
        return false;
    }
    if (!EnsureDeviceObjects(device, format)) {
        g_Gpu.failed = true;
        return false;
    }
    if (!EnsureTargets(device, width, height, format)) {
        return false;
    }

    LoadConfigOnce();

    LARGE_INTEGER now = {};
    LARGE_INTEGER freq = {};
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&freq);
    double frameSeconds = 1.0 / 60.0;
    if (g_Gpu.lastTime.QuadPart != 0 && freq.QuadPart > 0) {
        frameSeconds = static_cast<double>(now.QuadPart - g_Gpu.lastTime.QuadPart) /
                       static_cast<double>(freq.QuadPart);
    }
    g_Gpu.lastTime = now;

    const D3D12_RESOURCE_STATES RT = D3D12_RESOURCE_STATE_RENDER_TARGET;
    const D3D12_RESOURCE_STATES CS = D3D12_RESOURCE_STATE_COPY_SOURCE;
    const D3D12_RESOURCE_STATES CD = D3D12_RESOURCE_STATE_COPY_DEST;
    const D3D12_RESOURCE_STATES SR = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;

    if (g_Gpu.historyValid) {
        // Copy the untouched current frame into `cur`, then blend `cur` and
        // `hist` back into the back buffer (squared-space for UNORM, linear
        // for FP16), then copy the blended result into the history texture.
        Barrier(cmdList, backBuffer, RT, CS);
        Barrier(cmdList, g_Gpu.cur, g_Gpu.curState, CD);
        cmdList->CopyResource(g_Gpu.cur, backBuffer);

        Barrier(cmdList, backBuffer, CS, RT);
        Barrier(cmdList, g_Gpu.cur, CD, SR);
        Barrier(cmdList, g_Gpu.hist, g_Gpu.histState, SR);
        g_Gpu.curState = SR;
        g_Gpu.histState = SR;

        const float weight = HistoryWeight(g_Strength, frameSeconds);
        const float params[4] = { weight, format == DXGI_FORMAT_R16G16B16A16_FLOAT ? 1.0f : 0.0f, 0.0f, 0.0f };
        ID3D12DescriptorHeap* heaps[] = { g_Gpu.srvHeap };
        const D3D12_VIEWPORT viewport = { 0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height),
                                          0.0f, 1.0f };
        const D3D12_RECT scissor = { 0, 0, static_cast<LONG>(width), static_cast<LONG>(height) };

        cmdList->SetGraphicsRootSignature(g_Gpu.rootSig);
        cmdList->SetPipelineState(g_Gpu.pso);
        cmdList->SetDescriptorHeaps(1, heaps);
        cmdList->SetGraphicsRootDescriptorTable(0, g_Gpu.srvHeap->GetGPUDescriptorHandleForHeapStart());
        cmdList->SetGraphicsRoot32BitConstants(1, 4, params, 0);
        cmdList->RSSetViewports(1, &viewport);
        cmdList->RSSetScissorRects(1, &scissor);
        cmdList->OMSetRenderTargets(1, &backBufferRtv, FALSE, nullptr);
        cmdList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        cmdList->DrawInstanced(3, 1, 0, 0);

        Barrier(cmdList, backBuffer, RT, CS);
        Barrier(cmdList, g_Gpu.hist, SR, CD);
        cmdList->CopyResource(g_Gpu.hist, backBuffer);
        Barrier(cmdList, backBuffer, CS, RT);
        Barrier(cmdList, g_Gpu.hist, CD, SR);
        g_Gpu.histState = SR;
    } else {
        // First frame (or after a reset/resize): seed history with the
        // current frame; no blend yet.
        Barrier(cmdList, backBuffer, RT, CS);
        Barrier(cmdList, g_Gpu.hist, g_Gpu.histState, CD);
        cmdList->CopyResource(g_Gpu.hist, backBuffer);
        Barrier(cmdList, backBuffer, CS, RT);
        Barrier(cmdList, g_Gpu.hist, CD, SR);
        g_Gpu.histState = SR;
    }

    g_Gpu.historyValid = true;
    return true;
}

void ReleaseMotionBlurResources(bool releasePipeline) {
    ReleaseTargets();
    if (releasePipeline) {
        ReleaseDeviceObjects();
    }
}

} // namespace aetherium::render
