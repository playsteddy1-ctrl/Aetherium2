# Aetherium Client

A C++20 **DirectX 12 + Dear ImGui** overlay DLL built for 64-bit Windows and designed to behave well under
**Blockintosh / GPTK 4 (D3DMetal)** as well as native Windows DX12 games.

This first milestone is a rock-solid overlay foundation: native DX12 rendering, swap-chain hooks, reliable input,
the 8-second injection confirmation pill and the **Crimson & Silver** translucent glass ClickGUI. Modules will be
added one by one on top of this base.

---

## What is included

| Area | Implementation |
| --- | --- |
| Build | `CMakeLists.txt` produces `Aetherium.dll` (x64). Dependencies are fetched with `FetchContent` (no submodules). |
| Dependencies | `ocornut/imgui` `v1.91.8` (core + `imgui_impl_win32` + `imgui_impl_dx12`), `TsudaKageyu/minhook` `v1.3.4`. |
| Graphics libs | Strictly `d3d12.lib`, `dxgi.lib`, `d3dcompiler.lib`. No Direct2D, DirectWrite or D3D11On12. |
| Present hooks | MinHook on `IDXGISwapChain::Present` (vtable 8) **and** `IDXGISwapChain1::Present1` (vtable 22), both routed into one `RenderOverlay(IDXGISwapChain3*)`. |
| Frame dedup | Nested-forwarding guard in the detours plus a per-frame `(swapchain, back-buffer index, time window)` guard in `RenderOverlay`. |
| Queue capture | `ID3D12CommandQueue::ExecuteCommandLists` (vtable 10) captures only queues whose `GetDesc().Type == D3D12_COMMAND_LIST_TYPE_DIRECT`. |
| Resize safety | `ResizeBuffers` (vtable 13) and `ResizeBuffers1` (vtable 39) wait for overlay GPU work, release every back-buffer reference, forward the resize, then recreate RTVs (and rebuild format-dependent backend state if the format changed). |
| Fullscreen / swap-chain recreation | Many DX12 titles (Minecraft Bedrock / RenderDragon included) destroy and recreate the window + swap chain when switching to or from fullscreen. The overlay requires the new swap chain to present twice, then migrates RTVs, the HWND subclass, the Win32 backend, the DX12 backend and (if needed) the whole device onto it. The `L` keybind also accepts any foreground window owned by the game process. |
| Heap safety | Overlay commands execute on the game's DIRECT queue and are fenced; the allocator is only reset after the fence completes. A shader-visible `CBV_SRV_UAV` descriptor heap is bound with `SetDescriptorHeaps` immediately before `ImGui_ImplDX12_RenderDrawData`. |
| Keybind | Edge-triggered `GetAsyncKeyState('L')` with previous-state tracking, gated by the tracked game window or any foreground window owned by the game process. |
| Mouse capture | While the ClickGUI is open: cursor is kept visible via a net-zero `ShowCursor(TRUE)` probe, `ClipCursor(nullptr)`, arrow cursor on `WM_SETCURSOR`, and mouse / raw-input messages are fed to ImGui and swallowed before reaching the game. |
| UI | Crimson & Silver glass ClickGUI with **Performance / PvP / QoL / HUD** tabs, an animated **Test Toggle**, and a draggable **Glass Opacity** slider. The embedded Aetherium "A" logo (160x120 RGBA8, raw pixels in `src/logo_data.cpp`, no image decoder dependency) is uploaded as a D3D12 texture and shown in the header, placeholder cards and confirmation pill. |
| HUD modules | **Keystrokes** (HUD tab toggle, enabled by default): glass widget showing **W / A / S / D**, **Shift** (left or right) and **Space**, with keys lighting up crimson while held. Defaults to the bottom-right corner; while the ClickGUI is open (cursor free) it can be dragged anywhere on screen (crimson outline on hover/capture) and its normalized position scales with resolution / fullscreen changes. |
| Confirmation badge | Translucent top-left pill `Aetherium Client [Press L]` for the first 8 seconds after injection (fades out in the last 0.75 s). |
| CI | `.github/workflows/build.yml` builds `Aetherium.dll` in Release on `windows-latest` and uploads it as the `Aetherium.dll` artifact on every push. |

---

## Build

### GitHub Actions (recommended)

Every push runs `.github/workflows/build.yml`. Open the workflow run and download the **`Aetherium.dll`** artifact.

### Local Windows build

Requirements: Visual Studio 2022 (Desktop development with C++), CMake 3.20+ and Git.

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --parallel
```

The DLL is written to `build/bin/Aetherium.dll` for every generator and configuration.

> MinHook's CMake file predates CMake 4's minimum policy floor; `CMakeLists.txt` lifts
> `CMAKE_POLICY_VERSION_MINIMUM` to `3.5` automatically for fetched dependencies.

---

## Usage

1. Start the DX12 game (for example Minecraft Bedrock / `Minecraft.Windows.exe`).
2. Inject `Aetherium.dll` with your injector of choice.
3. Within the first 8 seconds a small translucent pill appears in the top-left corner:
   `Aetherium Client [Press L]`. This confirms the Present hook and overlay renderer are live.
4. Press **L** (while the game window is in the foreground) to open or close the ClickGUI.
   - With the ClickGUI open the OS cursor is visible and unlocked.
   - Mouse clicks, wheel and raw mouse input are consumed by the UI and do not reach the game.
5. In the **Performance** tab:
   - **Test Toggle** switches between `Active` and `Disabled`.
   - **Glass Opacity** drags smoothly from `0.25` to `0.80` and immediately changes the smoked-glass tint.
   - **HUD** hosts the **Keystrokes** module toggle (enabled by default) and renders the WASD / Shift / Space widget (bottom-right by default; drag it while the ClickGUI is open to move it).
   - **PvP** and **QoL** tabs are wired up with placeholder cards, ready for modules.

### Diagnostics

Hook and overlay milestones are written to both `OutputDebugStringA` and `%TEMP%\Aetherium.log`, for example:

```
[Aetherium 12:00:01.123] Hook queued: IDXGISwapChain::Present (...)
...
[Aetherium 12:00:01.200] Present, Present1, ResizeBuffers, ResizeBuffers1 and ExecuteCommandLists hooks are active
[Aetherium 12:00:02.001] Captured DIRECT graphics queue 00007FF6... (device 00007FF6...)
[Aetherium 12:00:02.050] Overlay ready: swapChain=... hwnd=... format=28 buffers=2 queue=...
[Aetherium 12:00:02.051] Logo texture ready (160x120, SRV gpu=...)
```

When the game switches to fullscreen and recreates its swap chain, the log shows
`Rebind: migrating overlay ...` followed by `Rebind complete: overlay active on new swap chain`. If the game creates a
new D3D12 device, a DIRECT queue for that device is captured first (`Captured newer DIRECT graphics queue ...`).
If the game presents a swap chain on a different device than the captured DIRECT queue, the overlay logs it and
stays inactive rather than rendering unsafely.

---

## Project layout

```
CMakeLists.txt                 FetchContent deps, imgui static lib, Aetherium.dll target
.github/workflows/build.yml    windows-latest Release build + Aetherium.dll artifact
src/
  dllmain.cpp                  DllMain, injection timestamp, bootstrap thread
  hooks.cpp / hooks.h          Dummy device + vtable bootstrap, MinHook detours, queue capture
  overlay.cpp / overlay.h      DX12 renderer, ImGui backends, RTV/heap/fence management, resize handling
  input.cpp / input.h          WndProc subclass, L keybind, cursor state, input swallowing
  ui.cpp / ui.h                Crimson & Silver theme, ClickGUI, badge
  common.h                     Shared globals and vtable indices
  log.cpp / log.h              Diagnostic log (%TEMP%\Aetherium.log)
```

### Vtable slots used

| Interface | Method | Index |
| --- | --- | --- |
| `IDXGISwapChain` | `Present` | 8 |
| `IDXGISwapChain` | `ResizeBuffers` | 13 |
| `IDXGISwapChain1` | `Present1` | 22 |
| `IDXGISwapChain3` | `ResizeBuffers1` | 39 |
| `ID3D12CommandQueue` | `ExecuteCommandLists` | 10 |

### Notes for Blockintosh / GPTK 4 (D3DMetal)

- Rendering is 100% native DX12 through D3DMetal: the ImGui DX12 backend compiles its own HLSL (via
  `d3dcompiler.lib`) and uses only standard root signature, PSO, upload-heap and fence primitives.
- The swap-chain format is read from the real swap chain (`GetDesc1`) instead of being hard-coded, so both
  `R8G8B8A8_UNORM` and `B8G8R8A8_UNORM` back buffers work, including HDR formats.
- ReShade-style effects, D2D overlays and D3D11On12 are not used anywhere.
- The overlay lives entirely on the game's own DIRECT queue and one render-thread path; no second swap chain or
  window is created for rendering.
