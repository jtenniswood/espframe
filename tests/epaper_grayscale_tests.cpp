#include "components/espframe/epaper_grayscale.h"
#include "components/remote_image/grayscale_rows.h"

#include <cassert>
#include <cmath>
#include <vector>

using esphome::espframe::GrayscalePhoto;
using esphome::espframe::panel_level;
using esphome::remote_image::GrayscaleRows;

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
static void check_scaling(int w, int h, int width, int height) {
  std::vector<uint8_t> input(w * h);
  for (size_t i = 0; i < input.size(); ++i) input[i] = (i * 113 + i / 13) & 255;
  auto luma = [&](int x, int y) { return input[y * w + x]; };
  const int stride = width + 2;
  std::vector<uint8_t> output(stride * height, 255);
  GrayscaleRows rows;
  assert(!rows.begin(output.data(), width - 1, width, height, w, h));
  assert(rows.begin(output.data() + 1, stride, width, height, w, h));
  for (int y = 0; y < h; ++y) rows.push(y, &input[y * w]);
  for (int y = 0; y < height; ++y) {
    assert(output[y * stride] == 255 && output[y * stride + width + 1] == 255);
    const double sy = std::clamp((y + 0.5) * h / height - 0.5, 0.0, h - 1.0);
    const int top = int(sy), bottom = std::min(top + 1, h - 1);
    for (int x = 0; x < width; ++x) {
      const double sx = std::clamp((x + 0.5) * w / width - 0.5, 0.0, w - 1.0);
      const int left = int(sx), right = std::min(left + 1, w - 1);
      auto horizontal = [&](int row) {
        return (1 - (sx - left)) * luma(left, row) + (sx - left) * luma(right, row);
      };
      const double ideal = (1 - (sy - top)) * horizontal(top) + (sy - top) * horizontal(bottom);
      const int actual = output[y * stride + x + 1];
      assert(std::abs(ideal - actual) <= 2);
      if (w == width && h == height) assert(actual == luma(x, y));
    }
  }
}

static void check_panel(bool paired) {
  constexpr int width = 1872, height = 1404;
  using Photo = GrayscalePhoto<width>;
  static_assert(sizeof(Photo) < 1024);
  const int stride = paired ? width / 2 : width;
  std::vector<uint8_t> left(stride * height), right(paired ? stride * height : 0);
  for (size_t i = 0; i < left.size(); ++i) {
    left[i] = i & 255;
    if (paired) right[i] = 255 - left[i];
  }
  std::vector<uint8_t> panel(Photo::ROW_BYTES * height + 2, 0x55);
  auto render = [&]() {
    Photo photo(left.data(), paired ? right.data() : nullptr, panel.data() + 1, height);
    int batches = 1;
    while (!photo.render_rows(16)) ++batches;
    assert(batches == (height + 15) / 16);
    assert(panel.front() == 0x55 && panel.back() == 0x55);
    return photo.changed();
  };
  assert(render());
  for (int y = 0; y < height; ++y) {
    for (int x = 0; x < width; ++x) {
      const int byte = panel[1 + y * Photo::ROW_BYTES + x / 2];
      const int actual = x & 1 ? byte & 15 : byte >> 4;
      const auto &source = x < stride ? left : right;
      assert(actual == panel_level(source[y * stride + x % stride], x, y));
    }
  }
  assert(!render());
  (paired ? right : left).back() ^= 255;
  assert(render());
}

int main() {
  check_tones();
  check_scaling(1872, 1404, 1872, 1404);
  check_scaling(1920, 1440, 1872, 1404);
  check_scaling(1440, 2160, 936, 1404);
  check_scaling(17, 3, 36, 7);
  check_scaling(1, 1, 8, 4);
  check_scaling(8, 11, 1, 1);
  check_panel(false);
  check_panel(true);
}
