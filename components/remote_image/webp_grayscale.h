#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <webp/decode.h>

#include "srgb_grayscale.h"

namespace esphome::remote_image {

// Decode into the fitted rectangle and the existing chroma scratch space.
// Keep both planes available until the last row has been converted.
inline VP8StatusCode decode_webp_yuv(const uint8_t *input, size_t size, WebPDecoderConfig &config,
                                     uint8_t *dst, size_t capacity, int stride, int width, int height,
                                     uint8_t *chroma, size_t chroma_size) {
  if (!dst || !chroma || width < 1 || height < 1 || stride < width ||
      capacity < static_cast<size_t>(width) || (capacity - width) / stride < static_cast<size_t>(height - 1))
    return VP8_STATUS_INVALID_PARAM;
  const int uv_stride = width / 2 + width % 2;
  const size_t plane = static_cast<size_t>(uv_stride) * (height / 2 + height % 2);
  if (plane > chroma_size / 2) return VP8_STATUS_INVALID_PARAM;
  config.output.colorspace = MODE_YUV;
  config.output.is_external_memory = 1;
  auto &out = config.output.u.YUVA;
  out.y = dst;
  out.y_stride = stride;
  out.y_size = capacity;
  out.u = chroma;
  out.v = chroma + plane;
  out.u_stride = out.v_stride = uv_stride;
  out.u_size = out.v_size = plane;
  const auto result = WebPDecode(input, size, &config);
  WebPFreeDecBuffer(&config.output);
  return result;
}

// WebP uses studio-range BT.601 YUV. Reconstruct the 4:2:0 chroma at
// each pixel centre with a bilinear filter to avoid 2x2 blocks at edges.
inline void webp_grayscale_rows(uint8_t *dst, int stride, int width, int height,
                                const uint8_t *chroma, int first, int end) {
  const int uv_width = (width + 1) / 2;
  const int uv_height = (height + 1) / 2;
  const size_t plane = static_cast<size_t>(uv_width) * uv_height;
  for (int y = first; y < end; ++y) {
    auto *row = dst + static_cast<size_t>(y) * stride;
    const int near_y = y / 2;
    const int far_y = std::clamp(near_y + (y % 2 ? 1 : -1), 0, uv_height - 1);
    const auto *near_row = chroma + near_y * uv_width;
    const auto *far_row = chroma + far_y * uv_width;
    for (int x = 0; x < width; ++x) {
      const int a = x / 2;
      const int b = std::clamp(a + (x % 2 ? 1 : -1), 0, uv_width - 1);
      auto sample = [&](size_t offset) {
        const auto *near = near_row + offset;
        const auto *far = far_row + offset;
        return ((9 * near[a] + 3 * (near[b] + far[a]) + far[b] + 8) >> 4) - 128;
      };
      const int u = sample(0), v = sample(plane);
      // BT.601 inverse matrix with 14 fractional bits and rounding.
      const int luma = 19077 * (row[x] - 16) + 8192;
      auto channel = [&](int delta) { return std::clamp((luma + delta) >> 14, 0, 255); };
      row[x] = srgb_gray(channel(26149 * v), channel(-6419 * u - 13320 * v), channel(33050 * u));
    }
  }
}

}  // namespace esphome::remote_image
