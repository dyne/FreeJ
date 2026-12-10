#pragma once

#include <cstdint>
#include <initializer_list>

namespace freej_pixels {

inline std::uint32_t associate(std::uint32_t pixel) {
  const unsigned a = pixel >> 24;
  if (a == 255) return pixel;
  if (!a) return 0;
  std::uint32_t result = a << 24;
  for (const unsigned shift : {0u, 8u, 16u})
    result |= (((pixel >> shift & 255) * a + 127) / 255) << shift;
  return result;
}

inline std::uint32_t unassociate(std::uint32_t pixel) {
  const unsigned a = pixel >> 24;
  if (a == 255) return pixel;
  if (!a) return 0;
  std::uint32_t result = a << 24;
  for (const unsigned shift : {0u, 8u, 16u})
    result |= (((pixel >> shift & 255) * 255 + a / 2) / a) << shift;
  return result;
}

inline void straight_over(std::uint32_t &under, std::uint32_t over) {
  const unsigned a = over >> 24;
  if (!a) return;
  if (a == 255 || !(under >> 24)) {
    under = over;
    return;
  }
  const unsigned b = (under >> 24) * (255 - a);
  const unsigned alpha = a * 255 + b;
  std::uint32_t result = ((alpha + 127) / 255) << 24;
  for (const unsigned shift : {0u, 8u, 16u})
    result |= (((over >> shift & 255) * a * 255 + (under >> shift & 255) * b + alpha / 2) / alpha) << shift;
  under = result;
}

inline void pack_rgba(std::uint8_t *to, std::uint32_t argb) {
  to[0] = argb >> 16;
  to[1] = argb >> 8;
  to[2] = argb;
  to[3] = argb >> 24;
}

inline std::uint32_t unpack_rgba(const std::uint8_t *rgba) {
  return std::uint32_t(rgba[3]) << 24 | std::uint32_t(rgba[0]) << 16 |
         std::uint32_t(rgba[1]) << 8 | std::uint32_t(rgba[2]);
}

} // namespace freej_pixels
