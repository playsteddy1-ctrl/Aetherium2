#pragma once

// ---------------------------------------------------------------------------
// AppleSkin icon pixel data (generated).
//
// Baked from the AppleSkin Bedrock resource pack textures
// (textures/ui/*.png). Each icon is a list of opaque pixels so the HUD
// module can draw them as crisp point-sampled pixel art with the ImGui
// background draw list - no texture upload or atlas change needed.
// ---------------------------------------------------------------------------

namespace aetherium::mc {

struct AppleSkinPixel {
    unsigned char x;
    unsigned char y;
    unsigned char r;
    unsigned char g;
    unsigned char b;
};

struct AppleSkinIcon {
    unsigned char width;
    unsigned char height;
    unsigned char count;
    const AppleSkinPixel* pixels;
};

// hunger_full.png - 9x9, 20 opaque pixels
inline constexpr AppleSkinPixel kHunger_fullPixels[] = {
    {2,1,212,42,42}, {3,1,178,24,24}, {1,2,212,42,42}, {2,2,223,177,143}, {3,2,212,42,42}, {4,2,184,132,88},
    {1,3,178,24,24}, {2,3,212,42,42}, {3,3,184,132,88}, {4,3,157,109,67}, {5,3,184,132,88}, {2,4,97,60,27},
    {3,4,123,81,45}, {4,4,157,109,67}, {5,4,157,109,67}, {3,5,97,60,27}, {4,5,123,81,45}, {5,5,123,81,45},
    {6,6,226,213,170}, {7,7,255,247,220},
};
inline constexpr AppleSkinIcon kHunger_full = { 9, 9, 20, kHunger_fullPixels };

// hunger_half.png - 9x9, 14 opaque pixels
inline constexpr AppleSkinPixel kHunger_halfPixels[] = {
    {3,1,178,24,24}, {2,2,232,196,164}, {3,2,212,42,42}, {4,2,178,24,24}, {3,3,215,151,122}, {4,3,212,42,42},
    {5,3,184,132,88}, {3,4,178,24,24}, {4,4,178,24,24}, {5,4,157,109,67}, {4,5,97,60,27}, {5,5,123,81,45},
    {6,6,226,213,170}, {7,7,255,247,220},
};
inline constexpr AppleSkinIcon kHunger_half = { 9, 9, 14, kHunger_halfPixels };

// saturation_full.png - 9x9, 21 opaque pixels
inline constexpr AppleSkinPixel kSaturation_fullPixels[] = {
    {2,0,233,210,98}, {3,0,233,210,98}, {1,1,221,194,65}, {4,1,221,194,65}, {0,2,194,161,0}, {5,2,194,161,0},
    {0,3,194,161,0}, {6,3,194,161,0}, {1,4,159,134,9}, {6,4,194,161,0}, {2,5,159,134,9}, {6,5,194,161,0},
    {3,6,159,134,9}, {4,6,159,134,9}, {5,6,159,134,9}, {7,6,194,161,0}, {8,6,194,161,0}, {6,7,159,134,9},
    {8,7,194,161,0}, {6,8,159,134,9}, {7,8,159,134,9},
};
inline constexpr AppleSkinIcon kSaturation_full = { 9, 9, 21, kSaturation_fullPixels };

// saturation_half.png - 9x9, 14 opaque pixels
inline constexpr AppleSkinPixel kSaturation_halfPixels[] = {
    {3,0,233,210,98}, {4,1,221,194,65}, {5,2,194,161,0}, {6,3,194,161,0}, {6,4,194,161,0}, {6,5,194,161,0},
    {4,6,159,134,9}, {5,6,159,134,9}, {7,6,194,161,0}, {8,6,194,161,0}, {6,7,159,134,9}, {8,7,194,161,0},
    {6,8,159,134,9}, {7,8,159,134,9},
};
inline constexpr AppleSkinIcon kSaturation_half = { 9, 9, 14, kSaturation_halfPixels };

// exhaustion.png - 9x9, 40 opaque pixels
inline constexpr AppleSkinPixel kExhaustionPixels[] = {
    {1,0,0,0,0}, {3,0,0,0,0}, {5,0,0,0,0}, {7,0,0,0,0}, {0,1,0,0,0}, {2,1,0,0,0},
    {4,1,0,0,0}, {6,1,0,0,0}, {8,1,0,0,0}, {1,2,0,0,0}, {3,2,0,0,0}, {5,2,0,0,0},
    {7,2,0,0,0}, {0,3,0,0,0}, {2,3,0,0,0}, {4,3,0,0,0}, {6,3,0,0,0}, {8,3,0,0,0},
    {1,4,0,0,0}, {3,4,0,0,0}, {5,4,0,0,0}, {7,4,0,0,0}, {0,5,0,0,0}, {2,5,0,0,0},
    {4,5,0,0,0}, {6,5,0,0,0}, {8,5,0,0,0}, {1,6,0,0,0}, {3,6,0,0,0}, {5,6,0,0,0},
    {7,6,0,0,0}, {0,7,0,0,0}, {2,7,0,0,0}, {4,7,0,0,0}, {6,7,0,0,0}, {8,7,0,0,0},
    {1,8,0,0,0}, {3,8,0,0,0}, {5,8,0,0,0}, {7,8,0,0,0},
};
inline constexpr AppleSkinIcon kExhaustion = { 9, 9, 40, kExhaustionPixels };

// hunger_exhaustion.png - 4x9, 18 opaque pixels
inline constexpr AppleSkinPixel kHunger_exhaustionPixels[] = {
    {0,0,0,0,0}, {2,0,0,0,0}, {1,1,0,0,0}, {3,1,0,0,0}, {0,2,0,0,0}, {2,2,0,0,0},
    {1,3,0,0,0}, {3,3,0,0,0}, {0,4,0,0,0}, {2,4,0,0,0}, {1,5,0,0,0}, {3,5,0,0,0},
    {0,6,0,0,0}, {2,6,0,0,0}, {1,7,0,0,0}, {3,7,0,0,0}, {0,8,0,0,0}, {2,8,0,0,0},
};
inline constexpr AppleSkinIcon kHunger_exhaustion = { 4, 9, 18, kHunger_exhaustionPixels };

// Icon row geometry from hud_screen.json: 10 icons, bottom_middle anchor,
// x offsets 15..87 (8px pitch), y offset -32.
inline constexpr int kAppleSkinIconCount = 10;
inline constexpr float kAppleSkinIconSize = 9.0f;
inline constexpr float kAppleSkinIconPitch = 8.0f;

} // namespace aetherium::mc
