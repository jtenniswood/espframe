#pragma once

#include <cstddef>
#include <cstdint>

namespace esphome::espframe {

inline uint8_t photo_gray_level(uint8_t red, uint8_t green, uint8_t blue) {
  const unsigned luminance = (77u * red + 150u * green + 29u * blue + 128u) >> 8;
  return (luminance * 15u + 127u) / 255u;
}

template<std::size_t Width> class GrayscalePhoto {
 public:
  static_assert(Width > 0);
  static constexpr std::size_t ROW_BYTES = (Width + 1) / 2;

  template<typename GrayLevel>
  static void compose(uint8_t *packed, std::size_t height, GrayLevel level) {
    for (std::size_t y = 0; y < height; ++y) {
      for (std::size_t x = 0; x < Width; x += 2) {
        const uint8_t left = level(x, y);
        const uint8_t right = x + 1 < Width ? level(x + 1, y) : 15;
        packed[y * ROW_BYTES + x / 2] = (left << 4) | right;
      }
    }
  }

  static uint8_t gray_value(const uint8_t *packed, std::size_t x, std::size_t y) {
    const uint8_t byte = packed[y * ROW_BYTES + x / 2];
    return (x % 2 == 0 ? byte >> 4 : byte & 0x0F) * 17;
  }
};

}  // namespace esphome::espframe
