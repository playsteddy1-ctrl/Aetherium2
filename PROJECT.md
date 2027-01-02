# Aetherium Client - Bedrock 26.71 ClickGUI & HUD

## Overview

Aetherium Client is a pure DirectX 12 + Dear ImGui x64 Windows overlay for Minecraft Bedrock 26.71 with a soft "Glacier & Graphite" dark-glass ClickGUI, live HUD modules, and real vanilla art assets. The Armour HUD reads equipped armor data from the live game and renders it with real vanilla textures and hotbar slot frames.

## UI & Theme

- **Glacier & Graphite glass styling**
  - Dark graphite glass window and cards with rounded corners, soft shadows, 1px light borders, and pill tabs/chips/buttons
  - Pale ice-blue accent (`#A6D8F4` default) with dark text on accent controls
  - Header **Hue** slider changes the client accent colour live across the entire UI
  - Semantic warning colours stay distinct: red for low durability, amber for high ping / world-only state
  - Toggle pills show an animated knob and an On/Off label
- **Module cards**
  - Circular gear button in the top-right of every module card opens inline settings inside that card
  - Only one card's inline settings drawer is open at a time
  - Glass Opacity is adjustable from the Glass Opacity card's gear panel
- **Typography & sharpness**
  - Embedded DM Sans Regular/SemiBold (SIL OFL 1.1) subset to Basic Latin; every text size is rasterized natively at the current UI scale from the embedded bytes, so text stays crisp under Blockintosh/GPTK even without system fonts
  - **Aetherium logo**: blue-silver faceted "A" from an embedded prefiltered 81×60 RGBA texture with linear filtering; vector origami mark fallback
  - **ClickGUI sizing**: 940×850 logical base window (~59% width / ~94% height at 16:9) that scales with resolution/DPI and stays within the client area; all Performance/HUD cards fit without scrolling in the default state
- **Navigation**: Performance, PvP, QoL and HUD pill tabs; `L` toggles the ClickGUI, with a circular close button, "L Toggle" hint pill, and header drag region

## Armour HUD

- **Live 26.71 armor & durability data**
  - Reads LocalPlayer's 4 equipped armor slots safely via SEH (`__try` / `__except`) memory guards
  - Detects material tier: Leather, Chainmail, Iron, Gold, Diamond, Netherite, Copper
  - Reads maxDamage and damageValue to compute remaining durability
  - Checks `isEnchanted()` status for each slot
  - Optional offhand slot (Totem/Shield)
- **Real vanilla textures**
  - 16×16 vanilla armor item icons for all 28 combinations (7 materials × 4 pieces) embedded in a 2048×1024 RGBA8 ID3D12Resource atlas
  - Brown-tinted leather and all other vanilla material colours, drawn with a custom Catmull-Rom bicubic shader stage so enlarged icons and slot frames look smooth instead of blocky
  - Vanilla hotbar slot frame (`hotbar_0.png`, 20×22, 16×16 interior at +2,+3) used for every HUD/preview cell
  - Offhand icons use real vanilla art: `totem.png` and a crisp 16×16 shield icon derived from the vanilla shield entity front face
  - Larger 4× hotbar cells (80×88 logical px) and larger armor icons (~46px with footer / ~56px without) for clear readability
- **Hotbar-style HUD widget**
  - 4 connected vanilla hotbar slots horizontally aligned; vertical layouts stack edge-to-edge
  - Optional Smoked Obsidian background panel for `horiz_bg` / `vert_bg` layouts
  - Red low-durability highlight border, durability bar gradient (green → yellow → red) and warning exclamation/cards
  - Each occupied slot shows the vanilla armor icon (with animated enchant glint when enchanted), a durability bar, and a Percentage or remaining Points readout
  - Horizontal layout defaults to bottom-center of the screen, anchored like the hotbar; drag while the ClickGUI is open, or use Custom position
  - Armour HUD Style controls live in the Armour HUD card's inline gear settings: Position, Layout, Durability, Numbers, Warning, Display toggles, Scale, Position X/Y
- **Warning system**: low durability threshold ≤20%, icon / card / both / off, optional pulsing animation

## HUD Modules

- **Uniform, crisp HUD typography**: FPS, CPS, Coordinates and Ping all use the same normal-sized DM Sans SemiBold value font (28 logical px) rather than tiny per-widget text; dedicated HUD value and keystrokes fonts are rasterized at 2x density so widget scaling stays smooth instead of pixelating
- **Compact, clean panels**: widget widths are measured from their largest text template with tight padding instead of oversized fixed boxes; HUD backgrounds are plain flat translucent fills with no sheen band, border texture or drop shadow behind the values
- **Per-widget background opacity**: the gear settings on the Keystrokes, CPS, FPS, Coordinates, Ping and Armour HUD cards include a `Background opacity` slider (`0%` fully transparent up to `100%` solid), alongside Scale
- **Keystrokes**: WASD / Shift / Space keys with larger 21 logical px labels and accent press state; sharp square corners
- **CPS**: inline `CPS: <total>` headline with left/right counts in the same normal font size
- **FPS**: inline `FPS: <value>` line in the same normal font size
- **Coordinates**: separate draggable XYZ widget (no heading, single value line) in the normal HUD font
- **Ping**: separate draggable server latency widget reading the game's network-statistics object (`player+0x118` vtable slot 2) with SEH guards, inline `Ping: <value> ms` in the normal HUD font and semantic amber/red thresholds
- **Better Hunger**: AppleSkin saturation overlay on the vanilla hunger bar; automatically inactive in Creative mode
- **Toggle Sprint**: auto sprint while moving forward
- **Java Zoom**: hold C to zoom smoothly, mouse wheel 1.5x–12x
- **Freelook**: hold V or Left Alt for 360° camera orbit
- HUD modules only display in-world; cards report Disabled / World only / Active

## Block Outlines (QoL tab)

- **Customizable RGBA block selection outline + optional translucent box fill** for Minecraft Bedrock 26.71, recolouring the vanilla selection box directly inside both `LevelRendererPlayer` selection renderers
- **Both render paths hooked**: the classic `RenderOutlineSelection` (RVA `0x5D56030`, 5 args) and the non-classic path (RVA `0x5D56F30`, 7 args) at their entries capture the targeted `BlockPos` (5th stack argument), and their tessellator color stores (classic post-store `0x5D56DE7` where `RAX` holds the 16-byte outline color just after the vanilla black `(0,0,0,1)` write; non-classic `0x5D5705A` where `RCX` holds it after the white/gray `(1,1,1,1)`/`(0.65,0.65,0.65,1)` write) are overridden with the configured RGBA
- **When disabled** the color callbacks do nothing and the vanilla outline passes through completely untouched; the module requires the vanilla "Outline Selection" video setting (on by default) because the hooks live inside that renderer
- **Safe hooks**: both entry detours are plain C++ `__fastcall` trampolines (the caller at RVA `0x5D59520` ignores both return values); both color sites are MinHook mid-function detours with fingerprint checks, SEH-guarded writes and MASM register-preserving stubs (`src/sdk/block_outlines_stub.asm`) that save/restore all GPRs, RFLAGS and XMM0-XMM15
- **Box fill**: a pure DirectX 12 pass in `src/overlay.cpp` draws the targeted block's AABB (6 translucent faces, `SV_VertexID`-generated cube, no vertex buffer) using the camera view-projection captured during the game's own selection render - read through the 26.71 `ClientInstance` matrix chain (`ClientMatrices 0x1D0`/`Matrices 0x1680`/`View 0x3C0`/`Projection 0x440`, `ClientCamera 0x1F0`/`Camera 0x488`/`Origin 0x660` plus the live-projection FOV refinement), combined like the reference world renderer (`(d, 1) * view * projection`, glm column-major). The fill stops ~150 ms after targeting stops, and the frame's early-out is skipped whenever only the fill is active. Drawn after the Motion Blur pass and beneath all UI
- **ClickGUI controls** (QoL tab card, matching the glass theme; settings persist in `%LOCALAPPDATA%\Aetherium\config.json`):
  - Master toggle (Enable / Disable), default **off**, with an isometric live-preview cube (fill-tinted faces, outline-coloured edges, chroma-aware) and Active / Disabled / World only status
  - `ImGui::ColorEdit4` outline picker defaulting to Aetherium Crimson `#EF4444` at alpha `0.90`, plus a synced Outline Opacity slider `0.05`-`1.00`
  - Box Fill toggle (default **on**) + independent Fill `ImGui::ColorEdit4` default `#EF4444` at alpha `0.18` + Fill Opacity slider `0.00`-`1.00` (0 skips the fill pass entirely)
  - Chroma / Rainbow toggle with a smooth HSV hue cycle and a Chroma Speed slider (`0.1x`-`5.0x`); both outline and fill cycle while each keeps its configured alpha
  - Presets: Aetherium Crimson, Electric Cyan, Emerald Mint, Royal Violet, Pure White (recolour outline + fill, keep alphas)
  - Config keys: `block_outlines_enabled`, `block_outlines_fill`, `block_outlines_chroma`, `block_outlines_chroma_speed`, `block_outlines_r/g/b/a`, `block_outlines_fill_r/g/b/a`

## Fullbright (QoL tab)

- **Gamma override for Minecraft Bedrock 26.71** - dark caves, night skies and underwater areas render fully lit by raising the effective gamma returned by the game's option getter; `options.txt` is never modified and no server packets are sent
- **Resolved 26.71 hook**: `Options::GetGamma` at RVA `0x2A8D8A0` in `Minecraft.Windows.exe` 1.26.71.14, fingerprint-verified on its first 32 bytes (`48 83 EC 38 48 8B 05 D5 F9 E5 10 48 31 E0 48 89 44 24 30 48 8B 01 48 8B 40 08 48 8D 54 24 28 41`). The function looks up option slot `0x32` through the vtable, walks the override chain at `+0x238`, and loads the float gamma from `+0x18`
- **Safe detour**: MinHook detour installed from `src/hooks.cpp` after `MH_Initialize()` and before `MH_EnableHook(MH_ALL_HOOKS)`, version-gated to 26.71 and SEH-guarded around the original call. When disabled or outside a world, the hook returns the original vanilla gamma untouched; when enabled in-world it returns `max(vanillaGamma, configuredGamma)` so turning it off restores vanilla brightness immediately
- **Coexistence with Dynamic Lights**: Fullbright is purely a gamma-getter override (no world writes, no option mutation, no packet hooks), so it takes scene-visibility priority while enabled without fighting Dynamic Lights, and Dynamic Lights resumes naturally as soon as Fullbright is toggled off
- **ClickGUI controls** (QoL tab card next to Block Outlines, matching the glass theme; settings persist in `%LOCALAPPDATA%\Aetherium\config.json`):
  - Master toggle (Enable / Disable), default **off**, with a live brightness sun preview and Active / Disabled / World only status
  - Brightness Level slider from `25%` (subtle cave boost, gamma `10.0`) to `100%` (full daylight visibility, gamma `25.0`), default `100%`
  - Quick Hotkey click-to-bind control (default `G`; `None` clears it), edge-triggered and gated by `IsGameplayInputActive()` + `IsInWorld()` so it never fires while typing in chat, in menus, or while the ClickGUI is open
  - Config keys: `fullbright_enabled`, `fullbright_brightness` (25-100), `fullbright_hotkey` (Win32 virtual-key code, 0 = unbound)

## TNT Timer (PvP tab)

- **Floating fuse countdown pills** above every primed TNT in the loaded level, for Minecraft Bedrock 26.71: each pill is a Smoked Obsidian glass rounded rect `rgba(10,10,14,0.65)` (radius 6px) with the remaining fuse time in Silver-White `#F8FAFC` and a 1px dynamic border - Emerald `#10B981` while > 2.00s, Amber `#F59E0B` for 1.00s-2.00s, Origami Crimson `#EF4444` with a subtle alpha pulse below 1.00s
- **Resolved 26.71 read chain** (no detours, everything read-only): `Actor::getLevel()` = `Actor+0x1D8` (tiny getter at RVA `0x3772D0`); the game's `Level::getRuntimeActorList` helper (RVA `0x2B4A130`) reads the runtime actor list holder at `Level+0x4B0` and walks its intrusive list (sentinel at `holder+0x10`; node: next `+0x00`, prev `+0x08`, ActorUniqueID `+0x10`), resolving each id through the game's id-to-actor resolver at RVA `0x31FB5C0` (`(rcx=holder, rdx=id, r8=fetchPlayerOnly)`, `false` like the game's own walk). Aetherium replicates exactly that walk behind 30/29-byte fingerprint checks, bounded to 400 nodes, so no game-owned heap is ever allocated for the client
- **Primed TNT filter + fuse read**: `ActorDefinitionIdentifierComponent` (FNV-1a `0xDEB6534F`, 0xB0 bytes) `mFullName` std::string at `+0x60` must equal `"minecraft:tnt"`; remaining fuse ticks come from `SynchedActorDataComponent` (`0xE642016B`, 0x48 bytes) `mItemsArray` std::vector<DataItem*> at `+0x00`, slot 55 (`ActorDataIDs::FuseTime`) with `DataItem2<int>::mValue` at `+0x0C` (vanilla 80 ticks = 4.00s at 20 TPS, `seconds = max(0, ticks/20)`, `progress = clamp(ticks/80, 0, 1)`); the world position comes from `StateVectorComponent` (`0x1B5D5238`) `Pos` at `+0x00` with the pill anchor floating at `Y + 1.15`
- **Live camera projection**: entities are rescanned at most every 50ms (the fuse only changes at the 20Hz tick rate) while the cached world anchors are re-projected every frame through the same ClientInstance matrix chain as Block Outlines (`(d, 1) * view * projection`, live-projection FOV refinement), clipping `w <= 0` (behind camera) and beyond the configured max distance
- **Pill extras**: optional 2px bottom fuse progress bar shrinking 100% -> 0% in the threshold colour (default on), optional slight proximity scaling (1.28x near the camera easing to 0.75x at the distance cap, default on), and pills sort far-to-near so nearer TNT draws on top; up to 64 pills render
- **Safety**: every memory access is SEH/fault guarded, every plausibility check (DataItem vtable, fuse range, identifier length, node alignment) simply drops that entity, and a torn list walk aborts the scan until the next refresh; the module is version-gated to 26.71 with both call sites fingerprint-verified before the first scan
- **ClickGUI card** (PvP tab, row 2, matching the glass theme): master toggle with Active / Disabled / World only status, a simulated 4.00s -> 0 fuse preview cycling through all three threshold colours, Max Render Distance slider (8-64 blocks, default 32), Show Fuse Progress Bar toggle (default on), Distance Scaling toggle (default on) and a Decimal Precision selector (`2 Decimals (3.45s)`, `1 Decimal (3.5s)`, `Ticks (69t)`, default 2 decimals)
- **Config keys**: `tnt_timer_enabled`, `tnt_timer_max_distance`, `tnt_timer_progress_bar`, `tnt_timer_distance_scaling`, `tnt_timer_precision`

## Combo Counter (HUD tab)

- **Sleek draggable glass HUD pill** for tracking consecutive PvP hits: `Combo: X` in Silver-White / Amber (`#F59E0B`, 3-9 streak) / Origami Crimson (`#EF4444`, 10+ streak) with an optional `Best: Y` session-best line, Smoked Obsidian glass background with per-widget opacity and scale, draggable with the ClickGUI open, and auto-hide-when-zero support
- **Hit registration**: MinHook detour on `GameMode::attack(Actor&)` (vtable slot 14 of the local player's `Gamemode`, resolved from the local `Player` via candidate `Player::gamemode` offsets with structural validation - vtable and `vtable[14]` must point into the game image). The detour is SEH guarded, fires only for the local player's own attacks, and classifies each target through its `ActorUniqueIDComponent` RuntimeID: same target within the configurable reset timeout increments the streak, a new target resets to 1, and `m_SessionBestCombo` tracks the session peak. With Players Only enabled (default), only `minecraft:player` targets count
- **Combo breaks**: `LocalPlayer`'s own `hurtTime` transitioning `0 -> >0` breaks the streak (offset best-effort resolved from candidates `0x1F4/0x19C/0x204/0x20C/0x214/0x22C/0x234`; an offset is abandoned the moment it reads outside the plausible `[0, 160]` range so a bad offset can never cause spurious breaks). The streak also resets automatically after the reset timeout (default 3.0s, adjustable 1.5s-6.0s) and when leaving a world
- **ClickGUI card** (HUD tab, matching the glass theme): master toggle with Active / Disabled / World only status, a live `Combo: 12  Best: 24` preview cycling the Amber/Crimson streak colours, Reset Timeout slider (`1.5s`-`6.0s`), Players Only toggle (default on), Show Session Best toggle (default on) and Hide When Zero toggle (default off)
- **Config keys**: `combo_counter_enabled`, `combo_counter_reset_timeout`, `combo_counter_players_only`, `combo_counter_session_best`, `combo_counter_hide_zero`

## Custom Crosshair (PvP tab)

- **15 x 15 per-cell pixel crosshair** for Minecraft Bedrock 26.71: each cell stores `0xRRGGBBAA` (with `0x00000000` fully transparent) and cell `(7, 7)` is the exact screen center
- **Native pixel-snapped rendering**: the active grid draws with `ImDrawList::AddRectFilled` on the background draw list centered at `(displayWidth/2, displayHeight/2)`, with integer-snapped quads, no texture filtering and no anti-aliasing; pixel size is configurable from `1.0` to `4.0` px (default `2.0` px), with optional attack-driven dynamic scaling
- **Visibility rules**: renders only in-world while no menu/inventory/chat screen is capturing input and the ClickGUI is closed; hidden in third person unless Show in Third Person is enabled
- **Vanilla crosshair suppression**: version-gated to 26.71 and fingerprint-validated MinHook detour on `CursorRenderer::Render` (RVA `0xE66EE90`, prologue `55 41 57 41 56 41 55 41 54 56 57 53 48 81 EC F8 04 00 00 48 8D AC 24 80 00 00 00 0F 29 B5 60 04`), queued from `src/hooks.cpp` after `MH_Initialize()` and before `MH_EnableHook(MH_ALL_HOOKS)`. The detour returns `nullptr` only when the custom crosshair is actually visible and Hide Vanilla Crosshair is enabled, and calls the original through an SEH guard otherwise so the two crosshairs can never overlap
- **ClickGUI card** (PvP tab): Crimson & Silver glass card with a live 1:1 preview, Active / Disabled / World only status, master toggle and bottom-right Origami Crimson `#EF4444` Edit button; the inline gear panel exposes Pixel size, Hide Vanilla Crosshair, Show in Third Person and Dynamic Attack Scale
- **Dedicated Crosshair Editor view**: Edit swaps the tab row for a full editor with `< Back` top-left to return to the main tabs, an enlarged clickable 15 x 15 checkerboard canvas with faint row/column 7 center guides, left-click/drag paint, right-click/drag erase, middle-click or Eyedropper tool colour pick, Mirror X, Mirror Y and 4-Way radial symmetry toggles
- **Editor side panel**: `ImGui::ColorEdit4` RGBA brush picker, Crimson `#EF4444` / Pure White `#FFFFFF` / Pitch Black `#09090B` / Cyan `#38BDF8` / Emerald `#10B981` swatches, pixel size slider (`1.0x`-`4.0x`), Hide Vanilla Crosshair / Show in Third Person / Dynamic Attack Scale toggles, Clear Grid, five built-in presets and a live 1:1 preview over a split dark/light background
- **Built-in presets**: Aetherium Crimson X, Classic PvP Plus, Precision Dot & Brackets, Hollow Diamond and T-Cross
- **Config keys**: `crosshair_enabled`, `crosshair_pixel_size`, `crosshair_hide_vanilla`, `crosshair_show_third_person`, `crosshair_dynamic_attack_scale`, `crosshair_grid` (225 cells as 1800 hex digits, row-major)

## Motion Blur (Performance tab)

- **Port of sh-ayu/MotionBlur (MIT License)** - standalone Direct3D 12 frame-accumulation pass ported into Aetherium's CMake + MinHook + pure DX12 + Dear ImGui pipeline (LeviLamina / xmake / ModMenuBE stripped; see `THIRD_PARTY_NOTICES.md` and `refs/MotionBlur` for the reference sources)
- **Pure DirectX 12** - runs 100% natively inside the existing Present / Present1 pipeline with no D3D11On12, no compute shaders and no external dependencies, so it runs cleanly on Blockintosh (GPTK 4 / D3DMetal)
- **How it works**: matches the actual swap-chain DXGI format (R8G8B8A8_UNORM, B8G8R8A8_UNORM or R16G16B16A16_FLOAT) and resolution. Each frame the untouched back buffer is copied to a `cur` texture, an HLSL fullscreen-triangle shader - compiled at runtime via `d3dcompiler` - blends `cur` and the previous `hist` texture back into the back buffer (`lerp(current, history, w)` in linear space for FP16 / scRGB swap chains, squared-space gamma approximation for UNORM 8/10-bit swap chains), then the blended result is copied into `hist` for the next frame. Exact integer `Texture.Load` reads mean unchanged pixels stay sharp and only moving content leaves a trail. The `cur`/`hist` textures and descriptors are released in ResizeBuffers / ResizeBuffers1 and recreated after resize
- **Frame-rate independent weight**: `w = pow(strength / 100.0, 60.0 * frameSeconds)` keeps trail duration identical at 60, 120 and 240 FPS
- **UI stays razor-sharp**: the blur pass is recorded before `ImGui_ImplDX12_RenderDrawData` and the HUD widget draws, so Aetherium's ClickGUI and widgets never smear
- **Only While In-World**: default on - automatically bypasses the pass on the main menu, loading screens and while the ClickGUI (L) is open (history is dropped so stale frames never ghost)
- **ClickGUI controls** (Performance tab card, matching the glass theme; settings persist in `%LOCALAPPDATA%\Aetherium\config.json`):
  - Master toggle (Enable / Disable), default **off**
  - Strength slider: 0% to 90%, default 50%
  - Only While In-World toggle, default **on**

## Implementation Details

### Data source (`src/mc`)
- `ActorEquipmentComponent` at offset `0xB06141A9` via `EntityContext`
- `Container::getItem(slot)` for helmet/chestplate/leggings/boots
- `ItemStack` resolution: `Item* at [stack+0x08]`, `ResolveItem` fallback, validity byte `[stack+0x23]`
- `ClassifyArmourMaterial` with Copper support and `InferMaterialFromDurability`
- SEH guards around all memory reads

### Texture atlas (`src/armorhud_assets.h` / `src/armorhud_atlas.cpp`)
- 2048×1024 RGBA8 atlas decoded at runtime with WIC
- Vanilla armor icons at `(1920 + column*16, 96 + row*16)` for columns 0–6 (leather, chainmail, iron, gold, diamond, netherite, copper)
- Hotbar slot frame at `(1920, 0)` (20×22); vanilla totem at `(1952, 0)`; vanilla-derived shield at `(1968, 0)`
- HUD sprites (warning cards/exclaim, bars, percent digits) at `x=1760+`

### Rendering pipeline (`src/ui.cpp` / `src/overlay.cpp`)
- Custom D3D12 sprite pipeline with premultiplied-alpha Catmull-Rom bicubic filtering (taps clamped to each sprite's UV rect so adjacent atlas cells never bleed)
- Animated enchant glint in the sprite shader
- Slot frames queued in the background pass; icons and readouts drawn above UI
- Embedded logo uploaded as a separate smooth linear-filtered texture
- Embedded DM Sans UI fonts rasterized at exact scaled pixel heights (see `THIRD_PARTY_NOTICES.md`)
- Motion Blur pass (`src/render/motion_blur.cpp`): port of sh-ayu/MotionBlur's D3D12 renderer - one SRV descriptor table (cur/hist) + root constants root signature, runtime-compiled fullscreen-triangle HLSL using exact `Texture.Load`, back-buffer copy -> blend -> history copy with the reference barrier transitions, recorded into the overlay's command list before the UI draw data; history textures and descriptors are released and recreated in ResizeBuffers / ResizeBuffers1 and swap-chain rebinds alongside the back-buffer views
- Block Outlines (`src/sdk/block_outlines.cpp`, `src/sdk/block_outlines_stub.asm`): 26.71 version-gated (`versionParts[1] == 26 && versionParts[2] == 71`), fingerprint-validated MinHook detours installed from `src/hooks.cpp` after `MH_Initialize()` and before `MH_EnableHook(MH_ALL_HOOKS)`; two plain entry detours (classic 5-arg / non-classic 7-arg) publish the targeted BlockPos plus the combined camera view-projection through a seqlock'd `SelectionSnapshot` with a 150 ms freshness window, and two MASM-stub mid-detours tint the tessellator color holder (`RAX`/`RCX`) at the post-store sites. The overlay's box-fill pass (`src/overlay.cpp` `EnsureBlockFillPipeline` / `RenderBlockOutlinesFill`) uses 28 root constants (clip x/y/w rows + origin + AABB + RGBA), runtime-compiled HLSL, alpha blend and no depth test, and is released/recreated with the back-buffer format like the sprite pipeline
- Shared flat JSON config helper (`src/config.h` / `src/config.cpp`) used by Motion Blur, Block Outlines, Fullbright and Custom Crosshair: reads/writes `%LOCALAPPDATA%\Aetherium\config.json` while preserving unrelated keys on save
- Fullbright (`src/sdk/fullbright.cpp`): 26.71 version-gated (`versionParts[1] == 26 && versionParts[2] == 71`), fingerprint-validated MinHook detour on `Options::GetGamma` (RVA `0x2A8D8A0`) with an SEH-guarded call into the trampoline. The render overlay calls `UpdateFullbrightHotkey()` each frame for the optional gameplay-gated toggle key, and the QoL tab card exposes the master toggle, 25-100% brightness slider and click-to-bind hotkey capture through the SDK API
- Custom Crosshair (`src/sdk/crosshair.cpp`): 15 x 15 RGBA grid model, five built-in presets and JSON config persistence behind a small SDK API; 26.71 version-gated, fingerprint-validated MinHook detour on `CursorRenderer::Render` (RVA `0xE66EE90`) cancels the vanilla HUD crosshair only while the custom crosshair is rendered with Hide Vanilla enabled. The overlay updates the cached camera perspective once per frame, renders the custom grid from the background draw list, and the PvP tab exposes the glass card plus a dedicated editor view with per-cell painting, RGBA brush controls, symmetry toggles and presets
- Primed TNT Timer (`src/sdk/tnt_timer.cpp`): read-only entity scan over the 26.71 runtime actor list (Level+0x4B0 intrusive list + the game's RVA `0x31FB5C0` id-to-actor resolver, both fingerprint-verified), primed TNT filtered by the `ActorDefinitionIdentifierComponent` full name and the fuse read from `SynchedActorDataComponent` DataItem slot 55. Pills refresh at 20Hz and re-project through the live camera each frame; `src/mc/bedrock.cpp` additionally exports the generic `GetLocalPlayerActor()` / `FindActorComponent()` helpers for reading ECS components off any loaded actor
- Combo Counter (`src/sdk/combo_counter.cpp`): MinHook detour on `GameMode::attack` (local player's Gamemode vtable slot 14, resolved at runtime through candidate `Player::gamemode` offsets with structural validation; SEH-guarded detour that fires only for the local player's attacks), `ActorUniqueIDComponent` RuntimeID target tracking, `LocalPlayer` `hurtTime` self-damage break detection, and reset-timeout/world-exit breaks. Combo state is exposed to the overlay through a small render-state struct and drawn by `src/ui.cpp` as a draggable glass pill on the background draw list
- Combo Counter (`src/sdk/combo_counter.cpp`): MinHook detour on `GameMode::attack` (local player's Gamemode vtable slot 14, resolved at runtime through candidate `Player::gamemode` offsets with structural validation; SEH-guarded detour that fires only for the local player's attacks), `ActorUniqueIDComponent` RuntimeID target tracking, `LocalPlayer` `hurtTime` self-damage break detection, and reset-timeout/world-exit breaks. Combo state is exposed to the overlay through a small render-state struct and drawn by `src/ui.cpp` as a draggable glass pill on the background draw list
- LLLayerRidge LOD terrain: standalone Windows x64 DirectX 12 LOD engine (LGPL-3.0) integrating a 32³-voxel octree LOD pipeline (levels 0–9), LMDB + Zstd persistent world cache, and runtime-compiled HLSL shaders via d3dcompiler.lib. Renders terrain beyond the game's render distance using GPU-driven frustum and Hi-Z culling. Hooked into the render chain via the FPS Booster SDK's entity culling and VSync unlock infrastructure. See `THIRD_PARTY_NOTICES.md` for full attribution.
- HUD widget styling: FPS, CPS, Ping, Coordinates and Keystrokes render on sharp square-cornered, borderless flat panels/keys sized dynamically from font metrics, with uniform 28px value text and 21px keystrokes labels rasterized at 2x density; every HUD card exposes its own background opacity slider; Better Hunger and Armour HUD keep their existing rounded styling

## Version

Compatible with Minecraft Bedrock 26.71 SDK. See `manifest.json` for all `os:*` option IDs and defaults.
