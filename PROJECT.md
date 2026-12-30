# Aetherium Client - Armour HUD Module

## Overview

The Armour HUD module displays real equipped armor data from Minecraft Bedrock 26.71 with a compact hotbar-style widget. It reads four equipped armor slots (Helmet, Chestplate, Leggings, Boots) with material tiers, remaining/max durability, enchantment status, and optional offhand (Totem/Shield) data.

## Features

- **Live 26.71 Armor & Durability Data**
  - Reads LocalPlayer's 4 equipped armor slots safely via SEH (__try / __except) memory guards
  - Detects material tier: Leather, Chainmail, Iron, Gold, Diamond, Netherite, Copper
  - Reads maxDamage and damageValue to compute remaining durability
  - Checks isEnchanted() status for each slot
  - Optional offhand slot (Totem/Shield)

- **Real Armor Textures**
  - Vanilla 16×16 armor item PNGs (helmet, chestplate, leggings, boots across all tiers) extracted from Bedrock resource packs and embedded in a point-sampled ID3D12Resource atlas
  - Pixel-art stays razor-sharp with point sampling
  - Atlas includes all 28 vanilla armor item icons (7 materials × 4 pieces)

- **Hotbar-Style HUD Widget**
  - 4 connected vanilla hotbar slot frames horizontally aligned (tiled `hotbar_0.png`, 20×22 cells with 16×16 interiors)
  - Optional Smoked Obsidian background panel for the `horiz_bg` / `vert_bg` layouts
  - Origami Crimson #EF4444 highlight border on active/low-durability slots
  - Each occupied slot displays:
    - Crisp 16×16 armor icon centered (with subtle animated purple glint if enchanted)
    - Classic Minecraft color-shifting durability bar (green → yellow → red) along the bottom edge
    - Remaining durability number (Points or Percentage toggleable in HUD card)
  - Widget visibility: shown while in a world/server; preview shows during ClickGUI L open for drag positioning
  - Horizontal layout (default) anchors bottom-center of the screen, like the actual Minecraft hotbar; Custom enables free drag

- **Configurable Options** (via ClickGUI Armour HUD card)
  - **Layout**: Horizontal with background (`horiz_bg`), Vertical with background (`vert_bg`), Horizontal without background (`horiz`), Vertical without background (`vert`)
  - **Position**: Hotbar (default), Hotbar+Sides, Sides, Custom
  - **Durability**: Percent, Bar, Left, Right, Off
  - **Numbers**: Colored (gradient based on durability) or White
  - **Show empty slots**: Yes/No
  - **Show offhand**: Yes/No
  - **Warning**: Icon (exclamation mark), Card, Both, Off
  - **Animations**: On/Off
  - **Scale**: 40–200% (step 5)
  - **X/Y position**: -400..400 / -150..150

- **Durability Color Gradient**: Healthy green → warning yellow → low red
  - Ratio 0.0–0.5: Linear interpolation from red to yellow
  - Ratio 0.5–1.0: Linear interpolation from yellow to green

- **Warning System**: Red `!` exclamation mark on icon/top card/both/off
  - Pulsing animation when active (optional)
  - Low durability threshold: ≤20%

## Implementation Details

### Data Source (src/mc/bedrock.cpp / src/mc/bedrock.h)
- `ActorEquipmentComponent` at offset `0xB06141A9` accessed via `EntityContext`
- `Container::getItem(slot)` for each armor slot (helmet/chestplate/leggings/boots)
- `ItemStack` resolution: `Item* at [stack+0x08]`, `ResolveItem` direct fallback, validity byte `[stack+0x23]`
- `ClassifyArmourMaterial` with Copper support and `InferMaterialFromDurability` table lookup
- SEH guards around all memory reads

### Texture Atlas (src/armorhud_atlas.cpp / src/armorhud_assets.h)
- 2048×1024 RGBA8 point-sampled `ID3D12Resource` texture
- Vanilla armor item icons embedded at columns 0-6 (material column × 16px offset from 1920.0f), rows at y=96 + pieceRow×16
- Vanilla hotbar slot frame (`hotbar_0.png`, 20×22) embedded at (1920, 0) and used for every HUD/preview slot cell
- HUD sprites at column 1760+ (Shield, Exclaim, Bars, Digits, Warning icons)
- Decoded at runtime using WIC (Windowscodecs + ole32)

### Rendering Pipeline (src/ui.cpp / src/overlay.cpp)
- Point-sampled sprite rendering with `D3D12_SAMPLER_DESC { Filter = D3D12_FILTER_MIN_MAG_MIP_POINT }`
- Animated purple enchant glint for enchanted items
- Durability bar drawn from embedded atlas bar color frames (1–100%)
- Number rendering using PercentNumber atlas sprites or text fallback
- Warning exclamation sprites with optional pulsing animation

### Module Registration (src/module.h/.cpp)
- `mc::Module` implementations registered in `ModuleManager`
- Wire into Crimson & Silver ClickGUI cards/tabs under the **HUD** tab
- All modules use deterministic registry pattern

## Version

Compatible with Minecraft Bedrock 26.71 SDK. See `manifest.json` for all `os:*` option IDs and defaults.
