#pragma once

// Embedded Aetherium "A" logo (512x381 RGBA8, straight alpha, tight crop of
// the supplied blue-silver render). Stored as raw pixels so no image decoder
// or runtime dependency is needed. Uploaded with linear filtering so it stays
// smooth at every ClickGUI scale.
namespace aetherium::logo {

inline constexpr unsigned int kWidth = 512;
inline constexpr unsigned int kHeight = 381;
extern const unsigned char kRgbaPixels[kWidth * kHeight * 4];

} // namespace aetherium::logo
