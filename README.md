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
| Input capture | While the ClickGUI is open the game behind it is non-interactive: cursor is kept visible via a net-zero `ShowCursor(TRUE)` probe, `ClipCursor(nullptr)`, arrow cursor on `WM_SETCURSOR`, and **all** keyboard, mouse, wheel, touch, IME and raw-input messages are fed to ImGui and swallowed before reaching the game (`Alt+F4` still closes the game). In addition, MinHook detours on `GetAsyncKeyState`, `GetKeyState`, `GetKeyboardState`, `GetCursorPos`, `GetPhysicalCursorPos`, `GetRawInputData` and `GetRawInputBuffer` report no input to the game while the menu is open, so polling-based games cannot react either. Aetherium's own UI reads the original functions through the trampolines. |
| UI | Crimson & Silver glass ClickGUI with **Performance / PvP / QoL / HUD** tabs and **boxed module cards** instead of stacked rows. The **Performance** tab keeps the animated **Test Toggle** and draggable **Glass Opacity** slider as two side-by-side boxes. The embedded Aetherium "A" logo (160x120 RGBA8, raw pixels in `src/logo_data.cpp`, no image decoder dependency) is uploaded as a D3D12 texture and shown in the header, placeholder cards and confirmation pill. |
| HUD modules | **HUD** tab shows four module boxes in a 2×2 grid, all enabled by default: **Keystrokes** (W / A / S / D, Shift, Space), **CPS** (big total with left/right clicks in the last second), **FPS** (big live presented frames per second) and **Armour HUD** (classic vertical list: `ARMOR HUD` title, then helmet / chestplate / leggings / boots rows with remaining durability points on the left and enchanted purple pixel-art icons on the right; defaults to 407 / 592 / 555 / 481). CPS/FPS values use a dedicated 38 px font. Their glass widgets default to the right side of the screen (FPS top-right, CPS below it, Armour below that, Keystrokes bottom-right); while the ClickGUI is open each widget can be dragged anywhere (crimson outline on hover/capture) and its normalized position scales with resolution / fullscreen changes. **Modules only activate while the game is in a world or server** — on the main menu/loading screens they stay hidden and their boxes show `World only`. World activity is inferred from gameplay mouse capture (hidden/clipped cursor) with a 4-second grace period so opening an in-game inventory/pause menu does not hide the HUD immediately. The Armour widget is game-agnostic: slots are filled through `ui::SetArmourHudState(present, durability)` (or `g_ArmourPresent[]` / `g_ArmourDurability[]` in `src/ui.cpp`); until a game data source calls it, the widget shows the reference values at full durability. |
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
   - With the ClickGUI open the OS cursor is visible and unlocked, and the game behind it is non-interactive (keyboard, mouse, raw input and polling APIs are blocked).
   - Press **L** again to close the menu and return input to the game.
5. In the **Performance** tab (two boxes):
   - **Test Toggle** switches between `Active` and `Disabled`.
   - **Glass Opacity** drags smoothly from `0.25` to `0.80` and immediately changes the smoked-glass tint.
6. In the **HUD** tab (four module boxes in a 2×2 grid):
   - **Keystrokes**, **CPS**, **FPS** and **Armour HUD** can each be toggled on or off.
   - The boxes show `Active` when the game is in a world/server, `World only` while you are on a main menu/loading screen, or `Disabled`.
   - In a world/server the widgets render on screen and can be dragged while the ClickGUI is open.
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
[Aetherium 12:00:05.120] World state: active (gameplay mouse capture detected)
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
  input.cpp / input.h          WndProc subclass, L keybind, cursor state, input swallowing, world tracking
  input_hooks.cpp / .h         MinHook detours for Win32 input polling APIs (+ raw reads for our UI)
  ui.cpp / ui.h                Crimson & Silver theme, boxed ClickGUI modules, HUD widgets, badge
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
