# Aetherium Client

A C++20 **DirectX 12 + Dear ImGui** overlay DLL built for 64-bit Windows and designed to behave well under
**Blockintosh / GPTK 4 (D3DMetal)** as well as native Windows DX12 games. For Minecraft Bedrock it now includes a
fault-protected **Bedrock SDK layer** for real game-memory reads (starting with the real Armour HUD) and an extensible
module foundation for future Bedrock modules.

---

## What is included

| Area | Implementation |
| --- | --- |
| Build | `CMakeLists.txt` produces `Aetherium.dll` (x64). Dependencies are fetched with `FetchContent` (no submodules). |
| Dependencies | `ocornut/imgui` `v1.91.8` (core + `imgui_impl_win32` + `imgui_impl_dx12`), `TsudaKageyu/minhook` `v1.3.4`. Links only Win32 system libraries plus `d3d12.lib`, `dxgi.lib`, `d3dcompiler.lib` and `version.lib` (PE file-version query). No Direct2D, DirectWrite or D3D11On12. |
| Present hooks | MinHook on `IDXGISwapChain::Present` (vtable 8) **and** `IDXGISwapChain1::Present1` (vtable 22), both routed into one `RenderOverlay(IDXGISwapChain3*)`. |
| Frame dedup | Nested-forwarding guard in the detours plus a per-frame `(swapchain, back-buffer index, time window)` guard in `RenderOverlay`. |
| Queue capture | `ID3D12CommandQueue::ExecuteCommandLists` (vtable 10) captures only queues whose `GetDesc().Type == D3D12_COMMAND_LIST_TYPE_DIRECT`. |
| Resize safety | `ResizeBuffers` (vtable 13) and `ResizeBuffers1` (vtable 39) wait for overlay GPU work, release every back-buffer reference, forward the resize, then recreate RTVs, refresh UI scale, and rebuild format- or font-dependent backend state. |
| Fullscreen / swap-chain recreation | Many DX12 titles (Minecraft Bedrock / RenderDragon included) destroy and recreate the window + swap chain when switching to or from fullscreen. The overlay requires the new swap chain to present twice, then migrates RTVs, the HWND subclass, the Win32 backend, the DX12 backend and (if needed) the whole device onto it. The `L` keybind also accepts any foreground window owned by the game process. |
| Heap safety | Overlay commands execute on the game's DIRECT queue and are fenced; the allocator is only reset after the fence completes. A shader-visible `CBV_SRV_UAV` descriptor heap is bound with `SetDescriptorHeaps` immediately before `ImGui_ImplDX12_RenderDrawData`. |
| Keybind | Edge-triggered `GetAsyncKeyState('L')` with previous-state tracking, gated by the tracked game window or any foreground window owned by the game process. |
| Input capture | While the ClickGUI is open the game behind it is non-interactive: cursor is kept visible via a net-zero `ShowCursor(TRUE)` probe, `ClipCursor(nullptr)`, arrow cursor on `WM_SETCURSOR`, and **all** keyboard, mouse, wheel, touch, IME and raw-input messages are fed to ImGui and swallowed before reaching the game (`Alt+F4` still closes the game). In addition, MinHook detours on `GetAsyncKeyState`, `GetKeyState`, `GetKeyboardState`, `GetCursorPos`, `GetPhysicalCursorPos`, `GetRawInputData` and `GetRawInputBuffer` report no input to the game while the menu is open, so polling-based games cannot react either. Aetherium's own UI reads the original functions through the trampolines. |
| Bedrock SDK layer | `src/mc/` provides original, fault-protected Minecraft Bedrock support: PE module/version detection, a wildcard `.text` pattern scanner, SEH-safe reads/calls, `ClientInstance` capture via `ScreenView::setupAndRender` / `ClientInstance::update` detours plus a `Platform_GameCore` fallback, `GuiData` resolution (vtable slot 216 + version offsets), entt component lookup, and `Container::getItem` / `ItemStack` durability & enchantment reads. Resolved addresses, game version and failures are written to the diagnostic log. |
| Resolution / DPI scaling | UI scale `1.0` is the 1080p base layout. The scale is computed from the real back-buffer resolution and window DPI (`GetDpiForWindow`), clamped to `0.75–3.0` and limited so the ClickGUI fits the client area. All custom ClickGUI/HUD/badge metrics and `ImGuiStyle` sizes are multiplied by the scale, and fonts (Segoe UI 17/21/38 px base) are rasterized at the scaled pixel size for crisp high-resolution text. Scale is recomputed on swap-chain resize/rebind, with the font atlas and DX12 font texture rebuilt safely. Normalized HUD drag positions and the 640×648 base ClickGUI layout are preserved. |
| UI | Crimson & Silver glass ClickGUI with **Performance / PvP / QoL / HUD** tabs and **boxed module cards** instead of stacked rows. The **Performance** tab keeps the animated **Test Toggle** and draggable **Glass Opacity** slider as two side-by-side boxes. The embedded Aetherium "A" logo (160x120 RGBA8, raw pixels in `src/logo_data.cpp`, no image decoder dependency) is uploaded as a D3D12 texture and shown in the header, placeholder cards and confirmation pill. |
| HUD modules | **HUD** tab shows four module boxes in a 2×2 grid, all enabled by default: **Keystrokes** (W / A / S / D, Shift, Space), **CPS** (big total with left/right clicks in the last second), **FPS** (big live presented frames per second) and **Armour HUD** (classic vertical list: `ARMOR HUD` title, then helmet / chestplate / leggings / boots rows with **real remaining durability** from the Bedrock process, real max-durability validation, right-aligned numbers, and 10×10 pixel icons that turn purple when the item is enchanted and steel/silver otherwise; empty or unresolved slots render a dim `--` row). CPS/FPS values use a dedicated 38 px font. Their glass widgets default to the right side of the screen (FPS top-right, CPS below it, Armour below that, Keystrokes bottom-right); while the ClickGUI is open each widget can be dragged anywhere (crimson outline on hover/capture) and its normalized position scales with resolution / fullscreen changes. **Modules only activate while the game is in a world or server** — on the main menu/loading screens they stay hidden and their boxes show `World only`. World activity is inferred from gameplay mouse capture (hidden/clipped cursor) with a 4-second grace period so opening an in-game inventory/pause menu does not hide the HUD immediately. |
| Armour data source | Armour slots are polled at 10 Hz from the local Bedrock player while in a world (under the overlay's ImGui mutex) and passed to `ui::SetArmourHudState(...)`. The SDK reads the `ActorEquipmentComponent` (`0xB06141A9`) armour container via the player's `EntityContext`, calls `Container::getItem(slot)` for helmet/chestplate/leggings/boots, resolves the `ItemStack` item, and reads max durability and damage/remaining points. Every pointer and game call is validated and SEH-protected; if the game build/layout is unsupported the widget safely shows `--` instead of invented values. |
| Module foundation | `mc::Module` (name, description, category, enable/disable lifecycle, `OnTick`, `OnRender`) and `mc::ModuleManager` (deterministic registry, `Register`/`Find`/`ForEach`/`TickAll`/`RenderAll`) live in `src/mc/module.h/.cpp`. The overlay calls `TickAll`/`RenderAll` on the render thread every frame so future Bedrock modules (culling, ESP, HUD widgets, etc.) only need to derive and register themselves. No fake/placeholder modules are registered. |
| Confirmation badge | Translucent top-left pill `Aetherium Client [Press L]` for the first 8 seconds after injection (fades out in the last 0.75 s). |
| CI | `.github/workflows/build.yml` builds `Aetherium.dll` in Release on `windows-latest` and uploads it as the `Aetherium.dll` artifact on every push. |

---

## Bedrock SDK notes (versions & safety)

- **Target:** Minecraft Bedrock Windows (`Minecraft.Windows.exe`) under native Windows DX12 or Blockintosh / GPTK 4
  (D3DMetal) / RenderDragon. In any other host process the SDK layer logs and stays inert.
- **ClientInstance capture:** primary path hooks `ScreenView::setupAndRender` (captures `*(void**)(muirc + 0x8)`) and
  `ClientInstance::update` when their signatures resolve; fallback walks `Platform_GameCore -> MinecraftGame ->
  getPrimaryClientInstance()` (std::map key `0`).
- **Versioned reads:** signatures/offsets cover 26.x builds (cross-checked against the 26.60/26.70 layouts, including
  `GuiData` at `ClientInstance+0x668`, `Container::getItem` vtable index 7, `Item+0x150` max durability and
  `vtable[0x24]` fallback) plus 1.21.10x–1.21.13x fallback tables and legacy `ItemStack` signatures. New game builds
  may require adding a signature/offset; unresolved data is logged (`MC: ... not resolved`, `MC Armour: ...`) rather
  than guessed.
- **Safety:** pattern scanning is bounded to the module `.text` section; memory reads check pointer plausibility and
  catch access violations; game virtual calls are isolated in tiny SEH helpers; missing players/components/slots simply
  produce no data.
- **Diagnostics:** check `%TEMP%\Aetherium.log` for `MC: module=... version=...`, `MC SDK: ...`, `MC hook queued: ...`,
  `MC Armour: resolved slots ...` and throttled failure reasons (`ClientInstance unavailable`, `storage unresolved`,
  `Container::getItem ... unresolved`).
- **Licensing:** the Bedrock layer is original Aetherium code. Public signature/offset facts were cross-checked
  against open-source references; GPL/AGPL client source was not copied.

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
   - The **Armour HUD** shows real worn armour durability from Bedrock memory and `--` for empty/unresolved slots.
   - **PvP** and **QoL** tabs are wired up with placeholder cards, ready for modules.

### Diagnostics

Hook and overlay milestones are written to both `OutputDebugStringA` and `%TEMP%\Aetherium.log`, for example:

```
[Aetherium 12:00:01.123] Hook queued: IDXGISwapChain::Present (...)
...
[Aetherium 12:00:01.200] Present, Present1, ResizeBuffers, ResizeBuffers1 and ExecuteCommandLists hooks are active
[Aetherium 12:00:02.001] Captured DIRECT graphics queue 00007FF6... (device 00007FF6...)
[Aetherium 12:00:02.050] Overlay ready: swapChain=... hwnd=... format=28 buffers=2 queue=...
[Aetherium 12:00:02.051] UI scale: 1.33 (backbuffer 2560x1440)
[Aetherium 12:00:02.052] Logo texture ready (160x120, SRV gpu=...)
[Aetherium 12:00:05.120] World state: active (gameplay mouse capture detected)
[Aetherium 12:00:05.130] MC: module=C:\...\Minecraft.Windows.exe base=... .text=... version=1.26.60.0
[Aetherium 12:00:05.140] MC SDK: module=... version=1.26.60.0 guiData=0x668 itemGetVtable=7 assure=... platformAnchor=...
[Aetherium 12:00:05.150] MC: Bedrock ClientInstance captured @ ...
[Aetherium 12:00:05.160] MC Armour: resolved slots mask=0xF H=407/407 C=592/592 L=555/555 B=481/481 ...
```

When the game switches to fullscreen and recreates its swap chain, the log shows
`Rebind: migrating overlay ...` followed by `Rebind complete: overlay active on new swap chain`. If the game creates a
new D3D12 device, a DIRECT queue for that device is captured first (`Captured newer DIRECT graphics queue ...`).
If the game presents a swap chain on a different device than the captured DIRECT queue, the overlay logs it and
stays inactive rather than rendering unsafely. If the armour reads stay at `--`, the `MC:`/`MC Armour:` log lines show
which signature, ClientInstance, storage or container step failed on that game build.

---

## Project layout

```
CMakeLists.txt                 FetchContent deps, imgui static lib, Aetherium.dll target
.github/workflows/build.yml    windows-latest Release build + Aetherium.dll artifact
src/
  dllmain.cpp                  DllMain, injection timestamp, bootstrap thread
  hooks.cpp / hooks.h          Dummy device + vtable bootstrap, MinHook detours, queue capture, MC hook setup
  overlay.cpp / overlay.h      DX12 renderer, ImGui backends, RTV/heap/fence, resize handling, UI scaling, MC polling
  input.cpp / input.h          WndProc subclass, L keybind, cursor state, input swallowing, world tracking
  input_hooks.cpp / .h         MinHook detours for Win32 input polling APIs (+ raw reads for our UI)
  ui.cpp / ui.h                Crimson & Silver theme, boxed ClickGUI modules, HUD widgets, badge, font/DPI scaling
  mc/sdk.h / sdk.cpp           PE version detection, .text wildcard scanner, SEH-safe reads, rel32 resolution
  mc/bedrock.h / bedrock.cpp   Bedrock hooks, ClientInstance/GuiData/entt/Container/ItemStack reads, Armour state
  mc/module.h / module.cpp     Module lifecycle base + ModuleManager registry for future Bedrock modules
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
| Bedrock `ClientInstance` | `getLocalPlayer` | 30 |
| Bedrock `ClientInstance` | `getGuiData` | 216 |
| Bedrock `Container` | `getItem` (26.x / 1.21.130+) | 7 |
| Bedrock `Container` | `getItem` (older 1.21.x) | 5 |

### Notes for Blockintosh / GPTK 4 (D3DMetal)

- Rendering is 100% native DX12 through D3DMetal: the ImGui DX12 backend compiles its own HLSL (via
  `d3dcompiler.lib`) and uses only standard root signature, PSO, upload-heap and fence primitives.
- The swap-chain format is read from the real swap chain (`GetDesc1`) instead of being hard-coded, so both
  `R8G8B8A8_UNORM` and `B8G8R8A8_UNORM` back buffers work, including HDR formats.
- ReShade-style effects, D2D overlays and D3D11On12 are not used anywhere.
- The overlay lives entirely on the game's own DIRECT queue and one render-thread path; no second swap chain or
  window is created for rendering.
- UI scale is derived from the actual back-buffer size (not a forced game resolution change) and the window DPI, so
  the overlay stays crisp and correctly sized at 1080p, 1440p, 4K and high-DPI displays without fighting RenderDragon's
  swap-chain management.
