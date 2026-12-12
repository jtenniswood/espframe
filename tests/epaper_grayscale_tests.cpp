#include "components/espframe/epaper_grayscale.h"
#include "components/remote_image/grayscale_rows.h"
#include "components/remote_image/srgb_grayscale.h"

#include <cassert>
#include <cmath>
#include <vector>

using esphome::espframe::GrayscalePhoto;
using esphome::espframe::panel_level;
using esphome::espframe::PhotoContrast;
using esphome::espframe::LocalContrast;
using esphome::remote_image::GrayscaleRows;

static int reference_gray(int r, int g, int b) {
  auto linear = [](int code) {
    const double x = code / 255.0;
    return x <= 0.04045 ? x / 12.92 : std::pow((x + 0.055) / 1.055, 2.4);
  };
  const double y = 0.2126 * linear(r) + 0.7152 * linear(g) + 0.0722 * linear(b);
  return std::lround(255 * (y <= 0.0031308 ? 12.92 * y : 1.055 * std::pow(y, 1.0 / 2.4) - 0.055));
}

static void check_color_conversion() {
  using esphome::remote_image::srgb_gray;
  for (int i = 0; i <= 255; ++i) {
    assert(srgb_gray(i, i, i) == i);
    assert(std::abs(srgb_gray(i, 0, 0) - reference_gray(i, 0, 0)) <= 1);
  }
  for (int r = 0; r <= 255; r += 5)
    for (int g = 0; g <= 255; g += 5)
      for (int b = 0; b <= 255; b += 5)
        assert(std::abs(srgb_gray(r, g, b) - reference_gray(r, g, b)) <= 1);

  // Saturated red and mid-gray both round to 76 in the old JPEG Y channel.
  // Preserve the difference after mixing, including in an odd RGB scanline.
  uint8_t row[] = {0x55, 255, 0, 0, 76, 76, 76, 0, 255, 0, 0, 0, 255, 255, 255, 255, 0xAA};
  esphome::remote_image::grayscale_rgb_row(row + 1, 5);
  assert(row[0] == 0x55 && row[16] == 0xAA);
  assert(row[1] == 127 && row[2] == 76 && row[3] == 220 && row[4] == 76 && row[5] == 255);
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

static void check_contrast() {
  constexpr int side = 128;
  std::vector<uint8_t> pixels(side * side);
  auto prepare = [&]() {
    PhotoContrast curve;
    curve.prepare(pixels.data(), side, side);
    assert(curve(0) == 0 && curve(255) == 255);
    for (int i = 1; i < 255; ++i) {
      assert(curve(i - 1) <= curve(i));
      assert(curve(i) > 0 && curve(i) < 255);
    }
    return curve;
  };
  for (uint8_t flat : {0, 88, 128, 255}) {
    std::fill(pixels.begin(), pixels.end(), flat);
    auto curve = prepare();
    for (int i = 0; i < 256; ++i) assert(curve(i) == i);
  }

  // Midtone separation should grow more for a flat photo than a broad
  // range. Preserve the midpoint and the order of all luminance values.
  auto two_tones = [&](int dark, int light) {
    std::fill(pixels.begin(), pixels.begin() + pixels.size() / 2, dark);
    std::fill(pixels.begin() + pixels.size() / 2, pixels.end(), light);
    return prepare();
  };
  const auto broad = two_tones(6, 250);
  const auto flat = two_tones(90, 166);
  assert(flat(90) < broad(90) && broad(90) < 90);
  assert(flat(166) > broad(166) && broad(166) > 166);
  assert(flat(128) == 128 && flat(166) - flat(90) > 110);

  // White fit margins and a few outliers must not change the curve.
  for (int y = 0; y < side; ++y) {
    auto *row = pixels.data() + y * side;
    std::fill(row, row + 32, 255);
    std::fill(row + 96, row + side, 255);
  }
  pixels[32] = 0;
  pixels[40] = 254;
  const auto padded = prepare();
  for (int i = 0; i < 256; ++i) assert(padded(i) == flat(i));
}

static void check_local_contrast() {
  constexpr int size = LocalContrast::TILE;
  std::vector<uint8_t> patch(size * size, 128);
  PhotoContrast identity;
  identity.prepare(patch.data(), size, size);
  LocalContrast local;
  auto prepare = [&]() {
    local.prepare(patch.data(), size, size, size, identity);
    return local.blend(local, 0);
  };
  // Uniform patches should stay flat even between histogram bins. Ramps
  // must stay ordered, and neither end of the panel range can be clipped.
  for (int background = 0; background <= 255; ++background) {
    std::fill(patch.begin(), patch.end(), background);
    auto column = prepare();
    int previous = -1;
    for (int tone = 0; tone <= 255; ++tone) {
      const int value = LocalContrast::adjust(tone, column, column, 0);
      assert(value >= previous);
      if (std::abs(tone - background) <= 2 || std::abs(tone - background) >= 128 ||
          tone <= 17 || tone >= 238 || background == 255)
        assert(value == tone);
      previous = value;
    }
  }

  // A flat midtone pair should separate even when the global curve is
  // neutral. White fit margins must not push the pair toward black.
  std::fill(patch.begin(), patch.begin() + patch.size() / 2, 112);
  std::fill(patch.begin() + patch.size() / 2, patch.end(), 144);
  const auto pair = prepare();
  assert(LocalContrast::adjust(112, pair, pair, 0) <= 102);
  assert(LocalContrast::adjust(144, pair, pair, 0) >= 154);
  for (int y = 0; y < size; ++y)
    std::fill_n(patch.data() + y * size, 36, 255);
  assert(prepare() == pair);

  // A smooth transition between dark and light surroundings must not
  // introduce a seam, even when the same tone moves in opposite directions.
  std::fill(patch.begin(), patch.end(), 96);
  const auto dark = prepare();
  std::fill(patch.begin(), patch.end(), 160);
  const auto light = prepare();
  int previous = LocalContrast::adjust(128, dark, light, 0);
  assert(previous > 128);
  for (int x = 1; x < size; ++x) {
    int next = LocalContrast::adjust(128, dark, light, x);
    assert(next <= previous && next >= previous - 1);
    previous = next;
  }
  assert(previous < 128);
}

static void check_independent_portraits() {
  constexpr int side = 64;
  std::vector<uint8_t> left(side * side, 128), right(side * side, 128);
  std::fill(left.begin(), left.begin() + left.size() / 2, 48);
  std::fill(right.begin(), right.begin() + right.size() / 2, 208);
  std::vector<uint8_t> panel(side * side);
  GrayscalePhoto<side * 2> photo(left.data(), right.data(), panel.data(), side, false);
  assert(photo.render_rows(side));
  // The same mid-gray sits above the darker portrait's midpoint and below
  // the lighter one's. A shared curve would produce identical halves here.
  assert((panel.back() & 15) < (panel[panel.size() - side] >> 4));
}

static void check_panel(bool paired, bool mirror_x) {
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
    Photo photo(left.data(), paired ? right.data() : nullptr, panel.data() + 1, height, mirror_x);
    int batches = 1;
    while (!photo.render_rows(16)) ++batches;
    assert(batches == (height + 15) / 16);
    assert(panel.front() == 0x55 && panel.back() == 0x55);
    return photo.changed();
  };
  PhotoContrast left_curve, right_curve;
  left_curve.prepare(left.data(), stride, height);
  if (paired) right_curve.prepare(right.data(), stride, height);
  // Keep the full grid for the reference. The renderer instead reuses two
  // rows and must clamp its neighbours to the current photo on both axes.
  constexpr int tile = LocalContrast::TILE, half = tile / 2;
  const int columns = stride / tile;
  std::vector<LocalContrast> grid(width / tile * (height / tile));
  for (int y = 0; y < height; y += tile) {
    for (int x = 0; x < width; x += tile) {
      const auto &source = x < stride ? left : right;
      const auto &curve = x < stride ? left_curve : right_curve;
      grid[y / tile * (width / tile) + x / tile].prepare(
          &source[y * stride + x % stride], stride, tile, tile, curve);
    }
  }
  auto reference = [&](int x, int y) {
    const int sx = x % stride, base = (x / stride) * columns;
    const int col = (sx + half) / tile, row = (y + half) / tile;
    auto at = [&](int c, int r) -> const LocalContrast & {
      return grid[std::clamp(r, 0, height / tile - 1) * (width / tile) + base + std::clamp(c, 0, columns - 1)];
    };
    const auto a = at(col - 1, row - 1).blend(at(col - 1, row), (y + half) % tile);
    const auto b = at(col, row - 1).blend(at(col, row), (y + half) % tile);
    const auto &source = x < stride ? left : right;
    const auto &curve = x < stride ? left_curve : right_curve;
    return panel_level(LocalContrast::adjust(curve(source[y * stride + sx]), a, b, (sx + half) % tile), x, y);
  };
  assert(render());
  for (int y = 0; y < height; ++y) {
    for (int x = 0; x < width; ++x) {
      // Read back like the IT8951 glass, one pixel at a time in visible order.
      const int physical_x = mirror_x ? width - 1 - x : x;
      const int byte = panel[1 + y * Photo::ROW_BYTES + physical_x / 2];
      const int actual = physical_x & 1 ? byte & 15 : byte >> 4;
      assert(actual == reference(x, y));
    }
  }
  assert(!render());
  (paired ? right : left).back() ^= 255;
  assert(render());
}

int main() {
  check_color_conversion();
  check_tones();
  check_contrast();
  check_local_contrast();
  check_independent_portraits();
  check_scaling(1872, 1404, 1872, 1404);
  check_scaling(1920, 1440, 1872, 1404);
  check_scaling(1440, 2160, 936, 1404);
  check_scaling(17, 3, 36, 7);
  check_scaling(1, 1, 8, 4);
  check_scaling(8, 11, 1, 1);
  for (bool mirror_x : {false, true}) {
    check_panel(false, mirror_x);
    check_panel(true, mirror_x);
  }
}
