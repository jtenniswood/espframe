#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace esphome::espframe {

// Preserve all luminance bits until the final panel pixel. The decoder and
// the Image base class can have different RGB565 byte orders.
inline uint8_t rgb565_luma(const uint8_t *pixel, bool big_endian) {
  const uint16_t rgb = big_endian ? (pixel[0] << 8) | pixel[1] : (pixel[1] << 8) | pixel[0];
  const unsigned r = rgb >> 11, g = (rgb >> 5) & 63, b = rgb & 31;
  return (77 * ((r << 3) | (r >> 2)) + 150 * ((g << 2) | (g >> 4)) +
          29 * ((b << 3) | (b >> 2)) + 128) >> 8;
}

// Ordered dithering at panel resolution avoids magnifying the pattern when
// enlarging a preview. The thresholds span a 17-step interval symmetrically,
// so exact panel shades (including black and white) remain completely flat.
inline uint8_t panel_level(uint8_t luma, int x, int y) {
  static constexpr uint8_t threshold[4][4] = {
      {0, 9, 2, 11}, {13, 4, 15, 6}, {3, 12, 1, 10}, {16, 7, 14, 5}};
  return (luma + threshold[y & 3][x & 3]) / 17;
}

// Convert RGB565 into the IT8951's high-nibble-first framebuffer. Keep two
// horizontally enlarged rows so each source row is converted just once.
// The caller holds both buffers alive until the last row or cancellation.
template<int Width> class GrayscalePhoto {
 public:
  static_assert(Width > 0 && Width % 2 == 0);
  static constexpr int ROW_BYTES = Width / 2;

  GrayscalePhoto(const uint8_t *rgb, int width, int height, bool big_endian,
                 uint8_t *panel, int panel_height)
      : rgb_(rgb), width_(width), height_(height), big_endian_(big_endian),
        panel_(panel), panel_height_(panel_height) {}

  bool changed() const { return this->changed_; }

  // Return true once the final row is ready. Never start a panel transfer
  // while this is writing the framebuffer.
  bool render_rows(int count) {
    const int end = std::min(this->row_ + count, this->panel_height_);
    for (; this->row_ < end; ++this->row_) {
      const int y = this->row_;
      const int sy = position_(y, this->height_, this->panel_height_);
      const int top = sy >> 8;
      const int bottom = std::min(top + 1, this->height_ - 1);
      const auto *a = this->expanded_row_(top);
      const auto *b = this->expanded_row_(bottom);
      const int fraction = sy & 255;
      for (int x = 0; x < Width; x += 2) {
        const auto left = panel_level(blend_(a[x], b[x], fraction), x, y);
        const auto right = panel_level(blend_(a[x + 1], b[x + 1], fraction), x + 1, y);
        this->packed_[x / 2] = (left << 4) | right;
      }
      auto *row = this->panel_ + y * ROW_BYTES;
      if (!this->changed_ && std::memcmp(row, this->packed_.data(), ROW_BYTES) == 0) continue;
      this->changed_ = true;
      std::memcpy(row, this->packed_.data(), ROW_BYTES);
    }
    return this->row_ == this->panel_height_;
  }

 private:
  // Map pixel centres with eight fractional bits and clamp at both edges.
  static int position_(int index, int source, int output) {
    return std::clamp(((2 * index + 1) * source * 128 + output / 2) / output - 128,
                      0, (source - 1) * 256);
  }

  static uint8_t blend_(int a, int b, int fraction) {
    return (a * 256 + (b - a) * fraction + 128) >> 8;
  }

  const uint8_t *expanded_row_(int y) {
    const int slot = y & 1;
    auto &expanded = this->expanded_[slot];
    if (this->cached_[slot] == y) return expanded.data();
    this->cached_[slot] = y;
    const auto *src = this->rgb_ + 2 * y * this->width_;
    for (int x = 0; x < this->width_; ++x)
      this->luma_[x] = rgb565_luma(src + 2 * x, this->big_endian_);
    for (int x = 0; x < Width; ++x) {
      const int sx = position_(x, this->width_, Width);
      const int left = sx >> 8;
      expanded[x] = blend_(this->luma_[left], this->luma_[std::min(left + 1, this->width_ - 1)], sx & 255);
    }
    return expanded.data();
  }

  const uint8_t *rgb_;
  int width_, height_;
  bool big_endian_;
  uint8_t *panel_;
  int panel_height_;
  int row_{0};
  bool changed_{false};
  int cached_[2]{-1, -1};
  std::array<uint8_t, Width> luma_;
  std::array<std::array<uint8_t, Width>, 2> expanded_;
  std::array<uint8_t, ROW_BYTES> packed_;
};

}  // namespace esphome::espframe
