#include "components/espframe/epaper_grayscale.h"

#include <array>
#include <cassert>
#include <cmath>
#include <vector>

using esphome::espframe::GrayscalePhoto;
using esphome::espframe::panel_level;
using esphome::espframe::rgb565_luma;

static void check_luminance() {
  for (unsigned rgb = 0; rgb <= 0xFFFF; ++rgb) {
    const uint8_t bytes[] = {static_cast<uint8_t>(rgb >> 8), static_cast<uint8_t>(rgb)};
    const uint8_t swapped[] = {bytes[1], bytes[0]};
    auto five_bits = [](unsigned value) { return value * 8 + value / 4; };
    const unsigned green = (rgb >> 5) & 63;
    const auto expected = (77 * five_bits(rgb >> 11) + 150 * (green * 4 + green / 16) +
                           29 * five_bits(rgb & 31) + 128) / 256;
    assert(rgb565_luma(bytes, true) == expected);
    assert(rgb565_luma(swapped, false) == expected);
  }
}

static void check_tones() {
  // Each 4x4 cell should preserve its mean within half a luminance step.
  // Exactly representable tones must never acquire visible texture.
  for (int value = 0; value <= 255; ++value) {
    int sum = 0;
    for (int y = 0; y < 4; ++y) {
      for (int x = 0; x < 4; ++x) {
        const int level = panel_level(value, x, y);
        assert(level >= 0 && level <= 15);
        assert(level == value / 17 || level == (value + 16) / 17);
        sum += level * 17;
      }
    }
    assert(std::abs(sum - 16 * value) <= 8);
  }
}

// Independent floating-point reference for centre-aligned bilinear scaling.
template<int Width>
static void check_scaling(int w, int h, int height) {
  using Photo = GrayscalePhoto<Width>;
  std::vector<uint8_t> rgb(w * h * 2);
  for (size_t i = 0; i < rgb.size(); ++i) rgb[i] = (i * 113 + i / 13) & 255;
  auto luma = [&](int x, int y) { return rgb565_luma(&rgb[2 * (y * w + x)], true); };
  const size_t size = Photo::ROW_BYTES * height;
  std::vector<uint8_t> panel(size + 2, 0x55);
  auto *pixels = panel.data() + 1;
  Photo first(rgb.data(), w, h, true, pixels, height);
  int batches = 1;
  while (!first.render_rows(16)) ++batches;
  assert(batches == (height + 15) / 16 && first.changed());
  assert(panel.front() == 0x55 && panel.back() == 0x55);
  for (int y = 0; y < height; ++y) {
    const double sy = std::clamp((y + 0.5) * h / height - 0.5, 0.0, h - 1.0);
    const int top = int(sy), bottom = std::min(top + 1, h - 1);
    for (int x = 0; x < Width; ++x) {
      const double sx = std::clamp((x + 0.5) * w / Width - 0.5, 0.0, w - 1.0);
      const int left = int(sx), right = std::min(left + 1, w - 1);
      auto horizontal = [&](int row) {
        return (1 - (sx - left)) * luma(left, row) + (sx - left) * luma(right, row);
      };
      const double ideal = (1 - (sy - top)) * horizontal(top) + (sy - top) * horizontal(bottom);
      const int byte = pixels[y * Photo::ROW_BYTES + x / 2];
      const int actual = x & 1 ? byte & 15 : byte >> 4;
      // Allow two luma units for fixed-point and intermediate rounding.
      assert(actual >= panel_level(std::max(0, int(ideal) - 2), x, y));
      assert(actual <= panel_level(std::min(255, int(std::ceil(ideal)) + 2), x, y));
    }
  }

  const auto expected = panel;
  Photo repeat(rgb.data(), w, h, true, pixels, height);
  assert(repeat.render_rows(height) && !repeat.changed());
  pixels[size - 1] ^= 1;
  Photo repair(rgb.data(), w, h, true, pixels, height);
  while (!repair.render_rows(1)) {}
  assert(repair.changed() && expected == panel);
}

int main() {
  static_assert(sizeof(GrayscalePhoto<1872>) < 7 * 1024);
  check_luminance();
  check_tones();
  check_scaling<1872>(768, 576, 1404);
  check_scaling<36>(17, 3, 7);
  check_scaling<8>(1, 1, 1);
  check_scaling<8>(8, 11, 5);
  const uint8_t stripes[] = {0, 0, 255, 255, 255, 255, 0, 0};
  std::array<uint8_t, 2> panel{};
  GrayscalePhoto<4> photo(stripes, 4, 1, true, panel.data(), 1);
  assert(photo.render_rows(1));
  assert(panel[0] == 0x0F && panel[1] == 0xF0);
}
