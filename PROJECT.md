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

- **Keystrokes**: WASD / Shift / Space keys with accent press state
- **CPS**: left/right and total clicks per second
- **FPS**: live overlay framerate
- **Ping & Coordinates**: draggable coordinate and RakNet ping widgets; ping uses semantic amber/red thresholds
- **Toggle Sprint**: auto sprint while moving forward
- **Java Zoom**: hold C to zoom smoothly, mouse wheel 1.5x–12x
- **Freelook**: hold V or Left Alt for 360° camera orbit
- HUD modules only display in-world; cards report Disabled / World only / Active

## Hit Color (PvP tab)

- **Customizable RGBA damage flash tint** for Minecraft Bedrock 26.71, hooked directly inside `ActorRender::Extract`'s hurt-overlay color path
- **Hurt-only**: overrides the damage tint only while the entity's `MobHurtTimeComponent` (`0xD7A3585C`) is `> 0`; non-damaged entities (`hurtTime == 0`) are never modified, and when the module is disabled the original vanilla red flash passes through untouched
- **Safe mid-function hooks**: three MinHook detours (`OverlayActor` `0x5F7C00A`, `OverlayColor` `0x5F7C7B6`, `OverlayStore` `0x5F7C7F5`) with 32-byte fingerprint checks, SEH-guarded memory access and MASM register-preserving stubs (`src/sdk/hit_color_stub.asm`) that save/restore all GPRs, RFLAGS and XMM0-XMM15 before tail-jumping to the trampoline
- **26.71 component hashes**: `MobHurtTimeComponent` `0xD7A3585C` (int32), `PlayerComponent` `0xF95D258F` (presence), `TintColorComponent` `0x0009802E`, `SkipRedFlashComponent` `0x420989B8`, `FireAnimationTrackerComponent` `0xE44BA1DA`; entt registry/storage layout (`+0x10` registry, `+0x18` entity id) read through SEH-safe sparse-index lookups
- **Exact tint path**: the hook writes the configured RGBA into the stack overlay color `float[4]` at `[rbp+0x2C0]` before `OverlayColor`; on the vector grow path the stack color is copied verbatim, and on the no-allocation path where vanilla hardcodes R=0.8 at `[rdx]`, `OverlayStore` restamps the full RGBA at the destination before the vector end advances by `0x10`
- **ClickGUI controls** (PvP tab card, matching the glass theme; settings persist in `%LOCALAPPDATA%\Aetherium\config.json`):
  - Master toggle (Enable / Disable), default **off**, with a live RGBA swatch preview (`#HEX  NN%`) and Active / Disabled / World only status
  - `ImGui::ColorEdit4` RGBA picker defaulting to Aetherium Crimson `#EF4444` at alpha `0.45`
  - Opacity slider `0.05` to `1.00`, kept in sync with the picker's alpha
  - Presets: Aetherium Crimson, Electric Cyan, Emerald Mint, Royal Violet, Pure White
  - Players Only toggle (players via `PlayerComponent` vs all hurt entities/mobs), default **off**
  - Config keys: `hit_color_enabled`, `hit_color_players_only`, `hit_color_r`, `hit_color_g`, `hit_color_b`, `hit_color_a`

## Block Outlines (QoL tab)

- **Customizable RGBA block selection outline + optional translucent box fill** for Minecraft Bedrock 26.71, recolouring the vanilla selection box directly inside both `LevelRendererPlayer` selection renderers
- **Both render paths hooked**: the classic `RenderOutlineSelection` (RVA `0x5D56030`, 5 args) and the non-classic path (RVA `0x5D56F30`, 7 args) at their entries capture the targeted `BlockPos` (5th stack argument), and their tessellator color stores (classic post-store `0x5D56DE7` where `RAX` holds the 16-byte outline color just after the vanilla black `(0,0,0,1)` write; non-classic `0x5D5705A` where `RCX` holds it after the white/gray `(1,1,1,1)`/`(0.65,0.65,0.65,1)` write) are overridden with the configured RGBA
- **When disabled** the color callbacks do nothing and the vanilla outline passes through completely untouched; the module requires the vanilla "Outline Selection" video setting (on by default) because the hooks live inside that renderer
- **Safe hooks**: both entry detours are plain C++ `__fastcall` trampolines (the caller at RVA `0x5D59520` ignores both return values); both color sites are MinHook mid-function detours with fingerprint checks, SEH-guarded writes and MASM register-preserving stubs (`src/sdk/block_outlines_stub.asm`) that save/restore all GPRs, RFLAGS and XMM0-XMM15
- **Box fill**: a pure DirectX 12 pass in `src/overlay.cpp` draws the targeted block's AABB (6 translucent faces, `SV_VertexID`-generated cube, no vertex buffer) using the camera view-projection captured during the game's own selection render - read through the 26.71 `ClientInstance` matrix chain (`ClientMatrices 0x1D0`/`Matrices 0x1680`/`View 0x3C0`/`Projection 0x440`, `ClientCamera 0x1F0`/`Camera 0x488`/`Origin 0x660` plus the live-projection FOV refinement), combined like the reference world renderer (`(d, 1) * view * projection`, glm column-major). The fill stops ~150 ms after targeting stops, and the frame's early-out is skipped whenever only the fill is active. Drawn after the Motion Blur pass and beneath all UI
- **ClickGUI controls** (QoL tab card, matching the glass theme; settings persist in `%LOCALAPPDATA%\Aetherium\config.json`):
  - Master toggle (Enable / Disable), default **off**, with an isometric live-preview cube (fill-tinted faces, outline-coloured edges, chroma-aware) and Active / Disabled / World only status
  - `ImGui::ColorEdit4` outline picker defaulting to Aetherium Crimson `#EF4444` at alpha `0.90`, plus a synced Outline Opacity slider `0.05`-`1.00`
  - Box Fill toggle (default **on**) + independent Fill `ImGui::ColorEdit4` default `#EF4444` at alpha `0.18` + Fill Opacity slider
  - Chroma / Rainbow toggle with a smooth HSV hue cycle and a Chroma Speed slider (`0.1x`-`5.0x`); both outline and fill cycle while each keeps its configured alpha
  - Presets: Aetherium Crimson, Electric Cyan, Emerald Mint, Royal Violet, Pure White (recolour outline + fill, keep alphas)
  - Config keys: `block_outlines_enabled`, `block_outlines_fill`, `block_outlines_chroma`, `block_outlines_chroma_speed`, `block_outlines_r/g/b/a`, `block_outlines_fill_r/g/b/a`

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
- Hit Color (`src/sdk/hit_color.cpp`, `src/sdk/hit_color_stub.asm`): 26.71 version-gated (`versionParts[1] == 26 && versionParts[2] == 71`), fingerprint-validated MinHook mid-detours installed from `src/hooks.cpp` after `MH_Initialize()` and before `MH_EnableHook(MH_ALL_HOOKS)`. Per-actor selection is stored in `thread_local` state reset at each `OverlayActor`; `MobHurtTimeComponent > 0` and optional `PlayerComponent` filter gate the override. Stub frame layout is `sub rsp, 0x1A8` (0x20 shadow + 0x180 `HitColorRegisters` + 8-byte alignment pad) and restores full register state before jumping to the MinHook trampoline
- Block Outlines (`src/sdk/block_outlines.cpp`, `src/sdk/block_outlines_stub.asm`): same 26.71 version gate and install ordering as Hit Color; two plain entry detours (classic 5-arg / non-classic 7-arg) publish the targeted BlockPos plus the combined camera view-projection through a seqlock'd `SelectionSnapshot` with a 150 ms freshness window, and two MASM-stub mid-detours tint the tessellator color holder (`RAX`/`RCX`) at the post-store sites. The overlay's box-fill pass (`src/overlay.cpp` `EnsureBlockFillPipeline` / `RenderBlockOutlinesFill`) uses 28 root constants (clip x/y/w rows + origin + AABB + RGBA), runtime-compiled HLSL, alpha blend and no depth test, and is released/recreated with the back-buffer format like the sprite pipeline
- Shared flat JSON config helper (`src/config.h` / `src/config.cpp`) used by both Motion Blur and Hit Color: reads/writes `%LOCALAPPDATA%\Aetherium\config.json` while preserving unrelated keys on save

## Version

Compatible with Minecraft Bedrock 26.71 SDK. See `manifest.json` for all `os:*` option IDs and defaults.
