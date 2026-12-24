#pragma once

// Embedded Aetherium "A" logo (160x120 RGBA8, straight alpha, tight crop of the
// supplied Photoroom render). Stored as raw pixels so no image decoder or
// runtime dependency is needed.
namespace aetherium::logo {

inline constexpr unsigned int kWidth = 160;
inline constexpr unsigned int kHeight = 120;
extern const unsigned char kRgbaPixels[kWidth * kHeight * 4];

} // namespace aetherium::logo
