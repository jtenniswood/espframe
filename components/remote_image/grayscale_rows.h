#pragma once

#include <algorithm>
#include <cstdint>
#include <memory>
#include <new>

namespace esphome::remote_image {

// Bilinear resize from sequential JPEG luminance scanlines. Only the two
// rows surrounding the destination pixel centre need to stay in memory.
class GrayscaleRows {
 public:
  bool begin(uint8_t *dst, int stride, int width, int height, int source_width, int source_height) {
    if (!dst || stride < width || width <= 0 || height <= 0 || source_width <= 0 || source_height <= 0)
      return false;
    this->dst_ = dst;
    this->stride_ = stride;
    this->width_ = width;
    this->height_ = height;
    this->source_width_ = source_width;
    this->source_height_ = source_height;
    this->y_ = 0;
    this->rows_.reset(new (std::nothrow) uint8_t[2 * width]);
    this->x_.reset(new (std::nothrow) uint32_t[width]);
    if (!this->rows_ || !this->x_) return false;
    for (int x = 0; x < width; ++x) this->x_[x] = position_(x, source_width, width);
    return true;
  }

  void push(int row, const uint8_t *src) {
    uint8_t *current = this->rows_.get() + (row & 1) * this->width_;
    for (int x = 0; x < this->width_; ++x) {
      const int sx = this->x_[x] >> 8;
      current[x] = blend_(src[sx], src[std::min(sx + 1, this->source_width_ - 1)], this->x_[x] & 255);
    }
    while (this->y_ < this->height_) {
      const int sy = position_(this->y_, this->source_height_, this->height_);
      const int top = sy >> 8;
      const int bottom = std::min(top + 1, this->source_height_ - 1);
      if (row < bottom) break;
      const auto *previous = this->rows_.get() + (top & 1) * this->width_;
      auto *out = this->dst_ + this->y_++ * this->stride_;
      for (int x = 0; x < this->width_; ++x) out[x] = blend_(previous[x], current[x], sy & 255);
    }
  }

 private:
  static int position_(int index, int source, int output) {
    const int64_t pos = ((2LL * index + 1) * source * 128 + output / 2) / output - 128;
    return std::clamp<int64_t>(pos, 0, (source - 1) * 256LL);
  }
  static uint8_t blend_(int a, int b, int fraction) {
    return (a * 256 + (b - a) * fraction + 128) >> 8;
  }
  uint8_t *dst_{nullptr};
  int stride_{0}, width_{0}, height_{0}, source_width_{0}, source_height_{0}, y_{0};
  std::unique_ptr<uint8_t[]> rows_;
  std::unique_ptr<uint32_t[]> x_;
};

}  // namespace esphome::remote_image
