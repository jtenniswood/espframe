#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <webp/decode.h>

namespace esphome::remote_image {

// Write the WebP Y plane directly into the fitted rectangle. U and V are
// required by libwebp but discarded, so no full RGB888 staging image is needed.
inline VP8StatusCode decode_webp_grayscale(const uint8_t *input, size_t size, WebPDecoderConfig &config,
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
  if (result != VP8_STATUS_OK) return result;
  // WebP uses studio-range Y. Expand black and white to the panel endpoints.
  for (int y = 0; y < height; ++y) {
    auto *row = dst + static_cast<size_t>(y) * stride;
    for (int x = 0; x < width; ++x)
      row[x] = std::clamp(((row[x] - 16) * 255 + 109) / 219, 0, 255);
  }
  return result;
}

}  // namespace esphome::remote_image
