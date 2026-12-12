#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace esphome::espframe {

// Dither just once at native resolution. The thresholds span 17 steps symmetrically,
// so exact panel shades (including black and white) remain completely flat.
inline uint8_t panel_level(uint8_t luma, int x, int y) {
  static constexpr uint8_t threshold[4][4] = {
      {0, 9, 2, 11}, {13, 4, 15, 6}, {3, 12, 1, 10}, {16, 7, 14, 5}};
  return (luma + threshold[y & 3][x & 3]) / 17;
}

// Inputs are native-resolution luminance planes. Read a single full-width
// photo or two half-width portraits directly into the packed IT8951 buffer.
template<int Width> class GrayscalePhoto {
 public:
  static_assert(Width > 0 && Width % 4 == 0);
  static constexpr int ROW_BYTES = Width / 2;

  GrayscalePhoto(const uint8_t *left, const uint8_t *right, uint8_t *panel, int height)
      : left_(left), right_(right), panel_(panel), height_(height) {}

  bool changed() const { return this->changed_; }

  bool render_rows(int count) {
    const int end = std::min(this->row_ + count, this->height_);
    for (; this->row_ < end; ++this->row_) {
      if (this->right_) {
        this->pack_(this->left_, Width / 2, 0);
        this->pack_(this->right_, Width / 2, Width / 2);
      } else {
        this->pack_(this->left_, Width, 0);
      }
      auto *row = this->panel_ + this->row_ * ROW_BYTES;
      if (!this->changed_ && std::memcmp(row, this->packed_.data(), ROW_BYTES) == 0) continue;
      this->changed_ = true;
      std::memcpy(row, this->packed_.data(), ROW_BYTES);
    }
    return this->row_ == this->height_;
  }

 private:
  void pack_(const uint8_t *src, int width, int offset) {
    src += this->row_ * width;
    for (int x = 0; x < width; x += 2) {
      const auto high = panel_level(src[x], offset + x, this->row_);
      const auto low = panel_level(src[x + 1], offset + x + 1, this->row_);
      this->packed_[(offset + x) / 2] = (high << 4) | low;
    }
  }

  const uint8_t *left_;
  const uint8_t *right_;
  uint8_t *panel_;
  int height_;
  int row_{0};
  bool changed_{false};
  std::array<uint8_t, ROW_BYTES> packed_;
};

}  // namespace esphome::espframe
