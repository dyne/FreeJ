#pragma once

#include <cstdint>

namespace freej_pixels {

inline std::uint32_t unpack_rgba(const std::uint8_t *rgba) {
  return std::uint32_t(rgba[3]) << 24 | std::uint32_t(rgba[0]) << 16 |
         std::uint32_t(rgba[1]) << 8 | std::uint32_t(rgba[2]);
}

} // namespace freej_pixels
