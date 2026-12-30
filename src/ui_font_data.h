#pragma once

// Embedded DM Sans font data (SIL Open Font License 1.1) used for crisp,
// dependency-free UI text rasterization at every resolution/DPI.
namespace aetherium::font_data {

extern const unsigned char kDmSansRegular[];
extern const unsigned char kDmSansSemiBold[];

inline constexpr int kDmSansRegularSize = 16284;
inline constexpr int kDmSansSemiBoldSize = 16288;

} // namespace aetherium::font_data
