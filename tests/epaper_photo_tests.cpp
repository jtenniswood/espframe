#include "components/espframe/epaper_photo.h"

#include <cassert>

using esphome::espframe::MonochromePhoto;
using esphome::espframe::photo_luminance;

int main() {
  assert(photo_luminance(0, 0, 0) == 0);
  assert(photo_luminance(255, 255, 255) == 255);
  assert(photo_luminance(255, 0, 0) < photo_luminance(0, 255, 0));

  MonochromePhoto<9> padded;
  std::array<uint8_t, 4> bitmap;
  padded.compose(bitmap.data(), 2, [](size_t x, size_t y) {
    return ((x + y) % 2 == 0) ? 255 : 0;
  });
  assert((bitmap == std::array<uint8_t, 4>{0xAA, 0xFF, 0x55, 0x7F}));
  assert(padded.is_white(bitmap.data(), 8, 0));
  assert(!padded.is_white(bitmap.data(), 8, 1));

  MonochromePhoto<32> photo;
  std::array<uint8_t, 128> gray;
  const auto midpoint = [](size_t, size_t) { return 128; };
  photo.compose(gray.data(), 32, midpoint);
  int white_pixels = 0;
  for (size_t y = 0; y < 32; ++y)
    for (size_t x = 0; x < 32; ++x)
      white_pixels += photo.is_white(gray.data(), x, y);
  assert(white_pixels >= 500 && white_pixels <= 525);

  std::array<uint8_t, 128> second;
  photo.compose(second.data(), 32, midpoint);
  assert(gray == second);
}
