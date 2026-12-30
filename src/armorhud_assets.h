#pragma once

namespace aetherium::armorhud_assets {

extern const unsigned char kAtlasPngData[];
extern const unsigned int kAtlasPngSize;

inline constexpr int kAtlasWidth = 2048;
inline constexpr int kAtlasHeight = 1024;
inline constexpr int kResourceId = 201;

struct AtlasRect {
    float u0;
    float v0;
    float u1;
    float v1;
};

enum class Image {
    Shield,
    Totem,
    Exclaim,
    DarkBar,
    WhiteBar,
    DurabilityDigits,
    WarningHelmet,
    WarningChestplate,
    WarningLeggings,
    WarningBoots,
};

inline AtlasRect MakeRect(float x, float y, float width, float height) {
    return { x / static_cast<float>(kAtlasWidth), y / static_cast<float>(kAtlasHeight),
             (x + width) / static_cast<float>(kAtlasWidth),
             (y + height) / static_cast<float>(kAtlasHeight) };
}

inline AtlasRect ArmourIcon(int materialColumn, int pieceRow) {
    materialColumn = materialColumn < 0 ? 2 : (materialColumn > 5 ? 2 : materialColumn);
    pieceRow = pieceRow < 0 ? 0 : (pieceRow > 3 ? 3 : pieceRow);
    return MakeRect(1920.0f + materialColumn * 16.0f, 96.0f + pieceRow * 16.0f, 16.0f, 16.0f);
}

// Vanilla item icon atlas cells: material values match mc::ArmourMaterial
// (1 leather, 2 chainmail, 3 iron, 4 gold, 5 diamond, 6 netherite, 7 copper).
inline AtlasRect MinecraftArmourItem(int material, int pieceRow) {
    const int column = material >= 1 && material <= 7 ? material - 1 : 2;
    pieceRow = pieceRow < 0 ? 0 : (pieceRow > 3 ? 3 : pieceRow);
    return MakeRect(1920.0f + column * 16.0f, 96.0f + pieceRow * 16.0f, 16.0f, 16.0f);
}

// Vanilla hotbar slot frame (20x22, 16x16 interior at +2,+3).
inline AtlasRect HotbarSlot(int index) {
    (void)index;
    return MakeRect(1920.0f, 0.0f, 20.0f, 22.0f);
}

inline AtlasRect PercentNumber(int percent, bool white) {
    percent = percent < 1 ? 1 : (percent > 100 ? 100 : percent);
    const int index = percent - 1;
    const float baseX = white ? 880.0f : 0.0f;
    return MakeRect(baseX + (index % 10) * 88.0f, (index / 10) * 56.0f, 88.0f, 56.0f);
}

inline AtlasRect BarColor(int percent) {
    percent = percent < 1 ? 1 : (percent > 100 ? 100 : percent);
    const int index = percent - 1;
    return MakeRect((index % 10) * 16.0f, 576.0f + (index / 10) * 16.0f, 16.0f, 16.0f);
}

// Real vanilla offhand item sprites: totem.png (16x16) and a 16x16 icon
// derived from the vanilla entity shield front face. Embedded at (1952,0)
// and (1968,0) respectively.
inline AtlasRect VanillaTotem() { return MakeRect(1952.0f, 0.0f, 16.0f, 16.0f); }
inline AtlasRect VanillaShield() { return MakeRect(1968.0f, 0.0f, 16.0f, 16.0f); }

inline AtlasRect OffhandItem(int kind) {
    return kind == 2 ? VanillaShield() : VanillaTotem();
}

inline AtlasRect GetImage(Image image) {
    switch (image) {
    case Image::Shield: return VanillaShield();
    case Image::Totem: return VanillaTotem();
    case Image::Exclaim: return MakeRect(1760.0f, 384.0f, 16.0f, 16.0f);
    case Image::DarkBar: return MakeRect(1776.0f, 384.0f, 16.0f, 16.0f);
    case Image::WhiteBar: return MakeRect(1792.0f, 384.0f, 16.0f, 16.0f);
    case Image::DurabilityDigits: return MakeRect(1824.0f, 384.0f, 128.0f, 8.0f);
    case Image::WarningHelmet: return MakeRect(1760.0f, 0.0f, 160.0f, 24.0f);
    case Image::WarningChestplate: return MakeRect(1760.0f, 24.0f, 160.0f, 24.0f);
    case Image::WarningLeggings: return MakeRect(1760.0f, 48.0f, 160.0f, 24.0f);
    case Image::WarningBoots: return MakeRect(1760.0f, 72.0f, 160.0f, 24.0f);
    default: return MakeRect(0.0f, 0.0f, 1.0f, 1.0f);
    }
}

inline AtlasRect WarningCard(int armorPiece) {
    switch (armorPiece) {
    case 0: return GetImage(Image::WarningHelmet);
    case 1: return GetImage(Image::WarningChestplate);
    case 2: return GetImage(Image::WarningLeggings);
    default: return GetImage(Image::WarningBoots);
    }
}

} // namespace aetherium::armorhud_assets
