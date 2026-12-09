#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace esphome::espframe {

inline uint8_t photo_gray_level(uint8_t red, uint8_t green, uint8_t blue) {
  const unsigned luminance = (77u * red + 150u * green + 29u * blue + 128u) >> 8;
  return (luminance * 15u + 127u) / 255u;
}

// Read the decoder's RGB565 bytes directly. ESPHome's Image base class can
// have a different default byte order from the remote image decoder.
inline uint8_t rgb565_gray_level(const uint8_t *pixel, bool big_endian) {
  const uint16_t rgb = big_endian ? (pixel[0] << 8) | pixel[1] : (pixel[1] << 8) | pixel[0];
  const uint8_t red = rgb >> 11;
  const uint8_t green = (rgb >> 5) & 63;
  const uint8_t blue = rgb & 31;
  return photo_gray_level((red << 3) | (red >> 2), (green << 2) | (green >> 4), (blue << 3) | (blue >> 2));
}

template<std::size_t Width> class GrayscalePhoto {
 public:
  static_assert(Width > 0);
  static constexpr std::size_t ROW_BYTES = (Width + 1) / 2;

  // Compare the actual panel levels, including the last pixel. compose()
  // always pads an odd-width row with a white nibble.
  static bool same_pixels(const uint8_t *previous, const uint8_t *next, std::size_t height) {
    return previous && next && std::memcmp(previous, next, ROW_BYTES * height) == 0;
  }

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

  // IT8951 rounds (channel + 8) / 16 and clamps at 15. Expanding levels
  // by 17 skips a midpoint and maps the two lightest tones to white.
  static uint8_t panel_gray(const uint8_t *packed, std::size_t x, std::size_t y) {
    const uint8_t byte = packed[y * ROW_BYTES + x / 2];
    return (x % 2 == 0 ? byte >> 4 : byte & 0x0F) << 4;
  }

  // Scale into small RGB888 spans for the driver's bulk framebuffer path.
  // Reuse each span on every matching panel row, keeping the same integer
  // pixel boundaries as the original rectangle renderer.
  template<typename DrawSpan>
  static void draw_scaled(const uint8_t *packed, int height, int panel_width, int panel_height, DrawSpan draw) {
    constexpr int SPAN_PIXELS = 256;
    std::array<uint8_t, SPAN_PIXELS * 3> rgb;
    for (int y = 0; y < height; ++y) {
      const int top = y * panel_height / height;
      const int bottom = (y + 1) * panel_height / height;
      int start = 0;
      int column = 0;
      for (int x = 0; x < static_cast<int>(Width); ++x) {
        const uint8_t gray = panel_gray(packed, x, y);
        const int right = (x + 1) * panel_width / static_cast<int>(Width);
        while (column < right) {
          const int offset = (column - start) * 3;
          rgb[offset] = rgb[offset + 1] = rgb[offset + 2] = gray;
          ++column;
          if (column - start == SPAN_PIXELS || column == panel_width) {
            for (int row = top; row < bottom; ++row)
              draw(start, row, column - start, rgb.data());
            start = column;
          }
        }
      }
    }
  }
};

}  // namespace esphome::espframe
