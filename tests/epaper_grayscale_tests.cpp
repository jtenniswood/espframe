#include "components/espframe/epaper_grayscale.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <vector>

using esphome::espframe::GrayscalePhoto;
using esphome::espframe::photo_gray_level;

// Match the IT8951 driver in the pinned ESPHome release.
static unsigned panel_level(uint8_t gray) {
  return std::min(15u, (gray + 8u) >> 4);
}

template<size_t Width>
static void check_scaling(int height, int panel_width, int panel_height) {
  using Photo = GrayscalePhoto<Width>;
  std::vector<uint8_t> packed(Photo::ROW_BYTES * height);
  auto level = [](int x, int y) { return (x + y) % 16; };
  Photo::compose(packed.data(), height, level);
  std::vector<int> output(panel_width * panel_height, -1);
  int calls = 0;
  Photo::draw_scaled(packed.data(), height, panel_width, panel_height,
      [&](int x, int y, int count, const uint8_t *rgb) {
        assert(x >= 0 && count > 0 && x + count <= panel_width);
        assert(y >= 0 && y < panel_height);
        ++calls;
        for (int i = 0; i < count; ++i) {
          assert(rgb[3 * i] == rgb[3 * i + 1] && rgb[3 * i] == rgb[3 * i + 2]);
          int &pixel = output[y * panel_width + x + i];
          assert(pixel == -1);
          pixel = panel_level(rgb[3 * i]);
        }
      });
  assert(calls == ((panel_width + 255) / 256) * panel_height);
  for (int y = 0; y < panel_height; ++y) {
    const int source_y = ((y + 1) * height - 1) / panel_height;
    for (int x = 0; x < panel_width; ++x) {
      const int source_x = ((x + 1) * Width - 1) / panel_width;
      assert(output[y * panel_width + x] == level(source_x, source_y));
    }
  }
}

int main() {
  // Exercise the byte layout used by both JPEG and WebP, including swapped input.
  for (unsigned rgb = 0; rgb <= 0xFFFF; ++rgb) {
    const uint8_t bytes[] = {static_cast<uint8_t>(rgb >> 8), static_cast<uint8_t>(rgb)};
    const uint8_t swapped[] = {bytes[1], bytes[0]};
    auto five_bits = [](unsigned value) { return (value * 8) + (value / 4); };
    const unsigned green = (rgb >> 5) & 63;
    const auto expected = photo_gray_level(five_bits(rgb >> 11), green * 4 + green / 16, five_bits(rgb & 31));
    assert(esphome::espframe::rgb565_gray_level(bytes, true) == expected);
    assert(esphome::espframe::rgb565_gray_level(swapped, false) == expected);
  }
  check_scaling<768>(576, 1872, 1404);
  check_scaling<17>(3, 257, 7);
  check_scaling<513>(7, 256, 3);
  for (unsigned level = 0; level < 16; ++level) {
    const uint8_t shade = level * 17;
    assert(photo_gray_level(shade, shade, shade) == level);
  }
  assert(photo_gray_level(255, 0, 0) < photo_gray_level(0, 255, 0));

  std::array<uint8_t, 6> packed{};
  using Photo = GrayscalePhoto<5>;
  Photo::compose(packed.data(), 2, [](size_t x, size_t y) { return x + y * 5; });
  assert((packed == std::array<uint8_t, 6>{0x01, 0x23, 0x4F, 0x56, 0x78, 0x9F}));
  assert(panel_level(Photo::panel_gray(packed.data(), 4, 1)) == 9);
  auto copy = packed;
  assert(!Photo::same_pixels(nullptr, copy.data(), 2));
  assert(Photo::same_pixels(packed.data(), copy.data(), 2));
  copy.back() ^= 0x10;
  assert(!Photo::same_pixels(packed.data(), copy.data(), 2));
  copy = packed;
  copy[0] ^= 0x01;
  assert(!Photo::same_pixels(packed.data(), copy.data(), 2));
}
