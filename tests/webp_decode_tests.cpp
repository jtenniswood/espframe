#include "components/remote_image/webp_grayscale.h"
#include "components/remote_image/webp_rgb565.h"
#include <cassert>
#include <cmath>
#include <fstream>
#include <iostream>
#include <iterator>
#include <vector>

using esphome::remote_image::decode_webp_rgb565;
static WebPDecoderConfig config_for(int width, int height) {
  WebPDecoderConfig config;
  assert(WebPInitDecoderConfig(&config));
  config.options.no_fancy_upsampling = 1;
  config.options.use_scaling = 1;
  config.options.scaled_width = width;
  config.options.scaled_height = height;
  return config;
}
static void check(const std::vector<uint8_t> &input, int width, int height, bool big_endian) {
  // Reference is the existing RGB888 decode followed by truncating RGB565 conversion.
  auto reference = config_for(width, height);
  std::vector<uint8_t> rgb(width * height * 3);
  reference.output.colorspace = MODE_RGB;
  reference.output.is_external_memory = 1;
  reference.output.u.RGBA.rgba = rgb.data();
  reference.output.u.RGBA.stride = width * 3;
  reference.output.u.RGBA.size = rgb.size();
  assert(WebPDecode(input.data(), input.size(), &reference) == VP8_STATUS_OK);
  WebPFreeDecBuffer(&reference.output);
  // Sentinel bytes prove the decoder and byte swap respect output bounds.
  std::vector<uint8_t> actual(width * height * 2 + 16, 0xA5);
  auto config = config_for(width, height);
  assert(decode_webp_rgb565(input.data(), input.size(), config, actual.data() + 8,
                            actual.size() - 16, width, height, big_endian) == VP8_STATUS_OK);
  for (int i = 0; i < 8; ++i) assert(actual[i] == 0xA5 && actual[actual.size() - 1 - i] == 0xA5);
  for (int i = 0; i < width * height; ++i) {
    uint16_t value = ((rgb[i * 3] & 0xF8) << 8) | ((rgb[i * 3 + 1] & 0xFC) << 3) | (rgb[i * 3 + 2] >> 3);
    assert(actual[8 + i * 2] == (big_endian ? value >> 8 : value & 255));
    assert(actual[9 + i * 2] == (big_endian ? value & 255 : value >> 8));
  }
  auto small = config_for(width, height);
  assert(decode_webp_rgb565(input.data(), input.size(), small, actual.data() + 8,
                            width * height * 2 - 1, width, height, big_endian) == VP8_STATUS_INVALID_PARAM);
  auto truncated = config_for(width, height);
  assert(decode_webp_rgb565(input.data(), input.size() / 2, truncated, actual.data() + 8,
                            actual.size() - 16, width, height, big_endian) != VP8_STATUS_OK);
}

static void check_grayscale(const std::vector<uint8_t> &input, int width, int height) {
  using esphome::remote_image::decode_webp_yuv;
  const int stride = width + 4;
  const size_t capacity = (height - 1) * stride + width;
  std::vector<uint8_t> actual(stride * height, 255);
  std::vector<uint8_t> uv(2 * ((width + 1) / 2) * ((height + 1) / 2));
  auto decode = [&](size_t bytes, size_t scratch) {
    auto config = config_for(width, height);
    return decode_webp_yuv(input.data(), input.size(), config, actual.data() + 2, bytes,
                                 stride, width, height, uv.data(), scratch);
  };
  assert(decode(capacity - 1, uv.size()) == VP8_STATUS_INVALID_PARAM);
  assert(decode(capacity, uv.size() - 1) == VP8_STATUS_INVALID_PARAM);
  assert(decode(capacity, uv.size()) == VP8_STATUS_OK);
  for (int y = 0; y < height; y += 13)
    esphome::remote_image::webp_grayscale_rows(actual.data() + 2, stride, width, height, uv.data(),
                                                y, std::min(y + 13, height));
  auto reference = config_for(width, height);
  reference.output.colorspace = MODE_YUV;
  assert(WebPDecode(input.data(), input.size(), &reference) == VP8_STATUS_OK);
  const auto &planes = reference.output.u.YUVA;
  for (int y = 0; y < height; ++y) {
    for (int x = 0; x < stride; ++x) {
      if (x < 2 || x >= width + 2) {
        assert(actual[y * stride + x] == 255);
        continue;
      }
      // Independently interpolate at the pixel centre in the smaller UV plane.
      auto sample = [&](const uint8_t *plane, int pitch) {
        const int w = (width + 1) / 2, h = (height + 1) / 2;
        const double sx = std::clamp((x - 2.5) / 2, 0.0, w - 1.0);
        const double sy = std::clamp((y - 0.5) / 2, 0.0, h - 1.0);
        const int left = int(sx), top = int(sy);
        auto blend = [&](int row) {
          return (1 - (sx - left)) * plane[row * pitch + left] +
                 (sx - left) * plane[row * pitch + std::min(left + 1, w - 1)];
        };
        return std::round((1 - (sy - top)) * blend(top) + (sy - top) * blend(std::min(top + 1, h - 1))) - 128;
      };
      const double u = sample(planes.u, planes.u_stride), v = sample(planes.v, planes.v_stride);
      const double luma = (planes.y[y * planes.y_stride + x - 2] - 16) * 255.0 / 219;
      auto channel = [&](double delta) { return std::clamp(int(std::round(luma + delta)), 0, 255); };
      const int expected = esphome::remote_image::srgb_gray(
          channel(1.596027 * v), channel(-0.391762 * u - 0.812968 * v), channel(2.017232 * u));
      assert(std::abs(actual[y * stride + x] - expected) <= 1);
    }
  }
  WebPFreeDecBuffer(&reference.output);
}

int main() {
  for (const char *name : {"landscape-lossless", "landscape-lossy", "portrait-alpha"}) {
    std::ifstream file(std::string("tests/fixtures/webp/") + name + ".webp", std::ios::binary);
    std::vector<uint8_t> input{std::istreambuf_iterator<char>(file), {}};
    assert(!input.empty());
    int width, height;
    assert(WebPGetInfo(input.data(), input.size(), &width, &height));
    check_grayscale(input, width, height);
    check_grayscale(input, 1, 1);
    check_grayscale(input, 31, 25);
    check_grayscale(input, 936, 1404);
    for (bool big_endian : {false, true}) {
      check(input, width, height, big_endian);
      check(input, width * 2, height * 2, big_endian);
      check(input, std::max(1, width / 2), std::max(1, height / 2), big_endian);
    }
  }
  std::cout << "WebP grayscale and RGB565 real-decoder tests passed\n";
}
