#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

namespace esphome::espframe {

inline uint8_t photo_luminance(uint8_t red, uint8_t green, uint8_t blue) {
  return (77u * red + 150u * green + 29u * blue + 128u) >> 8;
}

// Pixels arrive in panel order after resizing and centering. Each row starts
// on a byte boundary, with the leftmost pixel in the most significant bit.
template<std::size_t Width> class MonochromePhoto {
 public:
  static_assert(Width > 0);
  static constexpr std::size_t ROW_BYTES = (Width + 7) / 8;

  template<typename Luminance>
  void compose(uint8_t *packed, std::size_t height, Luminance luminance) {
    this->rows_ = {};
    for (std::size_t y = 0; y < height; ++y) {
      auto &current = this->rows_[y % 2];
      auto &next = this->rows_[(y + 1) % 2];
      next.fill(0);
      uint8_t *row = packed + y * ROW_BYTES;
      // White padding also gives unused bits a defined value.
      std::fill_n(row, ROW_BYTES, 0xFF);
      for (std::size_t x = 0; x < Width; ++x) {
        const std::size_t column = x + 1;
        const int adjusted = std::clamp(int(luminance(x, y)) + current[column] / 16, 0, 255);
        const bool white = adjusted >= 128;
        if (!white)
          row[x / 8] &= static_cast<uint8_t>(~(0x80 >> (x % 8)));
        const int error = adjusted - (white ? 255 : 0);
        current[column + 1] += 7 * error;
        next[column - 1] += 3 * error;
        next[column] += 5 * error;
        next[column + 1] += error;
      }
    }
  }

  static bool is_white(const uint8_t *packed, std::size_t x, std::size_t y) {
    return packed[y * ROW_BYTES + x / 8] & (0x80 >> (x % 8));
  }

 private:
  std::array<std::array<int16_t, Width + 2>, 2> rows_{};
};

}  // namespace esphome::espframe
