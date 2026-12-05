#include "components/espframe/epaper_grayscale.h"

#include <array>
#include <cassert>

using esphome::espframe::GrayscalePhoto;
using esphome::espframe::photo_gray_level;

int main() {
  for (unsigned level = 0; level < 16; ++level) {
    const uint8_t shade = level * 17;
    assert(photo_gray_level(shade, shade, shade) == level);
  }
  assert(photo_gray_level(255, 0, 0) < photo_gray_level(0, 255, 0));

  std::array<uint8_t, 6> packed{};
  using Photo = GrayscalePhoto<5>;
  Photo::compose(packed.data(), 2, [](size_t x, size_t y) { return x + y * 5; });
  assert((packed == std::array<uint8_t, 6>{0x01, 0x23, 0x4F, 0x56, 0x78, 0x9F}));
  assert(Photo::gray_value(packed.data(), 4, 1) == 9 * 17);
}
