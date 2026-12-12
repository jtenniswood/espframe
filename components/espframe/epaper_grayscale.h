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

// Compare each tone with nearby tones in the same photo. Close tones
// separate, while large differences (e.g. a skyline) have no influence.
// The signed weights cancel for a uniform patch at any brightness.
class LocalContrast {
 public:
  // 12 x 9 square tiles on the EE03, six across each portrait.
  static constexpr int TILE = 156;
  static constexpr int HALF = TILE / 2;
  static constexpr int BINS = 17;
  using Column = std::array<int16_t, BINS>;

  void prepare(const uint8_t *src, int stride, int width, int height, const PhotoContrast &curve) {
    std::array<int, BINS> histogram{};
    int total = 0;
    for (int y = 0; y < height; y += 6) {
      const auto *row = src + y * stride;
      for (int x = (y / 6 * 5) % 6; x < width; x += 6) {
        if (row[x] == 255) continue;  // White fit margins.
        const int tone = curve(row[x]);
        // Split each vote across the two nearest 16-step control points.
        histogram[tone >> 4] += 16 - (tone & 15);
        histogram[(tone >> 4) + 1] += tone & 15;
        total += 16;
      }
    }
    // Peak at a difference of 48 and taper to zero by 112. Keep the
    // downward slope gentler than one so tone order cannot reverse.
    static constexpr std::array<int, 7> boost = {0, 16, 32, 36, 29, 19, 9};
    for (int i = 0; i < BINS; ++i) {
      int sum = 0;
      for (int d = 1; d < static_cast<int>(boost.size()); ++d) {
        if (i >= d) sum += histogram[i - d] * boost[d];
        if (i + d < BINS) sum -= histogram[i + d] * boost[d];
      }
      this->delta_[i] = total ? (sum + (sum < 0 ? -total : total) / 2) / total : 0;
    }
  }

  // Interpolate vertically once per tile column per scanline. Keep the
  // extra precision until the final tone and horizontal interpolation.
  Column blend(const LocalContrast &below, int y) const {
    Column result;
    for (int i = 0; i < BINS; ++i)
      result[i] = this->delta_[i] * (TILE - y) + below.delta_[i] * y;
    return result;
  }

  static uint8_t adjust(uint8_t tone, const Column &a, const Column &b, int x) {
    const int i = tone >> 4, f = tone & 15;
    const int left = a[i] * (16 - f) + a[i + 1] * f;
    const int right = b[i] * (16 - f) + b[i + 1] * f;
    constexpr int scale = 16 * TILE * TILE;
    const int delta = (left * (TILE - x) + right * x) / scale;
    // Ignore small fluctuations. Protect one full panel shade at both
    // ends and spend at most half the remaining headroom on detail.
    const int detail = delta - std::clamp(delta, -2, 2);
    const int limit = std::max(0, std::min<int>(tone, 255 - tone) - 17) / 2;
    return tone + std::clamp(detail, -limit, limit);
  }

 private:
  std::array<int8_t, BINS> delta_;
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
  static constexpr int TILE = LocalContrast::TILE, HALF = LocalContrast::HALF;
  static constexpr int PORTRAIT_TILES = (Width / 2 + TILE - 1) / TILE;
  // Only two rows of curves are needed, including both portraits.
  LocalContrast tiles_[2][2 * PORTRAIT_TILES];

  void pack_(const uint8_t *src, const PhotoContrast &curve, int width, int offset) {
    const int start = offset ? PORTRAIT_TILES : 0;
    const int columns = (width + TILE - 1) / TILE;
    // Blend between tile centres. At each outer edge, repeat the closest
    // centre instead of borrowing tones from outside the photo.
    const int next = (this->row_ + HALF) / TILE;
    const int y = (this->row_ + HALF) % TILE;
    const int top = std::max(0, next - 1);
    const int bottom = next * TILE < this->height_ ? next : top;
    if ((this->row_ == 0 || y == 0) && bottom == next) {
      for (int col = 0; col < columns; ++col) {
        const int x0 = col * TILE, y0 = next * TILE;
        this->tiles_[next & 1][start + col].prepare(src + y0 * width + x0, width,
            std::min(TILE, width - x0), std::min(TILE, this->height_ - y0), curve);
      }
    }

    auto blend_column = [&](int col) {
      return this->tiles_[top & 1][start + col].blend(this->tiles_[bottom & 1][start + col], y);
    };
    auto left = blend_column(0), right = left;
    int weight = HALF;
    src += this->row_ * width;
    auto *dst = this->panel_ + this->row_ * ROW_BYTES;
    for (int x = 0; x < width; x += 2, weight += 2) {
      if (weight == TILE) {
        weight = 0;
        left = right;
        right = blend_column(std::min((x + HALF) / TILE, columns - 1));
      }
      const auto first_tone = LocalContrast::adjust(curve(src[x]), left, right, weight);
      const auto second_tone = LocalContrast::adjust(curve(src[x + 1]), left, right, weight + 1);
      const auto first = panel_level(first_tone, offset + x, this->row_);
      const auto second = panel_level(second_tone, offset + x + 1, this->row_);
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
