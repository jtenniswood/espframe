#pragma once

#include <algorithm>
#include <array>
#include <cstdint>

namespace esphome::espframe {

// Dither just once at native resolution. The thresholds span 17 steps symmetrically,
// so exact panel shades (including black and white) remain completely flat.
inline uint8_t panel_level(uint8_t luma, int x, int y) {
  static constexpr uint8_t threshold[4][4] = {
      {0, 9, 2, 11}, {13, 4, 15, 6}, {3, 12, 1, 10}, {16, 7, 14, 5}};
  return (luma + threshold[y & 3][x & 3]) / 17;
}

// Sample each photo independently, before reducing it to the panel's 16 shades.
// The 5th and 95th percentiles describe the useful range without letting a
// handful of very dark or bright pixels set the contrast for the whole photo.
class PhotoContrast {
 public:
  void prepare(const uint8_t *src, int width, int height) {
    std::array<uint32_t, 64> histogram{};
    uint32_t count = 0;
    // One sample per 8x8 block. Stagger columns to avoid sampling one
    // repeating pattern, and ignore the white fit margins.
    for (int y = 0; y < height; y += 8) {
      const auto *row = src + y * width;
      for (int x = (y / 8 * 3) % 8; x < width; x += 8) {
        if (row[x] == 255) continue;
        ++histogram[row[x] / 4];
        ++count;
      }
    }

    auto percentile = [&](uint32_t rank) {
      for (int bin = 0; bin < 64; ++bin) {
        if (rank < histogram[bin]) return bin * 4 + 2;
        rank -= histogram[bin];
      }
      return 255;
    };
    const int low = percentile(count / 20);
    const int high = percentile(count ? count - 1 - count / 20 : 0);
    const int span = high - low;
    const int pivot = std::clamp((low + high) / 2, 32, 223);
    // Boost midtone slope by 35–75%. Taper the boost to zero for nearly
    // uniform fields to avoid amplifying compression noise.
    const int gain = std::min(span * 2, std::clamp(125 - span / 2, 35, 75));
    // Two quadratics meet at the pivot with matching slopes. Both taper
    // smoothly to black and white instead of clipping either end.
    for (int i = 0; i < 256; ++i) {
      const int edge = i < pivot ? i : 255 - i;
      const int scale = 100 * (i < pivot ? pivot : 255 - pivot);
      this->levels_[i] = i + gain * edge * (i - pivot) / scale;
    }
  }

  uint8_t operator()(uint8_t value) const { return this->levels_[value]; }

 private:
  std::array<uint8_t, 256> levels_;
};

// Inputs are native-resolution luminance planes. Read a single full-width
// photo or two half-width portraits directly into the packed IT8951 buffer.
template<int Width> class GrayscalePhoto {
 public:
  static_assert(Width > 0 && Width % 4 == 0);
  static constexpr int ROW_BYTES = Width / 2;

  GrayscalePhoto(const uint8_t *left, const uint8_t *right, uint8_t *panel, int height, bool mirror_x)
      : left_(left), right_(right), panel_(panel), height_(height), mirror_x_(mirror_x) {
    this->left_curve_.prepare(left, right ? Width / 2 : Width, height);
    if (right) this->right_curve_.prepare(right, Width / 2, height);
  }

  bool changed() const { return this->changed_; }

  bool render_rows(int count) {
    const int end = std::min(this->row_ + count, this->height_);
    for (; this->row_ < end; ++this->row_) {
      if (this->right_) {
        this->pack_(this->left_, this->left_curve_, Width / 2, 0);
        this->pack_(this->right_, this->right_curve_, Width / 2, Width / 2);
      } else {
        this->pack_(this->left_, this->left_curve_, Width, 0);
      }
    }
    return this->row_ == this->height_;
  }

 private:
  void pack_(const uint8_t *src, const PhotoContrast &curve, int width, int offset) {
    src += this->row_ * width;
    auto *dst = this->panel_ + this->row_ * ROW_BYTES;
    for (int x = 0; x < width; x += 2) {
      const auto first = panel_level(curve(src[x]), offset + x, this->row_);
      const auto second = panel_level(curve(src[x + 1]), offset + x + 1, this->row_);
      // Mirror the whole row after dithering, including the two pixels in each byte.
      // Both portraits must use the full panel width to keep their visible order.
      const int column = (offset + x) / 2;
      const int index = this->mirror_x_ ? ROW_BYTES - 1 - column : column;
      const uint8_t packed = this->mirror_x_ ? (second << 4) | first : (first << 4) | second;
      if (!this->changed_ && dst[index] == packed) continue;
      this->changed_ = true;
      dst[index] = packed;
    }
  }

  const uint8_t *left_;
  const uint8_t *right_;
  uint8_t *panel_;
  int height_;
  bool mirror_x_;
  int row_{0};
  bool changed_{false};
  PhotoContrast left_curve_, right_curve_;
};

}  // namespace esphome::espframe
