#pragma once

// Embedded Aetherium "A" logo (81x60 RGBA8, straight alpha, tightly cropped
// and prefiltered from the supplied blue-silver render with a Lanczos filter).
// Stored as raw pixels so no image decoder or runtime dependency is needed.
// The prefiltered size closely matches the on-screen mark size, avoiding
// minification aliasing with the backend's bilinear sampler.
namespace aetherium::logo {

inline constexpr unsigned int kWidth = 81;
inline constexpr unsigned int kHeight = 60;
extern const unsigned char kRgbaPixels[kWidth * kHeight * 4];

} // namespace aetherium::logo
